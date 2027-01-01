// MeshCore `.mota` delta-apply for the nRF52 bootloader (single-slot, detools in-place).
// See ota_delta.h for the contract. Compiles for the device (nrfx/SDK) and for a host test harness
// (OTA_DELTA_HOST_TEST: the test TU provides the otah_* flash/settings/gpregret stubs + crc16).
#include "ota_delta.h"
#include "dfu_power.h"
#include "dfu_result.h"
#ifdef OTA_DELTA_HOST_TEST
volatile dfu_result_t dfu_result;
#endif
#include "dfu_entry.h"
#include "ota_layout.h"
#ifdef MOTA_WHOLE_BANKS
#include "ota_workspace.h"
#endif
#include "ota_bl_info.h"
#include "ota_ram_info.h"
#if defined(MOTA_HAS_RESTORE_RECORD)
  #include "ota_rollback_record.h"
#endif
#if defined(MOTA_TRACKER_SLOT)
  #include "ota_tracker_slot.h"
#endif
#if defined(MOTA_RAK_SD_STORE)
  #if !defined(OTA_DELTA_HOST_TEST)
    // The exact RAK4631 pin/profile identity is provided by board.h, not
    // by the portable host-test command line. Load it before policy guards.
    #include "boards.h"
  #endif
  #include "ota_rak_sd_info.h"
#endif
#if defined(MOTA_SD_CARD)
  #include "ota_sd_auth.h"
  #include "ota_sd_spi.h"
#endif
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  #include "ota_sd_boot_token.h"
#endif
#if defined(MOTA_QSPI_FLASH)
  #include "ota_qspi.h"
#endif
#if defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE) || \
  defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_HAS_RESTORE_RECORD)
  #include "usb/uf2/bootloader_image.h"
#endif
#include "detools/detools.h"
#if defined(MOTA_UPKR_DELTA)
  #include "packed_upkr.h"
  #define MOTA_DELTA_CODECS ((1u << 2) | (1u << 3))
#else
  #define MOTA_DELTA_CODECS (1u << 2)
#endif
#include <stddef.h>
#include <string.h>
#include <stdint.h>

#if defined(OTA_DELTA_HOST_TEST) && !defined(MOTA_SOFTDEVICE_FAMILY)
  #define MOTA_SOFTDEVICE_FAMILY 140u
#endif

#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  #define MOTA_QSPI_STORAGE_FLAGS \
    (MOTA_BL_STORAGE_QSPI | MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
#else
  #define MOTA_QSPI_STORAGE_FLAGS (MOTA_BL_STORAGE_QSPI | MOTA_BL_STORAGE_STAGE_CEILING)
#endif
#if defined(MOTA_RAK_AUTO_STORE)
  #undef MOTA_QSPI_STORAGE_FLAGS
  #define MOTA_QSPI_STORAGE_FLAGS \
    (MOTA_BL_STORAGE_QSPI | MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_HEADER_W25)
#endif

#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  #define MOTA_SD_STORAGE_FLAGS (MOTA_BL_STORAGE_SD | MOTA_BL_STORAGE_BOOT_UPDATE)
#else
  #define MOTA_SD_STORAGE_FLAGS MOTA_BL_STORAGE_SD
#endif

#if defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE) || \
  defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  #define MOTA_BOOTLOADER_UPDATE_ENABLED 1
#endif

#if defined(MOTA_RAK_SD_STORE)
  // Preserve the released RAK internal boot-update lineage. SD is additive
  // through MOTASDRA, not a mutation of MOTABLDR/MOTASTOR.
  #define MOTA_BOOT_UPDATE_STORAGE_FLAGS (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
#elif defined(MOTA_SD_BOOTLOADER_UPDATE)
  #define MOTA_BOOT_UPDATE_STORAGE_FLAGS MOTA_SD_STORAGE_FLAGS
#elif defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  #define MOTA_BOOT_UPDATE_STORAGE_FLAGS MOTA_QSPI_STORAGE_FLAGS
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  // Preserve the legacy board contract. Optional application NOR capabilities
  // live in MOTASTOR; all bootloader packages use the fixed internal slot.
  #define MOTA_BOOT_UPDATE_STORAGE_FLAGS (MOTA_BL_STORAGE_STAGE_CEILING | MOTA_BL_STORAGE_BOOT_UPDATE)
#endif

#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
  #define MOTA_BOOT_UPDATE_CODEC_MASK ((1u << CODEC_FULL) | (1u << CODEC_INPLACE))
#endif

#if defined(MOTA_APP_PREPARED_BOOTLOADER_ONLY) && !defined(MOTA_APP_PREPARED_BOOTLOADER)
  #error "Raw-only bootloader update requires MOTA_APP_PREPARED_BOOTLOADER"
#endif
#if defined(MOTA_APP_PREPARED_BOOTLOADER)
  #if !defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
    #error "App-prepared updates require an existing bootloader-update profile"
  #endif
  #if defined(MOTA_QSPI_BOOTLOADER_UPDATE) || (defined(MOTA_SD_BOOTLOADER_UPDATE) && !defined(MOTA_RAK_SD_STORE))
    #define MOTA_RAW_BOOT_START MOTA_NRF52_BL_SCRATCH_START
    #define MOTA_RAW_BOOT_SOURCE 0xE0u
    #define MOTA_RAW_BOOT_ABI 2u
  #else
    #define MOTA_RAW_BOOT_START MOTA_NRF52_INTERNAL_BL_SLOT_START
    #define MOTA_RAW_BOOT_SOURCE 0xE2u
    #define MOTA_RAW_BOOT_ABI 1u
  #endif

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint8_t hash[32];
#if MOTA_RAW_BOOT_ABI == 2u
  uint32_t board_id;
#endif
} mota_raw_boot_record_t;

// The image is followed by the record in its own page. Keep both below InternalFS.
_Static_assert(MOTA_RAW_BOOT_START + MOTA_NRF52_BL_SIZE + MOTA_NRF52_FLASH_PAGE <= MOTA_NRF52_APP_END,
               "Prepared bootloader scratch must stay below InternalFS");
_Static_assert(sizeof(mota_raw_boot_record_t) == (MOTA_RAW_BOOT_ABI == 1u ? 40u : 44u),
               "Prepared bootloader handoff record ABI");

__attribute__((used, aligned(4))) static const struct {
  uint8_t magic[8];
  uint16_t abi, record_len;
  uint32_t source;
} g_mota_raw_boot_info = {
  {'M', 'O', 'T', 'A', 'R', 'A', 'W', '0' + MOTA_RAW_BOOT_ABI},
  MOTA_RAW_BOOT_ABI, sizeof(mota_raw_boot_record_t), MOTA_RAW_BOOT_SOURCE,
};
_Static_assert(sizeof(g_mota_raw_boot_info) == 16u, "Prepared bootloader capability marker ABI");
#endif

// Capability marker the running MeshCore app scans for (see ota_bl_info.h). `used` + the reference in
// ota_delta_check_and_apply() keep it through -ffunction/data-sections, --gc-sections and -flto.
__attribute__((used, aligned(4))) const mota_bl_info_t g_mota_bl_info = {
  {MOTA_BL_MAGIC0, MOTA_BL_MAGIC1, MOTA_BL_MAGIC2, MOTA_BL_MAGIC3, MOTA_BL_MAGIC4, MOTA_BL_MAGIC5, MOTA_BL_MAGIC6,
   MOTA_BL_MAGIC7},
  MOTA_BL_APPLY_ABI,
#if defined(MOTA_SD_CARD) && !defined(MOTA_RAK_SD_STORE)
  (uint16_t)((1u << 0) | MOTA_DELTA_CODECS), // SD: full images and in-place deltas
  {MOTA_SD_STORAGE_FLAGS, 0, 0, 0},  // retained-auth SD source
#elif defined(MOTA_QSPI_FLASH) && (!defined(MOTA_RAK_AUTO_STORE) || !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE))
  (uint16_t)((1u << 0) | MOTA_DELTA_CODECS), // QSPI: full images and in-place deltas
  {MOTA_QSPI_STORAGE_FLAGS, 0, 0, 0},
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && (!defined(MOTA_PREAPP_PAGES) || defined(MOTA_GP37_FIELD))
  (uint16_t)((1u << 0) | MOTA_DELTA_CODECS),
  {MOTA_BOOT_UPDATE_STORAGE_FLAGS, 0, 0, 0},
#else
  MOTA_DELTA_CODECS, // internal flash: in-place deltas only
  {MOTA_BL_STORAGE_STAGE_CEILING, 0, 0, 0}, // GPREGRET2 selects the safe staging ceiling
#endif
};

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  #if !defined(MOTA_STANDARD_PACK) && ((!defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && !defined(MOTA_RAK_AUTO_STORE)) || \
      (defined(MOTA_SD_CARD) && !defined(MOTA_SD_DUAL_STORE) && !defined(MOTA_RAK_SD_STORE)) || \
      (defined(MOTA_QSPI_FLASH) && !defined(MOTA_RAK_AUTO_STORE)))
    #error "The retained mOTA RAM arena requires an internal or RAK adaptive nRF52840 profile"
  #endif
// A separate marker preserves the old mota_bl_info_t ABI, whose reserved bytes
// are required to stay zero by already-deployed OTAFIX self-update validators.
__attribute__((used, aligned(4))) const mota_ram_capabilities_t g_mota_ram_capabilities = {
  .ram = {
    {MOTA_RAM_INFO_MAGIC0, MOTA_RAM_INFO_MAGIC1, MOTA_RAM_INFO_MAGIC2, MOTA_RAM_INFO_MAGIC3,
     MOTA_RAM_INFO_MAGIC4, MOTA_RAM_INFO_MAGIC5, MOTA_RAM_INFO_MAGIC6, MOTA_RAM_INFO_MAGIC7},
    MOTA_RAM_INFO_ABI,
    MOTA_HYBRID_HANDOFF_LEN,
    MOTA_HYBRID_ARENA_SIZE,
  },
#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
  .app = {
    .magic = {'M', 'O', 'T', 'A', 'S', 'T', 'O', 'R'},
    .abi = 1u,
    .length = 16u,
#if defined(MOTA_SD_DUAL_STORE)
    // Keep the deployed SD MOTABLDR=0x09 upgrade lineage. This separate
    // capability adds internal/hybrid staging; SD remains the default.
    .storage_flags = MOTA_BL_STORAGE_STAGE_CEILING,
#else
    .storage_flags = MOTA_BL_STORAGE_QSPI | MOTA_BL_STORAGE_HEADER_W25,
#endif
    .reserved = {0, 0, 0},
  },
#endif
#if defined(MOTA_GP37_RETAIN_LOW_RAM) && !defined(MOTA_GP37_LOCAL_PACK)
  .low_ram = {'M', 'O', 'T', 'A', 'L', 'R', '2', '0'},
#endif
  .spill = {'M', 'O', 'T', 'A', 'F', 'S', '0', '1'},
#if defined(MOTA_ZDFU)
  // No GP37 marker. This profile never uses the repeater staging area.
  .preapp = {'M','C','Z','B','L','0','0','1'},
#ifdef ZDFU_SIGNED
  .resident = {'M','C','Z','D','F','U','0','2'},
  .app_sha = ZDFU_KEY_SHA,
#else
  .resident = {'M','C','Z','D','F','U','0','1'},
  .app_sha = MOTA_RESIDENT_APP_SHA,
  .app2_sha = ZDFU_NEXT_SHA,
#endif
  .s140_file_sha = {MOTA_RESIDENT_ZEPHYR_SIZE / 4096u},
  .zephyr_file_sha = MOTA_RESIDENT_ZEPHYR_SHA,
#elif defined(MOTA_PREAPP_PAGES)
  .preapp = {'M', 'O', 'T', 'A', 'G', 'P', '0' + MOTA_PREAPP_PAGES / 10, '0' + MOTA_PREAPP_PAGES % 10},
#if defined(MOTA_GP37_ZEPHYR) || defined(MOTA_GP37_LOCAL_PACK)
  #if defined(MOTA_GP37_LOCAL_PACK)
  .resident = {'M', 'O', 'T', 'A', 'S', 'D', '0', GP37_PACK_VERSION},
  .s140_file_sha = MOTA_RESIDENT_S140_SHA,
  .zephyr_file_sha = MOTA_PACKED_S140_SHA,
  #else
  .resident = {'M', 'O', 'T', 'A', 'S', 'D', '0', '3'},
  .s140_file_sha = MOTA_RESIDENT_S140_FILE_SHA,
  .zephyr_file_sha = MOTA_RESIDENT_ZEPHYR_FILE_SHA,
  #endif
#if defined(MOTA_STANDARD_PACK)
  .recovery_board = MOTA_PACK_TARGET,
  .removal = {'M', 'O', 'T', 'A', 'R', 'M', '0', '1'},
  .roles = {'M', 'O', 'T', 'A', 'R', 'L', '0', '1'},
#else
  .app_sha = MOTA_RESIDENT_APP_SHA,
#if defined(MOTA_RESIDENT_APP2_SHA)
  .app2_sha = MOTA_RESIDENT_APP2_SHA,
#endif
#if defined(MOTA_GP37_RECOVERY)
  .recovery_board = MOTA_RESIDENT_BOARD,
  .recovery_size = {MOTA_RESIDENT_APP_SIZE,
  #if defined(MOTA_RESIDENT_APP2_SIZE)
                    MOTA_RESIDENT_APP2_SIZE
  #else
                    0
  #endif
  },
#endif
#endif
#elif defined(MOTA_GP37)
  .resident = {'M', 'O', 'T', 'A', 'S', 'D', '0', '2'},
#elif defined(MOTA_RESIDENT_BRIDGE)
  .resident = {'M', 'O', 'T', 'A', 'S', 'D', '0', '1'},
#endif
#endif
};
#endif

#if defined(MOTA_RAK_SD_STORE)
__attribute__((used, aligned(4))) const mota_rak_sd_info_t g_mota_rak_sd_info = {
  .magic = {'M', 'O', 'T', 'A', 'S', 'D', 'R', 'A'},
  .abi = MOTA_RAK_SD_INFO_ABI,
  .auth_len = MOTA_SD_AUTH_LEN,
  .storage_flags = MOTA_RAK_SD_STORAGE_FLAGS,
  .stage_marker = GPREGRET2_OTA_STAGE_SD,
  .reserved = {0, 0},
};
#endif

// ---- `.mota` / EndF on-wire constants (mirror of src/helpers/ota/OtaFormat.h, C-friendly) ---------
static const uint8_t MAGIC[4]   = {'m', 'O', 'T', 'A'};
static const uint8_t TRAILER[5] = {'v', 'k', '4', '9', '6'};
static const uint8_t ENDF[4]    = {'E', 'n', 'd', 'F'};
static const uint8_t APRV[4]    = {'A', 'P', 'R', 'V'};
#define ENDF_LEN   56u  // fixed trailer: marker(4)+body_len(4)+body_hash8(8)+fw_ver(4)+target(4)+hw_id(32)
#define MOTA_MFL   197u // fixed manifest-minus-leaves length (head 89 + base_hash 8 + signer 32 + sig 64 + approval 4)
#define MFLAG_FULL 0x01u
#define MFLAG_SIGNED  0x02u
#define MFLAG_BOOTLOADER 0x04u
#define CODEC_FULL    0u
#define CODEC_INPLACE 2u
#define CODEC_INPLACE_UPKR 3u
#define PAGE          MOTA_NRF52_FLASH_PAGE
#define MOTA_MIN_LEN  (8u + MOTA_MFL + 5u)

static void record_apply_result(uint32_t v) {
  // Mirror the existing mOTA diagnostic while it is still available.
  if (v != 0xACu && v != GPREGRET2_BL_MBR_HANDOFF) {
    bool saved = v == 0xB8u;
#if defined(MOTA_GP37_ZEPHYR)
    saved |= v == 0xA9u;
#endif
    uint8_t outcome = saved ? DFU_SAVED :
                      v == 0xB1u || v == GPREGRET2_BL_GATE ? DFU_INTERRUPTED : DFU_REJECTED;
    dfu_record(DFU_DIAG_MOTA, outcome, v);
  }
}

// ---- platform flash / settings / gpregret abstraction --------------------------------------------
#ifdef OTA_DELTA_HOST_TEST
extern void     otah_read(uint32_t addr, void *dst, uint32_t n);
extern void     otah_erase(uint32_t page_addr);
extern void     otah_write_words(uint32_t addr, const uint32_t *src, uint32_t nwords);
extern uint32_t otah_gpregret_get(void);
extern void     otah_gpregret_set(uint32_t v);
extern uint32_t otah_gpregret2_get(void);
extern void     otah_gpregret2_set(uint32_t v);
extern uint16_t otah_crc16(uint32_t addr, uint32_t len);
extern bool     otah_settings_commit(uint16_t bank0, uint16_t crc, uint32_t size);
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
extern uint32_t otah_resetreas_get(void);
extern void     otah_hybrid_handoff_read(void *dst, uint32_t len);
extern void     otah_hybrid_handoff_consume(void);
extern int      otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t len);
#endif
#if defined(MOTA_SD_CARD)
extern void     otah_sd_auth_read(void *dst, uint32_t len);
extern void     otah_sd_auth_consume(void);
#endif
#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
extern int      otah_crc_bound_app_size(uint32_t *size);
#endif
#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
extern int      otah_installed_boot_info(bootloader_image_info_t *info);
extern uint16_t otah_runtime_softdevice_fwid(void);
#endif
  #define APP_BASE MOTA_NRF52_APP_BASE
static void fl_read(uint32_t a, void *d, uint32_t n) {
  otah_read(a, d, n);
}
static void fl_erase(uint32_t page) {
  otah_erase(page);
}
static void fl_write_words(uint32_t a, const uint32_t *s, uint32_t nw) {
  otah_write_words(a, s, nw);
}
static uint32_t gpregret_get(void) {
  return otah_gpregret_get();
}
static void gpregret_set(uint32_t v) {
  otah_gpregret_set(v);
}
static uint32_t gpregret2_get(void) {
  return otah_gpregret2_get();
}
static void gpregret2_set(uint32_t v) {
  otah_gpregret2_set(v);
  record_apply_result(v);
}
static uint16_t crc16_region(uint32_t a, uint32_t len) {
  return otah_crc16(a, len);
}
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static uint32_t resetreas_get(void) {
  return otah_resetreas_get();
}
static void hybrid_handoff_read_and_consume(mota_hybrid_handoff_t *record) {
  otah_hybrid_handoff_read(record, sizeof(*record));
  otah_hybrid_handoff_consume();
}
static int hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) {
  return otah_hybrid_ram_read(offset, dst, len);
}
#endif
#else
  #include "nrf.h"
  #include "watchdog.h"
  #include "nrfx_nvmc.h"
  #include "crc16.h"
  #include "boards.h"
  #include "bootloader_types.h"
  #include "bootloader_settings.h"
  #include "bootloader_settings_guard.h"
  #include "bootloader.h"
  #include "dfu_types.h"
  #if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
    #include "usb/uf2/uf2cfg.h"
    #include "nrf_mbr.h"
    #include "nrf_sdm.h"
    #include "ota_softdevice_fwid.h"
  #endif
  #define APP_BASE           ((uint32_t)DFU_BANK_0_REGION_START)
// Read flash through a VOLATILE pointer. In-place apply WRITES flash (nrfx_nvmc_words_write) and then
// READS IT BACK here (decode readback + the post-apply sha256). Those touch the same flash through two
// different pointer provenances (an integer-cast read pointer vs the nrfx write), so whole-program -flto
// alias analysis concludes they can't alias and caches/reorders a STALE read - the post-check then hashes
// pre-decode bytes -> mismatch -> apply silently refused. (-fno-strict-aliasing does NOT help: this is
// provenance, not type-based aliasing.) The host harness can't reproduce it: there read+write hit the
// same C array, an obvious alias. volatile forces the actual load each time.
__attribute__((noinline, noclone)) static void fl_read(uint32_t a, void *d, uint32_t n) {
  const volatile uint8_t *s = (const volatile uint8_t *)(uintptr_t)a;
  uint8_t                *o = (uint8_t *)d;
  for (uint32_t i = 0; i < n; i++) {
    o[i] = s[i];
  }
}
static void fl_erase(uint32_t page) {
  nrfx_nvmc_page_erase(page);
}
static void fl_write_words(uint32_t a, const uint32_t *s, uint32_t nw) {
  nrfx_nvmc_words_write(a, s, nw);
}
static uint32_t gpregret_get(void) {
  return NRF_POWER->GPREGRET;
}
static void gpregret_set(uint32_t v) {
  NRF_POWER->GPREGRET = v;
}
// Diagnostic: stash an apply bail/progress code in GPREGRET2 (retained across the boot to the app, which
// reads it back). SD is off in the bootloader, so a direct write is fine.
static uint32_t gpregret2_get(void) {
  return NRF_POWER->GPREGRET2;
}
__attribute__((noinline, noclone)) static void gpregret2_set(uint32_t v) {
  NRF_POWER->GPREGRET2 = v;
  record_apply_result(v);
}
static uint16_t crc16_region(uint32_t a, uint32_t len) {
  return crc16_compute((const uint8_t *)(uintptr_t)a, len, NULL);
}
#if defined(MOTA_SD_CARD) || (defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0)
// Both handoffs are aligned, fixed 72-byte records. Consume the retained
// source even when its contents will fail validation.
__attribute__((noinline, noclone)) static void retained_handoff_take(uint32_t address, void *record) {
  volatile uint32_t *source = (volatile uint32_t *)(uintptr_t)address;
  uint32_t *destination = (uint32_t *)record;
  for (uint32_t i = 0; i < 72u / sizeof(uint32_t); i++) {
    destination[i] = source[i];
    source[i] = 0u;
  }
  __DMB();
  __DSB();
}
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static uint32_t resetreas_get(void) {
  return NRF_POWER->RESETREAS;
}
static void hybrid_handoff_read_and_consume(mota_hybrid_handoff_t *record) {
  _Static_assert(sizeof(*record) == 72u, "Retained handoff size");
  retained_handoff_take(MOTA_HYBRID_HANDOFF_ADDRESS, record);
}
static int hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) {
  if (offset > MOTA_HYBRID_ARENA_SIZE ||
      len > MOTA_HYBRID_ARENA_SIZE - offset) {
    return 0;
  }
  fl_read(MOTA_HYBRID_ARENA_START + offset, dst, len);
  return 1;
}
#endif
static bool otah_settings_commit(uint16_t bank0, uint16_t crc, uint32_t size) {
  bootloader_settings_t s;
  memset(&s, 0, sizeof(s));
  s.bank_0      = bank0;
  s.bank_0_crc  = crc;
  s.bank_0_size = size;
  s.bank_1      = BANK_INVALID_APP;
  bootloader_settings_seal(&s);

  const uint32_t *words = (const uint32_t *)&s;
#ifdef MOTA_WHOLE_BANKS
  if (wb_live()) return bank0 == BANK_INVALID_APP && wb_invalidate();
#endif
  nrfx_nvmc_page_erase(BOOTLOADER_SETTINGS_ADDRESS);
  nrfx_nvmc_words_write(BOOTLOADER_SETTINGS_ADDRESS + 2u * sizeof(uint32_t),
                        &words[2], sizeof(s) / sizeof(uint32_t) - 2u);
  nrfx_nvmc_word_write(BOOTLOADER_SETTINGS_ADDRESS + sizeof(uint32_t), words[1]);
  nrfx_nvmc_word_write(BOOTLOADER_SETTINGS_ADDRESS, words[0]);
  return memcmp((const void *)BOOTLOADER_SETTINGS_ADDRESS, &s, sizeof(s)) == 0;
}
  #define BANK_VALID_APP_V   0x01u
  #define BANK_INVALID_APP_V 0xFFu
#endif

#if defined(MOTA_QSPI_XIAO_IDENTITY) && \
    (!defined(MOTA_QSPI_BOOTLOADER_UPDATE) || USB_DESC_VID != 0x2886 || \
     (USB_DESC_UF2_PID != 0x0044 && USB_DESC_UF2_PID != 0x0045))
  #error "XIAO compatibility identity requires an exact XIAO QSPI profile"
#endif
#if defined(MOTA_QSPI_XIAO_IDENTITY)
  _Static_assert(__builtin_strcmp(DEVICE_NAME, "XIAO_DFU") == 0,
                 "XIAO compatibility requires the canonical device name");
#endif

#if (defined(MOTA_SD_BOOTLOADER_UPDATE) && defined(MOTA_QSPI_BOOTLOADER_UPDATE)) || \
  (defined(MOTA_SD_BOOTLOADER_UPDATE) && defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && \
   !defined(MOTA_SD_DUAL_STORE) && !defined(MOTA_RAK_SD_STORE)) || \
  (defined(MOTA_QSPI_BOOTLOADER_UPDATE) && defined(MOTA_INTERNAL_BOOTLOADER_UPDATE))
  #error "Select exactly one bootloader-update staging backend"
#endif

#if defined(MOTA_SD_DUAL_STORE) && (!defined(MOTA_SD_CARD) || \
    !defined(MOTA_SD_BOOTLOADER_UPDATE) || !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_FLASH))
  #error "SD dual storage requires both SD and internal bootloader-update backends"
#endif

#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
  #if !defined(USB_DESC_VID) || !defined(USB_DESC_UF2_PID) || !defined(DEVICE_NAME)
    #error "Bootloader update requires USB_DESC_VID, USB_DESC_UF2_PID, and DEVICE_NAME identity"
  #endif
  #if !defined(OTA_DELTA_HOST_TEST) && !defined(NRF52840_XXAA)
    #error "App-preserving bootloader update requires the nRF52840 1 MiB flash layout"
  #endif
  #include "otafix_board_id.h"
  #define BOOT_UPDATE_BOARD_ID OTAFIX_BOARD_ID
  #if !defined(MOTA_QSPI_XIAO_IDENTITY)
    #define APP_APPLY_END MOTA_NRF52_APP_END
  #else
    #define APP_APPLY_END MOTA_NRF52_BL_SCRATCH_START
  #endif
#endif

#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  #if !defined(MOTA_SD_CARD)
    #error "MOTA_SD_BOOTLOADER_UPDATE requires MOTA_SD_CARD"
  #endif
#elif defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  #if !defined(MOTA_QSPI_FLASH)
    #error "MOTA_QSPI_BOOTLOADER_UPDATE requires MOTA_QSPI_FLASH"
  #endif
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  #if (defined(MOTA_QSPI_FLASH) && !defined(MOTA_RAK_AUTO_STORE)) || \
      (defined(MOTA_SD_CARD) && !defined(MOTA_RAK_SD_STORE))
    #error "MOTA_INTERNAL_BOOTLOADER_UPDATE requires internal or RAK adaptive OTA storage"
  #endif
#else
  #define APP_APPLY_END MOTA_NRF52_APP_END
#endif
#ifdef OTA_DELTA_HOST_TEST
  #define BANK_VALID_APP_V   0x01u
  #define BANK_INVALID_APP_V 0xFFu
#endif

#include "sha256.h"

// The application watchdog survives the NVIC reset used to enter this
// bootloader. Normal BLE/USB DFU reloads it from bootloader.c's event loop,
// while the in-place delta applier runs outside that loop. Keep every enabled
// reload channel alive throughout the potentially long scan/hash/apply path.
// A host test has no hardware watchdog, so this becomes a no-op there.
#if defined(OTA_DELTA_HOST_TEST)
#define inherited_watchdog_feed() ((void)0)
#elif !defined(EXTERNAL_WATCHDOG_DONE_PIN)
#define inherited_watchdog_feed otafix_watchdog_feed
#else
static void inherited_watchdog_feed(void) {
  static uint8_t external_feed_divider;

  otafix_watchdog_feed();

  // The external watchdog pulse is deliberately less frequent than the cheap
  // internal reload. Hashing calls this checkpoint every 256 bytes; pulsing on
  // every call would add several seconds to a large update.
  if ((external_feed_divider++ & 0x7FU) == 0) {
    board_watchdog_feed();
  }
}
#endif

static uint32_t rd_u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
static uint16_t rd_u16(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
#endif

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  #define MOTA_RESETREAS_SOFTWARE (1u << 2)
static mota_hybrid_handoff_t g_hybrid;
// These two pages are above the live application but within the patch
// workspace. Save their contents before verification or any detools writes.
#ifdef MOTA_WHOLE_BANKS
#define g_hybrid_work ota_work.hybrid
#else
static uint8_t g_hybrid_work[2 * PAGE];
#endif

// Copy and erase the complete retained handoff before checking even its magic.
// GPREGRET is consumed by the caller first, so malformed records, interrupted
// publication, and every reset/power-loss path are unconditionally one-shot.
static int hybrid_handoff_take(void) {
  hybrid_handoff_read_and_consume(&g_hybrid);

#if defined(MOTA_GP37)
  // Only the complete verified S140 image can claim the low pages. A
  // transfer can retain one or both old information words in scratch.
  if (APP_BASE != MOTA_PREAPP_END || (ota_resident_has_s140() && (g_hybrid.reserved >> 8))) goto invalid;
#elif defined(MOTA_PREAPP_PAGES)
  uint32_t sd_info[2];
  fl_read(0x3004u, sd_info, sizeof(sd_info));
  if (APP_BASE != MOTA_PREAPP_END) goto invalid;
  if (!mota_preapp_layout_safe(sd_info[0], sd_info[1])) {
  #if defined(MOTA_RESIDENT_BRIDGE)
    // The verified S140 still owns every low page. Ordinary hybrid sources
    // may use retained RAM, rewrite workspace and borrowed FS pages.
    if (!ota_resident_has_s140() || (g_hybrid.reserved >> 8)) goto invalid;
  #else
    goto invalid;
  #endif
  }
#endif
  if (resetreas_get() != MOTA_RESETREAS_SOFTWARE || !mota_hybrid_handoff_valid(&g_hybrid)) goto invalid;
#if defined(MOTA_TRACKER_SLOT)
  if (g_hybrid.reserved == MOTA_TRACKER_SLOT) {
    if (!ota_qspi_init()) goto invalid;
    tracker_slot_size = g_hybrid.container_total;
    if (ota_qspi_capacity() != TRACKER_NOR_BYTES ||
        !slot_ctz_prepare(g_hybrid.flash_start, tracker_slot_size, TRACKER_NOR_BYTES)) goto invalid;
    g_hybrid.flash_start = 0; // the verified file's logical offset
    return 1;
  }
#endif
  if ((g_hybrid.flash_start & (PAGE - 1u)) != 0u || (g_hybrid.flash_len & (PAGE - 1u)) != 0u ||
      g_hybrid.flash_start < APP_BASE || g_hybrid.flash_start > UINT32_MAX - g_hybrid.flash_len) {
    goto invalid;
  }
  const uint32_t flash_end = g_hybrid.flash_start + g_hybrid.flash_len;
  if (flash_end != MOTA_NRF52_STAGE_CEILING_EXPANDED || g_hybrid.container_total < MOTA_MIN_LEN ||
      g_hybrid.flash_start > UINT32_MAX - g_hybrid.container_total) {
    goto invalid;
  }
  // Use the smallest page-aligned flash prefix that leaves at most one arena
  // in RAM. The fixed flash end above bounds this arithmetic below UINT32_MAX.
  uint32_t required_flash_len = PAGE;
  if (g_hybrid.container_total > MOTA_HYBRID_ARENA_SIZE + PAGE) {
    required_flash_len = (g_hybrid.container_total - MOTA_HYBRID_ARENA_SIZE + PAGE - 1u) & ~(PAGE - 1u);
  }
  if (g_hybrid.ram_len > MOTA_HYBRID_ARENA_SIZE) {
    if (g_hybrid.flash_start < APP_BASE + sizeof(g_hybrid_work)) goto invalid;
    fl_read(g_hybrid.flash_start - sizeof(g_hybrid_work), g_hybrid_work, sizeof(g_hybrid_work));
  } else if (g_hybrid.flash_len != required_flash_len) {
    goto invalid;
  }

  return 1;

invalid:
  g_hybrid.container_total = 0u;
  return 0;
}

// Hybrid addresses use flash_start as the base of one contiguous virtual
// container. Reads may straddle the physical flash/RAM boundary and therefore
// must be split rather than selecting one backend for the whole request.
static int hybrid_staged_read(uint32_t address, void *dst, uint32_t len) {
  if (g_hybrid.container_total == 0u || address < g_hybrid.flash_start) {
    return 0;
  }
  uint32_t offset = address - g_hybrid.flash_start;
  if (offset > g_hybrid.container_total || len > g_hybrid.container_total - offset) {
    return 0;
  }

  uint8_t *out = (uint8_t *)dst;
  if (offset < g_hybrid.flash_len) {
    uint32_t chunk = g_hybrid.flash_len - offset;
    if (chunk > len) {
      chunk = len;
    }
    fl_read(address, out, chunk);
    offset += chunk;
    out += chunk;
    len -= chunk;
  }
  if (!len) return 1;
  offset -= g_hybrid.flash_len;
  if (offset < MOTA_HYBRID_ARENA_SIZE) {
    uint32_t n = MOTA_HYBRID_ARENA_SIZE - offset;
    if (n > len) n = len;
    if (!hybrid_ram_read(offset, out, n)) return 0;
    offset += n;
    out += n;
    len -= n;
  }
  // Concatenate only the selected pages. Reads can cross any boundary.
  if (!len) return 1;
  offset -= MOTA_HYBRID_ARENA_SIZE;
  if (offset < sizeof(g_hybrid_work)) {
    uint32_t n = sizeof(g_hybrid_work) - offset;
    if (n > len) n = len;
    memcpy(out, g_hybrid_work + offset, n);
    offset += n;
    out += n;
    len -= n;
  }
  if (!len) return 1;
  unsigned mask = g_hybrid.reserved;
  offset -= sizeof(g_hybrid_work);
#if defined(MOTA_PREAPP_PAGES)
  mask &= 0x7eu;
  const uint32_t preapp_len = (g_hybrid.reserved >> 8) * PAGE;
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
  // SD05 uses low RAM before the 12 flash pages. The Zephyr build fills all 24 or
  // 37 flash pages first, so an intact S140 never needs a RAM loan.
  // A read may cross both the segment boundary and the settings boundary.
  _Static_assert(GP37_LOW_RAM_START + GP37_LOW_RAM_PAGES * PAGE == 0x20006000u,
                 "Low RAM staging must stop before the retained clock");
  #if defined(MOTA_GP37_LOCAL_PACK)
  const uint32_t first = GP37_LOW_RAM_START, second = MOTA_PREAPP_START;
  const uint32_t split = GP37_LOW_RAM_PAGES * PAGE;
  #else
  const uint32_t first = ota_resident_has_zephyr() ? MOTA_PREAPP_END - 24u * PAGE : MOTA_PREAPP_START;
  const uint32_t second = GP37_LOW_RAM_START, split = MOTA_PREAPP_END - first;
  #endif
  if (offset < preapp_len && offset < split) {
    uint32_t n = (preapp_len < split ? preapp_len : split) - offset;
    if (n > len) n = len;
    fl_read(first + offset, out, n);
    if (n == len) return 1;
    offset += n;
    out += n;
    len -= n;
  }
#endif
  if (offset < preapp_len) {
    uint32_t n = preapp_len - offset;
    if (n > len) n = len;
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
    fl_read(second + (offset - split), out, n);
#else
    uint32_t start = MOTA_PREAPP_START;
  #if defined(MOTA_GP37_ZEPHYR)
    if (ota_resident_has_zephyr()) start = MOTA_PREAPP_END - 24u * PAGE;
  #endif
    fl_read(start + offset, out, n);
#endif
    if (n == len) return 1;
    offset += n;
    out += n;
    len -= n;
  }
  offset -= preapp_len;
#endif
  for (unsigned page = 0; mask && len; mask >>= 1, page++) {
    if (!(mask & 1u)) continue;
    if (offset >= PAGE) {
      offset -= PAGE;
      continue;
    }
    uint32_t n = PAGE - offset;
    if (n > len) n = len;
    fl_read(MOTA_NRF52_APP_END + page * PAGE + offset, out, n);
    out += n;
    len -= n;
    offset = 0;
  }
  return len == 0u;
}
#endif

#if defined(MOTA_SD_CARD)
static mota_sd_auth_t g_sd_auth;
#define g_sd_first_sector g_sd_auth.first_sector
#define g_sd_total_size g_sd_auth.container_total
static bool g_sd_auth_loaded;
#if defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
static bool g_sd_source;
#else
  #define g_sd_source 1
#endif
#if defined(MOTA_RAK_SD_STORE)
// Authentication must precede even pin ownership. Invalid SD handoffs never
// initialize or deinitialize the shared slot-C/SD chip-select pin.
static bool g_sd_active;
#endif

// Copy the retained authorization into bootloader-owned RAM and consume it
// before the first access to removable media.  Thus every trigger is one-shot,
// including invalid records and SD failures.  A reset/power cut cannot retry.
#if !defined(MOTA_RAK_SD_STORE)
__attribute__((noinline, noclone))
#endif
static int sd_auth_take(uint8_t purpose, uint8_t format_ver) {
#ifdef OTA_DELTA_HOST_TEST
  otah_sd_auth_read(&g_sd_auth, sizeof(g_sd_auth));
  otah_sd_auth_consume();
#else
  _Static_assert(sizeof(g_sd_auth) == 72u, "Retained handoff size");
  retained_handoff_take(MOTA_SD_AUTH_ADDRESS, &g_sd_auth);
#endif
  g_sd_auth_loaded = mota_sd_auth_valid(&g_sd_auth, purpose, format_ver);
  return g_sd_auth_loaded;
}

#endif
#if defined(MOTA_QSPI_FLASH)
static uint32_t g_qspi_total_size;
static bool     g_qspi_source;

static bool nor_stage_selected(uint32_t medium) {
  return medium == GPREGRET2_OTA_STAGE_QSPI
#if defined(MOTA_RAK_AUTO_RAK4631)
      || medium == GPREGRET2_OTA_STAGE_RAK15001
#endif
#if defined(MOTA_RAK_AUTO_STORE)
      || medium == GPREGRET2_OTA_STAGE_HEADER_W25
#endif
      ;
}
#endif

#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH)
static bool external_staged_source(void) {
#if defined(MOTA_SD_CARD)
  if (g_sd_source) return 1;
#endif
#if defined(MOTA_QSPI_FLASH)
  return g_qspi_source;
#else
  return 0;
#endif
}
#endif

#if defined(MOTA_EXTERNAL_SLOT_DEFLATE) && defined(MOTA_QSPI_FLASH) && !defined(MOTA_RAK_AUTO_STORE)
#define MOTA_EXTERNAL_LFS_SLOTS 1
#include "ota_slot_ctz.h"
static bool slot_lfs_active;
#endif

// Only the explicitly selected source is read. An SD failure must never fall
// back to an older approved container in internal flash (or vice versa).
static int staged_read_raw(uint32_t address_or_offset, void *dst, uint32_t len) {
#if defined(MOTA_TRACKER_SLOT)
  #if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  if (tracker_slot_size && g_hybrid.reserved == MOTA_TRACKER_SLOT)
    return address_or_offset <= tracker_slot_size && len <= tracker_slot_size - address_or_offset &&
           slot_ctz_read(address_or_offset, dst, len);
  #endif
#ifdef MOTA_CATALOG_SLOTS
  if (tracker_slot_size) return tracker_slot_read(address_or_offset, dst, len);
#endif
#endif
#if defined(MOTA_SD_CARD)
  if (g_sd_source) {
    if (address_or_offset > g_sd_total_size || len > g_sd_total_size - address_or_offset) {
      return 0;
    }
    return ota_sd_read_bytes(g_sd_first_sector, address_or_offset, dst, len) ? 1 : 0;
  }
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  if (g_hybrid.container_total != 0u) {
    return hybrid_staged_read(address_or_offset, dst, len);
  }
#endif
#if defined(MOTA_QSPI_FLASH)
  if (g_qspi_source) {
#if defined(MOTA_WHOLE_BANKS)
    // On a small NOR the live slot's obsolete snapshot doubles as the
    // verified LoRa rollback image. Skip the per-block ownership cookies.
    if (address_or_offset & WB_ROLLBACK_BASE(0)) {
      const unsigned slot = (address_or_offset >> 24) & 1;
      unsigned off = address_or_offset - WB_ROLLBACK_BASE(slot);
      const unsigned n = sizeof(((wb_block *)0)->data);
      const unsigned limit = (WB_BLOCKS - 1) * n;
      if (g_qspi_total_size < WB_RAW_RESERVE || off > limit || len > limit - off) return 0;
      while (len) {
        const unsigned start = wb_raw_page(g_qspi_total_size, slot, 1 + off / n);
        const unsigned part = len < n - off % n ? len : n - off % n;
        if (!ota_qspi_read(start + sizeof(wb_cookie) + off % n, dst, part)) return 0;
        dst = (uint8_t *)dst + part;
        len -= part;
        off += part;
      }
      return 1;
    }
#endif
    if (address_or_offset > g_qspi_total_size ||
        len > g_qspi_total_size - address_or_offset) {
      return 0;
    }
#ifdef MOTA_EXTERNAL_LFS_SLOTS
    if (slot_lfs_active) return slot_ctz_read(address_or_offset, dst, len);
#endif
    return ota_qspi_read(address_or_offset, dst, len) ? 1 : 0;
  }
#endif
  fl_read(address_or_offset, dst, len);
  return 1;
}

#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
static uint32_t slot_file_start;
static bool slot_file_read(uint32_t pos, void *dst, uint32_t n) {
  return staged_read_raw(slot_file_start + pos, dst, n);
}
#include "ota_slot_deflate.h"
#endif

static int staged_read(uint32_t addr, void *dst, uint32_t len) {
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
  if (slot_plain_size) return slot_read_frames(addr, dst, len);
#endif
  return staged_read_raw(addr, dst, len);
}

// Share the streaming hash loop, but keep live-flash reads separate from the
// selected staging backend. In particular, hybrid/SD mode must never redirect
// the post-write hash of the application into retained RAM or removable media.
__attribute__((noinline, noclone)) static int sha256_read_region(
    uint32_t addr, uint32_t len, uint8_t out[32], bool staged,
    uint32_t normalize_approval_at) {
  sha256_ctx_t c;
  sha256_init(&c);
  uint8_t buf[256];
  while (len) {
    inherited_watchdog_feed();
    uint32_t n = len < sizeof(buf) ? len : sizeof(buf);
    if (staged) {
      if (!staged_read(addr, buf, n)) {
        return 0;
      }
    } else {
      fl_read(addr, buf, n);
    }
    if (normalize_approval_at != UINT32_MAX) {
      const uint32_t approval_end = normalize_approval_at + 4u;
      const uint32_t chunk_end = addr + n;
      const uint32_t overlap_start = addr > normalize_approval_at ? addr : normalize_approval_at;
      const uint32_t overlap_end = chunk_end < approval_end ? chunk_end : approval_end;
      if (overlap_start < overlap_end) {
        memset(buf + overlap_start - addr, 0, overlap_end - overlap_start);
      }
    }
    sha256_update(&c, buf, n);
    addr += n;
    len -= n;
  }
  sha256_final(&c, out);
  return 1;
}

static void sha256_region(uint32_t addr, uint32_t len, uint8_t out[32]) {
  (void)sha256_read_region(addr, len, out, false, UINT32_MAX);
}

// NVMC completion means the controller is idle, not that the destination
// contains the requested bytes. Keep the source page in RAM through each
// attempt, including when internal bootloader staging overlaps the raw copy.
#define FLASH_PAGE_ATTEMPTS 3u
static int flash_page_matches(uint32_t page, const uint32_t *words) {
  uint32_t actual;
  for (uint32_t i = 0; i < PAGE / 4u; i++) {
    fl_read(page + i * 4u, &actual, sizeof(actual));
    if (actual != (words ? words[i] : UINT32_MAX)) {
      return 0;
    }
  }
  return 1;
}

static int flash_page_change_verified(uint32_t page, const uint32_t *words) {
  for (uint32_t attempt = 0; attempt < FLASH_PAGE_ATTEMPTS; attempt++) {
    inherited_watchdog_feed();
    fl_erase(page);
    if (words) {
      inherited_watchdog_feed();
      fl_write_words(page, words, PAGE / 4u);
    }
    if (flash_page_matches(page, words)) {
      return 1;
    }
  }
  return 0;
}

static int flash_page_write_verified(uint32_t page, const uint32_t *words) {
  return flash_page_change_verified(page, words);
}

static int flash_page_erase_verified(uint32_t page) {
  return flash_page_change_verified(page, NULL);
}

// ---- coherent single-page write-back cache (in-place reads back shifted data it just wrote) -------
#ifdef MOTA_WHOLE_BANKS
#define g_cache ota_cache.cache
#else
static uint8_t  g_cache[PAGE] __attribute__((aligned(4)));
#endif
static uint32_t g_cache_page; // page-aligned addr; 0 == INVALID (no app page is at 0)
static bool     g_cache_dirty;

static int cache_flush(void) {
  if (!g_cache_page) {
    return 1;
  }
  if (g_cache_dirty &&
      !flash_page_write_verified(g_cache_page, (const uint32_t *)g_cache)) {
    return 0;
  }
  g_cache_page  = 0;
  g_cache_dirty = 0;
  return 1;
}
static int cache_use(uint32_t page) {
  if (g_cache_page == page) {
    return 1;
  }
  if (!cache_flush()) {
    return 0;
  }
  g_cache_page  = page;
  g_cache_dirty = 0;
  fl_read(page, g_cache, PAGE);
  return 1;
}
static void cread(uint32_t addr, uint8_t *dst, uint32_t n) { // coherent read (overlay dirty page)
  fl_read(addr, dst, n);
  if (g_cache_page && g_cache_dirty) {
    uint32_t cs = g_cache_page, ce = g_cache_page + PAGE, a = addr, e = addr + n;
    uint32_t os = a > cs ? a : cs, oe = e < ce ? e : ce;
    if (os < oe) {
      memcpy(dst + (os - a), g_cache + (os - cs), oe - os);
    }
  }
}
static int cwrite(uint32_t addr, const uint8_t *src, uint32_t n) {
#if defined(DETOOLS_VALIDATED_CRLE)
  // The validated decoder writes within one output page. An internal
  // approval word also fits in the first page of its staged package.
  const uint32_t page = addr & ~(PAGE - 1u);
  const uint32_t off = addr - page;
  if (n > PAGE - off || !cache_use(page)) return 0;
  memcpy(g_cache + off, src, n);
  g_cache_dirty = 1;
#else
  while (n) {
    uint32_t page = addr & ~(PAGE - 1), off = addr - page, chunk = PAGE - off;
    if (chunk > n) {
      chunk = n;
    }
    if (!cache_use(page)) {
      return 0;
    }
    memcpy(g_cache + off, src, chunk);
    g_cache_dirty = 1;
    addr += chunk;
    src += chunk;
    n -= chunk;
  }
#endif
  return 1;
}
static int erase_app_page(uint32_t page) {
  if (g_cache_page == page) {
    memset(g_cache, 0xFF, PAGE);
    g_cache_dirty = 1;
    return 1;
  }
  return flash_page_erase_verified(page);
}

#if !defined(DETOOLS_VALIDATED_CRLE)
static int cerase(uint32_t addr, uint32_t n) {
  while (n) {
    uint32_t page = addr & ~(PAGE - 1), off = addr - page, step = PAGE - off;
    if (step > n) {
      step = n;
    }
    if (!erase_app_page(page)) {
      return 0;
    }
    addr += step;
    n -= step;
  }
  return 1;
}
#endif

// ---- detools in-place callbacks (region addresses are 0-based; base sits at workspace offset 0) ---
struct apply_ctx {
  uint32_t patch_addr, patch_len, patch_pos;
#if defined(MOTA_UPKR_DELTA)
  uint32_t unpacked;
#endif
  uint32_t ws_hi; // workspace = [APP_BASE, ws_hi)
};
static uint32_t dt_ws_addr(const struct apply_ctx *c, uintptr_t off, size_t n) {
  uint32_t span = c->ws_hi - APP_BASE;
  return off <= span && n <= span - off ? APP_BASE + (uint32_t)off : 0;
}
static int dt_mr(void *a, void *dst, uintptr_t src, size_t n) {
  const uint32_t addr = dt_ws_addr(a, src, n);
  if (!addr) {
    return -DETOOLS_IO_FAILED;
  }
  inherited_watchdog_feed();
  cread(addr, dst, n);
  return DETOOLS_OK;
}
static int dt_mw(void *a, uintptr_t dst, void *src, size_t n) {
  const uint32_t addr = dt_ws_addr(a, dst, n);
  if (!addr) {
    return -DETOOLS_IO_FAILED;
  }
  inherited_watchdog_feed();
  return cwrite(addr, (const uint8_t *)src, n) ? DETOOLS_OK : -DETOOLS_IO_FAILED;
}
static int dt_me(void *a, uintptr_t addr0, size_t n) {
#if defined(DETOOLS_VALIDATED_CRLE)
  // The validated decoder erases one aligned output page at a time.
  if ((addr0 & (PAGE - 1u)) || n == 0 || n > PAGE) return -DETOOLS_IO_FAILED;
  const uint32_t addr = dt_ws_addr(a, addr0, PAGE);
#else
  const uint32_t addr = dt_ws_addr(a, addr0, n);
#endif
  if (!addr) {
    return -DETOOLS_IO_FAILED;
  }
  inherited_watchdog_feed();
#if defined(DETOOLS_VALIDATED_CRLE)
  return erase_app_page(addr) ? DETOOLS_OK : -DETOOLS_IO_FAILED;
#else
  return cerase(addr, n) ? DETOOLS_OK : -DETOOLS_IO_FAILED;
#endif
}
static int dt_stored(struct apply_ctx *c, void *dst, size_t n) {
  if (n > UINT32_MAX || c->patch_pos > c->patch_len || (uint32_t)n > c->patch_len - c->patch_pos) {
    return -DETOOLS_IO_FAILED;
  }
  inherited_watchdog_feed();
  if (!staged_read(c->patch_addr + c->patch_pos, dst, (uint32_t)n)) {
    return -DETOOLS_IO_FAILED;
  }
  c->patch_pos += (uint32_t)n;
  return DETOOLS_OK;
}

#if defined(DETOOLS_VALIDATED_CRLE)
// Each refill consumes exactly one frame, including the final short one.
// Reuse this buffer during preflight without touching retained storage.
_Static_assert(DETOOLS_CRLE_BLOCK == PAGE, "CRLE refill must match one Upkr frame");
static uint8_t dt_decoded[DETOOLS_CRLE_BLOCK];
#endif

static int dt_pr(void *arg, uint8_t *dst, size_t n) {
  struct apply_ctx *c = arg;
#if defined(MOTA_UPKR_DELTA)
  if (c->unpacked) {
    static uint8_t input[PAGE];
    uint16_t       stored;
    if (n > PAGE || dt_stored(c, &stored, sizeof(stored)) || !stored || stored > n ||
        dt_stored(c, stored == n ? dst : input, stored) ||
        (stored != n && !packed_boot_upkr(dst, n, input, stored))) {
      return -DETOOLS_IO_FAILED;
    }
    return DETOOLS_OK;
  }
#endif
  return dt_stored(c, dst, n);
}

#if defined(MOTA_UPKR_DELTA)
// Codec 3 leaves the geometry header readable. Decode every frame before
// invalidating the application, then replay the same stream during apply.
static int dt_prepare(struct apply_ctx *c) {
  if (dt_stored(c, &c->unpacked, sizeof(c->unpacked)) || !c->unpacked || c->unpacked > 1024u * 1024u) {
    return 0;
  }
  uint32_t start = c->patch_pos;
  for (uint32_t left = c->unpacked; left;) {
    uint32_t n = left < PAGE ? left : PAGE;
    if (dt_pr(c, dt_decoded, n)) return 0;
    left -= n;
  }
  if (c->patch_pos != c->patch_len) return 0;
  c->patch_pos = start;
  return 1;
}
#endif

struct mota_min {
  // Keep frequently tested flags in range of Thumb's narrow byte loads.
  uint8_t is_full, approved, format_ver, flags, hash_algo, block_size_log2;
  uint8_t identity_alignment[2];
  uint32_t total, image_size, payload_size, payload_addr, approval_addr;
  uint32_t target_id, fw_version, block_count;
  // Keep the byte-only image identity in wire order for one bounded copy.
  uint8_t image_hash[32], codec_id, hw_id[32], base_hash[8];
};

// The manifest prefix is invariant and byte-oriented. Byte arrays keep every
// multibyte field alignment-safe; rd_u32() performs the little-endian decode.
typedef struct {
  uint8_t magic[4];
  uint8_t total[4];
  uint8_t format_ver;
  uint8_t flags;
  uint8_t hash_algo;
  uint8_t target_id[4];
  uint8_t fw_version[4];
  uint8_t image_size[4];
  uint8_t payload_size[4];
  uint8_t block_size_log2;
  uint8_t merkle_root[4];
  uint8_t image_hash[32];
  uint8_t codec_id;
  uint8_t hw_id[32];
  uint8_t base_hash[8];
  uint8_t signer[32];
  uint8_t signature[64];
  uint8_t approval[4];
} mota_fixed_header_t;

typedef char mota_fixed_header_size_must_match_wire_format
  [(sizeof(mota_fixed_header_t) == 8u + MOTA_MFL) ? 1 : -1];
typedef char mota_image_identity_layout_must_match_wire_format
  [(offsetof(struct mota_min, base_hash) + sizeof(((struct mota_min *)0)->base_hash) -
      offsetof(struct mota_min, image_hash) ==
    offsetof(mota_fixed_header_t, signer) - offsetof(mota_fixed_header_t, image_hash))
     ? 1
     : -1];

// Decode the five unsigned sizes in an in-place detools header without starting the decoder. This lets
// us reject impossible flash geometry while the running application and its boot settings are intact.
static unsigned dt_header_u32(const uint8_t *bytes, unsigned len, uint32_t *out) {
  if (len == 0) return 0;
  uint32_t value = bytes[0] & 0x3fu;
  unsigned n = 1;
  for (unsigned shift = 6; bytes[n - 1] & 0x80u; shift += 7) {
    // Match detools' four-byte geometry encoding.
    if (n == len || n == 4) return 0;
    value |= (uint32_t)(bytes[n++] & 0x7fu) << shift;
  }
  *out = value;
  return n;
}

static int dt_geometry_values_ok(const struct mota_min *m, uint32_t body_len,
                                 uint32_t ws_span, uint8_t fixed,
                                 uint32_t memory, uint32_t segment,
                                 uint32_t shift, uint32_t from, uint32_t to) {
  // PATCH_TYPE_IN_PLACE (high nibble 1) and COMPRESSION_CRLE (low nibble 2).
  if (((fixed >> 4) & 0x07u) != 1u || (fixed & 0x0Fu) != 2u) {
    return 0;
  }
  if (memory == 0 || memory > ws_span || segment != PAGE || shift > memory || shift % segment != 0 ||
      from > memory - shift || to > memory) {
    return 0;
  }
  if (body_len > UINT32_MAX - ENDF_LEN || from != body_len + ENDF_LEN) {
    return 0;
  }
  return to == m->image_size && to <= ws_span;
}

static int dt_geometry_ok(const struct mota_min *m, uint32_t body_len, uint32_t ws_span,
                          struct detools_validated_geometry *geometry) {
  uint8_t header[1 + 5 * 4];
  unsigned len = m->payload_size < sizeof(header) ? m->payload_size : sizeof(header);
  uint32_t p = 1, sizes[5];
  if (len < 2 || !staged_read(m->payload_addr, header, len)) {
    return 0;
  }
  // memory, segment, shift, from and to use the same bounded decoder.
  for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
    unsigned n = dt_header_u32(header + p, len - p, &sizes[i]);
    if (n == 0) return 0;
    p += n;
  }
  if (!dt_geometry_values_ok(m, body_len, ws_span, header[0], sizes[0], sizes[1],
                             sizes[2], sizes[3], sizes[4])) {
    return 0;
  }
  *geometry = (struct detools_validated_geometry){
    .segment = PAGE, .shift = sizes[2],
    .from = sizes[3], .to = sizes[4], .header_size = p
  };
  return 1;
}

// ---- `.mota` parse (fixed fields only) + EndF base location --------------------------------------
static int parse_mota_at(uint32_t addr, uint32_t limit, struct mota_min *o) {
  if (addr > limit) {
    return 0;
  }
  uint32_t avail = limit - addr;
  if (avail < sizeof(mota_fixed_header_t) + sizeof(TRAILER)) {
    return 0;
  }

  mota_fixed_header_t header;
  if (!staged_read(addr, &header, sizeof(header)) ||
      memcmp(header.magic, MAGIC, sizeof(header.magic)) != 0) {
    return 0;
  }
  uint32_t const total = rd_u32(header.total);
  if (total < sizeof(header) + sizeof(TRAILER) || total > avail) {
    return 0;
  }
  uint8_t trailer[sizeof(TRAILER)];
  if (!staged_read(addr + total - sizeof(trailer), trailer, sizeof(trailer)) ||
      memcmp(trailer, TRAILER, sizeof(trailer)) != 0) {
    return 0;
  }

  // base_hash, signer, and signature are always present (zero-filled when not
  // applicable), so the fixed header has no optional fields.
  o->format_ver = header.format_ver;
  if (o->format_ver != 2
#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
      && o->format_ver != 3
#endif
  ) {
    return 0;
  }
  o->flags           = header.flags;
  o->hash_algo       = header.hash_algo;
  o->target_id       = rd_u32(header.target_id);
  o->fw_version      = rd_u32(header.fw_version);
  o->image_size      = rd_u32(header.image_size);
  o->payload_size    = rd_u32(header.payload_size);
  o->block_size_log2 = header.block_size_log2;
  o->is_full         = (o->flags & MFLAG_FULL) ? 1 : 0;
  o->approval_addr   = addr + offsetof(mota_fixed_header_t, approval);
  o->approved = memcmp(header.approval, APRV, sizeof(header.approval)) == 0;
  memcpy((uint8_t *)o + offsetof(struct mota_min, image_hash),
         (const uint8_t *)&header + offsetof(mota_fixed_header_t, image_hash),
         offsetof(mota_fixed_header_t, signer) - offsetof(mota_fixed_header_t, image_hash));

  if (o->block_size_log2 == 0 || o->block_size_log2 > 24 || o->payload_size == 0) {
    return 0;
  }

  // Avoid ceil-addition overflow: quotient plus a nonzero remainder is the
  // exact leaf count. The 16-bit cap then bounds all remaining arithmetic.
  uint32_t const block_size = 1u << o->block_size_log2;
  uint32_t block_count = o->payload_size >> o->block_size_log2;
  if ((o->payload_size & (block_size - 1u)) != 0u) {
    block_count++;
  }
  if (block_count == 0u || block_count > UINT16_MAX) {
    return 0;
  }
  uint32_t const payload_offset = sizeof(header) + block_count * sizeof(uint32_t);
  uint32_t const payload_end = total - sizeof(TRAILER);
  if (payload_offset > payload_end ||
      o->payload_size != payload_end - payload_offset) {
    return 0; // payload must end exactly at the trailer
  }
  o->block_count = block_count;
  o->payload_addr = addr + payload_offset;
  o->total        = total;
  return 1;
}

// Scan page boundaries for a valid `.mota`, returning the HIGHEST one below the selected ceiling.
//
// Direction matters for safety. The app stages the container bottom-aligned and writes [write_start,
// stage_ceiling) contiguously (0xFF-padding the tail), so the *current* `.mota` is always the
// highest in flash; a leftover from a prior, differently-sized fetch sits strictly BELOW it (a larger
// new fetch overwrites everything from its lower start up to the ceiling). Scanning top-down therefore
// returns the current container and never stops on a stale one - and the caller's APRV check is applied
// to THAT (highest) container only, so a stale lower `.mota` is never applied even if it is still
// approved. Exact bottom-alignment also prevents a mismatched ceiling hint from selecting a package.
// (EndF is the mirror image: the app image grows up from APP_BASE, so the current trailer is
// the LOWEST valid marker and find_body_len scans bottom-up. Each marker is scanned from the end where
// the current one is encountered first.)
static uint32_t scan_mota(struct mota_min *o, uint32_t stage_ceiling) {
#if defined(MOTA_SD_CARD)
  if (g_sd_source) {
    if (!g_sd_auth_loaded) {
      return 0;
    }
#if defined(MOTA_RAK_SD_STORE)
    g_sd_active = 1;
#endif
    if (!ota_sd_init()) {
      return 0;
    }
    // parse_mota_at enforces the minimum size before any media read.
    // Return a nonzero sentinel: the SD container begins at file offset zero.
    return parse_mota_at(0, g_sd_total_size, o) && o->total == g_sd_total_size;
  }
#endif
#if !defined(MOTA_SD_CARD) || defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
  #if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  if (g_hybrid.container_total != 0u) {
    const uint32_t virtual_limit = g_hybrid.flash_start + g_hybrid.container_total;
    if (!parse_mota_at(g_hybrid.flash_start, virtual_limit, o) ||
        o->total != g_hybrid.container_total ||
        o->approval_addr > g_hybrid.flash_start + g_hybrid.flash_len - 4u) {
      return 0;
    }
#if defined(MOTA_TRACKER_SLOT)
    // The external file consumes none of the internal rewrite workspace.
    if (tracker_slot_size) return APP_APPLY_END;
#endif
    return g_hybrid.flash_start;
  }
  #endif
  #if defined(MOTA_QSPI_FLASH)
  if (g_qspi_source) {
    if (!ota_qspi_init()) {
      return 0;
    }
    uint32_t capacity = ota_qspi_capacity();
    if (capacity < MOTA_MIN_LEN) {
      return 0;
    }
    g_qspi_total_size = capacity; // permits the initial bounded header/manifest reads
    if (!parse_mota_at(0, capacity, o)) {
      return 0;
    }
    g_qspi_total_size = o->total;
    return 1; // external container begins at offset zero
  }
  #endif
  if (stage_ceiling != MOTA_NRF52_STAGE_CEILING_LEGACY && stage_ceiling != MOTA_NRF52_STAGE_CEILING_EXPANDED
#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
      && stage_ceiling != MOTA_NRF52_BL_SCRATCH_START
#endif
  ) {
    return 0;
  }
  uint32_t top = (stage_ceiling - MOTA_MIN_LEN) & ~(PAGE - 1);
  for (uint32_t a = top + PAGE; a > APP_BASE;) { // walk page boundaries high -> low
    a -= PAGE;
    inherited_watchdog_feed();
    uint8_t m4[4];
    fl_read(a, m4, 4);
    if (memcmp(m4, MAGIC, 4) == 0 && parse_mota_at(a, stage_ceiling, o) &&
        ((stage_ceiling - o->total) & ~(PAGE - 1u)) == a) {
      return a;
    }
  }
  return 0;
#endif
  return 0;
}

// Locate the running image's EndF trailer (= body_len) by scanning bottom-up for the self-validating
// marker (mirrors the app's FirmwareInfo::find_self_firmware). We deliberately do NOT trust
// bootloader_settings.bank_0_size: the UF2 flasher does not set it to the exact EndF-inclusive image
// size, so trusting it makes a freshly UF2-flashed app fail the base check and silently refuse its first
// OTA update. Bottom-up returns the CURRENT (lowest) trailer; a stale one from a prior larger image sits
// above it and is never reached. No hash check is needed here: the caller immediately recomputes
// sha256(body) and compares it to the delta's base_hash, so a (vanishingly unlikely) coincidental "EndF"
// just fails that gate and the update is refused - never misapplied. Byte-by-byte (like the app) so no
// body_len alignment is assumed; the scan stops at the first match (the current image's trailer).
static int find_body_len(uint32_t app_limit, uint32_t *body_len_out) {
  if (app_limit <= APP_BASE) {
    return 0;
  }
  for (uint32_t off = 0; off + ENDF_LEN <= app_limit - APP_BASE; off++) {
    if ((off & (PAGE - 1u)) == 0) {
      inherited_watchdog_feed();
    }
    uint8_t e[8];
    fl_read(APP_BASE + off, e, 8); // marker(4) + body_len(4)
    if (memcmp(e, ENDF, 4) == 0 && rd_u32(e + 4) == off) {
      *body_len_out = off;
      return 1;
    }
  }
  return 0;
}

#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
static bool live_body_hash_valid(uint32_t body_len) {
  uint8_t expected[8], actual[32];
  fl_read(APP_BASE + body_len + 8u, expected, sizeof(expected));
  sha256_region(APP_BASE, body_len, actual);
  return !memcmp(actual, expected, sizeof(expected));
}

// An internal destination is safe only when the live application ends before
// it. Do not trust a marker-shaped byte sequence alone: bind the first EndF to
// the body by recomputing its truncated SHA-256 before any staged page is
// erased or rewritten.
bool ota_delta_live_app_fits_below(uint32_t limit) {
  uint32_t body_len;
  if (limit <= APP_BASE + ENDF_LEN || !find_body_len(limit, &body_len) || body_len == 0 ||
      body_len > limit - APP_BASE - ENDF_LEN) {
    return 0;
  }
  if (!live_body_hash_valid(body_len)) return false;

  // A CRC-bound bank can cover bytes beyond the first EndF, including full
  // DFU padding. Keep those bytes until a verified permanent-image seal
  // specifically makes a disposable installer safe to overwrite.
  uint32_t recorded_size = 0u;
#ifdef OTA_DELTA_HOST_TEST
  const int crc_bound = otah_crc_bound_app_size(&recorded_size);
#else
  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  const int crc_bound = settings && bootloader_settings_integrity_valid(settings) &&
                        settings->bank_0 == BANK_VALID_APP_V &&
                        settings->bank_0_size != 0u;
  recorded_size = crc_bound ? bootloader_app_size(settings->bank_0_size) : 0u;
#endif
  const uint32_t endf_size = body_len + ENDF_LEN;
  return !crc_bound || (recorded_size >= endf_size && recorded_size <= limit - APP_BASE);
}
#endif

static int clear_approval(const struct mota_min *o) {
#if defined(MOTA_TRACKER_SLOT)
  if (tracker_slot_size) return 1; // read-only file, one-shot authorization already consumed
#endif
#if defined(MOTA_SD_CARD)
  // This backend has no raw-sector write primitive, so APRV remains on the
  // card. The retained authorization and GPREGRET were consumed before any
  // validation or scratch erase, making the file inert across a normal reset.
  // A running app may re-arm it only after authenticating a new update command.
  if (g_sd_source) {
    return 1;
  }
#endif
#if defined(MOTA_QSPI_FLASH)
  if (g_qspi_source) {
    uint8_t z[4] = {0, 0, 0, 0};
    return ota_qspi_write(o->approval_addr, z, sizeof(z)) ? 1 : 0;
  }
#endif
  uint8_t z[4] = {0, 0, 0, 0};
  return cwrite(o->approval_addr, z, 4) && cache_flush();
}

static bool finish_apply(bool result);

// Share the diagnostic and peripheral cleanup tail across rejected updates.
__attribute__((noinline, noclone)) static bool fail_apply(uint32_t result) {
  gpregret2_set(result);
  return finish_apply(false);
}


__attribute__((noinline, noclone)) static int region_hash_valid(
    uint32_t address, uint32_t len, const uint8_t expected[32], bool staged,
    uint32_t normalize_approval_at) {
  uint8_t digest[32];
  return sha256_read_region(address, len, digest, staged, normalize_approval_at) &&
         memcmp(digest, expected, sizeof(digest)) == 0;
}

#if defined(MOTA_ZDFU)
  #include "ota_zdfu.inc"
#elif defined(MOTA_RESIDENT_BRIDGE)
  #include "ota_resident.inc"
#endif

#if defined(MOTA_SD_CARD)
// Hash the exact authorized container while normalizing the sole mutable field
// (approval) to zero.  The application computes the same digest in the pass
// that authenticates the signed manifest, leaf table, and payload.  Binding
// this full digest also protects delta bytecode, not only its final image hash.
static int sd_authorized_container_valid(void) {
  // Called only after scan_mota accepts the authenticated source and exact
  // container length. That parser has already enforced the stronger minimum.
  _Static_assert(MOTA_MIN_LEN >= MOTA_SD_AUTH_APPROVAL_OFFSET + MOTA_SD_AUTH_APPROVAL_LEN,
                 "Parsed SD container includes approval");
  return region_hash_valid(0, g_sd_total_size, g_sd_auth.container_sha256,
                           true, MOTA_SD_AUTH_APPROVAL_OFFSET);
}
#endif

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static int hybrid_authorized_container_valid(void) {
  const uint32_t approval_at =
    g_hybrid.flash_start + offsetof(mota_fixed_header_t, approval);
  return g_hybrid.container_total >= sizeof(mota_fixed_header_t) + sizeof(TRAILER) &&
         region_hash_valid(g_hybrid.flash_start, g_hybrid.container_total,
                           g_hybrid.container_sha256, true, approval_at);
}
#endif

// Shared by external full application installs and internal bootloader
// compaction. Callers first prove payload_size == image_size and the complete
// destination range. Read each source page before erasing its destination so
// the bootloader's forward, overlapping compaction remains safe.
#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED) || defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
__attribute__((noinline, noclone)) static uint32_t copy_staged_full_image(
    uint32_t source, uint32_t size, uint32_t destination) {
  for (uint32_t off = 0; off < size; off += PAGE) {
    inherited_watchdog_feed();
    uint32_t n = size - off;
    if (n > PAGE) {
      n = PAGE;
    }
    if (!staged_read(source + off, g_cache, n)) {
      return 0xBB;
    }
    memset(g_cache + n, 0xFF, PAGE - n);
    // A sealed COPYING journal can outlive a power cut. After validating
    // the source again, skip only complete matching pages, including padding.
    // Never skip a page of overlapping internal bootloader compaction.
    if (destination == APP_BASE && flash_page_matches(destination + off, (const uint32_t *)g_cache)) continue;
    if (dfu_power_low() || !flash_page_write_verified(destination + off, (const uint32_t *)g_cache)) {
      return 0xBF;
    }
  }
  return 0;
}
#endif

#ifdef MOTA_WHOLE_BANKS
bool wb_app_matches(unsigned size, const uint8_t *hash) {
  return region_hash_valid(APP_BASE, size, hash, false, UINT32_MAX);
}
#endif
static bool finish_app_update(uint32_t size, const uint8_t hash[32]) {
  if (!region_hash_valid(APP_BASE, size, hash, false, UINT32_MAX)) {
    gpregret2_set(0xB7);
    return false;
  }
  inherited_watchdog_feed();
  uint16_t image_crc = crc16_region(APP_BASE, size);
  inherited_watchdog_feed();
  if (!(
#ifdef MOTA_WHOLE_BANKS
        wb_live() ? wb_commit_app(size, hash) :
#endif
        otah_settings_commit(BANK_VALID_APP_V, image_crc, size))) {
    gpregret2_set(0xBFu);
    return false;
  }
  gpregret2_set(0xB8);
  return true;
}

#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
static bool copy_external_app(uint32_t source, uint32_t size, const uint8_t hash[32]) {
  const uint32_t result = copy_staged_full_image(source, size, APP_BASE);
  if (result) {
    gpregret2_set(result);
    return false;
  }
  return finish_app_update(size, hash);
}
#endif

#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
#if defined(MOTA_QSPI_XIAO_IDENTITY)
static const uint8_t BOOT_UPDATE_HW_IDS[2][32] = {
  "XIAO_BL_28860044", "XIAO_BL_28860045"
};
#endif

#define BOOT_UPDATE_BLOCK_COUNT    40u
#define BOOT_UPDATE_PAYLOAD_OFFSET (8u + MOTA_MFL + (BOOT_UPDATE_BLOCK_COUNT * 4u))
#define BOOT_UPDATE_PACKAGE_SIZE   (BOOT_UPDATE_PAYLOAD_OFFSET + MOTA_NRF52_BL_SIZE + sizeof(TRAILER))
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  #define BOOT_UPDATE_RAW_MAX_START MOTA_NRF52_INTERNAL_BL_SLOT_START
#else
  #define BOOT_UPDATE_RAW_MAX_START MOTA_NRF52_BL_SCRATCH_START
#endif
#if defined(MOTA_SD_DUAL_STORE) || (defined(MOTA_RAK_SD_STORE) && defined(MOTA_SD_BOOTLOADER_UPDATE))
  #define BOOT_UPDATE_RAW_START \
    (g_sd_source ? MOTA_NRF52_BL_SCRATCH_START : MOTA_NRF52_INTERNAL_BL_SLOT_START)
#else
  #define BOOT_UPDATE_RAW_START BOOT_UPDATE_RAW_MAX_START
#endif

typedef char boot_update_raw_start_must_be_page_aligned
  [(((BOOT_UPDATE_RAW_MAX_START | MOTA_NRF52_BL_SCRATCH_START) & (MOTA_NRF52_FLASH_PAGE - 1u)) == 0) ? 1 : -1];
typedef char boot_update_raw_image_must_end_before_bootloader
  [((BOOT_UPDATE_RAW_MAX_START + MOTA_NRF52_BL_SIZE) <= MOTA_NRF52_BL_START) ? 1 : -1];
typedef char boot_update_device_name_must_fit_manifest
  [(sizeof(DEVICE_NAME) <= BOOTLOADER_UPDATE_DEVICE_NAME_SIZE) ? 1 : -1];

#if defined(MOTA_SD_BOOTLOADER_UPDATE)
typedef char boot_update_sd_token_must_fit_first_scratch_page
  [(MOTA_SD_BOOT_TOKEN_LEN <= MOTA_NRF52_FLASH_PAGE) ? 1 : -1];

static int sd_boot_authorization_valid(const struct mota_min *m) {
  uint8_t token[MOTA_SD_BOOT_TOKEN_LEN];
  fl_read(MOTA_NRF52_BL_SCRATCH_START, token, sizeof(token));
  return m->total == BOOT_UPDATE_PACKAGE_SIZE &&
         mota_sd_boot_token_valid(token, m->total, m->image_hash);
}
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
typedef char boot_update_internal_slot_end_must_be_page_aligned
  [((MOTA_NRF52_INTERNAL_BL_SLOT_END & (MOTA_NRF52_FLASH_PAGE - 1u)) == 0) ? 1 : -1];
typedef char boot_update_internal_package_must_bottom_align_at_slot_start
  [(((MOTA_NRF52_INTERNAL_BL_SLOT_END - BOOT_UPDATE_PACKAGE_SIZE) &
     ~(MOTA_NRF52_FLASH_PAGE - 1u)) == MOTA_NRF52_INTERNAL_BL_SLOT_START) ? 1 : -1];
typedef char boot_update_internal_raw_must_fit_shared_slot
  [((MOTA_NRF52_INTERNAL_BL_SLOT_START + MOTA_NRF52_BL_SIZE) <= MOTA_NRF52_INTERNAL_BL_SLOT_END) ? 1 : -1];
typedef char boot_update_internal_compaction_offset_must_fit_one_page
  [(BOOT_UPDATE_PAYLOAD_OFFSET > 0u && BOOT_UPDATE_PAYLOAD_OFFSET < MOTA_NRF52_FLASH_PAGE) ? 1 : -1];
typedef char boot_update_internal_source_must_fit_shared_slot
  [((MOTA_NRF52_INTERNAL_BL_SLOT_START + BOOT_UPDATE_PAYLOAD_OFFSET + MOTA_NRF52_BL_SIZE) <=
    MOTA_NRF52_INTERNAL_BL_SLOT_END) ? 1 : -1];
#endif

#ifndef OTA_DELTA_HOST_TEST
typedef char boot_update_start_must_match_dfu
  [(BOOTLOADER_ADDR_START == MOTA_NRF52_BL_START) ? 1 : -1];
typedef char boot_update_size_must_match_dfu
  [(DFU_BL_IMAGE_MAX_SIZE == MOTA_NRF52_BL_SIZE) ? 1 : -1];
#endif

#if !defined(MOTA_QSPI_XIAO_IDENTITY)
static const uint8_t *boot_update_expected_identity(uint32_t *target_id) {
  // Board identity is a build constant. Emit its hexadecimal prefix directly
  // instead of carrying a formatter and digit table in the bootloader.
  #define BOOT_ID_NIBBLE(shift) ((BOOT_UPDATE_BOARD_ID >> (shift)) & 0x0Fu)
  #define BOOT_ID_DIGIT(shift) \
    (BOOT_ID_NIBBLE(shift) < 10u ? '0' + BOOT_ID_NIBBLE(shift) : 'A' + BOOT_ID_NIBBLE(shift) - 10u)
  static const struct {
    uint8_t prefix[16];
    char name[16];
  } identity = {
    .prefix = {
      'N', 'R', 'F', '_', 'B', 'L', '_',
      BOOT_ID_DIGIT(28), BOOT_ID_DIGIT(24), BOOT_ID_DIGIT(20), BOOT_ID_DIGIT(16),
      BOOT_ID_DIGIT(12), BOOT_ID_DIGIT(8), BOOT_ID_DIGIT(4), BOOT_ID_DIGIT(0), '_'
    },
    .name = DEVICE_NAME
  };
  #undef BOOT_ID_DIGIT
  #undef BOOT_ID_NIBBLE
  const uint32_t name_len = sizeof(DEVICE_NAME) - 1u;
  if (BOOT_UPDATE_BOARD_ID == 0 || BOOT_UPDATE_BOARD_ID == UINT32_MAX || name_len == 0 || name_len > 15u) {
    return NULL;
  }
  _Static_assert(sizeof(identity) == 32u, "Bootloader hardware identity must be exactly 32 bytes");
  // Unroll this bounded check so constant board names are validated at build
  // time rather than carrying a character loop in every bootloader image.
  #pragma GCC unroll 16
  for (uint32_t i = 0; i < name_len; i++) {
    const uint8_t ch = (uint8_t)identity.name[i];
    if (ch < 0x21u || ch > 0x7Eu) {
      return NULL;
    }
  }
  uint8_t hash[32];
#ifdef OTA_DELTA_HOST_TEST
  // Host objects are outside the simulated 32-bit flash address space.
  sha256_ctx_t ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, (const uint8_t *)&identity, sizeof(identity));
  sha256_final(&ctx, hash);
#else
  // The identity is in internal flash. Reuse the same live-flash hash loop,
  // regardless of which external staging backend this update selected.
  sha256_region((uint32_t)(uintptr_t)&identity, sizeof(identity), hash);
#endif
  *target_id = rd_u32(hash);
  return *target_id != 0 && *target_id != UINT32_MAX ? (const uint8_t *)&identity : NULL;
}
#endif

static int boot_vectors_valid(const uint8_t vectors[8]) {
  if (!bootloader_image_vectors_valid(vectors, 8u, MOTA_NRF52_BL_START,
                                      MOTA_NRF52_BL_SIZE)) {
    return 0;
  }
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  // The shared validator permits the MCU's full RAM. Internal-only builds
  // additionally keep the stack below their retained staging arena.
  return rd_u32(vectors) <= MOTA_HYBRID_ARENA_START;
#else
  return 1;
#endif
}

static int staged_vectors_valid(uint32_t payload_addr) {
  uint8_t vectors[8];
  return staged_read(payload_addr, vectors, sizeof(vectors)) && boot_vectors_valid(vectors);
}

static int boot_update_policy_valid(const struct mota_min *m) {
  static const uint8_t zeros[8];
#if defined(MOTA_QSPI_XIAO_IDENTITY)
  // The initial bridge keeps each deployed USB identity. Later packages may
  // choose either compatible XIAO identity, with an exact target/hw-id pair.
  const uint32_t expected_target_id = m->target_id;
  if ((expected_target_id | 1u) != 0x28860045u) {
    return 0;
  }
  const uint8_t *expected_hw_id = BOOT_UPDATE_HW_IDS[expected_target_id & 1u];
#else
  uint32_t expected_target_id;
  const uint8_t *expected_hw_id = boot_update_expected_identity(&expected_target_id);
#endif
  if (!expected_hw_id) {
    return 0;
  }
  // Signing is optional: the application owns authorization and this loader
  // still requires its explicit handoff, approval and complete integrity gates.
  // Do not accept unknown flag bits or let an application package enter here.
  return m->format_ver == 3 && (m->flags & ~MFLAG_SIGNED) == (MFLAG_FULL | MFLAG_BOOTLOADER) &&
         m->hash_algo == 0x12u && m->is_full && m->codec_id == CODEC_FULL &&
         m->target_id == expected_target_id && m->fw_version != 0 &&
         memcmp(m->hw_id, expected_hw_id, sizeof(m->hw_id)) == 0 &&
         memcmp(m->base_hash, zeros, sizeof(zeros)) == 0 && m->block_size_log2 == 10u &&
         m->block_count == BOOT_UPDATE_BLOCK_COUNT &&
         m->image_size == MOTA_NRF52_BL_SIZE && m->payload_size == MOTA_NRF52_BL_SIZE;
}

#ifdef OTA_DELTA_HOST_TEST
extern const uint8_t *otah_flash_pointer(uint32_t address, uint32_t len);
extern int            otah_mbr_copy_bl(uint32_t source, uint32_t word_count);
#endif

static const uint8_t *boot_image_pointer(uint32_t address) {
#ifdef OTA_DELTA_HOST_TEST
  return otah_flash_pointer(address, MOTA_NRF52_BL_SIZE);
#else
  return (const uint8_t *)(uintptr_t)address;
#endif
}

static int boot_image_caps_valid(const uint8_t *image) {
  // Scan every aligned match: a magic copy in a literal pool must not hide the
  // real capability marker later in the image. Count every structurally valid
  // privileged marker before requiring the sole marker to match this build's
  // exact storage profile; a second valid marker cannot hide behind a
  // different boot-update backend.
  uint32_t matches = 0;
#if defined(MOTA_RAK_SD_STORE)
  uint32_t sd_matches = 0;
  _Static_assert(MOTA_RAK_SD_STORAGE_FLAGS == MOTA_BL_STORAGE_SD, "Exact SD marker flag coverage");
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  uint32_t ram_matches = 0;
  _Static_assert(sizeof(mota_ram_info_t) == sizeof(mota_bl_info_t), "Shared marker scan bounds");
#endif
  for (uint32_t off = 0; off + sizeof(mota_bl_info_t) <= MOTA_NRF52_BL_SIZE; off += 4u) {
    // The internal staged payload begins 365 bytes into its container, so its
    // base is deliberately unaligned even though marker offsets within the
    // raw image are 4-byte aligned. Fields use byte-oriented decoding, but
    // compiler-generated halfword loads rely on the reset-default Cortex-M
    // unaligned-access setting; do not treat this as an UNALIGN_TRP-safe path.
    const uint8_t *candidate = image + off;
#if defined(MOTA_RAK_SD_STORE)
    // All privileged capability records share this prefix. Reject ordinary
    // image words once in the combined profile's three-marker scan.
    if (memcmp(candidate, g_mota_bl_info.magic, 4u) != 0) {
      continue;
    }
#endif
#if defined(MOTA_RAK_SD_STORE)
    if (memcmp(candidate + 4u, g_mota_rak_sd_info.magic + 4u,
               sizeof(g_mota_rak_sd_info.magic) - 4u) == 0) {
      const uint16_t abi = rd_u16(candidate + offsetof(mota_rak_sd_info_t, abi));
      const uint8_t flags = candidate[offsetof(mota_rak_sd_info_t, storage_flags)];
      if (abi >= MOTA_RAK_SD_INFO_ABI && abi != UINT16_MAX &&
          rd_u16(candidate + offsetof(mota_rak_sd_info_t, auth_len)) == MOTA_SD_AUTH_LEN &&
          (flags & MOTA_BL_STORAGE_SD) != 0u &&
          (flags & (uint8_t)~MOTA_RAK_SD_STORAGE_FLAGS) == 0u &&
          (candidate[14] | candidate[15]) == 0u) {
        // Magic, auth length, exact SD-only flags and both reserved bytes
        // already match. These are the only remaining bytes in the record.
        if (++sd_matches > 1u || abi != MOTA_RAK_SD_INFO_ABI ||
            candidate[offsetof(mota_rak_sd_info_t, stage_marker)] != GPREGRET2_OTA_STAGE_SD) {
          return 0;
        }
      }
    }
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
    // Both markers are aligned and 16 bytes long. Check them in one scan,
    // preserving exact arena continuity and duplicate-marker rejection.
    if (memcmp(candidate, &g_mota_ram_info, sizeof(g_mota_ram_info)) == 0) {
      if (++ram_matches > 1u
#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
          || off + offsetof(mota_ram_capabilities_t, spill) + 8u > MOTA_NRF52_BL_SIZE ||
          memcmp(candidate + sizeof(mota_ram_info_t), &g_mota_ram_capabilities.app,
                 sizeof(g_mota_ram_capabilities.app)) != 0
#endif
         ) {
        return 0;
      }
    }
#endif
#if defined(MOTA_RAK_SD_STORE)
    if (memcmp(candidate + 4u, g_mota_bl_info.magic + 4u,
               sizeof(g_mota_bl_info.magic) - 4u) != 0) {
#else
    if (memcmp(candidate, g_mota_bl_info.magic, sizeof(g_mota_bl_info.magic)) != 0) {
#endif
      continue;
    }
    const uint16_t apply_abi  = rd_u16(candidate + offsetof(mota_bl_info_t, apply_abi));
    const uint16_t codec_mask = rd_u16(candidate + offsetof(mota_bl_info_t, codec_mask));
    const uint8_t *storage    = candidate + offsetof(mota_bl_info_t, storage_flags);
    if (apply_abi >= 3u &&
        apply_abi != UINT16_MAX && (codec_mask & MOTA_BOOT_UPDATE_CODEC_MASK) == MOTA_BOOT_UPDATE_CODEC_MASK &&
        (storage[0] & MOTA_BL_STORAGE_BOOT_UPDATE) != 0u && (storage[0] & (uint8_t)~MOTA_BL_STORAGE_KNOWN) == 0u &&
        (storage[1] | storage[2] | storage[3]) == 0u) {
      if (++matches > 1u || storage[0] != MOTA_BOOT_UPDATE_STORAGE_FLAGS) {
        return 0;
      }
    }
  }
  if (matches != 1u) {
    return 0;
  }
#if defined(MOTA_RAK_SD_STORE)
  if (sd_matches != 1u) return 0;
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  return ram_matches == 1u;
#else
  return 1;
#endif
}

static int installed_boot_info(bootloader_image_info_t *info) {
#ifdef OTA_DELTA_HOST_TEST
  return otah_installed_boot_info(info);
#else
  extern const bootloader_update_envelope_t bootloaderUpdateManifest;
  const bootloader_update_extension_t *ext = &bootloaderUpdateManifest.extension;
  if (!bootloader_extension_validate(ext)) {
    return 0;
  }
  info->boot_version = ext->boot_version;
  info->softdevice_family = ext->softdevice_family;
  info->softdevice_fwid = ext->softdevice_fwid;
  info->app_base = ext->app_base;
  info->layout_abi = ext->layout_abi;
  return 1;
#endif
}

static uint16_t runtime_softdevice_fwid(void) {
#ifdef OTA_DELTA_HOST_TEST
  return otah_runtime_softdevice_fwid();
#else
  return mota_runtime_softdevice_fwid_get();
#endif
}

static int boot_image_metadata_valid_at(uint32_t address,
                                        const struct mota_min *m) {
  const uint8_t *image = boot_image_pointer(address);
  bootloader_image_info_t candidate;
  bootloader_image_info_t installed;
#if defined(MOTA_QSPI_XIAO_IDENTITY)
  if (!m) {
    return 0;
  }
  // Outer policy already validated the compatible target and matching hw-id.
  // Bind the embedded image to that exact target, not merely either pair ID.
  const uint32_t expected_board_id = m->target_id;
  static const char expected_device_name[BOOTLOADER_UPDATE_DEVICE_NAME_SIZE] = "XIAO_DFU";
#else
  const uint32_t expected_board_id = BOOT_UPDATE_BOARD_ID;
#ifdef OTA_DELTA_HOST_TEST
  static const char expected_device_name[BOOTLOADER_UPDATE_DEVICE_NAME_SIZE] = DEVICE_NAME;
#else
  extern const bootloader_update_envelope_t bootloaderUpdateManifest;
  const char *expected_device_name = bootloaderUpdateManifest.manifest.device_name;
#endif
#endif
  if (!image || !m ||
      !bootloader_image_info(image, MOTA_NRF52_BL_START, MOTA_NRF52_BL_SIZE,
                             expected_board_id, expected_device_name, &candidate) ||
      !boot_image_caps_valid(image) || !installed_boot_info(&installed)) {
    return 0;
  }
  // Remote bootloader replacement cannot migrate the SoftDevice/application
  // layout. The outer package version must describe the bytes
  // themselves, but its order is deliberately unrestricted so an operator can
  // install or restore any compatible release.
  return candidate.softdevice_family == installed.softdevice_family &&
         candidate.softdevice_fwid == installed.softdevice_fwid &&
         candidate.app_base == installed.app_base &&
         candidate.layout_abi == installed.layout_abi &&
         candidate.softdevice_family == MOTA_SOFTDEVICE_FAMILY &&
         candidate.softdevice_fwid == runtime_softdevice_fwid() &&
         candidate.app_base == APP_BASE &&
         candidate.layout_abi == BOOTLOADER_UPDATE_LAYOUT_ABI &&
         candidate.boot_version == m->fw_version;
}

static int mbr_copy_bootloader(uint32_t raw_start) {
  // The supply can drop during staging or final image verification.
  if (dfu_power_low()) {
    return 0;
  }
  // Keep the exact staging page for the reset-time copy check. Adaptive
  // builds may use either the internal slot or the external-store scratch.
  dfu_record(DFU_DIAG_MOTA, DFU_COPY_REQUESTED, raw_start / MOTA_NRF52_FLASH_PAGE);
#ifdef OTA_DELTA_HOST_TEST
  return otah_mbr_copy_bl(raw_start, MOTA_NRF52_BL_SIZE / 4u);
#else
  sd_mbr_command_t command = {
    .command = SD_MBR_COMMAND_COPY_BL,
    .params.copy_bl.bl_src = (uint32_t *)raw_start,
    .params.copy_bl.bl_len = MOTA_NRF52_BL_SIZE / 4u,
  };
  (void)sd_mbr_command(&command); // success does not return
  return 0;
#endif
}

#if defined(MOTA_APP_PREPARED_BOOTLOADER)
static bool reject_prepared_bootloader(uint32_t result) {
  // This source never initializes an external storage bus.
  gpregret2_set(result);
  return false;
}

static bool apply_prepared_bootloader(void) {
  const uint32_t start = MOTA_RAW_BOOT_START;
  mota_raw_boot_record_t record;
  fl_read(start + MOTA_NRF52_BL_SIZE, &record, sizeof(record));
  if (record.magic != (0x30574152u | (MOTA_RAW_BOOT_ABI << 24u)) || !record.version) {
    return reject_prepared_bootloader(GPREGRET2_BL_CONTAINER);
  }
  if (!ota_delta_live_app_fits_below(start)) {
    return reject_prepared_bootloader(GPREGRET2_BL_POLICY);
  }
  const uint8_t *image = boot_image_pointer(start);
  if (!image || !boot_vectors_valid(image) ||
      !region_hash_valid(start, MOTA_NRF52_BL_SIZE, record.hash, false, UINT32_MAX)) {
    return reject_prepared_bootloader(GPREGRET2_BL_INTEGRITY);
  }
  struct mota_min request;
  request.fw_version = record.version;
#if defined(MOTA_QSPI_XIAO_IDENTITY)
  if ((record.board_id | 1u) != 0x28860045u) {
    return reject_prepared_bootloader(GPREGRET2_BL_POLICY);
  }
  request.target_id = record.board_id;
#elif MOTA_RAW_BOOT_ABI == 2u
  if (record.board_id != BOOT_UPDATE_BOARD_ID) {
    return reject_prepared_bootloader(GPREGRET2_BL_POLICY);
  }
#endif
  if (!boot_image_metadata_valid_at(start, &request)) {
    return reject_prepared_bootloader(GPREGRET2_BL_MANIFEST);
  }
  gpregret2_set(GPREGRET2_BL_MBR_HANDOFF);
  return mbr_copy_bootloader(start) ? true : reject_prepared_bootloader(GPREGRET2_BL_MBR_RETURNED);
}
#endif

__attribute__((noinline, noclone)) static bool boot_update_reject(const struct mota_min *m, uint32_t result) {
  gpregret2_set(result);
  if (m && m->approved && !clear_approval(m)) {
    gpregret2_set(GPREGRET2_BL_APPROVAL);
  }
  return finish_apply(false);
}

static uint32_t scan_bootloader_mota(struct mota_min *m, uint32_t source) {
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  if (g_sd_source) {
    // The entry gate validated the source before taking its authorization.
    return scan_mota(m, APP_APPLY_END);
  }
#endif
#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  if (source != GPREGRET2_OTA_STAGE_QSPI) {
    return 0;
  }
  g_qspi_source = 1;
  return scan_mota(m, APP_APPLY_END);
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  if (source != GPREGRET2_OTA_STAGE_EXPANDED) {
    return 0;
  }
  const uint32_t address = scan_mota(m, MOTA_NRF52_INTERNAL_BL_SLOT_END);
  return address == MOTA_NRF52_INTERNAL_BL_SLOT_START ? address : 0;
#endif
  return 0;
}

__attribute__((noinline, noclone)) static bool apply_bootloader_update(void) {
  const uint32_t source = gpregret2_get();
  gpregret_set(0); // consume first: every validation/copy failure is fail-closed
  gpregret2_set(GPREGRET2_BL_GATE);
#if defined(MOTA_GP37_FIELD)
  // MeshCore stages the signed v3 package. Only replace a loader when its
  // successor can still boot an ordinary application and run Nordic DFU.
  if (!ota_resident_has_s140()) {
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
    // Discard the one-shot authorization even when policy denies the update
    // before the SD driver gets initialized.
    if (source == GPREGRET2_OTA_STAGE_SD) {
      (void)sd_auth_take(MOTA_SD_AUTH_PURPOSE_BOOTLOADER, 3u);
      g_sd_auth_loaded = false;
    }
#endif
    return fail_apply(GPREGRET2_BL_POLICY);
  }
#elif defined(MOTA_PREAPP_PAGES)
  return fail_apply(GPREGRET2_BL_POLICY);
#endif
#if defined(MOTA_APP_PREPARED_BOOTLOADER)
  if (source == MOTA_RAW_BOOT_SOURCE) {
    return apply_prepared_bootloader();
  }
#if defined(MOTA_APP_PREPARED_BOOTLOADER_ONLY)
  return reject_prepared_bootloader(GPREGRET2_BL_CONTAINER);
#endif
#endif
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
#if defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
  g_sd_source = source == GPREGRET2_OTA_STAGE_SD;
#endif
  if (g_sd_source) {
    const int sd_authorized = sd_auth_take(MOTA_SD_AUTH_PURPOSE_BOOTLOADER, 3u);
    if (source != GPREGRET2_OTA_STAGE_SD) {
      return fail_apply(GPREGRET2_BL_CONTAINER);
    }
    if (!sd_authorized) {
      return fail_apply(GPREGRET2_BL_APPROVAL);
    }
  }
#endif
  struct mota_min m;
  if (!scan_bootloader_mota(&m, source) || !m.approved) {
    return fail_apply(GPREGRET2_BL_CONTAINER);
  }
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  if (g_sd_source && !sd_authorized_container_valid()) {
    return boot_update_reject(&m, GPREGRET2_BL_APPROVAL);
  }
#endif
  if (!boot_update_policy_valid(&m)) {
    return boot_update_reject(&m, GPREGRET2_BL_POLICY);
  }
  if (!staged_vectors_valid(m.payload_addr) ||
      !region_hash_valid(m.payload_addr, m.image_size, m.image_hash, true, UINT32_MAX)) {
    return boot_update_reject(&m, GPREGRET2_BL_INTEGRITY);
  }
  // Validate both sides of the safety boundary while the exact staged package
  // is still intact. Neither check relies on the application's approval.
  const uint32_t raw_start = BOOT_UPDATE_RAW_START;
  if (!ota_delta_live_app_fits_below(raw_start)) {
    return boot_update_reject(&m, GPREGRET2_BL_POLICY);
  }
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  // Internal compaction overwrites its source. Validate metadata before that
  // commit point as well as again from the final MBR source.
  if (
#if defined(MOTA_SD_DUAL_STORE) || (defined(MOTA_RAK_SD_STORE) && defined(MOTA_SD_BOOTLOADER_UPDATE))
      !g_sd_source &&
#endif
      !boot_image_metadata_valid_at(m.payload_addr, &m)) {
    return boot_update_reject(&m, GPREGRET2_BL_MANIFEST);
  }
#endif
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  // APRV is removable-media metadata. Bind the candidate bytes to the approved
  // manifest image_hash captured by the app in internal scratch before the
  // first erase. Copying page zero consumes the token.
  if (g_sd_source && !sd_boot_authorization_valid(&m)) {
    return boot_update_reject(&m, GPREGRET2_BL_APPROVAL);
  }
#endif
  if (!clear_approval(&m)) {
    return fail_apply(GPREGRET2_BL_APPROVAL);
  }
  if (copy_staged_full_image(m.payload_addr, m.image_size, raw_start) != 0u ||
      !region_hash_valid(raw_start, m.image_size, m.image_hash, false, UINT32_MAX)) {
    return fail_apply(GPREGRET2_BL_COPY);
  }
  // Revalidate the exact embedded board manifest/CRC and continuity capability
  // from the final raw MBR source. A reset before the MBR call boots the
  // unchanged application and old bootloader.
  if (!boot_image_metadata_valid_at(raw_start, &m)) {
    return fail_apply(GPREGRET2_BL_MANIFEST);
  }

  // External staging is no longer needed after the scratch copy. Release the
  // SD/QSPI peripheral before handing control to the MBR.
#if defined(MOTA_SD_BOOTLOADER_UPDATE)
  if (g_sd_source) {
    ota_sd_deinit();
#if defined(MOTA_RAK_SD_STORE)
    g_sd_active = 0;
#endif
  }
#elif defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  ota_qspi_deinit();
  g_qspi_source = 0;
#endif
  gpregret2_set(GPREGRET2_BL_MBR_HANDOFF);
  if (mbr_copy_bootloader(raw_start)) {
    return true; // host-only success model; hardware success never returns
  }
  gpregret2_set(GPREGRET2_BL_MBR_RETURNED);
  return false;
}
#endif // MOTA_BOOTLOADER_UPDATE_ENABLED

#if defined(MOTA_ROLLBACK_ENABLED)
static bool rollback_arm(const struct mota_min *m, uint8_t medium);
static uint32_t rollback_armed_page;
static bool rollback_phase(uint32_t page, uint32_t phase);
#ifdef MOTA_WHOLE_BANKS
// Older apps replace only the 92-byte READY record and preserve the rest of
// its page, including retired checkpoints. Reclaim that space while both
// the running app and the primary slot map are still valid. rollback_arm()
// has verified the new record and the complete external rollback image.
// Never recycle this page while restoring a pending trial.
static bool prepare_map_journal(uint32_t page) {
  const unsigned header = sizeof(mota_rollback_record_t);
  fl_read(page, g_cache, header);
  memset(g_cache + header, 0xff, PAGE - header);
  return flash_page_matches(page, (uint32_t *)g_cache) ||
         (!dfu_power_low() && flash_page_write_verified(page, (uint32_t *)g_cache));
}
#endif
#endif

static bool finish_apply(bool result) {
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
  slot_plain_size = 0;
#ifdef MOTA_EXTERNAL_LFS_SLOTS
  slot_lfs_active = false;
#endif
#endif
#if defined(MOTA_TRACKER_SLOT)
  tracker_slot_close();
  #if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  g_hybrid.reserved = 0;
  g_hybrid.container_total = 0;
  #endif
#endif
#if defined(MOTA_SD_CARD)
  // A rejected handoff falls through to the application without a hardware
  // reset, so do not leave SPIM2 or the SD pins owned by the bootloader.
  if (
#if defined(MOTA_RAK_SD_STORE)
      g_sd_active
#else
      g_sd_source
#endif
      ) {
    ota_sd_deinit();
#if defined(MOTA_RAK_SD_STORE)
    g_sd_active = 0;
#endif
  }
#endif
#if defined(MOTA_QSPI_FLASH)
  if (g_qspi_source) {
    ota_qspi_deinit();
  }
#endif
  return result;
}

static bool ota_apply_requested(void) {
  inherited_watchdog_feed();
#if defined(MOTA_APP_PREPARED_BOOTLOADER)
  const volatile uint8_t *raw_cap = &g_mota_raw_boot_info.magic[0];
  if (*raw_cap == 0u) return finish_apply(false);
#endif
#if defined(MOTA_RAK_SD_STORE)
  // Real boots initialize .bss; also make a rejected/host-simulated invocation
  // incapable of leaking its selected source into a later unrelated request.
  g_sd_source = 0;
  g_sd_active = 0;
  g_sd_auth_loaded = 0;
  g_qspi_source = 0;
  g_qspi_total_size = 0;
  g_hybrid.container_total = 0;
  volatile uint8_t keep_sd = *(const volatile uint8_t *)&g_mota_rak_sd_info.magic[0];
  if (keep_sd == 0) return finish_apply(false);
#endif
  // Force a volatile read of the capability marker so -flto / --gc-sections cannot fold the reference away
  // and drop it - the running app scans the bootloader flash for it (ota_bl_info.h / OtaBlInfo.h).
  volatile uint8_t keep = *(const volatile uint8_t *)&g_mota_bl_info.magic[0];
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  volatile uint8_t keep_ram =
    *(const volatile uint8_t *)&g_mota_ram_info.magic[0];
  if (keep == 0 || keep_ram == 0) {
#else
  if (keep == 0) {
#endif
    return finish_apply(false); // 'M' (0x4D) != 0, so never taken; keeps the marker live
  }

  // A completed apply result is retained in GPREGRET2 for the application to
  // report after the reset. Do not replace it during the normal post-apply
  // boot; only an explicit apply trigger starts a new diagnostic lifecycle.
  const uint32_t trigger = gpregret_get();
#if defined(MOTA_BOOTLOADER_UPDATE_ENABLED)
  if (trigger == GPREGRET_BOOTLOADER_APPLY) {
    return apply_bootloader_update();
  }
#endif
  if (trigger != GPREGRET_OTA_APPLY) {
    return finish_apply(false);
  }

  // Read the app's staging-window handoff BEFORE GPREGRET2 becomes our diagnostic result register.
  // Backward compatibility is deliberately one-way safe: an old app leaves no recognized expanded
  // marker, so this bootloader scans only below ExtraFS. A new app uses EXPANDED only after finding the
  // matching capability bit in g_mota_bl_info.
  const uint32_t stage_handoff = gpregret2_get();
  // Consume both retained trigger bytes before inspecting a hybrid record or
  // any staged source. Every malformed/interrupted request is one-shot.
  gpregret_set(0);
  gpregret2_set(0xB1);
#if defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
  g_sd_source = stage_handoff == GPREGRET2_OTA_STAGE_SD;
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  if (stage_handoff == GPREGRET2_OTA_STAGE_HYBRID &&
      !hybrid_handoff_take()) {
    return fail_apply(0xBE);
  }
#endif
#if defined(MOTA_QSPI_FLASH)
  g_qspi_source = nor_stage_selected(stage_handoff);
#if defined(MOTA_RAK_AUTO_STORE)
  if (g_qspi_source) {
    ota_qspi_set_rak_source(stage_handoff);
  }
#endif
#endif
  uint32_t stage_ceiling =
    (stage_handoff == GPREGRET2_OTA_STAGE_EXPANDED
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
     || stage_handoff == GPREGRET2_OTA_STAGE_HYBRID
#endif
    )
      ? MOTA_NRF52_STAGE_CEILING_EXPANDED
      : MOTA_NRF52_STAGE_CEILING_LEGACY;
#if defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  if (stage_ceiling > APP_APPLY_END
#if defined(MOTA_STANDARD_PACK)
      && !ota_resident_paired()
#endif
  ) {
    stage_ceiling = APP_APPLY_END;
  }
#endif
#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH)
  const bool external = external_staged_source();
#endif
#if defined(MOTA_RAK_SD_STORE)
  // Adding optional SD must not widen the deployed RAK internal staging
  // boundary. NOR/SD have an external source; legacy internal remains D4000.
  const uint32_t app_limit = external ? APP_APPLY_END : stage_ceiling;
#elif defined(MOTA_SD_CARD)
  const uint32_t app_limit = APP_APPLY_END;
#elif defined(MOTA_QSPI_FLASH)
  const uint32_t app_limit = g_qspi_source ? APP_APPLY_END : stage_ceiling;
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  const uint32_t app_limit = APP_APPLY_END;
#else
  const uint32_t app_limit = stage_ceiling;
#endif
  // ---- DIAGNOSTIC: stash a bail/progress code in GPREGRET2; the app reads it back into `ota status`.
  // 0xB1 gate passed (GPREGRET was 0x6A) | 0xB2 no/unapproved mota |
  // 0xB3 bad full/codec | 0xB4 no body_len | 0xB5 base mismatch | 0xB9 bad detools geometry |
  // 0xBA external full pre-hash mismatch | 0xBB external read failure | 0xBC approval clear failure |
  // 0xBE invalid hybrid handoff/reset/geometry | 0x9N detools err N |
  // 0xB6 wrong size | 0xB7 result-hash mismatch | 0xB8 SUCCESS |
  // 0xBF final/full page readback failed after retries (callback failures use 0x9N).

#if defined(MOTA_SD_CARD)
  if (g_sd_source && !sd_auth_take(MOTA_SD_AUTH_PURPOSE_APP, 2u)) {
    return fail_apply(0xBD);
  }
#endif

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  if (g_hybrid.container_total != 0u &&
      !hybrid_authorized_container_valid()) {
    return fail_apply(0xBA);
  }
#endif

  struct mota_min m;
  uint32_t        mota_addr = scan_mota(&m, stage_ceiling);
  if (!mota_addr || !m.approved) {
    return fail_apply(0xB2);
  } // nothing staged / unapproved

  // Format v3 is reserved for the distinct bootloader-update trigger. This is
  // the compatibility firewall that prevents a 40 KiB raw bootloader payload
  // from ever being installed at APP_BASE by the ordinary 0x6A path.
  if (m.format_ver != 2 || (m.flags & ~(MFLAG_FULL | MFLAG_SIGNED)) != 0) {
    gpregret2_set(0xB3);
    goto reject;
  }
#if defined(MOTA_RESIDENT_BRIDGE)
  // Unpaired applications keep their stock OTA policy only while S140
  // is intact. A loan must finish on a known receiver with a return path.
  #if defined(MOTA_GP37_FIELD)
  // Standard roles may still receive ordinary firmware with S140 present.
  // Keep dedicated receivers on their original, recovery-only policy.
  bool const restrict_app = !ota_resident_has_s140() || (ota_resident_paired()
    #if defined(MOTA_STANDARD_PACK)
    && resident_target == MOTA_PACK_TARGET
    #endif
  );
  #else
  bool const restrict_app = true;
  #endif
  #if defined(MOTA_STANDARD_PACK)
  // A compatible application may advance using either a delta or full image. Signing is optional.
  if (restrict_app && (!ota_resident_paired() || m.target_id != resident_target ||
                       m.image_size > RESIDENT_APP_LIMIT)) return fail_apply(0xBD);
  #else
  // A full image needs the same resident compatibility as a delta. The
  // paired loader can only boot one of its two pinned apps without S140.
  if (restrict_app && !resident_app_allowed(m.image_size, m.image_hash)) {
    return fail_apply(0xBD);
  }
  #endif
#endif
#if defined(MOTA_SD_CARD)
  if (g_sd_source && !sd_authorized_container_valid()) {
    gpregret2_set(0xBD);
    goto reject;
  }
#endif

#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH)
  const uint32_t workspace_span =
    (external ? app_limit : mota_addr) - APP_BASE;
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  const uint32_t workspace_span = (mota_addr < app_limit ? mota_addr : app_limit) - APP_BASE;
#else
  const uint32_t workspace_span = mota_addr - APP_BASE;
#endif
  struct apply_ctx                  c = {.patch_addr = m.payload_addr, .patch_len = m.payload_size};
  struct detools_validated_geometry geometry = {0};
#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH)
  const bool full_external = external && m.is_full;
#elif defined(MOTA_TRACKER_SLOT)
  const bool full_external = tracker_slot_size && m.is_full;
#endif
#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
  if (full_external) {
    if (m.codec_id != CODEC_FULL || m.image_size == 0 || m.payload_size != m.image_size ||
        m.image_size > APP_APPLY_END - APP_BASE) {
      return fail_apply(0xB3);
    }
    if (!region_hash_valid(m.payload_addr, m.image_size, m.image_hash, true, UINT32_MAX)) {
      return fail_apply(0xBA);
    }
  } else
#endif
  {
    uint32_t body_len;
    uint8_t base_hash[32];
    bool     supported = m.codec_id == CODEC_INPLACE;
#if defined(MOTA_UPKR_DELTA)
    if (m.codec_id == CODEC_INPLACE_UPKR) {
  #if defined(MOTA_STANDARD_PACK)
      // With S140 packed, resident boot preserves only a hybrid handoff
      // or a single approved page at the expanded staging ceiling.
      supported = restrict_app
                    ? (g_hybrid.container_total ||
                       (m.total <= PAGE && (ota_resident_has_s140() || mota_addr == MOTA_NRF52_APP_END - PAGE)))
                    : m.target_id != MOTA_PACK_TARGET;
  #else
      supported = true;
  #endif
    }
#endif
    if (m.is_full || !supported || m.image_size == 0 || m.image_size > app_limit - APP_BASE) {
      gpregret2_set(0xB3);
      goto reject;
    }
    if (!find_body_len(app_limit, &body_len)) {
      gpregret2_set(0xB4);
      goto reject;
    }
    sha256_region(APP_BASE, body_len, base_hash);
    if (memcmp(base_hash, m.base_hash, 8) != 0) {
      gpregret2_set(0xB5);
      goto reject;
    }
    if (!dt_geometry_ok(&m, body_len, workspace_span, &geometry)) {
      gpregret2_set(0xB9);
      goto reject;
    }
#if defined(DETOOLS_VALIDATED_CRLE)
    c.patch_pos = geometry.header_size;
  #if defined(MOTA_UPKR_DELTA)
    if (m.codec_id == CODEC_INPLACE_UPKR && !dt_prepare(&c)) {
      gpregret2_set(0xB9);
      goto reject;
    }
  #endif
#endif
  }

  // Consume approval before invalidating or modifying the application. A QSPI
  // program failure must leave the still-valid running image bootable.
  if (!clear_approval(&m)) {
    return fail_apply(0xBC);
  }
#if defined(MOTA_ROLLBACK_ENABLED)
  if (external && !rollback_arm(&m, (uint8_t)stage_handoff)) {
    return finish_apply(false);
  }
#endif

#ifdef MOTA_WHOLE_BANKS
  // The shifted source can extend past the final image until the last patch write.
  const uint32_t high = geometry.shift + geometry.from;
  uint32_t journal = 0;
#if defined(MOTA_ROLLBACK_ENABLED)
  journal = rollback_armed_page;
  if (journal && wb_live() && !prepare_map_journal(journal)) return fail_apply(0xBFu);
#endif
  if (!wb_reserve(high > m.image_size ? high : m.image_size, journal,
                  APP_BASE + workspace_span)) return fail_apply(0xBFu);
#endif
#if defined(MOTA_ROLLBACK_ENABLED)
  if (rollback_armed_page && !rollback_phase(rollback_armed_page, MOTA_ROLLBACK_INSTALLING))
    return finish_apply(false);
#endif
  // Commit point: make every subsequent reset enter DFU BEFORE the first destructive application write.
  // This is essential for UF2-installed apps, whose zero CRC otherwise makes a partial image bootable.
  inherited_watchdog_feed();
  if (!otah_settings_commit(BANK_INVALID_APP_V, 0, 0)) return fail_apply(0xBFu);

#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
  if (full_external) {
    g_cache_page = 0;
    g_cache_dirty = 0;
    return finish_apply(copy_external_app(m.payload_addr, m.image_size, m.image_hash));
  }
#endif

#if defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH)
  c.ws_hi = APP_BASE + workspace_span;
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
  // Application deltas and bootloader packages share the ED000 staging
  // ceiling. For an ordinary delta, detools workspace stops at the actual
  // bottom-aligned source so decoding can never erase its own container.
  c.ws_hi = mota_addr < app_limit ? mota_addr : app_limit;
#else
  c.ws_hi = mota_addr; // workspace stays strictly below internal mota
#endif
#if defined(MOTA_ROLLBACK_ENABLED)
  if (rollback_armed_page && c.ws_hi > rollback_armed_page) c.ws_hi = rollback_armed_page;
#endif
#if defined(DETOOLS_VALIDATED_CRLE)
  // Geometry was checked before committing. Copy full pages backwards with
  // the existing readback retries, keeping the rollback page outside the move.
  for (uint32_t source = (geometry.from + PAGE - 1u) & ~(PAGE - 1u);
       geometry.shift != 0 && source != 0;) {
    source -= PAGE;
    uint32_t dest = dt_ws_addr(&c, source + geometry.shift, PAGE);
    if (!dest) return fail_apply(0x9Au);
    fl_read(APP_BASE + source, g_cache, PAGE);
    if (!flash_page_write_verified(dest, (const uint32_t *)g_cache)) return fail_apply(0x9Au);
  }
  uint32_t body_size = c.patch_len - c.patch_pos;
  #if defined(MOTA_UPKR_DELTA)
  if (c.unpacked) {
    body_size = c.unpacked;
  }
  #endif
  int r = detools_apply_validated_crle(&geometry, dt_mr, dt_mw, dt_me, dt_pr, body_size, dt_decoded, &c);
#else
  int r = detools_apply_patch_in_place_callbacks(dt_mr, dt_mw, dt_me, NULL,
                                                NULL, dt_pr, (size_t)m.payload_size, &c);
#endif
  if (r < 0) {
    return fail_apply(0x90 | ((uint32_t)(-r) & 0x0F));
  }
  if (!cache_flush()) {
    return fail_apply(0xBF);
  }
  if (c.patch_pos != c.patch_len) {
    return fail_apply(0x99);
  }
  if ((uint32_t)r != m.image_size) {
    return fail_apply(0xB6);
  }

#if defined(MOTA_STANDARD_PACK)
  if (restrict_app && !resident_layout_valid(m.image_size, m.target_id)) return fail_apply(0xBD);
#endif
  return finish_apply(finish_app_update(m.image_size, m.image_hash));

reject:
  if (!clear_approval(&m)) {
    gpregret2_set(0xBC);
  }
  return finish_apply(false);
}

#if defined(MOTA_ROLLBACK_ENABLED) || defined(MOTA_CATALOG_SLOTS)
#if defined(MOTA_ROLLBACK_ENABLED)
__attribute__((used, aligned(4))) static const char rollback_capability[] =
    MOTA_ROLLBACK_CAPABILITY;
#endif

#ifdef MOTA_CATALOG_SLOTS
__attribute__((used, aligned(4))) static const char slot_capability[] = MOTA_DUAL_BOOT_CAPABILITY MOTA_SLOT_TRIAL_CAPABILITY "MC2MTS01"
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
    "MC2EXTZ1"
#ifdef MOTA_EXTERNAL_LFS_SLOTS
    "MC2LFSZ1"
#endif
#endif
#if defined(MOTA_TRACKER_SLOT)
    TRACKER_SLOT_CAPABILITY
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
    TRACKER_STAGE_CAPABILITY
#endif
#if defined(TRACKER_SLOT_DEFLATE)
    TRACKER_DEFLATE_CAPABILITY
#endif
#endif
    ;
static bool slot_request(uint32_t phase) {
  return phase == MOTA_SLOT_ARMED || phase == MOTA_SLOT_RECOVER_ARMED || phase == MOTA_SLOT_COPYING;
}
#else
#define slot_request(phase) false
#endif

#ifdef MOTA_ROLLBACK_HOST_TEST
extern bool otah_start_trial_watchdog(void);
#define rollback_pointer(address, size) otah_flash_pointer(address, size)
#else
#define rollback_pointer(address, size) ((const uint8_t *)(uintptr_t)(address))
#endif

static const mota_rollback_record_t *rollback_record_at(uint32_t page) {
  return (const mota_rollback_record_t *)rollback_pointer(page, sizeof(mota_rollback_record_t));
}

static uint32_t rollback_page(bool ready) {
#if defined(MOTA_GP37_FIELD)
  // Slot/rollback records can name an ordinary S140-dependent app.
  // Never arm or replay one while a paired app is restoring the stack.
  if (!ota_resident_has_s140()) return 0;
#endif
  for (unsigned i = 0; i != 2; ++i) {
    const uint32_t page = i == 0 ? MOTA_ROLLBACK_EXPANDED_PAGE : MOTA_ROLLBACK_LEGACY_PAGE;
    const mota_rollback_record_t *record = rollback_record_at(page);
    const uint32_t phase = record->phase;
#ifdef MOTA_CATALOG_SLOTS
    if (record->magic == MOTA_SLOT_TRIAL_MAGIC) {
      if (!ready && (phase == MOTA_ROLLBACK_READY || phase == MOTA_ROLLBACK_TRIAL ||
                     mota_rollback_should_restore(phase)) && mota_rollback_valid(record, APP_BASE, page))
        return page;
      continue;
    }
#endif
#if defined(MOTA_TRACKER_SLOT)
    if (!ready && tracker_slot_media(record->media) && slot_request(phase) &&
        mota_rollback_valid(record, APP_BASE, page)) return page;
#else
    if ((ready ? phase == MOTA_ROLLBACK_READY :
         phase == MOTA_ROLLBACK_TRIAL || mota_rollback_should_restore(phase) || slot_request(phase)) &&
        mota_rollback_valid(record, APP_BASE, page)) return page;
#endif
  }
  return 0;
}

#if defined(MOTA_WHOLE_BANKS) && defined(MOTA_ROLLBACK_ENABLED)
bool wb_rollback_busy(void) {
  return rollback_page(false) || rollback_page(true);
}
#endif

static bool rollback_phase(uint32_t page, uint32_t phase) {
  const uint32_t address = page + offsetof(mota_rollback_record_t, phase);
  fl_write_words(address, &phase, 1);
  return *(const volatile uint32_t *)rollback_pointer(address, sizeof(phase)) == phase;
}

#ifdef MOTA_CATALOG_SLOTS
#include "ota_slot_catalog.h"

// Only offer sources the installed board's reader can actually open.
static bool named_slot(const ota_slot_catalog_t *c, uint8_t slot) {
#if defined(MOTA_GP37_FIELD)
  if (!ota_resident_has_s140()) return false;
#endif
  if (slot > 1 || !c->slots[slot].offset || c->slots[slot].size < 56 ||
      c->slots[slot].size > c->ceiling - PAGE - APP_BASE ||
      c->slots[slot].size > APP_APPLY_END - APP_BASE) return false;
  uint32_t medium = c->slots[slot].media;
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
  medium &= 0xffu;
#ifdef MOTA_EXTERNAL_LFS_SLOTS
  if (medium == 0x56u || medium == 0x58u) return true;
#endif
#endif
#ifdef MOTA_TRACKER_SLOT
  return tracker_slot_media(medium);
#else
#ifdef MOTA_SD_CARD
  if (medium == GPREGRET2_OTA_STAGE_SD) return true;
#endif
#ifdef MOTA_QSPI_FLASH
  return nor_stage_selected(medium);
#else
  return false;
#endif
#endif
}

bool ota_slot_available(uint8_t slot) {
  ota_slot_catalog_t c;
  return ota_slot_catalog_read(&c) && named_slot(&c, slot);
}

// Called at fresh boot with the SoftDevice off. App and bootloader use the
// same authoritative catalog, source checks, and power-loss recovery record.
uint8_t ota_slot_select(uint8_t slot, bool valid_app) {
  ota_slot_catalog_t c;
  if (!ota_slot_catalog_read(&c) || !named_slot(&c, slot) ||
      rollback_page(false) || rollback_page(true)) return OTA_SLOT_REJECTED;
  const uint32_t page = c.ceiling - PAGE;
  const uint8_t other = slot ^ 1u;
  if (valid_app) {
    if (region_hash_valid(APP_BASE, c.slots[slot].size, c.slots[slot].sha256, false, UINT32_MAX))
      return OTA_SLOT_CURRENT;
    // Never replace a working application that hasn't been saved to either slot.
    if (!named_slot(&c, other) ||
        !region_hash_valid(APP_BASE, c.slots[other].size, c.slots[other].sha256, false, UINT32_MAX))
      return OTA_SLOT_REJECTED;
#ifndef OTA_DELTA_HOST_TEST
    const bootloader_settings_t *settings;
    bootloader_util_settings_get(&settings);
    if (settings && settings->bank_0 == BANK_VALID_APP_V && settings->bank_0_size > page - APP_BASE)
      return OTA_SLOT_REJECTED;
#endif
  }
  mota_rollback_record_t record = { .magic = MOTA_ROLLBACK_MAGIC,
    .media = c.slots[slot].media, .offset = c.slots[slot].offset,
    .previous_size = c.slots[slot].size, .next_size = valid_app ? c.slots[other].size : c.slots[slot].size,
    .phase = valid_app ? MOTA_SLOT_ARMED : MOTA_SLOT_RECOVER_ARMED };
  memcpy(record.previous_hash, c.slots[slot].sha256, sizeof(record.previous_hash));
  if (valid_app) memcpy(record.next_hash, c.slots[other].sha256, sizeof(record.next_hash));
  if (c.magic == 0x3353424du) {
    if (!valid_app) return OTA_SLOT_REJECTED;
    record.magic = MOTA_SETTINGS_SWAP_MAGIC;
  }
  record.crc32 = mota_rollback_crc(&record);
  const mota_rollback_record_t *old = rollback_record_at(page);
  const uint32_t *words = (const uint32_t *)rollback_pointer(page, PAGE);
  const uint32_t *desired = (const uint32_t *)&record;
  const unsigned count = sizeof(record)/4;
  unsigned first = 1;
  for (unsigned i = sizeof(record)/4; i < PAGE/4; ++i) {
#ifdef MOTA_CATALOG_SLOTS
    if (old->magic == MOTA_SETTINGS_SWAP_MAGIC && old->phase == MOTA_ROLLBACK_DONE &&
        i < count + MOTA_SETTINGS_SWAP_STEPS && !words[i]) continue;
#endif
    if (words[i] != UINT32_MAX) return OTA_SLOT_REJECTED;
  }
  if (old->magic == UINT32_MAX) {
    // The body is written in order. Resume an exact prefix without an erase.
    while (first < count && words[first] == desired[first]) ++first;
    for (unsigned i = first; i < count; ++i)
      if (words[i] != UINT32_MAX) return OTA_SLOT_REJECTED;
  } else {
    const uint32_t done = old->magic == MOTA_SLOT_TRIAL_MAGIC ? MOTA_SLOT_PROMOTED : MOTA_ROLLBACK_DONE;
    if (!mota_rollback_valid(old, APP_BASE, page) ||
        (old->phase != done && old->phase != MOTA_ROLLBACK_FAILED)) {
      return OTA_SLOT_REJECTED;
    }
    if (!flash_page_erase_verified(page)) return OTA_SLOT_REJECTED;
  }
  if (first < count) fl_write_words(page + 4*first, desired + first, count - first);
  mota_rollback_record_t check;
  fl_read(page, &check, sizeof(check));
  check.magic = record.magic;
  if (memcmp(&check, &record, sizeof(record))) return OTA_SLOT_REJECTED;
  fl_write_words(page, &record.magic, 1);
  fl_read(page, &check, sizeof(check));
  return !memcmp(&check, &record, sizeof(record)) ? OTA_SLOT_ARMED : OTA_SLOT_REJECTED;
}
#endif

#if defined(MOTA_ROLLBACK_ENABLED)
static bool rollback_arm(const struct mota_min *m, uint8_t medium) {
  const uint32_t page = rollback_page(true);
  if (page == 0) return true;
  const mota_rollback_record_t *record = rollback_record_at(page);
  if (record->media != medium || record->next_size != m->image_size ||
      memcmp(record->next_hash, m->image_hash, sizeof(record->next_hash)) != 0) return true;

  if (!region_hash_valid(APP_BASE, record->previous_size, record->previous_hash, false, UINT32_MAX)) {
    gpregret2_set(0xAD);
    return false;
  }
  bool valid = false;
#if defined(MOTA_SD_CARD)
  if (medium == GPREGRET2_OTA_STAGE_SD) {
    const uint32_t first = g_sd_first_sector, size = g_sd_total_size;
    // The app recorded a separate contiguous file after checking for overlap.
    // Independently verify its bytes against the live image before writing.
    g_sd_first_sector = record->offset;
    g_sd_total_size = record->previous_size;
    valid = region_hash_valid(0, record->previous_size, record->previous_hash, true, UINT32_MAX);
    g_sd_first_sector = first;
    g_sd_total_size = size;
  }
#endif
#if defined(MOTA_QSPI_FLASH)
  if (g_qspi_source) {
    const uint32_t size = g_qspi_total_size;
    g_qspi_total_size = ota_qspi_capacity();
    valid = record->offset >= size && (record->offset & (PAGE - 1u)) == 0 &&
        region_hash_valid(record->offset, record->previous_size, record->previous_hash, true, UINT32_MAX);
    g_qspi_total_size = size;
  }
#endif
  if (!valid) {
    gpregret2_set(0xAD);
    return false;
  }
  // The caller moves READY to INSTALLING only after checkpoint preflight.
  rollback_armed_page = page;
  return true;
}
#endif

static bool rollback_source(uint32_t medium, uint32_t offset, uint32_t size,
                            const uint8_t hash[32], uint32_t *source) {
  *source = 0;
  bool ready = false;
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
  // MBS2 retains the wiring selector in the low byte. The high 24 bits
  // carry the stored length, also pinned by the rollback record CRC.
  uint32_t stored = medium >> 8;
  medium &= 0xffu;
  if (stored && !slot_stored_length_valid(stored, size)) return false;
#elif defined(MOTA_SD_CARD)
  const uint32_t stored = 0;
#endif
#if defined(MOTA_TRACKER_SLOT)
  ready = tracker_slot_open(medium, offset, size);
#endif
#if defined(MOTA_SD_CARD)
  if (medium == GPREGRET2_OTA_STAGE_SD) {
#if defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
    g_sd_source = true;
#endif
#if defined(MOTA_RAK_SD_STORE)
    g_sd_active = true;
#endif
    g_sd_first_sector = offset;
    g_sd_total_size = stored ? stored : size;
    ready = ota_sd_init();
  }
#endif
#if defined(MOTA_QSPI_FLASH)
#ifdef MOTA_EXTERNAL_LFS_SLOTS
  if (medium == 0x56u || medium == 0x58u) {
    if (stored) return false;
    if (medium == 0x58u) {
      stored = offset >> 11;
      offset &= 0x7ffu;
      if (!stored || stored >= size) return false;
    }
    g_qspi_source = true;
    if (!ota_qspi_init()) return false;
    g_qspi_total_size = stored ? stored : size;
    ready = slot_lfs_active = slot_ctz_prepare(offset, g_qspi_total_size, ota_qspi_capacity());
  } else
#endif
  if (nor_stage_selected(medium)) {
#if defined(MOTA_RAK_AUTO_STORE)
    ota_qspi_set_rak_source((uint8_t)medium);
#endif
    g_qspi_source = true;
    *source = offset;
    ready = ota_qspi_init();
    g_qspi_total_size = ota_qspi_capacity();
  }
#endif
#ifdef MOTA_EXTERNAL_SLOT_DEFLATE
  if (ready && stored) {
#ifdef MOTA_QSPI_FLASH
    if (g_qspi_source &&
#ifdef MOTA_EXTERNAL_LFS_SLOTS
        !slot_lfs_active &&
#endif
        (offset % PAGE || offset < g_qspi_total_size / 4u ||
        offset >= g_qspi_total_size || stored > g_qspi_total_size - offset)) return false;
#endif
    slot_file_start = *source;
    *source = 0;
    ready = slot_index_frames(stored, size);
  }
#endif
  return ready && region_hash_valid(*source, size, hash, true, UINT32_MAX);
}

#ifdef MOTA_CATALOG_SLOTS
static bool slot_vectors(uint32_t source, uint32_t size) {
  uint8_t vectors[8];
  return size <= APP_APPLY_END - APP_BASE && staged_read(source, vectors, sizeof(vectors)) &&
         bootloader_image_vectors_valid(vectors, sizeof(vectors), APP_BASE, size);
}
#endif

#ifdef MOTA_CATALOG_SLOTS
// The active project's 28 KiB InternalFS lives at ED000. Exchange it with
// the saved project one page at a time, leaving EA000..ECFFF for app storage.
// A power cut can repeat any one step. The verified source is retained
// until its progress word is durable. Never write the external slot medium.
static bool slot_swap_settings(uint32_t page) {
  const uint32_t journal = page + sizeof(mota_rollback_record_t);
  const volatile uint32_t *steps = (const volatile uint32_t *)
      rollback_pointer(journal, MOTA_SETTINGS_SWAP_STEPS * 4);
  unsigned step = 0;
  while (step < MOTA_SETTINGS_SWAP_STEPS && steps[step] == 0) ++step;
  for (unsigned i = step + 1; i < MOTA_SETTINGS_SWAP_STEPS; ++i)
    if (steps[i] != UINT32_MAX) return false;
  for (; step < MOTA_SETTINGS_SWAP_STEPS; ++step) {
    const uint32_t offset = step / 3 * PAGE;
    const uint32_t addresses[] = {0xe2000u, 0xed000u + offset, 0xe3000u + offset, 0xe2000u};
    // live -> scratch, saved -> live, scratch -> saved
    unsigned index = step % 3u;
    uint32_t from = addresses[index + 1], to = addresses[index];
    fl_read(from, g_cache, PAGE);
    if (!flash_page_write_verified(to, (const uint32_t *)g_cache)) return false;
    const uint32_t finished = 0;
    fl_write_words(journal + 4 * step, &finished, 1);
    if (steps[step]) return false;
  }
  return flash_page_matches(0xe2000u, NULL) || flash_page_erase_verified(0xe2000u);
}
#endif

static bool rollback_restore(uint32_t page) {
  const mota_rollback_record_t *record = rollback_record_at(page);
  uint32_t size = record->previous_size;
  const uint8_t *hash = record->previous_hash;
  uint32_t source;
  bool source_valid = rollback_source(record->media, record->offset, size, hash, &source);
  uint32_t completed = MOTA_ROLLBACK_DONE;
  // Preserve the reason before the journal is advanced in place.
  uint8_t rollback_reason = record->phase == MOTA_ROLLBACK_RUNNING ? 1 :
                            record->phase == MOTA_ROLLBACK_INSTALLING ? 2 : 3;
#ifdef MOTA_CATALOG_SLOTS
  if (slot_request(record->phase)) {
    rollback_reason = 0;
    source_valid = source_valid && slot_vectors(source, size);
    if (source_valid && record->phase != MOTA_SLOT_COPYING) {
      source_valid = (record->phase == MOTA_SLOT_RECOVER_ARMED ||
                      region_hash_valid(APP_BASE, record->next_size, record->next_hash, false, UINT32_MAX)) &&
                     rollback_phase(page, MOTA_SLOT_COPYING);
    }
    // A missing or replaced card must leave the running app intact. A power
    // cut during the copy retains COPYING and retries the same verified image.
    if (!source_valid) {
      if (record->phase == MOTA_SLOT_COPYING) {
        // Keep the exact source pinned for a power cycle after reinserting the
        // card. Offer recovery on the next reset even if the app is incomplete.
        gpregret_set(DFU_MAGIC_OTA_RESET);
        return fail_apply(0xADu);
      }
      rollback_phase(page, MOTA_ROLLBACK_FAILED);
      return fail_apply(0xADu);
    }
  }
  bool guarded = record->phase == MOTA_SLOT_COPYING;
  if (record->magic == MOTA_SLOT_TRIAL_MAGIC) {
    guarded = true;
    source_valid = source_valid && slot_vectors(source, size);
    completed = MOTA_ROLLBACK_FAILED;  // A restored; only a healthy B writes DONE.
    if (record->phase == MOTA_ROLLBACK_READY) {
      // Match both the stored rollback copy and the running A before touching
      // internal flash. A remains pinned even if the catalog is subsequently lost.
      ota_slot_catalog_t c;
      const ota_catalog_slot_t *b = &c.slots[1];
      bool valid = source_valid && region_hash_valid(APP_BASE, size, hash, false, UINT32_MAX) &&
          ota_slot_catalog_read(&c) && c.ceiling - PAGE == page &&
          c.slots[0].media == record->media && c.slots[0].offset == record->offset &&
          c.slots[0].size == size && !memcmp(c.slots[0].sha256, hash, 32) &&
          b->size == record->next_size && !memcmp(b->sha256, record->next_hash, 32);
      if (valid) {
        finish_apply(false);
#if defined(MOTA_SD_DUAL_STORE) || defined(MOTA_RAK_SD_STORE)
        g_sd_source = false;
#endif
#if defined(MOTA_QSPI_FLASH)
        g_qspi_source = false;
#endif
        hash = record->next_hash;
        size = b->size;
        valid = rollback_source(b->media, b->offset, size, hash, &source) && slot_vectors(source, size);
      }
      if (!valid || !rollback_phase(page, MOTA_ROLLBACK_INSTALLING)) {
        rollback_phase(page, MOTA_ROLLBACK_FAILED);
        return fail_apply(0xADu);
      }
      completed = MOTA_ROLLBACK_TRIAL;
    }
  }
#endif
  if (!source_valid) {
    // No destructive write is justified. If B is intact, retire the failed
    // trial so a crashing B cannot trigger an endless automatic rollback.
    // The stored A remains selectable if its medium is recovered later.
    if (record->phase == MOTA_ROLLBACK_RUNNING &&
        region_hash_valid(APP_BASE, record->next_size, record->next_hash, false, UINT32_MAX)) {
      rollback_phase(page, MOTA_ROLLBACK_FAILED);
    }
    goto recovery;
  }
#ifdef MOTA_WHOLE_BANKS
  if (!wb_reserve(size, page, APP_APPLY_END)) goto recovery;
#endif
  if (!otah_settings_commit(BANK_INVALID_APP_V, 0, 0)) goto recovery;
#ifdef MOTA_CATALOG_SLOTS
  if (record->magic == MOTA_SETTINGS_SWAP_MAGIC && !slot_swap_settings(page)) goto recovery;
#endif
  bool restored = copy_external_app(source, size, hash);
#ifdef MOTA_CATALOG_SLOTS
  if (!restored && guarded) {
    // An interrupted B copy returns directly to its sealed A rollback. If
    // restoring A fails, preserve its descriptor and offer DFU recovery.
    if (completed == MOTA_ROLLBACK_TRIAL) return finish_apply(true);
    goto recovery;
  }
#endif
  if (!rollback_phase(page, restored ? completed : MOTA_ROLLBACK_FAILED)) goto recovery;
  gpregret2_set(restored ? 0xACu : 0xADu);
  if (restored) {
    uint8_t outcome = completed == MOTA_ROLLBACK_TRIAL ? DFU_TRIAL : rollback_reason ? DFU_ROLLED_BACK : DFU_SAVED;
    dfu_record(DFU_DIAG_MOTA, outcome, outcome == DFU_ROLLED_BACK ? rollback_reason : 0);
  }
  return finish_apply(true);

recovery:
  gpregret_set(DFU_MAGIC_OTA_RESET);
  gpregret2_set(0xADu);
  return finish_apply(true); // Reset once into recovery with the journal preserved on write failure.
}

bool ota_rollback_pending(void) {
#ifdef MOTA_WHOLE_BANKS
  if (wb_pending()) return true;
#endif
  return gpregret_get() == 0 && rollback_page(false) != 0;
}

bool ota_rollback_cancel(void) {
#ifdef MOTA_WHOLE_BANKS
  if (wb_pending()) return false;
#endif
  const uint32_t page = rollback_page(false);
  return !page || rollback_phase(page, rollback_record_at(page)->magic == MOTA_SLOT_TRIAL_MAGIC ?
                                 MOTA_ROLLBACK_FAILED : MOTA_ROLLBACK_DONE);
}

#if defined(MOTA_ROLLBACK_ENABLED)
static bool rollback_trial_capable(uint32_t limit) {
  const uint32_t *image = (const uint32_t *)rollback_pointer(APP_BASE, limit);
  for (uint32_t words = limit / 4u; words >= 2u; --words, ++image) {
    // The little-endian words spell MOTAOKB1.
    if (image[0] == 0x41544f4du && image[1] == 0x31424b4fu) return true;
  }
  return false;
}

#endif

#if defined(MOTA_ROLLBACK_ENABLED) || defined(MOTA_CATALOG_SLOTS)
static bool start_trial_watchdog(void) {
#ifdef MOTA_ROLLBACK_HOST_TEST
  return otah_start_trial_watchdog();
#else
  if (!NRF_WDT->RUNSTATUS) {
    otafix_watchdog_start(60u * 32768u);
  }
  return NRF_WDT->RUNSTATUS != 0;
#endif
}
#endif
#endif

#if defined(MOTA_WHOLE_BANKS) && !defined(MOTA_ROLLBACK_ENABLED)
bool ota_rollback_pending(void) { return wb_pending(); }
bool ota_rollback_cancel(void) { return !wb_pending(); }
#endif

bool ota_delta_check_and_apply(void) {
  if (dfu_power_low()) return false;
#ifdef MOTA_WHOLE_BANKS
#if defined(MOTA_TRACKER_SLOT)
  static const char stage_marker[] __attribute__((used, aligned(4))) = TRACKER_STAGE_CAPABILITY;
  __asm__ volatile("" :: "r"(stage_marker));
#endif
  if (wb_pending()) return wb_apply();
#endif
#if defined(MOTA_ROLLBACK_ENABLED) || defined(MOTA_CATALOG_SLOTS)
#if defined(MOTA_ROLLBACK_ENABLED)
  if (*(const volatile char *)rollback_capability != 'M') return false;
#endif
#ifdef MOTA_CATALOG_SLOTS
  if (*(const volatile char *)slot_capability != 'M') return false;
#endif
  uint32_t page = gpregret_get() == 0 ? rollback_page(false) : 0;
  if (page) {
    if (rollback_record_at(page)->phase != MOTA_ROLLBACK_TRIAL ||
        !rollback_phase(page, MOTA_ROLLBACK_RUNNING) ||
        !start_trial_watchdog()) return rollback_restore(page);
    inherited_watchdog_feed();
    return false;
  }
#endif
#if defined(MOTA_ROLLBACK_ENABLED)
  const bool applied = ota_apply_requested();
  page = rollback_armed_page;
  if (page) {
    if (applied) {
      if (!rollback_phase(page, rollback_trial_capable(rollback_record_at(page)->next_size) ?
                                MOTA_ROLLBACK_TRIAL : MOTA_ROLLBACK_DONE)) {
        gpregret_set(DFU_MAGIC_OTA_RESET);
        gpregret2_set(0xADu);
      }
    }
    return true;
  }
  return applied;
#else
  return ota_apply_requested();
#endif
}
