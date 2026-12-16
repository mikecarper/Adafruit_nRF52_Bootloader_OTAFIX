#ifndef NRF_H
#define NRF_H
#include <stdint.h>
const void *pstorage_test_flash(uint32_t address);
#define PSTORAGE_FLASH_PTR(address) pstorage_test_flash(address)
#endif
