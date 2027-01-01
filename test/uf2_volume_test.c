// Exercise the production GhostFAT reader and writer with T-Echo Lite's
// identity/layout. Only hardware flash accesses are redirected to a host array.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../src/usb/tusb_config.h"

_Static_assert(CFG_TUD_CDC == 1, "USB serial recovery is required");
#if defined(SIGNED_FW) && !defined(FORCE_UF2)
#if defined(CFG_TUD_MSC) && CFG_TUD_MSC
#error "Signed firmware requires an explicit UF2 opt-in"
#endif
int main(void) { puts("Signed USB serial recovery without a UF2 drive PASS"); return 0; }
#else
_Static_assert(CFG_TUD_MSC == 1, "Expected a UF2 volume");

#define UF2_VERSION            "v0.11.0-OTAFIX2.4.10"
#define MOTA_SOFTDEVICE_FAMILY 140
#define MOTA_SOFTDEVICE_FWID   0x00B6

static uint8_t flash_image[1024u * 1024u];
static unsigned erases, programs, invalidations, bootloader_writes, bootloader_validations;
static unsigned erases_at_invalidation;
static bool reject_bootloader;
static bool live_app_fits = true;
static unsigned endf_checks;
static bool app_valid = true;
static uint32_t permanent_app_size;
uint32_t bootloader_app_size(uint32_t recorded_size) {
  return permanent_app_size && app_valid ? permanent_app_size : recorded_size;
}
static bool serial_active, fault_on_program;
static unsigned progress_calls, progress_written, progress_total;
#if defined(MOTA_GP37_FIELD)
static bool s140_verified;
bool ota_resident_has_s140(void) { return s140_verified; }
#if defined(MOTA_STANDARD_PACK)
static bool packed_duplicate;
bool ota_resident_pack_disposable(uint32_t size) {
  return packed_duplicate && size && size <= 696u * 1024u;
}
#endif
#endif

#include "dfu_status.h"
static bool low_power;
bool dfu_power_low(void) { return low_power; }
static dfu_ui_state_t phase;
void board_dfu_status(dfu_ui_state_t state) { phase = state; }
void board_dfu_progress(uint32_t written, uint32_t total) {
  assert(written && written <= total);
  ++progress_calls;
  progress_written = written;
  progress_total = total;
}

static const void *flash_pointer(const void *ptr, size_t len) {
  uintptr_t address = (uintptr_t)ptr;
  if (address < sizeof(flash_image)) {
    assert(len <= sizeof(flash_image) - address);
    return flash_image + address;
  }
  return ptr;
}

static void *flash_memcpy(void *dst, const void *src, size_t len) {
  return memcpy(dst, flash_pointer(src, len), len);
}

static int flash_memcmp(const void *left, const void *right, size_t len) {
  return memcmp(flash_pointer(left, len), flash_pointer(right, len), len);
}

#define memcpy flash_memcpy
#define memcmp flash_memcmp
#include "../src/usb/uf2/ghostfat.c"
#if defined(MOTA_RAK_AUTO_STORE)
#define ALTERNATE_BOOTLOADER_STAGE MOTA_NRF52_INTERNAL_BL_SLOT_START
static bool stage_write_range(uint32_t dst, uint32_t len) {
  uint32_t const end = dst + len;
  return (dst >= BOOTLOADER_ADDR_NEW_RECEIVED &&
          end <= BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE) ||
         (dst >= ALTERNATE_BOOTLOADER_STAGE &&
          end <= ALTERNATE_BOOTLOADER_STAGE + DFU_BL_IMAGE_MAX_SIZE);
}
#else
static bool stage_write_range(uint32_t dst, uint32_t len) {
  return dst >= BOOTLOADER_ADDR_NEW_RECEIVED &&
         dst + len <= BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE;
}
#endif
#undef memcpy
#undef memcmp

uf2_test_ficr_t uf2_test_ficr = {.INFO = {.RAM = 256}};
static bootloader_settings_t app_settings;

void bootloader_util_settings_get(const bootloader_settings_t** settings) {
  *settings = &app_settings;
}

void flash_nrf5x_erase(uint32_t dst, uint32_t len) {
  assert(len == CODE_PAGE_SIZE);
  dst &= ~(CODE_PAGE_SIZE - 1u);
  assert(dst >= DFU_BANK_0_REGION_START &&
         (dst + len <= USER_FLASH_END || stage_write_range(dst, len)));
  memset(flash_image + dst, 0xFF, len);
  erases++;
}
void flash_nrf5x_discard(void) {}
bool dfu_serial_write_active(void) { return serial_active; }
void flash_nrf5x_invalidate_app_settings(void) {
  erases_at_invalidation = erases;
  invalidations++;
}
bool flash_nrf5x_write_erased(uint32_t dst, const void *src, uint32_t len) {
  assert(dst >= DFU_BANK_0_REGION_START && dst + len <= USER_FLASH_END);
  memcpy(flash_image + dst, src, len);
  if (fault_on_program) flash_image[dst + len - 1] ^= 1;
  programs++;
  return memcmp(flash_image + dst, src, len) == 0;
}
bool flash_nrf5x_write(uint32_t dst, const void *src, uint32_t len, bool need_erase) {
  assert(!need_erase && stage_write_range(dst, len));
  memcpy(flash_image + dst, src, len);
  bootloader_writes++;
  return true;
}
bool flash_nrf5x_matches(uint32_t dst, const void *src, uint32_t len) {
  assert(stage_write_range(dst, len));
  return memcmp(flash_image + dst, src, len) == 0;
}
bool flash_nrf5x_flush(bool need_erase) { (void)need_erase; return true; }
bool bootloader_app_is_valid(void) { return app_valid; }
uint32_t bootloader_app_write_limit(uint32_t base) { assert(base == DFU_BANK_0_REGION_START); return USER_FLASH_END; }
bool bootloader_flash_is_erased(uint32_t start, uint32_t end) {
  for (uint32_t i = start; i < end; i++) if (flash_image[i] != 0xff) return false;
  return true;
}
bool ota_delta_live_app_fits_below(uint32_t ceiling) {
  assert(ceiling == BOOTLOADER_ADDR_NEW_RECEIVED);
  endf_checks++;
  return live_app_fits;
}
uint32_t dfu_image_policy_validate(const uint8_t *image, uint32_t size,
                                   const dfu_start_packet_t *packet) {
  assert((uintptr_t)image == bootloader_staging_address());
  assert(size == DFU_BL_IMAGE_MAX_SIZE && packet->dfu_update_mode == DFU_UPDATE_BL &&
         packet->bl_image_size == size && packet->sd_image_size == 0 &&
         packet->app_image_size == 0);
  bootloader_validations++;
  return reject_bootloader ? 1u : NRF_SUCCESS;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void test_volume(void) {
  enum { backup_blocks = (DFU_BANK_0_REGION_START - USER_FLASH_START + CODE_PAGE_SIZE) / 256u + 1u };
  static UF2_Block backup[backup_blocks];
  uint8_t sector[512] __attribute__((aligned(4)));
  uint8_t copy[512] __attribute__((aligned(4)));
  uint32_t vectors[] = {0x20040000u, DFU_BANK_0_REGION_START + 9u};
  for (size_t i = 0; i < sizeof(flash_image); i++) {
    flash_image[i] = (uint8_t)(i ^ (i >> 8));
  }
  memcpy(flash_image + DFU_BANK_0_REGION_START, vectors, sizeof(vectors));
  app_settings.bank_0_size = CODE_PAGE_SIZE + 17u;
  uf2_init();
  // An update can invalidate the settings while the host has the FAT cached.
  app_settings.bank_0_size = 0;
  erases = programs = invalidations = 0;
  read_block(0, sector);
  assert(sector[510] == 0x55 && sector[511] == 0xAA);
  assert(le16(sector + 11) == 512 && sector[13] == 1 && sector[16] == 2);
  uint32_t reserved = le16(sector + 14);
  uint32_t fat_sectors = le16(sector + 22);
#if defined(DFU_COMPACT_UI)
  assert(le32(sector + 39) == 0x00420046u);
#else
  assert(le32(sector + 39) == 0x00420045u);
#endif
  uint32_t root = reserved + 2u * fat_sectors;
  uint32_t first_data = root + (le16(sector + 17) * 32u + 511u) / 512u;
  read_block(root, sector);
  assert(memcmp(sector, "TECHOLITE  ", 11) == 0 && sector[11] == 0x28);
  assert(memcmp(sector + 32, "INFO_UF2TXT", 11) == 0);
#if defined(DFU_COMPACT_UI)
  unsigned const current_entry = 2;
  uint16_t const first_cluster = 2;
  assert(le16(sector + 32 + 26) == 0 && le32(sector + 32 + 28) == 0);
#else
#if defined(UF2_ID_ONLY)
  unsigned const current_entry = 2;
  uint16_t const first_cluster = 3;
#else
  unsigned const current_entry = 3;
  uint16_t const first_cluster = 4;
  assert(memcmp(sector + 64, "INDEX   HTM", 11) == 0);
#endif
  uint32_t info_sizes[2];
  for (unsigned entry = 1; entry < current_entry; entry++) {
    assert(le16(sector + 32u * entry + 26) == entry + 1);
    info_sizes[entry - 1] = le32(sector + 32u * entry + 28);
    assert(info_sizes[entry - 1] > 32 && info_sizes[entry - 1] < 512);
  }
#endif
  const uint8_t* current = sector + current_entry * 32u;
  assert(memcmp(current, "CURRENT UF2", 11) == 0 && current[11] == 0x01);
  assert(le16(current + 20) == 0 && le16(current + 26) == first_cluster);
  assert(le32(current + 28) == backup_blocks * 512u && current[32] == 0);
#if !defined(DFU_COMPACT_UI)
  read_block(first_data, sector);
  assert(strlen((const char *)sector) == info_sizes[0]);
  assert(strstr((const char *)sector, "UF2 Bootloader v0.11.0-OTAFIX2.4.10\r\n"));
  assert(strstr((const char *)sector, "Board-ID: " UF2_BOARD_ID "\r\n"));
#if defined(UF2_ID_ONLY)
  assert(!strstr((const char *)sector, "<script>"));
  ++first_data;
#else
  assert(strstr((const char *)sector, "Model: " UF2_PRODUCT_NAME "\r\n"));
#if defined(MOTA_GP37_FIELD)
  assert(strstr((const char *)sector, "(MOTAGP37)\r\n"));
#else
  assert(strstr((const char *)sector, "SoftDevice: S140 0x00B6\r\n"));
#endif
  read_block(first_data + 1, sector);
  assert(strlen((const char *)sector) == info_sizes[1]);
  assert(strstr((const char *)sector, UF2_INDEX_URL));
  assert(strstr((const char *)sector, "</script>"));
  first_data += 2;
#endif
#endif

  // Verify both FAT copies, including the backup's cross-sector cluster chain.
  for (uint32_t s = 0; s < fat_sectors; s++) {
    read_block(reserved + s, sector);
    read_block(reserved + fat_sectors + s, copy);
    assert(memcmp(sector, copy, sizeof(sector)) == 0);
    for (uint32_t i = 0; i < 256u; i++) {
      uint32_t cluster = s * 256u + i;
      const uint32_t end = first_cluster + backup_blocks;
      uint16_t expected = 0;
      if (cluster < first_cluster || cluster + 1u == end) {
        expected = cluster == 0 ? 0xFFF8u : 0xFFFFu;
      } else if (cluster < end) {
        expected = (uint16_t)(cluster + 1u);
      }
      assert(le16(sector + 2u * i) == expected);
    }
  }

  WriteState state = {0};
  // Verify the actual SoftDevice and application bytes. Replayed sectors must
  // never start a transfer, invalidate settings, erase or program flash.
  for (uint32_t i = 0; i < backup_blocks; ++i) {
    read_block(first_data + i, sector);
    assert(le32(sector) == UF2_MAGIC_START0 && le32(sector + 4) == UF2_MAGIC_START1);
    assert(le32(sector + 8) == UF2_FLAG_FAMILYID && le32(sector + 508) == UF2_MAGIC_END);
    uint32_t addr = USER_FLASH_START + i * 256u;
    assert(le32(sector + 12) == addr && le32(sector + 16) == 256);
    assert(le32(sector + 20) == i && le32(sector + 24) == backup_blocks);
    assert(le32(sector + 28) == CFG_UF2_BOARD_APP_ID);
    assert(memcmp(sector + 32, flash_image + addr, 256) == 0);
    assert(write_block(first_data + i, sector, &state) == -1);
    memcpy(&backup[i], sector, sizeof(backup[i]));
  }
  assert(state.numWritten == 0 && state.numBlocks == 0 && !state.aborted);
  assert(progress_calls == 0);
  assert(erases == 0 && programs == 0 && invalidations == 0);

  // Prefill each free sector to catch short initializations.
  static const uint8_t zero[512];
  uint32_t free_lba = first_data + backup_blocks;
  for (uint32_t lba = free_lba; lba < BPB_TOTAL_SECTORS; lba++) {
    memset(sector, 0xa5, sizeof(sector));
    read_block(lba, sector);
    assert(memcmp(sector, zero, sizeof(zero)) == 0);
  }

  // Restore a saved backup as a new file, including a matching SoftDevice.
  memset(flash_image + DFU_BANK_0_REGION_START, 0xff, 2u * CODE_PAGE_SIZE);
  assert(free_lba + backup_blocks <= BPB_TOTAL_SECTORS);
  for (uint32_t i = 0; i < backup_blocks; ++i) {
    unsigned retries = 0;
    int result;
    while ((result = write_block(free_lba + i, (uint8_t*)&backup[i], &state)) == 0) {
      assert(++retries <= 2);
    }
    assert(result == 512 && !state.aborted);
    assert(progress_calls == i + 1 && progress_written == (i + 1) * 256 && progress_total == backup_blocks * 256);
    assert(memcmp(flash_image + backup[i].targetAddr, backup[i].data, 256) == 0);
  }
  assert(state.appValidated && state.numWritten == backup_blocks);
  assert(erases == 2 && programs == CODE_PAGE_SIZE / 256u + 1u && invalidations == 1);
  erases = programs = invalidations = 0;
  progress_calls = 0;
  state = (WriteState){0};

  // A new application must still flash, including right after a cached echo.
  UF2_Block app = {
    .magicStart0 = UF2_MAGIC_START0, .magicStart1 = UF2_MAGIC_START1,
    .magicEnd = UF2_MAGIC_END, .flags = UF2_FLAG_FAMILYID,
    .targetAddr = DFU_BANK_0_REGION_START, .payloadSize = 256,
    .numBlocks = 1, .familyID = CFG_UF2_BOARD_APP_ID
  };
  memcpy(app.data, vectors, sizeof(vectors));
  low_power = true;
  assert(write_block(free_lba, (uint8_t *)&app, &state) == -1);
  assert(state.aborted && !erases && !invalidations && !programs);
  state = (WriteState){0};
  low_power = false;
  UF2_Block bad_target = app;
  bad_target.targetAddr = USER_FLASH_END;
  assert(write_block(free_lba, (uint8_t *)&bad_target, &state) == -1);
  assert(state.aborted && !erases && !invalidations && !programs);
  state = (WriteState){0};
  serial_active = true;
  assert(write_block(free_lba, (uint8_t*)&app, &state) == UF2_WRITE_CONFLICT);
  assert(!state.updateKind && !state.aborted && !invalidations && !erases && !programs);
  serial_active = false;
  assert(write_block(free_lba - 1, (uint8_t*)&app, &state) == -1 && state.numBlocks == 0);
  memset(sector, 0xa5, sizeof(sector));
  assert(write_block(free_lba, sector, &state) == -1 && state.numWritten == 0);

  // The host can keep sending sectors after a failed WRITE10. Reject each
  // one, then accept a valid file on the same mount without resetting state.
  UF2_Block oversized = app;
  oversized.numBlocks = (USER_FLASH_END - DFU_BANK_0_REGION_START) / 256u + 1;
  for (oversized.blockNo = 0; oversized.blockNo < oversized.numBlocks; ++oversized.blockNo) {
    oversized.targetAddr = DFU_BANK_0_REGION_START + oversized.blockNo * 256u;
    assert(write_block(free_lba + oversized.blockNo, (uint8_t *)&oversized, &state) == UF2_WRITE_TOO_LARGE);
  }
  assert(!state.aborted && !state.updateKind && !state.numBlocks && !state.numWritten);
  assert(erases == 0 && programs == 0 && invalidations == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 512);
  assert(state.appValidated && !state.aborted && state.numWritten == 1);
  assert(progress_calls == 1 && progress_written == 256 && progress_total == 256);
  assert(phase == DFU_UI_VERIFY);
  assert(erases == 1 && programs == 1 && invalidations == 1);
  assert(memcmp(flash_image + app.targetAddr, app.data, 256) == 0);
  // Reads still return zero after a write. Matching retransmission is
  // accepted once, and a conflicting one cannot overwrite the flashed bytes.
  read_block(free_lba, sector);
  assert(memcmp(sector, zero, sizeof(zero)) == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 512);
  app.data[128] ^= 1;
  assert(write_block(free_lba, (uint8_t *)&app, &state) == -1 && state.aborted);
  assert(erases == 1 && programs == 1 && state.numWritten == 1);

  // A failed flash word must not become the reference CRC for a "good" image.
  state = (WriteState){0};
  fault_on_program = true;
  assert(write_block(free_lba, (uint8_t*)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t*)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t*)&app, &state) == -1);
  assert(state.aborted && !state.appValidated && state.numWritten == 0);
  assert(progress_calls == 1);
  fault_on_program = false;

  // S140 6.1.1 leaves exactly 824 KiB, including both filesystems.
  _Static_assert(USER_FLASH_END == BOOTLOADER_REGION_START &&
                 USER_FLASH_END - DFU_BANK_0_REGION_START == 824u * 1024u,
                 "Single-bank updates must reach the bootloader boundary");
  memset(flash_image + MOTA_NRF52_EXTRAFS_START, 0xa5,
         sizeof(flash_image) - MOTA_NRF52_EXTRAFS_START);
  state = (WriteState){0};
  app.familyID = CFG_UF2_FAMILY_APP_ID;
  app.numBlocks = (USER_FLASH_END - DFU_BANK_0_REGION_START) / 256u;
  assert(free_lba + app.numBlocks <= BPB_TOTAL_SECTORS);
  for (app.blockNo = 0; app.blockNo < app.numBlocks; ++app.blockNo) {
    app.targetAddr = DFU_BANK_0_REGION_START + app.blockNo * 256u;
    memcpy(app.data + 128, &app.blockNo, sizeof(app.blockNo));
    unsigned retries = 0;
    int result;
    while ((result = write_block(free_lba + app.blockNo, (uint8_t *)&app, &state)) == 0) {
      assert(++retries <= 2);
    }
    assert(result == 512 && !state.aborted);
    assert(memcmp(flash_image + app.targetAddr, app.data, 256) == 0);
  }
  assert(state.appValidated && state.appSize == USER_FLASH_END - DFU_BANK_0_REGION_START);
  for (uint32_t i = USER_FLASH_END; i < sizeof(flash_image); ++i) assert(flash_image[i] == 0xa5);

  app_settings.bank_0 = BANK_VALID_APP;
  app_settings.bank_0_size = state.appSize;
  uf2_init();
  assert(current_blocks == CURRENT_MAX_BLOCKS);
  read_block(first_data + current_blocks - 1u, sector);
  assert(le32(sector + 12) == BOOTLOADER_REGION_START - 256u);
  assert(memcmp(sector + 32, app.data, 256) == 0);
  app_valid = false;
  uf2_init();
  assert(current_blocks == (0xEA000u - USER_FLASH_START) / 256u);
  app_valid = true;

  // Older, erased or unreasonable settings have a bounded full-region export.
  static const uint32_t unknown_sizes[] = {0, UINT32_MAX, USER_FLASH_END - DFU_BANK_0_REGION_START + 1u};
  for (size_t i = 0; i < sizeof(unknown_sizes) / sizeof(unknown_sizes[0]); ++i) {
    app_settings.bank_0_size = unknown_sizes[i];
    uf2_init();
    read_block(root, sector);
    const uint32_t blocks = (CURRENT_FALLBACK_END - USER_FLASH_START) / 256u;
    assert(le32(sector + current_entry * 32u + 28) == blocks * 512u);
    read_block(first_data + blocks - 1u, sector);
    assert(le32(sector + 12) == CURRENT_FALLBACK_END - 256u);
    read_block(first_data + blocks, sector);
    assert(memcmp(sector, zero, sizeof(zero)) == 0);
  }
}

static UF2_Block bootloader_block(uint32_t number, uint32_t count) {
  UF2_Block block = {
    .magicStart0 = UF2_MAGIC_START0, .magicStart1 = UF2_MAGIC_START1,
    .magicEnd = UF2_MAGIC_END, .flags = UF2_FLAG_FAMILYID,
    .targetAddr = BOOTLOADER_ADDR_START + number * 256u, .payloadSize = 256,
    .blockNo = number, .numBlocks = count, .familyID = CFG_UF2_FAMILY_BOOT_ID
  };
  memset(block.data, (int)(number + 1), block.payloadSize);
  return block;
}

static void send_bootloader_block(UF2_Block *block, WriteState *state) {
  unsigned retries = 0;
  int result;
  while ((result = write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)block, state)) == 0) {
    assert(++retries <= DFU_BL_IMAGE_MAX_SIZE / CODE_PAGE_SIZE);
  }
  assert(result == 512 && !state->aborted);
}

static void test_bootloader_writes(void) {
  WriteState state = {0};
  UF2_Block first = bootloader_block(0, 2);
  UF2_Block last = bootloader_block(1, 2);
  bootloader_writes = bootloader_validations = 0;
  app_settings.bank_0 = BANK_VALID_APP;
  app_settings.bank_0_size = CODE_PAGE_SIZE;
  _Static_assert(BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE <= MOTA_NRF52_EXTRAFS_START,
                 "UF2 bootloader writes must preserve the entire Companion ExtraFS");
  progress_calls = 0;
#if defined(MOTA_GP37_FIELD)
  // A loan or a partially restored S140 blocks the very first sector,
  // before either regular scratch or the single-bank fallback is touched.
  unsigned const before = erases;
  unsigned const invalidations_before = invalidations;
  assert(!s140_verified);
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&first, &state) == -1);
  assert(!state.numWritten && !state.numBlocks && !bootloader_writes);
  assert(erases == before && invalidations == invalidations_before);
  s140_verified = true;
#endif
  send_bootloader_block(&first, &state);
  assert(bootloader_writes == 1 && state.numWritten == 1);
  send_bootloader_block(&first, &state);
  assert(progress_calls == 1 && progress_written == 256 && progress_total == 512);
  assert(phase == DFU_UI_ERASE);
  assert(bootloader_writes == 1 && state.numWritten == 1);
  send_bootloader_block(&last, &state);
  assert(bootloader_validations == 1 && state.numWritten == 2 && !state.has_uicr);
  assert(progress_calls == 2 && progress_written == 512 && progress_total == 512);
  assert(phase == DFU_UI_VERIFY);

  // A different payload cannot reuse a block number, even without a BLMF CRC.
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  first.data[32] ^= 1;
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&first, &state) == -1);
  assert(state.aborted);
  first.data[32] ^= 1;

  // A different block number cannot overwrite the same staging destination.
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  last.targetAddr = first.targetAddr;
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&last, &state) == -1);
  assert(state.aborted);

  // UICR is optional, but supplied address declarations remain mandatory.
  UF2_Block uicr = bootloader_block(0, 3);
  uicr.targetAddr = 0x10001000u;
  state = (WriteState){0};
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&uicr, &state) == -1);
  assert(state.aborted && state.numWritten == 0);
  uint32_t boot_address = BOOTLOADER_ADDR_START;
  uint32_t param_address = BOOTLOADER_MBR_PARAMS_PAGE_ADDRESS;
  memcpy(uicr.data + 0x14, &boot_address, sizeof(boot_address));
  memcpy(uicr.data + 0x18, &param_address, sizeof(param_address));
  state = (WriteState){0};
  send_bootloader_block(&uicr, &state);
  assert(state.has_uicr && state.numWritten == 1);
  send_bootloader_block(&uicr, &state);
  assert(state.numWritten == 1);
  uicr.data[0x14] ^= 1;
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&uicr, &state) == -1);
  assert(state.aborted);

  // Checking for a separate slot must never authorize an overlapping app.
  bootloader_staging_reset();
  live_app_fits = false;
  app_settings.bank_0_size = BOOTLOADER_ADDR_NEW_RECEIVED - DFU_BANK_0_REGION_START + 4u;
  unsigned const previous_erases = erases;
  assert(!bootloader_staging_begin(true) && erases == previous_erases);
#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  // A stock app lacks EndF. Its sealed size alone cannot authorize unknown scratch.
  // A fresh boot forgets ownership of the previous transfer's staging pages.
  bootloader_staging_reset();
  app_settings.bank_0_size = CODE_PAGE_SIZE;
  app_settings.format_version = BOOTLOADER_SETTINGS_FORMAT_VERSION;
  memset(flash_image + BOOTLOADER_ADDR_NEW_RECEIVED, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  flash_image[BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE - 1] = 0x55;
  // A valid MeshCore app followed by dirty scratch triggered a 4.4 s
  // serial START on GAT562. Legacy cannot wait for the EndF hash.
  unsigned const checks = endf_checks;
  live_app_fits = true;
  assert(!bootloader_staging_begin(false));
  assert(endf_checks == checks && erases == previous_erases);
  assert(bootloader_staging_begin(true));
  assert(endf_checks == checks + 1 && erases == previous_erases);
  bootloader_staging_reset();
  live_app_fits = false;
  assert(!bootloader_staging_begin(true) && erases == previous_erases);
  memset(flash_image + BOOTLOADER_ADDR_NEW_RECEIVED, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  app_settings.format_version = 0xffff;
  assert(!bootloader_staging_begin(true) && erases == previous_erases);
  app_settings.format_version = BOOTLOADER_SETTINGS_FORMAT_VERSION;
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  // Erasing a stage inside the recorded bank can break its full-bank CRC.
  // A retry still owns the selected slot until reset or an app update.
  app_valid = false;
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  bootloader_staging_reset();
  assert(!bootloader_staging_available());
  // A subsequent bootloader update can reuse a byte-identical prior staging copy.
  app_valid = true;
  memcpy(flash_image + BOOTLOADER_ADDR_NEW_RECEIVED, flash_image + BOOTLOADER_ADDR_START,
         DFU_BL_IMAGE_MAX_SIZE);
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
#endif
  live_app_fits = true;
  bootloader_staging_reset();
  app_valid = false;
  assert(!bootloader_staging_available());
  memset(flash_image + BOOTLOADER_ADDR_NEW_RECEIVED, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  assert(!state.aborted);
  app_valid = true;
}

#if defined(MOTA_RAK_AUTO_STORE)
static void test_alternate_bootloader_staging(void) {
  WriteState state = {0};
  UF2_Block first = bootloader_block(0, 2);
  app_valid = true;
  live_app_fits = false;
  permanent_app_size = 0;
  app_settings.bank_0 = BANK_VALID_APP;
  app_settings.bank_0_size = BOOTLOADER_ADDR_NEW_RECEIVED - DFU_BANK_0_REGION_START + 4u;
  app_settings.format_version = BOOTLOADER_SETTINGS_FORMAT_VERSION;
  bootloader_staging_reset();

#if defined(MOTA_GP37_FIELD)
  // An exact copy of the active loader left by a LoRa update is reusable.
  memset(flash_image + BOOTLOADER_ADDR_START, 0x7d, DFU_BL_IMAGE_MAX_SIZE);
  memset(flash_image + ALTERNATE_BOOTLOADER_STAGE, 0x7d, DFU_BL_IMAGE_MAX_SIZE);
  flash_image[ALTERNATE_BOOTLOADER_STAGE + DFU_BL_IMAGE_MAX_SIZE - 1] ^= 1;
  assert(!bootloader_staging_begin(false));
  flash_image[ALTERNATE_BOOTLOADER_STAGE + DFU_BL_IMAGE_MAX_SIZE - 1] ^= 1;
  assert(bootloader_staging_begin(false));
  assert(bootloader_staging_address() == ALTERNATE_BOOTLOADER_STAGE);
  bootloader_staging_reset();
  app_settings.bank_0_size = ALTERNATE_BOOTLOADER_STAGE - DFU_BANK_0_REGION_START + 4;
  assert(!bootloader_staging_begin(false));
  app_settings.bank_0_size = BOOTLOADER_ADDR_NEW_RECEIVED - DFU_BANK_0_REGION_START + 4;
#if defined(MOTA_STANDARD_PACK)
  // Legacy START on GAT562. The application crosses the default slot and
  // no run of ten blank pages remains after local compression and restore.
  memset(flash_image + MOTA_NRF52_EXTRAFS_START, 0x53, MOTA_NRF52_APP_END - MOTA_NRF52_EXTRAFS_START);
  app_settings.bank_0_size = 674004u;
  assert(!bootloader_staging_begin(false));
  packed_duplicate = true;
  s140_verified = false;
  assert(!bootloader_staging_begin(false));
  s140_verified = true;
  app_settings.format_version = 0xffff;
  assert(!bootloader_staging_begin(false));
  app_settings.format_version = BOOTLOADER_SETTINGS_FORMAT_VERSION;
  app_settings.bank_0_size = 696u * 1024u + 4;
  assert(!bootloader_staging_begin(false));
  app_settings.bank_0_size = 674004u;
  unsigned const saved = invalidations;
  assert(bootloader_staging_begin(false));
  assert(bootloader_staging_address() == ALTERNATE_BOOTLOADER_STAGE);
  send_bootloader_block(&first, &state);
  assert(invalidations == saved);
  bootloader_staging_reset();
  packed_duplicate = false;
  state = (WriteState){0};
#endif
#endif
  // The shared E2000 slot can contain an authenticated mOTA transfer.
  // Never erase even one occupied byte.
  memset(flash_image + ALTERNATE_BOOTLOADER_STAGE, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  flash_image[ALTERNATE_BOOTLOADER_STAGE] = 0x4du;
  assert(!bootloader_staging_available());
  unsigned const before = invalidations;
  send_bootloader_block(&first, &state);
  assert(invalidations == before + 1 && bootloader_staging_address() == BOOTLOADER_ADDR_NEW_RECEIVED);
  assert(flash_image[ALTERNATE_BOOTLOADER_STAGE] == 0x4du);
  bootloader_staging_reset();

  // With the complete alternate slot blank, a large valid app can keep
  // running while UF2 uses the same 40 KiB MBR source as MeshCore mOTA.
  flash_image[ALTERNATE_BOOTLOADER_STAGE] = 0xffu;
  state = (WriteState){0};
  uint8_t const primary_byte = flash_image[BOOTLOADER_ADDR_NEW_RECEIVED];
  send_bootloader_block(&first, &state);
  assert(bootloader_staging_address() == ALTERNATE_BOOTLOADER_STAGE);
  assert(state.numWritten == 1u && flash_image[BOOTLOADER_ADDR_NEW_RECEIVED] == primary_byte);
  assert(invalidations == before + 1);

  // An erased page may invalidate the recorded full-bank app CRC. The
  // selected slot still belongs to this boot, but not to a later boot.
  app_valid = false;
  state = (WriteState){0};
  send_bootloader_block(&first, &state);
  assert(bootloader_staging_address() == ALTERNATE_BOOTLOADER_STAGE);
  bootloader_staging_reset();
  assert(!bootloader_staging_available());
  app_valid = true;

  // The recorded DFU image can include a disposable installer. Its
  // validated permanent prefix determines whether the primary slot fits.
  permanent_app_size = BOOTLOADER_ADDR_NEW_RECEIVED - DFU_BANK_0_REGION_START;
  memset(flash_image + ALTERNATE_BOOTLOADER_STAGE, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  flash_image[BOOTLOADER_ADDR_NEW_RECEIVED] = 0x4du;
  assert(bootloader_staging_begin(false));
  assert(bootloader_staging_address() == ALTERNATE_BOOTLOADER_STAGE);
  assert(flash_image[BOOTLOADER_ADDR_NEW_RECEIVED] == 0x4du);
  bootloader_staging_reset();
  memset(flash_image + BOOTLOADER_ADDR_NEW_RECEIVED, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  assert(bootloader_staging_begin(false));
  assert(bootloader_staging_address() == BOOTLOADER_ADDR_NEW_RECEIVED);
  bootloader_staging_reset();
  permanent_app_size = 0;
  live_app_fits = true;
}
#endif

static void test_bootloader_overwrite(void) {
  const uint32_t count = DFU_BL_IMAGE_MAX_SIZE / UF2_TRANSFER_BLOCK_SIZE;
  const uint32_t lba = BPB_TOTAL_SECTORS - 1u;
  UF2_Block first = bootloader_block(0, count);
  WriteState state = {0};
  bootloader_staging_reset();
  live_app_fits = false;
  app_valid = true;
  app_settings.bank_0 = BANK_VALID_APP;
  app_settings.bank_0_size = USER_FLASH_END - DFU_BANK_0_REGION_START;
  memset(flash_image, 0x5a, sizeof(flash_image));
  erases = invalidations = bootloader_validations = 0;
  assert(!bootloader_staging_available());

  // A probe, low supply, or another active writer cannot trigger the fallback.
  low_power = true;
  assert(write_block(lba, (uint8_t *)&first, &state) == -1 && state.aborted);
  low_power = false;
  state = (WriteState){0};
  serial_active = true;
  assert(write_block(lba, (uint8_t *)&first, &state) == UF2_WRITE_CONFLICT);
  serial_active = false;
  assert(!erases && !invalidations);

  assert(write_block(lba, (uint8_t *)&first, &state) == 0);
#if defined(SIGNED_FW) || defined(DUALBANK_FW)
  assert(state.aborted && !erases && !invalidations);
#else
  const uint32_t start = BOOTLOADER_ADDR_NEW_RECEIVED;
  // Interrupt after one page. The old app must already be marked invalid.
  assert(!state.aborted && erases == 1 && invalidations == 1 && erases_at_invalidation == 0);
  assert(!bootloader_validations && !state.numWritten);
  app_valid = false;
  bootloader_staging_reset();
  assert(!bootloader_staging_available());
  state = (WriteState){0};
  for (uint32_t i = 0; i < count; ++i) {
    UF2_Block block = bootloader_block(i, count);
    send_bootloader_block(&block, &state);
    if (!i) send_bootloader_block(&block, &state);
    assert(memcmp(flash_image + start + i * block.payloadSize, block.data, block.payloadSize) == 0);
  }
  assert(bootloader_staging_address() == start && state.numWritten == count);
  assert(bootloader_validations == 1 && invalidations == 2 && erases_at_invalidation == 1);
  assert(erases == 1 + DFU_BL_IMAGE_MAX_SIZE / CODE_PAGE_SIZE);
  for (uint32_t i = 0; i < sizeof(flash_image); ++i) {
    if (i < start || i >= start + DFU_BL_IMAGE_MAX_SIZE) assert(flash_image[i] == 0x5a);
  }

  // Even after an overwrite, only the normal image policy can allow installation.
  bootloader_staging_reset();
  state = (WriteState){0};
  reject_bootloader = true;
  for (uint32_t i = 0; i < count; ++i) {
    UF2_Block block = bootloader_block(i, count);
    if (i + 1 < count) send_bootloader_block(&block, &state);
    else assert(write_block(lba, (uint8_t *)&block, &state) == 512 && state.aborted);
  }
  assert(bootloader_validations == 2);
  reject_bootloader = false;
  app_valid = true;
#endif
  live_app_fits = true;
  bootloader_staging_reset();
}

static void test_blank_page_scan(void) {
  const uint32_t first = MOTA_NRF52_EXTRAFS_START + CODE_PAGE_SIZE;
  uint8_t *extra = flash_image + MOTA_NRF52_EXTRAFS_START;
  bootloader_staging_reset();
  app_valid = true;
  live_app_fits = false;
  app_settings.bank_0_size = MOTA_NRF52_EXTRAFS_START - DFU_BANK_0_REGION_START;
  memset(extra, 0, MOTA_NRF52_APP_END - MOTA_NRF52_EXTRAFS_START);
  // Nine pages plus a blank superblock are not enough.
  memset(extra, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  assert(!bootloader_staging_available());
  memset(flash_image + first, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  flash_image[first + DFU_BL_IMAGE_MAX_SIZE - 1] = 0;
  assert(!bootloader_staging_available());
  flash_image[first + DFU_BL_IMAGE_MAX_SIZE - 1] = 0xff;
  assert(bootloader_staging_begin(false) && bootloader_staging_address() == first);
  bootloader_staging_reset();
  // One word in the installed application must disqualify the whole span.
  app_settings.bank_0_size = first - DFU_BANK_0_REGION_START + 4;
  assert(!bootloader_staging_available());
  memset(flash_image + MOTA_NRF52_APP_END - DFU_BL_IMAGE_MAX_SIZE, 0xff, DFU_BL_IMAGE_MAX_SIZE);
  assert(bootloader_staging_begin(false));
  assert(bootloader_staging_address() + DFU_BL_IMAGE_MAX_SIZE == MOTA_NRF52_APP_END);
  bootloader_staging_reset();
  live_app_fits = true;
}

static void test_reclaimed_backup(void) {
  uint8_t sector[512];
  uint32_t const app_start = DFU_BANK_0_REGION_START;
  app_valid = true;
  app_settings.bank_0 = BANK_VALID_APP;
  app_settings.bank_0_size = CODE_PAGE_SIZE + 256u + 80u;
  permanent_app_size = CODE_PAGE_SIZE + 17u;
  memset(flash_image + app_start + permanent_app_size, 0x55, 256u);
  uf2_init();
  uint32_t const expected_blocks =
    (app_start - USER_FLASH_START + permanent_app_size + 255u) / 256u;
  assert(current_blocks == expected_blocks);
  read_block(CURRENT_FIRST_LBA + current_blocks - 1u, sector);
  uint32_t const address = USER_FLASH_START + (current_blocks - 1u) * 256u;
  uint32_t const live_bytes = app_start + permanent_app_size - address;
  assert(live_bytes == 17u);
  assert(memcmp(sector + 32u, flash_image + address, live_bytes) == 0);
  for (uint32_t i = live_bytes; i < 256u; ++i) assert(sector[32u + i] == 0xff);
  permanent_app_size = 0;
}

int main(void) {
  test_volume();
  test_reclaimed_backup();
  test_bootloader_writes();
#if defined(MOTA_RAK_AUTO_STORE)
  test_alternate_bootloader_staging();
#endif
  test_blank_page_scan();
  test_bootloader_overwrite();
  puts("UF2 CURRENT readback, read-only FAT extent and firmware writes PASS");
  return 0;
}
#endif
