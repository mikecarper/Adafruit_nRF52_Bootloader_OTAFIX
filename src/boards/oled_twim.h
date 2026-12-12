#ifndef OTAFIX_OLED_TWIM_H
#define OTAFIX_OLED_TWIM_H

#include "nrf_twim.h"

#define OLED_BUS NRF_TWIM0

static void oled_twim_init(void) {
  nrf_gpio_cfg(DISPLAY_PIN_SDA, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_CONNECT,
      NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_S0D1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(DISPLAY_PIN_SCL, NRF_GPIO_PIN_DIR_INPUT, NRF_GPIO_PIN_INPUT_CONNECT,
      NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_S0D1, NRF_GPIO_PIN_NOSENSE);
  nrf_twim_pins_set(OLED_BUS, DISPLAY_PIN_SCL, DISPLAY_PIN_SDA);
  nrf_twim_frequency_set(OLED_BUS, NRF_TWIM_FREQ_400K);
  nrf_twim_enable(OLED_BUS);
}

// A 133-byte page takes about 3 ms at 400 kHz. A missing panel or stuck
// clock must never hold up USB or BLE, including when SysTick is stopped.
static bool wait_for_stop(void) {
  for (unsigned guard = 200000; guard; --guard) {
    if (OLED_BUS->EVENTS_ERROR) return false;
    if (OLED_BUS->EVENTS_STOPPED) return true;
  }
  return false;
}

static bool oled_twim_transfer(uint8_t *data, unsigned size, bool read) {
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

static bool oled_status(unsigned page, const uint8_t *columns) {
  uint8_t position[] = {0, 0xb0 + page, 4, 0x10, 0xaf};
  uint8_t pixels[1 + DFU_STATUS_COLUMNS];
  pixels[0] = 0x40;
  memcpy(pixels + 1, columns, DFU_STATUS_COLUMNS);
  return oled_twim_transfer(position, sizeof(position), false) &&
         oled_twim_transfer(pixels, sizeof(pixels), false);
}

// Update one page below the label and wake a panel blanked on connection.
static bool oled_progress(unsigned page, unsigned percent) {
  uint8_t position[] = {0, 0xb0 + page, 14, 0x10, 0xaf};
  uint8_t pixels[101];
  pixels[0] = 0x40;
  memset(pixels + 1, 0xff, percent);
  memset(pixels + 1 + percent, 0x81, 100 - percent);
  return oled_twim_transfer(position, sizeof(position), false) &&
         oled_twim_transfer(pixels, sizeof(pixels), false);
}

static void oled_twim_release(void) {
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
}
#endif
