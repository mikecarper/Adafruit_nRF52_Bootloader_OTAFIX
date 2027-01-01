// Linux integration harness for MeshCore's actual upload handler. The
// simulated file allocator returns fragmented sectors to the real loader.
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <new>
#include <cstring>
#include <sys/mman.h>
#include "whole_bank.h"
#include "sha256.h"
using std::min;
#define MOTA_BOOT_SLOTS_SUPPORTED 1
#define COMPANION_RADIO_FULL 1
#define MOTA_X1_LFS_SLOTS 1
#define MOTA_NRF52_BL_START 0xf4000u
#define MOTA_NRF52_BL_END 0xfe000u

class SHA256 {
  sha256_ctx_t c;
public:
  SHA256() { sha256_init(&c); }
  void update(const uint8_t* p, size_t n) { sha256_update(&c, p, n); }
  void finalize(uint8_t* out, int n) { assert(n == 32); sha256_final(&c, out); }
};
namespace Utils {
void sha256(uint8_t* out, int n, const uint8_t* p, size_t len) {
  SHA256 h;
  h.update(p, len);
  h.finalize(out, n);
}
}
static uint32_t base;
static uint8_t disk[0x200000];
static auto* chip = (uint8_t*)0x26000;
static uint32_t millis() { return 1; }
static uint32_t mota_nrf52_app_base() { return base; }
static uint32_t rd_u32le(const uint8_t* p) { uint32_t n; memcpy(&n, p, 4); return n; }
static void wr_u32le(uint8_t* p, uint32_t n) { memcpy(p, &n, 4); }
static bool boot_slot_vectors(const uint8_t* p, unsigned n) {
  return rd_u32le(p + 4) - base < n;
}
static bool is_boot_slot_setting(const char*) { return true; }
static bool mesh_flash_nrf5x_flush_checked() { return true; }
static int flash_nrf5x_write(uint32_t addr, const void* data, unsigned n) {
  assert(addr == WB_SETUP && n == sizeof(wb_record));
  memcpy((void*)(uintptr_t)addr, data, n);
  return n;
}
struct Watchdog { int RUNSTATUS; } watchdog, *NRF_WDT = &watchdog;
struct SelfFwInfo { bool valid = true; uint32_t image_len = 0x60000; };
static bool ota_self_firmware(SelfFwInfo&) { return true; }
struct Identity { bool crc_ok = true, continuity_present = true; uint32_t app_base, board_id = 0x1234; };
static bool ota_bootloader_identity_allowed_for_build(const Identity&) { return true; }
struct BaseSerialInterface {
  bool isConnected() { return true; }
  int sessionGeneration() { return 1; }
};
struct OtaContext {
  Identity id;
  bool apply_pending, bootloader_apply_pending, serve_expected, folder_active;
  const Identity& bootloaderIdentity() { return id; }
  struct { int staged_size() { return 0; } } fetch_store;
} context;
static bool ota_acquire_context(void*, unsigned) { return true; }
static OtaContext& ota_ctx() { return context; }
namespace mesh {
void nrf52_reload_watchdog() {}
struct MainBoard { bool isOTAUpdateRunning() { return false; } };
namespace ota {
#include "OtaBankSetup.inc"
bool bank_lfs_block(unsigned i, const wb_block& b, uint32_t& sector) {
  sector = 16 + (i * 113 % (2 * WB_BLOCKS)) * 8;
  memcpy(disk + sector * 512, &b, sizeof b);
  return true;
}
}
}
int main(int argc, char** argv) {
  assert(argc == 3);
  context.id.app_base = base = strtoul(argv[1], nullptr, 0);
  assert(mmap(chip, 0xda000, PROT_READ | PROT_WRITE,
              MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == chip);
  memset(chip, 255, 0xda000);
  memcpy((void*)0xf4000, "MC2BANK1", 8);
  mesh::MainBoard board;
  BaseSerialInterface port;
  uint8_t frame[260], reply[80];
  while (fread(frame, 1, 3, stdin) == 3) {
    unsigned n = frame[1] + 256u * frame[2];
    assert(frame[0] == '<' && n <= sizeof frame && fread(frame, 1, n, stdin) == n);
    uint8_t error;
    if (frame[1] == 0x21) {
      // Reproduce an occupied setup page with only its last bytes in use.
      // A refusal must leave the existing bytes and upload state intact.
      const unsigned occupied[] = {WB_CONTROL, WB_NEXT, WB_SETUP + WB_PAGE - 1};
      for (unsigned address : occupied) {
        auto* marker = reinterpret_cast<uint8_t*>(uintptr_t(address));
        *marker = 0xa5;
        assert(!mesh::ota::ota_slot_upload_frame(board, &port, frame, n, reply, error));
        assert(error == (address < WB_CONTROL ? 0x42 : 0x41));
        assert(*marker == 0xa5 && !mesh::ota::ota_slot_upload_busy());
        *marker = 0xff;
      }
    }
    size_t used = mesh::ota::ota_slot_upload_frame(board, &port, frame, n, reply, error);
    assert(used && used < 80);
    putchar('>');
    putchar(used);
    putchar(0);
    fwrite(reply, 1, used, stdout);
    fflush(stdout);
  }
  FILE* out = fopen(argv[2], "wb");
  assert(out);
  fwrite((const void*)WB_SETUP, 1, sizeof(wb_record), out);
  fwrite(disk, 1, sizeof disk, out);
  fclose(out);
}
