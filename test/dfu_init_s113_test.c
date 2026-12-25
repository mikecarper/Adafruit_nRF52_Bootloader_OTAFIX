// Run the actual S113 Legacy init check on a host. Mock only the
// installed FWID read, using the existing Nordic host-test headers.
#include <assert.h>
#include <stdio.h>
#include "dfu_types.h"

static uint16_t installed = 0x0102;
#undef SD_FWID_GET
#define SD_FWID_GET(base) ((base) == MBR_SIZE ? installed : 0u)
#define S113 1
#define MOTA_SOFTDEVICE_FWID 0x0102u
#include "../src/dfu_init.c"

int main(void) {
  uint8_t init[] = {0x52, 0, 0x68, 0xce, 0xff, 0xff, 0xff, 0xff, 1, 0, 2, 1, 0, 0};
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_APP, 64) == NRF_SUCCESS);
  installed = 0x00b6;
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_APP, 64) == NRF_ERROR_INVALID_DATA);
  installed = 0x0102;
  init[10] = 0xfe;
  init[11] = 0xff;
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_APP, 64) == NRF_ERROR_INVALID_DATA);
  init[10] = 0xb6;
  init[11] = 0;
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_APP, 64) == NRF_ERROR_INVALID_DATA);
  puts("PASS S113 Legacy init requires matching package and installed FWID");
}
