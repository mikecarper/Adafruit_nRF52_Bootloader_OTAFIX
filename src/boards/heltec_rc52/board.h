#ifndef HELTEC_RC52_BOARD_H
#define HELTEC_RC52_BOARD_H

#if !defined(OTAFIX_RC52_COMPILE_ONLY) || OTAFIX_RC52_COMPILE_ONLY != 1
  #error "Heltec RC52 requires an explicit qualification build"
#endif

// Heltec's RadioCore library documents this active-low user button.
#define LEDS_NUMBER    0
#define BUTTON_DFU     PINNUM(1, 10)
#define BUTTON_DFU_OTA PINNUM(1, 10)
#define BUTTON_PULL    NRF_GPIO_PIN_PULLUP

// Dedicated T108 display header, as wired by Heltec's RadioCore library.
#ifndef DFU_HEADLESS
#define DISPLAY_CONTROLLER_NV3001B
#define DISPLAY_AUTO_DETECT   1
#define DFU_WAIT_SCREEN       1
#define DISPLAY_PIN_CS        PINNUM(1, 4)
#define DISPLAY_PIN_RST       PINNUM(0, 10)
#define DISPLAY_PIN_DC        PINNUM(0, 28)
#define DISPLAY_PIN_SCK       PINNUM(0, 30)
#define DISPLAY_PIN_MOSI      PINNUM(1, 2)
#define DISPLAY_VSENSOR_PIN   PINNUM(1, 13)
#define DISPLAY_VSENSOR_ON    0
#define DISPLAY_PIN_BL        PINNUM(0, 9)
#define DISPLAY_BL_ON         1
#define DISPLAY_WIDTH         220
#define DISPLAY_HEIGHT        128
#endif

// The vendor BSP lists USB IDs, but the factory DFU descriptor is unverified.
#define USB_DESC_VID          0x0000
#define USB_DESC_UF2_PID      0x0000
#define USB_DESC_CDC_ONLY_PID 0x0000
#define CFG_UF2_BOARD_APP_ID  0x00000000

#define BLEDIS_MANUFACTURER "Heltec Automation"
#define BLEDIS_MODEL        "Heltec RC52 DRAFT"
#define UF2_PRODUCT_NAME   "Heltec RC52 DRAFT - DO NOT FLASH"
#define UF2_VOLUME_LABEL   "RC52DRAFT"
#define UF2_BOARD_ID       "nRF52840-Heltec-RC52-DRAFT"
#define UF2_INDEX_URL      "https://heltec.org/project/rc52/"

#endif // HELTEC_RC52_BOARD_H
