/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020 Yihui Xiong for Makerdiary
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

#ifndef _T1000_E_H
#define _T1000_E_H

// Normalize Thumb call targets for the packed bootloader's DEFLATE stream.
#define OTAFIX_PACK_THUMB_CALLS 1

/*------------------------------------------------------------------*/
/* LED
 *------------------------------------------------------------------*/
#define LEDS_NUMBER     1
#define LED_PRIMARY_PIN PINNUM(0, 24) // Green
#define LED_STATE_ON    0

/*------------------------------------------------------------------*/
/* BUTTON
 *------------------------------------------------------------------*/
// P0.06 is active HIGH; P0.18 is RESET, not a second user button. A brief
// wake-up press belongs to the application. Hold through boot for 3 seconds
// to offer USB recovery first, using the existing bounded USB/BLE fallback.
// See Meshtastic OTAFIX commit 0f415c3ee26816ad52a7587b3d6cdd30547987ec.
#define BUTTON_DFU           PINNUM(0, 6)
#define BUTTON_PULL          NRF_GPIO_PIN_PULLDOWN
#define BUTTON_DFU_DELAY_MS  3000
#define BUTTON_DFU_PROBE_USB 1
// A held wake from System OFF can override the application's one-shot DFU skip.
#define BUTTON_DFU_SKIP_HOLD 1

//--------------------------------------------------------------------+
// BLE OTA
//--------------------------------------------------------------------+
#define BLEDIS_MANUFACTURER "Seeed Studio"
#define BLEDIS_MODEL        "T1000-E"

//--------------------------------------------------------------------+
// USB
//--------------------------------------------------------------------+
#define USB_DESC_VID          0x2886
#define USB_DESC_UF2_PID      0x0057
#define USB_DESC_CDC_ONLY_PID 0x0057

//--------------------------------------------------------------------+
// UF2
//--------------------------------------------------------------------+
#define UF2_PRODUCT_NAME "Seeed T1000-E for Meshtastic"
#define UF2_VOLUME_LABEL "T1000-E"
#define UF2_BOARD_ID     "nRF52840-T1000-E-v1"
#define UF2_INDEX_URL    "https://www.seeedstudio.com/SenseCAP-Card-Tracker-T1000-E-for-Meshtastic-p-5913.html"


#endif /* _T1000_E_H */
