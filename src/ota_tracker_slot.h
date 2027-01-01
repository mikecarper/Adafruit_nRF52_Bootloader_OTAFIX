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
#ifdef MOTA_WHOLE_BANKS
#include "ota_slot_ctz.h"
#if MOTA_TRACKER_SLOT == 0x55
#define TRACKER_STAGE_CAPABILITY "MCT1OTA1"
#else
#define TRACKER_STAGE_CAPABILITY "MCX1OTA1"
#endif
#else
#if defined(OTAFIX_PACKED_CODE) || defined(MOTA_TRACKER_DEFLATE_HOST_TEST)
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
#define TRACKER_STAGE_CAPABILITY "MCT1OTA1"
#include "ota_slot_ctz.h"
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

static bool slot_file_read(uint32_t pos, void *dst, uint32_t n) {
  return ota_qspi_read(tracker_slot_base + pos, dst, n);
}
#elif MOTA_TRACKER_SLOT == 0x56
#define TRACKER_SLOT_CAPABILITY "MC2SX1L1"
#define TRACKER_STAGE_CAPABILITY "MCX1OTA1"
#include "ota_slot_ctz.h"
static bool tracker_slot_prepare(uint32_t head, uint32_t *file_bytes) {
  if (tracker_compressed) {
    *file_bytes = head >> 11;
    head &= 0x7ffu;
  }
  return slot_ctz_prepare(head, *file_bytes, TRACKER_NOR_BYTES);
}
#define slot_file_read slot_ctz_read
#else
#error "Unknown tracker slot reader"
#endif

#if defined(TRACKER_SLOT_DEFLATE)
#include "ota_slot_deflate.h"
#endif

static bool tracker_slot_read(uint32_t pos, void *dst, uint32_t n) {
  if (pos > tracker_slot_size || n > tracker_slot_size - pos) return false;
#if defined(TRACKER_SLOT_DEFLATE)
  if (tracker_compressed) {
    return slot_read_frames(pos, dst, n);
  }
#endif
  return slot_file_read(pos, dst, n);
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
      || (tracker_compressed && !slot_index_frames(file_bytes, size))
#endif
      ) {
    ota_qspi_deinit();
    return false;
  }
  tracker_slot_size = size;
  return true;
}

#endif
static void tracker_slot_close(void) {
  if (tracker_slot_size) {
    ota_qspi_deinit();
    tracker_slot_size = 0;
  }
}
