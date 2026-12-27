// Standard internal repeater capability. The board ID is fixed at build
// time. Only the S140 image and its compressed representation are pinned.
#pragma once

#define MOTA_STANDARD_PACK 1
#define MOTA_RESIDENT_BOARD MOTA_RESIDENT_BUILD_BOARD
#define MOTA_PACK_TARGET (MOTA_RESIDENT_BOARD + 0x10u)
#define MOTA_PREAPP_PAGES 37
#define MOTA_RESIDENT_PREAPP_PAGES 37
#define MOTA_RESIDENT_BRIDGE 1
#define MOTA_GP37_FIELD 1
#define MOTA_GP37_RECOVERY 1
#define MOTA_GP37_LOCAL_PACK 1
#define MOTA_GP37_RETAIN_LOW_RAM 1
#define MOTA_RESIDENT_S140_SHA { \
  0x2e,0x31,0xca,0x4b,0xcb,0x7d,0x24,0x36,0x8e,0x9c,0xcc,0x1c,0x26,0xb6,0xd0,0xf4, \
  0x0b,0x7a,0xea,0x26,0x89,0x61,0xfe,0x88,0x36,0xf9,0x3a,0x70,0xbe,0x57,0x66,0x95 }

#if !defined(OTA_DELTA_HOST_TEST) && (MOTA_SOFTDEVICE_FAMILY != 140 || MOTA_SOFTDEVICE_FWID != 0xB6)
  #error "Standard compression requires S140 6.1.1"
#endif
