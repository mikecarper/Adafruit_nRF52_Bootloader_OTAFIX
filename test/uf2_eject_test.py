#!/usr/bin/env python3
"""Run real MSC callbacks across status, reset, and update boundaries."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
CC = os.environ.get("CC", "cc")
EXE_SUFFIX = ".exe" if os.name == "nt" else ""


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


class Uf2EjectTests(unittest.TestCase):
    def test_twelve_minutes_of_idle_recovery(self):
        msc = (ROOT / "src/usb/msc_uf2.c").read_text()
        boot = (ROOT / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "dfu_status.h"
void board_dfu_retry(dfu_ui_state_t reason) { assert(reason == DFU_UI_TIMEOUT); }
void board_dfu_status(dfu_ui_state_t state) { assert(state == DFU_UI_FAILED); }
#include "dfu_entry.h"
#include "dfu_timeout.h"
#include "usb/dfu_write_owner.h"
#define DUAL_BLE_DFU 1
#define CFG_TUD_MSC 1
#define TU_ASSERT(condition, result) do { if (!(condition)) return (result); } while (0)
typedef enum { BOOTLOADER_UPDATING, BOOTLOADER_COMPLETE, BOOTLOADER_TIMEOUT, BOOTLOADER_SYS_RESET,
       BOOTLOADER_RESET_TO_SELF, BOOTLOADER_APP_COMPLETE, BOOTLOADER_SETTINGS_SAVING,
       BOOTLOADER_IDLE_RESET } bootloader_status_t;
enum { DFU_TIMEOUT = 13 };
typedef struct { unsigned status_code; } dfu_update_status_t;
static struct { bool aborted; unsigned updateKind; } _wr_state;
static bool _app_msc_command_active, _app_completion_pending, m_usb_was_mounted, m_startup_dfu_has_activity;
static bool flash_pending;
static bool bank_idle = true, secure_session, valid_app = true;
static struct { uint32_t GPREGRET; } power;
#define NRF_POWER (&power)
static uint32_t now, m_last_dfu_activity_ms;
static unsigned m_update_status, passes, checks, exits;
static uint32_t board_millis(void) { return now; }
static bool pstorage_write_pending(void) { return flash_pending; }
bool dfu_serial_write_active(void) { return false; }
static bool dfu_bank_is_idle(void) { return bank_idle; }
static bool dfu_bank_waiting_for_init(void) { return false; }
static bool is_ota(void) { return true; }
static bool secure_dfu_ble_has_session(void) { return secure_session; }
static bool bootloader_app_is_valid(void) { ++checks; return valid_app; }
static void bootloader_dfu_update_process(dfu_update_status_t const *event) {
  assert(event->status_code == DFU_TIMEOUT);
  m_update_status = BOOTLOADER_TIMEOUT;
  ++exits;
}
static void otafix_watchdog_feed(void) {}
static void pstorage_process(void) {}
static void dfu_transport_ble_poll(void) {}
static void dfu_transport_ble_maintain(uint32_t timestamp) {
  assert(timestamp == now && timestamp - m_last_dfu_activity_ms >= DFU_BLE_STALL_TIMEOUT_MS);
  assert(!flash_pending && m_update_status == BOOTLOADER_UPDATING);
}
static bool secure_dfu_ble_waiting_for_receipt(void) { return false; }
static void app_sched_execute(void) {
  // Return from the real wait loop after a single foreground pass.
  if (++passes == 2) m_update_status = BOOTLOADER_SYS_RESET;
}
static void read_block(uint32_t lba, void *data) { (void)lba; memset(data, 0, 512); }
static int write_block(uint32_t lba, uint8_t *data, void *state) {
  (void)lba; (void)state;
  return data[0] == 2 ? UF2_WRITE_TOO_LARGE : data[0] == 1 ? 512 : -1;
}
'''
        for source, signature in (
            (boot, "void bootloader_dfu_activity_mark(void)"),
            (boot, "void bootloader_mark_usb_mounted(void)"),
            (msc, "bool uf2_write_session_busy(void)"),
            (msc, "bool uf2_write_pending(void)"),
            (msc, "int32_t tud_msc_read10_cb ("),
            (msc, "int32_t tud_msc_write10_cb ("),
            (boot, "static bool dfu_storage_idle(void)"),
            (boot, "static bool bootloader_dfu_control_idle(void)"),
            (boot, "static void bootloader_dfu_leave(void)"),
            (boot, "void bootloader_dfu_exit_if_idle(void)"),
            (boot, "static void bootloader_dfu_reset_if_quiet("),
            (boot, "static void wait_for_events(void)"),
        ):
            harness += function(source, signature) + "\n"
        harness += r'''
static void poll(unsigned status) {
  passes = 0; m_update_status = status; wait_for_events();
}
int main(void) {
  assert(DFU_IDLE_TIMEOUT_MS == 720000u);
  uint8_t data[512] = {0};
  now = UINT32_MAX - 10;
  bootloader_mark_usb_mounted();
  assert(m_usb_was_mounted && !m_startup_dfu_has_activity);
  now += DFU_IDLE_TIMEOUT_MS - 1u;
  poll(BOOTLOADER_UPDATING);
  assert(!checks && !exits);
  assert(tud_msc_read10_cb(0, 22, 0, data, 512) == 512);
  assert(tud_msc_write10_cb(0, 1, 0, data, 512) == 512); // FAT metadata
  ++now;
  _app_msc_command_active = true; // Wait for the already accepted command.
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status != BOOTLOADER_IDLE_RESET);
  _app_msc_command_active = false;
  _app_completion_pending = true;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status != BOOTLOADER_IDLE_RESET);
  _app_completion_pending = false;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET && !m_startup_dfu_has_activity);

  data[0] = 2;
  assert(tud_msc_write10_cb(0, 200, 0, data, 512) == -1);
  assert(!_wr_state.aborted && !_wr_state.updateKind);
  data[0] = 1;
  assert(tud_msc_write10_cb(0, 200, 0, data, 512) == 512); // Accepted firmware data.
  assert(m_startup_dfu_has_activity);
  now += DFU_IDLE_TIMEOUT_MS - 1u;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status != BOOTLOADER_IDLE_RESET);
  ++now;
  _wr_state.updateKind = 2; // Partial staged bootloader, existing app still valid.
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET);
  _wr_state.updateKind = 0; _wr_state.aborted = true;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET);
  _wr_state.aborted = false; bank_idle = false; // Abandoned CDC or BLE bank.
  flash_pending = true;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status != BOOTLOADER_IDLE_RESET);
  flash_pending = false;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET);
  bank_idle = true; secure_session = true; // Pre-erase command resumable over BLE.
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET);
  secure_session = false;
  poll(BOOTLOADER_SETTINGS_SAVING);
  assert(m_update_status != BOOTLOADER_IDLE_RESET);
  valid_app = false;
  poll(BOOTLOADER_UPDATING);
  assert(m_update_status == BOOTLOADER_IDLE_RESET && !checks && !exits);
  // A mounted recovery drive can hand off to Bluetooth after a clean eject.
  m_update_status = BOOTLOADER_UPDATING;
  flash_pending = true;
  bootloader_dfu_exit_if_idle();
  assert(m_update_status == BOOTLOADER_UPDATING && !checks && !exits && !power.GPREGRET);
  flash_pending = false;
  bootloader_dfu_exit_if_idle();
  assert(m_update_status == BOOTLOADER_RESET_TO_SELF && power.GPREGRET == DFU_MAGIC_OTA_RESET);
  assert(checks == 1 && !exits);
  m_update_status = BOOTLOADER_UPDATING;
  power.GPREGRET = 0;
  valid_app = true;
  bootloader_dfu_exit_if_idle();
  assert(m_update_status == BOOTLOADER_TIMEOUT && checks == 2 && exits == 1 && !power.GPREGRET);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / f"idle{EXE_SUFFIX}"
            subprocess.run([CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "src"), "-x", "c", "-", "-o", str(binary)],
                           input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_failed_bootloader_copy_leaves_recovery_mounted_and_retryable(self):
        source = (ROOT / "src/usb/msc_uf2.c").read_text()
        main = (ROOT / "src/main.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <setjmp.h>
enum { UF2_UPDATE_KIND_BOOTLOADER = 2, DFU_RESET = 4, SD_MBR_COMMAND_COPY_BL = 0 };
enum { STATE_USB_MOUNTED, STATE_WRITING_STARTED, STATE_WRITING_FINISHED };
#define PRINTF(...) ((void)0)
#define PRINT_HEX(...) ((void)0)
static uint32_t current[4], staged[4];
#define BOOTLOADER_ADDR_NEW_RECEIVED ((uintptr_t)staged)
#define bootloader_staging_address() BOOTLOADER_ADDR_NEW_RECEIVED
#define CODE_PAGE_SIZE 4096u
#define BOOTLOADER_ADDR_START current
#define DFU_BL_IMAGE_MAX_SIZE sizeof(staged)
typedef struct { int status_code; bool restart_into_bootloader; } dfu_update_status_t;
typedef struct {
  unsigned command;
  struct { struct { uint32_t *bl_src; unsigned bl_len; } copy_bl; } params;
} sd_mbr_command_t;
typedef struct { unsigned numBlocks, numWritten, updateKind; bool aborted; } WriteState;
static WriteState _wr_state;
static bool _first_write = true, _app_completion_pending, _app_completion_after_eject;
#include "dfu_result.h"
volatile dfu_result_t dfu_result;
static bool ota;
static bool is_ota(void) { return ota; }
#define NRF52840_XXAA 1
static struct { unsigned POFCON, EVENTS_POFWARN; } power;
#define NRF_POWER (&power)
#define NRFX_DELAY_US(t) ((void)(t))
enum { POWER_POFCON_POF_Msk = 1, POWER_POFCON_THRESHOLD_V18 = 2, POWER_POFCON_THRESHOLD_Pos = 1 };
enum { NRF_SUCCESS = 0, NRF_EVT_POWER_FAILURE_WARNING = 9 };
static bool power_warning, power_via_sd;
static bool is_sd_existed(void) { return true; }
static void sd_softdevice_is_enabled(uint8_t *enabled) { *enabled = power_via_sd; }
static void sd_softdevice_disable(void) { power.EVENTS_POFWARN = 0; }
static uint32_t sd_evt_get(uint32_t *event) { *event = NRF_EVT_POWER_FAILURE_WARNING; return NRF_SUCCESS; }
static uint32_t pstorage_progress_get(void) { return 0; }
static void pstorage_process(void) {}
static void pstorage_sys_event_handler(uint32_t event) {}
static void otafix_watchdog_feed(void) {}
static void board_watchdog_feed(void) {}
static unsigned failures;
void board_dfu_status(dfu_ui_state_t status) { assert(status == DFU_UI_FAILED); ++failures; }
static bool accept_copy;
static jmp_buf mbr_reset;
static unsigned copies, resets, discards, led;
static uint32_t sd_mbr_command(sd_mbr_command_t *command) {
  assert(command->command == SD_MBR_COMMAND_COPY_BL);
  assert(command->params.copy_bl.bl_src == staged && command->params.copy_bl.bl_len == 4);
  ++copies;
  if (accept_copy) longjmp(mbr_reset, 1);
  return 4; // NRF_ERROR_NO_MEM: no parameter page for the MBR command.
}
static void uf2_write_session_reset(void) {
  ++discards;
  memset(&_wr_state, 0, sizeof(_wr_state));
  _first_write = true;
}
static void bootloader_dfu_update_process(dfu_update_status_t const *status) {
  assert(status->status_code == DFU_RESET && !status->restart_into_bootloader);
  ++resets;
}
static void led_state(unsigned state) { led = state; }
static void defer_app_completion(void) { assert(!"unexpected app update"); }
'''
        for signature in ("static void monitor_supply(void)", "bool dfu_power_low(void)",
                          "static void disable_softdevice(void)", "uint32_t proc_soc(void)"):
            harness += function(main, signature) + "\n"
        harness += function(source, "void bootloader_copy_staged(uintptr_t source)") + "\n"
        harness += function(source, "void tud_msc_write10_complete_cb(uint8_t lun)") + r'''
int main(void) {
  staged[0] = 1;
  _wr_state = (WriteState){1, 1, UF2_UPDATE_KIND_BOOTLOADER, false};
  tud_msc_write10_complete_cb(0);
  assert(failures == 1);
  assert(((dfu_result_read(&dfu_result) >> 8) & 15) == DFU_REJECTED);
  assert(copies == 1 && discards == 1 && resets == 0 && led == STATE_USB_MOUNTED);
  tud_msc_write10_complete_cb(0); // A later metadata write cannot replay the failed image.
  assert(copies == 1);

  accept_copy = true;
  _wr_state = (WriteState){1, 1, UF2_UPDATE_KIND_BOOTLOADER, false};
  if (setjmp(mbr_reset) == 0) {
    tud_msc_write10_complete_cb(0);
    assert(!"successful MBR copy must reset");
  }
  assert(copies == 2 && discards == 1 && resets == 0);
  assert(((dfu_result_read(&dfu_result) >> 8) & 15) == DFU_COPY_REQUESTED);

  current[0] = staged[0];
  tud_msc_write10_complete_cb(0);
  assert(copies == 2 && resets == 1 && led == STATE_WRITING_FINISHED);

  // The supply can drop between UF2 staging and WRITE10 completion.
  accept_copy = false;
  current[0] = 0;
  power.EVENTS_POFWARN = 1;
  tud_msc_write10_complete_cb(0);
  assert(copies == 2 && discards == 2 && failures == 2 && led == STATE_USB_MOUNTED);
  assert((dfu_result_read(&dfu_result) & 0xffffu) ==
         ((DFU_DIAG_USB << 12) | (DFU_REJECTED << 8) | DFU_UI_FAILED));

  // In a fresh BLE boot, a SoftDevice warning during the final receipt
  // wait must survive shutdown even when the hardware event is clear.
  power_warning = false;
  power.EVENTS_POFWARN = 0;
  ota = power_via_sd = true;
  assert(!dfu_power_low() && proc_soc() == NRF_SUCCESS);
  disable_softdevice();
  assert(!power_via_sd && !power.EVENTS_POFWARN && dfu_power_low());
  bootloader_copy_staged(bootloader_staging_address());
  assert(copies == 2);
  assert((dfu_result_read(&dfu_result) & 0xffffu) ==
         ((DFU_DIAG_SECURE << 12) | (DFU_REJECTED << 8) | DFU_UI_FAILED));
}
'''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / f"msc-copy{EXE_SUFFIX}"
            subprocess.run([CC, "-I", str(ROOT / "src"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", "-Wno-unused-parameter", "-x", "c", "-", "-o", str(binary)],
                           input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True)

    def test_real_read_callback_initializes_only_complete_sectors(self):
        source = (ROOT / "src/usb/msc_uf2.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define TU_ASSERT(condition, result) do { if (!(condition)) return (result); } while (0)
static unsigned reads;
static uint32_t expected_lba;
static void read_block(uint32_t lba, uint8_t *data) {
  assert(lba == expected_lba++);
  memset(data, 0, 512);
  data[0] = (uint8_t)lba;
  data[511] = 0x5a;
  reads++;
}
'''
        harness += function(source, "int32_t tud_msc_read10_cb (")
        harness += r'''
int main(void) {
  uint8_t guarded[16 + 3 * 512 + 16];
  memset(guarded, 0xa5, sizeof(guarded));
  expected_lba = 17;
  assert(tud_msc_read10_cb(0, 17, 0, guarded + 16, 3 * 512) == 3 * 512);
  assert(reads == 3 && expected_lba == 20);
  for (unsigned i = 0; i < 16; i++) {
    assert(guarded[i] == 0xa5 && guarded[sizeof(guarded) - 1 - i] == 0xa5);
  }
  for (unsigned sector = 0; sector < 3; sector++) {
    uint8_t *data = guarded + 16 + sector * 512;
    assert(data[0] == 17 + sector && data[511] == 0x5a);
    for (unsigned i = 1; i < 511; i++) assert(data[i] == 0);
  }
  memset(guarded, 0xa5, sizeof(guarded));
  reads = 0;
  assert(tud_msc_read10_cb(0, 17, 1, guarded + 16, 512) == -1);
  uint32_t const partial_sizes[] = {1, 511, 513, 1025};
  for (unsigned i = 0; i < sizeof(partial_sizes) / sizeof(partial_sizes[0]); i++) {
    assert(tud_msc_read10_cb(0, 17, 0, guarded + 16, partial_sizes[i]) == -1);
  }
  assert(tud_msc_read10_cb(0, 17, 0, guarded + 16, 0) == 0 && reads == 0);
  for (unsigned i = 0; i < sizeof(guarded); i++) assert(guarded[i] == 0xa5);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / f"msc-read{EXE_SUFFIX}"
            subprocess.run(
                [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                 "-x", "c", "-", "-o", str(binary)],
                input=harness, text=True, check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_real_callbacks_eject_on_both_boards(self):
        source = (ROOT / "src/usb/msc_uf2.c").read_text()
        usb = (ROOT / "src/usb/usb.c").read_text()
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include BOARD_HEADER
#include "dfu_result.h"
#include "dfu_power.h"
volatile dfu_result_t dfu_result;
bool is_ota(void) { return false; }
void board_dfu_status(dfu_ui_state_t state) { assert(state == DFU_UI_FAILED); }
#include "usb/uf2/uf2_transfer_state.h"
typedef struct { uint8_t updateKind; bool aborted, appValidated; unsigned numWritten, numBlocks; } WriteState;
enum { UF2_UPDATE_KIND_BOOTLOADER = 2, DFU_RESET = 4,
       SCSI_CMD_START_STOP_UNIT = 0x1b };
#define CFG_TUD_MSC 1
#define PRINTF(...) ((void)0)
#define PRINT_HEX(...) ((void)0)
enum { STATE_USB_MOUNTED, STATE_WRITING_STARTED, STATE_WRITING_FINISHED, SD_MBR_COMMAND_COPY_BL };
static uint32_t current[2], staged[2];
#define BOOTLOADER_ADDR_NEW_RECEIVED ((uintptr_t)staged)
#define bootloader_staging_address() BOOTLOADER_ADDR_NEW_RECEIVED
#define CODE_PAGE_SIZE 4096u
#define BOOTLOADER_ADDR_START current
#define DFU_BL_IMAGE_MAX_SIZE sizeof(staged)
typedef struct {
  unsigned command;
  struct { struct { uint32_t *bl_src; unsigned bl_len; } copy_bl; } params;
} sd_mbr_command_t;
static void sd_mbr_command(sd_mbr_command_t *command) { (void)command; assert(0); }
static void bootloader_mark_usb_mounted(void) {}
static void led_state(unsigned state) { (void)state; }
typedef struct { int status_code; bool restart_into_bootloader; } dfu_update_status_t;
static void bootloader_dfu_update_process(dfu_update_status_t const *status) { (void)status; assert(0); }
static unsigned exits, completions, discards;
static unsigned partial_ejects;
static void flash_nrf5x_discard(void) { discards++; }
static uint32_t now = 1234;
static uint32_t board_millis(void) { return now; }
static void bootloader_dfu_exit_if_idle(void) { exits++; }
static void bootloader_dfu_activity_mark(void) { partial_ejects++; }
'''
        harness += source[source.index("static WriteState _wr_state"):
                          source.index("void read_block(")]
        harness += r'''
static void complete_app_update(void) {
  assert(_wr_state.appValidated && !_wr_state.aborted);
  completions++;
}
'''
        for signature in (
            "static bool take_pending_app_completion(void)",
            "void uf2_poll_app_completion(void)",
            "static void defer_app_completion(void)",
            "void uf2_write_session_reset(void)",
            "void uf2_write_session_close(void)",
            "bool uf2_file_write_active(void)",
            "void bootloader_copy_staged(uintptr_t source)",
            "void tud_msc_write10_complete_cb(uint8_t lun)",
            "__attribute__((noinline)) static void finish_msc_command(void)",
            "void tud_msc_command_begin_cb(uint8_t lun, uint8_t const scsi_cmd[16])",
            "void tud_msc_command_complete_cb(uint8_t lun, uint8_t const scsi_cmd[16])",
            "void tud_msc_reset_cb(void)",
            "void tud_msc_scsi_complete_cb(uint8_t lun, uint8_t const scsi_cmd[16])",
            "bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)",
        ):
            harness += function(source, signature) + "\n"
        harness += function(usb, "void tud_mount_cb(void)") + "\n"
        harness += r'''
static uint8_t const eject[16] = {SCSI_CMD_START_STOP_UNIT};
static uint8_t const sync_cache[16] = {0x35};
static void reset_state(void) {
  uf2_write_session_reset();
  _app_completion_last_activity = now;
  exits = completions = discards = partial_ejects = 0;
}
int main(void) {
  unsigned const expected_exits = 1;
  reset_state();
  _wr_state.appValidated = true;
  _app_completion_pending = true;
  _app_msc_command_active = true;
  _app_completion_last_activity = now - 500;
  tud_msc_command_complete_cb(0, sync_cache);
  assert(!_app_msc_command_active && _app_completion_pending);
  assert(_app_completion_last_activity == now - 500 && completions == 0);
  _app_msc_command_active = true;
  _app_completion_last_activity = 0;
  tud_msc_reset_cb();
  assert(!_app_msc_command_active && _app_completion_pending);
  assert(_app_completion_last_activity == 0 && completions == 0);

  reset_state();
  assert(tud_msc_start_stop_cb(0, 0, false, true));
  assert(exits == 0); // Acceptance alone cannot detach before the status.
  tud_msc_scsi_complete_cb(0, sync_cache);
  assert(exits == 0);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == expected_exits && completions == 0);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == expected_exits); // Duplicate completion cannot exit twice.

  reset_state();
  tud_msc_start_stop_cb(0, 0, false, true);
  tud_msc_reset_cb(); // A cancelled BOT/bus eject is not permission to exit.
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0);

  reset_state();
  tud_msc_start_stop_cb(0, 0, false, true);
  // Failed CSWs invoke only generic completion. A later successful load must
  // not reuse the failed command's permission to leave recovery.
  tud_msc_command_complete_cb(0, eject);
  tud_msc_start_stop_cb(0, 0, true, true);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0);

  reset_state();
  tud_msc_start_stop_cb(0, 0, false, true);
  uf2_write_session_reset();
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0);

  reset_state();
  tud_msc_start_stop_cb(0, 0, true, true); // Loading media is not ejecting.
  tud_msc_scsi_complete_cb(0, eject);
  tud_msc_start_stop_cb(0, 0, false, false); // Stop without LOEJ is not ejecting.
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0);

  reset_state();
  _wr_state.appValidated = true;
  _app_completion_pending = true;
  tud_msc_start_stop_cb(0, 0, false, true);
  assert(exits == 0 && completions == 0 && _app_completion_pending);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 1 && !_app_completion_pending);
  tud_msc_scsi_complete_cb(0, eject);
  assert(completions == 1); // Completed image retains its settings-save path.

  reset_state();
  _wr_state.appValidated = true;
  _app_completion_pending = true;
  tud_msc_start_stop_cb(0, 0, false, true);
  tud_msc_command_complete_cb(0, eject); // Failed eject leaves image pending.
  tud_msc_start_stop_cb(0, 0, true, true);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0 && _app_completion_pending);

  reset_state();
  _wr_state.appValidated = true;
  _app_completion_pending = true;
  tud_msc_start_stop_cb(0, 0, false, true);
  tud_msc_reset_cb();
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0 && _app_completion_pending);

  reset_state();
  _wr_state.aborted = true;
  _app_completion_pending = true;
  tud_msc_start_stop_cb(0, 0, false, true);
  tud_msc_scsi_complete_cb(0, eject);
  assert(exits == 0 && completions == 0); // Failed image is never blessed.

  reset_state();
  _wr_state.updateKind = UF2_UPDATE_KIND_BOOTLOADER;
  tud_msc_start_stop_cb(0, 0, false, true);
  tud_msc_scsi_complete_cb(0, eject);
  assert(discards == 1 && completions == 0 && exits == 0 && partial_ejects == 1);

  const uint8_t commands[][16] = {{0x28}, {0x2a}, {0x12}, {0}, {0x35}};
  // A drive monitor polls status every 250 ms without ever granting a quiet second.
  reset_state();
  _wr_state.appValidated = true;
  _wr_state.numWritten = _wr_state.numBlocks = 1;
  tud_msc_write10_complete_cb(0);
  for (unsigned i = 1; i <= 5; ++i) {
    now += 250;
    tud_msc_command_begin_cb(0, commands[3]);
    uf2_poll_app_completion();
    tud_msc_command_complete_cb(0, commands[3]);
    assert(completions == (unsigned)(i >= 4));
  }
  for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
    reset_state();
    now = UINT32_MAX - 500; // Cross the monotonic millisecond wrap.
    _wr_state.appValidated = true;
    defer_app_completion();
    now += 999;
    uf2_poll_app_completion();
    assert(completions == 0);
    // READ10, WRITE10, INQUIRY, TUR, and cache sync all span the deadline.
    tud_msc_command_begin_cb(0, commands[i]);
    now += 3500;
    uf2_poll_app_completion();
    assert(_app_completion_pending && completions == 0);
    if (i == 1) {
      _wr_state.numWritten = _wr_state.numBlocks = 1;
      tud_msc_write10_complete_cb(0);
    }
    if (i == 0) tud_msc_reset_cb(); // Abandoned before CSW.
    else tud_msc_command_complete_cb(0, commands[i]);
    now += 999;
    uf2_poll_app_completion();
    assert(completions == (unsigned)(i != 1));
    ++now;
    uf2_poll_app_completion();
    uf2_poll_app_completion(); // A second poll cannot replay activation.
    assert(!_app_completion_pending && completions == 1);
  }

  reset_state();
  // A USB bus reset does not call unmount. The next SET_CONFIGURATION must
  // still commit an image whose final WRITE10 was acknowledged beforehand.
  _wr_state.numWritten = _wr_state.numBlocks = 4;
  _wr_state.updateKind = 1;
  _wr_state.appValidated = true;
  assert(uf2_file_write_active());
  tud_msc_write10_complete_cb(0);
  tud_msc_command_complete_cb(0, (uint8_t[16]){0x2a});
  tud_msc_reset_cb();
  tud_mount_cb();
  assert(completions == 1 && !uf2_file_write_active() && !_app_completion_pending);
  tud_mount_cb();
  assert(completions == 1);

  reset_state();
  _wr_state.updateKind = 1;
  tud_msc_reset_cb();
  tud_mount_cb();
  assert(completions == 0 && !uf2_file_write_active());

  reset_state();
  _wr_state.appValidated = true;
  defer_app_completion();
  uf2_write_session_close();
  assert(completions == 1 && !_app_completion_pending);
  reset_state();
  defer_app_completion();
  _wr_state.aborted = true;
  uf2_write_session_close();
  uf2_poll_app_completion();
  assert(completions == 0 && !_app_completion_pending);
  reset_state();
  _wr_state.appValidated = true;
  defer_app_completion();
  uf2_write_session_reset();
  now += 1000;
  uf2_poll_app_completion();
  assert(completions == 0 && !_app_completion_pending);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            for board in ("t1000_e", "pca10056"):
                with self.subTest(board=board):
                    binary = Path(directory) / f"{board}{EXE_SUFFIX}"
                    board_harness = harness.replace("#include BOARD_HEADER", f'#include "boards/{board}/board.h"')
                    subprocess.run(
                        [CC, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                         "-x", "c", "-", "-I", str(ROOT / "src"), "-o", str(binary)],
                        input=board_harness, text=True, check=True,
                    )
                    subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
