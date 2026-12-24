#!/usr/bin/env python3
"""Exercise both resident directions with a fixture or a locally signed lab pack."""

import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from intelhex import IntelHex


ROOT = Path(__file__).resolve().parents[1]


def sha(data):
    return hashlib.sha256(data).digest()


def synthetic_pack(directory, board):
    # Only exercise loader policy and fault handling here. Production lab
    # packages must have been independently signed and verified before pinning.
    original = (ROOT / "test/vectors/base.img").read_bytes()
    # Exercise the exact app ceiling, including the 56-byte EndF trailer.
    body = original[:-56].ljust(696 * 1024 - 56, b"\xff")
    app = body + b"EndF" + struct.pack("<I", len(body)) + sha(body)[:8] + original[-40:]
    (directory / "app.bin").write_bytes(app)
    sd = IntelHex(str(ROOT / "lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex"))
    zephyr = bytearray((index ^ (index >> 8)) & 255 for index in range(53248))
    struct.pack_into("<II", zephyr, 0, 0x20010000, 0x1041)
    pins = {"APP": sha(app)}
    for name, identifier, image in [
        ("S140", 2, sd.tobinstr(start=0x1000, size=151552)),
        ("ZEPHYR", 1, zephyr),
    ]:
        header = bytearray(205 + 4 * (len(image) // 1024))
        struct.pack_into("<4sIBBBIIIIB", header, 0, b"mOTA", len(header) + len(image) + 5,
                         2, 3, 0x12, board | identifier, 1, len(image), len(image), 10)
        header[32:64] = sha(image)
        header[105:201] = bytes(range(96))  # Test-only signer and signature fields.
        container = header + image + b"vk496"
        (directory / (name.lower() + ".mota")).write_bytes(container)
        pins[name] = sha(image)
        pins[name + "_FILE"] = sha(container)
    with (directory / "resident.h").open("w", encoding="ascii") as config:
        print("#define MOTA_RESIDENT_BOARD", hex(board), file=config)
        print("#define MOTA_RESIDENT_PREAPP_PAGES 24u", file=config)
        print("#define MOTA_RESIDENT_APP_SIZE", len(app), file=config)
        for name, digest in pins.items():
            print("#define MOTA_RESIDENT_" + name + "_SHA", "{" + ",".join(map(str, digest)) + "}", file=config)


def run(pack, build, board):
    pid, name = ("0x0029", "3401_DFU") if board == 0x5A340100 else ("0x0071", "T096_DFU")
    flags = [
        os.environ.get("CC", "cc"), "-O2", "-std=c11", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", "-DMOTA_PREAPP_PAGES=24",
        "-DOTA_DELTA_HOST_TEST", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536",
        "-DUSB_DESC_VID=0x239A", f"-DUSB_DESC_UF2_PID={pid}", f'-DDEVICE_NAME="{name}"',
        "-I", "src", "-I", "src/detools", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-DMOTA_RESIDENT_BRIDGE=1", "-DMOTA_RESIDENT_BUILD_BOARD=" + hex(board),
        "-include", str(pack / "resident.h"), "src/usb/uf2/bootloader_image.c", "src/sha256.c",
    ]
    # A pin for a one-byte-larger app must fail even if signed correctly.
    oversized = build / "oversized.h"
    oversized.write_text("#undef MOTA_RESIDENT_APP_SIZE\n#define MOTA_RESIDENT_APP_SIZE 712705u\n",
                         encoding="ascii")
    reject = subprocess.run(flags + ["-include", str(oversized), "-fsyntax-only",
                                     "test/resident_bridge_test.c"],
                            cwd=ROOT, capture_output=True, text=True)
    if not reject.returncode or "exceeds the 696 KiB limit" not in reject.stderr:
        raise AssertionError("oversized app pin did not trigger the resident size guard")
    for name, sources, arguments in [
        ("roundtrip", ["test/resident_bridge_test.c"], [pack / f for f in ("app.bin", "s140.mota", "zephyr.mota")]),
        ("readback", ["test/readback_test.c", "src/detools/detools.c"], []),
    ]:
        binary = build / name
        subprocess.run(flags + sources + ["-o", binary], check=True, cwd=ROOT)
        subprocess.run([binary] + arguments, check=True, cwd=ROOT / "test")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, help="Directory containing app.bin, s140.mota, zephyr.mota, resident.h")
    parser.add_argument("--board", choices=("rak3401", "t096"), default="rak3401")
    args = parser.parse_args()
    target = 0x5A340100 if args.board == "rak3401" else 0x5A009600
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        if not args.pack:
            synthetic_pack(root, target)
        run(args.pack.resolve() if args.pack else root, root, target)
