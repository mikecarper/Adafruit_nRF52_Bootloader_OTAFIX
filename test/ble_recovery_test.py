#!/usr/bin/env python3
"""Execute production BLE recovery hints and their settings-commit boundary."""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "lib/sdk11/components/libraries/bootloader_dfu"


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"unterminated production function: {signature}")


def declaration(source, name):
    end = source.index(name) + len(name)
    return source[source.rfind("typedef ", 0, end):end]


class BleRecoveryTest(unittest.TestCase):
    def test_power_warning_blocks_busy_erase_retry_without_reporting_bank_cleared(self):
        board = (ROOT / "src/boards/boards.c").read_text()
        main = (ROOT / "src/main.c").read_text()
        storage = ROOT / "lib/sdk11/components/drivers_nrf/pstorage"
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <setjmp.h>
#include "dfu_status.h"
#include "nrf_error.h"
#include "nrf_soc.h"
#include "pstorage.h"
#define NRF_EVT_POWER_FAILURE_WARNING 9u
#define DFU_RETRY_TAG 0xd7f05200u
#define APP_ERROR_CHECK(code) do { if (code) longjmp(reset, code); } while (0)
static jmp_buf reset;
static uint32_t event, calls, retry_hint, m_data_written, m_image_size;
#define m_sd_prefix 0u
static bool power_warning;
static dfu_ui_state_t ui_state = DFU_UI_ERASE, last_error;
dfu_diagnostic_t dfu_current = {4320, 710296, DFU_DIAG_LEGACY, DFU_UI_ERASE}, dfu_previous;
static uint32_t sd_evt_get(uint32_t *next) { *next = event; return NRF_SUCCESS; }
static void otafix_watchdog_feed(void) {}
static void board_watchdog_feed(void) {}
uint32_t board_millis(void) { return 0; }
bool dfu_power_low(void) { return power_warning; }
void otafix_system_reset(void) { assert(0); }
uint32_t sd_flash_page_erase(uint32_t page) { ++calls; return NRF_ERROR_BUSY; }
const void *pstorage_test_flash(uint32_t addr) { assert(0); }
uint32_t sd_flash_write(uint32_t *dst, const uint32_t *src, uint32_t words) { assert(0); }
uint32_t pstorage_progress_get(void);
void pstorage_process(void);
bool pstorage_write_pending(void);
enum { DATA_PACKET, INIT_PACKET, START_PACKET, DFU_STATE_PREPARING, DFU_STATE_RX_DATA_PKT, DFU_STATE_RDY };
static unsigned m_dfu_state = DFU_STATE_PREPARING;
static void unexpected(void) { assert(0); }
static struct { void (*cleared)(void); } m_functions = {unexpected};
static void (*m_data_pkt_cb)(unsigned, uint32_t, uint8_t *);
void board_dfu_progress(uint32_t written, uint32_t total) { assert(0); }
#ifndef DUALBANK_FW
static uint8_t m_first_page[4096];
static bool m_waiting_for_first_page;
#endif
'''
        harness += function(board, "void board_dfu_retry(") + "\n"
        harness += function(board, "static void consume_retry_hint(") + "\n"
        harness += function(main, "uint32_t proc_soc(void) {") + "\n"
        harness += r'''
/* CALLBACK */
int main(void) {
  uint8_t erased = 0;
  pstorage_handle_t handle;
  pstorage_module_param_t params = {.cb = pstorage_callback_handler};
  assert(!pstorage_init() && !pstorage_register(&params, &handle));
  dfu_page_erased = &erased;
  dfu_image_page_count = 1;
  handle.block_id = 0x26000;
  assert(!pstorage_clear(&handle, 4096) && calls == 1);
  event = NRF_EVT_POWER_FAILURE_WARNING;
  proc_soc();
  assert(power_warning && pstorage_write_pending() && !retry_hint);
  event = NRF_EVT_FLASH_OPERATION_SUCCESS; // belongs to the operation that caused BUSY
  int result = setjmp(reset);
  if (!result) proc_soc();
  assert(result == NRF_ERROR_FORBIDDEN && calls == 1 && !pstorage_write_pending());
  assert(!erased && m_dfu_state == DFU_STATE_PREPARING);
  ui_state = DFU_UI_IDLE;
  consume_retry_hint();
  assert(last_error == DFU_UI_FAILED && !retry_hint);
#ifdef DUAL_BLE_DFU
  assert(dfu_previous.received == 4320 && dfu_previous.total == 710296);
  assert(dfu_previous.phase == DFU_UI_ERASE && dfu_previous.transport == DFU_DIAG_LEGACY);
#endif
}
'''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / ("power.exe" if os.name == "nt" else "power")
            for bank, flags in (("single", ["-DDUAL_BLE_DFU", "-DDFU_ACCEPT_SIGNED_FORMAT"]),
                                ("dual", ["-DDUALBANK_FW", "-DSIGNED_FW"])):
                with self.subTest(bank=bank):
                    source = (CORE / f"dfu_{bank}_bank.c").read_text()
                    callback = function(source, "static void pstorage_callback_handler(")
                    subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                    "-Werror", "-Wno-unused-parameter", "-Wno-int-to-pointer-cast",
                                    "-DNRF52_SERIES", "-DNRF52840_XXAA", *flags,
                                    "-I" + str(ROOT / "test/pstorage_stubs"), "-I" + str(storage),
                                    "-I" + str(ROOT / "src"), str(storage / "pstorage_raw.c"),
                                    "-x", "c", "-", "-o", str(binary)],
                                   input=harness.replace("/* CALLBACK */", callback), text=True, check=True)
                    subprocess.run([str(binary)], check=True, timeout=5)

    def test_single_led_recovery_signals_and_retained_reason(self):
        board = (ROOT / "src/boards/boards.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include "dfu_result.h"
volatile dfu_result_t dfu_result;
#define LEDS_NUMBER 1
#define LED_PRIMARY 0
#define LED_STATE_ON 0
#define DUAL_BLE_DFU
#define BOARD_RGB_BRIGHTNESS 0
#define DFU_RETRY_TAG 0xd7f05200u
enum { STATE_USB_MOUNTED, STATE_BOOTLOADER_STARTED, STATE_USB_UNMOUNTED, STATE_WRITING_STARTED,
       STATE_WRITING_FINISHED, STATE_BLE_CONNECTED, STATE_BLE_DISCONNECTED };
static uint32_t primary_cycle_length = 300, _systick_count, rgb_color, retry_hint;
static bool temp_color_active, partial, dfu_boot_loop;
static uint8_t write_pulse_ticks;
static unsigned duty;
static dfu_ui_state_t ui_state, last_error;
dfu_diagnostic_t dfu_current, dfu_previous;
static bool link_used = true;
static bool secure_dfu_ble_link_used(void) { return link_used; }
static bool secure_dfu_ble_has_session(void) { return partial; }
static void led_pwm_duty_cycle(unsigned led, unsigned value) { assert(!led); duty = value; }
'''
        for signature in ("void board_dfu_status(", "void board_dfu_retry(", "void board_dfu_keep_error(", "static void consume_retry_hint(",
                          "void led_state(", "void led_tick("):
            harness += function(board, signature) + "\n"
        harness += r'''
static unsigned pulses(void) {
  unsigned count = 0, previous = 0;
  for (_systick_count = 0; _systick_count < 2048; ++_systick_count) {
    led_tick();
    if (!previous && duty) ++count;
    previous = duty;
  }
  return count;
}
int main(void) {
  led_state(STATE_BLE_DISCONNECTED);
  assert(pulses() == 2); // One per second
  dfu_boot_loop = true;
  assert(pulses() == 4);
  dfu_boot_loop = false;
  write_pulse_ticks = 120;
  board_dfu_status(DFU_UI_VERIFY);
  assert(pulses() == 4);
  _systick_count = 192; led_tick(); assert(duty == 255);
  write_pulse_ticks = 0;
  led_state(STATE_BLE_CONNECTED);
  _systick_count = 1500; led_tick(); assert(duty == 0x4f);
  led_state(STATE_BLE_DISCONNECTED);
  assert(ui_state == DFU_UI_IDLE && !last_error);
  led_state(STATE_BLE_CONNECTED);
  partial = true;
  led_state(STATE_BLE_DISCONNECTED);
  assert(last_error == DFU_UI_LINK_LOST && pulses() == 3);
  dfu_current = (dfu_diagnostic_t){228123, 710296, DFU_DIAG_SECURE, DFU_UI_WRITE};
  board_dfu_status(DFU_UI_WRITE);
  write_pulse_ticks = 120;
  for (unsigned tick = 0; tick < 120; ++tick) {
    led_tick();
    assert(duty == (tick < 60 ? 255u : 0u));
  }
  for (unsigned state = DFU_UI_TIMEOUT; state <= DFU_UI_STALLED; ++state) {
    board_dfu_status(state);
    led_state(STATE_BLE_DISCONNECTED);
    board_dfu_retry(DFU_UI_LINK_LOST);
    ui_state = last_error = DFU_UI_IDLE;
    consume_retry_hint();
    assert(!retry_hint && last_error == state && ui_state == state);
    assert(dfu_previous.received == 228123 && dfu_previous.total == 710296);
    assert(dfu_previous.transport == DFU_DIAG_SECURE && dfu_previous.phase == DFU_UI_WRITE);
    assert(pulses() == (state == DFU_UI_TIMEOUT || state == DFU_UI_STALLED ? 2u : 3u));
    led_state(STATE_BLE_CONNECTED);
    assert(last_error == state);
  }
  link_used = false;
  led_state(STATE_BLE_DISCONNECTED);
  assert(last_error == DFU_UI_STALLED && dfu_previous.received == 228123);
  board_dfu_keep_error();
  ui_state = last_error = DFU_UI_IDLE;
  consume_retry_hint();
  assert(last_error == DFU_UI_STALLED && dfu_previous.received == 228123);
  board_dfu_status(DFU_UI_SAVED);
  led_tick(); assert(duty == 255);
}
'''
        self.run_recovery_harness(harness)

    def run_recovery_harness(self, harness):
        with tempfile.TemporaryDirectory() as directory:
            exe = str(Path(directory) / "ble_link_test")
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "src"), "-x", "c", "-", "-o", exe],
                           input=harness, text=True, check=True)
            subprocess.run([exe], check=True)

    def test_stuck_phone_and_lost_advertising(self):
        source = (CORE / "dfu_transport_ble.c").read_text()
        terminated = source[source.index("case BLE_GAP_EVT_ADV_SET_TERMINATED:"):
                            source.index("case BLE_EVT_USER_MEM_REQUEST:")]
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include "dfu_timeout.h"
#include "dfu_status.h"
#define NRF_SUCCESS 0
#define BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION 19
#define BLE_CONN_CFG_HIGH_BANDWIDTH 2
#define BLE_GAP_EVT_ADV_SET_TERMINATED 1
#define IS_CONNECTED() (m_conn_handle != 0)
static bool m_tear_down_in_progress, m_is_advertising;
static unsigned m_conn_handle, _adv_handle = 8, disconnects, restarts, probes, stalls;
static uint32_t link_checked_ms;
static int sd_ble_gap_disconnect(unsigned h, unsigned reason) {
  assert(h == 9 && reason == 19); ++disconnects; return NRF_SUCCESS;
}
void board_dfu_status(dfu_ui_state_t s) { assert(s == DFU_UI_STALLED); ++stalls; }
static int sd_ble_gap_adv_start(unsigned h, unsigned cfg) {
  assert(h == 8 && cfg == 2); ++probes; return 1;
}
static void advertising_start(void) { assert(!m_is_advertising); m_is_advertising = true; ++restarts; }
''' + function(source, "void dfu_transport_ble_maintain(") + r'''
static void terminate(unsigned handle) {
  struct { struct { struct { struct { struct { unsigned adv_handle; }
    adv_set_terminated; } params; } gap_evt; } evt; } evt, *p_ble_evt = &evt;
  evt.evt.gap_evt.params.adv_set_terminated.adv_handle = handle;
  switch (1) {
''' + terminated + r'''
  }
}
int main(void) {
  uint32_t start = UINT32_MAX - 250;
  link_checked_ms = start;
  m_conn_handle = 9;
  dfu_transport_ble_maintain(start + 59999);
  assert(!disconnects);
  dfu_transport_ble_maintain(start + 60000);
  dfu_transport_ble_maintain(start + 60001);
  assert(disconnects == 1 && stalls == 1 && !probes);
  m_is_advertising = true;
  terminate(8);
  m_conn_handle = 0;
  terminate(7);
  m_tear_down_in_progress = true;
  terminate(8);
  dfu_transport_ble_maintain(start + 120000);
  assert(!restarts && !probes);
  m_tear_down_in_progress = false;
  terminate(8);
  dfu_transport_ble_maintain(start + 120000);
  assert(restarts == 1 && probes == 1 && disconnects == 1);
}
'''
        self.run_recovery_harness(harness)

    def test_usb_insert_yields_only_from_idle_ble(self):
        transport = (CORE / "dfu_transport_ble.c").read_text()
        main = (ROOT / "src/main.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include "dfu_entry.h"
#define NRF_SUCCESS 0u
static bool connected, m_tear_down_in_progress, stack_connected, inserted;
static unsigned stops, disables, resets, _adv_handle;
static struct { uint32_t GPREGRET; } power;
#define NRF_POWER (&power)
#define IS_CONNECTED() (connected)
static unsigned sd_ble_gap_adv_stop(unsigned handle) {
  assert(handle == _adv_handle);
  ++stops; return stack_connected ? 8 : NRF_SUCCESS;
}
static bool usb_wait_inserted(void) {
  return inserted;
}
static unsigned kept;
static void board_dfu_keep_error(void) { ++kept; }
static void disable_softdevice(void) { ++disables; }
static void otafix_system_reset(void) { ++resets; }
'''
        harness += function(transport, "bool dfu_transport_ble_release_for_usb(void)") + "\n"
        harness += function(main, "void dfu_poll_usb_hotplug(void)") + r'''
int main(void) {
  power.GPREGRET = 0xadu; // RAK retry with the inherited BLE watchdog.
  inserted = false;
  dfu_poll_usb_hotplug();
  assert(!resets && !stops && !disables); // No eligible cable, or in the reconnect window.
  inserted = true; connected = true;
  dfu_poll_usb_hotplug();
  assert(!resets && !stops && !disables);
  connected = false;
  m_tear_down_in_progress = true;
  dfu_poll_usb_hotplug();
  assert(!resets && !stops);
  inserted = true; m_tear_down_in_progress = false; stack_connected = true;
  dfu_poll_usb_hotplug();
  assert(!resets && stops == 1 && !disables); // Pending CONNECTED in stack.
  inserted = true; stack_connected = false;
  dfu_poll_usb_hotplug();
  assert(resets == 1 && stops == 2 && disables == 1 && kept == 1);
  assert(power.GPREGRET == (DFU_MAGIC_OTA_USB | DFU_MAGIC_OTA_WDT));
  power.GPREGRET = 0xff; // A non-BLE marker with bit 2 set does not own the watchdog.
  dfu_poll_usb_hotplug();
  assert(resets == 2 && power.GPREGRET == DFU_MAGIC_OTA_USB);
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-usb-hotplug-") as directory:
            binary = Path(directory) / ("hotplug.exe" if os.name == "nt" else "hotplug")
            for rak in (False, True):
                for secure_profile in (False, True):
                    with self.subTest(rak=rak, secure=secure_profile):
                        flags = (["-DMOTA_RAK_SD_STORE"] if rak else []) + (["-DDUAL_BLE_DFU"] if secure_profile else [])
                        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                                        *flags, "-I" + str(ROOT / "src"), "-x", "c", "-", "-o", str(binary)],
                                       input=harness, text=True, check=True)
                        subprocess.run([str(binary)], check=True)

    def test_forced_ble_restart_cannot_apply_a_previous_lora_handoff(self):
        source = (ROOT / "src/main.c").read_text()
        gate = re.search(r"if\s*\(\s*!bootloader_must_be_reentered\s*&&\s*ota_delta_check_and_apply\(\)",
                         source)
        self.assertIsNotNone(gate, "forced recovery must bypass application-driven apply")
        harness = r'''
#include <assert.h>
#include <stdbool.h>
static unsigned applies, resets;
static bool apply_success;
static bool ota_delta_check_and_apply(void) { ++applies; return apply_success; }
static void otafix_system_reset(void) { ++resets; }
static void handoff(bool bootloader_must_be_reentered) {
'''
        harness += function(source, gate.group(0)) + "}\n"
        harness += r'''
int main(void) {
  for (unsigned force = 0; force != 2; ++force) {
    for (unsigned success = 0; success != 2; ++success) {
      applies = resets = 0; apply_success = success != 0;
      handoff(force != 0);
      assert(applies == (unsigned)!force);
      assert(resets == (unsigned)(!force && success));
    }
  }
  return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-ble-apply-gate-") as directory:
            binary = Path(directory) / ("gate.exe" if os.name == "nt" else "gate")
            subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-x", "c", "-", "-o", str(binary)],
                           input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True)

    def test_ble_watchdog_ownership_and_handoff(self):
        source = (ROOT / "src/main.c").read_text()
        mode = function(source, "static void check_dfu_mode(uint8_t requested_entry) {")
        entry = mode.index("ble_watchdog_arm(valid_app);")
        self.assertLess(entry, mode.index("board_display_init()"))
        self.assertLess(entry, mode.index("ble_stack_init();"))
        main = function(source, "int main(void)")
        app = main[main.index("board_watchdog_teardown();"):]
        handoff = app[:app.index("bootloader_app_start();")]
        self.assertIn("ble_watchdog_release(0);", handoff)
        completed = function(main, "if (reset_after_app_update)")
        self.assertIn("reboot_after_dfu(entry);", completed)
        reboot = function(source, "static void reboot_after_dfu(")
        self.assertLess(reboot.index("ble_watchdog_release(entry);"), reboot.index("board_teardown();"))
        harness = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include "dfu_entry.h"
#include "dfu_status.h"
#define DFU_HAS_DISPLAY 1
static dfu_ui_state_t shown;
static bool committed;
static unsigned frames;
static bool bootloader_dfu_app_update_complete(void) { return committed; }
void board_dfu_status(dfu_ui_state_t state) { shown = state; }
static void board_display_poll(void) { ++frames; }
#define WDT_CONFIG_SLEEP_Msk 1u
#define WDT_RREN_RR0_Msk 1u
#define WDT_RR_RR_Reload 0x6e524635u
static struct { uint32_t GPREGRET, GPREGRET2; } power;
static struct { uint32_t RUNSTATUS, CONFIG, CRV, RREN, TASKS_START, RR[8]; } watchdog;
#define NRF_POWER (&power)
#define NRF_WDT (&watchdog)
static jmp_buf waiting_for_watchdog;
#define __WFE() longjmp(waiting_for_watchdog, 1)
'''
        watchdog = (ROOT / "src/watchdog.c").read_text()
        harness += function(watchdog, "void otafix_watchdog_start(") + "\n"
        harness += function(watchdog, "void otafix_watchdog_feed(") + "\n"
        harness += function(source, "static void ble_watchdog_arm(") + "\n"
        harness += function(source, "static void ble_watchdog_release(") + "\n"
        harness += r'''
static void expect_release(uint32_t magic, uint32_t next) {
  power.GPREGRET = magic;
  committed = next == 0;
  frames = 0;
  if (setjmp(waiting_for_watchdog) == 0) {
    ble_watchdog_release(next);
    assert(!"watchdog must expire before app or copy handoff");
  }
  assert(frames == 1 && shown == (committed ? DFU_UI_SAVED : DFU_UI_RESTART));
  assert(power.GPREGRET == next);
}

int main(void) {
  power.GPREGRET2 = 0xd5;
  const uint32_t entries[] = {0, DFU_MAGIC_OTA_RESET, DFU_MAGIC_OTA_RESUME, DFU_MAGIC_OTA_RESUME | DFU_MAGIC_OTA_WDT};
  for (unsigned valid = 0; valid < 2; ++valid) {
    for (unsigned i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
      watchdog.RUNSTATUS = 0;
      watchdog.TASKS_START = 0;
      power.GPREGRET = entries[i];
      ble_watchdog_arm(valid);
      assert(power.GPREGRET == 0xbc && dfu_ble_start_interrupted(power.GPREGRET));
      assert(watchdog.CONFIG == 1 && watchdog.CRV == 15 * 32768 &&
             watchdog.RREN == 1 && watchdog.TASKS_START == 1);
      watchdog.RUNSTATUS = 1;
      expect_release(0xbc, 0);
      expect_release(0xac, 0x6e);
      expect_release(0xae, 0x70);
      expect_release(0xaf, DFU_MAGIC_OTA_RESET);
    }
  }
  // Inherited application watchdogs keep their channels and timeout.
  watchdog.CRV = 60 * 32768; watchdog.RREN = 0x42; watchdog.TASKS_START = 0;
  power.GPREGRET = DFU_MAGIC_OTA_RESET;
  ble_watchdog_arm(false);
  assert(power.GPREGRET == 0xb8);
  assert(watchdog.CRV == 60 * 32768 && watchdog.RREN == 0x42 && watchdog.TASKS_START == 0);
  for (unsigned i = 0; i < 8; ++i) {
    assert(watchdog.RR[i] == (i == 1 || i == 6 ? 0x6e524635u : 0u));
  }
  if (setjmp(waiting_for_watchdog) != 0) assert(false);
  ble_watchdog_release(0);
  assert(power.GPREGRET == 0 && watchdog.RUNSTATUS == 1);
  ble_watchdog_arm(true);
#ifdef MOTA_RAK_SD_STORE
  assert(power.GPREGRET == 0xb8);
#else
  assert(power.GPREGRET == DFU_MAGIC_OTA_START_APP);
#endif
  power.GPREGRET = DFU_MAGIC_OTA_USB | DFU_MAGIC_OTA_WDT;
  ble_watchdog_arm(false);
#ifdef MOTA_RAK_SD_STORE
  assert(power.GPREGRET == 0xbd);
#else
  assert(power.GPREGRET == 0xbc);
#endif
  assert(watchdog.TASKS_START == 0);
  watchdog.RUNSTATUS = 0;
  ble_watchdog_release(0);
  assert(power.GPREGRET == 0);

  const uint32_t other[] = {0x6a, 0x6b, 0x4e, 0x57, 0x6d, 0xd1, 0xff};
  for (unsigned i = 0; i < sizeof(other) / sizeof(other[0]); ++i) {
    power.GPREGRET = other[i];
    ble_watchdog_arm(false);
    ble_watchdog_release(0);
    assert(power.GPREGRET == other[i] && !watchdog.TASKS_START);
  }
  assert(power.GPREGRET2 == 0xd5);
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-owned-watchdog-") as directory:
            binary = Path(directory) / ("watchdog.exe" if os.name == "nt" else "watchdog")
            for flags in ([], ["-DMOTA_RAK_SD_STORE"]):
                subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                "-Werror", *flags, "-I" + str(ROOT / "src"), "-x", "c", "-", "-o", str(binary)],
                               input=harness, text=True, check=True)
                subprocess.run([str(binary)], check=True)

    def test_hint_is_owned_by_ble_and_cleared_only_after_settings_commit(self):
        source = (CORE / "bootloader.c").read_text()
        types = (CORE / "dfu_types.h").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <setjmp.h>
#include "bootloader_types.h"
#include "dfu_entry.h"
#define NRF_SUCCESS 0u
#include "dfu_status.h"
void board_dfu_retry(dfu_ui_state_t reason) {
  assert(reason == DFU_UI_LINK_LOST || reason == DFU_UI_FAILED);
}
#define PSTORAGE_STORE_OP_CODE 1u
#define PSTORAGE_CLEAR_OP_CODE 2u
static jmp_buf fatal;
static uint32_t fatal_code;
#define APP_ERROR_CHECK(value) do { uint32_t code_ = (value); \
  if (code_ != NRF_SUCCESS) { fatal_code = code_; longjmp(fatal, 1); } } while (0)
typedef struct { uint32_t block_id; } pstorage_handle_t;
static struct { uint32_t GPREGRET, GPREGRET2; } power;
#define NRF_POWER (&power)
static bool ota, settings_integrity = true;
static unsigned gets, sets, clears, saves;
static uint32_t get_error, set_error, clear_error;
static bool is_ota(void) { return ota; }
static uint32_t sd_power_gpregret_get(uint32_t index, uint32_t *value) {
  assert(index == 0); ++gets;
  if (get_error == 0) *value = power.GPREGRET;
  return get_error;
}
static uint32_t sd_power_gpregret_set(uint32_t index, uint32_t value) {
  assert(index == 0 && value == DFU_MAGIC_OTA_RESET); ++sets;
  if (set_error == 0) power.GPREGRET |= value;
  return set_error;
}
static uint32_t sd_power_gpregret_clr(uint32_t index, uint32_t value) {
  assert(index == 0 && value == DFU_MAGIC_OTA_RESET); ++clears;
  if (clear_error == 0) power.GPREGRET &= ~value;
  return clear_error;
}
static bootloader_settings_t before, saved;
static void bootloader_util_settings_get(bootloader_settings_t const **settings) {
  *settings = &before;
}
static bool bootloader_settings_integrity_valid(bootloader_settings_t const *settings) {
  assert(settings == &before); return settings_integrity;
}
static uint32_t dfu_transport_ble_close(void) { return NRF_SUCCESS; }
static uint32_t dfu_transport_serial_close(void) { return NRF_SUCCESS; }
'''
        harness += declaration(source, "bootloader_status_t;")
        harness += declaration(types, "dfu_update_status_code_t;")
        harness += declaration(types, "dfu_update_status_t;")
        harness += r'''
static bootloader_status_t m_update_status;
static uint8_t m_settings_store_pending;
static void bootloader_settings_save(bootloader_settings_t *settings) {
  saved = *settings; ++saves;
  m_settings_store_pending = 2;
}
'''
        for signature in (
            "static void bootloader_ble_recovery_hint(bool retain)",
            "static void pstorage_callback_handler(",
            "void bootloader_dfu_restart(void)",
            "void bootloader_dfu_update_process(",
            "bool bootloader_dfu_app_update_complete(void)",
        ):
            harness += function(source, signature) + "\n"
        harness += r'''
static void reset_case(bool use_ota, uint32_t magic) {
  ota = use_ota; power.GPREGRET = magic; power.GPREGRET2 = 0xD5;
  settings_integrity = true;
  gets = sets = clears = saves = 0;
  get_error = set_error = clear_error = fatal_code = 0;
  m_update_status = BOOTLOADER_UPDATING;
  m_settings_store_pending = 0;
  before = (bootloader_settings_t){.bank_0 = BANK_VALID_APP, .bank_0_crc = 0x1234,
    .bank_1 = BANK_INVALID_APP, .bank_0_size = 512};
}
static void callback(unsigned operation) {
  pstorage_callback_handler(NULL, operation, NRF_SUCCESS, NULL, 0);
}
int main(void) {
  const uint32_t magics[] = {0, DFU_MAGIC_OTA_RESET, 0xac, 0xad, 0xae, 0xaf, 0x4E, 0x57, 0x6D, 0xD1, 0xFF};
  for (unsigned use_ota = 0; use_ota != 2; ++use_ota) {
    for (unsigned i = 0; i != sizeof(magics) / sizeof(magics[0]); ++i) {
      reset_case(use_ota != 0, magics[i]);
      bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = DFU_BANK_0_ERASED});
      const uint32_t expected = ota && magics[i] == 0 ? DFU_MAGIC_OTA_RESET : magics[i];
      assert(power.GPREGRET == expected && power.GPREGRET2 == 0xD5);
      assert(saves == 1 && saved.bank_0 == BANK_INVALID_APP);
      assert(saved.bank_0_size == 0 && saved.bank_0_crc == 0);
      assert(ota ? gets == 1 : gets == 0);
      assert(sets == (unsigned)(ota && magics[i] == 0));
      /* Completing invalidation is not a successful firmware update. */
      callback(PSTORAGE_STORE_OP_CODE); callback(PSTORAGE_STORE_OP_CODE);
      assert(power.GPREGRET == expected && clears == 0);
    }
  }
  const unsigned late[] = {DFU_TIMEOUT, DFU_BANK_0_ERASED, DFU_UPDATE_APP_COMPLETE,
    DFU_UPDATE_SD_COMPLETE, DFU_UPDATE_BOOT_COMPLETE, DFU_UPDATE_SD_SWAPPED, DFU_RESET};
  const unsigned complete[] = {DFU_UPDATE_APP_COMPLETE, DFU_UPDATE_SD_COMPLETE,
                               DFU_UPDATE_BOOT_COMPLETE, DFU_UPDATE_SD_SWAPPED};
  for (unsigned use_ota = 0; use_ota != 2; ++use_ota) {
    for (unsigned mode = 0; mode != sizeof(complete) / sizeof(complete[0]); ++mode) {
      for (unsigned i = 0; i != sizeof(magics) / sizeof(magics[0]); ++i) {
        reset_case(use_ota != 0, magics[i]);
        bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = complete[mode],
          .app_crc = 0x4321, .app_size = 256, .sd_size = 128, .bl_size = 64});
        const bool app_update = complete[mode] == DFU_UPDATE_APP_COMPLETE;
        const bootloader_status_t saving = app_update ? BOOTLOADER_APP_SETTINGS_SAVING
                                                     : BOOTLOADER_SETTINGS_SAVING;
        assert(m_update_status == saving && saves == 1);
        assert(!bootloader_dfu_app_update_complete());
        if (complete[mode] == DFU_UPDATE_APP_COMPLETE) {
          assert(saved.bank_0 == BANK_VALID_APP && saved.bank_0_crc == 0x4321);
          assert(saved.bank_0_size == 256 && saved.bank_1 == BANK_INVALID_APP);
          assert(saved.sd_image_size == 0 && saved.bl_image_size == 0 && saved.app_image_size == 0);
        } else if (complete[mode] == DFU_UPDATE_SD_COMPLETE) {
          assert(saved.bank_0 == BANK_VALID_SD && saved.bank_0_crc == 0x4321);
          assert(saved.bank_0_size == 448 && saved.bank_1 == BANK_INVALID_APP);
          assert(saved.sd_image_size == 128 && saved.bl_image_size == 64 && saved.app_image_size == 256);
        }
        /* Neither erase completion nor the first settings fragment may release the hint. */
        callback(PSTORAGE_CLEAR_OP_CODE);
        assert(m_settings_store_pending == 2 && power.GPREGRET == magics[i]);
        assert(m_update_status == saving && !bootloader_dfu_app_update_complete());
        callback(PSTORAGE_STORE_OP_CODE);
        assert(m_settings_store_pending == 1 && power.GPREGRET == magics[i]);
        assert(m_update_status == saving && !bootloader_dfu_app_update_complete());
        /* Events already in the scheduler must not abort or replace an accepted commit. */
        bootloader_settings_t const in_flight = saved;
        for (unsigned event = 0; event < sizeof(late) / sizeof(late[0]); ++event) {
          bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = late[event],
                                                             .restart_into_bootloader = true});
          assert(m_update_status == saving && m_settings_store_pending == 1 && saves == 1);
          assert(memcmp(&saved, &in_flight, sizeof(saved)) == 0 && power.GPREGRET == magics[i]);
        }
        bootloader_dfu_restart();
        assert(m_update_status == saving && m_settings_store_pending == 1);
        callback(PSTORAGE_STORE_OP_CODE);
        assert(m_update_status == (app_update ? BOOTLOADER_APP_COMPLETE : BOOTLOADER_COMPLETE));
        assert(bootloader_dfu_app_update_complete() == app_update);
        assert(power.GPREGRET == (ota && magics[i] == DFU_MAGIC_OTA_RESET ? 0 : magics[i]));
        assert(power.GPREGRET2 == 0xD5);
        assert(clears == (unsigned)(ota && magics[i] == DFU_MAGIC_OTA_RESET));
        /* A repeated completion callback cannot clear a later unrelated request. */
        power.GPREGRET = 0xD1;
        callback(PSTORAGE_STORE_OP_CODE);
        bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = DFU_TIMEOUT});
        bootloader_dfu_restart();
        assert(m_update_status == (app_update ? BOOTLOADER_APP_COMPLETE : BOOTLOADER_COMPLETE));
        assert(power.GPREGRET == 0xD1 && saves == 1);
      }
    }
  }
  /* BOOT preserves the prior sealed application, while SWAPPED invalidates an SD staging bank. */
  const unsigned prior_banks[] = {BANK_VALID_APP, BANK_VALID_SD, BANK_INVALID_APP, BANK_ERASED};
  for (unsigned swapped = 0; swapped != 2; ++swapped) {
    for (unsigned integrity = 0; integrity != 2; ++integrity) {
      for (unsigned bank = 0; bank != sizeof(prior_banks) / sizeof(prior_banks[0]); ++bank) {
        reset_case(true, DFU_MAGIC_OTA_RESET);
        settings_integrity = integrity != 0;
        before.bank_0 = prior_banks[bank];
        bootloader_dfu_update_process(&(dfu_update_status_t){
          .status_code = swapped ? DFU_UPDATE_SD_SWAPPED : DFU_UPDATE_BOOT_COMPLETE,
          .sd_size = 128, .bl_size = 64, .app_size = 256, .sd_image_start = 4096});
        const bool preserves = integrity && !(swapped && before.bank_0 == BANK_VALID_SD);
        assert(saved.bank_0 == (preserves ? before.bank_0 : BANK_INVALID_APP));
        assert(saved.bank_0_crc == (preserves ? before.bank_0_crc : 0));
        assert(saved.bank_0_size == (preserves ? before.bank_0_size : 0));
        assert(saved.bank_1 == (swapped ? BANK_INVALID_APP : BANK_VALID_BOOT));
        assert(saved.sd_image_size == (swapped ? 0 : 128));
        assert(saved.bl_image_size == (swapped ? 0 : 64));
        assert(saved.app_image_size == (swapped ? 0 : 256));
        assert(saved.sd_image_start == 0 && power.GPREGRET == DFU_MAGIC_OTA_RESET);
        callback(PSTORAGE_STORE_OP_CODE); callback(PSTORAGE_STORE_OP_CODE);
        assert(m_update_status == BOOTLOADER_COMPLETE && power.GPREGRET == 0);
      }
    }
  }
  /* A recovery reset stays authoritative while older scheduled work drains. */
  for (unsigned route = 0; route != 4; ++route) {
    const bool direct = (route & 2U) != 0;
    const bool use_ota = (route & 1U) != 0;
    for (unsigned i = 0; i != sizeof(magics) / sizeof(magics[0]); ++i) {
      reset_case(use_ota != 0, magics[i]);
      /* First-page erase invalidation may have pending stores during the download. */
      m_settings_store_pending = 2;
      if (direct) {
        bootloader_dfu_restart();
      } else {
        bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = DFU_RESET,
                                                           .restart_into_bootloader = true});
      }
      const uint32_t expected = ota && magics[i] == 0 ? DFU_MAGIC_OTA_RESET : magics[i];
      assert(m_update_status == BOOTLOADER_RESET_TO_SELF && power.GPREGRET == expected);
      assert(!bootloader_dfu_app_update_complete());
      const unsigned prior_gets = gets;
      callback(PSTORAGE_STORE_OP_CODE); callback(PSTORAGE_STORE_OP_CODE);
      assert(m_settings_store_pending == 2 && m_update_status == BOOTLOADER_RESET_TO_SELF);
      for (unsigned event = 0; event != sizeof(late) / sizeof(late[0]); ++event) {
        bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = late[event]});
        assert(m_update_status == BOOTLOADER_RESET_TO_SELF);
        assert(power.GPREGRET == expected && power.GPREGRET2 == 0xD5);
        assert(gets == prior_gets && clears == 0 && saves == 0);
      }
    }
  }
  /* A normal valid-application cancel does not become sticky BLE recovery. */
  reset_case(true, 0);
  bootloader_dfu_update_process(&(dfu_update_status_t){.status_code = DFU_RESET});
  assert(m_update_status == BOOTLOADER_SYS_RESET && power.GPREGRET == 0 && gets == 0);
  /* A failed SD register operation follows the production fatal path, never settings writes. */
  for (unsigned operation = 0; operation != 3; ++operation) {
    reset_case(true, operation == 2 ? DFU_MAGIC_OTA_RESET : 0);
    if (operation == 0) get_error = 17;
    if (operation == 1) set_error = 18;
    if (operation == 2) clear_error = 19;
    if (setjmp(fatal) == 0) {
      bootloader_ble_recovery_hint(operation != 2);
      assert(!"failed SoftDevice request must not be ignored");
    }
    assert(fatal_code == 17 + operation && saves == 0);
    assert(power.GPREGRET2 == 0xD5);
  }
  return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-ble-recovery-") as directory:
            binary = Path(directory) / ("recovery.exe" if os.name == "nt" else "recovery")
            for flags in ([], ["-DDUALBANK_FW"]):
                subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                "-Werror", "-Wno-unused-parameter", *flags, "-I" + str(CORE),
                                "-I" + str(ROOT / "src"), "-x", "c", "-", "-o", str(binary)],
                               input=harness, text=True, check=True)
                subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
