#!/usr/bin/env python3
"""Build an application-only Nordic Secure DFU ZIP for an OTAFIX board.

Use the same P-256 key as the signed bootloader when signing a package.
Standard bootloaders accept packages generated without a key.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zipfile
from secure_dfu_target import target

APP_BASE = 0x26000
APP_END = 0xF4000  # Single-bank nRF52840 bootloader start
HW_VERSION = 0x3401
SOFTDEVICE_FWID = 0xB6
RAK4631_AUTO = 'wiscore_rak4631_auto'
RAK_BATTERY_IMAGE_SIZE = 729_528


def varint(value):
    if not 0 <= value <= 0xFFFFFFFF:
        raise ValueError('protobuf value out of uint32 range')
    result = bytearray()
    while value >= 128:
        result.append((value & 127) | 128)
        value >>= 7
    result.append(value)
    return bytes(result)


def scalar(field, value):
    return varint(field << 3) + varint(value)


def message(field, data):
    return varint((field << 3) | 2) + varint(len(data)) + data


def init_command(image, *, hw_version, fwid, app_base, signed):
    size = len(image)
    if size < 8 or size & 3 or size > APP_END - app_base:
        raise ValueError('application length is outside the target layout')
    stack, reset = struct.unpack_from('<II', image)
    if not 0x20000000 < stack <= 0x20040000 or stack & 7:
        raise ValueError('invalid application stack vector')
    if not reset & 1 or not app_base <= (reset & ~1) < app_base + size:
        raise ValueError('invalid application reset vector')
    digest = hashlib.sha256(image).digest()
    hash_message = scalar(1, 3) + message(2, digest[::-1])
    init = (scalar(1, 1) + scalar(2, hw_version) + message(3, varint(fwid))
            + scalar(4, 0) + scalar(7, size) + message(8, hash_message))
    if signed:
        init += message(10, scalar(1, 1) + message(2, b''))
    return init


def signed_packet(init, signature):
    command = scalar(1, 1) + message(2, init)
    return message(2, message(1, command) + scalar(2, 0) + message(3, signature))


def init_packet(image, *, hw_version=HW_VERSION, fwid=SOFTDEVICE_FWID, app_base=APP_BASE, signing_key=None):
    init = init_command(image, hw_version=hw_version, fwid=fwid, app_base=app_base, signed=signing_key is not None)
    if signing_key is None:
        return message(1, scalar(1, 1) + message(2, init))

    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

    r, s = decode_dss_signature(signing_key.sign(init, ec.ECDSA(hashes.SHA256())))
    signature = r.to_bytes(32, 'little') + s.to_bytes(32, 'little')
    return signed_packet(init, signature)


def application_from(path):
    if path.suffix.lower() != '.zip':
        return path.read_bytes()
    # Reuse the strict Legacy package parser; never include an entire node backup.
    from otafix_legacy_ble_dfu import read_package
    package = read_package(path, hashlib.sha256(path.read_bytes()).hexdigest())
    if package.mode != 4:
        raise ValueError('input ZIP must contain only an application')
    return package.firmware


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', default='wiscore_rak3401',
                        help='canonical board directory (default: original RAK3401 lab target)')
    parser.add_argument('--application', type=Path, required=True,
                        help='application BIN or application-only Legacy DFU ZIP')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sign-key', type=Path, help='P-256 PEM private key')
    parser.add_argument('--expected-qx', help='bootloader public key x as 32 comma-separated bytes')
    parser.add_argument('--expected-qy', help='bootloader public key y as 32 comma-separated bytes')
    parser.add_argument('--rak4631-battery', action='store_true',
                        help='pad a signed RAK4631 Auto bench application to exactly 729,528 bytes')
    args = parser.parse_args()
    if args.output.exists():
        parser.error('output already exists; choose a new filename')
    image = application_from(args.application)
    profile = target(args.board)
    signing_key = None
    if args.sign_key or args.expected_qx or args.expected_qy:
        if not (args.sign_key and args.expected_qx and args.expected_qy):
            parser.error('provide --sign-key, --expected-qx and --expected-qy together')
        from generate_signed_legacy_dfu import PackageError, load_signing_key, parse_public_coordinate

        try:
            signing_key = load_signing_key(args.sign_key,
                                           parse_public_coordinate(args.expected_qx, 'expected Qx'),
                                           parse_public_coordinate(args.expected_qy, 'expected Qy'))
        except PackageError as exc:
            parser.error(str(exc))
    if args.rak4631_battery:
        if args.board != RAK4631_AUTO or signing_key is None:
            parser.error('--rak4631-battery requires a signed RAK4631 Auto application')
        if len(image) > RAK_BATTERY_IMAGE_SIZE:
            parser.error('application exceeds the 729,528-byte battery fixture')
        # Validate the original reset vector before extending the signed load range.
        init_packet(image, **profile)
        image = image.ljust(RAK_BATTERY_IMAGE_SIZE, b'\xff')
    dat = init_packet(image, **profile, signing_key=signing_key)
    manifest = {'manifest': {'application': {'bin_file': 'application.bin',
                                             'dat_file': 'application.dat'}}}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, 'x', compression=zipfile.ZIP_STORED) as z:
        for name, content in (('application.bin', image), ('application.dat', dat),
                              ('manifest.json', json.dumps(manifest).encode())):
            entry = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_STORED
            z.writestr(entry, content)
    print(json.dumps({'zip': str(args.output), 'board': args.board, **profile, 'signed': signing_key is not None,
                      'application_size': len(image),
                      'application_sha256': hashlib.sha256(image).hexdigest(),
                      'init_size': len(dat),
                      'zip_sha256': hashlib.sha256(args.output.read_bytes()).hexdigest()}, indent=2))


if __name__ == '__main__':
    main()
