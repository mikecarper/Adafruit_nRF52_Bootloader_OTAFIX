// Build with -Isrc test/whole_bank_test.c src/sha256.c. No hardware required.
// Optional arguments: app base, guest binary, Keymind binary.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include "whole_bank.h"
#define WB_HOST 1
#define MOTA_ROLLBACK_HOST_TEST 1
#define MOTA_SD_CARD 1
#define BASE base
static unsigned base, cut, operations, writes, missing, low, interrupted, fail_write;
static uint8_t internal[0x100000], disk[0x200000], a[WB_END], b[WB_END];
static jmp_buf reset;
static const char *provisioned;
static void rd(unsigned addr, void *out, unsigned n) {
  assert(addr + n <= sizeof internal);
  memcpy(out, internal + addr, n);
}
static void checkpoint(void) {
  if (++operations == cut) longjmp(reset, 1);
}
static bool erase(unsigned addr) {
  assert(!(addr % WB_PAGE) && ((addr >= BASE && addr < WB_END) || addr == 0xff000));
  memset(internal + addr, 255, WB_PAGE / 2);
  checkpoint();
  memset(internal + addr + WB_PAGE / 2, 255, WB_PAGE / 2);
  checkpoint();
  return true;
}
static bool program(unsigned addr, const void *data, unsigned n) {
  assert((addr >= BASE && addr + n <= WB_END) || (addr >= 0xff000 && addr + n <= sizeof internal));
  for (unsigned i = 0; i < n; i++) {
    internal[addr + i] &= ((const uint8_t *)data)[i];
    if (i == n / 2) checkpoint();
  }
  checkpoint();
  return !memcmp(internal + addr, data, n);
}
static bool finish(unsigned n) { return program(0xff000, &n, 4); }
static unsigned live_size(void) {
  unsigned n;
  rd(0xff000, &n, 4);
  return n;
}
static unsigned media_open(unsigned medium) { return missing ? 0 : sizeof disk / 512; }
static void media_close(unsigned medium) {}
static bool io(unsigned medium, unsigned sector, wb_block *p, bool write) {
  assert(sector >= 16 && sector + 8 <= sizeof disk / 512);
  if (write) {
    if (++writes == fail_write) return false;
    memcpy(disk + sector * 512, p, WB_PAGE / 2);
    checkpoint();
    memcpy(disk + sector * 512 + WB_PAGE / 2, (uint8_t *)p + WB_PAGE / 2, WB_PAGE / 2);
    checkpoint();
  } else memcpy(p, disk + sector * 512, WB_PAGE);
  return true;
}
static bool bootloader_image_vectors_valid(const uint8_t *data, unsigned n, unsigned start, unsigned size) {
  uint32_t v[2];
  memcpy(v, data, 8);
  return v[0] >= 0x20000000 && v[0] <= 0x20040000 && (v[1] & 1) && v[1] - start < size;
}
static bool dfu_power_low(void) { return low; }
static void otafix_watchdog_feed(void) {}
#include "whole_bank.c"

static uint32_t random_state = 1;
static void fill(uint8_t *p, unsigned n) {
  while (n--) {
    random_state = 1664525 * random_state + 1013904223;
    *p++ = random_state >> 24;
  }
}
static unsigned image(uint8_t *memory, const char *path, unsigned size) {
  memset(memory, 255, WB_END);
  if (path) {
    FILE *f = fopen(path, "rb");
    assert(f);
    size = fread(memory + BASE, 1, WB_END - BASE, f);
    assert(size && fgetc(f) == EOF);
    fclose(f);
  } else {
    fill(memory + BASE, size);
    uint32_t vectors[2] = {0x20010000, BASE + 9};
    memcpy(memory + BASE, vectors, 8);
  }
  return size;
}
static void prepare(unsigned medium, const char *guest, const char *companion) {
  unsigned size = image(a, guest, 0x70000);
  unsigned self = image(b, companion, 0x54000);
  assert(self + BASE <= WB_SETUP);
  fill(b + 0xd4000, 0x19000);
  fill(b + 0xed000, 0x7000);
  memset(internal, 255, sizeof internal);
  memset(disk, 255, sizeof disk);
  memset(&r, 0, sizeof r);
  r.map.magic = WB_PLAN;
  r.map.medium = medium;
  r.map.base = BASE;
  r.map.owner[0] = 123456;
  r.slot = 1;
  r.done = UINT32_MAX;
  for (unsigned i = 0; i < 2 * WB_BLOCKS; i++) {
    unsigned slot = i / WB_BLOCKS, block_id = i % WB_BLOCKS;
    unsigned sector = 16 + ((i * 113) % (2 * WB_BLOCKS)) * 8 + (medium == WB_SD);
    r.map.sector[slot][block_id] = sector;
    wb_cookie tag = wb_tag(&r.map, slot, block_id);
    memcpy(disk + sector * 512, &tag, sizeof tag);
  }
  // Same initial format as the Companion uploader (literal pages).
  wb_header h = {.magic = WB_HEADER, .size = size};
  unsigned raw = (size + WB_PAGE - 1) & ~(WB_PAGE - 1);
  for (unsigned i = 0; i < raw / WB_PAGE; ++i) h.lengths[i] = WB_PAGE;
  unsigned tail = 0;
  for (unsigned i = 1; tail < raw; i++) {
    unsigned n = raw - tail;
    if (n > sizeof wb_io_block.data) n = sizeof wb_io_block.data;
    memcpy(disk + r.map.sector[0][i] * 512 + sizeof(wb_cookie), a + BASE + tail, n);
    tail += n;
  }
  sha256_ctx_t ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, a + BASE, WB_END - BASE);
  sha256_final(&ctx, h.digest);
  h.crc = wb_crc(&h, offsetof(wb_header, crc));
  memcpy(disk + r.map.sector[0][0] * 512 + sizeof(wb_cookie), &h, sizeof h);
  hdr = h;
  seal(r.seal[0]);
  r.crc = wb_crc(&r, offsetof(wb_record, crc));
  if (provisioned) {
    FILE *f = fopen(provisioned, "rb");
    assert(f && fread(&r, 1, sizeof r, f) == sizeof r && fread(disk, 1, sizeof disk, f) == sizeof disk);
    assert(fgetc(f) == EOF);
    fclose(f);
  }
  memcpy(b + WB_SETUP, &r, sizeof r);
  memcpy(internal, b, WB_END);
  assert(finish(self));
  operations = writes = 0;
}
static void check_image(const uint8_t *expected) {
  assert(!memcmp(internal + BASE, expected + BASE, WB_END - BASE));
  assert(blank(internal, BASE) && blank(internal + WB_END, 0xff000 - WB_END));
}
static void roundtrip(unsigned medium, const char *guest, const char *companion) {
  prepare(medium, guest, companion);
  assert(ota_slot_available(0) && !ota_slot_available(2));
  assert(ota_slot_select(0, true) == OTA_SLOT_ARMED);
  assert(ota_delta_check_and_apply());
  check_image(a);
  assert(ota_slot_select(0, true) == OTA_SLOT_CURRENT);
  // Cover the old journal, both filesystems and the last byte before the loader.
  fill(a + 0xd3000, WB_END - 0xd3000);
  memcpy(internal + 0xd3000, a + 0xd3000, WB_END - 0xd3000);
  assert(ota_slot_select(1, true) == OTA_SLOT_ARMED && ota_delta_check_and_apply());
  check_image(b);
  memset(b + 0xd4000, 0x5a, WB_END - 0xd4000);
  memcpy(internal + 0xd4000, b + 0xd4000, WB_END - 0xd4000);
  assert(ota_slot_select(0, true) == OTA_SLOT_ARMED && ota_delta_check_and_apply());
  check_image(a);
  assert(ota_slot_select(1, true) == OTA_SLOT_ARMED && ota_delta_check_and_apply());
  check_image(b);
}
static void failures(void) {
  prepare(WB_SD, NULL, NULL);
  low = 1;
  assert(!ota_slot_select(0, true));
  low = 0;
  missing = 1;
  assert(!ota_slot_select(0, true));
  missing = 0;
  assert(!ota_slot_select(0, false));
  unsigned byte = r.map.sector[0][4] * 512 + 77;
  disk[byte] ^= 1;
  assert(!ota_slot_select(0, true) && !writes);
  disk[byte] ^= 1;
  unsigned tag = r.map.sector[1][1] * 512;
  disk[tag] ^= 1;
  assert(!ota_slot_select(0, true) && !writes);
  disk[tag] ^= 1;
  fail_write = 2;
  assert(!ota_slot_select(0, true) && !ota_rollback_pending());
  check_image(b);
  fail_write = 0;
  assert(ota_slot_select(0, true) == OTA_SLOT_ARMED);
  disk[byte] ^= 1;
  assert(!ota_delta_check_and_apply() && ota_rollback_pending());
  check_image(b);
  disk[byte] ^= 1;
  assert(ota_delta_check_and_apply());
  check_image(a);
  assert(live());
  r.map.sector[0][1] = r.map.sector[1][2] + 1;
  assert(!mount_bank());
  r.map.sector[0][1] = UINT32_MAX;
  assert(!mount_bank());
}
static void prepare_switch(unsigned destination) {
  prepare(WB_SD, NULL, NULL);
  if (destination) {
    assert(ota_slot_select(0, true) == OTA_SLOT_ARMED && ota_delta_check_and_apply());
    // The guest may use the former journal and both settings areas.
    fill(a + WB_SETUP, WB_END - WB_SETUP);
    memcpy(internal + WB_SETUP, a + WB_SETUP, WB_END - WB_SETUP);
    operations = writes = 0;
  }
}
static void power_cuts(unsigned destination) {
  const uint8_t *volatile incoming = destination ? b : a;
  const uint8_t *volatile outgoing = destination ? a : b;
  prepare_switch(destination);
  assert(ota_slot_select(destination, true) == OTA_SLOT_ARMED);
  unsigned arm = operations;
  assert(ota_delta_check_and_apply());
  unsigned end = operations;
  for (unsigned i = 1; i <= end; ++i) {
    if (i > 5 && i < arm - 4 && i % 41) continue;
    if (i > arm + 16 && i < end - 12 && i % 37) continue;
    prepare_switch(destination);
    cut = i;
    if (setjmp(reset) == 0) {
      assert(ota_slot_select(destination, true) == OTA_SLOT_ARMED);
      ota_delta_check_and_apply();
      assert(0);
    }
    ++interrupted;
    cut = 0;
    memset(&r, 0, sizeof r);
    if (ota_rollback_pending()) {
      missing = 1;
      assert(!ota_delta_check_and_apply() && ota_rollback_pending());
      missing = 0;
      assert(ota_delta_check_and_apply());
      check_image(incoming);
    } else if (live() && r.slot == destination) check_image(incoming);
    else {
      check_image(outgoing);
      // Even a torn intent permits a fresh save after the application runs.
      internal[WB_END - 1] ^= 1;
      assert(ota_slot_select(destination, true) == OTA_SLOT_ARMED);
      assert(ota_delta_check_and_apply());
      check_image(incoming);
    }
  }
}
int main(int argc, char **argv) {
  if (argc == 4 || argc == 5) {
    if (argc == 5) provisioned = argv[4];
    base = strtoul(argv[1], NULL, 0);
    roundtrip(0x51, argv[2], argv[3]);
    puts("UF2 bank roundtrip passed");
    return 0;
  }
  uint8_t in[WB_PAGE], out[WB_PAGE], tmp[WB_PAGE];
  memset(in, 255, sizeof in);
  assert(pack(in, tmp) == 0);
  memset(in, 0, sizeof in);
  unsigned len = pack(in, tmp);
  assert(len < 80 && unpack(tmp, len, out) && !memcmp(in, out, WB_PAGE));
  assert(!unpack(tmp, len - 1, out));
  fill(in, WB_PAGE);
  assert(pack(in, tmp) == WB_PAGE);
  for (unsigned stride = 1; stride <= 151; stride++) {
    fill(in, WB_PAGE);
    for (unsigned i = 0; i + stride <= WB_PAGE; i += 2 * stride)
      memset(in + i, i / stride, stride);
    len = pack(in, tmp);
    if (len != WB_PAGE) assert(len && unpack(tmp, len, out) && !memcmp(in, out, WB_PAGE));
  }
  for (base = 0x26000; base <= 0x27000; base += WB_PAGE) {
    roundtrip(0x51, NULL, NULL);
    roundtrip(0x52, NULL, NULL);
    roundtrip(0x53, NULL, NULL);
    roundtrip(0x54, NULL, NULL);
    failures();
    power_cuts(0);
    power_cuts(1);
    prepare(0x51, NULL, NULL);
    fill(internal + BASE + 8, WB_END - BASE - 8);
    memcpy(b, internal, WB_END);
    assert(stream(1, SAVE) && stream(1, VERIFY));
    assert(index_in_bank == WB_BLOCKS - 1 - (BASE == 0x27000));
    assert(stream(1, INSTALL));
    check_image(b);
  }
  printf("Both bases and four media IDs passed, %u simulated power cuts\n", interrupted);
}
