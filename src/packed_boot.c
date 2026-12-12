/* Expand only this bootloader's build-time code image, before entering main.
 * The application and staging media never supply compressed executable code. */
#define OTAFIX_CRC32_IMPLEMENTATION
#include "crc32.h"
#include "watchdog.h"
#include "tinf.h"
#include "nrf.h"
#include "board.h"

extern uint8_t __ram_code_start[], __ram_code_end[];
extern const uint8_t __packed_start[], __packed_limit[];

#ifdef OTAFIX_PACK_THUMB_CALLS
// The packer selects the Thumb BCJ filter when this decoder is linked.
// Reconstruct PC-relative BL immediates in-place before checking the raw CRC.
static __attribute__((noinline, used)) void packed_boot_restore_thumb_calls(uint16_t *code,
                                                                           unsigned halfwords) {
  for (unsigned i = 0; i + 1 < halfwords; ++i) {
    // A matched call advances by two halfwords and can skip a boundary.
    if ((i & 2047u) < 2u) otafix_watchdog_feed();
    if ((code[i] & 0xf800u) != 0xf000u || (code[i + 1] & 0xf800u) != 0xf800u) continue;
    unsigned target = ((code[i] & 0x7ffu) << 11) | (code[i + 1] & 0x7ffu);
    unsigned offset = target - (i + 2u); // Thumb PC is four bytes ahead.
    code[i] = 0xf000u | ((offset >> 11) & 0x7ffu);
    code[i + 1] = 0xf800u | (offset & 0x7ffu);
    ++i;
  }
}
#endif

void packed_boot_init(void) {
  const uint8_t *input = __packed_start;
  const unsigned int size = (uintptr_t)__ram_code_end - (uintptr_t)__ram_code_start;
  unsigned int decoded = size;
  uint32_t expected_crc;
  uint16_t stored;
  otafix_watchdog_feed();
  if ((uintptr_t)__packed_limit - (uintptr_t)input < sizeof(expected_crc) + sizeof(stored)) goto invalid;
  __builtin_memcpy(&expected_crc, input, sizeof(expected_crc));
  input += sizeof(expected_crc);
  __builtin_memcpy(&stored, input, sizeof(stored));
  input += sizeof(stored);
  if (!stored || stored > (uintptr_t)__packed_limit - (uintptr_t)input ||
      tinf_uncompress(__ram_code_start, &decoded, input, stored) != TINF_OK || decoded != size)
    goto invalid;

#ifdef OTAFIX_PACK_THUMB_CALLS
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
