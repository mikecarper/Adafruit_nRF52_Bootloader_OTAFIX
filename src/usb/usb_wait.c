/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Mike Carper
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

#include "usb_wait.h"

#ifdef USB_WAIT_HOST_TEST

extern bool usb_wait_vbus_present(void);
extern void board_display_poll(void);
extern void usb_wait_task(void);
extern bool usb_wait_mounted(void);
extern void usb_wait_feed_watchdog(void);
extern void usb_wait_delay_ms(uint32_t delay_ms);
extern uint32_t board_millis(void);
extern bool usb_wait_ble_vbus(bool *present);

#else

#include "nrfx.h"
#include "nrf_usbd.h"
#include "watchdog.h"
#include "tusb.h"
#include "boards.h"
#include "nrf_soc.h"

static bool usb_wait_ble_vbus(bool *present) {
  uint32_t status;
  if (sd_power_usbregstatus_get(&status) != NRF_SUCCESS) return false;
  *present = (status & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
  return true;
}

static bool usb_wait_vbus_present(void) {
  return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
}

static void usb_wait_task(void) {
  tud_task();
}

static bool usb_wait_mounted(void) {
  return tud_mounted();
}

#define usb_wait_feed_watchdog otafix_watchdog_feed

static void usb_wait_delay_ms(uint32_t delay_ms) {
  NRFX_DELAY_MS(delay_ms);
}

#endif

static bool last_vbus, stable_vbus, watching, pending, wait_for_phone, grace;
static uint32_t last_sample_ms, disconnected_at;

void usb_wait_ble_disconnected(void) {
  disconnected_at = board_millis();
  grace = true;
  wait_for_phone = false;
}

void usb_wait_watch_insert(bool after_probe, bool expect_phone, bool reconnecting) {
  // Seed from the final probe sample so a cable inserted while BLE starts
  // is seen, but a charger that just timed out cannot trigger a reset loop.
  if (!after_probe) last_vbus = usb_wait_vbus_present();
  stable_vbus = last_vbus;
  pending = reconnecting && last_vbus;
  wait_for_phone = expect_phone;
  grace = false;
  if (reconnecting) usb_wait_ble_disconnected();
  last_sample_ms = board_millis();
  watching = true;
}

bool usb_wait_inserted(void) {
  if (!watching) return false;
  uint32_t const now = board_millis();
  if (now - last_sample_ms < 32u) return false;
  last_sample_ms = now;
  bool vbus;
  if (!usb_wait_ble_vbus(&vbus)) return false;
  bool const stable_change = vbus == last_vbus && vbus != stable_vbus;
  last_vbus = vbus;
  if (stable_change) pending = stable_vbus = vbus;
  if (grace && now - disconnected_at >= 60000u) grace = false;
  // Keep the cable pending until unplug or a successful handoff/reset. Only
  // report at the sampling interval and require the current VBUS reading too.
  return pending && vbus && !wait_for_phone && !grace;
}

uint8_t dfu_usb_countdown;

bool usb_wait_for_mount(uint32_t timeout_ms, bool manual) {
  // Allow time to plug in a cable after a button request. Automatic
  // recovery on battery needs only the shorter VBUS settling interval.
  uint32_t const start = board_millis();
  bool mounted;
  for (;;) {
    usb_wait_task();
    last_vbus = usb_wait_vbus_present();
    mounted = last_vbus && usb_wait_mounted();
    uint32_t elapsed = board_millis() - start;
    if (mounted || elapsed >= timeout_ms ||
        (!manual && !last_vbus && elapsed >= DFU_USB_VBUS_SETTLE_MS)) break;
#if defined(DFU_HAS_DISPLAY) || defined(USB_WAIT_HOST_TEST)
    if (manual) {
      dfu_usb_countdown = (timeout_ms - elapsed + 999) / 1000;
      board_display_poll();
    }
#endif
    usb_wait_feed_watchdog();
    usb_wait_delay_ms(1);
  }
  dfu_usb_countdown = 0;
  return mounted;
}
