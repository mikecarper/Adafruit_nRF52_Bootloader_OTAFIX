"""Cross-check host Upkr packing against the actual embedded decoder."""
import ctypes
import os
from pathlib import Path
import random
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import pack_boot_code


class PackedBootCodeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        directory = Path(tmp.name)
        watchdog = directory / "watchdog.c"
        watchdog.write_text("void otafix_watchdog_feed(void) {}\n")
        shared = directory / "decoder.so"
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-shared", "-fPIC",
                        "-Os", "-Wall", "-Wextra", "-Werror", str(ROOT / "src/packed_upkr.c"),
                        str(watchdog), "-o", str(shared)], check=True)
        cls.expand = ctypes.CDLL(str(shared)).packed_boot_upkr
        cls.expand.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint]
        cls.expand.restype = ctypes.c_bool

    def decode(self, stream, size):
        out = ctypes.create_string_buffer(size + 1)
        out[size] = b"!"
        result = self.expand(out, size, stream, len(stream))
        self.assertEqual(out[size], b"!")
        return out.raw[:size] if result else None

    def test_thumb_calls_share_targets_and_keep_crc_of_original_code(self):
        # Forward and backward calls from byte positions 0 and 6 to byte 8.
        original = struct.pack('<5H', 0xf000, 0xf802, 0xbf00, 0xf7ff, 0xffff)
        encoded = struct.pack('<5H', 0xf000, 0xf804, 0xbf00, 0xf000, 0xf804)
        tail = bytes.fromhex('00 f0 00 e8 00 f0 ff')
        payload = pack_boot_code.pack(original + tail, thumb_calls=True)
        crc, stored = struct.unpack_from('<IH', payload)
        self.assertEqual(crc, zlib.crc32(original + tail))
        self.assertEqual(stored, len(payload) - 6)
        self.assertEqual(self.decode(payload[6:], len(original + tail)), encoded + tail)

    def test_one_deterministic_stream_spans_previous_chunk_boundary(self):
        raw = random.Random(4631).randbytes(8500)
        payload = pack_boot_code.pack(raw)
        self.assertEqual(payload, pack_boot_code.pack(raw))
        crc, stored = struct.unpack_from('<IH', payload)
        self.assertEqual(crc, zlib.crc32(raw))
        self.assertEqual(stored, len(payload) - 6)
        self.assertEqual(self.decode(payload[6:], len(raw)), raw)

    def test_level_11_stream_decodes_with_firmware(self):
        raw = random.Random(4631).randbytes(8500)
        payload = pack_boot_code.pack(raw, level=11)
        self.assertEqual(self.decode(payload[6:], len(raw)), raw)

    def test_long_match_and_exact_lengths(self):
        raw = b'ABC' * 8192
        stream = pack_boot_code.pack(raw)[6:]
        self.assertEqual(self.decode(stream, len(raw)), raw)
        for end in range(len(stream)):
            self.assertIsNone(self.decode(stream[:end], len(raw)))
        self.assertIsNone(self.decode(stream + b'x', len(raw)))
        self.assertIsNone(self.decode(stream, len(raw) - 1))
        self.assertIsNone(self.decode(stream, len(raw) + 1))

    def test_missing_encoder_explains_installation(self):
        with mock.patch.object(pack_boot_code.shutil, "which", return_value=None):
            with self.assertRaisesRegex(SystemExit, "cargo install .*mikecarper/upkr"):
                pack_boot_code.pack(b'test')


if __name__ == '__main__':
    unittest.main(verbosity=2)
