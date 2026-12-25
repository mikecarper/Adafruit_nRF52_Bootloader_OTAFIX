// Actual resident boot logic, with synthetic flash contents and reset injection.
// Run through zdfu_transition_test.py. The host stops at MBR COPY_BL.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "zdfu_test_pins.h"
#include "dfu_entry.h"
#include "ota_delta.h"
#include "ota_layout.h"
#include "ota_ram_info.h"
#include "sha256.h"

#define PAGE                    MOTA_NRF52_FLASH_PAGE
#define APP_BASE                MOTA_NRF52_APP_BASE
#define MOTA_RESETREAS_SOFTWARE (1u << 2)

const mota_ram_capabilities_t g_mota_ram_capabilities = {
  .s140_file_sha   = {MOTA_RESIDENT_ZEPHYR_SIZE / PAGE},
  .zephyr_file_sha = MOTA_RESIDENT_ZEPHYR_SHA,
  .app_sha         = MOTA_RESIDENT_APP_SHA,
  .app2_sha        = ZDFU_NEXT_SHA,
};

enum fault {
  NORMAL,
  BEFORE,
  TORN_ERASE,
  ERASED,
  TORN_WRITE,
  WRITTEN,
  IO_ERROR,
  AFTER_VERIFY
};
static jmp_buf  power_lost;
static uint8_t  flash[1024 * 1024], before[sizeof(flash)];
static uint8_t  install[ZDFU_INSTALL_SIZE], restore[ZDFU_RESTORE_SIZE];
static uint8_t  app[TEST_APP_BYTES], successor[MOTA_NRF52_BL_SIZE];
static uint32_t entry, reason, calls, writes, previous, fail_at, low_at, feeds;
static enum fault fault;
static _Alignas(uint32_t) uint8_t g_cache[PAGE];

static uint32_t gpregret_get(void) {
  return entry;
}
static void gpregret_set(uint32_t value) {
  entry = value;
}
static void inherited_watchdog_feed(void) {
  ++feeds;
}
static bool dfu_power_low(void) {
  return writes >= low_at;
}

static int region_hash_valid(uint32_t address, uint32_t len, const uint8_t expected[32], bool staged, uint32_t norm) {
  assert(!staged && norm == UINT32_MAX && len && len <= sizeof(flash));
  assert(address <= sizeof(flash) - len);
  sha256_ctx_t context;
  uint8_t      actual[32];
  sha256_init(&context);
  sha256_update(&context, flash + address, len);
  sha256_final(&context, actual);
  return !memcmp(actual, expected, sizeof(actual));
}

static void fl_read(uint32_t address, void *out, uint32_t len) {
  assert(out == g_cache && len == PAGE && !(address % PAGE));
  assert(address >= APP_BASE + PAGE && address + len <= APP_BASE + sizeof(restore));
  memcpy(out, flash + address, len);
}

static int flash_page_matches(uint32_t pos, const uint32_t *words) {
  assert(pos >= PAGE && pos < APP_BASE && !(pos % PAGE));
  if (words) {
    assert(words == (const uint32_t *)g_cache);
    return !memcmp(flash + pos, words, PAGE);
  }
  for (unsigned i = 0; i < PAGE; ++i) {
    if (flash[pos + i] != 0xff) {
      return 0;
    }
  }
  return 1;
}

static int flash_page_change_verified(uint32_t pos, const uint32_t *words) {
  assert(!dfu_power_low() && !flash_page_matches(pos, words));
  assert(pos < previous && feeds > writes);
  previous = pos;
  const enum fault stop = (++writes == fail_at) ? fault : NORMAL;
  if (stop == BEFORE) {
    longjmp(power_lost, 1);
  }
  if (stop == IO_ERROR) {
    return 0;
  }
  memset(flash + pos, 0xff, stop == TORN_ERASE ? PAGE / 2 : PAGE);
  if (stop == TORN_ERASE || stop == ERASED) {
    longjmp(power_lost, 1);
  }
  if (words) {
    memcpy(flash + pos, words, stop == TORN_WRITE ? PAGE / 2 : PAGE);
    if (stop == TORN_WRITE) {
      longjmp(power_lost, 1);
    }
  }
  if (stop == WRITTEN) {
    longjmp(power_lost, 1);
  }
  assert(flash_page_matches(pos, words));
  if (stop == AFTER_VERIFY) {
    flash[pos] ^= 1;
  }
  return 1;
}

#if defined(ZDFU_HAS_NEXT) || defined(ZDFU_SIGNED)
static uint32_t resetreas_get(void) {
  return reason;
}
static void z_test_mbr_copy(uint32_t src) {
  assert(src == 0xc8000 && src + sizeof(successor) == 0xd2000 && !entry);
  assert(!dfu_power_low() && reason == MOTA_RESETREAS_SOFTWARE);
  assert(!memcmp(flash + src, successor, sizeof(successor)));
  ++calls;
}
#endif

#ifdef ZDFU_SIGNED
// The signed ARM verifier has its own linked-image tests. Inject its
// decisions here, independent of the loader's own full-image hashes.
static uint32_t approved_app = sizeof(app), approved_loader = sizeof(successor);
static uint32_t z_test_verify_record(bool loader, uint8_t digest[32]) {
  assert(!memcmp(flash + PAGE, install + PAGE, MOTA_RESIDENT_ZEPHYR_SIZE));
  memcpy(digest, loader ? g_mota_ram_capabilities.app2_sha : g_mota_ram_capabilities.app_sha, 32);
  return loader ? approved_loader : approved_app;
}
#endif

#include "ota_zdfu.inc"

static void reset(void) {
  entry    = 0;
  reason   = 0;
  writes   = 0;
  feeds    = 0;
  previous = APP_BASE;
  fail_at  = UINT32_MAX;
  low_at   = UINT32_MAX;
  fault    = NORMAL;
  memset(g_cache, 0, sizeof(g_cache));
}

static void initial(bool s140) {
  reset();
  calls = 0;
  memset(flash, 0x5a, sizeof(flash));
  memset(flash + Z_START, 0xff, APP_BASE - Z_START);
  memcpy(flash + Z_START, s140 ? restore + PAGE : install + PAGE,
         s140 ? MOTA_RESIDENT_S140_SIZE : MOTA_RESIDENT_ZEPHYR_SIZE);
  memcpy(flash + APP_BASE, app, sizeof(app));
}

static void prepare_copy(bool to_sd) {
  initial(!to_sd);
  memcpy(flash + APP_BASE, to_sd ? restore : install, to_sd ? sizeof(restore) : sizeof(install));
  memcpy(before, flash, sizeof(flash));
}

static void guarded(void) {
  assert(!memcmp(before, flash, Z_START));
  assert(!memcmp(before + APP_BASE, flash + APP_BASE, sizeof(flash) - APP_BASE));
  assert(!calls);
}

static void finish_copy(bool to_sd) {
  reset();  // A real power cut also loses the retained request byte.
  int state = ota_resident_boot();
  guarded();
  if (to_sd) {
    assert(state == OTA_RESIDENT_RESET && entry == DFU_MAGIC_OTA_LEGACY);
    assert(!memcmp(flash + Z_START, restore + PAGE, MOTA_RESIDENT_S140_SIZE));
    reset();
    assert(ota_resident_boot() == OTA_RESIDENT_RESET && entry == DFU_MAGIC_OTA_LEGACY);
    assert(ota_resident_boot() == OTA_RESIDENT_READY && ota_resident_has_s140());
    assert(ota_resident_ble_allowed(true) && !ota_resident_ble_allowed(false));
  } else {
    assert(!memcmp(flash + Z_START, install + PAGE, MOTA_RESIDENT_ZEPHYR_SIZE));
    for (unsigned i = Z_START + MOTA_RESIDENT_ZEPHYR_SIZE; i < APP_BASE; ++i) {
      assert(flash[i] == 0xff);
    }
    if (state == OTA_RESIDENT_RESET) {
      reset();
      state = ota_resident_boot();
    }
    assert(state == OTA_RESIDENT_PROBE && ota_resident_has_zephyr());
    assert(ota_resident_probe_active() && !ota_resident_ble_allowed(true));
  }
  assert(!writes && !ota_resident_paired());
  guarded();
}

static void interrupt_copy(bool to_sd, unsigned page, enum fault stop) {
  prepare_copy(to_sd);
  fail_at = page;
  fault   = stop;
  if (setjmp(power_lost) == 0) {
    (void)ota_resident_boot();
    assert(0 && "power cut missed");
  }
  assert(writes == page);
  guarded();
  finish_copy(to_sd);
}

static void migration(bool to_sd) {
  unsigned cuts = 0;
  for (unsigned page = 1; page <= 37; ++page) {
    for (enum fault stop = BEFORE; stop <= WRITTEN; ++stop) {
      // The high, unoccupied pages are erase-only when installing Zephyr.
      if (stop == TORN_WRITE && !to_sd && page <= 37 - MOTA_RESIDENT_ZEPHYR_SIZE / PAGE) {
        continue;
      }
      interrupt_copy(to_sd, page, stop);
      ++cuts;
    }
    prepare_copy(to_sd);
    fault   = IO_ERROR;
    fail_at = page;
    assert(ota_resident_boot() == OTA_RESIDENT_HALT && writes == page);
    guarded();
    finish_copy(to_sd);
  }
  // Corruption after page verification must still fail the whole-image hash.
  prepare_copy(to_sd);
  fault   = AFTER_VERIFY;
  fail_at = 37;
  assert(ota_resident_boot() == OTA_RESIDENT_HALT && writes == 37);
  guarded();
  finish_copy(to_sd);

  prepare_copy(to_sd);
  low_at = 0;
  assert(ota_resident_boot() == OTA_RESIDENT_HALT && !writes);
  assert(!memcmp(flash, before, sizeof(flash)));
  low_at = 35;
  assert(ota_resident_boot() == OTA_RESIDENT_HALT && writes == 35);
  guarded();
  // Never rely on the source validation from the interrupted boot.
  flash[APP_BASE + PAGE + 15] ^= 1;
  reset();
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !writes && !calls);
  flash[APP_BASE + PAGE + 15] ^= 1;
  finish_copy(to_sd);
  printf("PASS %s: %u power cuts, 37 failed page operations, low supply, corrupt resume\n",
         to_sd ? "restore S140" : "install Zephyr", cuts);
}

static void rejected_capsules(bool to_sd) {
  const unsigned size = to_sd ? sizeof(restore) : sizeof(install);
  for (unsigned i = 0; i <= size; i += PAGE) {
    prepare_copy(to_sd);
    flash[APP_BASE + (i ? i - 1 : 0)] ^= 1;
    memcpy(before, flash, sizeof(flash));
    assert(ota_resident_boot() == (to_sd ? OTA_RESIDENT_PROBE : OTA_RESIDENT_READY));
    assert(ota_resident_probe_active() == to_sd);
    assert(!writes && !calls && !memcmp(flash, before, sizeof(flash)));
  }
}

static void routing(void) {
  initial(false);
  assert(!resident_app_allowed(sizeof(app), g_mota_ram_capabilities.app_sha));
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !ota_resident_probe_active());
  entry = DFU_MAGIC_OTA_RESET;
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active() && !entry);
  entry = DFU_MAGIC_OTA_LEGACY;
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active() && !entry);
  entry = 0x57;
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_probe_active());
  entry = 0x4e;
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER);
  entry = 0;
  flash[APP_BASE + sizeof(app) - 1] ^= 1;
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active());
  memset(flash + APP_BASE, 0xff, sizeof(app));
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active());
  flash[Z_START + MOTA_RESIDENT_ZEPHYR_SIZE - 1] ^= 1;
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_probe_active());
  assert(!ota_resident_has_s140() && !ota_resident_has_zephyr() && !writes);
  initial(true);
  flash[Z_START + MOTA_RESIDENT_S140_SIZE - 1] ^= 1;
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_ble_allowed(true));
  puts("PASS USB, BLE, native app, missing or corrupt app, corrupt stack and corrupt capsules");
}

#ifdef ZDFU_SIGNED
static void bad_records(void) {
  initial(false);
  memcpy(flash + Z_STAGING, successor, sizeof(successor));
  for (unsigned i = 0; i < 3; ++i) {
    approved_loader = i == 0 ? 0 : sizeof(successor) + (i == 1 ? 4 : -4);
    entry           = Z_COPY_TRIGGER;
    reason          = MOTA_RESETREAS_SOFTWARE;
    assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !ota_resident_probe_active());
    assert(!entry && !calls && !writes);
  }
  approved_loader = sizeof(successor);
  for (unsigned i = 0; i < 3; ++i) {
    approved_app = i == 0 ? 0 : i == 1 ? sizeof(app) + 4 : UINT32_MAX;
    assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active());
  }
  approved_app = sizeof(app);
  puts("PASS incomplete or rejected loader leaves app bootable, invalid app selects recovery");
}
#endif

static void loader(void) {
  enum {
    VALID,
    SHIFTED,
    CORRUPT,
    NO_TRIGGER,
    HARD_RESET,
    MIXED_RESET,
    LOW,
    NO_RECEIVER,
    CASES
  };
  for (unsigned i = 0; i < CASES; ++i) {
    initial(i == NO_RECEIVER);
    memcpy(flash + Z_STAGING - (i == SHIFTED ? 4 : 0), successor, sizeof(successor));
    if (i == CORRUPT) {
      flash[Z_STAGING + sizeof(successor) - 1] ^= 1;
    }
    if (i == LOW) {
      low_at = 0;
    }
    entry  = i == NO_TRIGGER ? 0 : Z_COPY_TRIGGER;
    reason = i == HARD_RESET ? 1 : MOTA_RESETREAS_SOFTWARE | (i == MIXED_RESET ? 2u : 0u);
    memcpy(before, flash, sizeof(flash));
    int state = ota_resident_boot();
#if defined(ZDFU_HAS_NEXT) || defined(ZDFU_SIGNED)
    if (i == VALID) {
      assert(state == OTA_RESIDENT_RESET && calls == 1 && !entry);
      assert(ota_resident_boot() == OTA_RESIDENT_PROBE && calls == 1);
    } else
#endif
    {
      assert(!calls);
      assert(state == (i == NO_RECEIVER ? OTA_RESIDENT_READY : OTA_RESIDENT_PROBE));
    }
    assert(!writes && !memcmp(before, flash, sizeof(flash)));
  }
#if defined(ZDFU_HAS_NEXT) || defined(ZDFU_SIGNED)
  puts("PASS staged-loader authorization, reset cause, single-use trigger and overlap guards");
#else
  puts("PASS staged loader ignored without successor authorization");
#endif
}

int main(int argc, char **argv) {
  (void)argv;
  assert(fread(install, sizeof(install), 1, stdin) == 1);
  assert(fread(restore, sizeof(restore), 1, stdin) == 1);
  assert(fread(app, sizeof(app), 1, stdin) == 1);
  assert(fread(successor, sizeof(successor), 1, stdin) == 1 && fgetc(stdin) == EOF);
  if (argc == 1) {
    migration(false);
    migration(true);
    rejected_capsules(false);
    rejected_capsules(true);
    routing();
#ifdef ZDFU_SIGNED
    bad_records();
#endif
  }
  loader();
  return 0;
}
