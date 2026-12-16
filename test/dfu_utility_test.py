"""Exercise the real bootloader filter without shipping destructive binaries."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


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


if __name__ == "__main__":
    unittest.main()
