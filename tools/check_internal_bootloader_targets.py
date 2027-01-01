#!/usr/bin/env python3
"""Validate the internal-flash bootloader-update target inventory."""

from __future__ import annotations

import hashlib
import re
from pathlib import Path

from build_bootloader_mota_release import COMPILE_ONLY_BOARDS


ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "src" / "boards"


def cmake_value(text: str, key: str) -> str | None:
    match = re.search(rf"set\(\s*{re.escape(key)}\s+([^\s\)]+)", text)
    return match.group(1) if match else None


def define_hex(text: str, key: str) -> int:
    match = re.search(rf"^\s*#define\s+{re.escape(key)}\s+(0x[0-9A-Fa-f]+)", text, re.MULTILINE)
    if not match:
        raise ValueError(f"missing {key}")
    return int(match.group(1), 16)


def board_header(path: Path, visited: frozenset[Path] = frozenset()) -> str:
    """Read inherited board definitions without traversing arbitrary includes."""
    path = path.resolve()
    if path in visited or not path.is_relative_to(BOARDS.resolve()):
        raise ValueError(f"invalid board header include: {path}")
    text = path.read_text(encoding="ascii")
    return re.sub(
        r'^\s*#include\s+"([^"\n]+/board\.h)"\s*$',
        lambda match: board_header(path.parent / match.group(1), visited | {path}),
        text, flags=re.MULTILINE,
    )


def reviewed_rak_sd_profile(board: str, cmake: str, make: str) -> bool:
    """Permit only the exact additive RAK4631 SD/internal/NOR combination."""
    # Comments are not build settings; a stale commented flag must not grant
    # the geometry exception. Existing unrelated profile rules stay unchanged.
    cmake = "\n".join(line for line in cmake.splitlines()
                      if not line.lstrip().startswith("#"))
    make = "\n".join(line.split("#", 1)[0] for line in make.splitlines())
    if (cmake_value(cmake, "MOTA_RAK_SD_STORE") != "ON" and
            "-DMOTA_RAK_SD_STORE" not in make):
        return False
    required = ("RAK_SD_STORE", "RAK_AUTO_STORE", "QSPI_FLASH", "SD_CARD",
                "INTERNAL_BOOTLOADER_UPDATE")
    if (board != "wiscore_rak4631_auto" or
            cmake_value(cmake, "MCU_VARIANT") != "nrf52840" or
            any(cmake_value(cmake, "MOTA_" + feature) != "ON" or
                f"-DMOTA_{feature}=1" not in make for feature in required) or
            cmake_value(cmake, "MOTA_SD_DUAL_STORE") == "ON" or
            "-DMOTA_SD_DUAL_STORE" in make or
            cmake_value(cmake, "MOTA_SD_BOOTLOADER_UPDATE") == "ON" or
            "-DMOTA_SD_BOOTLOADER_UPDATE" in make or
            cmake_value(cmake, "MOTA_QSPI_BOOTLOADER_UPDATE") == "ON" or
            "-DMOTA_QSPI_BOOTLOADER_UPDATE" in make or
            cmake_value(cmake, "MOTA_RAM_ARENA_SIZE") not in ("65536", "0x10000", "0X10000") or
            not re.search(r"^MOTA_RAM_ARENA_SIZE\s*\??=\s*(?:65536|0[xX]10000)\s*$",
                          make, re.MULTILINE)):
        raise ValueError(f"{board}: unsafe combined RAK SD bootloader-update profile")
    return True


def main() -> int:
    targets: dict[int, tuple[str, bytes]] = {}
    enabled = 0

    for board_dir in sorted(path for path in BOARDS.iterdir() if path.is_dir()):
        cmake_path = board_dir / "board.cmake"
        make_path = board_dir / "board.mk"
        if not cmake_path.exists() or not make_path.exists():
            continue

        cmake = cmake_path.read_text(encoding="utf-8")
        make = make_path.read_text(encoding="utf-8")
        is_nrf52840 = cmake_value(cmake, "MCU_VARIANT") == "nrf52840"
        external = cmake_value(cmake, "MOTA_QSPI_FLASH") == "ON" or cmake_value(cmake, "MOTA_SD_CARD") == "ON"
        internal = cmake_value(cmake, "MOTA_INTERNAL_BOOTLOADER_UPDATE") == "ON"

        rak_sd = reviewed_rak_sd_profile(board_dir.name, cmake, make)
        adaptive = (cmake_value(cmake, "MOTA_RAK_AUTO_STORE") == "ON" and
                    cmake_value(cmake, "MOTA_QSPI_FLASH") == "ON" and
                    cmake_value(cmake, "MOTA_SD_CARD") != "ON")
        tower_dual = (board_dir.name == "heltec_mesh_tower_v2_sdcard" and
                      cmake_value(cmake, "MOTA_SD_DUAL_STORE") == "ON" and
                      cmake_value(cmake, "MOTA_SD_CARD") == "ON" and
                      cmake_value(cmake, "MOTA_SD_BOOTLOADER_UPDATE") == "ON" and
                      cmake_value(cmake, "MOTA_QSPI_FLASH") != "ON")
        if internal and (not is_nrf52840 or (external and not adaptive and not tower_dual and not rak_sd)):
            raise ValueError(f"{board_dir.name}: unsafe internal bootloader-update geometry")
        if is_nrf52840 and not external and not internal:
            raise ValueError(f"{board_dir.name}: internal-only nRF52840 target is not enabled")
        if not internal:
            continue
        if "-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1" not in make:
            raise ValueError(f"{board_dir.name}: Make/CMake internal-update flags disagree")

        name = cmake_value(cmake, "DEVICE_NAME")
        if (name is None or not 1 <= len(name) <= 15 or not name.isascii() or
                any(ord(char) < 0x21 or ord(char) > 0x7E for char in name)):
            raise ValueError(f"{board_dir.name}: DEVICE_NAME is not canonical printable ASCII")
        board_h = board_header(board_dir / "board.h")
        board_id = (define_hex(board_h, "USB_DESC_VID") << 16) | define_hex(board_h, "USB_DESC_UF2_PID")
        # Match src/otafix_board_id.h. Only the explicit, non-USB WM1110
        # development profile has a private board identity.
        if re.search(r"^\s*#define\s+OTAFIX_SWD_ONLY\b", board_h, re.MULTILINE):
            if (board_dir.name != "wio_wm1110" or name != "WM1110_OTA" or board_id or
                    define_hex(board_h, "USB_DESC_CDC_ONLY_PID") or
                    cmake_value(cmake, "OTAFIX_BOARD_QUALIFICATION_PENDING") != "ON" or
                    "add_compile_definitions(OTAFIX_WM1110_SWD=1)" not in cmake or
                    "-DOTAFIX_WM1110_SWD=1" not in make or
                    define_hex(board_h, "OTAFIX_SWD_BOARD_ID") != 0x574D1110):
                raise ValueError(f"{board_dir.name}: invalid SWD identity or USB descriptors")
            board_id = define_hex(board_h, "OTAFIX_SWD_BOARD_ID")
        if board_dir.name in COMPILE_ONLY_BOARDS and board_id == 0:
            continue
        if board_id in (0, 0xFFFFFFFF):
            raise ValueError(f"{board_dir.name}: invalid manifest board ID")

        hw_id = f"NRF_BL_{board_id:08X}_{name}".encode("ascii").ljust(32, b"\0")
        if len(hw_id) != 32:
            raise ValueError(f"{board_dir.name}: canonical hardware ID exceeds 32 bytes")
        target = int.from_bytes(hashlib.sha256(hw_id).digest()[:4], "little")
        if target in (0, 0xFFFFFFFF):
            raise ValueError(f"{board_dir.name}: invalid derived target ID")
        if target in targets:
            previous, previous_hw = targets[target]
            aliases = {frozenset(("wiscore_rak3401", "wiscore_rak3401_auto")),
                       frozenset(("heltec_mesh_tower_v2", "heltec_mesh_tower_v2_sdcard")),
                       frozenset(("wiscore_rak4631_board", "wiscore_rak4631_auto"))}
            if hw_id != previous_hw or frozenset((board_dir.name, previous)) not in aliases:
                raise ValueError(f"target collision: {board_dir.name} and {previous} both use {target:08X}")
        else:
            targets[target] = (board_dir.name, hw_id)
        enabled += 1
        print(f"{board_dir.name:44} {target:08X} {hw_id.rstrip(bytes([0])).decode('ascii')}")

    if enabled == 0:
        raise ValueError("no internal bootloader-update targets found")
    print(f"internal bootloader target inventory: {enabled} profiles, {len(targets)} unique targets")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
