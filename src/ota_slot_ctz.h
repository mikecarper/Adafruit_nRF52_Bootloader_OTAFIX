// Read-only LittleFS v1 file mapping shared by X1 and other CustomLFS boards.
#pragma once
#include "ota_qspi.h"

// A 1 MiB nRF52840 can never boot more than this number of 4 KiB CTZ blocks.
// Slot switches and LoRa staging use the same read-only map. Only the
// T1000-E file volume starts after the two guard sectors and owner label.
#if defined(MOTA_TRACKER_SLOT) && MOTA_TRACKER_SLOT == 0x55
  #define SLOT_CTZ_BASE 3u
#else
  #define SLOT_CTZ_BASE 0u
#endif
static uint16_t slot_ctz_blocks[258];

// LittleFS v1 ctz_index. Logical block 0 carries only data. Subsequent
// blocks start with 1 + ctz(index) backwards pointers in little-endian order.
static unsigned slot_ctz_index(uint32_t *offset) {
  const uint32_t stride = 4096u - 8u;
  uint32_t i = *offset / stride;
  if (i) {
    i = (*offset - 4u * (__builtin_popcount(i - 1u) + 2u)) / stride;
    *offset -= stride * i + 4u * __builtin_popcount(i);
  }
  return i;
}

static bool slot_ctz_prepare(uint32_t head, uint32_t bytes, uint32_t capacity) {
  if (capacity != 0x200000u && capacity != 0x400000u && capacity != 0x800000u) return false;
  if (!bytes || bytes > 0x100000u) return false;
#if SLOT_CTZ_BASE == 3u
  // The Reader volume ends before three equal, page-aligned firmware extents.
  // Enforce the published boundary for every link, including fragmented files.
  struct {
    char magic[16];
    uint32_t end, inverse;
  } label;
  if (capacity != 0x800000u || !ota_qspi_read(8192u, &label, sizeof(label)) ||
      memcmp(label.magic, "MCT1BOOK1GD25Q64", 16) || label.end != ~label.inverse ||
      label.end < 0x500000u || label.end > capacity - 3u * 0x10000u ||
      (capacity - label.end) % (3u * 4096u)) return false;
  capacity = label.end;
#endif
  uint32_t end = bytes - 1u;
  const unsigned last = slot_ctz_index(&end);
  if (last >= sizeof(slot_ctz_blocks) / sizeof(slot_ctz_blocks[0])) return false;
  uint32_t visited[2048u / 32u] = {0};
  for (unsigned i = last;; --i) {
    if (head < 2u || head >= capacity / 4096u - SLOT_CTZ_BASE) return false;
    const uint32_t mask = UINT32_C(1) << (head % 32u);
    if (visited[head / 32u] & mask) return false;
    visited[head / 32u] |= mask;
    slot_ctz_blocks[i] = (uint16_t)(head + SLOT_CTZ_BASE);
    if (!i) return true;
    if (!ota_qspi_read((head + SLOT_CTZ_BASE) * 4096u, &head, sizeof(head))) return false;
  }
}

static bool slot_ctz_read(uint32_t pos, void *dst, uint32_t n) {
  uint8_t *out = dst;
  while (n) {
    uint32_t off = pos;
    const unsigned block = slot_ctz_index(&off);
    const uint32_t chunk = n < 4096u - off ? n : 4096u - off;
    if (!ota_qspi_read(slot_ctz_blocks[block] * 4096u + off, out, chunk)) return false;
    out += chunk;
    pos += chunk;
    n -= chunk;
  }
  return true;
}
