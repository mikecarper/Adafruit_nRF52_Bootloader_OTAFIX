#!/usr/bin/env python3
"""Copy a combined or bootloader-only Nordic DFU with stable ZIP metadata."""

from pathlib import Path
import sys
import zipfile


def package(source: Path, destination: Path) -> None:
    # adafruit-nrfutil uses the build clock and filesystem enumeration order.
    # The DFU payload and manifest are already final. Never reserialize them.
    names = ("manifest.json", "sd_bl.bin", "sd_bl.dat")
    if source.name.endswith("-bl.zip"):
        # nrfutil names a standalone payload after the input bootloader HEX.
        base = source.name[:-len("-bl.zip")]
        names = ("manifest.json", base + ".bin", base + ".dat")
    with zipfile.ZipFile(source) as archive:
        if sorted(archive.namelist()) != sorted(names):
            raise ValueError(f"unexpected DFU members in {source}")
        contents = {name: archive.read(name) for name in names}

    with zipfile.ZipFile(destination, "w") as output:
        for name, data in contents.items():
            member = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            member.create_system = 3
            member.external_attr = 0o100644 << 16
            output.writestr(member, data, compress_type=zipfile.ZIP_STORED)


if __name__ == "__main__":
    package(Path(sys.argv[1]), Path(sys.argv[2]))
