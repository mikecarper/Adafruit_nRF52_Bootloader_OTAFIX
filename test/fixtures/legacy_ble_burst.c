// Run the actual Legacy accumulator, RX pool, first-page gate and event pump
// with a delayed flash queue. The Python harness inserts production sources.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "nrf_error.h"

#define __ALIGN(n) __attribute__((aligned(n)))
#define CODE_PAGE_SIZE 4096u
#define DFU_BANK_0_REGION_START 0x26000u
#define DFU_UPDATE_APP 4
#define DATA_PACKET 4
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define VERIFY_PARAM_NOT_NULL(p) assert(p)
#define VERIFY_SUCCESS(e) assert((e) == NRF_SUCCESS)
#define APP_ERROR_CHECK(e) VERIFY_SUCCESS(e)
#define PRINTF(...)
#define is_word_aligned(p) (((uintptr_t)(p) & 3u) == 0)
#define bootloader_image_vectors_valid(...) true
#define bootloader_dfu_activity_mark()
/* DEFINITIONS */

typedef struct { unsigned unused; } ble_dfu_t;
typedef struct { struct { struct { uint16_t len; uint8_t *p_data; } ble_dfu_pkt_write; } evt; } ble_dfu_evt_t;
static ble_dfu_t service;
enum { BURST_BYTES = 32 * 243 };
static uint8_t payload[4 * CODE_PAGE_SIZE + 4], m_first_page[CODE_PAGE_SIZE], *mp_rx_buffer, *mp_final_packet;
static bool m_pkt_rcpt_notif_enabled = true, m_waiting_for_first_page = true;
#define m_sd_prefix 0u
static uint16_t m_pkt_notif_target = 16, m_pkt_notif_target_cnt = 16;
static uint32_t m_num_of_firmware_bytes_rcvd, m_data_received, m_image_size = 8192;
static dfu_start_packet_t m_start_packet = {.dfu_update_mode = DFU_UPDATE_APP};
enum { DFU_STATE_RDY, DFU_STATE_RX_INIT_PKT, DFU_STATE_RX_DATA_PKT, DFU_STATE_INIT_ERROR, DFU_STATE_PREPARING };
static unsigned m_dfu_state = DFU_STATE_RX_DATA_PKT;
static unsigned error, receipt, erases, queued, completed, written, ticks;
static bool warning, low, stalled, crossing, dispatch;
static struct { uint8_t *ptr; unsigned length; } writes[1024];

static uint32_t board_millis(void) { return ticks; }
static bool dfu_power_low(void) { return low; }
static void prepare(uint32_t size) { assert(size == m_image_size); ++erases; }
static struct { void (*prepare)(uint32_t); } m_functions = {prepare};
static void release(uint32_t type, uint32_t result, uint8_t *buffer) {
  assert(type == DATA_PACKET && result == NRF_SUCCESS);
  assert(hci_mem_pool_rx_consume(buffer) == NRF_SUCCESS);
}
static void (*m_data_pkt_cb)(uint32_t, uint32_t, uint8_t *) = release;
static uint32_t store_data(uint8_t *ptr, uint32_t length, uint32_t offset) {
  assert(queued < sizeof(writes) / sizeof(writes[0]));
  assert(offset == (ptr == m_first_page ? 0 : m_data_received));
  assert(offset + length <= m_image_size);
  writes[queued].ptr = ptr;
  writes[queued++].length = length;
  return NRF_SUCCESS;
}
static unsigned disconnects, responses;
static bool backlog;
#define IS_CONNECTED() true
static void disconnect_peer(void) { ++disconnects; }
static void restore_ble_connection_policy(void) {}
typedef unsigned ble_dfu_resp_val_t;
enum { BLE_DFU_RECEIVE_APP_PROCEDURE = 3 };
static unsigned nrf_err_code_translate(unsigned code, unsigned procedure) {
  assert(procedure == BLE_DFU_RECEIVE_APP_PROCEDURE);
  return code;
}
static uint32_t ble_dfu_response_send(ble_dfu_t *dfu, unsigned procedure, unsigned code) {
  assert(dfu == &service && procedure == BLE_DFU_RECEIVE_APP_PROCEDURE);
  ++responses;
  error = code;
  return backlog ? NRF_ERROR_NO_MEM : NRF_SUCCESS;
}
/* ERROR NOTIFY */
static uint32_t ble_dfu_pkts_rcpt_notify(ble_dfu_t *service, uint32_t count) {
  (void)service;
  if (backlog) return NRF_ERROR_NO_MEM;
  receipt = count;
  return NRF_SUCCESS;
}
static inline bool pstorage_write_pending(void) { return completed < queued; }
static inline uint32_t pstorage_progress_get(void) { return completed; }
static void otafix_system_reset(void) {
  assert(stalled && ticks >= 10000 && ticks < 16000 && !completed && receipt == 3888);
  exit(0);
}
static uint32_t proc_soc(void) {
  if (warning) {
    low = true;
    warning = false;
    return NRF_SUCCESS;
  }
  if (!pstorage_write_pending()) return NRF_ERROR_NOT_FOUND;
  // Two completions take 16s together. Only a live completion extends the wait.
  ticks += 4000;
  assert(stalled || ticks <= 8000 * (completed + 1));
  if (stalled || ticks % 8000) return NRF_ERROR_NOT_FOUND;
  uint8_t *ptr = writes[completed].ptr;
  unsigned length = writes[completed++].length;
  assert(!memcmp(ptr, payload + written, length));
  written += length;
  if (ptr != m_first_page) release(DATA_PACKET, NRF_SUCCESS, ptr);
  return NRF_SUCCESS;
}
/* DATA */
static void send_packet(unsigned index) {
  ble_dfu_evt_t event = {.evt.ble_dfu_pkt_write = {.len = 243, .p_data = payload + 243 * index}};
  app_data_process(&service, &event);
}
static uint32_t proc_ble(void) {
  assert(dispatch);
  if (!crossing) return NRF_ERROR_NOT_FOUND;
  crossing = false;
  send_packet(16);
  return NRF_SUCCESS;
}
/* DISPATCH */
// Exercise every ATT payload width, including unaligned packets and the
// final partial packet. Delay flash completions until the receiver needs
// space so a reused buffer or an early erase will fail the comparison.
static void check_stream(unsigned size, unsigned width, unsigned interval) {
  assert(hci_mem_pool_open() == NRF_SUCCESS);
  m_image_size = m_reported_image_size = size;
  m_pkt_rcpt_notif_enabled = interval != 0;
  m_pkt_notif_target = m_pkt_notif_target_cnt = interval;
  m_waiting_for_first_page = true;
  m_accum_active = false;
  m_accum_len = 0;
  m_num_of_firmware_bytes_rcvd = m_data_received = 0;
  m_dfu_state = DFU_STATE_RX_DATA_PKT;
  mp_final_packet = mp_rx_buffer = NULL;
  error = receipt = erases = queued = completed = written = ticks = 0;
  unsigned offset = 0, packets = 0;
  while (offset < size) {
    unsigned length = MIN(width, size - offset);
    ble_dfu_evt_t event = {.evt.ble_dfu_pkt_write = {.len = length, .p_data = payload + offset}};
    app_data_process(&service, &event);
    offset += length;
    ++packets;
    assert(!error && m_data_received <= offset);
    assert(erases == (m_data_received >= MIN(size, CODE_PAGE_SIZE)));
    if (interval && packets % interval == 0 && offset < size) assert(receipt == offset);
  }
  assert(queued && mp_final_packet && mp_final_packet == writes[queued - 1].ptr);
  while (pstorage_write_pending()) proc_soc();
  assert(written == size && m_rx_buffer_queue.free_window_count == HCI_RX_BUF_QUEUE_SIZE);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  for (unsigned i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)((i * 23u) ^ (i >> 6));
  if (!strcmp(argv[1], "widths")) {
    const unsigned sizes[] = {4092, 4096, 4100, 8192, sizeof(payload)};
    const unsigned intervals[] = {0, 1, 4, 8, 12, 16, 32};
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
      for (unsigned p = 0; p < sizeof(intervals) / sizeof(intervals[0]); ++p)
        for (unsigned width = 20; width <= 244; ++width)
          check_stream(sizes[s], width, intervals[p]);
    return 0;
  }
  stalled = !strcmp(argv[1], "stall");
  assert(hci_mem_pool_open() == NRF_SUCCESS);
  m_reported_image_size = m_image_size;
  if (!strcmp(argv[1], "receipts")) {
    backlog = true;
    for (unsigned i = 0; i < 32; ++i) send_packet(i);
    assert(disconnects == 1 && !receipt && !erases && !queued);
    assert(m_data_received == 3888 && m_accum_len == 0);
    return 0;
  }
  for (unsigned i = 0; i < 16; ++i) send_packet(i);
  assert(!erases && !queued && receipt == 3888);
  if (!strcmp(argv[1], "power") || !strcmp(argv[1], "backlog")) {
    backlog = !strcmp(argv[1], "backlog");
    warning = crossing = dispatch = true;
    proc_sd_task(NULL, 0);
    assert(low && !crossing && !erases && !queued && error == NRF_ERROR_FORBIDDEN);
    // The remaining write commands are already in flight. No duplicate
    // replies, new PRNs or writes, even if the radio queue later drains.
    for (unsigned i = 17; i < 32; ++i) send_packet(i);
    assert(disconnects == (unsigned)backlog && responses == 1);
    low = backlog = false;
    send_packet(32);
    assert(responses == 1 && receipt == 3888 && !erases && !queued);
    assert(m_data_received == 3888 && m_num_of_firmware_bytes_rcvd == 3888);
    assert(!m_accum_len && !mp_final_packet && m_reported_image_size == m_image_size);
    assert(m_rx_buffer_queue.free_window_count == HCI_RX_BUF_QUEUE_SIZE);
    return 0;
  }
  // 16 x 243 bytes produces 16 x 240 bytes plus a final 48-byte PRN flush.
  for (unsigned i = 16; i < 32; ++i) send_packet(i);
  assert(!error);
  assert(!stalled && erases == 1 && receipt == BURST_BYTES);
  assert(completed == 2 && ticks == 16000);
  while (pstorage_write_pending()) proc_soc();
  assert(written == BURST_BYTES && m_rx_buffer_queue.free_window_count == HCI_RX_BUF_QUEUE_SIZE);
  return 0;
}
