#!/usr/bin/env python3
"""Check standard loader capabilities, prior releases and optional LoRa receiver pairings."""

import argparse
from pathlib import Path
import re
import struct
import sys
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from build_bootloader_mota_release import QUALIFIED_BOARDS

STACKS = {
    37: (0xB6, "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695",
         "b9f167212af5e7f2126e9f7c6edf44119306261b8972c5997a7515d5ab6a4634"),
    38: (0x123, "52102c1f530069395431dab626cf618310dd54ce579b8bf25aba1908526afd0b",
         "9f280563fe69c13b3eb24dbc213356860d81d8259dff4f23081511eae27151f1"),
}

# MOTABLDR and MOTASTOR use the storage bits from src/ota_bl_info.h.
SD, STAGE_CEILING, QSPI, BOOT_UPDATE, HEADER_W25 = 1, 2, 4, 8, 16


# These application loaders first gain S140 support after the 2.4.25
# catalog. They have no earlier mOTA artifact in the 23-board bundles.
NEW_INTERNAL = {"heltec_mesh_solar", "heltec_mesh_pocket_v2", "heltec_rc52", "thinknode_m4", "wio_wm1110"}


# The six new QSPI receivers use external storage exclusively. No S140 loan IDs.
EXTERNAL_ONLY = {"gat562_mesh_watch13", "lilygo_t_impulse_plus", "lilygo_techo_card",
                 "meshtiny", "muzi_base", "nano_g2_ultra"}


def records():
    table = (ROOT / "tools/sd06_boards.mk").read_text()
    entries = re.findall(r"^SD06_(\w+) := (0x[0-9A-F]+)$", table, re.M)
    assert len(entries) == len(set(t for _, t in entries)) == len((set(QUALIFIED_BOARDS) | NEW_INTERNAL) - EXTERNAL_ONLY)
    targets = {board: int(t, 16) for board, t in entries}
    assert set(targets) == (set(QUALIFIED_BOARDS) | NEW_INTERNAL) - EXTERNAL_ONLY
    return targets


def prior_image(archive, board):
    with zipfile.ZipFile(archive) as z:
        name, = [n for n in z.namelist() if n.startswith(f"mota/update-{board}_bootloader-") and n.endswith(".mota")]
        # Released raw v3 mOTA includes a 205-byte header and 40 leaves.
        data = z.read(name)[365:-5]
        assert len(data) == 40960 and data[-32:-24] == b"BLM2SOFT"
        return data


def check(board, target, image, previous, receiver=None):
    pages = 38 if "7.3.0" in (ROOT / "src/boards" / board / "board.mk").read_text() else 37
    fwid, digest, packed = STACKS[pages]
    assert len(image) == 40960 and image[-32:-24] == b"BLM2SOFT", board
    assert struct.unpack_from("<HI", image, len(image)-14) == (fwid, (pages+1)*4096), board
    if board == "thinknode_m4":
        # A zero identity keeps this simulated loader out of OTA packages.
        assert image[-76:-36] == struct.pack("<8sHHIII16s", b"BLMFCRC1", 1, 44,
                                              0xF4000, len(image), 0, b"TNM4_DFU")
        assert zlib.crc32(image[:-36] + bytes(4) + image[-32:]) == int.from_bytes(image[-36:-32], "little")
    assert image.count(b"MOTARAMA") == image.count(b"MOTASD06") == 1, board
    offset = image.index(b"MOTARAMA")
    assert image[offset:offset+16] == struct.pack("<8sHHI", b"MOTARAMA", 1, 72, 65536), board
    offset += 16
    if image[offset:offset+8] == b"MOTASTOR":
        offset += 16
    expected = (f"MOTAFS01MOTAGP{pages}MOTASD06".encode() + bytes.fromhex(digest + packed)
                + struct.pack("<I", target) + b"MOTARM01MOTARL01")
    assert image[offset:offset+len(expected)] == expected, board
    record = image.index(b"MOTABLDR")
    assert struct.unpack_from("<HH", image, record + 8) == (3, 13), board
    if receiver is not None:
        # The tracker loader retains its internal bootloader-update identity.
        # Only the board-specific file reader qualifies it for external app OTA.
        marker = {"t1000_e": b"MCT1OTA1", "meshtracker_x1": b"MCX1OTA1"}.get(board)
        flags, = struct.unpack_from("<I", image, record + 12)
        if marker:
            assert marker in image and flags == (STAGE_CEILING | BOOT_UPDATE), board
            storage = "qspi-littlefs"
        elif board in ("wiscore_rak3401_auto", "wiscore_rak4631_auto", "heltec_mesh_tower_v2_sdcard"):
            tower = board == "heltec_mesh_tower_v2_sdcard"
            primary = SD if tower else STAGE_CEILING
            assert flags == (primary | BOOT_UPDATE), board
            optional = struct.pack("<8sHHI", b"MOTASTOR", 1, 16, STAGE_CEILING if tower else QSPI | HEADER_W25)
            assert image.startswith(optional, image.index(b"MOTARAMA") + 16), board
            if board == "wiscore_rak4631_auto":
                assert struct.pack("<8sHHBBH", b"MOTASDRA", 1, 72, SD, 0x53, 0) in image, board
            storage = "auto"
        else:
            assert flags in (STAGE_CEILING | BOOT_UPDATE, STAGE_CEILING | BOOT_UPDATE | QSPI), board
            storage = "qspi" if flags & QSPI else "sd06"
        assert (receiver["board"], receiver["pages"], receiver["storage"]) == (board, pages, storage), board
        assert (int(receiver["target"], 16) == target) == (storage == "sd06"), board
    for old in previous:
        start = old.index(b"MOTABLDR")
        assert old[start+12:start+16] == image[record+12:record+16], (board, "storage")
        assert old[start+10] & ~image[record+10] == 0, (board, "codecs")
        for magic, length in [(b"MOTASTOR", 16), (b"MOTARAMA", 16), (b"mOTALay1", 24)]:
            if magic in old:
                i = old.index(magic)
                assert old[i:i+length] in image, (board, magic)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cmake", type=Path, help="directory containing BOARD/bootloader.bin")
    parser.add_argument("--make", type=Path, help="directory containing BOARD/*-bl.zip")
    parser.add_argument("--previous", type=Path, action="append", default=[], help="previous signed OTAFIX mOTA bundle")
    parser.add_argument("--production", action="store_true",
                        help="check the complete normal release set, excluding pending source profiles")
    parser.add_argument("--receivers", type=Path, help="default LoRa receiver builds, one directory per board")
    parser.add_argument("--meshcore", type=Path, help="matching MeshCore checkout for receiver verification")
    args = parser.parse_args()
    if args.receivers:
        if not args.meshcore or not (args.cmake or args.make):
            parser.error("--receivers requires --meshcore and at least one loader build directory")
        sys.path.insert(0, str(args.meshcore / "tools/mota"))
        from build_sd06_receivers import verify
    targets = records()
    if args.production:
        targets = {board: targets[board] for board in QUALIFIED_BOARDS if board not in EXTERNAL_ONLY}
    for board, target in targets.items():
        receiver = verify(board, args.receivers / board) if args.receivers else None
        previous = [prior_image(path, board) for path in args.previous if board not in NEW_INTERNAL]
        if args.cmake:
            check(board, target, (args.cmake / board / "bootloader.bin").read_bytes(), previous, receiver)
        if args.make:
            package, = (args.make / board).glob("*-bl.zip")
            with zipfile.ZipFile(package) as z:
                name, = [n for n in z.namelist() if n.endswith(".bin")]
                check(board, target, z.read(name), previous, receiver)
    if args.receivers:
        print(f"Verified {len(targets)} LoRa receiver packages against loader storage capabilities")
    print(f"Checked {len(targets)} SD06 targets, {len(targets)*(bool(args.cmake)+bool(args.make))} images, {len(args.previous)} prior bundles")


if __name__ == "__main__":
    main()
