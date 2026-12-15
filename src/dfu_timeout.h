#pragma once

#include <stdbool.h>
#include <stdint.h>

// adafruit-nrfutil waits 89.7 ms per 4 KiB page after START, even on
// deferred-erase builds. Allow its full wait before the first INIT.
#define DFU_SERIAL_INIT_TIMEOUT_MS  30000u
#define DFU_SERIAL_STALL_TIMEOUT_MS 15000u
#define DFU_BLE_STALL_TIMEOUT_MS 60000u
#define DFU_IDLE_TIMEOUT_MS    720000u
#define DFU_RESET_QUIET_MS      1000u
#define DFU_RESET_DEBOUNCE_MS     30u
#define DFU_RESET_PRESS_MS       500u
#define DFU_RESET_WINDOW_MS     2000u

typedef struct {
  uint32_t edge_ms;
  uint32_t press_ms;
  uint32_t start_ms;
  uint8_t  count;
  bool     sample;
  bool     pressed;
  bool     armed;
} dfu_reset_button_t;

typedef enum { DFU_BUTTON_NONE, DFU_BUTTON_REBOOT, DFU_BUTTON_BOOT_B } dfu_button_action_t;

static inline dfu_button_action_t dfu_button_poll(dfu_reset_button_t *state, uint32_t now,
                                                  bool pressed, bool offer_slot) {
  if (offer_slot && state->count == 3 && now - state->start_ms >= DFU_RESET_WINDOW_MS) {
    state->count = 0;
    // Exactly three releases request a reboot. A fourth press still held at
    // expiry cancels the gesture, including the pending three-tap reboot.
    if (!state->pressed && !pressed) return DFU_BUTTON_REBOOT;
  }
  if (pressed != state->sample) {
    state->sample  = pressed;
    state->edge_ms = now;
  }
  if (pressed == state->pressed || now - state->edge_ms < DFU_RESET_DEBOUNCE_MS) {
    return DFU_BUTTON_NONE;
  }
  state->pressed = pressed;
  if (pressed) {
    state->press_ms = now;
    return DFU_BUTTON_NONE;
  }
  if (!state->armed) {
    state->armed = true; // The held DFU entry button never counts as a tap.
    return DFU_BUTTON_NONE;
  }
  if (now - state->press_ms > DFU_RESET_PRESS_MS) {
    state->count = 0;
    return DFU_BUTTON_NONE;
  }
  if (state->count == 0 || now - state->start_ms >= DFU_RESET_WINDOW_MS) {
    state->start_ms = state->press_ms;
    state->count    = 0;
  }
  if (++state->count < (offer_slot ? 4 : 3)) {
    return DFU_BUTTON_NONE;
  }
  state->count = 0;
  return offer_slot ? DFU_BUTTON_BOOT_B : DFU_BUTTON_REBOOT;
}

// APP_TIMER_CLOCK_FREQ is 32768 Hz with this project's fixed RTC prescaler 0.
// Reduce 32768/1000 to 4096/125 and split the quotient so every uint32_t
// millisecond input produces the same low 32 bits as APP_TIMER_TICKS without
// linking the Arm 64-bit division runtime into the size-constrained image.
static inline uint32_t dfu_timeout_ticks(uint32_t milliseconds) {
  uint32_t const whole = milliseconds / 125U;
  uint32_t const remainder = milliseconds - whole * 125U;
  return (whole << 12) + ((remainder * 4096U + 62U) / 125U);
}
