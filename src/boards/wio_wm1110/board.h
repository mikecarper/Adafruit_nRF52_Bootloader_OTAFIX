#pragma once

// Seeed Wio-WM1110 Dev Kit (SDK carrier). The CH340C owns the USB
// connector. SWD provisions the complete image and remains the wired rescue.
#define OTAFIX_SWD_ONLY       1
#define DEFAULT_TO_OTA_DFU    1
#define LEDS_NUMBER           2
#define LED_PRIMARY_PIN       PINNUM(0, 13)
#define LED_SECONDARY_PIN     PINNUM(0, 14)
#define LED_STATE_ON          1
#define BUTTON_DFU            PINNUM(0, 23)
#define BUTTON_DFU_OTA        BUTTON_DFU
#define BUTTON_PULL           NRF_GPIO_PIN_PULLUP
#define BLEDIS_MANUFACTURER   "Seeed Studio"
#define BLEDIS_MODEL          "Wio-WM1110 Dev Kit"

// Private OTAFIX identity only. The SDK carrier has no native USB route.
#if !defined(OTAFIX_WM1110_SWD) || OTAFIX_WM1110_SWD != 1
#error "WM1110 requires the explicit SWD provisioning profile"
#endif
#define OTAFIX_SWD_BOARD_ID   0x574D1110u
#define CFG_UF2_BOARD_APP_ID  OTAFIX_SWD_BOARD_ID
#define USB_DESC_VID          0x0000
#define USB_DESC_UF2_PID      0x0000
#define USB_DESC_CDC_ONLY_PID 0x0000
#define UF2_PRODUCT_NAME      "Wio-WM1110 SWD"
#define UF2_VOLUME_LABEL      "WM1110"
#define UF2_BOARD_ID          "nRF52840-Wio-WM1110-SDK"
#define UF2_INDEX_URL         "https://wiki.seeedstudio.com/Wio-WM1110_Dev_Kit/Introduction/"
