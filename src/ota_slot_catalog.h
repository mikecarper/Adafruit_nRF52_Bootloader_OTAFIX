#ifndef OTA_SLOT_CATALOG_H
#define OTA_SLOT_CATALOG_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "crc32.h"

typedef struct {
  uint32_t media, offset, size;
  uint8_t sha256[32];
} ota_catalog_slot_t;

typedef struct {
  uint32_t magic, base, ceiling;
  ota_catalog_slot_t slots[2];
  uint32_t crc;
} ota_slot_catalog_t;
_Static_assert(sizeof(ota_slot_catalog_t) == 104, "MeshCore MBS1 file layout changed");

// Adafruit nRF52840 InternalFS: LittleFS disk v1.1, 224 logical blocks in
// seven physical pages. Only read the named root file. Deleted files and the
// temporary sibling used by AtomicFileWriter cannot authorize a selection.
#define SLOT_LFS_BLOCK_SIZE 128u
#define SLOT_LFS_BLOCKS     224u
static const uint8_t *slot_lfs_block(uint32_t base, uint32_t block) {
  return rollback_pointer(base + block * SLOT_LFS_BLOCK_SIZE, SLOT_LFS_BLOCK_SIZE);
}

static const uint8_t *slot_lfs_dir(uint32_t base, uint32_t a, uint32_t b) {
  if (a == b || a >= SLOT_LFS_BLOCKS || b >= SLOT_LFS_BLOCKS) return NULL;
  const uint8_t *chosen = NULL;
  // LittleFS selects the newest valid revision, using signed serial-number
  // comparison across wrap. The second member wins ties.
  for (unsigned i = 0; i < 2; ++i) {
    const uint8_t *p = slot_lfs_block(base, i ? b : a);
    uint32_t size = rd_u32(p + 4) & 0x7fffffffu;
    if (size >= 20 && size <= SLOT_LFS_BLOCK_SIZE &&
        (!chosen || (int32_t)(rd_u32(p) - rd_u32(chosen)) >= 0) &&
        otafix_crc32_update(0, p, size) == UINT32_MAX) chosen = p;
  }
  return chosen;
}

#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
static bool slot_stored_length_valid(uint32_t stored, uint32_t size) {
  return size <= 0x100000u && stored >= 3u && stored <= size + 2u * ((size + 2047u) / 2048u);
}
#endif

static bool slot_catalog_at(uint32_t base, ota_slot_catalog_t *out) {
  const uint8_t *p = slot_lfs_dir(base, 0, 1);
  if (!p || rd_u32(p + 4) != 52 || rd_u32(p + 16) != 0x0800142eu ||
      rd_u32(p + 28) != SLOT_LFS_BLOCK_SIZE || rd_u32(p + 32) != SLOT_LFS_BLOCKS ||
      rd_u32(p + 36) != 0x00010001u || memcmp(p + 40, "littlefs", 8)) return false;
  const uint8_t *pair = p + 20;
  const uint8_t *file = NULL;
  // Traverse only root-directory continuations. An erased pair, duplicate
  // name, ambiguous move or cyclic directory is never a usable catalog.
  for (unsigned remaining = SLOT_LFS_BLOCKS / 2; remaining; --remaining) {
    uint32_t a = rd_u32(pair), b = rd_u32(pair + 4);
    if (a < 2 || b < 2 || !(p = slot_lfs_dir(base, a, b))) return false;
    uint32_t size = rd_u32(p + 4), end = (size & 0x7fffffffu) - 4;
    for (uint32_t off = 16; off < end;) {
      const uint8_t *entry = p + off;
      if (end - off < 12) return false;
      unsigned name = 4u + entry[1] + entry[2];
      unsigned length = name + entry[3];
      if (entry[1] < 8 || length > end - off) return false;
      if (entry[3] == 10 && !memcmp(entry + name, "boot_slots", 10)) {
        uint32_t head = rd_u32(entry + 4);
        if (file || entry[0] != 0x11 || rd_u32(entry + 8) != sizeof(*out) ||
            head < 2 || head >= SLOT_LFS_BLOCKS) return false;
        // A 104-byte file occupies just CTZ block zero, with no skip pointer.
        file = slot_lfs_block(base, head);
      }
      off += length;
    }
    if (!(size >> 31)) break;
    if (remaining == 1) return false;
    pair = p + 8;
  }
  if (!file) return false;
  uint32_t magic = rd_u32(file);
  // MBS3 moves with the MeshCore settings during an explicit switch.
  // Only its own partition may authorize a switch from the inactive copy.
#ifdef MOTA_DUAL_BOOT_ENABLED
  if (magic == 0x3353424du) {
    if (rd_u32(file + 8) != 0xd4000u) return false;
  } else if (base != 0xed000u) return false;
  else
#endif
  if (magic != 0x3153424du
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
       && magic != 0x3253424du
#endif
      ) return false;
  if (rd_u32(file + 4) != APP_BASE ||
      (rd_u32(file + 8) != 0x000d4000u && rd_u32(file + 8) != 0x000ed000u) ||
      otafix_crc32_update(0, file, sizeof(*out)) != UINT32_MAX) return false;
  memcpy(out, file, sizeof(*out));
  for (unsigned i = 0; i < 2; ++i) {
    const ota_catalog_slot_t *s = &out->slots[i];
    if (!s->size) continue;
    if (s->size < 8 || s->size > out->ceiling - 4096 - out->base || !s->offset) return false;
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
    if (magic == 0x3253424du || (magic == 0x3353424du && (s->media >> 8))) {
      const uint32_t stored = s->media >> 8;
      if ((uint8_t)s->media < 0x51u || (uint8_t)s->media > 0x54u ||
          (stored && !slot_stored_length_valid(stored, s->size))) return false;
      continue;
    }
#endif
    if (s->media < 0x51u || s->media > 0x58u) return false;
  }
  return true;
}

static bool ota_slot_catalog_read(ota_slot_catalog_t *out) {
#ifdef MOTA_DUAL_BOOT_ENABLED
  if (slot_catalog_at(0xe3000u, out)) return true;
#endif
  return slot_catalog_at(0xed000u, out);
}
#endif
