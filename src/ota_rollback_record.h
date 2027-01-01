#ifndef MOTA_ROLLBACK_RECORD_H
#define MOTA_ROLLBACK_RECORD_H

#include <stddef.h>
#include <stdint.h>
#include "crc32.h"

// Application and OTAFIX share this flash record. Only the phase word changes
// after publication, by clearing bits so the bootloader need not erase the page.
#define MOTA_ROLLBACK_MAGIC          0x3152424Du
#define MOTA_SETTINGS_SWAP_MAGIC     0x3352424Du
#define MOTA_SETTINGS_SWAP_STEPS     21u
#define MOTA_SLOT_TRIAL_MAGIC        0x3252424Du
#define MOTA_SLOT_TRIAL_CAPABILITY   "MC2TRBL1"
#define MOTA_SLOT_PROMOTED           0xFFFFFFD0u
#define MOTA_ROLLBACK_LEGACY_PAGE    0x000D3000u
#define MOTA_ROLLBACK_EXPANDED_PAGE  0x000EC000u
#define MOTA_ROLLBACK_READY          UINT32_MAX
#define MOTA_ROLLBACK_INSTALLING     0xFFFFFFFEu
#define MOTA_ROLLBACK_TRIAL          0xFFFFFFFCu
#define MOTA_ROLLBACK_RUNNING        0xFFFFFFF8u
#define MOTA_ROLLBACK_DONE           0xFFFFFFF0u
#define MOTA_ROLLBACK_FAILED         0xFFFFFFE0u
// User-selected firmware uses the same sealed source descriptor. These phases
// are distinct from trial rollback and only clear bits at each transition.
#define MOTA_SLOT_ARMED              0xFFFFFFFDu
// Explicitly selected from DFU with an invalid application bank. The source
// still has to pass the full image and vector checks before copying starts.
#define MOTA_SLOT_RECOVER_ARMED      0xFFFFFFFBu
#define MOTA_SLOT_COPYING            0xFFFFFFF9u
#define MOTA_DUAL_BOOT_CAPABILITY    "MC2SLOT1"
#define MOTA_ROLLBACK_CAPABILITY     "MOTARBK1"
#define MOTA_ROLLBACK_APP_CAPABILITY "MOTAOKB1"

typedef struct {
  uint32_t magic;
  uint32_t media;        // GPREGRET2 staging selector
  uint32_t offset;       // NOR byte offset, or first contiguous SD sector
  uint32_t previous_size;
  uint32_t next_size;
  uint8_t previous_hash[32];
  uint8_t next_hash[32];
  uint32_t crc32;
  uint32_t phase;
} mota_rollback_record_t;

typedef char mota_rollback_record_size_must_be_92
    [(sizeof(mota_rollback_record_t) == 92u) ? 1 : -1];

static inline uint32_t mota_rollback_crc(const mota_rollback_record_t* record) {
  return otafix_crc32_update(0, (const uint8_t*)record,
                             offsetof(mota_rollback_record_t, crc32));
}

static inline int mota_rollback_valid(const mota_rollback_record_t* record,
                                      uint32_t base, uint32_t page) {
  if ((page != MOTA_ROLLBACK_LEGACY_PAGE && page != MOTA_ROLLBACK_EXPANDED_PAGE) ||
      base > page - 56u) return 0;
  const uint32_t span = page - base - 56u;
  return (record->magic == MOTA_ROLLBACK_MAGIC
#if defined(MOTA_DUAL_BOOT_ENABLED) && !defined(MOTA_WHOLE_BANKS)
          || record->magic == MOTA_SLOT_TRIAL_MAGIC
          || (record->magic == MOTA_SETTINGS_SWAP_MAGIC && page == MOTA_ROLLBACK_LEGACY_PAGE)
#endif
         ) &&
         record->previous_size - 56u <= span && record->next_size - 56u <= span &&
         record->offset != 0u && record->crc32 == mota_rollback_crc(record);
}

static inline int mota_rollback_should_restore(uint32_t phase) {
  return phase == MOTA_ROLLBACK_INSTALLING || phase == MOTA_ROLLBACK_RUNNING;
}

#endif
