// Exercise both engines in one loader, with one flash, medium and RAM arena.
#include <assert.h>
#include <setjmp.h>
#define main external_suite
#include "sd_apply_test.c"
#undef main
#define BASE MOTA_NRF52_APP_BASE
#if defined(MOTA_SD_CARD)
  #define MEDIA SD_CARD
  #define MODE WB_SD
#else
  #define MEDIA QSPI_FLASH
  #define MODE GPREGRET2_OTA_STAGE_QSPI
#endif
bool otah_start_trial_watchdog(void) { return true; }
void otafix_watchdog_feed(void) {}
#define rd otah_read
static jmp_buf cut_power;
static unsigned reset_at, events;
static void boundary(void) {
  if (++events == reset_at) longjmp(cut_power, 1);
}
static bool erase(unsigned addr) {
  assert(!(addr % WB_PAGE) && (addr == 0xff000 || (addr >= BASE && addr < WB_END)));
  memset(FLASH + addr, 0xff, WB_PAGE / 2);
  boundary();
  memset(FLASH + addr + WB_PAGE / 2, 0xff, WB_PAGE / 2);
  boundary();
  return true;
}
static bool program(unsigned addr, const void *src, unsigned n) {
  assert(!(n % 4));
  assert(addr + n <= sizeof FLASH);
  for (unsigned i = 0; i < n; ++i) {
    if (i == n / 2) boundary();
    FLASH[addr+i] &= ((const uint8_t *)src)[i];
  }
  boundary();
  return !memcmp(FLASH + addr, src, n);
}
static unsigned live_size(void) { return g_size; }
static bool finish(unsigned n) {
  memcpy(FLASH + 0xff008, &n, 4);
  boundary();
  FLASH[0xff004] = 0;
  boundary();
  FLASH[0xff000] = 1;
  boundary();
  g_size = n;
  g_crc = 0x1234;
  ++g_settings_writes;
  g_bank0 = BANK_VALID_APP_V;
  return true;
}
static unsigned media_open(unsigned mode) { return mode == MODE ? sizeof MEDIA / 512 : 0; }
static void media_close(unsigned mode) {}
static bool io(unsigned mode, unsigned sector, wb_block *block, bool write) {
  assert(mode == MODE && sector >= 4096 && sector <= sizeof MEDIA / 512 - 8);
  if (write) memcpy(MEDIA + sector * 512, block, sizeof *block);
  else memcpy(block, MEDIA + sector * 512, sizeof *block);
  return true;
}
#include "whole_bank.c"

// Stop at each simulated program/erase boundary, including torn writes.
// A second pass interrupts the recovery itself after losing the primary.
static void reboot(void) {
  checkpoint_at = 0;
  memset(&r, 0, sizeof r);
  memset(&ota_work, 0, sizeof ota_work);
  memset(&ota_cache, 0, sizeof ota_cache);
}

static void checkpoint_bounds(void) {
  const unsigned upper = 0xec000;
  uint8_t low_page[WB_PAGE], high_page[WB_PAGE];
  assert(wb_live());
  memcpy(low_page, FLASH + WB_SETUP, WB_PAGE);
  memcpy(high_page, FLASH + upper, WB_PAGE);
  memset(FLASH + WB_SETUP, 255, WB_PAGE);
  memset(FLASH + upper, 255, WB_PAGE);
  // The shifted source extends past the low journal. A container or
  // unrelated settings in the high page must make installation fail.
  const unsigned used = WB_SETUP + 1 - BASE;
  assert(!wb_reserve(used, 0, upper));
  assert(wb_reserve(used, 0, upper + WB_PAGE) && checkpoint_at == upper + 128);
  FLASH[upper + WB_PAGE - 1] = 0;
  assert(!wb_reserve(used, 0, WB_END) && !checkpoint_at);
  assert(FLASH[upper + WB_PAGE - 1] == 0 && wb_live());
  // A trial may use the first entry. Its rollback can still commit.
  memset(FLASH + upper, 0xa5, 128);
  FLASH[upper + 128] = 0;
  assert(wb_reserve(used, upper, WB_END) && checkpoint_at == upper + 2176);
  FLASH[upper + 2176] = 0;
  assert(!wb_reserve(used, upper, WB_END) && !checkpoint_at);
  // A new app-side READY write can retain BOTH spent records after an
  // interrupted update and its rollback. Reclaim before INSTALLING.
  mota_rollback_record_t fresh = {.magic = MOTA_ROLLBACK_MAGIC, .phase = MOTA_ROLLBACK_READY};
  memcpy(FLASH + upper, &fresh, sizeof fresh);
  assert(prepare_map_journal(upper));
  assert(!memcmp(&fresh, FLASH + upper, sizeof fresh));
  assert(wb_reserve(used, upper, WB_END) && checkpoint_at == upper + 128);
  FLASH[checkpoint_at] = 0;
  assert(wb_reserve(used, upper, WB_END) && checkpoint_at == upper + 2176);
  assert(wb_live());
  memcpy(FLASH + WB_SETUP, low_page, WB_PAGE);
  memcpy(FLASH + upper, high_page, WB_PAGE);
}

static void interrupted_commit(unsigned journal) {
  static uint8_t primary[WB_PAGE], scratch[WB_PAGE];
  static uint8_t broken[WB_PAGE], sealed[WB_PAGE];
  const volatile unsigned page = journal ? journal : WB_SETUP;
  assert(wb_live());
  const wb_record original = r;
  uint8_t hash[32];
  const unsigned size = g_size;
  sha256_bytes(FLASH + BASE, size, hash);
  memcpy(primary, FLASH + 0xff000, WB_PAGE);
  memcpy(scratch, FLASH + page, WB_PAGE);
  const unsigned char setting = FLASH[WB_END - 1];
  memset(FLASH + page, 255, WB_PAGE);
  if (journal) memset(FLASH + page, 0xa5, 128);
  assert(wb_reserve(size, journal, WB_END));
  assert(checkpoint_at == page + 128);
  assert(wb_invalidate());
  events = 0;
  assert(wb_commit_app(size, hash));
  const unsigned writes = events;
  for (volatile unsigned i = 1; i <= writes; ++i) {
    memcpy(FLASH + 0xff000, primary, WB_PAGE);
    memset(FLASH + page + 128, 255, WB_PAGE - 128);
    reboot();
    assert(wb_reserve(size, journal, WB_END) && wb_invalidate());
    events = 0;
    reset_at = i;
    if (!setjmp(cut_power)) {
      wb_commit_app(size, hash);
      assert(0);
    }
    reset_at = 0;
    reboot();
    if (empty_region(0xff000, WB_PAGE)) {
      memcpy(broken, FLASH + 0xff000, WB_PAGE);
      memcpy(sealed, FLASH + page, WB_PAGE);
    }
    assert(wb_recover() && wb_recover());
    assert(wb_live() && !memcmp(&original, &r, sizeof r));
    assert(wb_app_matches(size, hash) && FLASH[WB_END - 1] == setting);
    if (journal) for (unsigned j = 0; j < 128; j++) assert(FLASH[page+j] == 0xa5);
  }
  // A bad checkpoint or a different image cannot authorize the app.
  memcpy(FLASH + 0xff000, broken, WB_PAGE);
  memcpy(FLASH + page, sealed, WB_PAGE);
  FLASH[BASE + 12] ^= 1;
  assert(wb_recover() && !wb_live() && empty_region(0xff000, WB_PAGE));
  FLASH[BASE + 12] ^= 1;
  FLASH[page + 160] ^= 1;
  assert(wb_recover() && !wb_live() && empty_region(0xff000, WB_PAGE));
  FLASH[page + 160] ^= 1;
  events = 0;
  assert(wb_recover() && wb_live());
  const unsigned retries = events;
  assert(retries > 0);
  for (volatile unsigned i = 1; i <= retries; ++i) {
    memcpy(FLASH + 0xff000, broken, WB_PAGE);
    memcpy(FLASH + page, sealed, WB_PAGE);
    reboot();
    events = 0;
    reset_at = i;
    if (!setjmp(cut_power)) {
      wb_recover();
      assert(0);
    }
    reset_at = 0;
    reboot();
    assert(wb_recover() && wb_live() && !memcmp(&original, &r, sizeof r));
    assert(wb_app_matches(size, hash) && FLASH[WB_END - 1] == setting);
    if (journal) for (unsigned j = 0; j < 128; j++) assert(FLASH[page+j] == 0xa5);
  }
  memcpy(FLASH + page, scratch, WB_PAGE);
  memcpy(FLASH + 0xff000, primary, WB_PAGE);
  assert(stream(original.slot ^ 1, VERIFY));
  printf(STORE_NAME " journal %x: %u OTA cuts and %u recovery cuts passed\n", journal, writes, retries);
}

// The committed detools vector is synthetic (no ARM vectors). Verify
// exact output, the live descriptor and the still-restorable peer.
static void paired_delta(void) {
  uint8_t *base, *delta, *expected;
  const unsigned length = load("vectors/base.img", &base);
  const unsigned bytes = load("vectors/delta.mota", &delta);
  const unsigned result = load("vectors/new.img", &expected);
  assert(wb_live());
  const wb_record before = r;
  const uint8_t setting = FLASH[WB_END - 1];
  const unsigned peer = before.slot ^ 1;
  assert(stream(peer, VERIFY));
  memset(FLASH + BASE, 255, WB_SETUP - BASE);
  memcpy(FLASH + BASE, base, length);
  g_size = length;
  g_gpregret = GPREGRET_OTA_APPLY;
  g_gpregret2 = MODE;
  g_app_write_while_valid = g_settings_writes = 0;
  g_sd_init_calls = g_sd_deinit_calls = 0;
  g_qspi_init_calls = g_qspi_deinit_calls = 0;
  assert(stage_external_mota(delta, bytes));
  assert(ota_delta_check_and_apply() && result_ok(true, expected, result));
  assert(wb_live() && !memcmp(&r, &before, sizeof r) && stream(peer, VERIFY));
  assert(setting == FLASH[WB_END - 1]);
  // Reproduce app-side updates which preserve the page tail. Run a genuine
  // in-place install, then model the unconfirmed trial and do it again.
  const unsigned journal = MOTA_ROLLBACK_EXPANDED_PAGE;
  enum { backup = 0x180000 };
  uint8_t old[WB_PAGE];
  memcpy(old, FLASH + journal, WB_PAGE);
  memset(FLASH + journal, 255, WB_PAGE);
  mota_rollback_record_t record = {
    .magic = MOTA_ROLLBACK_MAGIC, .phase = MOTA_ROLLBACK_READY, .media = MODE,
    .previous_size = length, .next_size = result,
    .offset = MODE == WB_SD ? backup / 512 : backup
  };
  sha256_bytes(base, length, record.previous_hash);
  sha256_bytes(expected, result, record.next_hash);
  record.crc32 = mota_rollback_crc(&record);
  memcpy(MEDIA + backup, base, length);
  for (unsigned round = 0; round != 3; round++) {
    memcpy(FLASH + BASE, base, length);
    memcpy(FLASH + journal, &record, sizeof record);
    if (round) assert(!wb_reserve(result, journal, WB_END));
    reboot();
    rollback_armed_page = 0;
    g_gpregret = GPREGRET_OTA_APPLY;
    g_gpregret2 = MODE;
    g_size = length;
    assert(stage_external_mota(delta, bytes));
    assert(ota_delta_check_and_apply());
    assert(!memcmp(FLASH + BASE, expected, result) && g_size == result);
    assert(wb_live() && !memcmp(&before, &r, sizeof r));
    assert(rollback_record_at(journal)->phase == MOTA_ROLLBACK_DONE);
    // Synthetic firmware omits the health marker. Reproduce the RUNNING
    // state of a real unconfirmed update before resetting the processor.
    record.phase = MOTA_ROLLBACK_RUNNING;
    memcpy(FLASH + journal, &record, sizeof record);
    reboot();
    rollback_armed_page = 0;
    g_gpregret = 0;
    assert(ota_delta_check_and_apply());
    assert(!memcmp(FLASH + BASE, base, length) && g_size == length);
    assert(wb_live() && !memcmp(&before, &r, sizeof r));
    assert(rollback_record_at(journal)->phase == MOTA_ROLLBACK_DONE);
    record.phase = MOTA_ROLLBACK_READY;
  }
  assert(stream(peer, VERIFY));
  memcpy(FLASH + journal, old, WB_PAGE);
  puts(STORE_NAME " three consecutive updates and rollbacks retained both slots");
  free(base);
  free(delta);
  free(expected);
  puts(STORE_NAME " paired delta retained the map and peer");
}

int main(void) {
  if (external_suite(1, NULL)) return 1;
  uint32_t size, total;
  uint8_t *image = make_large_image(&size);
  uint8_t *full = make_full_mota(image, size, &total);
  reset_device(image, size);
  FLASH[BASE + 64] ^= 1;
  FLASH[WB_END - 1] = 0xa1;
  memset(&r, 0, sizeof r);
  r.map.magic = WB_PLAN;
  r.map.base = BASE;
  r.map.medium = MODE;
  r.slot = 1;
  for (unsigned i = 0; i < 2 * WB_BLOCKS; ++i) {
    unsigned slot = i / WB_BLOCKS, b = i % WB_BLOCKS;
    unsigned sector = wb_raw_page(sizeof MEDIA, slot, b) / 512;
    r.map.sector[slot][b] = sector;
    wb_cookie tag = wb_tag(&r.map, slot, b);
    memcpy(MEDIA + sector * 512, &tag, sizeof tag);
  }
  assert(stream(0, SAVE) && stream(0, VERIFY));
  r.crc = wb_crc(&r, offsetof(wb_record, crc));
  memcpy(FLASH + WB_CONTROL, &r, sizeof r);
  FLASH[WB_END - 1] = 0xb2;
  assert(stage_external_mota(full, total));
  assert(ota_delta_check_and_apply() && result_ok(true, image, size));
  assert(wb_live() && r.slot == 1 && FLASH[WB_END - 1] == 0xb2);
  for (unsigned slot = 0; slot < 2; ++slot) {
    assert(ota_slot_select(slot, true) == OTA_SLOT_ARMED);
    assert(ota_delta_check_and_apply() && wb_live() && r.slot == slot);
    assert(FLASH[WB_END - 1] == (slot ? 0xb2 : 0xa1));
    assert(FLASH[BASE + 64] == (image[64] ^ !slot));
  }
  assert(g_size == size && !memcmp(FLASH + BASE, image, size));
#ifdef MOTA_QSPI_FLASH
  // A small raw NOR can put a rollback in the stale active payload,
  // between ownership cookies. Corruption must prevent a destructive copy.
  const uint32_t page = MOTA_ROLLBACK_EXPANDED_PAGE;
  mota_rollback_record_t rec = {
    .magic = MOTA_ROLLBACK_MAGIC, .phase = MOTA_ROLLBACK_RUNNING,
    .previous_size = size, .next_size = size, .media = MODE,
    .offset = WB_ROLLBACK_BASE(1)
  };
  sha256_bytes(image, size, rec.previous_hash);
  for (unsigned i = 1, done = 0; done < size; ++i) {
    const unsigned max = sizeof(wb_io_block.data);
    const unsigned n = size - done < max ? size - done : max;
    memcpy(MEDIA + wb_raw_page(sizeof MEDIA, 1, i) + sizeof(wb_cookie), image + done, n);
    done += n;
  }
  FLASH[BASE + 127] ^= 1;
  sha256_bytes(FLASH + BASE, size, rec.next_hash);
  rec.crc32 = mota_rollback_crc(&rec);
  memcpy(FLASH + page, &rec, sizeof rec);
  assert(!ota_slot_available(0));
  unsigned broken = wb_raw_page(sizeof MEDIA, 1, 10) + 65;
  MEDIA[broken] ^= 0x80;
  uint32_t pos;
  assert(!rollback_source(MODE, rec.offset, size, rec.previous_hash, &pos));
  assert(!memcmp(FLASH + page, &rec, sizeof rec) && FLASH[BASE + 127] != image[127]);
  MEDIA[broken] ^= 0x80;
  assert(rollback_source(MODE, rec.offset, size, rec.previous_hash, &pos));
  assert(!staged_read_raw(WB_ROLLBACK_BASE(1) + WB_BLOCKS * WB_PAGE, &pos, 4));
  g_gpregret = 0;
  assert(ota_delta_check_and_apply() && !memcmp(FLASH + BASE, image, size));
  assert(wb_live() && r.slot == 1 && FLASH[WB_END - 1] == 0xb2);
  assert(ota_slot_select(0, true) == OTA_SLOT_ARMED && ota_delta_check_and_apply());
  assert(wb_live() && r.slot == 0 && FLASH[WB_END - 1] == 0xa1);
  puts("QSPI tagged rollback and subsequent slot selection passed");
#endif
  paired_delta();
  checkpoint_bounds();
  interrupted_commit(0);
  interrupted_commit(0xec000);
  free(image);
  free(full);
  puts(STORE_NAME " LoRa update, A/B round trip and settings passed");
}
