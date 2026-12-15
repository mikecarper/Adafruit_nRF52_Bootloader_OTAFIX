#pragma once

#include <stdbool.h>

// POF monitors the MCU supply, independent of board-specific battery dividers.
// A low rail latches for this boot. Recovery and read-only diagnostics stay up.
#if defined(NRF52840_XXAA) && !defined(OTA_DELTA_HOST_TEST)
bool dfu_power_low(void);
#else
static inline bool dfu_power_low(void) { return false; }
#endif
