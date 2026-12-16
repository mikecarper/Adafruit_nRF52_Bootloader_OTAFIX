// Host regression for the format-v3 app-preserving bootloader-update path.
// Exercises the real ota_delta.c parser, integrity gates, scratch copy, and
// GPREGRET lifecycle without touching hardware.
#include <stdbool.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ota_layout.h"
#include "ota_hybrid_handoff.h"
#include "ota_ram_info.h"
#include "usb/uf2/bootloader_image.h"
#if defined(MOTA_SD_CARD)
  #include "ota_sd_auth.h"
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && (!defined(MOTA_SD_DUAL_STORE) || defined(TEST_DUAL_INTERNAL))
  #define TEST_INTERNAL_PATH 1
#endif
#if defined(MOTA_SD_BOOTLOADER_UPDATE) && !defined(TEST_INTERNAL_PATH)
  #define TEST_SD_PATH 1
#endif

#define FLASH_LEN        0x00100000u
#define QSPI_LEN         (2u * 1024u * 1024u)
#define SD_FIRST_SECTOR  128u
#define SD_CARD_SECTORS  (QSPI_LEN / 512u)
#define MANIFEST_OFFSET  (MOTA_NRF52_BL_SIZE - sizeof(bootloader_update_envelope_t))
#define CAPS_OFFSET      0x00000300u
#define RAM_CAPS_OFFSET  0x00000340u
#define TEST_BLOCK_LOG2  10u
#define TEST_INSTALLED_BOOT_VERSION 0x0204010Bu
#define TEST_CANDIDATE_BOOT_VERSION 0x0204010Cu
#define TEST_SOFTDEVICE_FAMILY      140u
#ifndef TEST_SOFTDEVICE_FWID
#define TEST_SOFTDEVICE_FWID        0x00B6u
#endif

#if defined(MOTA_RAK_SD_STORE)
  #define TEST_BOARD_ID       0x239A0029u
  #define TEST_OTHER_BOARD_ID 0x239A0071u
  #define TEST_DEVICE_NAME    DEVICE_NAME
  // Canonical RAK identity comes from the test build, not the Tower SD role.
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
  #define TEST_SOURCE       GPREGRET2_OTA_STAGE_EXPANDED
  #define TEST_PRESERVE_END MOTA_NRF52_INTERNAL_BL_SLOT_START
  #define TEST_RAW_START    MOTA_NRF52_INTERNAL_BL_SLOT_START
#elif defined(MOTA_SD_BOOTLOADER_UPDATE)
  #define TEST_BOARD_ID       0x239A0071u
  #define TEST_OTHER_BOARD_ID 0x239A0029u
  #define TEST_DEVICE_NAME    "TOWER_V2_OTA"
  #define TEST_HW_ID          "NRF_BL_239A0071_TOWER_V2_OTA"
  #define TEST_TARGET_ID      0x1150F50Eu
  #define TEST_SOURCE         GPREGRET2_OTA_STAGE_SD
  #define TEST_PRESERVE_END   MOTA_NRF52_BL_SCRATCH_START
  #define TEST_RAW_START      MOTA_NRF52_BL_SCRATCH_START
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_SD | MOTA_BL_STORAGE_BOOT_UPDATE)
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  #if defined(TEST_GENERIC_INTERNAL)
  #define TEST_BOARD_ID       (((uint32_t)USB_DESC_VID << 16) | USB_DESC_UF2_PID)
  #define TEST_OTHER_BOARD_ID 0x239A0029u
  #define TEST_DEVICE_NAME    DEVICE_NAME
  // TEST_HW_ID/TEST_TARGET_ID are the exact candidate's canonical identity.
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
  #else
  #define TEST_BOARD_ID       0x239A0029u
  #define TEST_OTHER_BOARD_ID 0x239A0071u
  #if defined(MOTA_RAK_AUTO_STORE)
  #define TEST_DEVICE_NAME    DEVICE_NAME
  // TEST_HW_ID and TEST_TARGET_ID come from the exact adaptive board profile.
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
  #else
  #define TEST_DEVICE_NAME    "3401_DFU"
  #define TEST_HW_ID          "NRF_BL_239A0029_3401_DFU"
  #define TEST_TARGET_ID      0x23818A80u
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
  #endif
  #endif
  #define TEST_SOURCE         GPREGRET2_OTA_STAGE_EXPANDED
  #define TEST_PRESERVE_END   MOTA_NRF52_INTERNAL_BL_SLOT_START
  #define TEST_RAW_START      MOTA_NRF52_INTERNAL_BL_SLOT_START
#elif defined(TEST_GENERIC_QSPI)
  #define TEST_BOARD_ID       (((uint32_t)USB_DESC_VID << 16) | USB_DESC_UF2_PID)
  #define TEST_OTHER_BOARD_ID 0x28860045u
  #define TEST_DEVICE_NAME    DEVICE_NAME
  // TEST_HW_ID and TEST_TARGET_ID come from the exact board test profile.
  #define TEST_SOURCE         GPREGRET2_OTA_STAGE_QSPI
  #define TEST_PRESERVE_END   MOTA_NRF52_BL_SCRATCH_START
  #define TEST_RAW_START      MOTA_NRF52_BL_SCRATCH_START
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_QSPI | \
                              MOTA_BL_STORAGE_BOOT_UPDATE)
#else
  #define TEST_BOARD_ID       (((uint32_t)USB_DESC_VID << 16) | USB_DESC_UF2_PID)
  #define TEST_OTHER_BOARD_ID (TEST_BOARD_ID ^ 1u)
  #define TEST_DEVICE_NAME    "XIAO_DFU"
  #if USB_DESC_UF2_PID == 0x0044
    #define TEST_HW_ID        "XIAO_BL_28860044"
  #else
    #define TEST_HW_ID        "XIAO_BL_28860045"
  #endif
  #define TEST_TARGET_ID      TEST_BOARD_ID
  #define TEST_SOURCE         GPREGRET2_OTA_STAGE_QSPI
  #define TEST_PRESERVE_END   MOTA_NRF52_BL_SCRATCH_START
  #define TEST_RAW_START      MOTA_NRF52_BL_SCRATCH_START
  #define TEST_STORAGE_FLAGS  (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_QSPI | \
                              MOTA_BL_STORAGE_BOOT_UPDATE)
#endif

#if defined(MOTA_SD_DUAL_STORE)
  #if defined(TEST_INTERNAL_PATH)
    #undef TEST_SOURCE
    #undef TEST_PRESERVE_END
    #undef TEST_RAW_START
    #define TEST_SOURCE GPREGRET2_OTA_STAGE_EXPANDED
    #define TEST_PRESERVE_END MOTA_NRF52_INTERNAL_BL_SLOT_START
    #define TEST_RAW_START MOTA_NRF52_INTERNAL_BL_SLOT_START
  #endif
#endif

static const char TEST_DEVICE_NAME_FIELD[BOOTLOADER_UPDATE_DEVICE_NAME_SIZE] =
  TEST_DEVICE_NAME;

static uint8_t  FLASH[FLASH_LEN];
static uint8_t  QSPI[QSPI_LEN];
static uint8_t  APP_SNAPSHOT[TEST_PRESERVE_END - MOTA_NRF52_APP_BASE];
static uint8_t  OLD_BL_SNAPSHOT[MOTA_NRF52_BL_SIZE];
static uint32_t g_gpregret, g_gpregret2;
static int      g_qspi_init_calls, g_qspi_deinit_calls, g_qspi_writes;
static int      g_settings_writes, g_mbr_calls, g_mbr_success;
static bool     g_warn_at_handoff, g_power_warning;
static uint32_t g_mbr_source, g_mbr_words, g_corrupt_write_address;
static int      g_corrupt_write_failures, g_corrupt_write_attempts;
static uint16_t g_bank0, g_bank0_crc;
static uint32_t g_bank0_size;
static bootloader_image_info_t g_installed_boot_info;
static uint16_t g_runtime_fwid;
#if defined(MOTA_SD_CARD)
static mota_sd_auth_t SD_AUTH;
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static uint8_t               HYBRID_RAM[MOTA_HYBRID_ARENA_SIZE];
static mota_hybrid_handoff_t HYBRID_HANDOFF;
static uint32_t              g_resetreas;
#endif
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
static jmp_buf  g_power_cut_env;
static int      g_power_cut_armed, g_power_cut_after_page;
static int      g_compaction_started, g_raw_pages_written;
#endif

void otah_read(uint32_t address, void *dst, uint32_t len) {
  memcpy(dst, FLASH + address, len);
}
void otah_erase(uint32_t page) {
  memset(FLASH + page, 0xFF, MOTA_NRF52_FLASH_PAGE);
}
void otah_write_words(uint32_t address, const uint32_t *src, uint32_t words) {
  uint32_t *dst = (uint32_t *)(FLASH + address);
  for (uint32_t i = 0; i < words; i++) {
    dst[i] &= src[i];
  }
  if (address == g_corrupt_write_address) {
    g_corrupt_write_attempts++;
    if (g_corrupt_write_failures != 0) {
      FLASH[address] ^= 1u;
      if (g_corrupt_write_failures > 0) {
        g_corrupt_write_failures--;
      }
    }
  }
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
#if defined(TEST_INTERNAL_PATH)
  // The approval-clear rewrite of the first slot page still begins with mOTA.
  // The first compacted raw page does not; from there writes are sequential.
  if (address == TEST_RAW_START && memcmp(src, "mOTA", 4u) != 0) {
    g_compaction_started = 1;
  }
#else
  if (address == TEST_RAW_START) {
    g_compaction_started = 1;
  }
#endif
  if (g_compaction_started &&
      address == TEST_RAW_START + (uint32_t)g_raw_pages_written * MOTA_NRF52_FLASH_PAGE) {
    g_raw_pages_written++;
    if (g_power_cut_armed && g_raw_pages_written == g_power_cut_after_page) {
      longjmp(g_power_cut_env, 1);
    }
  }
#endif
}
uint32_t otah_gpregret_get(void) {
  return g_gpregret;
}
void otah_gpregret_set(uint32_t value) {
  g_gpregret = value;
}
uint32_t otah_gpregret2_get(void) {
  return g_gpregret2;
}
void otah_gpregret2_set(uint32_t value) {
  g_gpregret2 = value;
  if (g_warn_at_handoff && value == GPREGRET2_BL_MBR_HANDOFF) {
    g_power_warning = true;
  }
}
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
uint32_t otah_resetreas_get(void) {
  return g_resetreas;
}
void otah_hybrid_handoff_read(void *dst, uint32_t len) {
  memcpy(dst, &HYBRID_HANDOFF, len);
}
void otah_hybrid_handoff_consume(void) {
  memset(&HYBRID_HANDOFF, 0, sizeof(HYBRID_HANDOFF));
}
int otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) {
  if (offset > sizeof(HYBRID_RAM) || len > sizeof(HYBRID_RAM) - offset) {
    return 0;
  }
  memcpy(dst, HYBRID_RAM + offset, len);
  return 1;
}
#endif
uint16_t otah_crc16(uint32_t address, uint32_t len) {
  (void)address;
  (void)len;
  return 0x1234u;
}
bool otah_settings_commit(uint16_t bank0, uint16_t crc, uint32_t size) {
  g_bank0 = bank0;
  g_bank0_crc = crc;
  g_bank0_size = size;
  g_settings_writes++;
  return true;
}
int otah_crc_bound_app_size(uint32_t *size) {
  *size = g_bank0_size;
  return g_bank0 == 0x01u && g_bank0_crc != 0u;
}

int otah_installed_boot_info(bootloader_image_info_t *info) {
  *info = g_installed_boot_info;
  return 1;
}

uint16_t otah_runtime_softdevice_fwid(void) {
  return g_runtime_fwid;
}

bool ota_qspi_init(void) {
  g_qspi_init_calls++;
  return true;
}
#if defined(MOTA_RAK_AUTO_STORE)
void ota_qspi_set_rak_source(uint8_t stage_handoff) {
  (void)stage_handoff;
}
#endif
void ota_qspi_deinit(void) {
  g_qspi_deinit_calls++;
}
uint32_t ota_qspi_capacity(void) {
  return sizeof(QSPI);
}
bool ota_qspi_read(uint32_t offset, void *dst, uint32_t len) {
  if ((uint64_t)offset + len > sizeof(QSPI)) {
    return false;
  }
  memcpy(dst, QSPI + offset, len);
  return true;
}
bool ota_qspi_write(uint32_t offset, const void *src, uint32_t len) {
  if ((uint64_t)offset + len > sizeof(QSPI)) {
    return false;
  }
  g_qspi_writes++;
  const uint8_t *in = src;
  for (uint32_t i = 0; i < len; i++) {
    QSPI[offset + i] &= in[i];
  }
  return true;
}

#if defined(MOTA_SD_CARD)
void otah_sd_auth_read(void *dst, uint32_t len) {
  memcpy(dst, &SD_AUTH, len);
}
void otah_sd_auth_consume(void) {
  memset(&SD_AUTH, 0, sizeof(SD_AUTH));
}
bool ota_sd_init(void) {
  g_qspi_init_calls++;
  return true;
}
void ota_sd_deinit(void) {
  g_qspi_deinit_calls++;
}
bool ota_sd_read_sector(uint32_t sector, uint8_t out[512]) {
  if (sector >= SD_CARD_SECTORS) {
    return false;
  }
  memcpy(out, QSPI + sector * 512u, 512u);
  return true;
}
bool ota_sd_read_bytes(uint32_t first_sector, uint32_t offset, void *out, uint32_t len) {
  if (first_sector >= SD_CARD_SECTORS || (uint64_t)offset + len >
      ((uint64_t)SD_CARD_SECTORS - first_sector) * 512u) {
    return false;
  }
  memcpy(out, QSPI + first_sector * 512u + offset, len);
  return true;
}
#endif

const uint8_t *otah_flash_pointer(uint32_t address, uint32_t len) {
  return (uint64_t)address + len <= sizeof(FLASH) ? FLASH + address : NULL;
}
int otah_mbr_copy_bl(uint32_t source, uint32_t word_count) {
  g_mbr_calls++;
  g_mbr_source = source;
  g_mbr_words  = word_count;
  return g_mbr_success;
}

#include "dfu_power.h"
#define dfu_power_low() g_power_warning
#include "ota_delta.c"
#undef dfu_power_low

static void wr32(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)value;
  p[1] = (uint8_t)(value >> 8);
  p[2] = (uint8_t)(value >> 16);
  p[3] = (uint8_t)(value >> 24);
}
static void sha_bytes(const uint8_t *data, uint32_t len, uint8_t out[32]) {
  sha256_ctx_t ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, data, len);
  sha256_final(&ctx, out);
}

static void fix_image_crc(uint8_t *image) {
  bootloader_update_manifest_t *m =
    &((bootloader_update_envelope_t *)(void *)(image + MANIFEST_OFFSET))->manifest;
  m->crc32 = 0;
  m->crc32 = bootloader_image_crc32(image, MOTA_NRF52_BL_SIZE,
                                    MANIFEST_OFFSET + offsetof(bootloader_update_manifest_t, crc32));
}

static uint8_t *make_boot_image(uint32_t board_id, uint16_t abi, uint8_t storage_flags) {
  uint8_t *image = malloc(MOTA_NRF52_BL_SIZE);
  if (!image) {
    exit(2);
  }
  for (uint32_t i = 0; i < MOTA_NRF52_BL_SIZE; i++) {
    image[i] = (uint8_t)(i * 29u + (i >> 7) + 0x35u);
  }
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  wr32(image, MOTA_HYBRID_ARENA_START);
#else
  wr32(image, 0x20040000u);
#endif
  wr32(image + 4, MOTA_NRF52_BL_START + 0x101u);

  mota_bl_info_t *caps = (void *)(image + CAPS_OFFSET);
  const uint8_t   magic[8] = {MOTA_BL_MAGIC0, MOTA_BL_MAGIC1, MOTA_BL_MAGIC2, MOTA_BL_MAGIC3,
                              MOTA_BL_MAGIC4, MOTA_BL_MAGIC5, MOTA_BL_MAGIC6, MOTA_BL_MAGIC7};
  memcpy(caps->magic, magic, sizeof(magic));
  caps->apply_abi        = abi;
  caps->codec_mask       = (1u << CODEC_FULL) | (1u << CODEC_INPLACE);
  caps->storage_flags[0] = storage_flags;
  memset(caps->storage_flags + 1, 0, 3);

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  mota_ram_info_t *ram_caps = (void *)(image + RAM_CAPS_OFFSET);
  const uint8_t ram_magic[8] = {
    MOTA_RAM_INFO_MAGIC0, MOTA_RAM_INFO_MAGIC1, MOTA_RAM_INFO_MAGIC2,
    MOTA_RAM_INFO_MAGIC3, MOTA_RAM_INFO_MAGIC4, MOTA_RAM_INFO_MAGIC5,
    MOTA_RAM_INFO_MAGIC6, MOTA_RAM_INFO_MAGIC7
  };
  memcpy(ram_caps->magic, ram_magic, sizeof(ram_caps->magic));
  ram_caps->abi         = MOTA_RAM_INFO_ABI;
  ram_caps->handoff_len = MOTA_HYBRID_HANDOFF_LEN;
  ram_caps->arena_size  = MOTA_HYBRID_ARENA_SIZE;
#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
  static const uint8_t optional_store[16] = {
    'M','O','T','A','S','T','O','R',1,0,16,0,
#if defined(MOTA_SD_DUAL_STORE)
    MOTA_BL_STORAGE_STAGE_CEILING,
#else
    0x14,
#endif
    0,0,0
  };
  memcpy(image + RAM_CAPS_OFFSET + sizeof(*ram_caps), optional_store, sizeof(optional_store));
#endif
#if defined(MOTA_RAK_SD_STORE) || defined(TEST_RAK_SD_SUCCESSOR)
  // The successor advertises SD independently. Old adaptive loaders ignore
  // this addition while still validating their exact legacy capability bytes.
  static const uint8_t sd_store[16] = {
    'M','O','T','A','S','D','R','A',1,0,72,0,
    MOTA_BL_STORAGE_SD,
    GPREGRET2_OTA_STAGE_SD,0,0
  };
  memcpy(image + RAM_CAPS_OFFSET + 32u, sd_store, sizeof(sd_store));
#endif
#endif

  bootloader_update_envelope_t *envelope =
    (void *)(image + MANIFEST_OFFSET);
  memset(envelope, 0, sizeof(*envelope));
  bootloader_update_manifest_t *m = &envelope->manifest;
  m->magic0      = BOOTLOADER_UPDATE_MANIFEST_MAGIC0;
  m->magic1      = BOOTLOADER_UPDATE_MANIFEST_MAGIC1;
  m->version     = BOOTLOADER_UPDATE_MANIFEST_VERSION;
  m->header_size = sizeof(*m);
  m->image_start = MOTA_NRF52_BL_START;
  m->image_size  = MOTA_NRF52_BL_SIZE;
  m->board_id    = board_id;
  memcpy(m->device_name, TEST_DEVICE_NAME_FIELD, sizeof(m->device_name));
  envelope->extension.magic0 = BOOTLOADER_UPDATE_EXTENSION_MAGIC0;
  envelope->extension.magic1 = BOOTLOADER_UPDATE_EXTENSION_MAGIC1;
  envelope->extension.version = BOOTLOADER_UPDATE_EXTENSION_VERSION;
  envelope->extension.header_size = sizeof(envelope->extension);
  envelope->extension.boot_version = TEST_CANDIDATE_BOOT_VERSION;
  envelope->extension.softdevice_family = TEST_SOFTDEVICE_FAMILY;
  envelope->extension.softdevice_fwid = TEST_SOFTDEVICE_FWID;
  envelope->extension.app_base = MOTA_NRF52_APP_BASE;
  envelope->extension.layout_abi = BOOTLOADER_UPDATE_LAYOUT_ABI;
  fix_image_crc(image);
  return image;
}

static uint8_t *make_mota(const uint8_t *image, uint32_t image_len, uint8_t format_ver, uint8_t flags,
                          uint32_t target_id, const char *hw_id, uint32_t *total_out) {
  const uint32_t block_size     = 1u << TEST_BLOCK_LOG2;
  const uint32_t block_count    = (image_len + block_size - 1u) / block_size;
  const uint32_t leaves_len     = block_count * 4u;
  const uint32_t payload_offset = 8u + MOTA_MFL + leaves_len;
  const uint32_t total          = payload_offset + image_len + sizeof(TRAILER);
  uint8_t       *mota           = calloc(1, total);
  uint8_t       *level          = malloc(leaves_len);
  if (!mota || !level) {
    exit(2);
  }
  memcpy(mota, MAGIC, sizeof(MAGIC));
  wr32(mota + 4, total);
  uint8_t *manifest = mota + 8;
  manifest[0]       = format_ver;
  manifest[1]       = flags;
  manifest[2]       = 0x12u;
  wr32(manifest + 3, target_id);
  wr32(manifest + 7, TEST_CANDIDATE_BOOT_VERSION);
  wr32(manifest + 11, image_len);
  wr32(manifest + 15, image_len);
  manifest[19] = TEST_BLOCK_LOG2;
  manifest[56] = CODEC_FULL;
  size_t hw_len = strlen(hw_id);
  if (hw_len > 32) {
    hw_len = 32;
  }
  memcpy(manifest + 57, hw_id, hw_len);
  memset(manifest + 97, 0xA5, 32);
  memset(manifest + 129, 0x5A, 64);
  memcpy(manifest + 193, APRV, sizeof(APRV));

  uint8_t hash[32];
  sha_bytes(image, image_len, hash);
  memcpy(manifest + 24, hash, sizeof(hash));
  for (uint32_t i = 0; i < block_count; i++) {
    uint32_t off = i * block_size;
    uint32_t len = image_len - off;
    if (len > block_size) {
      len = block_size;
    }
    sha_bytes(image + off, len, hash);
    memcpy(level + i * 4u, hash, 4);
    memcpy(manifest + MOTA_MFL + i * 4u, hash, 4);
  }
  uint32_t count = block_count;
  while (count > 1) {
    uint32_t next = 0;
    for (uint32_t i = 0; i < count; i += 2) {
      if (i + 1u < count) {
        uint8_t pair[8];
        memcpy(pair, level + i * 4u, sizeof(pair));
        sha_bytes(pair, sizeof(pair), hash);
        memcpy(level + next * 4u, hash, 4);
      } else {
        memcpy(level + next * 4u, level + i * 4u, 4);
      }
      next++;
    }
    count = next;
  }
  memcpy(manifest + 20, level, 4);
  free(level);
  memcpy(mota + payload_offset, image, image_len);
  memcpy(mota + total - sizeof(TRAILER), TRAILER, sizeof(TRAILER));
  *total_out = total;
  return mota;
}

static int app_unchanged(void) {
  return memcmp(FLASH + MOTA_NRF52_APP_BASE, APP_SNAPSHOT, sizeof(APP_SNAPSHOT)) == 0;
}

static int old_bootloader_unchanged(void) {
  return memcmp(FLASH + MOTA_NRF52_BL_START, OLD_BL_SNAPSHOT, sizeof(OLD_BL_SNAPSHOT)) == 0;
}

static void install_valid_endf(uint32_t endf_addr) {
  const uint32_t body_len = endf_addr - MOTA_NRF52_APP_BASE;
  uint8_t        body_hash[32];
  sha_bytes(FLASH + MOTA_NRF52_APP_BASE, body_len, body_hash);
  memset(FLASH + endf_addr, 0, ENDF_LEN);
  memcpy(FLASH + endf_addr, ENDF, sizeof(ENDF));
  wr32(FLASH + endf_addr + 4u, body_len);
  memcpy(FLASH + endf_addr + 8u, body_hash, 8u);
}

static void reset_device(void) {
  memset(FLASH, 0xFF, sizeof(FLASH));
  for (uint32_t a = MOTA_NRF52_APP_BASE; a < TEST_PRESERVE_END; a++) {
    FLASH[a] = (uint8_t)(a * 13u + 7u);
  }
  // Give the internal path an independently hash-valid live EndF with a full
  // page of free space before the shared slot.
  install_valid_endf(TEST_PRESERVE_END - MOTA_NRF52_FLASH_PAGE);
  memcpy(APP_SNAPSHOT, FLASH + MOTA_NRF52_APP_BASE, sizeof(APP_SNAPSHOT));
  for (uint32_t a = MOTA_NRF52_BL_START; a < MOTA_NRF52_BL_START + MOTA_NRF52_BL_SIZE; a++) {
    FLASH[a] = (uint8_t)(a * 7u + 0x5Bu);
  }
  memcpy(OLD_BL_SNAPSHOT, FLASH + MOTA_NRF52_BL_START, sizeof(OLD_BL_SNAPSHOT));
  memset(QSPI, 0xFF, sizeof(QSPI));
#if defined(MOTA_SD_CARD)
  memset(&SD_AUTH, 0, sizeof(SD_AUTH));
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  memset(HYBRID_RAM, 0, sizeof(HYBRID_RAM));
  memset(&HYBRID_HANDOFF, 0, sizeof(HYBRID_HANDOFF));
  g_resetreas = MOTA_RESETREAS_SOFTWARE;
  memset(&g_hybrid, 0, sizeof(g_hybrid));
#endif
  g_gpregret              = GPREGRET_BOOTLOADER_APPLY;
  g_gpregret2             = TEST_SOURCE;
  g_qspi_init_calls       = 0;
  g_qspi_deinit_calls     = 0;
  g_qspi_writes           = 0;
  g_settings_writes       = 0;
  g_mbr_calls             = 0;
  g_mbr_success           = 0;
  g_warn_at_handoff       = false;
  g_power_warning         = false;
  g_mbr_source            = 0;
  g_mbr_words             = 0;
  g_corrupt_write_address = UINT32_MAX;
  g_corrupt_write_failures = -1;
  g_corrupt_write_attempts = 0;
  g_bank0                  = 0x01u;
  g_bank0_crc              = 0u;
  g_bank0_size             = TEST_PRESERVE_END - MOTA_NRF52_APP_BASE;
  g_installed_boot_info.boot_version = TEST_INSTALLED_BOOT_VERSION;
  g_installed_boot_info.softdevice_family = TEST_SOFTDEVICE_FAMILY;
  g_installed_boot_info.softdevice_fwid = TEST_SOFTDEVICE_FWID;
  g_installed_boot_info.app_base = MOTA_NRF52_APP_BASE;
  g_installed_boot_info.layout_abi = BOOTLOADER_UPDATE_LAYOUT_ABI;
  g_runtime_fwid = TEST_SOFTDEVICE_FWID;
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  g_power_cut_armed       = 0;
  g_power_cut_after_page  = 0;
  g_compaction_started    = 0;
  g_raw_pages_written     = 0;
#endif
  g_cache_page            = 0;
  g_cache_dirty           = 0;
#if defined(MOTA_QSPI_FLASH)
  g_qspi_source     = 0;
  g_qspi_total_size = 0;
#endif
}

#if defined(TEST_SD_PATH) || (defined(MOTA_RAK_SD_STORE) && defined(TEST_RAK_SD_REJECT))
static void authorize_sd(const uint8_t *mota, uint32_t total,
                         uint8_t purpose, uint8_t format_ver) {
  const uint32_t sectors = (total + MOTA_SD_SECTOR_SIZE - 1u) /
                           MOTA_SD_SECTOR_SIZE;
  sha256_ctx_t ctx;
  uint8_t container_hash[32];
  static const uint8_t zero_approval[MOTA_SD_AUTH_APPROVAL_LEN];
  sha256_init(&ctx);
  sha256_update(&ctx, mota, MOTA_SD_AUTH_APPROVAL_OFFSET);
  sha256_update(&ctx, zero_approval, sizeof(zero_approval));
  sha256_update(&ctx, mota + MOTA_SD_AUTH_APPROVAL_OFFSET +
                MOTA_SD_AUTH_APPROVAL_LEN,
                total - MOTA_SD_AUTH_APPROVAL_OFFSET - MOTA_SD_AUTH_APPROVAL_LEN);
  sha256_final(&ctx, container_hash);
  mota_sd_auth_encode(&SD_AUTH, purpose, format_ver, SD_FIRST_SECTOR,
                      sectors, total, SD_CARD_SECTORS, container_hash);
}
#endif

static void stage(const uint8_t *mota, uint32_t total) {
#if defined(TEST_INTERNAL_PATH)
  if (total > MOTA_NRF52_INTERNAL_BL_SLOT_END - MOTA_NRF52_INTERNAL_BL_SLOT_START) {
    fprintf(stderr, "test container too large\n");
    exit(2);
  }
  memcpy(FLASH + MOTA_NRF52_INTERNAL_BL_SLOT_START, mota, total);
#elif defined(TEST_SD_PATH)
  const uint32_t sectors = (total + MOTA_SD_SECTOR_SIZE - 1u) / MOTA_SD_SECTOR_SIZE;
  if (SD_FIRST_SECTOR + sectors > SD_CARD_SECTORS) {
    fprintf(stderr, "test container too large\n");
    exit(2);
  }
  memcpy(QSPI + SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE, mota, total);
  authorize_sd(mota, total, MOTA_SD_AUTH_PURPOSE_BOOTLOADER, 3u);
  uint8_t token[MOTA_SD_BOOT_TOKEN_LEN];
  mota_sd_boot_token_encode(token, total, mota + 8u + 24u);
  memcpy(FLASH + MOTA_NRF52_BL_SCRATCH_START, token, sizeof(token));
#else
  if (total > sizeof(QSPI)) {
    fprintf(stderr, "test container too large\n");
    exit(2);
  }
  memcpy(QSPI, mota, total);
#endif
}

#if defined(TEST_SD_PATH)
static uint8_t *load_exact_mota(const char *path, uint32_t *total_out) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    fprintf(stderr, "cannot open exact package: %s\n", path);
    exit(2);
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fprintf(stderr, "cannot seek exact package: %s\n", path);
    fclose(file);
    exit(2);
  }
  const long length = ftell(file);
  if (length <= 0 || (uint64_t)length > UINT32_MAX ||
      fseek(file, 0, SEEK_SET) != 0) {
    fprintf(stderr, "invalid exact package length: %s\n", path);
    fclose(file);
    exit(2);
  }
  uint8_t *data = malloc((size_t)length);
  if (!data || fread(data, 1, (size_t)length, file) != (size_t)length) {
    fprintf(stderr, "cannot read exact package: %s\n", path);
    fclose(file);
    free(data);
    exit(2);
  }
  fclose(file);
  *total_out = (uint32_t)length;
  return data;
}
#endif

static int rejected_with(uint8_t *mota, uint32_t total, uint32_t result) {
  reset_device();
  stage(mota, total);
  bool applied = ota_delta_check_and_apply();
  return !applied && g_gpregret == 0 && g_gpregret2 == result && g_mbr_calls == 0 &&
         g_settings_writes == 0 && app_unchanged() && old_bootloader_unchanged();
}

static int accepted_with(uint8_t *mota, uint32_t total) {
  reset_device();
  stage(mota, total);
  g_mbr_success = 1;
  const bool applied = ota_delta_check_and_apply();
  return applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF && g_mbr_calls == 1 &&
         app_unchanged();
}

static void report(const char *name, int ok, volatile int *failures) {
  printf("%-66s %s\n", name, ok ? "PASS" : "FAIL");
  if (!ok) {
    (*failures)++;
  }
}

#if defined(MOTA_APP_PREPARED_BOOTLOADER)
static void test_prepared_bootloader(const uint8_t *image, volatile int *failures) {
  static const struct {
    const char *name;
    uint8_t status;
  } cases[] = {
    {"prepared image reaches MBR without writes or external I/O", GPREGRET2_BL_MBR_HANDOFF},
    {"prepared image requires an intact record", GPREGRET2_BL_CONTAINER},
    {"prepared image rejects corruption", GPREGRET2_BL_INTEGRITY},
    {"prepared image requires a version-matched envelope", GPREGRET2_BL_MANIFEST},
    {"prepared image rejects a CRC-bound bank in scratch", GPREGRET2_BL_POLICY},
    {"prepared image requires valid vectors even when SHA matches", GPREGRET2_BL_INTEGRITY},
    {"prepared image rejects a different embedded board", GPREGRET2_BL_MANIFEST},
    {"prepared image reports a returned MBR call", GPREGRET2_BL_MBR_RETURNED},
    {"prepared image refuses MBR handoff on a late power warning", GPREGRET2_BL_MBR_RETURNED},
#if MOTA_RAW_BOOT_ABI == 2u
    {"external prepared image refuses a mismatched target", GPREGRET2_BL_POLICY},
#endif
  };
  for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    reset_device();
    g_gpregret2 = MOTA_RAW_BOOT_SOURCE;
    uint8_t *raw = FLASH + MOTA_RAW_BOOT_START;
    uint8_t *record = raw + MOTA_NRF52_BL_SIZE;
    memcpy(raw, image, MOTA_NRF52_BL_SIZE);
    wr32(record, 0x30574152u | (MOTA_RAW_BOOT_ABI << 24u));
    wr32(record + 4, TEST_CANDIDATE_BOOT_VERSION);
#if MOTA_RAW_BOOT_ABI == 2u
    wr32(record + 40, TEST_BOARD_ID);
#endif
    if (i == 1u) record[0] = 0xFFu;
    if (i == 3u) wr32(record + 4, TEST_CANDIDATE_BOOT_VERSION + 1u);
    if (i == 4u) {
      g_bank0_crc = 1u;
      g_bank0_size = MOTA_RAW_BOOT_START - MOTA_NRF52_APP_BASE + 1u;
    }
    if (i == 5u) wr32(raw, 0u);
    if (i == 6u) {
      wr32(raw + MANIFEST_OFFSET + offsetof(bootloader_update_manifest_t, board_id), 0u);
      fix_image_crc(raw);
    }
    g_warn_at_handoff = i == 8u;
#if MOTA_RAW_BOOT_ABI == 2u
    if (i == 9u) wr32(record + 40, 0u);
#endif
    sha_bytes(raw, MOTA_NRF52_BL_SIZE, record + 8);
    if (i == 2u) raw[128] ^= 1u;
    g_mbr_success = i != 7u;
    const bool applied = ota_delta_check_and_apply();
    const bool should_call_mbr = i == 0u || i == 7u;
    report(cases[i].name, applied == (i == 0u) && g_gpregret == 0u &&
      g_gpregret2 == cases[i].status && g_mbr_calls == (int)should_call_mbr &&
      (!should_call_mbr || (g_mbr_source == MOTA_RAW_BOOT_START && g_mbr_words == MOTA_NRF52_BL_SIZE / 4u)) &&
      g_raw_pages_written == 0 && g_qspi_init_calls == 0 && g_qspi_deinit_calls == 0 &&
      g_qspi_writes == 0 && g_settings_writes == 0 && app_unchanged() && old_bootloader_unchanged(), failures);
    report("prepared request cannot be replayed after reset", !ota_delta_check_and_apply() &&
      g_mbr_calls == (int)should_call_mbr, failures);
  }
}
#endif

#if defined(MOTA_QSPI_XIAO_IDENTITY)
static int test_xiao_compatibility(uint8_t required_caps) {
  int failure_count = 0;
  int *failures = &failure_count;
  static const char *const identities[] = {"XIAO_BL_28860044", "XIAO_BL_28860045"};
  for (unsigned int variant = 0; variant < 2u; variant++) {
    const uint32_t target = 0x28860044u + variant;
    uint8_t *candidate = make_boot_image(target, 3, required_caps);
    uint32_t total;
    uint8_t *package;
    for (unsigned int signed_package = 0; signed_package < 2u; signed_package++) {
      package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3,
                          MFLAG_FULL | MFLAG_BOOTLOADER | (signed_package ? MFLAG_SIGNED : 0u),
                          target, identities[variant], &total);
      report("either XIAO bridge accepts either matching target/image identity",
             accepted_with(package, total), failures);
      free(package);
    }

    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant ^ 1u], &total);
    report("XIAO target and outer hardware identity must describe the same variant",
           rejected_with(package, total, GPREGRET2_BL_POLICY), failures);
    free(package);

    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant], &total);
    package[8u + 57u + 31u] = 1u;
    report("XIAO outer hardware identity requires exact zero padding",
           rejected_with(package, total, GPREGRET2_BL_POLICY), failures);
    free(package);

    bootloader_update_envelope_t *envelope = (void *)(candidate + MANIFEST_OFFSET);
    envelope->manifest.board_id = target ^ 1u;
    fix_image_crc(candidate);
    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant], &total);
    report("compatible XIAO outer target still must match its embedded payload ID",
           rejected_with(package, total, GPREGRET2_BL_MANIFEST), failures);
    free(package);

    envelope->manifest.board_id = 0x28860046u;
    fix_image_crc(candidate);
    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant], &total);
    report("XIAO compatibility does not accept a foreign embedded board ID",
           rejected_with(package, total, GPREGRET2_BL_MANIFEST), failures);
    free(package);

    envelope->manifest.board_id = target;
    memset(envelope->manifest.device_name, 0, sizeof(envelope->manifest.device_name));
    memcpy(envelope->manifest.device_name, "SCAP_DFU", sizeof("SCAP_DFU"));
    fix_image_crc(candidate);
    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant], &total);
    report("shared XIAO USB ID cannot authorize a SenseCAP device-name payload",
           rejected_with(package, total, GPREGRET2_BL_MANIFEST), failures);
    free(package);

    memcpy(envelope->manifest.device_name, TEST_DEVICE_NAME_FIELD, sizeof(envelope->manifest.device_name));
    envelope->extension.softdevice_fwid ^= 1u;
    fix_image_crc(candidate);
    package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                        target, identities[variant], &total);
    report("both XIAO target variants retain exact SoftDevice validation",
           rejected_with(package, total, GPREGRET2_BL_MANIFEST), failures);
    free(package);
    free(candidate);
  }

  uint8_t *candidate = make_boot_image(0x28860044u, 3, required_caps);
  uint32_t total;
  uint8_t *package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                              0x28860046u, "XIAO_BL_28860046", &total);
  report("foreign XIAO-like outer identities remain rejected",
         rejected_with(package, total, GPREGRET2_BL_POLICY), failures);
  free(package);
  package = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                      0xD677B472u, "NRF_BL_28860044_SCAP_DFU", &total);
  report("SenseCAP outer identity cannot borrow the XIAO compatibility pair",
         rejected_with(package, total, GPREGRET2_BL_POLICY), failures);
  free(package);
  free(candidate);
  return failure_count;
}
#endif

int main(void) {
  const uint32_t board_base    = TEST_BOARD_ID;
  const uint32_t board_other   = TEST_OTHER_BOARD_ID;
  const uint8_t  required_caps = TEST_STORAGE_FLAGS;
  volatile int   failures = 0;
  uint32_t       total;

  uint8_t *image = make_boot_image(board_base, 3, required_caps);
  uint8_t *mota  = make_mota(image, MOTA_NRF52_BL_SIZE, 3,
                             MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                             TEST_TARGET_ID, TEST_HW_ID, &total);

#if defined(MOTA_APP_PREPARED_BOOTLOADER)
  test_prepared_bootloader(image, &failures);
#if defined(MOTA_APP_PREPARED_BOOTLOADER_ONLY)
  reset_device();
  stage(mota, total);
  report("raw-only build rejects the retired package handoff", !ota_delta_check_and_apply() &&
    g_gpregret == 0u && g_gpregret2 == GPREGRET2_BL_CONTAINER && g_mbr_calls == 0 &&
    g_raw_pages_written == 0 && app_unchanged() && old_bootloader_unchanged(), &failures);
  free(mota);
  free(image);
  return failures ? 1 : 0;
#endif
#endif

  reset_device();
  stage(mota, total);
  g_mbr_success = 1;
  bool applied  = ota_delta_check_and_apply();
  int  ok       = applied && g_gpregret == 0 && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF &&
           g_mbr_calls == 1 && g_mbr_source == TEST_RAW_START &&
           g_mbr_words == MOTA_NRF52_BL_SIZE / 4u &&
#if defined(TEST_INTERNAL_PATH)
           g_qspi_init_calls == 0 && g_qspi_deinit_calls == 0 && g_qspi_writes == 0 &&
#elif defined(TEST_SD_PATH)
           g_qspi_init_calls == 1 && g_qspi_deinit_calls == 1 && g_qspi_writes == 0 &&
           memcmp(QSPI + SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE + 201u, APRV, sizeof(APRV)) == 0 &&
           memcmp(&SD_AUTH, &(mota_sd_auth_t){0}, sizeof(SD_AUTH)) == 0 &&
#else
           g_qspi_init_calls == 1 && g_qspi_deinit_calls == 1 && g_qspi_writes == 1 &&
#endif
           g_settings_writes == 0 &&
           memcmp(FLASH + TEST_RAW_START, image, MOTA_NRF52_BL_SIZE) == 0 && app_unchanged() &&
           old_bootloader_unchanged();
  report("valid v3 package produces raw source and reaches MBR with C8", ok, &failures);

#if defined(MOTA_RAK_SD_STORE) && defined(TEST_RAK_SD_REJECT)
  int sd_boot_rejected = 1;
  for (unsigned auth_kind = 0; auth_kind < 3u; auth_kind++) {
    reset_device();
    stage(mota, total);
    // Internal signed package is valid, and both removable/NOR mock media
    // also contain it. An SD-v3 handoff must not discover any of these.
    memcpy(QSPI, mota, total);
    memcpy(QSPI + SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE, mota, total);
    if (auth_kind != 0u) authorize_sd(mota, total, MOTA_SD_AUTH_PURPOSE_BOOTLOADER, 3u);
    if (auth_kind == 2u) SD_AUTH.crc32 ^= 1u;
    mota_sd_auth_t retained_before = SD_AUTH;
    g_gpregret2 = GPREGRET2_OTA_STAGE_SD;
    g_mbr_success = 1;
    const bool refused = !ota_delta_check_and_apply();
    sd_boot_rejected = sd_boot_rejected && refused &&
      g_gpregret == 0 && g_gpregret2 == GPREGRET2_BL_CONTAINER &&
      g_qspi_init_calls == 0 && g_qspi_deinit_calls == 0 && g_qspi_writes == 0 &&
      g_mbr_calls == 0 && g_settings_writes == 0 &&
      app_unchanged() && old_bootloader_unchanged() &&
      memcmp(&SD_AUTH, &retained_before, sizeof(SD_AUTH)) == 0;
  }
  report("SD bootloader handoff is rejected without any SD/NOR probe",
         sd_boot_rejected, &failures);
  // Restore the successful post-MBR state used by the existing retry check.
  reset_device();
  stage(mota, total);
  g_mbr_success = 1;
  (void)ota_delta_check_and_apply();
#endif

  int calls_before = g_mbr_calls;
#if defined(TEST_SD_PATH)
  int sd_inits_before = g_qspi_init_calls;
#endif
  applied = ota_delta_check_and_apply();
#if defined(TEST_SD_PATH)
  report("normal boot leaves approved SD file inert until explicitly re-armed",
         !applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF && g_mbr_calls == calls_before &&
           g_qspi_init_calls == sd_inits_before &&
           memcmp(QSPI + SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE + 201u, APRV, sizeof(APRV)) == 0,
         &failures);
#else
  report("normal post-MBR boot preserves C8 and does not retry",
         !applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF && g_mbr_calls == calls_before,
         &failures);
#endif

#if defined(TEST_SD_PATH)
  const char *exact_path = getenv("MOTA_EXACT_PACKAGE");
  if (exact_path && exact_path[0] != 0) {
    uint32_t exact_total;
    uint8_t *exact = load_exact_mota(exact_path, &exact_total);
    if (exact_total != BOOT_UPDATE_PACKAGE_SIZE ||
        rd_u32(exact + 4u) != exact_total ||
        BOOT_UPDATE_PAYLOAD_OFFSET != 365u) {
      fprintf(stderr, "exact package is not the fixed 41,330-byte +365 format-3 profile\n");
      free(exact);
      return 2;
    }
    const uint32_t exact_version = rd_u32(exact + 8u + 7u);
    if (exact_version <= 1u) {
      fprintf(stderr, "exact package has no predecessor version for the test\n");
      free(exact);
      return 2;
    }
    // Model the application's authenticated approval write. The retained
    // authorization deliberately hashes these bytes normalized to zero.
    memcpy(exact + MOTA_SD_AUTH_APPROVAL_OFFSET, APRV, sizeof(APRV));

    reset_device();
    stage(exact, exact_total);
    g_installed_boot_info.boot_version = exact_version - 1u;
    g_runtime_fwid = 0xE002u; // exact erroneous SD_FWID_GET(0) S140 value
    applied = ota_delta_check_and_apply();
    report("exact +365 package reproduces zero-base runtime FWID C5",
           !applied && g_gpregret2 == GPREGRET2_BL_MANIFEST &&
             g_raw_pages_written == (int)(MOTA_NRF52_BL_SIZE / MOTA_NRF52_FLASH_PAGE) &&
             g_mbr_calls == 0 &&
             memcmp(FLASH + TEST_RAW_START,
                    exact + BOOT_UPDATE_PAYLOAD_OFFSET,
                    MOTA_NRF52_BL_SIZE) == 0 &&
             app_unchanged() && old_bootloader_unchanged(),
           &failures);

    reset_device();
    stage(exact, exact_total);
    g_installed_boot_info.boot_version = exact_version - 1u;
    g_runtime_fwid = TEST_SOFTDEVICE_FWID;
    g_mbr_success = 1;
    applied = ota_delta_check_and_apply();
    report("exact +365 package reaches C8 with MBR-relative runtime FWID",
           applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF &&
             g_mbr_calls == 1 &&
             memcmp(FLASH + TEST_RAW_START,
                    exact + BOOT_UPDATE_PAYLOAD_OFFSET,
                    MOTA_NRF52_BL_SIZE) == 0 &&
             app_unchanged(),
           &failures);
    free(exact);
  }
#endif

  reset_device();
  stage(mota, total);
#if defined(TEST_INTERNAL_PATH)
  g_gpregret2 = GPREGRET2_OTA_STAGE_QSPI;
#elif defined(TEST_SD_PATH)
  g_gpregret2 = GPREGRET2_OTA_STAGE_QSPI;
#else
  g_gpregret2 = GPREGRET2_OTA_STAGE_EXPANDED;
#endif
  applied = ota_delta_check_and_apply();
  report("wrong bootloader staging backend is rejected", !applied && g_gpregret2 == GPREGRET2_BL_CONTAINER &&
           g_mbr_calls == 0 && app_unchanged(), &failures);

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  reset_device();
#if defined(TEST_INTERNAL_PATH)
  report("manual UF2 fixed scratch guard rejects an app extending past E0000",
         ota_delta_live_app_fits_below(MOTA_NRF52_INTERNAL_BL_SLOT_START) &&
           !ota_delta_live_app_fits_below(MOTA_NRF52_BL_SCRATCH_START),
         &failures);

  reset_device();
  memset(FLASH + MOTA_NRF52_INTERNAL_BL_SLOT_START, 0xFF,
         MOTA_NRF52_INTERNAL_BL_SLOT_END - MOTA_NRF52_INTERNAL_BL_SLOT_START);
  memcpy(FLASH + MOTA_NRF52_INTERNAL_BL_SLOT_START + MOTA_NRF52_FLASH_PAGE, mota, total);
  applied = ota_delta_check_and_apply();
  report("shifted internal container is rejected", !applied && g_gpregret2 == GPREGRET2_BL_CONTAINER &&
           g_mbr_calls == 0 && app_unchanged(), &failures);
#else
  report("external scratch guard accepts a hash-bound app ending below E0000",
         ota_delta_live_app_fits_below(MOTA_NRF52_BL_SCRATCH_START), &failures);

  reset_device();
  g_bank0_crc  = 0x1234u;
  g_bank0_size = MOTA_NRF52_BL_SCRATCH_START - MOTA_NRF52_APP_BASE +
                 MOTA_NRF52_FLASH_PAGE;
  stage(mota, total);
  memset(FLASH + MOTA_NRF52_BL_SCRATCH_START, 0xFF, MOTA_NRF52_FLASH_PAGE);
  applied = ota_delta_check_and_apply();
  report("CRC-bound app bytes crossing scratch are rejected before erase",
         !applied && g_gpregret2 == GPREGRET2_BL_POLICY && g_raw_pages_written == 0 &&
           g_mbr_calls == 0 && FLASH[MOTA_NRF52_BL_SCRATCH_START] == 0xFF &&
           app_unchanged() && old_bootloader_unchanged(),
         &failures);

  reset_device();
  stage(mota, total);
#if defined(TEST_SD_PATH)
  uint8_t *swap_image = make_boot_image(board_base, 3, required_caps);
  swap_image[0x2000u] ^= 1u;
  fix_image_crc(swap_image);
  uint32_t swap_total;
  uint8_t *swap_mota = make_mota(swap_image, MOTA_NRF52_BL_SIZE, 3,
                                 MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                                 TEST_TARGET_ID, TEST_HW_ID, &swap_total);
  if (swap_total != total) {
    fprintf(stderr, "swapped test container geometry changed\n");
    exit(2);
  }
  memcpy(QSPI + SD_FIRST_SECTOR * MOTA_SD_SECTOR_SIZE, swap_mota, swap_total);
  applied = ota_delta_check_and_apply();
  report("removable-media swap is rejected by internal container token",
         !applied && g_gpregret2 == GPREGRET2_BL_APPROVAL && g_raw_pages_written == 0 &&
           g_mbr_calls == 0 && app_unchanged() && old_bootloader_unchanged(),
         &failures);
  free(swap_mota);
  free(swap_image);
#endif
#endif

  // A marker whose inclusive EndF trailer crosses into the raw scratch is not
  // enough free space. Remove the normal lower marker, install only that
  // crossing trailer, and require refusal before compaction/MBR.
  reset_device();
  const uint32_t safe_endf = TEST_PRESERVE_END - MOTA_NRF52_FLASH_PAGE;
  for (uint32_t a = safe_endf; a < safe_endf + ENDF_LEN; a++) {
    FLASH[a] = (uint8_t)(a * 13u + 7u);
  }
  install_valid_endf(TEST_PRESERVE_END - 32u);
  memcpy(APP_SNAPSHOT, FLASH + MOTA_NRF52_APP_BASE, sizeof(APP_SNAPSHOT));
  stage(mota, total);
  applied = ota_delta_check_and_apply();
  report("live EndF crossing raw scratch is rejected before copy",
         !applied && g_gpregret2 == GPREGRET2_BL_POLICY && g_raw_pages_written == 0 &&
           g_mbr_calls == 0 && g_settings_writes == 0 && app_unchanged() && old_bootloader_unchanged(),
         &failures);

  reset_device();
  FLASH[safe_endf + 8u] ^= 1u; // break EndF's body-hash anchor
  memcpy(APP_SNAPSHOT, FLASH + MOTA_NRF52_APP_BASE, sizeof(APP_SNAPSHOT));
  stage(mota, total);
  applied = ota_delta_check_and_apply();
  report("live EndF with wrong body hash is rejected before copy",
         !applied && g_gpregret2 == GPREGRET2_BL_POLICY && g_raw_pages_written == 0 &&
           g_mbr_calls == 0 && g_settings_writes == 0 && app_unchanged() && old_bootloader_unchanged(),
         &failures);

  // Simulate loss of power immediately after programming each successive raw
  // destination page. The package may be partial, but neither application,
  // installed bootloader, nor settings can change before the Nordic MBR.
  int power_cut_ok = 1;
  for (int cut_page = 1; cut_page <= (int)(MOTA_NRF52_BL_SIZE / MOTA_NRF52_FLASH_PAGE); cut_page++) {
    reset_device();
    stage(mota, total);
    g_power_cut_after_page = cut_page;
    g_power_cut_armed      = 1;
    if (setjmp(g_power_cut_env) == 0) {
      (void)ota_delta_check_and_apply();
      power_cut_ok = 0; // every selected boundary must interrupt the call
    } else {
      g_power_cut_armed = 0;
      if (g_raw_pages_written != cut_page || g_gpregret != 0 || g_mbr_calls != 0 ||
          g_settings_writes != 0 || !app_unchanged() || !old_bootloader_unchanged()) {
        power_cut_ok = 0;
      }
      // Model reset-cleared RAM and prove the consumed trigger cannot retry a
      // half-compacted package.
      g_cache_page  = 0;
      g_cache_dirty = 0;
      int calls_before_reset = g_mbr_calls;
      if (ota_delta_check_and_apply() || g_mbr_calls != calls_before_reset ||
          !app_unchanged() || !old_bootloader_unchanged()) {
        power_cut_ok = 0;
      }
    }
  }
  report("power cut after every scratch page preserves app/old BL and cannot retry",
         power_cut_ok, &failures);
#endif

  uint8_t *wrong_image = make_boot_image(board_other, 3, required_caps);
  uint8_t *wrong = make_mota(wrong_image, MOTA_NRF52_BL_SIZE, 3,
                             MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                             board_other, "NRF_BL_WRONG_IDENTITY", &total);
  report("different target/image is rejected by exact identity", rejected_with(wrong, total, GPREGRET2_BL_POLICY),
         &failures);
  free(wrong);
  free(wrong_image);

  uint8_t *bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                           TEST_TARGET_ID, TEST_HW_ID, &total);
  report("approved unsigned bootloader package is accepted", accepted_with(bad, total), &failures);
  bad[8u + 24u] ^= 1u;
  report("unsigned package still requires its complete image hash",
         rejected_with(bad, total, GPREGRET2_BL_INTEGRITY), &failures);
  free(bad);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER | 0x80u,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("unknown bootloader package flags are rejected",
         rejected_with(bad, total, GPREGRET2_BL_POLICY), &failures);
  free(bad);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  memset(bad + 8u + 193u, 0, 4u);
  report("unsigned package still requires explicit application approval",
         rejected_with(bad, total, GPREGRET2_BL_CONTAINER), &failures);
  free(bad);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                  board_other, TEST_HW_ID, &total);
  report("unsigned package still requires the exact target identity",
         rejected_with(bad, total, GPREGRET2_BL_POLICY), &failures);
  free(bad);
  wrong_image = make_boot_image(board_other, 3, required_caps);
  bad = make_mota(wrong_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("unsigned package still requires the embedded board identity",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(wrong_image);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("non-bootloader kind is rejected", rejected_with(bad, total, GPREGRET2_BL_POLICY), &failures);
  free(bad);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 2, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("format-v2 bootloader package is rejected", rejected_with(bad, total, GPREGRET2_BL_POLICY), &failures);
  free(bad);
  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  memset(bad + 8u + 7u, 0, 4);
  report("zero firmware version is rejected", rejected_with(bad, total, GPREGRET2_BL_POLICY), &failures);
  free(bad);

  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  wr32(bad + 8u + 7u, TEST_CANDIDATE_BOOT_VERSION + 1u);
  report("outer package version must equal embedded boot version",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);

  uint8_t *bad_image = make_boot_image(board_base, 3, required_caps);
  bootloader_update_envelope_t *bad_envelope =
    (void *)(bad_image + MANIFEST_OFFSET);
  bad_envelope->extension.boot_version = TEST_INSTALLED_BOOT_VERSION;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  wr32(bad + 8u + 7u, TEST_INSTALLED_BOOT_VERSION);
  report("equal-version candidate can be deliberately reinstalled",
         accepted_with(bad, total), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  bad_envelope = (void *)(bad_image + MANIFEST_OFFSET);
  bad_envelope->extension.boot_version = TEST_INSTALLED_BOOT_VERSION - 1u;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  wr32(bad + 8u + 7u, TEST_INSTALLED_BOOT_VERSION - 1u);
  report("older compatible signed candidate can be deliberately restored",
         accepted_with(bad, total), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  bad_envelope = (void *)(bad_image + MANIFEST_OFFSET);
  bad_envelope->extension.softdevice_fwid ^= 1u;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("candidate SoftDevice FWID mismatch is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  bad_envelope = (void *)(bad_image + MANIFEST_OFFSET);
  bad_envelope->extension.app_base += MOTA_NRF52_FLASH_PAGE;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("candidate application-base mismatch is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  bad_envelope = (void *)(bad_image + MANIFEST_OFFSET);
  bad_envelope->extension.layout_abi++;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("unsigned candidate layout ABI mismatch is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad = make_mota(image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  bad[8u + 24u] ^= 1u;
  report("bad payload image hash is rejected", rejected_with(bad, total, GPREGRET2_BL_INTEGRITY), &failures);
  free(bad);

  bad_image = make_boot_image(board_base, 3, required_caps);
  ((bootloader_update_manifest_t *)(bad_image + MANIFEST_OFFSET))->crc32 ^= 1u;
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("unsigned candidate with bad embedded manifest CRC is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  uint8_t ordinary_app_vectors[8] = {0};
  wr32(ordinary_app_vectors, 0x20040000u);
  wr32(ordinary_app_vectors + 4u, MOTA_NRF52_APP_BASE + 1u);
  report("ordinary app vectors may still use all physical RAM",
         bootloader_image_vectors_valid(ordinary_app_vectors, sizeof(ordinary_app_vectors), MOTA_NRF52_APP_BASE,
                                        sizeof(ordinary_app_vectors)),
         &failures);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memset(bad_image + RAM_CAPS_OFFSET, 0, sizeof(((mota_ram_info_t *)0)->magic));
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image that removes the fixed-RAM capability is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
  bad_image = make_boot_image(board_base, 3, required_caps);
  memset(bad_image + RAM_CAPS_OFFSET + sizeof(mota_ram_info_t), 0, 16);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("adaptive successor that removes optional application storage is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);
#endif

  bad_image = make_boot_image(board_base, 3, required_caps);
  ((mota_ram_info_t *)(void *)(bad_image + RAM_CAPS_OFFSET))->arena_size--;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with a mismatched fixed-RAM capability is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + RAM_CAPS_OFFSET + sizeof(mota_ram_info_t),
         bad_image + RAM_CAPS_OFFSET, sizeof(mota_ram_info_t));
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with duplicate fixed-RAM capabilities is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  wr32(bad_image, 0x20040000u);
  fix_image_crc(bad_image);
  report("generic recovery validation preserves full physical-RAM compatibility",
         bootloader_image_validate(bad_image, MOTA_NRF52_BL_START, MOTA_NRF52_BL_SIZE,
                                   TEST_BOARD_ID, TEST_DEVICE_NAME_FIELD),
         &failures);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image whose initial stack enters the fixed RAM arena is rejected",
         rejected_with(bad, total, GPREGRET2_BL_INTEGRITY), &failures);
  free(bad);
  free(bad_image);
#endif

  bad_image = make_boot_image(board_base, 2, required_caps & (uint8_t)~MOTA_BL_STORAGE_BOOT_UPDATE);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image that removes ABI3/boot-update capability is rejected", rejected_with(bad, total, GPREGRET2_BL_MANIFEST),
         &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET))->codec_mask = 0;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image that removes full-codec capability is rejected", rejected_with(bad, total, GPREGRET2_BL_MANIFEST),
         &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET))->codec_mask = (1u << CODEC_FULL);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image that removes in-place delta capability is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, UINT16_MAX, required_caps);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with erased-value capability ABI is rejected", rejected_with(bad, total, GPREGRET2_BL_MANIFEST),
         &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps | 0x80u);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with unknown capability storage bit is rejected", rejected_with(bad, total, GPREGRET2_BL_MANIFEST),
         &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET))->storage_flags[2] = 1u;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with nonzero capability reserved byte is rejected", rejected_with(bad, total, GPREGRET2_BL_MANIFEST),
         &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t), bad_image + CAPS_OFFSET,
         sizeof(mota_bl_info_t));
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("image with duplicate valid capability markers is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, MOTA_BL_STORAGE_BOOT_UPDATE);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("bare boot-update capability without a backend is rejected",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t), bad_image + CAPS_OFFSET,
         sizeof(mota_bl_info_t));
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t)))
    ->storage_flags[0] = MOTA_BL_STORAGE_BOOT_UPDATE;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("exact plus bare boot-update capability is ambiguous",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  const uint8_t other_profile =
    required_caps == (MOTA_BL_STORAGE_SD | MOTA_BL_STORAGE_BOOT_UPDATE)
      ? (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
      : (MOTA_BL_STORAGE_SD | MOTA_BL_STORAGE_BOOT_UPDATE);
  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t), bad_image + CAPS_OFFSET,
         sizeof(mota_bl_info_t));
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t)))
    ->storage_flags[0] = other_profile;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("exact plus another valid backend capability is ambiguous",
         rejected_with(bad, total, GPREGRET2_BL_MANIFEST), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t), bad_image + CAPS_OFFSET,
         sizeof(mota_bl_info_t));
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET + sizeof(mota_bl_info_t)))
    ->storage_flags[1] = 1u;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("malformed reserved-byte decoy does not hide the exact capability",
         accepted_with(bad, total), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 0x0100u, required_caps);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3,
                  MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("capability ABI is parsed as little-endian u16",
         accepted_with(bad, total), &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  memcpy(bad_image + CAPS_OFFSET - sizeof(mota_bl_info_t), bad_image + CAPS_OFFSET,
         sizeof(mota_bl_info_t));
  ((mota_bl_info_t *)(bad_image + CAPS_OFFSET - sizeof(mota_bl_info_t)))->apply_abi = 2u;
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  reset_device();
  stage(bad, total);
  g_mbr_success = 1;
  applied = ota_delta_check_and_apply();
  const int decoy_accepted =
    applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF && g_mbr_calls == 1 && app_unchanged();
  if (!decoy_accepted) {
    printf("  decoy diagnostics: applied=%d result=0x%02X mbr=%d app=%d\n",
           applied, g_gpregret2, g_mbr_calls, app_unchanged());
  }
  report("invalid capability decoy before the unique valid marker is accepted",
         decoy_accepted, &failures);
  free(bad);
  free(bad_image);

  bad_image = make_boot_image(board_base, 3, required_caps);
  wr32(bad_image, 0xFFFFFFFFu);
  fix_image_crc(bad_image);
  bad = make_mota(bad_image, MOTA_NRF52_BL_SIZE, 3, MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
                  TEST_TARGET_ID, TEST_HW_ID, &total);
  report("invalid vector table is rejected before scratch erase", rejected_with(bad, total, GPREGRET2_BL_INTEGRITY),
         &failures);
  free(bad);
  free(bad_image);

  reset_device();
  stage(mota, total);
  g_corrupt_write_address = TEST_RAW_START + MOTA_NRF52_FLASH_PAGE;
  g_corrupt_write_failures = 1;
  g_mbr_success = 1;
  applied = ota_delta_check_and_apply();
  report("transient raw-page fault is retried before MBR handoff",
         applied && g_gpregret2 == GPREGRET2_BL_MBR_HANDOFF &&
           g_corrupt_write_attempts == 2 && g_mbr_calls == 1 &&
           memcmp(FLASH + TEST_RAW_START, image, MOTA_NRF52_BL_SIZE) == 0 &&
           app_unchanged() && old_bootloader_unchanged(), &failures);

  reset_device();
  stage(mota, total);
  g_corrupt_write_address = TEST_RAW_START + MOTA_NRF52_FLASH_PAGE;
  applied                 = ota_delta_check_and_apply();
  ok = !applied && g_gpregret2 == GPREGRET2_BL_COPY &&
       g_corrupt_write_attempts == (int)FLASH_PAGE_ATTEMPTS &&
       g_mbr_calls == 0 && app_unchanged();
  int writes_before = g_qspi_writes;
  applied           = ota_delta_check_and_apply();
  ok = ok && !applied && g_gpregret2 == GPREGRET2_BL_COPY && g_qspi_writes == writes_before;
  report("scratch readback fault is fail-closed and a reset does not retry", ok, &failures);

  reset_device();
  stage(mota, total);
  applied = ota_delta_check_and_apply();
  report("returned/failed MBR call records C9 and preserves application", !applied && g_gpregret2 == GPREGRET2_BL_MBR_RETURNED &&
           g_mbr_calls == 1 && app_unchanged(), &failures);

  reset_device();
  stage(mota, total);
  g_warn_at_handoff = true;
  g_mbr_success = 1;
  applied = ota_delta_check_and_apply();
  report("late power warning prevents MBR copy after staging",
         !applied && g_power_warning && g_gpregret2 == GPREGRET2_BL_MBR_RETURNED &&
           !g_mbr_calls && !g_settings_writes && app_unchanged() && old_bootloader_unchanged() &&
           ((dfu_result_read(&dfu_result) >> 8) & 15u) == DFU_REJECTED, &failures);

  reset_device();
  stage(mota, total);
  g_gpregret  = GPREGRET_OTA_APPLY;
#if defined(TEST_INTERNAL_PATH)
  g_gpregret2 = GPREGRET2_OTA_STAGE_EXPANDED;
#else
  g_gpregret2 = TEST_SOURCE;
#endif
#if defined(TEST_SD_PATH)
  authorize_sd(mota, total, MOTA_SD_AUTH_PURPOSE_APP, 2u);
#endif
  applied     = ota_delta_check_and_apply();
  report("ordinary app trigger rejects format-v3/bootloader payload", !applied && g_gpregret2 == 0xB3u &&
           g_mbr_calls == 0
           && app_unchanged()
         , &failures);

#if defined(TEST_SD_PATH) || defined(TEST_GENERIC_QSPI)
  uint32_t beyond_scratch_len = MOTA_NRF52_BL_SCRATCH_START - MOTA_NRF52_APP_BASE +
                                MOTA_NRF52_FLASH_PAGE;
  uint8_t *beyond_scratch = malloc(beyond_scratch_len);
  memset(beyond_scratch, 0xA6, beyond_scratch_len);
  bad = make_mota(beyond_scratch, beyond_scratch_len, 2, MFLAG_FULL, 0x12345678u,
                  "APP_TEST", &total);
  reset_device();
  stage(bad, total);
#if defined(TEST_SD_PATH)
  authorize_sd(bad, total, MOTA_SD_AUTH_PURPOSE_APP, 2u);
#endif
  g_gpregret  = GPREGRET_OTA_APPLY;
  g_gpregret2 = TEST_SOURCE;
  applied     = ota_delta_check_and_apply();
  report("ordinary external full app may extend past bootloader scratch to ED000",
         applied && g_gpregret2 == 0xB8u && g_settings_writes == 2 &&
           memcmp(FLASH + MOTA_NRF52_APP_BASE, beyond_scratch, beyond_scratch_len) == 0,
         &failures);
  free(bad);
  free(beyond_scratch);
#elif !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  uint32_t too_large_len = MOTA_NRF52_BL_SCRATCH_START - MOTA_NRF52_APP_BASE + 1u;
  uint8_t *too_large = malloc(too_large_len);
  memset(too_large, 0xA6, too_large_len);
  bad = make_mota(too_large, too_large_len, 2, MFLAG_FULL, 0x12345678u, "APP_TEST", &total);
  reset_device();
  stage(bad, total);
  g_gpregret  = GPREGRET_OTA_APPLY;
  g_gpregret2 = GPREGRET2_OTA_STAGE_QSPI;
  applied     = ota_delta_check_and_apply();
  report("ordinary full app cannot cross reserved 0xE0000 scratch", !applied && g_gpregret2 == 0xB3u &&
           g_settings_writes == 0 && app_unchanged(), &failures);
  free(bad);
  free(too_large);
#endif

#if defined(MOTA_RAK_SD_STORE)
  static const char *sd_cap_cases[] = {
    "successor cannot silently remove the RAK SD capability",
    "RAK SD capability requires its nonzero ABI",
    "RAK SD capability requires the exact auth record length",
    "RAK SD capability cannot add an unsupported bootloader backend",
    "RAK SD capability requires the explicit SD handoff marker",
    "RAK SD capability reserved bytes must stay zero",
    "duplicate valid RAK SD capability is ambiguous",
  };
  for (unsigned i = 0; i < sizeof(sd_cap_cases) / sizeof(sd_cap_cases[0]); i++) {
    uint8_t *candidate = make_boot_image(board_base, 3, required_caps);
    uint8_t *sd_caps = candidate + RAM_CAPS_OFFSET + 32u;
    switch (i) {
      case 0: memset(sd_caps, 0, 16u); break;
      case 1: sd_caps[8] = 0u; break;
      case 2: sd_caps[10]--; break;
      case 3: sd_caps[12] = MOTA_BL_STORAGE_SD | MOTA_BL_STORAGE_BOOT_UPDATE; break;
      case 4: sd_caps[13] = GPREGRET2_OTA_STAGE_QSPI; break;
      case 5: sd_caps[14] = 1u; break;
      default: memcpy(sd_caps + 16u, sd_caps, 16u); break;
    }
    fix_image_crc(candidate);
    uint32_t candidate_total;
    uint8_t *candidate_mota = make_mota(candidate, MOTA_NRF52_BL_SIZE, 3,
      MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
      TEST_TARGET_ID, TEST_HW_ID, &candidate_total);
    report(sd_cap_cases[i], rejected_with(candidate_mota, candidate_total,
                                         GPREGRET2_BL_MANIFEST), &failures);
    free(candidate_mota);
    free(candidate);
  }

  // Hold the size-optimized capability parser to the exact complete 16-byte
  // record contract: each byte is mandatory even with a valid image CRC.
  for (unsigned byte = 0; byte < sizeof(mota_rak_sd_info_t); byte++) {
    uint8_t *candidate = make_boot_image(board_base, 3, required_caps);
    candidate[RAM_CAPS_OFFSET + 32u + byte] ^= 1u;
    fix_image_crc(candidate);
    report("every byte of the RAK SD capability is required",
           !boot_image_caps_valid(candidate), &failures);
    free(candidate);
  }

  uint8_t *same_usb_id = make_boot_image(board_base, 3, required_caps);
  bootloader_update_manifest_t *same_id_manifest =
    &((bootloader_update_envelope_t *)(void *)(same_usb_id + MANIFEST_OFFSET))->manifest;
  memset(same_id_manifest->device_name, 0, sizeof(same_id_manifest->device_name));
  memcpy(same_id_manifest->device_name, "3401_DFU", 8u);
  fix_image_crc(same_usb_id);
  uint32_t same_id_total;
  uint8_t *same_id_mota = make_mota(same_usb_id, MOTA_NRF52_BL_SIZE, 3,
    MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER,
    TEST_TARGET_ID, TEST_HW_ID, &same_id_total);
  report("RAK3401 sharing USB board ID cannot replace a RAK4631 loader",
         rejected_with(same_id_mota, same_id_total, GPREGRET2_BL_MANIFEST), &failures);
  free(same_id_mota);
  free(same_usb_id);
#endif

#if defined(MOTA_QSPI_XIAO_IDENTITY)
  failures += test_xiao_compatibility(required_caps);
#elif defined(TEST_GENERIC_QSPI) && USB_DESC_VID == 0x2886 && USB_DESC_UF2_PID == 0x0044
  // SenseCAP shares the non-Sense USB board ID, but never opts into XIAO's
  // identity pair. Neither the outer package nor the payload can borrow it.
  uint8_t *borrowed_image = make_boot_image(board_base, 3, required_caps);
  bootloader_update_manifest_t *borrowed_manifest =
    &((bootloader_update_envelope_t *)(void *)(borrowed_image + MANIFEST_OFFSET))->manifest;
  memset(borrowed_manifest->device_name, 0, sizeof(borrowed_manifest->device_name));
  memcpy(borrowed_manifest->device_name, "XIAO_DFU", sizeof("XIAO_DFU"));
  fix_image_crc(borrowed_image);
  uint32_t borrowed_total;
  uint8_t *borrowed_package = make_mota(borrowed_image, MOTA_NRF52_BL_SIZE, 3,
    MFLAG_FULL | MFLAG_BOOTLOADER, TEST_TARGET_ID, TEST_HW_ID, &borrowed_total);
  report("shared board ID retains the generic loader's exact payload name",
         rejected_with(borrowed_package, borrowed_total, GPREGRET2_BL_MANIFEST), &failures);
  free(borrowed_package);
  static const char *const xiao_identities[] = {"XIAO_BL_28860044", "XIAO_BL_28860045"};
  for (unsigned variant = 0; variant < 2u; variant++) {
    borrowed_package = make_mota(borrowed_image, MOTA_NRF52_BL_SIZE, 3,
      MFLAG_FULL | MFLAG_BOOTLOADER, 0x28860044u + variant, xiao_identities[variant], &borrowed_total);
    report("generic shared-ID loaders reject both XIAO outer identities",
           rejected_with(borrowed_package, borrowed_total, GPREGRET2_BL_POLICY), &failures);
    free(borrowed_package);
  }
  free(borrowed_image);
#endif
  free(mota);
  free(image);
  printf("\n%s (%d failure%s)\n", failures ? "SUITE FAILED" : "SUITE PASSED", failures,
         failures == 1 ? "" : "s");
  return failures ? 1 : 0;
}
