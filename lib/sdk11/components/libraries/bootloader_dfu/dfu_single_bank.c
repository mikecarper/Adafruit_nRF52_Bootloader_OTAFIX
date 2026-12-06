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

#include <stddef.h>
#include "dfu.h"
#include "dfu_signature.h"
#include <dfu_types.h>
#include "dfu_bank_internal.h"
#include "nrf.h"
#include "nrf_sdm.h"
#include "app_error.h"
#include "bootloader.h"
#include "bootloader_types.h"
#include "pstorage.h"
#include "nrf_mbr.h"
#include "dfu_init.h"
#include "dfu_image_policy.h"
#include "usb/uf2/bootloader_image.h"
#include "system_reset.h"
#include "sdk_common.h"

#include "boards.h"
#ifdef DUAL_BLE_DFU
#include "secure_dfu_ble.h"
#include "sha256.h"
#include "crc16.h"
static bool m_secure_transfer;
static uint8_t m_secure_digest[32];
#endif

static dfu_state_t                  m_dfu_state;                /**< Current DFU state. */
static uint32_t                     m_image_size;               /**< Size of the image that will be transmitted. */
static uint8_t                      m_first_page[CODE_PAGE_SIZE] __attribute__((aligned(4)));
static bool                         m_waiting_for_first_page;

static dfu_start_packet_t           m_start_packet;             /**< Start packet received for this update procedure. Contains update mode and image sizes information to be used for image transfer. */
static uint8_t                      m_init_packet[128];         /**< Init packet, can hold CRC, Hash, Signed Hash and similar, for image validation, integrety check and authorization checking. */
static uint8_t                      m_init_packet_length;       /**< Length of init packet received. */
static uint16_t                     m_image_crc;                /**< Calculated CRC of the image received. */

static pstorage_handle_t            m_storage_handle_app;       /**< Pstorage handle for the application area (bank 0). Bank used when updating a SoftDevice w/wo bootloader. Handle also used when swapping received application from bank 1 to bank 0. */
static pstorage_handle_t          * mp_storage_handle_active;   /**< Pointer to the pstorage handle for the active bank for receiving of data packets. */

static dfu_callback_t               m_data_pkt_cb;              /**< Callback from DFU Bank module for notification of asynchronous operation such as flash prepare. */
static dfu_bank_func_t              m_functions;                /**< Structure holding operations for the selected update process. */


/**@brief Function for handling callbacks from pstorage module.
 *
 * @details Handles pstorage results for clear and storage operation. For detailed description of
 *          the parameters provided with the callback, please refer to \ref pstorage_ntf_cb_t.
 */
static void pstorage_callback_handler(pstorage_handle_t * p_handle,
                                      uint8_t             op_code,
                                      uint32_t            result,
                                      uint8_t           * p_data,
                                      uint32_t            data_len)
{
    switch (op_code)
    {
        case PSTORAGE_STORE_OP_CODE:
            if ((m_dfu_state == DFU_STATE_RX_DATA_PKT) && (m_data_pkt_cb != NULL) &&
                p_data != m_first_page)
            {
                m_data_pkt_cb(DATA_PACKET, result, p_data);
            }
            break;

        case PSTORAGE_CLEAR_OP_CODE:
            if (m_dfu_state == DFU_STATE_PREPARING)
            {
                // Special case for lazy erase - mark first page as erased
                if (dfu_page_erased != NULL && dfu_image_page_count > 0)
                {
                    dfu_page_erased[0] = 1;
                }

                m_functions.cleared();
                m_dfu_state = DFU_STATE_RX_DATA_PKT;
                // Secure DFU awaits its bank-open callback. Legacy already
                // acknowledged START and INIT to receive the first page.
                if (!m_waiting_for_first_page && m_data_pkt_cb != NULL)
                {
                    m_data_pkt_cb(START_PACKET, result, p_data);
                }
            }
            break;

        default:
            break;
    }
    APP_ERROR_CHECK(result);
}

bool dfu_bank_is_idle(void)
{
    return m_dfu_state == DFU_STATE_IDLE;
}


/**@brief   Function for preparing flash before receiving an image.
 *
 * @details For lazy erase mode (OTA), this sets up the tracking array and erases
 *          only the first page to signal readiness. Subsequent pages are erased
 *          on-demand when stores target them.
 *          Serial erases subsequent pages as each is reached. A whole-image
 *          erase here would delay the first DATA response for a large image.
 */
static void dfu_prepare_func_app_erase(uint32_t image_size)
{
    mp_storage_handle_active = &m_storage_handle_app;

    m_dfu_state = DFU_STATE_PREPARING;
    dfu_base_address = m_storage_handle_app.block_id;

    if ( is_ota() )
    {
        // Setup for lazy erase
        dfu_image_page_count = NRFX_CEIL_DIV(m_image_size, CODE_PAGE_SIZE);

        if (dfu_image_page_count < 1) dfu_image_page_count = 1; // This should not happen

        static uint8_t dfu_page_erased_static[256];
        dfu_page_erased = dfu_page_erased_static;
        memset(dfu_page_erased, 0, dfu_image_page_count);

        uint32_t err_code = pstorage_clear(&m_storage_handle_app, CODE_PAGE_SIZE);
        APP_ERROR_CHECK(err_code);
    }
    else
    {
        flash_nrf5x_erase(DFU_BANK_0_REGION_START, CODE_PAGE_SIZE);

        // invoke complete callback
        pstorage_callback_handler(&m_storage_handle_app, PSTORAGE_CLEAR_OP_CODE, NRF_SUCCESS, NULL, 0);
    }
}


/**@brief   Function for handling behaviour when clear operation has completed.
 */
static void dfu_cleared_func_app(void)
{
    dfu_update_status_t update_status = { 0 };
    update_status.status_code = DFU_BANK_0_ERASED;
    bootloader_dfu_update_process(&update_status);
}


/**@brief   Function for calculating storage offset for receiving SoftDevice image.
 *
 * @details When a new SoftDevice is received it will be temporary stored in flash before moved to
 *          address 0x0. In order to succesfully validate transfer and relocation it is important
 *          that temporary image and final installed image does not ovwerlap hence an offset must
 *          be calculated in case new image is larger than currently installed SoftDevice.
 */
uint32_t offset_calculate(uint32_t sd_image_size)
{
    uint32_t offset = 0;

    if (m_start_packet.sd_image_size > DFU_BANK_0_REGION_START)
    {
        uint32_t page_mask = (CODE_PAGE_SIZE - 1);
        uint32_t diff = m_start_packet.sd_image_size - DFU_BANK_0_REGION_START;

        offset = diff & ~page_mask;

        // Align offset to next page if image size is not page sized.
        if ((diff & page_mask) > 0)
        {
            offset += CODE_PAGE_SIZE;
        }
    }

    return offset;
}


/**@brief Function for activating received SoftDevice image.
 *
 *  @note This function will not move the SoftDevice image.
 *        The bootloader settings will be marked as SoftDevice update complete and the swapping of
 *        current SoftDevice will occur after system reset.
 *
 * @return NRF_SUCCESS on success.
 */
static uint32_t dfu_activate_sd(void)
{
    dfu_update_status_t update_status;

    update_status.status_code    = DFU_UPDATE_SD_COMPLETE;
    update_status.app_crc        = m_image_crc;
    update_status.sd_image_start = DFU_BANK_0_REGION_START;
    update_status.sd_size        = m_start_packet.sd_image_size;
    update_status.bl_size        = m_start_packet.bl_image_size;
    update_status.app_size       = m_start_packet.app_image_size;

    bootloader_dfu_update_process(&update_status);

    return NRF_SUCCESS;
}


/**@brief Function for activating received Application image.
 *
 *  @details This function will move the received application image fram swap (bank 1) to
 *           application area (bank 0).
 *
 * @return NRF_SUCCESS on success. Error code otherwise.
 */
static uint32_t dfu_activate_app(void)
{
    dfu_update_status_t update_status = { 0 };

    memset(&update_status, 0, sizeof(dfu_update_status_t ));
    update_status.status_code = DFU_UPDATE_APP_COMPLETE;
    update_status.app_crc     = m_image_crc;
    update_status.app_size    = m_start_packet.app_image_size;

    bootloader_dfu_update_process(&update_status);

    return NRF_SUCCESS;
}


/**@brief Function for activating received Bootloader image.
 *
 *  @note This function will not move the bootloader image.
 *        The bootloader settings will be marked as Bootloader update complete and the swapping of
 *        current bootloader will occur after system reset.
 *
 * @return NRF_SUCCESS on success.
 */
static uint32_t dfu_activate_bl(void)
{
    dfu_update_status_t update_status = {0};

    update_status.status_code = DFU_UPDATE_BOOT_COMPLETE;
    update_status.app_crc     = m_image_crc;
    update_status.sd_size     = m_start_packet.sd_image_size;
    update_status.bl_size     = m_start_packet.bl_image_size;
    update_status.app_size    = m_start_packet.app_image_size;

    bootloader_dfu_update_process(&update_status);

    return NRF_SUCCESS;
}


uint32_t dfu_init(void)
{
    uint32_t                err_code;
    pstorage_module_param_t storage_module_param = {.cb = pstorage_callback_handler};

    m_init_packet_length = 0;
    m_image_crc          = 0;
#ifdef DUAL_BLE_DFU
    m_secure_transfer = false;
#endif

    // Reset lazy erase state
    dfu_page_erased = NULL;
    dfu_image_page_count = 0;
    dfu_base_address = 0;

    err_code = pstorage_register(&storage_module_param, &m_storage_handle_app);
    if (err_code != NRF_SUCCESS)
    {
        m_dfu_state = DFU_STATE_INIT_ERROR;
        return err_code;
    }

    m_storage_handle_app.block_id  = DFU_BANK_0_REGION_START;

    m_data_received = 0;
    m_dfu_state     = DFU_STATE_IDLE;

    return NRF_SUCCESS;
}


void dfu_register_callback(dfu_callback_t callback_handler)
{
    m_data_pkt_cb = callback_handler;
}

static uint32_t start_packet(dfu_start_packet_t const *start, bool secure_command)
{
    uint32_t err_code;

    if (DFU_STATE_IDLE != m_dfu_state)
    {
        return NRF_ERROR_INVALID_STATE;
    }

    m_start_packet = *start;

    err_code = dfu_start_packet_validate(&m_start_packet, &m_image_size);
    VERIFY_SUCCESS(err_code);
    uint32_t const base = DFU_BANK_0_REGION_START;
    if (m_image_size > bootloader_app_write_limit(base) - base)
    {
        return NRF_ERROR_DATA_SIZE;
    }

    m_functions.prepare  = dfu_prepare_func_app_erase;
    m_functions.cleared  = dfu_cleared_func_app;

    if (IS_UPDATING_SD(m_start_packet))
    {
        m_functions.activate = dfu_activate_sd;
    }
    else if (IS_UPDATING_BL(m_start_packet))
    {
        m_functions.activate = dfu_activate_bl;
    }
    else
    {
        m_functions.activate = dfu_activate_app;
    }

#ifdef DUAL_BLE_DFU
    m_secure_transfer = secure_command;
#else
    (void)secure_command;
#endif
    bootloader_dfu_activity_mark();

    m_waiting_for_first_page = !secure_command;
    if (m_waiting_for_first_page)
    {
        // Keep the installed image bootable through negotiation and partial DATA.
        m_dfu_state = DFU_STATE_RDY;
        if (m_data_pkt_cb != NULL)
        {
            m_data_pkt_cb(START_PACKET, NRF_SUCCESS, NULL);
        }
        return NRF_SUCCESS;
    }
    // Secure reaches this point after checking its init command, including
    // its signature on signed builds. Signal ready after the erase finishes.
    m_functions.prepare(m_image_size);
    return NRF_SUCCESS;
}

uint32_t dfu_start_pkt_handle(dfu_update_packet_t *p_packet)
{
    return start_packet(p_packet->params.start_packet, false);
}

#ifdef DUAL_BLE_DFU
void dfu_secure_activity(void) { bootloader_dfu_activity_mark(); }

uint32_t dfu_secure_start(uint32_t size, const uint8_t digest[32]) {
    if (!is_ota() || (m_dfu_state != DFU_STATE_IDLE && !m_secure_transfer)) {
        return NRF_ERROR_FORBIDDEN;
    }
    // A Secure client can restart its own interrupted transfer with a fresh
    // validated command. Legacy must finish or reset before Secure can start.
    m_dfu_state = DFU_STATE_IDLE;
    m_data_received = 0;
    memcpy(m_secure_digest, digest, sizeof(m_secure_digest));
    dfu_start_packet_t start = {.dfu_update_mode = DFU_UPDATE_APP, .app_image_size = size};
    return start_packet(&start, true);
}
#endif


static uint32_t store_data(uint8_t *data, uint32_t length, uint32_t offset)
{
    if (is_ota())
    {
        uint32_t result;
        while ((result = pstorage_store(mp_storage_handle_active, data, length, offset)) == NRF_ERROR_NO_MEM)
        {
            (void)proc_soc();
        }
        return result;
    }

    // The first page was erased by prepare. Erase each further page once,
    // including when a serial packet crosses a page boundary.
    uint32_t next_page = MAX(CODE_PAGE_SIZE, NRFX_CEIL_DIV(offset, CODE_PAGE_SIZE) * CODE_PAGE_SIZE);
    if (next_page < offset + length)
    {
        flash_nrf5x_erase(DFU_BANK_0_REGION_START + next_page, offset + length - next_page);
    }
    flash_nrf5x_write_erased(DFU_BANK_0_REGION_START + offset, data, length);
    return NRF_SUCCESS;
}

uint32_t dfu_data_pkt_handle(dfu_update_packet_t * p_packet)
{
    uint32_t   data_length;
    uint32_t   err_code;
    uint32_t * p_data;

    VERIFY_PARAM_NOT_NULL(p_packet);

    // Check pointer alignment.
    if (!is_word_aligned(p_packet->params.data_packet.p_data_packet))
    {
        // The p_data_packet is not word aligned address.
        return NRF_ERROR_INVALID_ADDR;
    }

    switch (m_dfu_state)
    {
        case DFU_STATE_RDY:
        case DFU_STATE_RX_INIT_PKT:
            return NRF_ERROR_INVALID_STATE;

        case DFU_STATE_RX_DATA_PKT:
            if ((m_data_received > m_image_size) ||
                (p_packet->params.data_packet.packet_length >
                 ((m_image_size - m_data_received) / sizeof(uint32_t))))
            {
                // The caller is trying to write more bytes into the flash than the size provided to
                // the dfu_image_size_set function. This is treated as a serious error condition and
                // an unrecoverable one. Hence point the variable mp_app_write_address to the top of
                // the flash area. This will ensure that all future application data packet writes
                // will be blocked because of the above check.
                m_data_received = 0xFFFFFFFF;

                return NRF_ERROR_DATA_SIZE;
            }

            data_length = p_packet->params.data_packet.packet_length * sizeof(uint32_t);

            bootloader_dfu_activity_mark();

            p_data = (uint32_t *)p_packet->params.data_packet.p_data_packet;

            if (m_waiting_for_first_page)
            {
                const uint32_t required = MIN(m_image_size, CODE_PAGE_SIZE);
                const uint32_t take = MIN(data_length, required - m_data_received);
                memcpy(m_first_page + m_data_received, p_data, take);
                if (m_data_received + take < required)
                {
                    m_data_received += data_length;
                    if (m_data_pkt_cb != NULL)
                        m_data_pkt_cb(DATA_PACKET, NRF_SUCCESS, (uint8_t *)p_data);
                    return NRF_ERROR_INVALID_LENGTH; // accepted, more DATA required
                }
                if (m_start_packet.dfu_update_mode == DFU_UPDATE_APP &&
                    !bootloader_image_vectors_valid(m_first_page, required, DFU_BANK_0_REGION_START, m_image_size))
                {
                    m_dfu_state = DFU_STATE_INIT_ERROR;
                    return NRF_ERROR_INVALID_DATA;
                }
                m_functions.prepare(m_image_size);
                uint32_t started = board_millis();
                while (m_dfu_state == DFU_STATE_PREPARING)
                {
                    (void)proc_soc(); // service flash without re-entering the BLE receiver
                    if ((uint32_t)(board_millis() - started) >= 10000u)
                        otafix_system_reset();
                }
                m_waiting_for_first_page = false;
                if (m_data_received != 0)
                {
                    err_code = store_data(m_first_page, m_data_received, 0);
                    VERIFY_SUCCESS(err_code);
                }
            }

            // Keep the crossing packet in its original transport buffer until
            // pstorage finishes. Legacy BLE identifies the last packet by pointer.
            err_code = store_data((uint8_t *)p_data, data_length, m_data_received);
            VERIFY_SUCCESS(err_code);
            if (!is_ota() && m_data_pkt_cb != NULL)
                m_data_pkt_cb(DATA_PACKET, NRF_SUCCESS, (uint8_t *)p_data);

            m_data_received += data_length;

            if (m_data_received != m_image_size)
            {
                // The entire image is not received yet. More data is expected.
                err_code = NRF_ERROR_INVALID_LENGTH;
            }
            else
            {
                // The entire image has been received. Return NRF_SUCCESS.
                err_code = NRF_SUCCESS;
            }
            break;

        default:
            err_code = NRF_ERROR_INVALID_STATE;
            break;
    }

    return err_code;
}


uint32_t dfu_init_pkt_complete(void)
{
    uint32_t err_code = NRF_ERROR_INVALID_STATE;

    // DFU initialization has been done and a start packet has been received.
    if (IMAGE_WRITE_IN_PROGRESS())
    {
        // Image write is already in progress. Cannot handle an init packet now.
        return NRF_ERROR_INVALID_STATE;
    }

    if (m_dfu_state == DFU_STATE_RX_INIT_PKT)
    {
        err_code = dfu_init_prevalidate(m_init_packet,
                                        m_init_packet_length,
                                        m_start_packet.dfu_update_mode,
                                        m_image_size);
        if (err_code == NRF_SUCCESS)
        {
            m_dfu_state = DFU_STATE_RX_DATA_PKT;
#ifdef DFU_ACCEPT_SIGNED_FORMAT
            if (m_data_pkt_cb != NULL)
                m_data_pkt_cb(INIT_PACKET, NRF_SUCCESS, NULL);
#endif
        }
        else
        {
            m_init_packet_length = 0;
        }
    }
    return err_code;
}


uint32_t dfu_init_bytes_handle(uint8_t const *data, uint32_t length)
{
    if ((m_dfu_state != DFU_STATE_RDY && m_dfu_state != DFU_STATE_RX_INIT_PKT) ||
        IMAGE_WRITE_IN_PROGRESS())
    {
        return NRF_ERROR_INVALID_STATE;
    }
    if (length == 0 || length > sizeof(m_init_packet) - m_init_packet_length)
    {
        return NRF_ERROR_INVALID_LENGTH;
    }
    m_dfu_state = DFU_STATE_RX_INIT_PKT;
    bootloader_dfu_activity_mark();
    memcpy(&m_init_packet[m_init_packet_length], data, length);
    m_init_packet_length += length;
    return NRF_SUCCESS;
}

// The HCI serial transport reports word counts. BLE writes carry exact byte counts.
uint32_t dfu_init_pkt_handle(dfu_update_packet_t * p_packet)
{
    uint32_t const words = p_packet->params.data_packet.packet_length;
    if (words > sizeof(m_init_packet) / sizeof(uint32_t))
    {
        return NRF_ERROR_INVALID_LENGTH;
    }
    return dfu_init_bytes_handle((uint8_t const *)p_packet->params.data_packet.p_data_packet,
                                 words * sizeof(uint32_t));
}


uint32_t dfu_image_validate()
{
    uint32_t err_code;

    switch (m_dfu_state)
    {
        case DFU_STATE_RX_DATA_PKT:
            // Check if the application image write has finished.
            if (m_data_received != m_image_size)
            {
                // Image not yet fully transfered by the peer or the peer has attempted to write
                // too much data. Hence the validation should fail.
                err_code = NRF_ERROR_INVALID_STATE;
            }
            else
            {
                m_dfu_state = DFU_STATE_VALIDATE;

                bootloader_dfu_activity_mark();
#ifdef DUAL_BLE_DFU
                if (m_secure_transfer) {
                    sha256_ctx_t sha;
                    uint8_t digest[32];
                    const uint8_t *image = (const uint8_t *)mp_storage_handle_active->block_id;
                    sha256_init(&sha);
                    sha256_update(&sha, image, m_image_size);
                    sha256_final(&sha, digest);
                    err_code = memcmp(digest, m_secure_digest, sizeof(digest)) == 0 ?
                               NRF_SUCCESS : NRF_ERROR_INVALID_DATA;
                    m_image_crc = crc16_compute(image, m_image_size, NULL);
                } else
#endif
                err_code = dfu_init_postvalidate((uint8_t *)mp_storage_handle_active->block_id,
                                                 m_image_size,
                                                 &m_image_crc);
                VERIFY_SUCCESS(err_code);

                err_code = dfu_image_policy_validate(
                    (uint8_t *)mp_storage_handle_active->block_id,
                    m_image_size,
                    &m_start_packet);
                VERIFY_SUCCESS(err_code);

                m_dfu_state = DFU_STATE_WAIT_4_ACTIVATE;
            }
            break;

        default:
            err_code = NRF_ERROR_INVALID_STATE;
            break;
    }

    return err_code;
}


uint32_t dfu_image_activate()
{
    uint32_t err_code;

    switch (m_dfu_state)
    {
        case DFU_STATE_WAIT_4_ACTIVATE:
            m_dfu_state = DFU_STATE_ACTIVATING;

            err_code = m_functions.activate();
            break;

        default:
            err_code = NRF_ERROR_INVALID_STATE;
            break;
    }

    return err_code;
}


void dfu_reset(void)
{
    dfu_update_status_t update_status = { 0 };

    update_status.status_code = DFU_RESET;

    // If we are still receiving packets, and we are expecting more of them,
    //  and we receive the RESET command, this means the DFU app is trying
    //  to interrupt and recover a failed previous attempt of FLASHing a new
    //  application. Make sure to reboot into DFU mode instead of starting
    //  a previously stored application (specially valid for double bank
    //  bootloaders
    update_status.restart_into_bootloader = (m_dfu_state == DFU_STATE_RX_DATA_PKT && m_data_received != m_image_size);

    bootloader_dfu_update_process(&update_status);
}


static uint32_t dfu_compare_block(uint32_t * ptr1, uint32_t * ptr2, uint32_t len)
{
    sd_mbr_command_t sd_mbr_cmd;

    sd_mbr_cmd.command             = SD_MBR_COMMAND_COMPARE;
    sd_mbr_cmd.params.compare.ptr1 = ptr1;
    sd_mbr_cmd.params.compare.ptr2 = ptr2;
    sd_mbr_cmd.params.compare.len  = len / sizeof(uint32_t);

    return sd_mbr_command(&sd_mbr_cmd);
}


static uint32_t dfu_copy_sd(uint32_t * src, uint32_t * dst, uint32_t len)
{
    sd_mbr_command_t sd_mbr_cmd;

    sd_mbr_cmd.command            = SD_MBR_COMMAND_COPY_SD;
    sd_mbr_cmd.params.copy_sd.src = src;
    sd_mbr_cmd.params.copy_sd.dst = dst;
    sd_mbr_cmd.params.copy_sd.len = len / sizeof(uint32_t);

    return sd_mbr_command(&sd_mbr_cmd);
}


static uint32_t dfu_sd_img_block_swap(uint32_t * src,
                                      uint32_t * dst,
                                      uint32_t len,
                                      uint32_t block_size)
{
    // It is neccesarry to swap the new SoftDevice in 3 rounds to ensure correct copy of data
    // and verification of data in case power reset occurs during write to flash.
    // To ensure the robustness of swapping the images are compared backwards till start of
    // image swap. If the back is identical everything is swapped.
    uint32_t err_code = dfu_compare_block(src, dst, len);
    if (err_code == NRF_SUCCESS)
    {
        return err_code;
    }

    if ((uint32_t)dst > SOFTDEVICE_REGION_START)
    {
        err_code = dfu_sd_img_block_swap((uint32_t *)((uint32_t)src - block_size),
                                         (uint32_t *)((uint32_t)dst - block_size),
                                         block_size,
                                         block_size);
        VERIFY_SUCCESS(err_code);
    }

    err_code = dfu_copy_sd(src, dst, len);
    VERIFY_SUCCESS(err_code);

    return dfu_compare_block(src, dst, len);
}


uint32_t dfu_sd_image_swap(void)
{
    bootloader_settings_t boot_settings;

    bootloader_settings_get(&boot_settings);

    if (boot_settings.sd_image_size == 0)
    {
        return NRF_SUCCESS;
    }

    if ((SOFTDEVICE_REGION_START + boot_settings.sd_image_size) > boot_settings.sd_image_start)
    {
        uint32_t err_code;
        uint32_t sd_start        = SOFTDEVICE_REGION_START;
        uint32_t block_size      = (boot_settings.sd_image_start - sd_start) / 2;

        /* ##### FIX START ##### */
        block_size &= ~(uint32_t)(CODE_PAGE_SIZE - 1);
        /* ##### FIX END ##### */

        uint32_t image_end       = boot_settings.sd_image_start + boot_settings.sd_image_size;

        uint32_t img_block_start = boot_settings.sd_image_start + 2 * block_size;
        uint32_t sd_block_start  = sd_start + 2 * block_size;

        if (SD_SIZE_GET(MBR_SIZE) < boot_settings.sd_image_size)
        {
            // This will clear a page thus ensuring the old image is invalidated before swapping.
            err_code = dfu_copy_sd((uint32_t *)(sd_start + block_size),
                                   (uint32_t *)(sd_start + block_size),
                                   sizeof(uint32_t));
            VERIFY_SUCCESS(err_code);

            err_code = dfu_copy_sd((uint32_t *)sd_start, (uint32_t *)sd_start, sizeof(uint32_t));
            VERIFY_SUCCESS(err_code);
        }

        return dfu_sd_img_block_swap((uint32_t *)img_block_start,
                                     (uint32_t *)sd_block_start,
                                     image_end - img_block_start,
                                     block_size);
    }
    else
    {
        if (boot_settings.sd_image_size != 0)
        {
            return dfu_copy_sd((uint32_t *)boot_settings.sd_image_start,
                               (uint32_t *)SOFTDEVICE_REGION_START,
                               boot_settings.sd_image_size);
        }
    }

    return NRF_SUCCESS;
}


uint32_t dfu_bl_image_swap(void)
{
    bootloader_settings_t bootloader_settings;
    sd_mbr_command_t      sd_mbr_cmd;

    bootloader_settings_get(&bootloader_settings);

    if (bootloader_settings.bl_image_size != 0)
    {
        uint32_t bl_image_start = (bootloader_settings.sd_image_size == 0) ?
                                  DFU_BANK_0_REGION_START :
                                  bootloader_settings.sd_image_start +
                                  bootloader_settings.sd_image_size;

        sd_mbr_cmd.command               = SD_MBR_COMMAND_COPY_BL;
        sd_mbr_cmd.params.copy_bl.bl_src = (uint32_t *)(bl_image_start);
        sd_mbr_cmd.params.copy_bl.bl_len = bootloader_settings.bl_image_size / sizeof(uint32_t);

        return sd_mbr_command(&sd_mbr_cmd);
    }
    return NRF_SUCCESS;
}

uint32_t dfu_bl_image_validate(void)
{
    bootloader_settings_t bootloader_settings;

    sd_mbr_command_t      sd_mbr_cmd_1;
    sd_mbr_command_t      sd_mbr_cmd_2;

    bootloader_settings_get(&bootloader_settings);

    if (bootloader_settings.bl_image_size != 0)
    {
		/*
		 * The problem with updating the bootloader from a dual to single bank bootloader is that the new
		 * bootloader expects the firmware image to be at the start of BANK 0, while it's actually loaded
		 * to BANK1 by the old bootloader. After the update the new single bank bootloader verifies that
		 * the image was correctly written to flash by comparing itself with the firmware image that it
		 * expects to be located in BANK0. Since the actual firmware image is in BANK 1 this check will
		 * fail and the new bootloader updates itself with whatever data located in BANK0 using the MBR.

		 * The fix is to modify the dfu_bl_image_validate() function in dfu_single_bank.c run verification
		 * on both addresses (BANK0 and BANK1)
		*/
        uint32_t bl_image_start_1 = (bootloader_settings.sd_image_size == 0) ?
                                  DFU_BANK_0_REGION_START :
                                  bootloader_settings.sd_image_start +
                                  bootloader_settings.sd_image_size;

        sd_mbr_cmd_1.command             = SD_MBR_COMMAND_COMPARE;
        sd_mbr_cmd_1.params.compare.ptr1 = (uint32_t *)BOOTLOADER_REGION_START;
        sd_mbr_cmd_1.params.compare.ptr2 = (uint32_t *)(bl_image_start_1);
        sd_mbr_cmd_1.params.compare.len  = bootloader_settings.bl_image_size / sizeof(uint32_t);

        uint32_t err_code = sd_mbr_command(&sd_mbr_cmd_1);
        if (err_code == NRF_SUCCESS) {
          return NRF_SUCCESS;
        }

        uint32_t bl_image_start_2 = (bootloader_settings.sd_image_size == 0) ?
                                  DFU_BANK_1_REGION_START :
                                  bootloader_settings.sd_image_start +
                                  bootloader_settings.sd_image_size;

        sd_mbr_cmd_2.command             = SD_MBR_COMMAND_COMPARE;
        sd_mbr_cmd_2.params.compare.ptr1 = (uint32_t *)BOOTLOADER_REGION_START;
        sd_mbr_cmd_2.params.compare.ptr2 = (uint32_t *)(bl_image_start_2);
        sd_mbr_cmd_2.params.compare.len  = bootloader_settings.bl_image_size / sizeof(uint32_t);

        return sd_mbr_command(&sd_mbr_cmd_2);
    }
    return NRF_SUCCESS;
}


uint32_t dfu_sd_image_validate(void)
{
    bootloader_settings_t bootloader_settings;
    sd_mbr_command_t      sd_mbr_cmd;

    bootloader_settings_get(&bootloader_settings);

    if (bootloader_settings.sd_image_size == 0)
    {
        return NRF_SUCCESS;
    }

    if ((SOFTDEVICE_REGION_START + bootloader_settings.sd_image_size) > bootloader_settings.sd_image_start)
    {
        uint32_t sd_start        = SOFTDEVICE_REGION_START;
        uint32_t block_size      = (bootloader_settings.sd_image_start - sd_start) / 2;
        uint32_t image_end       = bootloader_settings.sd_image_start +
                                   bootloader_settings.sd_image_size;

        /* ##### FIX START ##### */
        block_size &= ~(uint32_t)(CODE_PAGE_SIZE - 1);
        /* ##### FIX END ##### */

        uint32_t img_block_start = bootloader_settings.sd_image_start + 2 * block_size;
        uint32_t sd_block_start  = sd_start + 2 * block_size;

        if (SD_SIZE_GET(MBR_SIZE) < bootloader_settings.sd_image_size)
        {
            return NRF_ERROR_NULL;
        }

        return dfu_sd_img_block_swap((uint32_t *)img_block_start,
                                     (uint32_t *)sd_block_start,
                                     image_end - img_block_start,
                                     block_size);
    }

    sd_mbr_cmd.command             = SD_MBR_COMMAND_COMPARE;
    sd_mbr_cmd.params.compare.ptr1 = (uint32_t *)SOFTDEVICE_REGION_START;
    sd_mbr_cmd.params.compare.ptr2 = (uint32_t *)bootloader_settings.sd_image_start;
    sd_mbr_cmd.params.compare.len  = bootloader_settings.sd_image_size / sizeof(uint32_t);

    return sd_mbr_command(&sd_mbr_cmd);
}
