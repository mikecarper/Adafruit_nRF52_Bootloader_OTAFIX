// Dedicated Companion profile. The application slot holds the complete
// source throughout a stack migration. No scratch in ExtraFS or settings.
// Compiled in the lab-only GP37 field loader instead of its repeater policy.
#if !defined(MOTA_GP37_FIELD) || !defined(MOTA_GP37_ZEPHYR) || MOTA_RESIDENT_BOARD != MOTA_RESIDENT_BUILD_BOARD
#error "Wrong ZDFU loader profile or board"
#endif
#define Z_START 0x1000u
#define Z_STAGING 0xc8000u
#define Z_LOADER 0xf4000u
#define Z_COPY_TRIGGER 0x63u
_Static_assert(APP_BASE == 0x26000u && PAGE == 4096u && MOTA_RESIDENT_S140_SIZE == APP_BASE - Z_START &&
               MOTA_RESIDENT_ZEPHYR_SIZE > 0 && MOTA_RESIDENT_ZEPHYR_SIZE <= MOTA_RESIDENT_S140_SIZE && MOTA_RESIDENT_ZEPHYR_SIZE % PAGE == 0 &&
               ZDFU_INSTALL_SIZE == MOTA_RESIDENT_ZEPHYR_SIZE + PAGE &&
               ZDFU_RESTORE_SIZE == MOTA_RESIDENT_S140_SIZE + PAGE &&
               Z_STAGING + MOTA_NRF52_BL_SIZE == 0xd2000u, "ZDFU geometry");

static bool z_s140, z_receiver, z_launch_dfu;
bool ota_resident_paired(void) { return false; }
bool ota_resident_has_s140(void) { return z_s140; }
bool ota_resident_has_zephyr(void) { return z_receiver; }
bool ota_resident_probe_active(void) { return z_launch_dfu; }
bool ota_resident_ble_allowed(bool explicit_ble) { return explicit_ble && z_s140; }
static bool resident_app_allowed(uint32_t size, const uint8_t digest[32]) {
  // No repeater loan, hybrid delta or alternate app while the receiver runs.
  (void)size;
  (void)digest;
  return false;
}
static bool z_match(uint32_t address, uint32_t size, const uint8_t hash[32]) {
  return region_hash_valid(address, size, hash, false, UINT32_MAX);
}

#ifdef ZDFU_SIGNED
// The entry is linked into the immutable receiver, never the downloaded
// application. Only call it after authenticating every receiver page.
_Static_assert((ZDFU_VERIFY_ADDR & 1u) && ZDFU_VERIFY_ADDR > Z_START &&
               ZDFU_VERIFY_ADDR < Z_START + MOTA_RESIDENT_ZEPHYR_SIZE, "ZDFU verifier outside pinned flash");
static bool z_allowed(bool loader) {
  if (!z_receiver) return false;
  uint8_t digest[32];
  inherited_watchdog_feed();
#ifdef OTA_DELTA_HOST_TEST
  uint32_t size = z_test_verify_record(loader, digest);
#else
  typedef uint32_t (*verify_fn)(bool, uint8_t *);
  uint32_t size = ((verify_fn)ZDFU_VERIFY_ADDR)(loader, digest);
#endif
  inherited_watchdog_feed();
  if (loader) return size == MOTA_NRF52_BL_SIZE && z_match(Z_STAGING, size, digest);
  return size > 8u && !(size & 3u) && size <= Z_STAGING - 2 * PAGE - APP_BASE &&
         z_match(APP_BASE, size, digest);
}
#else
_Static_assert(MOTA_RESIDENT_APP_SIZE >= 8u && MOTA_RESIDENT_APP_SIZE <= Z_STAGING - APP_BASE,
               "ZDFU geometry: app overlaps staging");
static bool z_allowed(bool loader) {
  const mota_ram_capabilities_t *cap = &g_mota_ram_capabilities;
  return loader ? z_match(Z_STAGING, MOTA_NRF52_BL_SIZE, cap->app2_sha)
                : z_match(APP_BASE, MOTA_RESIDENT_APP_SIZE, cap->app_sha);
}
#endif

// One durable source and fixed destination. Validate the full installer
// again on every restart. A torn destination can never redirect a write.
static int z_copy(uint32_t size, const uint8_t expected[32]) {
  for (uint32_t pos = APP_BASE; pos > Z_START;) {
    pos -= PAGE;
    inherited_watchdog_feed();
    uint32_t off = pos - Z_START;
    const uint32_t *words = NULL;
    if (off < size) {
      fl_read(APP_BASE + PAGE + off, g_cache, PAGE);
      words = (const uint32_t *)g_cache;
    }
    if (!flash_page_matches(pos, words) &&
        (dfu_power_low() || !flash_page_change_verified(pos, words))) return OTA_RESIDENT_HALT;
  }
  return z_match(Z_START, size, expected) ? OTA_RESIDENT_RESET : OTA_RESIDENT_HALT;
}

int ota_resident_boot(void) {
  static const uint8_t sd[] = MOTA_RESIDENT_S140_SHA;
  static const uint8_t install[] = ZDFU_INSTALL_SHA;
  static const uint8_t restore[] = ZDFU_RESTORE_SHA;
  const mota_ram_capabilities_t *cap = &g_mota_ram_capabilities;
  const uint32_t entry = gpregret_get();
  const bool usb = entry == 0x57u || entry == 0x4eu;
  z_launch_dfu = false;
  z_s140 = z_match(Z_START, MOTA_RESIDENT_S140_SIZE, sd);
  z_receiver = !z_s140 && z_match(Z_START, MOTA_RESIDENT_ZEPHYR_SIZE, cap->zephyr_file_sha);

  if (!z_receiver && z_match(APP_BASE, ZDFU_INSTALL_SIZE, install)) {
    gpregret_set(0);
    return z_copy(MOTA_RESIDENT_ZEPHYR_SIZE, cap->zephyr_file_sha);
  }
  if (z_match(APP_BASE, ZDFU_RESTORE_SIZE, restore)) {
    if (!z_s140) {
      gpregret_set(DFU_MAGIC_OTA_LEGACY);
      return z_copy(MOTA_RESIDENT_S140_SIZE, sd);
    }
    // Never run a completed return capsule as a normal application.
    if (!usb && entry != DFU_MAGIC_OTA_LEGACY && !dfu_ble_recovery_magic(entry)) {
      gpregret_set(DFU_MAGIC_OTA_LEGACY);
      return OTA_RESIDENT_RESET;
    }
  }
  if (z_s140) return OTA_RESIDENT_READY;
  if (!z_receiver || usb) return OTA_RESIDENT_RECOVER;
  gpregret_set(0);
#if defined(ZDFU_HAS_NEXT) || defined(ZDFU_SIGNED)
  if (entry == Z_COPY_TRIGGER && resetreas_get() == MOTA_RESETREAS_SOFTWARE &&
      z_allowed(true) && !dfu_power_low()) {
    // The MBR owns the copy and its recovery. A stale stage, an
    // interrupted download or a mismatched loader cannot authorize it.
#ifdef OTA_DELTA_HOST_TEST
    z_test_mbr_copy(Z_STAGING);
#else
    sd_mbr_command_t command = {
      .command = SD_MBR_COMMAND_COPY_BL,
      .params.copy_bl.bl_src = (uint32_t *)Z_STAGING,
      .params.copy_bl.bl_len = MOTA_NRF52_BL_SIZE / 4u,
    };
    (void)sd_mbr_command(&command);
#endif
    return OTA_RESIDENT_RESET;
  }
#endif
  // Use the MBR handoff for both verified images. The single-bank settings
  // saved by the old USB installer do not describe a Zephyr BLE download.
  z_launch_dfu = entry == DFU_MAGIC_OTA_RESET || entry == DFU_MAGIC_OTA_LEGACY ||
                 !z_allowed(false);
  return OTA_RESIDENT_PROBE;
}
