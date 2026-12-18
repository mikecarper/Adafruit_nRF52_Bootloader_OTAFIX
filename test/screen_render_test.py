#!/usr/bin/env python3
"""Render production recovery screens and check their bounds and information rows."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ('heltec_t096', 'heltec_t114', 'heltec_t1', 'heltec_rc52')

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "boards.h"
#include "dfu_status.h"
static unsigned calls;
static unsigned char pixels[DISPLAY_HEIGHT][DISPLAY_WIDTH];
static bool ble, locked;
static bool is_ota(void) { return ble; }
#define MESH_USB_LOCK_FS NULL
#define mesh_usb_locked(fs) locked
static uint32_t write_started, write_bytes, write_total;
enum { STATUS_WIDTH = 150 };
static bool display_present = true;
static void tft_row(unsigned left, unsigned y, const uint8_t *line, unsigned width) {
  assert(left + width <= DISPLAY_WIDTH && y < DISPLAY_HEIGHT - 8);
  for (unsigned x = 0; x < width; ++x) {
    assert(!pixels[y][left + x]); // The hint must not cover the file or device name.
    pixels[y][left + x] = line[2 * x];
  }
}
uint8_t dfu_usb_countdown;
#include "hint.inc"
void board_display_draw_line(int x, const uint8_t *data, int length) {
  assert(x == (int)calls && x < DISPLAY_WIDTH);
  assert(length == DISPLAY_HEIGHT * 2);
  calls++;
  for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
    assert(data[y * 2] == data[y * 2 + 1]);
    assert(data[y * 2] == 0 || data[y * 2] == 255);
    pixels[y][x] = data[y * 2];
  }
}
void screen_draw_drag(void);
void screen_draw_ble(void);
static void save(const char *path) {
  assert(calls == DISPLAY_WIDTH);
#ifdef DFU_WAIT_SCREEN
  unsigned lit = 0;
  for (int y = DISPLAY_HEIGHT / 2 - 10; y < DISPLAY_HEIGHT / 2 + 10; ++y)
    for (int x = 0; x < DISPLAY_WIDTH; ++x) lit += pixels[y][x] != 0;
  assert(lit > 20);
#else
  for (int row = 1; row <= 4; ++row) {
    unsigned lit = 0;
    int middle = DISPLAY_HEIGHT * row / 6;
    int half = row % 2 ? 8 : 4;
    for (int y = middle - half; y < middle + half; ++y)
      for (int x = 0; x < DISPLAY_WIDTH; ++x) lit += pixels[y][x] != 0;
    assert(lit > 20);
  }
#endif
  uint8_t columns[STATUS_WIDTH];
  status_columns(columns, DFU_UI_IDLE, 0);
  assert(strlen(dfu_mode_hint()) * 6 <= sizeof(columns));
  board_display_status(columns);
  FILE *file = fopen(path, "wb");
  assert(file);
  fprintf(file, "P5\n%d %d\n255\n", DISPLAY_WIDTH, DISPLAY_HEIGHT);
  assert(fwrite(pixels, 1, sizeof(pixels), file) == sizeof(pixels));
  assert(fclose(file) == 0);
}
int main(int argc, char **argv) {
  assert(argc == 3);
  screen_draw_drag();
  save(argv[1]);
  unsigned char usb[sizeof(pixels)];
  memcpy(usb, pixels, sizeof(usb));
  calls = 0;
  ble = true;
  screen_draw_ble();
  save(argv[2]);
  assert(memcmp(usb, pixels, sizeof(usb)) != 0);
#ifndef DFU_WAIT_SCREEN
  // The model/version portion must survive either transport selection.
  assert(memcmp(usb, pixels, (DISPLAY_HEIGHT / 2 - 8) * DISPLAY_WIDTH) == 0);
#endif
  dfu_usb_countdown = 30;
  assert(strcmp(dfu_mode_hint(), "USB data? BLE in 30s") == 0);
  dfu_usb_countdown = 1;
  assert(strcmp(dfu_mode_hint(), "USB data? BLE in 01s") == 0);
  dfu_usb_countdown = 0;
  locked = true;
  assert(strcmp(dfu_mode_hint(), "USB locked") == 0);
  return 0;
}
'''


def c_function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--render-dir', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        output = args.render_dir or work
        output.mkdir(parents=True, exist_ok=True)
        (work / 'harness.c').write_text(HARNESS, encoding='ascii')
        main_c = (ROOT / 'src/main.c').read_text()
        boards = (ROOT / 'src/boards/boards.c').read_text()
        # Link the actual idle row and TFT writer against the simulated panel.
        (work / 'hint.inc').write_text(
            c_function(main_c, 'const char *dfu_mode_hint(') +
            c_function(boards, 'static void put_number(') +
            c_function(boards, 'static void status_columns(') +
            c_function(boards, 'void board_display_status('),
            encoding='ascii')
        for board in BOARDS:
            header = ROOT / 'src/boards' / board / 'board.h'
            name = board.split('_')[1].upper() + '_DFU'
            (work / 'boards.h').write_text(
                '#pragma once\n#include <stdbool.h>\n#include <stdint.h>\n'
                '#define OTAFIX_RC52_QUALIFICATION_ONLY 1\n'
                f'#include "{header}"\n'
                '#define UF2_VERSION_BASE "v0.11.0-OTAFIX2.4.18"\n'
                f'#define DEVICE_NAME "{name}"\n'
                'void board_display_draw_line(int, const uint8_t *, int);\n',
                encoding='ascii')
            binary = work / board
            sanitizers = ([] if os.name == 'nt' else
                          ['-fsanitize=address,undefined', '-fno-pie', '-no-pie'])
            subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O1', '-g',
                            '-Wall', '-Wextra', '-Werror', *sanitizers,
                            '-DMOTA_INTERNAL_BOOTLOADER_UPDATE=1', '-DDFU_HAS_DISPLAY=1',
                            '-I', str(work), '-I', str(ROOT / 'src'), str(work / 'harness.c'),
                            str(ROOT / 'src/screen.c'), str(ROOT / 'src/images.c'),
                            '-o', str(binary)], check=True)
            subprocess.run([str(binary), str(output / f'{board}-usb.pgm'),
                            str(output / f'{board}-ble.pgm')], check=True)
    print('Recovery screens: full and compact TFT USB/BLE rows PASS')


if __name__ == '__main__':
    main()
