/* Expand only this bootloader's build-time code image, before entering main.
 * The application and staging media never supply compressed executable code. */
#include "crc32.h"
#include "watchdog.h"
#include "tinf.h"
#include "nrf.h"

extern uint8_t __ram_code_start[], __ram_code_end[];
extern const uint8_t __packed_start[], __packed_limit[];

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
