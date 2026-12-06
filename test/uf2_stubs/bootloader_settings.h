#pragma once
#include <stdint.h>

typedef struct {
  uint32_t bank_0;
  uint32_t bank_0_size;
} bootloader_settings_t;
#define BANK_VALID_APP 1

void bootloader_util_settings_get(const bootloader_settings_t** settings);
