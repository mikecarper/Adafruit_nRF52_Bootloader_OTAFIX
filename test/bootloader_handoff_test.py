#!/usr/bin/env python3
"""Guard the reset boundaries around direct bootloader handoffs."""

import os
from pathlib import Path
import subprocess
import tempfile

from ble_recovery_test import function


src = Path(__file__).resolve().parents[1] / "src"
source = (src / "main.c").read_text()
flash_source = (src / "flash_nrf5x.c").read_text()
ghostfat_source = (src / "usb" / "uf2" / "ghostfat.c").read_text()
main_start = source.index("int main(void)")
board_init = source.index("board_init();", main_start)
direct_entry = source.index("dfu_entry_reset_magic(requested_entry)", main_start)

if direct_entry >= board_init:
    raise AssertionError("buttonless direct entry must be reset before board initialization")

copy_start = source.index("if (bootloader_dfu_sd_in_progress())", board_init)
copy_end = source.index("\n  // Check all inputs", copy_start)
copy_block = source[copy_start:copy_end]

sequence = (
    "bootloader_dfu_sd_update_continue() == NRF_SUCCESS",
    "bootloader_dfu_sd_update_finalize() == NRF_SUCCESS",
    "led_state(STATE_WRITING_FINISHED);",
    "NRF_POWER->GPREGRET = 0;",
    "otafix_system_reset();",
)
position = -1
for statement in sequence:
    next_position = copy_block.index(statement)
    if next_position <= position:
        raise AssertionError(f"post-copy handoff order is wrong at {statement}")
    position = next_position

app_update = source.index(
    "bool const reset_after_app_update = bootloader_dfu_app_update_complete();",
    copy_end,
)
reboot = function(source, "static void reboot_after_dfu(")
completed = function(source, "if (reset_after_app_update)")
if "reboot_after_dfu(entry);" not in completed or not (
    reboot.index("ble_watchdog_release(entry);") < reboot.index("board_teardown();")
    < reboot.index("otafix_system_reset();")
):
    raise AssertionError("completed updates keep UI through the watchdog wait and release it before software reset")
delta_apply = source.index("ota_delta_check_and_apply()", app_update)
if source.index("if (reset_after_app_update)", app_update) >= delta_apply:
    raise AssertionError("completed application updates must reset before delta apply")
if "_ota_dfu && bootloader_dfu_app_update_complete()" in source:
    raise AssertionError("UF2/CDC application completion must not direct-jump out of live USB state")

usb_dfu_start = source.index("// Enter DFU mode accordingly to input", copy_end)
usb_init = source.index("usb_init(false);", usb_dfu_start)
softdevice_disable = source.index("disable_softdevice();", usb_dfu_start)
if softdevice_disable >= usb_init:
    raise AssertionError("USB DFU must disable the SoftDevice before TinyUSB and direct NVMC access")
usb_guard = source[usb_dfu_start:softdevice_disable]
if "if (!_ota_dfu)" not in usb_guard:
    raise AssertionError("USB DFU SoftDevice shutdown must not run on the BLE transport")
if "bootloader_dfu_start(_ota_dfu, 0, probe_usb);" not in source:
    raise AssertionError("no-app USB recovery must exit on VBUS removal and allow BLE fallback")

invalidate_start = flash_source.index("void flash_nrf5x_invalidate_app_settings(void)")
invalidate_end = flash_source.index("\n}\n", invalidate_start)
invalidate_block = flash_source[invalidate_start:invalidate_end]
if "nrfx_nvmc_word_write(BOOTLOADER_SETTINGS_ADDRESS, 0);" not in invalidate_block:
    raise AssertionError("application settings invalidation is not an atomic zero-word write")

if "flash_nrf5x_erase_step" in flash_source or "flash_nrf5x_erase_step" in ghostfat_source:
    raise AssertionError("UF2 must not use the hardware-failing partial-page erase path")

invalidate_case = ghostfat_source.index("case UF2_APP_FLASH_INVALIDATE_SETTINGS:")
invalidate_call = ghostfat_source.index("flash_nrf5x_invalidate_app_settings();", invalidate_case)
erase_case = ghostfat_source.index("case UF2_APP_FLASH_ERASE_PAGE:", invalidate_case)
if invalidate_call >= erase_case:
    raise AssertionError("UF2 application settings must be invalidated before page erase")
program_case = ghostfat_source.index("case UF2_APP_FLASH_PROGRAM_BLOCK:", erase_case)
erase_block = ghostfat_source[erase_case:program_case]
if "flash_nrf5x_erase(block->targetAddr, CODE_PAGE_SIZE);" not in erase_block:
    raise AssertionError("UF2 application update must erase one complete page per retry")

# Inject failures into the real reset-time copy path. A pending record must get
# one attempt before recovery, even if the MBR returns the same error every boot.
libraries = src.parent / "lib/sdk11/components/libraries"
crc = src.parent / "lib/sdk/components/libraries/crc16"
core = (libraries / "bootloader_dfu/bootloader.c").read_text()
harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include "dfu_result.h"
#include "bootloader_settings_guard.h"
static bootloader_settings_t settings;
static void bootloader_util_settings_get(const bootloader_settings_t **out) { *out = &settings; }
volatile dfu_result_t dfu_result;
#define NRF_SUCCESS 0u
#define NRFX_DELAY_MS(x) ((void)(x))
enum { STATE_WRITING_STARTED, STATE_WRITING_FINISHED };
static struct { uint32_t GPREGRET; } power;
#define NRF_POWER (&power)
static bool pending, copy_needs_recovery, already_done, low;
static bool dfu_power_low(void) { return low; }
static unsigned fail_step, calls, finalizations, resets, led;
static bool bootloader_dfu_sd_in_progress(void) { return pending; }
static void ble_watchdog_release(uint32_t entry) { assert(pending && !calls && entry == 0); }
static void led_state(unsigned state) { led = state; }
static void otafix_system_reset(void) { ++resets; }
static unsigned step(unsigned n) {
    assert(++calls == n);
    return n == fail_step ? n : NRF_SUCCESS;
}
static uint32_t dfu_sd_image_validate(void) {
    if (!calls && already_done) return NRF_SUCCESS;
    // The initial destination check fails before any MBR operation.
    if (!calls) return 99u;
    return step(2);
}
static uint32_t dfu_bl_image_validate(void) {
    return already_done ? NRF_SUCCESS : step(4);
}
static uint32_t dfu_sd_image_swap(void) { return step(1); }
static uint32_t dfu_bl_image_swap(void) { return step(3); }
static uint32_t bootloader_dfu_sd_update_finalize(void) {
    ++finalizations;
    bootloader_settings_seal(&settings);
    return step(5);
}
"""
# Model staged MBR copies without dereferencing simulated flash addresses.
harness += r"""
#include <stddef.h>
#include "ota_layout.h"
#define BOOTLOADER_ADDR_START MOTA_NRF52_BL_START
#define DFU_BANK_0_REGION_START MOTA_NRF52_APP_BASE
#define BOOTLOADER_ADDR_NEW_RECEIVED (MOTA_NRF52_EXTRAFS_START - MOTA_NRF52_BL_SIZE)
#define DFU_BL_IMAGE_MAX_SIZE MOTA_NRF52_BL_SIZE
static uintptr_t expected;
static int different, cleaned;
static void flash_nrf5x_erase(uint32_t start, uint32_t length) {
    assert(!different && start == expected && length == DFU_BL_IMAGE_MAX_SIZE);
    ++cleaned;
}
static int compare_staged(const void *a, const void *b, size_t n) {
    assert((uintptr_t)a == BOOTLOADER_ADDR_START && n == MOTA_NRF52_BL_SIZE);
    assert((uintptr_t)b == expected && expected);
    return different;
}
static void check_copy(void) {
"""
start = source.index("uint32_t const prior = dfu_result_read(&dfu_result);")
harness += source[start:source.index("\n#endif\n\n  // Populate Boot Address", start)].replace(
    "memcmp(", "compare_staged(") + "\n}\n"
harness += function(core, "uint32_t bootloader_dfu_sd_update_continue(void)")
harness += function((crc / "crc16.c").read_text(), "uint16_t crc16_compute(") + "\n"
harness += function(source, "static uint8_t pending_copy_transport(void)")
# Hardware reset never returns. Model that boundary with an immediate return.
harness += "\nstatic void try_pending_copy(void) {\n" + copy_block.replace(
    "otafix_system_reset();", "otafix_system_reset(); return;"
) + "\n}\n"
harness += r"""
int main(void) {
    struct {
        uintptr_t source;
        unsigned transport;
        unsigned page;
    } const sources[] = {
        {BOOTLOADER_ADDR_NEW_RECEIVED, DFU_DIAG_SECURE, 0},
        {BOOTLOADER_ADDR_NEW_RECEIVED, DFU_DIAG_USB, 0},
        {BOOTLOADER_ADDR_NEW_RECEIVED, DFU_DIAG_LEGACY, 0},
        {MOTA_NRF52_INTERNAL_BL_SLOT_START, DFU_DIAG_SECURE, 0xe2},
        {DFU_BANK_0_REGION_START, DFU_DIAG_SECURE, 0x26},
        {0, DFU_DIAG_USB, 0x26},
        {0xd5000, DFU_DIAG_USB, 0xd5},
        {0xe3000, DFU_DIAG_LEGACY, 0xe3},
        {0, DFU_DIAG_USB, 0xd4},
        {0, DFU_DIAG_SECURE, 0xe4},
        {0, DFU_DIAG_LEGACY, 0xff},
        {MOTA_NRF52_BL_SCRATCH_START, DFU_DIAG_MOTA,
         MOTA_NRF52_BL_SCRATCH_START / MOTA_NRF52_FLASH_PAGE},
#if defined(MOTA_RAK_AUTO_STORE) || !defined(MOTA_QSPI_BOOTLOADER_UPDATE)
        {MOTA_NRF52_INTERNAL_BL_SLOT_START, DFU_DIAG_MOTA,
         MOTA_NRF52_INTERNAL_BL_SLOT_START / MOTA_NRF52_FLASH_PAGE},
#else
        // QSPI-only boards produce E0000 and reject an E2000 mOTA hint.
        {0, DFU_DIAG_MOTA, MOTA_NRF52_INTERNAL_BL_SLOT_START / MOTA_NRF52_FLASH_PAGE},
#endif
        {0, DFU_DIAG_MOTA, 0},
        {0, DFU_DIAG_USB, 0xca},
        {0, DFU_DIAG_MOTA, 0xff},
    };
    for (unsigned i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        unsigned transport = sources[i].transport;
        expected = sources[i].source;
        for (different = 0; different <= 1; ++different) {
            dfu_record(transport, DFU_COPY_REQUESTED, sources[i].page);
            cleaned = 0;
            check_copy();
            assert(cleaned == (!different && transport != DFU_DIAG_MOTA &&
                               expected > MOTA_NRF52_EXTRAFS_START));
            unsigned outcome = different || !expected ? DFU_REJECTED : DFU_LOADER_INSTALLED;
            assert(((dfu_result_read(&dfu_result) >> 8) & 255) == ((transport << 4) | outcome));
        }
    }
    try_pending_copy();
    assert(!calls && !resets && !copy_needs_recovery);
    bootloader_settings_seal(&settings);
    dfu_record(DFU_DIAG_USB, DFU_COPY_REQUESTED, 0);
    pending = low = true;
    try_pending_copy();
    assert(copy_needs_recovery && !calls && !resets && !finalizations);
    low = false;
    for (fail_step = 1; fail_step <= 5; ++fail_step) {
        calls = finalizations = 0;
        copy_needs_recovery = false;
        try_pending_copy();
        assert(copy_needs_recovery && !resets && led == STATE_WRITING_STARTED);
        assert((dfu_result_read(&dfu_result) & 0xffff) == ((DFU_DIAG_USB << 12) | (DFU_REJECTED << 8) | DFU_UI_FAILED));
        assert(calls == fail_step && finalizations == (fail_step == 5));
    }
    calls = finalizations = 0;
    copy_needs_recovery = false;
    try_pending_copy();
    assert(calls == 5 && finalizations == 1 && resets == 1);
    assert((dfu_result_read(&dfu_result) & 0xffff) == ((DFU_DIAG_USB << 12) | (DFU_SAVED << 8)));
    assert(led == STATE_WRITING_FINISHED && !copy_needs_recovery);
    already_done = true;
    calls = 0;
    assert(bootloader_dfu_sd_update_continue() == NRF_SUCCESS && !calls);

    // A valid retained result can outlive an OEM update. Neither success
    // nor failure identifies its transport, even after finalize seals it.
    already_done = false;
    const uint8_t transports[] = {DFU_DIAG_USB, DFU_DIAG_MOTA, DFU_DIAG_SECURE, DFU_DIAG_LEGACY};
    for (unsigned i = 0; i < sizeof(transports); ++i) {
        for (unsigned legacy = 0; legacy <= 1; ++legacy) {
            for (unsigned fail = 0; fail <= 1; ++fail) {
                settings = (bootloader_settings_t){.bank_0 = BANK_VALID_SD, .bank_1 = BANK_INVALID_APP,
                    .record_crc = UINT16_MAX, .record_crc_inv = UINT16_MAX};
                if (!legacy) bootloader_settings_seal(&settings);
                dfu_record(transports[i], DFU_CONFIRMED, 0);
                calls = resets = finalizations = 0;
                copy_needs_recovery = false;
                fail_step = fail;
                try_pending_copy();
                assert(copy_needs_recovery == fail && resets == !fail && finalizations == !fail);
                uint32_t result = dfu_result_read(&dfu_result);
                assert(((result >> 12) & 15) == (legacy ? DFU_DIAG_NONE : transports[i]));
                assert((result & 0xfff) == (fail ? ((DFU_REJECTED << 8) | DFU_UI_FAILED) : (DFU_SAVED << 8)));
            }
        }
    }
}
"""
with tempfile.TemporaryDirectory() as temp:
    for profile, flag in (("rak", "-DMOTA_RAK_AUTO_STORE=1"),
                          ("qspi", "-DMOTA_QSPI_BOOTLOADER_UPDATE=1"),
                          ("internal", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1")):
        binary = Path(temp) / (f"copy-{profile}.exe" if os.name == "nt" else f"copy-{profile}")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        flag, "-I", str(src), "-I", str(libraries / "bootloader_dfu"),
                        "-I", str(crc),
                        str(src / "bootloader_settings_guard.c"), "-x", "c", "-", "-o", str(binary)],
                       input=harness, text=True, check=True)
        subprocess.run([str(binary)], check=True)

print("bootloader handoff reset checks passed")
