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

from gp37_boards import BOARDS


ROOT = Path(__file__).resolve().parents[1]


def sha(data):
    return hashlib.sha256(data).digest()


def synthetic_pack(directory, board, with_zephyr, unsigned_s140=False):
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
        if name == "ZEPHYR" and board & 0x10 and not with_zephyr:
            continue
        signed = name != "S140" or not unsigned_s140
        header = bytearray(205 + 4 * (len(image) // 1024))
        struct.pack_into("<4sIBBBIIIIB", header, 0, b"mOTA", len(header) + len(image) + 5,
                         2, 3 if signed else 1, 0x12, board | identifier, 1, len(image), len(image), 10)
        header[32:64] = sha(image)
        if signed:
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


def run(pack, build, board, profile, app_deltas, reverse, pages, field=False):
    flags = [
        os.environ.get("CC", "cc"), "-O2", "-std=c11", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", f"-DMOTA_PREAPP_PAGES={pages}",
        "-DOTA_DELTA_HOST_TEST", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536",
        "-DUSB_DESC_VID=0x239A", f"-DUSB_DESC_UF2_PID={profile.pid}", f'-DDEVICE_NAME="{profile.name}"',
        "-I", "src", "-I", "src/detools", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-DMOTA_RESIDENT_BRIDGE=1", "-DMOTA_RESIDENT_BUILD_BOARD=" + hex(board),
        "-include", str(pack / "resident.h"), "src/usb/uf2/bootloader_image.c", "src/sha256.c",
    ]
    if field:
        flags.extend(["-DMOTA_GP37_FIELD=1", *profile.flags])
    resident_flags = flags.copy()
    if field and ("-DMOTA_SD_DUAL_STORE" in profile.flags or "-DMOTA_RAK_AUTO_STORE" in profile.flags):
        resident_flags.append("-DMOTA_ROLLBACK_HOST_TEST=1")
    # Invalid app pairs and partial digests must not produce a loader.
    invalid = build / "invalid.h"
    invalid_cases = [
        ("#undef MOTA_RESIDENT_APP_SIZE\n#define MOTA_RESIDENT_APP_SIZE 712705u", "696 KiB limit"),
        ("#define MOTA_RESIDENT_APP2_SIZE 712705u\n"
         "#define MOTA_RESIDENT_APP2_SHA MOTA_RESIDENT_APP_SHA", "696 KiB limit"),
        ("#define MOTA_RESIDENT_APP2_SIZE 4096u", "both size and SHA-256"),
        ("#define MOTA_RESIDENT_APP2_SHA MOTA_RESIDENT_APP_SHA", "both size and SHA-256"),
        ("#define MOTA_RESIDENT_APP2_SIZE 4096u\n"
         "#define MOTA_RESIDENT_APP2_SHA {0}", "complete second application SHA-256"),
    ]
    if pages == 37:
        invalid_cases.extend([
            ("#undef MOTA_RESIDENT_ZEPHYR_FILE_SHA\n"
             "#define MOTA_RESIDENT_ZEPHYR_SHA MOTA_RESIDENT_APP_SHA", "both Zephyr pins"),
            ("#undef MOTA_RESIDENT_ZEPHYR_SHA\n#define MOTA_RESIDENT_ZEPHYR_SHA {0}\n"
             "#define MOTA_RESIDENT_ZEPHYR_FILE_SHA MOTA_RESIDENT_APP_SHA", "complete resident SHA-256 pins"),
        ])
    if field:
        invalid_cases.append(("#undef MOTA_RESIDENT_ZEPHYR_SHA\n"
                              "#undef MOTA_RESIDENT_ZEPHYR_FILE_SHA", "paired GP37 SD03 profile"))
        other = next(p for p in BOARDS.values() if p.pid == profile.pid and p != profile)
        invalid_cases.append((f"#undef MOTA_RESIDENT_BOARD\n#define MOTA_RESIDENT_BOARD {other.target}",
                              "Resident pins must match this board"))
        if "-DMOTA_SD_DUAL_STORE" in profile.flags:
            for flag in ("MOTA_SD_CARD", "MOTA_SD_DUAL_STORE", "MOTA_SD_BOOTLOADER_UPDATE"):
                invalid_cases.append((f"#undef {flag}", "combined microSD and internal profile"))
        else:
            invalid_cases.append(("#define MOTA_SD_CARD 1", "Only the MeshTower field profile"))
    for defines, error in invalid_cases:
        invalid.write_text("#undef MOTA_RESIDENT_APP2_SIZE\n#undef MOTA_RESIDENT_APP2_SHA\n"
                           + defines + "\n", encoding="ascii")
        reject = subprocess.run(resident_flags + ["-include", str(invalid), "-fsyntax-only",
                                                  "test/resident_bridge_test.c"],
                                cwd=ROOT, capture_output=True, text=True)
        if not reject.returncode or error not in reject.stderr:
            raise AssertionError("invalid app pins did not trigger " + error)

    header = (pack / "resident.h").read_text(encoding="ascii")
    with_zephyr = "MOTA_RESIDENT_ZEPHYR_SHA" in header
    files = [pack / f for f in ("app.bin", "s140.mota", "zephyr.mota" if with_zephyr else "s140.mota")]
    if "MOTA_RESIDENT_APP2_SIZE" in header:
        second = pack / "app2.bin"
        if not second.is_file():
            raise ValueError("paired resident.h requires app2.bin")
        files.append(second)
    binary = build / "roundtrip"
    subprocess.run(resident_flags + ["test/resident_bridge_test.c", "-o", binary], check=True, cwd=ROOT)
    subprocess.run([binary] + files, check=True, cwd=ROOT / "test")
    if pages == 37 and with_zephyr and pack == build:
        single = build / "single.h"
        single.write_text("#undef MOTA_RESIDENT_APP2_SIZE\n#undef MOTA_RESIDENT_APP2_SHA\n", encoding="ascii")
        subprocess.run(resident_flags + ["-include", str(single), "test/resident_bridge_test.c", "-o", binary],
                       check=True, cwd=ROOT)
        subprocess.run([binary] + files[:3], check=True, cwd=ROOT / "test")

    if app_deltas:
        if len(files) != 4:
            raise ValueError("the supplied delta requires paired app pins")
        binary = build / "paired-delta"
        subprocess.run(flags + ["test/readback_test.c", "src/detools/detools.c", "-o", binary],
                       check=True, cwd=ROOT)
        if reverse:
            files[0], files[3] = files[3], files[0]
        for app_delta in app_deltas:
            stage = app_delta.read_bytes()
            if not 210 <= len(stage) <= 0xed000 - 0x26000 or stage[:4] != b"mOTA":
                raise ValueError("invalid internal app delta")
            print(f"Replaying {app_delta} ({len(stage)} bytes)", flush=True)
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
    # The host models application approval for both flag values.
    delta = bytearray((vectors / "delta.mota").read_bytes())
    delta[9] |= 2
    signed = build / "approved-test.mota"
    signed.write_bytes(delta)
    if field and "-DMOTA_SD_DUAL_STORE" in profile.flags:
        binary = build / "sd-apply"
        subprocess.run(flags + ["-include", str(pins), "test/sd_apply_test.c",
                                "src/detools/detools.c", "-o", binary], check=True, cwd=ROOT)
        subprocess.run([binary], check=True, cwd=ROOT / "test")
    binary = build / "readback"
    subprocess.run(flags + ["-include", str(pins), "test/readback_test.c",
                             "src/detools/detools.c", "-o", binary], check=True, cwd=ROOT)
    for fixture in (signed, vectors / "delta.mota"):
        subprocess.run([binary, vectors / "base.img", fixture, vectors / "new.img",
                        files[1], files[2]] + (["--pair-only"] if pages == 37 else []),
                       check=True, cwd=ROOT / "test")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, help="Directory with app.bin, s140.mota, resident.h and any pinned app2.bin, zephyr.mota")
    parser.add_argument("--board", choices=BOARDS, default="rak3401")
    parser.add_argument("--delta", type=Path, action="append",
                        help="Previously verified app.bin to app2.bin delta, repeat for multiple sizes")
    parser.add_argument("--pages", type=int, choices=(24, 37), default=24)
    parser.add_argument("--zephyr", action="store_true", help="include Zephyr in the synthetic GP37 test")
    parser.add_argument("--unsigned-s140-fixture", action="store_true",
                        help="Pin an unsigned S140 file in the synthetic test loader")
    parser.add_argument("--field", action="store_true", help="Exercise stock-to-GP37 field installation")
    parser.add_argument("--reverse", action="store_true", help="Replay an app2.bin to app.bin delta")
    args = parser.parse_args()
    if args.pack and args.unsigned_s140_fixture:
        parser.error("--unsigned-s140-fixture requires synthetic inputs")
    if args.field and args.pages != 37:
        parser.error("--field requires --pages 37")
    if args.reverse and not args.delta:
        parser.error("--reverse requires --delta")
    if args.board in ("gat562_30s", "tower_v2") and not args.field:
        parser.error("this board requires --field --pages 37")
    profile = BOARDS[args.board]
    target = profile.target if args.pages == 37 else profile.target & ~0x10
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        if not args.pack:
            synthetic_pack(root, target, args.zephyr, args.unsigned_s140_fixture)
        run(args.pack.resolve() if args.pack else root, root, target, profile, args.delta, args.reverse,
            args.pages, args.field)
