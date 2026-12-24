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
    # Same length, different build. Length alone must not pick the first pin.
    body2 = body[:-1] + b"\x01"
    app2 = body2 + b"EndF" + struct.pack("<I", len(body2)) + sha(body2)[:8] + original[-40:]
    (directory / "app2.bin").write_bytes(app2)
    sd = IntelHex(str(ROOT / "lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_softdevice.hex"))
    zephyr = bytearray((index ^ (index >> 8)) & 255 for index in range(53248))
    struct.pack_into("<II", zephyr, 0, 0x20010000, 0x1041)
    pins = {"APP": sha(app), "APP2": sha(app2)}
    for name, identifier, image in [
        ("S140", 2, sd.tobinstr(start=0x1000, size=151552)),
        ("ZEPHYR", 1, zephyr),
    ]:
        if name == "ZEPHYR" and board & 0x10:
            continue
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
        print("#define MOTA_RESIDENT_PREAPP_PAGES", 37 if board & 0x10 else 24, file=config)
        print("#define MOTA_RESIDENT_APP_SIZE", len(app), file=config)
        print("#define MOTA_RESIDENT_APP2_SIZE", len(app2), file=config)
        for name, digest in pins.items():
            print("#define MOTA_RESIDENT_" + name + "_SHA", "{" + ",".join(map(str, digest)) + "}", file=config)


def run(pack, build, board, app_delta, reverse, pages):
    pid, name = ("0x0029", "3401_DFU") if board in (0x5A340100, 0x5A340110) else ("0x0071", "T096_DFU")
    flags = [
        os.environ.get("CC", "cc"), "-O2", "-std=c11", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", f"-DMOTA_PREAPP_PAGES={pages}",
        "-DOTA_DELTA_HOST_TEST", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536",
        "-DUSB_DESC_VID=0x239A", f"-DUSB_DESC_UF2_PID={pid}", f'-DDEVICE_NAME="{name}"',
        "-I", "src", "-I", "src/detools", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-DMOTA_RESIDENT_BRIDGE=1", "-DMOTA_RESIDENT_BUILD_BOARD=" + hex(board),
        "-include", str(pack / "resident.h"), "src/usb/uf2/bootloader_image.c", "src/sha256.c",
    ]
    # Invalid app pairs and partial digests must not produce a loader.
    invalid = build / "invalid.h"
    for defines, error in [
        ("#undef MOTA_RESIDENT_APP_SIZE\n#define MOTA_RESIDENT_APP_SIZE 712705u", "696 KiB limit"),
        ("#define MOTA_RESIDENT_APP2_SIZE 712705u\n"
         "#define MOTA_RESIDENT_APP2_SHA MOTA_RESIDENT_APP_SHA", "696 KiB limit"),
        ("#define MOTA_RESIDENT_APP2_SIZE 4096u", "both size and SHA-256"),
        ("#define MOTA_RESIDENT_APP2_SHA MOTA_RESIDENT_APP_SHA", "both size and SHA-256"),
        ("#define MOTA_RESIDENT_APP2_SIZE 4096u\n"
         "#define MOTA_RESIDENT_APP2_SHA {0}", "complete second application SHA-256"),
    ]:
        invalid.write_text("#undef MOTA_RESIDENT_APP2_SIZE\n#undef MOTA_RESIDENT_APP2_SHA\n"
                           + defines + "\n", encoding="ascii")
        reject = subprocess.run(flags + ["-include", str(invalid), "-fsyntax-only",
                                         "test/resident_bridge_test.c"],
                                cwd=ROOT, capture_output=True, text=True)
        if not reject.returncode or error not in reject.stderr:
            raise AssertionError("invalid app pins did not trigger " + error)

    files = [pack / f for f in ("app.bin", "s140.mota", "zephyr.mota" if pages == 24 else "s140.mota")]
    if "MOTA_RESIDENT_APP2_SIZE" in (pack / "resident.h").read_text(encoding="ascii"):
        second = pack / "app2.bin"
        if not second.is_file():
            raise ValueError("paired resident.h requires app2.bin")
        files.append(second)
    binary = build / "roundtrip"
    subprocess.run(flags + ["test/resident_bridge_test.c", "-o", binary], check=True, cwd=ROOT)
    subprocess.run([binary] + files, check=True, cwd=ROOT / "test")

    if app_delta:
        if len(files) != 4:
            raise ValueError("the supplied delta requires paired app pins")
        stage = app_delta.read_bytes()
        if not 210 <= len(stage) <= 0xed000 - 0x26000 or stage[:4] != b"mOTA":
            raise ValueError("invalid internal app delta")
        binary = build / "paired-delta"
        subprocess.run(flags + ["test/readback_test.c", "src/detools/detools.c", "-o", binary],
                       check=True, cwd=ROOT)
        if reverse:
            files[0], files[3] = files[3], files[0]
        subprocess.run([binary, files[0], app_delta.resolve(), files[3],
                        files[1], files[2], "--pair-only"], check=True, cwd=ROOT / "test")

    # Exercise the actual detools fixture with its own exact, unequal-size
    # pair of app pins. Keep the same board and resident package digests.
    vectors = ROOT / "test/vectors"
    pins = build / "delta-pins.h"
    with pins.open("w", encoding="ascii") as header:
        for key, filename in (("APP", "base.img"), ("APP2", "new.img")):
            data = (vectors / filename).read_bytes()
            prefix = "MOTA_RESIDENT_" + key
            print("#undef", prefix + "_SIZE", file=header)
            print("#undef", prefix + "_SHA", file=header)
            print("#define", prefix + "_SIZE", len(data), file=header)
            print("#define", prefix + "_SHA", "{" + ",".join(map(str, sha(data))) + "}", file=header)
    # The loader consumes the application's approval. This test-only
    # fixture exercises signed-flag policy, not signature verification.
    delta = bytearray((vectors / "delta.mota").read_bytes())
    delta[9] |= 2
    signed = build / "approved-test.mota"
    signed.write_bytes(delta)
    binary = build / "readback"
    subprocess.run(flags + ["-include", str(pins), "test/readback_test.c",
                             "src/detools/detools.c", "-o", binary], check=True, cwd=ROOT)
    subprocess.run([binary, vectors / "base.img", signed, vectors / "new.img",
                    files[1], files[2]] + (["--pair-only"] if pages == 37 else []),
                   check=True, cwd=ROOT / "test")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, help="Directory containing app.bin, s140.mota, zephyr.mota, resident.h")
    parser.add_argument("--board", choices=("rak3401", "t096"), default="rak3401")
    parser.add_argument("--delta", type=Path, help="Previously verified app.bin to app2.bin delta")
    parser.add_argument("--pages", type=int, choices=(24, 37), default=24)
    parser.add_argument("--reverse", action="store_true", help="Replay an app2.bin to app.bin delta")
    args = parser.parse_args()
    if args.reverse and not args.delta:
        parser.error("--reverse requires --delta")
    target = 0x5A340100 if args.board == "rak3401" else 0x5A009600
    if args.pages == 37:
        target |= 0x10
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        if not args.pack:
            synthetic_pack(root, target)
        run(args.pack.resolve() if args.pack else root, root, target, args.delta, args.reverse, args.pages)
