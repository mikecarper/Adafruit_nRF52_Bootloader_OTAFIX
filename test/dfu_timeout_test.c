#include "dfu_timeout.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static uint32_t reference_ticks(uint32_t milliseconds) {
  return (uint32_t)(((uint64_t)milliseconds * 32768U + 500U) / 1000U);
}

static bool tap(dfu_reset_button_t *button, uint32_t at) {
  assert(!dfu_reset_button_poll(button, at, true));
  assert(!dfu_reset_button_poll(button, at + 30u, true));
  assert(!dfu_reset_button_poll(button, at + 80u, false));
  return dfu_reset_button_poll(button, at + 110u, false);
}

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

int main(void) {
  static uint32_t const cases[] = {
    0U, 1U, 2U, 124U, 125U, 126U, 999U, 1000U, 3000U, 30000U,
    511999U, 1000000U, UINT32_MAX - 1U, UINT32_MAX,
  };

  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    assert(dfu_timeout_ticks(cases[i]) == reference_ticks(cases[i]));
  }

  test_reset_button();
  puts("DFU timeout tick conversion and idle reset button: PASS");
  return 0;
}
