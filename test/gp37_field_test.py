#!/usr/bin/env python3
"""Replay a GP37 loader update against released OTAFIX 2.4.22 and the field build.

python3 test/gp37_field_test.py --board rak3401 --pack /path/to/pair
python3 test/gp37_field_test.py --board t096 --pack /path/to/pair --mota loader.mota

The pack contains resident.h, app.bin, s140.mota and loader.bin. Supply
--loader for a separate BIN. This offline test needs the release commit in
local Git history, a host C compiler and Python cryptography. It verifies
the supplied signature or signs a temporary test package in memory. Signer
trust and operator approval belong to MeshCore. The test ends at COPY_BL.
"""

from hashlib import sha256
import argparse
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import zlib

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from gp37_boards import BOARDS


ROOT = Path(__file__).resolve().parents[1]
RELEASE = "a8c49264787f5f5e931251775e3f790eceee8be5"  # v0.11.0-OTAFIX2.4.22
S140 = "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695"
RAW1 = b"MOTARAW1" + struct.pack("<HHI", 1, 40, 0xE2)


def identity(board):
    profile = BOARDS[board]
    hw = f"NRF_BL_239A{profile.pid:04X}_{profile.name}".encode("ascii").ljust(32, b"\0")
    return hw, sha256(hw).digest()[:4]


def package(image, board, key, supplied=None):
    """Build all 40 leaves independently of the loader. Check the full wire image."""
    hw, target = identity(board)
    leaves = [sha256(image[i:i + 1024]).digest()[:4] for i in range(0, len(image), 1024)]
    level = leaves
    while len(level) > 1:
        level = [sha256(level[i] + level[i + 1]).digest()[:4] if i + 1 < len(level) else level[i]
                 for i in range(0, len(level), 2)]
    public = (key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
              if supplied is None else supplied[105:137])
    version = image[-20:-16]  # fixed BLM2 extension
    head = (bytes([3, 7, 0x12]) + target + version + struct.pack("<IIB", len(image), len(image), 10)
            + level[0] + sha256(image).digest() + b"\0" + hw + bytes(8) + public)
    signature = key.sign(head) if supplied is None else supplied[137:201]
    try:
        Ed25519PublicKey.from_public_bytes(public).verify(signature, head)
    except InvalidSignature as exc:
        raise ValueError("signature mismatch for selected board and loader.bin") from exc
    wire = (b"mOTA" + struct.pack("<I", 41330) + head + signature + b"\xff" * 4
            + b"".join(leaves) + image + b"vk496")
    if len(wire) != 41330 or (supplied is not None and supplied != wire):
        raise ValueError("signed package must describe this exact board, version and loader.bin")
    return wire


def changed(image, offset, mask=1):
    """Change one BLMF/BLM2 field while keeping payload CRC and outer integrity valid."""
    copy = bytearray(image)
    copy[offset] ^= mask
    copy[-36:-32] = bytes(4)
    copy[-36:-32] = struct.pack("<I", zlib.crc32(copy))
    return bytes(copy)


def replay(source, output, board, pack, data, raw, raw_only, sd):
    profile = BOARDS[board]
    hw, target = identity(board)
    flags = [
        "-std=c11", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", "-DOTA_DELTA_HOST_TEST",
        "-DMOTA_INTERNAL_BOOTLOADER_UPDATE", "-DMOTA_RAM_ARENA_SIZE=65536",
        "-DUSB_DESC_VID=0x239A", f"-DUSB_DESC_UF2_PID={profile.pid}", f'-DDEVICE_NAME="{profile.name}"',
        *profile.flags,
    ]
    if board == "tower_v2":
        # The 2.4.22 model supplies the Tower identity for both staging paths.
        if not sd:
            flags += ["-DTEST_DUAL_INTERNAL"]
    else:
        flags += [f'-DTEST_HW_ID="{hw.rstrip(bytes(1)).decode()}"',
                  f"-DTEST_TARGET_ID={int.from_bytes(target, 'little')}u"]
        if board != "rak3401":
            flags += ["-DTEST_GENERIC_INTERNAL"]
    if pack:
        flags += ["-DMOTA_PREAPP_PAGES=37", "-DMOTA_RESIDENT_BRIDGE=1", "-DMOTA_GP37_FIELD=1",
                  f"-DMOTA_RESIDENT_BUILD_BOARD={profile.target}", "-include", str(pack / "resident.h")]
        if raw:
            flags += ["-DMOTA_APP_PREPARED_BOOTLOADER=1"]
        if raw_only:
            flags += ["-DMOTA_APP_PREPARED_BOOTLOADER_ONLY=1"]
    subprocess.run([
        *shlex.split(os.environ.get("CC", "cc")), *flags, "-Itest", "-Isrc", "-Isrc/detools",
        ROOT / "test/gp37_field_test.c", "src/detools/detools.c", "src/sha256.c",
        "src/usb/uf2/bootloader_image.c", "-o", output,
    ], cwd=source, check=True)
    subprocess.run([output], input=data, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", required=True, choices=BOARDS)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--loader", type=Path)
    parser.add_argument("--mota", type=Path)
    parser.add_argument("--raw-only", action="store_true", help="field build accepts only MOTARAW1")
    args = parser.parse_args()
    pack = args.pack.resolve()
    image = (args.loader or pack / "loader.bin").read_bytes()
    if len(image) != 40960 or b"MOTAGP37MOTASD03" not in image:
        parser.error("expected the complete 40 KiB GP37 SD03 field loader")
    s140 = (pack / "s140.mota").read_bytes()[797:-5]
    if sha256(s140).hexdigest() != S140:
        parser.error("expected the Nordic S140 6.1.1 return package")
    raw = RAW1 in image
    if args.raw_only and not raw:
        parser.error("field loader does not advertise MOTARAW1")
    key = Ed25519PrivateKey.generate()
    supplied = args.mota.read_bytes() if args.mota else None
    # Every negative fixture has a valid signature, image CRC and hash.
    # Exercise inner and outer identity separately, including a name-only
    # change since some Nordic targets share their USB identifiers.
    other_board = next(name for name, profile in BOARDS.items()
                       if name != args.board and profile.pid == BOARDS[args.board].pid)
    data = (s140 + package(image, args.board, key, supplied)
            + package(changed(image, -56), args.board, key)   # BLMF board
            + package(changed(image, -52), args.board, key)   # BLMF name
            + package(changed(image, -8, 3), args.board, key) # BLM2 layout ABI 1 -> 2
            + package(changed(image, -14), args.board, key)   # BLM2 FWID
            + package(image, other_board, key)
            + (pack / "app.bin").read_bytes())
    print(args.board, "loader SHA-256", sha256(image).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory() as temp:
        build = Path(temp)
        # Pin both the receiver and its flash model. A change to current
        # ota_delta.c must never make an incompatible first install pass.
        archive = subprocess.check_output(["git", "archive", RELEASE, "src", "test/bootloader_mota_test.c"],
                                          cwd=ROOT)
        subprocess.run(["tar", "-xf", "-"], cwd=build, input=archive, check=True)
        for sd in ([False, True] if args.board == "tower_v2" else [False]):
            replay(build, build / "stock", args.board, None, data, False, False, sd)
            replay(ROOT, build / "field", args.board, pack, data, raw, args.raw_only, sd)


if __name__ == "__main__":
    main()
