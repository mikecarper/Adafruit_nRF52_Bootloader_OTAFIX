#!/usr/bin/env python3
"""Regression tests for the isolated all-board qualification helper."""

from __future__ import annotations

import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
SPEC = importlib.util.spec_from_file_location(
    "otafix_build_all", ROOT / "tools" / "build_all.py"
)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError("could not load tools/build_all.py")
BUILD_ALL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILD_ALL)


class BuildAllTest(unittest.TestCase):
    def test_toolchain_preflight_resolves_and_reuses_each_selected_release(self) -> None:
        boards = ["heltec_t096", "heltec_t114", "wiscore_rak4631_auto"]
        with mock.patch.object(BUILD_ALL, "preferred_release", side_effect=lambda board:
                               "15.3.Rel1" if board == boards[-1] else "14.2.Rel1"), \
             mock.patch.object(BUILD_ALL, "toolchain_prefix", side_effect=lambda board, release:
                               "/" + release + "/arm-none-eabi-") as prefixes, \
             mock.patch.object(BUILD_ALL.shutil, "which", side_effect=lambda name: name), \
             mock.patch.object(BUILD_ALL, "compiler_version", side_effect=lambda compiler:
                               ((15, 3), "15.3.1") if "15.3" in compiler else ((14, 2), "14.2.1")):
            result = BUILD_ALL.require_toolchains(boards)
        self.assertEqual(2, prefixes.call_count)
        self.assertEqual(result[boards[0]], result[boards[1]])
        self.assertIn("15.3.Rel1", result[boards[-1]][0])

    def test_override_keeps_the_combined_rak_minimum(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "15.3.Rel1"):
            BUILD_ALL.require_toolchains(["wiscore_rak4631_auto"], "14.2.Rel1")

    def test_bad_compiler_is_rejected_before_any_output_cleanup_or_board_job(self) -> None:
        with mock.patch.object(sys, "argv", ["build_all.py"]), \
             mock.patch.object(BUILD_ALL, "require_toolchains", side_effect=RuntimeError("compiler unavailable")) as check, \
             mock.patch.object(BUILD_ALL.shutil, "rmtree") as remove, \
             mock.patch.object(BUILD_ALL, "build_board") as build, \
             mock.patch.object(sys, "stderr", io.StringIO()):
            self.assertEqual(2, BUILD_ALL.main())
        self.assertIn("wiscore_rak4631_auto", check.call_args.args[0])
        remove.assert_not_called()
        build.assert_not_called()

    def test_exclusions_are_explicit_and_require_known_boards(self) -> None:
        with mock.patch.object(sys, "argv", ["build_all.py", "--exclude-board", "thinknode_m8"]):
            args = BUILD_ALL.parse_args()
        self.assertEqual(args.exclude_board, ["thinknode_m8"])
        with mock.patch.object(sys, "argv", ["build_all.py", "--exclude-board", "typo"]), \
             mock.patch.object(sys, "stderr", io.StringIO()), self.assertRaises(SystemExit):
            BUILD_ALL.parse_args()

    def test_secure_profile_is_isolated_and_requires_a_test_version(self) -> None:
        with mock.patch.object(sys, "argv", ["build_all.py", "--secure-dfu-test", "--test-version", "0x02040709"]):
            args = BUILD_ALL.parse_args()
        self.assertTrue(args.secure_dfu_test)
        self.assertEqual(args.build_root, Path("_build-secure-dfu"))
        for flags in (["--secure-dfu-test"],
                      ["--secure-dfu-test", "--test-version", "0x02040709", "--recovery-allow-all-boards"]):
            with mock.patch.object(sys, "argv", ["build_all.py", *flags]), \
                 mock.patch.object(sys, "stderr", io.StringIO()), self.assertRaises(SystemExit):
                BUILD_ALL.parse_args()

    def test_secure_flag_is_passed_to_build_and_output_lookup(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            build = root / "build-heltec_t096"
            build.mkdir()
            (build / "secure.out").write_bytes(b"test")
            def fake_run(command, **kwargs):
                self.assertIn("SECURE_DFU_TEST=1", command)
                self.assertIn("CROSS_COMPILE=/qualified/arm-none-eabi-", command)
                self.assertIn("RECOVERY_ALLOW_ALL_BOARDS=0", command)
                self.assertIn("MOTA_BOOTLOADER_TEST_BUILD=1", command)
                output = "OUT_NAME = secure\n" if command[-1] == "print-OUT_NAME" else "built\n"
                return subprocess.CompletedProcess(command, 0, stdout=output)
            with mock.patch.object(BUILD_ALL.subprocess, "run", side_effect=fake_run), \
                 mock.patch.object(BUILD_ALL, "image_sizes", return_value=(40000, 35000)):
                result = BUILD_ALL.build_board("heltec_t096", 1, "0x02040709", "size", root,
                                               secure_dfu_test=True,
                                               compiler_prefix="/qualified/arm-none-eabi-")
            self.assertTrue(result[1], result[-1])

    def test_recovery_defaults_are_isolated_and_opt_in(self) -> None:
        with mock.patch.object(sys, "argv", ["build_all.py"]):
            normal = BUILD_ALL.parse_args()
        with mock.patch.object(sys, "argv", ["build_all.py", "--recovery-allow-all-boards"]):
            recovery = BUILD_ALL.parse_args()
        self.assertFalse(normal.recovery_allow_all_boards)
        self.assertEqual(Path("_build"), normal.build_root)
        self.assertTrue(recovery.recovery_allow_all_boards)
        self.assertEqual(Path("_build-recovery-allow-all"), recovery.build_root)

    def test_recovery_build_collects_only_its_own_profile(self) -> None:
        with tempfile.TemporaryDirectory(prefix="otafix-recovery-") as temporary:
            build_root = Path(temporary)
            board_build = build_root / "build-gat562"
            board_build.mkdir()
            current = board_build / "gat562-recovery-allow-all.out"
            current.write_bytes(b"recovery")

            def fake_run(command, **kwargs):
                self.assertIn("RECOVERY_ALLOW_ALL_BOARDS=1", command)
                self.assertIn(f"BIN={ROOT / '_bin' / 'recovery-allow-all' / 'gat562'}", command)
                if command[-1] == "copy-artifact":
                    self.assertEqual(["all", "copy-artifact"], command[-2:])
                    return subprocess.CompletedProcess(command, 0, stdout="build ok\n")
                self.assertEqual("print-OUT_NAME", command[-1])
                return subprocess.CompletedProcess(command, 0, stdout="OUT_NAME = gat562-recovery-allow-all\n")

            with mock.patch.object(BUILD_ALL.subprocess, "run", side_effect=fake_run), \
                 mock.patch.object(BUILD_ALL, "image_sizes", return_value=(123, 45)) as sizes:
                result = BUILD_ALL.build_board("gat562", 1, None, "size", build_root, True)
            self.assertTrue(result[1], result[-1])
            sizes.assert_called_once_with("size", current)

    def test_normal_build_measures_current_packed_image_with_stale_artifacts_present(self) -> None:
        with tempfile.TemporaryDirectory(prefix="otafix-build-all-") as temporary:
            build_root = Path(temporary)
            board_build = build_root / "build-heltec_t096"
            board_build.mkdir()
            current = board_build / "current-release.out"
            stale = board_build / "stale-old-version.out"
            current.write_bytes(b"current")
            stale.write_bytes(b"stale")

            calls: list[list[object]] = []

            def fake_run(command, **kwargs):
                calls.append(command)
                if command[-1] == "all":
                    return subprocess.CompletedProcess(command, 0, stdout="build ok\n")
                if command[-1] == "print-OUT_NAME":
                    self.assertIn("print-OTAFIX_PACKED_CODE", command)
                    return subprocess.CompletedProcess(
                        command, 0, stdout="OTAFIX_PACKED_CODE = 1\nOUT_NAME = current-release\n"
                    )
                raise AssertionError(f"unexpected command: {command}")

            with mock.patch.object(BUILD_ALL.subprocess, "run", side_effect=fake_run), \
                 mock.patch.object(BUILD_ALL, "image_sizes", return_value=(123, 45)) as sizes:
                result = BUILD_ALL.build_board(
                    "heltec_t096", 1, None, "arm-none-eabi-size", build_root
                )

            self.assertTrue(result[1], result[-1])
            self.assertEqual((123, 45), result[3:5])
            sizes.assert_called_once_with("arm-none-eabi-size", current, packed=True)
            self.assertEqual(2, len(calls))
            self.assertIn(f"BUILD={board_build}", calls[0])
            self.assertIn(f"PYTHON={sys.executable}", calls[0])
            self.assertIn("RECOVERY_ALLOW_ALL_BOARDS=0", calls[0])
            for command in calls:
                for flag in ("SECURE_DFU_TEST=", "SIGNED_FW=", "DUAL_BLE_DFU=",
                             "MOTA_BOOTLOADER_TEST_BUILD=", "MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE="):
                    self.assertFalse(any(str(arg).startswith(flag) for arg in command), command)

    def test_never_substitutes_a_stale_output_for_a_missing_current_one(self) -> None:
        with tempfile.TemporaryDirectory(prefix="otafix-build-all-") as temporary:
            build_root = Path(temporary)
            board_build = build_root / "build-heltec_t114"
            board_build.mkdir()
            (board_build / "stale-old-version.out").write_bytes(b"stale")

            def fake_run(command, **kwargs):
                output = (
                    "OUT_NAME = missing-current\n"
                    if command[-1] == "print-OUT_NAME"
                    else "build ok\n"
                )
                return subprocess.CompletedProcess(command, 0, stdout=output)

            with mock.patch.object(BUILD_ALL.subprocess, "run", side_effect=fake_run), \
                 mock.patch.object(BUILD_ALL, "image_sizes") as sizes:
                result = BUILD_ALL.build_board(
                    "heltec_t114", 1, None, "arm-none-eabi-size", build_root
                )

            self.assertFalse(result[1])
            self.assertIn("expected current output", result[-1])
            sizes.assert_not_called()


if __name__ == "__main__":
    unittest.main(verbosity=2)
