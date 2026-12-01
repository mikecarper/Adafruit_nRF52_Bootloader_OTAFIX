#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PINNUM(port, pin) ((port) * 32 + (pin))
#include "board.h"

enum response { PRESENT, FLOATING, STUCK_LOW, STUCK_HIGH, UNSTABLE, WRONG_STATUS, BUSY, SPLIT_ONLY };
static enum response response;
typedef enum { NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_PULLUP, NRF_GPIO_PIN_PULLDOWN } nrf_gpio_pin_pull_t;
static bool high[64], output[64];
static nrf_gpio_pin_pull_t pull[64];
static unsigned edges, reads, samples, us, reset_released;
static uint8_t command;

#ifdef DISPLAY_CONTROLLER_SSD1681
enum { READ_COMMAND = 0x2f, REPLY_BITS = 8, DUMMY = 0, RESET_WAIT_US = 10000 };
#else
enum { READ_COMMAND = 0x04, REPLY_BITS = 24, DUMMY = 1, RESET_WAIT_US = 120000 };
#endif

static bool split_command(void) {
#ifdef DISPLAY_CONTROLLER_NV3001B
  return command >= 0xda && command <= 0xdc;
#else
  return false;
#endif
}

static void nrf_gpio_pin_write(unsigned pin, bool value) {
  bool const previous = high[pin];
  high[pin] = value;
  if (pin == DISPLAY_PIN_RST && !previous && value) reset_released = us;
  if (pin == DISPLAY_PIN_CS && previous != value) {
    if (!value) {
      command = edges = samples = 0;
    } else if (command == READ_COMMAND || split_command()) {
      assert(edges == (split_command() ? 16u : 8u + DUMMY + REPLY_BITS));
      assert(samples == (split_command() ? 8u : REPLY_BITS));
      ++reads;
    }
  }
  if (pin != DISPLAY_PIN_SCK || previous == value || high[DISPLAY_PIN_CS]) return;
  if (value && ++edges <= 8) {
    assert(!high[DISPLAY_PIN_DC] && output[DISPLAY_PIN_MOSI]);
    command = (command << 1) | high[DISPLAY_PIN_MOSI];
  }
  if (!value && edges == 8 && (command == READ_COMMAND || split_command())) {
    assert(!output[DISPLAY_PIN_MOSI]);
    assert(high[DISPLAY_PIN_DC] == (DUMMY == 0));
  }
}

static void nrf_gpio_cfg_output(unsigned pin) { output[pin] = true; }
static void nrf_gpio_cfg_input(unsigned pin, nrf_gpio_pin_pull_t bias) {
  output[pin] = false;
  pull[pin] = bias;
}
static void nrf_gpio_cfg_default(unsigned pin) { nrf_gpio_cfg_input(pin, NRF_GPIO_PIN_NOPULL); }
static void nrf_gpio_pin_clear(unsigned pin) { nrf_gpio_pin_write(pin, false); }
static void nrf_gpio_pin_set(unsigned pin) { nrf_gpio_pin_write(pin, true); }

static uint32_t nrf_gpio_pin_read(unsigned pin) {
#ifdef DISPLAY_PIN_BUSY
  if (pin == DISPLAY_PIN_BUSY) return response == BUSY;
#endif
  assert(pin == DISPLAY_PIN_MOSI && !output[pin] && high[DISPLAY_PIN_DC]);
  assert(!high[DISPLAY_PIN_SCK] && edges == 8 + (split_command() ? 0 : DUMMY) + samples);
  assert(us - reset_released >= RESET_WAIT_US);
  unsigned const bit = (split_command() ? 8 : REPLY_BITS) - 1 - samples++;
  uint32_t answer;
#ifdef DISPLAY_CONTROLLER_SSD1681
  answer = response == WRONG_STATUS ? 0x81 : (reads & 1 ? 0x31 : 0x01);
#elif defined(DISPLAY_CONTROLLER_NV3001B)
  answer = response == WRONG_STATUS ? 0x558501 : 0x300101;
  if (split_command()) {
    answer >>= 8 * (0xdc - command);
  } else if (response == SPLIT_ONLY) {
    answer = 0;
  }
#else
  answer = 0x558501;
#endif
  switch (response) {
    case FLOATING: return pull[pin] == NRF_GPIO_PIN_PULLUP;
    case STUCK_LOW: return 0;
    case STUCK_HIGH: return 1;
    case UNSTABLE: answer ^= (reads & 1) << 2; break;
    default: break;
  }
  return (answer >> bit) & 1;
}

#define NRFX_DELAY_US(delay) (us += (delay))
#define NRFX_DELAY_MS(delay) NRFX_DELAY_US((delay) * 1000)
#include "boards/display_probe.h"

static void run(enum response result, bool present) {
  response = result;
  memset(high, 0, sizeof(high));
  memset(output, 0, sizeof(output));
  memset(pull, 0, sizeof(pull));
  command = edges = samples = reads = us = 0;
  assert(display_probe() == present);
  assert(!output[DISPLAY_PIN_MOSI]);
  assert(high[DISPLAY_PIN_RST] == present);
#ifdef DISPLAY_PIN_BL
  assert(high[DISPLAY_PIN_BL] != DISPLAY_BL_ON);
  assert((high[DISPLAY_VSENSOR_PIN] == DISPLAY_VSENSOR_ON) == present);
#endif
#ifdef DISPLAY_PIN_BS1
  assert(output[DISPLAY_PIN_BS1] && !high[DISPLAY_PIN_BS1]);
#endif
#ifdef DISPLAY_CONTROLLER_NV3001B
  assert(reads == (result == SPLIT_ONLY ? 24 : present ? 6 : 48));
  assert(us < 650000);
#else
  assert(reads == (result == BUSY ? 0 : present ? 6 : 12));
  assert(us < 300000);
#endif
  if (!present) {
    assert(!output[DISPLAY_PIN_SCK] && !output[DISPLAY_PIN_CS] && !output[DISPLAY_PIN_DC]);
  }
}

int main(void) {
  run(PRESENT, true);
  run(FLOATING, false);
  run(STUCK_LOW, false);
  run(STUCK_HIGH, false);
  run(UNSTABLE, false);
#ifdef DISPLAY_PIN_BUSY
  run(WRONG_STATUS, false);
  run(BUSY, false);
#endif
#ifdef DISPLAY_CONTROLLER_NV3001B
  run(WRONG_STATUS, false);
  run(SPLIT_ONLY, true);
#endif
  puts("Optional panel probe and safe GPIO turnaround PASS");
}
