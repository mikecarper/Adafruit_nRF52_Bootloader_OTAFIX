// Read-only views of an application-selected tracker firmware snapshot.
// The sealed record in internal flash supplies the source and its expected SHA-256.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "ota_qspi.h"

#define TRACKER_NOR_BYTES (8u * 1024u * 1024u)
#define TRACKER_BLOCK 4096u
static uint32_t tracker_slot_size;
#if defined(OTAFIX_PACKED_CODE) || defined(MOTA_TRACKER_DEFLATE_HOST_TEST)
  #include "tinf.h"
  #if MOTA_TRACKER_SLOT == 0x55
    #define TRACKER_SLOT_DEFLATE 0x57u
    #define TRACKER_DEFLATE_CAPABILITY "MC2T1DZ1"
  #else
    #define TRACKER_SLOT_DEFLATE 0x58u
    #define TRACKER_DEFLATE_CAPABILITY "MC2X1DZ1"
  #endif
static bool tracker_compressed;
#else
  #define tracker_compressed false
#endif

#if MOTA_TRACKER_SLOT == 0x55
#define TRACKER_SLOT_CAPABILITY "MC2ST1E1"
static uint32_t tracker_slot_base;

static bool tracker_slot_prepare(uint32_t offset, uint32_t *file_bytes) {
  uint8_t bytes[128];
  if (!ota_qspi_read(0, bytes, sizeof(bytes))) return false;
  const char *owner = tracker_compressed ? "MCT1SLOT2GD25Q64" : "MCT1SLOT1GD25Q64";
  if (memcmp(bytes, owner, 16)) return false;
  uint32_t span = 0x100000u;
  if (tracker_compressed) {
    uint32_t inverse;
    memcpy(&span, bytes + 16, 4);
    memcpy(&inverse, bytes + 20, 4);
    if (span != ~inverse || span < 0x10000u || span > 0x100000u || (span % TRACKER_BLOCK)) return false;
  }
  const uint32_t first = TRACKER_NOR_BYTES - 3u * span;
  if (offset < first || offset >= TRACKER_NOR_BYTES || (offset - first) % span) return false;
  // A mounted disk, partially provisioned store, or changed owner must never
  // be treated as raw firmware. Both superblock sectors belong to this check.
  for (unsigned pos = 0; pos < 2u * TRACKER_BLOCK; pos += sizeof(bytes)) {
    if (pos && !ota_qspi_read(pos, bytes, sizeof(bytes))) return false;
    const unsigned skip = pos ? 0u : (tracker_compressed ? 24u : 16u);
    for (unsigned i = skip; i < sizeof(bytes); ++i) if (bytes[i] != 0xffu) return false;
  }
  tracker_slot_base = offset;
  if (tracker_compressed) {
    if (!ota_qspi_read(offset, file_bytes, 4u) || *file_bytes > span - 4u) return false;
    tracker_slot_base += 4u;
  }
  if (!*file_bytes || *file_bytes > span) return false;
  return true;
}

static bool tracker_file_read(uint32_t pos, void *dst, uint32_t n) {
  return ota_qspi_read(tracker_slot_base + pos, dst, n);
}
#elif MOTA_TRACKER_SLOT == 0x56
#define TRACKER_SLOT_CAPABILITY "MC2SX1L1"
// A 1 MiB nRF52840 can never boot more than this number of 4 KiB CTZ blocks.
// The map is only used during a slot switch. Each entry is a physical block.
static uint16_t tracker_blocks[258];

// LittleFS v1 ctz_index. Logical block 0 carries only data. Subsequent
// blocks start with 1 + ctz(index) backwards pointers in little-endian order.
static unsigned tracker_block_index(uint32_t *offset) {
  const uint32_t stride = TRACKER_BLOCK - 8u;
  uint32_t i = *offset / stride;
  if (i) {
    i = (*offset - 4u * (__builtin_popcount(i - 1u) + 2u)) / stride;
    *offset -= stride * i + 4u * __builtin_popcount(i);
  }
  return i;
}

static bool tracker_slot_prepare(uint32_t head, uint32_t *file_bytes) {
  if (tracker_compressed) {
    *file_bytes = head >> 11;
    head &= 0x7ffu;
  }
  if (!*file_bytes || *file_bytes > 0x100000u) return false;
  uint32_t end = *file_bytes - 1u;
  const unsigned last = tracker_block_index(&end);
  if (last >= sizeof(tracker_blocks) / sizeof(tracker_blocks[0])) return false;
  uint32_t visited[TRACKER_NOR_BYTES / TRACKER_BLOCK / 32u] = {0};
  for (unsigned i = last;; --i) {
    if (head < 2u || head >= TRACKER_NOR_BYTES / TRACKER_BLOCK) return false;
    const uint32_t mask = UINT32_C(1) << (head % 32u);
    if (visited[head / 32u] & mask) return false;
    visited[head / 32u] |= mask;
    tracker_blocks[i] = (uint16_t)head;
    if (!i) return true;
    if (!ota_qspi_read(head * TRACKER_BLOCK, &head, sizeof(head))) return false;
  }
}

static bool tracker_file_read(uint32_t pos, void *dst, uint32_t n) {
  uint8_t *out = dst;
  while (n) {
    uint32_t off = pos;
    const unsigned block = tracker_block_index(&off);
    const uint32_t chunk = n < TRACKER_BLOCK - off ? n : TRACKER_BLOCK - off;
    if (!ota_qspi_read(tracker_blocks[block] * TRACKER_BLOCK + off, out, chunk)) return false;
    out += chunk;
    pos += chunk;
    n -= chunk;
  }
  return true;
}
#else
#error "Unknown tracker slot reader"
#endif

#if defined(TRACKER_SLOT_DEFLATE)
#define TRACKER_FRAME_BYTES 2048u
// An index of the frame headers keeps validation, vector checks, and the
// second pass over the file linear even when LittleFS fragmented the image.
static uint32_t tracker_frames[1u + 0x100000u / TRACKER_FRAME_BYTES];
static uint8_t tracker_output[TRACKER_FRAME_BYTES], tracker_input[TRACKER_FRAME_BYTES];
static uint32_t tracker_cached_frame;

static bool tracker_index_frames(uint32_t file_bytes, uint32_t plain_bytes) {
  if (!plain_bytes || plain_bytes > 0x100000u) return false;
  uint32_t cursor = 0, frame = 0;
  for (uint32_t remain = plain_bytes; remain;) {
    uint16_t header;
    if (file_bytes - cursor < 2 || !tracker_file_read(cursor, &header, 2)) return false;
    uint32_t n = header & 0x7fffu;
    uint32_t plain = remain < TRACKER_FRAME_BYTES ? remain : TRACKER_FRAME_BYTES;
    if (!n || n > file_bytes - cursor - 2u ||
        ((header & 0x8000u) ? n != plain : n >= plain)) return false;
    tracker_frames[frame++] = cursor;
    cursor += n + 2u;
    remain -= plain;
  }
  tracker_frames[frame] = cursor;
  tracker_cached_frame = UINT32_MAX;
  return cursor == file_bytes;
}

static bool tracker_read_frame(unsigned frame) {
  if (frame == tracker_cached_frame) return true;
  const uint32_t data = tracker_frames[frame] + 2u;
  const unsigned stored = tracker_frames[frame + 1u] - data;
  unsigned plain = tracker_slot_size - frame * TRACKER_FRAME_BYTES;
  if (plain > TRACKER_FRAME_BYTES) plain = TRACKER_FRAME_BYTES;
  if (stored == plain) {
    if (!tracker_file_read(data, tracker_output, plain)) return false;
  } else {
    unsigned decoded = plain;
    if (!tracker_file_read(data, tracker_input, stored) ||
        tinf_uncompress(tracker_output, &decoded, tracker_input, stored) != TINF_OK ||
        decoded != plain) return false;
  }
  tracker_cached_frame = frame;
  return true;
}
#endif

static bool tracker_slot_read(uint32_t pos, void *dst, uint32_t n) {
  if (pos > tracker_slot_size || n > tracker_slot_size - pos) return false;
#if defined(TRACKER_SLOT_DEFLATE)
  if (tracker_compressed) {
    uint8_t *out = dst;
    while (n) {
      unsigned off = pos % TRACKER_FRAME_BYTES;
      unsigned len = TRACKER_FRAME_BYTES - off;
      if (len > n) len = n;
      if (!tracker_read_frame(pos / TRACKER_FRAME_BYTES)) return false;
      memcpy(out, tracker_output + off, len);
      out += len;
      pos += len;
      n -= len;
    }
    return true;
  }
#endif
  return tracker_file_read(pos, dst, n);
}

static bool tracker_slot_media(uint32_t media) {
#if defined(TRACKER_SLOT_DEFLATE)
  if (media == TRACKER_SLOT_DEFLATE) return true;
#endif
  return media == MOTA_TRACKER_SLOT;
}

static bool tracker_slot_open(uint32_t media, uint32_t source, uint32_t size) {
  uint32_t file_bytes = size;
  if (!tracker_slot_media(media) || !size || size > 0x100000u) return false;
#if defined(TRACKER_SLOT_DEFLATE)
  tracker_compressed = (media == TRACKER_SLOT_DEFLATE);
#endif
  if (!ota_qspi_init()) return false;
  if (ota_qspi_capacity() != TRACKER_NOR_BYTES || !tracker_slot_prepare(source, &file_bytes)
#if defined(TRACKER_SLOT_DEFLATE)
      || (tracker_compressed && !tracker_index_frames(file_bytes, size))
#endif
      ) {
    ota_qspi_deinit();
    return false;
  }
  tracker_slot_size = size;
  return true;
}

static void tracker_slot_close(void) {
  if (tracker_slot_size) {
    ota_qspi_deinit();
    tracker_slot_size = 0;
  }
}
