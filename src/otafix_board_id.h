#pragma once

// Include after the board definitions. Wired USB targets keep their
// deployed VID/PID identity. SWD-only boards use a private manifest key.
#if defined(OTAFIX_SWD_ONLY)
#if !defined(OTAFIX_SWD_BOARD_ID) || USB_DESC_VID || USB_DESC_UF2_PID || USB_DESC_CDC_ONLY_PID
#error "SWD-only targets require a private OTAFIX key and no USB identity"
#endif
#define OTAFIX_BOARD_ID OTAFIX_SWD_BOARD_ID
#else
#define OTAFIX_BOARD_ID (((uint32_t)USB_DESC_VID << 16) | USB_DESC_UF2_PID)
#endif
