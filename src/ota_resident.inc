// Only included in pinned resident loaders. The signed containers are
// verified offline and identified here by full SHA-256 (zeroed APRV field).
// Addresses, sizes and digests never come from the journal or transfer.
#if MOTA_RESIDENT_BOARD != MOTA_RESIDENT_BUILD_BOARD
  #error "Resident pins must match this board"
#endif
#if defined(MOTA_GP37)
  #if !defined(MOTA_STANDARD_PACK) && MOTA_RESIDENT_BOARD != 0x5A340110 && MOTA_RESIDENT_BOARD != 0x5A009610 && \
      !(defined(MOTA_GP37_FIELD) && (MOTA_RESIDENT_BOARD == 0x5A056210 || MOTA_RESIDENT_BOARD == 0x5A000210))
    #error "GP37 resident pins require a supported board"
  #endif
#elif MOTA_RESIDENT_BOARD != 0x5A340100 && MOTA_RESIDENT_BOARD != 0x5A009600
  #error "GP24 resident pins require a supported board"
#endif

#if MOTA_RESIDENT_PREAPP_PAGES != MOTA_PREAPP_PAGES
  #error "Resident pins must match the pre-application layout"
#endif

#define RESIDENT_START 0x1000u
// Both profiles restore S140 using the same 13-page prefix and 24-page
// in-place tail. GP37 independently loans all 37 pages for app deltas.
#define RESIDENT_SD_TAIL 0x0E000u
#define RESIDENT_Z_SIZE (RESIDENT_SD_TAIL - RESIDENT_START)
#define RESIDENT_SD_SIZE (MOTA_PREAPP_END - RESIDENT_START)
#define RESIDENT_STAGE 0xDF000u
#if defined(MOTA_STANDARD_PACK)
  #define RESIDENT_APP_LIMIT (MOTA_NRF52_APP_END - (MOTA_PREAPP_PAGES - GP37_PACK_FREE_PAGES) * PAGE - APP_BASE)
#else
  #define RESIDENT_APP_LIMIT (0xD4000u - APP_BASE)
#endif
#define RESIDENT_HEADER(size) (sizeof(mota_fixed_header_t) + ((size) / 1024u) * 4u)
#define RESIDENT_TOTAL(size) (RESIDENT_HEADER(size) + (size) + sizeof(TRAILER))
#define RESIDENT_PAYLOAD(size) (RESIDENT_STAGE + RESIDENT_HEADER(size))
#define RESIDENT_TRAILER(size) (RESIDENT_PAYLOAD(size) + RESIDENT_Z_SIZE)
#define RESIDENT_APPLY 0x69u
#define RESIDENT_PROBE 0x68u
#define RESIDENT_FAIL  0xBFu
#if defined(MOTA_GP37_ZEPHYR)
  // Distinguish a resident activation from the ordinary app delta result.
  #define RESIDENT_SUCCESS 0xA9u
_Static_assert(sizeof((uint8_t[])MOTA_RESIDENT_S140_SHA) == 32 &&
               sizeof((uint8_t[])MOTA_RESIDENT_S140_FILE_SHA) == 32 &&
               sizeof((uint8_t[])MOTA_RESIDENT_ZEPHYR_SHA) == 32 &&
               sizeof((uint8_t[])MOTA_RESIDENT_ZEPHYR_FILE_SHA) == 32,
               "Need complete resident SHA-256 pins");
#else
  #define RESIDENT_SUCCESS 0xB8u
#endif

_Static_assert(APP_BASE == MOTA_PREAPP_END, "S140 and app layout disagree");
#if !defined(MOTA_STANDARD_PACK)
_Static_assert(RESIDENT_APP_LIMIT == 696u * 1024u &&
               APP_BASE + RESIDENT_APP_LIMIT + 100u * 1024u == MOTA_NRF52_APP_END &&
               APP_BASE + RESIDENT_APP_LIMIT <= RESIDENT_STAGE,
               "Resident app must reserve 100 KiB of internal flash");
_Static_assert(RESIDENT_Z_SIZE == 53248u && RESIDENT_HEADER(RESIDENT_Z_SIZE) == 413u &&
               RESIDENT_SD_SIZE - RESIDENT_Z_SIZE == 24u * PAGE &&
               RESIDENT_HEADER(RESIDENT_SD_SIZE) == 797u &&
               RESIDENT_TRAILER(RESIDENT_SD_SIZE) == 0xEC31Du &&
               RESIDENT_TRAILER(RESIDENT_SD_SIZE) + sizeof(TRAILER) <= MOTA_NRF52_APP_END,
               "Unexpected resident staging geometry");
_Static_assert(MOTA_RESIDENT_APP_SIZE > ENDF_LEN && MOTA_RESIDENT_APP_SIZE <= RESIDENT_APP_LIMIT,
               "Resident application exceeds the 696 KiB limit");

typedef struct {
  uint32_t id;
  uint32_t size;
  uint8_t image[32];
  uint8_t file[32];
} resident_pin_t;

#if defined(MOTA_GP37_LOCAL_PACK)
// SD04/05 publish these exact hashes in the immutable capability record.
// Use that record for verification as well, without a second flash copy.
  #define resident_app_sha g_mota_ram_capabilities.app_sha
  #define resident_app2_sha g_mota_ram_capabilities.app2_sha
#else
static const uint8_t resident_app_sha[] = MOTA_RESIDENT_APP_SHA;
#endif
_Static_assert(sizeof((uint8_t[])MOTA_RESIDENT_APP_SHA) == 32, "Need the complete application SHA-256");
#if defined(MOTA_RESIDENT_APP2_SIZE) != defined(MOTA_RESIDENT_APP2_SHA)
  #error "The second resident app needs both size and SHA-256"
#endif
#if defined(MOTA_RESIDENT_APP2_SIZE)
_Static_assert(MOTA_RESIDENT_APP2_SIZE > ENDF_LEN && MOTA_RESIDENT_APP2_SIZE <= RESIDENT_APP_LIMIT,
               "Second resident application exceeds the 696 KiB limit");
#if !defined(MOTA_GP37_LOCAL_PACK)
static const uint8_t resident_app2_sha[] = MOTA_RESIDENT_APP2_SHA;
#endif
_Static_assert(sizeof((uint8_t[])MOTA_RESIDENT_APP2_SHA) == 32, "Need the complete second application SHA-256");
#endif
#endif

#if defined(MOTA_HAS_ZEPHYR)
static const resident_pin_t resident_zephyr = {
  MOTA_RESIDENT_BOARD | 1u, RESIDENT_Z_SIZE, MOTA_RESIDENT_ZEPHYR_SHA, MOTA_RESIDENT_ZEPHYR_FILE_SHA
};
#endif
#if defined(MOTA_GP37_LOCAL_PACK)
_Static_assert(sizeof((uint8_t[])MOTA_RESIDENT_S140_SHA) == 32, "Need the complete S140 SHA-256");
#else
static const resident_pin_t resident_s140 = {
  MOTA_RESIDENT_BOARD | 2u, RESIDENT_SD_SIZE, MOTA_RESIDENT_S140_SHA, MOTA_RESIDENT_S140_FILE_SHA
};
#endif
#if defined(MOTA_GP37_FIELD)
static bool resident_is_paired;
bool ota_resident_paired(void) { return resident_is_paired; }
#endif
static bool resident_is_sd;
bool ota_resident_has_s140(void) { return resident_is_sd; }

#if defined(MOTA_GP37)
bool ota_resident_ble_allowed(bool explicit_ble) { return explicit_ble && resident_is_sd; }
#endif
#if defined(MOTA_GP37_ZEPHYR)
static bool resident_is_zephyr;
bool ota_resident_has_zephyr(void) { return resident_is_zephyr; }
#endif
#if defined(MOTA_HAS_ZEPHYR)
static bool resident_probe;
bool ota_resident_probe_active(void) { return resident_probe; }
#endif

#if defined(MOTA_GP37_LOCAL_PACK)
static bool sdpack_s140_valid(void) {
  return region_hash_valid(RESIDENT_START, RESIDENT_SD_SIZE, g_mota_ram_capabilities.s140_file_sha, false, UINT32_MAX);
}
#else
static const resident_pin_t *resident_identity(void) {
#if defined(MOTA_GP37)
  // Neither an erased page nor a plausible information word is evidence
  // of a usable SoftDevice. Only a complete pinned image can run BLE.
  if (region_hash_valid(RESIDENT_START, RESIDENT_SD_SIZE, resident_s140.image, false, UINT32_MAX))
    return &resident_s140;
#if defined(MOTA_GP37_ZEPHYR)
  // The other 24 pages may already contain the app delta or S140 tail.
  if (region_hash_valid(RESIDENT_START, RESIDENT_Z_SIZE, resident_zephyr.image, false, UINT32_MAX))
    return &resident_zephyr;
#endif
  return NULL;
#else
  uint32_t info[3];
  fl_read(0x3004u, info, sizeof(info));
  const resident_pin_t *pin = &resident_zephyr;
  if (!mota_preapp_layout_safe(info[0], info[1])) {
    if (info[0] != 0x51B1E5DBu || info[1] != APP_BASE || (uint16_t)info[2] != 0xB6u) return NULL;
    pin = &resident_s140;
  }
  uint8_t vectors[8];
  fl_read(RESIDENT_START, vectors, sizeof(vectors));
  if (!bootloader_image_vectors_valid(vectors, sizeof(vectors), RESIDENT_START, pin->size)) return NULL;
  // Scratch may contain another approved transfer. Only the immutable
  // resident is part of the installed Zephyr identity.
  return region_hash_valid(RESIDENT_START, pin->size, pin->image, false, UINT32_MAX) ? pin : NULL;
#endif
}

#endif

#if defined(MOTA_STANDARD_PACK)
// Keep recovery board-specific and bind application updates to the role
// actually installed. Pre-role SD06 images keep their dedicated target.
static bool resident_full_capable;
static uint32_t resident_target;

static bool resident_layout_valid(uint32_t size, uint32_t expected) {
  static const uint32_t layout[] = {
    0x41544f6du, 0x3179614cu, 0x00181001u, APP_BASE, MOTA_NRF52_APP_END, MOTA_NRF52_APP_END
  }; // mOTALay1, ABI 1, hybrid RAM, length 24
  uint8_t marker[16 + sizeof(layout) + 24];
  uint8_t *const tail = marker + 16;
  if (size < 16 + sizeof(layout) + ENDF_LEN || size > RESIDENT_APP_LIMIT) return false;
  // The marker is covered by the live body hash. Old SD06 receivers
  // cannot reinstall a missing stack and must never take a full loan.
  fl_read(APP_BASE + size - ENDF_LEN - sizeof(layout) - 16, marker, sizeof(marker));
  const uint8_t *endf = tail + sizeof(layout);
  uint32_t const target = rd_u32(endf + 20);
  if (!target || (expected && target != expected)) return false;
  resident_full_capable = !memcmp(marker + 8, "MCRFRM01", 8);
  if (target != MOTA_PACK_TARGET) {
    // Under the body hash: [recovery board, exact application ID] before
    // MCRFRM01 or the disposable installer. Old apps have neither pair.
    if (rd_u32(marker) != MOTA_PACK_TARGET || rd_u32(marker + 4) != target ||
        (!resident_full_capable && memcmp(marker + 8, "MCTail18", 8))) return false;
    // Adaptive storage can fall back to the same internal layout.
    tail[9] &= (uint8_t)~0x20u;
    resident_full_capable = true;
  }
  resident_target = target;
  return !memcmp(tail, layout, sizeof(layout)) && !memcmp(endf, ENDF, 4) &&
         rd_u32(endf + 4) == size - ENDF_LEN;
}
#else
// The two builds can have identical lengths. Match each complete digest to
// its own length, both before applying a delta and on every resident reboot.
static bool resident_app_allowed(uint32_t size, const uint8_t digest[32]) {
  if (size == MOTA_RESIDENT_APP_SIZE && !memcmp(digest, resident_app_sha, 32u)) return true;
#if defined(MOTA_RESIDENT_APP2_SIZE)
  if (size == MOTA_RESIDENT_APP2_SIZE && !memcmp(digest, resident_app2_sha, 32u)) return true;
#endif
  return false;
}

static bool resident_app_at_size(uint32_t size, uint32_t limit) {
  if (size > limit) return false;
  uint8_t endf[8], digest[32];
  fl_read(APP_BASE + size - ENDF_LEN, endf, sizeof(endf));
  if (memcmp(endf, ENDF, 4u) || rd_u32(endf + 4u) != size - ENDF_LEN) return false;
  sha256_region(APP_BASE, size, digest);
  return resident_app_allowed(size, digest);
}

#endif

static bool resident_app_valid(void) {
#ifdef OTA_DELTA_HOST_TEST
  uint32_t stored = 0;
  bool const bounded = otah_crc_bound_app_size(&stored);
#else
  if (!bootloader_app_is_valid()) return false;
  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  bool const bounded = settings->bank_0 == BANK_VALID_APP_V && settings->bank_0_size != 0;
  uint32_t const stored = bounded ? bootloader_app_size(settings->bank_0_size) : 0;
#endif
  const uint32_t limit = bounded ? stored : RESIDENT_APP_LIMIT;
  if (limit > RESIDENT_APP_LIMIT) return false;
#if defined(MOTA_STANDARD_PACK)
  uint32_t size = limit;
  if (!bounded) {
    if (!find_body_len(APP_BASE + limit, &size)) return false;
    size += ENDF_LEN;
  }
  return resident_layout_valid(size, 0) && live_body_hash_valid(size - ENDF_LEN);
#else
  if (resident_app_at_size(MOTA_RESIDENT_APP_SIZE, limit)) return true;
#if defined(MOTA_RESIDENT_APP2_SIZE) && MOTA_RESIDENT_APP2_SIZE != MOTA_RESIDENT_APP_SIZE
  return resident_app_at_size(MOTA_RESIDENT_APP2_SIZE, limit);
#else
  return false;
#endif
#endif
}

#if defined(MOTA_GP37_LOCAL_PACK)
#include "ota_s140_pack.inc"
#else
// Only the pinned bridge uses this split layout. In both directions the
// header, 13 payload pages and trailer are contiguous at 0xDF000. The S140
// tail is staged in its final location under Zephyr. Feed it to both hashes
// in logical wire order, before the trailer. Revalidate even on cold resume.
static void resident_hash_span(sha256_ctx_t *file, sha256_ctx_t *image, uint32_t addr, uint32_t size) {
  while (size) {
    inherited_watchdog_feed();
    uint32_t n = size < PAGE ? size : PAGE;
    fl_read(addr, g_cache, n);
    sha256_update(file, g_cache, n);
    if (image) sha256_update(image, g_cache, n);
    addr += n;
    size -= n;
  }
}

static bool resident_package_valid(const resident_pin_t *pin) {
  mota_fixed_header_t h;
  uint8_t vectors[8], trailer[sizeof(TRAILER)];
  fl_read(RESIDENT_STAGE, &h, sizeof(h));
  if (memcmp(h.magic, MAGIC, sizeof(h.magic)) || memcmp(h.approval, APRV, sizeof(h.approval)) ||
      h.format_ver != 2u || (h.flags & ~MFLAG_SIGNED) != MFLAG_FULL || h.codec_id != CODEC_FULL ||
      h.hash_algo != 0x12u || h.block_size_log2 != 10u || rd_u32(h.target_id) != pin->id ||
      rd_u32(h.total) != RESIDENT_TOTAL(pin->size) || rd_u32(h.image_size) != pin->size ||
      rd_u32(h.payload_size) != pin->size || memcmp(h.image_hash, pin->image, sizeof(pin->image))) return false;

  const uint32_t payload = RESIDENT_PAYLOAD(pin->size);
  fl_read(payload, vectors, sizeof(vectors));
  fl_read(RESIDENT_TRAILER(pin->size), trailer, sizeof(trailer));
  if (!bootloader_image_vectors_valid(vectors, sizeof(vectors), RESIDENT_START, pin->size) ||
      memcmp(trailer, TRAILER, sizeof(trailer)) || !resident_app_valid()) return false;

  sha256_ctx_t file, image;
  uint8_t digest[32];
  sha256_init(&file);
  sha256_init(&image);
  memset(h.approval, 0, sizeof(h.approval));
  sha256_update(&file, (const uint8_t *)&h, sizeof(h));
  resident_hash_span(&file, NULL, RESIDENT_STAGE + sizeof(h), RESIDENT_HEADER(pin->size) - sizeof(h));
  resident_hash_span(&file, &image, payload, RESIDENT_Z_SIZE);
  if (pin == &resident_s140) {
    resident_hash_span(&file, &image, RESIDENT_SD_TAIL, RESIDENT_SD_SIZE - RESIDENT_Z_SIZE);
  }
  sha256_update(&file, trailer, sizeof(trailer));
  sha256_final(&file, digest);
  if (memcmp(digest, pin->file, sizeof(digest))) return false;
  sha256_final(&image, digest);
  return !memcmp(digest, pin->image, sizeof(digest));
}

// Activation settings occupy the first 32 bytes, bank-copy and tail seals
// use offsets 32 and 64. Append only in unused words. Never erase this page
// for a migration. A normal app installation creates a fresh journal.
#define RESIDENT_LOG_START 0xFF080u
#define RESIDENT_LOG_COUNT 32u
typedef struct {
  uint32_t tag[2];
  uint32_t armed;
  uint32_t done;
} resident_record_t;
_Static_assert(RESIDENT_LOG_START + RESIDENT_LOG_COUNT * sizeof(resident_record_t) <= 0x100000u,
               "Resident journal outside activation page");
#ifndef OTA_DELTA_HOST_TEST
_Static_assert(RESIDENT_LOG_START == BOOTLOADER_SETTINGS_ADDRESS + 128u, "Unexpected activation layout");
#endif

// A torn tag or arm is ignored because no page can be erased until the
// complete record has been read back. A valid arm always owns the transfer.
static bool resident_journal(uint32_t *slot, const resident_pin_t **pending) {
  *slot = 0;
  *pending = NULL;
  for (unsigned i = 0; i < RESIDENT_LOG_COUNT; ++i) {
    const uint32_t address = RESIDENT_LOG_START + i * sizeof(resident_record_t);
    resident_record_t r;
    fl_read(address, &r, sizeof(r));
    if ((r.tag[0] & r.tag[1] & r.armed & r.done) == UINT32_MAX) {
      if (!*slot) *slot = address;
      continue;
    }
    if (r.done == 0 || r.armed == UINT32_MAX) continue;
    const resident_pin_t *target = r.armed == resident_s140.id ? &resident_s140 : NULL;
#if defined(MOTA_HAS_ZEPHYR)
    if (r.armed == resident_zephyr.id) target = &resident_zephyr;
#endif
    if (!target) continue;
    if (memcmp(r.tag, target->file, sizeof(r.tag))) {
#if defined(MOTA_GP37_FIELD)
      // An older loader's journal shares this page. Its package does not
      // belong to this pair. Leave the record occupied and never replay it.
      continue;
#else
      return false;
#endif
    }
    if (*pending) return false;
    *pending = target;
    *slot = address;
  }
  return true;
}

static bool resident_program(uint32_t addr, const uint32_t *words, uint32_t count) {
  uint32_t check[2];
  if (dfu_power_low() || count > 2) return false;
  fl_write_words(addr, words, count);
  fl_read(addr, check, count * sizeof(*check));
  return !memcmp(check, words, count * sizeof(*check));
}

static bool resident_arm(uint32_t address, const resident_pin_t *pin) {
  uint32_t tag[2];
  memcpy(tag, pin->file, sizeof(tag));
  return address && resident_program(address, tag, 2u) &&
         resident_program(address + offsetof(resident_record_t, armed), &pin->id, 1u);
}

static bool resident_copy(const resident_pin_t *pin) {
  // S140's authenticated tail is its only copy. Exclude those pages from
  // every write on return. Installing Zephyr instead erases the entire gap.
  // Copy high to low, with the stack information page and vectors last.
  const uint32_t end = pin == &resident_s140 ? RESIDENT_SD_TAIL : APP_BASE;
  const uint32_t payload = RESIDENT_PAYLOAD(pin->size);
  for (uint32_t pos = end - PAGE; pos >= RESIDENT_START; pos -= PAGE) {
    const uint32_t addr = pos == 0x3000u ? 0x2000u : pos == 0x2000u ? 0x3000u : pos;
    const uint32_t off = addr - RESIDENT_START;
    inherited_watchdog_feed();
    const uint32_t *words = NULL;
    if (off < pin->size) {
      fl_read(payload + off, g_cache, PAGE);
      words = (const uint32_t *)g_cache;
    }
    if (flash_page_matches(addr, words)) continue;
    if (dfu_power_low() || !flash_page_change_verified(addr, words)) return false;
  }
  return resident_identity() == pin;
}

#ifdef MOTA_GP37_RECOVERY
#if !defined(MOTA_GP37_FIELD) || !defined(MOTA_GP37_ZEPHYR)
#error "BLE app recovery requires a GP37 field loader and pinned DFU receiver"
#endif
static bool resident_loan;
uint32_t ota_resident_dispatch(void) {
  if (!resident_is_paired || !resident_is_sd) return 0;
  return resident_loan ? GP37_LOAN_ACTIVE : GP37_SD_ACTIVE;
}

// The DFU receiver cannot write boot settings through the MBR's ACL.
// Rebuild a stale activation record only on a normal software return,
// after authenticating the complete resident and app (including EndF).
static bool resident_reactivate(void) {
  uint32_t size = MOTA_RESIDENT_APP_SIZE;
  if (!resident_app_at_size(size, RESIDENT_APP_LIMIT)) {
#if defined(MOTA_RESIDENT_APP2_SIZE) && MOTA_RESIDENT_APP2_SIZE != MOTA_RESIDENT_APP_SIZE
    size = MOTA_RESIDENT_APP2_SIZE;
    if (!resident_app_at_size(size, RESIDENT_APP_LIMIT)) return false;
#else
    return false;
#endif
  }
  const resident_pin_t *pending;
  uint32_t slot;
  if (!resident_journal(&slot, &pending) || pending || dfu_power_low()) return false;
  inherited_watchdog_feed();
  const uint16_t crc = crc16_region(APP_BASE, size);
  inherited_watchdog_feed();
  return !dfu_power_low() && otah_settings_commit(BANK_VALID_APP_V, crc, size);
}
#endif

int ota_resident_boot(void) {
  const uint32_t trigger = gpregret_get();
  const bool software = resetreas_get() == MOTA_RESETREAS_SOFTWARE;
  resident_is_sd = false;
#ifdef MOTA_GP37_RECOVERY
  // Only a deliberate software reboot grants a single direct-MBR boot.
  // Consume stale markers as well, including after an early power loss.
  resident_loan = software && trigger == GP37_LOAN_REQUEST;
  if (trigger >= GP37_RELEASE_REQUEST && trigger <= GP37_LOAN_REQUEST) gpregret_set(0);
#endif
#if defined(MOTA_GP37_ZEPHYR)
  resident_is_zephyr = false;
#endif
#if defined(MOTA_HAS_ZEPHYR)
  resident_probe = false;
#endif
  if (trigger == RESIDENT_APPLY || trigger == RESIDENT_PROBE) gpregret_set(0);
  const resident_pin_t *current = resident_identity();
#if defined(MOTA_GP37_FIELD)
  // A stock app and its activation settings survive the initial loader
  // upgrade. Only an exact paired app can authorize or resume a low copy.
  // Leave the stock boot, DFU and bootloader-update requests untouched.
  resident_is_paired = resident_app_valid();
#ifdef MOTA_GP37_RECOVERY
  if (current == &resident_zephyr && !resident_is_paired && trigger != 0x57u && trigger != 0x4Eu) {
    gpregret_set(0);
    if (trigger == RESIDENT_APPLY) gpregret2_set(RESIDENT_FAIL);
    if (!trigger && software && resident_reactivate()) return OTA_RESIDENT_RESET;
    resident_is_zephyr = resident_probe = true;
    return OTA_RESIDENT_PROBE;
  }
#endif
  if (!resident_is_paired) {
    resident_is_sd = current == &resident_s140;
    if (trigger == RESIDENT_APPLY || trigger == RESIDENT_PROBE) gpregret2_set(RESIDENT_FAIL);
    return resident_is_sd ? OTA_RESIDENT_READY : OTA_RESIDENT_RECOVER;
  }
#endif
  const resident_pin_t *pending;
  uint32_t slot;
  if (!resident_journal(&slot, &pending)) return OTA_RESIDENT_HALT;
  if (pending || trigger == RESIDENT_APPLY) {
    gpregret_set(0);
#if defined(MOTA_GP37)
    const resident_pin_t *target = &resident_s140;
#if defined(MOTA_GP37_ZEPHYR)
    // A durable record always chooses the target on resume. A fresh
    // request may only select a compiled pin, checked in full below.
    uint8_t id[4];
    fl_read(RESIDENT_STAGE + offsetof(mota_fixed_header_t, target_id), id, sizeof(id));
    if (rd_u32(id) == resident_zephyr.id) target = &resident_zephyr;
    if (pending) target = pending;
#endif
    bool const admitted = pending || (software && (current == target || slot));
#else
    const resident_pin_t *target = pending ? pending :
      current == &resident_s140 ? &resident_zephyr : &resident_s140;
    bool const admitted = pending || (software && current && slot);
#endif
    if (!admitted || dfu_power_low() || !resident_package_valid(target) ||
        (!pending && current != target && !resident_arm(slot, target))) {
      gpregret2_set(RESIDENT_FAIL);
      if (pending) return OTA_RESIDENT_HALT;
    } else if (!pending && current == target) {
      // The in-place tail may already have completed the exact S140.
      gpregret2_set(RESIDENT_SUCCESS);
      return OTA_RESIDENT_RESET;
    } else {
      const uint32_t done = 0;
      if (!resident_copy(target) ||
          !resident_program(slot + offsetof(resident_record_t, done), &done, 1u)) {
        gpregret2_set(RESIDENT_FAIL);
        return OTA_RESIDENT_HALT;
      }
      gpregret2_set(RESIDENT_SUCCESS);
      return OTA_RESIDENT_RESET;
    }
  }
  resident_is_sd = current == &resident_s140;
#if defined(MOTA_GP37)
  // An abandoned or partly written transfer cannot strand a pinned app.
  // Keep DFU available if the app itself is invalid or unrecognized.
#if !defined(MOTA_GP37_FIELD)
  if (!resident_app_valid()) return OTA_RESIDENT_RECOVER;
#endif
#if defined(MOTA_GP37_ZEPHYR)
  resident_is_zephyr = current == &resident_zephyr;
#endif
#else
  if (!current) return OTA_RESIDENT_HALT;
#endif
#ifdef MOTA_GP37_RECOVERY
  if (resident_is_zephyr && software && trigger == DFU_MAGIC_OTA_RESET) {
    gpregret_set(0);
    resident_probe = true;
    return OTA_RESIDENT_PROBE;
  }
#endif
  if (trigger == RESIDENT_PROBE) {
#if defined(MOTA_HAS_ZEPHYR)
    if (software && current == &resident_zephyr) {
      resident_probe = true;
      return OTA_RESIDENT_PROBE;
    }
#endif
    gpregret2_set(RESIDENT_FAIL);
  }
  return OTA_RESIDENT_READY;
}
#endif // MOTA_GP37_LOCAL_PACK
