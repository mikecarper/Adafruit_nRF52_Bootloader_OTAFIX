"""Cross-check the tracker snapshot decoder against zlib for all DEFLATE codes."""
import ctypes
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import zlib


def stream(high):
    # A stored block makes even distance 32768 valid. Follow it with a
    # fixed-Huffman block testing each group at its lower or upper edge.
    history = bytes((i * 7 + i // 251) % 256 for i in range(32768))
    bits = []

    def put(value, count, huffman=False):
        order = range(count - 1, -1, -1) if huffman else range(count)
        bits.extend((value >> i) & 1 for i in order)

    put(3, 3)  # final, fixed
    lengths = [0] * 8 + [i for i in range(1, 6) for _ in range(4)] + [0]
    distances = [0] * 4 + [i for i in range(1, 14) for _ in range(2)]
    for dist, extra in enumerate(distances):
        index = dist % len(lengths)
        symbol = 257 + index
        if symbol < 280:
            put(symbol - 256, 7, True)
        else:
            put(0xc0 + symbol - 280, 8, True)
        # 284 ends at length 257. Length 258 has its own code.
        n = lengths[index]
        put((1 << n) - 1 - (symbol == 284) if high else 0, n)
        put(dist, 5, True)
        put((1 << extra) - 1 if high else 0, extra)
    put(0, 7)  # end of block
    block = bytearray((len(bits) + 7) // 8)
    for index, bit in enumerate(bits):
        block[index // 8] |= bit << (index % 8)
    return struct.pack("<BHH", 0, 32768, 32767) + history + block


def main():
    src = Path(__file__).resolve().parents[1] / "lib/tinf/tinflate.c"
    with tempfile.TemporaryDirectory() as temp:
        so = Path(temp) / "tinf.so"
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-shared", "-fPIC",
                        "-Os", str(src), "-o", str(so)], check=True)
        inflate = ctypes.CDLL(str(so)).tinf_uncompress
        inflate.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint),
                            ctypes.c_void_p, ctypes.c_uint]
        for high in (False, True):
            data = stream(high)
            expected = zlib.decompress(data, -15)
            out = ctypes.create_string_buffer(len(expected))
            size = ctypes.c_uint(len(out))
            assert inflate(out, ctypes.byref(size), data, len(data)) == 0
            assert size.value == len(expected) and out.raw == expected
    print("DEFLATE length and distance boundaries passed")


if __name__ == "__main__":
    main()
