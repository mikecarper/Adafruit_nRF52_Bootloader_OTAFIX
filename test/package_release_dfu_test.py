#!/usr/bin/env python3
"""Release hashes must survive a second tag build, including recovery DFUs."""

from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from package_release_dfu import package


class ReleaseDfuTest(unittest.TestCase):
    def test_same_payloads_have_identical_release_bytes(self):
        files = {"sd_bl.bin": bytes(range(256)), "manifest.json": b'{ "manifest": {} }\n',
                 "sd_bl.dat": b"\x00\xff"}
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "input.zip"
            outputs = []
            for year, names in ((2025, files), (2026, reversed(files))):
                with zipfile.ZipFile(source, "w") as archive:
                    for name in names:
                        item = zipfile.ZipInfo(name, (year, 12, 1, 0, 0, 0))
                        item.create_system = year % 2
                        archive.writestr(item, files[name])
                dest = Path(folder) / f"{year}.zip"
                package(source, dest)
                with zipfile.ZipFile(dest) as archive:
                    self.assertEqual({n: archive.read(n) for n in archive.namelist()}, files)
                outputs.append(dest.read_bytes())
            self.assertEqual(outputs[0], outputs[1])

    def test_standalone_bootloader_uses_exact_input_name(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "heltec_t096_bootloader-2.4.18-bl.zip"
            output = Path(folder) / "release.zip"
            for base in ("other_board", "heltec_t096_bootloader-2.4.18"):
                names = ("manifest.json", base + ".bin", base + ".dat")
                with zipfile.ZipFile(source, "w") as archive:
                    for name in names:
                        archive.writestr(name, b"payload")
                if base == "other_board":
                    with self.assertRaises(ValueError):
                        package(source, output)
                else:
                    package(source, output)
                    with zipfile.ZipFile(output) as archive:
                        self.assertEqual(archive.namelist(), list(names))

    def test_unexpected_or_missing_members_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "input.zip"
            output = Path(folder) / "release.zip"
            for names in (("manifest.json",), ("manifest.json", "sd_bl.bin", "sd_bl.dat", "extra")):
                with zipfile.ZipFile(source, "w") as archive:
                    for name in names:
                        archive.writestr(name, b"data")
                with self.assertRaises(ValueError):
                    package(source, output)
                self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
