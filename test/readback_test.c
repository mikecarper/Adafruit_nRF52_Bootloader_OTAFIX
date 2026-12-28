// Regression test for the -flto flash-readback aliasing miscompile in the in-place apply.
// ----------------------------------------------------------------------------------------------------
// THE BUG (HW-confirmed, RAK4631): in-place delta apply READS BACK flash it just WROTE (the output
// overlaps the input). The write goes through nrfx_nvmc_words_write(addr,...); the readback goes through
// fl_read -> memcpy(dst, (const void*)(uintptr_t)addr, n). Those touch the same flash via two DIFFERENT
// pointer provenances, so whole-program -flto alias analysis concludes they can't alias and caches /
// reorders a STALE (pre-write) read. The post-apply sha256 then hashes pre-decode bytes -> mismatch ->
// apply silently refused -> the old firmware boots unchanged. (-fno-strict-aliasing does NOT help: this
// is pointer provenance, not type-based aliasing.) The fix: fl_read reads through a `volatile` pointer.
//
// WHY THIS NEEDS A SPECIAL TEST: a plain host run cannot reproduce the miscompile - here otah_read and
// otah_write_words both touch the SAME C array (FLASH[]), an obvious alias the compiler will never get
// wrong, with or without -flto. So we cover the apply path six ways:
//   [1] POSITIVE  coherent readback  -> apply succeeds, commits, and matches the expected image.
//   [2] RESULT    a normal post-apply boot preserves the retained B8 result for the application.
//   [3] NEGATIVE  inject the exact failure mode (workspace reads return STALE bytes) -> assert the apply
//                 FAILS SAFE: the bank remains invalid and it returns false (never boots corrupt data).
//   [4] BOUNDS    malformed detools address/size/header inputs are rejected before touching app flash.
//   [5] HANDOFF   expanded/legacy GPREGRET2 selection applies only the matching bottom-aligned package.
//   [6] GUARD     assert the device fl_read reads through `volatile` - the one check that catches a
//                 "someone reverted the fix" regression, which [1]/[3] cannot on the host.
//
// Build/run: see test/Makefile (`make check`). Uses the committed vectors in test/vectors/ by default.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "ota_layout.h"
#include "ota_hybrid_handoff.h"
#if defined(MOTA_SD_CARD)
// Internal/retained-RAM apply must never acquire the optional SD peripheral.
void otah_sd_auth_read(void *dst, uint32_t len) { (void)dst; (void)len; abort(); }
void otah_sd_auth_consume(void) { abort(); }
bool ota_sd_init(void) { abort(); }
void ota_sd_deinit(void) { abort(); }
bool ota_sd_read_bytes(uint32_t sector, uint32_t offset, void *dst, uint32_t len) {
    (void)sector; (void)offset; (void)dst; (void)len; abort();
}
#endif

// ----- simulated flash + a pre-apply SNAPSHOT used to model the LTO stale read -----
#if defined(MOTA_RESIDENT_BRIDGE)
  #define FLASH_LEN 0x100000u  // Includes the resident journal at 0xFF080.
static unsigned flash_mutations;
#elif defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  #define FLASH_LEN (MOTA_NRF52_APP_END + 7u * MOTA_NRF52_FLASH_PAGE)
#else
  #define FLASH_LEN MOTA_NRF52_APP_END
#endif
static uint8_t  FLASH[FLASH_LEN];
static uint8_t  SNAPSHOT[FLASH_LEN];     // pre-apply copy; served for workspace reads in stale mode
static int      g_stale = 0;             // 1 => a workspace read returns the snapshot (THE LTO BUG)
static uint32_t g_ws_lo, g_ws_hi;        // workspace = [APP_BASE, mota_addr); the stale-read window
static uint32_t g_gpregret, g_gpregret2;
static uint16_t g_bank0, g_crc; static uint32_t g_size; static int g_committed;
static int g_settings_writes, g_app_write_while_valid, g_app_write_past_source;
static uint32_t g_fault_write_address = UINT32_MAX, g_fault_erase_address = UINT32_MAX;
static int g_fault_writes_remaining, g_fault_erases_remaining;
static int g_fault_write_attempts, g_fault_erase_attempts;
#if defined(MOTA_QSPI_FLASH)
static int g_unexpected_qspi_calls;
bool ota_qspi_init(void) { g_unexpected_qspi_calls++; return false; }
void ota_qspi_deinit(void) { g_unexpected_qspi_calls++; }
uint32_t ota_qspi_capacity(void) { g_unexpected_qspi_calls++; return 0; }
bool ota_qspi_read(uint32_t offset, void *dst, uint32_t len) {
    (void)offset; (void)dst; (void)len;
    g_unexpected_qspi_calls++;
    return false;
}
bool ota_qspi_write(uint32_t offset, const void *src, uint32_t len) {
    (void)offset; (void)src; (void)len;
    g_unexpected_qspi_calls++;
    return false;
}
#if defined(MOTA_RAK_AUTO_STORE)
void ota_qspi_set_rak_source(uint8_t stage_handoff) {
    (void)stage_handoff;
    g_unexpected_qspi_calls++;
}
#endif
#endif
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static uint8_t               HYBRID_RAM[MOTA_HYBRID_ARENA_SIZE];
static mota_hybrid_handoff_t HYBRID_HANDOFF;
static uint32_t              g_resetreas;
static int                   g_hybrid_consume_count;
static int                   g_hybrid_read_fails;
#endif

#if defined(MOTA_GP37_RETAIN_LOW_RAM)
static uint8_t low_ram[20u * 1024u];
#define TEST_LOW_RAM_PAGES 5u
#else
#define TEST_LOW_RAM_PAGES 0u
#endif

void otah_read(uint32_t a, void* d, uint32_t n) {
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
    if (a >= 0x20001000u) {
        unsigned off = a - 0x20001000u;
        if (off >= sizeof(low_ram) || n > sizeof(low_ram) - off) abort();
        memcpy(d, low_ram + off, n);
        return;
    }
#endif
    memcpy(d, FLASH + a, n);
    if (g_stale) {
        // Overlay the pre-apply snapshot over any part of this read that falls in the workspace - i.e.
        // model "the compiler served a cached read from before the write" for exactly the bytes the
        // in-place decode writes and reads back. Reads outside the workspace (the .mota payload, the
        // running body before any write) are unaffected, just like the real miscompile.
        uint32_t os = a > g_ws_lo ? a : g_ws_lo;
        uint32_t oe = (a + n) < g_ws_hi ? (a + n) : g_ws_hi;
        if (os < oe) memcpy((uint8_t*)d + (os - a), SNAPSHOT + os, oe - os);
    }
}
void     otah_erase(uint32_t page) {
#if defined(MOTA_RESIDENT_BRIDGE)
    ++flash_mutations;
#endif
    if (page >= g_ws_lo && page < g_ws_hi && g_bank0 != 0xFF) g_app_write_while_valid++;
    if (page >= g_ws_hi && g_bank0 == 0xFF) g_app_write_past_source++;
    memset(FLASH + page, 0xFF, MOTA_NRF52_FLASH_PAGE);
    if (page == g_fault_erase_address) {
        g_fault_erase_attempts++;
        if (g_fault_erases_remaining != 0) {
            FLASH[page] = 0;
            if (g_fault_erases_remaining > 0) g_fault_erases_remaining--;
        }
    }
}
void     otah_write_words(uint32_t a, const uint32_t* s, uint32_t nw) {
#if defined(MOTA_RESIDENT_BRIDGE)
    ++flash_mutations;
#endif
    if (a >= g_ws_lo && a < g_ws_hi && g_bank0 != 0xFF) g_app_write_while_valid++;
    if (a >= g_ws_hi && g_bank0 == 0xFF) g_app_write_past_source++;
    uint32_t* dst = (uint32_t*)(FLASH + a);
    for (uint32_t i = 0; i < nw; i++) dst[i] &= s[i];      // NOR: write only clears bits (target pre-erased)
    if (a == g_fault_write_address) {
        g_fault_write_attempts++;
        if (g_fault_writes_remaining != 0) {
            FLASH[a] ^= 1u;
            if (g_fault_writes_remaining > 0) g_fault_writes_remaining--;
        }
    }
}
uint32_t otah_gpregret_get(void)                           { return g_gpregret; }
void     otah_gpregret_set(uint32_t v)                     { g_gpregret = v; }
uint32_t otah_gpregret2_get(void)                          { return g_gpregret2; }
void     otah_gpregret2_set(uint32_t v)                    { g_gpregret2 = v; }
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
uint32_t otah_resetreas_get(void)                          { return g_resetreas; }
void otah_hybrid_handoff_read(void *dst, uint32_t len)     { memcpy(dst, &HYBRID_HANDOFF, len); }
void otah_hybrid_handoff_consume(void) {
    memset(&HYBRID_HANDOFF, 0, sizeof(HYBRID_HANDOFF));
    g_hybrid_consume_count++;
}
int otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) {
    if (g_hybrid_read_fails || offset > sizeof(HYBRID_RAM) || len > sizeof(HYBRID_RAM) - offset) return 0;
    memcpy(dst, HYBRID_RAM + offset, len);
    return 1;
}
#endif
uint16_t otah_crc16(uint32_t a, uint32_t len)              { (void)a; (void)len; return 0x1234; }
bool otah_settings_commit(uint16_t b, uint16_t c, uint32_t s) {
    g_bank0 = b; g_crc = c; g_size = s; g_committed = (b == 0x01); g_settings_writes++;
    return true;
}
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
int otah_crc_bound_app_size(uint32_t *size) {
    *size = g_size;
    return g_bank0 == 0x01u && g_crc != 0u;
}
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
const uint8_t *otah_flash_pointer(uint32_t address, uint32_t len) {
    return (uint64_t)address + len <= FLASH_LEN ? FLASH + address : NULL;
}
int otah_mbr_copy_bl(uint32_t source, uint32_t word_count) {
    (void)source; (void)word_count; return 0;
}
#endif

#include "ota_delta.c"   // unit under test (its static page-cache g_cache_page/g_cache_dirty are visible here)

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
int otah_installed_boot_info(bootloader_image_info_t *info) {
    info->boot_version = 0x0204010Cu;
    info->softdevice_family = 140u;
    info->softdevice_fwid = 0x00B6u;
    info->app_base = MOTA_NRF52_APP_BASE;
    info->layout_abi = BOOTLOADER_UPDATE_LAYOUT_ABI;
    return 1;
}
uint16_t otah_runtime_softdevice_fwid(void) { return 0x00B6u; }
#endif

// ----- vector loading + flash layout (mirrors apply_sim.c) -----
static uint8_t *g_base, *g_mota, *g_expect;
static long     g_base_n, g_mota_n, g_exp_n;
static uint32_t g_write_start;
static uint32_t g_stage_handoff = GPREGRET2_OTA_STAGE_LEGACY;

static long load(const char* path, uint8_t** out) {
    FILE* f = fopen(path, "rb"); if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    *out = malloc(n); if (fread(*out, 1, n, f) != (size_t)n) { fprintf(stderr, "read %s\n", path); exit(2); }
    fclose(f); return n;
}

static void stage_flash(void) {
    memset(FLASH, 0xFF, FLASH_LEN);
    memcpy(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n);          // running image at APP_BASE
    memcpy(FLASH + g_write_start, g_mota, g_mota_n);                // staged .mota bottom-aligned
    static const uint8_t APRV4[4] = {'A','P','R','V'};
    memcpy(FLASH + g_write_start + 8 + 193, APRV4, 4);             // approval @ manifest offset 193 (APRV)
    g_gpregret = GPREGRET_OTA_APPLY;
    g_gpregret2 = g_stage_handoff;
    // Model the vulnerable/common UF2 state: valid application with CRC checking disabled.
    g_committed = 1; g_bank0 = 0x01; g_crc = 0; g_size = (uint32_t)g_base_n;
    g_settings_writes = 0; g_app_write_while_valid = 0; g_app_write_past_source = 0;
    g_fault_write_attempts = 0; g_fault_erase_attempts = 0;
    g_cache_page = 0; g_cache_dirty = 0;                           // reset ota_delta.c's static page cache
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
    memset(HYBRID_RAM, 0, sizeof(HYBRID_RAM));
    memset(&HYBRID_HANDOFF, 0, sizeof(HYBRID_HANDOFF));
    memset(&g_hybrid, 0, sizeof(g_hybrid));
    g_resetreas = MOTA_RESETREAS_SOFTWARE;
    g_hybrid_consume_count = 0;
    g_hybrid_read_fails = 0;
#endif
}

// Run the REAL entry point once. Returns its bool; fills committed + matches(expected) for the caller.
static bool run_case(int stale, int* committed, int* matches) {
    stage_flash();
    memcpy(SNAPSHOT, FLASH, FLASH_LEN);                            // freeze the pre-apply image
    g_ws_lo = MOTA_NRF52_APP_BASE;
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
    g_ws_hi = g_write_start;                                       // shared-slot workspace ends at source
#else
    g_ws_hi = g_write_start;                                       // workspace = [APP_BASE, mota_addr)
#endif
    g_stale = stale;
    bool applied = ota_delta_check_and_apply();
    g_stale = 0;
    *committed = g_committed;
    *matches   = (g_exp_n > 0) && (memcmp(FLASH + MOTA_NRF52_APP_BASE, g_expect, g_exp_n) == 0);
    return applied;
}

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_RAK_AUTO_STORE)
// Inflate the approved vector to at least payload_size without changing its detools stream: the decoder
// accepts trailing padding, while the larger payload moves the bottom-aligned
// container lower in the shared ED000 window. Merkle/signature verification belongs to the
// approving application; this harness exercises the bootloader after APRV.
static uint8_t *make_large_internal_mota(const uint8_t *source, size_t source_len,
                                         uint32_t payload_size, long *output_len,
                                         uint32_t *payload_offset) {
    const uint32_t fixed_len = 8u + MOTA_MFL;
    if (source_len < fixed_len + sizeof(TRAILER)) return NULL;
    const uint32_t old_payload_size = rd_u32(source + 23u);
    const uint8_t block_size_log2 = source[27u];
    const uint32_t block_size = 1u << block_size_log2;
    const uint32_t old_blocks = (old_payload_size + block_size - 1u) / block_size;
    const uint32_t old_payload_offset = fixed_len + old_blocks * 4u;
    if ((uint64_t)old_payload_offset + old_payload_size + sizeof(TRAILER) != source_len) return NULL;
    // Real qualification deltas can already exceed the small regression fixture's
    // requested floor. Keep their complete stream instead of treating them as malformed.
    if (old_payload_size > payload_size) payload_size = old_payload_size;

    const uint32_t blocks = (payload_size + block_size - 1u) / block_size;
    const uint32_t new_payload_offset = fixed_len + blocks * 4u;
    const uint32_t total = new_payload_offset + payload_size + sizeof(TRAILER);
    uint8_t *mota = calloc(1, total);
    if (!mota) return NULL;
    memcpy(mota, source, fixed_len);
    mota[4] = (uint8_t)total; mota[5] = (uint8_t)(total >> 8);
    mota[6] = (uint8_t)(total >> 16); mota[7] = (uint8_t)(total >> 24);
    mota[23] = (uint8_t)payload_size; mota[24] = (uint8_t)(payload_size >> 8);
    mota[25] = (uint8_t)(payload_size >> 16); mota[26] = (uint8_t)(payload_size >> 24);
    memcpy(mota + new_payload_offset, source + old_payload_offset, old_payload_size);
#if defined(MOTA_PREAPP_PAGES)
    // Nonuniform trailing bytes make any page reordering visible to SHA-256.
    for (uint32_t i = old_payload_size; i < payload_size; ++i) {
        mota[new_payload_offset + i] = (uint8_t)(i ^ (i >> 8) ^ (i >> 16));
    }
#endif
    memcpy(mota + total - sizeof(TRAILER), TRAILER, sizeof(TRAILER));
    *output_len = (long)total;
    *payload_offset = new_payload_offset;
    return mota;
}

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
static void hybrid_container_hash(const uint8_t *mota, uint32_t total,
                                  uint8_t out[32]) {
  static const uint8_t zero_approval[4];
  sha256_ctx_t ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, mota, offsetof(mota_fixed_header_t, approval));
  sha256_update(&ctx, zero_approval, sizeof(zero_approval));
  sha256_update(&ctx, mota + offsetof(mota_fixed_header_t, approval) + 4u,
                total - offsetof(mota_fixed_header_t, approval) - 4u);
  sha256_final(&ctx, out);
}

static uint32_t hybrid_flash_len_for_total(uint32_t total) {
  uint32_t flash_len = MOTA_NRF52_FLASH_PAGE;
  if (total > MOTA_HYBRID_ARENA_SIZE + MOTA_NRF52_FLASH_PAGE) {
    flash_len = (total - MOTA_HYBRID_ARENA_SIZE +
                 MOTA_NRF52_FLASH_PAGE - 1u) &
                ~(MOTA_NRF52_FLASH_PAGE - 1u);
  }
  return flash_len;
}

#if defined(MOTA_GP37)
#define TEST_PREAPP_PAGES 37u
#define TEST_PREAPP_START 0x01000u
#define TEST_PREAPP_MARKER "MOTAGP37"
#elif defined(MOTA_RESIDENT_BRIDGE)
#define TEST_PREAPP_PAGES 24u
#define TEST_PREAPP_START 0x0E000u
#define TEST_PREAPP_MARKER "MOTAGP24"
#elif defined(MOTA_PREAPP_PAGES)
#define TEST_PREAPP_PAGES 16u
#define TEST_PREAPP_START 0x16000u
#define TEST_PREAPP_MARKER "MOTAGP16"
#else
#define TEST_PREAPP_PAGES 0u
#endif

#if defined(MOTA_GP37)
#define TEST_FS_PAGES 6u
#else
#define TEST_FS_PAGES 3u
#endif

static void stage_hybrid(const uint8_t *mota, uint32_t total,
                         uint32_t flash_len) {
  if (flash_len < MOTA_NRF52_FLASH_PAGE ||
      (flash_len & (MOTA_NRF52_FLASH_PAGE - 1u)) != 0u ||
      total <= flash_len || total - flash_len > sizeof(HYBRID_RAM) + (TEST_PREAPP_PAGES + TEST_LOW_RAM_PAGES + 2u + TEST_FS_PAGES) * MOTA_NRF52_FLASH_PAGE) {
    fprintf(stderr, "invalid hybrid test geometry\n");
    exit(2);
  }
  g_write_start = MOTA_NRF52_STAGE_CEILING_EXPANDED - flash_len;
  memset(FLASH, 0xFF, FLASH_LEN);
  memcpy(FLASH + MOTA_NRF52_APP_BASE, g_base, (size_t)g_base_n);
  memcpy(FLASH + g_write_start, mota, flash_len);
  memset(HYBRID_RAM, 0, sizeof(HYBRID_RAM));
  uint32_t suffix = total - flash_len;
  uint32_t retained = suffix > sizeof(HYBRID_RAM) ? sizeof(HYBRID_RAM) : suffix;
  memcpy(HYBRID_RAM, mota + flash_len, retained);
  unsigned mask = 0;
  if (suffix > retained) {
    const uint8_t *tail = mota + flash_len + retained;
    const unsigned page = MOTA_NRF52_FLASH_PAGE;
    unsigned left = suffix - retained;
    unsigned n = left < 2 * page ? left : 2 * page;
    memcpy(FLASH + g_write_start - 2 * page, tail, n);
    left -= n;
    tail += n;
#if defined(MOTA_PREAPP_PAGES)
    unsigned dedicated = TEST_PREAPP_PAGES;
    unsigned origin = TEST_PREAPP_START;
#if defined(MOTA_GP37_ZEPHYR)
    if (ota_resident_has_zephyr()) {
      dedicated = 24;
      origin = 0xE000u;
    }
#endif
#if defined(MOTA_RESIDENT_BRIDGE)
    if (ota_resident_has_s140()) {
      dedicated = 0;
      memcpy(FLASH + 0x3004u, &(uint32_t){0x51B1E5DBu}, 4);
      memcpy(FLASH + 0x3008u, &(uint32_t){0x26000u}, 4);
    }
#endif
    for (unsigned i = 0; i < dedicated && left; ++i) {
      n = left < page ? left : page;
      memcpy(FLASH + origin + i * page, tail, n);
      mask += 0x100u;
      left -= n;
      tail += n;
    }
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
    if (dedicated && left) {
      n = left < sizeof(low_ram) ? left : sizeof(low_ram);
      memcpy(low_ram, tail, n);
      mask += ((n + page - 1u) / page) << 8;
      left -= n;
      tail += n;
    }
#endif
#endif
    const unsigned stride = left > 3 * page ? 1u : 2u;
    for (unsigned i = stride; left; i += stride) {
      if (i > 6) abort();
      n = left < page ? left : page;
      memcpy(FLASH + MOTA_NRF52_APP_END + i * page, tail, n);
      mask |= 1u << i;
      left -= n;
      tail += n;
    }
  }
  static const uint8_t APRV4[4] = {'A','P','R','V'};
  memcpy(FLASH + g_write_start + offsetof(mota_fixed_header_t, approval),
         APRV4, sizeof(APRV4));

  uint8_t digest[32];
  hybrid_container_hash(mota, total, digest);
  mota_hybrid_handoff_encode(&HYBRID_HANDOFF, total, g_write_start,
                             flash_len, total - flash_len, digest);
  if (suffix > retained) {
    HYBRID_HANDOFF.reserved = mask;
    HYBRID_HANDOFF.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&HYBRID_HANDOFF,
                                                      offsetof(mota_hybrid_handoff_t, crc32));
    HYBRID_HANDOFF.crc32_inv = ~HYBRID_HANDOFF.crc32;
  }
  memset(&g_hybrid, 0, sizeof(g_hybrid));
  g_gpregret = GPREGRET_OTA_APPLY;
  g_gpregret2 = GPREGRET2_OTA_STAGE_HYBRID;
  g_resetreas = MOTA_RESETREAS_SOFTWARE;
  g_hybrid_consume_count = 0;
  g_hybrid_read_fails = 0;
  g_committed = 1; g_bank0 = 0x01; g_crc = 0; g_size = (uint32_t)g_base_n;
  g_settings_writes = 0; g_app_write_while_valid = 0; g_app_write_past_source = 0;
  g_cache_page = 0; g_cache_dirty = 0;
  g_ws_lo = MOTA_NRF52_APP_BASE;
  g_ws_hi = g_write_start;
  g_stale = 0;
  memcpy(SNAPSHOT, FLASH, FLASH_LEN);
}

static bool run_hybrid_case(const uint8_t *mota, uint32_t total,
                            int *committed, int *matches) {
  stage_hybrid(mota, total, hybrid_flash_len_for_total(total));
  const bool applied = ota_delta_check_and_apply();
  *committed = g_committed;
  *matches = (g_exp_n > 0) &&
             memcmp(FLASH + MOTA_NRF52_APP_BASE, g_expect,
                    (size_t)g_exp_n) == 0;
  return applied;
}
#endif
#endif

#if defined(MOTA_RESIDENT_BRIDGE)
// Model the approved delta and both resident transitions on the same NOR.
// Update the manifest before creating the handoff to exercise the pin gate
// even when the incoming container digest and transfer geometry are valid.
static bool resident_delta_sequence(const uint8_t *sd, const uint8_t *zephyr,
                                    uint32_t prefix, bool start_sd) {
    resident_is_sd = start_sd;
    bool const start_zephyr = !start_sd && zephyr;
#if defined(MOTA_GP37_ZEPHYR)
    resident_is_zephyr = start_zephyr;
#endif
    unsigned last = 3;
#if defined(MOTA_GP37)
    if (prefix) last = start_zephyr && g_mota_n - prefix > MOTA_HYBRID_ARENA_SIZE + 2u * PAGE ? 6 : 5;
#endif
    for (unsigned fault = 1; fault <= last; ++fault) {
        uint8_t saved[64];
        memcpy(saved, g_mota, sizeof(saved));
        if (fault == 1) g_mota[63] ^= 1; // Last byte of the full app hash.
        if (fault == 2) { // Wrong size with the second app digest.
            uint32_t wrong_size = (uint32_t)g_base_n + (g_base_n == g_exp_n);
            for (unsigned i = 0; i < 4; ++i) g_mota[19 + i] = (uint8_t)(wrong_size >> (8 * i));
        }
        if (prefix) stage_hybrid(g_mota, (uint32_t)g_mota_n, prefix);
        else stage_flash();
        memcpy(g_mota, saved, sizeof(saved));
        if (start_sd) memcpy(FLASH + 0x1000, sd + 797, 151552);
        if (start_zephyr) memcpy(FLASH + 0x1000, zephyr + 413, 53248);
#if defined(MOTA_GP37_ZEPHYR)
        if (fault == 5 && last == 6) {
            // Damaged Zephyr changes the inferred origin. Even when the
            // same page count fits, reject the altered source digest.
            FLASH[0x2000] ^= 1;
            flash_mutations = 0;
            if (ota_resident_boot() != OTA_RESIDENT_READY || ota_resident_has_zephyr() ||
                ota_delta_check_and_apply() || (g_gpregret2 != 0xBA && g_gpregret2 != 0xBE) ||
                flash_mutations || g_settings_writes || !g_committed) return false;
            resident_is_zephyr = true;
            continue;
        }
#endif
        if (ota_resident_boot() != OTA_RESIDENT_READY || ota_resident_has_s140() != start_sd) return false;
#if defined(MOTA_GP37_ZEPHYR)
        if (ota_resident_has_zephyr() != start_zephyr) return false;
#endif
        if (fault == last) break;
        unsigned rejection = 0xBD;
#if defined(MOTA_GP37)
        if (fault == 3) {
            // Incorrect low-page count even with a consistent handoff CRC.
            HYBRID_HANDOFF.reserved ^= 0x100u;
            HYBRID_HANDOFF.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&HYBRID_HANDOFF,
                                                          offsetof(mota_hybrid_handoff_t, crc32));
            HYBRID_HANDOFF.crc32_inv = ~HYBRID_HANDOFF.crc32;
            rejection = 0xBE;
        } else if (fault == 4) {
            // Corruption in the final low page must be included in the hash.
            unsigned pages = HYBRID_HANDOFF.reserved >> 8;
            unsigned origin = start_zephyr ? 0xE000u : TEST_PREAPP_START;
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
            unsigned physical = start_zephyr ? 24u : 37u;
            if (pages > physical) low_ram[(pages - physical - 1u) * PAGE] ^= 1;
            else
#endif
            if (pages) FLASH[origin + (pages - 1u) * PAGE] ^= 1;
            else HYBRID_RAM[0] ^= 1;
            rejection = 0xBA;
        }
#endif
        flash_mutations = 0;
        if (ota_delta_check_and_apply() || g_gpregret2 != rejection || flash_mutations ||
            g_settings_writes || !g_committed) return false;
    }
    printf("[%s] %s delta source=0x%X flash=%u suffix=%u map=0x%04X\n", TEST_PREAPP_MARKER,
           start_sd ? "S140" : start_zephyr ? "Zephyr" : "low pages", g_write_start, prefix ? prefix : (unsigned)g_mota_n,
           HYBRID_HANDOFF.ram_len, HYBRID_HANDOFF.reserved);
    g_ws_lo = APP_BASE;
    g_ws_hi = g_write_start;
    memcpy(SNAPSHOT, FLASH, FLASH_LEN);
    if (!resident_app_valid() || !ota_delta_check_and_apply() || !g_committed ||
        g_size != g_exp_n || memcmp(FLASH + APP_BASE, g_expect, g_exp_n) || !resident_app_valid() ||
        memcmp(FLASH, SNAPSHOT, APP_BASE) ||
        memcmp(FLASH + MOTA_NRF52_APP_END, SNAPSHOT + MOTA_NRF52_APP_END, 7u * PAGE)) return false;

#if defined(MOTA_GP37)
    if (ota_resident_boot() != OTA_RESIDENT_READY || ota_resident_has_s140() != start_sd ||
        g_gpregret2 != 0xB8u) return false;
#if defined(MOTA_GP37_ZEPHYR)
    if (ota_resident_has_zephyr() != start_zephyr) return false;
#endif
    if (start_sd) return true;
    for (unsigned step = 0; step < 1; ++step) {
        bool to_sd = true;
#else
    for (unsigned step = 0; step < 2; ++step) {
        bool to_sd = start_sd == (step != 0);
#endif
        uint8_t *stage = FLASH + 0xDF000;
        if (to_sd) {
            memcpy(stage, sd, 797 + 53248);
            memcpy(FLASH + 0x0E000, sd + 797 + 53248, 98304);
            memcpy(stage + 797 + 53248, sd + 797 + 151552, 5);
        } else {
            memcpy(stage, zephyr, 53666);
        }
        memcpy(stage + 201, "APRV", 4);
        g_gpregret = RESIDENT_APPLY;
        if (ota_resident_boot() != OTA_RESIDENT_RESET || g_gpregret2 != RESIDENT_SUCCESS ||
            ota_resident_boot() != OTA_RESIDENT_READY || ota_resident_has_s140() != to_sd ||
            memcmp(FLASH + APP_BASE, g_expect, g_exp_n)) return false;
    }
    return true;
}

static bool resident_after_delta(const char *sd_path, const char *zephyr_path) {
    if (g_mota_n < 210 || g_mota_n > MOTA_NRF52_APP_END - APP_BASE ||
        g_base_n <= ENDF_LEN || g_base_n > RESIDENT_APP_LIMIT || g_exp_n > RESIDENT_APP_LIMIT) return false;
    uint32_t prefix = 0;
    if (g_write_start < APP_BASE + g_base_n) {
        // Keep the declared detools workspace intact, then use the longest
        // page-aligned internal prefix that still fits above it.
        unsigned power = g_mota[27];
        if (!power || power > 24) return false;
        uint32_t block = 1u << power;
        uint32_t payload = rd_u32(g_mota + 23);
        if (payload > g_mota_n) return false;
        uint32_t offset = sizeof(mota_fixed_header_t) + ((payload + block - 1u) / block) * 4u;
        uint32_t workspace;
        if (offset + 5 > g_mota_n || !dt_header_u32(g_mota + offset + 1, 4, &workspace) ||
            workspace < g_base_n || workspace > MOTA_NRF52_APP_END - APP_BASE - PAGE) return false;
        prefix = (MOTA_NRF52_APP_END - APP_BASE - workspace) & ~(PAGE - 1u);
        if (prefix > hybrid_flash_len_for_total(g_mota_n)) prefix = hybrid_flash_len_for_total(g_mota_n);
        if (g_mota_n - prefix > MOTA_HYBRID_ARENA_SIZE + (TEST_PREAPP_PAGES + TEST_LOW_RAM_PAGES + 2u + TEST_FS_PAGES) * PAGE ||
            (g_mota_n - prefix > MOTA_HYBRID_ARENA_SIZE &&
             APP_BASE + g_base_n + 2u * PAGE > MOTA_NRF52_APP_END - prefix)) return false;
    }
    uint8_t *sd, *zephyr;
    long sd_len = load(sd_path, &sd);
    zephyr = NULL;
    bool ok = sd_len == 152354;
#if defined(MOTA_HAS_ZEPHYR)
    ok = ok && load(zephyr_path, &zephyr) == 53666;
#endif
    if (ok && (!prefix || g_mota_n - prefix <= MOTA_HYBRID_ARENA_SIZE + (2u + TEST_FS_PAGES) * PAGE))
        ok = resident_delta_sequence(sd, zephyr, prefix, true);
    if (ok && zephyr && (!prefix || g_mota_n - prefix <= MOTA_HYBRID_ARENA_SIZE + (26u + TEST_LOW_RAM_PAGES + TEST_FS_PAGES) * PAGE))
        ok = resident_delta_sequence(sd, zephyr, prefix, false);
#if defined(MOTA_GP37)
    if (ok) ok = resident_delta_sequence(sd, NULL, prefix, false);
#endif
    free(sd);
    free(zephyr);
    return ok;
}
#endif

// [3] Source guard: the DEVICE fl_read (the on-hardware #else branch) must read flash through a
// `volatile` pointer, or -flto reintroduces the stale-readback bug this whole file exists to prevent.
// We can't catch a removed `volatile` behaviorally on the host, so we check the source directly.
static int guard_device_flread_is_volatile(void) {
    const char* cands[] = { "../src/ota_delta.c", "src/ota_delta.c", "ota_delta.c" };
    FILE* f = NULL; const char* used = NULL;
    for (size_t i = 0; i < sizeof cands / sizeof cands[0]; i++) { f = fopen(cands[i], "rb"); if (f) { used = cands[i]; break; } }
    if (!f) { printf("  WARN: ota_delta.c source not found; cannot verify the volatile guard\n"); return 1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* s = malloc(n + 1); if (fread(s, 1, n, f) != (size_t)n) { fclose(f); free(s); printf("  WARN: short read\n"); return 1; }
    s[n] = 0; fclose(f);
    // Locate the device (#else) abstraction block, then its fl_read, then require `volatile` in the body.
    char* dev = strstr(s, "#include \"nrf.h\"");
    char* fr  = dev ? strstr(dev, "fl_read(uint32_t a, void") : NULL;
    if (!dev || !fr) { printf("  WARN: device fl_read not located (source refactored?); update this guard\n"); free(s); return 1; }
    char* fe = strstr(fr, "fl_erase");           // bound the search to the fl_read body
    char saved = 0; if (fe) { saved = *fe; *fe = 0; }
    int ok = (strstr(fr, "volatile") != NULL);
    if (fe) *fe = saved;
    free(s);
    if (ok) printf("  device fl_read reads through a volatile pointer (LTO-safe)  [%s]\n", used);
    else    printf("  *** device fl_read is NOT volatile - -flto WILL cache a stale readback (the bug is back) ***\n");
    return ok;
}

int main(int argc, char** argv) {
    const char* base_p = argc > 1 ? argv[1] : "vectors/base.img";
    const char* mota_p = argc > 2 ? argv[2] : "vectors/delta.mota";
    const char* new_p  = argc > 3 ? argv[3] : "vectors/new.img";
    g_base_n = load(base_p, &g_base); g_mota_n = load(mota_p, &g_mota); g_exp_n = load(new_p, &g_expect);
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
    g_write_start = (uint32_t)((MOTA_NRF52_STAGE_CEILING_EXPANDED - g_mota_n) &
                               ~(MOTA_NRF52_FLASH_PAGE - 1));
    g_stage_handoff = GPREGRET2_OTA_STAGE_EXPANDED;
#else
    g_write_start = (uint32_t)((MOTA_NRF52_FS_START - g_mota_n) & ~(MOTA_NRF52_FLASH_PAGE - 1));
#endif

    int fails = 0;
    int committed, matches; bool applied;

#if defined(MOTA_RESIDENT_BRIDGE)
    bool pair_only = argc == 7 && !strcmp(argv[6], "--pair-only");
    bool pair_ok = (argc == 6 || pair_only) && resident_after_delta(argv[4], argv[5]);
    printf("[%s] reject unpaired app, apply %s delta, restore S140: %s\n", TEST_PREAPP_MARKER,
           g_mota_n > 9 && (g_mota[9] & MFLAG_SIGNED) ? "signed" : "unsigned", pair_ok ? "PASS" : "FAIL");
    if (pair_only) return pair_ok ? 0 : 1;
    if (!pair_ok) fails++;
#endif
    if (g_write_start < MOTA_NRF52_APP_BASE + g_base_n) { fprintf(stderr, "mota overlaps app!\n"); return 2; }
    // [1] POSITIVE - coherent readback: the apply must succeed, commit, and reproduce the new image.
    printf("[1] positive (coherent readback): ");
    applied = run_case(/*stale=*/0, &committed, &matches);
    if (applied && committed && matches && g_settings_writes == 2 && !g_app_write_while_valid &&
        g_gpregret2 == 0xB8u) {
        printf("PASS - invalidated before writes, then committed valid result\n");
    } else {
        printf("FAIL - applied=%d committed=%d matches=%d settings=%d unsafe_writes=%d GPREGRET2=0x%X\n",
               applied, committed, matches, g_settings_writes, g_app_write_while_valid, g_gpregret2);
        fails++;
    }

    // [2] RESULT - model the reset after a successful apply. GPREGRET was consumed, while GPREGRET2
    // retains B8 across reset so the new application can report the bootloader result.
    printf("[2] successful result survives normal post-apply boot: ");
    {
        int writes_before = g_settings_writes;
        g_cache_page = 0;                                            // reset bootloader-only RAM state
        g_cache_dirty = 0;
        bool applied_again = ota_delta_check_and_apply();
        if (!applied_again && g_gpregret == 0 && g_gpregret2 == 0xB8u &&
            g_settings_writes == writes_before) {
            printf("PASS - GPREGRET2 remains B8 for the application\n");
        } else {
            printf("FAIL - applied=%d GPREGRET=0x%X GPREGRET2=0x%X settings=%d/%d\n",
                   applied_again, g_gpregret, g_gpregret2, g_settings_writes, writes_before);
            fails++;
        }
    }

    // [3] NEGATIVE - inject the LTO failure mode (stale workspace readback). The apply MUST fail safe:
    // it must leave the bank INVALID (so even UF2's zero-CRC settings cannot boot it) and return false.
    printf("[3] negative (stale workspace readback = the LTO bug): ");
    applied = run_case(/*stale=*/1, &committed, &matches);
    if (!committed && !applied && !matches && g_bank0 == 0xFF && g_settings_writes == 1 &&
        !g_app_write_while_valid) {
        printf("PASS - apply refused, bank remains invalid (fails safe -> DFU)\n");
    } else {
        printf("FAIL - applied=%d committed=%d matches=%d bank=0x%X settings=%d unsafe_writes=%d\n",
               applied, committed, matches, g_bank0, g_settings_writes, g_app_write_while_valid);
        fails++;
    }
    // Sanity: staleness must actually have CHANGED the outcome, else this vector doesn't exercise the
    // readback path and the negative test is vacuous. (Re-run positive to compare.)
    {
        int c2, m2; bool a2 = run_case(0, &c2, &m2);
        if (a2 && c2 && !(applied && committed)) {
            printf("    (sensitivity OK: coherent commits, stale does not - vector exercises readback)\n");
        } else if (a2 && c2) {
            printf("    NOTE: coherent and stale both committed - vector may not exercise cross-page readback\n");
        }
    }

    // A one-time NVMC mismatch must be repaired from the still-resident RAM
    // page. A stuck mismatch must stop apply with the app bank invalid.
    printf("[flash] transient app-page write mismatch: ");
    g_fault_write_address = MOTA_NRF52_APP_BASE;
    g_fault_writes_remaining = 1;
    applied = run_case(0, &committed, &matches);
    if (applied && committed && matches && g_fault_write_attempts == 2 &&
        g_gpregret2 == 0xB8u) {
        printf("PASS - page re-erased and reprogrammed once\n");
    } else {
        printf("FAIL - applied=%d committed=%d matches=%d attempts=%d result=0x%X\n",
               applied, committed, matches, g_fault_write_attempts, g_gpregret2);
        fails++;
    }

    printf("[flash] persistent app-page write mismatch: ");
    g_fault_writes_remaining = -1;
    applied = run_case(0, &committed, &matches);
    if (!applied && !committed && g_bank0 == 0xFFu &&
        g_fault_write_attempts == (int)FLASH_PAGE_ATTEMPTS &&
        !g_app_write_while_valid) {
        printf("PASS - update aborted with app bank invalid\n");
    } else {
        printf("FAIL - applied=%d committed=%d attempts=%d bank=0x%X result=0x%X\n",
               applied, committed, g_fault_write_attempts, g_bank0, g_gpregret2);
        fails++;
    }
    g_fault_write_address = UINT32_MAX;
    g_fault_writes_remaining = 0;

    printf("[flash] staged approval-page write mismatch: ");
    g_fault_write_address = g_write_start;
    g_fault_writes_remaining = -1;
    applied = run_case(0, &committed, &matches);
    if (!applied && committed && g_bank0 == 0x01u &&
        g_settings_writes == 0 && g_gpregret2 == 0xBCu &&
        g_fault_write_attempts == (int)FLASH_PAGE_ATTEMPTS &&
        memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, (size_t)g_base_n) == 0) {
        printf("PASS - original application remains bootable\n");
    } else {
        printf("FAIL - applied=%d committed=%d bank=0x%X settings=%d attempts=%d result=0x%X\n",
               applied, committed, g_bank0, g_settings_writes,
               g_fault_write_attempts, g_gpregret2);
        fails++;
    }
    g_fault_write_address = UINT32_MAX;
    g_fault_writes_remaining = 0;

    printf("[flash] transient and persistent page-erase mismatch: ");
    stage_flash();
    struct apply_ctx erase_ctx = {.ws_hi = g_write_start};
    g_fault_erase_address = MOTA_NRF52_APP_BASE;
    g_fault_erases_remaining = 1;
    int transient_erase = dt_me(&erase_ctx, 0, MOTA_NRF52_FLASH_PAGE);
    int transient_attempts = g_fault_erase_attempts;
    g_fault_erases_remaining = -1;
    g_fault_erase_attempts = 0;
    int permanent_erase = dt_me(&erase_ctx, 0, MOTA_NRF52_FLASH_PAGE);
    if (transient_erase == DETOOLS_OK && transient_attempts == 2 &&
        permanent_erase == -DETOOLS_IO_FAILED &&
        g_fault_erase_attempts == (int)FLASH_PAGE_ATTEMPTS) {
        printf("PASS - erase retries and callback reports failure\n");
    } else {
        printf("FAIL - transient=%d/%d persistent=%d/%d\n",
               transient_erase, transient_attempts, permanent_erase, g_fault_erase_attempts);
        fails++;
    }
    g_fault_erase_address = UINT32_MAX;
    g_fault_erases_remaining = 0;

    // Codec identifiers are an explicit allowlist, not an invitation to feed an
    // unknown payload to detools. This unpacked fixture has no Upkr decoder.
    printf("[codec guard] unsupported codecs and capability mask: ");
    {
        const uint8_t original_codec = g_mota[64u];
        const uint8_t unsupported[] = {1u, 3u, 255u};
#if (defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) && !defined(MOTA_PREAPP_PAGES)) || defined(MOTA_QSPI_FLASH)
        const uint16_t expected_mask = (1u << CODEC_FULL) | (1u << CODEC_INPLACE);
#else
        const uint16_t expected_mask = 1u << CODEC_INPLACE;
#endif
        int ok = g_mota_bl_info.codec_mask == expected_mask;
        for (size_t i = 0; i < sizeof(unsupported); i++) {
            g_mota[64u] = unsupported[i];
            bool bad_applied = run_case(0, &committed, &matches);
            ok = ok && !bad_applied && g_bank0 == 0x01 && g_settings_writes == 0 &&
                 g_gpregret == 0 && g_gpregret2 == 0xB3u &&
                 memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;
        }
        g_mota[64u] = original_codec;
        if (ok) {
            printf("PASS - only supported codecs advertised; old application untouched\n");
        } else {
            printf("FAIL - unknown codec advertised or passed the pre-apply guard\n");
            fails++;
        }
    }

#if !defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
    // [4] Malformed callback ranges, wrapped container geometry, and an oversized detools memory geometry
    // must be rejected without invalidating or changing the current application.
    printf("[4] malformed detools bounds/geometry: ");
    {
        stage_flash();
        struct apply_ctx c = {.patch_len = 4, .ws_hi = g_write_start};
        uint8_t byte = 0;
        int bounds_ok = dt_mr(&c, &byte, UINTPTR_MAX, 1) < 0 &&
                        dt_mw(&c, UINTPTR_MAX, &byte, 1) < 0 &&
                        dt_me(&c, UINTPTR_MAX, 1) < 0 &&
                        dt_pr(&c, &byte, SIZE_MAX) < 0;

        // This 211-byte synthetic container passed the old uint32 parser: payload_size + block_size,
        // leaf_count*4, and off+payload+trailer wrapped in concert to equal total while payload_addr
        // pointed gigabytes away. The 64-bit geometry must reject it before any payload read.
        uint8_t wrapped[211]; memset(wrapped, 0, sizeof wrapped);
        memcpy(wrapped, "mOTA", 4); wrapped[4] = (uint8_t)sizeof wrapped; wrapped[8] = 2;
        wrapped[23] = 0x55; wrapped[24] = 0x55; wrapped[25] = 0x55; wrapped[26] = 0x55;
        wrapped[27] = 1;                              // block size 2; payload_size = 0x55555555
        memcpy(wrapped + sizeof wrapped - 5, "vk496", 5);
        memcpy(FLASH + g_write_start, wrapped, sizeof wrapped);
        struct mota_min wrapped_m;
        int wrapped_ok = !parse_mota_at(g_write_start, MOTA_NRF52_STAGE_CEILING_LEGACY, &wrapped_m);

        stage_flash();                                // restore the valid vector for detools geometry test
        struct mota_min m; uint32_t found = scan_mota(&m, MOTA_NRF52_STAGE_CEILING_LEGACY);
        if (found) FLASH[m.payload_addr + 3] = 0x7F;  // memory_size 0x98000 -> oversized 0xFE000
        bool bad_applied = ota_delta_check_and_apply();
        int app_same = memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;
        if (bounds_ok && wrapped_ok && !bad_applied && app_same && g_bank0 == 0x01 && g_settings_writes == 0) {
            printf("PASS - rejected before settings/app commit point\n");
        } else {
            printf("FAIL - bounds=%d wrapped=%d applied=%d app_same=%d bank=0x%X settings=%d\n",
                   bounds_ok, wrapped_ok, bad_applied, app_same, g_bank0, g_settings_writes);
            fails++;
        }
    }

    // [5] The expanded ceiling is selected only by its exact GPREGRET2 marker, and the container must
    // be bottom-aligned to that same ceiling. A missing/mismatched hint must leave the old app untouched.
    printf("[5] legacy/expanded staging handoff: ");
    {
        const uint32_t legacy_start =
            (uint32_t)((MOTA_NRF52_STAGE_CEILING_LEGACY - g_mota_n) & ~(MOTA_NRF52_FLASH_PAGE - 1));
        const uint32_t expanded_start =
            (uint32_t)((MOTA_NRF52_STAGE_CEILING_EXPANDED - g_mota_n) & ~(MOTA_NRF52_FLASH_PAGE - 1));
        int c_exp, m_exp, c_nohint, m_nohint, c_mismatch, m_mismatch;

        // Expanded layouts may also carry a running image past 0xD4000. The selected app limit must
        // find that EndF, while a legacy handoff must never scan into the same range.
        const uint32_t high_body = MOTA_NRF52_STAGE_CEILING_LEGACY - MOTA_NRF52_APP_BASE + 128u;
        const uint32_t high_endf = MOTA_NRF52_APP_BASE + high_body;
        uint32_t found_body = 0;
        memset(FLASH, 0xFF, FLASH_LEN);
        memcpy(FLASH + high_endf, "EndF", 4);
        FLASH[high_endf + 4] = (uint8_t)high_body;
        FLASH[high_endf + 5] = (uint8_t)(high_body >> 8);
        FLASH[high_endf + 6] = (uint8_t)(high_body >> 16);
        FLASH[high_endf + 7] = (uint8_t)(high_body >> 24);
        int app_limit_ok = !find_body_len(MOTA_NRF52_STAGE_CEILING_LEGACY, &found_body) &&
                           find_body_len(MOTA_NRF52_STAGE_CEILING_EXPANDED, &found_body) &&
                           found_body == high_body;

        g_write_start = expanded_start;
        g_stage_handoff = GPREGRET2_OTA_STAGE_EXPANDED;
        bool expanded_applied = run_case(0, &c_exp, &m_exp);

        g_stage_handoff = GPREGRET2_OTA_STAGE_LEGACY;
        bool nohint_applied = run_case(0, &c_nohint, &m_nohint);
        int nohint_same = memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;

        g_write_start = legacy_start;
        g_stage_handoff = GPREGRET2_OTA_STAGE_EXPANDED;
        bool mismatch_applied = run_case(0, &c_mismatch, &m_mismatch);
        int mismatch_same = memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;

        if (app_limit_ok && expanded_applied && c_exp && m_exp && !nohint_applied && c_nohint && !m_nohint &&
            nohint_same && !mismatch_applied && c_mismatch && !m_mismatch && mismatch_same) {
            printf("PASS - expanded image/apply works; missing/mismatched hints fail safe\n");
        } else {
            printf("FAIL - limit=%d expanded=%d/%d/%d nohint=%d/%d/%d/%d mismatch=%d/%d/%d/%d\n",
                   app_limit_ok, expanded_applied, c_exp, m_exp, nohint_applied, c_nohint, m_nohint, nohint_same,
                   mismatch_applied, c_mismatch, m_mismatch, mismatch_same);
            fails++;
        }
        g_write_start = legacy_start;
        g_stage_handoff = GPREGRET2_OTA_STAGE_LEGACY;
    }
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
    // [4] A legitimate ordinary delta may consume most of the same shared
    // staging window used by a bootloader package. Accept it only when the
    // detools geometry fits strictly below its actual source.
    printf("[4] large ED delta in shared slot: ");
    uint8_t *original_mota = g_mota;
    const long original_mota_n = g_mota_n;
    long large_mota_n = 0;
    uint32_t large_payload_offset = 0;
    uint8_t *large_mota = make_large_internal_mota(original_mota, (size_t)original_mota_n,
                                                   50000u, &large_mota_n, &large_payload_offset);
    if (!large_mota) {
        printf("FAIL - could not construct large vector\n");
        fails++;
    } else {
        g_mota = large_mota;
        g_mota_n = large_mota_n;
        g_write_start = (uint32_t)((MOTA_NRF52_STAGE_CEILING_EXPANDED - g_mota_n) &
                                   ~(MOTA_NRF52_FLASH_PAGE - 1u));
        int c_large, m_large;
        bool large_applied = run_case(0, &c_large, &m_large);
        if (g_write_start < MOTA_NRF52_INTERNAL_BL_SLOT_START && large_applied && c_large && m_large &&
            g_settings_writes == 2 && !g_app_write_while_valid && g_gpregret2 == 0xB8u) {
            printf("PASS - source=0x%X; workspace stopped at source\n", g_write_start);
        } else {
            printf("FAIL - source=0x%X applied=%d committed=%d matches=%d settings=%d unsafe=%d result=0x%X\n",
                   g_write_start, large_applied, c_large, m_large, g_settings_writes,
                   g_app_write_while_valid, g_gpregret2);
            fails++;
        }

        // [5] Expand detools' declared memory past the source boundary. The
        // geometry gate must reject before invalidating settings or touching
        // the application.
        printf("[5] large ED delta overlapping source: ");
        large_mota[large_payload_offset + 3u] = 0x7Fu; // 0x98000 -> oversized 0xFE000 memory
        stage_flash();
        bool overlap_applied = ota_delta_check_and_apply();
        int overlap_same = memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;
        if (!overlap_applied && overlap_same && g_bank0 == 0x01 &&
            g_settings_writes == 0 && g_gpregret2 == 0xB9u) {
            printf("PASS - rejected before application commit point\n");
        } else {
            printf("FAIL - applied=%d app_same=%d bank=0x%X settings=%d result=0x%X\n",
                   overlap_applied, overlap_same, g_bank0, g_settings_writes, g_gpregret2);
            fails++;
        }
        free(large_mota);
    }

    // [6] ED selects the expanded internal staging ceiling; it is not
    // permission for ordinary full-image
    // replacement. Only format-3 signed bootloader FULL packages may use 0x6B.
    printf("[6] ordinary ED FULL firewall: ");
    uint8_t *full_mota = malloc((size_t)original_mota_n);
    memcpy(full_mota, original_mota, (size_t)original_mota_n);
    full_mota[9] = MFLAG_FULL | MFLAG_SIGNED;
    g_mota = full_mota;
    g_mota_n = original_mota_n;
    g_write_start = (uint32_t)((MOTA_NRF52_STAGE_CEILING_EXPANDED - g_mota_n) &
                               ~(MOTA_NRF52_FLASH_PAGE - 1u));
    stage_flash();
    bool full_applied = ota_delta_check_and_apply();
    int full_same = memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, g_base_n) == 0;
    if (!full_applied && full_same && g_bank0 == 0x01 &&
        g_settings_writes == 0 && g_gpregret2 == 0xB3u) {
        printf("PASS - ordinary full image rejected non-destructively\n");
    } else {
        printf("FAIL - applied=%d app_same=%d bank=0x%X settings=%d result=0x%X\n",
               full_applied, full_same, g_bank0, g_settings_writes, g_gpregret2);
        fails++;
    }
    free(full_mota);
    g_mota = original_mota;
    g_mota_n = original_mota_n;
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
    // [7] The shared ED handoff scans to ED000 while application decode remains
    // capped at the actual bottom-aligned source. The erased gap stays intact.
    printf("[7] shared internal source/app geometry separation: ");
    {
        int c_internal, m_internal;
        g_write_start = (uint32_t)((MOTA_NRF52_STAGE_CEILING_EXPANDED - g_mota_n) &
                                   ~(MOTA_NRF52_FLASH_PAGE - 1));
        g_stage_handoff = GPREGRET2_OTA_STAGE_EXPANDED;
        bool internal_applied = run_case(0, &c_internal, &m_internal);
        if (internal_applied && c_internal && m_internal && !g_app_write_past_source) {
            printf("PASS - ED package found; app writes stayed below its source\n");
        } else {
            printf("FAIL - applied=%d committed=%d matches=%d writes_at/above_source=%d\n",
                   internal_applied, c_internal, m_internal, g_app_write_past_source);
            fails++;
        }
    }
#endif

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
    // The hybrid source keeps a page-aligned prefix in flash and serves the
    // remaining payload/trailer from retained SRAM. Authentication and every
    // failure gate run before the application settings commit point.
    printf("[8] authenticated flash/RAM hybrid source: ");
    {
        long hybrid_mota_n = 0;
        uint32_t hybrid_payload_offset = 0;
        uint8_t *hybrid_mota = make_large_internal_mota(
            g_mota, (size_t)g_mota_n, 90000u + TEST_PREAPP_PAGES * 4096u, &hybrid_mota_n,
            &hybrid_payload_offset);
        (void)hybrid_payload_offset;
        mota_hybrid_handoff_t zero_handoff = {0};
        int hybrid_ok = hybrid_mota != NULL;
        if (hybrid_ok &&
#if defined(MOTA_RAK_AUTO_STORE)
            g_unexpected_qspi_calls == 0 &&
#endif
            true) {
            // Asking to inflate an already-large vector must never shrink or reject it.
            long retained_len = 0;
            uint32_t retained_offset = 0;
            uint8_t *retained = make_large_internal_mota(
                hybrid_mota, (size_t)hybrid_mota_n, 1u, &retained_len, &retained_offset);
            hybrid_ok = retained != NULL && retained_len == hybrid_mota_n &&
                        retained_offset == hybrid_payload_offset &&
                        memcmp(retained, hybrid_mota, (size_t)hybrid_mota_n) == 0;
            free(retained);
            int c_hybrid, m_hybrid;
            const bool hybrid_applied = run_hybrid_case(
                hybrid_mota, (uint32_t)hybrid_mota_n, &c_hybrid, &m_hybrid);
            hybrid_ok = hybrid_ok && hybrid_applied && c_hybrid && m_hybrid &&
                        g_settings_writes == 2 && !g_app_write_while_valid &&
                        !g_app_write_past_source && g_gpregret == 0u &&
                        g_gpregret2 == 0xB8u && g_hybrid_consume_count == 1 &&
                        memcmp(&HYBRID_HANDOFF, &zero_handoff,
                               sizeof(HYBRID_HANDOFF)) == 0 &&
                        memcmp(FLASH + g_write_start +
                                 offsetof(mota_fixed_header_t, approval),
                               (uint8_t[4]){0}, 4u) == 0;
        }
        if (hybrid_ok) {
            printf("PASS - cross-boundary source authenticated, consumed, and applied\n");
        } else {
            printf("FAIL - applied/commit/result/source-consumption invariant failed\n");
            fails++;
        }

        printf("[9] hybrid reset/record/hash failures are one-shot: ");
        int reject_ok = hybrid_mota != NULL;
        if (reject_ok) {
            const uint32_t hybrid_flash_len =
                hybrid_flash_len_for_total((uint32_t)hybrid_mota_n);
            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len);
            g_resetreas = MOTA_RESETREAS_SOFTWARE | (1u << 1);
            bool rejected = !ota_delta_check_and_apply();
            const int writes_after_reject = g_settings_writes;
            rejected = rejected && !ota_delta_check_and_apply();
            reject_ok = rejected && g_gpregret == 0u &&
                        g_gpregret2 == 0xBEu && g_hybrid_consume_count == 1 &&
                        writes_after_reject == 0 && g_settings_writes == 0 &&
                        memcmp(&HYBRID_HANDOFF, &zero_handoff,
                               sizeof(HYBRID_HANDOFF)) == 0 &&
                        memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base,
                               (size_t)g_base_n) == 0;

            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len);
            HYBRID_HANDOFF.crc32 ^= 1u;
            reject_ok = reject_ok && !ota_delta_check_and_apply() &&
                        g_gpregret2 == 0xBEu && g_settings_writes == 0 &&
                        g_hybrid_consume_count == 1;

            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len);
            HYBRID_HANDOFF.flash_start += MOTA_NRF52_FLASH_PAGE;
            HYBRID_HANDOFF.crc32 = mota_hybrid_handoff_crc32(
                (const uint8_t *)&HYBRID_HANDOFF,
                offsetof(mota_hybrid_handoff_t, crc32));
            HYBRID_HANDOFF.crc32_inv = ~HYBRID_HANDOFF.crc32;
            reject_ok = reject_ok && !ota_delta_check_and_apply() &&
                        g_gpregret2 == 0xBEu && g_settings_writes == 0;

            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len + MOTA_NRF52_FLASH_PAGE);
            reject_ok = reject_ok && !ota_delta_check_and_apply() &&
                        g_gpregret2 == 0xBEu && g_settings_writes == 0;

            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len);
            HYBRID_RAM[HYBRID_HANDOFF.ram_len - 1u] ^= 1u;
            reject_ok = reject_ok && !ota_delta_check_and_apply() &&
                        g_gpregret2 == 0xBAu && g_settings_writes == 0;

            stage_hybrid(hybrid_mota, (uint32_t)hybrid_mota_n,
                         hybrid_flash_len);
            g_hybrid_read_fails = 1;
            reject_ok = reject_ok && !ota_delta_check_and_apply() &&
                        g_gpregret2 == 0xBAu && g_settings_writes == 0;
        }
        if (reject_ok) {
            printf("PASS - reset, CRC, geometry, SHA, and read failures preserved app\n");
        } else {
            printf("FAIL - a hybrid preflight failure crossed the commit point\n");
            fails++;
        }
        printf("[10] authenticated settings-page overflow: ");
        int spill_ok = hybrid_mota != NULL;
        if (spill_ok) {
            const uint32_t total = (uint32_t)hybrid_mota_n;
            const uint32_t prefix = hybrid_flash_len_for_total(total) - (5u + TEST_PREAPP_PAGES) * MOTA_NRF52_FLASH_PAGE;
            stage_hybrid(hybrid_mota, total, prefix);
            spill_ok = ota_delta_check_and_apply() && g_committed && g_settings_writes == 2 &&
                       !g_app_write_past_source &&
                       !memcmp(FLASH + MOTA_NRF52_APP_BASE, g_expect, (size_t)g_exp_n) &&
                       !memcmp(FLASH + MOTA_NRF52_APP_END, SNAPSHOT + MOTA_NRF52_APP_END,
                               7u * MOTA_NRF52_FLASH_PAGE);
            stage_hybrid(hybrid_mota, total, prefix);
            FLASH[MOTA_NRF52_APP_END + 2u * MOTA_NRF52_FLASH_PAGE] ^= 1u;
            spill_ok = spill_ok && !ota_delta_check_and_apply() && !g_settings_writes &&
                       !memcmp(FLASH + MOTA_NRF52_APP_BASE, g_base, (size_t)g_base_n);
            stage_hybrid(hybrid_mota, total, prefix);
            FLASH[g_write_start - 1] ^= 1u;
            spill_ok = spill_ok && !ota_delta_check_and_apply() && !g_settings_writes;
            const uint16_t full = TEST_PREAPP_PAGES << 8;
            const uint16_t fewer = full ? full - 0x100u : 0xF00u;
            const uint16_t bad_maps[] = {0, 3, 7, 0x86, 0x7e, 0x154, fewer | 0x54,
                                         full | 0x55, full | 0xd4, full + 0x154};
            for (unsigned i = 0; i < sizeof(bad_maps) / sizeof(bad_maps[0]); ++i) {
                stage_hybrid(hybrid_mota, total, prefix);
                HYBRID_HANDOFF.reserved = bad_maps[i];
                HYBRID_HANDOFF.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&HYBRID_HANDOFF,
                                                              offsetof(mota_hybrid_handoff_t, crc32));
                HYBRID_HANDOFF.crc32_inv = ~HYBRID_HANDOFF.crc32;
                spill_ok = spill_ok && !ota_delta_check_and_apply() && !g_settings_writes;
            }
        }
        if (spill_ok) printf("PASS - two work pages, three scattered pages, invalid bounds and corrupt data checked\n");
        else { printf("FAIL - overflow test\n"); fails++; }
#if defined(MOTA_PREAPP_PAGES)
        // Exercise a real detools apply at every page count and physical
        // boundary. The loader must never rewrite the low area or settings.
        int gap_ok = hybrid_mota && !memcmp((const uint8_t *)&g_mota_ram_capabilities + 16,
                                           "MOTAFS01" TEST_PREAPP_MARKER, 16);
#if defined(MOTA_RESIDENT_BRIDGE)
        gap_ok = gap_ok && sizeof(g_mota_ram_capabilities) == 40 &&
                 !memcmp(g_mota_ram_capabilities.resident, "MOTASD01", 8);
#else
        gap_ok = gap_ok && sizeof(g_mota_ram_capabilities) == 32;
#endif
        const uint32_t total = (uint32_t)hybrid_mota_n;
        const uint32_t prefix = hybrid_flash_len_for_total(total) - 2 * 4096u;
        for (unsigned pages = 0; pages <= TEST_PREAPP_PAGES && gap_ok; ++pages) {
            stage_hybrid(hybrid_mota, total, prefix - pages * 4096u);
            gap_ok = HYBRID_HANDOFF.reserved == (pages << 8) && ota_delta_check_and_apply() &&
                     g_settings_writes == 2 && g_committed && !g_app_write_while_valid &&
                     !memcmp(FLASH, SNAPSHOT, 0x26000u) &&
                     !memcmp(FLASH + 0x26000u, g_expect, (size_t)g_exp_n) &&
                     !memcmp(FLASH + MOTA_NRF52_APP_END, SNAPSHOT + MOTA_NRF52_APP_END, 7u * 4096u);
        }
        for (unsigned fault = 0; fault < 8 && gap_ok; ++fault) {
            stage_hybrid(hybrid_mota, total, prefix - TEST_PREAPP_PAGES * 4096u);
            switch (fault) {
              case 0: FLASH[TEST_PREAPP_START] ^= 1; break;
              case 1: FLASH[0x25000u] ^= 1; break;
              case 2: memcpy(FLASH + 0x3004u, &(uint32_t){0x51B1E5DBu}, 4); break;
              case 3: memcpy(FLASH + 0x3008u, &(uint32_t){0x26000u}, 4); break;
              case 4: memcpy(FLASH + 0x3008u, &(uint32_t){0x27000u}, 4); break;
              case 5: HYBRID_HANDOFF.reserved = ((TEST_PREAPP_PAGES - 1u) << 8) | 2u; break; // Substitute an FS page.
              case 6: HYBRID_HANDOFF.reserved = (TEST_PREAPP_PAGES << 8) | 2u; break; // Surplus FS page.
              case 7: HYBRID_HANDOFF.reserved = (TEST_PREAPP_PAGES + 1u) << 8; break;
            }
            HYBRID_HANDOFF.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&HYBRID_HANDOFF,
                                                            offsetof(mota_hybrid_handoff_t, crc32));
            HYBRID_HANDOFF.crc32_inv = ~HYBRID_HANDOFF.crc32;
            gap_ok = !ota_delta_check_and_apply() && !g_settings_writes && g_hybrid_consume_count == 1 &&
                     g_gpregret == 0 && g_gpregret2 == (fault < 2 ? 0xBAu : 0xBEu) &&
                     !memcmp(FLASH + 0x26000u, g_base, (size_t)g_base_n);
        }
        // Exact-fit and +1 byte geometry at every boundary, including six
        // settings pages. Stage no writes for these record-only checks.
        for (unsigned count = 0; count <= TEST_PREAPP_PAGES + 6 && gap_ok; ++count) {
            const uint32_t high = count > TEST_PREAPP_PAGES ? TEST_PREAPP_PAGES : count;
            const unsigned fs = count - high;
            mota_hybrid_handoff_t record = {0};
            const uint32_t suffix = 65536u + 8192u + count * 4096u;
            uint8_t hash[32] = {0};
            mota_hybrid_handoff_encode(&record, suffix + 4096u, 0xEC000u, 4096u, suffix, hash);
            record.reserved = (uint16_t)((high << 8) | (((1u << fs) - 1) << 1));
            record.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&record,
                                                     offsetof(mota_hybrid_handoff_t, crc32));
            record.crc32_inv = ~record.crc32;
            gap_ok = mota_hybrid_handoff_valid(&record);
            ++record.ram_len;
            ++record.container_total;
            record.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&record,
                                                     offsetof(mota_hybrid_handoff_t, crc32));
            record.crc32_inv = ~record.crc32;
            gap_ok = gap_ok && !mota_hybrid_handoff_valid(&record);
        }
        g_gpregret = GPREGRET_BOOTLOADER_APPLY;
        gap_ok = gap_ok && !ota_delta_check_and_apply() && !g_settings_writes &&
                 g_gpregret == 0 && g_gpregret2 == GPREGRET2_BL_POLICY;
#if defined(MOTA_RESIDENT_BRIDGE)
        // An authenticated S140 owns every low page. It may still receive
        // an ordinary hybrid delta using just RAM, work and settings.
        if (gap_ok) {
            stage_hybrid(hybrid_mota, total, prefix - 4096u);
            resident_is_sd = true;
            gap_ok = !ota_delta_check_and_apply() && !g_settings_writes;
            stage_hybrid(hybrid_mota, total, prefix - 3u * 4096u);
            gap_ok = gap_ok && HYBRID_HANDOFF.reserved == 0x54u && ota_delta_check_and_apply() &&
                     g_committed && !memcmp(FLASH, SNAPSHOT, 0x26000u) &&
                     !memcmp(FLASH + 0x26000u, g_expect, (size_t)g_exp_n);
            resident_is_sd = false;
        }
#endif
        printf("[" TEST_PREAPP_MARKER "] page counts, S140, mapping, digest, loader rejection: %s\n", gap_ok ? "PASS" : "FAIL");
        if (!gap_ok) ++fails;
#endif
        free(hybrid_mota);
    }
#endif

    // Source guard: the device fl_read must stay volatile.
    printf("[%d] source guard (device fl_read is volatile):\n",
#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
           11
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE)
           8
#else
           6
#endif
    );
    if (!guard_device_flread_is_volatile()) fails++;

    printf("\n%s (%d failure%s)\n", fails ? "SUITE FAILED" : "SUITE PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
