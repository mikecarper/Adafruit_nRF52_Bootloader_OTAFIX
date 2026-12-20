/* The production single-bank receiver and signed INIT verifier run against a
 * simulated asynchronous page erase. No SoftDevice or flash is touched. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#define __STATIC_INLINE static inline
#define __REV(value) __builtin_bswap32(value)
#include "dfu.h"
#include "dfu_bank_internal.h"
#include "dfu_init.h"
#include "dfu_signature.h"
#include "crc16.h"
#include "dfu_image_policy.h"
#include "bootloader.h"
#include "usb/uf2/bootloader_image.h"
#undef DFU_BANK_0_REGION_START
#undef DFU_IMAGE_MAX_SIZE_FULL
#define DFU_BANK_0_REGION_START 0x26000u
#define DFU_IMAGE_MAX_SIZE_FULL 0xC4000u
#include "sha256.h"
#include "ota_layout.h"
#define MOTA_BOOTLOADER_VERSION 1
const bootloader_update_envelope_t bootloaderUpdateManifest = {0};
#ifndef SIGNED_FW
#define SECURE_DFU_BOOTLOADER 1
#endif
#define DFU_STAGED_BOOTLOADER 1
bool bootloader_app_is_valid(void) { return true; }
#define BOOTLOADER_ADDR_NEW_RECEIVED (MOTA_NRF52_EXTRAFS_START - DFU_BL_IMAGE_MAX_SIZE)
static bool room;
static bool bootloader_staging_available(void) { return room; }
static bool stage_selected, stage_allows_endf;
static bool bootloader_staging_begin(bool allow_endf_scan) {
    stage_allows_endf = allow_endf_scan;
    if (!bootloader_staging_available()) return false;
    stage_selected = true;
    return true;
}
static uint32_t bootloader_staging_address(void) { return BOOTLOADER_ADDR_NEW_RECEIVED; }
static unsigned staging_resets;
static void bootloader_staging_reset(void) { ++staging_resets; stage_selected = false; }
uint32_t bootloader_app_write_limit(uint32_t base) { return base + DFU_IMAGE_MAX_SIZE_FULL; }
#define VERIFY_SUCCESS(code) do { if (code) return code; } while (0)
#define VERIFY_PARAM_NOT_NULL(p) do { if (!(p)) return NRF_ERROR_NULL; } while (0)
#define APP_ERROR_CHECK(code) assert((code) == NRF_SUCCESS)
#define NRFX_CEIL_DIV(n, d) (((n) + (d) - 1u) / (d))
#define PSTORAGE_STORE_OP_CODE 1u
#define PSTORAGE_CLEAR_OP_CODE 3u

typedef struct { uint32_t block_id; } pstorage_handle_t;
typedef struct {
    void (*cb)(pstorage_handle_t *, uint8_t, uint32_t, uint8_t *, uint32_t);
} pstorage_module_param_t;
static uint8_t *dfu_page_erased;
static uint32_t dfu_image_page_count, dfu_base_address;
static unsigned erases, stores, callbacks;
static bool low_power;
bool dfu_power_low(void) { return low_power; }
static unsigned invalidations;
static uint32_t last_packet;
static uint8_t *last_data;
static bool init_accepted;
static pstorage_module_param_t storage;
static pstorage_handle_t *pending_clear;
static bool bluetooth = true;
static uint8_t installed[CODE_PAGE_SIZE * 11], staged[DFU_BL_IMAGE_MAX_SIZE], stack_image[252];
static uint8_t *received_image(void) {
    assert(dfu_base_address == DFU_BANK_0_REGION_START || dfu_base_address == BOOTLOADER_ADDR_NEW_RECEIVED);
    return dfu_base_address == DFU_BANK_0_REGION_START ? installed : staged;
}
uint32_t dfu_image_policy_validate(const uint8_t *data, uint32_t len, const dfu_start_packet_t *start) {
    assert(data == received_image() && start->dfu_update_mode == DFU_UPDATE_BL);
    assert(len == sizeof(staged) && !start->sd_image_size);
    return NRF_SUCCESS;
}
static struct {
    pstorage_handle_t *handle;
    uint8_t *data;
    uint32_t length, offset;
} queued[3];
static unsigned queued_count;
static unsigned progress, progress_total;
#include "dfu_status.h"
static dfu_ui_state_t phase;
void board_dfu_status(dfu_ui_state_t state) { phase = state; }
void board_dfu_progress(uint32_t written, uint32_t total) {
    assert(written > 0 && written <= total);
    progress = written;
    progress_total = total;
}
static bool is_ota(void) { return bluetooth; }
static uint32_t pstorage_register(pstorage_module_param_t *p, pstorage_handle_t *h) {
    (void)h; storage = *p; return NRF_SUCCESS;
}
static uint32_t pstorage_clear(pstorage_handle_t *h, uint32_t size) {
    assert(size == CODE_PAGE_SIZE && !pending_clear && init_accepted);
    ++erases; pending_clear = h; return NRF_SUCCESS;
}
static uint32_t pstorage_store(pstorage_handle_t *h, uint8_t *data, uint32_t length, uint32_t offset) {
    assert(erases >= 1 && !pending_clear && queued_count < 3 && length + offset <= sizeof(installed));
    queued[queued_count].handle = h;
    queued[queued_count].data = data;
    queued[queued_count].offset = offset;
    queued[queued_count++].length = length;
    ++stores;
    return NRF_SUCCESS;
}
static void complete_stores(void) {
    for (unsigned i = 0; i < queued_count; ++i) {
        assert(queued[i].handle->block_id == dfu_base_address);
        memcpy(received_image() + queued[i].offset, queued[i].data, queued[i].length);
        storage.cb(queued[i].handle, PSTORAGE_STORE_OP_CODE, NRF_SUCCESS, queued[i].data, queued[i].length);
    }
    queued_count = 0;
}
void bootloader_dfu_activity_mark(void) {}
void bootloader_dfu_update_process(dfu_update_status_t const *update) {
    assert(update->status_code == DFU_BANK_0_ERASED);
    ++invalidations;
}
uint32_t dfu_start_packet_validate(dfu_start_packet_t const *start, uint32_t *size) {
    if (start->dfu_update_mode & DFU_UPDATE_BL) {
        assert(!start->app_image_size);
        *size = start->bl_image_size + start->sd_image_size;
        return NRF_SUCCESS;
    }
    assert(start->dfu_update_mode == DFU_UPDATE_APP);
    *size = start->app_image_size; return NRF_SUCCESS;
}
/* Unused by signature verification. */
int default_CSPRNG(uint8_t *data, unsigned size) { (void)data; (void)size; abort(); }
static void complete_erase(void);
uint32_t proc_soc(void) { complete_erase(); return NRF_SUCCESS; }
static uint32_t board_millis(void) { return 0; }
static void otafix_system_reset(void) { abort(); }
static void flash_nrf5x_erase(uint32_t addr, uint32_t len) {
    assert(!bluetooth && init_accepted && len > 0 && len <= CODE_PAGE_SIZE);
    assert(addr >= dfu_base_address && addr - dfu_base_address < sizeof(installed));
    if (low_power) return;
    memset(received_image() + (addr - dfu_base_address), 0xff, CODE_PAGE_SIZE);
    ++erases;
}
static bool flash_nrf5x_write_erased(uint32_t a, const void *p, uint32_t n) {
    if (low_power) return false;
    assert(!bluetooth && erases && n + a - dfu_base_address <= sizeof(installed));
    uint8_t *dst = received_image() + (a - dfu_base_address);
    for (unsigned i = 0; i < n; ++i) assert(dst[i] == 0xff);
    memcpy(dst, p, n);
    ++stores;
    return true;
}

#include "legacy_serial_write.h"

@BANK@

static void complete_erase(void) {
    assert(pending_clear != NULL);
    pstorage_handle_t *h = pending_clear;
    if (h->block_id == DFU_BANK_0_REGION_START) memset(installed, 0xff, CODE_PAGE_SIZE);
    pending_clear = NULL; storage.cb(h, PSTORAGE_CLEAR_OP_CODE, NRF_SUCCESS, NULL, 0);
}
static void callback(uint32_t type, uint32_t result, uint8_t *data) {
    assert(result == NRF_SUCCESS);
    assert((type == DATA_PACKET) == (data != NULL));
    ++callbacks; last_packet = type; last_data = data;
}
static void check_first_page(bool use_ble, bool invalid_vectors) {
    uint32_t image[(CODE_PAGE_SIZE + 28) / 4], fragment[60];
    uint8_t *bytes = (uint8_t *)image;
    for (unsigned i = 0; i < sizeof(image); ++i) bytes[i] = (uint8_t)i;
    image[0] = invalid_vectors ? 0 : 0x20004000;
    image[1] = 0x26005;
    bluetooth = use_ble;
    progress = progress_total = 0;
    erases = stores = callbacks = 0;
    memset(installed, 0x66, sizeof(installed));
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    dfu_start_packet_t app = {.dfu_update_mode = DFU_UPDATE_APP, .app_image_size = sizeof(image)};
    dfu_update_packet_t start = {.packet_type = START_PACKET, .params.start_packet = &app};
    low_power = true;
    assert(dfu_start_pkt_handle(&start) == NRF_ERROR_FORBIDDEN && !erases && !stores);
    low_power = false;
    assert(dfu_start_pkt_handle(&start) == NRF_SUCCESS);
    const uint8_t init[] = {@LARGE_INIT@};
    assert(dfu_init_bytes_handle(init, sizeof(init)) == NRF_SUCCESS);
    assert(dfu_init_pkt_complete() == NRF_SUCCESS);
    dfu_update_packet_t packet = {.packet_type = DATA_PACKET, .params.data_packet = {
        .p_data_packet = fragment }};
    unsigned offset = 0;
    while (offset < CODE_PAGE_SIZE - 4) {
        unsigned n = MIN(sizeof(fragment), CODE_PAGE_SIZE - 4 - offset);
        memcpy(fragment, bytes + offset, n);
        packet.params.data_packet.packet_length = n / 4;
        unsigned previous = callbacks;
        assert(dfu_data_pkt_handle(&packet) == NRF_ERROR_INVALID_LENGTH);
        assert(callbacks == previous + 1 && last_data == (uint8_t *)fragment);
        offset += n;
        memset(fragment, 0xa5, sizeof(fragment)); // sender immediately reuses accepted buffers
        assert(erases == 0 && stores == 0 && progress == 0 && installed[0] == 0x66);
    }
    if (!use_ble && !invalid_vectors) {
        memcpy(fragment, bytes + offset, 4);
        packet.params.data_packet.packet_length = 1;
        assert(dfu_data_pkt_handle(&packet) == NRF_ERROR_INVALID_LENGTH);
        assert(erases == 1 && stores == 2 && progress == CODE_PAGE_SIZE);
        offset += 4;
        low_power = true;
        packet.params.data_packet.packet_length = (sizeof(image) - offset) / 4;
        assert(dfu_data_pkt_handle(&packet) == NRF_ERROR_INTERNAL);
        assert(erases == 1 && stores == 2 && progress == CODE_PAGE_SIZE);
        low_power = false;
    }
    memcpy(fragment, bytes + offset, sizeof(image) - offset);
    packet.params.data_packet.packet_length = (sizeof(image) - offset) / 4;
    if (invalid_vectors) {
        assert(dfu_data_pkt_handle(&packet) == NRF_ERROR_INVALID_DATA);
        assert(!erases && !stores && !progress && installed[0] == 0x66);
        return;
    }
    unsigned previous = callbacks;
    assert(dfu_data_pkt_handle(&packet) == NRF_SUCCESS);
    if (use_ble) {
        assert(callbacks == previous && stores == 2 && !progress);
        complete_stores();
    }
    assert(callbacks == previous + 1 && last_data == (uint8_t *)fragment);
    assert(progress == sizeof(image) && progress_total == sizeof(image));
    assert(memcmp(installed, image, sizeof(image)) == 0);
}
static void check_loader(bool ble, bool available, unsigned prefix, bool corrupt) {
    const uint8_t plain[] = {@BL_INIT_0@}, combined[] = {@BL_INIT_252@};
    uint32_t fragment[60];
    dfu_start_packet_t bl = {.dfu_update_mode = DFU_UPDATE_BL | (prefix ? DFU_UPDATE_SD : 0),
                             .bl_image_size = sizeof(staged), .sd_image_size = prefix};
    dfu_update_packet_t start = {.packet_type = START_PACKET, .params.start_packet = &bl};
    dfu_update_packet_t data = {.packet_type = DATA_PACKET, .params.data_packet = {.p_data_packet = fragment}};
    room = available;
    bluetooth = ble;
    init_accepted = true;
    invalidations = erases = callbacks = 0;
    memset(installed, 0x77, sizeof(installed));
    memset(stack_image, 0x55, sizeof(stack_image));
    assert(!dfu_init());
    dfu_register_callback(callback);
    stage_allows_endf = true;
    assert(!dfu_start_pkt_handle(&start));
    assert(!stage_allows_endf);
#ifdef SIGNED_FW
    /* Both Legacy transports must reject a replacement loader without the owner's signature. */
    const uint8_t crc[] = {@CRC_BL_INIT_0@}, crc_combined[] = {@CRC_BL_INIT_252@};
    const uint8_t wrong[] = {@WRONG_BL_INIT_0@}, wrong_combined[] = {@WRONG_BL_INIT_252@};
    assert(!dfu_init_bytes_handle(prefix ? crc_combined : crc, sizeof(crc)));
    assert(dfu_init_pkt_complete() == NRF_ERROR_INVALID_LENGTH);
    assert(!dfu_init_bytes_handle(prefix ? wrong_combined : wrong, sizeof(wrong)));
    assert(dfu_init_pkt_complete() == NRF_ERROR_INVALID_DATA);
    assert(!erases && !invalidations && !dfu_staged_bootloader_ready());
#endif
    assert(!dfu_init_bytes_handle(prefix ? combined : plain, sizeof(plain)) && !dfu_init_pkt_complete());
    unsigned total = prefix + sizeof(staged);
    for (unsigned pos = 0; pos < total;) {
        unsigned n = MIN(total - pos, sizeof(fragment));
        memset(fragment, 0x33, n);
        if (pos < prefix) memset(fragment, corrupt ? 0x54 : 0x55, MIN(prefix - pos, n));
        data.params.data_packet.packet_length = n / 4;
        assert(!dfu_staged_bootloader_ready());
        uint32_t result = dfu_data_pkt_handle(&data);
        if (prefix && corrupt) {
            assert(result == NRF_ERROR_INVALID_DATA && !erases && !invalidations);
            return;
        }
        pos += n;
        assert(result == (pos == total ? NRF_SUCCESS : NRF_ERROR_INVALID_LENGTH));
        if (ble) complete_stores();
        assert(last_data == (uint8_t *)fragment);
    }
    assert(progress == total && progress_total == total);
    assert(invalidations == !room && received_image() == (room ? staged : installed));
    if (room) for (unsigned i = 0; i < sizeof(installed); ++i) assert(installed[i] == 0x77);
    if (corrupt) received_image()[28] ^= 1;
    assert(dfu_image_validate() == (corrupt ? NRF_ERROR_INVALID_DATA : NRF_SUCCESS));
    assert(!dfu_staged_bootloader_ready());
    if (!corrupt && room) assert(!dfu_image_activate() && dfu_staged_bootloader_ready());
}
int main(void) {
    uint8_t digest[32] = {7};
    uint32_t words[2] = {0x20004000, 0x26005};
    dfu_update_packet_t data = {.packet_type = DATA_PACKET, .params.data_packet = {
        .p_data_packet = words, .packet_length = 2}};
    dfu_start_packet_t app = {.dfu_update_mode = DFU_UPDATE_APP, .app_image_size = sizeof(words)};
    dfu_update_packet_t start = {.packet_type = START_PACKET, .params.start_packet = &app};
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    init_accepted = true; /* Secure calls the bank after verifying its command object. */
#ifdef SECURE_DFU_BOOTLOADER
    memset(installed, 0xa5, sizeof(installed));
    assert(dfu_secure_start(DFU_BL_IMAGE_MAX_SIZE, digest, true) == NRF_SUCCESS);
    assert(pending_clear && pending_clear->block_id == DFU_BANK_0_REGION_START);
    complete_erase();
    assert(invalidations == 1 && !stage_selected);
    invalidations = callbacks = erases = staging_resets = 0;
    memset(installed, 0xa5, sizeof(installed));
    room = true;
    assert(dfu_secure_start(DFU_BL_IMAGE_MAX_SIZE - 4, digest, true) == NRF_ERROR_FORBIDDEN);
    assert(!erases && !invalidations);
    assert(dfu_secure_start(DFU_BL_IMAGE_MAX_SIZE, digest, true) == NRF_SUCCESS);
    assert(stage_selected);
    assert(pending_clear && pending_clear->block_id == BOOTLOADER_ADDR_NEW_RECEIVED);
    assert(dfu_base_address + DFU_BL_IMAGE_MAX_SIZE == MOTA_NRF52_EXTRAFS_START);
    complete_erase();
    assert(!invalidations && callbacks == 1 && erases == 1);
    for (unsigned i = 0; i < sizeof(installed); i++) assert(installed[i] == 0xa5);
    // An interrupted bootloader must never redirect a new application to scratch.
    callbacks = erases = 0;
#else
    assert(dfu_secure_start(DFU_BL_IMAGE_MAX_SIZE, digest, true) == NRF_ERROR_FORBIDDEN);
#endif
    assert(dfu_secure_start(sizeof(words), digest, false) == NRF_SUCCESS);
#ifdef SECURE_DFU_BOOTLOADER
    assert(staging_resets == 1 && !stage_selected);
#endif
    assert(pending_clear && pending_clear->block_id == DFU_BANK_0_REGION_START);
    assert(erases == 1 && callbacks == 0);
    assert(dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    complete_erase();
    assert(callbacks == 1 && dfu_data_pkt_handle(&data) == NRF_SUCCESS && stores == 1);
    assert(progress == 0);
    complete_stores();
    assert(progress == sizeof(words) && progress_total == sizeof(words));
    assert(callbacks == 2 && last_packet == DATA_PACKET);

    /* In that very same image, Legacy START alone has no authority to erase.
     * A failed signed INIT may be retried and no DATA can bypass it. */
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    init_accepted = false;
    callbacks = erases = stores = 0;
#ifdef SECURE_DFU_BOOTLOADER
    // A failed Legacy start preserves the selected bootloader stage. Once the
    // application start is accepted, that same-boot selection must be released.
    assert(bootloader_staging_begin(true));
    unsigned const resets_before_legacy = staging_resets;
    low_power = true;
    assert(dfu_start_pkt_handle(&start) == NRF_ERROR_FORBIDDEN);
    assert(stage_selected && staging_resets == resets_before_legacy);
    low_power = false;
#endif
    assert(dfu_start_pkt_handle(&start) == NRF_SUCCESS && callbacks == 1 && last_packet == START_PACKET);
#ifdef SECURE_DFU_BOOTLOADER
    assert(!stage_selected && staging_resets == resets_before_legacy + 1);
#endif
    assert(dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    uint8_t const signed_init[] = {@SIGNED_INIT@};
    uint32_t init_words[sizeof(signed_init) / sizeof(uint32_t)];
    memcpy(init_words, signed_init, sizeof(signed_init));
    dfu_update_packet_t init = {.packet_type = INIT_PACKET, .params.data_packet = {
        .p_data_packet = init_words, .packet_length = 4}}; /* Ordinary CRC-only Legacy INIT length. */
#ifdef SIGNED_FW
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_ERROR_INVALID_LENGTH);
#endif
    init.params.data_packet.packet_length = sizeof(init_words) / sizeof(uint32_t);
#ifdef DFU_VERIFY_SIGNATURES
    init_words[init.params.data_packet.packet_length - 1] ^= 1;
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_ERROR_INVALID_DATA);
    assert(erases == 0 && callbacks == 1 && dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
#endif
    init_words[3] ^= 1; /* Every build checks the algorithm identifier. */
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_ERROR_INVALID_DATA);
    assert(erases == 0 && callbacks == 1);
    memcpy(init_words, signed_init, sizeof(signed_init));
    init_accepted = true;
    /* BLE writes may end midway through a field, even the signature. */
    uint8_t const *wire = (uint8_t const *)init_words;
    assert(dfu_init_bytes_handle(wire, 7) == NRF_SUCCESS);
    assert(dfu_init_bytes_handle(wire + 7, 20) == NRF_SUCCESS);
    assert(dfu_init_bytes_handle(wire + 27, sizeof(signed_init) - 27) == NRF_SUCCESS);
    assert(dfu_init_pkt_complete() == NRF_SUCCESS);
    assert(erases == 0);
    assert(callbacks == 2 && last_packet == INIT_PACKET);
    assert(dfu_data_pkt_handle(&data) == NRF_SUCCESS && callbacks == 2 && erases == 1 && stores == 1);
    complete_stores();
    assert(callbacks == 3 && last_packet == DATA_PACKET && last_data == (uint8_t *)words);
    uint16_t crc;
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_SUCCESS);
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words) - 4, &crc) == NRF_ERROR_INVALID_DATA);
    words[0] ^= 1;
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_ERROR_INVALID_DATA);
    words[0] ^= 1;

#ifndef SIGNED_FW
    /* The same receiver can start a new unsigned Legacy transfer. */
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    init_accepted = false;
    callbacks = erases = stores = 0;
    assert(dfu_start_pkt_handle(&start) == NRF_SUCCESS && callbacks == 1 && erases == 0);
    uint16_t expected_crc = crc16_compute((uint8_t *)words, sizeof(words), NULL);
    memcpy(init_words, signed_init, 12);
    init_words[3] = expected_crc; /* Little-endian CRC plus word padding. */
    init.params.data_packet.packet_length = 4;
    init_accepted = true;
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_SUCCESS);
    assert(erases == 0);
    assert(last_packet == INIT_PACKET && dfu_data_pkt_handle(&data) == NRF_SUCCESS && stores == 1);
    complete_stores();
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_SUCCESS && crc == expected_crc);
    words[0] ^= 1;
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_ERROR_INVALID_DATA);
    words[0] ^= 1;

    /* A subsequent invalid signature cannot reuse the successful CRC session. */
    memcpy(init_words, signed_init, sizeof(signed_init));
    init_words[sizeof(init_words)/sizeof(uint32_t) - 1] ^= 1;
#ifndef DFU_VERIFY_SIGNATURES
    /* Without a trust key the signature has no authenticity claim. The image hash still applies. */
    assert(dfu_init_prevalidate((uint8_t *)init_words, sizeof(init_words), DFU_UPDATE_APP,
                                sizeof(words)) == NRF_SUCCESS);
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_SUCCESS);
    init_words[3] ^= 1; /* A malformed signed format must still fail. */
#endif
    assert(dfu_init_prevalidate((uint8_t *)init_words, sizeof(init_words), DFU_UPDATE_APP,
                                sizeof(words)) == NRF_ERROR_INVALID_DATA);
    assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_ERROR_INVALID_STATE);
#endif

    /* Serial/HCI uses word-aligned INIT and completes flash preparation synchronously. */
    bluetooth = false;
    for (unsigned use_signed = 0; use_signed < 2; ++use_signed) {
        assert(dfu_init() == NRF_SUCCESS);
        dfu_register_callback(callback);
        init_accepted = false;
        erases = stores = callbacks = 0;
        assert(dfu_start_pkt_handle(&start) == NRF_SUCCESS && erases == 0 && last_packet == START_PACKET);
        memcpy(init_words, signed_init, sizeof(signed_init));
        init.params.data_packet.packet_length = sizeof(init_words) / sizeof(uint32_t);
        if (!use_signed) {
            init_words[3] = crc16_compute((uint8_t *)words, sizeof(words), NULL);
            init.params.data_packet.packet_length = 4;
        }
        assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS);
#ifdef SIGNED_FW
        if (!use_signed) {
            assert(dfu_init_pkt_complete() == NRF_ERROR_INVALID_LENGTH && erases == 0);
            continue;
        }
#endif
        init_accepted = true;
        assert(dfu_init_pkt_complete() == NRF_SUCCESS && erases == 0 && last_packet == INIT_PACKET);
        assert(dfu_data_pkt_handle(&data) == NRF_SUCCESS && stores == 1 && last_packet == DATA_PACKET);
        assert(dfu_init_postvalidate((uint8_t *)words, sizeof(words), &crc) == NRF_SUCCESS);
    }
    for (unsigned mode = 0; mode < 2; ++mode) {
        check_first_page(mode, true);
        check_first_page(mode, false);
        check_loader(mode, true, 0, false);
        check_loader(mode, true, 252, false);
        check_loader(mode, true, 252, true);
        check_loader(mode, true, 0, true);
        check_loader(mode, false, 0, false);
    }
}
