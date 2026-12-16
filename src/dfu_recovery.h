#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "dfu_result.h"

// Both reports fit one ATT notification at the minimum MTU.
enum {
  DFU_CURRENT = 1, DFU_SLOT_A = 2, DFU_SLOT_B = 4,
  DFU_LEGACY_BLE = 8, DFU_SECURE_BLE = 16, DFU_SERIAL = 32, DFU_UF2 = 64, DFU_SIGNED = 128
};
enum { DFU_IDLE = 1, DFU_BOOT_LOOP = 2, DFU_LOW_POWER = 4 };
extern bool dfu_boot_loop;
extern uint8_t dfu_boot_context[2];
void bootloader_dfu_info(uint8_t *out);
void bootloader_dfu_profile(uint8_t *out);
/** Read-only 12-byte v1 image report. Flags at +1: valid app, erase utility,
 * pending SoftDevice update, digest present. Boot context at +2 and +3.
 * LE size at +4 and CRC32 at +8. */
void bootloader_dfu_image_info(uint8_t *out);
bool bootloader_dfu_can_cancel(void);
bool bootloader_dfu_can_start(uint8_t target);
void bootloader_dfu_start_target(uint8_t target);
void board_dfu_keep_error(void);

static inline void dfu_diagnostic_payload(uint8_t *out) {
  out[0] = 1;
  out[1] = board_dfu_last_error();
#ifdef DUAL_BLE_DFU
  out[2] = dfu_previous.transport;
  out[3] = dfu_previous.phase;
  memcpy(out + 4, &dfu_previous.received, 4);
  memcpy(out + 8, &dfu_previous.total, 4);
#else
  memset(out + 2, 0, 10);
#endif
}

// Only an application handoff arms the next attempt. A bootloader reset,
// pin reset, normal restart or missing retention starts a fresh sequence.
static inline unsigned dfu_app_failures(uint32_t attempt, bool fault) {
  return fault && attempt - DFU_APP_ATTEMPT < 3 ? attempt - DFU_APP_ATTEMPT + 1 : 0;
}
