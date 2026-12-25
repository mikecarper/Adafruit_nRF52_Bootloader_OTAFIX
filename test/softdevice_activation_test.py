#!/usr/bin/env python3
"""Exercise reset-time activation with real Nordic images and torn flash pages."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

from intelhex import IntelHex

from ble_recovery_test import CORE, ROOT, function


CRC = ROOT / "lib/sdk/components/libraries/crc16"
BOOT = (CORE / "bootloader.c").read_text()
FLASH = (ROOT / "src/flash_nrf5x.c").read_text()
TYPES = (CORE / "dfu_types.h").read_text()

harness = r"""
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "bootloader_settings_guard.h"
#include "crc16.h"

#define MBR_SIZE 0x1000u
#define CODE_PAGE_SIZE 4096u
#define NRFX_CEIL_DIV(n, d) (((n) + (d) - 1u) / (d))
#define SOFTDEVICE_REGION_START MBR_SIZE
#define BOOTLOADER_REGION_START 0xf4000u
#define DFU_BL_IMAGE_MAX_SIZE 0xa000u
#define DFU_APP_DATA_RESERVED 0xa000u
#define SOFTDEVICE_INFO_STRUCT_OFFSET 0x2000u
#define SOFTDEVICE_INFO_STRUCT_ADDRESS (flash + 0x3000)
#define SD_MAGIC_NUMBER 0x51B1E5DBu
#define SD_SIZE_GET(addr) word((addr) + 0x2008)
#define SD_FWID_GET(addr) ((uint16_t)word((addr) + 0x200c))
#define DFU_BANK_0_REGION_START (is_sd_existed() ? SD_SIZE_GET(MBR_SIZE) : MBR_SIZE)
#define DFU_BANK_1_REGION_START (DFU_BANK_0_REGION_START + 0x60000u)
#define DFU_IMAGE_MAX_SIZE_BANKED 0x60000u
#define MOTA_APP_BASE original_base
#define NRFX_DELAY_MS(ms) ((void)(ms))
#define PRINTF(...) ((void)0)
#define otafix_watchdog_feed() ((void)0)
enum { NRF_SUCCESS, NRF_ERROR_INVALID_DATA, NRF_ERROR_INTERNAL, SD_MBR_COMMAND_COPY_BL, MBR_RESET };

static _Alignas(4) uint8_t flash[1024 * 1024], replacement[0x30000];
static bootloader_settings_t settings;
static unsigned original_base, copied, cut_page, erases;
static bool cut_after_erase, low_power, corrupt, warn;
static unsigned writes;
static bool dfu_power_low(void) { return low_power; }
static jmp_buf reset;
static inline bool is_sd_existed(void);

static uint32_t word(unsigned addr) {
  uint32_t value;
  memcpy(&value, flash + addr, sizeof(value));
  return value;
}
static void bootloader_util_settings_get(bootloader_settings_t const **ptr) { *ptr = &settings; }
#ifdef DUALBANK_FW
static bool app_copy_pending(bootloader_settings_t const *s) { (void)s; return false; }
static uint32_t dfu_copy_staged_application(uint32_t size, uint16_t crc) {
  (void)size; (void)crc; assert(false); return 1;
}
#endif
static void nrfx_nvmc_page_erase(uint32_t addr) {
  assert(addr >= MBR_SIZE && addr < BOOTLOADER_REGION_START && addr % CODE_PAGE_SIZE == 0);
  ++erases;
  memset(flash + addr, 0xff, CODE_PAGE_SIZE);
  if (addr == cut_page && cut_after_erase) longjmp(reset, 1);
}
static void nrfx_nvmc_words_write(uint32_t addr, const void *data, unsigned words) {
  assert(words && words <= 64);
  memcpy(flash + addr, data, words * 4);
  writes++;
  if (corrupt) flash[addr + words * 4 - 1] ^= 1;
  if (warn) low_power = true;
  if (addr == cut_page) longjmp(reset, 1);
}
typedef struct {
  unsigned command;
  struct { struct { uint32_t *bl_src; unsigned bl_len; } copy_bl; } params;
} sd_mbr_command_t;
static uint32_t sd_mbr_command(sd_mbr_command_t *cmd) {
  assert(cmd->command == SD_MBR_COMMAND_COPY_BL);
  assert(cmd->params.copy_bl.bl_len * 4 == settings.bl_image_size);
  assert(!memcmp(flash + MBR_SIZE, replacement, settings.sd_image_size));
  unsigned address = original_base + settings.sd_image_size;
#ifdef DUALBANK_FW
  if (!settings.sd_image_size) address = DFU_BANK_1_REGION_START;
#endif
  assert((uint8_t *)cmd->params.copy_bl.bl_src == flash + address);
  memcpy(flash + BOOTLOADER_REGION_START, cmd->params.copy_bl.bl_src, settings.bl_image_size);
  ++copied;
  return MBR_RESET;
}
"""


def redirect_flash(source):
    """Map production integer-to-pointer casts into the host flash buffer."""
    return re.sub(r"\(uintptr_t\)(staged_bootloader_address\(settings\)|settings->sd_image_start|\w+)",
                  r"(uintptr_t)(flash + \1)", source)


harness += function(TYPES, "static inline bool is_sd_existed(") + "\n"
harness += function((CRC / "crc16.c").read_text(), "uint16_t crc16_compute(") + "\n"
harness += FLASH[FLASH.index("#define FLASH_CACHE_INVALID_ADDR"):FLASH.index("void flash_nrf5x_invalidate_app_settings")]
harness += redirect_flash(FLASH[FLASH.index("bool flash_nrf5x_write_erased"):FLASH.index("bool flash_nrf5x_matches")]).replace(
    "(void *) page_addr", "(flash + page_addr)")
harness += redirect_flash(BOOT[BOOT.index("static bool bootloader_update_settings_valid("):
                               BOOT.index("uint32_t bootloader_dfu_sd_update_finalize(")])
harness += r"""
static unsigned read_image(const char *path, uint8_t *dst) {
  FILE *file = fopen(path, "rb");
  assert(file);
  unsigned count = fread(dst, 1, sizeof(replacement), file);
  assert(count && feof(file));
  fclose(file);
  return count;
}
static void stage(const char *old, const char *next, unsigned bl_size) {
  memset(flash, 0xff, sizeof(flash));
  read_image(old, flash + MBR_SIZE);
  original_base = DFU_BANK_0_REGION_START;
  assert(original_base == 0x1c000 || original_base == 0x26000 || original_base == 0x27000);
  unsigned size = read_image(next, replacement);
  memcpy(flash + original_base, replacement, size);
  memset(flash + original_base + size, 0xab, bl_size);
  settings = (bootloader_settings_t){
      .bank_0 = BANK_VALID_SD, .bank_1 = BANK_INVALID_APP,
      .bank_0_size = size + bl_size, .sd_image_start = original_base,
      .sd_image_size = size, .bl_image_size = bl_size,
      .bank_0_crc = crc16_compute(flash + original_base, size + bl_size, NULL)};
  bootloader_settings_seal(&settings);
  assert(bootloader_dfu_sd_in_progress());
  copied = erases = cut_page = writes = 0;
}

static void finish(void) {
  assert(bootloader_dfu_sd_in_progress());
  if (settings.bl_image_size) {
    assert(bootloader_dfu_sd_update_continue() == MBR_RESET);
    assert(copied == 1 && flash[BOOTLOADER_REGION_START] == 0xab);
  }
  // First boot of the replacement. The new SD header can point to a
  // different app base, but the old staging address must still be usable.
  assert(bootloader_dfu_sd_in_progress());
  unsigned before = erases;
  assert(bootloader_dfu_sd_update_continue() == NRF_SUCCESS);
  assert(!memcmp(flash + MBR_SIZE, replacement, settings.sd_image_size));
  assert(copied == (settings.bl_image_size != 0));
  if (settings.bl_image_size) assert(erases == before);
}

static void legacy_rejected(void) {
  assert(bootloader_dfu_sd_update_continue() != NRF_SUCCESS);
  assert(dfu_sd_image_swap() != NRF_SUCCESS);
  assert(dfu_bl_image_swap() != NRF_SUCCESS);
  assert(!copied && !erases);
}

static void legacy_combined(const char *s140) {
  stage(s140, s140, DFU_BL_IMAGE_MAX_SIZE);
  if (original_base != 0x26000) return;
  // Raw settings words after 0.9.2 installed a combined SD + BL ZIP on RAK3401.
  const uint32_t record[] = {0xa5, 0xff, 0x2ede8, 0x24de8, 0xa000, 0, 0x26000, UINT32_MAX};
  assert(settings.sd_image_size == record[3] && settings.bank_0_crc != 0);
  memcpy(&settings, record, sizeof(settings));
  memset(flash + BOOTLOADER_REGION_START, 0xab, DFU_BL_IMAGE_MAX_SIZE);
  assert(bootloader_dfu_sd_in_progress());
  assert(bootloader_dfu_sd_update_continue() == NRF_SUCCESS);
  // Matching installed bytes can only finish the pending record, never start a copy.
  assert(dfu_sd_image_swap() != NRF_SUCCESS && dfu_bl_image_swap() != NRF_SUCCESS);
  assert(!copied && !erases);
  const unsigned damaged[] = {
      MBR_SIZE, MBR_SIZE + settings.sd_image_size - 1, BOOTLOADER_REGION_START,
      BOOTLOADER_REGION_START + settings.bl_image_size - 1,
      original_base, original_base + settings.bank_0_size - 1};
  for (unsigned i = 0; i < sizeof(damaged) / sizeof(damaged[0]); ++i) {
    flash[damaged[i]] ^= 1;
    legacy_rejected();
    flash[damaged[i]] ^= 1;
  }
  // Both copies matching is insufficient for a different SoftDevice.
  flash[MBR_SIZE + 0x200c] ^= 1;
  flash[original_base + 0x200c] ^= 1;
  legacy_rejected();
  flash[MBR_SIZE + 0x200c] ^= 1;
  flash[original_base + 0x200c] ^= 1;
  // A staged payload whose actual CRC happens to be zero must not authorize
  // an MBR copy of a different bootloader from this unchecked record.
  uint8_t *tail = flash + original_base + settings.bank_0_size - 2;
  uint16_t crc = crc16_compute(flash + original_base, settings.bank_0_size - 2, NULL);
  tail[0] = crc >> 8;
  tail[1] = (uint8_t)crc;
  assert(crc16_compute(flash + original_base, settings.bank_0_size, NULL) == 0);
  legacy_rejected();
  tail[0] = tail[1] = 0xab;
  settings.bank_0_size -= 4;
  settings.bl_image_size -= 4;
  legacy_rejected();
  memcpy(&settings, record, sizeof(settings));
  settings.sd_image_size -= 4;
  settings.bank_0_size -= 4;
  memset(flash + original_base + settings.sd_image_size, 0xab, DFU_BL_IMAGE_MAX_SIZE);
  legacy_rejected();
  memcpy(&settings, record, sizeof(settings));
  memcpy(flash + original_base, replacement, settings.sd_image_size);
  settings.sd_image_start += CODE_PAGE_SIZE;
  legacy_rejected();
  memcpy(&settings, record, sizeof(settings));
  settings.format_version = 1;
  legacy_rejected();
  bootloader_settings_seal(&settings);
  // Even fully matching images require the declared CRC on a sealed record.
  assert(bootloader_dfu_sd_update_continue() == NRF_ERROR_INVALID_DATA);
  assert(!copied && !erases);
}

int main(int argc, char **argv) {
  assert(argc == 3);
  legacy_combined(argv[1]);
  // Stop on a failed chunk without passing an incomplete image to the MBR.
  for (unsigned fault = 0; fault < 2; ++fault) {
    stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
    flash[MBR_SIZE + 16] = replacement[16] ^ 1;
    warn = fault == 0;
    corrupt = !warn;
    assert(bootloader_dfu_sd_update_continue() == NRF_ERROR_INTERNAL);
    assert(!copied && writes == 1 && erases == 1);
    low_power = warn = corrupt = false;
    flash_nrf5x_discard();
    finish();
  }
  stage(argv[1], argv[1], DFU_BL_IMAGE_MAX_SIZE);
  low_power = true;
  assert(bootloader_dfu_sd_update_continue() == NRF_ERROR_INTERNAL);
  assert(!copied && !writes && !erases);
  low_power = false;
  finish();
  stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
  finish();
  unsigned last = MBR_SIZE + ((settings.sd_image_size - 1) & ~(CODE_PAGE_SIZE - 1u));
  const unsigned pages[] = {MBR_SIZE, 0x3000, 0x14000, last};
  for (unsigned p = 0; p < sizeof(pages) / sizeof(pages[0]); ++p) {
    for (unsigned partial = 0; partial < 2; ++partial) {
      stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
      cut_page = pages[p];
      cut_after_erase = !partial;
      // Force a write even on a same-version reinstall.
      if (cut_page < original_base && flash[cut_page + 16] == replacement[cut_page - MBR_SIZE + 16])
        flash[cut_page + 16] ^= 1;
      if (!setjmp(reset)) {
        bootloader_dfu_sd_update_continue();
        assert(false);
      }
      assert(!copied && bootloader_dfu_sd_in_progress());
      flash_nrf5x_discard();
      cut_page = 0;
      finish();
    }
  }
  stage(argv[1], argv[1], 0);
  memset(flash + 0x3000, 0xff, CODE_PAGE_SIZE);
  assert(!is_sd_existed());
  finish();
  stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
  settings.record_crc = settings.record_crc_inv = UINT16_MAX;
  memset(flash + 0x3000, 0xff, CODE_PAGE_SIZE);
  finish();
  stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
  memset(flash + 0x3008, 0xff, 4);
  assert(!is_sd_existed());
  finish();
  stage(argv[1], argv[2], DFU_BL_IMAGE_MAX_SIZE);
  flash[original_base + settings.sd_image_size] ^= 1;
  assert(bootloader_dfu_sd_update_continue() == NRF_ERROR_INVALID_DATA);
  assert(!copied && !erases);
  settings.record_crc ^= 1;
  assert(!bootloader_dfu_sd_in_progress());
  const unsigned bad_starts[] = {0, 0x1001, 0x2000, 0xf3000, 0xf4000, 0xfffff000};
  for (unsigned i = 0; i < sizeof(bad_starts) / sizeof(bad_starts[0]); ++i) {
    settings.sd_image_start = bad_starts[i];
    bootloader_settings_seal(&settings);
    assert(!bootloader_dfu_sd_in_progress());
    assert(bootloader_dfu_sd_update_continue() != NRF_SUCCESS);
    assert(!copied && !erases);
  }
  // BL-only updates can switch between single and dual banking. Check
  // that either source is recognized after the MBR has installed it.
  stage(argv[1], argv[1], 0);
  settings = (bootloader_settings_t){.bank_0 = BANK_INVALID_APP, .bank_1 = BANK_VALID_BOOT,
                                     .bl_image_size = DFU_BL_IMAGE_MAX_SIZE};
  bootloader_settings_seal(&settings);
  memset(flash + BOOTLOADER_REGION_START, 0xcc, DFU_BL_IMAGE_MAX_SIZE);
  memset(flash + DFU_BANK_0_REGION_START, 0xab, DFU_BL_IMAGE_MAX_SIZE);
  memset(flash + DFU_BANK_1_REGION_START, 0xab, DFU_BL_IMAGE_MAX_SIZE);
  finish();
  flash[DFU_BANK_0_REGION_START] = 0;
  assert(dfu_bl_image_validate() == NRF_SUCCESS);
  flash[DFU_BANK_0_REGION_START] = 0xab;
  flash[DFU_BANK_1_REGION_START] = 0;
  assert(dfu_bl_image_validate() == NRF_SUCCESS);
  return 0;
}
"""

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--s113", type=Path, help="also simulate same-family S113 7.2.0 activation from this HEX")
args = parser.parse_args()
with tempfile.TemporaryDirectory() as directory:
    temp = Path(directory)
    for version in ("6.1.1", "7.3.0"):
        image = IntelHex(str(next((ROOT / "lib/softdevice" / f"s140_nrf52_{version}").glob("*.hex"))))
        image.tobinfile(str(temp / version), start=0x1000, end=image.maxaddr())
    if args.s113:
        image = IntelHex(str(args.s113))
        if (image.tobinstr(start=0x3008, size=6) != bytes.fromhex("00c001000201") or
                image.tobinstr(start=0x3010, size=4) != bytes.fromhex("71000000")):
            parser.error("expected Nordic S113 7.2.0")
        image.tobinfile(str(temp / "s113"), start=0x1000, end=image.maxaddr())
    binary = temp / ("activate.exe" if os.name == "nt" else "activate")
    for flags in ([], ["-DDUALBANK_FW"]):
        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", *flags, "-I" + str(ROOT / "src"), "-I" + str(CORE), "-I" + str(CRC),
                        str(ROOT / "src/bootloader_settings_guard.c"), "-x", "c", "-", "-o", str(binary)],
                       input=harness, text=True, check=True)
        for old, new in (("6.1.1", "6.1.1"), ("6.1.1", "7.3.0"), ("7.3.0", "6.1.1")):
            subprocess.run([binary, temp / old, temp / new], check=True)
        if args.s113 and not flags:
            subprocess.run([binary, temp / "s113", temp / "s113"], check=True)
            print("PASS S113 single-bank activation and interrupted copy")

print("SoftDevice activation and interrupted SD + BL migration checks passed")
