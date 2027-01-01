#!/usr/bin/env python3
"""Stage a board-matched application in A on the test whole-bank Companion."""
import argparse
import hashlib
from pathlib import Path
import secrets
import struct
import time

END = 0xF4000
BASES = (0x26000, 0x27000)


def unpack_uf2(data):
    if len(data) < 512 or len(data) % 512 or len(data) > 2 * (END - min(BASES)):
        raise ValueError("Invalid UF2 size")
    base = struct.unpack_from("<I", data, 12)[0]
    if base not in BASES or base + len(data) // 2 > END:
        raise ValueError("Expected app-only UF2 between S140 and the bootloader")
    image = bytearray()
    for i in range(0, len(data), 512):
        fields = struct.unpack_from("<8I", data, i)
        if fields != (0x0A324655, 0x9E5D5157, 0x2000, base + i // 2,
                      256, i // 512, len(data) // 512, 0xADA52840) or (
                struct.unpack_from("<I", data, i + 508)[0] != 0x0AB16F30):
            raise ValueError("Expected ordered, contiguous nRF52840 UF2 pages")
        image.extend(data[i + 32:i + 288])
    sp, pc = struct.unpack_from("<II", image)
    if (sp & 7 or not 0x20000000 < sp <= 0x20040000 or
            not (pc & 1 and base <= pc < base + len(image))):
        raise ValueError("Invalid application vectors")
    return base, bytes(image)


def digest_bank(base, image):
    return hashlib.sha256(image.ljust(END - base, b"\xff")).digest()


def request(port, action, data=b"", expected=None):
    frame = bytes([0x4b, action]) + data
    port.write(b"<" + struct.pack("<H", len(frame)) + frame)
    stop = time.monotonic() + 180
    while time.monotonic() < stop:
        if port.read(1) != b">":
            continue
        header = port.read(2)
        if len(header) != 2:
            break
        length, = struct.unpack("<H", header)
        if not 0 < length <= 512:
            raise ValueError("Invalid Companion response length")
        frame = port.read(length)
        if len(frame) != length:
            break
        if frame[0] == 1:
            if action == 0x21 and len(frame) == 2:
                reason = {
                    0x40: "Insufficient RAM for bank setup",
                    0x41: "Slot map or switch log already in use",
                    0x42: "Setup page at 0xD3000 is not erased",
                    0x43: "Missing firmware metadata or Companion extends into the setup page",
                    0x44: "Cannot reserve external storage for the two banks",
                }.get(frame[1])
                if reason:
                    raise RuntimeError(reason)
            raise RuntimeError(f"Companion rejected step {action:#04x}: {frame.hex()}")
        if frame[:2] != bytes([0, action]):
            continue
        if expected is not None and frame[2:] != struct.pack("<I", expected):
            raise ValueError("Upload offset mismatch")
        return frame[2:]
    raise TimeoutError(f"No reply for {action:#04x}")


def probe(port):
    result = request(port, 0x20)
    if len(result) != 12 or result[:4] != b"BANK":
        raise ValueError("Whole-bank test Companion and loader required")
    return struct.unpack("<II", result[4:])


def stage(port, board, base, image):
    if probe(port) != (base, board):
        raise ValueError("Connected board ID or S140 layout mismatch")
    digest = digest_bank(base, image)
    args = struct.pack("<I32sI8s8s", len(image), digest, base, secrets.token_bytes(8), b"MC2BANK1")
    request(port, 0x21, args, 0)
    try:
        for offset in range(0, len(image), 160):
            part = image[offset:offset + 160]
            request(port, 0x22, struct.pack("<I", offset) + part, offset + len(part))
    except BaseException:
        request(port, 0x24, expected=0)
        raise
    request(port, 0x23, digest, len(image))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("uf2", nargs="?", type=Path)
    p.add_argument("--port", help="Local USB Companion serial port")
    p.add_argument("--stage-for", type=lambda v: int(v, 0), metavar="BOARD_ID",
                   help="Write the reservation after verifying the guest board and external flash use")
    args = p.parse_args()
    if args.stage_for is not None and not (args.port and args.uf2):
        p.error("Staging requires a port and a guest UF2")
    if not args.port and not args.uf2:
        p.error("Provide a file to inspect or --port to query")
    if args.uf2:
        base, image = unpack_uf2(args.uf2.read_bytes())
        print(f"App {base:#x}..{base + len(image):#x}, expanded SHA-256 {digest_bank(base, image).hex()}")
    if args.port:
        import serial  # pyserial
        with serial.Serial(args.port, 115200, timeout=1, write_timeout=5) as port:
            if args.stage_for is None:
                app, board = probe(port)
                print(f"Connected board ID {board:#010x}, app base {app:#x}")
            else:
                stage(port, args.stage_for, base, image)
                print("Staged. Enter USB DFU and select A for the first verified switch.")


if __name__ == "__main__":
    main()
