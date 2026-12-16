#pragma once

// The first destination page was erased during preparation. The HCI sender
// waits for DATA acknowledgement while we erase and write subsequent pages.
static inline bool serial_dfu_write(uint32_t base, uint32_t offset, const void *data, uint32_t length)
{
    uint32_t next_page = MAX(CODE_PAGE_SIZE, NRFX_CEIL_DIV(offset, CODE_PAGE_SIZE) * CODE_PAGE_SIZE);
    if (next_page < offset + length)
    {
        flash_nrf5x_erase(base + next_page, offset + length - next_page);
    }
    return flash_nrf5x_write_erased(base + offset, data, length);
}
