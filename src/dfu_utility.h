#pragma once

#include <stdbool.h>
#include "crc32.h"

// A factory erase / format ZIP is an executable, but never a recovery app.
// These are payloads, not ZIP checksums. Match only known sizes and the full
// IEEE CRC32 of the image, in addition to normal DFU validation. This filter
// can only restrict startup, never authorize a write or validate firmware.
static inline bool dfu_is_utility(uint8_t const *image, uint32_t size) {
  switch (size) {
    case 59744: { // MeshCore FLASH_ERASE, S140 v6 and v7
      uint32_t const crc = otafix_crc32_update(0, image, size);
      return crc == 0x835a3c32 || crc == 0x8a988ee1;
    }
    case 66032: return otafix_crc32_update(0, image, size) == 0xf70d1559; // ThinkNode M1
    case 66064: return otafix_crc32_update(0, image, size) == 0x701daa3b; // T-Echo
    case 65920: return otafix_crc32_update(0, image, size) == 0x19fc786a; // Wio Tracker L1
    case 72448: return otafix_crc32_update(0, image, size) == 0xb83e94c9; // XIAO
    case 70520: return otafix_crc32_update(0, image, size) == 0x882f1bcc; // Nano G2 Ultra
    default: return false;
  }
}
