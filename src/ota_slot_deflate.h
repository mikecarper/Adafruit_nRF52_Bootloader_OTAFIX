// One raw DEFLATE stream per 2 KiB of the original image. The media
// reader supplies slot_file_read() bounded by the sealed stored length.
// Build the index once for hashing, vector checks and the second (copy) pass.
#pragma once
#include "tinf.h"

#define SLOT_FRAME_BYTES 2048u
static uint32_t slot_plain_size;
static uint32_t slot_frames[1u + 0x100000u / SLOT_FRAME_BYTES];
static uint8_t slot_output[SLOT_FRAME_BYTES], slot_input[SLOT_FRAME_BYTES];
static uint32_t slot_cached_frame;

static bool slot_index_frames(uint32_t file_bytes, uint32_t plain_bytes) {
  if (!plain_bytes || plain_bytes > 0x100000u) return false;
  uint32_t cursor = 0, frame = 0;
  for (uint32_t remain = plain_bytes; remain;) {
    uint16_t header;
    if (file_bytes - cursor < 2 || !slot_file_read(cursor, &header, 2)) return false;
    uint32_t n = header & 0x7fffu;
    uint32_t plain = remain < SLOT_FRAME_BYTES ? remain : SLOT_FRAME_BYTES;
    if (!n || n > file_bytes - cursor - 2u ||
        ((header & 0x8000u) ? n != plain : n >= plain)) return false;
    slot_frames[frame++] = cursor;
    cursor += n + 2u;
    remain -= plain;
  }
  slot_frames[frame] = cursor;
  if (cursor != file_bytes) return false;
  slot_cached_frame = UINT32_MAX;
  slot_plain_size = plain_bytes;
  return true;
}

static bool slot_read_frame(unsigned frame) {
  if (frame == slot_cached_frame) return true;
  const uint32_t data = slot_frames[frame] + 2u;
  const unsigned stored = slot_frames[frame + 1u] - data;
  unsigned plain = slot_plain_size - frame * SLOT_FRAME_BYTES;
  if (plain > SLOT_FRAME_BYTES) plain = SLOT_FRAME_BYTES;
  if (stored == plain) {
    if (!slot_file_read(data, slot_output, plain)) return false;
  } else {
    unsigned decoded = plain;
    if (!slot_file_read(data, slot_input, stored) ||
        tinf_uncompress(slot_output, &decoded, slot_input, stored) != TINF_OK ||
        decoded != plain) return false;
  }
  slot_cached_frame = frame;
  return true;
}

static bool slot_read_frames(uint32_t pos, void *dst, uint32_t n) {
  if (pos > slot_plain_size || n > slot_plain_size - pos) return false;
  uint8_t *out = dst;
  while (n) {
    unsigned off = pos % SLOT_FRAME_BYTES;
    unsigned len = SLOT_FRAME_BYTES - off;
    if (len > n) len = n;
    if (!slot_read_frame(pos / SLOT_FRAME_BYTES)) return false;
    memcpy(out, slot_output + off, len);
    out += len;
    pos += len;
    n -= len;
  }
  return true;
}
