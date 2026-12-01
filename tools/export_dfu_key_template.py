#!/usr/bin/env python3
"""Export the board-bound signed-only bootloader with its empty public-key slot."""

import argparse
from pathlib import Path

from intelhex import IntelHex

from patch_bootloader_manifest import find_manifest, verify_manifest


def export_template(source: Path, output: Path) -> None:
    verify_manifest(str(source))
    hex_image = IntelHex(str(source))
    address, start, size, _, _ = find_manifest(hex_image)
    if (address, start, size) != (0xFDFB4, 0xF4000, 0xA000):
        raise ValueError("expected the fixed nRF52840 bootloader envelope")
    image = hex_image.tobinstr(start=start, size=size)
    marker = b"DFUPK256"
    code = image[:0x9F50]
    offset = code.find(marker)
    if offset < 0 or code.count(marker) != 1 or code[offset + 8:offset + 72] != bytes(64):
        raise ValueError("expected exactly one empty DFU public-key slot")
    output.write_bytes(image)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    export_template(args.source, args.output)
