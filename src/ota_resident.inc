// Only included in the pinned two-way lab loader. The signed containers are
// verified offline and identified here by full SHA-256 (zeroed APRV field).
// Addresses, sizes and digests never come from the journal or transfer.
#if MOTA_RESIDENT_BOARD != MOTA_RESIDENT_BUILD_BOARD || \
    (MOTA_RESIDENT_BOARD != 0x5A340100 && MOTA_RESIDENT_BOARD != 0x5A009600)
  #error "Resident pins must match this board"
#endif

#define RESIDENT_START 0x1000u
#define RESIDENT_Z_SIZE (MOTA_PREAPP_START - RESIDENT_START)
#define RESIDENT_SD_SIZE (MOTA_PREAPP_END - RESIDENT_START)
#define RESIDENT_TOTAL(size) (MOTA_MIN_LEN + (size) + ((size) / 1024u) * 4u)
#define RESIDENT_STAGE(size) ((MOTA_NRF52_APP_END - RESIDENT_TOTAL(size)) & ~(PAGE - 1u))
#define RESIDENT_APPLY 0x69u
#define RESIDENT_PROBE 0x68u
#define RESIDENT_PROBE_COOKIE 0x68u
#define RESIDENT_FAIL  0xBFu

_Static_assert(APP_BASE == MOTA_PREAPP_END && RESIDENT_STAGE(RESIDENT_SD_SIZE) == 0xC7000u &&
               RESIDENT_STAGE(RESIDENT_Z_SIZE) == 0xD7000u, "Unexpected resident staging geometry");
_Static_assert(MOTA_RESIDENT_APP_SIZE > ENDF_LEN &&
               MOTA_RESIDENT_APP_SIZE <= RESIDENT_STAGE(RESIDENT_SD_SIZE) - APP_BASE,
               "Resident transfer would overlap the live app");

typedef struct {
  uint32_t id;
  uint32_t size;
  uint8_t image[32];
  uint8_t file[32];
} resident_pin_t;

static const uint8_t resident_app_sha[] = MOTA_RESIDENT_APP_SHA;
_Static_assert(sizeof(resident_app_sha) == 32, "Need the complete application SHA-256");
static const resident_pin_t resident_zephyr = {
  MOTA_RESIDENT_BOARD | 1u, RESIDENT_Z_SIZE, MOTA_RESIDENT_ZEPHYR_SHA, MOTA_RESIDENT_ZEPHYR_FILE_SHA
};
static const resident_pin_t resident_s140 = {
  MOTA_RESIDENT_BOARD | 2u, RESIDENT_SD_SIZE, MOTA_RESIDENT_S140_SHA, MOTA_RESIDENT_S140_FILE_SHA
};
static bool resident_is_sd;
static bool resident_probe;

bool ota_resident_has_s140(void) { return resident_is_sd; }
bool ota_resident_probe_active(void) { return resident_probe; }

static const resident_pin_t *resident_identity(void) {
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
}

static bool resident_app_valid(uint32_t limit) {
  uint8_t endf[8];
  fl_read(APP_BASE + MOTA_RESIDENT_APP_SIZE - ENDF_LEN, endf, sizeof(endf));
  if (limit < APP_BASE + MOTA_RESIDENT_APP_SIZE || memcmp(endf, ENDF, 4u) ||
      rd_u32(endf + 4u) != MOTA_RESIDENT_APP_SIZE - ENDF_LEN) return false;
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
  if (bounded && (stored < MOTA_RESIDENT_APP_SIZE || stored > limit - APP_BASE)) return false;
  return region_hash_valid(APP_BASE, MOTA_RESIDENT_APP_SIZE, resident_app_sha, false, UINT32_MAX);
}

static bool resident_package_valid(const resident_pin_t *pin, struct mota_min *m) {
  const uint32_t start = RESIDENT_STAGE(pin->size);
  uint8_t vectors[8];
  if (!resident_app_valid(start) || !parse_mota_at(start, MOTA_NRF52_APP_END, m) ||
      !m->approved || m->format_ver != 2u || m->flags != (MFLAG_FULL | MFLAG_SIGNED) ||
      m->codec_id != CODEC_FULL || m->hash_algo != 0x12u || m->block_size_log2 != 10u ||
      m->target_id != pin->id || m->image_size != pin->size || m->payload_size != pin->size ||
      m->total != RESIDENT_TOTAL(pin->size) ||
      memcmp(m->image_hash, pin->image, sizeof(pin->image))) return false;
  fl_read(m->payload_addr, vectors, sizeof(vectors));
  return bootloader_image_vectors_valid(vectors, sizeof(vectors), RESIDENT_START, pin->size) &&
         region_hash_valid(start, m->total, pin->file, false, m->approval_addr) &&
         region_hash_valid(m->payload_addr, pin->size, pin->image, false, UINT32_MAX);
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
    const resident_pin_t *target = r.armed == resident_s140.id ? &resident_s140 :
                                   r.armed == resident_zephyr.id ? &resident_zephyr : NULL;
    if (!target) continue;
    if (*pending || memcmp(r.tag, target->file, sizeof(r.tag))) return false;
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

static bool resident_copy(const resident_pin_t *pin, uint32_t payload) {
  // Copy high to low. Program the SD information page and vectors last.
  // Never stage in low flash. Recheck every page after any reset.
  for (uint32_t pos = APP_BASE - PAGE; pos >= RESIDENT_START; pos -= PAGE) {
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

// This is a one-reset cookie, not an mOTA result or an authorization.
static void resident_cookie(uint8_t value) {
#ifdef OTA_DELTA_HOST_TEST
  otah_gpregret2_set(value);
#else
  NRF_POWER->GPREGRET2 = value;
#endif
}

int ota_resident_boot(void) {
  const uint32_t trigger = gpregret_get();
  const bool software = resetreas_get() == MOTA_RESETREAS_SOFTWARE;
  resident_is_sd = resident_probe = false;
  if (trigger == RESIDENT_APPLY || trigger == RESIDENT_PROBE) gpregret_set(0);
  const resident_pin_t *current = resident_identity();
  // The standalone Zephyr probe asks for UF2 on exit, including its watchdog
  // path. Translate only the paired request on this verified resident. An
  // ordinary 0x57 from the app must continue to reach USB recovery.
  if (gpregret2_get() == RESIDENT_PROBE_COOKIE) {
    resident_cookie(0);
    if (trigger == 0x57u && current == &resident_zephyr) gpregret_set(0x6Du);
  }
  const resident_pin_t *pending;
  uint32_t slot;
  if (!resident_journal(&slot, &pending)) return OTA_RESIDENT_HALT;
  if (pending || trigger == RESIDENT_APPLY) {
    gpregret_set(0);
    const resident_pin_t *target = pending ? pending :
      current == &resident_s140 ? &resident_zephyr : &resident_s140;
    struct mota_min m;
    if ((!pending && (!current || !software || !slot)) || dfu_power_low() ||
        !resident_package_valid(target, &m) || (!pending && !resident_arm(slot, target))) {
      gpregret2_set(RESIDENT_FAIL);
      if (pending || !current) return OTA_RESIDENT_HALT;
    } else {
      const uint32_t done = 0;
      if (!resident_copy(target, m.payload_addr) ||
          !resident_program(slot + offsetof(resident_record_t, done), &done, 1u)) {
        gpregret2_set(RESIDENT_FAIL);
        return OTA_RESIDENT_HALT;
      }
      gpregret2_set(0xB8u);
      return OTA_RESIDENT_RESET;
    }
  }
  if (!current) return OTA_RESIDENT_HALT;
  resident_is_sd = current == &resident_s140;
  if (trigger == RESIDENT_PROBE) {
    if (software && !resident_is_sd) {
      resident_cookie(RESIDENT_PROBE_COOKIE);
      resident_probe = true;
      return OTA_RESIDENT_PROBE;
    }
    gpregret2_set(RESIDENT_FAIL);
  }
  return OTA_RESIDENT_READY;
}
