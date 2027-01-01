#!/usr/bin/env python3
"""Regression tests for the qualified bootloader mOTA release inventory."""

from __future__ import annotations

import argparse
import hashlib
import io
import importlib.util
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "build_bootloader_mota_release.py"
SPEC = importlib.util.spec_from_file_location("build_bootloader_mota_release", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
release = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = release
SPEC.loader.exec_module(release)
FIELD_SCRIPT = ROOT / "tools" / "build_gat562_field_kit.py"
FIELD_SPEC = importlib.util.spec_from_file_location(
    "build_gat562_field_kit", FIELD_SCRIPT
)
assert FIELD_SPEC is not None and FIELD_SPEC.loader is not None
field = importlib.util.module_from_spec(FIELD_SPEC)
sys.modules[FIELD_SPEC.name] = field
FIELD_SPEC.loader.exec_module(field)
CHECK_SPEC = importlib.util.spec_from_file_location(
    "check_field_firmware", ROOT / "tools" / "check_field_firmware.py"
)
assert CHECK_SPEC is not None and CHECK_SPEC.loader is not None
check_field = importlib.util.module_from_spec(CHECK_SPEC)
CHECK_SPEC.loader.exec_module(check_field)


def cmake_value(text: str, key: str) -> str:
    match = re.search(rf"set\(\s*{re.escape(key)}\s+([^\s\)]+)", text)
    if match is None:
        raise AssertionError(f"missing CMake value {key}")
    return match.group(1)


def define_hex(text: str, key: str) -> int:
    match = re.search(
        rf"^\s*#define\s+{re.escape(key)}\s+(0x[0-9A-Fa-f]+)",
        text,
        re.MULTILINE,
    )
    if match is None:
        raise AssertionError(f"missing C define {key}")
    return int(match.group(1), 16)


class QualifiedReleaseInventoryTest(unittest.TestCase):
    def test_inventory_covers_every_release_board(self) -> None:
        boards = {path.name for path in release.source_directories(ROOT / "src" / "boards")}
        self.assertEqual(set(release.QUALIFIED_BOARDS), boards - release.LEGACY_RAK_PROFILES - release.RETIRED_NORMAL_PROFILES - release.PENDING_BOARDS - release.SWD_ONLY_BOARDS)
        self.assertEqual(len(release.QUALIFIED_BOARDS), len(boards) - len(release.LEGACY_RAK_PROFILES | release.RETIRED_NORMAL_PROFILES | release.PENDING_BOARDS | release.SWD_ONLY_BOARDS))
        self.assertEqual({name for name in release.QUALIFIED_BOARDS if name.startswith("wiscore_rak")},
                         {"wiscore_rak3401_auto", "wiscore_rak4631_auto"})

    def test_only_combined_tower_is_published_but_both_compile(self) -> None:
        self.assertNotIn("heltec_mesh_tower_v2", release.QUALIFIED_BOARDS)
        self.assertIn("heltec_mesh_tower_v2_sdcard", release.QUALIFIED_BOARDS)
        self.assertIn("heltec_mesh_tower_v2", release.ci_boards(production=True))
        mapping = json.loads((ROOT / "docs/bootloader_profiles.json").read_text())
        self.assertEqual({item["id"] for item in mapping["profiles"]}, set(release.QUALIFIED_BOARDS))
        self.assertIn("heltec_mesh_tower_v2", {item["id"] for item in mapping["unavailableProfiles"]})

    def test_normal_release_uploads_use_the_canonical_inventory(self) -> None:
        workflow = (ROOT / ".github/workflows/githubci.yml").read_text(encoding="ascii")
        self.assertIn("from build_bootloader_mota_release import QUALIFIED_BOARDS", workflow)
        self.assertIn("steps.release-profile.outputs.publish == 'true'", workflow)
        spec = importlib.util.spec_from_file_location(
            "rak_labels", ROOT / "tools/label_rak4631_release_assets.py")
        labels = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(labels)
        tag = "v0.11.0-OTAFIX2.4.10"
        base = f"wiscore_rak4631_auto_bootloader-{tag}"
        assets = [{"name": name} for name in (
            f"update-{base}_mbr.uf2", f"{base}_s140_6.1.1.hex", f"{base}_s140_6.1.1.zip")]
        result = labels.asset_labels(assets, tag)
        self.assertEqual(len(result), 3)
        self.assertTrue(all("(4631_DFU)" in label for label in result.values()))
        for board, version in (("heltec_t096", "6.1.1"), ("wiscore_rak3401_auto", "6.1.1"),
                               ("wiscore_rak4631_auto", "6.1.1"), ("t1000_e", "7.3.0")):
            prefix = f"{board}_bootloader-{tag}"
            upgrade, combined = prefix + "-bl.zip", f"{prefix}_s140_{version}.zip"
            pair = [{"name": upgrade}]
            if board != "wiscore_rak4631_auto":
                pair.append({"name": combined})
            result = labels.asset_labels(assets + pair, tag)
            self.assertIn(f"DFU upgrade, keeps S140 {version}", result[upgrade])
            self.assertIn("use -bl.zip", result[combined])

    def test_unconfigured_new_board_blocks_release(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / "new_board"
            board.mkdir()
            (board / "board.cmake").write_text("set(MCU_VARIANT nrf52840)\n")
            (board / "board.mk").write_text("")
            with self.assertRaisesRegex(ValueError, "missing exact"):
                release.release_boards(root)

    def test_empty_git_leftover_is_ignored_but_partial_port_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / "retired_empty_directory"
            board.mkdir()
            self.assertEqual((), release.source_directories(root))
            (board / "board.h").write_text("/* incomplete new source port */\n")
            self.assertEqual((board,), release.source_directories(root))
            with self.assertRaises(FileNotFoundError):
                release.release_boards(root)

    def test_adaptive_profile_requires_matching_make_and_qspi_flags(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / "wiscore_rak4631_auto"
            board.mkdir()
            (board / "board.cmake").write_text(
                "set(MCU_VARIANT nrf52840)\nset(MOTA_RAK_AUTO_STORE ON)\n"
                "set(MOTA_QSPI_FLASH ON)\nset(MOTA_INTERNAL_BOOTLOADER_UPDATE ON)\n")
            (board / "board.mk").write_text(
                "CFLAGS += -DMOTA_RAK_AUTO_STORE=1\n"
                "CFLAGS += -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1\n")
            self.assertEqual(release.release_boards(root), ("wiscore_rak4631_auto",))
            (board / "board.mk").write_text("")
            with self.assertRaisesRegex(ValueError, "inconsistent adaptive"):
                release.release_boards(root)

    def test_combined_tower_requires_exact_board_and_matching_backends(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / "heltec_mesh_tower_v2_sdcard"
            board.mkdir()
            cmake = (ROOT / "src/boards/heltec_mesh_tower_v2_sdcard/board.cmake").read_text()
            make = (ROOT / "src/boards/heltec_mesh_tower_v2_sdcard/board.mk").read_text()
            (board / "board.cmake").write_text(cmake)
            (board / "board.mk").write_text(make)
            self.assertEqual(release.release_boards(root), (board.name,))
            for flag in ("SD_DUAL_STORE", "SD_CARD", "INTERNAL_BOOTLOADER_UPDATE", "SD_BOOTLOADER_UPDATE"):
                (board / "board.mk").write_text(make.replace(f"-DMOTA_{flag}=1", ""))
                with self.assertRaises(ValueError):
                    release.release_boards(root)
            (board / "board.mk").write_text(make)
            for change in (cmake.replace("set(MOTA_SD_DUAL_STORE ON)", ""),
                           cmake.replace("set(MOTA_SD_CARD ON)", ""),
                           cmake + "\nset(MOTA_QSPI_FLASH ON)\n"):
                (board / "board.cmake").write_text(change)
                with self.assertRaises(ValueError):
                    release.release_boards(root)
            (board / "board.cmake").write_text(cmake)
            board.rename(root / "unqualified_tower")
            with self.assertRaisesRegex(ValueError, "inconsistent combined"):
                release.release_boards(root)

    def test_combined_rak_sd_inventory_requires_exact_board_flags_and_arena(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            board = root / "wiscore_rak4631_auto"
            board.mkdir()
            original = ROOT / "src/boards/wiscore_rak4631_auto"
            cmake = (original / "board.cmake").read_text()
            make = (original / "board.mk").read_text()
            def write(cmake_text=cmake, make_text=make):
                (board / "board.cmake").write_text(cmake_text)
                (board / "board.mk").write_text(make_text)
            write()
            self.assertEqual((board.name,), release.release_boards(root))
            for flag in ("RAK_SD_STORE", "RAK_AUTO_STORE", "QSPI_FLASH", "SD_CARD",
                         "INTERNAL_BOOTLOADER_UPDATE"):
                with self.subTest(flag=flag, build="CMake"):
                    write(cmake.replace(f"set(MOTA_{flag} ON)", ""))
                    with self.assertRaises(ValueError):
                        release.release_boards(root)
                with self.subTest(flag=flag, build="Make"):
                    write(make_text=make.replace(f"-DMOTA_{flag}=1", ""))
                    with self.assertRaises(ValueError):
                        release.release_boards(root)
            for changed in (cmake.replace("MOTA_RAM_ARENA_SIZE 65536", "MOTA_RAM_ARENA_SIZE 0"),
                            cmake + "\nset(MOTA_SD_DUAL_STORE ON)\n",
                            cmake + "\nset(MOTA_SD_BOOTLOADER_UPDATE ON)\n",
                            cmake + "\nset(MOTA_QSPI_BOOTLOADER_UPDATE ON)\n",
                            cmake.replace("nrf52840", "nrf52833")):
                write(changed)
                with self.assertRaises(ValueError):
                    release.release_boards(root)
            for changed in (make.replace("MOTA_RAM_ARENA_SIZE ?= 65536", "MOTA_RAM_ARENA_SIZE ?= 0"),
                            make + "\nCFLAGS += -DMOTA_SD_DUAL_STORE=1\n",
                            make + "\nCFLAGS += -DMOTA_SD_BOOTLOADER_UPDATE=1\n",
                            make + "\nCFLAGS += -DMOTA_QSPI_BOOTLOADER_UPDATE=1\n"):
                write(make_text=changed)
                with self.assertRaises(ValueError):
                    release.release_boards(root)
            write()
            board = board.rename(root / "wiscore_rak3401_auto")
            with self.assertRaisesRegex(ValueError, "inconsistent combined RAK"):
                release.release_boards(root)

    def test_gat562_exact_internal_profile_is_qualified(self) -> None:
        self.assertIn("gat562", release.QUALIFIED_BOARDS)

        board_dir = ROOT / "src" / "boards" / "gat562"
        cmake = (board_dir / "board.cmake").read_text(encoding="ascii")
        make = (board_dir / "board.mk").read_text(encoding="ascii")
        header = (board_dir / "board.h").read_text(encoding="ascii")

        self.assertEqual(cmake_value(cmake, "MCU_VARIANT"), "nrf52840")
        self.assertEqual(cmake_value(cmake, "DEVICE_NAME"), "GAT562_DFU")
        self.assertEqual(
            cmake_value(cmake, "MOTA_INTERNAL_BOOTLOADER_UPDATE"), "ON"
        )
        self.assertIn("-DDEVICE_NAME='\"GAT562_DFU\"'", make)
        self.assertIn("-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1", make)

        board_id = (
            define_hex(header, "USB_DESC_VID") << 16
        ) | define_hex(header, "USB_DESC_UF2_PID")
        self.assertEqual(board_id, 0x239A0029)

        hardware_id = b"NRF_BL_239A0029_GAT562_DFU".ljust(32, b"\0")
        target_id = int.from_bytes(
            hashlib.sha256(hardware_id).digest()[:4], "little"
        )
        self.assertEqual(target_id, 0xD50D2D44)

        softdevice = (
            ROOT
            / "lib"
            / "softdevice"
            / "s140_nrf52_6.1.1"
            / "s140_nrf52_6.1.1_softdevice.hex"
        )
        reader = ROOT / "tools" / "softdevice_fwid.py"
        fwid = subprocess.run(
            [sys.executable, str(reader), str(softdevice)],
            check=True,
            capture_output=True,
            text=True,
        ).stdout.strip()
        app_base = subprocess.run(
            [sys.executable, str(reader), str(softdevice), "--app-base"],
            check=True,
            capture_output=True,
            text=True,
        ).stdout.strip()
        self.assertEqual(fwid, "0x00B6")
        self.assertEqual(app_base, "0x00026000")

    def test_workflow_and_signing_guide_pin_the_same_motatool(self) -> None:
        workflow = (ROOT / ".github" / "workflows" / "githubci.yml").read_text(
            encoding="ascii"
        )
        guide = (ROOT / "docs" / "mota_signing.md").read_text(encoding="ascii")
        workflow_pin = re.search(
            r"repository: mikecarper/motatool\s+ref: ([0-9a-f]{40})",
            workflow,
        )
        guide_pin = re.search(r"git checkout ([0-9a-f]{40})", guide)
        self.assertIsNotNone(workflow_pin)
        self.assertIsNotNone(guide_pin)
        self.assertEqual(workflow_pin.group(1), guide_pin.group(1))

    def test_gat562_field_kit_is_phone_driven_and_exact_target_only(self) -> None:
        self.assertEqual(field.GAT562_BOARD, "gat562")
        self.assertEqual(field.GAT562_TARGET, "0xD50D2D44")
        self.assertEqual(field.GAT562_NAME, "GAT562_DFU")
        self.assertEqual(
            field.GAT562_HARDWARE_ID, "NRF_BL_239A0029_GAT562_DFU"
        )
        package = {
            "file": "update-gat562_bootloader-0.11.0-OTAFIX2.4.6.mota",
            "merkle_root": "A1B2C3D4",
            "image_sha256": "0123456789abcdef" * 4,
        }
        text = field.recipe("2.4.6", "0.11.0-OTAFIX2.4.6", package)
        self.assertIn("target=D50D2D44", text)
        self.assertIn("name=GAT562_DFU", text)
        self.assertIn("STOP for `4631_DFU`", text)
        self.assertIn("remote GAT562 repeater", text)
        self.assertIn("The remote GAT562 is NOT connected by USB", text)
        self.assertIn("XIAO Full Companion", text)
        self.assertIn("second GAT562", text)
        self.assertIn("Neither source option stages", text)
        self.assertIn("XIAO's 2 MB external flash is not used", text)
        self.assertIn("Pull** beside MID `A1B2C3D4`", text)
        self.assertIn("ota bootloader install A1B2C3D4 0123456789ABCDEF", text)
        self.assertNotIn("--target-serial", text)

    def test_release_workflow_omits_open_field_kit(self) -> None:
        workflow = (ROOT / ".github" / "workflows" / "githubci.yml").read_text(
            encoding="ascii"
        )
        self.assertNotIn("  field-firmware:", workflow)
        self.assertNotIn("repository: mikecarper/meshcore-open", workflow)
        self.assertNotIn("flutter build apk", workflow)
        self.assertNotIn("tools/build_gat562_field_kit.py", workflow)
        self.assertNotIn("field-kit.zip", workflow)
        self.assertNotIn(".apk", workflow)
        self.assertIn("  bootloader-mota:", workflow)
        self.assertIn("needs: build", workflow)
        self.assertIn("tools/build_bootloader_mota_release.py", workflow)
        self.assertIn(
            "needs: [build, feature-builds, bootloader-mota, recovery-bundle]",
            workflow,
        )
        self.assertEqual(workflow.count("pattern: bootloader-*"), 2)

    def test_field_builder_emits_one_checked_gat562_directory(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            release_dir = root / "release"
            package_dir = release_dir / "mota"
            package_dir.mkdir(parents=True)
            package_name = (
                "update-gat562_bootloader-0.11.0-OTAFIX2.4.6.mota"
            )
            package_blob = b"mOTA" + bytes(41326)
            package = {
                "board": "gat562",
                "file": package_name,
                "size": len(package_blob),
                "sha256": hashlib.sha256(package_blob).hexdigest(),
                "target_id": "0xD50D2D44",
                "firmware_version": "0x020406FF",
                "hardware_id": "NRF_BL_239A0029_GAT562_DFU",
                "merkle_root": "A1B2C3D4",
                "image_sha256": "01" * 32,
                "codec": "full",
            }
            manifest = {
                "release": "OTAFIX 2.4.6",
                "tag": "0.11.0-OTAFIX2.4.6",
                "packed_bootloader_version": "0x020406FF",
                "signing_public_key": field.OFFICIAL_PUBLIC_KEY,
                "package_format": 3,
                "package_count": 1,
                "packages": [package],
            }
            (release_dir / "manifest.json").write_text(
                json.dumps(manifest), encoding="ascii"
            )
            (release_dir / "OTAFIX_MOTA_SIGNING_PUBLIC_KEY.txt").write_text(
                field.OFFICIAL_PUBLIC_KEY + "\n", encoding="ascii"
            )
            (package_dir / package_name).write_bytes(package_blob)

            apk = root / field.ANDROID_APK_NAME
            with zipfile.ZipFile(apk, "w") as archive:
                archive.writestr(
                    "AndroidManifest.xml",
                    "com.meshcore.meshcore_open.otafixfield\0"
                    "MeshCore Open OTAFIX Field".encode("utf-16le"),
                )
                archive.writestr("classes.dex", b"dex")
                archive.writestr("lib/arm64-v8a/libapp.so", b"app")
                archive.writestr("lib/arm64-v8a/libflutter.so", b"flutter")

            def fake_full_companion(
                names: tuple[str, str, str],
                artifact_target: str,
                application_start: int,
                softdevice_id: int,
                receiver: bool = False,
            ) -> dict[str, Path]:
                uf2_name, zip_name, capabilities_name = names
                firmware = b"\0".join(
                    (
                        field.MESHCORE_BUILD_VERSION.encode("ascii"),
                        b"14518fc2-7e7a-4d84-8cae-6664b0234cf2",
                        b"2bfaa1ee-7030-459a-b65a-e7cfd5b09735",
                        b"acf38a51-dd58-4dce-917f-0b1135e41b1a",
                        b"Bluetooth mOTA source",
                    )
                )
                if receiver:
                    firmware = b"\0".join((
                        field.MESHCORE_BUILD_VERSION.encode("ascii"),
                        artifact_target.encode("ascii"),
                        b"invalid in-place patch geometry",
                        b"OTA: status",
                        b"ERR usage: ota bootloader install <MID8> <HASH16>",
                    ))
                zip_path = root / zip_name
                with zipfile.ZipFile(zip_path, "w") as archive:
                    archive.writestr("firmware.bin", firmware)
                    archive.writestr("firmware.dat", b"test")
                    archive.writestr(
                        "manifest.json",
                        json.dumps(
                            {
                                "manifest": {
                                    "application": {
                                        "bin_file": "firmware.bin",
                                        "dat_file": "firmware.dat",
                                        "init_packet_data": {
                                            "softdevice_req": [softdevice_id]
                                        },
                                    }
                                }
                            }
                        ),
                    )
                padded = firmware + b"\xff" * (-len(firmware) % 256)
                total = len(padded) // 256
                uf2 = bytearray()
                for number in range(total):
                    block = bytearray(512)
                    struct.pack_into(
                        "<IIIIIIII",
                        block,
                        0,
                        0x0A324655,
                        0x9E5D5157,
                        0x2000,
                        application_start + number * 256,
                        256,
                        number,
                        total,
                        0xADA52840,
                    )
                    block[32:288] = padded[number * 256 : (number + 1) * 256]
                    struct.pack_into("<I", block, 508, 0x0AB16F30)
                    uf2.extend(block)
                uf2_path = root / uf2_name
                uf2_path.write_bytes(uf2)
                capabilities_path = root / capabilities_name
                capabilities_path.write_text(
                    json.dumps(
                        {
                            "artifact_target": artifact_target,
                            "verified": True,
                            "capabilities": ["ota.update.lora"] if receiver else [
                                "profile.full",
                                "companion.temp_radio",
                                "companion.ota_cli",
                                "companion.bluetooth",
                                "companion.ble_mota_source",
                            ],
                        }
                    ),
                    encoding="ascii",
                )
                return {
                    uf2_name: uf2_path,
                    zip_name: zip_path,
                    capabilities_name: capabilities_path,
                }

            xiao_paths = fake_full_companion(
                (
                    field.XIAO_COMPANION_UF2,
                    field.XIAO_COMPANION_ZIP,
                    field.XIAO_COMPANION_CAPABILITIES,
                ),
                "Xiao_nrf52_companion_radio_full",
                0x27000,
                291,
            )
            gat562_source_paths = fake_full_companion(
                (
                    field.GAT562_SOURCE_UF2,
                    field.GAT562_SOURCE_ZIP,
                    field.GAT562_SOURCE_CAPABILITIES,
                ),
                "GAT562_30S_Mesh_Kit_companion_radio_full",
                0x26000,
                182,
            )

            receiver_paths = fake_full_companion(
                (field.GAT562_RECEIVER_UF2, field.GAT562_RECEIVER_ZIP,
                 field.GAT562_RECEIVER_CAPABILITIES),
                field.GAT562_RECEIVER_TARGET, 0x26000, 182, receiver=True,
            )
            check_field.check(root)
            check_field.check(root, verify=True)
            provenance_path = root / "FIELD-FIRMWARE.json"
            provenance = provenance_path.read_bytes()
            provenance_path.write_bytes(provenance.replace(
                field.MESHCORE_COMMIT.encode("ascii"), b"0" * 40
            ))
            with self.assertRaisesRegex(ValueError, "does not match"):
                check_field.check(root, verify=True)
            provenance_path.write_bytes(provenance)

            # Reject stale/wrong-board/missing receiver capability evidence.
            capability_path = receiver_paths[field.GAT562_RECEIVER_CAPABILITIES]
            capability_blob = capability_path.read_bytes()
            for change in ({"verified": False}, {"artifact_target": "wrong"},
                           {"capabilities": ["companion.ble_mota_source"]}):
                with self.subTest(receiver_manifest=change):
                    metadata = json.loads(capability_blob)
                    metadata.update(change)
                    capability_path.write_text(json.dumps(metadata), encoding="ascii")
                    with self.assertRaisesRegex(ValueError, "capabilities"):
                        check_field.check(root, verify=True)
            capability_path.write_bytes(capability_blob)

            receiver_uf2 = receiver_paths[field.GAT562_RECEIVER_UF2]
            receiver_uf2_blob = receiver_uf2.read_bytes()
            damaged = bytearray(receiver_uf2_blob)
            damaged[32] ^= 1
            receiver_uf2.write_bytes(damaged)
            with self.assertRaisesRegex(ValueError, "different images"):
                check_field.check(root, verify=True)
            receiver_uf2.write_bytes(receiver_uf2_blob)

            # A self-consistent ZIP/UF2 pair from an older revision still fails.
            old_version = b"v1.17.1-dev-51ce1f8f"
            receiver_uf2.write_bytes(receiver_uf2_blob.replace(
                field.MESHCORE_BUILD_VERSION.encode("ascii"), old_version
            ))
            receiver_zip = receiver_paths[field.GAT562_RECEIVER_ZIP]
            receiver_zip_blob = receiver_zip.read_bytes()
            with zipfile.ZipFile(io.BytesIO(receiver_zip_blob)) as archive:
                contents = [(name, archive.read(name)) for name in archive.namelist()]
            field.write_zip(receiver_zip, [
                (name, blob.replace(field.MESHCORE_BUILD_VERSION.encode("ascii"),
                                    old_version)) for name, blob in contents
            ])
            with self.assertRaisesRegex(ValueError, "firmware identity"):
                check_field.check(root, verify=True)
            receiver_zip.write_bytes(receiver_zip_blob)
            receiver_uf2.write_bytes(receiver_uf2_blob)
            check_field.check(root, verify=True)
            args = argparse.Namespace(
                release_dir=release_dir,
                android_apk=apk,
                xiao_companion_uf2=xiao_paths[field.XIAO_COMPANION_UF2],
                xiao_companion_zip=xiao_paths[field.XIAO_COMPANION_ZIP],
                xiao_companion_capabilities=xiao_paths[
                    field.XIAO_COMPANION_CAPABILITIES
                ],
                gat562_source_uf2=gat562_source_paths[field.GAT562_SOURCE_UF2],
                gat562_source_zip=gat562_source_paths[field.GAT562_SOURCE_ZIP],
                gat562_source_capabilities=gat562_source_paths[
                    field.GAT562_SOURCE_CAPABILITIES
                ],
                gat562_receiver_uf2=receiver_paths[
                    field.GAT562_RECEIVER_UF2
                ],
                gat562_receiver_zip=receiver_paths[
                    field.GAT562_RECEIVER_ZIP
                ],
                gat562_receiver_capabilities=receiver_paths[
                    field.GAT562_RECEIVER_CAPABILITIES
                ],
                tag="0.11.0-OTAFIX2.4.6",
            )
            with mock.patch.object(field, "parse_args", return_value=args):
                self.assertEqual(field.main(), 0)

            kit = release_dir / "GAT562-OTAFIX-2.4.6-LoRa-field-kit.zip"
            prefix = "GAT562-OTAFIX-2.4.6-LoRa-field-kit/"
            with zipfile.ZipFile(kit) as archive:
                names = set(archive.namelist())
                self.assertIn(prefix + "README.txt", names)
                self.assertIn(prefix + "SHA256SUMS", names)
                self.assertIn(prefix + "FIELD-COMPONENTS.json", names)
                self.assertIn(prefix + f"mota/{package_name}", names)
                self.assertIn(
                    prefix + f"android/{field.ANDROID_APK_NAME}", names
                )
                self.assertIn(
                    prefix + f"companion/{field.XIAO_COMPANION_ZIP}", names
                )
                self.assertIn(
                    prefix + f"companion/{field.GAT562_SOURCE_ZIP}", names
                )
                self.assertIn(
                    prefix
                    + f"target-prerequisite/{field.GAT562_RECEIVER_ZIP}",
                    names,
                )
                self.assertNotIn(prefix + "run-gat562-lora-update.sh", names)
                components = json.loads(
                    archive.read(prefix + "FIELD-COMPONENTS.json")
                )
                self.assertEqual(
                    components["meshcore_open"]["commit"],
                    field.MESHCORE_OPEN_COMMIT,
                )
                self.assertEqual(
                    components["gat562_30s_receiver_prerequisite"]["commit"],
                    field.MESHCORE_COMMIT,
                )
                self.assertIn(
                    field.GAT562_RECEIVER_CAPABILITIES,
                    components["gat562_30s_receiver_prerequisite"]["files"],
                )
                self.assertFalse(
                    components["transfer_model"][
                        "source_external_storage_required"
                    ]
                )
                self.assertEqual(
                    components["transfer_model"]["source_bridge_buffer_bytes"],
                    256,
                )
            inner_path = release_dir / "GAT562-OTAFIX-2.4.6-LoRa-bundle.zip"
            inner_blob = inner_path.read_bytes()
            with zipfile.ZipFile(io.BytesIO(inner_blob)) as inner:
                inner_manifest = json.loads(inner.read("manifest.json"))
                self.assertEqual(inner_manifest["package_count"], 1)
                self.assertEqual(inner_manifest["packages"][0]["board"], "gat562")


if __name__ == "__main__":
    unittest.main(verbosity=2)
