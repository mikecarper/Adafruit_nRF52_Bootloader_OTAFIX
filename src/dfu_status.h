#pragma once

#include <stdint.h>

// One 20-character, 6x8 monochrome row on the 128-pixel OLED panels.
#define DFU_STATUS_COLUMNS 120

extern uint8_t dfu_usb_countdown;
const char *dfu_mode_hint(void);

// Display and LED hints only. None of these states select a boot path.
typedef enum {
  DFU_UI_IDLE,
  DFU_UI_CONNECTED,
  DFU_UI_TIMEOUT,
  DFU_UI_FAILED,
  DFU_UI_LINK_LOST,
  DFU_UI_BLE_ERROR,
  DFU_UI_SPACE,
  DFU_UI_INTEGRITY,
  DFU_UI_STALLED,
  DFU_UI_ERASE,
  DFU_UI_WRITE,
  DFU_UI_VERIFY,
  DFU_UI_RESTART,
  DFU_UI_SAVED,
} dfu_ui_state_t;

// Requests D0 and D1 never acquire a transfer. D1 returns the last
// interruption separately from the currently active transport counters.
enum { DFU_DIAG_NONE, DFU_DIAG_BLE, DFU_DIAG_SECURE, DFU_DIAG_LEGACY, DFU_DIAG_USB, DFU_DIAG_MOTA };
typedef struct {
  uint32_t received;
  uint32_t total;
  uint8_t  transport;
  uint8_t  phase;
} dfu_diagnostic_t;
extern dfu_diagnostic_t dfu_current, dfu_previous;

void board_dfu_status(dfu_ui_state_t state);
dfu_ui_state_t board_dfu_last_error(void);
void board_dfu_retry(dfu_ui_state_t reason);
void board_dfu_progress(uint32_t written, uint32_t total);
