#!/usr/bin/env python3
"""Check electrically distinct ports and keep untested images out of releases."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from build_bootloader_mota_release import PENDING_BOARDS, QUALIFIED_BOARDS, ci_boards
import build_recovery_release as recovery_release


class PendingBoardTests(unittest.TestCase):
    def test_pending_ports_have_no_released_download(self):
        expected = {"gat562_mesh_watch13", "lilygo_techo_card", "lilygo_t_impulse_plus",
                    "muzi_base", "meshtiny", "nano_g2_ultra", "thinknode_m8",
                    "heltec_mesh_pocket_v2", "heltec_mesh_solar",
                    "heltec_rc52", "thinknode_m4", "wio_wm1110"}
        self.assertEqual(expected, PENDING_BOARDS)
        self.assertFalse(expected.intersection(QUALIFIED_BOARDS))
        mapping = json.loads((ROOT / "docs/bootloader_profiles.json").read_text())
        unavailable = {p["id"] for p in mapping["unavailableProfiles"]}
        self.assertTrue(expected.issubset(unavailable))
        self.assertTrue(expected.issubset(ci_boards()))
        self.assertFalse(expected.intersection(ci_boards(production=True)))
        self.assertTrue(set(QUALIFIED_BOARDS).issubset(ci_boards(production=True)))
        for board in expected:
            directory = ROOT / "src/boards" / board
            cmake = (directory / "board.cmake").read_text()
            make = (directory / "board.mk").read_text()
            internal = {"heltec_mesh_pocket_v2", "heltec_mesh_solar", "heltec_rc52",
                        "thinknode_m4", "wio_wm1110"}
            backend = "INTERNAL" if board in internal else "QSPI"
            self.assertIn(f"set(MOTA_{backend}_BOOTLOADER_UPDATE ON)", cmake)
            self.assertIn(f"-DMOTA_{backend}_BOOTLOADER_UPDATE=1", make)
            # NFC must survive both build systems on the Card.
            if board == "lilygo_techo_card":
                self.assertIn("set(USE_NFCT yes)", cmake)
                self.assertIn("USE_NFCT = yes", make)

    def test_minew_external_display_keeps_shared_supply_out_of_led_pwm(self):
        pins = '''
#include "board.h"
_Static_assert(LEDS_NUMBER == 1 && LED_PRIMARY_PIN == 39, "Use D2 on P1.07");
#ifdef LED_SECONDARY_PIN
#error "P1.05 may control carrier power"
#endif
_Static_assert(BUTTON_DFU == 27 && BUTTON_DFU_OTA == 11, "Keep stock K3/K4 entry");
'''
        subprocess.run(["cc", "-std=c11", "-Werror", "-fsyntax-only", "-x", "c", "-",
                        "-I", str(ROOT / "src/boards/minewsemi_mx25le01")],
                       input=pins, text=True, check=True)

    def test_meshpocket_v2_routes_usb_without_driving_i2c(self):
        board = ROOT / "src/boards/heltec_mesh_pocket_v2"
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            (directory / "uf2").mkdir()
            (directory / "uf2/configkeys.h").write_text("#define CFG_MAGIC0 0\n#define CFG_MAGIC1 1\n")
            (directory / "boards.h").write_text("""
#include <stdint.h>
#include <assert.h>
#define PINNUM(port, pin) ((port) * 32 + (pin))
#define OTAFIX_POCKET_V2_QUALIFICATION_ONLY 1
#include "board.h"
_Static_assert(LEDS_NUMBER == 0 && NEOPIXELS_NUMBER == 0, "P0.13 is SDA");
_Static_assert(BUTTON_DFU == 42 && BUTTON_DFU_OTA == 42, "P1.10 DFU");
_Static_assert(USB_DESC_VID == 0x239A && USB_DESC_UF2_PID == 0x0071, "Heltec DFU");
static int step;
void nrf_gpio_pin_set(int pin) { assert(pin == 20 && step == 0); step++; }
void nrf_gpio_cfg_output(int pin) { assert(pin == 20 && step == 1); step++; }
void board_init2(void);
int main(void) { board_init2(); assert(step == 2); }
""", encoding="ascii")
            binary = directory / "check"
            subprocess.run(["cc", "-std=c11", "-Werror", "-I", str(directory), "-I", str(board),
                            str(board / "pinconfig.c"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_compiled_pin_contracts(self):
        expected = {
            "gat562_mesh_watch13": [0, 1, 9, 10, 3, 26, 30, 29, 28, 2, 0x239A0029],
            "lilygo_techo_card": [0, 0, 24, 24, 4, 12, 6, 8, 41, 26, 0x239A00DA],
            "lilygo_t_impulse_plus": [1, 0, 24, 24, 4, 12, 6, 41, 8, 26, 0x239A00DA],
            "muzi_base": [2, 0, 10, 10, 3, 26, 30, 29, 28, 2, 0x239A0081],
            "meshtiny": [2, 1, 9, 4, 3, 22, 27, 29, 21, 2, 0x239A0029],
            "nano_g2_ultra": [0, 0, 38, 38, 8, 39, 6, 26, 36, 34, 0x42518695],
            "thinknode_m8": [0, 1, 12, 12, 46, 47, 44, 45, 7, 5, 0],
            "wio_tracker_l1": [1, 1, 8, 8, 21, 25, 20, 24, 22, 23, 0x28861667],
        }
        source = '''#include <stdio.h>
#define PINNUM(p,n) ((p)*32+(n))
#include "board.h"
int main(void) {
  printf("%u %u %u %u %u %u %u %u %u %u %u\\n", LEDS_NUMBER, LED_STATE_ON,
    BUTTON_DFU, BUTTON_DFU_OTA, MOTA_QSPI_SCK_PIN, MOTA_QSPI_CSN_PIN,
    MOTA_QSPI_IO0_PIN, MOTA_QSPI_IO1_PIN, MOTA_QSPI_IO2_PIN, MOTA_QSPI_IO3_PIN,
    (USB_DESC_VID << 16) | USB_DESC_UF2_PID);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            output = str(Path(temp) / "pins")
            for board, values in expected.items():
                with self.subTest(board=board):
                    flags = ["-DOTAFIX_M8_COMPILE_ONLY=1"] if board == "thinknode_m8" else []
                    subprocess.run(["cc", "-Wall", "-Werror", *flags, "-x", "c", "-",
                                    "-I", str(ROOT / "src/boards" / board), "-o", output],
                                   input=source, text=True, check=True, capture_output=True)
                    self.assertEqual(values, list(map(int, subprocess.check_output([output]).split())))

    def test_x1_internal_pin_and_storage_contract(self):
        source = '''#include <stdio.h>
#define PINNUM(p,n) ((p)*32+(n))
#define NRF_GPIO_PIN_PULLDOWN 1
#include "board.h"
#ifdef MOTA_QSPI_SCK_PIN
#error "X1 internal profile must not drive speculative external flash"
#endif
int main(void) {
  printf("%u %u %u %u %u %u %u %u\\n", LEDS_NUMBER, LED_STATE_ON,
    LED_PRIMARY_PIN, LED_SECONDARY_PIN, BUTTON_DFU, BUTTON_DFU_OTA,
    BUTTON_PULL, (USB_DESC_VID << 16) | USB_DESC_UF2_PID);
}
'''
        directory = ROOT / "src/boards/meshtracker_x1"
        with tempfile.TemporaryDirectory() as temp:
            output = str(Path(temp) / "pins")
            subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-I", str(directory), "-o", output],
                           input=source, text=True, check=True, capture_output=True)
            self.assertEqual([2, 1, 3, 24, 6, 6, 1, 0x28860057],
                             list(map(int, subprocess.check_output([output]).split())))
        cmake = (directory / "board.cmake").read_text()
        make = (directory / "board.mk").read_text()
        self.assertIn("set(SD_VERSION 7.3.0)", cmake)
        self.assertIn("SD_VERSION = 7.3.0", make)
        self.assertIn("set(DEVICE_NAME X1INT_DFU)", cmake)
        self.assertIn("set(MOTA_INTERNAL_BOOTLOADER_UPDATE ON)", cmake)
        self.assertIn("-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1", make)
        self.assertNotIn("QUALIFICATION", cmake + make + (directory / "board.h").read_text())
        self.assertIn("meshtracker_x1", QUALIFIED_BOARDS)
        self.assertIn("meshtracker_x1", ci_boards(production=True))
        self.assertNotIn("meshtracker_x1", PENDING_BOARDS)
        self.assertIn("#define BUTTON_DFU_PROBE_USB 1", (directory / "board.h").read_text())
        main = (ROOT / "src/main.c").read_text()
        policy = main[main.index("#if defined(BUTTON_DFU_PROBE_USB)"):
                      main.index("// Enter DFU mode accordingly to input")]
        self.assertIn("dfu_entry_single_button_route(", policy)
        self.assertIn("probe_usb = true;", policy)
        self.assertIn("_ota_dfu = false;", policy)
        self.assertNotIn("nrf_gpio_", policy)
        hooks = (directory / "pinconfig.c").read_text()
        self.assertNotIn("nrf_gpio_", hooks)

    def test_x1_recovery_release_requires_its_real_artifacts(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            directory = root / "src/boards/meshtracker_x1"
            directory.mkdir(parents=True)
            (directory / "board.cmake").write_text(
                (ROOT / "src/boards/meshtracker_x1/board.cmake").read_text())
            artifacts = root / "artifacts"
            artifacts.mkdir()
            with mock.patch.object(recovery_release, "ROOT", root):
                with self.assertRaisesRegex(ValueError, "meshtracker_x1: expected one regular R_meshtracker_x1"):
                    recovery_release.build(artifacts, root / "output", "v0.11.0-OTAFIX2.4.13")

    def test_internal_candidates_require_qualification_build_and_version(self):
        for board in ("heltec_mesh_pocket_v2", "heltec_mesh_solar", "heltec_rc52", "thinknode_m4"):
            for options, reason in (([], "explicit qualification build"),
                                    (["MOTA_BOOTLOADER_TEST_BUILD=1"], "explicit test version")):
                with self.subTest(board=board, options=options):
                    make = subprocess.run(["make", "-n", f"BOARD={board}", *options, "all"],
                                          cwd=ROOT, text=True, capture_output=True)
                    self.assertNotEqual(make.returncode, 0)
                    self.assertIn(reason, make.stdout + make.stderr)
                    with tempfile.TemporaryDirectory() as temp:
                        cmake = subprocess.run(["cmake", "-S", str(ROOT), "-B", temp,
                                                f"-DBOARD={board}", *["-D" + o for o in options]],
                                               text=True, capture_output=True)
                        self.assertNotEqual(cmake.returncode, 0)
                        self.assertIn(reason, cmake.stdout + cmake.stderr)
            header = subprocess.run(["cc", "-x", "c", "-", "-fsyntax-only", "-I",
                                     str(ROOT / "src/boards" / board)],
                                    input='#include "board.h"\n', text=True, capture_output=True)
            self.assertNotEqual(header.returncode, 0)
            self.assertIn("explicit qualification build", header.stderr)

    def test_internal_previews_require_an_exact_preview_tag(self):
        for board in ("heltec_mesh_solar", "heltec_mesh_pocket_v2", "heltec_rc52"):
            with self.subTest(board=board):
                self.check_internal_preview_tag(board)

    def check_internal_preview_tag(self, board):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            fake_git = directory / "git"
            fake_git.write_text('#!/bin/sh\nprintf "%s\\n" "$PREVIEW_TEST_TAG"\n', encoding="ascii")
            fake_git.chmod(0o755)
            environment = dict(os.environ, PATH=str(directory) + os.pathsep + os.environ["PATH"])
            cmakelists = directory / "CMakeLists.txt"
            cmakelists.write_text(
                "cmake_minimum_required(VERSION 3.17)\nproject(preview NONE)\n"
                f'set(Python_EXECUTABLE "{sys.executable}")\n'
                f'include("{ROOT / "src/boards" / board / "board.cmake"}")\n',
                encoding="ascii")
            makefile = (f"PYTHON := {sys.executable}\n"
                        "MOTA_BOOTLOADER_TEST_BUILD := 1\n"
                        "OTAFIX_EXPERIMENTAL_PORT_PREVIEW := 1\n"
                        f"include {ROOT / 'src/boards' / board / 'board.mk'}\n"
                        "all:\n\t@true\n")
            for index, (tag, accepted) in enumerate((
                ("v0.11.0-OTAFIX2.4.13-preview.1", True),
                ("v0.11.0-OTAFIX2.4.13", False),
                ("v0.11.0-OTAFIX2.4.13-preview.1-dirty", False),
                ("v0.11.0-OTAFIX2.4.13-preview.1-1-gdeadbeef", False),
            )):
                environment["PREVIEW_TEST_TAG"] = tag
                with self.subTest(tag=tag):
                    make = subprocess.run(["make", "-f", "-", "-n", "all"], input=makefile,
                                          cwd=ROOT, text=True, capture_output=True, env=environment)
                    cmake = subprocess.run(["cmake", "-S", str(directory), "-B", str(directory / f"build{index}"),
                                            "-DMOTA_BOOTLOADER_TEST_BUILD=ON",
                                            "-DOTAFIX_EXPERIMENTAL_PORT_PREVIEW=ON"],
                                           text=True, capture_output=True, env=environment)
                    self.assertEqual(make.returncode == 0, accepted, make.stdout + make.stderr)
                    self.assertEqual(cmake.returncode == 0, accepted, cmake.stdout + cmake.stderr)

    def test_solar_safe_subset_and_watchdog_contract(self):
        directory = ROOT / "src/boards/heltec_mesh_solar"
        source = '''#include <stdio.h>
#define PINNUM(p,n) ((p)*32+(n))
#include "board.h"
#if defined(LED_PRIMARY_PIN) || defined(LED_NEOPIXEL) || defined(MOTA_QSPI_SCK_PIN)
#error "Solar candidate must not drive disputed indicator or flash pins"
#endif
int main(void) {
  printf("%u %u %u %u %lu %lu %u\\n", LEDS_NUMBER, BUTTON_DFU, BUTTON_DFU_OTA,
    EXTERNAL_WATCHDOG_DONE_PIN, EXTERNAL_WATCHDOG_FEED_INTERVAL_MS,
    EXTERNAL_WATCHDOG_FEED_PULSE_MS, (USB_DESC_VID << 16) | USB_DESC_UF2_PID);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            output = str(Path(temp) / "pins")
            subprocess.run(["cc", "-Wall", "-Werror", "-DOTAFIX_SOLAR_QUALIFICATION_ONLY=1",
                            "-x", "c", "-", "-I", str(directory), "-o", output],
                           input=source, text=True, check=True, capture_output=True)
            self.assertEqual([0, 42, 42, 9, 60000, 1, 0x239A0071],
                             list(map(int, subprocess.check_output([output]).split())))
        self.assertIn("set(SD_VERSION 6.1.1)", (directory / "board.cmake").read_text())
        self.assertIn("SD_VERSION = 6.1.1", (directory / "board.mk").read_text())
        self.assertNotIn("nrf_gpio_", (directory / "pinconfig.c").read_text())

        # Compile the actual common waveform implementation with the new board
        # header, not a rewritten approximation of the pulse logic.
        common = (ROOT / "src/boards/boards.c").read_text()
        def function(name):
            start = common.index(name + "(")
            start = common.rfind("\n", 0, start) + 1
            brace = common.index("{", start)
            depth = 1
            end = brace + 1
            while depth:
                depth += (common[end] == "{") - (common[end] == "}")
                end += 1
            return common[start:end]
        runtime = '''#include <assert.h>
#include <stdint.h>
#define PINNUM(p,n) ((p)*32+(n))
#include "board.h"
static uint32_t _systick_count, pulse_us, sets, clears, outputs, defaults;
static unsigned level;
void nrf_gpio_pin_clear(unsigned p) { assert(p == 9); clears++; level = 0; }
void nrf_gpio_pin_set(unsigned p) { assert(p == 9); sets++; level = 1; }
void nrf_gpio_cfg_output(unsigned p) { assert(p == 9 && !level); outputs++; }
void nrf_gpio_cfg_default(unsigned p) { assert(p == 9 && !level); defaults++; }
void NRFX_DELAY_US(uint32_t us) { assert(level); pulse_us += us; }
'''
        runtime += "\n".join(function(name) for name in (
            "external_watchdog_tick", "board_watchdog_feed", "board_watchdog_teardown"))
        runtime += '''
int main(void) {
  board_watchdog_feed();
  assert(outputs == 1 && sets == 1 && clears == 2 && pulse_us == 1000 && !level);
  _systick_count = 60000; external_watchdog_tick(); assert(level && sets == 2);
  _systick_count = 60001; external_watchdog_tick(); assert(!level && clears == 3);
  _systick_count = 60002; external_watchdog_tick(); assert(!level && clears == 3);
  board_watchdog_teardown(); assert(!level && defaults == 1);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            output = str(Path(temp) / "waveform")
            subprocess.run(["cc", "-Wall", "-Werror", "-DOTAFIX_SOLAR_QUALIFICATION_ONLY=1",
                            "-x", "c", "-", "-I", str(directory), "-o", output],
                           input=runtime, text=True, check=True, capture_output=True)
            subprocess.run([output], check=True)

    def test_motor_and_flash_power_hooks(self):
        source = '''#include <assert.h>
#include "boards.h"
static unsigned output[48], level[48];
void nrf_gpio_cfg_output(unsigned p) { assert(p < 48); output[p] = 1; }
void nrf_gpio_pin_clear(unsigned p) { assert(p < 48); level[p] = 0; }
void nrf_gpio_pin_set(unsigned p) { assert(p < 48); level[p] = 1; }
void board_init2(void);
void board_teardown2(void);
int main(void) {
  board_init2();
  assert(output[CHECK_PIN] && level[CHECK_PIN] == CHECK_ON);
  board_teardown2();
  assert(level[CHECK_PIN] == 0);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            (temp / "uf2").mkdir()
            (temp / "uf2/configkeys.h").write_text("#define CFG_MAGIC0 1\n#define CFG_MAGIC1 2\n")
            (temp / "boards.h").write_text('''#include <stdint.h>
#define PINNUM(p,n) ((p)*32+(n))
#include "board.h"
void nrf_gpio_cfg_output(unsigned);
void nrf_gpio_pin_clear(unsigned);
void nrf_gpio_pin_set(unsigned);
''')
            for board, pin, on in (("gat562_mesh_watch13", 36, 0),
                                   ("lilygo_techo_card", 30, 1),
                                   ("lilygo_t_impulse_plus", 14, 1)):
                with self.subTest(board=board):
                    directory = ROOT / "src/boards" / board
                    output = str(temp / "hooks")
                    subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-",
                                    str(directory / "pinconfig.c"), "-I", str(temp), "-I", str(directory),
                                    f"-DCHECK_PIN={pin}", f"-DCHECK_ON={on}", "-o", output],
                                   input=source, text=True, check=True, capture_output=True)
                    subprocess.run([output], check=True)

    def test_m8_requires_test_build_and_version(self):
        for options, reason in (([], "compile-only"),
                                (["MOTA_BOOTLOADER_TEST_BUILD=1"], "explicit test version")):
            with self.subTest(options=options):
                make = subprocess.run(["make", "-n", "BOARD=thinknode_m8", *options, "all"],
                                      cwd=ROOT, text=True, capture_output=True)
                self.assertNotEqual(make.returncode, 0)
                self.assertIn(reason, make.stdout + make.stderr)
                with tempfile.TemporaryDirectory() as temp:
                    cmake_options = ["-D" + option for option in options]
                    cmake = subprocess.run(["cmake", "-S", str(ROOT), "-B", temp,
                                            "-DBOARD=thinknode_m8", *cmake_options],
                                           text=True, capture_output=True)
                    self.assertNotEqual(cmake.returncode, 0)
                    self.assertIn(reason, cmake.stdout + cmake.stderr)

        header = subprocess.run(["cc", "-x", "c", "-", "-fsyntax-only", "-I",
                                 str(ROOT / "src/boards/thinknode_m8")],
                                input='#include "board.h"\n', text=True, capture_output=True)
        self.assertNotEqual(header.returncode, 0)
        self.assertIn("compile-only", header.stderr)

    def test_m8_peripheral_hooks_do_not_drive_m1_led_or_other_controls(self):
        source = '''#include <assert.h>
#include "boards.h"
static unsigned output[48], level[48], touched[48];
void nrf_gpio_cfg_output(unsigned p) {
  assert(p < 48); assert(touched[p] && !level[p]); output[p] = 1;
}
void nrf_gpio_pin_clear(unsigned p) { assert(p < 48); touched[p] = 1; level[p] = 0; }
void board_init2(void);
void board_teardown2(void);
int main(void) {
  for (unsigned i = 0; i < 48; ++i) level[i] = 1;
  board_init2();
  for (unsigned i = 0; i < 48; ++i) {
    unsigned off = i == 16 || i == 33 || i == 40 || i == 42 || i == 43;
    assert(output[i] == off && touched[i] == off && level[i] == !off);
    output[i] = touched[i] = 0; level[i] = 1;
  }
  board_teardown2();
  for (unsigned i = 0; i < 48; ++i) {
    unsigned off = i == 16 || i == 33 || i == 40 || i == 42 || i == 43;
    assert(output[i] == off && touched[i] == off && level[i] == !off);
  }
}
'''
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            (temp / "uf2").mkdir()
            (temp / "uf2/configkeys.h").write_text("#define CFG_MAGIC0 1\n#define CFG_MAGIC1 2\n")
            (temp / "boards.h").write_text('''#include <stdint.h>
#define PINNUM(p,n) ((p)*32+(n))
#include "board.h"
void nrf_gpio_cfg_output(unsigned);
void nrf_gpio_pin_clear(unsigned);
''')
            directory = ROOT / "src/boards/thinknode_m8"
            output = str(temp / "hooks")
            subprocess.run(["cc", "-Wall", "-Werror", "-DOTAFIX_M8_COMPILE_ONLY=1", "-x", "c", "-",
                            str(directory / "pinconfig.c"), "-I", str(temp), "-I", str(directory),
                            "-o", output], input=source, text=True, check=True, capture_output=True)
            subprocess.run([output], check=True)


if __name__ == "__main__":
    unittest.main()
