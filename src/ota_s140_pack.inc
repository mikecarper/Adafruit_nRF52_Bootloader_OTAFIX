// Local S140 6.1.1 or 7.3.0 profile for internal-flash GP37 repeaters. The nRF52
// generates byte-mode Upkr --nrf52 streams for the existing boot decoder.
// The packed image, stream boundaries and original image are all fixed.
// An incorrect compressor or a torn write cannot authorize an erase of
// the last copy. No archive, address or codec is supplied over the radio.
#include "packed_upkr.h"

#define SDPACK_BLOCK 16384u
#define SDPACK_UPPER (APP_BASE + RESIDENT_APP_LIMIT)
#define SDPACK_LOWER (RESIDENT_START + GP37_PACK_FREE_PAGES * PAGE)
#define SDPACK_SIZE  (APP_BASE - SDPACK_LOWER)
_Static_assert(SDPACK_SIZE == (MOTA_PREAPP_PAGES - 12u) * PAGE && SDPACK_UPPER + SDPACK_SIZE == MOTA_NRF52_APP_END,
               "Packed stack must fit entirely outside the app and settings");

static uint8_t sdpack_loan;
#if !defined(MOTA_RECEIVER_ENCODER)
  #define SDPACK_FEED inherited_watchdog_feed
  #include "ota_s140_encoder.h"
#else
  // The receiver generated the upper copy before reboot. The loader
  // still authenticates both copies and restores S140 without the app.
  #define sdpack_block ((uint8_t *)0x20001000u)
#endif

#if MOTA_PREAPP_PAGES == 38
static const uint16_t sdpack_lengths[] = {10988, 10816, 11507, 11177, 11365, 11238, 10950, 10465, 11306, 3548};
#else
static const uint16_t sdpack_lengths[] = {11017, 10836, 11457, 11123, 11540, 10926, 11024, 10330, 11268, 2442};
#endif
_Static_assert(sizeof(sdpack_lengths) / 2 == (RESIDENT_SD_SIZE + SDPACK_BLOCK - 1) / SDPACK_BLOCK, "Wrong chunk count");

static bool sdpack_valid(uint32_t address) {
  return region_hash_valid(address, SDPACK_SIZE, g_mota_ram_capabilities.zephyr_file_sha, false, UINT32_MAX);
}

#ifdef MOTA_STANDARD_PACK
// After a verified restore the upper copy can occupy every alternate DFU
// page. Only the complete pinned duplicate is disposable. Never borrow a
// live recovery image, a CRC-bound application tail or a partial match.
bool ota_resident_pack_disposable(uint32_t recorded_size) {
  return resident_is_sd && recorded_size - 1u < RESIDENT_APP_LIMIT && sdpack_valid(SDPACK_UPPER);
}
#endif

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
#if defined(MOTA_RECEIVER_ENCODER)
  if (encode) return sdpack_valid(SDPACK_UPPER);
#endif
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
#if !defined(MOTA_RECEIVER_ENCODER)
      if (sdpack_pack(out, out + stored, n) != out) {
        return false;
      }
      inherited_watchdog_feed();
      fl_write_words(pos, (uint32_t *)out, aligned / 4);
#endif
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
    return sdpack_loan;
  }
  return resident_is_sd ? GP37_SD_ACTIVE : 0;
}

int ota_resident_boot(void) {
  const uint32_t trigger  = gpregret_get();
  bool           software = resetreas_get() == MOTA_RESETREAS_SOFTWARE;
  resident_is_paired      = resident_app_valid();
  resident_is_sd          = sdpack_s140_valid();
  sdpack_loan             = false;
#if defined(MOTA_STANDARD_PACK)
  if (trigger == GP37_FULL_REQUEST) {
    gpregret_set(0);
    if (software && resident_is_sd && resident_is_paired && resident_full_capable) {
      // Invalidate any old recovery copy first. A reset before the first
      // low erase keeps S140 intact. Afterwards only a verified receiver
      // with a signed reinstall path can run directly through the MBR.
      if (!sdpack_page(SDPACK_UPPER, NULL)) return OTA_RESIDENT_RESET;
      for (uint32_t addr = RESIDENT_START; addr < APP_BASE; addr += PAGE) {
        inherited_watchdog_feed();
        if (!sdpack_page(addr, NULL)) return OTA_RESIDENT_RESET;
      }
      resident_is_sd = false;
      sdpack_loan = GP37_FULL_ACTIVE;
      return OTA_RESIDENT_READY;
    }
  }
#endif
  if (trigger >= GP37_RELEASE_REQUEST && trigger <= RESIDENT_APPLY) {
    gpregret_set(0);
  }
  if (resident_is_sd) {
    if (software && resident_is_paired && trigger == GP37_LOAN_REQUEST) {
      if (!sdpack_convert(true)) {
#if defined(MOTA_RECEIVER_ENCODER)
        // On these boards convert(true) only verifies the upper copy.
        // Dispatch once without S140 services. No flash has changed.
        if (resident_full_capable) {
          sdpack_loan = GP37_ENCODE_ACTIVE;
          return OTA_RESIDENT_READY;
        }
#endif
        gpregret2_set(RESIDENT_FAIL);
        return OTA_RESIDENT_READY;
      }
      if (!sdpack_copy(SDPACK_LOWER, SDPACK_UPPER)) {
        return OTA_RESIDENT_RESET;
      }
      resident_is_sd = false;
      sdpack_loan    = GP37_LOAN_ACTIVE;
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
          !(m.flags & ~MFLAG_SIGNED) && m.codec_id == CODEC_INPLACE_UPKR && m.target_id == resident_target) {
        return OTA_RESIDENT_READY;
      }
    }
#endif
  }
  if (!sdpack_valid(SDPACK_UPPER)) {
    if (!lower) {
#if defined(MOTA_STANDARD_PACK)
      if (resident_is_paired && resident_full_capable) {
        sdpack_loan = GP37_FULL_ACTIVE;
        if (trigger == GPREGRET_OTA_APPLY &&
            (!software || (gpregret2_get() != GPREGRET2_OTA_STAGE_HYBRID &&
                           gpregret2_get() != GPREGRET2_OTA_STAGE_EXPANDED))) gpregret_set(0);
        return OTA_RESIDENT_READY;
      }
#endif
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
