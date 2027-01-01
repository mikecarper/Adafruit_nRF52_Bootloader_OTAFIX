/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2018 Ha Thach for Adafruit Industries
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "boards.h"
#include "dfu_recovery.h"
#ifdef DUAL_BLE_DFU
#include "secure_dfu_ble.h"
#endif
#include "system_reset.h"
#include "nrf_pwm.h"
#include "app_scheduler.h"
#include "app_timer.h"

#ifdef LED_APA102_CLK
#include "nrf_spim.h"
#endif

#define SCHED_MAX_EVENT_DATA_SIZE           sizeof(app_timer_event_t)        /**< Maximum size of scheduler events. */
#define SCHED_QUEUE_SIZE                    30                               /**< Maximum number of events in the scheduler queue. */

#if defined(LED_NEOPIXEL) || defined(LED_RGB_RED_PIN) || defined(LED_APA102_CLK)
void neopixel_init(void);
void neopixel_write(uint8_t* pixels);
void neopixel_teardown(void);
#endif

//--------------------------------------------------------------------+
// IMPLEMENTATION
//--------------------------------------------------------------------+

static volatile uint32_t _systick_count = 0;

uint32_t board_millis(void) {
  return _systick_count;
}

#ifdef EXTERNAL_WATCHDOG_DONE_PIN
static void external_watchdog_tick(void) {
  const uint32_t phase = _systick_count % EXTERNAL_WATCHDOG_FEED_INTERVAL_MS;
  if (phase == 0) {
    nrf_gpio_pin_set(EXTERNAL_WATCHDOG_DONE_PIN);
  } else if (phase == EXTERNAL_WATCHDOG_FEED_PULSE_MS) {
    nrf_gpio_pin_clear(EXTERNAL_WATCHDOG_DONE_PIN);
  }
}
#endif

#if defined(MOTA_RAK_SD_STORE) || defined(OTAFIX_SHARED_DELAY)
__attribute__((noinline, noclone)) void otafix_rak_delay_us(uint32_t us) {
  nrfx_coredep_delay_us(us);
}
#endif

void board_watchdog_feed(void) {
#ifdef EXTERNAL_WATCHDOG_DONE_PIN
  // board_teardown() returns every GPIO to its reset state before the in-place
  // delta applier runs, so make this one-shot feed self-contained.
  nrf_gpio_pin_clear(EXTERNAL_WATCHDOG_DONE_PIN);
  nrf_gpio_cfg_output(EXTERNAL_WATCHDOG_DONE_PIN);
  nrf_gpio_pin_set(EXTERNAL_WATCHDOG_DONE_PIN);
  NRFX_DELAY_US(EXTERNAL_WATCHDOG_FEED_PULSE_MS * 1000UL);
  nrf_gpio_pin_clear(EXTERNAL_WATCHDOG_DONE_PIN);
#endif
}

void board_watchdog_teardown(void) {
#ifdef EXTERNAL_WATCHDOG_DONE_PIN
  nrf_gpio_pin_clear(EXTERNAL_WATCHDOG_DONE_PIN);
  nrf_gpio_cfg_default(EXTERNAL_WATCHDOG_DONE_PIN);
#endif
}

void SysTick_Handler(void) {
  _systick_count++;
#ifdef EXTERNAL_WATCHDOG_DONE_PIN
  external_watchdog_tick();
#endif
#if LEDS_NUMBER > 0
  led_tick();
#endif
}

#if defined(BUTTON_DFU) || defined(BUTTON_DFU_OTA)
void button_init(uint32_t pin) {
  if (BUTTON_PULL == NRF_GPIO_PIN_PULLDOWN) {
    nrf_gpio_cfg_sense_input(pin, BUTTON_PULL, NRF_GPIO_PIN_SENSE_HIGH);
  } else {
    nrf_gpio_cfg_sense_input(pin, BUTTON_PULL, NRF_GPIO_PIN_SENSE_LOW);
  }
}

bool button_pressed(uint32_t pin) {
  uint32_t const active_state = (BUTTON_PULL == NRF_GPIO_PIN_PULLDOWN ? 1 : 0);
  return nrf_gpio_pin_read(pin) == active_state;
}
#endif

// A tagged hint survives just the recovery reset. The linker places it after
// the BLE peer record, outside both the application handoff and the DFU stack.
static volatile uint32_t retry_hint __attribute__((section(".noinit")));
static volatile dfu_ui_state_t ui_state;
static dfu_ui_state_t last_error;
#ifdef DUAL_BLE_DFU
dfu_diagnostic_t dfu_current;
dfu_diagnostic_t dfu_previous __attribute__((section(".noinit")));
#endif
#define DFU_RETRY_TAG 0xd7f05200u

dfu_ui_state_t board_dfu_last_error(void) {
  return last_error;
}

void board_dfu_retry(dfu_ui_state_t reason) {
  // A validation failure or stalled link can be followed by a disconnect.
#ifdef DUAL_BLE_DFU
  if (ui_state < DFU_UI_TIMEOUT || ui_state > DFU_UI_STALLED) dfu_previous = dfu_current;
#endif
  retry_hint = DFU_RETRY_TAG + (ui_state >= DFU_UI_TIMEOUT && ui_state <= DFU_UI_STALLED ? ui_state : reason);
}

void board_dfu_keep_error(void) {
  if (last_error) retry_hint = DFU_RETRY_TAG + last_error;
}

static void consume_retry_hint(void) {
  uint32_t reason = retry_hint - DFU_RETRY_TAG;
  retry_hint = 0;
  if (reason >= DFU_UI_TIMEOUT && reason <= DFU_UI_STALLED) {
    ui_state = last_error = (dfu_ui_state_t)reason;
#ifdef DUAL_BLE_DFU
  } else {
    dfu_previous = (dfu_diagnostic_t){0};
#endif
  }
}

// This is declared so that a board specific init can be called from here.
void __attribute__((weak)) board_init2(void) {}

// Keep GPIO startup setup out of main's DFU decision frame under LTO.
__attribute__((noinline)) void board_init(void) {
  consume_retry_hint();
  // stop LF clock just in case we jump from application without reset
  NRF_CLOCK->TASKS_LFCLKSTOP = 1UL;

  // Use Internal OSC to compatible with all boards
  NRF_CLOCK->LFCLKSRC = CLOCK_LFCLKSRC_SRC_RC;
  NRF_CLOCK->TASKS_LFCLKSTART = 1UL;

#ifdef BUTTON_DFU
  button_init(BUTTON_DFU);
#endif
#ifdef BUTTON_DFU_OTA
  button_init(BUTTON_DFU_OTA);
#endif
  NRFX_DELAY_US(100); // wait for the pin state is stable

#ifdef EXTERNAL_WATCHDOG_DONE_PIN
  board_watchdog_feed();
#endif

#if defined(DFU_EPD_COMPACT) || (defined(_LILYGO_TECHO_LITE_H) && defined(DUAL_BLE_DFU) && !defined(SIGNED_FW) && !defined(RECOVERY_ALLOW_ALL_BOARDS))
  #define DFU_EPD_GPIO_LEDS 1
#endif
#ifdef DFU_EPD_GPIO_LEDS
  // Drive both active-low LEDs directly. Keep the e-paper display.
  nrf_gpio_pin_set(LED_PRIMARY_PIN);
  nrf_gpio_cfg_output(LED_PRIMARY_PIN);
  nrf_gpio_pin_set(LED_SECONDARY_PIN);
  nrf_gpio_cfg_output(LED_SECONDARY_PIN);
#elif LEDS_NUMBER > 0
  // use PWM0 for LED RED
  led_pwm_init(LED_PRIMARY, LED_PRIMARY_PIN);
  #if LEDS_NUMBER > 1
  led_pwm_init(LED_SECONDARY, LED_SECONDARY_PIN);
  #endif
#endif

#if defined(LED_NEOPIXEL) || defined(LED_RGB_RED_PIN) || defined(LED_APA102_CLK)
  // use neopixel for use enumeration
  #ifdef NEOPIXEL_POWER_PIN
  nrf_gpio_cfg_output(NEOPIXEL_POWER_PIN);
  nrf_gpio_pin_write(NEOPIXEL_POWER_PIN, 1);
  #endif

  neopixel_init();
#endif

#if ENABLE_DCDC_0 == 1
  NRF_POWER->DCDCEN0 = 1;
#endif
#if ENABLE_DCDC_1 == 1
  NRF_POWER->DCDCEN = 1;
#endif

  // Make sure any custom inits are performed
  board_init2();

  // When board is supplied on VDDH (and not VDD), this specifies what voltage the GPIO should run at
  // and what voltage is output at VDD. The default (0xffffffff) is 1.8V; typically you'll want
  //     #define UICR_REGOUT0_VALUE UICR_REGOUT0_VOUT_3V3
  // in board.h when using that power configuration.
#ifdef UICR_REGOUT0_VALUE
  // for some reason bellow condition is true even though debugger show 3.0V
  // pyocd> rw 0x10001304
  // 10001304:  fffffffc
  // it leads to infinite boot loop. Let wait for NVM to be ready first.
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos;
  while (NRF_NVMC->READY == NVMC_READY_READY_Busy){}
  if ((NRF_UICR->REGOUT0 & UICR_REGOUT0_VOUT_Msk) == (UICR_REGOUT0_VOUT_DEFAULT << UICR_REGOUT0_VOUT_Pos)){
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen << NVMC_CONFIG_WEN_Pos;
    while (NRF_NVMC->READY == NVMC_READY_READY_Busy){}
    NRF_UICR->REGOUT0 = (NRF_UICR->REGOUT0 & ~((uint32_t)UICR_REGOUT0_VOUT_Msk)) |
                        (UICR_REGOUT0_VALUE << UICR_REGOUT0_VOUT_Pos);

    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos;
    while (NRF_NVMC->READY == NVMC_READY_READY_Busy){}
    // to avoid infinity boot loop reset only if REGOUT0 was set correctly
    if((NRF_UICR->REGOUT0 & UICR_REGOUT0_VOUT_Msk) == (UICR_REGOUT0_VALUE << UICR_REGOUT0_VOUT_Pos)){
      otafix_system_reset();
    }
  }
#endif

  // Init scheduler
  APP_SCHED_INIT(SCHED_MAX_EVENT_DATA_SIZE, SCHED_QUEUE_SIZE);

  // Init app timer (use RTC1)
  app_timer_init();

  // Configure Systick for led blinky
  NVIC_SetPriority(SysTick_IRQn, 7);
  SysTick_Config(SystemCoreClock / 1000);
}

// Actions at the end of board_teardown.
void __attribute__((weak)) board_teardown2(void) {}

void board_teardown(void) {
  // Disable systick, turn off LEDs
  SysTick->CTRL = 0;

#ifdef DFU_EPD_GPIO_LEDS
  nrf_gpio_cfg_default(LED_PRIMARY_PIN);
  nrf_gpio_cfg_default(LED_SECONDARY_PIN);
#elif LEDS_NUMBER > 0
  led_pwm_teardown();
#endif

#if defined(LED_NEOPIXEL) || defined(LED_RGB_RED_PIN) || defined(LED_APA102_CLK)
  neopixel_teardown();
#endif

#ifdef DFU_HAS_DISPLAY
  board_display_teardown();
#endif

  board_watchdog_teardown();

  // Stop RTC1 used by app_timer
  NVIC_DisableIRQ(RTC1_IRQn);
  NRF_RTC1->EVTENCLR = RTC_EVTEN_COMPARE0_Msk;
  NRF_RTC1->INTENCLR = RTC_INTENSET_COMPARE0_Msk;
  NRF_RTC1->TASKS_STOP = 1;
  NRF_RTC1->TASKS_CLEAR = 1;

  // Stop LF clock
  NRF_CLOCK->TASKS_LFCLKSTOP = 1UL;

  // make sure all pins are back in reset state
  // NUMBER_OF_PINS is defined in nrf_gpio.h
  for (int i = 0; i < NUMBER_OF_PINS; ++i) {
    nrf_gpio_cfg_default(i);
  }

  // board specific teardown actions
  board_teardown2();
}

//--------------------------------------------------------------------+
// Display
//--------------------------------------------------------------------+
#if LEDS_NUMBER > 0
static volatile uint8_t write_pulse_ticks;
#endif
#if defined(DFU_HAS_DISPLAY) && !defined(DFU_EPD_COMPACT)
static unsigned write_percent;
static uint32_t write_started, write_bytes, write_total;
#endif

void board_dfu_status(dfu_ui_state_t state) {
  ui_state = state;
  if (state >= DFU_UI_TIMEOUT && state <= DFU_UI_STALLED) {
    last_error = state;
#ifdef DUAL_BLE_DFU
    dfu_previous = dfu_current;
    if (dfu_current.total || dfu_current.phase >= DFU_UI_ERASE || state == DFU_UI_SPACE ||
        (dfu_current.transport == DFU_DIAG_SECURE && secure_dfu_ble_has_session())) {
      bool interrupted = state == DFU_UI_LINK_LOST || state == DFU_UI_TIMEOUT || state == DFU_UI_STALLED;
      dfu_record(dfu_current.transport, interrupted ? DFU_INTERRUPTED : DFU_REJECTED, state);
    }
  } else if (state == DFU_UI_CONNECTED && !secure_dfu_ble_has_session()) {
    dfu_current = (dfu_diagnostic_t){.transport = DFU_DIAG_BLE, .phase = DFU_UI_CONNECTED};
  } else if (state >= DFU_UI_ERASE) {
    if (!dfu_current.transport) dfu_current.transport = DFU_DIAG_USB;
    dfu_current.phase = state;
    // A reset after the first erase and before commit is an interrupted update.
    if (state == DFU_UI_ERASE) dfu_record(dfu_current.transport, DFU_INTERRUPTED, 0);
#else
    if (state == DFU_UI_FAILED || state == DFU_UI_INTEGRITY || state == DFU_UI_SPACE)
      dfu_record(is_ota() ? DFU_DIAG_LEGACY : DFU_DIAG_USB, DFU_REJECTED, state);
  } else if (state == DFU_UI_ERASE) {
    dfu_record(is_ota() ? DFU_DIAG_LEGACY : DFU_DIAG_USB, DFU_INTERRUPTED, 0);
#endif
  }
#if defined(DFU_HAS_DISPLAY) && !defined(DFU_EPD_COMPACT)
  if (state == DFU_UI_ERASE) {
    write_percent = 0;
    write_total = 0;
  }
  // The foreground DFU handlers can spend the whole erase or validation
  // inside one scheduler pass. Show these transitions before blocking.
  if (state == DFU_UI_ERASE || state == DFU_UI_VERIFY) {
    board_display_poll();
  }
#endif
}

void board_dfu_progress(uint32_t written, uint32_t total) {
#ifdef DUAL_BLE_DFU
  // BLE counts packets accepted in RAM, even before the first page write.
  if (dfu_current.transport == DFU_DIAG_USB || !dfu_current.transport) {
    dfu_current = (dfu_diagnostic_t){written, total, DFU_DIAG_USB, DFU_UI_WRITE};
  } else {
    dfu_current.phase = DFU_UI_WRITE;
  }
#endif
  // Consecutive writes share a visible pulse. Never delay flash or radio work.
#if LEDS_NUMBER > 0
  if (!write_pulse_ticks) {
    write_pulse_ticks = 120;
  }
#endif
#if defined(DFU_HAS_DISPLAY) && !defined(DFU_EPD_COMPACT)
  if (total && written <= total) {
    write_percent = written * 100u / total;
    if (!write_total || written <= write_bytes || total != write_total) {
      write_started = board_millis();
    }
    write_bytes = written;
    write_total = total;
  }
#endif
  ui_state = DFU_UI_WRITE;
}

#if defined(DFU_HAS_DISPLAY) && !defined(DFU_EPD_COMPACT)
// TFT and e-paper have room for the full button sequence.
#ifdef DISPLAY_PIN_SCK
enum { STATUS_WIDTH = 25 * 6 };
#else
enum { STATUS_WIDTH = DFU_STATUS_COLUMNS };
#endif

// The total transfer is bounded by the 1 MiB device. Use decimal kB/s,
// elapsed time since the first store and a rounded-up estimate in seconds.
static void put_number(char *end, unsigned value) {
  do {
    *--end = '0' + value % 10;
    value /= 10;
  } while (value);
}

static void status_columns(uint8_t *columns, dfu_ui_state_t state, uint32_t now) {
#ifdef OTAFIX_PACKED_CODE
  // Keep the text with the table in .ram_code so the packer sees both.
  static const char dfu_status_labels[][sizeof("VERIFIED - REBOOTING")] = {
#else
  static const char *const dfu_status_labels[] = {
#endif
    [DFU_UI_CONNECTED] = "BLE CONNECTED", "TIMED OUT", "UPDATE FAILED", "LINK LOST",
    "BLE START FAILED", "NO SPACE", "CHECKSUM FAILED", "BLE STALLED",
    "ERASING", "WRITING", "VERIFYING", "RESTARTING", "VERIFIED - REBOOTING",
  };
  char metrics[] = "WRITE    kB/s ~    s";
  _Static_assert((sizeof(metrics) - 1) * 6 <= STATUS_WIDTH, "metrics must fit the status row");
  const char *text = state == DFU_UI_IDLE ? dfu_mode_hint() : dfu_status_labels[state];
  const uint32_t elapsed = now - write_started;
  if (state == DFU_UI_WRITE && elapsed >= 1000 && write_bytes < write_total) {
    const unsigned rate = write_bytes * 1000u / elapsed;
    if (rate) {
      const unsigned seconds = (write_total - write_bytes + rate - 1) / rate;
      if (seconds <= 9999 && rate < 1000000) {
        if (rate < 1000) {
          metrics[7] = '<';
          metrics[8] = '1';
        } else {
          put_number(metrics + 9, rate / 1000);
        }
        put_number(metrics + 19, seconds);
        text = metrics;
      }
    }
  }

  extern const uint8_t font8[];
  memset(columns, 0, STATUS_WIDTH);
  const size_t width = strlen(text) * 6;
  if (width > STATUS_WIDTH) {
    return;
  }
  columns += (STATUS_WIDTH - width) / 2;
  while (*text) {
    memcpy(columns, font8 + (*text++ - ' ') * 6, 6);
    columns += 6;
  }
}
#endif

#ifdef DISPLAY_PIN_SCK
#include "nrf_spim.h"

#ifdef DISPLAY_AUTO_DETECT
#include "display_probe.h"
static bool display_probed;
#endif
static bool display_present;

#define TFT_MADCTL_MY  0x80  ///< Page addr order: Bottom to top
#define TFT_MADCTL_MX  0x40  ///< Column addr order: Right to left
#define TFT_MADCTL_MV  0x20  ///< Page/Column order: Reverse Mode ( X <-> Y )
#define TFT_MADCTL_ML  0x10  ///< LCD refresh Bottom to top
#define TFT_MADCTL_MH  0x04  ///< LCD refresh right to left
#define TFT_MADCTL_RGB 0x00  ///< Red-Green-Blue pixel order
#define TFT_MADCTL_BGR 0x08  ///< Blue-Green-Red pixel order

// Note don't use SPIM3 since it has lots of errata
NRF_SPIM_Type* _spim = NRF_SPIM0;

static bool display_failed;

static bool spi_write(NRF_SPIM_Type *p_spim, const uint8_t *tx_buf, size_t tx_len) {
#ifdef DFU_EPD_COMPACT
  // Only two static mode labels. Reuse the probe's GPIO bus for mode 0
  // writes, allowing at least six CPU cycles for the high clock phase.
  for (size_t i = 0; i < tx_len; ++i) {
    for (unsigned mask = 128; mask; mask >>= 1) {
      nrf_gpio_pin_write(DISPLAY_PIN_MOSI, tx_buf[i] & mask);
      nrf_gpio_pin_set(DISPLAY_PIN_SCK);
      __NOP(); __NOP(); __NOP(); __NOP(); __NOP(); __NOP();
      nrf_gpio_pin_clear(DISPLAY_PIN_SCK);
    }
  }
  return true;
#else
  nrf_spim_tx_buffer_set(p_spim, tx_buf, tx_len);
  nrf_spim_rx_buffer_set(p_spim, NULL, 0);

  nrf_spim_event_clear(p_spim, NRF_SPIM_EVENT_ENDTX);
  nrf_spim_event_clear(p_spim, NRF_SPIM_EVENT_END);
  nrf_spim_task_trigger(p_spim, NRF_SPIM_TASK_START);

  // At 4 MHz a 480-byte line takes under 1 ms. Bound both waits even
  // during teardown, when SysTick has already stopped.
  for (unsigned us = 0; us < 10000; ++us) {
    if (nrf_spim_event_check(p_spim, NRF_SPIM_EVENT_END)) {
      return true;
    }
    NRFX_DELAY_US(1);
  }

  // Stop EasyDMA before releasing the caller's stack buffer. Skip the
  // display for the rest of this boot, including a USB-to-BLE fallback.
  display_failed = true;
  nrf_spim_event_clear(p_spim, NRF_SPIM_EVENT_STOPPED);
  nrf_spim_task_trigger(p_spim, NRF_SPIM_TASK_STOP);
  for (unsigned us = 0; us < 100 && !nrf_spim_event_check(p_spim, NRF_SPIM_EVENT_STOPPED); ++us) {
    NRFX_DELAY_US(1);
  }
  nrf_spim_disable(p_spim);
  nrf_gpio_pin_set(DISPLAY_PIN_CS);
#ifdef DISPLAY_PIN_BL
  nrf_gpio_pin_write(DISPLAY_PIN_BL, !DISPLAY_BL_ON);
#endif
  return false;
#endif
}

#ifndef DISPLAY_CONTROLLER_SSD1681
static void tft_controller_init(void);
#endif

static inline void tft_cs(bool state) {
  nrf_gpio_pin_write(DISPLAY_PIN_CS, state);
}

static inline void tft_dc(bool state) {
  nrf_gpio_pin_write(DISPLAY_PIN_DC, state);
}

static void tft_cmd(uint8_t cmd, const uint8_t *data, size_t narg) {
  if (display_failed) {
    return;
  }
  tft_cs(false);

  // send command
  tft_dc(false);
  if (!spi_write(_spim, &cmd, 1)) {
    return;
  }

  // send data
  if (narg > 0) {
    tft_dc(true);
    spi_write(_spim, data, narg);
  }

  tft_cs(true);
}

bool board_display_init(void) {
  if (display_failed) {
    return false;
  }
#ifdef DISPLAY_AUTO_DETECT
  if (display_probed) return display_present;
  display_probed = true;
  nrf_spim_disable(_spim);
  display_present = display_probe();
  if (!display_present) return false;
#endif

#ifdef DFU_EPD_COMPACT
  // The probe leaves SCK low and releases the bidirectional data pin.
  nrf_gpio_cfg_output(DISPLAY_PIN_MOSI);
#else
  //------------- SPI init -------------//
  // highspeed SPIM should set SCK and MOSI to high drive
  nrf_gpio_cfg(DISPLAY_PIN_SCK, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_CONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg(DISPLAY_PIN_MOSI, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_DISCONNECT,
               NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
  nrf_gpio_cfg_output(DISPLAY_PIN_CS);
  nrf_gpio_pin_set(DISPLAY_PIN_CS);

  nrf_spim_pins_set(_spim, DISPLAY_PIN_SCK, DISPLAY_PIN_MOSI, NRF_SPIM_PIN_NOT_CONNECTED);
  nrf_spim_frequency_set(_spim, NRF_SPIM_FREQ_4M);
  nrf_spim_configure(_spim, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
  nrf_spim_orc_set(_spim, 0xFF);

  nrf_spim_enable(_spim);
#endif

  //------------- Display Init -------------//
  nrf_gpio_cfg_output(DISPLAY_PIN_DC);

#ifndef DISPLAY_CONTROLLER_SSD1681
#ifndef DISPLAY_AUTO_DETECT
#if defined(DISPLAY_VSENSOR_PIN) && DISPLAY_VSENSOR_PIN >= 0
  nrf_gpio_cfg_output(DISPLAY_VSENSOR_PIN);
  nrf_gpio_pin_write(DISPLAY_VSENSOR_PIN, DISPLAY_VSENSOR_ON);
#endif

#if defined(DISPLAY_PIN_RST) && DISPLAY_PIN_RST >= 0
  nrf_gpio_cfg_output(DISPLAY_PIN_RST);
  nrf_gpio_pin_clear(DISPLAY_PIN_RST);
  NRFX_DELAY_MS(10);
  nrf_gpio_pin_set(DISPLAY_PIN_RST);
  NRFX_DELAY_MS(20);
#endif

#if defined(DISPLAY_PIN_BL) && DISPLAY_PIN_BL >= 0
  nrf_gpio_cfg_output(DISPLAY_PIN_BL);
  nrf_gpio_pin_write(DISPLAY_PIN_BL, DISPLAY_BL_ON);
#endif

#endif
  tft_controller_init();
  if (display_failed) {
    return false;
  }
#ifdef DISPLAY_AUTO_DETECT
  nrf_gpio_pin_write(DISPLAY_PIN_BL, DISPLAY_BL_ON);
#endif
#endif
  display_present = true;
  return true;
}

#ifdef DISPLAY_CONTROLLER_SSD1681
#include "dfu_wait_labels.h"

enum { EPD_WIDTH = 192, EPD_HEIGHT = 176, EPD_ROW_BYTES = EPD_WIDTH / 8 };
static uint8_t epd_label;
static unsigned epd_shown;
static uint32_t epd_refresh_started;
static bool epd_refreshing;

static bool epd_busy(void) {
  // Allow BUSY to assert after Master Activation before another command.
  return (epd_refreshing && board_millis() - epd_refresh_started < 5) ||
         nrf_gpio_pin_read(DISPLAY_PIN_BUSY);
}

void screen_draw_drag(void) { epd_label = 1; }
void screen_draw_ble(void) { epd_label = 2; }

void board_display_poll(void) {
#ifdef DFU_EPD_COMPACT
  // Keep the transport label visible. The LED shows progress without
  // repeated full e-paper refreshes during the transfer.
  const unsigned frame = epd_label;
#else
  // Full e-paper refreshes are slow. Skip intermediate quarters while busy.
  const unsigned quarters = write_percent / 25;
  unsigned frame = epd_label + 2 * quarters;
  const dfu_ui_state_t state = ui_state;
  // Limit countdown updates to one per five seconds on e-paper.
  frame += 16 * state + 256 * ((dfu_usb_countdown + 4) / 5);
#endif
  if (!epd_label || display_failed || frame == epd_shown || epd_busy()) {
    return;
  }

  const uint8_t *label = dfu_wait_labels[epd_label - 1];
#ifndef DFU_EPD_COMPACT
  uint8_t columns_text[STATUS_WIDTH];
  status_columns(columns_text, state, board_millis());
#endif
  epd_shown = frame;
  // Keep SPIM EasyDMA command data in RAM.
  uint8_t output[] = {0xc7, 0, 0};
  uint8_t columns[] = {0, EPD_ROW_BYTES - 1};
  uint8_t rows[] = {0, 0, EPD_HEIGHT - 1, 0};
  uint8_t origin[] = {0, 0};
  const uint8_t entry_mode = 3, border = 5, temperature = 0x80, full_refresh = 0xf7;
  tft_cmd(0x01, output, sizeof(output));
  tft_cmd(0x3c, &border, 1);
  tft_cmd(0x18, &temperature, 1);
  tft_cmd(0x11, &entry_mode, 1);
  tft_cmd(0x44, columns, sizeof(columns));
  tft_cmd(0x45, rows, sizeof(rows));

#ifdef DFU_EPD_COMPACT
  enum { SCALE = 4 };
#else
  enum { SCALE = 3 };
#endif
  enum { TEXT_WIDTH = sizeof(dfu_wait_labels[0]) * SCALE,
         LEFT = (EPD_WIDTH - TEXT_WIDTH) / 2, TOP = (EPD_HEIGHT - 7 * SCALE) / 2 };
  // Initialize both RAM planes before the full refresh, using one row at a time.
  for (uint8_t command = 0x24; command <= 0x26; command += 2) {
    tft_cmd(0x4e, origin, 1);
    tft_cmd(0x4f, origin, 2);
    if (display_failed) {
      return;
    }
    tft_cs(false);
    tft_dc(false);
    if (!spi_write(_spim, &command, 1)) {
      return;
    }
    tft_dc(true);
    for (unsigned y = 0; y < EPD_HEIGHT; ++y) {
      uint8_t line[EPD_ROW_BYTES];
      memset(line, 0xff, sizeof(line));
      if (y - TOP < 7 * SCALE) {
        uint8_t const mask = 1u << ((y - TOP) / SCALE);
        for (unsigned x = 0; x < TEXT_WIDTH; ++x) {
          if (label[x / SCALE] & mask)
            line[(LEFT + x) / 8] &= ~(0x80u >> ((LEFT + x) % 8));
        }
      }
#ifndef DFU_EPD_COMPACT
      if (y - 136 < 8) {
        for (unsigned x = 0; x < STATUS_WIDTH; ++x) {
          if (columns_text[x] & (1u << (y - 136))) {
            const unsigned column = x + (EPD_WIDTH - STATUS_WIDTH) / 2;
            line[column / 8] &= ~(0x80u >> (column % 8));
          }
        }
      }
      if (quarters && y >= 116 && y < 124) {
        // Four 32-pixel sections with a one-pixel outline.
        memset(line + 4, 0, 16);
        if (y != 116 && y != 123) {
          memset(line + 4 + 4 * quarters, 0xff, 16 - 4 * quarters);
          line[19] &= 0xfe;
        }
      }
#endif
      if (!spi_write(_spim, line, sizeof(line))) {
        return;
      }
    }
    tft_cs(true);
  }

  // F7 powers down the analog section at the end of the refresh.
  tft_cmd(0x22, &full_refresh, 1);
  tft_cmd(0x20, NULL, 0);
  epd_refresh_started = board_millis();
  epd_refreshing = true;
}
#endif

void board_display_teardown(void) {
#ifdef DISPLAY_AUTO_DETECT
  if (!display_present) return;
#endif
#ifdef DISPLAY_CONTROLLER_SSD1681
  if (!display_failed && !epd_busy()) {
    const uint8_t sleep = 1;
    tft_cmd(0x10, &sleep, 1);
  }
#endif
  display_present = false;
  nrf_spim_disable(_spim);
#if defined(DISPLAY_AUTO_DETECT) && !defined(DISPLAY_CONTROLLER_SSD1681)
  display_probe_park();
#endif
}

#ifdef DFU_WAIT_SCREEN
void board_display_backlight(bool on) {
  if (display_failed) {
    return;
  }
#ifdef DISPLAY_AUTO_DETECT
  if (!display_present) return;
#endif
  nrf_gpio_pin_write(DISPLAY_PIN_BL, on ? DISPLAY_BL_ON : !DISPLAY_BL_ON);
}
#endif

#ifndef DISPLAY_CONTROLLER_SSD1681
static void tft_address(uint8_t command, uint16_t first, uint16_t last) {
  uint32_t range = __builtin_bswap32(((uint32_t)first << 16) | last);
  tft_cmd(command, (const uint8_t *)&range, sizeof(range));
}

static void tft_row(unsigned left, unsigned y, const uint8_t *line, unsigned width) {
#ifdef DISPLAY_CONTROLLER_NV3001B
  tft_address(0x2a, left, left + width - 1);
  tft_address(0x2b, y, y);
#else
  tft_address(0x2a, DISPLAY_COL_OFFSET + y, DISPLAY_COL_OFFSET + y);
  tft_address(0x2b, DISPLAY_ROW_OFFSET + left, DISPLAY_ROW_OFFSET + left + width - 1);
#endif
  tft_cmd(0x2c, line, 2 * width);
}

void board_display_status(const uint8_t *columns) {
  if (!display_present) {
    return;
  }
  // Hints and transfer status share a row, so a write hides the reset gesture.
  _Static_assert(STATUS_WIDTH <= DISPLAY_WIDTH, "status row must fit");
  enum { LEFT = (DISPLAY_WIDTH - STATUS_WIDTH) / 2, TOP = DISPLAY_HEIGHT * 4 / 5 - 4 };
  uint16_t row[STATUS_WIDTH];
  for (unsigned y = 0; y < 8; ++y) {
    for (unsigned x = 0; x < STATUS_WIDTH; ++x) {
      row[x] = columns[x] & (1u << y) ? 0xffff : 0;
    }
    tft_row(LEFT, TOP + y, (const uint8_t *)row, STATUS_WIDTH);
  }
}

static void board_display_progress(unsigned percent) {
#ifdef DISPLAY_AUTO_DETECT
  if (!display_present) {
    return;
  }
#endif
  if (display_failed) {
    return;
  }
  // Write just four scanlines below the existing instructions. The ST panels
  // use portrait controller coordinates for a landscape display.
  enum { LEFT = 10, WIDTH = DISPLAY_WIDTH - 2 * LEFT, TOP = DISPLAY_HEIGHT - 8 };
  uint8_t line[2 * WIDTH];
  memset(line, 0x18, sizeof(line));
  memset(line, 0xff, 2 * (WIDTH * percent / 100));
  for (unsigned y = TOP; y < TOP + 4; ++y) {
    tft_row(LEFT, y, line, WIDTH);
  }
#ifdef DFU_WAIT_SCREEN
  board_display_backlight(true);
#endif
}

void board_display_draw_line(uint16_t y, uint8_t const* buf, size_t nbytes) {
#ifdef DISPLAY_CONTROLLER_NV3001B
  // The renderer emits one vertical line at a time, in landscape coordinates.
  tft_address(0x2a, y, y);
  tft_address(0x2b, 0, DISPLAY_HEIGHT - 1);
#else
  tft_address(0x2a, DISPLAY_COL_OFFSET, DISPLAY_WIDTH);
  y += DISPLAY_ROW_OFFSET;
  tft_address(0x2b, y, y + 1);
#endif

  // command: memory write
  tft_cmd(0x2C, buf, nbytes);
}
#endif

#endif

#if defined(DFU_HAS_DISPLAY) && !defined(DISPLAY_CONTROLLER_SSD1681)
void board_display_poll(void) {
  static unsigned shown_frame;
  static unsigned shown;
  static uint32_t updated;
  const dfu_ui_state_t state = ui_state;
  const uint32_t now = board_millis();
  // Zero means no frame yet. A USB probe can fall back to BLE while idle.
  const unsigned frame = 1 + 2 * state + is_ota() + 64 * dfu_usb_countdown;
  const bool changed = frame != shown_frame;
  if (!changed && (state != DFU_UI_WRITE || write_percent == shown ||
                   (write_percent != 100 && now - updated < 100))) {
    return;
  }

  // Update the text at most once a second during a stream of writes.
  static uint32_t text_updated;
  if (changed || now - text_updated >= 1000) {
    uint8_t columns[STATUS_WIDTH];
    status_columns(columns, state, now);
    board_display_status(columns);
    text_updated = now;
    shown_frame = frame;
  }
  if (write_percent != shown || state == DFU_UI_ERASE) {
    board_display_progress(write_percent);
    shown = write_percent;
  }
  updated = now;
}
#endif

//--------------------------------------------------------------------+
// LED Indicator
//--------------------------------------------------------------------+
void pwm_teardown(NRF_PWM_Type* pwm) {
  pwm->TASKS_SEQSTART[0] = 0;
  pwm->ENABLE = 0;

  pwm->PSEL.OUT[0] = 0xFFFFFFFF;
  pwm->PSEL.OUT[1] = 0xFFFFFFFF;
  pwm->PSEL.OUT[2] = 0xFFFFFFFF;
  pwm->PSEL.OUT[3] = 0xFFFFFFFF;

  pwm->MODE = 0;
  pwm->COUNTERTOP = 0x3FF;
  pwm->PRESCALER = 0;
  pwm->DECODER = 0;
  pwm->LOOP = 0;
  pwm->SEQ[0].PTR = 0;
  pwm->SEQ[0].CNT = 0;
}

static uint16_t led_duty_cycles[PWM0_CH_NUM] = {0};

#if LEDS_NUMBER > PWM0_CH_NUM
#error "Only " PWM0_CH_NUM " concurrent status LEDs are supported."
#endif

void led_pwm_init(uint32_t led_index, uint32_t led_pin) {
  NRF_PWM_Type* pwm = NRF_PWM0;

  pwm->ENABLE = 0;

  nrf_gpio_cfg_output(led_pin);
  nrf_gpio_pin_write(led_pin, 1 - LED_STATE_ON);

  pwm->PSEL.OUT[led_index] = led_pin;

  pwm->MODE = PWM_MODE_UPDOWN_Up;
  pwm->COUNTERTOP = 0xff;
  pwm->PRESCALER = PWM_PRESCALER_PRESCALER_DIV_16;
  pwm->DECODER = PWM_DECODER_LOAD_Individual;
  pwm->LOOP = 0;

  pwm->SEQ[0].PTR = (uint32_t) (led_duty_cycles);
  pwm->SEQ[0].CNT = 4; // default mode is Individual --> count must be 4
  pwm->SEQ[0].REFRESH = 0;
  pwm->SEQ[0].ENDDELAY = 0;

  pwm->ENABLE = 1;

  pwm->EVENTS_SEQEND[0] = 0;
//  pwm->TASKS_SEQSTART[0] = 1;
}

void led_pwm_teardown(void) {
  pwm_teardown(NRF_PWM0);
}

void led_pwm_duty_cycle(uint32_t led_index, uint16_t duty_cycle) {
  led_duty_cycles[led_index] = duty_cycle;
  nrf_pwm_event_clear(NRF_PWM0, NRF_PWM_EVENT_SEQEND0);
  nrf_pwm_task_trigger(NRF_PWM0, NRF_PWM_TASK_SEQSTART0);
}

static uint32_t primary_cycle_length = 300;
#ifdef LED_SECONDARY_PIN
static uint32_t secondary_cycle_length;
#endif

void led_tick(void) {
  uint32_t millis = _systick_count;

#ifdef DFU_EPD_GPIO_LEDS
  unsigned const pulse = write_pulse_ticks;
  if (pulse) --write_pulse_ticks;
  nrf_gpio_pin_write(LED_PRIMARY_PIN, pulse <= 60 && ui_state < DFU_UI_RESTART);
  nrf_gpio_pin_write(LED_SECONDARY_PIN, (millis & 1023u) >= 100 && ui_state < DFU_UI_TIMEOUT);
#else
  uint32_t cycle = millis % primary_cycle_length;
  uint32_t half_cycle = primary_cycle_length / 2;
  if (cycle > half_cycle) {
    cycle = primary_cycle_length - cycle;
  }
  uint16_t duty_cycle = 0x4f * cycle / half_cycle;
#if LEDS_NUMBER > 0
  const dfu_ui_state_t state = ui_state;
  if (state == DFU_UI_RESTART || state == DFU_UI_SAVED) {
    duty_cycle = 0xff;
  } else if (state >= DFU_UI_TIMEOUT && state <= DFU_UI_STALLED) {
    // Groups of two flashes for timeouts, three for failed/interrupted updates.
    const unsigned phase = (millis / 128) % 16;
    const unsigned pulses = state == DFU_UI_TIMEOUT || state == DFU_UI_STALLED ? 2 : 3;
    duty_cycle = phase < pulses * 2 && phase % 2 == 0 ? 0xff : 0;
  } else if (state == DFU_UI_VERIFY) {
    // Verification takes priority over the last queued write pulse.
    duty_cycle = (millis & 256u) ? 0 : 0xff;
  } else if (state == DFU_UI_IDLE && dfu_boot_loop) {
    unsigned const phase = (millis / 128u) % 16u;
    duty_cycle = phase < 8 && !(phase & 1u) ? 0xff : 0;
  } else if (write_pulse_ticks) {
    // Full brightness for 60 ms, then a dark gap even on continuous writes.
    duty_cycle = write_pulse_ticks > 60 ? 0xff : 0;
    --write_pulse_ticks;
  } else if (state == DFU_UI_IDLE && primary_cycle_length == 1024) {
    // One short flash per second identifies BLE discovery on one-LED radios.
    duty_cycle = (millis & 1023u) < 100 ? 0xff : 0;
  }
#endif
  #if LED_STATE_ON == 1
  duty_cycle = 0xff - duty_cycle;
  #endif
  led_pwm_duty_cycle(LED_PRIMARY, duty_cycle);

  #ifdef LED_SECONDARY_PIN
  if (!secondary_cycle_length) {
    return;
  }
  cycle = millis % secondary_cycle_length;
  half_cycle = secondary_cycle_length / 2;
  if (cycle > half_cycle) {
      cycle = secondary_cycle_length - cycle;
  }
  duty_cycle = 0x8f * cycle / half_cycle;
  #if LED_STATE_ON == 1
  duty_cycle = 0xff - duty_cycle;
  #endif
  led_pwm_duty_cycle(LED_SECONDARY, duty_cycle);
  #endif
#endif
}

static uint32_t rgb_color;
#ifndef DFU_EPD_GPIO_LEDS
static bool temp_color_active = false;
#endif

void led_state(uint32_t state) {
  uint32_t new_rgb_color = rgb_color;
  uint32_t temp_color = 0;
  switch (state) {
    case STATE_USB_MOUNTED:
#ifdef DUAL_BLE_DFU
      dfu_current = (dfu_diagnostic_t){.transport = DFU_DIAG_USB};
#endif
      new_rgb_color = 0x00ff00;
      primary_cycle_length = 3000;
      break;

    case STATE_BOOTLOADER_STARTED:
    case STATE_USB_UNMOUNTED:
      new_rgb_color = 0xff0000;
      primary_cycle_length = 300;
      break;

    case STATE_WRITING_STARTED:
      // Keep the transport's idle rhythm between real write pulses.
      temp_color = 0xff0000;
      break;

    case STATE_WRITING_FINISHED:
      // Empty means to unset any temp colors.
      primary_cycle_length = 3000;
      break;

    case STATE_BLE_CONNECTED:
      board_dfu_status(DFU_UI_CONNECTED);
      primary_cycle_length = 3000;
      new_rgb_color = 0x0000ff;
      #ifdef LED_SECONDARY_PIN
      secondary_cycle_length = 3000;
      #endif
      break;

    case STATE_BLE_DISCONNECTED:
      // Secure can lose a link while the first object is still in RAM.
#ifdef DUAL_BLE_DFU
      // Closing a diagnostic-only connection must preserve the original cause.
      if (ui_state == DFU_UI_CONNECTED && secure_dfu_ble_link_used() && secure_dfu_ble_has_session())
        board_dfu_status(DFU_UI_LINK_LOST);
#endif
      if (ui_state == DFU_UI_CONNECTED) board_dfu_status(DFU_UI_IDLE);
      if (ui_state >= DFU_UI_ERASE && ui_state <= DFU_UI_VERIFY) board_dfu_status(DFU_UI_LINK_LOST);
      primary_cycle_length = 1024;
      new_rgb_color = 0xff00ff;
      #ifdef LED_SECONDARY_PIN
      secondary_cycle_length = 300;
      #endif
      break;

    default:
      break;
  }
#ifdef DFU_EPD_GPIO_LEDS
  (void) new_rgb_color;
  (void) temp_color;
#else
  uint8_t* final_color = NULL;
  new_rgb_color &= BOARD_RGB_BRIGHTNESS;
  if (temp_color != 0) {
    temp_color &= BOARD_RGB_BRIGHTNESS;
    final_color = (uint8_t*) &temp_color;
    temp_color_active = true;
  } else if (new_rgb_color != rgb_color) {
    final_color = (uint8_t*) &new_rgb_color;
    rgb_color = new_rgb_color;
  } else if (temp_color_active) {
    final_color = (uint8_t*) &rgb_color;
  }

#if defined(LED_NEOPIXEL) || defined(LED_RGB_RED_PIN) || defined(LED_APA102_CLK)
  if (final_color != NULL) {
    neopixel_write(final_color);
  }
#else
  (void) final_color;
#endif
#endif
}

#ifdef LED_NEOPIXEL

// WS2812B (rev B) timing is 0.4 and 0.8 us
#define MAGIC_T0H               6UL | (0x8000) // 0.375us
#define MAGIC_T1H              13UL | (0x8000) // 0.8125us
#define CTOPVAL                20UL            // 1.25us

#define BYTE_PER_PIXEL  3

static uint16_t pixels_pattern[NEOPIXELS_NUMBER * BYTE_PER_PIXEL * 8 + 2];

// use PWM1 for neopixel
void neopixel_init(void) {
  // To support both the SoftDevice + Neopixels we use the EasyDMA
  // feature from the NRF25. However this technique implies to
  // generate a pattern and store it on the memory. The actual
  // memory used in bytes corresponds to the following formula:
  //              totalMem = numBytes*8*2+(2*2)
  // The two additional bytes at the end are needed to reset the
  // sequence.
  NRF_PWM_Type* pwm = NRF_PWM1;

  // Set the wave mode to count UP
  // Set the PWM to use the 16MHz clock
  // Setting of the maximum count
  // but keeping it on 16Mhz allows for more granularity just
  // in case someone wants to do more fine-tuning of the timing.
  nrf_pwm_configure(pwm, NRF_PWM_CLK_16MHz, NRF_PWM_MODE_UP, CTOPVAL);

  // Disable loops, we want the sequence to repeat only once
  nrf_pwm_loop_set(pwm, 0);

  // On the "Common" setting the PWM uses the same pattern for the
  // for supported sequences. The pattern is stored on half-word of 16bits
  nrf_pwm_decoder_set(pwm, PWM_DECODER_LOAD_Common, PWM_DECODER_MODE_RefreshCount);

  // The following settings are ignored with the current config.
  nrf_pwm_seq_refresh_set(pwm, 0, 0);
  nrf_pwm_seq_end_delay_set(pwm, 0, 0);

  // The Neopixel implementation is a blocking algorithm. DMA
  // allows for non-blocking operation. To "simulate" a blocking
  // operation we enable the interruption for the end of sequence
  // and block the execution thread until the event flag is set by
  // the peripheral.
  //    pwm->INTEN |= (PWM_INTEN_SEQEND0_Enabled<<PWM_INTEN_SEQEND0_Pos);

  // PSEL must be configured before enabling PWM
  nrf_pwm_pins_set(pwm, (uint32_t[]) {LED_NEOPIXEL, 0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL});

  // Enable the PWM
  nrf_pwm_enable(pwm);
}

void neopixel_teardown(void) {
  uint8_t rgb[3] = {0, 0, 0};

  NRFX_DELAY_US(50);  // wait for previous write is complete
  neopixel_write(rgb);
  NRFX_DELAY_US(50);  // wait for this write
  pwm_teardown(NRF_PWM1);
}

// write 3 bytes color RGB to built-in neopixel
void neopixel_write(uint8_t* pixels) {
  // convert RGB to GRB
  uint8_t grb[BYTE_PER_PIXEL] = {pixels[1], pixels[2], pixels[0]};
  uint16_t pos = 0;    // bit position

  // Set all neopixel to same value
  for (uint16_t n = 0; n < NEOPIXELS_NUMBER; n++) {
    for (uint8_t c = 0; c < BYTE_PER_PIXEL; c++) {
      uint8_t const pix = grb[c];

      for (uint8_t mask = 0x80; mask > 0; mask >>= 1) {
        pixels_pattern[pos] = (pix & mask) ? MAGIC_T1H : MAGIC_T0H;
        pos++;
      }
    }
  }

  // Zero padding to indicate the end of sequence
  pixels_pattern[pos++] = 0 | (0x8000);    // Seq end
  pixels_pattern[pos++] = 0 | (0x8000);    // Seq end

  NRF_PWM_Type* pwm = NRF_PWM1;

  nrf_pwm_seq_ptr_set(pwm, 0, pixels_pattern);
  nrf_pwm_seq_cnt_set(pwm, 0, sizeof(pixels_pattern) / 2);
  nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND0);
  nrf_pwm_task_trigger(pwm, NRF_PWM_TASK_SEQSTART0);

  // blocking wait for sequence complete
  while (!nrf_pwm_event_check(pwm, NRF_PWM_EVENT_SEQEND0)) {}
  nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND0);
}

#endif

#ifdef LED_APA102_CLK
#define BYTE_PER_PIXEL  4

// 4 zero bytes are required to initiate update
#define PATTERN_SIZE() ((APA102_NUMBER*BYTE_PER_PIXEL) + 4)
// N/2 * 1 bits are required at the end
static uint8_t pixels_pattern[PATTERN_SIZE() + 4];

// use SPIM1 for dotstar
void neopixel_init(void) {
  NRF_SPIM_Type* spi = NRF_SPIM1;

  nrf_spim_disable(spi);

  nrf_gpio_pin_set(LED_APA102_CLK);

  nrf_gpio_cfg(LED_APA102_CLK,
                NRF_GPIO_PIN_DIR_OUTPUT,
                NRF_GPIO_PIN_INPUT_CONNECT,
                NRF_GPIO_PIN_NOPULL,
                NRF_GPIO_PIN_S0S1,
                NRF_GPIO_PIN_NOSENSE);

  nrf_gpio_pin_clear(LED_APA102_DATA);
  nrf_gpio_cfg_output(LED_APA102_DATA);

  nrf_spim_pins_set(spi, LED_APA102_CLK, LED_APA102_DATA, 0xFFFFFFFF);
  nrf_spim_frequency_set(spi, NRF_SPIM_FREQ_4M);
  nrf_spim_configure(spi, NRF_SPIM_MODE_3, NRF_SPIM_BIT_ORDER_MSB_FIRST);

  nrf_spim_orc_set(spi, 0);
  nrf_spim_tx_list_disable(spi);

  // Enable the spi
  nrf_spim_enable(spi);

  uint8_t rgb[3] = {0, 0, 0 };
  neopixel_write(rgb);
}

void neopixel_teardown(void) {
  uint8_t rgb[3] = {0, 0, 0 };
  neopixel_write(rgb);

  NRF_SPIM_Type* spi = NRF_SPIM1;
  nrf_spim_disable(spi);
}

// write 3 bytes color RGB to built-in neopixel
void neopixel_write (uint8_t *pixels) {
  NRF_SPIM_Type*  spi = NRF_SPIM1;

  //brightness, blue, green, red
  uint8_t bbgr[BYTE_PER_PIXEL] = {0xE0 | LED_APA102_BRIGHTNESS, pixels[0], pixels[1], pixels[2]};
  pixels_pattern[0] = 0;
  pixels_pattern[1] = 0;
  pixels_pattern[2] = 0;
  pixels_pattern[3] = 0;

  for (uint8_t i = 4; i < PATTERN_SIZE(); i+=4) {
    pixels_pattern[i] = bbgr[0];
    pixels_pattern[i+1] = bbgr[1];
    pixels_pattern[i+2] = bbgr[2];
    pixels_pattern[i+3] = bbgr[3];
  }

  pixels_pattern[PATTERN_SIZE()] = 0xff;
  pixels_pattern[PATTERN_SIZE()+1] = 0xff;
  pixels_pattern[PATTERN_SIZE()+2] = 0xff;
  pixels_pattern[PATTERN_SIZE()+3] = 0xff;

  nrf_spim_tx_buffer_set(spi, pixels_pattern, PATTERN_SIZE() + 4);
  nrf_spim_event_clear(spi, NRF_SPIM_EVENT_ENDTX);

  nrf_spim_task_trigger(spi, NRF_SPIM_TASK_START);

  while(!nrf_spim_event_check(spi, NRF_SPIM_EVENT_ENDTX));
}
#endif


#if defined(LED_RGB_RED_PIN) && defined(LED_RGB_GREEN_PIN) && defined(LED_RGB_BLUE_PIN)

#ifdef LED_SECONDARY_PIN
#error "Cannot use secondary LED at the same time as an RGB status LED."
#endif

#define LED_RGB_RED   1
#define LED_RGB_BLUE  2
#define LED_RGB_GREEN 3

void neopixel_init(void) {
  led_pwm_init(LED_RGB_RED, LED_RGB_RED_PIN);
  led_pwm_init(LED_RGB_GREEN, LED_RGB_GREEN_PIN);
  led_pwm_init(LED_RGB_BLUE, LED_RGB_BLUE_PIN);
}

void neopixel_teardown(void) {
  uint8_t rgb[3] = { 0, 0, 0 };
  neopixel_write(rgb);
  nrf_gpio_cfg_default(LED_RGB_RED_PIN);
  nrf_gpio_cfg_default(LED_RGB_GREEN_PIN);
  nrf_gpio_cfg_default(LED_RGB_BLUE_PIN);
}

// write 3 bytes color to a built-in neopixel
void neopixel_write (uint8_t *pixels) {
  led_pwm_duty_cycle(LED_RGB_RED, pixels[2]);
  led_pwm_duty_cycle(LED_RGB_GREEN, pixels[1]);
  led_pwm_duty_cycle(LED_RGB_BLUE, pixels[0]);
}
#endif

//--------------------------------------------------------------------+
// Display controller
//--------------------------------------------------------------------+

#ifdef DISPLAY_CONTROLLER_NV3001B
static void tft_controller_init(void) {
  // Heltec RadioCore T108 NV3001B panel setup (command, length, arguments).
  static const uint8_t init[] = {
    0xFF, 1, 0xA5,  0x41, 1, 0x00,  0x50, 1, 0x02,
    0x52, 1, 0x6E,  0x57, 1, 0x02,  0x46, 1, 0x11,
    0x47, 2, 0x00, 0x01,  0x8F, 2, 0x22, 0x03,  0x9A, 1, 0x78,
    0x9B, 1, 0x78,  0x9C, 1, 0xA0,  0x9D, 1, 0x17,
    0x9E, 1, 0xC1,  0x83, 1, 0x5A,  0x84, 1, 0xB6,
    0xFF, 1, 0xA5,  0x85, 1, 0x5F,  0x6E, 1, 0x0F,
    0x7E, 1, 0x0F,  0x60, 1, 0x00,  0x70, 1, 0x00,
    0x6D, 1, 0x33,  0x7D, 1, 0x37,  0x61, 1, 0x09,
    0x71, 1, 0x0A,  0x6C, 1, 0x2A,  0x7C, 1, 0x36,
    0x62, 1, 0x11,  0x72, 1, 0x10,  0x68, 1, 0x4E,
    0x78, 1, 0x4E,  0x66, 1, 0x36,  0x76, 1, 0x3C,
    0x1A, 1, 0x1C,  0x7B, 1, 0x14,  0x63, 1, 0x0D,
    0x73, 1, 0x0A,  0x6A, 1, 0x16,  0x7A, 1, 0x12,
    0x64, 1, 0x0B,  0x74, 1, 0x0A,  0x69, 1, 0x08,
    0x79, 1, 0x0A,  0x65, 1, 0x06,  0x75, 1, 0x07,
    0x67, 1, 0x23,  0x77, 1, 0x44,  0xE0, 1, 0x00,
    0xE9, 1, 0x30,  0xEB, 1, 0xB7,  0xEC, 1, 0x00,
    0xED, 1, 0x11,  0xF0, 1, 0xB7,  0x53, 1, 0x04,
    0x54, 1, 0x04,  0x55, 1, 0x40,  0x56, 1, 0x40,
    0xA0, 2, 0x60, 0x01,  0xA1, 1, 0x84,  0xA2, 1, 0x85,
    0xAB, 2, 0x00, 0x02,  0xAC, 2, 0x00, 0x06,  0xAD, 2, 0x00, 0x03,
    0xAE, 2, 0x00, 0x07,  0xC7, 1, 0x01,  0xB9, 1, 0x82,
    0xBA, 1, 0x83,  0xBB, 1, 0x00,  0xBC, 1, 0x81,
    0xBD, 1, 0x02,  0xBE, 1, 0x01,  0xBF, 1, 0x04,
    0xC0, 1, 0x03,  0xC8, 1, 0x55,  0xC9, 1, 0xC9,
    0xCA, 1, 0xC8,  0xCB, 1, 0xCB,  0xCC, 1, 0xCA,
    0xCD, 1, 0x55,  0xCE, 1, 0xCE,  0xCF, 1, 0xCD,
    0xD0, 1, 0xD0,  0xD1, 1, 0xCF,  0xF2, 1, 0x46,
    0xA8, 1, 0x04,  0xA9, 1, 0xB0,  0xAA, 1, 0xA3,
    0xB6, 1, 0x00,  0xB7, 1, 0xB0,  0xB8, 1, 0xA3,
    0xC4, 1, 0x03,  0xC5, 1, 0xB0,  0xC6, 1, 0xA3,
    0x80, 1, 0x10,  0xFF, 1, 0x00,  0x35, 1, 0x00,
  };
  tft_cmd(0x01, NULL, 0); // Software reset
  NRFX_DELAY_MS(120);
  for (size_t i = 0; i < sizeof(init);) {
    uint8_t command = init[i++];
    uint8_t count = init[i++];
    uint8_t args[2]; // SPIM EasyDMA reads command arguments from RAM.
    memcpy(args, init + i, count);
    tft_cmd(command, args, count);
    if (display_failed) {
      return;
    }
    i += count;
  }
  tft_cmd(0x11, NULL, 0); // Sleep out
  NRFX_DELAY_MS(120);
  uint8_t pixel_format = 0x05; // RGB565
  uint8_t orientation = 0xa0;  // Landscape 220 x 128
  tft_cmd(0x3a, &pixel_format, 1);
  tft_cmd(0x36, &orientation, 1);
  tft_cmd(0x29, NULL, 0); // Display on
  NRFX_DELAY_MS(10);
}
#endif

#if defined(DISPLAY_CONTROLLER_ST7789) || defined(DISPLAY_CONTROLLER_ST7735)

#define ST_CMD_DELAY 0x80 // special signifier for command lists

#define ST77XX_NOP 0x00
#define ST77XX_SWRESET 0x01
#define ST77XX_RDDID 0x04
#define ST77XX_RDDST 0x09

#define ST77XX_SLPIN 0x10
#define ST77XX_SLPOUT 0x11
#define ST77XX_PTLON 0x12
#define ST77XX_NORON 0x13

#define ST77XX_INVOFF 0x20
#define ST77XX_INVON 0x21
#define ST77XX_DISPOFF 0x28
#define ST77XX_DISPON 0x29
#define ST77XX_CASET 0x2A
#define ST77XX_RASET 0x2B
#define ST77XX_RAMWR 0x2C
#define ST77XX_RAMRD 0x2E

#define ST77XX_PTLAR 0x30
#define ST77XX_TEOFF 0x34
#define ST77XX_TEON 0x35
#define ST77XX_MADCTL 0x36
#define ST77XX_VSCSAD 0x37
#define ST77XX_COLMOD 0x3A

#define ST77XX_MADCTL_MY 0x80
#define ST77XX_MADCTL_MX 0x40
#define ST77XX_MADCTL_MV 0x20
#define ST77XX_MADCTL_ML 0x10
#define ST77XX_MADCTL_RGB 0x00

#define ST77XX_RDID1 0xDA
#define ST77XX_RDID2 0xDB
#define ST77XX_RDID3 0xDC
#define ST77XX_RDID4 0xDD

// Some ready-made 16-bit ('565') color settings:
#define ST77XX_BLACK 0x0000
#define ST77XX_WHITE 0xFFFF
#define ST77XX_RED 0xF800
#define ST77XX_GREEN 0x07E0
#define ST77XX_BLUE 0x001F
#define ST77XX_CYAN 0x07FF
#define ST77XX_MAGENTA 0xF81F
#define ST77XX_YELLOW 0xFFE0
#define ST77XX_ORANGE 0xFC00

#ifdef DISPLAY_CONTROLLER_ST7735
#define ST7735_FRMCTR1 0xB1
#define ST7735_FRMCTR2 0xB2
#define ST7735_FRMCTR3 0xB3
#define ST7735_INVCTR  0xB4
#define ST7735_PWCTR1  0xC0
#define ST7735_PWCTR2  0xC1
#define ST7735_PWCTR3  0xC2
#define ST7735_PWCTR4  0xC3
#define ST7735_PWCTR5  0xC4
#define ST7735_VMCTR1  0xC5
#define ST7735_GMCTRP1 0xE0
#define ST7735_GMCTRN1 0xE1
#endif

static void tft_controller_init(void) {
#ifdef DISPLAY_CONTROLLER_ST7735
  // Initialization sequence for the supported 160x80 ST7735S displays.
  uint8_t cmdinit_st7735[] = {
    #if !defined(DISPLAY_PIN_RST) || (DISPLAY_PIN_RST < 0)
    ST77XX_SWRESET, ST_CMD_DELAY, 150,
    #endif
    ST77XX_SLPOUT, ST_CMD_DELAY, 255,
    ST7735_FRMCTR1, 3, 0x01, 0x2C, 0x2D,
    ST7735_FRMCTR2, 3, 0x01, 0x2C, 0x2D,
    ST7735_FRMCTR3, 6, 0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D,
    ST7735_INVCTR, 1, 0x07,
    ST7735_PWCTR1, 3, 0xA2, 0x02, 0x84,
    ST7735_PWCTR2, 1, 0xC5,
    ST7735_PWCTR3, 2, 0x0A, 0x00,
    ST7735_PWCTR4, 2, 0x8A, 0x2A,
    ST7735_PWCTR5, 2, 0x8A, 0xEE,
    ST7735_VMCTR1, 1, 0x0E,
    ST77XX_INVOFF, 0,
    ST77XX_MADCTL, 1, DISPLAY_MADCTL,
    ST77XX_COLMOD, 1, 0x05,
    ST77XX_CASET, 4, 0x00, 0x00, 0x00, 0x4F,
    ST77XX_RASET, 4, 0x00, 0x00, 0x00, 0x9F,
    ST7735_GMCTRP1, 16,
      0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D,
      0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10,
    ST7735_GMCTRN1, 16,
      0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D,
      0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10,
    ST77XX_NORON, ST_CMD_DELAY, 10,
    ST77XX_DISPON, ST_CMD_DELAY, 100
  };

  size_t count = 0;
  while (count < sizeof(cmdinit_st7735)) {
    uint8_t const cmd = cmdinit_st7735[count++];
    uint8_t const cmd_arg = cmdinit_st7735[count++];
    uint8_t const has_delay = cmd_arg & ST_CMD_DELAY;
    uint8_t const narg = cmd_arg & ~ST_CMD_DELAY;

    tft_cmd(cmd, cmdinit_st7735 + count, narg);
    if (display_failed) {
      return;
    }
    count += narg;

    if (has_delay) {
      uint16_t delay = (uint16_t) cmdinit_st7735[count++];
      if (delay == 255) {
        delay = 500;
      }
      NRFX_DELAY_MS(delay);
    }
  }
#endif

#ifdef DISPLAY_CONTROLLER_ST7789
  // Init commands for 7789 screens
  uint8_t cmdinit_st7789[] = {
      #if !defined(DISPLAY_PIN_RST) || (DISPLAY_PIN_RST < 0)
      // Software reset if rst pin not available, no args, w/delay ~150 ms delay
      ST77XX_SWRESET, ST_CMD_DELAY, 150,
      #endif
      // Out of sleep mode, no args, w/delay 10 ms delay
      ST77XX_SLPOUT, ST_CMD_DELAY, 10,
      // Set color mode, 1 arg + delay: 16-bit color, 10 ms delay
      ST77XX_COLMOD, 1 + ST_CMD_DELAY, 0x55, 10,
      // Mem access ctrl (directions), 1 arg: Row/col addr, bottom-top refresh
      ST77XX_MADCTL, 1, DISPLAY_MADCTL,
      // Vertical Scroll Start Address of RAM
      // ST77XX_VSCSAD, 2, DISPLAY_VSCSAD >> 8, DISPLAY_VSCSAD & 0xFF,
      // Column addr set, 4 args, no delay: XSTART = 0, XEND = 240
      ST77XX_CASET, 4, 0x00, 0, 0, 240,
      // Row addr set, 4 args, no delay: YSTART = 0 YEND = 320
      ST77XX_RASET, 4, 0x00, 0, 320 >> 8, 320 & 0xFF,
      // Inversion on
      ST77XX_INVON, ST_CMD_DELAY, 10,
      // Normal display on, no args, w/delay 10 ms delay
      ST77XX_NORON, ST_CMD_DELAY, 10,
      // Main screen turn on, no args, delay 10 ms delay
      ST77XX_DISPON, ST_CMD_DELAY, 10
  };

  size_t count = 0;
  while (count < sizeof(cmdinit_st7789)) {
    uint8_t const cmd = cmdinit_st7789[count++];
    uint8_t const cmd_arg = cmdinit_st7789[count++];
    uint8_t const has_delay = cmd_arg & ST_CMD_DELAY;
    uint8_t const narg = cmd_arg & ~ST_CMD_DELAY;

    tft_cmd(cmd, cmdinit_st7789 + count, narg);
    if (display_failed) {
      return;
    }
    count += narg;

    if (has_delay) {
      uint16_t delay = (uint16_t) cmdinit_st7789[count++];
      if (delay == 255) {
        delay = 500; // If 255, delay for 500 ms
      }
      NRFX_DELAY_MS(delay);
    }
  }
#endif
}

#endif
