#pragma once
#include <stdint.h>
#include "dfu_status.h"

// Diagnostic only. The high half is a tag, followed by transport, outcome
// and a one-byte reason. A torn or uninitialised pair is never reported.
enum {
  DFU_SAVED = 1, DFU_INTERRUPTED, DFU_REJECTED, DFU_ROLLED_BACK,
  DFU_CANCELLED, DFU_COPY_REQUESTED, DFU_TRIAL, DFU_CONFIRMED, DFU_LOADER_INSTALLED
};
typedef struct {
  uint32_t value, inverse;
} dfu_result_t;
extern volatile dfu_result_t dfu_result;

static inline uint32_t dfu_result_read(volatile const dfu_result_t *record) {
  uint32_t word = record->value;
  return (word >> 16) == 0x52d4u && record->inverse == ~word ? word : 0;
}

static inline void dfu_record(uint8_t transport, uint8_t outcome, uint8_t reason) {
  uint32_t word = 0x52d40000u | (transport << 12) | (outcome << 8) | reason;
  dfu_result.value = word;
  dfu_result.inverse = ~word;
}

// Reserve only the tail of MeshCore's retained area. The bootloader keeps
// its own copy above SoftDevice RAM while in DFU. Exchange at the application
// boundary only, before BLE starts and after it has shut down.
typedef struct {
  uint32_t attempt;
  dfu_result_t result;
} dfu_handoff_t;
#define DFU_HANDOFF ((volatile dfu_handoff_t *)0x20006084u)
#define DFU_APP_ATTEMPT 0xb81cf340u
#define DFU_APP_HEALTHY (DFU_APP_ATTEMPT + 3u)

static inline uint32_t dfu_take_handoff(volatile dfu_handoff_t *handoff) {
  uint32_t attempt = handoff->attempt;
  if (attempt - DFU_APP_ATTEMPT <= 3u) {
    handoff->attempt = 0;
    uint32_t word = dfu_result_read(&handoff->result);
    uint8_t outcome = (word >> 8) & 15;
    if (attempt == DFU_APP_HEALTHY && (outcome == DFU_SAVED || outcome == DFU_TRIAL)) {
      dfu_record((word >> 12) & 15, DFU_CONFIRMED, 0);
    } else {
      dfu_result.value = word;
      dfu_result.inverse = ~word;
    }
  }
  return attempt;
}

static inline void dfu_arm_handoff(volatile dfu_handoff_t *handoff, unsigned failures) {
  handoff->result.value = dfu_result.value;
  handoff->result.inverse = dfu_result.inverse;
  handoff->attempt = DFU_APP_ATTEMPT + failures;
}
