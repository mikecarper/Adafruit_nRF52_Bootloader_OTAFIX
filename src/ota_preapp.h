// Pre-application storage. A linker/board contract, never a scan for blank flash.
#ifndef OTA_PREAPP_H_
#define OTA_PREAPP_H_

#include <stdint.h>

#if defined(MOTA_STANDARD_PACK) && MOTA_SOFTDEVICE_FWID == 0x0123
  #define MOTA_PREAPP_END 0x27000u
  #define MOTA_RESIDENT_PAGES 38
#else
  #define MOTA_PREAPP_END 0x26000u
  #define MOTA_RESIDENT_PAGES 37
#endif

#if defined(MOTA_GP37_FIELD) && (MOTA_PREAPP_PAGES != MOTA_RESIDENT_PAGES || !defined(MOTA_RESIDENT_BRIDGE) || \
    (!defined(MOTA_RESIDENT_ZEPHYR_SHA) && !defined(MOTA_GP37_LOCAL_PACK)))
  #error "Field installation requires the paired GP37 SD03 profile or a local compression profile"
#endif

#if defined(MOTA_GP37_RETAIN_LOW_RAM)
  #if !defined(MOTA_GP37_FIELD) || !defined(MOTA_GP37_RECOVERY) || MOTA_PREAPP_PAGES != MOTA_RESIDENT_PAGES
    #error "Low RAM staging requires a paired GP37 recovery build"
  #endif
  #define GP37_LOW_RAM_PAGES 5u
  #define GP37_LOW_RAM_START 0x20001000u
#else
  #define GP37_LOW_RAM_PAGES 0u
#endif
#if defined(MOTA_PREAPP_PAGES)
  // Keep the released storage backends for ordinary updates. Only the
  // fixed internal layout can supply the additional GP37 pages.
  #if defined(MOTA_STANDARD_PACK)
    #if MOTA_RAM_ARENA_SIZE != 65536 || defined(DUALBANK_FW) || \
        (!defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && !defined(MOTA_QSPI_BOOTLOADER_UPDATE))
      #error "SD06 requires single-bank hybrid staging"
    #endif
  #else
  #if defined(MOTA_GP37_FIELD) && MOTA_RESIDENT_BUILD_BOARD == 0x5A000210
    #if !defined(MOTA_SD_CARD) || !defined(MOTA_SD_DUAL_STORE) || !defined(MOTA_SD_BOOTLOADER_UPDATE)
      #error "MeshTower GP37 requires the combined microSD and internal profile"
    #endif
  #elif defined(MOTA_SD_CARD)
    #error "Only the MeshTower field profile supports microSD"
  #endif
  #if MOTA_RAM_ARENA_SIZE != 65536 || !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || \
    (defined(MOTA_QSPI_FLASH) && !(defined(MOTA_GP37_FIELD) && defined(MOTA_RAK_AUTO_STORE) && \
      MOTA_RESIDENT_BUILD_BOARD == 0x5A340110)) || defined(DUALBANK_FW)
    #error "Split loader requires the internal single-bank 64 KiB hybrid profile"
  #endif
  #endif
  #if !defined(OTA_DELTA_HOST_TEST) && (!defined(NRF52840_XXAA) || MOTA_APP_BASE != MOTA_PREAPP_END)
    #error "Split loader requires a matching nRF52840 application base"
  #endif
  #if MOTA_PREAPP_PAGES == MOTA_RESIDENT_PAGES && defined(MOTA_RESIDENT_BRIDGE)
    #include <stdbool.h>
    #define MOTA_PREAPP_START  0x01000u
    #define MOTA_GP37 1
    #if defined(MOTA_GP37_LOCAL_PACK)
      #if !defined(MOTA_GP37_FIELD) || !defined(MOTA_GP37_RECOVERY) || defined(MOTA_RESIDENT_ZEPHYR_SHA) || \
          (!defined(MOTA_STANDARD_PACK) && MOTA_RESIDENT_BOARD != 0x5A340110 && MOTA_RESIDENT_BOARD != 0x5A009610)
        #error "Local S140 compression requires its own RAK3401 or T096 field pair"
      #endif
      #define GP37_PACK_FREE_PAGES 12u
      #if defined(MOTA_STANDARD_PACK)
        #define GP37_PACK_VERSION '6'
      #elif defined(MOTA_GP37_RETAIN_LOW_RAM)
        #define GP37_PACK_VERSION '5'
      #else
        #define GP37_PACK_VERSION '4'
      #endif
      #define GP37_PACK_SPILL_PAGES (GP37_LOW_RAM_PAGES + GP37_PACK_FREE_PAGES)
      #if MOTA_PREAPP_PAGES == 38
        #define MOTA_PACKED_S140_SHA { \
          0x9f,0x28,0x05,0x63,0xfe,0x69,0xc1,0x3b,0x3e,0xb2,0x4d,0xbc,0x21,0x33,0x56,0x86, \
          0x0d,0x81,0xd8,0x25,0x9d,0xff,0x4f,0x23,0x08,0x15,0x11,0xea,0xe2,0x71,0x51,0xf1 }
      #else
      #define MOTA_PACKED_S140_SHA {0xb9,0xf1,0x67,0x21,0x2a,0xf5,0xe7,0xf2,0x12,0x6e,0x9f,0x7c,0x6e,0xdf,0x44,0x11,0x93,0x06,0x26,0x1b,0x89,0x72,0xc5,0x99,0x7a,0x75,0x15,0xd5,0xab,0x6a,0x46,0x34}
      #endif
static inline bool ota_resident_probe_active(void) { return false; }
    #endif
    #if defined(MOTA_RESIDENT_ZEPHYR_SHA) != defined(MOTA_RESIDENT_ZEPHYR_FILE_SHA)
      #error "GP37 requires both Zephyr pins or neither"
    #endif
    #if defined(MOTA_RESIDENT_ZEPHYR_SHA)
      #define MOTA_GP37_ZEPHYR 1
      #define MOTA_HAS_ZEPHYR 1
bool ota_resident_has_zephyr(void);
bool ota_resident_probe_active(void);
    #endif
bool ota_resident_has_s140(void);
bool ota_resident_ble_allowed(bool explicit_ble);
    #if defined(MOTA_GP37_FIELD)
bool ota_resident_paired(void);
    #if defined(MOTA_GP37_RECOVERY)
      // GPREGRET. Never interpret a retained dispatch marker as a request.
      #ifdef MOTA_STANDARD_PACK
bool ota_resident_pack_disposable(uint32_t recorded_size);
        #define GP37_FULL_ACTIVE     0x62u
        #define GP37_FULL_REQUEST    0x63u
      #endif
      #define GP37_RELEASE_REQUEST 0x64u
      #define GP37_LOAN_ACTIVE     0x65u
      #define GP37_SD_ACTIVE       0x66u
      #define GP37_LOAN_REQUEST    0x67u
uint32_t ota_resident_dispatch(void);
    #endif
    #endif
  #elif MOTA_PREAPP_PAGES == 24 && defined(MOTA_RESIDENT_BRIDGE)
    #include <stdbool.h>
    #define MOTA_PREAPP_START  0x0E000u
    #define MOTA_HAS_ZEPHYR 1
bool ota_resident_has_s140(void);
bool ota_resident_probe_active(void);
  #elif MOTA_PREAPP_PAGES == 16 && !defined(MOTA_RESIDENT_BRIDGE)
    #define MOTA_PREAPP_START  0x16000u
  #else
    #error "Only standalone GP16 and pinned GP24 or GP37 layouts are supported"
  #endif
  #if MOTA_PREAPP_START + MOTA_PREAPP_PAGES * 4096 != MOTA_PREAPP_END
    #error "Invalid pre-application reservation"
  #endif

// Fail closed even if a partial erase left only one S140 identification word.
static inline int mota_preapp_layout_safe(uint32_t magic, uint32_t size) {
  return magic != 0x51B1E5DBu && size != 0x26000u && size != 0x27000u;
}
#endif
#endif
