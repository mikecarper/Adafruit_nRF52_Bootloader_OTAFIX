#pragma once

#include <stdint.h>

// MeshCore combined applications end in a disposable signed 41,330-byte bootloader package
// followed by the outer 24-byte layout and 56-byte EndF. The permanent
// prefix has its own layout and EndF, preceded by "MCTail18". The installer
// pads BEFORE this marker so DFU and UF2 record the same bank length.
#define MCTAIL_BYTES (3u + 41330u + 3u + 80u)
#define MCTAIL_SEAL_OFFSET 64u  // settings +32 is the dual-bank copy marker

static inline uint32_t mctail_prefix(const uint8_t *app, uint32_t size) {
  if (size < MCTAIL_BYTES + 96u || (size & 255u)) return 0;
  const uint32_t n = size - MCTAIL_BYTES;
  const uint32_t *tag = (const uint32_t *)(app + n - 88u);
  return tag[0] == 0x6154434du && tag[1] == 0x38316c69u &&
         tag[8] == 0x46646e45u && tag[9] == n - 56u ? n : 0u;
}

static inline uint32_t mctail_seal(uint16_t crc) {
  return (uint32_t)crc | ((uint32_t)(uint16_t)~crc << 16);
}
