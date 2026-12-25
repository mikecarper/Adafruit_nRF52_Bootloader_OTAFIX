#!/usr/bin/env python3
"""Run the real button reader and DFU transport decision with bounded host mocks."""

import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    end = source.index("\n}", start) + 2
    return source[start:end]


class T1000ButtonTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.binaries = {}
        main = (ROOT / "src/main.c").read_text()
        boards = (ROOT / "src/boards/boards.c").read_text()
        watchdog = (ROOT / "src/watchdog.c").read_text()
        constants = main[main.index("#define DFU_MAGIC_SERIAL_ONLY_RESET"):
                         main.index("#define BOOTLOADER_VERSION_REGISTER")]
        reset_context_start = main.index("uint32_t const reset_marker = *dbl_reset_mem;")
        reset_context = main[reset_context_start:main.index("  uint32_t const faults =", reset_context_start)]
        context_start = main.index("dfu_boot_context[0] =", reset_context_start)
        context_assignment = main[context_start:main.index(";", context_start) + 1]
        pending_start = main.index("if (bootloader_dfu_sd_in_progress())")
        pending_copy = main[pending_start:main.index("\n#ifdef MOTA_DUAL_BOOT_ENABLED", pending_start)]
        harness = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <setjmp.h>
static jmp_buf pin_reset;
static bool simulate_reset;
#include <stdlib.h>
#include "usb_lock.h"
#undef MESH_USB_LOCK_FS
static uint8_t superblocks[256];
#define MESH_USB_LOCK_FS superblocks
#define PINNUM(p,n) ((p)*32+(n))
#define NRF_GPIO_PIN_PULLUP 3
#define NRF_GPIO_PIN_PULLDOWN 1
#include BOARD_HEADER
#include "dfu_recovery.h"
bool dfu_boot_loop;
uint8_t dfu_boot_context[2];
bool dfu_legacy_only;
static bool bootloader_dfu_app_update_complete(void) { return false; }
void board_dfu_status(dfu_ui_state_t state) { (void)state; }
#include "dfu_entry.h"
#include "ota_delta.h"
#include "usb/usb_wait.h"
#if defined(REQUIRE_SINGLE_BUTTON) && defined(BUTTON_DFU_OTA)
#error "P0.18 is RESET, not a second T1000 user button"
#endif
#if defined(BUTTON_DFU) && !defined(MOTA_ROLLBACK_ENABLED) && !defined(MOTA_RAK_SD_STORE)
#define DEFAULT_TO_OTA_DFU 1
#endif
#define POWER_RESETREAS_RESETPIN_Msk 1u
#define APP_ASKS_FOR_SINGLE_TAP_RESET() (single_tap)
#define POWER_USBREGSTATUS_VBUSDETECT_Msk 1u
static struct { uint32_t GPREGRET, RESETREAS, USBREGSTATUS; } power;
#define NRF_POWER (&power)
static uint32_t dbl_reset_word;
static uint32_t *dbl_reset_mem = &dbl_reset_word;
static bool _ota_dfu, _sd_inited, single_tap, host_mounts = true;
static bool application_valid = true, rollback_pending, copy_needs_recovery;
volatile dfu_result_t dfu_result;
enum { NO_COPY, COPY_REJECTED, FINALIZE_FAILED, COPY_ACCEPTED };
static unsigned pending;
static bool low_power;
static bool bootloader_dfu_sd_in_progress(void) { return pending; }
static uint8_t pending_copy_transport(void) { return DFU_DIAG_NONE; }
static bool dfu_power_low(void) { return low_power; }
static uint32_t bootloader_dfu_sd_update_continue(void) {
  if (low_power || pending == NO_COPY) abort();
  return pending == COPY_REJECTED;
}
static uint32_t bootloader_dfu_sd_update_finalize(void) {
  if (pending != FINALIZE_FAILED && pending != COPY_ACCEPTED) abort();
  return pending == FINALIZE_FAILED;
}
static unsigned insert_watch;
static bool wait_for_phone;
void usb_wait_watch_insert(bool after_probe, bool expect_phone, bool reconnecting) {
  wait_for_phone = expect_phone && !reconnecting;
  insert_watch = reconnecting ? 3 : (after_probe ? 2 : 1);
}
#if defined(MOTA_ROLLBACK_ENABLED)
bool ota_rollback_pending(void) { return rollback_pending && power.GPREGRET == 0; }
#endif
static struct { uint32_t RUNSTATUS, CONFIG, CRV, RREN, TASKS_START; } watchdog;
#define NRF_WDT (&watchdog)
#define WDT_CONFIG_SLEEP_Msk 1u
#define WDT_RREN_RR0_Msk 1u
#define __WFE() abort()
static void otafix_watchdog_feed(void) { abort(); }
static uint32_t now_ms, held_until, gpio_reads, usb_calls, ble_calls, dfu_calls;
static uint32_t reset_wait_marker = UINT32_MAX;
static uint32_t primary_reads, secondary_reads;
static uint32_t last_timeout;
static bool last_ota, last_cancel, release_after_qualification, second_held;
static bool repress_after_release;
enum { STATE_USB_UNMOUNTED, STATE_BLE_DISCONNECTED, STATE_WRITING_STARTED, STATE_WRITING_FINISHED };
#ifdef BUTTON_DFU
static uint32_t nrf_gpio_pin_read(uint32_t pin) {
  gpio_reads++;
  bool pressed;
  if (pin == BUTTON_DFU) {
    primary_reads++;
    pressed = now_ms < held_until;
    if (repress_after_release && !pressed) held_until = UINT32_MAX;
    if (release_after_qualification && now_ms >= 3000) held_until = 0;
#ifdef BUTTON_DFU_OTA
  } else if (pin == BUTTON_DFU_OTA) {
    secondary_reads++;
    pressed = second_held;
#endif
  } else {
    abort();
  }
  return BUTTON_PULL == NRF_GPIO_PIN_PULLDOWN ? pressed : !pressed;
}
#endif
static void delay_ms(uint32_t milliseconds) {
  if (milliseconds == 500u) reset_wait_marker = dbl_reset_word;
  now_ms += milliseconds;
}
#define NRFX_DELAY_MS(x) delay_ms(x)
static bool utility;
static bool bootloader_app_is_utility(void) { return utility; }
static bool bootloader_app_is_valid(void) {
  return application_valid && (!utility || power.GPREGRET == DFU_MAGIC_RUN_UTILITY);
}
static unsigned fail_start;
static bool is_sd_existed(void) { return fail_start != 1; }
#ifdef MOTA_GP37
#define __WFE() abort()
static bool ota_resident_ble_allowed(bool requested) { return requested && is_sd_existed(); }
#endif
static void otafix_system_reset(void) {
  printf("{\"reset_magic\":%u,\"usb_calls\":%u}\n", power.GPREGRET, usb_calls);
  exit(0);
}
#define NRF_SUCCESS 0u
static void disable_softdevice(void) { _sd_inited = false; }
static void mbr_init_sd(void) {
  if (watchdog.TASKS_START != 1 || watchdog.CRV != 15u * 32768u ||
      !dfu_ble_start_interrupted(power.GPREGRET)) abort();
}
static void led_state(int state) { (void)state; }
static bool serial_only;
static void usb_init(bool cdc_only) { serial_only = cdc_only; usb_calls++; }
static void usb_teardown(void) {}
static bool manual_probe;
bool usb_wait_for_mount(uint32_t timeout_ms, bool manual) {
  manual_probe = manual;
  if (timeout_ms != DFU_USB_ENUMERATION_TIMEOUT_MS) abort();
  return host_mounts;
}
static void ble_stack_init(void) {
  ble_calls++;
  if (fail_start == 2) otafix_system_reset();
}
static uint32_t bootloader_dfu_start(bool ota, uint32_t timeout, bool cancel) {
  dfu_calls++; last_ota = ota; last_timeout = timeout; last_cancel = cancel;
  if (ota && fail_start == 3) return 17;
  if (ota && dfu_ble_start_interrupted(power.GPREGRET)) {
    power.GPREGRET = power.GPREGRET == DFU_MAGIC_OTA_START_APP ? 0 :
                     power.GPREGRET & ~DFU_MAGIC_OTA_START_BIT;
  }
  if (simulate_reset) {
    if (!ota) abort();
    longjmp(pin_reset, 1);
  }
  return NRF_SUCCESS;
}
'''
        harness += constants + "\n"
        harness += function(watchdog, "void otafix_watchdog_start(uint32_t ticks)") + "\n"
        harness += function(main, "static void ble_watchdog_arm(") + "\n"
        harness += function(main, "static void ble_watchdog_release(") + "\n"
        harness += "#ifdef BUTTON_DFU\n" + function(boards, "bool button_pressed(uint32_t pin)") + "\n#endif\n"
        harness += function(main, "static void serial_dfu_retry(") + "\n"
        harness += function(main, "static void check_dfu_mode(uint8_t requested_entry) {") + "\n"
        harness += r'''
int main(int argc, char **argv) {
#ifndef BUTTON_DFU
  // Only for the report below. The real RAK3401 entry path has no GPIO button.
  const unsigned BUTTON_DFU = 0, BUTTON_PULL = 0;
#endif
  if (argc != 23) return 2;
  low_power = atoi(argv[19]);
  utility = atoi(argv[18]);
  unsigned faults = atoi(argv[17]);
  uint32_t cookie = 0;
  for (unsigned n = 0; n <= faults; ++n) {
    unsigned failures = dfu_app_failures(cookie, true);
    dfu_boot_loop = failures >= 3;
    cookie = DFU_APP_ATTEMPT + failures;
  }
  if (dfu_app_failures(cookie, false) || dfu_app_failures(0xffffffff, true)) return 3;
  fail_start = atoi(argv[16]);
  if (atoi(argv[15])) power.USBREGSTATUS = POWER_USBREGSTATUS_VBUSDETECT_Msk;
  pending = atoi(argv[13]);
  if (atoi(argv[12])) memcpy(superblocks + 180, "MCULOCK1", 8);
  if (atoi(argv[22])) {
    simulate_reset = true;
    if (!setjmp(pin_reset)) {
      power.GPREGRET = DFU_MAGIC_OTA_RESET;
      check_dfu_mode(DFU_MAGIC_OTA_RESET);
      abort();
    }
    simulate_reset = false;
    now_ms = gpio_reads = primary_reads = secondary_reads = 0;
    ble_calls = dfu_calls = usb_calls = 0;
    _sd_inited = false;
    watchdog.RUNSTATUS = 0;
  }
  held_until = strtoul(argv[1], NULL, 0);
  power.GPREGRET = strtoul(argv[2], NULL, 0);
  host_mounts = atoi(argv[3]);
  release_after_qualification = atoi(argv[4]);
  single_tap = atoi(argv[5]);
  second_held = atoi(argv[7]);
  repress_after_release = atoi(argv[8]);
  application_valid = atoi(argv[9]);
  rollback_pending = atoi(argv[10]);
  if (atoi(argv[11])) {
    power.RESETREAS = POWER_RESETREAS_RESETPIN_Msk;
    dbl_reset_word = DFU_DBL_RESET_EARLY;
  }
  if (atoi(argv[6])) {
    dbl_reset_word = DFU_DBL_RESET_MAGIC;
    power.RESETREAS = POWER_RESETREAS_RESETPIN_Msk;
  }
  if (atoi(argv[20]) >= 0) dbl_reset_word = (uint32_t)atoi(argv[20]);
  if (atoi(argv[21]) >= 0) power.RESETREAS = (uint32_t)atoi(argv[21]);
  uint8_t const requested_entry = (uint8_t)power.GPREGRET;
'''
        harness += reset_context + "  unsigned const failures = 0;\n  " + context_assignment + "\n"
        harness += pending_copy
        harness += r'''
  check_dfu_mode(requested_entry);
  if (atoi(argv[14])) serial_dfu_retry(requested_entry);
  printf("{\"manual\":%u,\"entry\":%u,\"elapsed_ms\":%u,\"usb_calls\":%u,\"ble_calls\":%u,"
         "\"dfu_calls\":%u,\"ota\":%u,\"timeout_ms\":%u,\"cancel\":%u,"
         "\"gpio_reads\":%u,\"pull\":%u,\"button\":%u,"
         "\"primary_reads\":%u,\"secondary_reads\":%u,"
         "\"recovery_magic\":%u,\"insert_watch\":%u,\"wait_for_phone\":%u,"
         "\"serial_only\":%u,\"reset_word\":%u,\"reset_wait_marker\":%u,"
         "\"legacy_only\":%u,\"reset_context\":%u}\n",
         manual_probe, dfu_boot_context[1], now_ms, usb_calls, ble_calls, dfu_calls, last_ota, last_timeout,
         last_cancel, gpio_reads, BUTTON_PULL, BUTTON_DFU,
         primary_reads, secondary_reads, power.GPREGRET, insert_watch, wait_for_phone,
         serial_only, dbl_reset_word, reset_wait_marker, dfu_legacy_only, dfu_boot_context[0]);
  return 0;
}
'''
        field = ["-DMOTA_GP37=1", "-DMOTA_GP37_FIELD=1", "-DMOTA_GP37_BUTTON_BLE=1"]
        profiles = {
            "field_gat": ("gat562", field),
            "field_tower": ("heltec_mesh_tower_v2_sdcard", field + ["-DMOTA_ROLLBACK_ENABLED=1"]),
            "signed_gat562": ("gat562", ["-DDUAL_BLE_DFU=1", "-DSIGNED_FW=1"]),
            "signed_t096": ("heltec_t096", ["-DDUAL_BLE_DFU=1", "-DSIGNED_FW=1"]),
            "signed_t114": ("heltec_t114", ["-DDUAL_BLE_DFU=1", "-DSIGNED_FW=1"]),
            "gat562": ("gat562", ["-DDUAL_BLE_DFU=1"]),
            "heltec_t096": ("heltec_t096", ["-DDUAL_BLE_DFU=1"]),
            "heltec_t114": ("heltec_t114", ["-DDUAL_BLE_DFU=1"]),
            "t1000_e": ("t1000_e", ["-DREQUIRE_SINGLE_BUTTON=1", "-DDUAL_BLE_DFU=1"]),
            "pca10056": ("pca10056", ["-DMOTA_ROLLBACK_ENABLED=1"]),
            "wismesh_tag": ("wismesh_tag", []),
            "meshtracker_x1": ("meshtracker_x1", ["-DDUAL_BLE_DFU=1"]),
            "rak_recovery": ("pca10056", ["-DMOTA_RAK_SD_STORE=1", "-DMOTA_ROLLBACK_ENABLED=1"]),
            **{board: (board, ["-DDUAL_BLE_DFU=1"]) for board in cls.rak3401_boards},
        }
        for name, (board, flags) in profiles.items():
            binary = Path(cls.temp.name) / (f"{name}.exe" if os.name == "nt" else name)
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-DNRF_USBD", "-DOTAFIX_PACKED_CODE=1", *flags,
                            f'-DBOARD_HEADER="boards/{board}/board.h"',
                            "-x", "c", "-", "-I", str(ROOT / "src"),
                            "-o", str(binary)], input=harness, text=True,
                           check=True, capture_output=True)
            cls.binaries[name] = binary

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_entry(self, held_ms=0, magic=0, host=True, release=False,
                  single_tap=False, double_reset=False, second_held=False,
                  board="t1000_e", repress=False, valid_app=True, rollback=False,
                  pin_reset=False, locked=False, pending_copy=None, restart=False, vbus=True,
                  fail_start=0, faults=0, utility=False, low_power=False,
                  reset_marker=-1, reset_reason=-1, from_ble=False):
        pending = {None: 0, "rejected": 1, "finalize_failed": 2, "accepted": 3}[pending_copy]
        output = subprocess.check_output([str(self.binaries[board]), str(held_ms), str(magic),
                                          str(int(host)), str(int(release)),
                                          str(int(single_tap)), str(int(double_reset)),
                                          str(int(second_held)), str(int(repress)),
                                          str(int(valid_app)), str(int(rollback)),
                                          str(int(pin_reset)), str(int(locked)), str(pending),
                                          str(int(restart)), str(int(vbus)), str(fail_start), str(faults),
                                          str(int(utility)), str(int(low_power)),
                                          str(reset_marker), str(reset_reason), str(int(from_ble))])
        return json.loads(output)

    def test_user_and_one_reset_toggles_ble_only_with_an_unlocked_host(self):
        for board in ("heltec_t096", "heltec_t114"):
            with self.subTest(board=board):
                def hold(**kw):
                    return self.run_entry(board=board, held_ms=800, pin_reset=True, **kw)
                self.assertTrue(hold()["ota"])
                for magic in (0, 0xac):
                    usb = hold(from_ble=True, magic=magic)
                    self.assertEqual((usb["usb_calls"], usb["ble_calls"], usb["ota"]), (1, 0, 0))
                    self.assertTrue(usb["manual"])
                    self.assertTrue(hold(from_ble=True, magic=magic, host=False)["ota"])
                    locked = hold(from_ble=True, magic=magic, locked=True)
                    self.assertEqual((locked["usb_calls"], locked["ota"]), (0, 1))
                self.assertEqual(self.run_entry(board=board, from_ble=True, pin_reset=True)["dfu_calls"], 0)
                self.assertTrue(self.run_entry(board=board, from_ble=True, held_ms=800,
                                               reset_reason=4)["ota"])

    def test_diagnostic_entry_flags_describe_the_selected_mode(self):
        for board in ("t1000_e", *self.rak3401_boards):
            with self.subTest(board=board):
                entry = lambda **kw: self.run_entry(board=board, **kw)["entry"]
                self.assertEqual(entry(double_reset=True), 1)
                self.assertEqual(entry(magic=0xa8), 4)
                self.assertEqual(entry(valid_app=False), 64)
                self.assertEqual(entry(pending_copy="rejected"), 32 | 64)
                self.assertEqual(entry(double_reset=True, valid_app=False), 1 | 64)

    def test_erase_utility_only_runs_on_the_first_update_reset(self):
        for board in ("t1000_e", "pca10056", *self.rak3401_boards):
            with self.subTest(board=board):
                run = lambda **kw: self.run_entry(board=board, utility=True, **kw)["dfu_calls"]
                self.assertEqual(run(magic=0x6f), 0)
                self.assertGreater(run(magic=0x6f, pending_copy="rejected"), 0)
                self.assertGreater(run(magic=0x6f, valid_app=False), 0)
                self.assertGreater(run(), 0)
                self.assertGreater(run(host=False), 0)

    def test_failed_copy_enters_recovery_even_with_valid_old_vectors_or_skip_hint(self):
        for board in ("t1000_e", "pca10056", "meshtracker_x1", "rak_recovery"):
            for magic in (0, 0x6d, 0x6e):
                with self.subTest(board=board, magic=magic):
                    state = self.run_entry(board=board, magic=magic, host=False,
                                           rollback=True, pending_copy="rejected")
                    self.assertGreater(state["dfu_calls"], 0)
                    self.assertTrue(state["ota"])

    def test_rejected_copy_respects_explicit_ble_once_with_usb_attached(self):
        for board in (*self.rak3401_boards, "rak_recovery", "pca10056"):
            with self.subTest(board=board):
                run = lambda magic, **kw: self.run_entry(board=board, pending_copy="rejected",
                                                         magic=magic, host=True, **kw)
                ble = run(0xa8)
                self.assertEqual((ble["entry"], ble["ble_calls"], ble["usb_calls"]), (0x64, 1, 0))
                self.assertEqual(ble["insert_watch"], 1)
                for failure in (1, 2, 3):
                    interrupted = run(0xa8, fail_start=failure)
                    self.assertEqual(interrupted["reset_magic"], 0xbc)
                    retry = run(interrupted["reset_magic"])
                    self.assertEqual((retry["usb_calls"], retry["ble_calls"]), (1, 0))
                for magic in (0, 0x4e, 0x57, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb8, 0xba):
                    self.assertEqual(run(magic)["usb_calls"], 1)
                self.assertEqual(run(0xa8, low_power=True)["usb_calls"], 1)

    def test_explicit_ble_after_pending_copy_depends_on_finalization(self):
        for board in (*self.rak3401_boards, "rak_recovery", "pca10056"):
            with self.subTest(board=board):
                run = lambda result: self.run_entry(board=board, magic=0xa8, pending_copy=result)
                self.assertEqual(run("accepted"), {"reset_magic": 0, "usb_calls": 0})
                failed = run("finalize_failed")
                self.assertEqual((failed["entry"], failed["ble_calls"], failed["usb_calls"]), (0x64, 1, 0))

    def test_three_failed_app_starts_offer_recovery_after_rollback_priority(self):
        for board in ("t1000_e", "pca10056", "meshtracker_x1", "rak_recovery"):
            for faults in (1, 2):
                self.assertEqual(self.run_entry(board=board, faults=faults)["dfu_calls"], 0)
            self.assertEqual(self.run_entry(board=board, faults=3, host=False)["ota"], 1)
            self.assertEqual(self.run_entry(board=board, faults=3)["usb_calls"], 1)
        self.assertEqual(self.run_entry(board="rak_recovery", faults=3, rollback=True)["dfu_calls"], 0)

    def test_crash_loop_keeps_legacy_while_missing_app_offers_both(self):
        for board in ("heltec_t096", "heltec_t114", "wiscore_rak3401_auto", "gat562"):
            with self.subTest(board=board):
                crash = self.run_entry(board=board, faults=3, host=False)
                self.assertEqual((crash["ble_calls"], crash["legacy_only"]), (1, 1))
                missing = self.run_entry(board=board, valid_app=False, host=False)
                self.assertEqual((missing["ble_calls"], missing["legacy_only"]), (1, 0))

    def test_electrical_contract_and_idle_boot(self):
        state = self.run_entry()
        self.assertEqual((state["button"], state["pull"]), (6, 1))
        self.assertEqual((state["elapsed_ms"], state["dfu_calls"]), (0, 0))

    def test_short_wake_press_stays_with_application(self):
        for duration in (1, 100, 1500, 2990, 3000):
            with self.subTest(duration=duration):
                state = self.run_entry(duration)
                self.assertEqual(state["dfu_calls"], 0)
                self.assertLessEqual(state["elapsed_ms"], 3000)

    def test_qualified_hold_uses_usb_with_host(self):
        state = self.run_entry(10000)
        self.assertEqual((state["elapsed_ms"], state["dfu_calls"], state["usb_calls"],
                          state["ble_calls"], state["ota"], state["cancel"]),
                         (3000, 1, 1, 0, 0, 1))

    def test_repress_after_short_release_cannot_qualify_a_hold(self):
        for magic in (0, 0x6d):
            for duration in (1, 100, 1500, 2990):
                with self.subTest(magic=magic, duration=duration):
                    state = self.run_entry(duration, magic=magic, repress=True)
                    self.assertEqual((state["dfu_calls"], state["usb_calls"],
                                      state["ble_calls"]), (0, 0, 0))

    def test_release_after_hold_does_not_change_transport(self):
        state = self.run_entry(3001, release=True)
        self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"]), (1, 0, 0))

    def test_no_host_retains_existing_ble_recovery(self):
        state = self.run_entry(10000, host=False)
        self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"]), (1, 1, 1))

    def test_explicit_usb_requests_and_double_reset_win(self):
        for magic in (0x4e, 0x57):
            with self.subTest(magic=magic):
                state = self.run_entry(10000, magic=magic)
                self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"],
                                  state["timeout_ms"]), (1, 0, 0, 30000))
                self.assertEqual((state["elapsed_ms"], state["gpio_reads"]), (0, 0))
        state = self.run_entry(10000, double_reset=True)
        self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"]), (1, 0, 0))
        self.assertEqual((state["elapsed_ms"], state["gpio_reads"]), (0, 0))

    def test_explicit_ble_request_wins(self):
        state = self.run_entry(10000, magic=0xa8)
        self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"]), (0, 1, 1))
        self.assertEqual((state["elapsed_ms"], state["gpio_reads"]), (0, 0))

    rak3401_boards = ("wiscore_rak3401", "wiscore_rak3401_auto", "wiscore_rak3401_rak13302_w25q16")

    def test_first_pin_reset_waits_then_disarms(self):
        for board in self.binaries:
            with self.subTest(board=board):
                state = self.run_entry(board=board, pin_reset=True)
                self.assertEqual((state["dfu_calls"], state["elapsed_ms"], state["reset_word"]), (0, 500, 0))

    def test_ambiguous_pin_reason_needs_two_fresh_edges(self):
        for board in ("heltec_t096", "heltec_t114", *self.rak3401_boards):
            for marker in (0x5A1AD3, 0x5A1AD2, 0x5A1AD5):
                for reason in (0, 2):
                    with self.subTest(board=board, marker=marker, reason=reason):
                        # The packed startup cleared the sticky pin bit. The
                        # retained marker restores pin context through main.
                        state = self.run_entry(board=board, reset_marker=marker,
                                               reset_reason=reason, host=True)
                        self.assertEqual(state["reset_context"] & 1, 1)
                        if marker == 0x5A1AD5:
                            self.assertEqual((state["entry"], state["usb_calls"],
                                              state["dfu_calls"], state["reset_word"]), (1, 1, 1, 0))
                        else:
                            self.assertEqual((state["entry"], state["usb_calls"],
                                              state["dfu_calls"], state["elapsed_ms"],
                                              state["reset_wait_marker"], state["reset_word"]),
                                             (0, 0, 0, 500, marker, 0))

    field_boards = ("field_gat", "field_tower")

    def test_field_dfu_buttons_require_verified_s140(self):
        for board in self.field_boards:
            with self.subTest(board=board):
                for request in (dict(held_ms=1000, pin_reset=True), dict(magic=0xa8)):
                    good = self.run_entry(board=board, **request)
                    self.assertEqual((good["ble_calls"], good["usb_calls"]), (1, 0))
                    missing = self.run_entry(board=board, fail_start=1, **request)
                    self.assertEqual(missing["ble_calls"], 0)
                for magic in (0x57, 0x4e):
                    wired = self.run_entry(board=board, held_ms=1000, magic=magic)
                    self.assertEqual((wired["ble_calls"], wired["usb_calls"]), (0, 1))
                empty = self.run_entry(board=board, valid_app=False, host=False)
                self.assertEqual((empty["ble_calls"], empty["usb_calls"]), (0, 1))
        stick = self.run_entry(board="field_gat", second_held=True, pin_reset=True)
        self.assertEqual((stick["ble_calls"], stick["usb_calls"]), (1, 0))

    def test_double_reset_probes_usb_then_falls_back_to_ble(self):
        for board in self.binaries:
            for app_valid in (False, True):
                for host in (False, True):
                    with self.subTest(board=board, app_valid=app_valid, host=host):
                        state = self.run_entry(board=board, double_reset=True, valid_app=app_valid, host=host)
                        self.assertEqual((state["serial_only"], state["reset_word"]), (0, 0))
                        # Field profiles require an explicit BLE request.
                        probe = board not in self.field_boards
                        ble = probe and not host
                        self.assertEqual((state["usb_calls"], state["dfu_calls"], state["ble_calls"],
                                          state["ota"], state["cancel"], state["timeout_ms"]),
                                         (1, 1, ble, ble, probe, 0))

    def test_rak3401_recovery_keeps_manual_transport_requests_and_late_usb(self):
        for board in self.rak3401_boards:
            with self.subTest(board=board):
                self.assertEqual(self.run_entry(board=board, pin_reset=True)["dfu_calls"], 0)
                for magic in (0x4e, 0x57):
                    usb = self.run_entry(board=board, double_reset=True, magic=magic, host=False)
                    self.assertEqual((usb["usb_calls"], usb["ota"], usb["timeout_ms"]), (1, 0, 30000))
                ble = self.run_entry(board=board, magic=0xa8, double_reset=True)
                self.assertEqual((ble["usb_calls"], ble["ota"], ble["wait_for_phone"]), (0, 1, 1))
                locked = self.run_entry(board=board, double_reset=True, locked=True)
                self.assertEqual((locked["usb_calls"], locked["ota"], locked["insert_watch"]), (0, 1, 0))
                battery = self.run_entry(board=board, double_reset=True, host=False, vbus=False)
                self.assertEqual((battery["insert_watch"], battery["wait_for_phone"]), (2, 0))

    def test_explicit_serial_or_uf2_still_takes_priority_over_double_reset(self):
        for magic in (0x4e, 0x57):
            with self.subTest(magic=magic):
                state = self.run_entry(double_reset=True, magic=magic, host=False)
                self.assertEqual(state["serial_only"], magic == 0x4e)
                self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"], state["timeout_ms"]),
                                 (1, 0, 0, 30000))

    def test_stalled_serial_returns_to_the_same_usb_mode_if_still_connected(self):
        for magic in (0x4e, 0x57):
            with self.subTest(magic=magic):
                retry = self.run_entry(magic=magic, restart=True)
                self.assertEqual(retry["recovery_magic"], magic)
                unplugged = self.run_entry(magic=magic, restart=True, vbus=False)
                self.assertEqual(unplugged["recovery_magic"], 0)
                locked = self.run_entry(magic=magic, restart=True, locked=True)
                self.assertTrue(locked["ota"])
                self.assertEqual(locked["recovery_magic"], 0xac)
        automatic = self.run_entry(double_reset=True, restart=True)
        self.assertEqual(automatic["recovery_magic"], 0x57)

    def test_system_off_skip_allows_qualified_wake_hold(self):
        for host in (True, False):
            with self.subTest(host=host):
                state = self.run_entry(10000, magic=0x6d, host=host)
                self.assertEqual((state["elapsed_ms"], state["usb_calls"],
                                  state["dfu_calls"], state["ota"]),
                                 (3000, 1, 1, not host))

    def test_system_off_idle_and_short_wakes_keep_skip(self):
        for duration in (0, 1, 100, 1500, 2990, 3000):
            for single_tap in (True, False):
                with self.subTest(duration=duration, single_tap=single_tap):
                    state = self.run_entry(duration, magic=0x6d, single_tap=single_tap)
                    self.assertEqual((state["usb_calls"], state["ble_calls"],
                                      state["dfu_calls"]), (0, 0, 0))
                    self.assertLessEqual(state["elapsed_ms"], 3000)

    def test_signed_only_defaults_to_legacy_and_preserves_secure_entry(self):
        for board in ("signed_t096", "signed_t114", "signed_gat562"):
            for options, legacy_only in ((dict(held_ms=10000, pin_reset=True), 1), (dict(double_reset=True), 1),
                                         (dict(magic=0x72), 1), (dict(magic=0xa8), 0),
                                         (dict(magic=0xab), 0), (dict(valid_app=False), 0)):
                with self.subTest(board=board, options=options):
                    state = self.run_entry(board=board, host=False, **options)
                    self.assertEqual((state["ble_calls"], state["legacy_only"]), (1, legacy_only))
        stick = self.run_entry(board="signed_gat562", second_held=True, pin_reset=True)
        self.assertEqual((stick["ble_calls"], stick["legacy_only"]), (1, 1))

    def test_legacy_default_and_secure_entry(self):
        for board in ("heltec_t096", "heltec_t114", "gat562", "t1000_e"):
            legacy = self.run_entry(board=board, magic=0x72)
            normal = self.run_entry(board=board, magic=0xa8)
            self.assertEqual((legacy["legacy_only"], legacy["ble_calls"], legacy["usb_calls"]), (1, 1, 0))
            self.assertEqual(normal["legacy_only"], 0)
            self.assertEqual(legacy["recovery_magic"], normal["recovery_magic"])
            # A bootloader-owned watchdog survives the retry's software reset.
            retry = self.run_entry(board=board, magic=0x76)
            self.assertEqual((retry["legacy_only"], retry["ble_calls"], retry["usb_calls"]), (1, 1, 0))
            self.assertEqual(retry["insert_watch"], 3)
            self.assertEqual(retry["recovery_magic"], 0xac)
        stick = self.run_entry(board="gat562", second_held=True, pin_reset=True)
        self.assertEqual((stick["legacy_only"], stick["ble_calls"]), (1, 1))
        both = self.run_entry(10000, board="gat562", second_held=True, pin_reset=True)
        self.assertEqual((both["legacy_only"], both["ble_calls"]), (1, 1))
        user = self.run_entry(10000, board="gat562", pin_reset=True)
        self.assertEqual((user["legacy_only"], user["ble_calls"]), (1, 1))
        for board in ("heltec_t096", "heltec_t114", "t1000_e"):
            manual = self.run_entry(10000, board=board, host=False, pin_reset=True)
            self.assertEqual((manual["legacy_only"], manual["ble_calls"]), (1, 1), board)
            rescue = self.run_entry(board=board, host=False, valid_app=False)
            self.assertEqual((rescue["legacy_only"], rescue["ble_calls"]), (0, 1), board)
            resume = self.run_entry(board=board, magic=0xab)
            self.assertEqual((resume["legacy_only"], resume["ble_calls"]), (0, 1), board)
        for args in (dict(pin_reset=False), dict(pin_reset=True, magic=0xa8)):
            self.assertEqual(self.run_entry(board="gat562", second_held=True, **args)["legacy_only"], 0)

    def test_other_boards_keep_unconditional_skip(self):
        for board in ("pca10056", "wismesh_tag", "meshtracker_x1"):
            with self.subTest(board=board):
                state = self.run_entry(10000, magic=0x6d, board=board)
                self.assertEqual((state["elapsed_ms"], state["gpio_reads"],
                                 state["dfu_calls"]), (0, 0, 0))

    def test_x1_without_hold_delay_keeps_immediate_usb_probe(self):
        for host in (True, False):
            with self.subTest(host=host):
                state = self.run_entry(10000, host=host, board="meshtracker_x1")
                self.assertEqual((state["elapsed_ms"], state["usb_calls"],
                                  state["dfu_calls"], state["ota"]),
                                 (0, 1, 1, not host))

    def test_non_opt_in_two_button_behavior_is_preserved(self):
        # Ordinary boot retains both original primary-button observations.
        idle = self.run_entry(board="pca10056")
        self.assertEqual((idle["primary_reads"], idle["secondary_reads"],
                          idle["dfu_calls"]), (2, 0, 0))
        # Explicit BLE preserves both original short circuits: no GPIO read.
        ble = self.run_entry(10000, magic=0xa8, second_held=True, board="pca10056")
        self.assertEqual((ble["gpio_reads"], ble["elapsed_ms"], ble["ota"]), (0, 0, 1))
        # With explicit USB, the original two-button override still samples
        # both physical controls and requests BLE when both are held.
        both = self.run_entry(10000, magic=0x57, second_held=True, board="pca10056")
        self.assertEqual((both["primary_reads"], both["secondary_reads"],
                          both["ota"]), (1, 1, 1))
        one = self.run_entry(10000, magic=0x57, board="pca10056")
        self.assertEqual((one["primary_reads"], one["secondary_reads"],
                          one["ota"]), (1, 1, 0))

    def test_non_opt_in_wismesh_wake_delay_is_preserved(self):
        state = self.run_entry(10000, magic=0x57, board="wismesh_tag")
        self.assertEqual((state["elapsed_ms"], state["ota"]), (500, 1))

    def test_held_button_overrides_brief_makecode_timeout(self):
        state = self.run_entry(10000, single_tap=True)
        self.assertEqual((state["usb_calls"], state["ota"], state["timeout_ms"]), (1, 0, 0))

    def check_rollback_keeps_manual_recovery_and_first_reset_window(self, board):
        options = dict(board=board, valid_app=False, rollback=True)
        idle = self.run_entry(**options)
        self.assertEqual(idle["dfu_calls"], 0)
        self.assertEqual(self.run_entry(single_tap=True, **options)["dfu_calls"], 0)
        self.assertEqual(self.run_entry(single_tap=True, pin_reset=True, **options)["dfu_calls"], 1)
        first = self.run_entry(pin_reset=True, **options)
        self.assertEqual((first["elapsed_ms"], first["dfu_calls"]), (500, 0))
        second = self.run_entry(double_reset=True, **options)
        self.assertEqual((second["usb_calls"], second["dfu_calls"], second["ota"]), (1, 1, 0))
        button = self.run_entry(10000, host=False, **options)
        self.assertEqual((button["ble_calls"], button["dfu_calls"], button["ota"]), (1, 1, 1))
        for magic, ota in ((0x4e, 0), (0x57, 0), (0xa8, 1)):
            state = self.run_entry(magic=magic, **options)
            self.assertEqual((state["dfu_calls"], state["ota"]), (1, ota))

    def test_rollback_keeps_manual_recovery_and_first_reset_window(self):
        for board in ("pca10056", "rak_recovery"):
            with self.subTest(board=board):
                self.check_rollback_keeps_manual_recovery_and_first_reset_window(board)

    def test_usb_lock_routes_wired_entries_to_ble(self):
        for board in ("t1000_e", "meshtracker_x1", "rak_recovery"):
            for entry in (dict(magic=0x4e), dict(magic=0x57), dict(double_reset=True),
                          dict(held_ms=10000), dict(valid_app=False)):
                with self.subTest(board=board, entry=entry):
                    state = self.run_entry(board=board, locked=True, **entry)
                    self.assertEqual((state["usb_calls"], state["ble_calls"], state["ota"]), (0, 1, 1))
                    self.assertEqual(state["insert_watch"], 0)
            self.assertEqual(self.run_entry(board=board, locked=True)["dfu_calls"], 0)
        retry = self.run_entry(board="rak_recovery", valid_app=False, magic=0xaa, locked=True)
        self.assertEqual((retry["usb_calls"], retry["ota"]), (0, 1))

    def test_missing_stack_reset_and_transport_error_all_preserve_the_fallback_hint(self):
        for board in ("t1000_e", "rak_recovery"):
            for failure in (1, 2, 3):
                for valid in (True, False):
                    with self.subTest(board=board, failure=failure, valid=valid):
                        options = dict(board=board, valid_app=valid, locked=True, held_ms=10000)
                        failed = self.run_entry(magic=0xa8, fail_start=failure, **options)
                        self.assertEqual(failed["usb_calls"], 0)
                        reboot = self.run_entry(magic=failed["reset_magic"], **options)
                        self.assertEqual((reboot["usb_calls"], reboot["ble_calls"]), (0, int(not valid)))
                        if not valid:
                            self.assertGreaterEqual(reboot["elapsed_ms"], 1000)

    def test_interrupted_ble_start_prefers_app_or_pending_restore_and_respects_lock(self):
        for board, magic in (("t1000_e", 0xba), ("pca10056", 0xb8), ("rak_recovery", 0xbd)):
            with self.subTest(board=board):
                entry = dict(board=board, magic=magic)
                app = self.run_entry(held_ms=10000, single_tap=True, locked=True, **entry)
                self.assertEqual((app["dfu_calls"], app["recovery_magic"]), (0, 0))
                retry = self.run_entry(valid_app=False, locked=True, **entry)
                self.assertEqual((retry["usb_calls"], retry["insert_watch"], retry["ble_calls"]), (0, 0, 1))
                self.assertGreaterEqual(retry["elapsed_ms"], 1000)
                wired = self.run_entry(valid_app=False, **entry)
                self.assertEqual((wired["usb_calls"], wired["ota"]), (1, 0))
                if board != "t1000_e":
                    restore = self.run_entry(valid_app=False, held_ms=10000, rollback=True, locked=True, **entry)
                    self.assertEqual((restore["dfu_calls"], restore["recovery_magic"]), (0, 0))
                failed = self.run_entry(pending_copy="rejected", rollback=True, locked=True, **entry)
                self.assertEqual((failed["usb_calls"], failed["ble_calls"]), (0, 1))

    def test_watchdog_handoffs_preserve_transport_and_lock(self):
        for board in ("t1000_e", "meshtracker_x1", "pca10056", "rak_recovery"):
            with self.subTest(board=board):
                reconnect = self.run_entry(board=board, magic=0xaf, valid_app=False)
                self.assertEqual((reconnect["ble_calls"], reconnect["insert_watch"]), (1, 3))
                probe = self.run_entry(board=board, magic=0xae, valid_app=False)
                self.assertEqual((probe["usb_calls"], probe["ble_calls"]), (1, 0))
                locked = self.run_entry(board=board, magic=0xae, valid_app=False, locked=True)
                self.assertEqual((locked["usb_calls"], locked["ble_calls"]), (0, 1))
                idle = self.run_entry(board=board, magic=0xac)
                self.assertEqual(idle["dfu_calls"], int(board == "rak_recovery"))

    def test_rak_failed_ble_recovery_still_reaches_headless_radios(self):
        options = dict(board="rak_recovery", valid_app=False, magic=0xaa)
        usb = self.run_entry(**options)
        self.assertEqual((usb["usb_calls"], usb["ble_calls"], usb["ota"], usb["cancel"]),
                         (1, 0, 0, 1))
        ble = self.run_entry(host=False, **options)
        self.assertEqual((ble["usb_calls"], ble["ble_calls"], ble["ota"], ble["recovery_magic"]),
                         (1, 1, 1, 0xad))
        manual = self.run_entry(board="rak_recovery", magic=0xaa, double_reset=True)
        self.assertEqual((manual["usb_calls"], manual["ble_calls"], manual["ota"]), (1, 0, 0))

    def test_unlocked_ble_arms_watcher_for_recovery_after_a_later_failure(self):
        for board in ("t1000_e", "meshtracker_x1", "rak_recovery"):
            with self.subTest(board=board):
                # The internal hotplug marker must override boards that normally
                # choose BLE immediately on a no-app boot.
                charger = self.run_entry(board=board, valid_app=False, host=False, magic=0xaa)
                self.assertEqual((charger["usb_calls"], charger["insert_watch"]), (1, 2))
                host = self.run_entry(board=board, valid_app=False, host=True, magic=0xaa)
                self.assertEqual((host["usb_calls"], host["ota"], host["cancel"], host["insert_watch"]), (1, 0, 1, 0))
                self.assertEqual(self.run_entry(board=board, valid_app=False, magic=0xa8)["insert_watch"], 1)
                self.assertEqual(self.run_entry(board=board, valid_app=True, magic=0xa8)["insert_watch"], 1)
                self.assertEqual(self.run_entry(board=board, valid_app=True, magic=0xab)["insert_watch"], 3)
                self.assertEqual(self.run_entry(board=board, valid_app=False, magic=0xab)["insert_watch"], 3)
                self.assertEqual(self.run_entry(board=board, valid_app=True, magic=0xaa)["usb_calls"], 1)


if __name__ == "__main__":
    unittest.main()
