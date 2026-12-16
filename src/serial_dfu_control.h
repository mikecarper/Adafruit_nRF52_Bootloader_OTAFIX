#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ota_delta.h"

#define SERIAL_DFU_EXIT_PACKET 6u
#define SERIAL_DFU_EXIT_PAYLOAD "\x06\x00\x00\x00" "OTAFIX-EXIT1"

// Unsequenced HCI type 13. A capability query never enters the DFU command queue.
#define SERIAL_DFU_IMAGE_QUERY "\x2e\x0d\x00\xc5"
#define SERIAL_DFU_PROFILE_QUERY "\x2d\x0d\x00\xc6"
#define SERIAL_DFU_INFO_QUERY "\x2c\x0d\x00\xc7"
#define SERIAL_DFU_CAPABILITY_QUERY "\x2b\x0d\x00\xc8"
enum {
  SERIAL_DFU_CAN_BOOT_CURRENT = 1u,
  SERIAL_DFU_CAN_BOOT_SLOTS = 2u,
  SERIAL_DFU_CAN_QUAD_TAP = 4u
};
uint8_t const *bootloader_dfu_capability_reply(void);

#ifdef MOTA_DUAL_BOOT_ENABLED
#define SERIAL_DFU_SLOT_PREFIX "\x06\x00\x00\x00" "OTAFIX-SLOT"
#endif

static inline bool serial_dfu_exit_packet(uint8_t const *payload, uint32_t length) {
  if (length != sizeof(SERIAL_DFU_EXIT_PAYLOAD) - 1u) return false;
#ifdef MOTA_DUAL_BOOT_ENABLED
  if ((payload[length - 1u] == 'A' || payload[length - 1u] == 'B') &&
      memcmp(payload, SERIAL_DFU_SLOT_PREFIX, sizeof(SERIAL_DFU_SLOT_PREFIX) - 1u) == 0) return true;
#endif
  return memcmp(payload, SERIAL_DFU_EXIT_PAYLOAD, length) == 0;
}
