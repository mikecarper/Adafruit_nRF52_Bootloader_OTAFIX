#pragma once

#include <stdbool.h>

// The composite USB device exposes a serial port and a UF2 drive together.
bool dfu_serial_write_active(void);
bool uf2_file_write_active(void);

enum { UF2_WRITE_CONFLICT = -2, UF2_WRITE_TOO_LARGE = -3 };
