#!/usr/bin/env python3
"""Build and verify the qualified OTAFIX bootloader mOTA release bundle."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import zipfile


# Historical profiles remain buildable and available in the recovery archive.
# Normal releases offer one adaptive image for each physical RAK model.
LEGACY_RAK_PROFILES = frozenset((
    "wiscore_rak3401", "wiscore_rak3401_rak13302_w25q16",
    "wiscore_rak4631_board", "wiscore_rak4631_board_rak15001_slot_c",
    "wiscore_rak4631_w25q16",
))

# Keep historical source targets buildable, but do not publish a second Tower
# image now that the SD-primary profile supports both storage backends.
# Both deployed XIAO identities accept the standard 0044 image. Retain
# the old 0045 source target for qualification and historical recovery.
MERGED_XIAO_PROFILE = "xiao_nrf52840_ble_sense"
RETIRED_NORMAL_PROFILES = frozenset(("heltec_mesh_tower_v2", MERGED_XIAO_PROFILE))

SWD_ONLY_BOARDS = frozenset(("wio_wm1110",))
# These test targets have intentionally invalid factory USB identities.
COMPILE_ONLY_BOARDS = frozenset(("thinknode_m4", "thinknode_m8"))


def source_directories(root: Path) -> tuple[Path, ...]:
    """Ignore empty directories left by Git branch switches, never partial ports."""
    return tuple(path for path in sorted(root.iterdir())
                 if path.is_dir() and any(path.iterdir()))


def pending_boards(root: Path = Path(__file__).resolve().parents[1] / "src" / "boards") -> frozenset[str]:
    """Build source-verified ports in CI without publishing untested board images."""
    return frozenset(path.name for path in source_directories(root) if
                     "set(OTAFIX_BOARD_QUALIFICATION_PENDING ON)" in
                     (path / "board.cmake").read_text(encoding="ascii"))


def release_boards(root: Path = Path(__file__).resolve().parents[1] / "src" / "boards") -> tuple[str, ...]:
    """Require complete release coverage, never silently omit a new board."""
    boards = []
    for directory in source_directories(root):
        cmake = (directory / "board.cmake").read_text(encoding="ascii")
        make = (directory / "board.mk").read_text(encoding="ascii")
        if ("set(OTAFIX_SWD_ONLY ON)" in cmake) != (directory.name in SWD_ONLY_BOARDS):
            raise ValueError(f"{directory.name}: unexpected SWD-only selection")
        if directory.name in SWD_ONLY_BOARDS:
            continue
        if (directory.name in COMPILE_ONLY_BOARDS and
                "set(OTAFIX_BOARD_QUALIFICATION_PENDING ON)" not in cmake):
            raise ValueError(f"{directory.name}: compile-only board requires a pending marker")
        # The reviewed RAK4631 exception keeps the historical adaptive identity
        # and adds SD only through its supplemental runtime capability marker.
        # Source inventory admission is not proof that an older release image
        # implements SD: consumers must still validate MOTASDRA on the device.
        rak_sd = "set(MOTA_RAK_SD_STORE ON)" in cmake
        if rak_sd:
            required = ("RAK_SD_STORE", "RAK_AUTO_STORE", "QSPI_FLASH", "SD_CARD",
                        "INTERNAL_BOOTLOADER_UPDATE")
            if (directory.name != "wiscore_rak4631_auto" or
                    any(f"set(MOTA_{name} ON)" not in cmake or
                        f"-DMOTA_{name}=1" not in make for name in required) or
                    "set(MOTA_SD_DUAL_STORE ON)" in cmake or
                    "-DMOTA_SD_DUAL_STORE" in make or
                    "set(MOTA_SD_BOOTLOADER_UPDATE ON)" in cmake or
                    "-DMOTA_SD_BOOTLOADER_UPDATE" in make or
                    "set(MOTA_QSPI_BOOTLOADER_UPDATE ON)" in cmake or
                    "-DMOTA_QSPI_BOOTLOADER_UPDATE" in make or
                    not re.search(r"set\(MOTA_RAM_ARENA_SIZE\s+(?:65536|0[xX]10000)(?:\s|\))", cmake) or
                    not re.search(r"^MOTA_RAM_ARENA_SIZE\s*\??=\s*(?:65536|0[xX]10000)\s*$", make, re.MULTILINE)):
                raise ValueError(f"{directory.name}: inconsistent combined RAK SD profile")
        elif "-DMOTA_RAK_SD_STORE" in make:
            raise ValueError(f"{directory.name}: inconsistent combined RAK SD profile")
        # Adaptive RAK application storage coexists with internal-only
        # bootloader staging. Both build systems must select that exact path.
        if "set(MOTA_RAK_AUTO_STORE ON)" in cmake:
            if ("-DMOTA_RAK_AUTO_STORE=1" not in make or
                    "set(MOTA_QSPI_FLASH ON)" not in cmake or
                    "set(MOTA_INTERNAL_BOOTLOADER_UPDATE ON)" not in cmake or
                    "set(MOTA_QSPI_BOOTLOADER_UPDATE ON)" in cmake or
                    "set(MOTA_SD_BOOTLOADER_UPDATE ON)" in cmake):
                raise ValueError(f"{directory.name}: inconsistent adaptive bootloader profile")
        backends = [name for name in ("INTERNAL", "QSPI", "SD")
                    if f"set(MOTA_{name}_BOOTLOADER_UPDATE ON)" in cmake]
        tower_dual = "set(MOTA_SD_DUAL_STORE ON)" in cmake
        if tower_dual and (directory.name != "heltec_mesh_tower_v2_sdcard" or
                           backends != ["INTERNAL", "SD"] or
                           "set(MOTA_SD_CARD ON)" not in cmake or
                           "set(MOTA_QSPI_FLASH ON)" in cmake or
                           "-DMOTA_SD_CARD=1" not in make or
                           "-DMOTA_SD_DUAL_STORE=1" not in make):
            raise ValueError(f"{directory.name}: inconsistent combined Tower profile")
        if (rak_sd and backends != ["INTERNAL"]) or (
                not (tower_dual or rak_sd) and len(backends) != 1) or "set(MCU_VARIANT nrf52840)" not in cmake:
            raise ValueError(f"{directory.name}: missing exact bootloader mOTA profile")
        if any(f"-DMOTA_{backend}_BOOTLOADER_UPDATE=1" not in make for backend in backends):
            raise ValueError(f"{directory.name}: Make/CMake bootloader mOTA disagreement")
        if (directory.name not in LEGACY_RAK_PROFILES | RETIRED_NORMAL_PROFILES and
                "set(OTAFIX_BOARD_QUALIFICATION_PENDING ON)" not in cmake):
            boards.append(directory.name)
    if not boards:
        raise ValueError("empty bootloader release inventory")
    return tuple(boards)


QUALIFIED_BOARDS = release_boards()
PENDING_BOARDS = pending_boards()


def ci_boards(*, production: bool = False) -> tuple[str, ...]:
    """Compile pending ports only in qualification CI, not production builds."""
    root = Path(__file__).resolve().parents[1] / "src" / "boards"
    return tuple(path.name for path in source_directories(root) if
                 (not production or path.name not in PENDING_BOARDS | SWD_ONLY_BOARDS))


TAG_PATTERN = re.compile(
    r"^(?:v?[0-9]+\.[0-9]+\.[0-9]+-)?"
    r"OTAFIX(?P<major>[0-9]+)\.(?P<minor>[0-9]+)\.(?P<patch>[0-9]+)"
    r"(?:-preview\.(?P<preview>[0-9]+))?$"
)

MOTA_SIZE = 41330
MOTA_MAGIC = b"mOTA"
MOTA_FORMAT_BOOTLOADER = 3
MOTA_FLAGS_BOOTLOADER = 0x07
MOTA_CODEC_FULL = 0
MOTA_HEADER_SIZE = 8


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts-dir", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--motatool", required=True, type=Path)
    parser.add_argument("--sign-key", required=True, type=Path)
    parser.add_argument("--public-key", required=True, type=Path)
    parser.add_argument("--tag", required=True)
    return parser.parse_args()


def version_from_tag(tag: str) -> tuple[str, str, int]:
    match = TAG_PATTERN.fullmatch(tag)
    if match is None:
        raise ValueError(f"not a canonical OTAFIX release tag: {tag!r}")

    major, minor, patch = (
        int(match.group(name)) for name in ("major", "minor", "patch")
    )
    preview_text = match.group("preview")
    channel = 0xFF if preview_text is None else int(preview_text)
    if any(value > 0xFF for value in (major, minor, patch, channel)):
        raise ValueError("OTAFIX version components must fit one byte")
    if preview_text is not None and not 1 <= channel <= 0xFE:
        raise ValueError("preview channel must be in 1..254")

    packed = (major << 24) | (minor << 16) | (patch << 8) | channel
    label = f"{major}.{minor}.{patch}"
    if preview_text is not None:
        label += f"-preview.{channel}"
    assertion = f"{major}.{minor}.{patch}.{channel}"
    return label, assertion, packed


def run(command: list[str]) -> None:
    subprocess.run(command, check=True)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_package(path: Path, board: str, expected_version: int,
                  expected_signer: bytes) -> dict[str, object]:
    blob = path.read_bytes()
    if len(blob) != MOTA_SIZE:
        raise ValueError(f"{path.name}: expected {MOTA_SIZE} bytes, got {len(blob)}")
    if blob[:4] != MOTA_MAGIC or struct.unpack_from("<I", blob, 4)[0] != len(blob):
        raise ValueError(f"{path.name}: invalid mOTA header")

    manifest = memoryview(blob)[MOTA_HEADER_SIZE:]
    format_ver, flags, hash_algo = manifest[0], manifest[1], manifest[2]
    target_id, fw_version, image_size, payload_size = struct.unpack_from(
        "<IIII", manifest, 3
    )
    block_size_log2 = manifest[19]
    merkle_root = bytes(manifest[20:24])
    image_hash = bytes(manifest[24:56])
    codec = manifest[56]
    hw_id = bytes(manifest[57:89]).rstrip(b"\0").decode("ascii")
    base_hash = bytes(manifest[89:97])
    signer = bytes(manifest[97:129])

    expected = (
        format_ver == MOTA_FORMAT_BOOTLOADER
        and flags == MOTA_FLAGS_BOOTLOADER
        and hash_algo == 0x12
        and fw_version == expected_version
        and image_size == 0xA000
        and payload_size == 0xA000
        and block_size_log2 == 10
        and codec == MOTA_CODEC_FULL
        and base_hash == bytes(8)
        and signer == expected_signer
    )
    if not expected:
        raise ValueError(f"{path.name}: bootloader package contract mismatch")

    return {
        "board": board,
        "file": path.name,
        "size": len(blob),
        "sha256": hashlib.sha256(blob).hexdigest(),
        "target_id": f"0x{target_id:08X}",
        "firmware_version": f"0x{fw_version:08X}",
        "hardware_id": hw_id,
        "merkle_root": merkle_root.hex().upper(),
        "image_sha256": image_hash.hex(),
        "codec": "full",
    }


def add_to_zip(archive: zipfile.ZipFile, path: Path, name: str) -> None:
    info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = 0o100644 << 16
    archive.writestr(info, path.read_bytes())


def main() -> int:
    args = parse_args()
    version_label, version_assertion, packed_version = version_from_tag(args.tag)
    public_text = args.public_key.read_text(encoding="ascii").strip()
    if not re.fullmatch(r"[0-9A-Fa-f]{64}", public_text):
        raise ValueError("public key must be exactly 32 bytes of hexadecimal")
    public_bytes = bytes.fromhex(public_text)

    if not args.motatool.is_file() or not args.sign_key.is_file():
        raise FileNotFoundError("motatool or signing key is missing")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    package_dir = args.output_dir / "mota"
    package_dir.mkdir(exist_ok=True)
    if any(package_dir.iterdir()):
        raise ValueError(f"package directory is not empty: {package_dir}")

    packages: list[Path] = []
    for board in QUALIFIED_BOARDS:
        matches = sorted(args.artifacts_dir.glob(f"{board}_bootloader-{args.tag}_s140_*.hex"))
        if len(matches) != 1:
            raise ValueError(
                f"{board}: expected one exact-tag bootloader HEX, found {len(matches)}"
            )
        output = package_dir / f"update-{board}_bootloader-{args.tag}.mota"
        run([
            str(args.motatool),
            "build-bootloader",
            "--fw", str(matches[0]),
            "--board", board,
            "--sign", str(args.sign_key),
            "--fw-version", version_assertion,
            "--out", str(output),
        ])
        packages.append(output)

    run([
        str(args.motatool),
        "verify",
        *map(str, packages),
        "--pub", str(args.public_key),
    ])

    inventory = [
        parse_package(path, board, packed_version, public_bytes)
        for board, path in zip(QUALIFIED_BOARDS, packages)
    ]
    inventory_path = args.output_dir / "manifest.json"
    inventory_path.write_text(
        json.dumps(
            {
                "release": f"OTAFIX {version_label}",
                "tag": args.tag,
                "packed_bootloader_version": f"0x{packed_version:08X}",
                "signing_public_key": public_text.upper(),
                "package_format": 3,
                "package_count": len(inventory),
                "packages": inventory,
            },
            indent=2,
        ) + "\n",
        encoding="ascii",
    )

    checksums_path = args.output_dir / "SHA256SUMS"
    checksums_path.write_text(
        "".join(f"{sha256(path)}  mota/{path.name}\n" for path in packages),
        encoding="ascii",
    )

    public_output = args.output_dir / "OTAFIX_MOTA_SIGNING_PUBLIC_KEY.txt"
    public_output.write_text(public_text.upper() + "\n", encoding="ascii")
    readme_path = args.output_dir / "README.txt"
    readme_path.write_text(
        f"""OTAFIX {version_label} signed bootloader mOTA packages

These are full, exact-board, format-3 bootloader packages. They update any
compatible older self-update-capable bootloader to {version_label}; the package
does not contain or require a source-version delta.

Official signing public key:
{public_text.upper()}

Trust the key once on the device console:
ota key add {public_text.upper()}

Then follow the explicit bootloader installation workflow. Always select the
exact board and storage profile. The historical internal-only MeshTower
profile is no longer included. Its shared wire target ID does not make the
combined SD-primary package a compatible cross-profile LoRa update.

The default combined MeshTower profile is heltec_mesh_tower_v2_sdcard. It
preserves the existing SD identity and 0x09 update contract, adding internal
staging as an optional capability. Existing self-update-capable SD units keep
their signed SD upgrade path. Internal-only units require a one-time local
installation of the normal combined image via USB/BLE DFU or SWD, not a
recovery bridge. The SD-card update path does not require an R_ recovery
image. Compatible MeshCore firmware
defaults SD on; set sdcard off followed by reboot disables card use and selects
internal staging. Never cross-flash a .mota based only on the shared target ID.

For USB recovery, copy the board's UF2 onto the drive as a new file.
Save CURRENT.UF2 to back up the installed application and SoftDevice.
On builds with populated USB information files, INFO_UF2.TXT identifies
the bootloader, board and SoftDevice.
For USB and Bluetooth update options, see the README for this release.
https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/{args.tag}/README.md

New QSPI profiles need a compatible MeshCore application and a locally
installed self-update-capable bootloader before their first remote update.
The live application must fit below the temporary 0xE0000 scratch range;
oversized applications are rejected before erase. SenseCAP Solar P1 retains
its SCAP_DFU carrier identity and is not interchangeable with XIAO_DFU.

The gat562 profile covers the GAT562 30S Kit, Mesh Tracker Pro, EVB Pro / 30S
Pod, and Solar Relay carriers. It does not cover the GAT562 Mesh Watch 13,
which has populated QSPI flash and requires a separate exact storage profile.
An older GAT562 bootloader reporting legacy 4631_DFU needs a one-time local
USB/BLE DFU or SWD migration to the exact GAT562 bootloader before it can use
remote gat562 packages; exact identity matching cannot perform that migration.

Every package is exactly {MOTA_SIZE} bytes, signed, board-bound, and verified
against the public key. See manifest.json and SHA256SUMS for the inventory.
Never install a bootloader package on a similarly named board.

RAK3401 and RAK4631 each have one normal image, named *_auto. They retain the
standard 3401_DFU / 4631_DFU identities and internal bootloader staging, so
standard OTAFIX 2.4.9 board devices can install them directly through this
signed update flow. External application storage is optional. Older
*_AUTO_DFU and dedicated external-storage identities require local recovery;
the separate recovery ZIP preserves bridges for those installed identities.
""",
        encoding="ascii",
    )

    bundle = args.output_dir / f"OTAFIX-{version_label}-bootloader-mota.zip"
    with zipfile.ZipFile(bundle, "w") as archive:
        for path in (readme_path, public_output, inventory_path, checksums_path):
            add_to_zip(archive, path, path.name)
        for path in packages:
            add_to_zip(archive, path, f"mota/{path.name}")

    bundle_checksum = args.output_dir / f"{bundle.name}.sha256"
    bundle_checksum.write_text(f"{sha256(bundle)}  {bundle.name}\n", encoding="ascii")
    print(f"Built and verified {len(packages)} packages in {bundle}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
