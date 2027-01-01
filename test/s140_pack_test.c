// Test the real local compressor and boot path against page erases, partial
// programming and hard resets. Neither the MBR nor the app may be rewritten.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ota_delta.c"

#ifdef MOTA_RECEIVER_ENCODER
// The two receiver-encoded boards have no loader encoder scratch array.
// Back the test's retained low RAM with host memory for full removal.
  #undef sdpack_block
static uint32_t sdpack_scratch[0x6f00 / 4];
  #define sdpack_block ((uint8_t *)sdpack_scratch)
#endif

static uint8_t               flash[0x100000], original[sizeof flash], loaned[sizeof flash];
static jmp_buf               outage;
static bool                  patching, valid = true;
static uint8_t               retained[MOTA_HYBRID_ARENA_SIZE];
static mota_hybrid_handoff_t handoff;
static unsigned              cut, writes, reason, request, result;

void otafix_watchdog_feed(void) {
}
void otah_read(uint32_t a, void *d, uint32_t n) {
#ifdef MOTA_GP37_RETAIN_LOW_RAM
  if (a >= GP37_LOW_RAM_START) {
    const uint32_t off = a - GP37_LOW_RAM_START;
    assert(off < GP37_LOW_RAM_PAGES * PAGE && n <= GP37_LOW_RAM_PAGES * PAGE - off);
    memcpy(d, sdpack_block + off, n);
    return;
  }
#endif
  assert(a < sizeof flash && n <= sizeof flash - a);
  memcpy(d, flash + a, n);
}
static void check(uint32_t addr, unsigned n) {
  if (patching) {
    assert(addr >= APP_BASE && addr + n <= MOTA_NRF52_APP_END);
    assert(valid ? addr >= SDPACK_UPPER : addr + n <= SDPACK_UPPER + 2 * PAGE);
    return;
  }
  assert((addr >= RESIDENT_START && addr + n <= APP_BASE) || (addr >= SDPACK_UPPER && addr + n <= MOTA_NRF52_APP_END));
}
void otah_erase(uint32_t addr) {
  check(addr, PAGE);
  assert(!(addr % PAGE));
  bool stop = ++writes == cut;
  memset(flash + addr, 255, stop ? PAGE / 2 : PAGE);
  if (stop) {
    longjmp(outage, 1);
  }
}
void otah_write_words(uint32_t addr, const uint32_t *data, uint32_t n) {
  assert(!(addr % 4));
  check(addr, 4 * n);
  bool stop = ++writes == cut;
  for (unsigned i = 0; i < n * (stop ? 2 : 4); ++i) {
    flash[addr + i] &= ((const uint8_t *)data)[i];
  }
  if (stop) {
    longjmp(outage, 1);
  }
}
uint32_t otah_resetreas_get(void) {
  return reason;
}
uint32_t otah_gpregret_get(void) {
  return request;
}
void otah_gpregret_set(uint32_t v) {
  request = v;
}
uint32_t otah_gpregret2_get(void) {
  return result;
}
void otah_gpregret2_set(uint32_t v) {
  result = v;
}
#ifdef MOTA_STANDARD_PACK
#define MOTA_RESIDENT_APP_SIZE RESIDENT_APP_LIMIT
#endif
static unsigned app_size = MOTA_RESIDENT_APP_SIZE;
int otah_crc_bound_app_size(uint32_t *size) {
  *size = app_size;
  return valid;
}
int otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) {
  assert(offset + len <= sizeof retained);
  memcpy(dst, retained + offset, len);
  return 1;
}
void otah_hybrid_handoff_read(void *dst, uint32_t n) {
  memcpy(dst, &handoff, n);
}
void otah_hybrid_handoff_consume(void) {
  memset(&handoff, 0, sizeof handoff);
}
uint16_t otah_crc16(uint32_t addr, uint32_t n) {
  return 123;
}
bool otah_settings_commit(uint16_t bank, uint16_t crc, uint32_t n) {
  valid = bank == 1;
  if (valid) app_size = n;
  return true;
}
int otah_installed_boot_info(bootloader_image_info_t *info) {
  return 0;
}
uint16_t otah_runtime_softdevice_fwid(void) {
#ifdef MOTA_STANDARD_PACK
  return MOTA_SOFTDEVICE_FWID;
#else
  return 0xb6;
#endif
}
const uint8_t *otah_flash_pointer(uint32_t addr, uint32_t len) {
  return NULL;
}
int otah_mbr_copy_bl(uint32_t source, uint32_t count) {
  assert(false);
  return 0;
}
#ifdef MOTA_QSPI_FLASH
bool ota_qspi_init(void) {
  assert(false);
  return false;
}
void ota_qspi_deinit(void) {
}
uint32_t ota_qspi_capacity(void) {
  assert(false);
  return 0;
}
bool ota_qspi_write(uint32_t a, const void *src, uint32_t len) {
  assert(false);
  return false;
}
void ota_qspi_set_rak_source(uint8_t stage) {
  assert(false);
}
bool ota_qspi_read(uint32_t offset, void *dst, uint32_t len) {
  return false;
}
#endif

static void load(const char *path, unsigned addr, unsigned n) {
  FILE *f = fopen(path, "rb");
  assert(f && fread(flash + addr, 1, n, f) == n && fgetc(f) == EOF);
  fclose(f);
}
static int boot(unsigned trigger) {
  request = trigger;
  writes  = 0;
  reason  = trigger ? MOTA_RESETREAS_SOFTWARE : 0;
#ifndef MOTA_RECEIVER_ENCODER
  memset(&sdpack_storage, 0x55, sizeof sdpack_storage);
#endif
  unsigned keep = trigger == GPREGRET_OTA_APPLY ? GP37_LOW_RAM_PAGES * PAGE : 0;
  memset(sdpack_block + keep, 0xa5, sizeof sdpack_scratch - keep);
  return ota_resident_boot();
}
static void all_cuts(const uint8_t *before, unsigned trigger, unsigned count) {
  for (cut = 1; cut <= count; ++cut) {
    memcpy(flash, before, sizeof flash);
    if (!setjmp(outage)) {
      boot(trigger);
      assert(false);
    }
    unsigned interrupted = cut;
    cut                  = 0;
    int rc               = boot(0);
    if (rc == OTA_RESIDENT_RESET) {
      rc = boot(0);
    }
    assert(rc == OTA_RESIDENT_READY && ota_resident_has_s140());
    assert(!memcmp(flash, original, SDPACK_UPPER));
    cut = interrupted;
  }
  cut = 0;
}
enum {
  low       = GP37_LOW_RAM_PAGES * PAGE,
  packed_size = SDPACK_SIZE + MOTA_HYBRID_ARENA_SIZE + GP37_PACK_FREE_PAGES * PAGE + low,
  removed_size = SDPACK_SIZE + MOTA_HYBRID_ARENA_SIZE + RESIDENT_SD_SIZE + low
};
static unsigned base_size = packed_size;
static unsigned stage(uint8_t *input, unsigned total, bool packed) {
  app_size = MOTA_RESIDENT_APP_SIZE;
  if (total <= PAGE) {
    memcpy(flash, packed ? loaned : original, sizeof flash);
    const unsigned start = MOTA_NRF52_APP_END - PAGE;
    memcpy(flash + start, input, total);
    memcpy(flash + start + offsetof(mota_fixed_header_t, approval), "APRV", 4);
    result = GPREGRET2_OTA_STAGE_EXPANDED;
    assert(boot(GPREGRET_OTA_APPLY) == OTA_RESIDENT_READY && !writes);
    return 0;
  }
  assert(packed);
  memcpy(flash, loaned, sizeof flash);
  // Mirror the receiver's page-rounded flash prefix. The final frame can
  // cross any of the retained, workspace, low RAM, pre-app or FS boundaries.
  unsigned prefix = PAGE;
  if (total > sizeof retained + PAGE) {
    prefix = (total - sizeof retained + PAGE - 1) & ~(PAGE - 1);
    if (prefix > SDPACK_SIZE - 2 * PAGE) {
      prefix = SDPACK_SIZE - 2 * PAGE;
    }
  }
  const unsigned start = MOTA_NRF52_APP_END - prefix;
  memcpy(flash + start, input, prefix);
  const unsigned approval = offsetof(mota_fixed_header_t, approval);
  memcpy(flash + start + approval, "APRV", 4);
  memset(input + approval, 0, 4);
  memcpy(retained, input + prefix, sizeof retained);
  const unsigned work = prefix + sizeof retained;
  unsigned       pages = 0;
  if (total > work) {
    memcpy(flash + SDPACK_UPPER, input + work, 2 * PAGE);
    if (total > work + 2 * PAGE) {
      pages = (total - work - 2 * PAGE + PAGE - 1) / PAGE;
      unsigned available = base_size == packed_size ? GP37_PACK_SPILL_PAGES : MOTA_PREAPP_PAGES + GP37_LOW_RAM_PAGES;
      if (pages > available) {
        pages = available;
      }
      memcpy(sdpack_block, input + work + 2 * PAGE, low);
      memcpy(flash + RESIDENT_START, input + work + 2 * PAGE + low, (available - GP37_LOW_RAM_PAGES) * PAGE);
    }
  }
  unsigned fs = total > base_size ? total - base_size : 0;
  memcpy(flash + MOTA_NRF52_APP_END + PAGE, input + base_size, fs);
  sha256_ctx_t ctx;
  uint8_t      hash[32];
  sha256_init(&ctx);
  sha256_update(&ctx, input, total);
  sha256_final(&ctx, hash);
  mota_hybrid_handoff_encode(&handoff, total, start, prefix, total - prefix, hash);
  handoff.reserved  = (pages << 8) | ((1u << ((fs + PAGE - 1) / PAGE + 1)) - 2);
  handoff.crc32     = mota_hybrid_handoff_crc32((uint8_t *)&handoff, offsetof(mota_hybrid_handoff_t, crc32));
  handoff.crc32_inv = ~handoff.crc32;
  result            = GPREGRET2_OTA_STAGE_HYBRID;
  assert(boot(GPREGRET_OTA_APPLY) == OTA_RESIDENT_READY && !writes);
  return fs;
}

#ifdef MOTA_STANDARD_PACK
static void reject(uint8_t *input, unsigned total, unsigned offset, unsigned mask, unsigned code) {
  // A fresh digest exercises loader validation independently of transport integrity.
  input[offset] ^= mask;
  stage(input, total, total > PAGE);
  assert(!ota_delta_check_and_apply() && valid && result == code);
  assert(!memcmp(flash + APP_BASE, original + APP_BASE, RESIDENT_APP_LIMIT));
  input[offset] ^= mask;
}

static void check_page_recovery(uint8_t *input, unsigned total) {
  app_size             = MOTA_RESIDENT_APP_SIZE;
  const unsigned start = MOTA_NRF52_APP_END - PAGE;
  // Missing approval, a different board and a bad trailer must all restore S140.
  const unsigned corrupt[] = {offsetof(mota_fixed_header_t, approval), offsetof(mota_fixed_header_t, target_id),
                              total - 1};
  for (unsigned i = 0; i < sizeof corrupt / sizeof corrupt[0]; ++i) {
    memcpy(flash, loaned, sizeof flash);
    memcpy(flash + start, input, total);
    memcpy(flash + start + offsetof(mota_fixed_header_t, approval), "APRV", 4);
    flash[start + corrupt[i]] ^= 1;
    result = GPREGRET2_OTA_STAGE_EXPANDED;
    assert(boot(GPREGRET_OTA_APPLY) == OTA_RESIDENT_RESET && !request);
    assert(!memcmp(flash, original, SDPACK_UPPER));
  }

  // A valid handoff still goes through the normal base check before app erase.
  input[offsetof(mota_fixed_header_t, base_hash)] ^= 1;
  stage(input, total, true);
  input[offsetof(mota_fixed_header_t, base_hash)] ^= 1;
  assert(!ota_delta_check_and_apply() && !request && valid && result == 0xB5);
  assert(boot(0) == OTA_RESIDENT_RESET);
  assert(!memcmp(flash, original, SDPACK_UPPER));
}
#endif

static void apply_staged(uint8_t *input, unsigned total, const uint8_t *expected, unsigned new_size, bool packed) {
  const mota_fixed_header_t *header = (const mota_fixed_header_t *)input;
  unsigned                   fs     = stage(input, total, packed);
#ifdef MOTA_GP37_RETAIN_LOW_RAM
  // Losing a retained byte must reject the staged file before app erase.
  if (total > PAGE) {
    uint8_t *byte = total >= base_size ? sdpack_block + low - 1 : retained;
    *byte ^= 1;
    assert(!ota_delta_check_and_apply() && valid && !writes);
    assert(!memcmp(flash + APP_BASE, original + APP_BASE, RESIDENT_APP_LIMIT));
    stage(input, total, packed);
  }
#endif
  patching = true;
  assert(ota_delta_check_and_apply() && valid && !request && result == 0xB8);
  patching = false;
#ifdef MOTA_STANDARD_PACK
  if (base_size == removed_size) {
    assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_FULL_ACTIVE);
    assert(!ota_resident_ble_allowed(true) && !memcmp(flash + APP_BASE, expected, new_size));
    assert(fs && !memcmp(flash + MOTA_NRF52_APP_END + PAGE, input + base_size, fs));
    printf("Applied %s codec %u delta (%u bytes, S140 removed), verified app and direct restart\n",
           header->flags & MFLAG_SIGNED ? "signed" : "unsigned", header->codec_id, total);
    return;
  }
#endif
  if (packed) {
    assert(boot(0) == OTA_RESIDENT_RESET);
  }
  assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_SD_ACTIVE);
  assert(!memcmp(flash, original, APP_BASE) && app_size == new_size && !memcmp(flash + APP_BASE, expected, new_size));
  assert(!memcmp(flash + MOTA_NRF52_APP_END + PAGE, input + base_size, fs));
  printf("Applied %s codec %u delta (%u bytes, S140 %s), verified app and S140\n",
         header->flags & MFLAG_SIGNED ? "signed" : "unsigned", header->codec_id, total, packed ? "packed" : "intact");
}

static void apply(const char *delta, const char *next) {
  static uint8_t input[removed_size + 6 * PAGE], expected[RESIDENT_APP_LIMIT];
  FILE          *f = fopen(delta, "rb");
  assert(f);
  unsigned total = fread(input, 1, sizeof input, f);
  assert(fgetc(f) == EOF && total >= MOTA_MIN_LEN && total <= sizeof input);
  fclose(f);
  f = fopen(next, "rb");
  assert(f);
  unsigned new_size = fread(expected, 1, sizeof expected, f);
  assert(new_size && fgetc(f) == EOF);
  fclose(f);
#ifdef MOTA_STANDARD_PACK
  const mota_fixed_header_t *header = (const mota_fixed_header_t *)input;
  assert(g_mota_bl_info.codec_mask & (1u << CODEC_INPLACE_UPKR));
  if (header->codec_id == CODEC_INPLACE_UPKR) {
    unsigned end = total - sizeof(TRAILER);
    unsigned pos = end - rd_u32(header->payload_size) + 1;
    for (unsigned i = 0; i < 5; ++i) {
      while (input[pos++] & 0x80u) {
        assert(pos < end);
      }
    }
    if (base_size == removed_size) reject(input, total, offsetof(mota_fixed_header_t, target_id), 1, 0xBD);
    reject(input, total, offsetof(mota_fixed_header_t, flags), MFLAG_FULL, 0xB3);
    reject(input, total, offsetof(mota_fixed_header_t, codec_id), 0x80, 0xB3);
    reject(input, total, pos + 3, 0x80, 0xB9); // excessive logical length
    pos += 4;
    reject(input, total, pos + 1, 0x80, 0xB9); // oversized frame
    while (pos + 2 + rd_u16(input + pos) < end) {
      pos += 2 + rd_u16(input + pos);
    }
    assert(pos + 2 + rd_u16(input + pos) == end);
    reject(input, total, pos, 1, 0xB9); // short or trailing final frame
  }
#endif
  apply_staged(input, total, expected, new_size, total > PAGE);
#ifdef MOTA_STANDARD_PACK
  if (total <= PAGE && header->codec_id == CODEC_INPLACE_UPKR) {
    check_page_recovery(input, total);
    apply_staged(input, total, expected, new_size, true);
  }
#endif
}

#ifdef MOTA_STANDARD_PACK
static void check_role(void) {
  if (resident_target == MOTA_PACK_TARGET) return;
  const uint32_t id = resident_target;
  unsigned n = app_size - ENDF_LEN;
  uint8_t *body = flash + APP_BASE;
  const int offsets[] = {-40, -36, -32, -15, 20};
  for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
    // Wrong recovery family, target, marker, layout flags or EndF.
    body[n + offsets[i]] ^= 1;
    uint8_t digest[32];
    sha256_region(APP_BASE, n, digest);
    memcpy(body + n + 8, digest, 8);
    assert(boot(GP37_FULL_REQUEST) == OTA_RESIDENT_READY && !writes && !ota_resident_dispatch());
    assert(boot(GP37_LOAN_REQUEST) == OTA_RESIDENT_READY && !writes && !ota_resident_dispatch());
    memcpy(flash, original, sizeof flash);
  }
  assert(boot(GP37_LOAN_REQUEST) == OTA_RESIDENT_READY && resident_target == id);
#ifdef MOTA_RECEIVER_ENCODER
  assert(ota_resident_dispatch() == GP37_ENCODE_ACTIVE && !writes);
#else
  assert(ota_resident_dispatch() == GP37_LOAN_ACTIVE && sdpack_valid(SDPACK_LOWER));
  assert(boot(0) == OTA_RESIDENT_RESET);
  assert(!memcmp(flash, original, SDPACK_UPPER));
#endif
  memcpy(flash, original, sizeof flash);
  assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_SD_ACTIVE);
}

static void check_removal_and_return(void) {
  request = GP37_FULL_REQUEST;
  reason  = 0;
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && ota_resident_has_s140());
  assert(boot(GP37_FULL_REQUEST) == OTA_RESIDENT_READY && !request);
  assert(ota_resident_dispatch() == GP37_FULL_ACTIVE && !ota_resident_ble_allowed(true));
  for (unsigned i = RESIDENT_START; i < APP_BASE; ++i) assert(flash[i] == 0xff);
  assert(!memcmp(flash, original, RESIDENT_START));
  assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_FULL_ACTIVE);
  // Reinstall tail first, vectors last. Every incomplete image must
  // continue through the MBR, even if the identification words are valid.
  for (unsigned i = APP_BASE; i > RESIDENT_START; i -= PAGE) {
    memcpy(flash + i - PAGE, original + i - PAGE, PAGE);
    assert(boot(0) == OTA_RESIDENT_READY);
    assert(ota_resident_ble_allowed(true) == (i == RESIDENT_START + PAGE));
  }
  assert(ota_resident_dispatch() == GP37_SD_ACTIVE);
}

static void check_full_loan(void) {
  // Older receivers do not implement reinstall and cannot grant a full loan.
  assert(boot(GP37_FULL_REQUEST) == OTA_RESIDENT_READY && !writes && ota_resident_has_s140());
  uint8_t *body = flash + APP_BASE;
  unsigned n = RESIDENT_APP_LIMIT - ENDF_LEN;
  memcpy(body + n - 32, "MCRFRM01", 8);
  uint8_t digest[32];
  sha256_region(APP_BASE, n, digest);
  memcpy(body + n + 8, digest, 8);
  check_removal_and_return();
  memcpy(flash, original, sizeof flash);
}
#endif

int main(int argc, char **argv) {
  const bool compress = argc == 6 && !strcmp(argv[5], "--compress");
#ifdef MOTA_STANDARD_PACK
  // Verify an actual Full or Reduced receiver, including the installed
  // length, body hash and role binding, without re-signing or padding it.
  if (argc == 5 && !strcmp(argv[3], "--application")) {
    app_size = strtoul(argv[4], NULL, 10);
    assert(app_size > ENDF_LEN && app_size <= RESIDENT_APP_LIMIT);
    memset(flash, 0xff, sizeof flash);
    load(argv[1], RESIDENT_START, RESIDENT_SD_SIZE);
    load(argv[2], APP_BASE, app_size);
    memcpy(original, flash, sizeof flash);
    assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_SD_ACTIVE);
    assert(resident_full_capable && resident_target != MOTA_PACK_TARGET);
    check_role();
    check_removal_and_return();
    assert(!memcmp(flash, original, APP_BASE + app_size));
    printf("Verified role %08X (%u bytes) with S140 compression, removal and return\n", resident_target, app_size);
    return 0;
  }
#endif
  assert(argc == 5 || compress);
  memset(flash, 0xff, sizeof flash);
  load(argv[1], RESIDENT_START, RESIDENT_SD_SIZE);
  load(argv[2], APP_BASE, MOTA_RESIDENT_APP_SIZE);
  memcpy(original, flash, sizeof flash);
  assert(boot(0) == OTA_RESIDENT_READY && !writes && ota_resident_dispatch() == GP37_SD_ACTIVE);
#ifdef MOTA_STANDARD_PACK
  #ifdef MOTA_RECEIVER_ENCODER
  // Only full removal can run here without a receiver-generated upper copy.
  assert(resident_full_capable && !compress);
  #endif
  if (resident_full_capable && !compress) {
    check_role();
    base_size = removed_size;
    assert(boot(GP37_FULL_REQUEST) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_FULL_ACTIVE);
    memcpy(loaned, flash, sizeof flash);
    apply(argv[3], argv[4]);
    return 0;
  }
  if (compress) {
    assert(resident_full_capable);
    check_role();
  } else {
    check_full_loan();
  }
  // A different board or an older GP37 pair must stay on the normal SD path.
  flash[APP_BASE + RESIDENT_APP_LIMIT - ENDF_LEN + 20u] ^= 0x30;
  assert(boot(GP37_LOAN_REQUEST) == OTA_RESIDENT_READY && !writes && !ota_resident_dispatch());
  memcpy(flash, original, sizeof flash);
#endif
  flash[APP_BASE + 64] ^= 1;
  assert(boot(GP37_LOAN_REQUEST) == OTA_RESIDENT_READY && !writes && !ota_resident_dispatch());
  memcpy(flash, original, sizeof flash);
  assert(boot(GP37_LOAN_REQUEST) == OTA_RESIDENT_READY && !request);
  assert(ota_resident_dispatch() == GP37_LOAN_ACTIVE && sdpack_valid(SDPACK_LOWER));
#ifdef MOTA_STANDARD_PACK
  // Even a complete upper copy is needed for recovery while S140 is on loan.
  assert(sdpack_valid(SDPACK_UPPER) && !ota_resident_pack_disposable(RESIDENT_APP_LIMIT));
#endif
  unsigned pack = writes;
  memset(flash + SDPACK_UPPER, 0x5a, SDPACK_SIZE);
  memset(flash + RESIDENT_START, 0x55, SDPACK_LOWER - RESIDENT_START);
  memcpy(loaned, flash, sizeof flash);
  result = GPREGRET2_OTA_STAGE_HYBRID;
  assert(boot(GPREGRET_OTA_APPLY) == OTA_RESIDENT_READY && !writes && !ota_resident_dispatch());
  assert(boot(0) == OTA_RESIDENT_RESET && !request);
  unsigned restore = writes;
  assert(!memcmp(flash, original, SDPACK_UPPER));
  assert(boot(0) == OTA_RESIDENT_READY && ota_resident_dispatch() == GP37_SD_ACTIVE);
#ifdef MOTA_STANDARD_PACK
  assert(ota_resident_pack_disposable(RESIDENT_APP_LIMIT));
  assert(!ota_resident_pack_disposable(0));
  assert(!ota_resident_pack_disposable(RESIDENT_APP_LIMIT + 1));
  // Checking only the ten pages to be borrowed would miss these mutations.
  flash[SDPACK_UPPER] ^= 1;
  assert(!ota_resident_pack_disposable(RESIDENT_APP_LIMIT));
  flash[SDPACK_UPPER] ^= 1;
  flash[MOTA_NRF52_APP_END - 1] ^= 1;
  assert(!ota_resident_pack_disposable(RESIDENT_APP_LIMIT));
  flash[MOTA_NRF52_APP_END - 1] ^= 1;
  assert(!writes);
#endif
  memcpy(flash, loaned, sizeof flash);
  flash[APP_BASE] ^= 1;
  assert(boot(0) == OTA_RESIDENT_RESET && request == DFU_MAGIC_OTA_RESET);
  assert(boot(request) == OTA_RESIDENT_READY && ota_resident_ble_allowed(true));
  // A failed delta with invalid vectors restores the stack even if the
  // apply request survived. Explicit UF2 and serial recovery take priority.
  const unsigned triggers[] = {GPREGRET_OTA_APPLY, 0x57u, 0x4eu};
  for (unsigned i = 0; i < sizeof triggers / sizeof triggers[0]; ++i) {
    memcpy(flash, loaned, sizeof flash);
    memset(flash + APP_BASE, 0xff, 8);
    result = GPREGRET2_OTA_STAGE_HYBRID;
    assert(boot(triggers[i]) == OTA_RESIDENT_RESET);
    assert(request == (i == 0 ? DFU_MAGIC_OTA_RESET : triggers[i]));
    assert(!memcmp(flash, original, APP_BASE));
    assert(boot(request) == OTA_RESIDENT_READY && ota_resident_has_s140());
    assert(ota_resident_ble_allowed(request == DFU_MAGIC_OTA_RESET) == (i == 0));
  }
  // A stale apply without a staging marker must not skip restore.
  memcpy(flash, loaned, sizeof flash);
  result = 0;
  assert(boot(GPREGRET_OTA_APPLY) == OTA_RESIDENT_RESET && !request);
  assert(!memcmp(flash, original, SDPACK_UPPER));
  memcpy(flash, loaned, sizeof flash);
  flash[SDPACK_LOWER + 64] ^= 1;
#ifdef MOTA_STANDARD_PACK
  if (compress) {
    // Both copies are gone. Only a verified removal-capable receiver can
    // still accept a return package. It must never start BLE in this state.
    assert(boot(0) == OTA_RESIDENT_READY && !writes && !ota_resident_ble_allowed(true));
    assert(ota_resident_dispatch() == GP37_FULL_ACTIVE && !ota_resident_has_s140());
    flash[APP_BASE + 64] ^= 1;
  }
#endif
  assert(boot(0) == OTA_RESIDENT_RECOVER && !writes && !ota_resident_ble_allowed(true));
  all_cuts(original, GP37_LOAN_REQUEST, pack);
  all_cuts(loaned, 0, restore);
  apply(argv[3], argv[4]);
  printf("S140 local pack: %u compression and %u restore power cuts passed\n", pack, restore);
}
