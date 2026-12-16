#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <setjmp.h>
#include "system_reset.h"
#include <stdlib.h>
#include <string.h>

#include "nrf_error.h"
#include "nrf_soc.h"
#include "pstorage.h"
#include "dfu_status.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static uint32_t          erase_results[256];
static uint32_t          write_results[256];
static uint32_t          erase_pages[256];
static uintptr_t         write_destinations[256];
static uint32_t          write_values[256];
static uint32_t          write_bytes[256];
static unsigned          erase_result_count;
static unsigned          write_result_count;
static unsigned          erase_calls;
static unsigned          write_calls;
static unsigned          callback_calls;
static uint8_t           callback_ops[64];
static uint32_t          callback_results[64];
static uint32_t          callback_blocks[64];
static uint8_t          *callback_data[64];
static uint32_t          callback_sizes[64];
static bool              nested_clear_enabled;
static bool              nested_clear_done;
static pstorage_handle_t nested_clear_handle;
static uint32_t          nested_clear_result;
static bool              nested_store_enabled;
static bool              nested_store_done;
static pstorage_handle_t nested_store_handle;
static uint8_t          *nested_store_data;
static uint8_t          *nested_store_trigger_data;
static uint32_t          nested_store_size;
static uint32_t          nested_store_offset;
static uint32_t          nested_store_result;
static uint32_t          timer_now;
static uint32_t          rtc_now;
static bool              expect_flash_reset;
static jmp_buf           flash_reset;
static bool              power_warning;
static unsigned          retry_hints;
static bool              corrupt_readback;
static uint8_t           programmed[256];
static uintptr_t         programmed_at;

const void *pstorage_test_flash(uint32_t address) {
  assert(programmed_at == address);
  return programmed;
}

bool dfu_power_low(void) {
  return power_warning;
}

void board_dfu_retry(dfu_ui_state_t reason) {
  assert((power_warning && reason == DFU_UI_FAILED) || (corrupt_readback && reason == DFU_UI_INTEGRITY));
  ++retry_hints;
}

void otafix_system_reset(void) {
  assert(expect_flash_reset);
  longjmp(flash_reset, 1);
}

void     pstorage_process(void);
uint32_t pstorage_progress_get(void);
bool     pstorage_write_pending(void);

uint32_t board_millis(void) {
  return timer_now;
}

static void advance_retry_time(uint32_t ms) {
  timer_now += ms;
  rtc_now = (rtc_now + ms) & 0xFFFFFFu;
  pstorage_process();
}

static void exhaust_owned_timeouts(void) {
  for (unsigned retry = 0; retry <= 100u; ++retry) {
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
    if (retry < 100u) {
      advance_retry_time(100u);
    }
  }
}

static uint32_t next_result(const uint32_t *results, unsigned count, unsigned call_index) {
  return call_index < count ? results[call_index] : NRF_SUCCESS;
}

uint32_t sd_flash_page_erase(uint32_t page_number) {
  if (erase_calls < ARRAY_SIZE(erase_pages)) {
    erase_pages[erase_calls] = page_number;
  }
  uint32_t result = next_result(erase_results, erase_result_count, erase_calls);
  erase_calls++;
  return result;
}

uint32_t sd_flash_write(uint32_t *dst, const uint32_t *src, uint32_t size) {
  if (write_calls < ARRAY_SIZE(write_destinations)) {
    write_destinations[write_calls] = (uintptr_t)dst;
    write_values[write_calls]       = size > 0u ? src[0] : 0u;
    write_bytes[write_calls]        = size * sizeof(*src);
  }
  uint32_t result = next_result(write_results, write_result_count, write_calls);
  if (result == NRF_SUCCESS) {
    size_t bytes = size * sizeof(uint32_t);
    assert(bytes && bytes <= sizeof(programmed));
    programmed_at = (uintptr_t)dst;
    memcpy(programmed, src, bytes);
    if (corrupt_readback) programmed[bytes - 1] ^= 1;
  }
  write_calls++;
  return result;
}

static void callback(pstorage_handle_t *handle, uint8_t op, uint32_t result, uint8_t *data, uint32_t size) {
  if (callback_calls >= ARRAY_SIZE(callback_ops)) {
    fputs("too many callbacks\n", stderr);
    exit(2);
  }
  callback_ops[callback_calls]     = op;
  callback_results[callback_calls] = result;
  callback_blocks[callback_calls]  = handle->block_id;
  callback_data[callback_calls]    = data;
  callback_sizes[callback_calls]   = size;
  callback_calls++;

  if (nested_clear_enabled && !nested_clear_done) {
    nested_clear_done   = true;
    nested_clear_result = pstorage_clear(&nested_clear_handle, 4096u);
  }

  if (nested_store_enabled && !nested_store_done && data == nested_store_trigger_data) {
    nested_store_done = true;
    nested_store_result =
      pstorage_store(&nested_store_handle, nested_store_data, nested_store_size, nested_store_offset);
  }
}

static pstorage_handle_t reset_and_register(uint32_t address) {
  pstorage_handle_t       handle = {0};
  pstorage_module_param_t params = {.cb = callback};
  timer_now                      = 0;
  rtc_now                        = 0;
  power_warning                  = false;
  retry_hints                    = 0;
  if (pstorage_init() != NRF_SUCCESS || pstorage_register(&params, &handle) != NRF_SUCCESS) {
    fputs("setup failed\n", stderr);
    exit(2);
  }
  handle.block_id    = address;
  erase_result_count = write_result_count = 0;
  erase_calls = write_calls = callback_calls = 0;
  nested_clear_enabled                       = false;
  nested_clear_done                          = false;
  nested_clear_handle                        = handle;
  nested_clear_result                        = UINT32_MAX;
  nested_store_enabled                       = false;
  nested_store_done                          = false;
  nested_store_handle                        = handle;
  nested_store_data                          = NULL;
  nested_store_trigger_data                  = NULL;
  nested_store_size                          = 0;
  nested_store_offset                        = 0;
  nested_store_result                        = UINT32_MAX;
  dfu_page_erased                            = NULL;
  dfu_image_page_count                       = 0;
  dfu_base_address                           = 0;
  return handle;
}

static int busy_success_retry_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00030000u);
  erase_results[0]         = NRF_ERROR_BUSY;
  erase_results[1]         = NRF_SUCCESS;
  erase_result_count       = 2;

  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS || erase_calls != 1u) {
    return 10;
  }

  /* This completion belongs to the operation that caused BUSY. */
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 0u) {
    return 11;
  }

  /* Only this event belongs to the retried pstorage request. */
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 1u || callback_ops[0] != PSTORAGE_CLEAR_OP_CODE ||
      callback_results[0] != NRF_SUCCESS) {
    return 12;
  }

  /* An unrelated event while idle must remain ignored. */
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 1u ? 0 : 13;
}

static int repeated_busy_foreign_error_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00031000u);
  erase_results[0]         = NRF_ERROR_BUSY;
  erase_results[1]         = NRF_ERROR_BUSY;
  erase_results[2]         = NRF_SUCCESS;
  erase_result_count       = 3;

  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS || erase_calls != 1u) {
    return 20;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 0u) {
    return 21;
  }

  /* Even an ERROR event is foreign while waiting after BUSY. */
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  if (erase_calls != 3u || callback_calls != 0u) {
    return 22;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 1u && callback_results[0] == NRF_SUCCESS ? 0 : 23;
}

static int queued_clear_store_test(void) {
  alignas(4) uint32_t settings[8] = {0};
  pstorage_handle_t   handle      = reset_and_register(0x000FF000u);
  erase_results[0]                = NRF_ERROR_BUSY;
  erase_results[1]                = NRF_SUCCESS;
  erase_result_count              = 2;
  write_results[0]                = NRF_SUCCESS;
  write_result_count              = 1;

  if (pstorage_clear(&handle, sizeof(settings)) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)settings, sizeof(settings), 0u) != NRF_SUCCESS || erase_calls != 1u ||
      write_calls != 0u) {
    return 30;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || write_calls != 0u || callback_calls != 0u) {
    return 31;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || callback_calls != 1u || callback_ops[0] != PSTORAGE_CLEAR_OP_CODE) {
    return 32;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_ops[1] == PSTORAGE_STORE_OP_CODE ? 0 : 33;
}

static int lazy_busy_completion_test(void) {
  alignas(4) uint32_t word      = 0x12345678u;
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;
  erase_results[0]              = NRF_ERROR_BUSY;
  erase_results[1]              = NRF_SUCCESS;
  erase_result_count            = 2;
  write_results[0]              = NRF_SUCCESS;
  write_result_count            = 1;

  if (pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 0u) != NRF_SUCCESS || erase_calls != 1u) {
    return 40;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 0u || erased[0] != 0u) {
    return 41;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erased[0] != 1u || write_calls != 1u || callback_calls != 0u) {
    return 42;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 1u && callback_ops[0] == PSTORAGE_STORE_OP_CODE && callback_results[0] == NRF_SUCCESS &&
             callback_data[0] == (uint8_t *)&word && callback_sizes[0] == sizeof(word)
           ? 0
           : 43;
}

static int lazy_queue_full_error_test(void) {
  alignas(4) uint32_t word      = 0;
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00032000u);
  erase_result_count            = 0; /* All accepted. */

  for (unsigned i = 0; i < 18u; i++) {
    if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
      return 50;
    }
  }
  if (erase_calls != 1u) {
    return 51;
  }

  dfu_base_address     = 0x00026000u;
  dfu_image_page_count = 1u;
  dfu_page_erased      = erased;
  handle.block_id      = dfu_base_address;
  if (pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 0u) != NRF_ERROR_NO_MEM) {
    return 52;
  }

  /* Drain the unrelated queue, then prove the failed lazy enqueue did not stick active. */
  for (unsigned i = 0; i < 18u; i++) {
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  }
  if (callback_calls != 18u || erase_calls != 18u) {
    return 53;
  }

  if (pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 0u) != NRF_SUCCESS || erase_calls != 19u) {
    return 54;
  }

  return 0;
}

static int pending_lazy_error_callback_test(void) {
  alignas(4) uint32_t words[3]  = {0x11111111u, 0x22222222u, 0x33333333u};
  uint8_t             erased[3] = {0, 0, 0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 3u;
  dfu_page_erased               = erased;
  erase_results[0]              = NRF_SUCCESS;
  erase_results[1]              = NRF_ERROR_FORBIDDEN;
  erase_result_count            = 2;
  write_results[0]              = NRF_SUCCESS;
  write_result_count            = 1;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 4096u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[2], 4u, 8192u) != NRF_SUCCESS) {
    return 60;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erased[0] != 1u || write_calls != 1u) {
    return 61;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 3u) {
    return 62;
  }
  if (callback_results[0] != NRF_SUCCESS || callback_data[0] != (uint8_t *)&words[0] ||
      callback_results[1] != NRF_ERROR_FORBIDDEN || callback_data[1] != (uint8_t *)&words[1] ||
      callback_results[2] != NRF_ERROR_FORBIDDEN || callback_data[2] != (uint8_t *)&words[2]) {
    return 63;
  }

  pstorage_handle_t recovery = handle;
  recovery.block_id          = 0x00039000u;
  erase_results[2]           = NRF_SUCCESS;
  erase_result_count         = 3;
  if (pstorage_clear(&recovery, 4096u) != NRF_SUCCESS || erase_calls != 3u ||
      erase_pages[2] != recovery.block_id / 4096u) {
    return 64;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (callback_calls != 4u || callback_ops[3] != PSTORAGE_CLEAR_OP_CODE || callback_blocks[3] != recovery.block_id ||
      callback_results[3] != NRF_SUCCESS) {
    return 65;
  }

  return 0;
}

static int initial_lazy_error_test(void) {
  alignas(4) uint32_t word      = 0;
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;
  erase_results[0]              = NRF_ERROR_FORBIDDEN;
  erase_result_count            = 1;

  if (pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 0u) != NRF_ERROR_FORBIDDEN) {
    return 70;
  }

  pstorage_handle_t recovery = handle;
  recovery.block_id          = 0x0003A000u;
  erase_results[1]           = NRF_SUCCESS;
  erase_result_count         = 2;
  if (pstorage_clear(&recovery, 4096u) != NRF_SUCCESS || erase_calls != 2u ||
      erase_pages[1] != recovery.block_id / 4096u) {
    return 71;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 1u && callback_blocks[0] == recovery.block_id && callback_results[0] == NRF_SUCCESS ? 0 : 72;
}

static int busy_retry_fatal_recovery_test(void) {
  pstorage_handle_t first  = reset_and_register(0x0003B000u);
  pstorage_handle_t second = first;
  second.block_id          = 0x0003C000u;
  erase_results[0]         = NRF_ERROR_BUSY;
  erase_results[1]         = NRF_ERROR_FORBIDDEN;
  erase_results[2]         = NRF_SUCCESS;
  erase_result_count       = 3;

  if (pstorage_clear(&first, 4096u) != NRF_SUCCESS || erase_calls != 1u) {
    return 80;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || callback_calls != 1u || callback_blocks[0] != first.block_id ||
      callback_results[0] != NRF_ERROR_FORBIDDEN) {
    return 81;
  }

  if (pstorage_clear(&second, 4096u) != NRF_SUCCESS || erase_calls != 3u || erase_pages[2] != second.block_id / 4096u) {
    return 82;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_blocks[1] == second.block_id && callback_results[1] == NRF_SUCCESS ? 0 : 83;
}

static int owned_event_error_recovery_test(void) {
  pstorage_handle_t first  = reset_and_register(0x0003D000u);
  pstorage_handle_t second = first;
  second.block_id          = 0x0003E000u;

  if (pstorage_clear(&first, 4096u) != NRF_SUCCESS || erase_calls != 1u) {
    return 90;
  }
  exhaust_owned_timeouts();
  if (callback_calls != 1u || callback_blocks[0] != first.block_id || callback_results[0] != NRF_ERROR_TIMEOUT) {
    return 91;
  }

  if (pstorage_clear(&second, 4096u) != NRF_SUCCESS || erase_calls != 102u ||
      erase_pages[101] != second.block_id / 4096u) {
    return 92;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_blocks[1] == second.block_id && callback_results[1] == NRF_SUCCESS ? 0 : 93;
}

static int full_queue_nested_enqueue_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00040000u);

  for (unsigned i = 0; i < 18u; i++) {
    handle.block_id = 0x00040000u + (i * 4096u);
    if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
      return 100;
    }
  }
  if (erase_calls != 1u) {
    return 101;
  }

  nested_clear_handle          = handle;
  nested_clear_handle.block_id = 0x00060000u;
  nested_clear_enabled         = true;
  for (unsigned i = 0; i < 19u; i++) {
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  }

  if (!nested_clear_done || nested_clear_result != NRF_SUCCESS || erase_calls != 19u || callback_calls != 19u ||
      erase_pages[18] != nested_clear_handle.block_id / 4096u || callback_blocks[18] != nested_clear_handle.block_id) {
    return 102;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 19u ? 0 : 103;
}

static int nested_enqueue_error_attribution_test(void) {
  pstorage_handle_t first  = reset_and_register(0x00061000u);
  pstorage_handle_t second = first;
  second.block_id          = 0x00062000u;
  erase_results[0]         = NRF_SUCCESS;
  erase_results[1]         = NRF_ERROR_FORBIDDEN;
  erase_results[2]         = NRF_SUCCESS;
  erase_result_count       = 3;

  if (pstorage_clear(&first, 4096u) != NRF_SUCCESS || pstorage_clear(&second, 4096u) != NRF_SUCCESS) {
    return 110;
  }

  nested_clear_handle          = first;
  nested_clear_handle.block_id = 0x00063000u;
  nested_clear_enabled         = true;
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);

  if (nested_clear_result != NRF_SUCCESS || erase_calls != 3u || callback_calls != 2u ||
      callback_blocks[0] != first.block_id || callback_results[0] != NRF_SUCCESS ||
      callback_blocks[1] != second.block_id || callback_results[1] != NRF_ERROR_FORBIDDEN ||
      erase_pages[2] != nested_clear_handle.block_id / 4096u) {
    return 111;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_blocks[2] == nested_clear_handle.block_id &&
             callback_results[2] == NRF_SUCCESS
           ? 0
           : 112;
}

static int lazy_erase_identity_test(void) {
  alignas(4) uint32_t word      = 0xA5A5A5A5u;
  uint8_t             erased[1] = {0};
  pstorage_handle_t   ordinary  = reset_and_register(0x00064000u);
  pstorage_handle_t   app       = ordinary;
  app.block_id                  = 0x00026000u;
  dfu_base_address              = app.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;

  if (pstorage_clear(&ordinary, 4096u) != NRF_SUCCESS ||
      pstorage_store(&app, (uint8_t *)&word, sizeof(word), 0u) != NRF_SUCCESS) {
    return 120;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || erased[0] != 0u || callback_calls != 1u || callback_ops[0] != PSTORAGE_CLEAR_OP_CODE ||
      callback_blocks[0] != ordinary.block_id) {
    return 121;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erased[0] != 1u || write_calls != 1u || callback_calls != 1u) {
    return 122;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_ops[1] == PSTORAGE_STORE_OP_CODE && callback_blocks[1] == app.block_id &&
             callback_data[1] == (uint8_t *)&word
           ? 0
           : 123;
}

static int pending_store_event_error_test(void) {
  alignas(4) uint32_t words[2]  = {0xABCD0001u, 0xABCD0002u};
  uint8_t             erased[2] = {0, 0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 2u;
  dfu_page_erased               = erased;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 4096u) != NRF_SUCCESS) {
    return 130;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || callback_calls != 0u) {
    return 131;
  }

  exhaust_owned_timeouts();
  if (callback_calls != 2u || callback_results[0] != NRF_ERROR_TIMEOUT || callback_ops[0] != PSTORAGE_STORE_OP_CODE ||
      callback_data[0] != (uint8_t *)&words[0] || callback_sizes[0] != 4u || callback_results[1] != NRF_ERROR_TIMEOUT ||
      callback_ops[1] != PSTORAGE_STORE_OP_CODE || callback_data[1] != (uint8_t *)&words[1] ||
      callback_sizes[1] != 4u) {
    return 132;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_handle_t recovery = handle;
  recovery.block_id          = 0x00065000u;
  if (pstorage_clear(&recovery, 4096u) != NRF_SUCCESS || erase_calls != 2u ||
      erase_pages[1] != recovery.block_id / 4096u) {
    return 133;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_blocks[2] == recovery.block_id && callback_results[2] == NRF_SUCCESS ? 0
                                                                                                               : 134;
}

static int pending_store_immediate_error_test(void) {
  alignas(4) uint32_t words[2]  = {0xDCBA0001u, 0xDCBA0002u};
  uint8_t             erased[2] = {0, 0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 2u;
  dfu_page_erased               = erased;
  write_results[0]              = NRF_ERROR_FORBIDDEN;
  write_result_count            = 1;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 4096u) != NRF_SUCCESS) {
    return 140;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || callback_calls != 2u || callback_results[0] != NRF_ERROR_FORBIDDEN ||
      callback_ops[0] != PSTORAGE_STORE_OP_CODE || callback_data[0] != (uint8_t *)&words[0] ||
      callback_sizes[0] != 4u || callback_results[1] != NRF_ERROR_FORBIDDEN ||
      callback_ops[1] != PSTORAGE_STORE_OP_CODE || callback_data[1] != (uint8_t *)&words[1] ||
      callback_sizes[1] != 4u) {
    return 141;
  }

  pstorage_handle_t recovery = handle;
  recovery.block_id          = 0x00066000u;
  if (pstorage_clear(&recovery, 4096u) != NRF_SUCCESS || erase_calls != 2u ||
      erase_pages[1] != recovery.block_id / 4096u) {
    return 142;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_blocks[2] == recovery.block_id && callback_results[2] == NRF_SUCCESS ? 0
                                                                                                               : 143;
}

// Legacy BLE at 20 bytes/packet, PRN 32: receipt 3840 is still RAM-only.
// At 4480 the prefix and two pending packets must all finish before the PRN.
static void legacy_first_page_test(void) {
  uint32_t words[4480 / 4];
  for (unsigned i = 0; i < ARRAY_SIZE(words); i++) words[i] = i;
  uint8_t *data = (uint8_t *)words;
  uint8_t erased[] = {1, 0};
  pstorage_handle_t handle = reset_and_register(0x26000u);
  dfu_base_address = handle.block_id;
  dfu_image_page_count = ARRAY_SIZE(erased);
  dfu_page_erased = erased;
  assert(pstorage_store(&handle, data, 4080, 0) == NRF_SUCCESS);
  assert(pstorage_store(&handle, data + 4080, 240, 4080) == NRF_SUCCESS);
  assert(pstorage_store(&handle, data + 4320, 160, 4320) == NRF_SUCCESS);
  for (unsigned i = 0; i < 16; i++) {
    assert(pstorage_write_pending() && write_calls == i + 1 && !callback_calls && !erase_calls);
    assert(write_bytes[i] == (i == 15 ? 240u : 256u));
    assert(write_destinations[i] == handle.block_id + i * 256 && write_values[i] == i * 64);
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  }
  assert(callback_calls == 1 && callback_data[0] == data && callback_sizes[0] == 4080);
  assert(erase_calls == 1 && erase_pages[0] == 0x27 && !erased[1] && write_calls == 16);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  assert(erased[1] && write_calls == 17 && write_bytes[16] == 240 && write_values[16] == 4080 / 4);
  assert(write_destinations[16] == handle.block_id + 4080 && callback_calls == 1);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  assert(callback_calls == 2 && callback_data[1] == data + 4080 && callback_sizes[1] == 240);
  assert(write_calls == 18 && write_bytes[17] == 160 && write_values[17] == 4320 / 4);
  assert(write_destinations[17] == handle.block_id + 4320 && pstorage_write_pending());
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  assert(callback_calls == 3 && callback_data[2] == data + 4320 && callback_sizes[2] == 160);
  assert(!pstorage_write_pending() && erase_calls == 1 && write_calls == 18);
}

static void corrupt_flash_test(void) {
  uint32_t data[129] = {0};
  // Report success even though the last byte of a full or partial write
  // differs. Never advance the owner or dispatch the waiting page erase.
  for (volatile unsigned fail = 0; fail < 3; ++fail) {
    pstorage_handle_t handle = reset_and_register(0x26000u);
    expect_flash_reset = true;
    if (!setjmp(flash_reset)) {
      corrupt_readback = fail == 0;
      assert(!pstorage_store(&handle, (uint8_t *)data, sizeof(data), 0));
      assert(!pstorage_clear(&handle, 4096));
      for (unsigned i = 0; i <= fail; ++i) {
        corrupt_readback = i + 1 >= fail;
        pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
      }
      assert(0);
    }
    assert(retry_hints == 1 && !callback_calls && !erase_calls && write_calls == fail + 1);
    expect_flash_reset = corrupt_readback = false;
  }
}

static void legacy_power_warning_test(void) {
  uint32_t words[4480 / 4] = {0};
  uint8_t *data = (uint8_t *)words;
  // Interrupt each prefix chunk, the next page erase, or the crossing packet.
  // The submitted request owns its source until its real completion arrives.
  for (unsigned done = 0; done <= 17; ++done) {
    pstorage_handle_t handle = reset_and_register(0x26000u);
    uint8_t erased[] = {1, 0};
    dfu_base_address = handle.block_id;
    dfu_image_page_count = ARRAY_SIZE(erased);
    dfu_page_erased = erased;
    assert(pstorage_store(&handle, data, 4080, 0) == NRF_SUCCESS);
    assert(pstorage_store(&handle, data + 4080, 240, 4080) == NRF_SUCCESS);
    assert(pstorage_store(&handle, data + 4320, 160, 4320) == NRF_SUCCESS);
    for (unsigned i = 0; i < done; ++i) pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    unsigned writes = write_calls, erases = erase_calls, callbacks = callback_calls;
    power_warning = true;
    pstorage_process();
    assert(pstorage_write_pending() && callback_calls == callbacks && !retry_hints);
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    assert(!pstorage_write_pending() && retry_hints && callback_calls == 3);
    assert(write_calls == writes && erase_calls == erases && erased[1] == (done >= 16));
    assert(callback_data[0] == data && callback_sizes[0] == 4080);
    assert(callback_data[1] == data + 4080 && callback_sizes[1] == 240);
    assert(callback_data[2] == data + 4320 && callback_sizes[2] == 160);
    assert(callback_results[0] == (done >= 15 ? NRF_SUCCESS : NRF_ERROR_FORBIDDEN));
    assert(callback_results[1] == (done >= 17 ? NRF_SUCCESS : NRF_ERROR_FORBIDDEN));
    assert(callback_results[2] == NRF_ERROR_FORBIDDEN);
    assert(pstorage_clear(&handle, 4096) == NRF_ERROR_FORBIDDEN);
    assert(pstorage_store(&handle, data, 4, 0) == NRF_ERROR_FORBIDDEN);
    advance_retry_time(10000);
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    assert(callback_calls == 3 && write_calls == writes && erase_calls == erases && !pstorage_write_pending());
  }
}

static void power_warning_retry_test(void) {
  uint32_t words[8] = {0};
  for (unsigned busy = 0; busy <= 1; ++busy) {
    pstorage_handle_t handle = reset_and_register(0xff000u);
    erase_results[0] = busy ? NRF_ERROR_BUSY : NRF_SUCCESS;
    erase_result_count = 1;
    assert(pstorage_clear(&handle, sizeof(words)) == NRF_SUCCESS);
    assert(pstorage_store(&handle, (uint8_t *)&words[2], sizeof(words) - 8, 8) == NRF_SUCCESS);
    assert(pstorage_store(&handle, (uint8_t *)words, 8, 0) == NRF_SUCCESS);
    if (!busy) pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
    power_warning = true;
    if (busy) pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS); // foreign completion
    else advance_retry_time(100);
    assert(erase_calls == 1 && !write_calls && !pstorage_write_pending());
    assert(callback_calls == 3 && retry_hints);
    for (unsigned i = 0; i < 3; ++i) assert(callback_results[i] == NRF_ERROR_FORBIDDEN);
  }
}

static void chunked_write_error_test(void) {
  uint32_t words[130] = {[64] = 0x12345678u};
  uint8_t *data = (uint8_t *)words;
  pstorage_handle_t handle = reset_and_register(0x26000u);
  // Accept chunk two, then reject its delayed retry. The original request
  // fails exactly once and the next command must start at its own offset.
  write_results[0] = write_results[1] = NRF_SUCCESS;
  write_results[2] = NRF_ERROR_FORBIDDEN;
  write_result_count = 3;
  assert(pstorage_store(&handle, data, 516, 8) == NRF_SUCCESS);
  assert(pstorage_store(&handle, data + 516, 4, 524) == NRF_SUCCESS);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  assert(write_calls == 2 && !callback_calls && pstorage_write_pending());
  advance_retry_time(100);
  assert(write_calls == 4 && callback_calls == 1 && callback_results[0] == NRF_ERROR_FORBIDDEN);
  assert(callback_data[0] == data && callback_sizes[0] == 516);
  for (unsigned i = 1; i <= 2; i++) {
    assert(write_destinations[i] == handle.block_id + 264 && write_values[i] == words[64] && write_bytes[i] == 256);
  }
  assert(write_destinations[3] == handle.block_id + 524 && write_bytes[3] == 4);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  assert(callback_calls == 2 && callback_data[1] == data + 516 && callback_results[1] == NRF_SUCCESS);
  assert(!pstorage_write_pending());
}

static void clear_round_size_test(void) {
  const uint32_t sizes[] = {32, 4096, 4100, 8192, 8196};
  for (unsigned i = 0; i < ARRAY_SIZE(sizes); i++) {
    pstorage_handle_t handle = reset_and_register(0x26000u);
    unsigned pages = (sizes[i] + 4095) / 4096;
    assert(pstorage_clear(&handle, sizes[i]) == NRF_SUCCESS);
    for (unsigned p = 0; p < pages; p++) {
      assert(!callback_calls && erase_calls == p + 1 && erase_pages[p] == 0x26 + p);
      pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    }
    assert(erase_calls == pages && !pstorage_write_pending() && callback_calls == 1);
    assert(callback_sizes[0] == sizes[i] && callback_results[0] == NRF_SUCCESS);
  }
}

static int multi_page_clear_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00067000u);

  if (pstorage_clear(&handle, 3u * 4096u) != NRF_SUCCESS || erase_calls != 1u ||
      erase_pages[0] != handle.block_id / 4096u) {
    return 150;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 2u || erase_pages[1] != (handle.block_id / 4096u) + 1u || callback_calls != 0u) {
    return 151;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 3u || erase_pages[2] != (handle.block_id / 4096u) + 2u || callback_calls != 0u) {
    return 152;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 1u && callback_ops[0] == PSTORAGE_CLEAR_OP_CODE && callback_blocks[0] == handle.block_id &&
             callback_results[0] == NRF_SUCCESS
           ? 0
           : 153;
}

static int pending_same_address_nested_fifo_test(void) {
  alignas(4) uint32_t words[3]  = {0xA1A1A1A1u, 0xB2B2B2B2u, 0xC3C3C3C3u};
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;

  nested_store_enabled      = true;
  nested_store_handle       = handle;
  nested_store_data         = (uint8_t *)&words[2];
  nested_store_trigger_data = (uint8_t *)&words[0];
  nested_store_size         = 4u;
  nested_store_offset       = 0u;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 0u) != NRF_SUCCESS || erase_calls != 1u) {
    return 160;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || write_values[0] != words[0] || callback_calls != 0u) {
    return 161;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (!nested_store_done || nested_store_result != NRF_SUCCESS || write_calls != 2u || write_values[1] != words[1] ||
      callback_calls != 1u || callback_data[0] != (uint8_t *)&words[0]) {
    return 162;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 3u || write_values[2] != words[2] || callback_calls != 2u ||
      callback_data[1] != (uint8_t *)&words[1]) {
    return 163;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_data[2] == (uint8_t *)&words[2] && write_destinations[0] == handle.block_id &&
             write_destinations[1] == handle.block_id && write_destinations[2] == handle.block_id
           ? 0
           : 164;
}

static int pending_final_store_fifo_test(void) {
  alignas(4) uint32_t words[3]  = {0x11110001u, 0x22220002u, 0x33330003u};
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 4u) != NRF_SUCCESS) {
    return 170;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || write_values[0] != words[0] ||
      pstorage_store(&handle, (uint8_t *)&words[2], 4u, 8u) != NRF_SUCCESS) {
    return 171;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 2u || write_values[1] != words[1] || callback_calls != 1u ||
      callback_data[0] != (uint8_t *)&words[0]) {
    return 172;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 3u || write_values[2] != words[2] || callback_calls != 2u ||
      callback_data[1] != (uint8_t *)&words[1]) {
    return 173;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_data[2] == (uint8_t *)&words[2] ? 0 : 174;
}

static int pending_clear_backpressure_fifo_test(void) {
  alignas(4) uint32_t word   = 0x44445555u;
  uint8_t             erased = 0;
  pstorage_handle_t   store  = reset_and_register(0x00026000u);
  pstorage_handle_t   clear  = store;
  clear.block_id             = 0x00070000u;
  dfu_base_address           = store.block_id;
  dfu_image_page_count       = 1u;
  dfu_page_erased            = &erased;

  if (pstorage_store(&store, (uint8_t *)&word, sizeof(word), 0u) != NRF_SUCCESS || erase_calls != 1u) {
    return 180;
  }

  /* A later clear must not enter the ordinary queue ahead of the accepted store. */
  if (pstorage_clear(&clear, 4096u) != NRF_ERROR_NO_MEM || erase_calls != 1u || write_calls != 0u) {
    return 181;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (erase_calls != 1u || write_calls != 1u || callback_calls != 0u) {
    return 182;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (callback_calls != 1u || callback_ops[0] != PSTORAGE_STORE_OP_CODE || callback_data[0] != (uint8_t *)&word ||
      callback_results[0] != NRF_SUCCESS) {
    return 183;
  }

  if (pstorage_clear(&clear, 4096u) != NRF_SUCCESS || erase_calls != 2u || erase_pages[1] != clear.block_id / 4096u) {
    return 184;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_ops[1] == PSTORAGE_CLEAR_OP_CODE && callback_blocks[1] == clear.block_id &&
             callback_results[1] == NRF_SUCCESS
           ? 0
           : 185;
}

static int pending_abort_reentry_kick_test(void) {
  alignas(4) uint32_t words[4]  = {0x10000001u, 0x20000002u, 0x30000003u, 0x40000004u};
  uint8_t             erased[3] = {0, 0, 0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 3u;
  dfu_page_erased               = erased;
  erase_results[0]              = NRF_SUCCESS;
  erase_results[1]              = NRF_ERROR_FORBIDDEN;
  erase_result_count            = 2u;

  if (pstorage_store(&handle, (uint8_t *)&words[0], 4u, 0u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[1], 4u, 4096u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&words[2], 4u, 8192u) != NRF_SUCCESS) {
    return 190;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || callback_calls != 0u) {
    return 191;
  }

  /* Reenter from the first abort callback while a second old packet remains. */
  nested_store_enabled      = true;
  nested_store_handle       = handle;
  nested_store_data         = (uint8_t *)&words[3];
  nested_store_trigger_data = (uint8_t *)&words[1];
  nested_store_size         = 4u;
  nested_store_offset       = 0u;
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);

  if (!nested_store_done || nested_store_result != NRF_SUCCESS || erase_calls != 2u || write_calls != 2u ||
      callback_calls != 3u || callback_data[0] != (uint8_t *)&words[0] || callback_results[0] != NRF_SUCCESS ||
      callback_data[1] != (uint8_t *)&words[1] || callback_results[1] != NRF_ERROR_FORBIDDEN ||
      callback_data[2] != (uint8_t *)&words[2] || callback_results[2] != NRF_ERROR_FORBIDDEN) {
    return 192;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (callback_calls != 4u || callback_data[3] != (uint8_t *)&words[3] || callback_results[3] != NRF_SUCCESS ||
      write_values[1] != words[3]) {
    return 193;
  }

  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 4u ? 0 : 194;
}

static int timeout_delayed_retry_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00070000u);
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 200;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  if (erase_calls != 1u || callback_calls) {
    return 201;
  }
  // Neither queued/spurious events nor an early foreground poll may finish it.
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_process();
  advance_retry_time(99u);
  if (erase_calls != 1u || callback_calls) {
    return 202;
  }
  advance_retry_time(1u);
  if (erase_calls != 2u || callback_calls) {
    return 203;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (callback_calls != 1u || callback_results[0] != NRF_SUCCESS) {
    return 204;
  }
  pstorage_process();
  advance_retry_time(1000u);
  return callback_calls == 1u && erase_calls == 2u ? 0 : 205;
}

static int timeout_chunk_budget_reset_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00070000u);
  if (pstorage_clear(&handle, 8192u) != NRF_SUCCESS) {
    return 210;
  }
  for (unsigned page = 0; page < 2u; ++page) {
    for (unsigned retry = 0; retry < 100u; ++retry) {
      pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
      if (callback_calls) {
        return 211;
      }
      advance_retry_time(100u);
    }
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  }
  return erase_calls == 202u && callback_calls == 1u && callback_results[0] == NRF_SUCCESS &&
             erase_pages[100] == handle.block_id / 4096u && erase_pages[101] == handle.block_id / 4096u + 1u
           ? 0
           : 212;
}

static int timeout_settings_poll_progress_test(void) {
  alignas(4) uint32_t geometry = 0x12345678u, marker = 0x87654321u;
  pstorage_handle_t   handle = reset_and_register(0x000FF000u);
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&geometry, 4u, 8u) != NRF_SUCCESS ||
      pstorage_store(&handle, (uint8_t *)&marker, 4u, 0u) != NRF_SUCCESS) {
    return 220;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  // No timer callback or scheduler dispatch: emulate the settings SOC-only poll.
  advance_retry_time(100u);
  if (erase_calls != 2u || write_calls || callback_calls) {
    return 221;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 1u || write_values[0] != geometry || callback_calls != 1u) {
    return 222;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (write_calls != 2u || write_values[1] != marker || callback_calls != 2u) {
    return 223;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 3u && callback_results[2] == NRF_SUCCESS ? 0 : 224;
}

static int timeout_exhaustion_advances_queue_test(void) {
  pstorage_handle_t first = reset_and_register(0x00071000u), second = first;
  second.block_id += 4096u;
  if (pstorage_clear(&first, 4096u) != NRF_SUCCESS || pstorage_clear(&second, 4096u) != NRF_SUCCESS) {
    return 230;
  }
  exhaust_owned_timeouts();
  if (callback_calls != 1u || callback_blocks[0] != first.block_id || callback_results[0] != NRF_ERROR_TIMEOUT ||
      erase_calls != 102u) {
    return 231;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return callback_calls == 2u && callback_blocks[1] == second.block_id && callback_results[1] == NRF_SUCCESS ? 0 : 232;
}

static int timeout_reissue_fatal_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00072000u);
  erase_results[0]         = NRF_SUCCESS;
  erase_results[1]         = NRF_ERROR_FORBIDDEN;
  erase_result_count       = 2u;
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 240;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  advance_retry_time(100u);
  if (callback_calls != 1u || callback_results[0] != NRF_ERROR_FORBIDDEN) {
    return 241;
  }
  advance_retry_time(1000u);
  return erase_calls == 2u && callback_calls == 1u ? 0 : 242;
}

static int timeout_retry_busy_ownership_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00073000u);
  erase_results[0]         = NRF_SUCCESS;
  erase_results[1]         = NRF_ERROR_BUSY;
  erase_results[2]         = NRF_SUCCESS;
  erase_result_count       = 3u;
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 250;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  advance_retry_time(100u);
  if (erase_calls != 2u || callback_calls) {
    return 251;
  }
  advance_retry_time(9999u);
  if (erase_calls != 2u || callback_calls) {
    return 252;
  }
  // Foreign error unblocks a retry; it does not fail our queue head.
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  if (erase_calls != 3u || callback_calls) {
    return 253;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  advance_retry_time(10000u);
  return callback_calls == 1u && callback_results[0] == NRF_SUCCESS && erase_calls == 3u ? 0 : 254;
}

static int timeout_retry_busy_bound_test(void) {
  pstorage_handle_t first = reset_and_register(0x00074000u), second = first;
  second.block_id += 4096u;
  erase_results[0]   = NRF_SUCCESS;
  erase_results[1]   = NRF_ERROR_BUSY;
  erase_results[2]   = NRF_SUCCESS;
  erase_result_count = 3u;
  if (pstorage_clear(&first, 4096u) != NRF_SUCCESS || pstorage_clear(&second, 4096u) != NRF_SUCCESS) {
    return 260;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  advance_retry_time(100u);
  advance_retry_time(9999u);
  if (callback_calls != 0u || erase_calls != 2u) {
    return 261;
  }
  // The old event has no owner we can safely advance past. A reset must
  // abandon both queued commands without telling either owner it completed.
  expect_flash_reset = true;
  if (setjmp(flash_reset) == 0) {
    advance_retry_time(1u);
    return 262;
  }
  expect_flash_reset = false;
  return callback_calls == 0u && erase_calls == 2u ? 0 : 263;
}

static int timeout_clock_wrap_and_reinit_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00075000u);
  timer_now                = 0xFFFFFFD0u;
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 270;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  advance_retry_time(99u);
  pstorage_process();
  if (erase_calls != 1u || callback_calls) {
    return 271;
  }
  advance_retry_time(1u);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  handle = reset_and_register(0x00076000u);
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 272;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  // Additional polls after reinitialization cannot skip the new delay.
  pstorage_process();
  advance_retry_time(99u);
  if (erase_calls != 1u || callback_calls) {
    return 273;
  }
  advance_retry_time(1u);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return erase_calls == 2u && callback_calls == 1u && callback_results[0] == NRF_SUCCESS ? 0 : 274;
}

static int sixteen_packet_retry_burst_test(void) {
  alignas(4) uint32_t words[17];
  uint8_t             erased[1] = {0};
  pstorage_handle_t   handle    = reset_and_register(0x00026000u);
  dfu_base_address              = handle.block_id;
  dfu_image_page_count          = 1u;
  dfu_page_erased               = erased;
  for (unsigned i = 0; i < 17u; ++i) {
    words[i] = 0xC0FFEE00u + i;
  }
  for (unsigned i = 0; i < 16u; ++i) {
    if (pstorage_store(&handle, (uint8_t *)&words[i], 4u, i * 4u) != NRF_SUCCESS) {
      return 280;
    }
  }
  if (pstorage_store(&handle, (uint8_t *)&words[16], 4u, 64u) != NRF_ERROR_NO_MEM) {
    return 281;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  advance_retry_time(100u);
  if (erased[0] || write_calls || callback_calls || erase_calls != 2u) {
    return 282;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  for (unsigned i = 0; i < 16u; ++i) {
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    if (callback_calls != i + 1u || callback_data[i] != (uint8_t *)&words[i] || callback_results[i] != NRF_SUCCESS ||
        write_values[i] != words[i]) {
      return 283;
    }
  }
  return erased[0] && write_calls == 16u && callback_calls == 16u ? 0 : 284;
}

static int timeout_rtc_reset_does_not_shorten_backoff_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00077000u);
  timer_now                = 5000u;
  rtc_now                  = 5000u;
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS) {
    return 290;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  rtc_now = 0; // Model an unrelated SDK timer resetting its own timebase.
  // A reset RTC has wrapped relative to the old RTC reading, not elapsed 100ms.
  pstorage_process();
  if (erase_calls != 1u || callback_calls) {
    return 292;
  }
  advance_retry_time(99u);
  rtc_now = 123456u; // Changing the timer timebase cannot manufacture progress.
  pstorage_process();
  pstorage_process();
  if (erase_calls != 1u || callback_calls) {
    return 293;
  }
  advance_retry_time(1u);
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return erase_calls == 2u && callback_calls == 1u && callback_results[0] == NRF_SUCCESS ? 0 : 294;
}

static int flash_progress_epoch_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00078000u);
  if (pstorage_progress_get() != 0u) {
    return 300;
  }
  pstorage_process();
  if (pstorage_progress_get() != 0u) {
    return 301;
  }
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS || pstorage_progress_get() != 1u) {
    return 302;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  if (pstorage_progress_get() != 2u) {
    return 303;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_process();
  advance_retry_time(99u);
  if (pstorage_progress_get() != 2u) {
    return 304;
  }
  advance_retry_time(1u);
  if (pstorage_progress_get() != 3u) {
    return 305;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (pstorage_progress_get() != 4u || callback_calls != 1u) {
    return 306;
  }
  advance_retry_time(1000u);
  pstorage_process();
  return pstorage_progress_get() == 4u ? 0 : 307;
}

static int foreign_events_are_not_flash_progress_test(void) {
  pstorage_handle_t handle = reset_and_register(0x00079000u);
  erase_results[0]         = NRF_ERROR_BUSY;
  erase_results[1]         = NRF_ERROR_BUSY;
  erase_results[2]         = NRF_SUCCESS;
  erase_result_count       = 3u;
  if (pstorage_clear(&handle, 4096u) != NRF_SUCCESS || pstorage_progress_get() != 0u) {
    return 310;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_ERROR);
  if (pstorage_progress_get() != 0u || callback_calls) {
    return 311;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  if (pstorage_progress_get() != 1u || callback_calls) {
    return 312;
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  return pstorage_progress_get() == 2u && callback_calls == 1u ? 0 : 313;
}

static int stale_command_slot_reuse_test(void) {
  alignas(4) uint32_t word   = 0x12345678u;
  pstorage_handle_t   handle = reset_and_register(0x0007A000u);
  // Reuse every command slot twice, rejecting a different operation just
  // before each enqueue. Count, not stale slot bytes, must define ownership.
  for (unsigned i = 0; i < 36u; ++i) {
    write_results[write_calls] = NRF_ERROR_FORBIDDEN;
    write_result_count         = write_calls + 1u;
    if (pstorage_store(&handle, (uint8_t *)&word, 4u, 128u) != NRF_ERROR_FORBIDDEN) {
      return 320;
    }
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    if (callback_calls != i) {
      return 321;
    }
    uint8_t  op     = i & 1u ? PSTORAGE_CLEAR_OP_CODE : PSTORAGE_STORE_OP_CODE;
    uint32_t result = op == PSTORAGE_CLEAR_OP_CODE ? pstorage_clear(&handle, 4096u)
                                                   : pstorage_store(&handle, (uint8_t *)&word, 4u, i * 4u);
    if (result != NRF_SUCCESS) {
      return 322;
    }
    pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
    if (callback_calls != i + 1u || callback_results[i] != NRF_SUCCESS || callback_blocks[i] != handle.block_id ||
        callback_ops[i] != op || callback_data[i] != (op == PSTORAGE_CLEAR_OP_CODE ? NULL : (uint8_t *)&word) ||
        callback_sizes[i] != (op == PSTORAGE_CLEAR_OP_CODE ? 4096u : 4u)) {
      return 323;
    }
  }
  pstorage_sys_event_handler(NRF_EVT_FLASH_OPERATION_SUCCESS);
  pstorage_process();
  return callback_calls == 36u ? 0 : 324;
}

static void missing_flash_event_test(uint32_t softdevice_result) {
  alignas(4) uint32_t word = 0x11223344u;
  pstorage_handle_t handle = reset_and_register(0x0007B000u);
  write_results[0] = softdevice_result;
  write_result_count = 1;
  assert(pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 0) == NRF_SUCCESS);
  assert(pstorage_store(&handle, (uint8_t *)&word, sizeof(word), 4) == NRF_SUCCESS);
  advance_retry_time(9999u);
  assert(write_calls == 1u && callback_calls == 0u);

  expect_flash_reset = true;
  if (setjmp(flash_reset) == 0) {
    advance_retry_time(1u);
    assert(!"missing flash completion did not reset");
  }
  expect_flash_reset = false;
  assert(write_calls == 1u && callback_calls == 0u);
}

int main(void) {
  legacy_power_warning_test();
  power_warning_retry_test();
  corrupt_flash_test();
  legacy_first_page_test();
  chunked_write_error_test();
  clear_round_size_test();
  missing_flash_event_test(NRF_SUCCESS);
  missing_flash_event_test(NRF_ERROR_BUSY);
  int rc = busy_success_retry_test();
  if (rc == 0) {
    rc = repeated_busy_foreign_error_test();
  }
  if (rc == 0) {
    rc = queued_clear_store_test();
  }
  if (rc == 0) {
    rc = lazy_busy_completion_test();
  }
  if (rc == 0) {
    rc = lazy_queue_full_error_test();
  }
  if (rc == 0) {
    rc = pending_lazy_error_callback_test();
  }
  if (rc == 0) {
    rc = initial_lazy_error_test();
  }
  if (rc == 0) {
    rc = busy_retry_fatal_recovery_test();
  }
  if (rc == 0) {
    rc = owned_event_error_recovery_test();
  }
  if (rc == 0) {
    rc = full_queue_nested_enqueue_test();
  }
  if (rc == 0) {
    rc = nested_enqueue_error_attribution_test();
  }
  if (rc == 0) {
    rc = lazy_erase_identity_test();
  }
  if (rc == 0) {
    rc = pending_store_event_error_test();
  }
  if (rc == 0) {
    rc = pending_store_immediate_error_test();
  }
  if (rc == 0) {
    rc = multi_page_clear_test();
  }
  if (rc == 0) {
    rc = pending_same_address_nested_fifo_test();
  }
  if (rc == 0) {
    rc = pending_final_store_fifo_test();
  }
  if (rc == 0) {
    rc = pending_clear_backpressure_fifo_test();
  }
  if (rc == 0) {
    rc = pending_abort_reentry_kick_test();
  }
  if (rc == 0) {
    rc = timeout_delayed_retry_test();
  }
  if (rc == 0) {
    rc = timeout_chunk_budget_reset_test();
  }
  if (rc == 0) {
    rc = timeout_settings_poll_progress_test();
  }
  if (rc == 0) {
    rc = timeout_exhaustion_advances_queue_test();
  }
  if (rc == 0) {
    rc = timeout_reissue_fatal_test();
  }
  if (rc == 0) {
    rc = timeout_retry_busy_ownership_test();
  }
  if (rc == 0) {
    rc = timeout_retry_busy_bound_test();
  }
  if (rc == 0) {
    rc = timeout_clock_wrap_and_reinit_test();
  }
  if (rc == 0) {
    rc = sixteen_packet_retry_burst_test();
  }
  if (rc == 0) {
    rc = timeout_rtc_reset_does_not_shorten_backoff_test();
  }
  if (rc == 0) {
    rc = flash_progress_epoch_test();
  }
  if (rc == 0) {
    rc = foreign_events_are_not_flash_progress_test();
  }
  if (rc == 0) {
    rc = stale_command_slot_reuse_test();
  }
  if (rc != 0) {
    fprintf(stderr, "pstorage busy regression failed: %d\n", rc);
    return rc;
  }
  puts("pstorage BUSY/100-timeout retry, rollback, 16-packet burst, and FIFO tests passed");
  return 0;
}
