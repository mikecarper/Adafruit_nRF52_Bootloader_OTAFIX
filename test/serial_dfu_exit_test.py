#!/usr/bin/env python3
"""Exercise the real serial command queue and idle-only application exit gate."""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from ble_recovery_test import function


ROOT = Path(__file__).resolve().parents[1]
DFU = ROOT / "lib/sdk11/components/libraries/bootloader_dfu"


class SerialDfuExitTests(unittest.TestCase):
    def test_exact_command_is_scheduled_and_cannot_interrupt_an_update(self):
        serial = (DFU / "dfu_transport_serial.c").read_text()
        # Compile the complete production command queue against deterministic
        # transport/flash doubles, plus the real bootloader idle-exit gate.
        serial = re.sub(r'^#include [<"].*[>"]\s*$', '', serial, flags=re.MULTILINE)
        boot = (DFU / "bootloader.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "dfu_timeout.h"
#include "serial_dfu_control.h"
#define DUAL_BLE_DFU 1
#include "dfu_recovery.h"
#define MOTA_BOOTLOADER_VERSION 0x02041001u
#define SD_FWID_GET(base) 0x0123u
#define SECURE_DFU_HW_VERSION 0xabcdef01u
volatile dfu_result_t dfu_result;
#define DFU_BANK_0_REGION_START 0x26000u
static uint32_t bootloader_app_write_limit(uint32_t base) { return base + 655360; }
bool dfu_boot_loop;
static bool low;
static bool dfu_power_low(void) { return low; }
#define NRF_USBD 1
#define CFG_TUD_MSC 1
enum { NRF_SUCCESS, NRF_ERROR_INVALID_PARAM, NRF_ERROR_NO_MEM,
       NRF_ERROR_INVALID_LENGTH, NRF_ERROR_INVALID_STATE };
enum { INVALID_PACKET, INIT_PACKET, STOP_INIT_PACKET, START_PACKET,
       DATA_PACKET, STOP_DATA_PACKET };
enum { BOOTLOADER_UPDATING, BOOTLOADER_SETTINGS_SAVING, BOOTLOADER_TIMEOUT,
       BOOTLOADER_RESET_TO_SELF, DFU_TIMEOUT, STATE_WRITING_STARTED, STATE_WRITING_FINISHED };
#define APP_ERROR_CHECK(result) assert((result) == NRF_SUCCESS)
typedef struct { unsigned unused[4]; } dfu_start_packet_t;
typedef struct {
  unsigned packet_type;
  union {
    struct { uint32_t *p_data_packet; unsigned packet_length; } data_packet;
    dfu_start_packet_t *start_packet;
  } params;
} dfu_update_packet_t;
typedef struct { unsigned unused; } hci_transport_evt_t;
typedef struct { unsigned status_code; } dfu_update_status_t;
static uint32_t uint32_decode(uint8_t const *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static unsigned m_update_status, exits, app_checks, consumed, mutations, scheduled_count;
static bool bank_idle, msc_busy, secure_session, valid_app, foreground;
static uint8_t packets[24][64];
static bool owned[24];
static unsigned extracted, allocated, schedule_error, accepted_count, restart_count, bank_result;
static uint32_t now, flushes, validation_result, activation_result;
static bool mounted = true;
static uint32_t board_millis(void) { return now; }
static bool tud_mounted(void) { return mounted; }
static void tud_task(void) { ++now; }
static void tud_cdc_write_flush(void) { assert(accepted_count >= 1); ++flushes; }
static void hci_slip_process_pending_rx(void) {}
static void bootloader_dfu_activity_mark(void) {}
static void bootloader_dfu_restart(void) { ++restart_count; }
static void (*scheduled[24])(void *, uint16_t);
static bool flash_pending, slot_available;
static unsigned slot_checked;
bool ota_slot_available(uint8_t slot) { assert(foreground); slot_checked=slot+1u; return slot_available; }
static bool pstorage_write_pending(void) { return flash_pending; }
static bool dfu_bank_is_idle(void) { return bank_idle; }
static bool uf2_write_session_busy(void) { return msc_busy; }
static bool secure_dfu_ble_has_session(void) { return secure_session; }
static bool bootloader_app_is_valid(void) { assert(foreground); ++app_checks; return valid_app; }
void bootloader_dfu_request_current(void);
bool bootloader_dfu_request_slot(uint8_t slot);
uint32_t dfu_transport_serial_close(void);
static void bootloader_dfu_update_process(dfu_update_status_t const *status) {
  assert(foreground && status->status_code == DFU_TIMEOUT);
  assert(dfu_transport_serial_close() == NRF_SUCCESS);
  m_update_status = BOOTLOADER_TIMEOUT;
  ++exits;
}
static void led_state(unsigned state) { (void)state; }
static void dfu_register_callback(void (*callback)(uint32_t, uint32_t, uint8_t *)) { (void)callback; }
static uint32_t dfu_data_pkt_handle(dfu_update_packet_t *p) { (void)p; ++mutations; return bank_result; }
static uint32_t dfu_start_pkt_handle(dfu_update_packet_t *p) { (void)p; ++mutations; if (!bank_result) bank_idle = false; return bank_result; }
static uint32_t dfu_init_pkt_handle(dfu_update_packet_t *p) { (void)p; ++mutations; return 0; }
static uint32_t dfu_init_pkt_complete(void) { ++mutations; return 0; }
static uint32_t dfu_image_validate(void) { ++mutations; return validation_result; }
static uint32_t dfu_image_activate(void) { ++mutations; return activation_result; }
static uint32_t app_sched_event_put(void *data, unsigned size, void (*callback)(void *, uint16_t)) {
  assert(data == NULL && size == 0 && !foreground);
  if (schedule_error) return NRF_ERROR_NO_MEM;
  scheduled[scheduled_count++] = callback;
  return NRF_SUCCESS;
}
static uint16_t extract_length;
static uint32_t hci_transport_rx_pkt_extract(uint8_t **data, uint16_t *length) {
  *data = packets[extracted]; *length = extract_length; return NRF_SUCCESS;
}
static uint32_t hci_transport_rx_pkt_consume(uint8_t *data, bool accepted) {
  if (accepted) ++accepted_count;
  unsigned index = (unsigned)(data - &packets[0][0]) / sizeof(packets[0]);
  assert(index < 24 && owned[index]); owned[index] = false; ++consumed; return NRF_SUCCESS;
}
static uint32_t hci_transport_open(void) { return NRF_SUCCESS; }
static uint32_t hci_transport_close(void) { assert(foreground); return NRF_SUCCESS; }
static uint32_t hci_transport_evt_handler_reg(void (*callback)(hci_transport_evt_t)) {
  (void)callback; return NRF_SUCCESS;
}
'''
        harness += serial
        harness += function(boot, "static bool dfu_storage_idle(void)")
        harness += function(boot, "bool bootloader_dfu_can_cancel(void)")
        harness += function(boot, "static bool bootloader_dfu_control_idle(void)")
        harness += function(boot, "uint8_t const *bootloader_dfu_capability_reply(void)")
        harness += function(boot, "static void bootloader_dfu_leave(void)")
        harness += function(boot, "void bootloader_dfu_request_current(void)")
        harness += "\nstatic uint8_t m_requested_slot;\n"
        harness += function(boot, "bool bootloader_dfu_request_slot(uint8_t slot)")
        for signature in ("static bool dfu_target_available(", "bool bootloader_dfu_can_start(",
                          "void bootloader_dfu_start_target(", "void bootloader_dfu_info(", "void bootloader_dfu_profile("):
            harness += function(boot, signature)
        harness += r'''
static void reset(void) {
  validation_result = activation_result = NRF_ERROR_INVALID_STATE;
  flushes = 0;
  assert(!foreground);
  for (unsigned i = 0; i < allocated; ++i) assert(!owned[i]);
  allocated = scheduled_count = consumed = mutations = exits = app_checks = schedule_error = 0;
  accepted_count = restart_count = bank_result = 0;
  bank_idle = valid_app = true; msc_busy = secure_session = false;
  m_update_status = BOOTLOADER_UPDATING;
  data_queue_init(); m_serial_started = false; flash_pending = false;
  slot_available = true; slot_checked = m_requested_slot = 0;
}
static void receive(uint8_t const *payload, unsigned length) {
  assert(!foreground && allocated < 24 && length <= sizeof(packets[0]));
  extracted = allocated++; owned[extracted] = true; extract_length = length;
  memcpy(packets[extracted], payload, length);
  rpc_transport_event_handler((hci_transport_evt_t){0});
}
static void run(void) {
  foreground = true;
  for (unsigned i = 0; i < scheduled_count; ++i) scheduled[i](NULL, 0);
  scheduled_count = 0;
  foreground = false;
}
int main(void) {
  uint8_t command[] = SERIAL_DFU_EXIT_PAYLOAD;
  uint8_t malformed[sizeof(command)];
  reset();
  for (unsigned byte = 0; byte < sizeof(command) - 1; ++byte) {
    memcpy(malformed, command, sizeof(command)); malformed[byte] ^= 0x80;
    receive(malformed, sizeof(command) - 1);
    assert(!scheduled_count && !mutations && !exits);
  }
  receive(command, sizeof(command) - 2);
  receive(command, sizeof(command));
  assert(!scheduled_count && consumed == allocated);
  reset();
  schedule_error = 1; receive(command, sizeof(command) - 1);
  assert(consumed == 1 && !scheduled_count && !exits);
  reset();
  receive(command, sizeof(command) - 1);
  assert(scheduled_count == 1 && !exits && !app_checks && !mutations && !consumed);
  run();
  assert(exits == 1 && app_checks == 1 && consumed == 1 && !mutations);
  assert(m_update_status == BOOTLOADER_TIMEOUT);
  for (unsigned busy = 0; busy < 6; ++busy) {
    reset();
    if (busy == 0) bank_idle = false;
    if (busy == 1) msc_busy = true;
    if (busy == 2) secure_session = true;
    if (busy == 3) valid_app = false;
    if (busy == 5) flash_pending = true;
    if (busy == 4) m_update_status = BOOTLOADER_SETTINGS_SAVING;
    receive(command, sizeof(command) - 1); run();
    assert(!exits && !mutations && consumed == 1);
    assert(app_checks == (busy == 3 ? 1u : 0u));
  }
  // A queued START before exit wins ownership and exit cannot interrupt it.
  reset();
  uint8_t start[4 + sizeof(dfu_start_packet_t)] = {START_PACKET};
  bank_result = NRF_ERROR_INVALID_PARAM; // e.g. ordinary image exceeds board's app limit
  receive(start, sizeof(start)); run();
  assert(!accepted_count && !restart_count && bank_idle && !m_serial_started && consumed == 1);
  bank_result = NRF_SUCCESS;
  receive(start, sizeof(start)); run();
  assert(accepted_count == 1 && !restart_count && !bank_idle && m_serial_started);
  uint8_t data[] = {DATA_PACKET,0,0,0,1,2,3,4};
  bank_result = NRF_ERROR_INVALID_LENGTH; // incomplete but accepted DATA
  receive(data, sizeof(data)); run(); assert(accepted_count == 2 && !restart_count);
  uint8_t stop[] = {STOP_DATA_PACKET,0,0,0};
  receive(stop, sizeof(stop)); run(); assert(accepted_count == 2 && restart_count == 1);
  assert(flushes == 0);
  reset();
  validation_result = 0;
  receive(start, sizeof(start)); run();
  receive(stop, sizeof(stop)); run(); assert(accepted_count == 1 && restart_count == 1 && !flushes);
  reset();
  validation_result = activation_result = 0;
  receive(start, sizeof(start)); run();
  now = UINT32_MAX - 25u;
  receive(stop, sizeof(stop)); run(); assert(accepted_count == 2 && !restart_count && flushes == 50);
  reset();
  receive(start, sizeof(start)); receive(command, sizeof(command) - 1); run();
  assert(mutations == 1 && !exits && consumed == 2 && !bank_idle);
  // An already queued write also wins when the control arrived first.
  reset();
  receive(command, sizeof(command) - 1); receive(start, sizeof(start)); run();
  assert(mutations == 1 && !exits && consumed == 2);
  uint8_t slot_command[] = SERIAL_DFU_SLOT_PREFIX "A";
  for (unsigned which = 0; which < 2; ++which) {
    slot_command[15] = 'A' + which;
    for (unsigned state = 0; state < 8; ++state) {
      reset(); slot_available = state != 1; bank_idle = state != 2;
      secure_session = state == 3; msc_busy = state == 4; flash_pending = state == 5;
      m_serial_started = state == 6; valid_app = false;
      if (state == 7) m_update_status = BOOTLOADER_SETTINGS_SAVING;
      assert((bootloader_dfu_capability_reply() != NULL) == (state < 2));
      assert(!slot_checked && !app_checks && !mutations && !scheduled_count && !exits);
      receive(slot_command,16); assert(scheduled_count == 1 && !slot_checked);
      run();
      assert(slot_checked == (state < 2 ? which+1 : 0));
      assert(m_requested_slot == (state == 0 ? which+1 : 0));
      assert(exits == (state == 0) && consumed == 1 && !app_checks && !mutations);
    }
  }
  reset(); foreground = true;
  uint8_t info[12];
  volatile dfu_handoff_t shared = {0};
  shared.attempt = 42;
  assert(dfu_take_handoff(&shared) == 42 && shared.attempt == 42);
  dfu_record(DFU_DIAG_SECURE, DFU_SAVED, 0);
  dfu_arm_handoff(&shared, 2);
  dfu_result.value = 0;
  assert(dfu_app_failures(dfu_take_handoff(&shared), true) == 3);
  assert(dfu_take_handoff(&shared) == 0);
  dfu_arm_handoff(&shared, 2);
  shared.attempt = DFU_APP_HEALTHY;
  assert(!dfu_app_failures(dfu_take_handoff(&shared), true));
  bootloader_dfu_profile(info);
  assert(info[0] == 1 && (info[1] & 32) && info[2] == 0x23 && info[3] == 1);
  assert(uint32_decode(info + 4) == SECURE_DFU_HW_VERSION);
  assert(info[8] == DFU_CONFIRMED && !info[9] && info[10] == DFU_DIAG_SECURE && !info[11]);
  dfu_result.inverse ^= 1;
  bootloader_dfu_profile(info);
  assert(!uint32_decode(info + 8));  // corrupt warm reset record
  secure_session = true;
  assert(bootloader_dfu_can_cancel());
  flash_pending = true;
  assert(!bootloader_dfu_can_cancel());
  secure_session = flash_pending = false;
  bootloader_dfu_info(info);
  assert(info[0] == 1 && info[1] == 127 && info[2] == DFU_IDLE && info[3] == 0);
  assert(uint32_decode(info + 4) == 655360 && uint32_decode(info + 8) == MOTA_BOOTLOADER_VERSION);
  assert(bootloader_dfu_can_start(0) && bootloader_dfu_can_start(1) && bootloader_dfu_can_start(2));
  assert(!bootloader_dfu_can_start(3));
  low = dfu_boot_loop = true;
  bootloader_dfu_info(info);
  assert(info[1] == 121 && info[2] == 7);
  assert(bootloader_dfu_can_start(0) && !bootloader_dfu_can_start(1));
  bootloader_dfu_start_target(2);
  low = false; valid_app = false;
  assert(!bootloader_dfu_can_start(0));
  bootloader_dfu_start_target(0);
  secure_session = true;
  bootloader_dfu_info(info);
  assert(info[1] == 120 && info[2] == DFU_BOOT_LOOP && !uint32_decode(info + 4));
  bootloader_dfu_start_target(1);
  assert(!exits && !m_requested_slot && !mutations);
  foreground = false;
  reset();slot_command[15]='C'; receive(slot_command,16); receive(slot_command,1);
  assert(!scheduled_count && consumed==2 && !slot_checked);
  return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="otafix-serial-exit-") as directory:
            binary = Path(directory) / ("exit.exe" if os.name == "nt" else "exit")
            subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-Wno-unused-parameter", "-DMOTA_TRACKER_SLOT=0x55", "-I", str(ROOT / "src"),
                            "-x", "c", "-", "-o", str(binary)],
                           input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True, timeout=5)


if __name__ == "__main__":
    unittest.main()
