#ifndef OTAFIX_SECURE_DFU_BLE_H
#define OTAFIX_SECURE_DFU_BLE_H
#include "ble_dfu.h"
#include "secure_dfu.h"

extern bool dfu_legacy_only;

uint32_t secure_dfu_ble_init(ble_dfu_t *service);
void     secure_dfu_ble_event(ble_dfu_t *service, ble_evt_t *event);
void     secure_dfu_ble_poll(ble_dfu_t *service);
bool     secure_dfu_ble_has_session(void);
bool     secure_dfu_ble_link_used(void);
bool     secure_dfu_ble_waiting_for_receipt(void);
bool     secure_dfu_ble_claim_legacy(void);
bool     secure_dfu_ble_legacy_active(void);
bool     secure_dfu_ble_request_mode(const ble_gatts_evt_write_t *write);
uint8_t *secure_dfu_ble_legacy_reply(uint8_t length);
uint32_t dfu_secure_start(uint32_t size, const uint8_t digest[32], bool bootloader);
#ifdef SECURE_DFU_BOOTLOADER
bool secure_dfu_ble_bootloader_ready(void);
#endif
void     dfu_secure_activity(void);
void     dfu_secure_connection_policy(bool writing);

#endif
