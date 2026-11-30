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
#include "dfu_image_policy.h"
#include "bootloader.h"
#undef DFU_BANK_0_REGION_START
#undef DFU_IMAGE_MAX_SIZE_FULL
#define DFU_BANK_0_REGION_START 0x26000u
#define DFU_IMAGE_MAX_SIZE_FULL 0xC4000u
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
static uint32_t last_packet;
static bool authenticated;
static pstorage_module_param_t storage;
static pstorage_handle_t *pending_clear;
static bool is_ota(void) { return true; }
static uint32_t pstorage_register(pstorage_module_param_t *p, pstorage_handle_t *h) {
    (void)h; storage = *p; return NRF_SUCCESS;
}
static uint32_t pstorage_clear(pstorage_handle_t *h, uint32_t size) {
    assert(size == CODE_PAGE_SIZE && !pending_clear && authenticated);
    ++erases; pending_clear = h; return NRF_SUCCESS;
}
static uint32_t pstorage_store(pstorage_handle_t *h, uint8_t *data, uint32_t length, uint32_t offset) {
    assert(erases == 1 && pending_clear == NULL && offset == 0 && length == 8);
    ++stores; storage.cb(h, PSTORAGE_STORE_OP_CODE, NRF_SUCCESS, data, length); return NRF_SUCCESS;
}
void bootloader_dfu_activity_mark(void) {}
void bootloader_dfu_update_process(dfu_update_status_t const *update) {
    assert(update->status_code == DFU_BANK_0_ERASED);
}
uint32_t dfu_start_packet_validate(dfu_start_packet_t const *start, uint32_t *size) {
    assert(start->dfu_update_mode == DFU_UPDATE_APP);
    *size = start->app_image_size; return NRF_SUCCESS;
}
/* Unused by signature verification. */
int default_CSPRNG(uint8_t *data, unsigned size) { (void)data; (void)size; abort(); }
uint16_t crc16_compute(const uint8_t *data, uint32_t size, const uint16_t *old) {
    (void)data; (void)size; (void)old; abort();
}
uint32_t proc_soc(void) { abort(); }
static void flash_nrf5x_erase(uint32_t addr, uint32_t len) { (void)addr; (void)len; abort(); }
static void flash_nrf5x_write(uint32_t a, void *p, uint32_t n, bool flush) {
    (void)a; (void)p; (void)n; (void)flush; abort();
}
static void flash_nrf5x_flush(bool force) { (void)force; abort(); }

@BANK@

static void complete_erase(void) {
    assert(pending_clear != NULL);
    pstorage_handle_t *h = pending_clear;
    pending_clear = NULL; storage.cb(h, PSTORAGE_CLEAR_OP_CODE, NRF_SUCCESS, NULL, 0);
}
static void callback(uint32_t type, uint32_t result, uint8_t *data) {
    assert(result == NRF_SUCCESS);
    assert((type == DATA_PACKET) == (data != NULL));
    ++callbacks; last_packet = type;
}
int main(void) {
    uint8_t digest[32] = {7};
    uint32_t words[2] = {1, 2};
    dfu_update_packet_t data = {.packet_type = DATA_PACKET, .params.data_packet = {
        .p_data_packet = words, .packet_length = 2}};
    dfu_start_packet_t app = {.dfu_update_mode = DFU_UPDATE_APP, .app_image_size = sizeof(words)};
    dfu_update_packet_t start = {.packet_type = START_PACKET, .params.start_packet = &app};
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    authenticated = true; /* Secure calls the bank after verifying its command object. */
    assert(dfu_secure_start(sizeof(words), digest) == NRF_SUCCESS);
    assert(erases == 1 && callbacks == 0);
    assert(dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    complete_erase();
    assert(callbacks == 1 && dfu_data_pkt_handle(&data) == NRF_SUCCESS && stores == 1);
    assert(callbacks == 2 && last_packet == DATA_PACKET);

    /* In that very same image, Legacy START alone has no authority to erase.
     * A failed signed INIT may be retried and no DATA can bypass it. */
    assert(dfu_init() == NRF_SUCCESS);
    dfu_register_callback(callback);
    authenticated = false;
    callbacks = erases = stores = 0;
    assert(dfu_start_pkt_handle(&start) == NRF_SUCCESS && callbacks == 1 && last_packet == START_PACKET);
    assert(dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    uint8_t const signed_init[] = {@SIGNED_INIT@};
    uint32_t init_words[sizeof(signed_init) / sizeof(uint32_t)];
    memcpy(init_words, signed_init, sizeof(signed_init));
    dfu_update_packet_t init = {.packet_type = INIT_PACKET, .params.data_packet = {
        .p_data_packet = init_words, .packet_length = 4}}; /* Ordinary CRC-only Legacy INIT length. */
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_ERROR_INVALID_LENGTH);
    init.params.data_packet.packet_length = sizeof(init_words) / sizeof(uint32_t);
    init_words[init.params.data_packet.packet_length - 1] ^= 1;
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_ERROR_INVALID_DATA);
    assert(erases == 0 && callbacks == 1 && dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    memcpy(init_words, signed_init, sizeof(signed_init));
    authenticated = true;
    assert(dfu_init_pkt_handle(&init) == NRF_SUCCESS && dfu_init_pkt_complete() == NRF_SUCCESS);
    assert(erases == 1 && callbacks == 1 && dfu_data_pkt_handle(&data) == NRF_ERROR_INVALID_STATE);
    complete_erase();
    assert(callbacks == 2 && last_packet == INIT_PACKET);
    assert(dfu_data_pkt_handle(&data) == NRF_SUCCESS && callbacks == 3 && stores == 1);
    assert(last_packet == DATA_PACKET);
}
