"""Run the production application-write policy against existing nRF52 layouts."""
import os
from pathlib import Path
import subprocess
import tempfile

from legacy_dfu_bounds_test import DFU_ROOT, function_source


def main():
    limit = function_source((DFU_ROOT / "bootloader.c").read_text(), "uint32_t bootloader_app_write_limit(")
    harness = r'''
#include <assert.h>
#include <stdint.h>
#define BOOTLOADER_REGION_START 0xf4000u
#define DFU_APP_DATA_RESERVED 0u
'''
    cases = r'''
int main(void) {
    // Capacity must depend only on the flash layout, without reading the
    // previous app, its settings, or the contents of ExtraFS.
    assert(bootloader_app_write_limit(0x26000u) - 0x26000u == 824u * 1024u);
    assert(bootloader_app_write_limit(0x27000u) - 0x27000u == 820u * 1024u);
    assert(bootloader_app_write_limit(0xf4000u) == 0xf4000u);
    assert(bootloader_app_write_limit(0xf5000u) == 0xf5000u);
}
'''
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "limits"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-DNRF52840_XXAA",
                        "-x", "c", "-", "-o", str(exe)],
                       input=harness + limit + cases, text=True, check=True)
        subprocess.run([exe], check=True)
    print("nRF52840 writable application bounds PASS")


if __name__ == "__main__":
    main()
