#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ota_layout.h"
#include "ota_delta.h"
#include "ota_rollback_record.h"
#include "sha256.h"

static uint8_t flash[1024 * 1024], nor[8 * 1024 * 1024], image[18013];
static uint32_t gpreg, diagnostics, capacity, bank, erased;
static unsigned probes, closes, journal_erases;
static uint32_t interrupt_at;
static unsigned fail_bank;
static uint32_t fail_phase;
static const unsigned page = MOTA_ROLLBACK_LEGACY_PAGE;

static bool watchdog_ok = true;
bool otah_start_trial_watchdog(void) { return watchdog_ok; }
uint32_t otah_gpregret_get(void) { return gpreg; }
void otah_gpregret_set(uint32_t v) { gpreg = v; }
uint32_t otah_gpregret2_get(void) { return diagnostics; }
void otah_gpregret2_set(uint32_t v) { diagnostics = v; }
bool otah_settings_commit(uint16_t kind, uint16_t crc, uint32_t size) {
  if (kind == fail_bank) return false;
  bank = kind;
  return true;
}
uint16_t otah_crc16(uint32_t address, uint32_t len) { return 42; }
const uint8_t *otah_flash_pointer(uint32_t address, uint32_t n) {
  assert(address <= sizeof(flash) && n <= sizeof(flash) - address);
  return flash + address;
}
void otah_read(uint32_t a, void *out, uint32_t n) { memcpy(out, otah_flash_pointer(a, n), n); }
void otah_erase(uint32_t a) {
  if (a == page) { ++journal_erases; memset(flash + a, 0xff, 4096); return; }
  if (a >= 0xe2000 && a < 0xf4000) {
    assert(bank == 0xff && !(a % 4096) && (a < 0xea000 || a >= 0xed000));
    memset(flash + a, 0xff, 4096);
    return;
  }
  assert(a >= MOTA_NRF52_APP_BASE && a < page && !((a - MOTA_NRF52_APP_BASE) % 4096));
  assert(bank == 0xff);
  memset(flash + a, 0xff, 4096);
  ++erased;
}
void otah_write_words(uint32_t a, const uint32_t *src, uint32_t words) {
  const uint8_t *in = (const uint8_t *)src;
  if (a == page + offsetof(mota_rollback_record_t, phase) && *src == fail_phase) return;
  if (interrupt_at && a == interrupt_at) return;
  for (uint32_t i = 0; i < 4 * words; ++i) flash[a + i] &= in[i];
}
bool ota_qspi_init(void) { ++probes; return true; }
void ota_qspi_deinit(void) { ++closes; }
uint32_t ota_qspi_capacity(void) { return capacity; }
bool ota_qspi_read(uint32_t a, void *out, uint32_t n) {
  if (a > sizeof(nor) || n > sizeof(nor) - a) return false;
  memcpy(out, nor + a, n);
  return true;
}
// No external flash write/erase stub: a bootloader that attempts one cannot link.
#define USB_DESC_VID 0x2886
#define USB_DESC_UF2_PID 0x0057
#if MOTA_TRACKER_SLOT == 0x55
#define DEVICE_NAME "T1KE_DFU"
#else
#define DEVICE_NAME "X1INT_DFU"
#endif
#include "ota_delta.c"
int otah_crc_bound_app_size(uint32_t *size) { return 0; }
int otah_installed_boot_info(bootloader_image_info_t *info) { return 0; }
uint16_t otah_runtime_softdevice_fwid(void) { return 0x0123; }
int otah_mbr_copy_bl(uint32_t source, uint32_t count) { assert(false); return 0; }

static void digest(const uint8_t *bytes, uint32_t n, uint8_t hash[32]) {
  sha256_ctx_t ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, bytes, n);
  sha256_final(&ctx, hash);
}

static mota_rollback_record_t *record(void) { return (mota_rollback_record_t *)(flash + page); }
static void seal(void) { record()->crc32 = mota_rollback_crc(record()); }

static mota_hybrid_handoff_t retained;
static uint32_t reason;
uint32_t otah_resetreas_get(void) { return reason; }
void otah_hybrid_handoff_read(void *dst, uint32_t n) { memcpy(dst, &retained, n); }
void otah_hybrid_handoff_consume(void) { memset(&retained, 0, sizeof retained); }
int otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t n) { assert(0); return 0; }

static const uint32_t chain[] = {871, 6, 385, 32, 9};

// v1 logical layout across non-contiguous physical blocks.
static unsigned write_file(const uint8_t *data, unsigned n) {
  unsigned pos = 0;
  for (unsigned i = 0; i < sizeof(chain) / sizeof(chain[0]); ++i) {
    uint8_t *p = nor + 4096 * (chain[i] + SLOT_CTZ_BASE);
    unsigned skip = i ? (1u + __builtin_ctz(i)) : 0;
    for (unsigned j = 0; j < skip; ++j) memcpy(p + 4*j, &chain[i - (1u << j)], 4);
    unsigned bytes = 4096 - 4*skip;
    if (bytes > n - pos) bytes = n - pos;
    memcpy(p + 4*skip, data + pos, bytes);
    pos += bytes;
    if (pos == n) return chain[i];
  }
  assert(0 && "fixture exceeds physical chain");
  return 0;
}

static unsigned prepare(void) {
  gpreg = diagnostics = erased = probes = closes = interrupt_at = journal_erases = 0;
  bank = 1;
  fail_phase = fail_bank = 0;
  capacity = sizeof(nor);
  memset(flash, 0xff, sizeof(flash));
  memset(nor, 0xff, sizeof(nor));
  for (unsigned i = 0; i < sizeof(image); ++i) image[i] = (uint8_t)(i * 31 + (i >> 8));
  uint32_t vectors[] = {0x20030000, MOTA_NRF52_APP_BASE + 129};
  memcpy(image, vectors, sizeof(vectors));
  uint32_t offset, physical;
#if MOTA_TRACKER_SLOT == 0x55
  offset = physical = 0x600000;
  memcpy(nor, "MCT1SLOT1GD25Q64", 16);
  memcpy(nor + offset, image, sizeof(image));
#else
  offset = write_file(image, sizeof(image));
  physical = chain[0] * 4096;
#endif
  mota_rollback_record_t r = {.magic = MOTA_ROLLBACK_MAGIC, .media = MOTA_TRACKER_SLOT,
      .offset = offset, .previous_size = sizeof(image), .next_size = sizeof(image), .phase = MOTA_SLOT_ARMED};
  digest(image, sizeof(image), r.previous_hash);
  digest(flash + APP_BASE, sizeof(image), r.next_hash);
  memcpy(record(), &r, sizeof(r));
  seal();
  return physical;
}

#if defined(TRACKER_SLOT_DEFLATE)
static unsigned prepare_compressed(void) {
  // zlib level-1 raw DEFLATE stream for 2048 zero bytes.
  static const uint8_t zeros[] = {99,96,24,5,163,33,48,26,2,163,33,48,26,2,163,33,48,26,2,35,45,4,0};
  uint8_t file[sizeof(image) + 32];
  unsigned used = 0;
  prepare();
  memset(image + 2048, 0, 2048);
  for (unsigned i = 0; i < sizeof(image); i += 2048) {
    unsigned n = sizeof(image) - i;
    if (n > 2048) n = 2048;
    const bool raw = (i != 2048);
    const uint16_t header = raw ? 0x8000u | n : sizeof(zeros);
    const uint8_t *data = raw ? image + i : zeros;
    if (!raw) n = sizeof(zeros);
    memcpy(file + used, &header, 2);
    memcpy(file + used + 2, data, n);
    used += 2 + n;
  }
  record()->media = TRACKER_SLOT_DEFLATE;
#if MOTA_TRACKER_SLOT == 0x55
  const uint32_t span = 0x19000u; // three 100 KiB extents, page-aligned but not power-of-two
  const uint32_t inverse = ~span;
  uint32_t offset = TRACKER_NOR_BYTES - 2u * span;
  memset(nor, 0xff, 8192);
  memcpy(nor, "MCT1SLOT2GD25Q64", 16);
  memcpy(nor + 16, &span, 4);
  memcpy(nor + 20, &inverse, 4);
  memcpy(nor + offset, &used, 4);
  memcpy(nor + offset + 4, file, used);
  record()->offset = offset;
  const unsigned physical = offset + 4;
#else
  record()->offset = (used << 11) | write_file(file, used);
  const unsigned physical = chain[0] * 4096u;
#endif
  digest(image, sizeof(image), record()->previous_hash);
  seal();
  return physical;
}
#endif

static void put_crc(void *p, unsigned n) {
  uint32_t sum = ~otafix_crc32_update(0, p, n);
  memcpy((uint8_t *)p + n, &sum, 4);
}

// A minimal real-format InternalFS volume with an atomically published MBS1
// catalog. The two snapshot descriptors bind different live/source hashes.
static ota_slot_catalog_t *setup_named_slots(void) {
  prepare();
  const uint32_t sb[] = {1, 52, UINT32_MAX, UINT32_MAX, 0x0800142e, 2, 3, 128, 224, 0x10001};
  uint8_t *disk = flash + 0xed000;
  memcpy(disk, sb, sizeof(sb));
  memcpy(disk + sizeof(sb), "littlefs", 8);
  put_crc(disk, 48);
  const uint32_t dir[] = {1, 42, UINT32_MAX, UINT32_MAX, 0x0a000811, 6, 104};
  memcpy(disk + 256, dir, sizeof(dir));
  memcpy(disk + 256 + sizeof(dir), "boot_slots", 10);
  put_crc(disk + 256, 38);
  ota_slot_catalog_t c = { .magic = 0x3153424d, .base = APP_BASE, .ceiling = page + PAGE };
  for (unsigned i = 0; i < 2; ++i) {
    c.slots[i].media = MOTA_TRACKER_SLOT;
    c.slots[i].offset = record()->offset + (i ? 0 : 1);
    c.slots[i].size = sizeof(image);
    memcpy(c.slots[i].sha256, i ? record()->previous_hash : record()->next_hash, 32);
  }
  put_crc(&c, sizeof(c) - 4);
  memcpy(disk + 6*128, &c, sizeof(c));
  memset(flash + page, 0xff, PAGE);
  return (ota_slot_catalog_t *)(disk + 6*128);
}

static void check_separate_settings(void) {
  static uint8_t saved[0x7000], active[0x7000];
  for (unsigned cut = 0; cut <= MOTA_SETTINGS_SWAP_STEPS; ++cut) {
    ota_slot_catalog_t *old = setup_named_slots();
    memcpy(flash + 0xe3000, flash + 0xed000, sizeof(saved));
    for (unsigned i = 0; i < sizeof(active); ++i) flash[0xed000 + i] = (i + i / PAGE) & 255;
    memset(flash + 0xea000, 0xa5, 3 * PAGE);
    ota_slot_catalog_t *c = (ota_slot_catalog_t *)((uint8_t *)old - 0xa000);
    assert(!ota_slot_available(1)); // An ordinary copy cannot stand in for MBS3.
    c->magic = 0x3353424d;
    c->ceiling = 0xed000;
    put_crc(c, sizeof(*c) - 4);
    assert(!ota_slot_available(1));
    c->ceiling = 0xd4000;
    put_crc(c, sizeof(*c) - 4);
    memcpy(saved, flash + 0xe3000, sizeof(saved));
    memcpy(active, flash + 0xed000, sizeof(active));
    assert(ota_slot_select(1, false) == OTA_SLOT_REJECTED);
    assert(ota_slot_select(1, true) == OTA_SLOT_ARMED);
    assert(record()->magic == MOTA_SETTINGS_SWAP_MAGIC);
    if (cut < MOTA_SETTINGS_SWAP_STEPS) {
      interrupt_at = page + sizeof(*record()) + 4 * cut;
      ota_delta_check_and_apply();
      assert(bank == 0xff && record()->phase == MOTA_SLOT_COPYING && !erased);
      gpreg = interrupt_at = 0;
    }
    assert(ota_delta_check_and_apply() && !memcmp(flash + APP_BASE, image, sizeof(image)));
    assert(!memcmp(saved, flash + 0xed000, sizeof(saved)));
    assert(!memcmp(active, flash + 0xe3000, sizeof(active)));
    for (unsigned i = 0xea000; i < 0xed000; ++i) assert(flash[i] == 0xa5);
    for (unsigned i = 0xe2000; i < 0xe3000; ++i) assert(flash[i] == 0xff);
    assert(ota_slot_available(1));
    old->crc ^= 1;
    assert(!ota_slot_available(1));
  }
}

static void check_named_slots(void) {
  ota_slot_catalog_t *catalog = setup_named_slots();
  assert(ota_slot_available(0) && ota_slot_available(1) && !ota_slot_available(2));
  assert(ota_slot_select(0, true) == OTA_SLOT_CURRENT && !erased);
  assert(ota_slot_select(1, true) == OTA_SLOT_ARMED && !erased && record()->phase == MOTA_SLOT_ARMED);
  assert(ota_slot_select(0, true) == OTA_SLOT_REJECTED);
  assert(ota_delta_check_and_apply() && !memcmp(flash + APP_BASE, image, sizeof(image)));
  assert(ota_slot_select(1, true) == OTA_SLOT_CURRENT);
  setup_named_slots();
  interrupt_at = page; // Power cut before the final magic word.
  assert(ota_slot_select(1, true) == OTA_SLOT_REJECTED && !ota_rollback_pending());
  interrupt_at = 0;
  memset(flash + page + 24, 0xff, sizeof(*record()) - 24); // Also lose the tail of the body.
  assert(ota_slot_select(1, true) == OTA_SLOT_ARMED && !journal_erases && !erased);
  setup_named_slots();
  flash[page+10] = 0xfe; // Foreign data in an otherwise empty page.
  assert(ota_slot_select(1, true) == OTA_SLOT_REJECTED && flash[page+10] == 0xfe && !journal_erases);
  catalog = setup_named_slots();
  catalog->slots[1].size = 0;
  put_crc(catalog, sizeof(*catalog)-4);
  assert(!ota_slot_available(1) && ota_slot_select(1, true) == OTA_SLOT_REJECTED && !erased);
  setup_named_slots();
  flash[APP_BASE+32] ^= 1;
  assert(ota_slot_select(1, true) == OTA_SLOT_REJECTED && !erased);
  flash[page+1024] = 0;
  assert(ota_slot_select(1, false) == OTA_SLOT_REJECTED && !erased);
  flash[page+1024] = 0xff;
  assert(ota_slot_select(1, false) == OTA_SLOT_ARMED && record()->phase == MOTA_SLOT_RECOVER_ARMED);
  assert(ota_delta_check_and_apply() && !memcmp(flash + APP_BASE, image, sizeof(image)));
  setup_named_slots();
  assert(ota_slot_select(1, false) == OTA_SLOT_ARMED);
  capacity = 0;
  assert(!ota_delta_check_and_apply() && !erased && record()->phase == MOTA_ROLLBACK_FAILED);
}

static void prepare_trial(void) {
  ota_slot_catalog_t *catalog = setup_named_slots();
  // A fits in one block and has real Cortex-M vectors. B is the multi-page
  // image in the discontiguous fixture or the T1000's separate NOR extent.
  ota_catalog_slot_t *a = &catalog->slots[0], *b = &catalog->slots[1];
  a->size = 512;
  memcpy(flash + APP_BASE, image, a->size);
  flash[APP_BASE + 256] ^= 1;
  digest(flash + APP_BASE, a->size, a->sha256);
#if MOTA_TRACKER_SLOT == 0x55
  a->offset = 0x500000;
  memcpy(nor + a->offset, flash + APP_BASE, a->size);
#else
  a->offset = 500;
  memcpy(nor + a->offset * 4096, flash + APP_BASE, a->size);
#endif
  put_crc(catalog, sizeof(*catalog)-4);
  mota_rollback_record_t r = {.magic = MOTA_SLOT_TRIAL_MAGIC, .media = a->media, .offset = a->offset,
    .previous_size = a->size, .next_size = b->size, .phase = MOTA_ROLLBACK_READY};
  memcpy(r.previous_hash, a->sha256, 32);
  memcpy(r.next_hash, b->sha256, 32);
  memcpy(record(), &r, sizeof(r));
  seal();
}

static void expect_result(uint8_t outcome, uint8_t reason) {
  assert((dfu_result_read(&dfu_result) & 0xffff) == (uint32_t)((DFU_DIAG_MOTA << 12) | (outcome << 8) | reason));
}

static void check_automatic_trial(void) {
  prepare_trial();
  assert(ota_rollback_pending() && ota_delta_check_and_apply() && bank == 1);
  assert(record()->phase == MOTA_ROLLBACK_TRIAL && !memcmp(flash + APP_BASE, image, sizeof(image)));
  expect_result(DFU_TRIAL, 0);
  assert(!ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_RUNNING);
  assert(rollback_phase(page, MOTA_ROLLBACK_DONE));  // Candidate passed startup.
  assert(!ota_rollback_pending() && !ota_delta_check_and_apply());
  assert(ota_slot_select(0, true) == OTA_SLOT_REJECTED);  // Preserve unpromoted DONE across a reset.
  assert(rollback_phase(page, MOTA_SLOT_PROMOTED));  // Catalog was promoted by the app.
  assert(ota_slot_select(0, true) == OTA_SLOT_ARMED);
  prepare_trial();
  assert(ota_delta_check_and_apply() && !ota_delta_check_and_apply());
  assert(ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_FAILED && bank == 1);
  assert(region_hash_valid(APP_BASE, record()->previous_size, record()->previous_hash, false, UINT32_MAX));
  expect_result(DFU_ROLLED_BACK, 1);
  prepare_trial();
  interrupt_at = APP_BASE + PAGE;
  assert(ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_INSTALLING && bank == 0xff);
  interrupt_at = 0;
  assert(ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_FAILED && bank == 1);
  expect_result(DFU_ROLLED_BACK, 2);
  prepare_trial();
  flash[APP_BASE + 256] ^= 1;
  assert(!ota_delta_check_and_apply() && !erased && record()->phase == MOTA_ROLLBACK_FAILED);
  prepare_trial();
  ota_slot_catalog_t *catalog = (ota_slot_catalog_t *)(flash + 0xed000 + 6*128);
  catalog->slots[0].offset++;
  put_crc(catalog, sizeof(*catalog)-4);
  assert(!ota_delta_check_and_apply() && !erased && record()->phase == MOTA_ROLLBACK_FAILED);
  prepare_trial();
  assert(ota_delta_check_and_apply() && !ota_delta_check_and_apply());
  capacity = 0;  // Restore medium disappeared after B started.
  uint32_t before = erased;
  assert(ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_FAILED && bank == 1);
  assert(erased == before && !memcmp(flash + APP_BASE, image, sizeof(image)) && gpreg == DFU_MAGIC_OTA_RESET);
  expect_result(DFU_REJECTED, 0xAD);
  capacity = sizeof(nor);
  gpreg = 0;
  assert(!ota_rollback_pending());
  prepare_trial();
  fail_phase = MOTA_ROLLBACK_FAILED;
  assert(!ota_rollback_cancel() && ota_rollback_pending());
  fail_phase = 0;
  assert(ota_rollback_cancel() && !ota_rollback_pending());
  prepare_trial();
  fail_bank = 0xff;
  assert(ota_delta_check_and_apply() && !erased && bank == 1 && diagnostics == 0xADu && gpreg == DFU_MAGIC_OTA_RESET);
  prepare_trial();
  fail_bank = 1;
  assert(ota_delta_check_and_apply() && bank == 0xff && record()->phase == MOTA_ROLLBACK_INSTALLING);
  prepare_trial();
  fail_phase = MOTA_ROLLBACK_TRIAL;
  assert(ota_delta_check_and_apply() && bank == 1 && record()->phase == MOTA_ROLLBACK_INSTALLING);
  assert(diagnostics == 0xADu && gpreg == DFU_MAGIC_OTA_RESET);
  prepare_trial();
  record()->next_hash[0] ^= 1;
  seal();
  assert(!ota_delta_check_and_apply() && !erased && record()->phase == MOTA_ROLLBACK_FAILED);
  prepare_trial();
  assert(ota_delta_check_and_apply());
  watchdog_ok = false;
  assert(ota_delta_check_and_apply() && record()->phase == MOTA_ROLLBACK_FAILED && bank == 1);
  watchdog_ok = true;
}
// The file is fragmented on both trackers. T1000-E block zero starts after
// the two guard sectors and label, while X1 uses the entire LittleFS chip.
static void check_tracker_stage(void) {
  enum { prefix = sizeof(mota_fixed_header_t) + 4 * ((sizeof(image) + 1023) / 1024),
         total = prefix + sizeof(image) + sizeof(TRAILER) };
  static uint8_t container[total];
  for (unsigned scenario = 0; scenario <= (SLOT_CTZ_BASE ? 8u : 6u); ++scenario) {
    prepare();
    memset(flash, 0xff, sizeof(flash)); // no pending slot request
    mota_fixed_header_t h = {.format_ver = 2, .hash_algo = 0x12, .block_size_log2 = 10,
                             .flags = MFLAG_FULL | MFLAG_SIGNED, .codec_id = CODEC_FULL};
    if (scenario == 1) h.flags = MFLAG_FULL;
    memcpy(h.magic, MAGIC, sizeof(h.magic));
    uint32_t n = total, bytes = sizeof(image);
    memcpy(h.total, &n, 4);
    memcpy(h.image_size, &bytes, 4);
    memcpy(h.payload_size, &bytes, 4);
    digest(image, bytes, h.image_hash);
    memcpy(container, &h, sizeof(h));
    memcpy(container + prefix, image, bytes);
    memcpy(container + prefix + bytes, TRAILER, sizeof(TRAILER));
    uint8_t sha[32];
    digest(container, total, sha);
    if (scenario != 2) memcpy(container + offsetof(mota_fixed_header_t, approval), APRV, 4);
    if (scenario == 3) container[prefix + 50] ^= 1;
    uint32_t head = write_file(container, total);
#if SLOT_CTZ_BASE == 3u
    uint32_t end = 0x500000u, inverse = ~end;
    memcpy(nor + 8192u, "MCT1BOOK1GD25Q64", 16);
    memcpy(nor + 8208u, &end, 4);
    if (scenario != 7) memcpy(nor + 8212u, &inverse, 4);
    if (scenario == 8) {
      // A complete, correctly hashed last block in the first raw slot must fail.
      memcpy(nor + end, nor + (head + SLOT_CTZ_BASE) * 4096u, 4096u);
      head = end / 4096u - SLOT_CTZ_BASE;
    }
#endif
    mota_hybrid_handoff_encode(&retained, total, head, total, 0, sha);
    retained.reserved = scenario == 4 ? (MOTA_TRACKER_SLOT ^ 3u) : MOTA_TRACKER_SLOT;
    retained.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&retained, 64);
    retained.crc32_inv = ~retained.crc32;
    if (scenario == 5) memcpy(nor + (head + SLOT_CTZ_BASE) * 4096u, &head, 4);
    reason = scenario == 6 ? 0 : MOTA_RESETREAS_SOFTWARE;
    gpreg = GPREGRET_OTA_APPLY;
    diagnostics = GPREGRET2_OTA_STAGE_HYBRID;
    bool applied = ota_delta_check_and_apply();
    assert(!gpreg && !retained.container_total && closes == probes);
    if (scenario == 0 || scenario == 1) {
      assert(applied && bank == 1 && erased == 5 && !memcmp(flash + APP_BASE, image, bytes));
    } else {
      assert(!applied && bank == 1 && !erased);
    }
    assert(!journal_erases);
  }
}

int main(void) {
  check_tracker_stage();
  check_automatic_trial();
  check_named_slots();
  check_separate_settings();
  prepare();
  assert(ota_rollback_pending() && ota_delta_check_and_apply());
  assert(record()->phase == MOTA_ROLLBACK_DONE && bank == 1 && erased == 5);
  assert(!memcmp(flash + APP_BASE, image, sizeof(image)) && probes == 1 && closes == 1);

  uint32_t physical = prepare();
  nor[physical + 32] ^= 1; // changed source
  assert(!ota_delta_check_and_apply() && !erased && bank == 1 && closes == 1);
  prepare();
  flash[APP_BASE] ^= 1; // radio changed since the request was sealed
  assert(!ota_delta_check_and_apply() && !erased && closes == 1);
  prepare();
  capacity /= 2;
  assert(!ota_delta_check_and_apply() && !erased && closes == 1);
  prepare();
  record()->media = 0x51; // ordinary raw mOTA never selects this source
  seal();
  assert(!ota_rollback_pending() && !ota_delta_check_and_apply() && !probes && !erased);
  prepare();
  record()->phase = MOTA_ROLLBACK_INSTALLING;
  assert(!ota_rollback_pending() && !ota_delta_check_and_apply() && !probes && !erased);
  prepare();
#if MOTA_TRACKER_SLOT == 0x55
  nor[8191] = 0; // old filesystem next to an otherwise matching owner marker
#else
  memcpy(nor + record()->offset * 4096, &record()->offset, 4); // cyclic CTZ list
#endif
  assert(!ota_delta_check_and_apply() && !erased && bank == 1 && closes == 1);
  prepare();
  record()->offset += MOTA_TRACKER_SLOT == 0x55 ? 4096u : 2048u;
  seal();
  assert(!ota_delta_check_and_apply() && !erased);
  prepare();
  interrupt_at = APP_BASE + 4096;
  assert(ota_delta_check_and_apply() && gpreg == DFU_MAGIC_OTA_RESET && erased > 0 && record()->phase == MOTA_SLOT_COPYING);
  assert(bank == 0xff);
  gpreg = interrupt_at = 0; // next reset, same source
  assert(ota_delta_check_and_apply() && bank == 1 && record()->phase == MOTA_ROLLBACK_DONE);
  assert(!memcmp(flash + APP_BASE, image, sizeof(image)));
#if defined(TRACKER_SLOT_DEFLATE)
  prepare_compressed();
  interrupt_at = APP_BASE + 4096;
  assert(ota_delta_check_and_apply() && gpreg == DFU_MAGIC_OTA_RESET && record()->phase == MOTA_SLOT_COPYING);
  gpreg = interrupt_at = 0;
  assert(ota_delta_check_and_apply() && !memcmp(flash + APP_BASE, image, sizeof(image)));
  assert(record()->phase == MOTA_ROLLBACK_DONE && bank == 1);
  physical = prepare_compressed();
  nor[physical + 2052u] = 0xff; // illegal DEFLATE block type
  assert(!ota_delta_check_and_apply() && !erased && bank == 1);
  prepare_compressed();
#if MOTA_TRACKER_SLOT == 0x55
  ++nor[record()->offset];
#else
  record()->offset += (1u << 11); // authenticated source must end exactly after the final frame
#endif
  seal();
  assert(!ota_delta_check_and_apply() && !erased && bank == 1);
  physical = prepare_compressed();
  nor[physical + 1u] = 0xff; // raw frame length exceeds the decoded limit
  assert(!ota_delta_check_and_apply() && !erased && bank == 1);
#if MOTA_TRACKER_SLOT == 0x55
  prepare_compressed();
  nor[20] ^= 1; // torn geometry
  assert(!ota_delta_check_and_apply() && !erased);
  prepare_compressed();
  record()->offset += 4096; // points inside the published file, not an extent base
  seal();
  assert(!ota_delta_check_and_apply() && !erased);
  prepare();
  record()->media = TRACKER_SLOT_DEFLATE; // V1 store cannot be reinterpreted as V2
  seal();
  assert(!ota_delta_check_and_apply() && !erased);
#endif
#endif
  return 0;
}
