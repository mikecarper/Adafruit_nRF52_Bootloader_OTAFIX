#!/usr/bin/env python3
"""Download a standard OTAFIX DFU ZIP or personalize a signed-only bootloader."""

import argparse
import binascii
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from urllib.request import Request, urlopen
from zipfile import BadZipFile, ZIP_DEFLATED, ZipFile
import zlib


REPO = "mikecarper/Adafruit_nRF52_Bootloader_OTAFIX"
API = f"https://api.github.com/repos/{REPO}/releases"
RELEASE = f"https://github.com/{REPO}/releases"
TAG = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+-OTAFIX[0-9]+\.[0-9]+\.[0-9]+")
IMAGE_SIZE = 0xA000
CODE_LIMIT = 0x9F50
MANIFEST = 0x9FB4
CRC = 0x9FDC
KEY_MARKER = b"DFUPK256"


def fetch(url, limit=4 << 20):
    request = Request(url, headers={"User-Agent": "otafix-bootloader"})
    with urlopen(request, timeout=30) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError("release download exceeds expected size")
    return data


def release(tag=None):
    suffix = "latest" if tag is None else f"tags/{tag}"
    result = json.loads(fetch(f"{API}/{suffix}"))
    actual = result["tag_name"]
    if (tag is not None and tag != actual or result["draft"] or result["prerelease"]
            or not TAG.fullmatch(actual.removeprefix("S_"))
            or result["html_url"] != f"{RELEASE}/tag/{actual}"):
        raise ValueError("unexpected release metadata")
    return result


def release_asset(source, name):
    matches = [asset for asset in source["assets"] if asset["name"] == name]
    if len(matches) != 1:
        raise ValueError(f"release asset missing or ambiguous: {name}")
    asset = matches[0]
    url = f"{RELEASE}/download/{source['tag_name']}/{name}"
    if (not re.fullmatch(r"[A-Za-z0-9_.-]+", name) or asset["browser_download_url"] != url
            or not 0 < asset["size"] <= 4 << 20
            or not re.fullmatch(r"sha256:[0-9a-f]{64}", asset["digest"] or "")):
        raise ValueError(f"invalid release asset metadata: {name}")
    data = fetch(url, asset["size"])
    if len(data) != asset["size"] or "sha256:" + hashlib.sha256(data).hexdigest() != asset["digest"]:
        raise ValueError(f"release asset size or digest mismatch: {name}")
    return data, asset


def get_standard(tag, board):
    source = release(tag)
    manifest = json.loads(release_asset(source, "bootloader-manifest.json")[0])
    if manifest["tag"] != source["tag_name"] or manifest["repository"] != REPO:
        raise ValueError("standard bootloader manifest does not match the release")
    if board is None:
        return source["tag_name"], manifest["profiles"]
    matches = [profile for profile in manifest["profiles"] if profile["id"] == board]
    if len(matches) != 1:
        raise ValueError(f"unknown exact board profile {board!r}; use --list")
    profile = matches[0]
    file = profile["files"]["zip"]
    data, asset = release_asset(source, file["name"])
    if (file["url"], file["size"], "sha256:" + file["sha256"]) != (
            asset["browser_download_url"], asset["size"], asset["digest"]):
        raise ValueError("standard DFU ZIP differs from the board manifest")
    return source["tag_name"], profile, data


def bootloader_crc(image):
    return zlib.crc32(image[:CRC] + bytes(4) + image[CRC + 4:])


def bootloader_name(image):
    if (len(image) != IMAGE_SIZE or image[MANIFEST:MANIFEST + 8] != b"BLMFCRC1"
            or struct.unpack_from("<HHII", image, MANIFEST + 8) != (1, 44, 0xF4000, IMAGE_SIZE)
            or image[0x9FE0:0x9FE8] != b"BLM2SOFT"
            or struct.unpack_from("<I", image, CRC)[0] != bootloader_crc(image)):
        raise ValueError("invalid bootloader layout or whole-image CRC")
    return image[MANIFEST + 24:CRC].rstrip(b"\0").decode("ascii")


def personalize(template, standard, public_key, expected_name):
    with ZipFile(io.BytesIO(standard)) as archive:
        entries = archive.infolist()
        if len(entries) != 3 or len(set(archive.namelist())) != 3 or sum(
                entry.file_size for entry in entries) > 2 << 20:
            raise ValueError("invalid standard DFU ZIP")
        manifest = json.loads(archive.read("manifest.json"))
        dfu = manifest["manifest"]
        item = dfu["softdevice_bootloader"]
        payload = archive.read(item["bin_file"])
        init = bytearray(archive.read(item["dat_file"]))
    sd_size = item["sd_size"]
    if (dfu["dfu_version"] != 0.5 or sd_size <= 0 or item["bl_size"] != IMAGE_SIZE
            or len(payload) != sd_size + IMAGE_SIZE or len(init) < 12):
        raise ValueError("expected matching standard SoftDevice/bootloader ZIP")
    count, = struct.unpack_from("<H", init, 8)
    if len(init) != 12 + 2 * count or int.from_bytes(init[-2:], "little") != binascii.crc_hqx(payload, 0xFFFF):
        raise ValueError("invalid standard DFU init packet")
    original = payload[sd_size:]
    if (bootloader_name(template) != expected_name or bootloader_name(original) != expected_name
            or template[CODE_LIMIT:CRC] != original[CODE_LIMIT:CRC]
            or template[CRC + 4:] != original[CRC + 4:]):
        raise ValueError("signed-only template and standard ZIP differ in board, version or layout")
    code = template[:CODE_LIMIT]
    offset = code.find(KEY_MARKER) + len(KEY_MARKER)
    if offset < len(KEY_MARKER) or code.count(KEY_MARKER) != 1 or code[offset:offset + 64] != bytes(64):
        raise ValueError("expected exactly one empty P-256 public-key slot")
    image = bytearray(template)
    image[offset:offset + 64] = public_key
    struct.pack_into("<I", image, CRC, bootloader_crc(image))
    payload = payload[:sd_size] + image
    crc = binascii.crc_hqx(payload, 0xFFFF)
    struct.pack_into("<H", init, len(init) - 2, crc)
    if "init_packet_data" in item:
        item["init_packet_data"]["firmware_crc16"] = crc
    output = io.BytesIO()
    with ZipFile(output, "w", ZIP_DEFLATED) as archive:
        archive.writestr("manifest.json", json.dumps(manifest))
        archive.writestr(item["bin_file"], payload)
        archive.writestr(item["dat_file"], init)
    return output.getvalue(), image


def write_bootloader_hex(path, image):
    def record(address, kind, payload):
        data = struct.pack(">BHB", len(payload), address, kind) + payload
        return ":" + (data + bytes([-sum(data) & 0xFF])).hex().upper() + "\n"

    with path.open("w", encoding="ascii", newline="\n") as stream:
        stream.write(record(0, 4, b"\0\x0f"))
        for offset in range(0, IMAGE_SIZE, 16):
            stream.write(record(0x4000 + offset, 0, image[offset:offset + 16]))
        stream.write(record(0, 1, b""))


def sign_application(source, key_path):
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

    key = serialization.load_pem_private_key(key_path.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        raise ValueError("a P-256 private PEM is required to sign applications")
    with ZipFile(source) as archive:
        if len(archive.infolist()) != 3 or sum(entry.file_size for entry in archive.infolist()) > 2 << 20:
            raise ValueError("expected one application, its init packet and a DFU manifest")
        manifest = json.loads(archive.read("manifest.json"))
        dfu = manifest["manifest"]
        if set(dfu) != {"application", "dfu_version"} or dfu["dfu_version"] != 0.5:
            raise ValueError("expected an unsigned Legacy 0.5 application DFU ZIP")
        entry = dfu["application"]
        if set(archive.namelist()) != {"manifest.json", entry["bin_file"], entry["dat_file"]}:
            raise ValueError("application ZIP inventory differs from its manifest")
        firmware = archive.read(entry["bin_file"])
        init = archive.read(entry["dat_file"])
    if (not firmware or len(firmware) % 4 or len(init) < 14
            or len(init) != 12 + 2 * struct.unpack_from("<H", init, 8)[0]
            or int.from_bytes(init[:2], "little") not in (0x52, 0xFFFF)
            or int.from_bytes(init[-2:], "little") != binascii.crc_hqx(firmware, 0xFFFF)):
        raise ValueError("invalid unsigned nRF52 application DFU init packet")
    prefix = init[:-2] + struct.pack("<II32s", 2, len(firmware), hashlib.sha256(firmware).digest())
    if len(prefix) + 64 > 128:
        raise ValueError("signed DFU init packet exceeds the OTAFIX limit")
    r, sig_s = decode_dss_signature(key.sign(prefix, ec.ECDSA(hashes.SHA256())))
    signature = r.to_bytes(32, "big") + sig_s.to_bytes(32, "big")
    dfu["dfu_version"] = 0.8
    dfu["application"] = {"bin_file": "firmware.bin", "dat_file": "firmware.dat"}
    output = io.BytesIO()
    with ZipFile(output, "w", ZIP_DEFLATED) as archive:
        archive.writestr("manifest.json", json.dumps(manifest))
        archive.writestr("firmware.bin", firmware)
        archive.writestr("firmware.dat", prefix + signature)
    return output.getvalue()


def public_key(args):
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    if args.generate_key:
        key = ec.generate_private_key(ec.SECP256R1())
        fd = os.open(args.generate_key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as stream:
            stream.write(key.private_bytes(serialization.Encoding.PEM,
                                           serialization.PrivateFormat.PKCS8,
                                           serialization.NoEncryption()))
        print(f"Saved private key to {args.generate_key}")
    else:
        data = args.key.read_bytes()
        try:
            key = serialization.load_pem_private_key(data, password=None)
        except ValueError:
            key = serialization.load_pem_public_key(data)
    if isinstance(key, ec.EllipticCurvePrivateKey):
        key = key.public_key()
    if not isinstance(key, ec.EllipticCurvePublicKey) or key.curve.name != "secp256r1":
        raise ValueError("a P-256 private or public PEM key is required")
    return key.public_bytes(serialization.Encoding.X962,
                            serialization.PublicFormat.UncompressedPoint)[1:]


def flash_zip(output, port):
    subprocess.run(["adafruit-nrfutil", "dfu", "serial", "--package", str(output),
                    "--port", port, "--baudrate", "115200", "--singlebank"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", help="exact standard OTAFIX tag (defaults to Latest)")
    board = parser.add_mutually_exclusive_group(required=True)
    board.add_argument("--board", help="exact board profile")
    board.add_argument("--list", action="store_true", help="list standard board profiles")
    board.add_argument("--sign-application", type=Path, help="sign an unsigned Legacy application ZIP")
    parser.add_argument("--signed-only", action="store_true", help="require signed Nordic DFU updates")
    keys = parser.add_mutually_exclusive_group()
    keys.add_argument("--key", type=Path, help="P-256 private or public PEM")
    keys.add_argument("--generate-key", type=Path, help="create a new owner-only P-256 PEM")
    parser.add_argument("--output", type=Path, help="output DFU ZIP, or .mota with --mota-sign-key")
    parser.add_argument("--mota-sign-key", type=Path, help="trusted Ed25519 seed for a LoRa recovery package")
    parser.add_argument("--motatool", default="motatool", help="motatool executable for LoRa recovery")
    parser.add_argument("--port", help="flash the prepared ZIP via adafruit-nrfutil; plan to reinstall the app")
    args = parser.parse_args()
    if args.tag and not TAG.fullmatch(args.tag):
        parser.error("--tag must be an exact standard OTAFIX tag")
    if args.board and not re.fullmatch(r"[a-z0-9_]+", args.board):
        parser.error("invalid board profile")
    if args.sign_application and (not args.key or args.signed_only or args.mota_sign_key or args.tag):
        parser.error("--sign-application requires --key with a P-256 private PEM")
    if not args.sign_application and (args.signed_only != bool(args.key or args.generate_key)
                                     or (args.signed_only and args.list)):
        parser.error("--signed-only requires --key or --generate-key and an exact board")
    if args.mota_sign_key and (not args.signed_only or args.port):
        parser.error("--mota-sign-key is for signed-only LoRa recovery")
    try:
        if args.list:
            tag, profiles = get_standard(args.tag, None)
            print(tag)
            for profile in profiles:
                print(f"{profile['id']}\t{profile['label']}")
            return 0
        if args.sign_application:
            output = args.output or args.sign_application.with_name(args.sign_application.stem + "-signed.zip")
            data = sign_application(args.sign_application, args.key)
            with output.open("xb") as stream:
                stream.write(data)
            print(f"Prepared {output}")
            if args.port:
                flash_zip(output, args.port)
            return 0
        tag, profile, data = get_standard(args.tag, args.board)
        name = profile["files"]["zip"]["name"]
        if args.signed_only:
            template, _ = release_asset(release(f"S_{tag}"),
                                        f"{args.board}_bootloader-{tag}-secure-template.bin")
            key = public_key(args)
            data, image = personalize(template, data, key, profile["deviceName"])
            fingerprint = hashlib.sha256(key).hexdigest()[:16]
            name = f"{args.board}_{tag}-signed-{fingerprint}.zip"
        output = args.output or Path(name)
        if args.mota_sign_key:
            if args.output is None:
                output = output.with_suffix(".mota")
            if output.exists():
                raise FileExistsError(output)
            with tempfile.TemporaryDirectory() as directory:
                raw = Path(directory) / "bootloader.hex"
                write_bootloader_hex(raw, image)
                subprocess.run([args.motatool, "build-bootloader", "--fw", str(raw), "--board", args.board,
                                "--sign", str(args.mota_sign_key), "--out", str(output)], check=True)
        else:
            with output.open("xb") as stream:
                stream.write(data)
        print(f"Prepared {output}")
        if args.port:
            flash_zip(output, args.port)
    except (ValueError, OSError, KeyError, ImportError, BadZipFile, subprocess.CalledProcessError) as error:
        parser.exit(1, f"otafix-bootloader: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
