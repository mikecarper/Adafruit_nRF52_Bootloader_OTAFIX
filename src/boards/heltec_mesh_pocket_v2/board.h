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

#ifndef _HELTEC_MESH_POCKET_V2_H
#define _HELTEC_MESH_POCKET_V2_H

#if !defined(OTAFIX_POCKET_V2_QUALIFICATION_ONLY) || OTAFIX_POCKET_V2_QUALIFICATION_ONLY != 1
  #error "MeshPocket V2 requires an explicit qualification build"
#endif

// Heltec HT-mesh-pocket-v2 has no user LED. The original board's LED pin
// P0.13 is I2C SDA here. Leave the panel and power-bank controls untouched.
#define LEDS_NUMBER      0
#define NEOPIXELS_NUMBER 0

#define BUTTON_DFU          PINNUM(1, 10)
#define BUTTON_DFU_OTA      BUTTON_DFU
#define BUTTON_PULL         NRF_GPIO_PIN_PULLUP
#define USB_DATA_SWITCH_PIN PINNUM(0, 20)

#define BLEDIS_MANUFACTURER "Heltec Automation"
#define BLEDIS_MODEL        "MeshPocket V2"

// Heltec_nRF52 boards.txt HT-mesh-pocket-v2.vid.1/pid.1 defines the stock
// bootloader ID. Both revisions share it, so retain a distinct BLMF name.
#define USB_DESC_VID          0x239A
#define USB_DESC_UF2_PID      0x0071
#define USB_DESC_CDC_ONLY_PID 0x0071

#define UF2_PRODUCT_NAME "Heltec MeshPocket V2"
#define UF2_VOLUME_LABEL "MESHPOCKV2"
#define UF2_BOARD_ID     "Heltec-Mesh-Pocket-V2"
#define UF2_INDEX_URL    "https://wiki.heltec.org/docs/devices/open-source-hardware/nrf52840-series/meshpocket-v2/meshtastic"

#endif
