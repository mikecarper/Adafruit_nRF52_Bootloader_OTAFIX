#pragma once

// The controllers return data on the command wire. Keep SPIM disabled until
// the probe releases that pin and finishes the read transaction.
static void display_output(uint32_t pin, bool high) {
  nrf_gpio_pin_write(pin, high);
  nrf_gpio_cfg_output(pin);
}

static void display_probe_clock(bool high) {
  NRFX_DELAY_US(5);
  nrf_gpio_pin_write(DISPLAY_PIN_SCK, high);
}

static void display_probe_command(uint8_t command, bool read, nrf_gpio_pin_pull_t pull) {
  nrf_gpio_pin_clear(DISPLAY_PIN_CS);
  nrf_gpio_pin_clear(DISPLAY_PIN_DC);
  for (uint8_t mask = 0x80; mask; mask >>= 1) {
    nrf_gpio_pin_write(DISPLAY_PIN_MOSI, (command & mask) != 0);
    if (mask == 0x80) nrf_gpio_cfg_output(DISPLAY_PIN_MOSI);
    display_probe_clock(true);
    NRFX_DELAY_US(5);
    if (read && mask == 1) {
      // Release SDA before the last falling edge can turn on the panel driver.
      nrf_gpio_cfg_input(DISPLAY_PIN_MOSI, pull);
#ifdef DISPLAY_CONTROLLER_SSD1681
      nrf_gpio_pin_set(DISPLAY_PIN_DC);
#endif
    }
    nrf_gpio_pin_clear(DISPLAY_PIN_SCK);
  }
}

static uint32_t display_probe_register(nrf_gpio_pin_pull_t pull, uint8_t command,
                                       unsigned bits, bool dummy) {
  display_probe_command(command, true, pull);
#ifndef DISPLAY_CONTROLLER_SSD1681
  nrf_gpio_pin_set(DISPLAY_PIN_DC);
#endif
  if (dummy) {
    display_probe_clock(true);
    display_probe_clock(false);
  }
  uint32_t value = 0;
  for (unsigned bit = 0; bit < bits; ++bit) {
    NRFX_DELAY_US(5);
    value = (value << 1) | nrf_gpio_pin_read(DISPLAY_PIN_MOSI);
    nrf_gpio_pin_set(DISPLAY_PIN_SCK);
    display_probe_clock(false);
  }
  nrf_gpio_pin_set(DISPLAY_PIN_CS);
  return value;
}

static uint32_t display_probe_read(nrf_gpio_pin_pull_t pull, bool split) {
#ifdef DISPLAY_CONTROLLER_SSD1681
  return display_probe_register(pull, 0x2f, 8, false) & 0xcf; // Status bits 5:4 undefined.
#else
#ifdef DISPLAY_CONTROLLER_NV3001B
  if (split) {
    uint32_t id = 0;
    for (unsigned cmd = 0xda; cmd <= 0xdc; ++cmd)
      id = (id << 8) | display_probe_register(pull, cmd, 8, false);
    return id;
  }
#endif
  return display_probe_register(pull, 0x04, 24, true);
#endif
}

static bool display_probe_stable(bool split) {
  // Prime each pull direction, then require two identical driven replies.
  (void)display_probe_read(NRF_GPIO_PIN_PULLUP, split);
  uint32_t const reply = display_probe_read(NRF_GPIO_PIN_PULLUP, split);
  bool const stable = display_probe_read(NRF_GPIO_PIN_PULLUP, split) == reply;
  (void)display_probe_read(NRF_GPIO_PIN_PULLDOWN, split);
  bool const low_match = display_probe_read(NRF_GPIO_PIN_PULLDOWN, split) == reply;
  bool const low_stable = display_probe_read(NRF_GPIO_PIN_PULLDOWN, split) == reply;
#ifdef DISPLAY_CONTROLLER_SSD1681
  bool const valid = reply == 0x01;
#elif defined(DISPLAY_CONTROLLER_NV3001B)
  bool const valid = reply == 0x300101;
#else
  bool const valid = reply != 0 && reply != 0xffffff;
#endif
  return stable && low_match && low_stable && valid;
}

static void display_probe_park(void) {
  nrf_gpio_pin_clear(DISPLAY_PIN_RST);
#ifdef DISPLAY_PIN_BL
  nrf_gpio_pin_write(DISPLAY_PIN_BL, !DISPLAY_BL_ON);
#endif
  nrf_gpio_cfg_default(DISPLAY_PIN_CS);
  nrf_gpio_cfg_default(DISPLAY_PIN_DC);
  nrf_gpio_cfg_default(DISPLAY_PIN_MOSI);
  nrf_gpio_cfg_default(DISPLAY_PIN_SCK);
#ifdef DISPLAY_PIN_BL
  nrf_gpio_pin_write(DISPLAY_VSENSOR_PIN, !DISPLAY_VSENSOR_ON);
#endif
#ifdef DISPLAY_PIN_BUSY
  nrf_gpio_cfg_default(DISPLAY_PIN_BUSY);
#endif
}

#ifdef DISPLAY_CONTROLLER_SSD1681
static bool display_probe_ready(void) {
  for (unsigned elapsed = 0; elapsed < 200; ++elapsed) {
    if (!nrf_gpio_pin_read(DISPLAY_PIN_BUSY)) return true;
    NRFX_DELAY_MS(1);
  }
  return false;
}
#endif

static bool display_probe(void) {
#ifdef DISPLAY_CONTROLLER_SSD1681
  display_output(DISPLAY_PIN_BS1, false); // Four-wire SPI interface strap.
  nrf_gpio_cfg_input(DISPLAY_PIN_BUSY, NRF_GPIO_PIN_PULLUP);
#else
  display_output(DISPLAY_PIN_BL, !DISPLAY_BL_ON);
  display_output(DISPLAY_VSENSOR_PIN, !DISPLAY_VSENSOR_ON);
#endif
  display_output(DISPLAY_PIN_CS, true);
  display_output(DISPLAY_PIN_DC, false);
  display_output(DISPLAY_PIN_RST, false);
  display_output(DISPLAY_PIN_SCK, false);
#ifndef DISPLAY_CONTROLLER_SSD1681
  nrf_gpio_pin_write(DISPLAY_VSENSOR_PIN, DISPLAY_VSENSOR_ON);
#endif
#ifdef DISPLAY_CONTROLLER_NV3001B
  // Let the T108 rail settle before the first hardware reset.
  NRFX_DELAY_MS(120);
#endif

  for (unsigned attempt = 0; attempt < 2; ++attempt) {
    nrf_gpio_pin_clear(DISPLAY_PIN_RST);
#ifdef DISPLAY_CONTROLLER_SSD1681
    NRFX_DELAY_MS(2);
    nrf_gpio_pin_set(DISPLAY_PIN_RST);
    NRFX_DELAY_MS(10);
    if (!display_probe_ready()) break;
    display_probe_command(0x12, false, NRF_GPIO_PIN_NOPULL); // Software reset.
    nrf_gpio_pin_set(DISPLAY_PIN_CS);
    NRFX_DELAY_MS(10);
    if (!display_probe_ready()) break;
#else
#ifdef DISPLAY_CONTROLLER_NV3001B
    NRFX_DELAY_MS(120);
#else
    NRFX_DELAY_MS(10);
#endif
    nrf_gpio_pin_set(DISPLAY_PIN_RST);
    NRFX_DELAY_MS(120);
#endif

    bool present = display_probe_stable(false);
#ifdef DISPLAY_CONTROLLER_NV3001B
    if (!present) present = display_probe_stable(true); // ID1, ID2, ID3
#endif
    if (present) {
      nrf_gpio_cfg_default(DISPLAY_PIN_MOSI);
      return true;
    }
  }

  display_probe_park();
  return false;
}
