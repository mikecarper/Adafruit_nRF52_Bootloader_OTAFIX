#!/usr/bin/env python3
"""Exercise the production DFU entry function after a completed settings phase."""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from ble_recovery_test import declaration, function

ROOT = Path(__file__).resolve().parents[1]


class DfuSessionStartTest(unittest.TestCase):
    def test_staged_application_survives_interrupted_copy(self):
        root = ROOT / "lib/sdk11/components/libraries/bootloader_dfu"
        bank = (root / "dfu_dual_bank.c").read_text()
        boot = (root / "bootloader.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <setjmp.h>
#define DUALBANK_FW 1
#define CODE_PAGE_SIZE 16u
#define DFU_IMAGE_MAX_SIZE_BANKED 64u
enum { NRF_SUCCESS, NRF_ERROR_INVALID_DATA, NRF_ERROR_INTERNAL, BANK_VALID_APP = 1,
       BANK_INVALID_APP = 255, DFU_UPDATE_APP_COMPLETE, DFU_UPDATE_SD_SWAPPED };
static uint32_t installed[16], staging[16];
#define DFU_BANK_0_REGION_START ((uintptr_t)installed)
#define DFU_BANK_1_REGION_START ((uintptr_t)staging)
typedef struct { unsigned bank_0, bank_1, bank_0_size; uint16_t bank_0_crc; } bootloader_settings_t;
typedef struct { unsigned status_code, app_size; uint16_t app_crc; bool app_staged; } dfu_update_status_t;
static struct { bootloader_settings_t settings; uint32_t done; } page;
#define APP_COPY_DONE_ADDR ((uintptr_t)&page.done)
static unsigned m_image_crc;
static struct { unsigned app_image_size; } m_start_packet;
static bool valid, faulty_write, faulty_commit;
static unsigned cut_at, writes, pending_size;
static const void *pending_source;
static uintptr_t pending_destination;
static jmp_buf power_loss;
static bool bootloader_app_is_valid(void) { return valid; }
static bool bootloader_settings_is_legacy(bootloader_settings_t const *settings) {
  (void)settings; return false;
}
static void bootloader_util_settings_get(bootloader_settings_t const **p) { *p = &page.settings; }
static uint16_t crc16_compute(const uint8_t *p, size_t n, const void *unused) {
  (void)unused;
  uint16_t crc = 0;
  while (n--) crc = (uint16_t)((crc * 31u) ^ *p++);
  return crc;
}
static bool dfu_power_low(void) { return false; }
static bool flash_nrf5x_write(uintptr_t dst, const void *source, unsigned size, bool erase) {
  assert(erase);
  pending_size = size; pending_source = source; pending_destination = dst;
  return true;
}
static bool flash_nrf5x_flush(bool erase) {
  assert(erase);
  for (unsigned off = 0; off < pending_size; off += CODE_PAGE_SIZE) {
    unsigned len = pending_size - off < CODE_PAGE_SIZE ? pending_size - off : CODE_PAGE_SIZE;
    uint8_t *dest = (uint8_t *)pending_destination + off;
    const uint8_t *src = (const uint8_t *)pending_source + off;
    if (memcmp(dest, src, len) == 0) continue;
    memset(dest, 0xff, len);
    if (++writes == cut_at) longjmp(power_loss, 1);
    if (!faulty_write) memcpy(dest, src, len);
  }
  return true;
}
static void nrfx_nvmc_word_write(uintptr_t addr, uint32_t value) {
  if (!faulty_commit) *(uint32_t *)addr &= value;
}
static void bootloader_dfu_update_process(dfu_update_status_t const *status) {
  assert(status->status_code == DFU_UPDATE_APP_COMPLETE && status->app_staged);
  assert(status->app_size == m_start_packet.app_image_size && status->app_crc == m_image_crc);
  page.settings = (bootloader_settings_t){BANK_VALID_APP, BANK_VALID_APP, status->app_size, status->app_crc};
  page.done = UINT32_MAX;
}
static void wait_for_events(void) { assert(0); }
'''
        for source, signature in ((bank, "static uint32_t dfu_activate_app(void)"),
                                  (bank, "uint32_t dfu_copy_staged_application("),
                                  (bank, "static bool staging_would_overwrite_application("),
                                  (boot, "static bool app_copy_pending("),
                                  (boot, "uint32_t bootloader_dfu_sd_update_finalize(void)")):
            harness += function(source, signature) + "\n"
        harness += r'''
int main(void) {
  uint32_t *active = installed, *staged = staging;
  memset(staged, 0xff, sizeof(staging)); valid = true;
  page.settings = (bootloader_settings_t){BANK_VALID_APP, BANK_INVALID_APP, 80, 0};
  assert(staging_would_overwrite_application(24)); // oversized working UF2
  page.settings.bank_0_size = 64;
  assert(!staging_would_overwrite_application(64));
  page.settings.bank_0_size = 0;
  staged[7] = 123;
  assert(staging_would_overwrite_application(20)); // unknown app size; second erased page overlaps
  assert(!staging_would_overwrite_application(16));
  valid = false;
  assert(!staging_would_overwrite_application(20));

  for (unsigned i = 0; i < 16; ++i) staged[i] = 0x40000 + i;
  m_start_packet.app_image_size = 36;
  m_image_crc = crc16_compute((const uint8_t *)staged, 36, 0);
  for (cut_at = 1; cut_at <= 3; ++cut_at) {
    memset(active, 0x55, sizeof(installed)); writes = 0;
    assert(dfu_activate_app() == NRF_SUCCESS && app_copy_pending(&page.settings));
    assert(active[0] == 0x55555555);
    if (setjmp(power_loss) == 0) {
      dfu_copy_staged_application(page.settings.bank_0_size, page.settings.bank_0_crc);
      assert(0);
    }
    assert(app_copy_pending(&page.settings));
    assert(dfu_copy_staged_application(page.settings.bank_0_size, page.settings.bank_0_crc) == NRF_SUCCESS);
    assert(memcmp(staged, active, 36) == 0 && active[9] == 0x55555555);
    faulty_commit = true;
    assert(bootloader_dfu_sd_update_finalize() == NRF_ERROR_INTERNAL && app_copy_pending(&page.settings));
    faulty_commit = false; page.done = 0xab00; // power interrupted the completion word
    assert(app_copy_pending(&page.settings));
    assert(bootloader_dfu_sd_update_finalize() == NRF_SUCCESS && !app_copy_pending(&page.settings));
    assert(page.settings.bank_0_crc == m_image_crc);
  }
  cut_at = 0;
  memset(active, 0x55, sizeof(installed));
  assert(dfu_activate_app() == NRF_SUCCESS);
  staged[0] ^= 1;
  assert(dfu_copy_staged_application(36, m_image_crc) == NRF_ERROR_INVALID_DATA);
  assert(active[0] == 0x55555555);
  staged[0] ^= 1; faulty_write = true;
  assert(dfu_copy_staged_application(36, m_image_crc) == NRF_ERROR_INTERNAL);
  assert(app_copy_pending(&page.settings));
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-dual-activation-") as directory:
            binary = Path(directory) / ("activation.exe" if os.name == "nt" else "activation")
            subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-x", "c", "-", "-o", str(binary)],
                           input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True)

    def test_single_and_dual_bank_dispatch_activation_only_once(self):
        dfu = ROOT / "lib/sdk11/components/libraries/bootloader_dfu"
        states = declaration((dfu / "dfu_bank_internal.h").read_text(), "dfu_state_t;")
        harness = r'''
#include <assert.h>
#include <stdint.h>
#define NRF_SUCCESS 0u
#define NRF_ERROR_INVALID_STATE 8u
#define APP_ERROR_CHECK(result) assert((result) == NRF_SUCCESS)
''' + states + r'''
static dfu_state_t m_dfu_state = DFU_STATE_WAIT_4_ACTIVATE;
static unsigned activated;
static uint32_t activate(void) {
  ++activated;
  return NRF_SUCCESS;
}
static const struct { uint32_t (*activate)(void); } m_functions = {activate};
'''
        main = r'''
int main(void) {
  assert(dfu_image_activate() == NRF_SUCCESS);
  assert(dfu_image_activate() == NRF_ERROR_INVALID_STATE);
  assert(activated == 1);
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-dfu-activate-") as directory:
            for bank in ("single", "dual"):
                with self.subTest(bank=bank):
                    source = (dfu / f"dfu_{bank}_bank.c").read_text()
                    implementation = function(source, "uint32_t dfu_image_activate()")
                    binary = Path(directory) / (f"{bank}.exe" if os.name == "nt" else bank)
                    subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                    "-Werror", "-x", "c", "-", "-o", str(binary)],
                                   input=harness + implementation + main, text=True, check=True)
                    subprocess.run([str(binary)], check=True)

    def test_completed_status_cannot_end_a_new_session(self):
        source = (ROOT / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
        entry = re.search(r"uint32_t bootloader_dfu_start\([^\n]+\)\s*\{.*?^\}",
                          source, re.MULTILINE | re.DOTALL)
        self.assertIsNotNone(entry)
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "dfu_entry.h"
#define NRF_SUCCESS 0u
#define APP_TIMER_MODE_SINGLE_SHOT 0u
#define VERIFY_SUCCESS(code) do { if ((code) != NRF_SUCCESS) return (code); } while (0)
'''
        harness += declaration(source, "bootloader_status_t;")
        harness += r'''
static bootloader_status_t m_update_status = BOOTLOADER_APP_COMPLETE;
static bool m_cancel_timeout_on_usb, m_usb_was_mounted;
static bool configured, expected_ota;
#ifdef NRF_USBD
static bool tud_mounted(void) { return configured; }
#endif
static bool m_startup_dfu_has_activity;
static uint32_t m_last_dfu_activity_ms;
static uint32_t board_millis(void) { return 8200; }
static int _dfu_startup_timer;
static unsigned ble_starts, serial_starts, waits, timers, init_error;
'''
        harness += function(source, "bool bootloader_dfu_app_update_complete(void)")
        harness += r'''
static uint32_t dfu_init(void) {
  assert(m_update_status == BOOTLOADER_UPDATING);
  assert(m_last_dfu_activity_ms == 8200);
#ifdef NRF_USBD
  assert(m_usb_was_mounted == (configured && !expected_ota));
#else
  assert(!m_usb_was_mounted);
#endif
  assert(!m_startup_dfu_has_activity && !bootloader_dfu_app_update_complete());
  return init_error;
}
static uint32_t magic, ble_error;
static uint32_t dfu_transport_ble_update_start(void) { ++ble_starts; return ble_error; }
static uint32_t sd_power_gpregret_get(unsigned index, uint32_t *value) {
  assert(index == 0); *value = magic; return NRF_SUCCESS;
}
static uint32_t sd_power_gpregret_clr(unsigned index, uint32_t bits) {
  assert(index == 0); magic &= ~bits; return NRF_SUCCESS;
}
static uint32_t dfu_transport_serial_update_start(void) { ++serial_starts; return NRF_SUCCESS; }
static void dfu_startup_timer_handler(void *context) { (void)context; }
static uint32_t app_timer_create(int *timer, unsigned mode, void (*handler)(void *)) {
  (void)timer; (void)mode; (void)handler; ++timers; return NRF_SUCCESS;
}
static uint32_t app_timer_start(int timer, uint32_t ticks, void *context) {
  (void)timer; (void)context; assert(ticks == 100); return NRF_SUCCESS;
}
static uint32_t dfu_timeout_ticks(uint32_t ms) { return ms; }
static void wait_for_events(void) {
  assert(m_update_status == BOOTLOADER_UPDATING);
  ++waits;
  m_update_status = BOOTLOADER_COMPLETE;
}
'''
        harness += entry.group(0) + r'''
int main(void) {
  const bootloader_status_t prior[] = {BOOTLOADER_COMPLETE, BOOTLOADER_APP_COMPLETE};
  for (unsigned previous = 0; previous != 2; ++previous) {
    for (unsigned ota = 0; ota < 2; ++ota) {
      for (unsigned timed = 0; timed < 2; ++timed) {
        for (unsigned cancel = 0; cancel < 2; ++cancel) {
          m_update_status = prior[previous];
          configured = previous != 0;
          expected_ota = ota != 0;
          m_usb_was_mounted = m_startup_dfu_has_activity = true;
          unsigned before = waits;
          assert(bootloader_dfu_start(ota != 0, timed ? 100 : 0, cancel != 0) == NRF_SUCCESS);
          assert(waits == before + 1);
          assert(m_cancel_timeout_on_usb == (cancel && !ota));
        }
      }
    }
  }
  assert(ble_starts == 8 && serial_starts == 8 && waits == 16 && timers == 4);
  m_update_status = BOOTLOADER_APP_COMPLETE;
  init_error = 123;
  expected_ota = true;
  assert(bootloader_dfu_start(true, 0, false) == 123);
  assert(waits == 16 && ble_starts == 8 && !bootloader_dfu_app_update_complete());
  init_error = 0;
  const uint32_t entries[] = {0, 0xa8, 0xa9, 0xac, 0xad, 0x6a, 0x6b, 0xd1};
  for (unsigned i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
    magic = dfu_ble_start_marker(entries[i]);
    assert(dfu_ble_start_interrupted(magic) == (i < 5));
    unsigned before = waits;
    ble_error = 17;
    assert(bootloader_dfu_start(true, 0, false) == 17);
    assert(magic == dfu_ble_start_marker(entries[i]) && waits == before);
    ble_error = 0;
    assert(bootloader_dfu_start(true, 0, false) == NRF_SUCCESS);
    assert(magic == entries[i] && waits == before + 1);
  }
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-dfu-session-") as directory:
            binary = Path(directory) / ("session.exe" if os.name == "nt" else "session")
            for flags in ([], ["-DNRF_USBD"]):
                subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                "-Werror", "-I" + str(ROOT / "src"), *flags, "-x", "c", "-", "-o", str(binary)],
                               input=harness, text=True, check=True)
                subprocess.run([str(binary)], check=True)

    def test_polling_and_normal_wait_service_retries_from_foreground(self):
        main = (ROOT / "src/main.c").read_text()
        soc = re.search(r"uint32_t proc_soc\(void\)\s*\{.*?^\}", main, re.MULTILINE | re.DOTALL)
        self.assertIsNotNone(soc)
        self.assertLess(soc.group(0).index("pstorage_sys_event_handler"),
                        soc.group(0).index("pstorage_process();"))
        driver = (ROOT / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
        waiting = driver[driver.index("static void wait_for_events(void)"):
                         driver.index("bool bootloader_app_is_valid(void)")]
        self.assertIn("pstorage_process();", waiting)
        self.assertLess(waiting.index("m_update_status == BOOTLOADER_COMPLETE"),
                        waiting.index("pstorage_process();"))

    def test_real_wait_loop_services_active_states_and_exits_terminal_states(self):
        dfu = ROOT / "lib/sdk11/components/libraries/bootloader_dfu"
        source = (dfu / "bootloader.c").read_text()
        serial = (dfu / "dfu_transport_serial.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "dfu_timeout.h"
#include "dfu_status.h"
static unsigned retry_hints;
void board_dfu_retry(dfu_ui_state_t reason) {
  assert(reason == DFU_UI_TIMEOUT);
  ++retry_hints;
}
static uint32_t m_last_dfu_activity_ms;
#define MOTA_DUAL_BOOT_ENABLED 1
#define BUTTON_DFU_OTA 6
static unsigned gesture, ms, requests;
#define APP_ERROR_CHECK(result) assert((result) == 0u)
enum { START_PACKET, INIT_PACKET };
static uint32_t now = 100;
static bool ota;
static int erase_completed = -1;
static uint32_t board_millis(void) { return gesture ? ms : now; }
static bool is_ota(void) { return ota; }
static unsigned ble_checks;
static void dfu_transport_ble_maintain(uint32_t t) { assert(ota && t == board_millis()); ++ble_checks; }
''' + declaration((dfu / "dfu_bank_internal.h").read_text(), "dfu_state_t;") + r'''
static dfu_state_t m_dfu_state = DFU_STATE_IDLE;
/* BANK_STATE_QUERIES */
static void dfu_cb_handler(uint32_t packet, uint32_t result, uint8_t *p_data);
static bool button_pressed(unsigned pin) {
  assert(pin == BUTTON_DFU_OTA);
  return gesture && ms >= 200 && (ms < 1000 || (gesture == 4 && ms >= 1200 && ms < 2000)) && ms % 200 < 80;
}
'''
        harness += declaration(source, "bootloader_status_t;")
        harness += r'''
static bootloader_status_t m_update_status;
static unsigned scheduled, storage, polls, reloads;
static bool watchdog_running;
static bool flash_pending, unplug_test, m_startup_dfu_has_activity;
static bool bootloader_dfu_control_idle(void) {
  return m_update_status == BOOTLOADER_UPDATING && !flash_pending &&
         (!m_startup_dfu_has_activity || (gesture == 4 && ms >= 900));
}
static bool bootloader_dfu_request_slot(uint8_t slot) {
  assert(slot == 1 && bootloader_dfu_control_idle());
  ++requests;
  if (gesture == 2) return false;  /* Absent slot B never turns into a triple reboot. */
  m_update_status = BOOTLOADER_SYS_RESET; return true;
}
static bool pstorage_write_pending(void) { return flash_pending; }
static void otafix_watchdog_feed(void) {
  if (watchdog_running) reloads += 8;
}
static void app_sched_execute(void) {
  if (gesture) {
    ms += 10;
    if (gesture >= 3 && ms == 700) m_startup_dfu_has_activity = true;
    if (ms == 3000) m_update_status = BOOTLOADER_COMPLETE;
    assert(ms <= 3000);
    return;
  }
  ++scheduled;
  assert(scheduled <= 2);
  if (erase_completed >= 0 && scheduled == 1) {
    now += DFU_SERIAL_STALL_TIMEOUT_MS + 1u;
    dfu_cb_handler((unsigned)erase_completed, 0, NULL);
  }
  /* End after one active iteration, so a wrong classification cannot hang the test. */
  if (scheduled == 2 && !unplug_test) m_update_status = BOOTLOADER_COMPLETE;
}
static void pstorage_process(void) {
  if (gesture) return;
  assert(m_update_status == BOOTLOADER_UPDATING ||
         m_update_status == BOOTLOADER_SETTINGS_SAVING ||
         m_update_status == BOOTLOADER_APP_SETTINGS_SAVING);
  assert(scheduled == 1); ++storage;
  flash_pending = false;
}
#ifdef DUAL_BLE_DFU
static bool secure_dfu_ble_waiting_for_receipt(void) { return false; }
#endif
static void dfu_transport_ble_poll(void) { if (!gesture) { assert(storage == 1); ++polls; } }
#ifdef NRF_USBD
#define POWER_USBREGSTATUS_VBUSDETECT_Msk 1u
static struct { uint32_t USBREGSTATUS; } power = {1};
#define NRF_POWER (&power)
static bool m_usb_was_mounted = true;
static unsigned usb_tasks, usb_flushes;
static void dfu_poll_usb_hotplug(void) { assert(m_update_status == BOOTLOADER_UPDATING); }
static bool tusb_inited(void) { return true; }
static void tud_task(void) { ++usb_tasks; }
static void tud_cdc_write_flush(void) { ++usb_flushes; }
#if CFG_TUD_MSC
static bool msc_busy;
static bool uf2_write_pending(void) { return msc_busy; }
static void uf2_poll_app_completion(void) {}
#endif
#endif
'''
        harness += function(source, "static void bootloader_dfu_reset_if_quiet(")
        harness += function(source, "void bootloader_dfu_activity_mark(void)")
        harness += function(serial, "static void dfu_cb_handler(")
        harness += function(source, "static void wait_for_events(void)")
        harness += r'''
static void check_stall(bootloader_status_t status, bool should_restart) {
  scheduled = storage = polls = reloads = 0;
  retry_hints = 0;
  m_update_status = status;
  wait_for_events();
  assert(m_update_status == (should_restart ? BOOTLOADER_RESET_TO_SELF : BOOTLOADER_COMPLETE));
  assert(retry_hints == (unsigned)should_restart);
  assert(storage == (should_restart ? 0u : 1u));
}

int main(void) {
  const bootloader_status_t states[] = {BOOTLOADER_UPDATING, BOOTLOADER_SETTINGS_SAVING,
    BOOTLOADER_COMPLETE, BOOTLOADER_TIMEOUT, BOOTLOADER_SYS_RESET, BOOTLOADER_RESET_TO_SELF,
    BOOTLOADER_APP_COMPLETE, BOOTLOADER_IDLE_RESET, BOOTLOADER_APP_SETTINGS_SAVING};
  for (unsigned watchdog = 0; watchdog != 2; ++watchdog) {
    for (unsigned index = 0; index != sizeof(states) / sizeof(states[0]); ++index) {
      m_update_status = states[index]; watchdog_running = watchdog != 0;
      scheduled = storage = polls = reloads = 0;
#ifdef NRF_USBD
      usb_tasks = usb_flushes = 0;
#endif
      const bool active = states[index] == BOOTLOADER_UPDATING ||
                          states[index] == BOOTLOADER_SETTINGS_SAVING ||
                          states[index] == BOOTLOADER_APP_SETTINGS_SAVING;
      wait_for_events();
      assert(scheduled == (active ? 2u : 1u));
      assert(storage == (active ? 1u : 0u));
      assert(polls == (active ? 1u : 0u));
      assert(reloads == (watchdog ? scheduled * 8u : 0u));
#ifdef NRF_USBD
      assert(usb_tasks == scheduled && usb_flushes == scheduled);
#endif
    }
  }
  // adafruit-nrfutil pauses for 174 * 89.7 ms after START on a 710972-byte
  // T096 image, even if the bank has deferred erasure until the first page.
  m_dfu_state = DFU_STATE_RDY;
  m_last_dfu_activity_ms = UINT32_MAX - 400u;
  now = m_last_dfu_activity_ms + 15608u;
  check_stall(BOOTLOADER_UPDATING, false);
  // adafruit-nrfutil 0.5.3.post16 sleeps for one extra page at 89.7 ms
  // per page between START and INIT. Cover the full 0x26000..0xF4000 span.
  now = m_last_dfu_activity_ms + (((0xF4000u - 0x26000u) / 4096u + 1u) * 897u + 9u) / 10u;
  check_stall(BOOTLOADER_UPDATING, false);
  // Check the specified deadlines independently of the firmware constants.
  now = m_last_dfu_activity_ms + 29999u;
  check_stall(BOOTLOADER_UPDATING, false);
  ++now;
  check_stall(BOOTLOADER_UPDATING, true);
  // Both a partial INIT and the data phase use the short deadline.
  const dfu_state_t receiving[] = {DFU_STATE_RX_INIT_PKT, DFU_STATE_RX_DATA_PKT};
  for (unsigned i = 0; i < sizeof(receiving) / sizeof(receiving[0]); ++i) {
    m_dfu_state = receiving[i];
    m_last_dfu_activity_ms = UINT32_MAX - 400u;
    now = m_last_dfu_activity_ms + 14999u;
    check_stall(BOOTLOADER_UPDATING, false);
    ++now;
    check_stall(BOOTLOADER_UPDATING, true);
  }
  check_stall(BOOTLOADER_SETTINGS_SAVING, false);
  check_stall(BOOTLOADER_APP_SETTINGS_SAVING, false);
  ota = true;
  check_stall(BOOTLOADER_UPDATING, false);
  now = m_last_dfu_activity_ms + 59999u;
  check_stall(BOOTLOADER_UPDATING, false);
  assert(ble_checks == 0);
  ++now;
  flash_pending = true;
  check_stall(BOOTLOADER_UPDATING, false);
  flash_pending = false;
  check_stall(BOOTLOADER_SETTINGS_SAVING, false);
  assert(ble_checks == 0);
  check_stall(BOOTLOADER_UPDATING, false);
  assert(ble_checks == 1);
  now = m_last_dfu_activity_ms + DFU_SERIAL_STALL_TIMEOUT_MS;
  ota = false;
  m_dfu_state = DFU_STATE_IDLE;
  check_stall(BOOTLOADER_UPDATING, false);
  m_dfu_state = DFU_STATE_RX_DATA_PKT;
  flash_pending = true;
  check_stall(BOOTLOADER_UPDATING, false);
#if CFG_TUD_MSC
  // A pending USB storage write defers the serial restart until it finishes.
  msc_busy = true;
  check_stall(BOOTLOADER_UPDATING, false);
  msc_busy = false;
  check_stall(BOOTLOADER_UPDATING, true);
#endif
  // An erase can outlast the deadline during START or INIT, depending on
  // profile. The real serial readiness callback gives the host a fresh window.
  for (int packet = START_PACKET; packet <= INIT_PACKET; ++packet) {
    m_last_dfu_activity_ms = now;
    erase_completed = packet;
    check_stall(BOOTLOADER_UPDATING, false);
    assert(m_startup_dfu_has_activity && m_last_dfu_activity_ms == now);
  }
  erase_completed = -1;
  now += DFU_SERIAL_STALL_TIMEOUT_MS;
  check_stall(BOOTLOADER_UPDATING, true);
  m_dfu_state = DFU_STATE_IDLE;
#ifdef NRF_USBD
  // Prior writes cancel the startup timeout. Physical removal must still
  // exit after pending flash drains; losing USB configuration alone must not.
  unplug_test = true;
  power.USBREGSTATUS = 0;
  for (unsigned pending = 0; pending != 2; ++pending) {
    scheduled = storage = polls = 0;
    flash_pending = pending != 0;
    m_update_status = BOOTLOADER_UPDATING;
    bootloader_dfu_activity_mark();
    assert(m_startup_dfu_has_activity);
    wait_for_events();
    assert(m_update_status == BOOTLOADER_IDLE_RESET && scheduled == 1u + pending);
  }
#else
  bootloader_dfu_activity_mark();
  assert(m_startup_dfu_has_activity);
#endif
  for (gesture = 1; gesture <= 4; ++gesture) {
#ifdef NRF_USBD
    power.USBREGSTATUS = 1;
#endif
    ms = requests = m_last_dfu_activity_ms = 0;
    m_startup_dfu_has_activity = false;
    m_update_status = BOOTLOADER_UPDATING;
    wait_for_events();
    assert(requests == (gesture == 3 ? 0u : 1u));
    assert(m_update_status == (gesture == 1 || gesture == 4 ? BOOTLOADER_SYS_RESET : BOOTLOADER_COMPLETE));
    if (gesture == 4) assert(ms >= 1800); // Only four fresh taps after the clean cancellation.
  }
  return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-dfu-wait-") as directory:
            for bank, secure in (("single", False), ("single", True), ("dual", False)):
                bank_source = (dfu / f"dfu_{bank}_bank.c").read_text()
                queries = function(bank_source, "bool dfu_bank_is_idle(void)")
                queries += function(bank_source, "bool dfu_bank_waiting_for_init(void)")
                for usb in (False, True):
                    with self.subTest(secure=secure, usb=usb, bank=bank):
                        binary = Path(directory) / ("wait.exe" if os.name == "nt" else "wait")
                        flags = ["-DDUAL_BLE_DFU"] if secure else []
                        if usb:
                            flags += ["-DNRF_USBD", "-DCFG_TUD_MSC=1"]
                        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                                        "-Werror", *flags, "-I", str(ROOT / "src"), "-x", "c", "-", "-o", str(binary)],
                                       input=harness.replace("/* BANK_STATE_QUERIES */", queries),
                                       text=True, check=True)
                        subprocess.run([str(binary)], check=True, timeout=5)


if __name__ == "__main__":
    unittest.main()
