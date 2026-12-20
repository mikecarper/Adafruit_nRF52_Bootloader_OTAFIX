/* Copyright (c) 2013 Nordic Semiconductor. All Rights Reserved.
 *
 * The information contained herein is property of Nordic Semiconductor ASA.
 * Terms and conditions of usage are described in detail in NORDIC
 * SEMICONDUCTOR STANDARD SOFTWARE LICENSE AGREEMENT.
 *
 * Licensees are granted free, non-transferable use of the information. NO
 * WARRANTY of ANY KIND is provided. This heading must NOT be removed from
 * the file.
 *
 */

#include "ble_dfu.h"
#include "ble_types.h"
#include "ble_gatts.h"
#include "ble_srv_common.h"
#include <stddef.h>
#include "sdk_common.h"
#include "boards.h"
#ifdef DUAL_BLE_DFU
#include "secure_dfu_ble.h"
#endif

#define MAX_DFU_PKT_LEN                 (BLEGATT_ATT_MTU_MAX - 3) /**< Maximum length (in bytes) of the DFU Packet characteristic. */
#define PKT_START_DFU_PARAM_LEN         2                                               /**< Length (in bytes) of the parameters for Packet Start DFU Request. */
#define PKT_INIT_DFU_PARAM_LEN          2                                               /**< Length (in bytes) of the parameters for Packet Init DFU Request. */
#define PKT_RCPT_NOTIF_REQ_LEN          3                                               /**< Length (in bytes) of the Packet Receipt Notification Request. */
#define MAX_PKTS_RCPT_NOTIF_LEN         6                                               /**< Maximum length (in bytes) of the Packets Receipt Notification. */
#define MAX_RESPONSE_LEN                7                                               /**< Maximum length (in bytes) of the response to a Control Point command. */
#define MAX_NOTIF_BUFFER_LEN            MAX(MAX_PKTS_RCPT_NOTIF_LEN, MAX_RESPONSE_LEN)  /**< Maximum length (in bytes) of the buffer needed by DFU Service while sending notifications to peer. */

enum
{
    OP_CODE_START_DFU          = 1,                                             /**< Value of the Op code field for 'Start DFU' command.*/
    OP_CODE_RECEIVE_INIT       = 2,                                             /**< Value of the Op code field for 'Initialize DFU parameters' command.*/
    OP_CODE_RECEIVE_FW         = 3,                                             /**< Value of the Op code field for 'Receive firmware image' command.*/
    OP_CODE_VALIDATE           = 4,                                             /**< Value of the Op code field for 'Validate firmware' command.*/
    OP_CODE_ACTIVATE_N_RESET   = 5,                                             /**< Value of the Op code field for 'Activate & Reset' command.*/
    OP_CODE_SYS_RESET          = 6,                                             /**< Value of the Op code field for 'Reset System' command.*/
    OP_CODE_IMAGE_SIZE_REQ     = 7,                                             /**< Value of the Op code field for 'Report received image size' command.*/
    OP_CODE_PKT_RCPT_NOTIF_REQ = 8,                                             /**< Value of the Op code field for 'Request packet receipt notification.*/
    OP_CODE_OTAFIX_MODE        = 0xd7,                                          /**< Select the next Bluetooth DFU service set. */
    OP_CODE_RESPONSE           = 16,                                            /**< Value of the Op code field for 'Response.*/
    OP_CODE_PKT_RCPT_NOTIF     = 17                                             /**< Value of the Op code field for 'Packets Receipt Notification'.*/
};

static bool     m_is_dfu_service_initialized = false;                           /**< Variable to check if the DFU service was initialized by the application.*/
#ifndef DUAL_BLE_DFU
static uint8_t  m_notif_buffer[MAX_NOTIF_BUFFER_LEN];                           /**< Buffer used for sending notifications to peer. */

// Legacy control responses and packet receipts share the same ordered pipe.
// Store values, never pointers into a caller's packet or the SoftDevice.
typedef struct {
    uint32_t count;
    uint16_t response;
    uint8_t length;
} legacy_reply_t;
static legacy_reply_t replies[8];
static uint8_t head, queued;
static uint32_t retry_at;
static bool blocked;
#endif

// Preserve the three existing attributes and their call order, sharing only
// construction of their identical zeroed metadata. Do not clone this helper
// for each constant UUID under LTO: the fixed bootloader envelope needs one
// constructor, not three inlined copies.
__attribute__((noinline, noclone))
static uint32_t dfu_characteristic_add(ble_dfu_t * const p_dfu, uint16_t uuid,
                                      const uint16_t *revision)
{
    ble_gatts_char_md_t char_md;
    ble_gatts_attr_t    attr_char_value;
    ble_uuid_t          char_uuid;
    ble_gatts_attr_md_t attr_md;
    const bool is_revision = uuid == BLE_DFU_REV_CHAR_UUID;
    const bool is_packet = uuid == BLE_DFU_PKT_CHAR_UUID;
    ble_gatts_char_handles_t *handles = is_revision ? &p_dfu->dfu_rev_handles :
        is_packet ? &p_dfu->dfu_pkt_handles : &p_dfu->dfu_ctrl_pt_handles;

    memset(&char_md, 0, sizeof(char_md));
    char_md.char_props = (ble_gatt_char_props_t) {
        .read = is_revision,
        .write = !is_revision,
        .write_wo_resp = is_packet,
        .notify = !is_revision && !is_packet
    };
    // Keep all optional descriptors, including p_cccd_md, NULL as before.
    char_uuid.type = p_dfu->uuid_type;
    char_uuid.uuid = uuid;

    memset(&attr_md, 0, sizeof(attr_md));
    if (is_revision) {
        BLE_GAP_CONN_SEC_MODE_SET_OPEN(&attr_md.read_perm);
        BLE_GAP_CONN_SEC_MODE_SET_NO_ACCESS(&attr_md.write_perm);
    } else {
        BLE_GAP_CONN_SEC_MODE_SET_NO_ACCESS(&attr_md.read_perm);
        BLE_GAP_CONN_SEC_MODE_SET_OPEN(&attr_md.write_perm);
    }
    attr_md.vloc = BLE_GATTS_VLOC_STACK;
    attr_md.wr_auth = !is_revision && !is_packet;
    attr_md.vlen = 1;

    memset(&attr_char_value, 0, sizeof(attr_char_value));
    attr_char_value.p_uuid = &char_uuid;
    attr_char_value.p_attr_md = &attr_md;
    attr_char_value.init_len = is_revision ? sizeof(uint16_t) : 0;
    attr_char_value.max_len = is_revision ? sizeof(uint16_t) :
        is_packet ? MAX_DFU_PKT_LEN : BLE_GATT_ATT_MTU_DEFAULT;
    attr_char_value.p_value = is_revision ? (uint8_t *)revision : NULL;
    return sd_ble_gatts_characteristic_add(p_dfu->service_handle, &char_md,
                                            &attr_char_value, handles);
}

/**@brief       Function for adding DFU Packet characteristic to the BLE Stack.
 *
 * @param[in]   p_dfu DFU Service structure.
 *
 * @return      NRF_SUCCESS on success. Otherwise an error code.
 */
static uint32_t dfu_pkt_char_add(ble_dfu_t * const p_dfu)
{
    return dfu_characteristic_add(p_dfu, BLE_DFU_PKT_CHAR_UUID, NULL);
}


/**@brief       Function for adding DFU Revision characteristic to the BLE Stack.
 *
 * @param[in]   p_dfu DFU Service structure.
 *
 * @return      NRF_SUCCESS on success. Otherwise an error code.
 */
static uint32_t dfu_rev_char_add(ble_dfu_t * const p_dfu, ble_dfu_init_t const * const p_dfu_init)
{
    return dfu_characteristic_add(p_dfu, BLE_DFU_REV_CHAR_UUID, &p_dfu_init->revision);
}


/**@brief       Function for adding DFU Control Point characteristic to the BLE Stack.
 *
 * @param[in]   p_dfu DFU Service structure.
 *
 * @return      NRF_SUCCESS on success. Otherwise an error code.
 */
static uint32_t dfu_ctrl_pt_add(ble_dfu_t * const p_dfu)
{
    return dfu_characteristic_add(p_dfu, BLE_DFU_CTRL_PT_UUID, NULL);
}


/**@brief     Function for handling the @ref BLE_GAP_EVT_CONNECTED event from the S110 SoftDevice.
 *
 * @param[in] p_dfu     DFU Service Structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_connect(ble_dfu_t * p_dfu, ble_evt_t * p_ble_evt)
{
    p_dfu->conn_handle = p_ble_evt->evt.gap_evt.conn_handle;
}


/**@brief     Function for checking if the CCCD of DFU Control point is configured for Notification.
 *
 * @details   This function checks if the CCCD of DFU Control Point characteristic is configured
 *            for Notification by the DFU Controller.
 *
 * @param[in] p_dfu DFU Service structure.
 *
 * @return    True if the CCCD of DFU Control Point characteristic is configured for Notification.
 *            False otherwise.
 */
static bool is_cccd_configured(ble_dfu_t * p_dfu)
{
    // Check if the CCCDs are configured.
    uint8_t  cccd_val_buf[BLE_CCCD_VALUE_LEN];
    ble_gatts_value_t gatts_value;

    // Initialize value struct.
    memset(&gatts_value, 0, sizeof(gatts_value));

    gatts_value.len     = BLE_CCCD_VALUE_LEN;
    gatts_value.offset  = 0;
    gatts_value.p_value = cccd_val_buf;

    // Check the CCCD Value of DFU Control Point.
    uint32_t err_code = sd_ble_gatts_value_get(p_dfu->conn_handle,
                                               p_dfu->dfu_ctrl_pt_handles.cccd_handle,
                                               &gatts_value);
    if (err_code != NRF_SUCCESS)
    {
        if (p_dfu->error_handler != NULL)
        {
            p_dfu->error_handler(err_code);
        }
        return false;
    }

    return ble_srv_is_notification_enabled(cccd_val_buf);
}


/**@brief     Function for handling a Write event on the Control Point characteristic.
 *
 * @param[in] p_dfu             DFU Service Structure.
 * @param[in] p_ble_write_evt   Pointer to the write event received from BLE stack.
 *
 * @return    NRF_SUCCESS on successful processing of control point write. Otherwise an error code.
 */
// The wire's first six opcodes and the public event enum are consecutive.
// Refuse to silently change dispatch if either declaration changes later.
_Static_assert(BLE_DFU_START == OP_CODE_START_DFU - 1 &&
               BLE_DFU_RECEIVE_INIT_DATA == OP_CODE_RECEIVE_INIT - 1 &&
               BLE_DFU_RECEIVE_APP_DATA == OP_CODE_RECEIVE_FW - 1 &&
               BLE_DFU_VALIDATE == OP_CODE_VALIDATE - 1 &&
               BLE_DFU_ACTIVATE_N_RESET == OP_CODE_ACTIVATE_N_RESET - 1 &&
               BLE_DFU_SYS_RESET == OP_CODE_SYS_RESET - 1,
               "DFU control opcode/event mapping changed");
_Static_assert(PKT_START_DFU_PARAM_LEN == PKT_INIT_DFU_PARAM_LEN,
               "DFU start/init parameter bounds differ");

// Keep the shared BLE event dispatcher within the fixed RAK bootloader region.
__attribute__((noinline)) static uint32_t on_ctrl_pt_write(ble_dfu_t * p_dfu, ble_gatts_evt_write_t * p_ble_write_evt)
{
    ble_gatts_rw_authorize_reply_params_t auth_reply;
    uint16_t const len = p_ble_write_evt->len;

    auth_reply.type = BLE_GATTS_AUTHORIZE_TYPE_WRITE;
    auth_reply.params.write.offset = p_ble_write_evt->offset;
    auth_reply.params.write.len = len;
    auth_reply.params.write.p_data = p_ble_write_evt->data;
    uint16_t status = BLE_GATT_STATUS_SUCCESS;
    if (!is_cccd_configured(p_dfu))
    {
        status = BLE_GATT_STATUS_ATTERR_CPS_CCCD_CONFIG_ERROR;
    }
    if (len == 0)
    {
        status = BLE_GATT_STATUS_ATTERR_INVALID_ATT_VAL_LENGTH;
    }
#ifdef DUAL_BLE_DFU
    // A mode request must be the first control command on an idle link.
    const bool legacy_active = secure_dfu_ble_legacy_active();
    if (status == BLE_GATT_STATUS_SUCCESS && !secure_dfu_ble_claim_legacy())
    {
        status = BLE_GATT_STATUS_ATTERR_WRITE_NOT_PERMITTED;
    }
#endif
    auth_reply.params.write.update = status == BLE_GATT_STATUS_SUCCESS;
    auth_reply.params.write.gatt_status = status;
    uint32_t const err_code = sd_ble_gatts_rw_authorize_reply(p_dfu->conn_handle, &auth_reply);
    if ((status | err_code) != 0)
    {
        return err_code;
    }

    ble_dfu_evt_t ble_dfu_evt;

    const uint8_t opcode = p_ble_write_evt->data[0];
#ifdef DUAL_BLE_DFU
    if (opcode == OP_CODE_OTAFIX_MODE) {
        const bool accepted = !legacy_active && secure_dfu_ble_request_mode(p_ble_write_evt);
        return ble_dfu_response_send(p_dfu, (ble_dfu_procedure_t)opcode,
                                     accepted ? BLE_DFU_RESP_VAL_SUCCESS : BLE_DFU_RESP_VAL_OPER_FAILED);
    }
#endif
    if (opcode >= OP_CODE_START_DFU && opcode <= OP_CODE_SYS_RESET) {
        ble_dfu_evt.ble_dfu_evt_type = (ble_dfu_evt_type_t)(opcode - 1u);
        if (opcode <= OP_CODE_RECEIVE_INIT) {
            if (len < PKT_START_DFU_PARAM_LEN) {
                return ble_dfu_response_send(p_dfu, (ble_dfu_procedure_t)opcode,
                                             BLE_DFU_RESP_VAL_OPER_FAILED);
            }
            ble_dfu_evt.evt.ble_dfu_pkt_write.len = 1;
            ble_dfu_evt.evt.ble_dfu_pkt_write.p_data = &p_ble_write_evt->data[1];
        }
    } else if (opcode == OP_CODE_PKT_RCPT_NOTIF_REQ) {
        if (len < PKT_RCPT_NOTIF_REQ_LEN) {
            return ble_dfu_response_send(p_dfu, BLE_DFU_PKT_RCPT_REQ_PROCEDURE,
                                         BLE_DFU_RESP_VAL_NOT_SUPPORTED);
        }
        ble_dfu_evt.evt.pkt_rcpt_notif_req.num_of_pkts = uint16_decode(&p_ble_write_evt->data[1]);
        ble_dfu_evt.ble_dfu_evt_type = ble_dfu_evt.evt.pkt_rcpt_notif_req.num_of_pkts == 0
            ? BLE_DFU_PKT_RCPT_NOTIF_DISABLED : BLE_DFU_PKT_RCPT_NOTIF_ENABLED;
    } else if (opcode == OP_CODE_IMAGE_SIZE_REQ) {
        ble_dfu_evt.ble_dfu_evt_type = BLE_DFU_BYTES_RECEIVED_SEND;
    } else {
        return ble_dfu_response_send(p_dfu, (ble_dfu_procedure_t)opcode,
                                     BLE_DFU_RESP_VAL_NOT_SUPPORTED);
    }
    p_dfu->evt_handler(p_dfu, &ble_dfu_evt);
    return NRF_SUCCESS;
}


/**@brief     Function for handling the @ref BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST event from the S110
 *            Stack.
 *
 * @param[in] p_dfu     DFU Service Structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_rw_authorize_req(ble_dfu_t * p_dfu, ble_evt_t * p_ble_evt)
{
    ble_gatts_evt_rw_authorize_request_t * p_authorize_request;

    p_authorize_request = &(p_ble_evt->evt.gatts_evt.params.authorize_request);

    if (
        (p_authorize_request->type == BLE_GATTS_AUTHORIZE_TYPE_WRITE)
        &&
        (p_authorize_request->request.write.handle == p_dfu->dfu_ctrl_pt_handles.value_handle)
        &&
        (p_ble_evt->evt.gatts_evt.params.authorize_request.request.write.op != BLE_GATTS_OP_PREP_WRITE_REQ)
        &&
        (p_ble_evt->evt.gatts_evt.params.authorize_request.request.write.op != BLE_GATTS_OP_EXEC_WRITE_REQ_NOW)
        &&
        (p_ble_evt->evt.gatts_evt.params.authorize_request.request.write.op != BLE_GATTS_OP_EXEC_WRITE_REQ_CANCEL)
       )
    {
        uint32_t err_code;

        err_code = on_ctrl_pt_write(p_dfu, &(p_authorize_request->request.write));

        if (err_code != NRF_SUCCESS && p_dfu->error_handler != NULL)
        {
            p_dfu->error_handler(err_code);
        }
    }
}


/**@brief     Function for handling the @ref BLE_GATTS_EVT_WRITE event from the S110 SoftDevice.
 *
 * @param[in] p_dfu     DFU Service Structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_write(ble_dfu_t * p_dfu, ble_evt_t * p_ble_evt)
{
    if (p_ble_evt->evt.gatts_evt.params.write.handle == p_dfu->dfu_pkt_handles.value_handle)
    {
#ifdef DUAL_BLE_DFU
        if (!secure_dfu_ble_legacy_active()) return;
#endif
        // DFU Packet written

        ble_dfu_evt_t ble_dfu_evt;

        ble_dfu_evt.ble_dfu_evt_type             = BLE_DFU_PACKET_WRITE;
        ble_dfu_evt.evt.ble_dfu_pkt_write.len    = p_ble_evt->evt.gatts_evt.params.write.len;
        ble_dfu_evt.evt.ble_dfu_pkt_write.p_data = p_ble_evt->evt.gatts_evt.params.write.data;

        p_dfu->evt_handler(p_dfu, &ble_dfu_evt);
    }
}


/**@brief     Function for handling the BLE_GAP_EVT_DISCONNECTED event from the S110 SoftDevice.
 *
 * @param[in] p_dfu     DFU Service Structure.
 * @param[in] p_ble_evt Pointer to the event received from BLE stack.
 */
static void on_disconnect(ble_dfu_t * p_dfu, ble_evt_t * p_ble_evt)
{
    (void)p_ble_evt;
    p_dfu->conn_handle = BLE_CONN_HANDLE_INVALID;
#ifndef DUAL_BLE_DFU
    queued = 0;
    blocked = false;
#endif
}


uint32_t ble_dfu_init(ble_dfu_t * p_dfu, ble_dfu_init_t * p_dfu_init)
{
    if ((p_dfu == NULL) || (p_dfu_init == NULL) || (p_dfu_init->evt_handler == NULL))
    {
        return NRF_ERROR_NULL;
    }

    p_dfu->conn_handle = BLE_CONN_HANDLE_INVALID;

    ble_uuid_t service_uuid = {0};
    uint32_t   err_code;

    const ble_uuid128_t base_uuid128 =
    {
        {
            0x23, 0xD1, 0xBC, 0xEA, 0x5F, 0x78, 0x23, 0x15,
            0xDE, 0xEF, 0x12, 0x12, 0x00, 0x00, 0x00, 0x00
        }
    };

    service_uuid.uuid = BLE_DFU_SERVICE_UUID;

    err_code = sd_ble_uuid_vs_add(&base_uuid128, &(service_uuid.type));
    VERIFY_SUCCESS(err_code);

    err_code = sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY,
                                        &service_uuid,
                                        &(p_dfu->service_handle));
    VERIFY_SUCCESS(err_code);

    p_dfu->uuid_type = service_uuid.type;

    err_code = dfu_pkt_char_add(p_dfu);
    VERIFY_SUCCESS(err_code);

    err_code = dfu_ctrl_pt_add(p_dfu);
    VERIFY_SUCCESS(err_code);

    err_code = dfu_rev_char_add(p_dfu, p_dfu_init);
    VERIFY_SUCCESS(err_code);

    p_dfu->evt_handler = p_dfu_init->evt_handler;

    if (p_dfu_init->error_handler != NULL)
    {
        p_dfu->error_handler = p_dfu_init->error_handler;
    }

    m_is_dfu_service_initialized = true;

    return NRF_SUCCESS;
}


void ble_dfu_on_ble_evt(ble_dfu_t * p_dfu, ble_evt_t * p_ble_evt)
{
    if ((p_dfu == NULL) || (p_ble_evt == NULL))
    {
        return;
    }

    if (p_dfu->evt_handler != NULL)
    {
        switch (p_ble_evt->header.evt_id)
        {
            case BLE_GAP_EVT_CONNECTED:
                on_connect(p_dfu, p_ble_evt);
                break;

            case BLE_GATTS_EVT_WRITE:
                on_write(p_dfu, p_ble_evt);
                break;

            case BLE_GAP_EVT_DISCONNECTED:
                on_disconnect(p_dfu, p_ble_evt);
                break;

            case BLE_GATTS_EVT_RW_AUTHORIZE_REQUEST:
                on_rw_authorize_req(p_dfu, p_ble_evt);
                break;

            default:
                // No implementation needed.
                break;
        }
    }
}


#ifndef DUAL_BLE_DFU
// Submit one notification at a time, after the foreground has drained flash.
// A busy TX queue must yield to disconnect, storage and timeout processing.
uint32_t ble_dfu_poll(ble_dfu_t * p_dfu)
{
    if (!queued || (blocked && board_millis() - retry_at < 20u)) return NRF_SUCCESS;
    legacy_reply_t const *reply = &replies[head];
    uint16_t length = reply->length;
    m_notif_buffer[0] = length == 5u ? OP_CODE_PKT_RCPT_NOTIF : OP_CODE_RESPONSE;
    m_notif_buffer[1] = (uint8_t)reply->response;
    m_notif_buffer[2] = (uint8_t)(reply->response >> 8);
    if (length != 3u) uint32_encode(reply->count, &m_notif_buffer[length - sizeof(uint32_t)]);

    ble_gatts_hvx_params_t params = {0};
    params.handle = p_dfu->dfu_ctrl_pt_handles.value_handle;
    params.type = BLE_GATT_HVX_NOTIFICATION;
    params.p_len = &length;
    params.p_data = m_notif_buffer;
    uint32_t err = sd_ble_gatts_hvx(p_dfu->conn_handle, &params);
    blocked = err == NRF_ERROR_RESOURCES || err == NRF_ERROR_BUSY || err == NRF_ERROR_INVALID_STATE;
    if (blocked)
    {
        retry_at = board_millis();
        return NRF_SUCCESS;
    }
    if (err == BLE_ERROR_INVALID_CONN_HANDLE || err == NRF_ERROR_TIMEOUT)
    {
        // The disconnect event can be behind the last storage callback.
        queued = 0;
        return NRF_SUCCESS;
    }
    head = (head + 1u) % 8u;
    --queued;
    return err;
}

#endif

__attribute__((noinline, noclone))
static uint32_t dfu_notification_send(ble_dfu_t * p_dfu, uint16_t length,
                                       uint16_t response, uint32_t count)
{
    if (p_dfu == NULL) return NRF_ERROR_NULL;
    if (p_dfu->conn_handle == BLE_CONN_HANDLE_INVALID || !m_is_dfu_service_initialized)
        return NRF_ERROR_INVALID_STATE;
#ifdef DUAL_BLE_DFU
    uint8_t *out = secure_dfu_ble_legacy_reply(length);
    if (!out) return NRF_ERROR_NO_MEM;
    out[0] = length == 5u ? OP_CODE_PKT_RCPT_NOTIF : OP_CODE_RESPONSE;
    out[1] = (uint8_t)response;
    out[2] = (uint8_t)(response >> 8);
    if (length != 3u) uint32_encode(count, &out[length - sizeof(uint32_t)]);
#else
    if (queued == 8u) return NRF_ERROR_NO_MEM;
    replies[(head + queued) % 8u] = (legacy_reply_t){count, response, length};
    ++queued;
#endif
    return NRF_SUCCESS;
}

uint32_t ble_dfu_bytes_rcvd_report(ble_dfu_t * p_dfu, uint32_t num_of_firmware_bytes_rcvd)
{
    return dfu_notification_send(p_dfu, 7u,
        OP_CODE_IMAGE_SIZE_REQ | ((uint16_t)BLE_DFU_RESP_VAL_SUCCESS << 8),
        num_of_firmware_bytes_rcvd);
}


uint32_t ble_dfu_pkts_rcpt_notify(ble_dfu_t * p_dfu, uint32_t num_of_firmware_bytes_rcvd)
{
    return dfu_notification_send(p_dfu, 5u, 0u, num_of_firmware_bytes_rcvd);
}


uint32_t ble_dfu_response_send(ble_dfu_t         * p_dfu,
                               ble_dfu_procedure_t dfu_proc,
                               ble_dfu_resp_val_t  resp_val)
{
    return dfu_notification_send(p_dfu, 3u,
        (uint16_t)(uint8_t)dfu_proc | ((uint16_t)(uint8_t)resp_val << 8), 0u);
}
