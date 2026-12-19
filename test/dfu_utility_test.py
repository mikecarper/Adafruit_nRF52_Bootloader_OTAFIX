"""Exercise the real bootloader filter without shipping destructive binaries."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from ble_recovery_test import CORE, ROOT, function


class UtilityTest(unittest.TestCase):
    def test_known_payloads_and_same_size_applications(self):
        # Zero-filled test vectors with a four-byte suffix chosen to give
        # each published utility's full payload CRC32. Never flash these.
        source = r'''
#include <assert.h>
#include <string.h>
#include "dfu_utility.h"

static uint8_t image[72448];
static void check(uint32_t size, uint32_t suffix) {
  memset(image, 0, sizeof(image));
  assert(!dfu_is_utility(image, size));
  for (unsigned i = 0; i < 4; i++) image[size - 4 + i] = suffix >> (8 * i);
  assert(dfu_is_utility(image, size));
  assert(!dfu_is_utility(image, size - 1));
  image[0] ^= 1;
  assert(!dfu_is_utility(image, size));
}
int main(void) {
  check(59744, 0xd52341ee);
  check(59744, 0xbe36b5b9);
  // FLASH_ERASE_nrf52_softdevice_v6.uf2 and v7.uf2 have different
  // application payloads from their ZIP counterparts.
  check(59904, 0x3aee3923);
  check(59904, 0x01c7b9ec);
  check(66032, 0x36e1c95f);
  check(66064, 0x76375f9d);
  check(65920, 0xa60bc684);
  check(72448, 0xd3a7407c);
  check(70520, 0xb0d5c809);
  assert(!dfu_is_utility(NULL, 0));
  assert(!dfu_is_utility(NULL, UINT32_MAX));
  assert(!dfu_is_utility(NULL, 710296));
}
'''
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / ("utility.exe" if os.name == "nt" else "utility")
            subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Werror",
                            "-I", str(Path(__file__).resolve().parents[1] / "src"),
                            "-x", "c", "-", "-o", str(exe)], input=source, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_image_report(self):
        """Read actual v1 reports with the production app and staging checks."""
        crc = ROOT / "lib/sdk/components/libraries/crc16"
        boot = (CORE / "bootloader.c").read_text()
        source = r'''
#include <assert.h>
#include <string.h>
#include "bootloader_settings_guard.h"
#include "dfu_utility.h"
#define DFU_BANK_0_REGION_START 0x26000u
#define MOTA_APP_BASE DFU_BANK_0_REGION_START
#include "bootloader_tail.h"
static uint32_t seal_word = UINT32_MAX;
#define MCTAIL_SEAL (&seal_word)
static bool power_low;
static bool dfu_power_low(void) { return power_low; }
static void flash_nrf5x_write_erased(uintptr_t address, void *value, unsigned size) {
  assert(address == (uintptr_t)MCTAIL_SEAL && size == 4 && seal_word == UINT32_MAX);
  memcpy(&seal_word, value, size);
}
#define SOFTDEVICE_REGION_START 0x1000u
#define BOOTLOADER_REGION_START 0xf4000u
#define DFU_APP_DATA_RESERVED 0u
#define DFU_BL_IMAGE_MAX_SIZE 0xa000u
#define CODE_PAGE_SIZE 4096u
#define DFU_MAGIC_RUN_UTILITY 1
static struct { struct { unsigned RAM; } INFO; } ficr = {{256}};
static struct { unsigned GPREGRET; } power;
#define NRF_FICR (&ficr)
#define NRF_POWER (&power)
static _Alignas(4) uint8_t flash[BOOTLOADER_REGION_START];
static bootloader_settings_t bank;
static bool busy;
static uint8_t dfu_boot_context[] = {0xc2, 0x40};
static bool bootloader_dfu_control_idle(void) { return !busy; }
static void bootloader_util_settings_get(bootloader_settings_t const **s) { *s = &bank; }
'''
        source += function((crc / "crc16.c").read_text(), "uint16_t crc16_compute(")
        # Redirect the target's flash pointer casts into host memory.
        source += function(boot, "bool bootloader_app_is_utility(").replace(
            "(uint8_t const *)DFU_BANK_0_REGION_START", "flash + DFU_BANK_0_REGION_START")
        source += function(boot, "bool bootloader_app_is_valid(").replace(
            "(uint32_t*)app_addr", "(uint32_t*)(flash + app_addr)").replace(
            "(uint32_t*)(app_addr + 4)", "(uint32_t*)(flash + app_addr + 4)").replace(
            "(uint8_t*) app_addr", "flash + app_addr").replace(
            "(const uint8_t *)app_addr", "flash + app_addr")
        source += function(boot, "uint32_t bootloader_app_size(").replace(
            "(const uint8_t *)base", "flash + base")
        source += function(boot, "void bootloader_seal_tail(").replace(
            "(const uint8_t *)DFU_BANK_0_REGION_START", "flash + DFU_BANK_0_REGION_START").replace(
            "(uintptr_t)app + n", "DFU_BANK_0_REGION_START + n").replace(
            "(uint32_t)MCTAIL_SEAL", "(uintptr_t)MCTAIL_SEAL")
        source += function(boot, "static bool bootloader_update_settings_valid(")
        source += function(boot, "void bootloader_dfu_image_info(").replace(
            "(uint8_t const *)(uintptr_t)base", "flash + base")
        source += r'''
static void check(unsigned flags, unsigned size, unsigned crc) {
  uint8_t report[14];
  memset(report, 0xcc, sizeof(report));
  uint32_t expected[] = {1 | flags << 8 | (busy ? 0 : 0x40c20000u), size, crc};
  bootloader_dfu_image_info(report + 1);
  assert(!memcmp(report + 1, expected, 12));
  assert(report[0] == 0xcc && report[13] == 0xcc);
}
int main(void) {
  uint8_t *app = flash + DFU_BANK_0_REGION_START;
  uint32_t vectors[] = {0x20010000, 0x26009, 0xbff0eb04};
  memcpy(app, vectors, sizeof(vectors));
  memset(&bank, 0xff, sizeof(bank));
  check(1, 0, 0); // Debugger-loaded app with no recorded length.
  bank = (bootloader_settings_t){.bank_0=BANK_VALID_APP, .bank_0_size=sizeof(vectors),
      .bank_0_crc=crc16_compute(app, sizeof(vectors), NULL)};
  bootloader_settings_seal(&bank);
  check(9, 12, 0xaa603e81);
  busy = true;
  check(0, 0, 0);
  busy = false;
  app[11] ^= 1;
  check(8, 12, 0xdd670e17); // Report actual bytes even on a CRC mismatch.
  app[11] ^= 1;
  bank.record_crc ^= 1;
  check(0, 0, 0);

  // Synthetic utility with valid vectors and a matching erase fingerprint.
  uint32_t suffix = 0xa73b65b8;
  memcpy(app + 59740, &suffix, 4);
  bank.bank_0_size = 59744;
  bank.bank_0_crc = crc16_compute(app, bank.bank_0_size, NULL);
  bootloader_settings_seal(&bank);
  check(10, 59744, 0x835a3c32);
  bank.bank_0_size = UINT32_MAX;
  bootloader_settings_seal(&bank);
  check(0, 0, 0);
  bank.bank_0_size = MOTA_NRF52_EXTRAFS_START - DFU_BANK_0_REGION_START + 4;
  bootloader_settings_seal(&bank);
  check(0, 0, 0);

  // A full application must still boot and report its complete fingerprint.
  bank.bank_0_size = BOOTLOADER_REGION_START - DFU_BANK_0_REGION_START;
  bank.bank_0_crc = crc16_compute(app, bank.bank_0_size, NULL);
  bootloader_settings_seal(&bank);
  assert(bootloader_app_is_valid());
  check(9, bank.bank_0_size, otafix_crc32_update(0, app, bank.bank_0_size));
  bank.bank_0_size += 4;
  bootloader_settings_seal(&bank);
  assert(!bootloader_app_is_valid());
  check(0, 0, 0);

  // Combined DFU: no mutation until normal validation, then exactly one
  // word makes update-only space disposable. Every torn write falls back.
  const uint32_t total = 65536, prefix = total - MCTAIL_BYTES;
  memset(app, 0xff, total);
  memcpy(app, vectors, sizeof(vectors));
  bank = (bootloader_settings_t){.bank_0=BANK_VALID_APP, .bank_0_size=total};
  bank.bank_0_crc = crc16_compute(app, total, NULL);
  bootloader_settings_seal(&bank);
  assert(bootloader_app_is_valid());
  bootloader_seal_tail();
  assert(seal_word == UINT32_MAX); // untagged
  memcpy(app + prefix - 88, "MCTail18", 8);
  memcpy(app + prefix - 56, "EndF", 4);
  uint32_t len = prefix - 56;
  memcpy(app + prefix - 52, &len, 4);
  assert(!bootloader_app_is_valid()); // old whole-image CRC
  bank.bank_0_crc = crc16_compute(app, total, NULL);
  bootloader_settings_seal(&bank);
  assert(bootloader_app_is_valid());
  assert(bootloader_app_size(total) == total);
  power_low = true;
  bootloader_seal_tail();
  assert(seal_word == UINT32_MAX);
  power_low = false;
  bootloader_seal_tail();
  const uint32_t committed = seal_word;
  assert(committed == mctail_seal(crc16_compute(app, prefix, NULL)));
  assert(bootloader_app_is_valid());
  assert(bootloader_app_size(total) == prefix);
  const uint32_t permanent_crc = otafix_crc32_update(0, app, prefix);
  check(9, prefix, permanent_crc);
  for (unsigned bit=0; bit<32; ++bit) {
    seal_word = committed | (1u << bit);
    if (seal_word == committed) continue;
    assert(bootloader_app_is_valid());
    assert(bootloader_app_size(total) == total);
    app[prefix] ^= 1;
    assert(!bootloader_app_is_valid());
    app[prefix] ^= 1;
  }
  seal_word = committed;
  memset(app + prefix, 0x55, MCTAIL_BYTES);
  assert(bootloader_app_is_valid());
  assert(bootloader_app_size(total) == prefix);
  check(9, prefix, permanent_crc);
  app[127] ^= 1;
  assert(!bootloader_app_is_valid());
  assert(bootloader_app_size(total) == total);
  app[127] ^= 1;
  app[prefix-88] ^= 1;
  assert(!bootloader_app_is_valid());
  assert(bootloader_app_size(total) == total);
  seal_word = UINT32_MAX;
  assert(bootloader_app_size(total) == total);
  assert(!mctail_prefix(app, 0) && !mctail_prefix(app, total-1));

  // The live SoftDevice can have moved. Use only the recorded staging area.
  bank = (bootloader_settings_t){.bank_0=BANK_VALID_SD, .bank_1=BANK_INVALID_APP,
      .sd_image_start=0x27000, .sd_image_size=8, .bl_image_size=4, .bank_0_size=12};
  memcpy(flash + bank.sd_image_start, "123456789ABC", 12);
  bootloader_settings_seal(&bank);
  check(12, 12, 0x2b17826e);
  bank.sd_image_start = UINT32_MAX;
  bootloader_settings_seal(&bank);
  check(4, 0, 0);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / ("diag.exe" if os.name == "nt" else "diag")
            subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Werror",
                            "-DNRF52840_XXAA", "-include", "ota_layout.h",
                            "-I", str(ROOT / "src"), "-I", str(CORE), "-I", str(crc),
                            str(ROOT / "src/bootloader_settings_guard.c"), "-x", "c", "-", "-o", str(exe)],
                           input=source, text=True, check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
