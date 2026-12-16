#include "sdk_common.h"
#include "crc16.h"
#include "hci_slip.h"
#include "hci_transport.h"
#include "serial_dfu_control.h"
#include "dfu_recovery.h"
dfu_diagnostic_t dfu_previous = {.transport = DFU_DIAG_SECURE, .received = 0xc0db};
dfu_ui_state_t board_dfu_last_error(void) { return DFU_UI_LINK_LOST; }
void bootloader_dfu_profile(uint8_t *out) { out[0] = 1; out[4] = 0xdb; }
void bootloader_dfu_info(uint8_t *out) { out[0] = 1; out[1] = DFU_SERIAL; }
static unsigned image_reads;
void bootloader_dfu_image_info(uint8_t *out) {
  ++image_reads;
  memcpy(out, (uint8_t[]){1, 9, 0, 0, 0xc0, 1, 0, 0, 1, 2, 3, 0xdb}, 12);
}
#include <string.h>

static uint8_t input[64], output[64];
static unsigned input_size, input_read, output_size, delivered, controls;
static bool cdc_full;
static bool uf2_active;
static bool bootloader_dfu_control_idle(void) { return !uf2_active; }
#include "capability_reply.inc"
#ifdef NRF52832_XXAA
static const uint8_t payload[] = {4, 0, 0, 0};
#else
static const uint8_t payload[] = {1, 0xc0, 0xdb, 0}; // Exercise both SLIP escape codes.
#endif
static bool defer;
static uint8_t *deferred;

unsigned tud_cdc_available(void) { return input_size - input_read; }
bool uf2_file_write_active(void) { return uf2_active; }
void tud_cdc_read_flush(void) { input_read = input_size; }
int32_t tud_cdc_read_char(void) { return input[input_read++]; }
bool tud_cdc_write_char(char c) {
  if (cdc_full) return false;
  assert(output_size < sizeof(output));
  output[output_size++] = (uint8_t)c;
  return true;
}

static void feed(const uint8_t *packet, unsigned len) {
  input_size = input_read = 0;
  input[input_size++] = 0xc0;
  for (unsigned i = 0; i < len; ++i) {
    if (packet[i] == 0xc0 || packet[i] == 0xdb) {
      input[input_size++] = 0xdb;
      input[input_size++] = packet[i] == 0xc0 ? 0xdc : 0xdd;
    } else {
      input[input_size++] = packet[i];
    }
  }
  input[input_size++] = 0xc0;
  hci_slip_process_pending_rx();
  assert(input_read == input_size);
}

static void vendor_payload(unsigned seq, bool corrupt, const uint8_t *data, unsigned length) {
  uint8_t packet[64] = {0xc0 | seq, 0x0e | (length << 4), length >> 4, 0};
  unsigned size = 4 + length + 2;
  assert(size <= sizeof(packet));
  packet[3] = -(packet[0] + packet[1] + packet[2]);
  memcpy(packet + 4, data, length);
  uint16_t crc = crc16_compute(packet, size - 2, NULL);
  uint16_encode(crc ^ (unsigned)corrupt, packet + size - 2);
  feed(packet, size);
}

static void vendor(unsigned seq, bool corrupt) {
  vendor_payload(seq, corrupt, payload, sizeof(payload));
}

static void on_packet(hci_transport_evt_t event) {
  uint8_t *data;
  uint16_t length;
  assert(event.evt_type == HCI_TRANSPORT_RX_RDY);
  assert(hci_transport_rx_pkt_extract(&data, &length) == NRF_SUCCESS);
  bool const control = serial_dfu_exit_packet(data, length);
  assert(control || (length == sizeof(payload) && memcmp(data, payload, length) == 0));
  if (!control && defer) { assert(!deferred); deferred = data; ++delivered; return; }
  assert(hci_transport_rx_pkt_consume(data, true) == NRF_SUCCESS);
  if (control) ++controls;
  else ++delivered;
}

static void expect_ack(unsigned next) {
  uint8_t expected[] = {0xc0, next << 3, 0, 0, -(next << 3), 0xc0};
  assert(output_size == sizeof(expected) && memcmp(output, expected, sizeof(expected)) == 0);
  output_size = 0;
}

#ifndef HCI_DFU_RECEIVE_ONLY
static unsigned tx_done;
static void on_tx(hci_transport_tx_done_result_t result) {
  assert(result == HCI_TRANSPORT_TX_DONE_SUCCESS);
  ++tx_done;
}
#endif

int main(void) {
  assert(hci_transport_open() == NRF_SUCCESS);
  assert(hci_transport_evt_handler_reg(on_packet) == NRF_SUCCESS);
  const uint8_t host_ack[] = {0x10, 0, 0, 0xf0};
  feed(host_ack, sizeof(host_ack));
  uint8_t query[] = {0x2b, 13, 0, 0xc8, 0};
  const uint8_t flags = 0x40 | EXPECT_CONTROLS;
  const uint8_t reply[] = {0xc0, flags, 13, 0, (uint8_t)-(flags + 13), 0xc0};
  feed(query, 4);
  assert(output_size == sizeof(reply) && memcmp(output, reply, sizeof(reply)) == 0);
  output_size = 0;
  const uint8_t info[] = SERIAL_DFU_INFO_QUERY;
  feed(info, 4);
  assert(output_size >= 30 && output[1] == 0x50 && output[2] == 0x8d && output[3] == 1 && output[4] == 0x22);
  assert(output[5] == 1 && output[6] == DFU_SERIAL && output[17] == 1 && output[18] == DFU_UI_LINK_LOST);
  assert(output[output_size - 1] == 0xc0 && !controls && !delivered);
  output_size = 0;
  const uint8_t profile[] = SERIAL_DFU_PROFILE_QUERY;
  feed(profile, 4);
  assert(output_size == 19 && output[1] == 0x51 && output[2] == 0xcd && output[4] == 0xe2);
  assert(output[5] == 1 && output[9] == 0xdb && output[10] == 0xdd && !controls && !delivered);
  output_size = 0;
  const uint8_t image[] = {0x2e, 13, 0, 0xc5, 0};
  const uint8_t image_reply[] = {0xc0, 0x52, 0xcd, 0, 0xe1, 1, 9, 0, 0, 0xdb, 0xdc, 1, 0, 0, 1, 2, 3, 0xdb, 0xdd, 0xc0};
  feed(image, 4);
  assert(output_size == sizeof(image_reply) && memcmp(output, image_reply, sizeof(image_reply)) == 0);
  output_size = 0;
  feed(image, 3);
  feed(image, 5);
  feed((const uint8_t[]){0x2e, 13, 0, 0xc4}, 4);
  feed(query, 3);
  feed(query, 5);
  for (unsigned i = 0; i < 4; ++i) {
    query[i] ^= 0x10;
    feed(query, 4);
    query[i] ^= 0x10;
  }
  // A different selector with a valid checksum must not reply with boot controls.
  feed((const uint8_t[]){0x2a, 13, 0, 0xc9}, 4);
  uf2_active = true;
  feed(image, 4);
  assert(image_reads == 1);
  feed(info, 4);
  feed(query, 4);
  uf2_active = false;
  assert(!output_size && !controls && !delivered);
  const uint8_t exit_payload[] = SERIAL_DFU_EXIT_PAYLOAD;
  vendor_payload(0, true, exit_payload, sizeof(exit_payload) - 1);
  assert(output_size == 0 && controls == 0);
  uint8_t malformed[sizeof(exit_payload)];
  memcpy(malformed, exit_payload, sizeof(malformed));
  for (unsigned byte = 0; byte < sizeof(exit_payload) - 1; ++byte) {
    malformed[byte] ^= 1;
    vendor_payload(0, false, malformed, sizeof(exit_payload) - 1);
    expect_ack(1);
    assert(controls == 0);
    malformed[byte] ^= 1;
  }
  vendor_payload(0, false, exit_payload, sizeof(exit_payload) - 2);
  expect_ack(1);
  vendor_payload(0, false, exit_payload, sizeof(exit_payload));
  expect_ack(1);
  assert(controls == 0);
  // A valid control is delivered without advancing the normal receive state.
  vendor_payload(0, false, exit_payload, sizeof(exit_payload) - 1);
  expect_ack(1);
  assert(controls == 1 && delivered == 0);
  uint8_t slot[] = "\x06\0\0\0" "OTAFIX-SLOTA";
  for (unsigned i = 0; i < 2; ++i) {
    slot[15] = 'A' + i;
    vendor_payload(0, true, slot, sizeof(slot) - 1); assert(output_size == 0);
    vendor_payload(0, false, slot, sizeof(slot) - 1); expect_ack(1);
#ifdef MOTA_DUAL_BOOT_ENABLED
    assert(controls == 2 + i);
#else
    assert(controls == 1);
#endif
  }
  vendor(1, true);
  assert(output_size == 0 && delivered == 0);
  uf2_active = true;
  vendor(1, false);
  assert(delivered == 0 && output_size == 0);
  uf2_active = false;
  // A policy rejection releases its buffer without acknowledging sequence 1.
  // A new acceptable START can use sequence 1 on the same open transport.
  defer = true;
  vendor(1, false);
  assert(deferred && !output_size && delivered == 1);
  assert(hci_transport_rx_pkt_consume(deferred, false) == NRF_SUCCESS && !output_size);
  deferred = NULL;
  delivered = 0;
  const unsigned initial_controls = controls;
  for (unsigned i = 1; i <= 10; ++i) {
    unsigned seq = i & 7u, next = (seq + 1u) & 7u;
    defer = true;
    vendor(seq, false);
    assert(deferred && !output_size && delivered == i);
    vendor(seq, false); // host retries before page erase completes
    assert(!output_size && delivered == i);
    assert(hci_transport_rx_pkt_consume(deferred, true) == NRF_SUCCESS);
    deferred = NULL;
    defer = false;
    expect_ack(next);
    assert(delivered == i);
    vendor_payload(0, false, exit_payload, sizeof(exit_payload) - 1);
    expect_ack(next);
    assert(controls == i + initial_controls);
    // A host that lost that ACK repeats its packet. Re-ACK without redelivery.
    vendor(seq, false);
    expect_ack(next);
    assert(delivered == i);
  }
#ifndef HCI_DFU_RECEIVE_ONLY
  // The regular SDK build still sends an outbound reliable application packet.
  uint8_t *tx;
  assert(hci_transport_tx_done_register(on_tx) == NRF_SUCCESS);
  assert(hci_transport_tx_alloc(&tx) == NRF_SUCCESS);
  memcpy(tx, payload, sizeof(payload));
  assert(hci_transport_pkt_write(tx, sizeof(payload)) == NRF_SUCCESS);
  assert(output_size >= 12 && output[0] == 0xc0 && output[output_size - 1] == 0xc0);
  assert(tx_done == 0);
  feed(host_ack, sizeof(host_ack));
  assert(tx_done == 1 && hci_transport_tx_free() == NRF_SUCCESS);
#endif
  // A full CDC FIFO leaves the original SLIP encoder owning its in-flight
  // ACK. A second writer must see backpressure, even in receive-only builds.
  cdc_full = true;
  output_size = 0;
  vendor(3, false);
  assert(delivered == 11 && output_size == 0);
  feed(image, 4);
  assert(image_reads == 1 && output_size == 0);
  assert(hci_slip_write(host_ack, sizeof(host_ack)) == NRF_ERROR_NO_MEM);
  assert(hci_transport_close() == NRF_SUCCESS);
  return 0;
}
