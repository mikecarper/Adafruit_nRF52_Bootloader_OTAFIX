#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SERIAL_DFU_EXIT_PACKET 6u
#define SERIAL_DFU_EXIT_PAYLOAD "\x06\x00\x00\x00" "OTAFIX-EXIT1"

static inline bool serial_dfu_exit_packet(uint8_t const *payload, uint32_t length) {
  return length == sizeof(SERIAL_DFU_EXIT_PAYLOAD) - 1u &&
         memcmp(payload, SERIAL_DFU_EXIT_PAYLOAD, sizeof(SERIAL_DFU_EXIT_PAYLOAD) - 1u) == 0;
}
