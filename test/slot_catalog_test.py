#!/usr/bin/env python3
"""Check the bootloader's read-only lookup of MeshCore's existing InternalFS catalog."""
import ctypes
import gzip
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

HERE = Path(__file__).resolve().parent
BLOCK = 128
COUNT = 224
END = 0xffffffff


def words(*values):
    return struct.pack("<" + "I" * len(values), *values)


def sealed(data):
    return data + words(~zlib.crc32(data) & END)


def directory(revision, entries, tail=None):
    size = len(entries) + 20
    return sealed(words(revision, size | (1 << 31 if tail else 0), *(tail or (END, END))) + entries)


def superblock(revision=12, geom=BLOCK):
    return directory(revision, bytes([0x2e, 20, 0, 8]) + words(2, 3, geom, COUNT, 0x10001) + b"littlefs")


def entry(name=b"boot_slots", head=6, size=104, kind=0x11):
    return bytes((kind, 8, 0, len(name))) + words(head, size) + name


def catalog(base=0x27000, ceiling=0xd4000, media=0x55, size=400000, magic=0x3153424d):
    def slot(i):
        return words(media, 0x500000 + i * 0x100000, size+i) + bytes([10+i]) * 32
    return sealed(words(magic, base, ceiling) + slot(0) + slot(1))


def write_block(disk, block, data):
    assert len(data) <= BLOCK
    disk[block*BLOCK:(block+1)*BLOCK] = data.ljust(BLOCK, b"\xff")


def volume():
    disk = bytearray(b"\xff" * (BLOCK*COUNT))
    for block, data in [(1, superblock()), (3, directory(23, entry())), (6, catalog())]:
        write_block(disk, block, data)
    return disk


class SlotCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        d = Path(cls.tmp.name)
        adapter = d / "adapter.c"
        adapter.write_text("""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define APP_BASE 0x27000u
#define MOTA_DUAL_BOOT_ENABLED 1
#define MOTA_EXTERNAL_SLOT_DEFLATE 1
static const uint8_t *disk;
static const uint8_t *read_flash(uint32_t a, uint32_t n) {
    assert(a >= 0xe3000 && n <= 0xf4000 && a <= 0xf4000 - n);
    return disk + (a - 0xe3000);
}
#define rollback_pointer(a, n) read_flash(a, n)
static uint32_t rd_u32(const uint8_t *p) { uint32_t n; memcpy(&n, p, 4); return n; }
#include "ota_slot_catalog.h"
int read_slot(const uint8_t *image, ota_slot_catalog_t *out) {
    disk = image;
    return ota_slot_catalog_read(out);
}
""")
        dll = d / "reader.so"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-shared", "-fPIC", "-I", str(HERE.parent / "src"), str(adapter), "-o", str(dll)],
                       check=True)
        cls.lib = ctypes.CDLL(str(dll))
        cls.lib.read_slot.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
        cls.lib.read_slot.restype = ctypes.c_int

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def read(self, disk, saved=b""):
        self.assertEqual(len(disk), COUNT * BLOCK)
        out = ctypes.create_string_buffer(104)
        image = bytes(saved).ljust(0xa000, b"\xff") + bytes(disk)
        return out.raw if self.lib.read_slot(image, out) else None

    def test_paired_catalog(self):
        blank = bytes([255]) * (COUNT * BLOCK)
        disk = volume()
        self.assertIsNone(self.read(blank, disk))
        for medium in (0x51, 0x52, 0x53, 0x54, 0x56, 0x58, (300000 << 8) | 0x52):
            paired = catalog(magic=0x3353424d, media=medium)
            write_block(disk, 6, paired)
            self.assertEqual(self.read(blank, disk), paired)
            self.assertEqual(self.read(disk), paired)
        for invalid in (catalog(magic=0x3353424d, ceiling=0xed000),
                        catalog(magic=0x3353424d, media=0x155),
                        catalog(magic=0x3353424d, media=(401000 << 8) | 0x52)):
            write_block(disk, 6, invalid)
            self.assertIsNone(self.read(blank, disk))
            self.assertIsNone(self.read(disk))

    def test_framed_catalog(self):
        disk = volume()
        encoded = (300000 << 8) | 0x51
        expected = catalog(media=encoded, magic=0x3253424d)
        write_block(disk, 6, expected)
        self.assertEqual(self.read(disk), expected)
        for invalid in (catalog(media=encoded), catalog(media=0x155, magic=0x3253424d),
                        catalog(media=encoded+4, magic=0x3253424d),
                        catalog(media=(401001 << 8) | 0x53, magic=0x3253424d)):
            write_block(disk, 6, invalid)
            self.assertIsNone(self.read(disk))

    def test_real_split_directory_after_atomic_rename(self):
        # Written with the firmware's Adafruit LittleFS v1.7 implementation (disk
        # version 1.1, 128-byte read/program/block size, 224 blocks, lookahead 128).
        # After 18 regular node-setting files, write boot_slots.tmp and rename
        # it to boot_slots. The upstream reader returns these same bytes.
        image = gzip.decompress((HERE / "fixtures/slot_catalog_lfs1.img.gz").read_bytes())
        self.assertEqual(self.read(image), catalog())

    def test_newest_committed_revision_and_torn_rename(self):
        disk = volume()
        saved = catalog()
        self.assertEqual(self.read(disk), saved)
        removed = directory(24, entry(name=b"boot_slots.tmp"))
        write_block(disk, 2, removed)
        self.assertIsNone(self.read(disk))  # old directory and intact data still reside in flash
        disk[2*BLOCK + len(removed)-1] ^= 1
        self.assertEqual(self.read(disk), saved)  # uncommitted metadata loses to last valid copy
        write_block(disk, 3, directory(END, entry()))
        write_block(disk, 2, directory(0, b""))
        self.assertIsNone(self.read(disk))  # revision wrap

    def test_ambiguous_names_cycles_and_bounds(self):
        for bad in [entry(kind=0x91), entry(kind=0x22), entry(head=COUNT), entry(head=0),
                    entry(size=103), entry()+entry(), bytes([0x11, 8, 240, 10])+words(6, 104)]:
            disk = volume()
            write_block(disk, 3, directory(24, bad))
            self.assertIsNone(self.read(disk))
        for tail in [(2, 3), (4, 4), (0, 1), (COUNT, COUNT+1)]:
            disk = volume()
            write_block(disk, 3, directory(24, entry(), tail))
            self.assertIsNone(self.read(disk))

    def test_bad_geometry_and_corrupt_catalog(self):
        disk = volume()
        write_block(disk, 1, superblock(geom=4096))
        self.assertIsNone(self.read(disk))
        for data in [catalog(base=0x26000), catalog(ceiling=0xf4000), catalog(media=0x59), catalog(size=0xc0000)]:
            disk = volume()
            write_block(disk, 6, data)
            self.assertIsNone(self.read(disk))
        disk = volume()
        disk[6*BLOCK+31] ^= 1
        self.assertIsNone(self.read(disk))


if __name__ == "__main__":
    unittest.main()
