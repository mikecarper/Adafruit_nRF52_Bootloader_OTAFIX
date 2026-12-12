// Exercise the production SH1107 probe and renderer with a mocked I2C bus.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define BOARDS_H
#define OTAFIX_OLED_TWIM_H
#define PINNUM(port, pin) ((port) * 32 + (pin))
#include "boards/muzi_base/board.h"

static struct { unsigned PIN_CNF[32]; } gpio;
#define NRF_P0 (&gpio)
static struct { unsigned ADDRESS; } bus;
#define OLED_BUS (&bus)
static bool enabled, latch, identified, fail_data;
static unsigned delay_ms, transfers, pages, panel_status, page;
static uint8_t pixels[16][128];
#define NRFX_DELAY_MS(ms) (delay_ms += (ms))
static void oled_twim_init(void) { enabled = true; }
static void oled_twim_release(void) { enabled = false; }
static void nrf_gpio_pin_set(unsigned pin) {
  assert(pin == 23 && identified);
  latch = true;
}
static unsigned nrf_gpio_pin_out_read(unsigned pin) { assert(pin == 23); return latch; }
static void nrf_gpio_cfg_output(unsigned pin) { assert(pin == 23 && latch); gpio.PIN_CNF[pin] = 1; }
static void nrf_gpio_pin_write(unsigned pin, bool high) { assert(pin == 23); latch = high; }

static bool oled_twim_transfer(uint8_t *data, unsigned len, bool read) {
  assert(enabled && bus.ADDRESS == 0x3c);
  ++transfers;
  if (panel_status > 255) return false;
  if (read) {
    assert(len == 1 && transfers == 2);
    *data = panel_status;
  } else if (len > 2 && data[0] == 0 && data[1] == 0xae) {
    assert((panel_status & 0xbf) == 7);
    identified = true;
  } else if (len == 4) {
    assert(identified && data[1] >= 0xb0 && data[1] <= 0xbf);
    page = data[1] - 0xb0;
  } else if (len == 129) {
    assert(identified && data[0] == 0x40);
    if (fail_data) return false;
    memcpy(pixels[page], data + 1, 128);
    ++pages;
  }
  return true;
}

static bool oled_status(unsigned row, const uint8_t *columns) {
  assert(enabled && row == 9 && columns[0] == 0x81);
  return !fail_data;
}

static bool oled_progress(unsigned row, unsigned percent) {
  assert(enabled && row == 10 && percent == 50);
  return !fail_data;
}

#include "boards/muzi_base/superio_oled.c"

int main(void) {
  const unsigned absent[] = {256, 0, 0xff, 0x87};
  for (unsigned i = 0; i < sizeof(absent) / sizeof(absent[0]); ++i) {
    probed = false;
    transfers = 0;
    panel_status = absent[i];
    assert(!board_display_init() && !enabled && !identified && !latch && !delay_ms);
    unsigned first = transfers;
    assert(!board_display_init());
    screen_draw_drag();
    board_display_teardown();
    assert(transfers == first);
  }
  for (unsigned active = 0; active < 2; ++active) {
    probed = false;
    transfers = pages = delay_ms = 0;
    identified = fail_data = false;
    panel_status = active ? 0x07 : 0x47;
    gpio.PIN_CNF[23] = active ? 1 : 0;
    latch = active;
    assert(board_display_init() && enabled && latch && delay_ms == 250);
    unsigned first = transfers;
    assert(board_display_init() && transfers == first);
    screen_draw_drag();
    screen_draw_ble();
    assert(pages == 32);
    for (unsigned y = 0; y < 16; ++y) {
      for (unsigned x = 0; x < 128; ++x) {
        bool label = y == 7 && x >= 43 && x < 85;
        assert(pixels[y][x] == (label ? dfu_wait_labels[1][x - 43] : 0));
      }
    }
    board_display_status((const uint8_t[]){0x81});
    board_display_progress(50);
    assert(enabled && present);
    if (active) {
      fail_data = true;
      screen_draw_drag();
    } else {
      board_display_teardown();
    }
    assert(!enabled && !present && latch == active && gpio.PIN_CNF[23] == active);
  }
  return 0;
}
