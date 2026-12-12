// Exercise the production OLED driver with a missing, present or failing panel.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "dfu_status.h"
#include "board.h"

#define BOARDS_H
#define NRF_TWIM_H__
static struct { unsigned PIN_CNF[32]; } gpio;
#define NRF_P1 (&gpio)
static struct {
  unsigned ADDRESS, EVENTS_ERROR, EVENTS_STOPPED, ERRORSRC, SHORTS, TASKS_STARTRX,
      TASKS_STARTTX, TASKS_RESUME, TASKS_STOP, EVENTS_LASTRX, EVENTS_LASTTX,
      EVENTS_RXSTARTED, EVENTS_TXSTARTED;
} twim;
#define NRF_TWIM0 (&twim)
#define TWIM_SHORTS_LASTRX_STOP_Msk 1
#define TWIM_SHORTS_LASTTX_STOP_Msk 2
#define NRFX_DELAY_MS(ms) ((void)(ms))
#define nrf_gpio_cfg(...) ((void)0)
#define nrf_gpio_cfg_default(pin) assert((pin) == 13 || (pin) == 14)
#define nrf_twim_frequency_set(...) ((void)0)
static bool enabled, rail_latch;
static bool expect_rail_high;
static unsigned status_rows;
static unsigned panel_address, pages, bars;
#define nrf_twim_enable(bus) (enabled = true)
#define nrf_twim_disable(bus) (enabled = false)
#define nrf_twim_pins_set(bus, scl, sda) \
  assert(((scl) == 14 && (sda) == 13) || ((scl) == UINT32_MAX && (sda) == UINT32_MAX))

static void nrf_gpio_pin_write(unsigned pin, bool high) {
  assert(pin == 34);
  // An inherited pull-up may hold the rail high with a low output latch.
  assert(!expect_rail_high || high || !(gpio.PIN_CNF[2] & 1));
  rail_latch = high;
}
#define nrf_gpio_pin_set(pin) nrf_gpio_pin_write(pin, true)
#define nrf_gpio_pin_out_read(pin) (rail_latch)
static void nrf_gpio_cfg_output(unsigned pin) {
  assert(pin == 34 && rail_latch);
  gpio.PIN_CNF[2] = 1;
}

static void reply(void) {
  assert(enabled && rail_latch);
  twim.EVENTS_STOPPED = twim.ADDRESS == panel_address;
  twim.EVENTS_ERROR = !twim.EVENTS_STOPPED;
}
#define nrf_twim_rx_buffer_set(bus, buf, len) rx_reply(buf, len)
static void rx_reply(uint8_t *buf, unsigned len) {
  if (!len) return;
  assert(len == 1);
  *buf = 8;  // SH1106 status
  reply();
  if (panel_address == 0x3c) twim.EVENTS_ERROR = 1; // Write-only SSD1306
}
#define nrf_twim_tx_buffer_set(bus, buf, len) tx_reply(buf, len)
static void tx_reply(const uint8_t *buf, unsigned len) {
  if (!len) return;
  if (len == 133 && buf[0] == 0x40) ++pages;
  if (len == DFU_STATUS_COLUMNS + 1) {
    assert(buf[0] == 0x40 && buf[1] == 0x83 && buf[DFU_STATUS_COLUMNS] == 0x4f);
    ++status_rows;
  }
  if (len == 101) {
    assert(buf[0] == 0x40);
    for (unsigned x = 0; x < 100; ++x) assert(buf[1 + x] == (x < 37 ? 0xff : 0x81));
    ++bars;
  }
  reply();
}

#include "boards/rak_oled.c"

int main(void) {
  for (unsigned mode = 0; mode < 4; ++mode) {
    for (unsigned initial = 0; initial < 3; ++initial) {
      // Pull-up input with stale low latch, output high, and output low.
      unsigned config = initial == 0 ? 12 : 1;
      bool latch = initial == 1;
      gpio.PIN_CNF[2] = config;
      rail_latch = latch;
      expect_rail_high = initial < 2;
      probed = present = false;
      pages = 0;
      panel_address = mode == 0 ? 0 : (mode == 2 ? 0x3d : 0x3c);
      assert(board_display_init() == (mode != 0));
      if (mode == 3) panel_address = 0; // Failure during the wait screen
      screen_draw_drag();
      uint8_t text[DFU_STATUS_COLUMNS] = {0x83};
      text[DFU_STATUS_COLUMNS - 1] = 0x4f;
      status_rows = 0;
      board_display_status(text);
      assert(status_rows == (unsigned)(mode == 1 || mode == 2));
      bars = 0;
      board_display_progress(37);
      if (mode == 1 || mode == 2) {
        assert(pages == 8 && bars == 1);
        panel_address = 0;
        board_display_progress(80);
        assert(!present && !enabled);
      } else {
        assert(bars == 0);
      }
      if (mode == 0 || mode == 3) assert(!enabled && !board_display_init());
      board_display_teardown();
      assert(!enabled && gpio.PIN_CNF[2] == config && rail_latch == latch);
    }
  }
  return 0;
}
