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
core = (src.parent / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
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
    return step(5);
}
"""
harness += function(core, "uint32_t bootloader_dfu_sd_update_continue(void)")
# Hardware reset never returns. Model that boundary with an immediate return.
harness += "\nstatic void try_pending_copy(void) {\n" + copy_block.replace(
    "otafix_system_reset();", "otafix_system_reset(); return;"
) + "\n}\n"
harness += r"""
int main(void) {
    try_pending_copy();
    assert(!calls && !resets && !copy_needs_recovery);
    pending = low = true;
    try_pending_copy();
    assert(copy_needs_recovery && !calls && !resets && !finalizations);
    low = false;
    for (fail_step = 1; fail_step <= 5; ++fail_step) {
        calls = finalizations = 0;
        copy_needs_recovery = false;
        try_pending_copy();
        assert(copy_needs_recovery && !resets && led == STATE_WRITING_STARTED);
        assert(calls == fail_step && finalizations == (fail_step == 5));
    }
    calls = finalizations = 0;
    copy_needs_recovery = false;
    try_pending_copy();
    assert(calls == 5 && finalizations == 1 && resets == 1);
    assert(led == STATE_WRITING_FINISHED && !copy_needs_recovery);
    already_done = true;
    calls = 0;
    assert(bootloader_dfu_sd_update_continue() == NRF_SUCCESS && !calls);
}
"""
with tempfile.TemporaryDirectory() as temp:
    binary = Path(temp) / ("copy.exe" if os.name == "nt" else "copy")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-x", "c", "-", "-o", str(binary)], input=harness, text=True, check=True)
    subprocess.run([str(binary)], check=True)

print("bootloader handoff reset checks passed")
