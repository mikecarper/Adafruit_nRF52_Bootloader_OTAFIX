#pragma once
#include <stdbool.h>
#include <stdint.h>
bool bootloader_app_is_valid(void);
uint32_t bootloader_app_size(uint32_t recorded_size);
uint32_t bootloader_app_write_limit(uint32_t app_base);
bool bootloader_flash_is_erased(uint32_t start, uint32_t end);
