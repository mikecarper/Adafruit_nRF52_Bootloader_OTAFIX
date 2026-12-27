/* Expand only this bootloader's build-time code image, before entering main.
 * The application and staging media never supply compressed executable code. */
#define OTAFIX_CRC32_IMPLEMENTATION
#include "crc32.h"
#include "dfu_entry.h"
#include "watchdog.h"
#include "packed_upkr.h"
#include "nrf.h"

extern uint8_t __ram_code_start[], __ram_code_end[];
extern const uint8_t __packed_start[] __attribute__((aligned(4)));
extern const uint8_t __packed_limit[];

#ifndef MOTA_GP37_LOCAL_PACK
// The packer selects the Thumb BCJ filter when this decoder is linked.
// Reconstruct PC-relative BL immediates in-place before checking the raw CRC.
static __attribute__((noinline, used)) void packed_boot_restore_thumb_calls(uint16_t *code,
                                                                           unsigned halfwords) {
  for (unsigned i = 0; i + 1 < halfwords; ++i) {
    // A matched call advances by two halfwords and can skip a boundary.
    if ((i & 2047u) < 2u) otafix_watchdog_feed();
    if (code[i] >> 11 != 0x1eu || code[i + 1] >> 11 != 0x1fu) continue;
    unsigned target = ((code[i] & 0x7ffu) << 11) | (code[i + 1] & 0x7ffu);
    unsigned offset = target - (i + 2u); // Thumb PC is four bytes ahead.
    code[i] = 0xf000u | ((offset >> 11) & 0x7ffu);
    code[i + 1] = 0xf800u | (offset & 0x7ffu);
    ++i;
  }
}
#endif

void packed_boot_init(void) {
  // The linker aligns .packed_image to four bytes, so its six-byte header
  // can be loaded without the startup memcpy helper.
  const uint8_t *input = __builtin_assume_aligned(__packed_start, 4);
  const unsigned int size = (uintptr_t)__ram_code_end - (uintptr_t)__ram_code_start;
  uint32_t expected_crc;
  uint16_t stored;
  otafix_watchdog_feed();

  // Cover unpacking, app validation and the delay with the same first tap.
  // RESETREAS is sticky. A mixed pin/fault reason may be a stale pin bit
  // plus a new watchdog or software reset. Do not count that ambiguous edge.
  // Clear only its pin bit (write one to clear), then require two fresh pin
  // edges before selecting DFU.
  volatile uint32_t *const tap = (volatile uint32_t *)DFU_DBL_RESET_MEM;
  uint32_t const previous = *tap;
  uint32_t const marker = previous - DFU_DBL_RESET_FRESH;
  uint32_t const reason = NRF_POWER->RESETREAS;
  if ((reason & POWER_RESETREAS_RESETPIN_Msk) && !NRF_POWER->GPREGRET && previous != DFU_DBL_RESET_APP) {
    uint32_t next;
    if (marker <= DFU_DBL_RESET_MIXED - DFU_DBL_RESET_FRESH ||
        reason != POWER_RESETREAS_RESETPIN_Msk) {
      NRF_POWER->RESETREAS = POWER_RESETREAS_RESETPIN_Msk;
      next = marker <= DFU_DBL_RESET_MIXED - DFU_DBL_RESET_FRESH
                 ? (marker - 1u) & 3u : DFU_DBL_RESET_MIXED - DFU_DBL_RESET_FRESH;
    } else {
      next = marker <= DFU_DBL_RESET_MAGIC - DFU_DBL_RESET_FRESH
                 ? DFU_DBL_RESET_MAGIC - DFU_DBL_RESET_FRESH
                 : DFU_DBL_RESET_EARLY - DFU_DBL_RESET_FRESH;
    }
    *tap = DFU_DBL_RESET_FRESH + next;
  } else if (marker <= DFU_DBL_RESET_MAGIC - DFU_DBL_RESET_FRESH) {
    *tap = 0;
  }

  if ((uintptr_t)__packed_limit - (uintptr_t)input < sizeof(expected_crc) + sizeof(stored)) goto invalid;
  __builtin_memcpy(&expected_crc, input, sizeof(expected_crc));
  input += sizeof(expected_crc);
  __builtin_memcpy(&stored, input, sizeof(stored));
  input += sizeof(stored);
  if (!stored || stored > (uintptr_t)__packed_limit - (uintptr_t)input ||
      !packed_boot_upkr(__ram_code_start, size, input, stored))
    goto invalid;

#ifdef MOTA_GP37_LOCAL_PACK
  packed_boot_restore_thumb_calls((uint16_t *)__ram_code_start, size / 2, false);
#else
  packed_boot_restore_thumb_calls((uint16_t *)__ram_code_start, size / 2);
#endif
  uint32_t crc = 0;
  for (unsigned int offset = 0; offset < size; offset += 4096u) {
    unsigned int count = size - offset;
    if (count > 4096u) count = 4096u;
    otafix_watchdog_feed();
    crc = otafix_crc32_update(crc, __ram_code_start + offset, count);
  }
  if (crc == expected_crc) {
    __DSB();
    __ISB();
    SystemInit();
    return;
  }
invalid:
  /* Never branch into partially expanded code. */
  NVIC_SystemReset();
}
