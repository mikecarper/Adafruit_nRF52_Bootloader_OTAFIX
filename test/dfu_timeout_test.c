#include "dfu_timeout.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static uint32_t reference_ticks(uint32_t milliseconds) {
  return (uint32_t)(((uint64_t)milliseconds * 32768U + 500U) / 1000U);
}

static dfu_button_action_t tap_action(dfu_reset_button_t *button, uint32_t at, bool slots) {
  assert(!dfu_button_poll(button, at, true, slots));
  assert(!dfu_button_poll(button, at + 30u, true, slots));
  assert(!dfu_button_poll(button, at + 80u, false, slots));
  return dfu_button_poll(button, at + 110u, false, slots);
}
static bool tap(dfu_reset_button_t *button, uint32_t at) {
  return tap_action(button, at, false) == DFU_BUTTON_REBOOT;
}
#define dfu_reset_button_poll(button, now, pressed) dfu_button_poll(button, now, pressed, false)

static void test_reset_button(void) {
  dfu_reset_button_t button = {.sample = true, .pressed = true};
  assert(!dfu_reset_button_poll(&button, 3000u, true));
  assert(!dfu_reset_button_poll(&button, 3001u, false));
  assert(!dfu_reset_button_poll(&button, 3031u, false));
  assert(!dfu_reset_button_poll(&button, 3040u, true));
  assert(!dfu_reset_button_poll(&button, 3045u, false)); // Contact bounce.
  assert(!tap(&button, 3200u));
  assert(!tap(&button, 3500u));
  assert(tap(&button, 3900u));
  assert(!dfu_reset_button_poll(&button, 4000u, false));

  assert(!tap(&button, 5000u));
  assert(!dfu_reset_button_poll(&button, 5200u, true));
  assert(!dfu_reset_button_poll(&button, 5230u, true));
  assert(!dfu_reset_button_poll(&button, 5900u, false));
  assert(!dfu_reset_button_poll(&button, 5930u, false)); // Long hold cancels the sequence.
  assert(!tap(&button, 6000u));
  assert(!tap(&button, 6300u));
  assert(!tap(&button, 8050u)); // The first two taps expired.
  assert(!tap(&button, 8300u));
  assert(tap(&button, 8600u));

  assert(!tap(&button, UINT32_MAX - 400u));
  assert(!tap(&button, UINT32_MAX - 200u));
  assert(tap(&button, 100u));
}

static void test_four_taps(uint32_t start) {
  dfu_reset_button_t b = {.sample = true, .pressed = true};
  assert(!dfu_button_poll(&b, start, true, true));
  assert(!dfu_button_poll(&b, start + 100, false, true));
  assert(!dfu_button_poll(&b, start + 130, false, true)); // Arm after releasing DFU entry.
  assert(!tap_action(&b, start + 160, true));
  assert(!tap_action(&b, start + 365, true));
  assert(!tap_action(&b, start + 570, true));
  assert(!dfu_button_poll(&b, start + 700, true, true));
  assert(!dfu_button_poll(&b, start + 713, false, true)); // Bounce isn't a fourth tap.
  assert(tap_action(&b, start + 770, true) == DFU_BUTTON_BOOT_B);
  assert(!dfu_button_poll(&b, start + 3000, false, true)); // Never also perform triple action.

  assert(!tap_action(&b, start + 3500, true));
  assert(!tap_action(&b, start + 3800, true));
  assert(!tap_action(&b, start + 4100, true));
  assert(!dfu_button_poll(&b, start + 5529, false, true));
  assert(dfu_button_poll(&b, start + 5530, false, true) == DFU_BUTTON_REBOOT);
  assert(!dfu_button_poll(&b, start + 5550, false, true));

  assert(!tap_action(&b, start + 6000, true));
  assert(!tap_action(&b, start + 6300, true));
  assert(!dfu_button_poll(&b, start + 8200, false, true)); // Two taps alone do nothing.
  assert(!tap_action(&b, start + 8500, true));
  assert(!tap_action(&b, start + 8800, true));
  assert(!tap_action(&b, start + 9100, true));
  assert(!dfu_button_poll(&b, start + 9400, true, true));
  assert(!dfu_button_poll(&b, start + 9430, true, true));
  assert(!dfu_button_poll(&b, start + 10531, true, true)); // Held fourth cancels the triple too.
  assert(!dfu_button_poll(&b, start + 10700, false, true));
  assert(!dfu_button_poll(&b, start + 10730, false, true));
  assert(!dfu_button_poll(&b, start + 15000, false, true));
}

int main(void) {
  static uint32_t const cases[] = {
    0U, 1U, 2U, 124U, 125U, 126U, 999U, 1000U, 3000U, 30000U,
    511999U, 1000000U, UINT32_MAX - 1U, UINT32_MAX,
  };

  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    assert(dfu_timeout_ticks(cases[i]) == reference_ticks(cases[i]));
  }

  test_reset_button();
  test_four_taps(0);
  test_four_taps(UINT32_MAX - 1400u);
  puts("DFU timeout tick conversion and idle reset button: PASS");
  return 0;
}
