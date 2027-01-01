// Stream the complete post-SoftDevice bank. OTAFIX calls this only with the
// SoftDevice and USB stopped. The host harness supplies the same page I/O.
#include <stdbool.h>
#include "whole_bank.h"
#include "sha256.h"
#include "ota_delta.h"
#include "ota_layout.h"
#ifdef MOTA_WHOLE_BANKS
#ifndef WB_HOST
#include "nrf.h"
#include "boards.h"
#include "nrfx_nvmc.h"
#include "bootloader_types.h"
#include "bootloader_settings.h"
#include "bootloader_settings_guard.h"
#include "bootloader.h"
#include "dfu_types.h"
#include "crc16.h"
#include "watchdog.h"
#include "dfu_power.h"
#include "ota_qspi.h"
#include "ota_sd_spi.h"
#include "ota_preapp.h"
#include "usb/uf2/bootloader_image.h"
#ifndef MOTA_DUAL_BOOT_ENABLED
#error Whole-bank switching requires an external-store DFU profile
#endif
#define BASE ((uint32_t)DFU_BANK_0_REGION_START)
static void rd(unsigned addr, void *out, unsigned n) {
  volatile const uint8_t *src = (volatile const uint8_t *)(uintptr_t)addr;
  for (unsigned i = 0; i < n; i++) ((uint8_t *)out)[i] = src[i];
}
static bool erase(unsigned addr) {
  if (dfu_power_low()) return false;
  nrfx_nvmc_page_erase(addr);
  return true;
}
static bool program(unsigned addr, const void *data, unsigned n) {
  if (dfu_power_low()) return false;
  nrfx_nvmc_words_write(addr, data, n / 4);
  volatile const uint8_t *s = (volatile const uint8_t *)(uintptr_t)addr;
  for (unsigned i = 0; i < n; i++) if (s[i] != ((const uint8_t *)data)[i]) return false;
  return true;
}
static bool finish(unsigned n) {
  bootloader_settings_t s = {0};
  s.bank_0 = BANK_VALID_APP;
  s.bank_1 = BANK_INVALID_APP;
  s.bank_0_size = n;
  s.bank_0_crc = crc16_compute((const uint8_t *)(uintptr_t)BASE, n, NULL);
  bootloader_settings_seal(&s);
  const uint32_t *w = (const uint32_t *)&s;
  return program(BOOTLOADER_SETTINGS_ADDRESS + 8, w + 2, sizeof(s) - 8) &&
         program(BOOTLOADER_SETTINGS_ADDRESS + 4, w + 1, 4) &&
         program(BOOTLOADER_SETTINGS_ADDRESS, w, 4);
}
static unsigned live_size(void) {
  const bootloader_settings_t *s;
  bootloader_util_settings_get(&s);
  return bootloader_app_size(s->bank_0_size);
}
static unsigned media_open(unsigned medium) {
#ifdef MOTA_SD_CARD
  if (medium == WB_SD) return ota_sd_init() ? UINT32_MAX : 0;
#endif
#if defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
#ifdef MOTA_RAK_AUTO_STORE
  if (medium != GPREGRET2_OTA_STAGE_QSPI && medium != GPREGRET2_OTA_STAGE_RAK15001 && medium != GPREGRET2_OTA_STAGE_HEADER_W25) return 0;
  ota_qspi_set_rak_source(medium);
#else
  if (medium != GPREGRET2_OTA_STAGE_QSPI) return 0;
#endif
  return ota_qspi_init() ? ota_qspi_capacity() / 512 : 0;
#else
  return 0;
#endif
}
static void media_close(unsigned medium) {
#ifdef MOTA_SD_CARD
  if (medium == WB_SD) { ota_sd_deinit(); return; }
#endif
#if defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
  ota_qspi_deinit();
#endif
}
static bool io(unsigned medium, unsigned sector, wb_block *b, bool write) {
  if (write && dfu_power_low()) return false;
#ifdef MOTA_SD_CARD
  if (medium == WB_SD)
    return write ? ota_sd_write_settings(sector, (uint8_t *)b) : ota_sd_read_bytes(sector, 0, b, WB_PAGE);
#endif
#if defined(MOTA_QSPI_FLASH) || defined(MOTA_TRACKER_SLOT)
  return write ? ota_qspi_write_settings(sector * 512, (uint8_t *)b) :
                 ota_qspi_read(sector * 512, b, WB_PAGE);
#else
  return false;
#endif
}
#endif

_Static_assert(WB_CONTROL + sizeof(wb_record) <= WB_NEXT && WB_NEXT + sizeof(wb_record) <= 0x100000,
               "Descriptor and intent log must fit after Nordic's settings");
_Static_assert((WB_BLOCKS - 1) * sizeof(((wb_block *)0)->data) >= WB_MAX_PAGES * WB_PAGE,
               "The incompressible case must fit");
static wb_record r;
static wb_header hdr;
#include "ota_workspace.h"
ota_workspace ota_work;
ota_page ota_cache;
#define wb_io_block ota_cache.block
#define wb_plain ota_work.words[0]
#define wb_encoded ota_work.words[1]
static wb_block previous;
static unsigned pos, index_in_bank, which;
static bool blank(const void *data, unsigned n) {
  const uint8_t *s = data;
  while (n--) if (*s++ != 255) return false;
  return true;
}
static bool descriptor(unsigned addr) {
  rd(addr, &r, sizeof r);
  return (BASE == 0x26000 || BASE == 0x27000) && r.map.magic == WB_PLAN && r.map.base == BASE &&
         r.slot < 2 && r.crc == wb_crc(&r, offsetof(wb_record, crc));
}
// Only the outgoing digest changes when a new snapshot is made. Append
// this small record to unused words. A torn intent cannot consume the only
// available position or prevent a fresh switch after the live settings change.
typedef struct {
  uint8_t seal[32];
  uint32_t crc;
  uint32_t committed;
} wb_intent;
#define WB_LAST (0x100000u - sizeof(wb_intent))

static bool pending(void) {
  // A scratch copy survives the one erase of the Nordic settings page.
  if (BASE != 0x26000 && BASE != 0x27000) return false;
  if (descriptor(BASE) && r.done == UINT32_MAX) return true;
  if (descriptor(WB_CONTROL)) {
    if (r.done != 0) return true;
  } else if (!descriptor(WB_SETUP) || r.done != UINT32_MAX || r.slot != 1) return false;
  r.slot ^= 1;
  r.done = UINT32_MAX;
  for (unsigned addr = WB_NEXT; addr <= WB_LAST; addr += sizeof(wb_intent)) {
    wb_intent intent;
    rd(addr, &intent, sizeof intent);
    if (blank(&intent, sizeof intent)) break;
    if (intent.committed) continue;
    memcpy(r.seal[r.slot ^ 1], intent.seal, sizeof intent.seal);
    r.crc = wb_crc(&r, offsetof(wb_record, crc));
    if (r.crc == intent.crc) return true;
  }
  return false;
}
static bool mount_bank(void) {
  unsigned limit = media_open(r.map.medium);
  if (limit < 16) return false;
  for (unsigned i = 0; i < 2 * WB_BLOCKS; ++i) {
    unsigned s = r.map.sector[i / WB_BLOCKS][i % WB_BLOCKS];
    if (s < 16 || s > limit - 8 || (r.map.medium != WB_SD && (s & 7))) return false;
    for (unsigned j = 0; j < i; ++j) {
      unsigned other = r.map.sector[j / WB_BLOCKS][j % WB_BLOCKS];
      if (s + 8 > other && other + 8 > s) return false;
    }
  }
  return true;
}
static bool access_block(unsigned i, bool write) {
  if (i >= WB_BLOCKS) return false;
  otafix_watchdog_feed();
  wb_cookie tag = wb_tag(&r.map, which, i);
  if (write) {
    // Re-read ownership immediately before erasing, even for the header
    // which is published only after all payload writes have completed.
    wb_block *old = &previous;
    if (!io(r.map.medium, r.map.sector[which][i], old, false) ||
        memcmp(&tag, &old->cookie, sizeof tag)) return false;
    wb_io_block.cookie = tag;
    if (!memcmp(old, &wb_io_block, sizeof wb_io_block)) return true;
  }
  return io(r.map.medium, r.map.sector[which][i], &wb_io_block, write) &&
         !memcmp(&tag, &wb_io_block.cookie, sizeof tag);
}
static bool move_bytes(uint8_t *data, unsigned n, bool save) {
  while (n) {
    if (pos == sizeof wb_io_block.data) {
      if (save && !access_block(index_in_bank, true)) return false;
      ++index_in_bank;
      pos = 0;
    }
    if (!pos) {
      // Refuse to write to reallocated files, removed cards or stale maps.
      if (!access_block(index_in_bank, false)) return false;
      if (save) memset(wb_io_block.data, 255, sizeof wb_io_block.data);
    }
    unsigned bytes = sizeof wb_io_block.data - pos;
    if (bytes > n) bytes = n;
    if (save) memcpy(wb_io_block.data + pos, data, bytes);
    else memcpy(data, wb_io_block.data + pos, bytes);
    pos += bytes;
    data += bytes;
    n -= bytes;
  }
  return true;
}
// Runs of 3..130, literal strings of 1..128. Stop at the raw size.
static unsigned pack(const uint8_t *in, uint8_t *out) {
  if (blank(in, WB_PAGE)) return 0;
  unsigned i = 0, j = 0;
  while (i < WB_PAGE) {
    unsigned start = i++;
    while (i < WB_PAGE && i - start < 130 && in[i] == in[start]) ++i;
    if (i - start >= 3) {
      if (j + 2 >= WB_PAGE) return WB_PAGE;
      out[j++] = 128 + i - start - 3;
      out[j++] = in[start];
    } else {
      while (i < WB_PAGE && i - start < 128 &&
             !(i + 2 < WB_PAGE && in[i] == in[i+1] && in[i] == in[i+2])) ++i;
      if (j + 1 + i - start >= WB_PAGE) return WB_PAGE;
      out[j++] = i - start - 1;
      memcpy(out + j, in + start, i - start);
      j += i - start;
    }
  }
  return j;
}
static bool unpack(const uint8_t *in, unsigned n, uint8_t *out) {
  unsigned i = 0, j = 0;
  while (i < n) {
    unsigned token = in[i++], count = (token & 127) + (token >= 128 ? 3 : 1);
    unsigned take = token >= 128 ? 1 : count;
    if (take > n - i || count > WB_PAGE - j) return false;
    if (token >= 128) memset(out + j, in[i], count);
    else memcpy(out + j, in + i, count);
    j += count;
    i += take;
  }
  return j == WB_PAGE;
}
enum operation { SAVE, VERIFY, INSTALL };
static void seal(uint8_t *out) {
  sha256_ctx_t h;
  sha256_init(&h);
  sha256_update(&h, (const uint8_t *)&hdr, sizeof hdr);
  sha256_final(&h, out);
}
static bool stream(unsigned slot, enum operation op) {
  which = slot;
  index_in_bank = 1;
  pos = 0;
  if (!access_block(0, false)) return false;
  uint8_t digest[32], *buf = (uint8_t *)wb_plain, *tmp = (uint8_t *)wb_encoded;
  if (op == SAVE) {
    memset(&hdr, 0, sizeof hdr);
    hdr.magic = WB_HEADER;
    hdr.size = live_size();
  } else {
    memcpy(&hdr, wb_io_block.data, sizeof hdr);
    seal(digest);
    if (hdr.magic != WB_HEADER || hdr.crc != wb_crc(&hdr, offsetof(wb_header, crc)) ||
        memcmp(digest, r.seal[slot], 32)) return false;
  }
  if (hdr.size < 8 || hdr.size > WB_END - BASE) return false;
  sha256_ctx_t hash;
  sha256_init(&hash);
  for (unsigned addr = BASE, i = 0; addr < WB_END; addr += WB_PAGE, ++i) {
    otafix_watchdog_feed();
    unsigned n = hdr.lengths[i];
    if (op == SAVE) {
      rd(addr, buf, WB_PAGE);
      hdr.lengths[i] = n = pack(buf, tmp);
      if (!move_bytes(n == WB_PAGE ? buf : tmp, n, true)) return false;
    } else {
      if (n > WB_PAGE) return false;
      if (!n) memset(buf, 255, WB_PAGE);
      else if (n == WB_PAGE) {
        if (!move_bytes(buf, n, false)) return false;
      } else if (!move_bytes(tmp, n, false) || !unpack(tmp, n, buf)) return false;
    }
    if (!i && !bootloader_image_vectors_valid(buf, 8, BASE, hdr.size)) return false;
    if (op == INSTALL) {
      rd(addr, tmp, WB_PAGE);
      if (memcmp(buf, tmp, WB_PAGE)) {
        if (!erase(addr) || (n && !program(addr, wb_plain, WB_PAGE))) return false;
        rd(addr, tmp, WB_PAGE);
        if (memcmp(tmp, buf, WB_PAGE)) return false;
      }
    }
    sha256_update(&hash, buf, WB_PAGE);
  }
  sha256_final(&hash, digest);
  if (op != SAVE) return !memcmp(hdr.digest, digest, 32);
  if (pos && !access_block(index_in_bank, true)) return false;
  memcpy(hdr.digest, digest, 32);
  hdr.crc = wb_crc(&hdr, offsetof(wb_header, crc));
  seal(r.seal[slot]);
  memset(wb_io_block.data, 255, sizeof wb_io_block.data);
  memcpy(wb_io_block.data, &hdr, sizeof hdr);
  return access_block(0, true);
}

static bool live(void) {
  return descriptor(WB_CONTROL) && r.done == 0;
}
// An ordinary LoRa update must keep the active slot and the digest of its
// peer. Invalidate bank zero without erasing the map. The new application
// is completely verified before the settings page is rotated.
bool wb_live(void) { return live(); }
bool wb_invalidate(void) {
  uint32_t invalid = 0;
  return program(0xff000, &invalid, sizeof invalid);
}
#if !defined(WB_HOST) || defined(OTA_DELTA_HOST_TEST)
// While rotating Nordic settings keep a sealed copy of the map and the
// verified image binding in the staging journal. Leave the rollback record
// at the start of its page untouched. A rollback gets its own second entry.
typedef struct {
  wb_record saved;
  uint32_t size, standalone;
  uint8_t hash[32];
  uint32_t crc, valid;
} wb_commit;
#define WB_SEALED 0x43424d57u
_Static_assert(sizeof(wb_commit) <= 2048 - 128, "two OTA checkpoints per journal");
static unsigned checkpoint_at;

static unsigned location(unsigned i) {
  return (i < 2 ? WB_SETUP : 0xec000) + 128 + (i & 1) * 2048;
}
static bool empty_region(unsigned addr, unsigned len) {
  for (unsigned i = 0; i < len; i += 4) {
    uint32_t w;
    rd(addr + i, &w, 4);
    if (w != UINT32_MAX) return false;
  }
  return true;
}

bool wb_reserve(unsigned size, unsigned journal, unsigned limit) {
  checkpoint_at = 0;
  if (!live()) return true;
  for (unsigned i = 0; i < 4; ++i) {
    const unsigned addr = location(i), page = addr & ~(WB_PAGE - 1);
    if (BASE + size > page) continue;
    if (journal) {
      if (page != journal || !empty_region(addr, sizeof(wb_commit))) continue;
    } else if (page + WB_PAGE > limit || !empty_region(page, WB_PAGE)) continue;
    checkpoint_at = addr;
    return true;
  }
  return false;
}

static bool publish(unsigned addr, wb_commit *c) {
  // The app has already been verified. Never let a torn copy resemble
  // a pending switch. Commit the Nordic valid word last, then retire.
  uint32_t zero = 0;
  return erase(0xff000) &&
         program(WB_CONTROL + offsetof(wb_record, done), &zero, 4) &&
         program(WB_CONTROL, &c->saved, offsetof(wb_record, done)) &&
         finish(c->size) &&
         program(addr + offsetof(wb_commit, valid), &zero, 4) &&
         (!c->standalone || erase(addr & ~(WB_PAGE - 1)));
}

bool wb_commit_app(unsigned size, const uint8_t *hash) {
  wb_commit *c = (wb_commit *)wb_plain;
  if (!checkpoint_at || !live() || !empty_region(checkpoint_at, sizeof *c)) return false;
  c->saved = r;
  c->size = size;
  c->standalone = empty_region(checkpoint_at & ~(WB_PAGE - 1), 128);
  memcpy(c->hash, hash, 32);
  c->crc = wb_crc(c, offsetof(wb_commit, crc));
  c->valid = WB_SEALED;
  return program(checkpoint_at, c, offsetof(wb_commit, valid)) &&
         program(checkpoint_at + offsetof(wb_commit, valid), &c->valid, 4) &&
         publish(checkpoint_at, c);
}

bool wb_recover(void) {
  for (unsigned i = 0; i < 4; ++i) {
    const unsigned addr = location(i);
    wb_commit *c = (wb_commit *)wb_plain;
    rd(addr + offsetof(wb_commit, valid), &c->valid, 4);
    if (c->valid != WB_SEALED) continue;
    rd(addr, c, sizeof *c);
    if (c->saved.map.magic != WB_PLAN || c->saved.map.base != BASE ||
        c->saved.done || c->saved.slot > 1 || c->size < 8 ||
        c->size > (addr & ~(WB_PAGE - 1)) - BASE ||
        c->crc != wb_crc(c, offsetof(wb_commit, crc))) continue;
    if (wb_app_matches(c->size, c->hash) && !publish(addr, c)) return false;
  }
  return true;
}
#endif
static bool setup(void) {
  return descriptor(WB_SETUP) && r.done == UINT32_MAX && r.slot == 1 &&
         live_size() <= WB_SETUP - BASE;
}
bool wb_pending(void) { return pending(); }
#if defined(WB_HOST) && !defined(OTA_DELTA_HOST_TEST)
bool ota_rollback_pending(void) { return pending(); }
bool ota_rollback_cancel(void) { return !pending(); }
bool ota_delta_live_app_fits_below(uint32_t limit) {
  return !pending() && !live() && live_size() && BASE < limit && live_size() <= limit - BASE;
}
#endif
bool ota_slot_available(uint8_t slot) {
#if defined(MOTA_GP37_LOCAL_PACK)
  if (!ota_resident_has_s140()) return false;
#endif
#if defined(MOTA_ROLLBACK_ENABLED) && (!defined(WB_HOST) || defined(OTA_DELTA_HOST_TEST))
  if (wb_rollback_busy()) return false;
#endif
  return slot < 2 && !pending() && (live() || (slot == 0 && setup()));
}
uint8_t ota_slot_select(uint8_t slot, bool valid) {
  if (!valid || !ota_slot_available(slot) || dfu_power_low()) return OTA_SLOT_REJECTED;
  if (slot == r.slot) return OTA_SLOT_CURRENT;
  // Only the live copy is authoritative until both external streams have
  // been verified. Publish the new intent last, outside the bank being saved.
  bool ok = mount_bank() && stream(slot, VERIFY) &&
            stream(r.slot, SAVE) && stream(r.slot, VERIFY);
  media_close(r.map.medium);
  if (!ok) return OTA_SLOT_REJECTED;
  r.slot = slot;
  r.done = UINT32_MAX;
  r.crc = wb_crc(&r, offsetof(wb_record, crc));
  for (unsigned addr = WB_NEXT; addr <= WB_LAST; addr += sizeof(wb_intent)) {
    wb_intent intent;
    rd(addr, &intent, sizeof intent);
    if (!blank(&intent, sizeof intent)) continue;
    memcpy(intent.seal, r.seal[slot ^ 1], sizeof intent.seal);
    intent.crc = r.crc;
    intent.committed = 0;
    return program(addr, &intent, sizeof intent) && pending() ? OTA_SLOT_ARMED : OTA_SLOT_REJECTED;
  }
  return OTA_SLOT_REJECTED;
}
static bool resume(void) {
  if (!mount_bank() || !stream(r.slot ^ 1, VERIFY) || !stream(r.slot, VERIFY)) return false;
  // Power may disappear at any word. Keep a verified intent at one address
  // while erasing the other. The scratch starts with an invalid stack pointer.
  r.done = UINT32_MAX;
  rd(BASE, wb_plain, sizeof r);
  if (memcmp(wb_plain, &r, sizeof r) && (!erase(BASE) || !program(BASE, &r, sizeof r))) return false;
  if (!erase(0xff000) || !program(WB_CONTROL, &r, sizeof r)) return false;
  if (!stream(r.slot, INSTALL) || !finish(hdr.size)) return false;
  uint32_t complete = 0;
  return program(WB_CONTROL + offsetof(wb_record, done), &complete, sizeof complete);
}
bool wb_apply(void) {
  static const char capability[] __attribute__((used, aligned(4))) = "MC2BANK1";
  __asm__ volatile("" :: "r"(capability));
  if (!pending() || dfu_power_low()) return false;
  bool ok = resume();
  media_close(r.map.medium);
#ifndef WB_HOST
  if (ok) NRF_POWER->GPREGRET2 = 0xACu;
#endif
  return ok;
}
#if defined(WB_HOST) && !defined(OTA_DELTA_HOST_TEST)
bool ota_delta_check_and_apply(void) { return wb_apply(); }
#endif
#endif
