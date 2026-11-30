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
static bool live_app_fits = true;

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
#undef memcpy
#undef memcmp

uf2_test_ficr_t uf2_test_ficr = {.INFO = {.RAM = 256}};

void flash_nrf5x_erase(uint32_t dst, uint32_t len) {
  assert(len == CODE_PAGE_SIZE);
  dst &= ~(CODE_PAGE_SIZE - 1u);
  assert(dst >= DFU_BANK_0_REGION_START && dst + len <= USER_FLASH_END);
  memset(flash_image + dst, 0xFF, len);
  erases++;
}
void flash_nrf5x_discard(void) {}
void flash_nrf5x_invalidate_app_settings(void) { invalidations++; }
void flash_nrf5x_write_erased(uint32_t dst, const void *src, uint32_t len) {
  assert(dst >= DFU_BANK_0_REGION_START && dst + len <= USER_FLASH_END);
  memcpy(flash_image + dst, src, len);
  programs++;
}
void flash_nrf5x_write(uint32_t dst, const void *src, uint32_t len, bool need_erase) {
  assert(!need_erase && dst >= BOOTLOADER_ADDR_NEW_RECEIVED &&
         dst + len <= BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE);
  memcpy(flash_image + dst, src, len);
  bootloader_writes++;
}
bool flash_nrf5x_matches(uint32_t dst, const void *src, uint32_t len) {
  assert(dst >= BOOTLOADER_ADDR_NEW_RECEIVED &&
         dst + len <= BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE);
  return memcmp(flash_image + dst, src, len) == 0;
}
void flash_nrf5x_flush(bool need_erase) { (void)need_erase; }
bool bootloader_app_is_valid(void) { return true; }
bool ota_delta_live_app_fits_below(uint32_t ceiling) { (void)ceiling; return live_app_fits; }
uint32_t dfu_image_policy_validate(const uint8_t *image, uint32_t size,
                                   const dfu_start_packet_t *packet) {
  assert((uintptr_t)image == BOOTLOADER_ADDR_NEW_RECEIVED);
  assert(size == DFU_BL_IMAGE_MAX_SIZE && packet->dfu_update_mode == DFU_UPDATE_BL &&
         packet->bl_image_size == size && packet->sd_image_size == 0 &&
         packet->app_image_size == 0);
  bootloader_validations++;
  return NRF_SUCCESS;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void test_volume(void) {
  uint8_t sector[512] __attribute__((aligned(4)));
  uint8_t copy[512] __attribute__((aligned(4)));
  for (size_t i = 0; i < sizeof(flash_image); i++) {
    flash_image[i] = (uint8_t)(i ^ (i >> 8));
  }
  erases = programs = invalidations = 0;
  read_block(0, sector);
  assert(sector[510] == 0x55 && sector[511] == 0xAA);
  assert(le16(sector + 11) == 512 && sector[13] == 1 && sector[16] == 2);
  uint32_t reserved = le16(sector + 14);
  uint32_t fat_sectors = le16(sector + 22);
#if defined(DFU_COMPACT_UI)
  assert(le32(sector + 39) == 0x00420043u);
#else
  assert(le32(sector + 39) == 0x00420044u);
#endif
  uint32_t root = reserved + 2u * fat_sectors;
  uint32_t first_data = root + (le16(sector + 17) * 32u + 511u) / 512u;
  read_block(root, sector);
  assert(memcmp(sector, "TECHOLITE  ", 11) == 0 && sector[11] == 0x28);
  assert(memcmp(sector + 32, "INFO_UF2TXT", 11) == 0);
#if defined(DFU_COMPACT_UI)
  unsigned const current_entry = 2;
  assert(le16(sector + 32 + 26) == 0 && le32(sector + 32 + 28) == 0);
#else
  unsigned const current_entry = 3;
  assert(memcmp(sector + 64, "INDEX   HTM", 11) == 0);
  uint32_t info_sizes[2];
  for (unsigned entry = 1; entry <= 2; entry++) {
    assert(le16(sector + 32u * entry + 26) == entry + 1);
    info_sizes[entry - 1] = le32(sector + 32u * entry + 28);
    assert(info_sizes[entry - 1] > 32 && info_sizes[entry - 1] < 512);
  }
#endif
  const uint8_t *marker = sector + current_entry * 32u;
  assert(memcmp(marker, "CURRENT UF2", 11) == 0);
  assert(le16(marker + 20) == 0 && le16(marker + 26) == 0 && le32(marker + 28) == 0);
  assert(marker[32] == 0);
#if !defined(DFU_COMPACT_UI)
  read_block(first_data, sector);
  assert(strlen((const char *)sector) == info_sizes[0]);
  assert(strstr((const char *)sector, "UF2 Bootloader v0.11.0-OTAFIX2.4.10\r\n"));
  assert(strstr((const char *)sector, "Model: " UF2_PRODUCT_NAME "\r\n"));
  assert(strstr((const char *)sector, "Board-ID: " UF2_BOARD_ID "\r\n"));
  assert(strstr((const char *)sector, "SoftDevice: S140 0x00B6\r\n"));
  read_block(first_data + 1, sector);
  assert(strlen((const char *)sector) == info_sizes[1]);
  assert(strstr((const char *)sector, UF2_INDEX_URL));
  assert(strstr((const char *)sector, "</script>"));
  first_data += 2;
#endif

  // Both FATs must agree and report the same free space.
  for (uint32_t s = 0; s < fat_sectors; s++) {
    read_block(reserved + s, sector);
    read_block(reserved + fat_sectors + s, copy);
    assert(memcmp(sector, copy, sizeof(sector)) == 0);
    for (uint32_t i = 0; i < 256u; i++) {
      uint32_t cluster = s * 256u + i;
#if defined(DFU_COMPACT_UI)
      uint16_t expected = cluster == 0 ? 0xFFF8u : cluster == 1 ? 0xFFFFu : 0u;
#else
      uint16_t expected = cluster == 0 ? 0xFFF8u : cluster < 4 ? 0xFFFFu : 0u;
#endif
      assert(le16(sector + 2u * i) == expected);
    }
  }

  WriteState state = {0};
  // Check raw reads across the entire unallocated region, including the old
  // firmware extent. Prefill each host sector to catch short initializations.
  static const uint8_t zero[512];
  for (uint32_t lba = first_data; lba < BPB_TOTAL_SECTORS; lba++) {
    memset(sector, 0xa5, sizeof(sector));
    read_block(lba, sector);
    assert(memcmp(sector, zero, sizeof(zero)) == 0);
  }

  // A new file in free clusters must still flash, even though CURRENT is visible.
  UF2_Block app = {
    .magicStart0 = UF2_MAGIC_START0, .magicStart1 = UF2_MAGIC_START1,
    .magicEnd = UF2_MAGIC_END, .flags = UF2_FLAG_FAMILYID,
    .targetAddr = DFU_BANK_0_REGION_START, .payloadSize = 256,
    .numBlocks = 1, .familyID = CFG_UF2_BOARD_APP_ID
  };
  uint32_t vectors[] = {0x20040000u, DFU_BANK_0_REGION_START + 9u};
  memcpy(app.data, vectors, sizeof(vectors));
  // This cluster previously belonged to the synthetic firmware export.
  uint32_t free_lba = first_data + 17u;
  memset(sector, 0xa5, sizeof(sector));
  assert(write_block(free_lba, sector, &state) == -1 && state.numWritten == 0);
  assert(erases == 0 && programs == 0 && invalidations == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 0);
  assert(write_block(free_lba, (uint8_t *)&app, &state) == 512);
  assert(state.appValidated && !state.aborted && state.numWritten == 1);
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
  send_bootloader_block(&first, &state);
  assert(bootloader_writes == 1 && state.numWritten == 1);
  send_bootloader_block(&first, &state);
  assert(bootloader_writes == 1 && state.numWritten == 1);
  send_bootloader_block(&last, &state);
  assert(bootloader_validations == 1 && state.numWritten == 2 && !state.has_uicr);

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

#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  state = (WriteState){0};
  live_app_fits = false;
  unsigned const previous_erases = erases;
  assert(write_block(BPB_TOTAL_SECTORS - 1u, (uint8_t *)&first, &state) == 0);
  assert(state.aborted && erases == previous_erases);
  live_app_fits = true;
#endif
}

int main(void) {
  test_volume();
  test_bootloader_writes();
  puts("UF2 empty CURRENT marker, FAT, raw reads and firmware writes PASS");
  return 0;
}
#endif
