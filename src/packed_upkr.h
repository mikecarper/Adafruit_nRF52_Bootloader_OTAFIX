#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef MOTA_GP37_LOCAL_PACK
void packed_boot_restore_thumb_calls(uint16_t *code, unsigned halfwords, bool encode);
#endif

// Decode a single build-time Upkr byte stream with two parity contexts.
bool packed_boot_upkr(uint8_t *output, unsigned size, const uint8_t *input, unsigned stored);
