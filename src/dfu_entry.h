#pragma once

#include <stdint.h>
#include <stdbool.h>

// One retained word immediately below the BLE peer record. Only MAGIC is a
// completed double reset at the point where check_dfu_mode reads the word.
#define DFU_DBL_RESET_MEM   0x20007F7Cu
#define DFU_DBL_RESET_FRESH 0x005A1AD2u
#define DFU_DBL_RESET_MIXED 0x005A1AD3u
#define DFU_DBL_RESET_EARLY 0x005A1AD4u
#define DFU_DBL_RESET_MAGIC 0x005A1AD5u
#define DFU_DBL_RESET_APP   0x4EE5677Eu

_Static_assert(DFU_DBL_RESET_MIXED == DFU_DBL_RESET_FRESH + 1u &&
                   DFU_DBL_RESET_EARLY == DFU_DBL_RESET_MIXED + 1u &&
                   DFU_DBL_RESET_MAGIC == DFU_DBL_RESET_EARLY + 1u,
               "packed reset markers must remain contiguous");

static inline bool dfu_packed_pin_reset_seen(uint32_t marker) {
#ifdef OTAFIX_PACKED_CODE
  return marker - DFU_DBL_RESET_FRESH <= DFU_DBL_RESET_MAGIC - DFU_DBL_RESET_FRESH;
#else
  (void)marker;
  return false;
#endif
}

// Adafruit BLEDfu direct-jumps from the application with this magic. A hardware
// reset is required before DFU so bootloader-installed ACL/BPROT protection no
// longer covers the bootloader settings page.
#define DFU_MAGIC_OTA_APPJUM 0xB1u
#define DFU_MAGIC_OTA_RESET  0xA8u
// One boot with only the Legacy Bluetooth service. Never stored in settings.
#define DFU_MAGIC_OTA_LEGACY 0x72u
// One launch after an approved utility transfer. Consumed before app entry.
#define DFU_MAGIC_RUN_UTILITY 0x6Fu
// Internal transport handoff after USB is plugged into BLE recovery.
#define DFU_MAGIC_OTA_USB    0xAAu
// A Legacy link dropped and needs a clean stack. Let the phone return before USB.
#define DFU_MAGIC_OTA_RESUME 0xABu

// Set only between entering the stack and starting advertising. Preserve
// RAK's watchdog and retry bits. A normal app entry has no hint to restore.
#define DFU_MAGIC_OTA_START_BIT  0x10u
#define DFU_MAGIC_OTA_START_APP  0xBAu
#define DFU_MAGIC_OTA_WDT        0x04u
#define DFU_MAGIC_OTA_PHASE_BITS (DFU_MAGIC_OTA_WDT | 1u)

static inline uint32_t dfu_ble_start_marker(uint32_t magic) {
  if (magic == 0) {
    return DFU_MAGIC_OTA_START_APP;
  }
  return (magic & ~DFU_MAGIC_OTA_PHASE_BITS) == DFU_MAGIC_OTA_RESET ? magic | DFU_MAGIC_OTA_START_BIT : magic;
}

static __attribute__((noinline, unused)) bool dfu_ble_start_interrupted(uint32_t magic) {
  return magic == DFU_MAGIC_OTA_START_APP ||
         (magic & ~DFU_MAGIC_OTA_PHASE_BITS) == (DFU_MAGIC_OTA_RESET | DFU_MAGIC_OTA_START_BIT);
}

// Retain the BLE phase and watchdog ownership across software resets.
// The retry phase is also used by RAK4631 HardFault recovery.
#define DFU_MAGIC_OTA_RETRY 0xA9u
#define DFU_MAGIC_OTA_MASK  0x07u

static inline bool dfu_ble_recovery_magic(uint32_t magic) {
  return (magic & ~DFU_MAGIC_OTA_MASK) == DFU_MAGIC_OTA_RESET;
}

static inline uint8_t dfu_entry_reset_magic(uint8_t gpregret) {
  return gpregret == DFU_MAGIC_OTA_APPJUM ? DFU_MAGIC_OTA_RESET : gpregret;
}

static inline uint32_t dfu_ble_watchdog_bit(uint32_t magic) {
  return dfu_ble_recovery_magic(magic) ? (magic & DFU_MAGIC_OTA_WDT) : 0u;
}

static inline uint32_t dfu_ble_recovery_reset_magic(uint32_t previous) {
  return DFU_MAGIC_OTA_RESET | dfu_ble_watchdog_bit(previous);
}

typedef enum {
  DFU_SINGLE_BUTTON_UNCHANGED,
  DFU_SINGLE_BUTTON_USB,
  DFU_SINGLE_BUTTON_BLE,
  DFU_SINGLE_BUTTON_USB_PROBE,
} dfu_single_button_route_t;

// Opt-in policy for carriers whose one real button requests USB when a host is
// present, but must still offer battery-only BLE recovery. The bounded USB
// probe owns VBUS settling/enumeration; do not sample cold VBUS once here.
static inline dfu_single_button_route_t dfu_entry_single_button_route(
  bool explicit_ble, bool explicit_usb, bool double_reset, bool button_held) {
  if (explicit_ble) return DFU_SINGLE_BUTTON_BLE;
  if (explicit_usb || double_reset) return DFU_SINGLE_BUTTON_USB;
  return button_held ? DFU_SINGLE_BUTTON_USB_PROBE : DFU_SINGLE_BUTTON_UNCHANGED;
}
