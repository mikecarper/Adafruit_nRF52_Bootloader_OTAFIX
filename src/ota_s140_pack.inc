// Local S140 6.1.1 profile for internal-flash GP37 repeaters. The nRF52
// generates byte-mode Upkr --nrf52 streams for the existing boot decoder.
// The packed image, stream boundaries and original image are all fixed.
// An incorrect compressor or a torn write cannot authorize an erase of
// the last copy. No archive, address or codec is supplied over the radio.
#include "packed_upkr.h"

#define SDPACK_BLOCK 16384u
#define SDPACK_UPPER (APP_BASE + RESIDENT_APP_LIMIT)
#define SDPACK_LOWER (RESIDENT_START + GP37_PACK_FREE_PAGES * PAGE)
#define SDPACK_SIZE  (APP_BASE - SDPACK_LOWER)
_Static_assert(SDPACK_SIZE == 25 * PAGE && SDPACK_UPPER + SDPACK_SIZE == MOTA_NRF52_APP_END,
               "Packed stack must fit entirely outside the app and settings");

enum {
  sdpack_STEP  = 1024,
  sdpack_BITS  = 11264,
  sdpack_TREE  = 34,
  sdpack_GROUP = 103
};
typedef struct {
  uint16_t links[SDPACK_BLOCK];
  union {
    uint16_t heads[4096], decisions[sdpack_BITS];
  } work;
  uint8_t probs[720];
} sdpack_model_t;

_Static_assert(sizeof(sdpack_model_t) <= 65536, "Model exceeds mOTA arena");
// Used only during initial compression, before a delta has been received.
// The loader's .noinit begins at 0x20007f80. Leave the MBR page alone.
#ifdef OTA_DELTA_HOST_TEST
static sdpack_model_t sdpack_storage;
static uint32_t       sdpack_scratch[0x6f00 / 4];
  #define SDPACK_MODEL (&sdpack_storage)
  #define sdpack_block ((uint8_t *)sdpack_scratch)
#else
  #define SDPACK_MODEL ((sdpack_model_t *)0x20030000u)
  #define sdpack_block ((uint8_t *)0x20001000u)
#endif
#define sdpack_work  (SDPACK_MODEL->work)
#define sdpack_links (SDPACK_MODEL->links)
#define sdpack_probs (SDPACK_MODEL->probs)
static unsigned sdpack_used;
static bool     sdpack_record;
static bool     sdpack_loan;

static void sdpack_bit(unsigned ctx, unsigned value) {
  unsigned p = sdpack_probs[ctx];
  if (sdpack_record) {
    if (sdpack_used < sdpack_BITS) {
      sdpack_work.decisions[sdpack_used] = p | (value << 8);
    }
    ++sdpack_used;
  }
  sdpack_probs[ctx] = value ? p + ((276 - p) >> 5) : p - ((p + 20) >> 5);
}
static void sdpack_number(unsigned ctx, unsigned n) {
  for (; n > 1; n >>= 1, ctx += 2) {
    sdpack_bit(ctx, 1);
    sdpack_bit(ctx + 1, n & 1);
  }
  sdpack_bit(ctx, 0);
}
static unsigned sdpack_match(unsigned at, unsigned dist, unsigned n) {
  if (!dist) {
    return 0;
  }
  unsigned length = 0;
  while (at + length < n && sdpack_block[at + length] == sdpack_block[at + length - dist]) {
    ++length;
  }
  return length;
}
// Traverse backwards so the search can reuse each chain entry for the result.
static void sdpack_prepare(unsigned n) {
  memset(sdpack_work.heads, 0, sizeof sdpack_work.heads);
  for (unsigned i = 0; i + 2 < n; i++) {
    uint32_t key         = sdpack_block[i] | (sdpack_block[i + 1] << 8) | (sdpack_block[i + 2] << 16);
    unsigned h           = (key * 2654435761u) >> 20;
    sdpack_links[i]      = sdpack_work.heads[h];
    sdpack_work.heads[h] = i + 1;
  }
  sdpack_links[n - 2] = sdpack_links[n - 1] = 0;
  for (unsigned i = n - 2; i--;) {
    unsigned best = 0, dist = 0;
    for (unsigned j = sdpack_links[i], count = 0; j && count < 48; j = sdpack_links[j - 1], count++) {
      unsigned d   = i + 1 - j;
      unsigned len = sdpack_match(i, d, n);
      if (len >= 3 && len > best) {
        dist = d;
        best = len;
        if (len >= 64) {
          break;
        }
      }
    }
    sdpack_links[i] = dist;
  }
}
// Only keep the current slice of adaptive probabilities. Replay the prefix
// to recover the exact model for each slice, then emit its bits in reverse.
static void sdpack_parse(unsigned n, unsigned start) {
  sdpack_used = 0;
  memset(sdpack_probs, 128, sizeof sdpack_probs);
  unsigned last = 0;
  bool     prev = false;
  for (unsigned i = 0; i < start + sdpack_STEP; i++) {
    sdpack_record = i >= start;
    unsigned base = (i & 1) * 256, group = 514 + (i & 1) * sdpack_GROUP;
    unsigned flag = prev ? 512 + (i & 1) : base;
    if (i == n) {
      sdpack_bit(flag, 1);
      if (!prev) {
        sdpack_bit(group, 1);
      }
      sdpack_number(group + 1, 1);
      break;
    }
    unsigned d = sdpack_links[i], len = sdpack_match(i, d, n);
    if (last && !prev) {
      unsigned same = sdpack_match(i, last, n);
      if (same >= 2 && same + 1 >= len) {
        d   = last;
        len = same;
      }
    }
    if (len == 3 && d > 2048 && d != last) {
      len = 0;
    }
    if (len && len <= 7 && i + 1 < n && sdpack_links[i + 1] && sdpack_match(i + 1, sdpack_links[i + 1], n) > len + 1) {
      len = 0;
    }
    sdpack_bit(flag, len != 0);
    if (!len) {
      unsigned v = 1;
      for (unsigned m = 128; m; m >>= 1) {
        unsigned b = (sdpack_block[i] & m) != 0;
        sdpack_bit(base + v, b);
        v = v * 2 + b;
      }
    } else {
      if (!prev) {
        sdpack_bit(group, d != last);
      }
      if (prev || d != last) {
        sdpack_number(group + 1, d + 1);
      }
      sdpack_number(group + 1 + sdpack_TREE + (d > 256 ? sdpack_TREE : 0), len);
      last = d;
      i += len - 1;
    }
    prev = len != 0;
  }
}
static uint8_t *sdpack_pack(uint8_t *lo, uint8_t *end, unsigned n) {
  sdpack_prepare(n);
  uint32_t state = 4096;
  for (int start = (n / sdpack_STEP) * sdpack_STEP; start >= 0; start -= sdpack_STEP) {
    inherited_watchdog_feed();
    sdpack_parse(n, start);
    if (sdpack_used > sdpack_BITS) {
      return NULL;
    }
    while (sdpack_used) {
      unsigned code = sdpack_work.decisions[--sdpack_used], p = code & 255;
      unsigned freq = (code >> 8) ? p : 256 - p;
      if (state >= 4096 * freq) {
        if (end == lo) {
          return NULL;
        }
        *--end = (uint8_t)state;
        state >>= 8;
      }
      state = ((state / freq) << 8) + (state % freq) + ((code >> 8) ? 0 : p);
    }
  }
  while (state) {
    if (end == lo) {
      return NULL;
    }
    *--end = (uint8_t)state;
    state >>= 8;
  }
  return end;
}
static const uint16_t sdpack_lengths[] = {11017, 10836, 11457, 11123, 11540, 10926, 11024, 10330, 11268, 2442};
_Static_assert(sizeof(sdpack_lengths) / 2 == (RESIDENT_SD_SIZE + SDPACK_BLOCK - 1) / SDPACK_BLOCK, "Wrong chunk count");

static bool sdpack_valid(uint32_t address) {
  return region_hash_valid(address, SDPACK_SIZE, g_mota_ram_capabilities.zephyr_file_sha, false, UINT32_MAX);
}

static bool sdpack_page(uint32_t addr, const uint8_t *src) {
  return !dfu_power_low() && flash_page_change_verified(addr, (const uint32_t *)src);
}

static bool sdpack_copy(uint32_t dest, uint32_t source) {
  for (unsigned off = 0; off < SDPACK_SIZE; off += PAGE) {
    fl_read(source + off, g_cache, PAGE);
    if (!sdpack_page(dest + off, g_cache)) {
      return false;
    }
  }
  return sdpack_valid(dest);
}

// Encode to the upper OTA reserve, or unpack from it. Never consume lower
// pages as input while rewriting those pages. Keep the upper copy until
// the entire result has been checked, including after a cold restart.
static bool sdpack_convert(bool encode) {
  unsigned pos = SDPACK_UPPER;
  uint8_t *out = sdpack_block + SDPACK_BLOCK;
  if (encode) {
    for (unsigned addr = SDPACK_UPPER; addr < MOTA_NRF52_APP_END; addr += PAGE) {
      if (!sdpack_page(addr, NULL)) {
        return false;
      }
    }
  }
  for (unsigned off = 0; off < RESIDENT_SD_SIZE; off += SDPACK_BLOCK) {
    unsigned n = RESIDENT_SD_SIZE - off;
    if (n > SDPACK_BLOCK) {
      n = SDPACK_BLOCK;
    }
    unsigned stored  = sdpack_lengths[off / SDPACK_BLOCK];
    unsigned aligned = (stored + 3u) & ~3u;
    if (aligned > 0x6f00u - SDPACK_BLOCK || pos + aligned > MOTA_NRF52_APP_END || dfu_power_low()) {
      return false;
    }
    inherited_watchdog_feed();
    if (encode) {
      fl_read(RESIDENT_START + off, sdpack_block, n);
      packed_boot_restore_thumb_calls((uint16_t *)sdpack_block, n / 2, true);
      memset(out + aligned - 4, 0xff, 4);
      if (sdpack_pack(out, out + stored, n) != out) {
        return false;
      }
      inherited_watchdog_feed();
      fl_write_words(pos, (uint32_t *)out, aligned / 4);
    } else {
      fl_read(pos, out, stored);
      if (!packed_boot_upkr(sdpack_block, n, out, stored)) {
        return false;
      }
      packed_boot_restore_thumb_calls((uint16_t *)sdpack_block, n / 2, false);
      for (unsigned i = 0; i < n; i += PAGE) {
        if (!sdpack_page(RESIDENT_START + off + i, sdpack_block + i)) {
          return false;
        }
      }
    }
    pos += aligned;
  }
  return encode ? sdpack_valid(SDPACK_UPPER) : sdpack_s140_valid();
}

uint32_t ota_resident_dispatch(void) {
  if (!resident_is_paired) {
    return 0;
  }
  if (sdpack_loan) {
    return GP37_LOAN_ACTIVE;
  }
  return resident_is_sd ? GP37_SD_ACTIVE : 0;
}

int ota_resident_boot(void) {
  const uint32_t trigger  = gpregret_get();
  bool           software = resetreas_get() == MOTA_RESETREAS_SOFTWARE;
  resident_is_paired      = resident_app_valid();
  resident_is_sd          = sdpack_s140_valid();
  sdpack_loan             = false;
  if (trigger >= GP37_RELEASE_REQUEST && trigger <= RESIDENT_APPLY) {
    gpregret_set(0);
  }
  if (resident_is_sd) {
    if (software && resident_is_paired && trigger == GP37_LOAN_REQUEST) {
      if (!sdpack_convert(true)) {
        gpregret2_set(RESIDENT_FAIL);
        return OTA_RESIDENT_READY;
      }
      if (!sdpack_copy(SDPACK_LOWER, SDPACK_UPPER)) {
        return OTA_RESIDENT_RESET;
      }
      resident_is_sd = false;
      sdpack_loan    = true;
    }
    return OTA_RESIDENT_READY;
  }
  bool lower = sdpack_valid(SDPACK_LOWER);
  // Restoring the upper S140 copy would overwrite the staged delta.
  // Defer only for a warm, paired apply with a verified lower copy.
  if (lower && resident_is_paired && software && trigger == GPREGRET_OTA_APPLY) {
    const uint32_t stage = gpregret2_get();
    if (stage == GPREGRET2_OTA_STAGE_HYBRID) {
      return OTA_RESIDENT_READY;
    }
#if defined(MOTA_STANDARD_PACK) && defined(MOTA_UPKR_DELTA)
    // SD06 uses the last flash page alone when the whole file fits.
    // Never search lower pages for a stale approval during recovery.
    if (stage == GPREGRET2_OTA_STAGE_EXPANDED) {
      struct mota_min m;
      if (parse_mota_at(MOTA_NRF52_APP_END - PAGE, MOTA_NRF52_APP_END, &m) && m.approved && m.format_ver == 2 &&
          !(m.flags & ~MFLAG_SIGNED) && m.codec_id == CODEC_INPLACE_UPKR && m.target_id == MOTA_PACK_TARGET) {
        return OTA_RESIDENT_READY;
      }
    }
#endif
  }
  if (!sdpack_valid(SDPACK_UPPER)) {
    if (!lower) {
      return OTA_RESIDENT_RECOVER;
    }
    if (!sdpack_copy(SDPACK_UPPER, SDPACK_LOWER)) {
      return OTA_RESIDENT_HALT;
    }
  }
  if (!sdpack_convert(false)) {
    return OTA_RESIDENT_HALT;
  }
  // Re-enter through the MBR with a fully verified stack even if the app
  // was interrupted. Preserve explicit wired recovery requests.
  if (!resident_is_paired && trigger != 0x57u && trigger != 0x4eu) {
    gpregret_set(DFU_MAGIC_OTA_RESET);
  } else if (trigger == GPREGRET_OTA_APPLY) {
    gpregret_set(0);
  }
  return OTA_RESIDENT_RESET;
}
