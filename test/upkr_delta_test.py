"""Apply a signed codec 3 delta larger than twice the SD06 staging budget.

Use literal detools segments so no external diff tool or firmware is
needed. Include raw and compressed frames, and a short final frame.
"""

from hashlib import sha256
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from gp37_boards import BOARDS


def number(value, first=6):
    out = bytearray()
    while value >= 1 << first:
        out.append((value & ((1 << first) - 1)) | 128)
        value >>= first
        first = 7
    out.append(value)
    return bytes(out)


def application(target, hw, version):
    layout = struct.pack("<8sBBHIII", b"mOTALay1", 1, 16, 24, 0x26000, 0xED000, 0xED000)
    body = (b"MCRFSD37 MCRFPK06" + bytes([version]) * 712704)[:712704 - 80] + layout
    return body + struct.pack("<4sI8sII32s", b"EndF", len(body), sha256(body).digest()[:8], version, target, hw)


def package(base, image):
    geometry = b"\x12" + b"".join(map(number, (0xB0000, 4096, 8192, len(base), len(image))))
    segments = b"".join(b"\0\0" + number(4096) + image[i:i+4096] + b"\0" for i in range(0, len(image), 4096))
    body = b"\0" + number(len(segments), 7) + segments
    payload = bytearray(geometry + struct.pack("<I", len(body)))
    # Use verbatim frames through the retained and loaned regions. Switch
    # to Upkr near the end, leaving the whole package below 244 KiB.
    cache = {}
    for i in range(0, len(body), 4096):
        chunk = body[i:i+4096]
        if i >= 56 * 4096:
            if chunk not in cache:
                cache[chunk] = subprocess.check_output(["upkr", "--nrf52", "-4"], input=chunk,
                                                       stderr=subprocess.DEVNULL)
            if len(cache[chunk]) < len(chunk):
                chunk = cache[chunk]
        payload.extend(struct.pack("<H", len(chunk)) + chunk)
    leaves = [sha256(payload[i:i+2048]).digest()[:4] for i in range(0, len(payload), 2048)]
    level = leaves
    while len(level) > 1:
        level = [sha256(level[i] + level[i+1]).digest()[:4] if i+1 < len(level) else level[i]
                 for i in range(0, len(level), 2)]
    key = Ed25519PrivateKey.generate()
    version, target = struct.unpack("<II", image[-40:-32])
    manifest = (struct.pack("<BBBIIIIB", 2, 2, 0x12, target, version,
                            len(image), len(payload), 11) + level[0] + sha256(image).digest() + b"\x03" +
                image[-32:] + base[-48:-40] + key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw))
    rest = manifest + key.sign(manifest) + b"\xff" * 4 + b"".join(leaves) + payload + b"vk496"
    assert len(body) > 512 * 1024 and 224 * 1024 < len(rest) < 244 * 1024
    return b"mOTA" + struct.pack("<I", len(rest) + 8) + rest


def main():
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory)
        for board, hw in (("rak3401", b"RAK_3401"), ("t096", b"Heltec_t096")):
            base, image = (application(BOARDS[board].target + 16, hw, v) for v in (1, 2))
            (path / "app1.bin").write_bytes(base)
            (path / "app2.bin").write_bytes(image)
            delta = path / "update.mota"
            delta.write_bytes(package(base, image))
            subprocess.run([sys.executable, str(Path(__file__).with_name("s140_pack_test.py")),
                            "--standard", "--board", board, "--pack", path, "--delta", delta], check=True)


if __name__ == "__main__":
    main()
