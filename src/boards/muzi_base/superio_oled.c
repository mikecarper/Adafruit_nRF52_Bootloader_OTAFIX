// Muzi Works SuperIO uses a 128x128 SH1107. The logic supply is separate
// from the switched 12 V panel supply, so identify the controller first.
#include "boards.h"

#ifdef DFU_MUZI_SH1107
#include "dfu_wait_labels.h"
#include "oled_twim.h"

static bool probed;
static bool present;
static uint32_t saved_boost_config;
static uint32_t saved_boost_output;

void board_display_teardown(void) {
  if (!present) return;
  uint8_t off[] = {0, 0xae};
  (void)oled_twim_transfer(off, sizeof(off), false);
  oled_twim_release();
  NRF_P0->PIN_CNF[DISPLAY_PIN_BOOST] = saved_boost_config;
  nrf_gpio_pin_write(DISPLAY_PIN_BOOST, saved_boost_output);
  present = false;
}

bool board_display_init(void) {
  if (probed) return present;
  probed = true;
  oled_twim_init();
  OLED_BUS->ADDRESS = 0x3c;
  // Select command/status access after a possible application data write.
  // SH1107 status bits 5:0 identify it as 0x07; bit 7 means busy.
  uint8_t control = 0, status = 0;
  if (!oled_twim_transfer(&control, 1, false) || !oled_twim_transfer(&status, 1, true) ||
      (status & 0xbf) != 0x07) {
    oled_twim_release();
    return false;
  }

  // External VCC, page addressing, 128 rows and the SuperIO's 180-degree
  // mounting. Configure the logic with the display off before raising VCC.
  uint8_t setup[] = {0, 0xae, 0xd5, 0x51, 0x20, 0x81, 120, 0xad, 0x8a,
                     0xa1, 0xc8, 0xdc, 0, 0xd3, 0, 0xd9, 0x22, 0xdb, 0x35,
                     0xa8, 127, 0xa4, 0xa6};
  if (!oled_twim_transfer(setup, sizeof(setup), false)) {
    oled_twim_release();
    return false;
  }
  saved_boost_config = NRF_P0->PIN_CNF[DISPLAY_PIN_BOOST];
  saved_boost_output = nrf_gpio_pin_out_read(DISPLAY_PIN_BOOST);
  nrf_gpio_pin_set(DISPLAY_PIN_BOOST);
  nrf_gpio_cfg_output(DISPLAY_PIN_BOOST);
  NRFX_DELAY_MS(250);
  present = true;
  return true;
}

void board_display_status(const uint8_t *columns) {
  if (present && !oled_status(9, columns)) {
    board_display_teardown();
  }
}

void board_display_progress(unsigned percent) {
  if (present && !oled_progress(10, percent)) {
    board_display_teardown();
  }
}

static void draw_wait(bool ble) {
  if (!present) return;
  uint8_t pixels[1 + 128] = {0x40};
  for (unsigned page = 0; page < 16; ++page) {
    uint8_t position[] = {0, 0xb0 + page, 0, 0x10};
    uint8_t *text = pixels + 1 + (128 - sizeof(dfu_wait_labels[0])) / 2;
    if (page == 7) memcpy(text, dfu_wait_labels[ble], sizeof(dfu_wait_labels[0]));
    if (page == 8) memset(text, 0, sizeof(dfu_wait_labels[0]));
    if (!oled_twim_transfer(position, sizeof(position), false) ||
        !oled_twim_transfer(pixels, sizeof(pixels), false)) {
      board_display_teardown();
      return;
    }
  }
  uint8_t on[] = {0, 0xaf};
  if (!oled_twim_transfer(on, sizeof(on), false)) board_display_teardown();
}

void screen_draw_drag(void) { draw_wait(false); }
void screen_draw_ble(void) { draw_wait(true); }
#endif
