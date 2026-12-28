#!/usr/bin/env python3
"""Exercise an SD04, SD05 or standard SD06 loader with local S140 and lab deltas."""

import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from intelhex import IntelHex

from gp37_boards import BOARDS

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", choices=("rak3401", "t096"), required=True)
    parser.add_argument("--pack", type=Path, required=True, help="package_resident.py --gp37 --local-pack output")
    parser.add_argument("--standard", action="store_true", help="use SD06 with --pack pointing at capacity_fixture output")
    parser.add_argument("--delta", type=Path, required=True, action="append",
                        help="Delta for the same two apps. Repeat for additional cases.")
    args = parser.parse_args()
    profile = BOARDS[args.board]
    pack = args.pack.resolve()
    path = ROOT / "lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex"
    stack = IntelHex(str(path)).tobinstr(start=0x1000, end=0x25fff)
    if hashlib.sha256(stack).hexdigest() != "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695":
        raise ValueError("wrong S140 6.1.1 image")
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / "check"
        raw = Path(directory) / "s140"
        raw.write_bytes(stack)
        subprocess.run([
            os.environ.get("CC", "cc"), "-O2", "-std=c11", "-Wall", "-Wextra", "-Wno-unused-parameter",
            "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", "-DMOTA_PREAPP_PAGES=37", "-DOTA_DELTA_HOST_TEST",
            "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536", "-DUSB_DESC_VID=0x239A",
            f"-DUSB_DESC_UF2_PID={profile.pid}", f'-DDEVICE_NAME="{profile.name}"', "-Isrc", "-Isrc/detools",
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-DMOTA_RESIDENT_BRIDGE=1",
            f"-DMOTA_RESIDENT_BUILD_BOARD={profile.target}", "-DMOTA_GP37_FIELD=1", *profile.flags,
            "-include", "src/ota_standard_pack.h" if args.standard else pack / "resident.h", "src/usb/uf2/bootloader_image.c", "src/sha256.c",
            "src/packed_upkr.c", "src/detools/detools.c", "test/s140_pack_test.c", "-o", output,
        ], cwd=ROOT, check=True)
        # Each simulated boot needs fresh loader globals, including the retained handoff state.
        for delta in args.delta:
            subprocess.run([output, raw, pack / ("app1.bin" if args.standard else "app.bin"),
                            delta.resolve(), pack / "app2.bin"], check=True)


if __name__ == "__main__":
    main()
