// Link the production transition logic over a byte-addressed NOR flash model.
// The fixture input consists of the app and the two pre-authorized packages.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ota_delta.c"

static uint8_t flash[0x100000], snapshot[sizeof(flash)];
static uint8_t container[152354];
static bool installing_s140;
static unsigned request, result, reason, writes, cut, faults, bound, live_size;
static jmp_buf power_cut;
#ifdef MOTA_GP37_RECOVERY
static bool reject_commit;
uint16_t otah_crc16(uint32_t addr, uint32_t len) {
  assert(addr == APP_BASE && len == live_size);
  return 0x1234;
}
bool otah_settings_commit(uint16_t bank, uint16_t crc, uint32_t size) {
  assert(bank == BANK_VALID_APP_V && crc == 0x1234 && size == live_size);
  ++writes;
  return !reject_commit;
}
#endif

void otah_read(uint32_t addr, void *dst, uint32_t size) {
  assert(addr <= sizeof(flash) && size <= sizeof(flash) - addr);
  memcpy(dst, flash + addr, size);
}

void otah_erase(uint32_t addr) {
  assert(addr >= 0x1000 && addr < 0x26000 && !(addr & 4095));
  if (installing_s140) assert(addr < 0x0E000);
  if (++writes == cut) {
    memset(flash + addr, 255, PAGE / 2);
    longjmp(power_cut, 1);
  }
  memset(flash + addr, 255, PAGE);
  if (faults) {
    flash[addr] = 0;
    --faults;
  }
}

void otah_write_words(uint32_t addr, const uint32_t *data, uint32_t n) {
  assert(!(addr & 3u));
  if (installing_s140 && addr < APP_BASE) assert(addr + 4u * n <= 0x0E000);
  assert((addr >= RESIDENT_START && addr + 4 * n <= APP_BASE) ||
         (addr >= RESIDENT_LOG_START && addr + 4 * n <= RESIDENT_LOG_START + RESIDENT_LOG_COUNT * 16));
  bool const interrupt = ++writes == cut;
  for (uint32_t i = 0; i < (interrupt ? 2u : 4u) * n; ++i) flash[addr + i] &= ((const uint8_t *)data)[i];
  if (interrupt) longjmp(power_cut, 1);
  if (addr < APP_BASE && faults) {
    flash[addr] ^= 1;
    --faults;
  }
}

uint32_t otah_resetreas_get(void) { return reason; }
uint32_t otah_gpregret_get(void) { return request; }
void otah_gpregret_set(uint32_t value) { request = value; }
uint32_t otah_gpregret2_get(void) { return result; }
void otah_gpregret2_set(uint32_t value) { result = value; }
int otah_crc_bound_app_size(uint32_t *size) { *size = bound; return 1; }
int otah_hybrid_ram_read(uint32_t offset, void *dst, uint32_t len) { abort(); }

// Resident transfers always use internal staging, including dual-store boards.
#if defined(MOTA_SD_CARD)
bool ota_sd_read_bytes(uint32_t sector, uint32_t offset, void *dst, uint32_t len) { abort(); }
#endif
#if defined(MOTA_QSPI_FLASH)
bool ota_qspi_read(uint32_t offset, void *dst, uint32_t len) { abort(); }
#endif

static void load(const char *path, uint8_t *dst, uint32_t size) {
  FILE *in = fopen(path, "rb");
  assert(in && fread(dst, 1, size, in) == size && fgetc(in) == EOF);
  fclose(in);
}

static void start(unsigned cmd, unsigned reset) {
  request = cmd;
  reason = reset;
  writes = cut = faults = result = 0;
  bound = live_size;
}

#if defined(MOTA_GP37)
static int valid_map(uint32_t suffix, uint16_t map) {
  const uint8_t hash[32] = {0};
  mota_hybrid_handoff_t handoff;
  const uint32_t prefix = 92u * 1024u;
  mota_hybrid_handoff_encode(&handoff, prefix + suffix, 0xD6000u, prefix, suffix, hash);
  handoff.reserved = map;
  handoff.crc32 = mota_hybrid_handoff_crc32((const uint8_t *)&handoff,
                                            offsetof(mota_hybrid_handoff_t, crc32));
  handoff.crc32_inv = ~handoff.crc32;
  return mota_hybrid_handoff_valid(&handoff);
}
#endif

static void check_boot(bool sd) {
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes);
#if defined(MOTA_GP37)
#if defined(MOTA_GP37_FIELD)
  assert(ota_resident_paired());
#endif
#ifdef MOTA_GP37_RECOVERY
  assert(ota_resident_dispatch() == (sd ? GP37_SD_ACTIVE : 0));
  start(GP37_LOAN_REQUEST, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && !request);
  assert(ota_resident_dispatch() == (sd ? GP37_LOAN_ACTIVE : 0));
  for (unsigned trigger = GP37_RELEASE_REQUEST; trigger <= GP37_LOAN_REQUEST; ++trigger) {
    start(trigger, trigger == GP37_LOAN_REQUEST ? 0 : MOTA_RESETREAS_SOFTWARE);
    assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && !request);
    assert(ota_resident_dispatch() == (sd ? GP37_SD_ACTIVE : 0));
  }
#endif
  assert(ota_resident_has_s140() == sd && !ota_resident_ble_allowed(false));
  assert(ota_resident_ble_allowed(true) == sd);
  // Settings-only and low-page layouts are mutually exclusive while an
  // exact S140 is present. Cover the transition at byte 148 KiB + 1.
  bool loan = !sd;
#if defined(MOTA_GP37_ZEPHYR)
  const bool zephyr = ota_resident_has_zephyr();
  loan &= !zephyr;
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
  assert(valid_map(184u * 1024u, 0x1C00u) == !sd);
  assert(!valid_map(184u * 1024u, 0x181Eu));
  assert(valid_map(204u * 1024u, 0x1D1Eu) == zephyr);
  assert(valid_map(212u * 1024u, 0x1D7Eu) == zephyr);
  assert(!valid_map(212u * 1024u + 1u, 0x1D7Eu));
#else
  assert(valid_map(184u * 1024u, 0x181Eu) == zephyr);
  assert(valid_map(192u * 1024u, 0x187Eu) == zephyr);
  assert(valid_map(184u * 1024u, 0x1C00u) == loan);
#endif
#endif
  assert(valid_map(88u * 1024u, 0x001Eu) == sd);
  assert(valid_map(88u * 1024u, 0x0400u) == !sd);
  assert(valid_map(220u * 1024u, 0x2500u) == loan);
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
  assert(valid_map(220u * 1024u + 1u, 0x2600u) == loan);
  assert(!valid_map(236u * 1024u, 0x251Eu));
  assert(valid_map(256u * 1024u, 0x2A1Eu) == loan);
  assert(valid_map(264u * 1024u, 0x2A7Eu) == loan);
  assert(!valid_map(264u * 1024u + 1u, 0x2A7Eu));
#else
  assert(valid_map(220u * 1024u + 1u, 0x2502u) == loan);
  assert(valid_map(236u * 1024u, 0x251Eu) == loan);
  assert(valid_map(244u * 1024u, 0x257Eu) == loan);
  assert(!valid_map(244u * 1024u + 1u, 0x257Eu));
#endif
  assert(!valid_map(236u * 1024u, 0x243Eu));
  assert(!valid_map(236u * 1024u, 0x260Eu));
  assert(!valid_map(236u * 1024u, 0x250Fu));
  start(RESIDENT_PROBE, MOTA_RESETREAS_SOFTWARE);
#if defined(MOTA_GP37_ZEPHYR)
  if (zephyr) {
    assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !request && ota_resident_probe_active());
  } else
#endif
    assert(ota_resident_boot() == OTA_RESIDENT_READY && !request && result == RESIDENT_FAIL);
#else
  assert(ota_resident_has_s140() == sd && !ota_resident_probe_active());
  start(RESIDENT_PROBE, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == (sd ? OTA_RESIDENT_READY : OTA_RESIDENT_PROBE));
  assert(!request && !writes && ota_resident_probe_active() == !sd);
#endif
  request = 0x6Du;
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && request == 0x6Du);
  request = 0x57u;
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && request == 0x57u);
  start(RESIDENT_PROBE, 2);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !request && !writes);
}

#if defined(MOTA_GP37_FIELD)
#if defined(MOTA_ROLLBACK_HOST_TEST)
const uint8_t *otah_flash_pointer(uint32_t address, uint32_t len) {
  assert(address <= sizeof(flash) && len <= sizeof(flash) - address);
  return flash + address;
}

static void check_external_recovery(void) {
#if defined(MOTA_SD_DUAL_STORE)
  const uint32_t medium = GPREGRET2_OTA_STAGE_SD;
#else
  const uint32_t medium = GPREGRET2_OTA_STAGE_QSPI;
#endif
  // This external slot is valid but may require S140. A previously armed
  // selection must wait for the stack to return without touching its record.
  ota_slot_catalog_t catalog = {.ceiling = MOTA_NRF52_APP_END,
                               .slots = {{.media = medium, .offset = PAGE, .size = PAGE}}};
  mota_rollback_record_t record = {.magic = MOTA_ROLLBACK_MAGIC, .media = medium, .offset = PAGE,
                                   .previous_size = PAGE, .next_size = live_size, .phase = MOTA_SLOT_ARMED};
  record.crc32 = mota_rollback_crc(&record);
  uint8_t *slot = flash + MOTA_ROLLBACK_EXPANDED_PAGE;
  memcpy(slot, &record, sizeof(record));
  for (unsigned step = 0; step < 3; ++step) {
    bool const intact = step != 1;
    if (step) flash[APP_BASE - 1] ^= 1;
    start(0, 0);
    assert(ota_resident_boot() == OTA_RESIDENT_READY && ota_resident_paired());
    assert(ota_resident_has_s140() == intact && named_slot(&catalog, 0) == intact);
    assert(ota_rollback_pending() == intact && !writes && !memcmp(slot, &record, sizeof(record)));
  }
  memcpy(slot, snapshot + MOTA_ROLLBACK_EXPANDED_PAGE, sizeof(record));
  puts("Field: external slot and rollback require restored S140");
}
#endif

static void check_field_boot(void) {
  memcpy(snapshot, flash, sizeof(flash));
#if defined(MOTA_ROLLBACK_HOST_TEST)
  check_external_recovery();
#endif
  // A record for an older package must not claim a fresh installation.
  resident_record_t old;
  memset(&old, 0xff, sizeof(old));
  memcpy(old.tag, resident_s140.file, sizeof(old.tag));
  old.tag[0] ^= 1;
  old.armed = resident_s140.id;
  memcpy(flash + RESIDENT_LOG_START, &old, sizeof(old));
  check_boot(true);
  // Stock DFU and ordinary updates don't own the resident journal, even
  // with an apparent pending entry. Keep their requests across dispatch.
  old.tag[0] ^= 1;
  memcpy(flash + RESIDENT_LOG_START, &old, sizeof(old));
  flash[APP_BASE + 100] ^= 1;
  const uint8_t entries[] = {0, 0x57, 0xA8, GPREGRET_OTA_APPLY, GPREGRET_BOOTLOADER_APPLY};
  for (unsigned i = 0; i < sizeof(entries); ++i) {
    start(entries[i], MOTA_RESETREAS_SOFTWARE);
    assert(ota_resident_boot() == OTA_RESIDENT_READY && !ota_resident_paired());
    assert(ota_resident_has_s140() && request == entries[i] && !writes);
  }
  start(RESIDENT_APPLY, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && result == RESIDENT_FAIL && !request && !writes);
  // Keep the S140 identification words but break the full image digest.
  flash[0x25fff] ^= 1;
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_paired());
  assert(!ota_resident_has_s140() && !ota_resident_ble_allowed(true) && !writes);
  // An erased bank with an intact stack must reach the normal DFU path.
  flash[0x25fff] ^= 1;
  memset(flash + APP_BASE, 0xff, RESIDENT_APP_LIMIT);
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !ota_resident_paired());
  assert(ota_resident_has_s140() && ota_resident_ble_allowed(true) && !writes);
  memcpy(flash, snapshot, sizeof(flash));
  check_boot(true);
  puts("Field: stock app, erased bank, stale journal, torn stack and paired boot passed");
}
#endif

static void run(const char *file, const resident_pin_t *pin) {
  const uint32_t addr = 0xDF000u;
  const uint32_t approval = addr + offsetof(mota_fixed_header_t, approval);
  const bool sd = pin == &resident_s140;
  installing_s140 = sd;
  // Stage in the application's physical layout, independent of the loader.
  const uint32_t top = (sd ? 797u : 413u) + 53248u;
  const uint32_t tail = sd ? 98304u : 0u;
  load(file, container, top + tail + 5);
  memcpy(flash + addr, container, top);
  if (sd) memcpy(flash + 0x0E000, container + top, tail);
  memcpy(flash + addr + top, container + top + tail, 5);
  memcpy(flash + approval, "APRV", 4);
  memcpy(snapshot, flash, sizeof(flash));
  check_boot(!sd);
  for (unsigned i = 0; i < 17; ++i) {
    start(RESIDENT_APPLY, MOTA_RESETREAS_SOFTWARE);
    switch (i) {
      case 0: reason = 0; break;
      case 1: reason |= 1; break;
      case 2: flash[approval] = 0; break;
      case 3:
        flash[addr + 9] ^= MFLAG_SIGNED; // File pin includes the signed flag.
        break;
      case 4: flash[addr + 11] ^= 1; break;
      case 5: flash[addr + 137] ^= 1; break;
      case 6: flash[APP_BASE + 9] ^= 1; break;
      case 7: bound = addr - APP_BASE + 1u; break;
      case 8: flash[addr + 820] ^= 1; break;
#if defined(MOTA_GP37)
      case 9: flash[APP_BASE + live_size - 1] ^= 1; break;
#else
      case 9: flash[0x0D001] ^= 1; break;
#endif
      case 10: memset(flash + RESIDENT_LOG_START, 0, RESIDENT_LOG_COUNT * 16); break;
      case 11: flash[addr + 27] = 8; break;
      case 12: flash[addr + 8] = 3; break;
      case 13: bound = 696u * 1024u + 1u; break;
      case 14: flash[addr + top] ^= 1; break;
      case 15: flash[addr + top - 1] ^= 1; break;
      case 16: flash[addr + 205] ^= 1; break;
    }
#if defined(MOTA_GP37)
    bool bad_app = i == 6 || i == 7 || i == 9 || i == 13;
#if defined(MOTA_GP37_FIELD)
    // Without an app pin, the ordinary boot path is still available if
    // Zephyr was only staged and S140 is completely intact.
    bad_app &= sd;
#endif
#if defined(MOTA_GP37_RECOVERY)
    // A full loan has no resident. Only a completely intact receiver can
    // replace wired recovery after the app or its activation is damaged.
    bool const ble = bad_app && resident_identity() == &resident_zephyr;
    int const expected = ble ? OTA_RESIDENT_PROBE : bad_app ? OTA_RESIDENT_RECOVER : OTA_RESIDENT_READY;
    assert(ota_resident_boot() == expected && ota_resident_probe_active() == ble);
#else
    assert(ota_resident_boot() == (bad_app ? OTA_RESIDENT_RECOVER : OTA_RESIDENT_READY));
#endif
#else
    assert(ota_resident_boot() == (i == 9 ? OTA_RESIDENT_HALT : OTA_RESIDENT_READY));
#endif
    assert(!writes && !request && result == RESIDENT_FAIL);
    memcpy(flash, snapshot, sizeof(flash));
  }

  if (sd) {
    // Each final-location page is still part of the authenticated payload.
    for (unsigned i = 0; i <= 24; ++i) {
      const uint32_t address = i == 24 ? 0x25FFFu : 0x0E000u + i * 4096u;
      flash[address] ^= 1;
      start(RESIDENT_APPLY, 4);
      assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && result == RESIDENT_FAIL);
      flash[address] ^= 1;
    }
  }
  start(RESIDENT_APPLY, 4);
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == RESIDENT_SUCCESS && !request);
  const unsigned operations = writes;
  assert(operations > 3);
  // Simulate losing power part way through every individual program/erase.
  for (unsigned op = 1; op <= operations; ++op) {
    memcpy(flash, snapshot, sizeof(flash));
    start(RESIDENT_APPLY, 4);
    cut = op;
    if (!setjmp(power_cut)) {
      ota_resident_boot();
      abort();
    }
    memset(g_cache, 0xFF, sizeof(g_cache));
    start(0, 0);
    if (op <= 2) {
      assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && ota_resident_has_s140() != sd);
      assert(!memcmp(flash, snapshot, APP_BASE));
      continue;
    }
    assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == RESIDENT_SUCCESS);
    check_boot(sd);
  }
  memcpy(flash, snapshot, sizeof(flash));
  start(RESIDENT_APPLY, 4);
  faults = 16;
  assert(ota_resident_boot() == OTA_RESIDENT_HALT && result == RESIDENT_FAIL);
  flash[addr + 900] ^= 1;
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_HALT && !writes);
  flash[addr + 900] ^= 1;
  if (sd) {
    // A durable arm cannot authorize a changed tail on power-up.
    flash[0x25FFF] ^= 1;
    start(0, 0);
    assert(ota_resident_boot() == OTA_RESIDENT_HALT && !writes && result == RESIDENT_FAIL);
    flash[0x25FFF] ^= 1;
  }
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == RESIDENT_SUCCESS);
  assert(!memcmp(flash, snapshot, RESIDENT_START));
  assert(!memcmp(flash + APP_BASE, snapshot + APP_BASE, RESIDENT_LOG_START - APP_BASE));
  if (sd) {
    assert(!memcmp(flash + 0x0E000, snapshot + 0x0E000, 98304u));
  } else {
    for (unsigned i = 0xE000; i < APP_BASE; ++i) assert(flash[i] == 255);
    memset(flash + 0xE000, 0xAB, APP_BASE - 0xE000);
  }
  check_boot(sd);
  start(RESIDENT_APPLY, 4);
#if defined(MOTA_GP37)
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && !writes && result == RESIDENT_SUCCESS);
  printf("GP37: authorized %s, %u interrupted operations, revalidation passed\n",
         sd ? "S140" : "Zephyr", operations);
#else
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && result == RESIDENT_FAIL);
  printf("%s: both-way authorization, probe, %u interrupted operations, revalidation passed\n",
         sd ? "S140" : "Zephyr", operations);
#endif
}

static void activate(const char *file, uint32_t size) {
  memset(flash + APP_BASE, 255, RESIDENT_APP_LIMIT);
  load(file, flash + APP_BASE, size);
  live_size = size;
  start(0, 0);
  assert(resident_app_valid());
  bound = size - 1;
  assert(!resident_app_valid());
}

int main(int argc, char **argv) {
#if defined(MOTA_RESIDENT_APP2_SIZE)
  assert(argc == 5);
#else
  assert(argc == 4);
#endif
  assert(RESIDENT_STAGE == 0xDF000u && RESIDENT_APP_LIMIT == 712704u &&
         RESIDENT_TOTAL(RESIDENT_Z_SIZE) == 53248u + 413u + 5u);
  assert(RESIDENT_TRAILER(RESIDENT_SD_SIZE) == 0xEC31Du &&
         RESIDENT_TOTAL(RESIDENT_SD_SIZE) == 151552u + 797u + 5u);
  memset(flash, 255, sizeof(flash));
  activate(argv[1], MOTA_RESIDENT_APP_SIZE);
  load(argv[2], container, sizeof(container));
  memcpy(flash + RESIDENT_START, container + 797u, RESIDENT_SD_SIZE);
#if defined(MOTA_GP37)
  const uint8_t *caps = (const uint8_t *)&g_mota_ram_capabilities;
#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
  assert(!memcmp(caps + 16, "MOTASTOR", 8));
  caps += 16;
#endif
#if defined(MOTA_GP37_ZEPHYR)
#if defined(MOTA_GP37_RETAIN_LOW_RAM)
  assert(!memcmp(caps + 16, "MOTALR20", 8));
  caps += 8;
#endif
  assert(RESIDENT_SUCCESS == 0xA9u && !memcmp(caps + 16, "MOTAFS01MOTAGP37MOTASD03", 24));
  assert(!memcmp(caps + 40, resident_s140.file, 32));
  assert(!memcmp(caps + 72, resident_zephyr.file, 32));
  assert(!memcmp(caps + 104, resident_app_sha, 32));
  #if defined(MOTA_RESIDENT_APP2_SIZE)
  assert(!memcmp(caps + 136, resident_app2_sha, 32));
  #else
  assert(!memcmp(caps + 136, (uint8_t[32]){0}, 32));
  #endif
#else
  assert(RESIDENT_SUCCESS == 0xB8u && !memcmp(caps + 16, "MOTAFS01MOTAGP37MOTASD02", 24));
#endif
  check_boot(true);
#if defined(MOTA_GP37_FIELD)
  check_field_boot();
#endif
  // Every torn page, even with an otherwise plausible S140 header, must
  // remain bootable as a standalone app with no BLE recovery capability.
  for (uint32_t page = 0x1000; page < APP_BASE; page += PAGE) {
    flash[page + 100] ^= 1;
    start(0, 0);
    assert(ota_resident_boot() == OTA_RESIDENT_READY && !ota_resident_ble_allowed(true) && !writes);
    flash[page + 100] ^= 1;
  }
#if defined(MOTA_GP37_ZEPHYR)
  run(argv[3], &resident_zephyr);
  check_boot(false);
  assert(ota_resident_has_zephyr() && !ota_resident_ble_allowed(true));
  flash[APP_BASE + 100] ^= 1;
  start(RESIDENT_PROBE, MOTA_RESETREAS_SOFTWARE);
#if defined(MOTA_GP37_RECOVERY)
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && ota_resident_probe_active() && !writes);
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !writes);
  start(0, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !writes);
  start(0x57, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && request == 0x57 && !writes);
  flash[RESIDENT_START + 100] ^= 1;
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_probe_active() && !writes);
  flash[RESIDENT_START + 100] ^= 1;
  flash[APP_BASE + 100] ^= 1;
  start(DFU_MAGIC_OTA_RESET, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && !request && !writes);
  // An exact app with stale or torn settings must get a fresh seal.
  start(0, MOTA_RESETREAS_SOFTWARE);
  bound = live_size - 1;
  reject_commit = true;
  assert(ota_resident_boot() == OTA_RESIDENT_PROBE && writes == 1);
  start(0, MOTA_RESETREAS_SOFTWARE);
  bound = live_size - 1;
  reject_commit = false;
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && writes == 1);
  check_boot(false);
  puts("GP37 recovery: damaged app, USB override, damaged resident and app reactivation passed");
#else
  assert(ota_resident_boot() == OTA_RESIDENT_RECOVER && !ota_resident_probe_active() && !writes);
  flash[APP_BASE + 100] ^= 1;
#endif
  for (uint32_t page = 0x1000; page < 0xE000; page += PAGE) {
    flash[page + 10] ^= 1;
    check_boot(false);
    assert(!ota_resident_has_zephyr());
    flash[page + 10] ^= 1;
  }
  run(argv[2], &resident_s140);
#endif
  memset(flash + 0x1000, 0xff, 37u * PAGE);
  check_boot(false);
  run(argv[2], &resident_s140);
#if defined(MOTA_RESIDENT_APP2_SIZE)
  activate(argv[4], MOTA_RESIDENT_APP2_SIZE);
#if defined(MOTA_GP37_ZEPHYR)
  run(argv[3], &resident_zephyr);
  run(argv[2], &resident_s140);
#endif
  memset(flash + 0x1000, 0xab, 37u * PAGE);
  check_boot(false);
  run(argv[2], &resident_s140);
#endif
#else
  run(argv[3], &resident_zephyr);
#if defined(MOTA_RESIDENT_APP2_SIZE)
  // Model app replacement while Zephyr owns the radio. Both residents
  // must be reachable under the new app and again after reactivation.
  activate(argv[4], MOTA_RESIDENT_APP2_SIZE);
  run(argv[2], &resident_s140);
  run(argv[3], &resident_zephyr);
  activate(argv[1], MOTA_RESIDENT_APP_SIZE);
#endif
  run(argv[2], &resident_s140);
#endif
  return 0;
}
