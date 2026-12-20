// Compile the complete production BLE adapter and protocol. Only hardware,
// SoftDevice entry points, and the asynchronous flash backend are simulated.
#define __STATIC_INLINE static inline
#define __REV(value)    __builtin_bswap32(value)
#include "dfu.h"
#undef DFU_IMAGE_MAX_SIZE_FULL
#define DFU_IMAGE_MAX_SIZE_FULL TEST_BLE_FLASH_BYTES
#undef DFU_BANK_0_REGION_START
#ifndef TEST_APP_BASE
#define TEST_APP_BASE 0x26000u
#endif
#define DFU_BANK_0_REGION_START TEST_APP_BASE
static uint16_t installed_fwid = 0xB6u;
#undef SD_FWID_GET
#define SD_FWID_GET(base) installed_fwid
static uint32_t gpregret;
void test_ble_set_fwid(uint16_t id) { installed_fwid = id; }
void test_ble_set_magic(uint32_t magic) { gpregret = magic; }
uint32_t test_ble_magic(void) { return gpregret; }
uint32_t bootloader_app_write_limit(uint32_t base) { return base + TEST_BLE_FLASH_BYTES; }
#define DUAL_BLE_DFU 1
#include "../src/secure_dfu_ble.c"
#include <assert.h>
uint32_t sd_power_gpregret_get(uint32_t id, uint32_t *value) {
  assert(id == 0);
  *value = gpregret;
  return NRF_SUCCESS;
}
uint32_t sd_power_gpregret_clr(uint32_t id, uint32_t mask) {
  assert(id == 0);
  gpregret &= ~mask;
  return NRF_SUCCESS;
}
uint32_t sd_power_gpregret_set(uint32_t id, uint32_t mask) {
  assert(id == 0);
  gpregret |= mask;
  return NRF_SUCCESS;
}
volatile dfu_result_t dfu_result;
static bool cancel_permitted;
static bool low_power;
void test_ble_power_warning(void) { low_power = true; }
bool dfu_power_low(void) { return low_power; }
void test_ble_cancel_permitted(bool value) { cancel_permitted = value; }
bool bootloader_dfu_can_cancel(void) { return cancel_permitted; }
void bootloader_dfu_profile(uint8_t *out) {
  memset(out, 0, 12);
  out[0] = 1;
  out[8] = (dfu_result_read(&dfu_result) >> 8) & 15;
}
void bootloader_dfu_image_info(uint8_t *out) {
  assert(owner == DFU_UNCLAIMED && !flash_started && !secure_dfu_ble_has_session());
  memcpy(out, (uint8_t[]){1, 9, 0, 0, 0xc0, 1, 0, 0, 1, 2, 3, 0xdb}, 12);
}
static unsigned target_started;
unsigned test_ble_target(void) { return target_started; }
bool bootloader_dfu_can_start(uint8_t target) {
  return !secure_dfu_ble_has_session() && (!target || (target == 2 && !low_power));
}
void bootloader_dfu_start_target(uint8_t target) { target_started = target + 1u; }
void bootloader_dfu_info(uint8_t *out) {
  memset(out, 0, 12);
  out[0] = 1;
  out[1] = DFU_SECURE_BLE;
  for (uint8_t i = 0; i < 3; ++i)
    if (bootloader_dfu_can_start(i)) out[1] |= 1u << i;
  out[2] = (secure_dfu_ble_has_session() ? 0 : DFU_IDLE) | (low_power ? DFU_LOW_POWER : 0);
}
dfu_diagnostic_t dfu_current, dfu_previous;
static uint8_t diagnostic;
static bool staging_room;
dfu_ui_state_t board_dfu_last_error(void) { return diagnostic; }
bool bootloader_staging_available(void) { return staging_room; }
void test_ble_status(uint8_t error, bool room) {
  diagnostic = error;
  staging_room = room;
  dfu_previous = dfu_current;
}
#include "sha256.h"
#include <setjmp.h>
#include <stdlib.h>

#ifdef SIGNED_FW
// The signed verifier links these Legacy USB and key-generation dependencies.
// Neither operation belongs in a BLE application transfer.
uint16_t crc16_compute(const uint8_t *data, uint32_t size, const uint16_t *crc) {
  (void)data;
  (void)size;
  (void)crc;
  abort();
}
int default_CSPRNG(uint8_t *data, unsigned size) {
  (void)data;
  (void)size;
  abort();
}
#endif

static ble_dfu_t      service;
static jmp_buf        fault_return;
static uint32_t       fault_code, hvx_error, flash_error, clock_ticks, watchdog_feeds;
static uint32_t       monotonic_ms, flash_progress, reset_requests;
static uint32_t       flash_delay_ms, flash_progress_interval_ms, pending_elapsed_ms;
static uint32_t       hvx_calls;
static uint32_t       disconnect_requests, disconnect_result;
static uint32_t       begins, writes, finishes, activations, closes;
static uint32_t       image_size, flash_offset, pending_size;
static unsigned       settings_ticks_left;
static bool           settings_committed;
static uint32_t       disconnect_on_flash;
static const uint8_t *pending_data;
static bool           pending, stall_flash, reset_rtc_during_flash;
static uint8_t        flash_image[TEST_BLE_FLASH_BYTES], expected_hash[32], receipt[15];
static uint16_t       receipt_size;
static dfu_callback_t completion;

void test_app_error(uint32_t error) {
  fault_code = error;
  longjmp(fault_return, 1);
}
__attribute__((noreturn)) void otafix_system_reset(void) {
  ++reset_requests;
  longjmp(fault_return, 1);
}
#ifdef TEST_DUAL_GATT
void test_ble_disconnect_and_reset(void (*connection)(bool)) {
  if (!setjmp(fault_return)) {
    connection(false);
    assert(0 && "mode change did not reset");
  }
  assert(!fault_code && reset_requests == 1);
}
#endif
uint32_t app_timer_cnt_get(void) {
  return clock_ticks++ & 0xFFFFFFu;
}
uint32_t app_timer_cnt_diff_compute(uint32_t now, uint32_t then) {
  return (now - then) & 0xFFFFFFu;
}
void board_watchdog_feed(void) {
  ++watchdog_feeds;
}
uint32_t board_millis(void) {
  return monotonic_ms;
}
uint32_t pstorage_progress_get(void) {
  return flash_progress;
}
void dfu_register_callback(dfu_callback_t callback) {
  completion = callback;
}
static unsigned accepted_packets;
unsigned test_ble_activity(void) { return accepted_packets; }
void dfu_secure_activity(void) {
  ++accepted_packets;
}
void dfu_secure_connection_policy(bool writing) {
  (void)writing;
}

uint32_t proc_soc(void) {
  ++monotonic_ms;
  if (settings_ticks_left && --settings_ticks_left == 0) {
    settings_committed = true;
    ++flash_progress;
  }
  if (!pending) {
    return NRF_ERROR_NOT_FOUND;
  }
  ++pending_elapsed_ms;
  if (reset_rtc_during_flash) {
    clock_ticks = 0;
  }
  if (flash_progress_interval_ms && pending_elapsed_ms % flash_progress_interval_ms == 0) {
    ++flash_progress;
  }
  if (stall_flash || pending_elapsed_ms < flash_delay_ms) {
    return NRF_ERROR_NOT_FOUND;
  }
  pending = false;
  ++flash_progress;
  if (disconnect_on_flash) {
    hvx_error = disconnect_on_flash;
  }
  if (pending_data && flash_error == NRF_SUCCESS) {
    assert(flash_offset + pending_size <= sizeof(flash_image));
    memcpy(flash_image + flash_offset, pending_data, pending_size);
    flash_offset += pending_size;
    ++writes;
  }
  completion(pending_data ? DATA_PACKET : START_PACKET, flash_error, (uint8_t *)pending_data);
  return NRF_SUCCESS;
}
uint32_t dfu_secure_start(uint32_t size, const uint8_t digest[32], bool bootloader) {
  assert(!pending);
  if (bootloader && !bootloader_staging_available()) {
    return NRF_ERROR_FORBIDDEN;
  }
  if (dfu_power_low()) return NRF_ERROR_FORBIDDEN; // single-bank start_packet()
  ++begins;
  image_size = size;
  memcpy(expected_hash, digest, 32);
  memset(flash_image, 0xff, sizeof(flash_image));
  flash_offset = pending_size = 0;
  pending_data                = NULL;
  pending                     = true;
  pending_elapsed_ms          = 0;
  ++flash_progress;
  return NRF_SUCCESS;
}
uint32_t dfu_data_pkt_handle(dfu_update_packet_t *packet) {
  assert(!pending);
  pending_data       = (const uint8_t *)packet->params.data_packet.p_data_packet;
  pending_size       = packet->params.data_packet.packet_length * 4;
  pending            = true;
  pending_elapsed_ms = 0;
  ++flash_progress;
  return NRF_SUCCESS;
}
uint32_t dfu_image_validate(void) {
  uint8_t      digest[32];
  sha256_ctx_t sha;
  sha256_init(&sha);
  sha256_update(&sha, flash_image, flash_offset);
  sha256_final(&sha, digest);
  ++finishes;
  return flash_offset == image_size && memcmp(digest, expected_hash, 32) == 0 ? NRF_SUCCESS : NRF_ERROR_INVALID_DATA;
}
uint32_t dfu_transport_ble_close(void) {
  ++closes;
  return NRF_SUCCESS;
}
bool bootloader_dfu_app_update_complete(void) {
  return settings_committed;
}
uint32_t dfu_image_activate(void) {
  ++activations;
  settings_ticks_left = 3;
  return NRF_SUCCESS;
}

#ifndef TEST_DUAL_GATT
uint32_t sd_ble_uuid_vs_add(const ble_uuid128_t *uuid, uint8_t *type) {
  (void)uuid;
  *type = BLE_UUID_TYPE_VENDOR_BEGIN;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_service_add(uint8_t type, const ble_uuid_t *uuid, uint16_t *handle) {
  (void)type;
  (void)uuid;
  *handle = 1;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_characteristic_add(uint16_t handle, const ble_gatts_char_md_t *md, const ble_gatts_attr_t *value,
                                         ble_gatts_char_handles_t *handles) {
  (void)handle;
  (void)value;
  handles->value_handle = md->char_props.notify ? 2 : 4;
  handles->cccd_handle  = md->char_props.notify ? 3 : 0;
  return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_hvx(uint16_t handle, const ble_gatts_hvx_params_t *params) {
  assert(handle == service.conn_handle);
  ++hvx_calls;
  if (hvx_error) {
    return hvx_error;
  }
  assert(*params->p_len <= sizeof(receipt));
  memcpy(receipt, params->p_data, *params->p_len);
  receipt_size = *params->p_len;
  return NRF_SUCCESS;
}
#endif
uint32_t sd_ble_gap_disconnect(uint16_t handle, uint8_t reason) {
  assert(handle == service.conn_handle);
  assert(reason == BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  ++disconnect_requests;
  // Completion is asynchronous: tests dispatch DISCONNECTED independently.
  return disconnect_result;
}

static void dispatch(ble_evt_t *event) {
  if (!setjmp(fault_return)) {
    secure_dfu_ble_event(&service, event);
  }
}
void test_ble_reset(void) {
  installed_fwid = 0xB6u;
  gpregret = 0;
  target_started = 0;
  accepted_packets = 0;
  diagnostic = DFU_UI_IDLE;
  cancel_permitted = true;
  low_power = false;
  completion = NULL;
  dfu_result = (dfu_result_t){0};
  dfu_current = dfu_previous = (dfu_diagnostic_t){0};
  staging_room = false;
  clear_receipts();
  fault_code = hvx_error = flash_error = clock_ticks = watchdog_feeds = 0;
  monotonic_ms = flash_progress = reset_requests = 0;
  flash_delay_ms = flash_progress_interval_ms = pending_elapsed_ms = 0;
  hvx_calls                                                        = 0;
  disconnect_requests = disconnect_result = 0;
  begins = writes = finishes = activations = closes = 0;
  settings_committed = false;
  settings_ticks_left = 0;
  image_size = flash_offset = pending_size = disconnect_on_flash = 0;
  pending = stall_flash  = false;
  reset_rtc_during_flash = false;
  pending_data           = NULL;
  receipt_size           = 0;
  memset(&service, 0, sizeof(service));
  assert(secure_dfu_ble_init(&service) == NRF_SUCCESS);
}
void test_ble_connection(bool connected) {
  ble_evt_t event               = {0};
  event.header.evt_id           = connected ? BLE_GAP_EVT_CONNECTED : BLE_GAP_EVT_DISCONNECTED;
  event.evt.gap_evt.conn_handle = 0;
  dispatch(&event);
}
void test_ble_write(uint16_t handle, const uint8_t *data, size_t size) {
  union {
    ble_evt_t event;
    uint8_t   bytes[sizeof(ble_evt_t) + 256];
  } buffer = {0};
  assert(size <= 244);
  ble_evt_t *event                 = &buffer.event;
  event->header.evt_id             = BLE_GATTS_EVT_WRITE;
  event->evt.gatts_evt.conn_handle = 0;
  ble_gatts_evt_write_t *write     = &event->evt.gatts_evt.params.write;
  write->handle                    = handle;
  write->op                        = handle == 4 ? BLE_GATTS_OP_WRITE_CMD : BLE_GATTS_OP_WRITE_REQ;
  write->len                       = (uint16_t)size;
  memcpy(write->data, data, size);
  receipt_size = 0;
  dispatch(event);
}
void test_ble_tx_complete(uint16_t count) {
  ble_evt_t event                                  = {0};
  event.header.evt_id                              = BLE_GATTS_EVT_HVN_TX_COMPLETE;
  event.evt.gatts_evt.params.hvn_tx_complete.count = count;
  dispatch(&event);
}
void test_ble_poll(uint32_t elapsed) {
  clock_ticks += elapsed;
  monotonic_ms += elapsed;
  if (!setjmp(fault_return)) {
    secure_dfu_ble_poll(&service);
  }
}
void test_ble_set_clock(uint32_t ticks) {
  clock_ticks = ticks;
}
void test_ble_ready(unsigned kind) {
  const uint16_t ids[] = {BLE_GATTS_EVT_EXCHANGE_MTU_REQUEST, BLE_GATTS_EVT_SYS_ATTR_MISSING,
                          BLE_GAP_EVT_CONN_SEC_UPDATE};
  assert(kind < sizeof(ids) / sizeof(ids[0]));
  ble_evt_t event     = {0};
  event.header.evt_id = ids[kind];
  dispatch(&event);
}
uint32_t test_ble_hvx_calls(void) {
  return hvx_calls;
}
void test_ble_hvx_error(uint32_t error) {
  hvx_error = error;
}
void test_ble_disconnect_result(uint32_t result) {
  disconnect_result = result;
}
uint32_t test_ble_disconnect_requests(void) {
  return disconnect_requests;
}
uint32_t test_ble_transport_closes(void) {
  return closes;
}
void test_ble_flash_error(uint32_t error) {
  flash_error = error;
}
void test_ble_disconnect_on_flash(uint32_t error) {
  disconnect_on_flash = error;
}
void test_ble_stall_flash(bool stall) {
  stall_flash = stall;
}
void test_ble_flash_timing(uint32_t delay_ms, uint32_t progress_interval_ms, bool reset_rtc) {
  flash_delay_ms             = delay_ms;
  flash_progress_interval_ms = progress_interval_ms;
  reset_rtc_during_flash     = reset_rtc;
}
void test_ble_set_monotonic(uint32_t now) {
  monotonic_ms = now;
}
uint32_t test_ble_monotonic(void) {
  return monotonic_ms;
}
uint32_t test_ble_resets(void) {
  return reset_requests;
}
bool test_ble_flash_pending(void) {
  return pending;
}
void test_ble_finish_pending(void) {
  (void)proc_soc();
}
uint32_t test_ble_fault(void) {
  return fault_code;
}
uint32_t test_ble_activations(void) {
  return activations;
}
uint32_t test_ble_begins(void) {
  return begins;
}
bool test_ble_flash_claimed(void) {
  return flash_started || completion != NULL;
}
uint32_t test_ble_writes(void) {
  return writes;
}
uint32_t test_ble_finishes(void) {
  return finishes;
}
uint32_t test_ble_watchdog_feeds(void) {
  return watchdog_feeds;
}
uint32_t test_ble_queued(void) {
  return queue_count;
}
uint32_t test_ble_tx_pending(void) {
  return tx_pending;
}
bool test_ble_failed(void) {
  return session.failed;
}
bool test_ble_completed(void) {
  return session.completed;
}
const uint8_t *test_ble_flash(void) {
  return flash_image;
}
size_t test_ble_receipt(uint8_t out[15]) {
  memcpy(out, receipt, receipt_size);
  return receipt_size;
}
