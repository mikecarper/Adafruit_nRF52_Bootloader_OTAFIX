/* Production service registration, advertising, and event dispatch share a
 * simulated SoftDevice GATT database. Handles are allocated in SDK order. */
#include <assert.h>
#include <string.h>
#include "secure_dfu_ble.h"

#define DEVICE_NAME "TOWER_V2_OTA"
#define BLEDIS_MANUFACTURER "Example"
#define BLEDIS_MODEL DEVICE_NAME
#define BLEDIS_FW_VERSION "test"
#define DFU_REVISION 1
#define APP_ERROR_CHECK(err) assert((err) == NRF_SUCCESS)

bool dfu_legacy_only;
static ble_dfu_t m_dfu, m_secure_dfu;
static uint8_t bases[2][16];
static unsigned base_count, service_count, next_handle = 0x000e;
static unsigned legacy_control, legacy_packets, auth_status, receipts;
static uint8_t reply[15];
static unsigned reply_len;
static bool subscribed;
static uint16_t services[3], notification_handle;

static void on_dfu_evt(ble_dfu_t *service, ble_dfu_evt_t *evt) {
    assert(service == &m_dfu);
    if (evt->ble_dfu_evt_type == BLE_DFU_BYTES_RECEIVED_SEND) {
        ++legacy_control;
        assert(ble_dfu_bytes_rcvd_report(service, 0) == NRF_SUCCESS);
    } else {
        assert(evt->ble_dfu_evt_type == BLE_DFU_PACKET_WRITE);
        ++legacy_packets;
    }
}
static void on_ble_evt(ble_evt_t *evt) { (void)evt; }
static void service_error_handler(uint32_t err) { (void)err; assert(0); }

@TRANSPORT@

uint32_t sd_ble_uuid_vs_add(const ble_uuid128_t *id, uint8_t *type) {
    assert(base_count < 2);
    memcpy(bases[base_count], id->uuid128, 16);
    *type = BLE_UUID_TYPE_VENDOR_BEGIN + base_count++;
    return NRF_SUCCESS;
}
uint32_t sd_ble_uuid_encode(const ble_uuid_t *id, uint8_t *len, uint8_t *bytes) {
    unsigned base = id->type - BLE_UUID_TYPE_VENDOR_BEGIN;
    assert(base < base_count);
    memcpy(bytes, bases[base], 16);
    bytes[12] = id->uuid; bytes[13] = id->uuid >> 8;
    *len = 16; return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_service_add(uint8_t type, const ble_uuid_t *id, uint16_t *handle) {
    assert(type == BLE_GATTS_SRVC_TYPE_PRIMARY && service_count < 3);
    services[service_count++] = id->uuid;
    *handle = next_handle++; return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_characteristic_add(uint16_t service, const ble_gatts_char_md_t *md,
                                        const ble_gatts_attr_t *attr, ble_gatts_char_handles_t *handles) {
    assert(service < next_handle && attr->p_uuid);
    ++next_handle; /* characteristic declaration */
    handles->value_handle = next_handle++;
    if (md->char_props.notify || md->char_props.indicate) handles->cccd_handle = next_handle++;
    return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_value_get(uint16_t conn, uint16_t handle, ble_gatts_value_t *value) {
    assert(conn == m_dfu.conn_handle && handle == m_dfu.dfu_ctrl_pt_handles.cccd_handle);
    value->p_value[0] = subscribed; value->p_value[1] = 0;
    return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_rw_authorize_reply(uint16_t conn, const ble_gatts_rw_authorize_reply_params_t *answer) {
    assert(conn == m_dfu.conn_handle);
    auth_status = answer->params.write.gatt_status;
    return NRF_SUCCESS;
}
uint32_t sd_ble_gatts_hvx(uint16_t conn, const ble_gatts_hvx_params_t *params) {
    assert(conn == 42 && *params->p_len <= sizeof(reply));
    ++receipts; notification_handle = params->handle;
    reply_len = *params->p_len; memcpy(reply, params->p_data, reply_len);
    return NRF_SUCCESS;
}

static void connection(bool up) {
    ble_evt_t evt = {0};
    evt.header.evt_id = up ? BLE_GAP_EVT_CONNECTED : BLE_GAP_EVT_DISCONNECTED;
    evt.evt.gap_evt.conn_handle = 42;
    subscribed = false;
    ble_evt_dispatch(&evt);
}
static void write_value(uint16_t handle, const uint8_t *data, size_t len, bool authorize) {
    union { ble_evt_t evt; uint8_t bytes[sizeof(ble_evt_t) + 32]; } event = {0};
    event.evt.header.evt_id = authorize ? BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST : BLE_GATTS_EVT_WRITE;
    ble_gatts_evt_t *gatt = &event.evt.evt.gatts_evt;
    gatt->conn_handle = 42;
    ble_gatts_evt_write_t *write = &gatt->params.write;
    if (authorize) {
        gatt->params.authorize_request.type = BLE_GATTS_AUTHORIZE_TYPE_WRITE;
        write = &gatt->params.authorize_request.request.write;
    }
    write->handle = handle;
    write->op = handle == m_dfu.dfu_pkt_handles.value_handle || handle == m_secure_dfu.dfu_pkt_handles.value_handle
        ? BLE_GATTS_OP_WRITE_CMD : BLE_GATTS_OP_WRITE_REQ;
    assert(len <= 32);
    write->len = len; memcpy(write->data, data, len);
    if (handle == m_dfu.dfu_ctrl_pt_handles.cccd_handle) subscribed = data[0] == 1;
    auth_status = 0xffff; reply_len = 0; ble_evt_dispatch(&event.evt);
}
static void subscribe_both(void) {
    uint8_t const enable[] = {1,0};
    write_value(m_dfu.dfu_ctrl_pt_handles.cccd_handle, enable, 2, false);
    if (!dfu_legacy_only) write_value(m_secure_dfu.dfu_ctrl_pt_handles.cccd_handle, enable, 2, false);
}
extern void test_ble_disconnect_and_reset(void (*connection)(bool));
extern void test_ble_set_magic(uint32_t);
extern uint32_t test_ble_magic(void), test_ble_resets(void), test_ble_begins(void), test_ble_writes(void);

static void check_switch(uint16_t lc, uint8_t target) {
    const uint8_t request[] = {0xd7, target, 0}, invalid[] = {0xd7, 0xaa};
    connection(true);
    write_value(lc, request, 2, true);
    assert(auth_status == BLE_GATT_STATUS_ATTERR_CPS_CCCD_CONFIG_ERROR);
    for (unsigned n = 1; n <= 3; n++) {
        subscribe_both();
        write_value(lc, n == 2 ? invalid : request, n, true);
        secure_dfu_ble_poll(&m_dfu);
        assert(reply_len == 3 && !memcmp(reply, "\x10\xd7\x06", 3));
        connection(false);
        assert(!test_ble_magic() && !test_ble_resets());
        connection(true);
    }
    test_ble_set_magic(0xac); // A running application watchdog must survive the switch.
    subscribe_both();
    write_value(lc, request, 2, true);
    assert(auth_status == BLE_GATT_STATUS_SUCCESS && !reply_len);
    secure_dfu_ble_poll(&m_dfu);
    assert(notification_handle == lc && reply_len == 3 && !memcmp(reply, "\x10\xd7\x01", 3));
    write_value(lc, (const uint8_t[]){1, 4}, 2, true);
    assert(auth_status == BLE_GATT_STATUS_ATTERR_WRITE_NOT_PERMITTED);
    assert(test_ble_magic() == 0xac && !test_ble_resets());
    test_ble_disconnect_and_reset(connection);
    assert(test_ble_magic() == (target | 4));
    assert(!test_ble_begins() && !test_ble_writes() && !legacy_packets && !legacy_control);
}

int main(int argc, char **argv) {
    dfu_legacy_only = argc >= 2 && !strcmp(argv[1], "legacy");
    static const uint8_t legacy_uuid[16] = {0x23,0xd1,0xbc,0xea,0x5f,0x78,0x23,0x15,0xde,0xef,0x12,0x12,0x30,0x15,0,0};
    static const uint8_t secure_base[16] = {0x50,0xea,0xda,0x30,0x88,0x83,0xb8,0x9f,0x60,0x4f,0x15,0xf3,0,0,0xc9,0x8e};
    services_init();
    assert(services[0] == 0x1530 && services[1] == 0x180a && m_dfu.service_handle == 0x000e);
    if (dfu_legacy_only) {
        assert(base_count == 1 && service_count == 2 && !m_secure_dfu.service_handle);
    } else {
        assert(base_count == 2 && service_count == 3 && services[2] == 0xfe59);
        assert(memcmp(bases[1], secure_base, 16) == 0 && m_secure_dfu.service_handle == 0x001d);
    }
    uint8_t primary[31] = {0};
    ble_gap_adv_data_t advert = {.adv_data = {.p_data = primary}};
    advertising_init(&advert, BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
    assert(advert.adv_data.len == (dfu_legacy_only ? 21 : 25) && primary[1] == BLE_GAP_AD_TYPE_FLAGS);
    assert(primary[3] == 17 && primary[4] == BLE_GAP_AD_TYPE_128BIT_SERVICE_UUID_MORE_AVAILABLE);
    assert(memcmp(primary + 5, legacy_uuid, 16) == 0);
    if (!dfu_legacy_only) {
        assert(primary[21] == 3 && primary[22] == BLE_GAP_AD_TYPE_16BIT_SERVICE_UUID_COMPLETE);
        assert(primary[23] == 0x59 && primary[24] == 0xfe);
    }
    assert(advert.scan_rsp_data.len == 2 + strlen(DEVICE_NAME));
    assert(advert.scan_rsp_data.p_data[1] == BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME);
    assert(memcmp(advert.scan_rsp_data.p_data + 2, DEVICE_NAME, strlen(DEVICE_NAME)) == 0);

    const uint8_t count[] = {7}, select[] = {6,1}, create[] = {1,1,8,0,0,0}, packet[] = {0x12};
    uint16_t lc = m_dfu.dfu_ctrl_pt_handles.value_handle, lp = m_dfu.dfu_pkt_handles.value_handle;
    uint16_t sc = m_secure_dfu.dfu_ctrl_pt_handles.value_handle, sp = m_secure_dfu.dfu_pkt_handles.value_handle;
    const uint8_t mode[] = {0xd7, dfu_legacy_only ? 0xab : 0x72};
    if (argc == 3) {
        check_switch(lc, mode[1]);
        return 0;
    }
    connection(true); subscribe_both();
    write_value(lp, packet, 1, false);
    if (!dfu_legacy_only) write_value(sp, packet, 1, false);
    assert(!legacy_packets && !receipts && !secure_dfu_ble_has_session());
    write_value(lc, count, 1, true);
    assert(!reply_len && !receipts); // Nothing before the storage drain.
    ble_evt_t tx = {0};
    tx.header.evt_id = BLE_GATTS_EVT_HVN_TX_COMPLETE;
    ble_evt_dispatch(&tx);
    assert(!receipts); // The Secure service cannot send a Legacy reply.
    secure_dfu_ble_poll(&m_dfu);
    assert(auth_status == BLE_GATT_STATUS_SUCCESS && legacy_control == 1 && notification_handle == lc);
    assert(reply_len == 7 && reply[0] == 0x10 && reply[1] == 0x07 && reply[2] == 1);
    write_value(lc, mode, sizeof(mode), true);
    secure_dfu_ble_poll(&m_dfu);
    assert(reply_len == 3 && !memcmp(reply, "\x10\xd7\x06", 3));
    if (!dfu_legacy_only) {
        write_value(sc, create, sizeof(create), false);
        assert(reply_len == 0 && !secure_dfu_ble_has_session());
    }
    write_value(lp, packet, 1, false);
    assert(legacy_packets == 1);
    if (dfu_legacy_only) return 0;
    connection(false); connection(true); subscribe_both();
    write_value(sc, create, sizeof(create), false);
    assert(reply_len == 3 && !memcmp(reply, "\x60\x01\x01", 3) && notification_handle == sc);
    write_value(sp, packet, 1, false);
    assert(secure_dfu_ble_has_session());
    connection(false); connection(true); subscribe_both();
    write_value(lc, count, 1, true);
    assert(auth_status == BLE_GATT_STATUS_ATTERR_WRITE_NOT_PERMITTED && legacy_control == 1 && !reply_len);
    write_value(lc, mode, sizeof(mode), true);
    assert(auth_status == BLE_GATT_STATUS_ATTERR_WRITE_NOT_PERMITTED && !reply_len);
    write_value(lp, packet, 1, false);
    assert(legacy_packets == 1);
    write_value(sc, select, sizeof(select), false);
    assert(reply_len == 15 && !memcmp(reply, "\x60\x06\x01", 3) && reply[7] == 1);
    assert(notification_handle == sc);
}
