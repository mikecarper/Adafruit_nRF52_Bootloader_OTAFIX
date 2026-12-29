// Standard internal repeater capability. The board ID is fixed at build
// time. Only the S140 image and its compressed representation are pinned.
#pragma once

#define MOTA_STANDARD_PACK 1
#if defined(MOTA_PACK_TARGET)
  #define MOTA_RESIDENT_BUILD_BOARD (MOTA_PACK_TARGET - 0x10u)
#elif defined(OTA_DELTA_HOST_TEST)
  #define MOTA_PACK_TARGET (MOTA_RESIDENT_BUILD_BOARD + 0x10u)
#else
  #error "Missing SD06 application target"
#endif
#define MOTA_RESIDENT_BOARD MOTA_RESIDENT_BUILD_BOARD
// RAK4631 Auto and T-Echo Lite use the paired receiver for the encoding
// pass only. Retain both DFU services, displays and storage drivers.
#if MOTA_PACK_TARGET == 0x5A463120 || MOTA_PACK_TARGET == 0x5A100420
  #define MOTA_RECEIVER_ENCODER 1
  #define GP37_ENCODE_ACTIVE 0x61u
#endif
#define MOTA_RESIDENT_PREAPP_PAGES MOTA_PREAPP_PAGES
#define MOTA_RESIDENT_BRIDGE 1
#define MOTA_GP37_FIELD 1
#define MOTA_GP37_RECOVERY 1
#define MOTA_GP37_LOCAL_PACK 1
#define MOTA_GP37_RETAIN_LOW_RAM 1
#if MOTA_SOFTDEVICE_FWID == 0x0123
  #define MOTA_PREAPP_PAGES 38
  #define MOTA_RESIDENT_S140_SHA { \
    0x52,0x10,0x2c,0x1f,0x53,0x00,0x69,0x39,0x54,0x31,0xda,0xb6,0x26,0xcf,0x61,0x83, \
    0x10,0xdd,0x54,0xce,0x57,0x9b,0x8b,0xf2,0x5a,0xba,0x19,0x08,0x52,0x6a,0xfd,0x0b }
#else
#define MOTA_PREAPP_PAGES 37
#define MOTA_RESIDENT_S140_SHA { \
  0x2e,0x31,0xca,0x4b,0xcb,0x7d,0x24,0x36,0x8e,0x9c,0xcc,0x1c,0x26,0xb6,0xd0,0xf4, \
  0x0b,0x7a,0xea,0x26,0x89,0x61,0xfe,0x88,0x36,0xf9,0x3a,0x70,0xbe,0x57,0x66,0x95 }
#endif

#if !defined(OTA_DELTA_HOST_TEST) && (MOTA_SOFTDEVICE_FAMILY != 140 || (MOTA_SOFTDEVICE_FWID != 0xB6 && MOTA_SOFTDEVICE_FWID != 0x0123))
  #error "Standard compression requires S140 6.1.1 or 7.3.0"
#endif
