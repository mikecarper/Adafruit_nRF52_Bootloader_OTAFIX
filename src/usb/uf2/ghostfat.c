/*
 * The MIT License (MIT)
 *
 * Copyright (c) Microsoft Corporation
 * Copyright (c) 2020 Ha Thach for Adafruit Industries
 * Copyright (c) 2020 Henry Gabryjelski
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

#include "compile_date.h"

#include "uf2.h"
#include "uf2_app_flash.h"
#if defined(DFU_COMPACT_UI)
  #define UF2_EMPTY_RECOVERY_FILES 1
  #define UF2_COMPACT_RECOVERY_VOLUME 1
#elif defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_BOOTLOADER_UPDATE) || \
    defined(MOTA_SD_BOOTLOADER_UPDATE)
  #define UF2_COMPACT_RECOVERY_VOLUME 1
#endif
#include "uf2_transfer_state.h"
#include "bootloader_image.h"
#include "dfu_image_policy.h"
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  #include "ota_delta.h"
  #include "ota_layout.h"
#endif
#include "configkeys.h"
#include "flash_nrf5x.h"
#include "usb/dfu_write_owner.h"
#include <string.h>
#include <stdio.h>

#include "bootloader.h"
#include "dfu_power.h"
#include "bootloader_settings.h"

//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+

// Add nonstring attribute if supported to avoid errors in GCC 15
#if defined(__has_attribute) && __has_attribute(nonstring)
  #define ATTR_NONSTRING __attribute__((nonstring))
#else
  #define ATTR_NONSTRING
#endif

typedef struct {
    uint8_t JumpInstruction[3];
  uint8_t  OEMInfo[8] ATTR_NONSTRING;
  uint16_t SectorSize;
  uint8_t  SectorsPerCluster;
  uint16_t ReservedSectors;
    uint8_t FATCopies;
    uint16_t RootDirectoryEntries;
    uint16_t TotalSectors16;
    uint8_t MediaDescriptor;
    uint16_t SectorsPerFAT;
    uint16_t SectorsPerTrack;
    uint16_t Heads;
    uint32_t HiddenSectors;
    uint32_t TotalSectors32;
    uint8_t PhysicalDriveNum;
    uint8_t Reserved;
    uint8_t ExtendedBootSig;
    uint32_t VolumeSerialNumber;
    uint8_t  VolumeLabel[11] ATTR_NONSTRING;
    uint8_t  FilesystemIdentifier[8] ATTR_NONSTRING;
} __attribute__((packed)) FAT_BootBlock;

typedef struct {
    char name[8] ATTR_NONSTRING;
    char ext[3] ATTR_NONSTRING;
    uint8_t attrs;
    uint8_t reserved;
    uint8_t createTimeFine;
    uint16_t createTime;
    uint16_t createDate;
    uint16_t lastAccessDate;
    uint16_t highStartCluster;
    uint16_t updateTime;
    uint16_t updateDate;
    uint16_t startCluster;
    uint32_t size;
} __attribute__((packed)) DirEntry;
STATIC_ASSERT(sizeof(DirEntry) == 32);

#if !defined(UF2_COMPACT_RECOVERY_VOLUME)
  struct TextFile {
    const char  name[11] ATTR_NONSTRING;
    const char *content;
  };
#endif


//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+

#define BPB_SECTOR_SIZE           ( 512)
#define BPB_SECTORS_PER_CLUSTER   (   1)
#define BPB_RESERVED_SECTORS      (   1)
#define BPB_NUMBER_OF_FATS        (   2)
#define BPB_ROOT_DIR_ENTRIES      (  64)
#define BPB_TOTAL_SECTORS         CFG_UF2_NUM_BLOCKS
#define BPB_MEDIA_DESCRIPTOR_BYTE (0xF8)
#define FAT_ENTRY_SIZE            (2)
#define FAT_ENTRIES_PER_SECTOR    (BPB_SECTOR_SIZE / FAT_ENTRY_SIZE)
// NOTE: MS specification explicitly allows FAT to be larger than necessary
#define BPB_SECTORS_PER_FAT       ( (BPB_TOTAL_SECTORS / FAT_ENTRIES_PER_SECTOR) + \
                                   ((BPB_TOTAL_SECTORS % FAT_ENTRIES_PER_SECTOR) ? 1 : 0))
#define DIRENTRIES_PER_SECTOR     (BPB_SECTOR_SIZE/sizeof(DirEntry))
#define ROOT_DIR_SECTOR_COUNT     (BPB_ROOT_DIR_ENTRIES/DIRENTRIES_PER_SECTOR)

STATIC_ASSERT(BPB_SECTOR_SIZE                              ==       512); // GhostFAT does not support other sector sizes (currently)
STATIC_ASSERT(BPB_SECTORS_PER_CLUSTER                      ==         1); // GhostFAT presumes one sector == one cluster (for simplicity)
STATIC_ASSERT(BPB_NUMBER_OF_FATS                           ==         2); // FAT highest compatibility
STATIC_ASSERT(sizeof(DirEntry)                             ==        32); // FAT requirement
STATIC_ASSERT(BPB_SECTOR_SIZE % sizeof(DirEntry)           ==         0); // FAT requirement
STATIC_ASSERT(BPB_ROOT_DIR_ENTRIES % DIRENTRIES_PER_SECTOR ==         0); // FAT requirement
STATIC_ASSERT(BPB_SECTOR_SIZE * BPB_SECTORS_PER_CLUSTER    <= (32*1024)); // FAT requirement (64k+ has known compatibility problems)
STATIC_ASSERT(FAT_ENTRIES_PER_SECTOR                       ==       256); // FAT requirement

#define STR0(x) #x
#define STR(x) STR0(x)

#if defined(RECOVERY_ALLOW_ALL_BOARDS) && defined(MOTA_RAK_AUTO_STORE)
  // Leave out the build date in the two historical adaptive recovery bridges;
  // their version marker identifies the source without using scarce flash.
  #define UF2_BUILD_DATE_LINE ""
#else
  #define UF2_BUILD_DATE_LINE "Date: " __DATE__ "\r\n"
#endif

// Preserve the firmware export and a board/version identifier on the
// tightest dual-storage builds. Drop the website redirect first.
#if defined(MOTA_DUAL_BOOT_ENABLED) && !defined(UF2_EMPTY_RECOVERY_FILES) && \
    (defined(MOTA_RAK_AUTO_STORE) || defined(_LILYGO_TECHO_LITE_H))
#define UF2_ID_ONLY 1
#endif

#if defined(UF2_ID_ONLY)
static char const infoUf2File[] = "UF2 Bootloader " UF2_VERSION "\r\nBoard-ID: " UF2_BOARD_ID "\r\n";
#elif !defined(UF2_EMPTY_RECOVERY_FILES)
#if defined(MOTA_GP37_ZEPHYR)
  #define UF2_STACK_INFO "Resident support: optional S140 / Zephyr (MOTAGP37)\r\n"
#elif defined(MOTA_GP37)
  #define UF2_STACK_INFO "Resident support: optional S140 for BLE DFU (MOTAGP37)\r\n"
#elif defined(MOTA_RESIDENT_BRIDGE)
  #define UF2_STACK_INFO "Resident support: S140 / Zephyr (MOTAGP24)\r\n"
#elif defined(MOTA_PREAPP_PAGES)
  #define UF2_STACK_INFO "SoftDevice: none (MOTAGP16)\r\n"
#else
  #define UF2_STACK_INFO "SoftDevice: S" STR(MOTA_SOFTDEVICE_FAMILY) " " STR(MOTA_SOFTDEVICE_FWID) "\r\n"
#endif
#define INFO_UF2_INITIAL_CONTENT                                                   \
  "UF2 Bootloader " UF2_VERSION "\r\n"                                             \
  "Model: " UF2_PRODUCT_NAME "\r\n"                                                \
  "Board-ID: " UF2_BOARD_ID "\r\n"                                                 \
  UF2_BUILD_DATE_LINE                                                              \
  UF2_STACK_INFO

static char const infoUf2File[] = INFO_UF2_INITIAL_CONTENT;

const char indexFile[] =
  // The browser accepts this standalone redirect without wrapper markup.
  "<script>location=\"" UF2_INDEX_URL "\"</script>\n";

STATIC_ASSERT(ARRAY_SIZE(infoUf2File) < BPB_SECTOR_SIZE);
STATIC_ASSERT(ARRAY_SIZE(indexFile) < BPB_SECTOR_SIZE);
#endif

#if !defined(UF2_COMPACT_RECOVERY_VOLUME)
static struct TextFile const info[] = {
    {.name = "INFO_UF2TXT", .content = infoUf2File},
    {.name = "INDEX   HTM", .content = indexFile},

    {.name = "CURRENT UF2", .content = NULL},
};
#define NUM_FILES          ARRAY_SIZE(info)
  #define NUM_INFO_SECTORS (NUM_FILES - 1u)
#elif defined(UF2_ID_ONLY)
  #define NUM_FILES 2u
  #define NUM_INFO_SECTORS 1u
#elif defined(UF2_EMPTY_RECOVERY_FILES)
  #define NUM_FILES 2u
  #define NUM_INFO_SECTORS 0u
#else
  // Keep fixed directory metadata while exposing the standard information files.
  #define NUM_FILES 3u
  #define NUM_INFO_SECTORS 2u
#endif
#define NUM_DIRENTRIES     (NUM_FILES + 1) // Code adds volume label as first root directory entry
#define REQUIRED_ROOT_DIRECTORY_SECTORS ( ((NUM_DIRENTRIES+1) / DIRENTRIES_PER_SECTOR) + \
                                         (((NUM_DIRENTRIES+1) % DIRENTRIES_PER_SECTOR) ? 1 : 0))
STATIC_ASSERT(ROOT_DIR_SECTOR_COUNT >= REQUIRED_ROOT_DIRECTORY_SECTORS);         // FAT requirement -- Ensures BPB reserves sufficient entries for all files
STATIC_ASSERT(NUM_DIRENTRIES < (DIRENTRIES_PER_SECTOR * ROOT_DIR_SECTOR_COUNT)); // FAT requirement -- end directory with unused entry
STATIC_ASSERT(NUM_DIRENTRIES < BPB_ROOT_DIR_ENTRIES);                            // FAT requirement -- Ensures BPB reserves sufficient entries for all files
STATIC_ASSERT(NUM_DIRENTRIES < DIRENTRIES_PER_SECTOR); // GhostFAT bug workaround -- else, code overflows buffer

#define NUM_SECTORS_IN_DATA_REGION (BPB_TOTAL_SECTORS - BPB_RESERVED_SECTORS - (BPB_NUMBER_OF_FATS * BPB_SECTORS_PER_FAT) - ROOT_DIR_SECTOR_COUNT)
#define CLUSTER_COUNT              (NUM_SECTORS_IN_DATA_REGION / BPB_SECTORS_PER_CLUSTER)

// Ensure cluster count results in a valid FAT16 volume!
STATIC_ASSERT( CLUSTER_COUNT >= 0x0FF5 && CLUSTER_COUNT < 0xFFF5 );

// Many existing FAT implementations have small (1-16) off-by-one style errors
// So, avoid being within 32 of those limits for even greater compatibility.
STATIC_ASSERT( CLUSTER_COUNT >= 0x1015 && CLUSTER_COUNT < 0xFFD5 );


#define UF2_FIRMWARE_BYTES_PER_SECTOR 256
STATIC_ASSERT((USER_FLASH_END - USER_FLASH_START) % UF2_FIRMWARE_BYTES_PER_SECTOR == 0);
STATIC_ASSERT(BOOTLOADER_ADDR_NEW_RECEIVED % CODE_PAGE_SIZE == 0);
#if defined(NRF52840_XXAA)
STATIC_ASSERT(BOOTLOADER_ADDR_NEW_RECEIVED + DFU_BL_IMAGE_MAX_SIZE <= MOTA_NRF52_EXTRAFS_START);
#endif

#define FS_START_FAT0_SECTOR      BPB_RESERVED_SECTORS
#define FS_START_FAT1_SECTOR      (FS_START_FAT0_SECTOR + BPB_SECTORS_PER_FAT)
#define FS_START_ROOTDIR_SECTOR   (FS_START_FAT1_SECTOR + BPB_SECTORS_PER_FAT)
#define FS_START_CLUSTERS_SECTOR  (FS_START_ROOTDIR_SECTOR + ROOT_DIR_SECTOR_COUNT)

#define CURRENT_FIRST_CLUSTER (2u + NUM_INFO_SECTORS)
#define CURRENT_FIRST_LBA     (FS_START_CLUSTERS_SECTOR + NUM_INFO_SECTORS)
#define CURRENT_MAX_BLOCKS    ((USER_FLASH_END - USER_FLASH_START) / UF2_FIRMWARE_BYTES_PER_SECTOR)
STATIC_ASSERT(CURRENT_FIRST_CLUSTER + CURRENT_MAX_BLOCKS <= CLUSTER_COUNT + 2u);

// Keep the historical CURRENT.UF2 fallback. Only a valid, recorded application
// can extend readback into the last 40 KiB, which may hold private settings.
#if defined(NRF52840_XXAA) && USER_FLASH_END > 0xEA000u
#define CURRENT_FALLBACK_END 0xEA000u
#else
#define CURRENT_FALLBACK_END USER_FLASH_END
#endif

static uint32_t current_blocks;
static uint8_t current_padding;

#if defined(UF2_COMPACT_RECOVERY_VOLUME)
// Emit fixed FAT metadata as bytes instead of synthesizing many packed-field
// stores at runtime. Each information file occupies one sector.
static const DirEntry compactFiles[] = {
#if defined(UF2_EMPTY_RECOVERY_FILES)
  {.name = "INFO_UF2", .ext = "TXT"},
  {.name = "CURRENT ", .ext = "UF2"},
#else
  {.name = "INFO_UF2", .ext = "TXT", .startCluster = 2, .size = sizeof(infoUf2File) - 1},
#if defined(UF2_ID_ONLY)
  {.name = "CURRENT ", .ext = "UF2"},
#else
  {.name = "INDEX   ", .ext = "HTM", .startCluster = 3, .size = sizeof(indexFile) - 1},
  {.name           = "CURRENT ",
   .ext            = "UF2",
   .createTimeFine = __SECONDS_INT__ % 2 * 100,
   .createTime     = __DOSTIME__,
   .createDate     = __DOSDATE__,
   .lastAccessDate = __DOSDATE__,
   .updateTime     = __DOSTIME__,
   .updateDate     = __DOSDATE__},
#endif
#endif
};
STATIC_ASSERT(ARRAY_SIZE(compactFiles) == NUM_FILES);
#endif


static FAT_BootBlock const BootBlock = {
    .JumpInstruction      = {0xeb, 0x3c, 0x90},
    .OEMInfo              = "UF2 UF2 ",
    .SectorSize           = BPB_SECTOR_SIZE,
    .SectorsPerCluster    = BPB_SECTORS_PER_CLUSTER,
    .ReservedSectors      = BPB_RESERVED_SECTORS,
    .FATCopies            = BPB_NUMBER_OF_FATS,
    .RootDirectoryEntries = BPB_ROOT_DIR_ENTRIES,
    .TotalSectors16       = (BPB_TOTAL_SECTORS > 0xFFFF) ? 0 : BPB_TOTAL_SECTORS,
    .MediaDescriptor      = BPB_MEDIA_DESCRIPTOR_BYTE,
    .SectorsPerFAT        = BPB_SECTORS_PER_FAT,
    .SectorsPerTrack      = 1,
    .Heads                = 1,
    .TotalSectors32       = (BPB_TOTAL_SECTORS > 0xFFFF) ? BPB_TOTAL_SECTORS : 0,
    .PhysicalDriveNum     = 0x80, // to match MediaDescriptor of 0xF8
    .ExtendedBootSig      = 0x29,
    // The firmware export has a different allocation from the marker volume.
#if defined(UF2_EMPTY_RECOVERY_FILES)
    .VolumeSerialNumber   = 0x00420046,
#else
    .VolumeSerialNumber   = 0x00420045,
#endif
    .VolumeLabel          = UF2_VOLUME_LABEL,
    .FilesystemIdentifier = "FAT16   ",
};

//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+
static inline bool is_uf2_block (UF2_Block const *bl)
{
  return (bl->magicStart0 == UF2_MAGIC_START0) &&
         (bl->magicStart1 == UF2_MAGIC_START1) &&
         (bl->magicEnd == UF2_MAGIC_END) &&
         (bl->flags & UF2_FLAG_FAMILYID) &&
         !(bl->flags & UF2_FLAG_NOFLASH) &&
         (bl->payloadSize == UF2_FIRMWARE_BYTES_PER_SECTOR) &&
         !(bl->targetAddr & 0xff);
}

// used when upgrading bootloader
static inline bool in_bootloader_space (uint32_t addr)
{
  return BOOTLOADER_ADDR_START <= addr && addr < BOOTLOADER_ADDR_END;
}

// used when upgrading bootloader
static inline bool in_uicr_space(uint32_t addr)
{
  return addr == 0x10001000;
}

//--------------------------------------------------------------------+
//
//--------------------------------------------------------------------+

void uf2_init(void) {
  bootloader_settings_t const* settings;
  bootloader_util_settings_get(&settings);
  uint32_t const app_start = DFU_BANK_0_REGION_START;
  uint32_t const recorded_size = settings->bank_0_size;
#if defined(NRF52840_XXAA)
  uint32_t const app_size = settings->bank_0 == BANK_VALID_APP ?
                            bootloader_app_size(recorded_size) : recorded_size;
#else
  uint32_t const app_size = recorded_size;
#endif

  // Freeze the allocation when USB starts. Settings can be invalidated by a
  // new copy, but the host still has the old read-only cluster chain cached.
  current_blocks = (CURRENT_FALLBACK_END - USER_FLASH_START) / UF2_FIRMWARE_BYTES_PER_SECTOR;
  current_padding = 0;
  if (app_start - USER_FLASH_START < USER_FLASH_END - USER_FLASH_START &&
      app_size - 1u < USER_FLASH_END - app_start &&
      (app_start + app_size <= CURRENT_FALLBACK_END ||
       (settings->bank_0 == BANK_VALID_APP && bootloader_app_is_valid()))) {
    current_blocks = (app_start - USER_FLASH_START + app_size + UF2_FIRMWARE_BYTES_PER_SECTOR - 1u) /
                     UF2_FIRMWARE_BYTES_PER_SECTOR;
    // Reclaimed installer bytes may start inside the last UF2 sector.
    if (app_size < recorded_size) current_padding = (uint8_t)(0u - app_size);
  }
}

/*------------------------------------------------------------------*/
/* Read the recovery volume
 *------------------------------------------------------------------*/
void padded_memcpy (char *dst, char const *src, int len)
{
  for ( int i = 0; i < len; ++i )
  {
    if ( *src ) {
      *dst = *src++;
    } else {
      *dst = ' ';
    }
    dst++;
  }
}

// Bound LTO expansion into TinyUSB's read-command dispatcher.
__attribute__((noinline)) void read_block(uint32_t block_no, uint8_t *data) {
    memset(data, 0, BPB_SECTOR_SIZE);
    uint32_t sectionIdx = block_no;

    if (block_no == 0) { // Requested boot block
        memcpy(data, &BootBlock, sizeof(BootBlock));
        data[510] = 0x55; // Always at offsets 510/511, even when BPB_SECTOR_SIZE is larger
        data[511] = 0xaa; // Always at offsets 510/511, even when BPB_SECTOR_SIZE is larger
        // logval("data[0]", data[0]);
    } else if (block_no < FS_START_ROOTDIR_SECTOR) {  // Requested FAT table sector
        sectionIdx -= FS_START_FAT0_SECTOR;
        // logval("sidx", sectionIdx);
        if (sectionIdx >= BPB_SECTORS_PER_FAT) {
            sectionIdx -= BPB_SECTORS_PER_FAT; // second FAT is same as the first...
        }
        if (sectionIdx == 0) {
            // first FAT entry must match BPB MediaDescriptor
            data[0] = BPB_MEDIA_DESCRIPTOR_BYTE;
            // FAT16 reserves entries 0 and 1. Each text file ends after one cluster.
            memset(data + 1, 0xff, CURRENT_FIRST_CLUSTER * FAT_ENTRY_SIZE - 1u);
        }
        uint32_t const first = sectionIdx * FAT_ENTRIES_PER_SECTOR;
        uint32_t const end = CURRENT_FIRST_CLUSTER + current_blocks;
        uint32_t const start = first < CURRENT_FIRST_CLUSTER ? CURRENT_FIRST_CLUSTER : first;
        for (uint32_t cluster = start; cluster - first < FAT_ENTRIES_PER_SECTOR && cluster < end; ++cluster) {
            uint16_t const next = cluster + 1u == end ? 0xffffu : cluster + 1u;
            memcpy(data + (cluster - first) * FAT_ENTRY_SIZE, &next, sizeof(next));
        }
    } else if (block_no < FS_START_CLUSTERS_SECTOR) { // Requested root directory sector

        sectionIdx -= FS_START_ROOTDIR_SECTOR;

        DirEntry *d = (void *)data;
#if !defined(UF2_COMPACT_RECOVERY_VOLUME)
        int remainingEntries = DIRENTRIES_PER_SECTOR;
#endif
        if (sectionIdx == 0) { // volume label first
            // volume label is first directory entry
            padded_memcpy(d->name, (char const *) BootBlock.VolumeLabel, 11);
            d->attrs = 0x28;
            d++;
#if defined(UF2_COMPACT_RECOVERY_VOLUME)
            memcpy(d, compactFiles, sizeof(compactFiles));
#else
            remainingEntries--;
#endif
        }

#if !defined(UF2_COMPACT_RECOVERY_VOLUME)
        for (uint32_t i = DIRENTRIES_PER_SECTOR * sectionIdx;
             remainingEntries > 0 && i < NUM_FILES;
             i++, d++) {

            struct TextFile const * inf = &info[i];
            padded_memcpy(d->name, inf->name, 11);
            d->createTimeFine   = __SECONDS_INT__ % 2 * 100;
            d->createTime       = __DOSTIME__;
            d->createDate       = __DOSDATE__;
            d->lastAccessDate   = __DOSDATE__;
            // DIR_WrtTime and DIR_WrtDate must be supported
            d->updateTime       = __DOSTIME__;
            d->updateDate       = __DOSDATE__;
            if (inf->content) {
                d->startCluster = i + 2;
                d->size = strlen(inf->content);
            }
        }
#endif
        if (sectionIdx == 0) {
            DirEntry* current = (DirEntry*)data + NUM_FILES;
            current->attrs = 0x01; // FAT read-only attribute
            current->startCluster = CURRENT_FIRST_CLUSTER;
            current->size = current_blocks * BPB_SECTOR_SIZE;
        }

#if !defined(UF2_EMPTY_RECOVERY_FILES)
    } else if (block_no < FS_START_CLUSTERS_SECTOR + NUM_INFO_SECTORS) {
        sectionIdx -= FS_START_CLUSTERS_SECTOR;
#if !defined(UF2_COMPACT_RECOVERY_VOLUME)
        memcpy(data, info[sectionIdx].content, strlen(info[sectionIdx].content));
#elif defined(UF2_ID_ONLY)
        memcpy(data, infoUf2File, sizeof(infoUf2File) - 1);
#else
        if (sectionIdx == 0) {
            memcpy(data, infoUf2File, sizeof(infoUf2File) - 1);
        } else {
            memcpy(data, indexFile, sizeof(indexFile) - 1);
        }
#endif
#endif
    } else if (block_no - CURRENT_FIRST_LBA < current_blocks) {
        uint32_t const index = block_no - CURRENT_FIRST_LBA;
        UF2_Block* block = (void*)data;
        block->magicStart0 = UF2_MAGIC_START0;
        block->magicStart1 = UF2_MAGIC_START1;
        block->magicEnd = UF2_MAGIC_END;
        block->flags = UF2_FLAG_FAMILYID;
        block->targetAddr = USER_FLASH_START + index * UF2_FIRMWARE_BYTES_PER_SECTOR;
        block->payloadSize = UF2_FIRMWARE_BYTES_PER_SECTOR;
        block->blockNo = index;
        block->numBlocks = current_blocks;
        block->familyID = CFG_UF2_BOARD_APP_ID;
        uint32_t const pad = index + 1u == current_blocks ? current_padding : 0u;
        memcpy(block->data, (void const*)(uintptr_t)block->targetAddr, block->payloadSize - pad);
        if (pad) memset(block->data + block->payloadSize - pad, 0xff, pad);
    }
}

/*------------------------------------------------------------------*/
/* Write UF2
 *------------------------------------------------------------------*/

#if defined(NRF52840_XXAA)
STATIC_ASSERT(MOTA_NRF52_INTERNAL_BL_SLOT_START + DFU_BL_IMAGE_MAX_SIZE <= MOTA_NRF52_APP_END);
static uint32_t selected_bootloader_stage;

uint32_t bootloader_staging_address(void) {
  return selected_bootloader_stage ? selected_bootloader_stage : BOOTLOADER_ADDR_NEW_RECEIVED;
}

void bootloader_staging_reset(void) {
  selected_bootloader_stage = 0;
}

static __attribute__((cold)) uint32_t bootloader_staging_candidate(bool allow_endf_scan) {
  uint32_t const start = BOOTLOADER_ADDR_NEW_RECEIVED;
  // Validate the installed image once. Repeating its full CRC or searching
  // for an EndF beyond a known boundary can miss the serial START deadline.
  if (!bootloader_app_is_valid())
    return bootloader_flash_is_erased(start, start + DFU_BL_IMAGE_MAX_SIZE) ? start : 0;

  const bootloader_settings_t *settings;
  bootloader_util_settings_get(&settings);
  uint32_t const base = DFU_BANK_0_REGION_START;
  uint32_t const recorded = settings->bank_0_size;
  uint32_t const size = bootloader_app_size(recorded);
  bool const bounded = base < start && size - 1u < start - base;
#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || defined(MOTA_QSPI_BOOTLOADER_UPDATE)
  // A sealed app can reuse a blank slot or a copy of the installed loader.
  // A reclaimed installer tail must be blank, even with a verified EndF.
  if (bounded || !size || settings->bank_0 != BANK_VALID_APP) {
    bool const blank = bootloader_flash_is_erased(start, start + DFU_BL_IMAGE_MAX_SIZE);
    if (blank || size >= recorded || recorded <= start - base) {
      if (bounded && settings->format_version == BOOTLOADER_SETTINGS_FORMAT_VERSION &&
          (blank || memcmp((const void *)(uintptr_t)start, (const void *)BOOTLOADER_ADDR_START,
                           DFU_BL_IMAGE_MAX_SIZE) == 0)) return start;
      // Legacy DFU needs its START acknowledgement within one second.
      // Hashing a large app can take several seconds. Leave uncertain
      // scratch untouched and look for an erased alternate slot instead.
      if (allow_endf_scan && ota_delta_live_app_fits_below(start)) return start;
    }
  }
#else
  (void)allow_endf_scan;
  if (bounded) return start;
#endif
#if defined(MOTA_GP37_FIELD)
  // A successful MeshCore LoRa install can leave an exact copy of this
  // loader in its fixed internal slot. A large application may cover the
  // default slot. Never reclaim an active package or a partial copy.
  uint32_t const mirror = MOTA_NRF52_INTERNAL_BL_SLOT_START;
  if (settings->bank_0 == BANK_VALID_APP &&
      settings->format_version == BOOTLOADER_SETTINGS_FORMAT_VERSION &&
      recorded - 1u < mirror - base && ota_resident_has_s140()) {
    if (memcmp((const void *)(uintptr_t)mirror, (const void *)BOOTLOADER_ADDR_START,
               DFU_BL_IMAGE_MAX_SIZE) == 0) return mirror;
  #if defined(MOTA_STANDARD_PACK)
    if (ota_resident_pack_disposable(recorded)) return mirror;
  #endif
  }
#endif
  // The app can prepare a free span before DFU. Check every word in ten
  // consecutive pages, excluding the ExtraFS superblock and InternalFS.
  uint32_t blank = 0;
  for (uint32_t page = MOTA_NRF52_APP_END - MOTA_NRF52_FLASH_PAGE;
       page > MOTA_NRF52_EXTRAFS_START; page -= MOTA_NRF52_FLASH_PAGE) {
    blank = bootloader_flash_is_erased(page, page + MOTA_NRF52_FLASH_PAGE) ?
            blank + MOTA_NRF52_FLASH_PAGE : 0;
    if (blank == DFU_BL_IMAGE_MAX_SIZE)
      return base < page && recorded - 1u < page - base ? page : 0;
  }
  return 0;
}

__attribute__((cold)) bool bootloader_staging_available(void) {
  return selected_bootloader_stage || bootloader_staging_candidate(true);
}

__attribute__((cold)) bool bootloader_staging_begin(bool allow_endf_scan) {
  // Selection owns this slot until reset or an application update. Erasing a
  // full-bank staging page can invalidate the old app CRC during this boot.
  if (selected_bootloader_stage) return true;
  selected_bootloader_stage = bootloader_staging_candidate(allow_endf_scan);
  return selected_bootloader_stage != 0;
}
#endif

static bool erase_bootloader_staging(WriteState* state) {
  if (state->bootloaderStagingErased) {
    return true;
  }

#if defined(NRF52840_XXAA)
  if (!state->bootloaderEraseOffset && !bootloader_staging_begin(true)) {
#if defined(DUALBANK_FW) || defined(SIGNED_FW)
    const bool can_overwrite = false;
#else
    const bool can_overwrite = DFU_BANK_0_REGION_START <= BOOTLOADER_ADDR_NEW_RECEIVED;
#endif
    if (!can_overwrite) {
      state->aborted = true;
      return false;
    }
    // With no separate slot, bootloader_staging_address() defaults to
    // application flash below ExtraFS. Invalidate before the first erase
    // so an interrupted copy cannot boot the overwritten application.
    flash_nrf5x_invalidate_app_settings();
  }
#endif

  if (!state->bootloaderEraseOffset) {
    board_dfu_status(DFU_UI_ERASE);
  }
  uint32_t const page_addr = bootloader_staging_address() + state->bootloaderEraseOffset;
  flash_nrf5x_erase(page_addr, CODE_PAGE_SIZE);
  state->bootloaderEraseOffset += CODE_PAGE_SIZE;
  state->bootloaderStagingErased = state->bootloaderEraseOffset >= DFU_BL_IMAGE_MAX_SIZE;

  // Return busy after every page, including the last one. TinyUSB then yields
  // to the bootloader main loop before either erasing another page or writing
  // the first staged block, bounding each retry to one full-page erase.
  return false;
}

static bool prepare_app_block(UF2_Block const* block, WriteState* state) {
  uint32_t const page = (block->targetAddr - USER_FLASH_START) / CODE_PAGE_SIZE;
  switch (uf2_app_flash_next_action(&state->appSettingsInvalidated,
                                    state->appErasedMask, page)) {
    case UF2_APP_FLASH_INVALIDATE_SETTINGS: {
      // Fail closed before changing any application or SoftDevice page. The
      // reset boundary in main() has already cleared stale ACL/BPROT state, so
      // this one-way settings write is safe after either direct handoff.
      // Direct app UF2 does not use the legacy page cache. Its previous owner
      // must have released the USB writer before this transfer can start.
      flash_nrf5x_discard();
      if (!state->numWritten) {
        board_dfu_status(DFU_UI_ERASE);
      }
      flash_nrf5x_invalidate_app_settings();
      return false;
    }

    case UF2_APP_FLASH_ERASE_PAGE:
      // Complete exactly one page erase, then return busy. Hardware A/B testing
      // proved the partial-NVMC retry path introduced in OTAFIX 2.4.3 can drop
      // the USB mass-storage device on its first application sector. A complete
      // page erase is the known-good nRF52 path; the MSC-local busy scheduler
      // yields to the main loop before this sector is retried and programmed.
      flash_nrf5x_erase(block->targetAddr, CODE_PAGE_SIZE);
      return false;

    case UF2_APP_FLASH_PROGRAM_BLOCK:
      return true;
  }

  return false;
}

/**
 * Write an uf2 block wrapped by 512 sector.
 * @return number of bytes processed or a special result
 *  UF2_WRITE_CONFLICT : another USB interface owns the firmware write
 *  UF2_WRITE_TOO_LARGE : declared application size exceeds available flash
 *  -1 : if not an uf2 block
 * 512 : write is successful (BPB_SECTOR_SIZE == 512)
 *   0 : is busy with flashing, tinyusb stack will call write_block again with the same parameters later on
 */
// Keep the UF2 state machine outside TinyUSB's transfer-event stack frame.
__attribute__((noinline)) int write_block(uint32_t block_no, uint8_t* data, WriteState* state) {
  UF2_Block* block = (void*)data;

  if (state->aborted) {
    return -1;
  }

  // A host can replay cached CURRENT.UF2 sectors in the same WRITE10 as a
  // new file. Skip the synthetic extent before it can set transfer geometry.
  if (block_no - CURRENT_FIRST_LBA < current_blocks || !is_uf2_block(block)) {
    return -1;
  }

  if (dfu_power_low()) {
    state->aborted = true;
    return -1;
  }
  uint8_t update_kind;
  switch (block->familyID) {
    case CFG_UF2_BOARD_APP_ID:
    case CFG_UF2_FAMILY_APP_ID:
      update_kind = UF2_UPDATE_KIND_APPLICATION;
      break;

#if !defined(MOTA_PREAPP_PAGES) || defined(MOTA_GP37_FIELD)
    case CFG_UF2_FAMILY_BOOT_ID:
#if defined(MOTA_GP37_FIELD)
      // Refuse before selecting or erasing a staging bank. A stock loader
      // could not recover the radio while S140 is absent or partially lent.
      if (!ota_resident_has_s140()) return -1;
#endif
      update_kind = UF2_UPDATE_KIND_BOOTLOADER;
      break;
#endif

    default:
      return -1;
  }

  if (dfu_serial_write_active()) {
    return UF2_WRITE_CONFLICT;
  }

  // The installed SoftDevice is unchanged during this call: application UF2
  // only verifies its bytes, and bootloader UF2 writes the scratch region.
  // Share its runtime-derived boundary across every validation below.
  const uint32_t app_start = DFU_BANK_0_REGION_START;

  if (update_kind == UF2_UPDATE_KIND_APPLICATION && !state->numBlocks) {
    // Check the declared image size before invalidating the installed application.
    state->appWriteLimit = bootloader_app_write_limit(app_start);
    const bool app_only = block->targetAddr >= app_start &&
                          (block->targetAddr - app_start) / UF2_TRANSFER_BLOCK_SIZE == block->blockNo;
    uint32_t const first_address = app_only ? app_start : 0;
    if (state->appWriteLimit < first_address ||
        block->numBlocks > (state->appWriteLimit - first_address) / UF2_TRANSFER_BLOCK_SIZE) {
      // No transfer has begun. Reject this file without preventing a smaller
      // one from being copied on the same mounted drive.
      return UF2_WRITE_TOO_LARGE;
    }
  }

  // UICR declarations have the same fixed-address checks on initial receipt
  // and replay. Validate them before either path can accept the block.
  if (update_kind == UF2_UPDATE_KIND_BOOTLOADER && in_uicr_space(block->targetAddr)) {
    uint32_t uicr_boot_addr;
    uint32_t uicr_mbr_param;
    memcpy(&uicr_boot_addr, block->data + 0x14, sizeof(uicr_boot_addr));
    memcpy(&uicr_mbr_param, block->data + 0x18, sizeof(uicr_mbr_param));
    if (uicr_boot_addr != BOOTLOADER_ADDR_START ||
        uicr_mbr_param != BOOTLOADER_MBR_PARAMS_PAGE_ADDRESS) {
      state->aborted = true;
      return -1;
    }
  }

  uf2_transfer_result_t const transfer_result =
    uf2_transfer_prepare(block->numBlocks, block->blockNo, update_kind, MAX_BLOCKS,
                         &state->numBlocks, &state->updateKind, &state->aborted,
                         state->writtenMask);
  if (transfer_result == UF2_TRANSFER_ABORTED) {
    return -1;
  }
  if (transfer_result == UF2_TRANSFER_DUPLICATE) {
    uf2_application_target_t const target_kind =
      uf2_application_target_classify(block->targetAddr, USER_FLASH_START,
                                      app_start, state->appWriteLimit);
    bool destination_matches =
      update_kind != UF2_UPDATE_KIND_APPLICATION ||
      (target_kind != UF2_APPLICATION_TARGET_REQUIRE_MATCH &&
       target_kind != UF2_APPLICATION_TARGET_PROGRAM) ||
      memcmp((void const*)(uintptr_t)block->targetAddr, block->data,
             block->payloadSize) == 0;
    if (update_kind == UF2_UPDATE_KIND_BOOTLOADER) {
      if (in_bootloader_space(block->targetAddr)) {
        uint32_t const staging_addr =
          bootloader_staging_address() + (block->targetAddr - BOOTLOADER_ADDR_START);
        destination_matches = flash_nrf5x_matches(staging_addr, block->data, block->payloadSize);
      } else if (in_uicr_space(block->targetAddr)) {
        destination_matches = state->has_uicr;
      } else {
        destination_matches = block->targetAddr < USER_FLASH_START;
      }
    }
    if (uf2_transfer_validate_duplicate(transfer_result, destination_matches,
                                        &state->aborted) == UF2_TRANSFER_ABORTED) {
      // Refuse a conflicting replay of a committed block. An explicit MSC
      // session reset is required before another image can start.
      return -1;
    }

    // Accept only idempotent retransmissions, including bootloader data that
    // may still be pending in the staging page cache.
    return BPB_SECTOR_SIZE;
  }

  bool const tracks_target = update_kind == UF2_UPDATE_KIND_APPLICATION ?
                              block->targetAddr < state->appWriteLimit :
                              in_bootloader_space(block->targetAddr);
  if (tracks_target &&
      uf2_transfer_target_prepare(block->targetAddr, CFG_UF2_FLASH_SIZE,
                                  state->targetMask, sizeof(state->targetMask),
                                  &state->aborted) == UF2_TRANSFER_ABORTED) {
    return -1;
  }

  switch (update_kind) {
    case UF2_UPDATE_KIND_APPLICATION: {

      uf2_application_target_t const target_kind =
        uf2_application_target_classify(block->targetAddr, USER_FLASH_START,
                                        app_start, state->appWriteLimit);

      if (target_kind == UF2_APPLICATION_TARGET_PROGRAM) {
#if defined(NRF52840_XXAA)
        if (!state->appSettingsInvalidated) bootloader_staging_reset();
#endif
        if (!prepare_app_block(block, state)) {
          return 0;
        }

        PRINTF("Write addr = 0x%08lX, block = %ld (%ld of %ld)\r\n", block->targetAddr, block->blockNo,
               state->numWritten, block->numBlocks);
        if (!flash_nrf5x_write_erased(block->targetAddr, block->data, block->payloadSize)) {
          state->aborted = true;
          return -1;
        }
      } else if (target_kind == UF2_APPLICATION_TARGET_REQUIRE_MATCH) {
        // An application UF2 may include a matching SoftDevice prefix.
        // Combined Legacy DFU owns SoftDevice migrations.
        if (memcmp((void const*)(uintptr_t)block->targetAddr, block->data,
                   block->payloadSize) != 0) {
          state->aborted = true;
          return -1;
        }
      } else if (target_kind == UF2_APPLICATION_TARGET_SKIP) {
        PRINTF("skip writing to MBR\r\n");
      } else {
        state->aborted = true;
        return -1;
      }
      break;
    }

    case UF2_UPDATE_KIND_BOOTLOADER:
      PRINTF("addr = 0x%08lX, block = %ld (%ld of %ld)\r\n", block->targetAddr, block->blockNo,
             state->numWritten, block->numBlocks);

      if (in_uicr_space(block->targetAddr)) {
        state->has_uicr = true;
      } else if (in_bootloader_space(block->targetAddr)) {
        if (!erase_bootloader_staging(state)) {
          return 0;
        }

        uint32_t const staging_addr =
          bootloader_staging_address() + (block->targetAddr - BOOTLOADER_ADDR_START);
        if (!flash_nrf5x_write(staging_addr, block->data, block->payloadSize, false)) {
          state->aborted = true;
          return -1;
        }
      } else if (block->targetAddr < USER_FLASH_START) {
        PRINTF("skip writing to MBR\r\n");
      } else {
        state->aborted = true;
        return -1;
      }
      break;

    default:
      state->aborted = true;
      return -1;
  }

  if (tracks_target) {
    uf2_transfer_target_commit(block->targetAddr, state->targetMask);
  }
  if (update_kind == UF2_UPDATE_KIND_APPLICATION) {
    if (block->targetAddr >= app_start &&
        block->targetAddr + UF2_FIRMWARE_BYTES_PER_SECTOR >
          state->appMaximumWrittenEnd) {
      state->appMaximumWrittenEnd =
        block->targetAddr + UF2_FIRMWARE_BYTES_PER_SECTOR;
    }
  }

  uf2_transfer_commit(block->blockNo, &state->numWritten, state->writtenMask);

  if (state->numWritten >= state->numBlocks) {
    board_dfu_status(DFU_UI_VERIFY);
    bool const update_bootloader = state->updateKind == UF2_UPDATE_KIND_BOOTLOADER;

    if (update_bootloader) {
      // Bootloader UF2 is staged through the legacy 4 KiB page cache.
      if (!flash_nrf5x_flush(false)) {
        state->aborted = true;
        return -1;
      }
      uint8_t const* staged_image = (uint8_t const*)(uintptr_t)bootloader_staging_address();
      dfu_start_packet_t const start_packet = {
        .dfu_update_mode = DFU_UPDATE_BL,
        .bl_image_size = DFU_BL_IMAGE_MAX_SIZE,
      };
      // The installed UICR already identifies these fixed bootloader and MBR
      // parameter addresses. A replacement UF2 may omit that redundant block;
      // if supplied, it was checked before being committed above.
      if (!state->bootloaderStagingErased ||
          dfu_image_policy_validate(staged_image, DFU_BL_IMAGE_MAX_SIZE,
                                    &start_packet) != NRF_SUCCESS) {
        PRINTF("Bootloader image validation failed\r\n");
        state->aborted = true;
      }
    } else {
      // Application UF2 programs erased pages directly in 256-byte blocks.
      // Never flush a cache that may belong to an abandoned CDC transfer.
      flash_nrf5x_discard();
      uint32_t initial_sp = 0;
      uint32_t reset_vector = 0;
      if (app_start < USER_FLASH_END) {
        memcpy(&initial_sp, (void const*)(uintptr_t)app_start, sizeof(initial_sp));
        memcpy(&reset_vector, (void const*)(uintptr_t)(app_start + sizeof(uint32_t)),
               sizeof(reset_vector));
      }
      uint32_t const ram_end =
        0x20000000UL + ((uint32_t)NRF_FICR->INFO.RAM << 10U);
      if (!state->appSettingsInvalidated ||
          !uf2_application_finalize(
            state->targetMask, sizeof(state->targetMask), app_start,
            state->appWriteLimit, state->appMaximumWrittenEnd, initial_sp,
            reset_vector, ram_end, &state->appSize)) {
        state->aborted = true;
      } else {
        state->appStart = app_start;
        state->appValidated = true;
      }
    }
  }

  // Only new, accepted firmware blocks advance the transfer indicator.
  if (!state->aborted) {
    board_dfu_progress(state->numWritten * UF2_FIRMWARE_BYTES_PER_SECTOR,
                       state->numBlocks * UF2_FIRMWARE_BYTES_PER_SECTOR);
  }
  return BPB_SECTOR_SIZE;
}
