#!/usr/bin/env python3
"""Exercise real Nordic transport, SLIP codec and buffer pool over a fake CDC port."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from ble_recovery_test import function


ROOT = Path(__file__).resolve().parents[1]
LIB = ROOT / "lib/sdk/components/libraries"
CC = os.environ.get("CC", "gcc")

PLATFORM = r'''
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define NRF_USBD 1
#define CFG_TUD_MSC 1
#define NRF_MODULE_ENABLED(module) 1
enum { NRF_SUCCESS, NRF_ERROR_NO_MEM, NRF_ERROR_BUSY, NRF_ERROR_INVALID_STATE,
       NRF_ERROR_INVALID_ADDR, NRF_ERROR_NULL, NRF_ERROR_INTERNAL, NRF_ERROR_DATA_SIZE };
#define __INLINE inline
#define __ALIGN(n) __attribute__((aligned(n)))
#define APP_ERROR_CHECK(x) assert((x) == NRF_SUCCESS)
#define APP_ERROR_CHECK_BOOL(x) assert(x)
#define APP_ERROR_HANDLER(code) assert(!"unexpected transport error")
#define VERIFY_SUCCESS(x) do { if ((x) != NRF_SUCCESS) return (x); } while (0)
#define UNUSED_VARIABLE(x) (void)(x)
#define ROUNDED_DIV(x,y) (((x) + (y)/2)/(y))
#define HCI_RX_BUF_SIZE 256
#define HCI_RX_BUF_QUEUE_SIZE 4
#define HCI_TX_BUF_SIZE 256
#define HCI_UART_BAUDRATE 30801920
#define HCI_MAX_PACKET_SIZE_IN_BITS 2048
#define APP_TIMER_TICKS(n) (n)
#define APP_TIMER_MODE_REPEATED 1
#define APP_TIMER_DEF(name) static int name
static inline unsigned app_timer_create(int *id, unsigned mode, void (*fn)(void *)) {
  (void)id; (void)mode; (void)fn; return NRF_SUCCESS;
}
static inline unsigned app_timer_stop(int id) { (void)id; return NRF_SUCCESS; }
static inline unsigned app_timer_start(int id, unsigned ticks, void *p) {
  (void)id; (void)ticks; (void)p; return NRF_SUCCESS;
}
static inline uint16_t uint16_decode(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }
static inline void uint16_encode(uint16_t v, uint8_t *p) { p[0] = v; p[1] = v >> 8; }
unsigned tud_cdc_available(void);
int32_t tud_cdc_read_char(void);
bool tud_cdc_write_char(char byte);
void tud_cdc_read_flush(void);
'''


class HciDfuWireTests(unittest.TestCase):
    def test_stock_and_receive_only(self):
        with tempfile.TemporaryDirectory() as temp:
            d = Path(temp)
            (d / "sdk_common.h").write_text(PLATFORM)
            for header in ("app_uart.h", "nrf_error.h", "app_timer.h", "app_error.h", "tusb.h"):
                (d / header).write_text('#include "sdk_common.h"\n')
            (d / "dfu_types.h").write_text("#define DATA_PACKET 4\n")
            boot = (ROOT / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
            (d / "capability_reply.inc").write_text(function(boot, "uint8_t const *bootloader_dfu_capability_reply(void)"))
            profiles = [
                (False, False, [], 1),
                (True, False, ["MOTA_TRACKER_SLOT=0x55"], 3),
                (True, False, ["MOTA_TRACKER_SLOT=0x55", "BUTTON_DFU=2"], 7),
                (True, False, ["MOTA_TRACKER_SLOT=0x55", "BUTTON_DFU_OTA=2", "DFU_BUTTON_UNCONNECTED=1"], 3),
                (True, False, ["MOTA_TRACKER_SLOT=0x55", "BUTTON_DFU=2", "SIGNED_FW=1"], 1),
                (True, False, ["MOTA_TRACKER_SLOT=0x55", "BUTTON_DFU=2", "RECOVERY_ALLOW_ALL_BOARDS=1"], 1),
                (False, True, [], 1),
            ]
            for receive_only, uart_pacing, defines, mask in profiles:
                with self.subTest(defines=defines, receive_only=receive_only, uart_pacing=uart_pacing):
                    flags = ["-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                             "-I", str(d), "-I", str(ROOT / "src"),
                             "-I", str(LIB / "hci"), "-I", str(LIB / "crc16")]
                    if receive_only:
                        flags += ["-DHCI_DFU_RECEIVE_ONLY=1"]
                    flags += ["-D" + define for define in defines] + [f"-DEXPECT_CONTROLS={mask}"]
                    if uart_pacing:
                        flags += ["-DNRF52832_XXAA"]
                    out = d / ("wire.exe" if os.name == "nt" else "wire")
                    subprocess.run([CC, *flags, str(ROOT / "test/fixtures/hci_dfu_wire.c"),
                                    *(str(LIB / "hci" / source) for source in
                                      ("hci_slip.c", "hci_transport.c", "hci_mem_pool.c")),
                                    str(LIB / "crc16/crc16.c"), "-o", str(out)], check=True)
                    subprocess.run([str(out)], check=True, timeout=5)
                    for api in ("tx_alloc", "tx_free", "tx_done_register", "pkt_write"):
                        probe = '#include "hci_transport.h"\nvoid f(void) { (void)hci_transport_' + api + '; }'
                        result = subprocess.run([CC, *flags, "-fsyntax-only", "-x", "c", "-"],
                                                input=probe, text=True, capture_output=True)
                        self.assertEqual(result.returncode == 0, not receive_only, result.stderr)


if __name__ == "__main__":
    unittest.main()
