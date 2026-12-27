/* Copyright (c) 2013 Nordic Semiconductor. All Rights Reserved.
 *
 * The information contained herein is property of Nordic Semiconductor ASA.
 * Terms and conditions of usage are described in detail in NORDIC
 * SEMICONDUCTOR STANDARD SOFTWARE LICENSE AGREEMENT.
 *
 * Licensees are granted free, non-transferable use of the information. NO
 * WARRANTY of ANY KIND is provided. This heading must NOT be removed from
 * the file.
 *
 */

#include "sdk_common.h"
#include "bootloader.h"
#include "bootloader_types.h"
#include "bootloader_util.h"
#include "bootloader_settings.h"
#include "dfu.h"
#include "dfu_transport.h"
#include "nrf.h"
#include "app_error.h"
#include "nrf_sdm.h"
#include "nrf_soc.h"
#include "nrf_mbr.h"
#include "nordic_common.h"
#include "crc16.h"
#include "pstorage.h"
#include "app_scheduler.h"
#include "bootloader_settings_guard.h"
#if defined(NRF52840_XXAA) && defined(MOTA_BOOTLOADER_VERSION)
#include "bootloader_tail.h"
#define MCTAIL_SEAL ((volatile uint32_t *)(BOOTLOADER_SETTINGS_ADDRESS + MCTAIL_SEAL_OFFSET))
#endif
#include "flash_nrf5x.h"

#include <stddef.h>
#include <string.h>

#include "nrfx.h"
#include "watchdog.h"
#include "app_timer.h"

#include "boards.h"
#include "dfu_timeout.h"
#include "usb/dfu_write_owner.h"
#include "dfu_entry.h"
#include "dfu_utility.h"
#include "dfu_recovery.h"
#include "dfu_power.h"
#include "ota_delta.h"
#include "ota_layout.h"
#include "serial_dfu_control.h"

#ifdef NRF_USBD
#include "usb_wait.h"
#include "tusb.h"
#if CFG_TUD_MSC
#include "usb/uf2/uf2.h"
#endif
#endif
#ifdef DUAL_BLE_DFU
#include "secure_dfu_ble.h"
#endif

/**@brief Enumeration for specifying current bootloader status.
 */
typedef enum
{
    BOOTLOADER_UPDATING,                                /**< Bootloader status for indicating that an update is in progress. */
    BOOTLOADER_SETTINGS_SAVING,                         /**< Bootloader status for indicating that saving of bootloader settings is in progress. */
    BOOTLOADER_COMPLETE,                                /**< Bootloader status for indicating that all operations for the update procedure has completed and it is safe to reset the system. */
    BOOTLOADER_TIMEOUT,                                 /**< Bootloader status field for indicating that a timeout has occured and current update process should be aborted. */
    BOOTLOADER_SYS_RESET,                               /**< Bootloader status field for indicating that a reset has been requested and current update process should be aborted. */
    BOOTLOADER_RESET_TO_SELF,                           /**< Bootloader status field for indicating that a reset has been requested and current update process should be aborted and the bootloader must be reentered. */
    BOOTLOADER_APP_COMPLETE,                            /**< Application activation and settings commit are complete. */
    BOOTLOADER_IDLE_RESET,                              /**< A timed or manual reset can discard an abandoned transfer. */
    BOOTLOADER_APP_SETTINGS_SAVING,                     /**< Application settings are awaiting their final commit. */
} bootloader_status_t;

static pstorage_handle_t        m_bootsettings_handle;  /**< Pstorage handle to use for registration and identifying the bootloader module on subsequent calls to the pstorage module for load and store of bootloader setting in flash. */
static bootloader_status_t      m_update_status;        /**< Current update status for the bootloader module to ensure correct behaviour when updating settings and when update completes. */
static bool m_cancel_timeout_on_usb; /**< If set the timeout is cancelled when USB is enumerated. Otherwise, the timeout is only cancelled when DFU update is started. */
static bool m_usb_was_mounted; /**< Tracks whether the USB DFU session was ever enumerated so we can exit when cable is later removed. */
static bool m_startup_dfu_has_activity; /**< Tracks whether any valid serial or UF2 update traffic has started. */
static uint8_t m_settings_store_pending; /**< Transactional settings fragments awaiting completion. */
static uint32_t m_last_dfu_activity_ms;
#ifdef DUALBANK_FW
// The sealed record contains the final image CRC and size. Its erase also
// arms this separate word. A single program commits a verified active copy,
// without ever erasing the sole record needed to resume a torn activation.
#define APP_COPY_DONE_ADDR (BOOTLOADER_SETTINGS_ADDRESS + sizeof(bootloader_settings_t))
static bool app_copy_pending(bootloader_settings_t const *settings) {
  return settings->bank_1 == BANK_VALID_APP && !bootloader_settings_is_legacy(settings) &&
         *(volatile uint32_t *)APP_COPY_DONE_ADDR != 0;
}
#endif

APP_TIMER_DEF( _dfu_startup_timer );

static void bootloader_ble_recovery_hint(bool retain) {
  if (is_ota()) {
    uint32_t magic;
    uint32_t err_code = sd_power_gpregret_get(0, &magic);
    if (err_code == NRF_SUCCESS && magic == (retain ? 0 : DFU_MAGIC_OTA_RESET)) {
      err_code = retain ? sd_power_gpregret_set(0, DFU_MAGIC_OTA_RESET)
                        : sd_power_gpregret_clr(0, DFU_MAGIC_OTA_RESET);
    }
    APP_ERROR_CHECK(err_code);
  }
}

static void bootloader_timeout_startup_dfu(void)
{
    if (!m_startup_dfu_has_activity)
    {
        dfu_update_status_t update_status;
        update_status.status_code = DFU_TIMEOUT;

        bootloader_dfu_update_process(&update_status);
    }
}

void bootloader_dfu_activity_mark(void)
{
    m_startup_dfu_has_activity = true;
    m_last_dfu_activity_ms = board_millis();
}

void bootloader_mark_usb_mounted(void)
{
    m_usb_was_mounted = true;
    m_last_dfu_activity_ms = board_millis();
}

static bool dfu_storage_idle(void) {
  if (m_update_status != BOOTLOADER_UPDATING || dfu_serial_write_active() ||
      !dfu_bank_is_idle() || pstorage_write_pending()) return false;
#if defined(CFG_TUD_MSC) && CFG_TUD_MSC
  if (uf2_write_session_busy()) return false;
#endif
  return true;
}

bool bootloader_dfu_can_cancel(void) {
  // Only the BLE receiver may release its own RAM session.
  return dfu_storage_idle() && bootloader_app_is_valid();
}

static bool bootloader_dfu_control_idle(void) {
  if (!dfu_storage_idle()) return false;
#ifdef DUAL_BLE_DFU
  if (secure_dfu_ble_has_session()) return false;
#endif
  return true;
}

static void bootloader_dfu_leave(void) {
  dfu_update_status_t const exit_status = {.status_code = DFU_TIMEOUT};
  bootloader_dfu_update_process(&exit_status);
}

uint8_t const *bootloader_dfu_capability_reply(void) {
  enum { flags = 0x40u | SERIAL_DFU_CAN_BOOT_CURRENT
#ifdef MOTA_DUAL_BOOT_ENABLED
      | SERIAL_DFU_CAN_BOOT_SLOTS
#if (defined(BUTTON_DFU) || defined(BUTTON_DFU_OTA)) && !defined(DFU_BUTTON_UNCONNECTED)
      | SERIAL_DFU_CAN_QUAD_TAP
#endif
#endif
  };
  // The SLIP encoder may retain this buffer while the serial endpoint drains.
  static const uint8_t reply[] = { flags, 13u, 0, (uint8_t)-(flags + 13u) };
  return bootloader_dfu_control_idle() ? reply : NULL;
}

void bootloader_dfu_request_current(void) {
  if (bootloader_dfu_control_idle() && bootloader_app_is_valid()) bootloader_dfu_leave();
}

#ifdef MOTA_DUAL_BOOT_ENABLED
static uint8_t m_requested_slot;
uint8_t bootloader_dfu_requested_slot(void) { return m_requested_slot; }
bool bootloader_dfu_request_slot(uint8_t slot) {
  if (slot > 1 || dfu_power_low() || !bootloader_dfu_control_idle() || !ota_slot_available(slot)) return false;
  m_requested_slot = slot + 1u;
  bootloader_dfu_leave();
  return true;
}
#endif

static bool dfu_target_available(uint8_t target) {
  if (target == 0) return bootloader_app_is_valid();
#ifdef MOTA_DUAL_BOOT_ENABLED
  return target <= 2 && !dfu_power_low() && ota_slot_available(target - 1u);
#else
  return false;
#endif
}

bool bootloader_dfu_can_start(uint8_t target) {
  return bootloader_dfu_control_idle() && dfu_target_available(target);
}

void bootloader_dfu_start_target(uint8_t target) {
  // The acknowledged target must still pass the full checks at dispatch.
  if (!target) bootloader_dfu_request_current();
#ifdef MOTA_DUAL_BOOT_ENABLED
  else if (target <= 2) bootloader_dfu_request_slot(target - 1u);
#endif
}

void bootloader_dfu_info(uint8_t *out) {
  uint8_t flags = DFU_LEGACY_BLE | DFU_SERIAL;
#ifdef DUAL_BLE_DFU
  flags |= DFU_SECURE_BLE;
#endif
#if defined(CFG_TUD_MSC) && CFG_TUD_MSC
  flags |= DFU_UF2;
#endif
#ifdef SIGNED_FW
  flags |= DFU_SIGNED;
#endif
  bool const idle = bootloader_dfu_control_idle();
  uint32_t capacity = 0;
  if (idle) {
    for (uint8_t i = 0; i < 3; ++i)
      if (dfu_target_available(i)) flags |= 1u << i;
    uint32_t const base = DFU_BANK_0_REGION_START;
    uint32_t const limit = bootloader_app_write_limit(base);
#ifdef DUALBANK_FW
    if (limit > DFU_BANK_1_REGION_START) capacity = limit - DFU_BANK_1_REGION_START;
    if (capacity > DFU_IMAGE_MAX_SIZE_BANKED) capacity = DFU_IMAGE_MAX_SIZE_BANKED;
#else
    if (limit > base) capacity = limit - base;
#endif
  }
#ifdef MOTA_BOOTLOADER_VERSION
  const uint32_t version = MOTA_BOOTLOADER_VERSION;
#else
  const uint32_t version = 0;
#endif
  out[0] = 1;
  out[1] = flags;
  out[2] = (idle ? DFU_IDLE : 0) | (dfu_boot_loop ? DFU_BOOT_LOOP : 0) |
           (dfu_power_low() ? DFU_LOW_POWER : 0);
  out[3] = 0;
  memcpy(out + 4, &capacity, 4);
  memcpy(out + 8, &version, 4);
}

void bootloader_dfu_profile(uint8_t *out) {
  uint8_t storage = 0;
#ifdef MOTA_INTERNAL_BOOTLOADER_UPDATE
  storage |= 1;
#endif
#ifdef MOTA_QSPI_FLASH
  storage |= 2;
#endif
#ifdef MOTA_SD_CARD
  storage |= 4;
#endif
#ifdef MOTA_RAK_AUTO_STORE
  storage |= 8;
#endif
#ifdef MOTA_TRACKER_SLOT
  storage |= 16;
#endif
#ifdef MOTA_DUAL_BOOT_ENABLED
  storage |= 32;
#endif
#ifdef DUALBANK_FW
  storage |= 64;
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  storage |= 128;
#endif
#if defined(MOTA_GP37)
  const uint16_t fwid = ota_resident_has_s140() ? SD_FWID_GET(MBR_SIZE) : 0;
#else
  const uint16_t fwid = SD_FWID_GET(MBR_SIZE);
#endif
#ifdef SECURE_DFU_HW_VERSION
  const uint32_t profile = SECURE_DFU_HW_VERSION;
#else
  const uint32_t profile = 0;
#endif
  const uint32_t result = dfu_result_read(&dfu_result);
  out[0] = 1;
  out[1] = storage;
  memcpy(out + 2, &fwid, 2);
  memcpy(out + 4, &profile, 4);
  out[8] = (result >> 8) & 15;
  out[9] = result;
  out[10] = (result >> 12) & 15;
  // Bit 0 is set only by the Secure BLE receiver, after a reconnect.
  // A temporary bridge can be installed on different physical hardware.
  out[11] = 0;
#if defined(RECOVERY_ALLOW_ALL_BOARDS) && RECOVERY_ALLOW_ALL_BOARDS
  out[11] |= 2;
#endif
}

void bootloader_dfu_exit_if_idle(void) {
  if (!bootloader_dfu_control_idle()) return;
  if (bootloader_app_is_valid()) {
    bootloader_dfu_leave();
  } else {
#if defined(MOTA_GP37) && !defined(MOTA_GP37_LOCAL_PACK)
    // Ejecting an empty USB disk is not a BLE request.
    NRF_POWER->GPREGRET = 0; // An invalid app defaults to USB.
#else
    // Eject of an idle disk without an app hands recovery back to Bluetooth.
    NRF_POWER->GPREGRET = dfu_ble_recovery_reset_magic(NRF_POWER->GPREGRET);
#endif
    m_update_status = BOOTLOADER_RESET_TO_SELF;
  }
}

static void bootloader_dfu_reset_if_quiet(bootloader_status_t reason) {
  if (m_update_status != BOOTLOADER_UPDATING || pstorage_write_pending()) {
    return;
  }
#if defined(CFG_TUD_MSC) && CFG_TUD_MSC
  if (uf2_write_pending()) {
    return;
  }
#endif
  // The protocol can retain a partially received object even when no flash
  // operation is active. An idle reset may discard that resumable state.
  m_update_status = reason;
}

/**@brief   Function for handling callbacks from pstorage module.
 *
 * @details Handles pstorage results for clear and storage operation. For detailed description of
 *          the parameters provided with the callback, please refer to \ref pstorage_ntf_cb_t.
 */
static void pstorage_callback_handler(pstorage_handle_t * p_handle,
                                      uint8_t             op_code,
                                      uint32_t            result,
                                      uint8_t           * p_data,
                                      uint32_t            data_len)
{
    APP_ERROR_CHECK(result);

    // If we are in BOOTLOADER_SETTINGS_SAVING state and we receive an PSTORAGE_STORE_OP_CODE
    // response then settings has been saved and update has completed.
    if (((m_update_status == BOOTLOADER_SETTINGS_SAVING) ||
         (m_update_status == BOOTLOADER_APP_SETTINGS_SAVING)) &&
        (op_code == PSTORAGE_STORE_OP_CODE) &&
        (m_settings_store_pending != 0) && (--m_settings_store_pending == 0))
    {
        // Keep recovery selected until the complete valid settings record exists.
        bootloader_ble_recovery_hint(false);
        m_update_status = m_update_status == BOOTLOADER_APP_SETTINGS_SAVING
                            ? BOOTLOADER_APP_COMPLETE : BOOTLOADER_COMPLETE;
    }
}

/* Terminate the forced DFU mode on startup if no packets is received
 * by put an terminal handler to scheduler
 */
static void dfu_startup_timer_handler(void * p_context)
{
#ifdef NRF_USBD
  // If host enumerated the device, keep waiting - m_usb_was_mounted was set
  // by tud_mount_cb() and the unplug path in wait_for_events() will handle exit.
  if (m_cancel_timeout_on_usb && m_usb_was_mounted)
  {
    return;
  }
#endif

  // nRF52832 forced DFU on startup
  // No update activity is received within timeout, exit DFU mode
  bootloader_timeout_startup_dfu();
}

/**@brief   Function for waiting for events.
 *
 * @details This function will place the chip in low power mode while waiting for events from
 *          the SoftDevice or other peripherals. When interrupted by an event, it will call the
 *          @ref app_sched_execute function to process the received event. This function will return
 *          when the final state of the firmware update is reached OR when a tear down is in
 *          progress.
 */
static void wait_for_events(void)
{
#if defined(BUTTON_DFU) || defined(BUTTON_DFU_OTA)
  dfu_reset_button_t button = {.sample = true, .pressed = true};
#endif
  for ( ;; )
  {
    // Wait in low power state for any events.
//    uint32_t err_code = sd_app_evt_wait();
//    APP_ERROR_CHECK(err_code);

    otafix_watchdog_feed();

    // Event received. Process it from the scheduler.
    app_sched_execute();

#ifdef NRF_USBD
    // skip if usb is not inited ( e.g OTA / finializing sd/bootloader )
    if ( tusb_inited() )
    {
      // Snapshot a prior-loop MSC busy retry before draining the real USB
      // event queue. A retry first created by this tud_task() pass waits until
      // the next pass, so bootloader staging performs at most one full-page
      // erase between complete USB servicing opportunities.
#if CFG_TUD_MSC && CFG_TUD_MSC_DEFERRED_WRITE_RETRY
      uint32_t msc_retry_generation = 0;
      bool const msc_retry_pending =
        tud_msc_write10_retry_snapshot(&msc_retry_generation);
#endif
      tud_task();
      tud_cdc_write_flush();
#if CFG_TUD_MSC && CFG_TUD_MSC_DEFERRED_WRITE_RETRY
      if (msc_retry_pending) tud_msc_write10_retry(msc_retry_generation);
#endif
#if CFG_TUD_MSC
      uf2_poll_app_completion();
#endif
    }

    // Exit startup DFU once USB was actually unplugged (VBUS gone), not on a
    // host-side re-enumeration or temporary unmount.
    if (m_usb_was_mounted && !(NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk)) {
      bootloader_dfu_reset_if_quiet(BOOTLOADER_IDLE_RESET);
    }
#endif

    uint32_t const now     = board_millis();
    uint32_t const elapsed = now - m_last_dfu_activity_ms;
    bool reset = elapsed >= DFU_IDLE_TIMEOUT_MS;
#if defined(BUTTON_DFU_OTA) || defined(BUTTON_DFU)
  #ifdef BUTTON_DFU_OTA
    bool const pressed = button_pressed(BUTTON_DFU_OTA);
  #else
    bool const pressed = button_pressed(BUTTON_DFU);
  #endif
  #if defined(MOTA_DUAL_BOOT_ENABLED) && !defined(DFU_BUTTON_UNCONNECTED)
    if (bootloader_dfu_control_idle()) {
      dfu_button_action_t action = dfu_button_poll(&button, now, pressed, true);
      if (action == DFU_BUTTON_BOOT_B) bootloader_dfu_request_slot(1);
      reset |= action == DFU_BUTTON_REBOOT;
    } else {
      // Require a fresh release after a transfer, even if the button was
      // already down when it ended. A paused transfer keeps owning its bank.
      button = (dfu_reset_button_t){.sample = true, .pressed = true};
    }
  #else
    reset |= dfu_button_poll(&button, now, pressed, false) == DFU_BUTTON_REBOOT && elapsed >= DFU_RESET_QUIET_MS;
  #endif
#endif
    // Legacy uploaders budget for a full erase before sending INIT.
    bool const serial_stalled = elapsed >= DFU_SERIAL_STALL_TIMEOUT_MS && !is_ota() && !dfu_bank_is_idle() &&
                                (elapsed >= DFU_SERIAL_INIT_TIMEOUT_MS || !dfu_bank_waiting_for_init());
    // A stalled central can still be sending link-layer keepalives. Drop only
    // the link, allowing ordinary Secure resume or a clean Legacy restart.
    if (elapsed >= DFU_BLE_STALL_TIMEOUT_MS && is_ota() && !reset &&
        m_update_status == BOOTLOADER_UPDATING && !pstorage_write_pending()) {
      dfu_transport_ble_maintain(now);
    }
    if (reset || serial_stalled) {
      bootloader_dfu_reset_if_quiet(serial_stalled ? BOOTLOADER_RESET_TO_SELF : BOOTLOADER_IDLE_RESET);
      if ((serial_stalled && m_update_status == BOOTLOADER_RESET_TO_SELF) ||
          (elapsed >= DFU_IDLE_TIMEOUT_MS && m_update_status == BOOTLOADER_IDLE_RESET)) {
        board_dfu_retry(DFU_UI_TIMEOUT);
      }
    }

#ifdef DFU_HAS_DISPLAY
    // Coalesce writes in the foreground, including the last one before exit.
    board_display_poll();
#endif
    if ((m_update_status == BOOTLOADER_COMPLETE) ||
        (m_update_status == BOOTLOADER_TIMEOUT) ||
        (m_update_status == BOOTLOADER_SYS_RESET) ||
        (m_update_status == BOOTLOADER_RESET_TO_SELF) ||
         ((m_update_status == BOOTLOADER_APP_COMPLETE
#ifdef SECURE_DFU_BOOTLOADER
           || secure_dfu_ble_bootloader_ready()
#endif
#ifdef DFU_STAGED_BOOTLOADER
           || dfu_staged_bootloader_ready()
#endif
           )
#ifdef DUAL_BLE_DFU
          && !secure_dfu_ble_waiting_for_receipt()
#endif
          ) ||
        (m_update_status == BOOTLOADER_IDLE_RESET))
    {
      // When update has completed or a timeout/reset occurred we will return.
      return;
    }
    // Retry from foreground only; the RTC timer must never invoke flash or
    // owner callbacks from interrupt context.
    pstorage_process();
#ifdef NRF_USBD
    if (m_update_status == BOOTLOADER_UPDATING) dfu_poll_usb_hotplug();
#endif
    // Pump receipts and deferred activation after BLE and storage events.
    dfu_transport_ble_poll();
  }
}


bool bootloader_app_is_valid(void)
{
  uint32_t const app_addr = DFU_BANK_0_REGION_START;
  uint32_t const sp_addr = *((uint32_t*)app_addr);
  uint32_t const reset_addr = *((uint32_t*)(app_addr + 4));

  enum { EMPTY_FLASH = 0xFFFFFFFFUL };

  uint32_t const ram_start = 0x20000000UL;
  uint32_t const ram_end = ram_start + (NRF_FICR->INFO.RAM << 10u);
  uint32_t const reset_code_addr = reset_addr & ~1UL;
  bool const vector_valid = sp_addr != EMPTY_FLASH && reset_addr != EMPTY_FLASH &&
    (sp_addr >= ram_start) && (sp_addr <= ram_end) && ((sp_addr & 7U) == 0) &&
    (reset_addr & 1U) && (reset_code_addr >= app_addr) &&
    (reset_code_addr < BOOTLOADER_REGION_START);

  if (!vector_valid)
  {
    return false;
  }

  bootloader_settings_t const * p_bootloader_settings;
  bootloader_util_settings_get(&p_bootloader_settings);

  // Primary path: a prior DFU flagged bank 0 as valid.
  if (p_bootloader_settings->bank_0 == BANK_VALID_APP)
  {
#ifdef DUALBANK_FW
    if (app_copy_pending(p_bootloader_settings)) return false;
#endif
    if (!bootloader_settings_integrity_valid(p_bootloader_settings))
    {
      return false;
    }

    uint32_t const image_size = p_bootloader_settings->bank_0_size;
    uint32_t const maximum_size = BOOTLOADER_REGION_START - app_addr;
    bool const legacy_without_crc = bootloader_settings_is_legacy(p_bootloader_settings) &&
      p_bootloader_settings->bank_0_crc == 0 && image_size == 0;
    if (!legacy_without_crc &&
        (image_size == 0 || image_size > maximum_size ||
         reset_code_addr >= app_addr + image_size))
    {
      return false;
    }

#ifdef MCTAIL_SEAL
    // Only a complete complementary word can supersede the whole-bank
    // checksum. A torn write leaves the unmodified original authoritative.
    uint32_t const seal = *MCTAIL_SEAL;
    if ((uint16_t)(seal ^ (seal >> 16)) == UINT16_MAX) {
      uint32_t const n = mctail_prefix((const uint8_t *)app_addr, image_size);
      if (n) return reset_code_addr < app_addr + n &&
                    crc16_compute((const uint8_t *)app_addr, n, NULL) == (uint16_t)seal &&
                    !bootloader_app_is_utility();
    }
#endif
    uint16_t image_crc = 0;

    // Legacy UF2 settings used CRC=0,size=0 as a no-check sentinel. Sealed
    // records distinguish a real CRC value of zero and always validate it.
    if (!legacy_without_crc)
    {
      image_crc = crc16_compute((uint8_t*) app_addr,
                                image_size,
                                NULL);
    }

    return image_crc == p_bootloader_settings->bank_0_crc &&
           (NRF_POWER->GPREGRET == DFU_MAGIC_RUN_UTILITY || !bootloader_app_is_utility());
  }

  // Debugger-flashed apps can boot with a genuinely blank settings record.
  // Erased markers alone also occur midway through a geometry-first commit.
  return bootloader_settings_is_erased(p_bootloader_settings);
}

uint32_t bootloader_app_size(uint32_t recorded_size) {
#ifdef MCTAIL_SEAL
  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  uint32_t const base = DFU_BANK_0_REGION_START;
  if (settings->bank_0 == BANK_VALID_APP && settings->bank_0_size == recorded_size &&
      base < BOOTLOADER_REGION_START && recorded_size <= BOOTLOADER_REGION_START - base) {
    uint32_t const seal = *MCTAIL_SEAL;
    if ((uint16_t)(seal ^ (seal >> 16)) == UINT16_MAX) {
      uint32_t const prefix = mctail_prefix((const uint8_t *)base, recorded_size);
      if (prefix && bootloader_app_is_valid()) return prefix;
    }
  }
#endif
  return recorded_size;
}

bool bootloader_app_is_utility(void) {
  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  return dfu_is_utility((uint8_t const *)DFU_BANK_0_REGION_START, settings->bank_0_size);
}


bool bootloader_flash_is_erased(uint32_t start, uint32_t end)
{
  for (; start < end; start += sizeof(uint32_t)) {
    if (*(const uint32_t *)(uintptr_t)start != UINT32_MAX) return false;
  }
  return true;
}

uint32_t bootloader_app_write_limit(uint32_t base)
{
  uint32_t const limit = BOOTLOADER_REGION_START - DFU_APP_DATA_RESERVED;
  // Application installs may replace stored data. An invalid base has zero capacity.
  return base < limit ? limit : base;
}

static uint32_t bootloader_settings_store(uint8_t* data, uint32_t size, uint32_t offset)
{
  uint32_t err_code;
  while (1)
  {
    err_code = pstorage_store(&m_bootsettings_handle, data, size, offset);
    if (err_code != NRF_ERROR_NO_MEM)
    {
      return err_code;
    }
    while (NRF_ERROR_NOT_FOUND != proc_soc())
    {
      // Let queued SoftDevice flash completions free a command slot.
    }
  }
}


static void bootloader_settings_save(bootloader_settings_t * p_settings)
{
  enum { GEOMETRY_WORD = 2 };
  uint32_t* words = (uint32_t*)p_settings;
  bootloader_settings_seal(p_settings);

  if ( is_ota() )
  {
    uint32_t err_code;
    while(1) {
      err_code = pstorage_clear(&m_bootsettings_handle, sizeof(bootloader_settings_t));
      if (err_code != NRF_ERROR_NO_MEM) {
        break;
      }
      // This means the write/erase queue of commands was completely full - Should not
      //  happen, but better safe than sorry, wait until space becomes available -
      //  the pstorage event handler is only run from the main loop, and we are also
      //  running from a BLE event on the main loop: This means if we wait here, the FLASH
      //  completion events will never be handled (will be queued by app_scheduler, but
      //  not handled, and that means this wait will never end... So, process SOC events
      //  from the SD (but NOT BLE events!) - This will free entries on the pstorage queue
      //  as soon as operations are complete, allowing this op to be queued
      while (NRF_ERROR_NOT_FOUND != proc_soc()) {
        // nothing
      }
    }
    APP_ERROR_CHECK(err_code);

    // Queue dependent geometry and its integrity trailer first. The two marker
    // words are committed together only after the complete record exists.
    m_settings_store_pending = 2;
    err_code = bootloader_settings_store(
      (uint8_t*)&words[GEOMETRY_WORD],
      sizeof(bootloader_settings_t) - GEOMETRY_WORD * sizeof(uint32_t),
      GEOMETRY_WORD * sizeof(uint32_t));
    APP_ERROR_CHECK(err_code);
    err_code = bootloader_settings_store((uint8_t*)&words[0],
                                          GEOMETRY_WORD * sizeof(uint32_t), 0);
    APP_ERROR_CHECK(err_code);
  }
  else
  {
    const uint32_t prefix = GEOMETRY_WORD * sizeof(uint32_t);
    flash_nrf5x_erase(BOOTLOADER_SETTINGS_ADDRESS, CODE_PAGE_SIZE);
    if (!flash_nrf5x_write_erased(BOOTLOADER_SETTINGS_ADDRESS + prefix, &words[GEOMETRY_WORD],
                                  sizeof(*p_settings) - prefix) ||
        !flash_nrf5x_write_erased(BOOTLOADER_SETTINGS_ADDRESS, words, prefix)) {
      APP_ERROR_CHECK(NRF_ERROR_INTERNAL);
      return;
    }

    m_settings_store_pending = 1;
    pstorage_callback_handler(&m_bootsettings_handle, PSTORAGE_STORE_OP_CODE, NRF_SUCCESS, (uint8_t *) p_settings, sizeof(bootloader_settings_t));
  }
}


void bootloader_dfu_update_process(dfu_update_status_t const* update_status)
{
  // Once a commit or an exit starts, queued transport and timer events
  // cannot take ownership of the settings buffer or replace the outcome.
  if (m_update_status != BOOTLOADER_UPDATING) {
    return;
  }

  _Static_assert(DFU_UPDATE_APP_COMPLETE == 0 && DFU_UPDATE_SD_COMPLETE == 1 &&
                 DFU_UPDATE_SD_SWAPPED == 2 && DFU_UPDATE_BOOT_COMPLETE == 3 &&
                 DFU_BANK_0_ERASED == 4, "settings events must remain contiguous");
  uint32_t const status = (uint32_t)update_status->status_code;
  if (status > DFU_BANK_0_ERASED) {
    // These exits must not alter a settings buffer still owned by flash.
    if (status == DFU_TIMEOUT) {
      uint32_t err_code;
      if (is_ota()) {
        err_code = dfu_transport_ble_close();
      } else {
        err_code = dfu_transport_serial_close();
      }
      APP_ERROR_CHECK(err_code);
      m_update_status = BOOTLOADER_TIMEOUT;
    } else if (status == DFU_RESET) {
      if (update_status->restart_into_bootloader) {
        bootloader_dfu_restart();
      } else {
        m_update_status = BOOTLOADER_SYS_RESET;
      }
    }
    return;
  }

  __attribute__((aligned(4)))  static bootloader_settings_t settings;
  bootloader_settings_t const * p_bootloader_settings;

  bootloader_util_settings_get(&p_bootloader_settings);
  if (status == DFU_BANK_0_ERASED) {
    // A pin/watchdog reset after invalidation must stay reachable over BLE.
    bootloader_ble_recovery_hint(true);
  }
  memset(&settings, 0, sizeof(settings));
  settings.bank_1 = BANK_INVALID_APP;

  switch (status) {
    case DFU_UPDATE_APP_COMPLETE: {
      settings.bank_0_crc  = update_status->app_crc;
      settings.bank_0_size = update_status->app_size;
      settings.bank_0      = BANK_VALID_APP;
#ifdef DUALBANK_FW
      if (update_status->app_staged) {
        settings.bank_1 = BANK_VALID_APP;
      }
#endif
      break;
    }
    case DFU_UPDATE_SD_COMPLETE: {
      settings.bank_0_crc     = update_status->app_crc;
      settings.bank_0_size    = update_status->sd_size + update_status->bl_size + update_status->app_size;
      settings.bank_0         = BANK_VALID_SD;
      settings.sd_image_start = update_status->sd_image_start;
      break;
    }
    case DFU_UPDATE_BOOT_COMPLETE:
    case DFU_UPDATE_SD_SWAPPED: {
      bool const boot_update = status == DFU_UPDATE_BOOT_COMPLETE;
      settings.bank_0 = BANK_INVALID_APP;
      // A swapped SoftDevice invalidates the previous application; a bootloader
      // replacement preserves its sealed application settings.
      if ((boot_update || p_bootloader_settings->bank_0 != BANK_VALID_SD) &&
          bootloader_settings_integrity_valid(p_bootloader_settings)) {
        settings.bank_0      = p_bootloader_settings->bank_0;
        settings.bank_0_crc  = p_bootloader_settings->bank_0_crc;
        settings.bank_0_size = p_bootloader_settings->bank_0_size;
      }
      if (boot_update) {
        settings.bank_1 = BANK_VALID_BOOT;
      }
      break;
    }
    case DFU_BANK_0_ERASED: {
      settings.bank_0 = BANK_INVALID_APP;
      settings.bank_1 = bootloader_settings_integrity_valid(p_bootloader_settings)
                          ? p_bootloader_settings->bank_1 : BANK_INVALID_APP;
      break;
    }
  }

  if (status != DFU_BANK_0_ERASED) {
    if (status == DFU_UPDATE_SD_COMPLETE || status == DFU_UPDATE_BOOT_COMPLETE) {
      settings.sd_image_size  = update_status->sd_size;
      settings.bl_image_size  = update_status->bl_size;
      settings.app_image_size = update_status->app_size;
    }
    m_update_status = status == DFU_UPDATE_APP_COMPLETE
                        ? BOOTLOADER_APP_SETTINGS_SAVING : BOOTLOADER_SETTINGS_SAVING;
  }
  bootloader_settings_save(&settings);
}

void bootloader_dfu_restart(void) {
  if (m_update_status == BOOTLOADER_UPDATING) {
    bootloader_ble_recovery_hint(true);
    board_dfu_retry(is_ota() ? DFU_UI_LINK_LOST : DFU_UI_FAILED);
    m_update_status = BOOTLOADER_RESET_TO_SELF;
  }
}

bool bootloader_must_reset_to_self(void)
{
  return m_update_status == BOOTLOADER_RESET_TO_SELF;
}

bool bootloader_dfu_app_update_complete(void)
{
  return m_update_status == BOOTLOADER_APP_COMPLETE;
}

bool bootloader_dfu_idle_reset_requested(void) {
  return m_update_status == BOOTLOADER_IDLE_RESET;
}

uint32_t bootloader_init(void)
{
  uint32_t                err_code;
  pstorage_module_param_t storage_params = {.cb = pstorage_callback_handler};

  err_code = pstorage_init();
  VERIFY_SUCCESS(err_code);

  m_bootsettings_handle.block_id = BOOTLOADER_SETTINGS_ADDRESS;
  err_code = pstorage_register(&storage_params, &m_bootsettings_handle);

  return err_code;
}


uint32_t bootloader_dfu_start(bool ota, uint32_t timeout_ms, bool cancel_timeout_on_usb)
{
  uint32_t err_code;

  // A settings save in this boot may have left COMPLETE from an earlier phase.
  m_update_status = BOOTLOADER_UPDATING;
  m_cancel_timeout_on_usb = cancel_timeout_on_usb && !ota;
#ifdef NRF_USBD
  // The no-app probe can already have serviced SET_CONFIGURATION. Retain
  // that host so its later physical unplug returns the idle radio to BLE.
  m_usb_was_mounted = !ota && tud_mounted();
#else
  m_usb_was_mounted = false;
#endif
  m_startup_dfu_has_activity = false;
  m_last_dfu_activity_ms = board_millis();

  // Clear swap if banked update is used.
  err_code = dfu_init();
  VERIFY_SUCCESS(err_code);

  if ( ota )
  {
    err_code = dfu_transport_ble_update_start();
    VERIFY_SUCCESS(err_code);

    // Advertising is live. Restore the session hint through the enabled
    // SoftDevice so later disconnects follow normal BLE recovery.
    uint32_t magic;
    err_code = sd_power_gpregret_get(0, &magic);
    VERIFY_SUCCESS(err_code);
    if (dfu_ble_start_interrupted(magic))
    {
      uint32_t const bits = magic == DFU_MAGIC_OTA_START_APP ? magic : DFU_MAGIC_OTA_START_BIT;
      err_code = sd_power_gpregret_clr(0, bits);
      VERIFY_SUCCESS(err_code);
    }
  }else
  {
    // DFU mode with timeout can be
    // - Forced startup DFU for nRF52832 or
    // - Makecode single tap reset but no enumerated (battery power)
    if ( timeout_ms )
    {
      app_timer_create(&_dfu_startup_timer, APP_TIMER_MODE_SINGLE_SHOT, dfu_startup_timer_handler);
      app_timer_start(_dfu_startup_timer, dfu_timeout_ticks(timeout_ms), NULL);
    }

    err_code = dfu_transport_serial_update_start();
  }

  wait_for_events();

  return err_code;
}

#ifdef MCTAIL_SEAL
// Called solely on the normal jump path after validating the entire bank,
// with SoftDevice off and before protecting settings. Never erase a page.
void bootloader_seal_tail(void) {
  const bootloader_settings_t *s;
  bootloader_util_settings_get(&s);
  if (*MCTAIL_SEAL != UINT32_MAX || s->bank_0 != BANK_VALID_APP || dfu_power_low()) return;
  const uint8_t *app = (const uint8_t *)DFU_BANK_0_REGION_START;
  uint32_t n = mctail_prefix(app, s->bank_0_size);
  if (!n || (*(const uint32_t *)(app + 4) & ~1u) >= (uintptr_t)app + n) return;
  uint32_t seal = mctail_seal(crc16_compute(app, n, NULL));
  flash_nrf5x_write_erased((uint32_t)MCTAIL_SEAL, &seal, sizeof(seal));
}
#endif

void bootloader_app_start(void)
{
  // Disable all interrupts
  NVIC->ICER[0]=0xFFFFFFFF;
  NVIC->ICPR[0]=0xFFFFFFFF;
#if defined(__NRF_NVIC_ISER_COUNT) && __NRF_NVIC_ISER_COUNT == 2
  NVIC->ICER[1]=0xFFFFFFFF;
  NVIC->ICPR[1]=0xFFFFFFFF;
#endif

  uint32_t fwd_ret;
  uint32_t app_addr;

  if ( bootloader_app_uses_sd() )
  {
    PRINTF("SoftDevice exist\r\n");
    // App starts after SoftDevice
    app_addr = SD_SIZE_GET(MBR_SIZE);
    fwd_ret = sd_softdevice_vector_table_base_set(app_addr);
  }else
  {
    PRINTF("SoftDevice not exist\r\n");

#if defined(MOTA_HAS_ZEPHYR)
    app_addr = ota_resident_probe_active() ? MBR_SIZE : DFU_BANK_0_REGION_START;
#elif defined(MOTA_PREAPP_PAGES)
    app_addr = DFU_BANK_0_REGION_START;
#else
    // App starts right after MBR
    app_addr = MBR_SIZE;
#endif
    sd_mbr_command_t command =
    {
      .command = SD_MBR_COMMAND_IRQ_FORWARD_ADDRESS_SET,
      .params.irq_forward_address_set.address = app_addr,
    };

    fwd_ret = sd_mbr_command(&command);
  }

#if defined(MOTA_GP37_RECOVERY)
  if (ota_resident_paired() && !ota_resident_probe_active()) {
    // The app only enables SVCs after verified SD forwarding. Never
    // grant a low-page loan on an uncertain vector handoff.
    if (fwd_ret != NRF_SUCCESS) {
      NRF_POWER->GPREGRET = 0x57u; // USB recovery
      NVIC_SystemReset();
    }
    NRF_POWER->GPREGRET = ota_resident_dispatch();
  }
#endif
  // unlikely failed to forward vector table, manually set forward address
  if ( fwd_ret != NRF_SUCCESS )
  {
    PRINT_HEX(fwd_ret);

    // MBR use first 4-bytes of SRAM to store foward address
    *(uint32_t *)(0x20000000) = app_addr;
  }

  // jump to app
  bootloader_util_app_start(app_addr);
}


static bool bootloader_update_settings_valid(const bootloader_settings_t *settings) {
#if defined(MOTA_GP37_FIELD)
  // Keep the standard single-bank bootloader swap and its post-MBR check.
  // Never import a pending SoftDevice replacement into this layout.
  if (!is_sd_existed() || settings->bank_0 == BANK_VALID_SD) return false;
#elif defined(MOTA_PREAPP_PAGES)
  // Never resume a prior layout's pending SoftDevice/loader copy.
  return false;
#endif
  if (!bootloader_settings_integrity_valid(settings)) {
    return false;
  }

  if (settings->bank_0 == BANK_VALID_SD) {
    // The live SD header can be erased or describe the replacement already.
    // Only the saved staging address survives both phases of a migration.
    const uint32_t src   = settings->sd_image_start;
    const uint32_t size  = settings->sd_image_size;
    const uint32_t total = settings->bank_0_size;
    if (src < SOFTDEVICE_REGION_START || src >= BOOTLOADER_REGION_START || (src & (CODE_PAGE_SIZE - 1u)) != 0 ||
        size == 0 || ((size | total) & 3u) || total > BOOTLOADER_REGION_START - src || size > total ||
        total - size != settings->bl_image_size || settings->bl_image_size > DFU_BL_IMAGE_MAX_SIZE ||
        settings->app_image_size != 0 || settings->bank_1 != BANK_INVALID_APP) {
      return false;
    }
    // Legacy records lack a checksum over the staging coordinates.
    if (bootloader_settings_is_legacy(settings) && src != MOTA_APP_BASE && src != DFU_BANK_0_REGION_START) {
      return false;
    }
    const uint32_t gap = src - SOFTDEVICE_REGION_START;
    return gap == 0 || size <= 2u * gap;
  }

#ifdef DUALBANK_FW
  if (settings->bank_1 == BANK_VALID_APP) {
    return app_copy_pending(settings) && settings->bank_0 == BANK_VALID_APP && settings->bank_0_size >= 8 &&
           settings->bank_0_size <= DFU_IMAGE_MAX_SIZE_BANKED && (settings->bank_0_size & 3u) == 0;
  }
#endif
  return settings->bank_1 == BANK_VALID_BOOT && settings->sd_image_size == 0 && settings->app_image_size == 0 &&
         settings->bl_image_size != 0 && (settings->bl_image_size & 3u) == 0 &&
         settings->bl_image_size <= DFU_BL_IMAGE_MAX_SIZE;
}

bool bootloader_dfu_sd_in_progress(void)
{
  bootloader_settings_t const * p_bootloader_settings;

  bootloader_util_settings_get(&p_bootloader_settings);

  return bootloader_update_settings_valid(p_bootloader_settings);
}


#if !defined(MOTA_GP37_LOCAL_PACK)
// Runs before enabling the SoftDevice. Use the same page cache as dual-bank
// activation so partial final pages never include bytes of the following BL.
static uint32_t sd_image_block(uint32_t dst, const uint8_t *src, uint32_t len, bool copy) {
  if (copy) {
    if (!flash_nrf5x_write(dst, src, len, true) || !flash_nrf5x_flush(true)) return NRF_ERROR_INTERNAL;
  }
  return memcmp((const void *)(uintptr_t)dst, src, len) == 0 ? NRF_SUCCESS : NRF_ERROR_INTERNAL;
}


#endif
#if defined(MOTA_GP37_LOCAL_PACK)
// bootloader_update_settings_valid rejects SD settings in this profile.
#define legacy_sd_without_crc(settings) false
#else
static bool legacy_sd_without_crc(const bootloader_settings_t *settings) {
  return settings->bank_0 == BANK_VALID_SD && !settings->bank_0_crc && bootloader_settings_is_legacy(settings);
}

#endif
static uint32_t process_softdevice_image(bool copy) {
  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  if (!bootloader_update_settings_valid(settings)) {
    return NRF_ERROR_INVALID_DATA;
  }
#if defined(MOTA_GP37_LOCAL_PACK)
  // The paired loader accepts only APP and BL. The settings check above
  // rejects BANK_VALID_SD and nonzero sd_image_size before any copy.
  (void)copy;
  return NRF_SUCCESS;
#else
  const uint32_t size = settings->sd_image_size;
  if (size == 0) {
    return NRF_SUCCESS;
  }

  const uint32_t dst     = SOFTDEVICE_REGION_START;
  const uint32_t gap     = settings->sd_image_start - dst;
  const uint8_t *staged  = (const uint8_t *)(uintptr_t)settings->sd_image_start;
  const uint32_t total   = settings->bank_0_size;
  // 0.9.2 left a zero image CRC after installing S140 6.1.1 and the
  // bootloader. Accept only the complete, already-installed pair. The
  // caller also compares the entire staged BL before finalizing. Never
  // replay either component from an unchecked staging record.
  if (legacy_sd_without_crc(settings)) {
    if (copy || settings->format_version || settings->sd_image_start != MOTA_APP_BASE ||
        MOTA_APP_BASE != 0x26000u || DFU_BANK_0_REGION_START != MOTA_APP_BASE ||
        SD_FWID_GET(MBR_SIZE) != 0xb6u || size != 0x24de8u || settings->bl_image_size != DFU_BL_IMAGE_MAX_SIZE) {
      return NRF_ERROR_INVALID_DATA;
    }
    return sd_image_block(dst, staged, size, false);
  }
  const bool     overlap = gap != 0 && size > gap;
  if (crc16_compute(staged, total, NULL) == settings->bank_0_crc) {
    if (!overlap) {
      return sd_image_block(dst, staged, size, copy);
    }
    // Verify the entire prefix before the tail can erase its staging pages.
    const uint32_t result = sd_image_block(dst, staged, gap, copy);
    if (result != NRF_SUCCESS) {
      return result;
    }
  } else {
    if (!overlap) {
      return NRF_ERROR_INVALID_DATA;
    }
    // A reset during the tail copy may leave the first source pages torn.
    // Reconstruct the original SD + BL checksum from the installed prefix
    // and the still-intact staged tail. Never replay the damaged prefix.
    uint16_t crc = crc16_compute((const uint8_t *)(uintptr_t)dst, gap, NULL);
    if (crc16_compute(staged + gap, total - gap, &crc) != settings->bank_0_crc) {
      return NRF_ERROR_INVALID_DATA;
    }
  }
  return sd_image_block(dst + gap, staged + gap, size - gap, copy);
#endif
}


uint32_t dfu_sd_image_swap(void) {
  return process_softdevice_image(true);
}


uint32_t dfu_sd_image_validate(void) {
  return process_softdevice_image(false);
}


static uint32_t staged_bootloader_address(const bootloader_settings_t *settings) {
#if !defined(MOTA_GP37_LOCAL_PACK)
  if (settings->sd_image_size != 0) {
    return settings->sd_image_start + settings->sd_image_size;
  }
#endif
#ifdef DUALBANK_FW
  return DFU_BANK_1_REGION_START;
#else
  return DFU_BANK_0_REGION_START;
#endif
}


uint32_t dfu_bl_image_swap(void) {
  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  if (!bootloader_update_settings_valid(settings) || legacy_sd_without_crc(settings)) {
    return NRF_ERROR_INVALID_DATA;
  }
  if (!settings->bl_image_size) {
    return NRF_SUCCESS;
  }

  sd_mbr_command_t command      = {.command = SD_MBR_COMMAND_COPY_BL};
  command.params.copy_bl.bl_src = (uint32_t *)(uintptr_t)staged_bootloader_address(settings);
  command.params.copy_bl.bl_len = settings->bl_image_size / sizeof(uint32_t);
  return dfu_power_low() ? NRF_ERROR_INTERNAL : sd_mbr_command(&command);
}


uint32_t dfu_bl_image_validate(void) {
  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  if (!bootloader_update_settings_valid(settings)) {
    return NRF_ERROR_INVALID_DATA;
  }
  const uint32_t size = settings->bl_image_size;
  if (!size) {
    return NRF_SUCCESS;
  }

  const void *installed = (const void *)(uintptr_t)BOOTLOADER_REGION_START;
  // A BL-only update may switch banking layouts. Check both possible sources
  // before asking the MBR to copy again. Combined packages have one source.
  if (!settings->sd_image_size && memcmp(installed, (const void *)(uintptr_t)DFU_BANK_0_REGION_START, size) == 0) {
    return NRF_SUCCESS;
  }
  const uint32_t src = settings->sd_image_size ? staged_bootloader_address(settings) : DFU_BANK_1_REGION_START;
  return memcmp(installed, (const void *)(uintptr_t)src, size) == 0 ? NRF_SUCCESS : NRF_ERROR_INTERNAL;
}

uint32_t bootloader_dfu_sd_update_continue(void)
{
  uint32_t err_code;

#ifdef DUALBANK_FW
  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  if (settings->bank_1 == BANK_VALID_APP) {
    return dfu_copy_staged_application(settings->bank_0_size, settings->bank_0_crc);
  }
#endif
#if defined(MOTA_GP37_LOCAL_PACK)
  // Both operations revalidate the settings. A local S140 loan cannot
  // resume a SoftDevice swap. Keep the normal debugger attach delay.
  if (dfu_bl_image_validate() == NRF_SUCCESS) return NRF_SUCCESS;
  NRFX_DELAY_MS(100);
#else
  if ((dfu_sd_image_validate() == NRF_SUCCESS) &&
      (dfu_bl_image_validate() == NRF_SUCCESS))
  {
      return NRF_SUCCESS;
  }

  // Ensure that flash operations are not executed within the first 100 ms seconds to allow
  // a debugger to be attached.
  NRFX_DELAY_MS(100);

  err_code = dfu_sd_image_swap();
  if (err_code != NRF_SUCCESS) return err_code;
  err_code = dfu_sd_image_validate();
  if (err_code != NRF_SUCCESS) return err_code;
#endif
  err_code = dfu_bl_image_swap();
  if (err_code != NRF_SUCCESS) return err_code;
  return dfu_bl_image_validate();
}


uint32_t bootloader_dfu_sd_update_finalize(void)
{
  if (dfu_power_low()) return NRF_ERROR_INTERNAL;
#ifdef DUALBANK_FW
  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  if (settings->bank_1 == BANK_VALID_APP) {
    nrfx_nvmc_word_write(APP_COPY_DONE_ADDR, 0);
    return app_copy_pending(settings) ? NRF_ERROR_INTERNAL : NRF_SUCCESS;
  }
#endif
  dfu_update_status_t update_status = { 0 };
  update_status.status_code = DFU_UPDATE_SD_SWAPPED;

  bootloader_dfu_update_process(&update_status);

  wait_for_events();

  return NRF_SUCCESS;
}


void bootloader_dfu_image_info(uint8_t *out) {
  memset(out, 0, 12);
  out[0] = 1;
  if (!bootloader_dfu_control_idle()) return;
  memcpy(out + 2, dfu_boot_context, 2);

  bootloader_settings_t const *settings;
  bootloader_util_settings_get(&settings);
  uint32_t size = settings->bank_0_size;
  uint32_t base;
  if (settings->bank_0 == BANK_VALID_SD) {
    // During migration the live SoftDevice may already describe a different base.
    out[1] = 4;
    if (!bootloader_update_settings_valid(settings)) return;
    base = settings->sd_image_start;
  } else {
    out[1] = bootloader_app_is_valid();
    if (settings->bank_0 != BANK_VALID_APP || !bootloader_settings_integrity_valid(settings)) return;
#ifdef DUALBANK_FW
    if (app_copy_pending(settings)) return;
#endif
    base = DFU_BANK_0_REGION_START;
    if (out[1]) size = bootloader_app_size(size);
  }

  // Never fingerprint data storage using an unknown or torn image length.
  uint32_t const end = BOOTLOADER_REGION_START - DFU_APP_DATA_RESERVED;
  if (!size || base >= end || size > end - base) return;
#if defined(NRF52840_XXAA)
  if (out[1] != 1 && base + size > MOTA_NRF52_EXTRAFS_START) return;
#endif
  if (settings->bank_0 == BANK_VALID_APP && bootloader_app_is_utility()) out[1] |= 2;
  uint32_t const crc = otafix_crc32_update(0, (uint8_t const *)(uintptr_t)base, size);
  out[1] |= 8;
  memcpy(out + 4, &size, 4);
  memcpy(out + 8, &crc, 4);
}


void bootloader_settings_get(bootloader_settings_t * const p_settings)
{
  bootloader_settings_t const * p_bootloader_settings;

  bootloader_util_settings_get(&p_bootloader_settings);

  if (!bootloader_update_settings_valid(p_bootloader_settings))
  {
    memset(p_settings, 0, sizeof(*p_settings));
    p_settings->bank_0 = BANK_INVALID_APP;
    p_settings->bank_1 = BANK_INVALID_APP;
    return;
  }

  *p_settings = *p_bootloader_settings;
}
