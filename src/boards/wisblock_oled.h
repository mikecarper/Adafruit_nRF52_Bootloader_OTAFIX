// Optional 128x64 OLED on WB_I2C1. WB_IO2 also powers other WisBlock slots.
#if defined(OTAFIX_PACKED_CODE) && !defined(DFU_HEADLESS)
#define DFU_RAK_OLED 1
#define DISPLAY_PIN_SDA _PINNUM(0, 13)
#define DISPLAY_PIN_SCL _PINNUM(0, 14)
#define DISPLAY_VSENSOR_PIN _PINNUM(1, 2)
#endif
