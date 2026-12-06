"""Run the production application-write policy against existing nRF52 layouts."""
import os
from pathlib import Path
import subprocess
import tempfile

from legacy_dfu_bounds_test import DFU_ROOT, ROOT, function_source


def main():
    limit = function_source((DFU_ROOT / "bootloader.c").read_text(), "uint32_t bootloader_app_write_limit(")
    harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "ota_layout.h"
#define BOOTLOADER_REGION_START 0xf4000u
#define DFU_APP_DATA_RESERVED 0xa000u
#define CODE_PAGE_SIZE 4096u
#define BANK_VALID_APP 1u
typedef struct { uint32_t bank_0, bank_0_size; } bootloader_settings_t;
static bootloader_settings_t bank;
static bool valid;
static uint8_t flash[MOTA_NRF52_APP_END];
static bool bootloader_app_is_valid(void) { return valid; }
static void bootloader_util_settings_get(const bootloader_settings_t **s) { *s = &bank; }
static bool bootloader_flash_is_erased(uint32_t p, uint32_t end) {
    assert(p <= end && end <= sizeof(flash));
    while (p < end) if (flash[p++] != 0xff) return false;
    return true;
}
'''
    cases = r'''
int main(void) {
    uint32_t const base = 0x27000, small = MOTA_NRF52_EXTRAFS_START;
    uint32_t const full = BOOTLOADER_REGION_START - DFU_APP_DATA_RESERVED;
    memset(flash, 0xff, sizeof(flash));
    assert(bootloader_app_write_limit(base) == full);
    flash[sizeof(flash) - 1] = 0;
    assert(bootloader_app_write_limit(base) == small); // erased vector, surviving data
    flash[base] = 0;
    flash[sizeof(flash) - 1] = 0xff;
    bank = (bootloader_settings_t){BANK_VALID_APP, 0x90000};
    valid = true;
    assert(bootloader_app_write_limit(base) == small); // even unformatted ExtraFS
    bank.bank_0_size = small - base + 256;
    valid = false;
    assert(bootloader_app_write_limit(base) == small); // stale/torn old geometry
    valid = true;
    assert(bootloader_app_write_limit(base) == full);
    flash[sizeof(flash) - 1] = 0;
    assert(bootloader_app_write_limit(base) == small + CODE_PAGE_SIZE);
}
'''
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "limits"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-DNRF52840_XXAA",
                        "-I", str(ROOT / "src"), "-x", "c", "-", "-o", str(exe)],
                       input=harness + limit + cases, text=True, check=True)
        subprocess.run([exe], check=True)
    print("nRF52840 writable application bounds PASS")


if __name__ == "__main__":
    main()
