"""Exercise the field loader's Legacy DFU and UF2 entry points on the host."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from gp37_boards import BOARDS


HERE = Path(__file__).resolve().parent
HOST = ["-std=c11", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter"]
COMMON = [
    "-DNRF52840_XXAA", "-DMOTA_GP37_FIELD=1", "-DMOTA_PREAPP_PAGES=37",
    "-DMOTA_RESIDENT_ZEPHYR_SHA=1", "-DMOTA_RESIDENT_ZEPHYR_FILE_SHA=1",
    "-DMOTA_RESIDENT_BRIDGE=1", "-DMOTA_APP_BASE=0x26000",
    "-DMOTA_RAM_ARENA_SIZE=65536", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE",
]
SDK = "../lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include"
LEGACY = [
    "-Wno-implicit-function-declaration", "-Wno-pointer-to-int-cast", "-Wno-unused-variable",
    "-DDFU_IMAGE_POLICY_HOST_TEST", "-DS140", "-DSVCALL_AS_NORMAL_FUNCTION",
    "-DDFU_APP_DATA_RESERVED=0xA000", "-DMOTA_SOFTDEVICE_FAMILY=140",
    "-DMOTA_SOFTDEVICE_FWID=0x00B6", "-DSDK_COMMON_H__", "-DCRC16_ENABLED=1",
    "-include", "nordic_common.h", "-Wno-expansion-to-defined",
    "-I../src", "-I../src/boards", "-I../lib/sdk11/components/libraries/bootloader_dfu",
    "-I../lib/sdk/components/libraries/util", "-I../lib/sdk/components/libraries/crc16",
    "-I../lib/nrfx/mdk", "-I../src/cmsis/include", "-I" + SDK, "-I" + SDK + "/nrf52",
    "dfu_image_policy_test.c", "../src/dfu_image_policy.c", "../src/usb/uf2/bootloader_image.c",
    "../src/dfu_init.c", "../lib/sdk/components/libraries/crc16/crc16.c",
]
UF2 = [
    "-include", "ota_preapp.h",
    "-Wno-int-to-pointer-cast", "-Iuf2_stubs", "-I.", "-I../src", "-I../src/usb/uf2",
    "uf2_volume_test.c",
]


def main():
    cc = shlex.split(os.environ.get("CC", "cc")) + HOST
    with tempfile.TemporaryDirectory() as directory:
        binary = Path(directory) / "test"
        for profile in BOARDS.values():
            extra = [f"-DMOTA_RESIDENT_BUILD_BOARD={profile.target}", *profile.flags]
            legacy = [f'-DDEVICE_NAME="{profile.name}"', f"-I../src/boards/{profile.directory}", *LEGACY]
            for flags in (legacy, UF2):
                subprocess.run([*cc, *COMMON, *extra, *flags, "-o", binary], cwd=HERE, check=True)
                subprocess.run([binary], cwd=HERE, check=True)
        # Run the same staging code with the standard SD06 flash layout.
        sd06 = [
            "-DNRF52840_XXAA", "-DMOTA_APP_BASE=0x26000", "-DMOTA_SOFTDEVICE_FAMILY=140",
            "-DMOTA_SOFTDEVICE_FWID=0x00B6", "-DMOTA_PACK_TARGET=0x5A340120",
            "-DMOTA_RAM_ARENA_SIZE=65536", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE",
            "-DMOTA_RAK_AUTO_STORE", "-include", "ota_standard_pack.h",
        ]
        subprocess.run([*cc, *sd06, *UF2, "-o", binary], cwd=HERE, check=True)
        subprocess.run([binary], cwd=HERE, check=True)


if __name__ == "__main__":
    main()
