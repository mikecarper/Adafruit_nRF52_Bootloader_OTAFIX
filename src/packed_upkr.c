// Byte-mode Upkr --nrf52 from https://github.com/mikecarper/upkr.
// Based on exoticorn/upkr (Unlicense). All code here runs before
// the SRAM image exists. Keep the packed_boot_ prefix for the linker script.
#include "packed_upkr.h"
#include "watchdog.h"

#include <string.h>

#ifdef MOTA_GP37_LOCAL_PACK
// The packer selects the Thumb BCJ filter when this decoder is linked.
// Boot and S140 restoration decode BL immediates. Only S140 storage encodes them.
__attribute__((noinline, used)) void packed_boot_restore_thumb_calls(uint16_t *code, unsigned halfwords, bool encode) {
  for (unsigned i = 0; i + 1 < halfwords; ++i) {
    // A matched call advances by two halfwords and can skip a boundary.
    if ((i & 2047u) < 2u) otafix_watchdog_feed();
    if (code[i] >> 11 != 0x1eu || code[i + 1] >> 11 != 0x1fu) continue;
    unsigned target = ((code[i] & 0x7ffu) << 11) | (code[i + 1] & 0x7ffu);
    unsigned offset = target + (encode ? i + 2u : -(i + 2u)); // Thumb PC is four bytes ahead.
    code[i] = 0xf000u | ((offset >> 11) & 0x7ffu);
    code[i + 1] = 0xf800u | (offset & 0x7ffu);
    ++i;
  }
}
#endif

// Each halfword parity needs one offset flag and three number trees
// (distance, length for nearby matches, length for distant matches).
// At most 17 bits are decoded per number, so the trees need 34 slots.
enum { TREE = 34, GROUP = 1 + 3 * TREE, FLAGS = 512, MATCHES = FLAGS + 2 };

typedef struct {
  const uint8_t *next;
  const uint8_t *end;
  uint32_t       state;
  uint8_t        probs[MATCHES + 2 * GROUP];
  bool           failed;
} upkr_stream_t;

static unsigned packed_boot_bit(upkr_stream_t *s, unsigned context) {
  uint32_t state = s->state;
  while (state < 4096) {
    if (s->next == s->end) {
      s->failed = true;
      return 0;
    }
    state = (state << 8) | *s->next++;
  }
  unsigned p = s->probs[context];
  unsigned low = state & 255;
  if (low < p) {
    s->state = p * (state >> 8) + low;
    s->probs[context] = p + ((276 - p) >> 5);
    return 1;
  }
  s->state = (256 - p) * (state >> 8) + low - p;
  s->probs[context] = p - ((p + 20) >> 5);
  return 0;
}

// Interleaved gamma code. The program is at most 64 KiB, so neither a
// length nor a distance plus one can require more than 17 bits.
static unsigned packed_boot_number(upkr_stream_t *s, unsigned context) {
  unsigned value = 0;
  for (unsigned bit = 0; bit <= 16; ++bit, context += 2) {
    if (!packed_boot_bit(s, context)) return value | (1u << bit);
    value |= packed_boot_bit(s, context + 1) << bit;
  }
  s->failed = true;
  return 0;
}

bool packed_boot_upkr(uint8_t *output, unsigned size, const uint8_t *input, unsigned stored) {
  upkr_stream_t s;
  s.next = input;
  s.end = input + stored;
  s.state = 0;
  s.failed = false;
  memset(s.probs, 128, sizeof(s.probs));

  unsigned pos = 0, distance = 0, last_feed = 0;
  bool previous_match = false;
  while (!s.failed) {
    unsigned parity = pos & 1u;
    unsigned base = parity << 8;
    if (packed_boot_bit(&s, previous_match ? FLAGS + parity : base)) {
      unsigned group = MATCHES + GROUP * parity;
      if (previous_match || packed_boot_bit(&s, group)) {
        distance = packed_boot_number(&s, group + 1) - 1;
        if (!distance) {
          // The end marker must consume the entire stream and restore the
          // encoder's initial rANS state. The caller also checks the CRC.
          return !s.failed && pos == size && s.next == s.end && s.state == 4096;
        }
      }
      unsigned length = packed_boot_number(&s, group + 1 + TREE + (distance > 256 ? TREE : 0));
      if (s.failed || !distance || distance > pos || length > size - pos) return false;
      while (length--) {
        output[pos] = output[pos - distance];
        ++pos;
        if (pos - last_feed >= 4096) {
          otafix_watchdog_feed();
          last_feed = pos;
        }
      }
      previous_match = true;
    } else {
      if (pos == size) return false;
      unsigned value = 1;
      while (value < 256) value = (value << 1) | packed_boot_bit(&s, base + value);
      output[pos++] = (uint8_t)value;
      if (pos - last_feed >= 4096) {
        otafix_watchdog_feed();
        last_feed = pos;
      }
      previous_match = false;
    }
  }
  return false;
}
