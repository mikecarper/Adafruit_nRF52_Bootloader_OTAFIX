#!/usr/bin/env python3

import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

from ble_recovery_test import function


ROOT = Path(__file__).resolve().parents[1]
LINKERS = [
    ROOT / "linker" / name
    for name in (
        "nrf52.ld",
        "nrf52_debug.ld",
        "nrf52833.ld",
        "nrf52833_debug.ld",
        "nrf52840.ld",
        "nrf52840_debug.ld",
        "nrf52840_packed.ld",
    )
]


def read_linker(path):
    return re.sub(
        r'^[ \t]*INCLUDE[ \t]+"?([\w.-]+)"?[ \t]*$',
        lambda match: read_linker(path.parent / match[1]),
        path.read_text(),
        flags=re.MULTILINE,
    )


class PeerDataLinkerTest(unittest.TestCase):
    def test_gnu_storage_is_one_ordered_record(self):
        source = (ROOT / "src" / "dfu_ble_svc.c").read_text()
        self.assertRegex(
            source,
            r'__attribute__\s*\(\(section\("\.noinit\.peer_data"\)\)\)\s*static\s+'
            r"dfu_ble_retained_peer_data_t\s+m_retained_peer_data\s*;",
        )
        self.assertIn("#define m_peer_data     m_retained_peer_data.peer_data", source)
        self.assertIn("#define m_peer_data_crc m_retained_peer_data.crc", source)

    def test_every_nrf52_linker_pins_the_writer_abi(self):
        for path in LINKERS:
            with self.subTest(linker=path.name):
                text = read_linker(path)
                region = re.search(
                    r"NOINIT\s*\([^)]*\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+)\s*,\s*LENGTH\s*=\s*(0x[0-9A-Fa-f]+)",
                    text,
                )
                self.assertIsNotNone(region)
                self.assertEqual(int(region.group(1), 16), 0x20007F80)
                self.assertGreaterEqual(int(region.group(2), 16), 62)

                section = re.search(r"\.noinit\s*\(NOLOAD\)\s*:\s*\{(.*?)\}\s*>\s*NOINIT", text, re.S)
                self.assertIsNotNone(section)
                body = section.group(1)
                ordered = (
                    "__dfu_peer_data_start__ = .;",
                    "KEEP(*(.noinit.peer_data))",
                    "__dfu_peer_data_end__ = .;",
                    "*(.noinit)",
                    "*(.noinit.*)",
                )
                positions = [body.find(token) for token in ordered]
                self.assertNotIn(-1, positions)
                self.assertEqual(positions, sorted(positions))

                self.assertRegex(
                    text,
                    r"ASSERT\s*\(\s*__dfu_peer_data_start__\s*==\s*ORIGIN\s*\(\s*NOINIT\s*\)",
                )
                self.assertRegex(
                    text,
                    r"ASSERT\s*\(\s*__dfu_peer_data_end__\s*-\s*__dfu_peer_data_start__\s*==\s*62",
                )

    def test_peer_copy_keeps_adjacent_bytes_and_crc_intact_until_recalculation(self):
        source = (ROOT / "src" / "dfu_ble_svc.c").read_text()
        copy = function(source, "static uint32_t dfu_ble_peer_data_set(")
        harness = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef struct { uint8_t bytes[60]; } dfu_ble_peer_data_t;
typedef struct { dfu_ble_peer_data_t peer_data; uint16_t crc; } retained_t;
static struct { uint8_t before[64]; retained_t record; uint8_t after[64]; } storage;
#define m_peer_data storage.record.peer_data
#define m_peer_data_crc storage.record.crc
enum { NRF_SUCCESS = 0, NRF_ERROR_NULL = 7 };
static uint16_t expected_old_crc;
static uint16_t checksum(uint8_t const *data, size_t size) {
    uint16_t sum = 0x1234u;
    for (size_t i = 0; i < size; ++i) sum = (uint16_t)(sum + data[i]);
    return sum;
}
static uint16_t crc16_compute(uint8_t const *data, size_t size, void const *previous) {
    assert(data == (uint8_t const *)&m_peer_data && size == sizeof(m_peer_data));
    assert(previous == NULL && m_peer_data_crc == expected_old_crc);
    return checksum(data, size);
}
'''
        harness += copy
        harness += r'''
static void run_case(int shift) {
    uint8_t *bytes = (uint8_t *)&storage;
    for (size_t i = 0; i < sizeof(storage); ++i) bytes[i] = (uint8_t)(i * 7u + 3u);
    uint8_t before[64], after[64], expected[60];
    memcpy(before, storage.before, sizeof(before));
    memcpy(after, storage.after, sizeof(after));
    uint8_t *src = (uint8_t *)&m_peer_data + shift;
    memcpy(expected, src, sizeof(expected));
    expected_old_crc = m_peer_data_crc;
    assert(dfu_ble_peer_data_set((dfu_ble_peer_data_t *)src) == NRF_SUCCESS);
    assert(memcmp(&m_peer_data, expected, sizeof(expected)) == 0);
    assert(memcmp(storage.before, before, sizeof(before)) == 0);
    assert(memcmp(storage.after, after, sizeof(after)) == 0);
    assert(m_peer_data_crc == checksum(expected, sizeof(expected)));
}
int main(void) {
    for (int shift = -64; shift <= 64; shift += 8) run_case(shift);
    expected_old_crc = m_peer_data_crc;
    assert(dfu_ble_peer_data_set(NULL) == NRF_ERROR_NULL);
    assert(m_peer_data_crc == expected_old_crc);
}
'''
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / ("peer-copy.exe" if os.name == "nt" else "peer-copy")
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-x", "c", "-", "-o", str(binary)], input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
