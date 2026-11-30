// Compact waiting display for the optional WisBlock 128x64 I2C OLED.
#include "boards.h"

#ifdef DFU_RAK_OLED
#include "dfu_wait_labels.h"
#include "nrf_twim.h"

#define OLED_BUS NRF_TWIM0

static bool probed;
static bool present;
static uint32_t saved_rail_config;
static uint32_t saved_rail_output;

// A 133-byte page takes about 3 ms at 400 kHz. A missing panel or stuck
// clock must never hold up USB or BLE, including when SysTick is stopped.
static bool wait_for_stop(void) {
  for (unsigned guard = 200000; guard; --guard) {
    if (OLED_BUS->EVENTS_ERROR) return false;
    if (OLED_BUS->EVENTS_STOPPED) return true;
  }
  return false;
}

static bool transfer(uint8_t *data, unsigned size, bool read) {
  OLED_BUS->EVENTS_ERROR = 0;
  OLED_BUS->EVENTS_STOPPED = 0;
  OLED_BUS->ERRORSRC = OLED_BUS->ERRORSRC;
  if (read) {
    nrf_twim_rx_buffer_set(OLED_BUS, data, size);
    OLED_BUS->SHORTS = TWIM_SHORTS_LASTRX_STOP_Msk;
    OLED_BUS->TASKS_STARTRX = 1;
  } else {
    nrf_twim_tx_buffer_set(OLED_BUS, data, size);
    OLED_BUS->SHORTS = TWIM_SHORTS_LASTTX_STOP_Msk;
    OLED_BUS->TASKS_STARTTX = 1;
  }
  if (wait_for_stop()) return true;
  OLED_BUS->EVENTS_ERROR = 0;
  OLED_BUS->TASKS_RESUME = 1;
  OLED_BUS->TASKS_STOP = 1;
  (void)wait_for_stop();
  return false;
}

static void release_bus(void) {
  // TWIM0 shares registers with the application's SPIM0/TWIS0 drivers.
  nrf_twim_disable(OLED_BUS);
  OLED_BUS->SHORTS = 0;
  OLED_BUS->EVENTS_ERROR = 0;
  OLED_BUS->EVENTS_STOPPED = 0;
  OLED_BUS->EVENTS_LASTRX = 0;
  OLED_BUS->EVENTS_LASTTX = 0;
  OLED_BUS->EVENTS_RXSTARTED = 0;
  OLED_BUS->EVENTS_TXSTARTED = 0;
  OLED_BUS->ERRORSRC = OLED_BUS->ERRORSRC;
  nrf_twim_rx_buffer_set(OLED_BUS, NULL, 0);
  nrf_twim_tx_buffer_set(OLED_BUS, NULL, 0);
  nrf_twim_pins_set(OLED_BUS, UINT32_MAX, UINT32_MAX);
  nrf_gpio_cfg_default(DISPLAY_PIN_SCL);
  nrf_gpio_cfg_default(DISPLAY_PIN_SDA);
  nrf_gpio_pin_write(DISPLAY_VSENSOR_PIN, saved_rail_output);
  NRF_P1->PIN_CNF[DISPLAY_VSENSOR_PIN % 32] = saved_rail_config;
  present = false;
}

void board_display_init(void) {
  if (probed) return;
  probed = true;
  saved_rail_config = NRF_P1->PIN_CNF[DISPLAY_VSENSOR_PIN % 32];
  saved_rail_output = nrf_gpio_pin_out_read(DISPLAY_VSENSOR_PIN);
  nrf_gpio_pin_set(DISPLAY_VSENSOR_PIN);
  nrf_gpio_cfg_output(DISPLAY_VSENSOR_PIN);
  NRFX_DELAY_MS(100);
  nrf_gpio_cfg(DISPLAY_PIN_SDA, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_CONNECT,
      NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_S0D1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(DISPLAY_PIN_SCL, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_CONNECT,
      NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_S0D1, NRF_GPIO_PIN_NOSENSE);
  nrf_twim_pins_set(OLED_BUS, DISPLAY_PIN_SCL, DISPLAY_PIN_SDA);
  nrf_twim_frequency_set(OLED_BUS, NRF_TWIM_FREQ_400K);
  nrf_twim_enable(OLED_BUS);
  uint8_t off[] = {0, 0xae};
  for (unsigned address = 0x3c; address <= 0x3d; ++address) {
    OLED_BUS->ADDRESS = address;
    if (!transfer(off, sizeof(off), false)) continue;
    // SSD1306 modules usually only acknowledge writes. SH1106 status can
    // identify its alternate DC-DC enable command via the low nibble.
    uint8_t status = 0;
    bool sh1106 = transfer(&status, 1, true) &&
        ((status & 0x0f) == 0 || (status & 0x0f) == 8);
    uint8_t setup[] = {0, 0xd5, 0x80, 0xa8, 63, 0xd3, 0, 0x40,
        sh1106 ? 0xad : 0x8d, sh1106 ? 0x8b : 0x14,
        0xa1, 0xc8, 0xda, 0x12, 0x81, 0x7f, 0xa4, 0xa6};
    // The SH1106 always uses page addressing. Select it on SSD1306 even
    // if the previous application left it in horizontal addressing mode.
    uint8_t page_mode[] = {0, 0x20, 2};
    if (transfer(setup, sizeof(setup), false) &&
        (sh1106 || transfer(page_mode, sizeof(page_mode), false))) {
      present = true;
      return;
    }
    break;
  }
  release_bus();
}

void board_display_backlight(bool on) {
  uint8_t command[] = {0, on ? 0xaf : 0xae};
  if (present && !transfer(command, sizeof(command), false)) release_bus();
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
    if (!transfer(position, sizeof(position), false) || !transfer(pixels, sizeof(pixels), false)) {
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
