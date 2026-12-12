#ifndef OTAFIX_CRC32_H_
#define OTAFIX_CRC32_H_

#include <stddef.h>
#include <stdint.h>

// Share the resident loop across LTO partitions of the packed firmware.
// Standalone wire-format consumers can still use this header on its own.
#if defined(OTAFIX_PACKED_CODE) && !defined(OTAFIX_CRC32_IMPLEMENTATION)
uint32_t otafix_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
#else
// Reflected IEEE CRC-32, seeded with the previous finalized CRC (zero to start).
#ifndef OTAFIX_PACKED_CODE
static
#endif
__attribute__((noinline, noclone, unused))
uint32_t otafix_crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
  crc = ~crc;
  while (len--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

#endif

#endif // OTAFIX_CRC32_H_
