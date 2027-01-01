#!/usr/bin/env python3
"""Exercise an SD04, SD05 or standard SD06 loader with local S140 and lab deltas."""

import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from intelhex import IntelHex

from gp37_boards import BOARDS, Profile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", choices=("rak3401", "t096", "t1000"), required=True)
    parser.add_argument("--pack", type=Path, required=True, help="package_resident.py --gp37 --local-pack output")
    parser.add_argument("--standard", action="store_true", help="use SD06 with --pack pointing at capacity_fixture output")
    parser.add_argument("--delta", type=Path, required=True, action="append",
                        help="Delta for the same two apps. Repeat for additional cases.")
    args = parser.parse_args()
    profile = (Profile(0x0057, "T1KE_DFU", 0x5A100010, "t1000_e") if args.board == "t1000" else BOARDS[args.board])
    if args.board == "t1000" and not args.standard:
        parser.error("S140 7.3.0 requires SD06")
    vid, pages = (0x2886, 38) if args.board == "t1000" else (0x239A, 37)
    exercise(profile, vid, pages, args.pack.resolve(), args.delta, standard=args.standard)


def exercise(profile, vid, pages, pack, deltas, *, standard, compress=False, applications=()):
    target = profile.target + 16
    if pages == 38:
        version, base, fwid = "7.3.0", 0x27000, 0x123
        digest = "52102c1f530069395431dab626cf618310dd54ce579b8bf25aba1908526afd0b"
    elif pages == 37:
        version, base, fwid = "6.1.1", 0x26000, 0xB6
        digest = "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695"
    else:
        raise ValueError(f"unexpected S140 page count {pages}")
    path = ROOT / f"lib/softdevice/s140_nrf52_{version}/s140_nrf52_{version}_softdevice.hex"
    stack = IntelHex(str(path)).tobinstr(start=0x1000, end=base - 1)
    if hashlib.sha256(stack).hexdigest() != digest:
        raise ValueError(f"wrong S140 {version} image")
    definitions = ([f"-DMOTA_PACK_TARGET={target}", f"-DMOTA_SOFTDEVICE_FWID={fwid}",
                    f"-DMOTA_NRF52_APP_BASE={base}"] if standard else
                   ["-DMOTA_PREAPP_PAGES=37", f"-DMOTA_RESIDENT_BUILD_BOARD={profile.target}"])
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / "check"
        raw = Path(directory) / "s140"
        raw.write_bytes(stack)
        subprocess.run([
            os.environ.get("CC", "cc"), "-O2", "-std=c11", "-Wall", "-Wextra", "-Wno-unused-parameter",
            "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", *definitions, "-DOTA_DELTA_HOST_TEST",
            "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536", f"-DUSB_DESC_VID={vid}",
            f"-DUSB_DESC_UF2_PID={profile.pid}", f'-DDEVICE_NAME="{profile.name}"', "-Isrc", "-Isrc/detools",
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-DMOTA_RESIDENT_BRIDGE=1",
            "-DMOTA_GP37_FIELD=1", *profile.flags,
            "-include", "src/ota_standard_pack.h" if standard else pack / "resident.h", "src/usb/uf2/bootloader_image.c", "src/sha256.c",
            "src/packed_upkr.c", "src/detools/detools.c", "test/s140_pack_test.c", "-o", output,
        ], cwd=ROOT, check=True)
        # Each simulated boot needs fresh loader globals, including the retained handoff state.
        for app in applications:
            subprocess.run([output, raw, app, "--application", str(app.stat().st_size)], check=True)
        for delta in deltas:
            subprocess.run([output, raw, pack / ("app1.bin" if standard else "app.bin"),
                            delta.resolve(), pack / "app2.bin", *(["--compress"] if compress else [])],
                           check=True)


if __name__ == "__main__":
    main()
