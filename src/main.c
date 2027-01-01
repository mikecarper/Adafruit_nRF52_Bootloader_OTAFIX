/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2018 Ha Thach for Adafruit Industries
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/**
 * -# Receive start data packet.
 * -# Based on start packet, prepare NVM area to store received data.
 * -# Receive data packet.
 * -# Validate data packet.
 * -# Write Data packet to NVM.
 * -# If not finished - Wait for next packet.
 * -# Receive stop data packet.
 * -# Activate Image, boot application.
 *
 */
#include "usb_lock.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stddef.h>

#include "nrfx.h"
#include "nrf_clock.h"
#include "nrfx_power.h"
#include "nrfx_pwm.h"

#include "sdk_common.h"
#include "bootloader.h"
#include "bootloader_settings.h"
#include "flash_nrf5x.h"
#include "bootloader_settings_guard.h"
#include "bootloader_util.h"

#include "nrf.h"
#include "nrf_soc.h"
#include "nrf_nvic.h"
#include "app_error.h"
#include "nrf_gpio.h"
#include "ble.h"
#include "nrf.h"
#include "ble_hci.h"
#include "app_scheduler.h"
#include "nrf_error.h"

#include "boards.h"
#include "watchdog.h"
#include "usb_wait.h"

#include "pstorage_platform.h"
#include "nrf_mbr.h"
#include "pstorage.h"

#include "dfu_entry.h"
#include "dfu_recovery.h"
#include "dfu_power.h"
#include "system_reset.h"
#include "ota_delta.h"   // MeshCore .mota delta-apply (single-slot, in-place)

#ifdef NRF_USBD

#include "dfu_transport.h"
#include "dfu.h"
#ifdef DUAL_BLE_DFU
#include "secure_dfu_ble.h"
#endif
#include "uf2/uf2.h"
#include "nrf_usbd.h"
#include "tusb.h"

void usb_init(bool cdc_only);
void usb_teardown(void);
bool usb_transport_active(void);

// tinyusb function that handles power event (detected, ready, removed)
// We must call it within SD's SOC event handler, or set it as power event handler if SD is not enabled.
extern void tusb_hal_nrf_power_event(uint32_t event);

#else
#define usb_init(x)       led_state(STATE_USB_MOUNTED) // mark nrf52832 as mounted
#define usb_wait_for_mount(x, manual) ((void)(manual), false)
#define usb_teardown()

#endif

/*
 * Blinking patterns:
 * - DFU Serial     : LED Status blink
 * - DFU OTA        : LED Status & Conn blink at the same time
 * - DFU Flashing   : LED Status blink 2x fast
 * - Factory Reset  : LED Status blink 2x fast
 * - Fatal Error    : LED Status & Conn blink one after another
 */

/* Magic that written to NRF_POWER->GPREGRET by application when it wish to go into DFU
 * - DFU_MAGIC_OTA_APPJUM        : used by BLEDfu service; immediately reset-converted to A8
 * - DFU_MAGIC_OTA_RESET         : entered by soft reset, SD is not inited yet
 * - DFU_MAGIC_SERIAL_ONLY_RESET : with CDC interface only
 * - DFU_MAGIC_UF2_RESET         : with CDC and MSC interfaces
 * - DFU_MAGIC_SKIP              : skip DFU including double reset delay; boards can
 *                                 opt into a qualified wake hold overriding the skip
 *                                 Can be used with systemoff or quick reset to app
 *
 * Note: DFU_MAGIC_OTA_APPJUM arrives through a direct application jump. main() converts it to
 * DFU_MAGIC_OTA_RESET before initialization so flash protection and peripheral state are reset.
 */
#define DFU_MAGIC_SERIAL_ONLY_RESET     0x4e
#define DFU_MAGIC_UF2_RESET             0x57
#define DFU_MAGIC_SKIP                  0x6d
// Internal one-shot handoff from an idle DFU reboot.
#define DFU_MAGIC_IDLE_APP              0x6e
#define DFU_MAGIC_SLOT_A                0x70u
#define DFU_MAGIC_SLOT_B                0x71u

#define DFU_DBL_RESET_DELAY             500

#define BOOTLOADER_VERSION_REGISTER     NRF_TIMER2->CC[0]
#define DFU_SERIAL_STARTUP_INTERVAL     1000

// Allow for using reset button essentially to swap between application and bootloader.
// This is controlled by a flag in the app and is the behavior of CPX and all Arcade boards when using MakeCode.
// DFU_DBL_RESET magic is used to determined which mode is entered
#define APP_ASKS_FOR_SINGLE_TAP_RESET() (*((uint32_t*)(DFU_BANK_0_REGION_START + 0x200)) == 0x87eeb07c)

// Reserve at most 7.5 ms of a requested 15 ms interval for the radio.
// S140 also needs time between events to service queued flash operations.
#define BLEGAP_EVENT_LENGTH             6
#define BLEGATTS_HVN_QSIZE              12
#define BLEGATTC_WRCMD_QSIZE            2

//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+
static volatile uint32_t *const dbl_reset_mem = (volatile uint32_t *)DFU_DBL_RESET_MEM;

// true if ble, false if serial
bool _ota_dfu = false;
bool _ota_connected = false;
bool _ota_was_connected = false;
bool _sd_inited = false;
#ifdef DUAL_BLE_DFU
bool dfu_legacy_only;
#endif

bool is_ota(void) {
  return _ota_dfu;
}

#ifdef DFU_HAS_DISPLAY
const char *dfu_mode_hint(void) {
  if (dfu_usb_countdown) {
    static char waiting[] = "USB data? BLE in 30s";
    waiting[17] = '0' + dfu_usb_countdown / 10;
    waiting[18] = '0' + dfu_usb_countdown % 10;
    return waiting;
  }
  const bool ble = is_ota();
  if (ble && mesh_usb_locked(MESH_USB_LOCK_FS)) return "USB locked";
#if defined(MOTA_GP37) && !defined(MOTA_GP37_LOCAL_PACK)
  if (!ble) return "USB DFU";
#endif
#if defined(DFU_RAK_OLED)
  // RESET-only carriers need independent power for the BLE fallback.
  return ble ? "USB: Tap RESET twice" : "BLE: No USB, RST x2";
#elif defined(DFU_MUZI_SH1107)
  return ble ? "USB: Hold USER + RST" : "BLE: Hold USER + RST";
#else
  return ble ? "USB: Hold USER, tap RESET" : "BLE: Hold USER, tap RESET";
#endif
}
#endif

static bool copy_needs_recovery;
static void __attribute__((noinline)) check_dfu_mode(uint8_t requested_entry);

static void ble_watchdog_arm(bool valid_app) {
  const uint32_t magic = NRF_POWER->GPREGRET;
  if (magic != 0 && !dfu_ble_recovery_magic(magic)) {
    // A pending mOTA handoff owns the retained register.
    return;
  }

  const bool start = !NRF_WDT->RUNSTATUS;
  uint32_t session = dfu_ble_recovery_reset_magic(magic);
#if defined(MOTA_RAK_SD_STORE)
  (void)valid_app;
  const uint32_t phase = magic & ~DFU_MAGIC_OTA_WDT;
  if (phase == DFU_MAGIC_OTA_USB || phase == DFU_MAGIC_OTA_RETRY) {
    session = DFU_MAGIC_OTA_RETRY | (magic & DFU_MAGIC_OTA_WDT);
  }
#else
  if (valid_app && !start && !(session & DFU_MAGIC_OTA_WDT)) {
    session = 0;
  }
#endif
  if (start) {
    session |= DFU_MAGIC_OTA_WDT;
  }
  // Record the fallback before the first operation that can stall. Keep
  // feeding an inherited watchdog on its original channels and deadline.
  NRF_POWER->GPREGRET = dfu_ble_start_marker(session);
  if (start) {
    otafix_watchdog_start(15u * 32768u);
  } else {
    otafix_watchdog_feed();
  }
}

static void ble_watchdog_release(uint32_t next_entry) {
  const uint32_t magic = NRF_POWER->GPREGRET;
  if (dfu_ble_recovery_magic(magic) || dfu_ble_start_interrupted(magic)) {
    NRF_POWER->GPREGRET = next_entry;
    if ((magic & DFU_MAGIC_OTA_WDT) && NRF_WDT->RUNSTATUS) {
      // A software reset would pass our watchdog into older applications.
      // Let the watchdog reset clear it before handing off. SysTick can
      // keep the indicator visible, but nothing here feeds the watchdog.
      board_dfu_status(bootloader_dfu_app_update_complete() ? DFU_UI_SAVED : DFU_UI_RESTART);
      for (;;) {
#ifdef DFU_HAS_DISPLAY
        board_display_poll();
#endif
        __WFE();
      }
    }
  }
}

// Only a bootloader-owned watchdog needs the live display during handoff.
// All software resets still release peripherals before restarting.
static void reboot_after_dfu(uint32_t entry) {
  ble_watchdog_release(entry);
  board_teardown();
  NRF_POWER->GPREGRET = entry;
  otafix_system_reset();
}

static uint32_t __attribute__((noinline)) ble_stack_init(void);

// The SoftDevice must only be initialized if a chip reset has occurred.
// Soft reset (jump ) from application must not reinitialize the SoftDevice.
static void mbr_init_sd(void) {
  PRINTF("SD_MBR_COMMAND_INIT_SD\r\n");
  sd_mbr_command_t com = {.command = SD_MBR_COMMAND_INIT_SD};
  APP_ERROR_CHECK(sd_mbr_command(&com));
}

#ifdef NRF52840_XXAA
static bool power_warning, power_via_sd;

static void monitor_supply(void) {
  NRF_POWER->POFCON = POWER_POFCON_POF_Msk | (POWER_POFCON_THRESHOLD_V18 << POWER_POFCON_THRESHOLD_Pos);
  NRFX_DELAY_US(100);
  power_via_sd = false;
}

bool dfu_power_low(void) {
  // While the SoftDevice owns POWER, consume its event in proc_soc instead.
  if (!power_via_sd && NRF_POWER->EVENTS_POFWARN) power_warning = true;
  return power_warning;
}
#endif

// Disable the SoftDevice if it is enabled.
static void disable_softdevice(void) {
#if defined(MOTA_GP37)
  if (!_sd_inited) return;
#else
  if (!is_sd_existed()) {
    return;
  }
#endif
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled == 1) {
    sd_softdevice_disable();
#ifdef NRF52840_XXAA
    monitor_supply();
#endif
  }
}

#ifdef NRF_USBD
static void serial_dfu_retry(uint8_t requested_entry) {
  if (!_ota_dfu && NRF_POWER->GPREGRET == 0 &&
      (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk)) {
    // Keep the same CDC identity so the host can find the port again.
    NRF_POWER->GPREGRET =
      requested_entry == DFU_MAGIC_SERIAL_ONLY_RESET ? DFU_MAGIC_SERIAL_ONLY_RESET : DFU_MAGIC_UF2_RESET;
  }
}
#endif

//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+
bool dfu_boot_loop;
uint8_t dfu_boot_context[2];
volatile dfu_result_t dfu_result __attribute__((section(".noinit")));

static uint8_t pending_copy_transport(void) {
  // Older loaders wrote no transport. Retained RAM can still describe a
  // different transfer. Check the original record before finalization.
  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  if (bootloader_settings_is_legacy(settings)) return DFU_DIAG_NONE;
  return (dfu_result_read(&dfu_result) >> 12) & 15;
}

int main(void) {
#if defined(MOTA_PREAPP_PAGES) && !defined(MOTA_RESIDENT_BRIDGE)
  // SWD-only installation: do not touch settings, run a pending copy, start
  // DFU, or jump to code if an S140 installation still occupies low flash.
  const volatile uint32_t *sd_info = (const volatile uint32_t *)0x3004u;
  if (!mota_preapp_layout_safe(sd_info[0], sd_info[1])) {
    for (;;) __WFE();
  }
#endif
  // bootloader_util_app_start() protects MBR and settings with ACL/BPROT;
  // bootloader code and MBR parameters remain writable. Adafruit BLEDfu enters with a
  // direct jump and B1, so bounce that path through a real reset before any
  // bootloader initialization or flash access. A8 retains BLE DFU selection
  // across the reset. Nordic's COPY_BL path already performs its own reset.
  uint8_t const requested_entry = (uint8_t)NRF_POWER->GPREGRET;
  uint8_t const reset_entry = dfu_entry_reset_magic(requested_entry);
  if (reset_entry != requested_entry) {
    NRF_POWER->GPREGRET = reset_entry;
    otafix_system_reset();
  }

#ifdef NRF52840_XXAA
  monitor_supply();
#endif
#if defined(MOTA_RESIDENT_BRIDGE)
  // Resolve any interrupted low copy before the first SoftDevice call, DFU
  // session, settings update, or use of a staging page.
  const int resident = ota_resident_boot();
  if (resident == OTA_RESIDENT_RESET) otafix_system_reset();
  if (resident == OTA_RESIDENT_HALT) {
    for (;;) __WFE(); // preserve a torn install for recovery by SWD or reboot
  }
#if defined(MOTA_GP37)
  if (resident == OTA_RESIDENT_RECOVER) copy_needs_recovery = true;
#endif
#if defined(MOTA_HAS_ZEPHYR)
  if (resident == OTA_RESIDENT_PROBE) {
    *dbl_reset_mem = 0;
    NRF_POWER->POFCON = 0;
#if defined(MOTA_ZDFU) || defined(MOTA_GP37_RECOVERY)
    // The normal boot path clears these sticky flags later. Do not carry
    // a previous pin reset into the next validated software handoff.
    NRF_POWER->RESETREAS = NRF_POWER->RESETREAS;
#endif
#ifdef MOTA_GP37_RECOVERY
    // A healthy app returning from the receiver can request S140 again.
    NRF_POWER->GPREGRET2 = 0xA7u;
#endif
    bootloader_app_start(); // MBR forwarding and ACL as for a normal app
    otafix_system_reset();
  }
#endif
#endif
#ifdef MOTA_WHOLE_BANKS
  // A torn settings page cannot be interpreted by DFU or a slot request.
  if (!wb_recover()) otafix_system_reset();
#endif
  uint32_t const reset_marker = *dbl_reset_mem;
  uint32_t const reason = NRF_POWER->RESETREAS |
                          (dfu_packed_pin_reset_seen(reset_marker) ? POWER_RESETREAS_RESETPIN_Msk : 0u);
  uint32_t const faults = POWER_RESETREAS_DOG_Msk | POWER_RESETREAS_LOCKUP_Msk;
  uint32_t const app_attempt = dfu_take_handoff(DFU_HANDOFF);
  unsigned const failures = dfu_app_failures(app_attempt, !requested_entry && (reason & faults) && !(reason & ~faults));
  dfu_boot_loop = failures >= 3;
#if defined(MOTA_GP37_RECOVERY) && !defined(MOTA_GP37_LOCAL_PACK)
  // Re-enter through the authenticated resident path on a clean reset.
  if (dfu_boot_loop && ota_resident_has_zephyr()) {
    NRF_POWER->RESETREAS = NRF_POWER->RESETREAS;
    NRF_POWER->GPREGRET = DFU_MAGIC_OTA_RESET;
    otafix_system_reset();
  }
#endif
  // RESETREAS may contain multiple latched bits. Report the low four,
  // wake from System OFF, and counted handoff faults without clearing them.
  dfu_boot_context[0] = 0x80u | (reason & 15u) | ((reason >> 12) & 16u) | (failures << 5);
#ifdef NRF52840_XXAA
  // A reset alone does not prove COPY_BL finished. Compare before staging
  // can be reused. Only the fixed, known source regions may be read.
  uint32_t const prior = dfu_result_read(&dfu_result);
  if (((prior >> 8) & 15) == DFU_COPY_REQUESTED) {
    uint8_t const transport = (prior >> 12) & 15;
    uint8_t const stage_page = (uint8_t)prior;
    uintptr_t stage = BOOTLOADER_ADDR_NEW_RECEIVED;
    if (transport == DFU_DIAG_MOTA) {
#if defined(MOTA_QSPI_BOOTLOADER_UPDATE) && !defined(MOTA_RAK_AUTO_STORE)
      stage = stage_page == MOTA_NRF52_BL_SCRATCH_START / MOTA_NRF52_FLASH_PAGE ?
              MOTA_NRF52_BL_SCRATCH_START : 0;
#else
      stage = stage_page == MOTA_NRF52_INTERNAL_BL_SLOT_START / MOTA_NRF52_FLASH_PAGE ?
              MOTA_NRF52_INTERNAL_BL_SLOT_START :
              stage_page == MOTA_NRF52_BL_SCRATCH_START / MOTA_NRF52_FLASH_PAGE ?
              MOTA_NRF52_BL_SCRATCH_START : 0;
#endif
    }
    else if (stage_page) {
      stage = stage_page * MOTA_NRF52_FLASH_PAGE;
      if (!(transport == DFU_DIAG_SECURE && stage == DFU_BANK_0_REGION_START) &&
          (stage <= MOTA_NRF52_EXTRAFS_START || stage + MOTA_NRF52_BL_SIZE > MOTA_NRF52_APP_END)) stage = 0;
    }
    bool copied = stage && memcmp((void const *)BOOTLOADER_ADDR_START, (void const *)stage, DFU_BL_IMAGE_MAX_SIZE) == 0;
    // The MBR is finished with the borrowed pages. Only clean a verified
    // copy, never a mismatched source, application bank or mOTA payload.
    if (copied && transport != DFU_DIAG_MOTA && stage > MOTA_NRF52_EXTRAFS_START)
      flash_nrf5x_erase(stage, DFU_BL_IMAGE_MAX_SIZE);
    dfu_record(transport, copied ? DFU_LOADER_INSTALLED : DFU_REJECTED, copied ? 0 : DFU_UI_INTEGRITY);
  }
#endif

  // Populate Boot Address and MBR Param into MBR if not already
  // MBR_BOOTLOADER_ADDR/MBR_PARAM_PAGE_ADDR are used if available, else UICR registers are used
  // Note: skip it for now since this will prevent us to change the size of bootloader in the future
  // bootloader_mbr_addrs_populate();

  // Save bootloader version to pre-defined register, retrieved by application
  // TODO move to CF2
  BOOTLOADER_VERSION_REGISTER = (MK_BOOTLOADER_VERSION);

  board_init();
  bootloader_init();
  PRINTF("Bootloader Start\r\n");
  led_state(STATE_BOOTLOADER_STARTED);

  // When updating SoftDevice, bootloader will reset before swapping SD
  if (bootloader_dfu_sd_in_progress()) {
    ble_watchdog_release(0);
    led_state(STATE_WRITING_STARTED);
    uint8_t const source = pending_copy_transport();

    if (!dfu_power_low() && bootloader_dfu_sd_update_continue() == NRF_SUCCESS &&
        bootloader_dfu_sd_update_finalize() == NRF_SUCCESS) {
      led_state(STATE_WRITING_FINISHED);
      // The installed image has now passed the staged-copy check.
      dfu_record(source, DFU_SAVED, 0);
      // Boot the replacement with clean peripherals and no stale entry hint.
      NRF_POWER->GPREGRET = 0;
      otafix_system_reset();
    }
    // Keep the staging record, but offer a fresh recovery session immediately
    // when the flash copy fails. A new transfer supersedes the staged image.
    dfu_record(source, DFU_REJECTED, DFU_UI_FAILED);
    copy_needs_recovery = true;
  }

#ifdef MOTA_DUAL_BOOT_ENABLED
  if (requested_entry == DFU_MAGIC_SLOT_A || requested_entry == DFU_MAGIC_SLOT_B) {
    // Consume before accessing media. A reset cannot replay a stale request.
    NRF_POWER->GPREGRET = 0;
    *dbl_reset_mem = 0;
    uint8_t selection = (copy_needs_recovery || dfu_power_low()) ? OTA_SLOT_REJECTED :
        ota_slot_select(requested_entry - DFU_MAGIC_SLOT_A, bootloader_app_is_valid());
    if (selection == OTA_SLOT_CURRENT || (selection == OTA_SLOT_ARMED &&
        ota_delta_check_and_apply() && NRF_POWER->GPREGRET2 == 0xACu)) {
      NRF_POWER->GPREGRET = DFU_MAGIC_IDLE_APP;
    } else {
      NRF_POWER->GPREGRET = (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk)
          ? DFU_MAGIC_UF2_RESET : DFU_MAGIC_OTA_RESET;
    }
    otafix_system_reset();
  }
#endif

  // Check all inputs and enter DFU if needed
  // Return when DFU process is complete (or not entered at all)
#if defined(MOTA_HAS_RESTORE_RECORD)
#ifdef MOTA_WHOLE_BANKS
  if (wb_pending()) {
    if (wb_apply()) otafix_system_reset();
    copy_needs_recovery = true;
  }
#endif
  if (dfu_power_low() && ota_rollback_pending()) copy_needs_recovery = true;
#endif
  check_dfu_mode(requested_entry);

  // Check if we must reenter the bootloader after reset, instead of
  // launching the user application
  bool bootloader_must_be_reentered = bootloader_must_reset_to_self();
#ifdef NRF_USBD
  if (bootloader_must_be_reentered) {
    serial_dfu_retry(requested_entry);
  }
#endif

  // Every completed application update must reboot through reset so the app
  // starts with clean USB, SoftDevice, radio, and peripheral state. This is
  // required by BLE and also prevents a completed UF2/CDC transfer from
  // direct-jumping out of a live USB stack. Interrupted updates keep using the
  // recovery path below.
  bool const reset_after_app_update = bootloader_dfu_app_update_complete();

#ifdef MOTA_DUAL_BOOT_ENABLED
  uint8_t selected_slot = bootloader_dfu_requested_slot();
  if (selected_slot) {
    // Start from reset so neither USB, flash interrupts nor the SoftDevice
    // still owns a peripheral during slot preparation and installation.
    uint32_t entry = DFU_MAGIC_SLOT_A + selected_slot - 1u;
    *dbl_reset_mem = 0;
    reboot_after_dfu(entry);
  }
#endif
  if (bootloader_dfu_idle_reset_requested()) {
    *dbl_reset_mem = 0;
    if (bootloader_app_is_valid()) {
      reboot_after_dfu(DFU_MAGIC_IDLE_APP);
    }
    board_teardown();
#if defined(MOTA_GP37) && !defined(MOTA_GP37_LOCAL_PACK)
    // A USB timeout cannot authorize a new Bluetooth session.
    NRF_POWER->GPREGRET = DFU_MAGIC_UF2_RESET;
#else
    NRF_POWER->GPREGRET = dfu_ble_recovery_reset_magic(NRF_POWER->GPREGRET);
#endif
    otafix_system_reset();
  }

  if (reset_after_app_update) {
#ifdef DUAL_BLE_DFU
    dfu_record(dfu_current.transport, DFU_SAVED, 0);
#else
    dfu_record(is_ota() ? DFU_DIAG_LEGACY : DFU_DIAG_USB, DFU_SAVED, 0);
#endif
    uint32_t entry = 0;
#if defined(MOTA_HAS_RESTORE_RECORD)
    if (!ota_rollback_cancel()) entry = DFU_MAGIC_OTA_RESET;
#endif
    if (!entry && bootloader_app_is_utility()) entry = DFU_MAGIC_RUN_UTILITY;
    reboot_after_dfu(entry);
  }

#if defined(MOTA_GP37)
  // After an explicit BLE session, reset the MBR forwarding state before
  // any direct app dispatch. Never accept an update from an unpinned app.
  if (_sd_inited) reboot_after_dfu(DFU_MAGIC_IDLE_APP);
  if (copy_needs_recovery) reboot_after_dfu(DFU_MAGIC_UF2_RESET);
#endif
  board_teardown();

  // MeshCore OTA: if a verified+approved .mota was staged for this firmware, apply it in place now
  // (SoftDevice is off here; safe to rewrite the single app slot). On success, reset to boot the new
  // image; on any failure the app region is left for the validity check below to route to DFU.
  if (!bootloader_must_be_reentered && ota_delta_check_and_apply()) {
    otafix_system_reset();
  }
#if defined(MOTA_GP37_LOCAL_PACK)
  // A rejected or torn delta must return through the resident verifier too.
  if (!ota_resident_has_s140() && !ota_resident_dispatch()) reboot_after_dfu(0);
#endif
  board_watchdog_teardown();

  /* Jump to application if valid
   * "Master Boot Record and SoftDevice initializaton procedure"
   * - SD_MBR_COMMAND_INIT_SD (if not already)
   * - sd_softdevice_disable()
   * - sd_softdevice_vector_table_base_set(APP_ADDR)
   * - jump to App reset
   */
  if (!bootloader_must_be_reentered &&
#ifdef MOTA_WHOLE_BANKS
       !wb_pending() &&
#endif
       bootloader_app_is_valid() &&
      !bootloader_dfu_sd_in_progress()) {
    PRINTF("App is valid\r\n");
    if (bootloader_app_uses_sd()) {
      // MBR forward IRQ to SD (if not already)
      if (!_sd_inited) mbr_init_sd();
#if defined(MOTA_GP37_FIELD)
      _sd_inited = true;
#endif

      // Make sure SD is disabled
      disable_softdevice();
    }

#if defined(NRF52840_XXAA) && defined(MOTA_BOOTLOADER_VERSION)
    extern void bootloader_seal_tail(void);
    if (requested_entry != DFU_MAGIC_RUN_UTILITY) bootloader_seal_tail();
#endif
    // clear in case we kept DFU_DBL_RESET_APP there
    (*dbl_reset_mem) = 0;

    ble_watchdog_release(0);

    // start application
    PRINTF("Starting app...\r\n");
#ifdef NRF52840_XXAA
    NRF_POWER->POFCON = 0;
    NRF_POWER->EVENTS_POFWARN = 0;
#endif
    dfu_arm_handoff(DFU_HANDOFF, dfu_boot_loop ? 0 : failures);
    if (requested_entry == DFU_MAGIC_RUN_UTILITY) NRF_POWER->GPREGRET = 0;
    bootloader_app_start();
  }

  // No application was loaded or we need to reenter the bootloader

  // Reset the system with the OTA DFU update in case we were in it,
  // to allow completion of FLASHING, otherwise, default to normal reset
#if defined(NRF_USBD)
  if (bootloader_must_be_reentered && _ota_was_connected) {
    NRF_POWER->GPREGRET = DFU_MAGIC_OTA_RESUME | dfu_ble_watchdog_bit(NRF_POWER->GPREGRET);
  }
#else
  if (_ota_was_connected) {
    NRF_POWER->GPREGRET = dfu_ble_recovery_reset_magic(NRF_POWER->GPREGRET);
  }
#endif

  otafix_system_reset();
}

static void check_dfu_mode(uint8_t requested_entry) {
  uint32_t gpregret = NRF_POWER->GPREGRET;
  // Use the normal BLE watchdog and recovery markers after consuming this
  // one-session Legacy request. A8 remains the Secure-capable entry for
  // existing applications and the explicit "start ota secure" command.
  if ((gpregret & ~DFU_MAGIC_OTA_WDT) == DFU_MAGIC_OTA_LEGACY
#ifdef BUTTON_JOYSTICK_LEGACY_DFU
      || (!gpregret && (dfu_boot_context[0] & POWER_RESETREAS_RESETPIN_Msk) &&
          button_pressed(BUTTON_DFU_OTA) && !button_pressed(BUTTON_DFU))
#endif
  ) {
#ifdef DUAL_BLE_DFU
    dfu_legacy_only = true;
#endif
    // RESET with our watchdog bit would exit to a valid app below.
    gpregret = (gpregret & DFU_MAGIC_OTA_WDT) ? DFU_MAGIC_OTA_RESUME | DFU_MAGIC_OTA_WDT : DFU_MAGIC_OTA_RESET;
    NRF_POWER->GPREGRET = gpregret;
  }
  bool user_switch = false;
#if defined(BUTTON_DFU) && (defined(DISPLAY_PIN_SCK) || defined(DFU_MUZI_SH1107))
  // The same USER + RESET gesture enters BLE from the app or USB and
  // requests a USB probe from BLE. Consume the marker even on a normal exit.
  static volatile uint32_t ble_session __attribute__((section(".noinit")));
  const uint32_t in_ble = 0x424c4544u;
  const bool from_ble = ble_session == in_ble;
  ble_session = 0;
  if (from_ble && (dfu_boot_context[0] & POWER_RESETREAS_RESETPIN_Msk) &&
      (!gpregret || (gpregret & ~DFU_MAGIC_OTA_WDT) == DFU_MAGIC_OTA_RESET) &&
      button_pressed(BUTTON_DFU)) {
    user_switch = true;
    gpregret = DFU_MAGIC_OTA_USB | dfu_ble_watchdog_bit(gpregret);
  }
#endif
  // Releasing the watchdog before a pending copy consumes A8. If the
  // copy failed, honor that explicit request for this boot only. Do not
  // rearm a retained hint or replay retry, watchdog or startup markers.
  if (!gpregret && copy_needs_recovery && requested_entry == DFU_MAGIC_OTA_RESET && !dfu_power_low()) {
    gpregret = DFU_MAGIC_OTA_RESET;
  }
  bool const valid_app = !copy_needs_recovery && bootloader_app_is_valid();
  if (gpregret == DFU_MAGIC_RUN_UTILITY) {
    if (valid_app && bootloader_app_is_utility()) return;
    NRF_POWER->GPREGRET = 0;
    gpregret = 0;
  }
  if (dfu_ble_start_interrupted(gpregret)) {
    // A stack fault, startup error or watchdog reset occurred before advertising.
    // Consume the hint before looking for an already approved app restore.
    NRF_POWER->GPREGRET = 0;
    bool fallback       = valid_app;
#if defined(MOTA_HAS_RESTORE_RECORD)
    fallback |= !copy_needs_recovery && ota_rollback_pending();
#endif
    if (fallback) {
      *dbl_reset_mem = 0;
      NRF_POWER->GPREGRET = DFU_MAGIC_OTA_RESET | (gpregret & DFU_MAGIC_OTA_WDT);
      ble_watchdog_release(valid_app ? DFU_MAGIC_IDLE_APP : 0);
      NRF_POWER->GPREGRET = 0;
      return;
    }
    board_dfu_status(DFU_UI_BLE_ERROR);
    // Route through the normal lock check. An unlocked device can probe
    // for a host. Locked devices retry BLE without enabling USB.
    NRFX_DELAY_MS(1000);
    gpregret = DFU_MAGIC_OTA_USB | (gpregret & DFU_MAGIC_OTA_WDT);
    NRF_POWER->GPREGRET = gpregret;
  }
  if (gpregret == DFU_MAGIC_IDLE_APP) {
    NRF_POWER->GPREGRET = gpregret = 0;
    if (valid_app) return;
  }

#if !defined(MOTA_RAK_SD_STORE)
  // A reset during idle advertising should still return to a valid app.
  // Explicit reconnect and USB handoff requests take precedence.
  if (valid_app && gpregret == (DFU_MAGIC_OTA_RESET | DFU_MAGIC_OTA_WDT)) {
    ble_watchdog_release(0);
    gpregret = 0;
  }
#endif

  // main() has already converted direct application jumps into a reset.
  const uint32_t ble_mode         = gpregret & ~DFU_MAGIC_OTA_WDT;
  const bool     ble_usb          = ble_mode == DFU_MAGIC_OTA_USB;
  const bool     ble_reconnecting = ble_mode == DFU_MAGIC_OTA_RESUME;
  const bool     explicit_ble     = (ble_mode & ~1u) == DFU_MAGIC_OTA_RESET || ble_reconnecting;
  _ota_dfu = explicit_ble;

  // Serial only mode
  bool const serial_only_dfu = (gpregret == DFU_MAGIC_SERIAL_ONLY_RESET);
  bool const uf2_dfu         = (gpregret == DFU_MAGIC_UF2_RESET) || ble_usb;
  bool const dfu_skip        = (gpregret == DFU_MAGIC_SKIP) && valid_app;

  uint32_t const reset_word = *dbl_reset_mem;
  bool const reason_reset_pin = (dfu_boot_context[0] & POWER_RESETREAS_RESETPIN_Msk) != 0;
#ifdef OTAFIX_PACKED_CODE
  bool const double_reset = reset_word == DFU_DBL_RESET_MAGIC;
#else
  bool const double_reset = reset_word == DFU_DBL_RESET_MAGIC && reason_reset_pin;
#endif

  // start either serial, uf2 or ble
  bool dfu_start = _ota_dfu || serial_only_dfu || uf2_dfu || double_reset;

  // Clear GPREGRET if it is our values
  if ((dfu_start || gpregret == DFU_MAGIC_SKIP) && !dfu_ble_recovery_magic(gpregret)) {
    NRF_POWER->GPREGRET = 0;
  }

  // The T1000-E application can request SKIP before System OFF. Let a held
  // wake button qualify for recovery while idle and brief wakes still skip.
#if defined(BUTTON_DFU_SKIP_HOLD) && BUTTON_DFU_SKIP_HOLD == 1
  if (dfu_skip && !button_pressed(BUTTON_DFU)) {
    return;
  }
#else
  // skip dfu entirely
  if (dfu_skip) {
    return;
  }
#endif

  /*------------- Determine DFU mode (Serial, OTA, FRESET or normal) -------------*/
#if defined(BUTTON_DFU_PROBE_USB) && BUTTON_DFU_PROBE_USB == 1 && defined(BUTTON_DFU)
  bool dfu_button_pressed = false;
#endif
  // Allow wake button presses to be released before selecting DFU mode.
#if defined(BUTTON_DFU_DELAY_MS) && defined(BUTTON_DFU)
#if defined(BUTTON_DFU_PROBE_USB) && BUTTON_DFU_PROBE_USB == 1
  // An explicit transport request or double reset already selected DFU; only
  // a physical single-button request needs hold qualification.
  if (!dfu_start) {
    uint32_t waited = 0;
    while (button_pressed(BUTTON_DFU)) {
      if (waited >= BUTTON_DFU_DELAY_MS) {
        dfu_button_pressed = true;
        break;
      }
      NRFX_DELAY_MS(10);
      waited += 10;
    }
  }
  #else
  for (uint16_t waited = 0; waited < BUTTON_DFU_DELAY_MS; waited += 10) {
    if (!button_pressed(BUTTON_DFU)) {
      break;
    }
    NRFX_DELAY_MS(10);
  }
  #endif
#endif

  // DFU button pressed
#if defined(BUTTON_DFU)
#if defined(BUTTON_DFU_PROBE_USB) && BUTTON_DFU_PROBE_USB == 1
    // Keep an uninterrupted qualified hold latched through transport selection.
    // Boards without a hold delay take one physical snapshot instead.
    #if !defined(BUTTON_DFU_DELAY_MS)
  dfu_button_pressed = !dfu_start && button_pressed(BUTTON_DFU);
    #endif
    #if defined(BUTTON_DFU_SKIP_HOLD) && BUTTON_DFU_SKIP_HOLD == 1
  if (dfu_skip && !dfu_button_pressed) {
    return;
  }
    #endif
  dfu_start = dfu_start || dfu_button_pressed;
#else
  dfu_start = dfu_start || button_pressed(BUTTON_DFU);
#endif
#endif

  // DFU + FRESET are pressed --> OTA
#if defined(BUTTON_DFU) && defined(BUTTON_DFU_OTA)
  _ota_dfu = _ota_dfu || (!ble_usb && button_pressed(BUTTON_DFU) && button_pressed(BUTTON_DFU_OTA));
#endif

#if defined(MOTA_GP37_BUTTON_BLE)
  // A held Tower or GAT562 DFU button requests BLE. Capture the gesture
  // before automatic recovery can turn an idle reset into a DFU session.
  bool const resident_ble = explicit_ble || (dfu_start && !double_reset && !serial_only_dfu && !uf2_dfu);
#elif defined(MOTA_GP37) && !defined(MOTA_GP37_LOCAL_PACK)
  bool const resident_ble = explicit_ble;
#endif

  bool const just_start_app = valid_app && !dfu_start && reset_word == DFU_DBL_RESET_APP;
  bool const app_single_tap = APP_ASKS_FOR_SINGLE_TAP_RESET();

#if defined(MOTA_HAS_RESTORE_RECORD)
  // Manual transport requests, buttons and reset taps take precedence.
  // A pending rollback supersedes only the automatic DFU fallback.
  bool const rollback_first = !copy_needs_recovery && !dfu_start && !(reason_reset_pin && app_single_tap) &&
                              ota_rollback_pending();
#else
  bool const rollback_first = false;
#endif
  // Capture observed entry conditions before the automatic transport and
  // recovery policies change dfu_start. No additional button sampling.
  dfu_boot_context[1] = (uint8_t)double_reset |
                        ((uint8_t)(dfu_start && !double_reset && !explicit_ble &&
                                   !serial_only_dfu && !uf2_dfu) << 1) |
                        ((uint8_t)explicit_ble << 2) | ((uint8_t)serial_only_dfu << 3) |
                        ((uint8_t)uf2_dfu << 4) | ((uint8_t)copy_needs_recovery << 5) |
                        ((uint8_t)!valid_app << 6) |
                        ((uint8_t)(!just_start_app && app_single_tap) << 7);
  // An already armed trial rollback always gets first chance to recover.
  if (!rollback_first && dfu_boot_loop) dfu_start = true;
  if (!rollback_first && !just_start_app && app_single_tap) {
    dfu_start = 1;
  }

#ifdef DEFAULT_TO_OTA_DFU
  // Default to OTA DFU mode, instead of Serial DFU mode, if there is no app present,
  // because otherwise, if there is no application, it will restart in Serial DFU mode,
  // making it IMPOSSIBLE to recover devices in the field if there are no user
  // accessible USB ports
  if ((!valid_app || dfu_start) && !serial_only_dfu && !uf2_dfu) {
    _ota_dfu = 1;
  }
#endif

  const bool wired_locked = mesh_usb_locked(MESH_USB_LOCK_FS);

  // App mode: Double Reset detection or DFU startup for nrf52832
  if (rollback_first || !(just_start_app || dfu_start)) { // Allow double reset even when no app.
#ifdef NRF52832_XXAA
    /* Even DFU is not active, we still force an 1000 ms dfu serial mode when startup
     * to support auto programming from Arduino IDE
     * Note: Double Reset WONT work with nrf52832 since all its SRAM got cleared with GPIO reset. */
    if (!wired_locked) {
      bootloader_dfu_start(false, DFU_SERIAL_STARTUP_INTERVAL, false);
      if (bootloader_must_reset_to_self()) {
        return;
      }
    }
#else
    // Note: RESETREAS is not clear by bootloader, it should be cleared by application upon init()
    if (reason_reset_pin) {
      // Keep accepting the second press through the normal 500 ms window.
      if (reset_word != DFU_DBL_RESET_MIXED && reset_word != DFU_DBL_RESET_FRESH)
        *dbl_reset_mem = DFU_DBL_RESET_MAGIC;
      NRFX_DELAY_MS(DFU_DBL_RESET_DELAY);
    }
#endif
  }

  if (rollback_first) {
    (*dbl_reset_mem) = 0;
    return;
  }

  if (app_single_tap) {
    (*dbl_reset_mem) = DFU_DBL_RESET_APP;
  } else {
    (*dbl_reset_mem) = 0;
  }

  // With no application and no explicitly requested transport, briefly offer
  // USB first. If an active host does not enumerate us, fall back to BLE OTA.
  // Double reset overrides the default transport, never an explicit request.
  const bool reset_probe = (double_reset || dfu_boot_loop) && !explicit_ble && !serial_only_dfu && !uf2_dfu;
  if (reset_probe) _ota_dfu = false;
  bool probe_usb = reset_probe || ble_usb || (!valid_app && !_ota_dfu && !serial_only_dfu && !uf2_dfu);

  if ((dfu_start || !valid_app) && !serial_only_dfu && !uf2_dfu && !double_reset && !probe_usb) {
    _ota_dfu = true; // set default to OTA only when no explicit UF2/serial/dbl-reset
  }

#if defined(BUTTON_DFU_PROBE_USB) && BUTTON_DFU_PROBE_USB == 1 && defined(BUTTON_DFU)
  // X1's documented held-button + USB entry must reach UF2/CDC. Use the existing
  // serviced USB probe rather than a one-shot cold VBUS sample, then fall back
  // to BLE when no host arrives. Explicit application transport requests win.
  dfu_single_button_route_t const button_route = dfu_entry_single_button_route(
    explicit_ble, serial_only_dfu || uf2_dfu, double_reset, dfu_button_pressed);
  bool const single_button_probe = button_route == DFU_SINGLE_BUTTON_USB_PROBE;
  if (button_route == DFU_SINGLE_BUTTON_USB_PROBE) {
    _ota_dfu = false;
    probe_usb = true;
  } else if (button_route == DFU_SINGLE_BUTTON_USB) {
    _ota_dfu = false;
  } else if (button_route == DFU_SINGLE_BUTTON_BLE) {
    _ota_dfu = true;
  }
#else
  bool const single_button_probe = false;
#endif

#ifdef OTAFIX_SWD_ONLY
  // No native USB route. A missing stack needs wired SWD recovery if
  // the verified receiver cannot run. Never initialize BLE without S140.
  if (dfu_start || !valid_app) {
    probe_usb = false;
    if (!ota_resident_has_s140()) {
      if (valid_app) return;
      for (;;) __WFE();
    }
    _ota_dfu = true;
  }
#endif

  // Enter DFU mode accordingly to input
  if (dfu_start || !valid_app) {
#if defined(MOTA_GP37_LOCAL_PACK)
    // Keep the normal USB probe, button and Bluetooth fallback policy with
    // verified S140. Never call the SoftDevice while parked or damaged.
    if (!ota_resident_has_s140()) {
      if (wired_locked) {
        for (;;) __WFE();
      }
      probe_usb = false;
      _ota_dfu = false;
    }
#elif defined(MOTA_GP37)
    // No automatic BLE fallback. GP37 permits only explicit Bluetooth DFU
    // and only after the entire resident matched this loader's S140 pin.
    probe_usb = false;
    _ota_dfu = ota_resident_ble_allowed(resident_ble);
    if (!_ota_dfu && (explicit_ble || wired_locked)) {
      NRF_POWER->GPREGRET = 0;
      if (valid_app) return;
      if (wired_locked) {
        for (;;) __WFE();
      }
    }
#elif defined(MOTA_PREAPP_PAGES)
    // No BLE stack is present. Keep wired policy authoritative and wait for
    // a host in USB mode instead of falling back to a reset loop.
    _ota_dfu = false;
    probe_usb = false;
#endif
    if (wired_locked) {
      _ota_dfu = true;
      probe_usb = false;
    }
    if (!_ota_dfu) {
      // A buttonless handoff can leave the SoftDevice enabled even when a
      // later recovery decision selects USB. Direct NVMC access from the
      // CDC/UF2 transports would then raise a bus fault on the first flash
      // write. USB owns no SoftDevice resources, so make that boundary
      // explicit before initializing TinyUSB.
      disable_softdevice();
      _sd_inited = false;
    }

    if (probe_usb) {
      led_state(STATE_USB_UNMOUNTED);
      usb_init(false);

      if (!usb_wait_for_mount(DFU_USB_ENUMERATION_TIMEOUT_MS, user_switch || double_reset || single_button_probe)) {
        usb_teardown();
        _ota_dfu = true;
      }
    }

    if (_ota_dfu) {
#ifdef DUAL_BLE_DFU
      // Manual Bluetooth entry defaults to Legacy for Nordic's phone app.
      // Keep both services available during recovery without a working CLI.
      if (valid_app && !explicit_ble) dfu_legacy_only = true;
#endif
      ble_watchdog_arm(valid_app);
#ifdef DFU_HAS_DISPLAY
      if (board_display_init()) {
        screen_draw_ble();
      }
#endif
      led_state(STATE_BLE_DISCONNECTED);
#if defined(NRF_USBD) && !defined(OTAFIX_SWD_ONLY)
      // After manual recovery a later USB cable may claim an idle radio.
      // A phone that requested OTA still gets first chance to connect.
      if (!wired_locked) usb_wait_watch_insert(probe_usb, valid_app && !reset_probe, ble_reconnecting);
#endif
#if defined(MOTA_GP37) && !defined(MOTA_GP37_LOCAL_PACK)
      if (!ota_resident_ble_allowed(resident_ble)) otafix_system_reset();
#else
      if (!is_sd_existed()) {
        otafix_system_reset();
      }
#endif
      if (!_sd_inited) mbr_init_sd();
      _sd_inited = true;
      ble_stack_init();
    } else if (!probe_usb) {
      led_state(STATE_USB_UNMOUNTED);
      usb_init(serial_only_dfu);
    }

#if defined(BUTTON_DFU) && (defined(DISPLAY_PIN_SCK) || defined(DFU_MUZI_SH1107))
    if (_ota_dfu) ble_session = in_ble;
#endif
    // Initiate an update of the firmware.
    uint32_t result;
    if (!wired_locked && (app_single_tap || uf2_dfu || serial_only_dfu) && !single_button_probe && !ble_usb) {
      // Explicit 0x4E/0x57 entry gets the complete host-enumeration window;
      // MakeCode-style single-tap entry intentionally remains brief.
      uint32_t const timeout_ms = dfu_buttonless_timeout_ms(serial_only_dfu, uf2_dfu);
      result = bootloader_dfu_start(_ota_dfu, timeout_ms, true);
    } else {
      // USB probes already waited for a host. If VBUS is then removed, an idle
      // session can exit so the next boot can offer Bluetooth recovery.
      result = bootloader_dfu_start(_ota_dfu, 0, probe_usb);
    }

#if defined(BUTTON_DFU) && (defined(DISPLAY_PIN_SCK) || defined(DFU_MUZI_SH1107))
    ble_session = 0;
#endif
    if (_ota_dfu) {
      if (result != NRF_SUCCESS) {
        otafix_system_reset();
      }
      disable_softdevice();
    }
    usb_teardown(); // allow booting to app after OTA even if USB is connected
#ifdef DFU_STAGED_BOOTLOADER
    if (result == NRF_SUCCESS && (dfu_staged_bootloader_ready()
#ifdef SECURE_DFU_BOOTLOADER
                                  || secure_dfu_ble_bootloader_ready()
#endif
                                  )) {
      bootloader_copy_staged(dfu_base_address);
      otafix_system_reset(); // MBR refused the copy. Recheck the installed app.
    }
#endif
  }
}

//--------------------------------------------------------------------+
// BLE
//--------------------------------------------------------------------+

#ifdef NRF_USBD
void dfu_poll_usb_hotplug(void) {
  // The cable is retained across link loss. A connected phone still owns
  // the transport until its 60-second reconnect window has elapsed.
  if (!usb_wait_inserted() || !dfu_transport_ble_release_for_usb()) return;
  board_dfu_keep_error();
  // Start the normal bounded USB probe from a clean reset. Only a configured
  // host keeps USB recovery active. Power alone falls back to BLE.
  disable_softdevice();
  NRF_POWER->GPREGRET = DFU_MAGIC_OTA_USB | dfu_ble_watchdog_bit(NRF_POWER->GPREGRET);
  otafix_system_reset();
}
#endif

// Initializes the SoftDevice by following SD specs section
// "Master Boot Record and SoftDevice initializaton procedure"
static uint32_t ble_stack_init(void) {
  // Forward vector table to bootloader address so that we can handle BLE events
  APP_ERROR_CHECK(sd_softdevice_vector_table_base_set(BOOTLOADER_REGION_START));

  // Enable Softdevice, Use Internal OSC to compatible with all boards
  nrf_clock_lf_cfg_t clock_cfg = {
      .source       = NRF_CLOCK_LF_SRC_RC,
      .rc_ctiv      = 16,
      .rc_temp_ctiv = 2,
      .accuracy     = NRF_CLOCK_LF_ACCURACY_250_PPM
  };
  #ifdef ANT_LICENSE_KEY
    APP_ERROR_CHECK(sd_softdevice_enable(&clock_cfg, app_error_fault_handler, ANT_LICENSE_KEY));
  #else
    APP_ERROR_CHECK(sd_softdevice_enable(&clock_cfg, app_error_fault_handler));
  #endif
#ifdef NRF52840_XXAA
  power_via_sd = true;
  APP_ERROR_CHECK(sd_power_pof_threshold_set(NRF_POWER_THRESHOLD_V18));
  APP_ERROR_CHECK(sd_power_pof_enable(1));
#endif
  APP_ERROR_CHECK(sd_nvic_EnableIRQ(SD_EVT_IRQn));

  /*------------- Configure BLE params  -------------*/
  extern uint32_t __data_start__[]; // defined in linker
  uint32_t ram_start = (uint32_t) __data_start__;

  ble_cfg_t blecfg;

#ifdef DUAL_BLE_DFU
  // Both DFU services have their own packet value, control point and CCCD.
  // Keep the double-reset word and retained bond record above SoftDevice RAM.
  ram_start = DFU_DBL_RESET_MEM;
  varclr(&blecfg);
  blecfg.gatts_cfg.attr_tab_size.attr_tab_size = 2048;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_GATTS_CFG_ATTR_TAB_SIZE, &blecfg, ram_start));
#endif

  // Configure the maximum number of connections.
  varclr(&blecfg);
  blecfg.gap_cfg.role_count_cfg.adv_set_count = 1;
  blecfg.gap_cfg.role_count_cfg.periph_role_count = 1;
#if !defined(S113)
  blecfg.gap_cfg.role_count_cfg.central_role_count = 0;
  blecfg.gap_cfg.role_count_cfg.central_sec_count = 0;
#endif
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_GAP_CFG_ROLE_COUNT, &blecfg, ram_start));

  // NRF_DFU_BLE_REQUIRES_BONDS
  varclr(&blecfg);
  blecfg.gatts_cfg.service_changed.service_changed = 1;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_GATTS_CFG_SERVICE_CHANGED, &blecfg, ram_start));

  // ATT MTU
  varclr(&blecfg);
  blecfg.conn_cfg.conn_cfg_tag = BLE_CONN_CFG_HIGH_BANDWIDTH;
  blecfg.conn_cfg.params.gatt_conn_cfg.att_mtu = BLEGATT_ATT_MTU_MAX;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_CONN_CFG_GATT, &blecfg, ram_start));

  // Event Length + HVN queue + WRITE CMD queue setting affecting bandwidth
  varclr(&blecfg);
  blecfg.conn_cfg.conn_cfg_tag = BLE_CONN_CFG_HIGH_BANDWIDTH;
  blecfg.conn_cfg.params.gap_conn_cfg.conn_count = 1;
  blecfg.conn_cfg.params.gap_conn_cfg.event_length = BLEGAP_EVENT_LENGTH;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_CONN_CFG_GAP, &blecfg, ram_start));

  // HVN queue size
  varclr(&blecfg);
  blecfg.conn_cfg.conn_cfg_tag = BLE_CONN_CFG_HIGH_BANDWIDTH;
  blecfg.conn_cfg.params.gatts_conn_cfg.hvn_tx_queue_size = BLEGATTS_HVN_QSIZE;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_CONN_CFG_GATTS, &blecfg, ram_start));

  // WRITE COMMAND queue size
  varclr(&blecfg);
  blecfg.conn_cfg.conn_cfg_tag = BLE_CONN_CFG_HIGH_BANDWIDTH;
  blecfg.conn_cfg.params.gattc_conn_cfg.write_cmd_tx_queue_size = BLEGATTC_WRCMD_QSIZE;
  APP_ERROR_CHECK(sd_ble_cfg_set(BLE_CONN_CFG_GATTC, &blecfg, ram_start));

  // Enable BLE stack.
  // Note: Interrupt state (enabled, forwarding) is not work properly if not enable ble
  APP_ERROR_CHECK(sd_ble_enable(&ram_start));

#if BLEGATT_ATT_MTU_MAX > 23 || defined(GPIO_PA_PIN) || defined(GPIO_LNA_PIN)
  ble_opt_t  opt;
#endif

#if BLEGATT_ATT_MTU_MAX > 23
  varclr(&opt);
  opt.common_opt.conn_evt_ext.enable = 1; // enable Data Length Extension
  sd_ble_opt_set(BLE_COMMON_OPT_CONN_EVT_EXT, &opt);
#endif

#if defined(GPIO_PA_LNA_MODE_PIN)
  // Set PA / LNA Mode Pin: Low for Normal operation
  nrf_gpio_cfg_output(GPIO_PA_LNA_MODE_PIN);
  nrf_gpio_pin_clear(GPIO_PA_LNA_MODE_PIN);
#endif

#if defined(GPIO_PA_LNA_SELECT_PIN)
  // Set PA / LNA Select Pin: low for u.FL
  nrf_gpio_cfg_output(GPIO_PA_LNA_SELECT_PIN);
  nrf_gpio_pin_clear(GPIO_PA_LNA_SELECT_PIN);
#endif

  // Configure SoftDevice PA / LNA assist if required
#if defined(GPIO_PA_PIN) || defined(GPIO_LNA_PIN)

  static const uint32_t gpio_toggle_ch = 0;
  static const uint32_t ppi_set_ch = 0;
  static const uint32_t ppi_clr_ch = 1;

  varclr(&opt);

  // Common PA / LNA config
  // GPIOTE channel
  opt.common_opt.pa_lna.gpiote_ch_id = gpio_toggle_ch;
  // PPI channel for pin learing
  opt.common_opt.pa_lna.ppi_ch_id_clr = ppi_clr_ch;
  // PPI channel for pin setting
  opt.common_opt.pa_lna.ppi_ch_id_set = ppi_set_ch;

# if defined(GPIO_PA_PIN)
  // -- PA config --
  // Set the pin to be active high
  opt.common_opt.pa_lna.pa_cfg.active_high = GPIO_PA_PIN_ACTIVE_STATE;
  // Enable toggling
  opt.common_opt.pa_lna.pa_cfg.enable = 1;
  // The GPIO pin to toggle
  opt.common_opt.pa_lna.pa_cfg.gpio_pin = GPIO_PA_PIN;
# endif

# if defined(GPIO_LNA_PIN)
  // -- LNA config --
  // Set the pin to be active high
  opt.common_opt.pa_lna.lna_cfg.active_high = GPIO_LNA_PIN_ACTIVE_STATE;
  // Enable toggling
  opt.common_opt.pa_lna.lna_cfg.enable = 1;

  // The GPIO pin to toggle
  opt.common_opt.pa_lna.lna_cfg.gpio_pin = GPIO_LNA_PIN;
  sd_ble_opt_set(BLE_COMMON_OPT_PA_LNA, &opt);
# endif

  // Set TX power for scan responses
  sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_SCAN_INIT, 0, RADIO_TXPOWER_TXPOWER_Neg8dBm);

  // Set TX power for advertisements
  sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_ADV, 0, RADIO_TXPOWER_TXPOWER_Neg8dBm);
  // (Tx power setting for connections inherit the scan or advertising power setting)

#endif

  return NRF_SUCCESS;
}

/*------------------------------------------------------------------*/
/* SoftDevice Event handler
 *------------------------------------------------------------------*/
extern void ble_evt_dispatch(ble_evt_t *p_ble_evt);

// Process BLE event from SD
uint32_t proc_ble(void) {
  __ALIGN(4) uint8_t ev_buf[BLE_EVT_LEN_MAX(BLEGATT_ATT_MTU_MAX)];
  uint16_t ev_len = BLE_EVT_LEN_MAX(BLEGATT_ATT_MTU_MAX);

  // Init header
  ble_evt_t* evt = (ble_evt_t*) ev_buf;
  evt->header.evt_id = BLE_EVT_INVALID;

  // Get BLE Event
  uint32_t err = sd_ble_evt_get(ev_buf, &ev_len);

  // Handle valid event, ignore error
  if (NRF_SUCCESS == err) {
    switch (evt->header.evt_id) {
      case BLE_GAP_EVT_CONNECTED: {
        // Try to enable 2M phy,if phone allows it
        ble_gap_phys_t const phys =
        {
          .rx_phys = BLE_GAP_PHY_AUTO,
          .tx_phys = BLE_GAP_PHY_AUTO,
        };
        sd_ble_gap_phy_update(evt->evt.gap_evt.conn_handle, &phys);

        _ota_connected = true;

        // Remember someone connected to BLE
        _ota_was_connected = true;
        led_state(STATE_BLE_CONNECTED);
        break;
      }

      case BLE_GAP_EVT_DISCONNECTED:
        _ota_connected = false;
#ifdef NRF_USBD
        usb_wait_ble_disconnected();
#endif
        led_state(STATE_BLE_DISCONNECTED);
        break;

      default:
        break;
    }

    // from dfu_transport_ble
    ble_evt_dispatch(evt);
  }

  return err;
}

// process SOC event from SD
uint32_t proc_soc(void) {
  uint32_t const flash_progress = pstorage_progress_get();
  uint32_t soc_evt = 0;
  uint32_t err = sd_evt_get(&soc_evt);

  if (NRF_SUCCESS == err) {
#ifdef NRF52840_XXAA
    if (soc_evt == NRF_EVT_POWER_FAILURE_WARNING) power_warning = true;
#endif
    pstorage_sys_event_handler(soc_evt);

#ifdef NRF_USBD
    /*------------- usb power event handler -------------*/
    int32_t usbevt = (soc_evt == NRF_EVT_POWER_USB_DETECTED) ? NRFX_POWER_USB_EVT_DETECTED :
                     (soc_evt == NRF_EVT_POWER_USB_POWER_READY) ? NRFX_POWER_USB_EVT_READY :
                     (soc_evt == NRF_EVT_POWER_USB_REMOVED) ? NRFX_POWER_USB_EVT_REMOVED : -1;

    if (usbevt >= 0 && usb_transport_active()) {
      tusb_hal_nrf_power_event((uint32_t)usbevt);
    }
#endif
  }

  // Settings-save callers poll SOC events without dispatching BLE/scheduler
  // callbacks. Keep deferred flash retries progressing in that restricted loop.
  pstorage_process();
  if (pstorage_progress_get() != flash_progress) {
    // Keep inherited watchdogs alive during bounded settings retries, but
    // never mask an indefinitely stalled flash request by feeding on polls.
    otafix_watchdog_feed();
    board_watchdog_feed();
  }
  return err;
}

void proc_sd_task(void* evt_data, uint16_t evt_size) {
  (void) evt_data;
  (void) evt_size;

  // Latch queued power warnings before a BLE packet can start an erase.
  while ((NRF_ERROR_NOT_FOUND != proc_soc()) || (NRF_ERROR_NOT_FOUND != proc_ble())) {
    // nothing
  }
}

void SD_EVT_IRQHandler(void) {
  // Use App Scheduler to defer handling code in non-isr context
  app_sched_event_put(NULL, 0, proc_sd_task);
}

//--------------------------------------------------------------------+
// Error Handler
//--------------------------------------------------------------------+
void app_error_fault_handler(uint32_t id, uint32_t pc, uint32_t info) {
#ifdef NRF_USBD
  TU_BREAKPOINT();
#else
  volatile uint32_t *ARM_CM_DHCSR = ((volatile uint32_t *)0xE000EDF0UL); /* Cortex M CoreDebug->DHCSR */
  if ((*ARM_CM_DHCSR) & 1UL) {
    __asm("BKPT #0\n");                                                  /* Only halt mcu if debugger is attached */
  }
#endif
  otafix_system_reset();
}

void assert_nrf_callback(uint16_t line_num, const uint8_t *p_file_name) {
  app_error_fault_handler(0xDEADBEEF, 0, 0);
}


//--------------------------------------------------------------------+
// RTT printf retarget for Debug
//--------------------------------------------------------------------+
#ifdef CFG_DEBUG
#include "SEGGER_RTT.h"

__attribute__ ((used)) int _write (int fhdl, const void *buf, size_t count) {
  (void) fhdl;
  SEGGER_RTT_Write(0, (char*) buf, (int) count);
  return count;
}

#endif
