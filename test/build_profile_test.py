#!/usr/bin/env python3
"""Host regression for Make build-profile cache invalidation and CI lineage."""

from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = ROOT / "Makefile"
WORKFLOW = ROOT / ".github" / "workflows" / "githubci.yml"
QUALIFICATION_VERSION = "0x02040A05"


FAKE_TOOL = r"""#!/usr/bin/env python3
import os
from pathlib import Path
import sys

args = sys.argv[1:]
if "-dumpfullversion" in args or "-dumpversion" in args:
    print(os.environ.get("OTAFIX_FAKE_GCC_VERSION", "15.3.1"))
    raise SystemExit(0)

def option_value(option):
    try:
        return args[args.index(option) + 1]
    except (ValueError, IndexError):
        return None

output = option_value("-o")
if output is None:
    raise SystemExit(0)

kind = "compile" if "-c" in args else "link"
output_path = Path(output)
output_path.parent.mkdir(parents=True, exist_ok=True)
output_path.write_bytes((kind + "\n").encode("ascii"))

depfile = option_value("-MF")
if depfile is not None:
    depfile_path = Path(depfile)
    depfile_path.parent.mkdir(parents=True, exist_ok=True)
    depfile_path.write_text(f"{output}:\n", encoding="utf-8")

with Path(os.environ["OTAFIX_FAKE_CC_LOG"]).open("a", encoding="utf-8") as stream:
    stream.write(f"{kind}\t{output}\n")
"""


class CiReleaseWorkflowTest(unittest.TestCase):
    def test_ci_releases_only_after_publication_and_dispatch_stays_build_only(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        events, jobs = workflow.split("\njobs:\n", 1)
        self.assertIn("  release:\n    types:\n      - published\n", events)
        self.assertIn("workflow_dispatch:\n    inputs:\n      release_build:", events)
        self.assertIn('test "$GITHUB_REF_TYPE" = tag', jobs)
        self.assertIn("github.event_name == 'workflow_dispatch' && inputs.release_build", jobs)
        release_job = jobs.split("\n  release:\n", 1)[1]
        release_gate = release_job.split("\n    needs:", 1)[0]
        self.assertIn("github.event_name == 'release'", release_gate)
        self.assertNotIn("workflow_dispatch", release_gate)


class BuildProfileTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tempdir = tempfile.TemporaryDirectory(prefix="otafix-profile-")
        self.work = Path(self.tempdir.name)
        self.build = self.work / "build"
        self.bin = self.work / "bin"
        self.log = self.work / "compiler.log"
        self.tool_prefix = self.work / "fake-arm-none-eabi-"

        gcc = Path(f"{self.tool_prefix}gcc")
        gcc.write_text(FAKE_TOOL, encoding="utf-8")
        gcc.chmod(0o755)
        for tool in ("size", "objcopy", "as", "gdb"):
            Path(f"{self.tool_prefix}{tool}").symlink_to(gcc)

        self.env = os.environ.copy()
        for inherited_make_var in (
            "MAKEFLAGS",
            "MFLAGS",
            "MAKELEVEL",
            "MAKEOVERRIDES",
            "SD_NAME",
            "SD_VERSION",
            "SIGNED_FW",
            "SIGNED_FW_QX",
            "SIGNED_FW_QY",
            "DUALBANK_FW",
            "DUAL_BLE_DFU",
            "SECURE_DFU_TEST",
            "SECURE_DFU_RAK3401_TEST",
            "FORCE_UF2",
            "DEFAULT_TO_OTA_DFU",
            "RECOVERY_ALLOW_ALL_BOARDS",
            "DEBUG",
            "DFU_USB_ENUMERATION_TIMEOUT_MS",
            "MOTA_RAM_ARENA_SIZE",
            "MOTA_RESIDENT_CONFIG",
            "MOTA_PREAPP_PAGES",
            "MOTA_GP37_FIELD",
            "USE_NFCT",
            "ANT_LICENSE_KEY",
            "CFLAGS",
            "ASFLAGS",
            "LDFLAGS",
            "LIBS",
        ):
            self.env.pop(inherited_make_var, None)
        self.env["OTAFIX_FAKE_CC_LOG"] = str(self.log)

        self.common = [
            "make",
            "--no-print-directory",
            f"BOARD=heltec_t096",
            f"BUILD={self.build}",
            f"BIN={self.bin}",
            f"CROSS_COMPILE={self.tool_prefix}",
            f"PYTHON={sys.executable}",
            "MOTA_BOOTLOADER_TEST_BUILD=1",
            f"MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE={QUALIFICATION_VERSION}",
        ]

    def tearDown(self) -> None:
        self.tempdir.cleanup()

    def make(self, target: str, *variables: str) -> subprocess.CompletedProcess[str]:
        result = subprocess.run(
            [*self.common, *variables, target],
            cwd=ROOT,
            env=self.env,
            check=False,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if result.returncode:
            print(result.stdout, result.stderr, file=sys.stderr)
            raise subprocess.CalledProcessError(result.returncode, result.args,
                                                output=result.stdout, stderr=result.stderr)
        return result

    def make_variable(self, name: str, *variables: str) -> str:
        result = self.make(f"print-{name}", *variables)
        prefix = f"{name} = "
        for line in reversed(result.stdout.splitlines()):
            if line.startswith(prefix):
                return line[len(prefix) :]
        self.fail(f"make did not print {name}:\n{result.stdout}\n{result.stderr}")

    def profile(self, *variables: str) -> tuple[Path, str]:
        self.make("build-profile", *variables)
        stamp = Path(self.make_variable("PROFILE_STAMP", *variables))
        digest = stamp.read_text(encoding="ascii").strip()
        self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertFalse(Path(f"{stamp}.candidate").exists())
        return stamp, digest

    def compiler_events(self, kind: str) -> list[str]:
        if not self.log.exists():
            return []
        return [
            line
            for line in self.log.read_text(encoding="utf-8").splitlines()
            if line.startswith(f"{kind}\t")
        ]

    def test_only_extended_header_selects_gp37_field_automatically(self) -> None:
        # Make expands $(file ...) even in dry runs, before mkdir can run.
        dry_run = ["--dry-run", f"PROFILE_STAMP={self.work / 'profile'}"]
        stock = self.make("all", *dry_run).stdout
        self.assertNotIn("-DMOTA_GP37_FIELD", stock)
        self.assertNotIn("-DMOTA_PREAPP_PAGES", stock)

        header = self.work / "resident.h"
        config = f"MOTA_RESIDENT_CONFIG={header}"
        legacy = "#define MOTA_RESIDENT_PREAPP_PAGES 37u\n#define MOTA_GP37_RECOVERY 1\n"
        header.write_text(legacy, encoding="ascii")
        result = subprocess.run([*self.common, config, *dry_run, "all"], cwd=ROOT,
                                env=self.env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("MOTA_RESIDENT_CONFIG requires MOTA_PREAPP_PAGES", result.stderr)

        header.write_text(legacy + "#define MOTA_GP37_RETAIN_LOW_RAM 1\n", encoding="ascii")
        extended = self.make("all", *dry_run, config).stdout
        self.assertIn("-DMOTA_GP37_FIELD=1", extended)
        self.assertIn("-DMOTA_PREAPP_PAGES=37", extended)
        self.assertIn("-DMOTA_RESIDENT_BUILD_BOARD=0x5A009610", extended)

    def test_material_profiles_invalidate_objects_and_link_output(self) -> None:
        stamp, baseline = self.profile()
        baseline_stat = stamp.stat()

        same_stamp, same_digest = self.profile()
        self.assertEqual(stamp, same_stamp)
        self.assertEqual(baseline, same_digest)
        self.assertEqual(baseline_stat.st_ino, same_stamp.stat().st_ino)
        self.assertEqual(baseline_stat.st_mtime_ns, same_stamp.stat().st_mtime_ns)

        variants = {
            "SoftDevice name": ("SD_NAME=s132",),
            "SoftDevice version": ("SD_VERSION=7.3.0",),
            "signed firmware": (
                "SIGNED_FW=1",
                "SIGNED_FW_QX=0x01,0x02",
                "SIGNED_FW_QY=0x03,0x04",
            ),
            "dual bank": ("DUALBANK_FW=1",),
            "legacy BLE only": ("DUAL_BLE_DFU=0",),
            "forced UF2": ("FORCE_UF2=1",),
            "default BLE DFU": ("DEFAULT_TO_OTA_DFU=1",),
            "recovery allow-all": ("RECOVERY_ALLOW_ALL_BOARDS=1",),
            "debug": ("DEBUG=1",),
            "USB timeout": ("DFU_USB_ENUMERATION_TIMEOUT_MS=12345",),
            "mOTA RAM arena": ("MOTA_RAM_ARENA_SIZE=0",),
            "NFCT policy": ("USE_NFCT=yes",),
            "ANT key": ("ANT_LICENSE_KEY=profile-test-key",),
            "compiler flags": ("CFLAGS=-DPROFILE_TEST_ONE",),
            "assembler flags": ("ASFLAGS=-DPROFILE_TEST_TWO",),
            "linker flags": ("LDFLAGS=-Wl,--gc-sections",),
            "libraries": ("LIBS=-lm",),
        }
        for label, variables in variants.items():
            with self.subTest(label=label):
                _, digest = self.profile(*variables)
                self.assertNotEqual(baseline, digest)

        _, signed_a = self.profile(
            "SIGNED_FW=1", "SIGNED_FW_QX=0x11", "SIGNED_FW_QY=0x22"
        )
        _, signed_b = self.profile(
            "SIGNED_FW=1", "SIGNED_FW_QX=0x12", "SIGNED_FW_QY=0x22"
        )
        self.assertNotEqual(signed_a, signed_b, "signing-key changes must invalidate")
        self.assertNotIn("0x12", stamp.read_text(encoding="ascii"))

        # Prove that the stamp participates in a real object rule without
        # needing an ARM compiler: the stub records and materializes outputs.
        self.profile()
        object_build = Path(self.make_variable("OBJECT_BUILD"))
        main_object = object_build / "src" / "main.o"
        self.make(str(main_object))
        self.assertEqual(1, len(self.compiler_events("compile")))
        self.make(str(main_object))
        self.assertEqual(1, len(self.compiler_events("compile")))

        # The fake linker emits a marker file. Use the unpacked linker path
        # for link invalidation since the packer requires a real ARM ELF.
        timeout_profile = ("DFU_USB_ENUMERATION_TIMEOUT_MS=12345", "DUAL_BLE_DFU=0")
        self.make(str(main_object), *timeout_profile)
        self.assertEqual(2, len(self.compiler_events("compile")))
        self.make(str(main_object), *timeout_profile)
        self.assertEqual(2, len(self.compiler_events("compile")))

        out_name = self.make_variable("OUT_NAME", *timeout_profile)
        linked_output = self.build / f"{out_name}.out"
        self.make(str(linked_output), *timeout_profile)
        self.assertEqual(1, len(self.compiler_events("link")))
        self.make(str(linked_output), *timeout_profile)
        self.assertEqual(1, len(self.compiler_events("link")))

        # Packaging writes beside the ELF and changes the directory mtime.
        # That must not invalidate an otherwise unchanged linked image.
        (self.build / "unrelated-package.zip").write_bytes(b"package")
        self.assertGreater(self.build.stat().st_mtime_ns, linked_output.stat().st_mtime_ns)
        self.make(str(linked_output), *timeout_profile)
        self.assertEqual(1, len(self.compiler_events("link")))

        changed_link_profile = (*timeout_profile, "LDFLAGS=-Wl,--gc-sections")
        self.make(str(linked_output), *changed_link_profile)
        self.assertEqual(2, len(self.compiler_events("link")))
        self.make(str(linked_output), *changed_link_profile)
        self.assertEqual(2, len(self.compiler_events("link")))

    def test_final_artifacts_track_external_binary_inputs(self) -> None:
        makefile = MAKEFILE.read_text(encoding="utf-8")
        expected_rules = (
            r"\$\(BUILD\)/\$\(OUT_NAME\)_mbr\.hex:.*\$\(MBR_HEX\).*tools/hexmerge\.py",
            r"update-\$\(OUT_NAME\)_mbr\.uf2:.*lib/uf2/utils/uf2conv\.py",
            r"\$\(MERGED_FILE\)\.hex:.*\$\(SD_HEX\).*tools/hexmerge\.py",
            r"\$\(MERGED_FILE\)\.zip:.*\$\(SD_HEX\)",
        )
        for rule in expected_rules:
            with self.subTest(rule=rule):
                self.assertRegex(makefile, rule)

    def test_make_defines_the_ram_arena_before_loading_the_linker_script(self) -> None:
        self.assertEqual("65536", self.make_variable("MOTA_RAM_ARENA_SIZE"))
        ldflags = self.make_variable("LDFLAGS")
        arena = "-Wl,--defsym=__mota_ram_arena_size__=65536"
        script = "-Wl,-T,linker/nrf52840_packed.ld"
        self.assertIn(arena, ldflags)
        self.assertIn(script, ldflags)
        self.assertLess(
            ldflags.index(arena),
            ldflags.index(script),
            "GNU ld must see the arena symbol before evaluating DEFINED() in the script",
        )

        disabled = self.make_variable("LDFLAGS", "MOTA_RAM_ARENA_SIZE=0")
        self.assertNotIn("__mota_ram_arena_size__", disabled)

    def test_dual_bank_selection_is_visible_to_size_constrained_sources(self) -> None:
        single = self.make_variable("CFLAGS").split()
        dual = self.make_variable("CFLAGS", "DUALBANK_FW=1").split()
        self.assertNotIn("-DDUALBANK_FW=1", single)
        self.assertIn("-DDUALBANK_FW=1", dual)
        self.assertIn("-DDFU_APP_DATA_RESERVED=0", single)
        self.assertIn("-DDFU_APP_DATA_RESERVED=10*4096", dual)

        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(
            "target_compile_definitions(bootloader PUBLIC DUALBANK_FW=1)",
            cmake,
        )
        # Signed dual-bank builds have no DUAL_BLE_DFU. They still need a
        # visible transport label above the instructions on compact TFTs.
        boards = (ROOT / "src/boards/boards.h").read_text(encoding="utf-8")
        self.assertIn("(defined(DFU_COMPACT_UI) || defined(SIGNED_FW))", boards)
        screen = (ROOT / "src/screen.c").read_text(encoding="utf-8")
        self.assertNotIn("defined(SIGNED_FW) && defined(DUALBANK_FW)", screen)

    def test_qualification_text_is_bounded_but_filenames_keep_provenance(self) -> None:
        label = f"TEST_{QUALIFICATION_VERSION}"
        self.assertEqual(label, self.make_variable("FIRMWARE_VERSION"))
        self.assertEqual(label, self.make_variable("FIRMWARE_VERSION_BASE"))
        self.assertEqual(f"{label} s140 6.1.1", self.make_variable("BLE_FIRMWARE_VERSION"))
        self.assertIn(f"-test-version-{QUALIFICATION_VERSION}", self.make_variable("OUT_NAME"))
        self.assertNotIn("TEST_", self.make_variable("OUT_NAME"))
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(
            'if(DEFINED MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)\n'
            '  set(FIRMWARE_VERSION "TEST_${MOTA_BOOTLOADER_VERSION}")', cmake
        )

    def test_recovery_is_labelled_and_release_workflows_are_separate(self) -> None:
        flag = "RECOVERY_ALLOW_ALL_BOARDS=1"
        self.assertNotIn("-DRECOVERY_ALLOW_ALL_BOARDS=1", self.make_variable("CFLAGS"))
        self.assertIn("-DRECOVERY_ALLOW_ALL_BOARDS=1", self.make_variable("CFLAGS", flag))
        self.assertFalse(self.make_variable("OUT_NAME").startswith("R_"))
        self.assertTrue(self.make_variable("OUT_NAME", flag).startswith("R_"))
        self.assertEqual(f"R_{QUALIFICATION_VERSION}", self.make_variable("FIRMWARE_VERSION_BASE", flag))
        firmware_version = self.make_variable("FIRMWARE_VERSION", flag)
        self.assertEqual(f"R_{QUALIFICATION_VERSION}", firmware_version)
        self.assertLess(len(firmware_version), 60)
        with self.assertRaises(subprocess.CalledProcessError):
            self.make("print-OUT_NAME", "RECOVERY_ALLOW_ALL_BOARDS=2")

        workflow = WORKFLOW.read_text(encoding="utf-8")
        jobs = workflow.split("\njobs:\n", 1)[1]
        for job in ("set-matrix", "feature-builds",
                    "bootloader-mota", "recovery-bundle", "release"):
            block = re.search(
                rf"(?ms)^  {re.escape(job)}:\n(.*?)(?=^  [\w-]+:\n|\Z)", jobs
            )
            self.assertIsNotNone(block, job)
            self.assertIn("!startsWith(github.ref_name, 'R_')", block.group(1), job)
        self.assertIn("name: bootloader-recovery-release", workflow)
        self.assertIn("tools/build_recovery_release.py", workflow)
        recovery = (ROOT / ".github/workflows/recovery.yml").read_text(encoding="utf-8")
        self.assertIn("RECOVERY_ALLOW_ALL_BOARDS=1", recovery)
        self.assertIn("_bin/recovery-allow-all/", recovery)
        # recovery_workflow_test.py executes the publisher to verify that
        # recovery releases remain prereleases and are not marked latest.
        self.assertNotIn("build_bootloader_mota_release.py", recovery)

        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("target_compile_definitions(bootloader PUBLIC RECOVERY_ALLOW_ALL_BOARDS=1)", cmake)
        self.assertIn('R_${BOARD}_bootloader', cmake)
        self.assertNotIn("$<TARGET_FILE_DIR:bootloader>/bootloader", cmake)

    def test_ci_uses_the_documented_corrected_qualification_lineage(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertRegex(workflow, r"(?m)^  merge_group:\s*$")
        self.assertIn("branches: [ feature/ota-delta-apply ]", workflow)
        self.assertRegex(
            workflow,
            rf"OTAFIX_QUALIFICATION_VERSION:\s*['\"]{QUALIFICATION_VERSION}['\"]",
        )
        self.assertEqual(
            4,
            workflow.count(
                "MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=$OTAFIX_QUALIFICATION_VERSION"
            ),
        )
        self.assertNotIn(
            "MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040401", workflow
        )

        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        test_readme = (ROOT / "test" / "README.md").read_text(encoding="utf-8")
        self.assertIn(QUALIFICATION_VERSION, readme)
        self.assertIn(QUALIFICATION_VERSION, test_readme)

    def test_rak_normal_and_recovery_keep_identities_and_self_update(self) -> None:
        for model in (3401, 4631):
            board = f"BOARD=wiscore_rak{model}_auto"
            normal = self.make_variable("CFLAGS", board, "RECOVERY_ALLOW_ALL_BOARDS=0")
            recovery = self.make_variable("CFLAGS", board, "RECOVERY_ALLOW_ALL_BOARDS=1")
            self.assertIn(f'"{model}_DFU"', normal)
            self.assertIn("-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1", normal)
            self.assertIn(f'"{model}_AUTO_DFU"', recovery)
            self.assertIn("-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1", recovery)
            cmake = (ROOT / "src" / "boards" / f"wiscore_rak{model}_auto" /
                     "board.cmake").read_text(encoding="ascii")
            self.assertIn("set(MOTA_INTERNAL_BOOTLOADER_UPDATE ON)", cmake)
            self.assertNotIn("set(MOTA_INTERNAL_BOOTLOADER_UPDATE OFF)", cmake)

    def test_ci_uses_board_compiler_policy_and_builds_the_tightest_profiles(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertEqual(2, workflow.count("release: ${{ steps.compiler.outputs.release }}"))
        self.assertIn("tools/compiler_policy.py --board '${{ matrix.board }}'", workflow)
        self.assertIn('_build/signed-dualbank-$board', workflow)
        self.assertIn('cmake-build-signed-dualbank-$board', workflow)

        for build_file in (MAKEFILE, ROOT / "CMakeLists.txt"):
            with self.subTest(build_file=build_file.name):
                contents = build_file.read_text(encoding="utf-8")
                self.assertIn("-Oz", contents)
                self.assertNotIn("-fmerge-all-constants", contents)
                self.assertNotIn("-fipa-pta", contents)
                # Limit the compression flags to the qualified packed receivers.
                boards = (
                    "gat562_mesh_watch13 lilygo_techo_card nano_g2_ultra heltec_t1 "
                    "lilygo_t_impulse_plus lilygo_techo meshtiny pca10056 sensecap_solar_p1 thinknode_m1 "
                    "thinknode_m6 wio_tracker_l1 wiscore_rak3401_rak13302_w25q16 wiscore_rak4631_board_rak15001_slot_c "
                    "wiscore_rak4631_w25q16 xiao_nrf52840_ble xiao_nrf52840_ble_sense t1000_e meshtracker_x1 wiscore_rak3401_auto"
                ).split()
                if build_file == MAKEFILE:
                    declared = contents.split("SECURE_BL_BOARDS :=", 1)[1].split("ifneq", 1)[0].replace("\\", "")
                    secure_guard = (
                        "ifneq ($(filter $(SECURE_BL_BOARDS),$(BOARD)),)\n"
                        "ifeq ($(OTAFIX_PACKED_CODE):$(OTAFIX_DUAL_BLE),1:1)\n"
                        "ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)"
                    )
                else:
                    declared = contents.split("set(secure_bl_boards", 1)[1].split(")", 1)[0]
                    secure_guard = (
                        "if (BOARD IN_LIST secure_bl_boards AND OTAFIX_PACKED_CODE AND OTAFIX_DUAL_BLE "
                        "AND NOT SIGNED_FW AND NOT DFU_COMPACT_UI)"
                    )
                self.assertCountEqual(boards, declared.split())
                before, guard, guarded = contents.partition(secure_guard)
                self.assertTrue(guard)
                # The inner branch selects the T1000-E, X1 and RAK3401 Auto size flags.
                inner, end, shared = guarded.partition("endif")
                self.assertTrue(end)
                exception, end, after = shared.partition("endif")
                self.assertTrue(end)
                self.assertIn("-fno-ipa-modref", exception)
                contents = before + inner + after

                # Check the enclosing unsigned build guard as well as the
                # optional-key check inside the shared display options.
                display_guard = (
                    "ifeq ($(filter lilygo_techo_lite muzi_base,$(BOARD)):$(OTAFIX_PACKED_CODE):"
                    "$(OTAFIX_DUAL_BLE),$(BOARD):1:1)\nifneq ($(SIGNED_FW),1)"
                    if build_file == MAKEFILE else
                    'if (BOARD MATCHES "^(lilygo_techo_lite|muzi_base)$" AND OTAFIX_PACKED_CODE '
                    'AND OTAFIX_DUAL_BLE AND\n    NOT SIGNED_FW)'
                )
                key_guard = (
                    "ifeq ($(BOARD):$(DFU_VERIFY_SIGNATURES),lilygo_techo_lite:1)"
                    if build_file == MAKEFILE else
                    'if (BOARD STREQUAL "lilygo_techo_lite" AND DFU_VERIFY_SIGNATURES)'
                )
                before, guard, display = contents.partition(display_guard)
                self.assertTrue(guard)
                shared, guard, keyed = display.partition(key_guard)
                self.assertTrue(guard)
                self.assertNotIn("endif", shared)
                exception, end, after = keyed.partition("endif")
                self.assertTrue(end)
                self.assertIn("-fno-ipa-modref", exception)
                self.assertIn("-fno-builtin-memcpy", exception)
                self.assertIn("-fno-data-sections", exception)
                self.assertNotIn("-fno-data-sections", shared)
                self.assertIn("DFU_COMPACT_UI=1", exception)
                self.assertNotIn("DFU_COMPACT_UI=1", shared)
                contents = before + shared + after
                heltec_key_guard = (
                    "ifneq ($(filter heltec_t114 heltec_rc52,$(BOARD)),)\nCFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS)"
                    if build_file == MAKEFILE else
                    'if (BOARD MATCHES "^heltec_(t114|rc52)$")\n    set(heltec_key_options'
                )
                before, guard, guarded = contents.partition(heltec_key_guard)
                self.assertTrue(guard)
                exception, end, after = guarded.partition("endif")
                self.assertTrue(end)
                self.assertIn("-fno-ipa-modref", exception)
                contents = before + after
                rak_guard = (
                    "ifeq ($(BOARD):$(OTAFIX_DUAL_BLE),wiscore_rak4631_auto:1)\n"
                    "ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)"
                    if build_file == MAKEFILE else
                    'if (BOARD STREQUAL "wiscore_rak4631_auto" AND OTAFIX_DUAL_BLE '
                    'AND NOT SIGNED_FW AND NOT DFU_COMPACT_UI)'
                )
                before, guard, guarded = contents.partition(rak_guard)
                self.assertTrue(guard)
                exception, end, after = guarded.partition("endif")
                self.assertTrue(end)
                self.assertIn("-fno-ipa-modref", exception)
                contents = before + after
                sd06_guard = (
                    "ifneq ($(strip $(call mota_feature_flag,MOTA_QSPI_FLASH) $(call mota_feature_flag,MOTA_SD_CARD) "
                    "$(filter t1000_e meshtracker_x1,$(BOARD))),)"
                    if build_file == MAKEFILE else
                    'if (MOTA_QSPI_FLASH OR MOTA_SD_CARD OR BOARD MATCHES "^(t1000_e|meshtracker_x1)$")'
                )
                before, guard, guarded = contents.partition(sd06_guard)
                self.assertTrue(guard)
                exception, end, after = guarded.partition("endif")
                self.assertTrue(end)
                self.assertIn("-fno-ipa-modref", exception)
                self.assertNotIn("-fno-ipa-modref", before + after)


if __name__ == "__main__":
    unittest.main(verbosity=2)
