// Link the production transition logic over a byte-addressed NOR flash model.
// The fixture input consists of the app and the two pre-authorized packages.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ota_delta.c"

static uint8_t flash[0x100000], snapshot[sizeof(flash)];
static unsigned request, result, reason, writes, cut, faults, bound;
static jmp_buf power_cut;

void otah_read(uint32_t addr, void *dst, uint32_t size) {
  assert(addr <= sizeof(flash) && size <= sizeof(flash) - addr);
  memcpy(dst, flash + addr, size);
}

void otah_erase(uint32_t addr) {
  assert(addr >= 0x1000 && addr < 0x26000 && !(addr & 4095));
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

static void load(const char *path, uint32_t addr, uint32_t size) {
  FILE *in = fopen(path, "rb");
  assert(in && fread(flash + addr, 1, size, in) == size && fgetc(in) == EOF);
  fclose(in);
}

static void start(unsigned cmd, unsigned reset) {
  request = cmd;
  reason = reset;
  writes = cut = faults = result = 0;
  bound = MOTA_RESIDENT_APP_SIZE;
}

static void check_boot(bool sd) {
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes);
  assert(ota_resident_has_s140() == sd && !ota_resident_probe_active());
  start(RESIDENT_PROBE, MOTA_RESETREAS_SOFTWARE);
  assert(ota_resident_boot() == (sd ? OTA_RESIDENT_READY : OTA_RESIDENT_PROBE));
  assert(!request && !writes && ota_resident_probe_active() == !sd);
  request = 0x57u;
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes);
  assert(request == (sd ? 0x57u : 0x6Du));
  request = 0x57u;
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && request == 0x57u);
  start(RESIDENT_PROBE, 2);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !request && !writes);
}

static void run(const char *file, const resident_pin_t *pin) {
  const uint32_t addr = RESIDENT_STAGE(pin->size);
  const uint32_t approval = addr + offsetof(mota_fixed_header_t, approval);
  const bool sd = pin == &resident_s140;
  load(file, addr, RESIDENT_TOTAL(pin->size));
  memcpy(flash + approval, "APRV", 4);
  memcpy(snapshot, flash, sizeof(flash));
  check_boot(!sd);
  for (unsigned i = 0; i < 13; ++i) {
    start(RESIDENT_APPLY, MOTA_RESETREAS_SOFTWARE);
    switch (i) {
      case 0: reason = 0; break;
      case 1: reason |= 1; break;
      case 2: flash[approval] = 0; break;
      case 3: flash[addr + 9] &= ~MFLAG_SIGNED; break;
      case 4: flash[addr + 11] ^= 1; break;
      case 5: flash[addr + 137] ^= 1; break;
      case 6: flash[APP_BASE + 9] ^= 1; break;
      case 7: bound = addr - APP_BASE + 1u; break;
      case 8: flash[addr + 820] ^= 1; break;
      case 9: flash[0x15001] ^= 1; break;
      case 10: memset(flash + RESIDENT_LOG_START, 0, RESIDENT_LOG_COUNT * 16); break;
      case 11: flash[addr + 27] = 8; break;
      case 12: flash[addr + 8] = 3; break;
    }
    assert(ota_resident_boot() == (i == 9 ? OTA_RESIDENT_HALT : OTA_RESIDENT_READY));
    assert(!writes && !request && result == RESIDENT_FAIL);
    memcpy(flash, snapshot, sizeof(flash));
  }

  start(RESIDENT_APPLY, 4);
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == 0xB8u && !request);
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
    start(0, 0);
    if (op <= 2) {
      assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && ota_resident_has_s140() != sd);
      assert(!memcmp(flash, snapshot, APP_BASE));
      continue;
    }
    assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == 0xB8u);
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
  start(0, 0);
  assert(ota_resident_boot() == OTA_RESIDENT_RESET && result == 0xB8u);
  assert(!memcmp(flash, snapshot, RESIDENT_START));
  assert(!memcmp(flash + APP_BASE, snapshot + APP_BASE, RESIDENT_LOG_START - APP_BASE));
  if (!sd) {
    for (unsigned i = MOTA_PREAPP_START; i < APP_BASE; ++i) assert(flash[i] == 255);
    memset(flash + MOTA_PREAPP_START, 0xAB, APP_BASE - MOTA_PREAPP_START);
  }
  check_boot(sd);
  start(RESIDENT_APPLY, 4);
  assert(ota_resident_boot() == OTA_RESIDENT_READY && !writes && result == RESIDENT_FAIL);
  printf("%s: both-way authorization, probe, %u interrupted operations, revalidation passed\n",
         sd ? "S140" : "Zephyr", operations);
}

int main(int argc, char **argv) {
  assert(argc == 4);
  memset(flash, 255, sizeof(flash));
  load(argv[1], APP_BASE, MOTA_RESIDENT_APP_SIZE);
  load(argv[2], RESIDENT_STAGE(RESIDENT_SD_SIZE), RESIDENT_TOTAL(RESIDENT_SD_SIZE));
  memcpy(flash + RESIDENT_START, flash + RESIDENT_STAGE(RESIDENT_SD_SIZE) + 797u, RESIDENT_SD_SIZE);
  run(argv[3], &resident_zephyr);
  run(argv[2], &resident_s140);
  return 0;
}
