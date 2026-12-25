// Compile twice. The include path selects the released or current flash
// model and its own ota_delta.c. Do not use a relative include here.
#include <assert.h>
#define main original_bootloader_mota_test
#include <bootloader_mota_test.c>
#undef main

enum { VALID, WRONG_BOARD, WRONG_NAME, WRONG_LAYOUT, WRONG_FWID, WRONG_TARGET, CASES };
static uint8_t packages[CASES][BOOT_UPDATE_PACKAGE_SIZE];
static uint8_t s140[MOTA_NRF52_APP_BASE - 0x1000u];
static uint8_t before[sizeof(FLASH)];
#if defined(MOTA_GP37_FIELD)
static uint8_t app[MOTA_RESIDENT_APP_SIZE];
#endif

static void receive(bool paired, bool intact, bool raw, unsigned candidate, bool corrupt) {
  reset_device();
#if defined(MOTA_SD_DUAL_STORE)
  // A physical reset also clears these .bss selectors between handoffs.
  g_sd_source = g_sd_auth_loaded = false;
#endif
  memcpy(FLASH + 0x1000u, s140, sizeof(s140));
  if (!intact) {
    FLASH[0x1010u] ^= 1u; // Leave the S140 information words intact.
  }
  // Use the model's ordinary app with a valid EndF at the 696 KiB limit.
  // This exercises the digest check even when both app sizes match.
  memset(FLASH + MOTA_NRF52_EXTRAFS_START, 0xFF, TEST_RAW_START - MOTA_NRF52_EXTRAFS_START);
  install_valid_endf(MOTA_NRF52_EXTRAFS_START - ENDF_LEN);
  g_bank0_size                       = MOTA_NRF52_EXTRAFS_START - APP_BASE;
  g_installed_boot_info.boot_version = 0x020416FFu;
#if defined(MOTA_GP37_FIELD)
  const uint8_t *installed = packages[VALID] + BOOT_UPDATE_PAYLOAD_OFFSET;
  memcpy(FLASH + MOTA_NRF52_BL_START, installed, MOTA_NRF52_BL_SIZE);
  assert(bootloader_image_info(installed, MOTA_NRF52_BL_START, MOTA_NRF52_BL_SIZE,
                               TEST_BOARD_ID, TEST_DEVICE_NAME_FIELD, &g_installed_boot_info));
  if (paired) {
    memset(FLASH + APP_BASE, 0xFF, TEST_RAW_START - APP_BASE);
    memcpy(FLASH + APP_BASE, app, sizeof(app));
    g_bank0_size = sizeof(app);
  }
#endif
  g_bank0_crc = otah_crc16(APP_BASE, g_bank0_size);
  memcpy(before, FLASH, sizeof(FLASH));
  const uint8_t *wire  = packages[candidate];
  const uint8_t *image = wire + BOOT_UPDATE_PAYLOAD_OFFSET;
  if (raw) {
    // MeshCore unpacks and hashes the approved payload before requesting
    // RAW1. This is its wire ABI, independent of the receiver's definitions.
    uint8_t *record = FLASH + TEST_RAW_START + MOTA_NRF52_BL_SIZE;
    memcpy(FLASH + TEST_RAW_START, image, MOTA_NRF52_BL_SIZE);
    memcpy(record, "RAW1", 4u);
    memcpy(record + 4u, wire + 15u, 4u);
    memcpy(record + 8u, wire + 32u, 32u);
    g_gpregret2 = 0xE2u;
  } else {
    stage(wire, BOOT_UPDATE_PACKAGE_SIZE);
  }
  if (corrupt) {
#if defined(TEST_SD_PATH)
    QSPI[SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE + 4096u] ^= 1u;
#else
    FLASH[TEST_RAW_START + 4096u] ^= 1u;
#endif
  }
#if defined(MOTA_GP37_FIELD)
  assert(ota_resident_boot() == OTA_RESIDENT_READY);
  assert(ota_resident_paired() == paired && ota_resident_has_s140() == intact);
#endif
  g_mbr_success = 1;
  const bool     applied  = ota_delta_check_and_apply();
  const unsigned expected = !intact || candidate == WRONG_TARGET ? GPREGRET2_BL_POLICY :
#if defined(TEST_SD_PATH)
                            corrupt ? GPREGRET2_BL_APPROVAL :
#else
                            corrupt ? GPREGRET2_BL_INTEGRITY :
#endif
                            candidate != VALID ? GPREGRET2_BL_MANIFEST : GPREGRET2_BL_MBR_HANDOFF;
  if (g_gpregret2 != expected) {
    fprintf(stderr, "paired=%d raw=%d intact=%d case=%u corrupt=%d got %02X expected %02X\n",
            paired, raw, intact, candidate, corrupt, g_gpregret2, expected);
    exit(1);
  }
  assert(g_gpregret == 0 && applied == (expected == GPREGRET2_BL_MBR_HANDOFF));
  assert(g_mbr_calls == (int)applied);
  if (applied) {
    assert(g_mbr_source == TEST_RAW_START && g_mbr_words * 4u == MOTA_NRF52_BL_SIZE);
    assert(memcmp(FLASH + g_mbr_source, image, MOTA_NRF52_BL_SIZE) == 0);
  }
#if defined(TEST_SD_PATH)
  assert(g_qspi_init_calls == (int)intact && g_qspi_deinit_calls == g_qspi_init_calls);
  assert(!memcmp(&SD_AUTH, &(mota_sd_auth_t){0}, sizeof(SD_AUTH)));
#else
  assert(!g_qspi_init_calls && !g_qspi_deinit_calls);
#endif
  assert(!ota_delta_check_and_apply() && g_mbr_calls == (int)applied); // request consumed
  assert(!g_qspi_writes && !g_settings_writes);
  assert(!memcmp(before, FLASH, TEST_RAW_START));
  assert(!memcmp(before + MOTA_NRF52_APP_END, FLASH + MOTA_NRF52_APP_END, sizeof(FLASH) - MOTA_NRF52_APP_END));
}

static void exercise(bool raw) {
  for (unsigned i = 0; i < CASES; ++i) {
    if (raw && i == WRONG_TARGET) {
      continue; // RAW1 hands off the image, not its container.
    }
    receive(false, true, raw, i, false);
  }
  receive(false, true, raw, VALID, true);
#if defined(MOTA_GP37_FIELD)
  receive(true, true, raw, VALID, false);
  receive(true, false, raw, VALID, false);
  printf("GP37 field %s, ordinary + pinned apps, missing S140 rejected", raw ? "RAW1" : "v3");
#else
  printf("OTAFIX 2.4.22 v3, ordinary app");
#endif
#if defined(TEST_SD_PATH)
  puts(", SD staging, exact MBR source and negative cases passed");
#else
  puts(", internal staging, exact MBR source and negative cases passed");
#endif
}

int main(void) {
  assert(fread(s140, sizeof(s140), 1, stdin) == 1);
  assert(fread(packages, sizeof(packages), 1, stdin) == 1);
  // MeshCore writes approval before handing the staged image to the loader.
  for (unsigned i = 0; i < CASES; ++i) {
    memcpy(packages[i] + 201u, APRV, sizeof(APRV));
  }
#if defined(MOTA_GP37_FIELD)
  assert(fread(app, sizeof(app), 1, stdin) == 1 && fgetc(stdin) == EOF);
  // The field test must compile with exactly the supplied loader's pins.
  const uint8_t *image = packages[VALID] + BOOT_UPDATE_PAYLOAD_OFFSET;
  unsigned       matches = 0;
  for (size_t i = 0; i + sizeof(g_mota_ram_capabilities) <= MOTA_NRF52_BL_SIZE; i += 4u) {
    if (!memcmp(image + i, &g_mota_ram_capabilities, sizeof(g_mota_ram_capabilities))) {
      ++matches;
    }
  }
  assert(matches == 1);
#endif
#if !defined(MOTA_APP_PREPARED_BOOTLOADER_ONLY)
  exercise(false);
#endif
#if defined(MOTA_APP_PREPARED_BOOTLOADER)
  exercise(true);
#endif
  return 0;
}
