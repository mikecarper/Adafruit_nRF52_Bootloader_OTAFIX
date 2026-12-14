#pragma once

#include <stdint.h>

// One 20-character, 6x8 monochrome row on TFT and OLED panels.
#define DFU_STATUS_COLUMNS 120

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

void board_dfu_status(dfu_ui_state_t state);
dfu_ui_state_t board_dfu_last_error(void);
void board_dfu_retry(dfu_ui_state_t reason);
void board_dfu_progress(uint32_t written, uint32_t total);
