/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2018 Ha Thach for Adafruit Industries
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <string.h>
#include "nrf_sdm.h"
#include "nrf_wdt.h"
#include "watchdog.h"
#include "flash_nrf5x.h"
#include "dfu_power.h"
#include "boards.h"
#include "dfu_types.h"

#define FLASH_CACHE_INVALID_ADDR  0xffffffff
static uint32_t _fl_addr = FLASH_CACHE_INVALID_ADDR;
static uint8_t _fl_buf[CODE_PAGE_SIZE] __attribute__((aligned(4)));

void flash_nrf5x_discard(void)
{
    // An interrupted bootloader UF2 can leave an unflushed staging page in the
    // RAM cache. A new MSC session must reload that page after erasing it rather
    // than merge the new image with bytes from the abandoned transfer.
    _fl_addr = FLASH_CACHE_INVALID_ADDR;
}

void flash_nrf5x_erase (uint32_t dst, uint32_t len)
{
    uint32_t page_addr = dst & ~(CODE_PAGE_SIZE - 1);
    uint32_t const page_count = NRFX_CEIL_DIV(len, CODE_PAGE_SIZE);
    for ( uint32_t i = 0; i < page_count; i++ )
    {
        uint32_t const addr = page_addr + i * CODE_PAGE_SIZE;
        PRINTF("Erase 0x%08lX\r\n", addr);
        otafix_watchdog_feed();
        if (dfu_power_low()) return;
        nrfx_nvmc_page_erase(addr);
        otafix_watchdog_feed();
    }
}

void flash_nrf5x_invalidate_app_settings(void)
{
    // Clear bank_0 and bank_0_crc before changing application or SoftDevice
    // flash. The completed UF2 update erases and rewrites the settings page.
    if (!dfu_power_low()) nrfx_nvmc_word_write(BOOTLOADER_SETTINGS_ADDRESS, 0);
}

// Compare directly with the still-owned source. No page-sized stack copy.
// The caller owns the erase and must not commit a failed transfer.
bool flash_nrf5x_write_erased(uint32_t dst, void const *src, uint32_t len)
{
    uint8_t const *data = src;
    while (len)
    {
        uint32_t n = len < 256u ? len : 256u;
        if (dfu_power_low()) return false;
        nrfx_nvmc_words_write(dst, data, n / sizeof(uint32_t));
        otafix_watchdog_feed();
        if (memcmp((const void *)(uintptr_t)dst, data, n)) return false;
        data += n;
        dst += n;
        len -= n;
    }
    return !dfu_power_low();
}

bool flash_nrf5x_flush(bool need_erase)
{
    uint32_t addr = _fl_addr;
    if (addr == FLASH_CACHE_INVALID_ADDR) return true;

    // Never let a failed page be reused as the contents of physical flash.
    flash_nrf5x_discard();
    if (!memcmp(_fl_buf, (const void *)(uintptr_t)addr, CODE_PAGE_SIZE)) return true;

    if (need_erase) flash_nrf5x_erase(addr, CODE_PAGE_SIZE);
    return flash_nrf5x_write_erased(addr, _fl_buf, CODE_PAGE_SIZE);
}

bool flash_nrf5x_write (uint32_t dst, void const *src, uint32_t len, bool need_erase)
{
    // While something to write...
    while (len > 0) {

        // Align to start of page
        uint32_t page_addr = dst & ~(CODE_PAGE_SIZE - 1);

        // If page changed, write modified contents
        if ( page_addr != _fl_addr )
        {
            if (!flash_nrf5x_flush(need_erase)) return false;

            // Remember new page
            _fl_addr = page_addr;

            // And read its contents
            memcpy(_fl_buf, (void *) page_addr, CODE_PAGE_SIZE);
        }

        // Compute the write offset into the current page
        uint32_t offset_in_page = dst & (CODE_PAGE_SIZE - 1);

        // Compute how many bytes remaining to complete the page
        uint32_t bytes_to_end = CODE_PAGE_SIZE - offset_in_page;

        // Limit the count to the available bytes in the current page
        uint32_t max_bytes = bytes_to_end < len ? bytes_to_end : len;

        // Copy contents to our buffer
        memcpy(_fl_buf + offset_in_page, src, max_bytes);

        // Update variables
        len -= max_bytes;
        dst += max_bytes;
        src  = (void const *) ((uint8_t*)src + max_bytes);
    };
    return true;
}

bool flash_nrf5x_matches(uint32_t dst, void const *src, uint32_t len)
{
    uint32_t const page_addr = dst & ~(CODE_PAGE_SIZE - 1);
    uint32_t const offset = dst & (CODE_PAGE_SIZE - 1);
    if (len > CODE_PAGE_SIZE - offset || len > UINT32_MAX - dst) {
        return false;
    }

    // Bootloader UF2 retries can arrive before the current staging page has
    // reached flash. Compare its pending bytes without forcing a page write.
    void const *stored = page_addr == _fl_addr ? _fl_buf + offset : (void const *)(uintptr_t)dst;
    return memcmp(stored, src, len) == 0;
}
