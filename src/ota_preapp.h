// SWD-only split profile. A linker/board contract, never a scan for blank flash.
#ifndef OTA_PREAPP_H_
#define OTA_PREAPP_H_

#include <stdint.h>

#if defined(MOTA_PREAPP_PAGES)
  #if MOTA_PREAPP_PAGES != 16 || MOTA_RAM_ARENA_SIZE != 65536 || !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_FLASH) || defined(MOTA_SD_CARD) || defined(DUALBANK_FW)
    #error "MOTAGP16 requires the internal single-bank 64 KiB hybrid profile"
  #endif
  #if !defined(OTA_DELTA_HOST_TEST) && (!defined(NRF52840_XXAA) || MOTA_APP_BASE != 0x26000)
    #error "MOTAGP16 requires an nRF52840 application at 0x26000"
  #endif
  #define MOTA_PREAPP_START 0x16000u
  #if defined(MOTA_RESIDENT_BRIDGE)
    #include <stdbool.h>
bool ota_resident_has_s140(void);
bool ota_resident_probe_active(void);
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
