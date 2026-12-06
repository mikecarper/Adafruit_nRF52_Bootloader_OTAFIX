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
#include "bootloader_settings.h"
#include "crc16.h"
#include "pstorage.h"
#include "nrf_mbr.h"
#include "dfu_init.h"
#include "dfu_image_policy.h"
#include "sdk_common.h"

static dfu_state_t                  m_dfu_state;                /**< Current DFU state. */
static uint32_t                     m_image_size;               /**< Size of the image that will be transmitted. */

static dfu_start_packet_t           m_start_packet;             /**< Start packet received for this update procedure. Contains update mode and image sizes information to be used for image transfer. */
static uint8_t                      m_init_packet[128];         /**< Init packet, can hold CRC, Hash, Signed Hash and similar, for image validation, integrity check and authorization checking. */
static uint8_t                      m_init_packet_length;       /**< Length of init packet received. */
static uint16_t                     m_image_crc;                /**< Calculated CRC of the image received. */

static pstorage_handle_t            m_storage_handle_swap;      /**< Pstorage handle for the swap area (bank 1). Bank used when updating an application or bootloader without SoftDevice. */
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
            if ((m_dfu_state == DFU_STATE_RX_DATA_PKT) && (m_data_pkt_cb != NULL))
            {
                m_data_pkt_cb(DATA_PACKET, result, p_data);
            }
            break;

        case PSTORAGE_CLEAR_OP_CODE:
            if (m_dfu_state == DFU_STATE_PREPARING)
            {
                m_functions.cleared();
#ifdef DFU_ACCEPT_SIGNED_FORMAT
                // With both Legacy formats, flash preparation follows INIT
                // acceptance for both package formats.
                {
                    m_dfu_state = DFU_STATE_RX_DATA_PKT;
                    if (m_data_pkt_cb != NULL)
                    {
                        m_data_pkt_cb(INIT_PACKET, result, p_data);
                    }
                }
#else
                {
                    m_dfu_state = DFU_STATE_RDY;
                    if (m_data_pkt_cb != NULL)
                    {
                        m_data_pkt_cb(START_PACKET, result, p_data);
                    }
                }
#endif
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


// Bank 0 receives combined SoftDevice packages. Applications and standalone
// bootloaders are staged in bank 1. Both transports erase the same destination.
static void prepare_selected_bank(uint32_t image_size)
{
    m_dfu_state = DFU_STATE_PREPARING;
    if ( is_ota() )
    {
        uint32_t result;
        while ((result = pstorage_clear(mp_storage_handle_active, image_size)) == NRF_ERROR_NO_MEM) {
            while (proc_soc() != NRF_ERROR_NOT_FOUND) {}
        }
        APP_ERROR_CHECK(result);
    }
    else
    {
        flash_nrf5x_erase(mp_storage_handle_active->block_id, image_size);
        pstorage_callback_handler(mp_storage_handle_active, PSTORAGE_CLEAR_OP_CODE, NRF_SUCCESS, NULL, 0);
    }
}


/**@brief   Function for handling behaviour when clear operation has completed.
 */
static void dfu_cleared_func_swap(void)
{
    // Do nothing.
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
 *          address 0x0. In order to successfully validate transfer and relocation it is important
 *          that temporary image and final installed image does not overlap hence an offset must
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
    dfu_update_status_t update_status = {0};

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
 *  @details This function will move the received application image from swap (bank 1) to
 *           application area (bank 0).
 *
 * @return NRF_SUCCESS on success. Error code otherwise.
 */
static uint32_t dfu_activate_app(void)
{
    // Commit the staged image identity before erasing anything in bank 0.
    // The normal reset handoff resumes the copy after a loss of power.
    dfu_update_status_t status = {
        .status_code = DFU_UPDATE_APP_COMPLETE,
        .app_staged = true,
        .app_crc = m_image_crc,
        .app_size = m_start_packet.app_image_size
    };
    bootloader_dfu_update_process(&status);
    return NRF_SUCCESS;
}

uint32_t dfu_copy_staged_application(uint32_t size, uint16_t crc)
{
    uint8_t const *staged = (uint8_t const *)DFU_BANK_1_REGION_START;
    uintptr_t const active = DFU_BANK_0_REGION_START;
    if (crc16_compute(staged, size, NULL) != crc) {
        return NRF_ERROR_INVALID_DATA;
    }
    // The page-cache flush already skips identical pages, including those
    // completed before a reset, and feeds the watchdog between flash writes.
    flash_nrf5x_write(active, staged, size, true);
    flash_nrf5x_flush(true);
    return memcmp((const void *)active, staged, size) == 0 ? NRF_SUCCESS : NRF_ERROR_INTERNAL;
}

static bool staging_would_overwrite_application(uint32_t image_size)
{
    bootloader_settings_t const *settings;
    bootloader_util_settings_get(&settings);
    if (settings->bank_0 == BANK_VALID_APP && settings->bank_0_size != 0) {
        return settings->bank_0_size > DFU_IMAGE_MAX_SIZE_BANKED && bootloader_app_is_valid();
    }
    if (!bootloader_app_is_valid()) return false;

    // Debugger-installed and older UF2 applications can lack a recorded size.
    // Preserve any programmed words in the whole pending erase range.
    uint32_t const *bank = (uint32_t const *)DFU_BANK_1_REGION_START;
    uint32_t erase_size = (image_size + CODE_PAGE_SIZE - 1u) & ~(CODE_PAGE_SIZE - 1u);
    for (uint32_t i = 0; i < erase_size / sizeof(*bank); ++i) {
        if (bank[i] != UINT32_MAX) return true;
    }
    return false;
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

    err_code = pstorage_register(&storage_module_param, &m_storage_handle_app);
    if (err_code != NRF_SUCCESS)
    {
        m_dfu_state = DFU_STATE_INIT_ERROR;
        return err_code;
    }

    m_storage_handle_app.block_id  = DFU_BANK_0_REGION_START;
    m_storage_handle_swap          = m_storage_handle_app;
    m_storage_handle_swap.block_id = DFU_BANK_1_REGION_START;

    m_data_received = 0;
    m_dfu_state     = DFU_STATE_IDLE;

    return NRF_SUCCESS;
}


void dfu_register_callback(dfu_callback_t callback_handler)
{
    m_data_pkt_cb = callback_handler;
}


uint32_t dfu_start_pkt_handle(dfu_update_packet_t * p_packet)
{
    uint32_t err_code;

    if (DFU_STATE_IDLE != m_dfu_state)
    {
        return NRF_ERROR_INVALID_STATE;
    }

    m_start_packet = *(p_packet->params.start_packet);

    err_code = dfu_start_packet_validate(&m_start_packet, &m_image_size);
    VERIFY_SUCCESS(err_code);
    if (m_image_size > DFU_IMAGE_MAX_SIZE_FULL)
    {
        return NRF_ERROR_DATA_SIZE;
    }

    if (IS_UPDATING_SD(m_start_packet))
    {
        uint32_t const base = DFU_BANK_0_REGION_START;
        if (m_image_size > bootloader_app_write_limit(base) - base)
            return NRF_ERROR_DATA_SIZE;
        mp_storage_handle_active = &m_storage_handle_app;
        m_functions.cleared  = dfu_cleared_func_app;
        m_functions.activate = dfu_activate_sd;
    }
    else
    {
        uint32_t const limit = bootloader_app_write_limit(DFU_BANK_0_REGION_START);
        if (m_image_size > DFU_IMAGE_MAX_SIZE_BANKED || DFU_BANK_1_REGION_START >= limit ||
            m_image_size > limit - DFU_BANK_1_REGION_START)
        {
            return NRF_ERROR_DATA_SIZE;
        }
        if (staging_would_overwrite_application(m_image_size))
        {
            return NRF_ERROR_DATA_SIZE;
        }

        mp_storage_handle_active = &m_storage_handle_swap;
        m_functions.cleared = dfu_cleared_func_swap;
        if (IS_UPDATING_BL(m_start_packet))
        {
            m_functions.activate = dfu_activate_bl;
        }
        else
        {
            m_functions.activate = dfu_activate_app;
        }
    }

    bootloader_dfu_activity_mark();

#ifdef DFU_ACCEPT_SIGNED_FORMAT
    {
        // The START tuple is not authenticated by the Legacy DFU protocol.
        // Determine the package format and validate INIT before any erase.
        m_dfu_state = DFU_STATE_RDY;
        if (m_data_pkt_cb != NULL)
        {
            m_data_pkt_cb(START_PACKET, NRF_SUCCESS, NULL);
        }
    }
#else
    {
        // Unsigned DFU has no later authentication gate.
        prepare_selected_bank(m_image_size);
    }
#endif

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

            if ( is_ota() )
            {
                while(1) {
                    err_code = pstorage_store(mp_storage_handle_active, (uint8_t *)p_data, data_length, m_data_received);
                    if (err_code != NRF_ERROR_NO_MEM)
                        break;
                    // No space, wait until an entry in the queue is freed
                    while (NRF_ERROR_NOT_FOUND != proc_soc()) {
                        // nothing
                    }
                }
                VERIFY_SUCCESS(err_code);
            }
            else
            {
                flash_nrf5x_write(
                    mp_storage_handle_active->block_id + m_data_received,
                    p_data, data_length, false);
                pstorage_callback_handler(mp_storage_handle_active, PSTORAGE_STORE_OP_CODE, NRF_SUCCESS, (uint8_t *) p_data, data_length);
            }

            m_data_received += data_length;

            if (m_data_received != m_image_size)
            {
                // The entire image is not received yet. More data is expected.
                err_code = NRF_ERROR_INVALID_LENGTH;
            }
            else
            {
                if ( !is_ota() ) flash_nrf5x_flush(false);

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
#ifdef DFU_ACCEPT_SIGNED_FORMAT
            {
                prepare_selected_bank(m_image_size);
            }
#else
            {
                m_dfu_state = DFU_STATE_RX_DATA_PKT;
            }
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
                // Image not yet fully transferred by the peer or the peer has attempted to write
                // too much data. Hence the validation should fail.
                err_code = NRF_ERROR_INVALID_STATE;
            }
            else
            {
                m_dfu_state = DFU_STATE_VALIDATE;

                bootloader_dfu_activity_mark();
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
    // It is necessary to swap the new SoftDevice in 3 rounds to ensure correct copy of data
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


static uint32_t process_softdevice_image(bool validate)
{
    bootloader_settings_t settings;
    bootloader_settings_get(&settings);
    uint32_t const size = settings.sd_image_size;
    uint32_t const src = settings.sd_image_start;
    uint32_t const dst = SOFTDEVICE_REGION_START;
    if (size == 0) return NRF_SUCCESS;
    if (dst + size <= src) {
        return validate ? dfu_compare_block((uint32_t *)dst, (uint32_t *)src, size)
                        : dfu_copy_sd((uint32_t *)src, (uint32_t *)dst, size);
    }

    // The overlapping case uses the same power-loss-resumable block traversal
    // for both validation and copying.
    uint32_t const block_size = ((src - dst) / 2) & ~(CODE_PAGE_SIZE - 1u);
    if (SD_SIZE_GET(MBR_SIZE) < size) {
        if (validate) return NRF_ERROR_NULL;
        uint32_t *middle = (uint32_t *)(dst + block_size);
        uint32_t result = dfu_copy_sd(middle, middle, sizeof(uint32_t));
        VERIFY_SUCCESS(result);
        result = dfu_copy_sd((uint32_t *)dst, (uint32_t *)dst, sizeof(uint32_t));
        VERIFY_SUCCESS(result);
    }
    return dfu_sd_img_block_swap((uint32_t *)(src + 2 * block_size),
                                 (uint32_t *)(dst + 2 * block_size),
                                 size - 2 * block_size, block_size);
}

uint32_t dfu_sd_image_swap(void)
{
    return process_softdevice_image(false);
}

uint32_t dfu_sd_image_validate(void)
{
    return process_softdevice_image(true);
}

uint32_t dfu_bl_image_swap(void)
{
    bootloader_settings_t bootloader_settings;
    sd_mbr_command_t      sd_mbr_cmd;

    bootloader_settings_get(&bootloader_settings);

    if (bootloader_settings.bl_image_size != 0)
    {
        uint32_t bl_image_start = (bootloader_settings.sd_image_size == 0) ?
                                  DFU_BANK_1_REGION_START :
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
    bootloader_settings_t settings;
    bootloader_settings_get(&settings);
    uint32_t const size = settings.bl_image_size;
    if (size == 0) return NRF_SUCCESS;

    uint32_t *installed = (uint32_t *)BOOTLOADER_REGION_START;
    if (settings.sd_image_size != 0) {
        return dfu_compare_block(installed, (uint32_t *)(settings.sd_image_start + settings.sd_image_size), size);
    }
    // The staged image may have been installed by either banking layout.
    if (dfu_compare_block(installed, (uint32_t *)DFU_BANK_0_REGION_START, size) == NRF_SUCCESS) {
        return NRF_SUCCESS;
    }
    return dfu_compare_block(installed, (uint32_t *)DFU_BANK_1_REGION_START, size);
}
