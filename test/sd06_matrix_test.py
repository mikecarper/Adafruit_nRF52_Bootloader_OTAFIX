#!/usr/bin/env python3
"""Check the SD06 capability records in standard builds and withdrawn release fixtures."""

import argparse
from pathlib import Path
import re
import struct
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from build_bootloader_mota_release import QUALIFIED_BOARDS

STACKS = {
    37: (0xB6, "2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695",
         "b9f167212af5e7f2126e9f7c6edf44119306261b8972c5997a7515d5ab6a4634"),
    38: (0x123, "52102c1f530069395431dab626cf618310dd54ce579b8bf25aba1908526afd0b",
         "9f280563fe69c13b3eb24dbc213356860d81d8259dff4f23081511eae27151f1"),
}


def records():
    table = (ROOT / "tools/sd06_boards.mk").read_text()
    entries = re.findall(r"^SD06_(\w+) := (0x[0-9A-F]+)$", table, re.M)
    assert len(entries) == len(set(t for _, t in entries)) == len(QUALIFIED_BOARDS) == 23
    targets = {board: int(t, 16) for board, t in entries}
    assert set(targets) == set(QUALIFIED_BOARDS)
    return targets


def prior_image(archive, board):
    with zipfile.ZipFile(archive) as z:
        name, = [n for n in z.namelist() if n.startswith(f"mota/update-{board}_bootloader-") and n.endswith(".mota")]
        # Released raw v3 mOTA includes a 205-byte header and 40 leaves.
        data = z.read(name)[365:-5]
        assert len(data) == 40960 and data[-32:-24] == b"BLM2SOFT"
        return data


def check(board, target, image, previous):
    pages = 38 if "7.3.0" in (ROOT / "src/boards" / board / "board.mk").read_text() else 37
    fwid, digest, packed = STACKS[pages]
    assert len(image) == 40960 and image[-32:-24] == b"BLM2SOFT", board
    assert struct.unpack_from("<HI", image, len(image)-14) == (fwid, (pages+1)*4096), board
    assert image.count(b"MOTARAMA") == image.count(b"MOTASD06") == 1, board
    offset = image.index(b"MOTARAMA")
    assert image[offset:offset+16] == struct.pack("<8sHHI", b"MOTARAMA", 1, 72, 65536), board
    offset += 16
    if image[offset:offset+8] == b"MOTASTOR":
        offset += 16
    expected = (f"MOTAFS01MOTAGP{pages}MOTASD06".encode() + bytes.fromhex(digest + packed)
                + struct.pack("<I", target) + b"MOTARM01")
    assert image[offset:offset+len(expected)] == expected, board
    record = image.index(b"MOTABLDR")
    assert struct.unpack_from("<HH", image, record + 8) == (3, 13), board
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
    parser.add_argument("--previous", type=Path, action="append", default=[], help="2.4.23 or 2.4.24 mOTA bundle")
    args = parser.parse_args()
    for board, target in records().items():
        previous = [prior_image(path, board) for path in args.previous]
        if args.cmake:
            check(board, target, (args.cmake / board / "bootloader.bin").read_bytes(), previous)
        if args.make:
            package, = (args.make / board).glob("*-bl.zip")
            with zipfile.ZipFile(package) as z:
                name, = [n for n in z.namelist() if n.endswith(".bin")]
                check(board, target, z.read(name), previous)
    print(f"Checked 23 SD06 targets, {23*(bool(args.cmake)+bool(args.make))} images, {len(args.previous)} prior bundles")


if __name__ == "__main__":
    main()
