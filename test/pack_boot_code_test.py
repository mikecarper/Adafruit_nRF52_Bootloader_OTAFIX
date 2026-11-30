"""Verify the packed flash record and pinned Zopfli encoding contract."""
from pathlib import Path
import random
import struct
import sys
import unittest
from unittest import mock
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import pack_boot_code


class PackedBootCodeTest(unittest.TestCase):
    def test_one_deterministic_raw_stream_spans_previous_chunk_boundary(self):
        raw = random.Random(4631).randbytes(8500)
        with mock.patch.object(pack_boot_code, 'compress', wraps=pack_boot_code.compress) as compressor:
            payload = pack_boot_code.pack(raw)
        compressor.assert_called_once_with(raw, numiterations=1000)
        self.assertEqual(payload, pack_boot_code.pack(raw))
        crc, stored = struct.unpack_from('<IH', payload)
        self.assertEqual(crc, zlib.crc32(raw))
        self.assertEqual(stored, len(payload) - 6)
        decoder = zlib.decompressobj(wbits=-15)
        self.assertEqual(decoder.decompress(payload[6:]) + decoder.flush(), raw)
        self.assertTrue(decoder.eof)
        self.assertFalse(decoder.unused_data)


if __name__ == '__main__':
    unittest.main(verbosity=2)
