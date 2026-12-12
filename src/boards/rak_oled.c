// Compact waiting display for the optional WisBlock 128x64 I2C OLED.
#include "boards.h"

#ifdef DFU_RAK_OLED
#include "dfu_wait_labels.h"
#include "oled_twim.h"

static bool probed;
static bool present;
static uint32_t saved_rail_config;
static uint32_t saved_rail_output;

static void release_bus(void) {
  oled_twim_release();
  // Release an inherited input before restoring its latch. An old low latch
  // must not pulse the shared WB_IO2 radio supply low while still an output.
  NRF_P1->PIN_CNF[DISPLAY_VSENSOR_PIN % 32] = saved_rail_config;
  nrf_gpio_pin_write(DISPLAY_VSENSOR_PIN, saved_rail_output);
  present = false;
}

bool board_display_init(void) {
  if (probed) return present;
  probed = true;
  saved_rail_config = NRF_P1->PIN_CNF[DISPLAY_VSENSOR_PIN % 32];
  saved_rail_output = nrf_gpio_pin_out_read(DISPLAY_VSENSOR_PIN);
  nrf_gpio_pin_set(DISPLAY_VSENSOR_PIN);
  nrf_gpio_cfg_output(DISPLAY_VSENSOR_PIN);
  NRFX_DELAY_MS(100);
  oled_twim_init();
  uint8_t off[] = {0, 0xae};
  for (unsigned address = 0x3c; address <= 0x3d; ++address) {
    OLED_BUS->ADDRESS = address;
    if (!oled_twim_transfer(off, sizeof(off), false)) continue;
    // SSD1306 modules usually only acknowledge writes. SH1106 status can
    // identify its alternate DC-DC enable command via the low nibble.
    uint8_t status = 0;
    bool sh1106 = oled_twim_transfer(&status, 1, true) &&
        ((status & 0x0f) == 0 || (status & 0x0f) == 8);
    uint8_t setup[] = {0, 0xd5, 0x80, 0xa8, 63, 0xd3, 0, 0x40,
        sh1106 ? 0xad : 0x8d, sh1106 ? 0x8b : 0x14,
        0xa1, 0xc8, 0xda, 0x12, 0x81, 0x7f, 0xa4, 0xa6};
    // The SH1106 always uses page addressing. Select it on SSD1306 even
    // if the previous application left it in horizontal addressing mode.
    uint8_t page_mode[] = {0, 0x20, 2};
    if (oled_twim_transfer(setup, sizeof(setup), false) &&
        (sh1106 || oled_twim_transfer(page_mode, sizeof(page_mode), false))) {
      present = true;
      return true;
    }
    break;
  }
  release_bus();
  return false;
}

void board_display_backlight(bool on) {
  uint8_t command[] = {0, on ? 0xaf : 0xae};
  if (present && !oled_twim_transfer(command, sizeof(command), false)) release_bus();
}

void board_display_status(const uint8_t *columns) {
  if (present && !oled_status(4, columns)) {
    release_bus();
  }
}

void board_display_progress(unsigned percent) {
  if (present && !oled_progress(5, percent)) {
    release_bus();
  }
}

static void draw_wait(bool ble) {
  if (!present) return;
  // Fill all 132 controller columns to clear an SH1106's hidden margins.
  // The outer columns wrap to blank pixels on a 128-column SSD1306.
  uint8_t pixels[1 + 132] = {0x40};
  for (unsigned page = 0; page < 8; ++page) {
    uint8_t position[] = {0, 0xb0 + page, 0, 0x10};
    if (page == 3) memcpy(pixels + 1 + 45, dfu_wait_labels[ble], sizeof(dfu_wait_labels[ble]));
    if (page == 4) memset(pixels + 1 + 45, 0, sizeof(dfu_wait_labels[ble]));
    if (!oled_twim_transfer(position, sizeof(position), false) || !oled_twim_transfer(pixels, sizeof(pixels), false)) {
      release_bus();
      return;
    }
  }
  board_display_backlight(true);
}

void screen_draw_drag(void) { draw_wait(false); }
void screen_draw_ble(void) { draw_wait(true); }

void board_display_teardown(void) {
  board_display_backlight(false);
  if (present) release_bus();
}
#endif
