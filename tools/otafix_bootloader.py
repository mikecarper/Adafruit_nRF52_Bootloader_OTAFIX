#!/usr/bin/env python3
"""Download a standard OTAFIX DFU ZIP or personalize a signed-only bootloader."""

import argparse
import binascii
from getpass import getpass
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import unicodedata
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
P256_ORDER = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
# Keep this domain and the scrypt parameters stable across the browser and CLI.
PASSWORD_DOMAIN = b"OTAFIX P-256 password v2"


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
    version = tuple(map(int, source["tag_name"].split("OTAFIX")[1].split(".")))
    preserve = version >= (2, 4, 25) or (
        version >= (2, 4, 23) and board in {"heltec_t096", "wiscore_rak3401_auto"})
    file = profile["files"].get("bootloaderZip" if preserve else "zip")
    prefix = f"{board}_bootloader-{source['tag_name']}"
    if preserve:
        if not file or file["name"] != prefix + "-bl.zip":
            raise ValueError("expected the exact board's bootloader-only ZIP")
    elif not file or not re.fullmatch(re.escape(prefix) + r"_s140_\d+\.\d+\.\d+\.zip", file["name"]):
        raise ValueError("expected the exact board's combined S140 ZIP")
    data, asset = release_asset(source, file["name"])
    if (file["url"], file["size"], "sha256:" + file["sha256"]) != (
            asset["browser_download_url"], asset["size"], asset["digest"]):
        raise ValueError("standard DFU ZIP differs from the board manifest")
    return source["tag_name"], {**profile, "download": file}, data


def bootloader_crc(image):
    return zlib.crc32(image[:CRC] + bytes(4) + image[CRC + 4:])


def bootloader_name(image):
    if (len(image) != IMAGE_SIZE or image[MANIFEST:MANIFEST + 8] != b"BLMFCRC1"
            or struct.unpack_from("<HHII", image, MANIFEST + 8) != (1, 44, 0xF4000, IMAGE_SIZE)
            or image[0x9FE0:0x9FE8] != b"BLM2SOFT"
            or struct.unpack_from("<I", image, CRC)[0] != bootloader_crc(image)):
        raise ValueError("invalid bootloader layout or whole-image CRC")
    return image[MANIFEST + 24:CRC].rstrip(b"\0").decode("ascii")


def preserves_stack(payload):
    # External-only QSPI loaders never borrow S140 pages. Their exact v3
    # storage flags and whole-bank marker replace the resident stack marker.
    qspi = b"MOTABLDR" + struct.pack("<HHI", 3, 13, 0x0E)
    return b"MOTASD06" in payload or (
        b"MC2BANK1" in payload and payload.count(qspi) == 1 and payload.index(qspi) % 4 == 0)


def personalize(template, standard, public_key, expected_name):
    with ZipFile(io.BytesIO(standard)) as archive:
        entries = archive.infolist()
        if len(entries) != 3 or len(set(archive.namelist())) != 3 or sum(
                entry.file_size for entry in entries) > 2 << 20:
            raise ValueError("invalid standard DFU ZIP")
        manifest = json.loads(archive.read("manifest.json"))
        dfu = manifest["manifest"]
        standalone = "bootloader" in dfu
        kind = "bootloader" if standalone else "softdevice_bootloader"
        if set(dfu) != {"dfu_version", kind}:
            raise ValueError("expected one bootloader component")
        item = dfu[kind]
        payload = archive.read(item["bin_file"])
        init = bytearray(archive.read(item["dat_file"]))
    sd_size = 0 if standalone else item["sd_size"]
    if (dfu["dfu_version"] != 0.5
            or (standalone and ("sd_size" in item or "bl_size" in item or not preserves_stack(payload)))
            or (not standalone and (sd_size <= 0 or item["bl_size"] != IMAGE_SIZE))
            or len(payload) != sd_size + IMAGE_SIZE or len(init) < 12):
        raise ValueError("expected matching standard bootloader ZIP")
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

    key = (serialization.load_pem_private_key(key_path.read_bytes(), password=None)
           if key_path else prompt_password_key())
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
    device, revision, version, count = struct.unpack_from("<HHIH", init)
    digest = hashlib.sha256(firmware).digest()
    prefix = init[:-2] + struct.pack("<II32s", 2, len(firmware), digest)
    if len(prefix) + 64 > 128:
        raise ValueError("signed DFU init packet exceeds the OTAFIX limit")
    r, sig_s = decode_dss_signature(key.sign(prefix, ec.ECDSA(hashes.SHA256())))
    signature = r.to_bytes(32, "big") + sig_s.to_bytes(32, "big")
    dfu["dfu_version"] = 0.8
    # Rebuild the manifest from the actual signed fields. Legacy clients
    # compare it with the binary init packet before starting a transfer.
    dfu["application"] = {
        "bin_file": "firmware.bin",
        "dat_file": "firmware.dat",
        "init_packet_data": {
            "device_type": device,
            "device_revision": revision,
            "application_version": version,
            "softdevice_req": list(struct.unpack_from(f"<{count}H", init, 10)),
            "ext_packet_id": 2,
            "firmware_length": len(firmware),
            "firmware_hash": digest.hex(),
            "init_packet_ecds": signature.hex(),
        },
    }
    output = io.BytesIO()
    with ZipFile(output, "w", ZIP_DEFLATED) as archive:
        archive.writestr("manifest.json", json.dumps(manifest))
        archive.writestr("firmware.bin", firmware)
        archive.writestr("firmware.dat", prefix + signature)
    return output.getvalue()


def derive_dfu_key(phrase):
    from cryptography.hazmat.primitives.asymmetric import ec

    password = unicodedata.normalize("NFC", phrase).encode("utf-8")
    if not 1 <= len(password) <= 4096:
        raise ValueError("enter a passphrase of 1 to 4096 UTF-8 bytes")
    material = hashlib.scrypt(password, salt=PASSWORD_DOMAIN, n=65536, r=8, p=2, dklen=32,
                              maxmem=96 << 20)
    scalar = int.from_bytes(material, "big") % (P256_ORDER - 1) + 1
    return ec.derive_private_key(scalar, ec.SECP256R1())


def prompt_password_key():
    if not os.isatty(0):
        raise ValueError("password entry requires an interactive terminal")
    return derive_dfu_key(getpass("Password or sentence: "))


def public_key(args):
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    destination = args.generate_key or args.passphrase_key
    if destination:
        key = prompt_password_key() if args.passphrase_key else ec.generate_private_key(ec.SECP256R1())
        fd = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as stream:
            stream.write(key.private_bytes(serialization.Encoding.PEM,
                                           serialization.PrivateFormat.PKCS8,
                                           serialization.NoEncryption()))
        print(f"Saved private key to {destination}")
    elif args.password:
        key = prompt_password_key()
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
    keys.add_argument("--password", action="store_true", help="prompt for a password or sentence")
    keys.add_argument("--passphrase-key", type=Path, help="derive a P-256 key from a password and write its private PEM")
    parser.add_argument("--output", type=Path, help="output DFU ZIP, or .mota with --mota-sign-key")
    parser.add_argument("--mota-sign-key", type=Path, help="trusted Ed25519 seed for a LoRa recovery package")
    parser.add_argument("--motatool", default="motatool", help="motatool executable for LoRa recovery")
    parser.add_argument("--port", help="flash the prepared ZIP via adafruit-nrfutil; plan to reinstall the app")
    args = parser.parse_args()
    if args.tag and not TAG.fullmatch(args.tag):
        parser.error("--tag must be an exact standard OTAFIX tag")
    if args.board and not re.fullmatch(r"[a-z0-9_]+", args.board):
        parser.error("invalid board profile")
    if args.sign_application and (not (args.key or args.password)
                                  or args.signed_only or args.mota_sign_key or args.tag):
        parser.error("--sign-application requires a private PEM with --key or a password with --password")
    if not args.sign_application and (args.signed_only != bool(args.key or args.generate_key or args.passphrase_key or args.password)
                                     or (args.signed_only and args.list)):
        parser.error("--signed-only requires an exact board and a key source")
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
        name = profile["download"]["name"]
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
