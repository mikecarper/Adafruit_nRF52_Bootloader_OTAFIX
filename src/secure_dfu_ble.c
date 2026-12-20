#include "secure_dfu_ble.h"
#include "app_error.h"
#include "app_timer.h"
#include "boards.h"
#include "bootloader.h"
#include "dfu.h"
#include "dfu_entry.h"
#include "dfu_transport.h"
#include "dfu_status.h"
#include "dfu_recovery.h"
#ifdef SECURE_DFU_BOOTLOADER
#include "usb/uf2/uf2cfg.h"
#endif
#include "nrf_sdm.h"
#include "nrf_soc.h"
#include "pstorage.h"
#include "system_reset.h"
#include <string.h>

_Static_assert(SECURE_DFU_OBJECT_MAX == CODE_PAGE_SIZE, "Buffer the whole first flash page before erasing");

static secure_dfu_t      session;
static volatile bool     flash_done;
static volatile uint32_t flash_result;
static uint8_t           notifications[8][15], lengths[8], queue_head, queue_count;
static bool              final_response_sent;
static bool              final_receipt_pending;
static uint32_t          committed_at;
static bool              final_notifications[8];
static bool              notifications_enabled;
static bool              connection_blocked;
static bool              link_used;
// Sticky across reconnects and replacement commands, even after a checksum
// failure clears session.committed. Erase may already have been requested.
static bool              flash_started;
static uint8_t           mode_on_disconnect;
static uint16_t          tx_pending;
static uint8_t           boot_request; // target + 1 until the last notification drains
static uint32_t          last_notification_attempt;
// A client can discover and subscribe to both services. Its first control
// write selects the receiver, so only that service can operate the flash bank
// or send notifications in this connection.
static enum { DFU_UNCLAIMED, DFU_LEGACY, DFU_SECURE } owner;

bool secure_dfu_ble_claim_legacy(void) {
  // An unclaimed read-only status response still belongs to FE59.
  if (mode_on_disconnect || boot_request || owner == DFU_SECURE || (owner == DFU_UNCLAIMED && queue_count)) return false;
  owner = DFU_LEGACY;
  dfu_current.transport = DFU_DIAG_LEGACY;
  notifications_enabled = true; // Legacy CCCD checked before claiming.
  return true;
}

// Both advertising modes expose the Legacy control point. Switch only after
// the client has had a chance to receive its response and disconnect.
bool secure_dfu_ble_request_mode(const ble_gatts_evt_write_t *write) {
  if (write->op != BLE_GATTS_OP_WRITE_REQ || write->offset || write->len != 2) return false;
  uint8_t mode = write->data[1];
  if (mode != DFU_MAGIC_OTA_LEGACY && mode != DFU_MAGIC_OTA_RESUME) return false;
  mode_on_disconnect = mode;
  return true;
}

bool secure_dfu_ble_legacy_active(void) {
  return owner == DFU_LEGACY;
}

// Only one receiver owns the link. Reuse its bounded TX queue and retries.
// Replies are filled synchronously, then drained from the foreground after
// flash has caught up. No BLE callback can flush them on the other handle.
uint8_t *secure_dfu_ble_legacy_reply(uint8_t length) {
  if (queue_count == 8) return NULL;
  uint8_t slot = (queue_head + queue_count++) % 8;
  lengths[slot] = length;
  final_notifications[slot] = false;
  return notifications[slot];
}

bool secure_dfu_ble_link_used(void) {
  return link_used;
}

bool secure_dfu_ble_has_session(void) {
  return session.command_size != 0 && !session.failed;
}

static bool can_cancel(void) {
  return owner == DFU_SECURE && !link_used && !flash_started && !session.completed &&
         secure_dfu_ble_has_session() && bootloader_dfu_can_cancel();
}

static void flash_callback(uint32_t packet, uint32_t result, uint8_t *data) {
  (void)packet;
  (void)data;
  flash_result = result;
  flash_done   = true;
}

static bool flash_wait(bool settings) {
  uint32_t progress      = pstorage_progress_get();
  uint32_t last_progress = board_millis();
  while (settings ? !bootloader_dfu_app_update_complete() : !flash_done) {
    (void)proc_soc(); // Do not recursively dispatch incoming BLE writes.
    const uint32_t current_progress = pstorage_progress_get();
    const uint32_t now              = board_millis();
    if (current_progress != progress) {
      progress      = current_progress;
      last_progress = now;
      board_watchdog_feed();
    }
    if ((uint32_t)(now - last_progress) >= 10000u) {
      // The accepted flash request still owns the caller's data buffer. A
      // protocol error return would let later commands reuse that buffer while
      // a delayed completion could still program it. Recover through reset.
      otafix_system_reset();
    }
  }
  return settings || flash_result == NRF_SUCCESS;
}

uint32_t secure_dfu_max_image(void) {
  uint32_t const base = DFU_BANK_0_REGION_START;
  return bootloader_app_write_limit(base) - base;
}
uint16_t secure_dfu_fwid(void) {
  return SD_FWID_GET(MBR_SIZE);
}

static bool legacy_app_init(void) {
#ifdef SIGNED_FW
  return false;
#else
  // MeshCore and Meshtastic Legacy application ZIPs from adafruit-nrfutil:
  // device 0x52, wildcard revision/version, one SoftDevice ID, then CRC16.
  static const uint8_t header[] = {0x52, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 1, 0};
  const uint8_t *p = session.command;
  return session.command_size == 14 && !memcmp(p, header, sizeof(header)) &&
         (p[10] | (p[11] << 8)) == secure_dfu_fwid();
#endif
}

uint32_t secure_dfu_app_base(void) {
  return DFU_BANK_0_REGION_START;
}
void secure_dfu_activity(void) {
  dfu_secure_activity();
}

secure_dfu_begin_t secure_dfu_begin(const secure_dfu_image_t *image) {
  secure_dfu_begin_t result = SECURE_BEGIN_DENIED;
  dfu_secure_connection_policy(true);
  if (dfu_secure_start(image->size, image->sha256, image->bootloader) == NRF_SUCCESS) {
    // Only an accepted erase may take over the Legacy callback. Completion
    // runs when flash_wait pumps SOC events.
    flash_started = true;
    dfu_register_callback(flash_callback);
    flash_done = false;
    result     = flash_wait(false) ? SECURE_BEGIN_OK : SECURE_BEGIN_FAILED;
  } else if (!flash_started) {
    // Release a rejected RAM-only transfer for either protocol on reconnect.
    // Earlier writes still require a replacement Secure command.
    secure_dfu_init(&session);
  }
  dfu_secure_connection_policy(false);
  return result;
}

bool secure_dfu_write(const uint32_t *data, uint32_t length) {
  dfu_secure_connection_policy(true);
  while (length) {
    // Keep word-aligned chunks within the lazy-erase pending FIFO.
    uint32_t            n                   = length < 240 ? length : 240;
    dfu_update_packet_t packet              = {.packet_type = DATA_PACKET};
    packet.params.data_packet.p_data_packet = (uint32_t *)data;
    packet.params.data_packet.packet_length = n / 4;
    flash_done                              = false;
    uint32_t result                         = dfu_data_pkt_handle(&packet);
    if ((result != NRF_SUCCESS && result != NRF_ERROR_INVALID_LENGTH) || !flash_wait(false)) {
      dfu_secure_connection_policy(false);
      return false;
    }
    data += n / 4;
    length -= n;
  }
  dfu_secure_connection_policy(false);
  return true;
}

bool secure_dfu_finish(void) {
  if (dfu_image_validate() != NRF_SUCCESS) return false;
  if (!session.image.bootloader) {
    APP_ERROR_CHECK(dfu_image_activate());
    // The last EXECUTE can be acknowledged only after the settings writes
    // finish. They use their own pstorage callback, not flash_callback.
    (void)flash_wait(true);
  }
  committed_at = board_millis();
  final_receipt_pending = true;
  return true;
}

#ifdef SECURE_DFU_BOOTLOADER
bool secure_dfu_ble_bootloader_ready(void) {
  return session.completed && session.image.bootloader;
}
#endif

bool secure_dfu_ble_waiting_for_receipt(void) {
  // Keep the link briefly for the phone to receive its result. Losing the
  // link or receipt cannot undo a committed application.
  return final_receipt_pending && !connection_blocked && (uint32_t)(board_millis() - committed_at) < 1000u;
}

static void clear_receipts(void) {
  boot_request = 0;
  queue_head = queue_count = 0;
  final_response_sent      = false;
  notifications_enabled    = false;
  tx_pending               = 0;
}

static void flush_notifications(ble_dfu_t *service) {
  while (!connection_blocked && queue_count && notifications_enabled &&
         service->conn_handle != BLE_CONN_HANDLE_INVALID) {
    uint16_t               len    = lengths[queue_head];
    ble_gatts_hvx_params_t params = {0};
    params.handle                 = service->dfu_ctrl_pt_handles.value_handle;
    params.type                   = BLE_GATT_HVX_NOTIFICATION;
    params.p_len                  = &len;
    params.p_data                 = notifications[queue_head];
    uint32_t err = sd_ble_gatts_hvx(service->conn_handle, &params);
    if (err == NRF_ERROR_RESOURCES || err == NRF_ERROR_BUSY ||
        err == NRF_ERROR_INVALID_STATE || err == BLE_ERROR_GATTS_SYS_ATTR_MISSING) {
      last_notification_attempt = app_timer_cnt_get();
      return;
    }
    if (err == BLE_ERROR_INVALID_CONN_HANDLE || err == NRF_ERROR_TIMEOUT) {
      // Flash waits pump SOC events only: the disconnect event may still be
      // queued while this cached handle is already unusable. Keep the session
      // for SELECT/CRC resume, but never activate from this lost connection's
      // pending receipts. The normal disconnect event restarts advertising.
      clear_receipts();
      return;
    }
    APP_ERROR_CHECK(err);
    last_notification_attempt = 0;
    ++tx_pending;
    if (final_notifications[queue_head]) {
      final_response_sent = true;
    }
    queue_head = (queue_head + 1) % 8;
    --queue_count;
  }
}

void secure_dfu_ble_poll(ble_dfu_t *service) {
  // Called after scheduled BLE events (including MTU/sys-attribute setup),
  // never from flash_wait. A blocked first receipt has no HVN_TX_COMPLETE to
  // wake it, so retry from the existing main loop at most every 100 ms.
  if (!connection_blocked && queue_count && notifications_enabled && service->conn_handle != BLE_CONN_HANDLE_INVALID &&
      (!last_notification_attempt ||
       app_timer_cnt_diff_compute(app_timer_cnt_get(), last_notification_attempt) >= APP_TIMER_TICKS(100))) {
    flush_notifications(service);
  }
}

static uint32_t characteristic(ble_dfu_t *service, uint16_t uuid, bool control) {
  ble_gatts_char_md_t md      = {0};
  ble_gatts_attr_md_t attr_md = {0}, cccd_md = {0};
  ble_uuid_t          id      = {.uuid = uuid, .type = service->uuid_type};
  md.char_props.write         = control;
  md.char_props.write_wo_resp = !control;
  md.char_props.notify        = control;
  BLE_GAP_CONN_SEC_MODE_SET_OPEN(&attr_md.write_perm);
  attr_md.vloc = BLE_GATTS_VLOC_STACK;
  attr_md.vlen = 1;
  if (control) {
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd_md.read_perm);
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&cccd_md.write_perm);
    cccd_md.vloc = BLE_GATTS_VLOC_STACK;
    md.p_cccd_md = &cccd_md;
  }
  ble_gatts_attr_t value = {0};
  value.p_uuid           = &id;
  value.p_attr_md        = &attr_md;
  value.max_len          = control ? 20 : BLEGATT_ATT_MTU_MAX - 3;
  return sd_ble_gatts_characteristic_add(service->service_handle, &md, &value,
                                         control ? &service->dfu_ctrl_pt_handles : &service->dfu_pkt_handles);
}

uint32_t secure_dfu_ble_init(ble_dfu_t *service) {
  secure_dfu_init(&session);
  flash_started = false;
  mode_on_disconnect = 0;
  final_receipt_pending = false;
  connection_blocked = true;
  owner = DFU_UNCLAIMED;
  service->conn_handle     = BLE_CONN_HANDLE_INVALID;
  const ble_uuid128_t base = {
    {0x50, 0xEA, 0xDA, 0x30, 0x88, 0x83, 0xB8, 0x9F, 0x60, 0x4F, 0x15, 0xF3, 0, 0, 0xC9, 0x8E}};
  uint32_t err = sd_ble_uuid_vs_add(&base, &service->uuid_type);
  if (err != NRF_SUCCESS) {
    return err;
  }
  ble_uuid_t uuid = {.uuid = 0xFE59, .type = BLE_UUID_TYPE_BLE};
  err             = sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &uuid, &service->service_handle);
  if (err != NRF_SUCCESS) {
    return err;
  }
  err = characteristic(service, 1, true);
  if (err != NRF_SUCCESS) {
    return err;
  }
  return characteristic(service, 2, false);
}

__attribute__((noinline)) void secure_dfu_ble_event(ble_dfu_t *service, ble_evt_t *event) {
  switch (event->header.evt_id) {
    case BLE_GAP_EVT_CONNECTED:
      service->conn_handle = event->evt.gap_evt.conn_handle;
      // A partially received command or data object is resumable. A failed
      // flash transaction also keeps ownership until the bootloader resets.
      link_used = false;
      owner = session.command_size ? DFU_SECURE : DFU_UNCLAIMED;
      clear_receipts();
      connection_blocked = false;
      session.prn_count  = 0;
      break;
    case BLE_GAP_EVT_DISCONNECTED:
      service->conn_handle = BLE_CONN_HANDLE_INVALID;
      connection_blocked   = true;
      clear_receipts();
      // Rebuild the GATT table for an explicit request or a Legacy ZIP retry.
      if (mode_on_disconnect) {
        uint32_t magic;
        APP_ERROR_CHECK(sd_power_gpregret_get(0, &magic));
        if (!magic || dfu_ble_recovery_magic(magic)) {
          APP_ERROR_CHECK(sd_power_gpregret_clr(0, magic & ~DFU_MAGIC_OTA_WDT));
          APP_ERROR_CHECK(sd_power_gpregret_set(0, mode_on_disconnect));
          otafix_system_reset();
        }
        mode_on_disconnect = 0;
      }
      // Session metadata, CRCs, and the partial object remain in RAM.
      break;
    case BLE_GATTS_EVT_HVN_TX_COMPLETE:
      if (owner == DFU_LEGACY || connection_blocked) {
        break;
      }
      if (event->evt.gatts_evt.params.hvn_tx_complete.count <= tx_pending) {
        tx_pending -= event->evt.gatts_evt.params.hvn_tx_complete.count;
      }
      if (boot_request && !queue_count && !tx_pending) {
        uint8_t target = boot_request - 1u;
        boot_request = 0;
        if (target == 3) {
          if (!can_cancel()) break;
          secure_dfu_init(&session);
          owner = DFU_UNCLAIMED;
          dfu_record(DFU_DIAG_SECURE, DFU_CANCELLED, 0);
          target = 0;
        }
        bootloader_dfu_start_target(target);
      } else if (final_response_sent && queue_count == 0 && tx_pending == 0) {
        final_response_sent = false;
        final_receipt_pending = false;
        APP_ERROR_CHECK(dfu_transport_ble_close());
      } else {
        flush_notifications(service);
      }
      break;
    case BLE_GATTS_EVT_WRITE: {
      if (boot_request || owner == DFU_LEGACY || connection_blocked || service->conn_handle == BLE_CONN_HANDLE_INVALID) {
        break;
      }
      const ble_gatts_evt_write_t *w = &event->evt.gatts_evt.params.write;
      if (w->handle == service->dfu_ctrl_pt_handles.cccd_handle) {
        notifications_enabled = w->offset == 0 && w->len == 2 && w->data[0] == 1 && w->data[1] == 0;
        flush_notifications(service);
        break;
      }
      if (!notifications_enabled) {
        break;
      }
      bool control = w->handle == service->dfu_ctrl_pt_handles.value_handle;
      if (!control && w->handle != service->dfu_pkt_handles.value_handle) {
        break;
      }
      if (w->offset != 0 || (w->op != BLE_GATTS_OP_WRITE_REQ && w->op != BLE_GATTS_OP_WRITE_CMD)) {
        break;
      }
      if (!w->len || (!control && owner != DFU_SECURE)) {
        break;
      }
      if (queue_count == 8) {
        // Never consume bytes or erase flash when their required receipt cannot
        // be queued. A compliant PRN-limited sender cannot fill this queue.
        // Quarantine this link until DISCONNECTED. Clearing counters while old
        // notifications remain in the SoftDevice would let re-subscription
        // mistake an old TX completion for a new final EXECUTE receipt.
        connection_blocked = true;
        uint32_t err       = sd_ble_gap_disconnect(service->conn_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
        if (err != BLE_ERROR_INVALID_CONN_HANDLE && err != NRF_ERROR_INVALID_STATE) {
          APP_ERROR_CHECK(err);
        }
        // Do not close the DFU transport: its ordinary disconnect handler must
        // restart advertising so the retained session can resume on a new link.
        break;
      }
      uint8_t slot  = (queue_head + queue_count) % 8;
      uint8_t *out = notifications[slot];
      // OTAFIX status is read-only. It must not claim the receiver, change
      // the selected object, or extend either inactivity deadline.
      if (control && w->len == 1 && w->data[0] == 0xd0) {
        const uint8_t status[] = {0x60, 0xd0, 1, 1, board_dfu_last_error(), 0, 0};
        memcpy(out, status, sizeof(status));
#ifdef SECURE_DFU_BOOTLOADER
        // A live, resumable bootloader upload already owns the staging pages.
        if ((session.committed && session.image.bootloader) || bootloader_staging_available())
          out[6] = MOTA_NRF52_BL_SIZE >> 8;
#endif
        lengths[slot] = sizeof(status);
      } else if (control && w->data[0] >= 0xd1 && w->data[0] <= 0xd6) {
        out[0] = 0x60;
        out[1] = w->data[0];
        out[2] = 3; // invalid parameters
        lengths[slot] = 3;
        if (out[1] == 0xd6 && w->len == 1 && owner != DFU_UNCLAIMED) {
          out[2] = 8; // No flash scan while a receiver owns the session.
        } else if (out[1] != 0xd3 && out[1] != 0xd5 && w->len == 1) {
          out[2] = 1;
          if (out[1] == 0xd1) dfu_diagnostic_payload(out + 3);
          else if (out[1] == 0xd2) bootloader_dfu_info(out + 3);
          else if (out[1] == 0xd6) bootloader_dfu_image_info(out + 3);
          else {
            bootloader_dfu_profile(out + 3);
            out[14] |= can_cancel();
          }
          lengths[slot] = 15;
        } else if (out[1] == 0xd5 && w->len == 4 && w->op == BLE_GATTS_OP_WRITE_REQ &&
                   w->data[1] == 1 && w->data[2] == 0 && w->data[3] == 0xa5) {
          out[2] = 8;
          if (!queue_count && can_cancel()) {
            boot_request = 4; // Cancel only after receipt drains. Disconnect preserves resume.
            out[2] = 1;
          }
        } else if (out[1] == 0xd3 && w->len == 4 && w->op == BLE_GATTS_OP_WRITE_REQ &&
                   w->data[1] == 1 && w->data[2] <= 2 && w->data[3] == 0xa5) {
          out[2] = 8; // operation not permitted
          if (owner == DFU_UNCLAIMED && !queue_count && bootloader_dfu_can_start(w->data[2])) {
            boot_request = w->data[2] + 1u;
            out[2] = 1;
          }
        }
      } else {
        link_used = true;
        owner = DFU_SECURE;
        dfu_current.transport = DFU_DIAG_SECURE;
        lengths[slot] = control ? secure_dfu_control(&session, w->data, w->len, out)
                                : secure_dfu_packet(&session, w->data, w->len, out);
        // A replacement COMMAND supersedes a pending retry. Only a complete
        // rejection before any erase can release Secure ownership on disconnect.
        if (control && session.command_size) {
          mode_on_disconnect = 0;
          if (out[2] == 5 && session.selected == 1 && !flash_started &&
              session.command_offset == session.command_size) {
            if (legacy_app_init()) mode_on_disconnect = DFU_MAGIC_OTA_LEGACY;
            session.command_size = session.command_offset = session.command_crc = 0;
          }
        }
        dfu_current.received = session.committed + session.object_offset;
        dfu_current.total = session.image.size;
        if (!control && session.selected == 2 && dfu_current.received) dfu_current.phase = DFU_UI_WRITE;
      }
      // On reconnect, the phone re-executes COMMAND before selecting DATA.
      // That COMMAND receipt must never trigger application activation, even
      // if every data byte was committed before the previous link was lost.
      final_notifications[slot] = control && w->len == 1 && w->data[0] == 4 && session.selected == 2 &&
                                  session.completed && lengths[slot] == 3 && notifications[slot][2] == 1;
      if (lengths[slot]) {
        ++queue_count;
      }
      flush_notifications(service);
      break;
    }
    default:
      break;
  }
}
