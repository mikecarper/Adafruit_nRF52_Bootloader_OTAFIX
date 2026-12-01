#ifndef THINKNODE_M4_BOARD_H
#define THINKNODE_M4_BOARD_H

#if !defined(OTAFIX_M4_COMPILE_ONLY) || OTAFIX_M4_COMPILE_ONLY != 1
  #error "ThinkNode M4 requires an explicit qualification build"
#endif

// Both application variants use P0.04 as the active-low user button.
// Use internal staging while the external flash wiring is unverified.
#define LEDS_NUMBER    0
#define BUTTON_DFU     PINNUM(0, 4)
#define BUTTON_DFU_OTA PINNUM(0, 4)
#define BUTTON_PULL    NRF_GPIO_PIN_PULLUP

// The factory application UF2 does not supply a bootloader USB descriptor.
#define USB_DESC_VID          0x0000
#define USB_DESC_UF2_PID      0x0000
#define USB_DESC_CDC_ONLY_PID 0x0000
#define CFG_UF2_BOARD_APP_ID  0x00000000

#define BLEDIS_MANUFACTURER "ELECROW"
#define BLEDIS_MODEL        "ThinkNode M4 DRAFT"
#define UF2_PRODUCT_NAME   "ThinkNode M4 DRAFT - DO NOT FLASH"
#define UF2_VOLUME_LABEL   "M4DRAFT"
#define UF2_BOARD_ID       "nRF52840-ThinkNodeM4-DRAFT"
#define UF2_INDEX_URL      "https://www.elecrow.com"

#endif // THINKNODE_M4_BOARD_H
