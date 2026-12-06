#pragma once
#include <stdint.h>

typedef struct {
  uint32_t bank_0;
  uint16_t format_version;
  uint32_t bank_0_size;
} bootloader_settings_t;
#define BANK_VALID_APP 1
#define BOOTLOADER_SETTINGS_FORMAT_VERSION 1U

void bootloader_util_settings_get(const bootloader_settings_t** settings);
