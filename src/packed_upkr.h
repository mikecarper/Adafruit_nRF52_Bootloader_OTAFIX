#pragma once

#include <stdbool.h>
#include <stdint.h>

// Decode a single build-time Upkr byte stream with two parity contexts.
bool packed_boot_upkr(uint8_t *output, unsigned size, const uint8_t *input, unsigned stored);
