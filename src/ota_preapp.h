// SWD-only split profile. A linker/board contract, never a scan for blank flash.
#ifndef OTA_PREAPP_H_
#define OTA_PREAPP_H_

#include <stdint.h>

#if defined(MOTA_PREAPP_PAGES)
  #if MOTA_RAM_ARENA_SIZE != 65536 || !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_FLASH) || defined(MOTA_SD_CARD) || defined(DUALBANK_FW)
    #error "Split loader requires the internal single-bank 64 KiB hybrid profile"
  #endif
  #if !defined(OTA_DELTA_HOST_TEST) && (!defined(NRF52840_XXAA) || MOTA_APP_BASE != 0x26000)
    #error "Split loader requires an nRF52840 application at 0x26000"
  #endif
  #if MOTA_PREAPP_PAGES == 37 && defined(MOTA_RESIDENT_BRIDGE)
    #include <stdbool.h>
    #define MOTA_PREAPP_START  0x01000u
    #define MOTA_GP37 1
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
  #define MOTA_PREAPP_END   0x26000u
  #if MOTA_PREAPP_START + MOTA_PREAPP_PAGES * 4096 != MOTA_PREAPP_END
    #error "Invalid pre-application reservation"
  #endif

// Fail closed even if a partial erase left only one S140 identification word.
static inline int mota_preapp_layout_safe(uint32_t magic, uint32_t size) {
  return magic != 0x51B1E5DBu && size != 0x26000u && size != 0x27000u;
}
#endif
#endif
