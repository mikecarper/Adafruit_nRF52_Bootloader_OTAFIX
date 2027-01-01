// Separate bootloader capability marker for the fixed MeshCore mOTA SRAM
// arena. This deliberately does not extend mota_bl_info_t: older OTAFIX
// bootloaders require that structure's reserved bytes remain zero when they
// validate a bootloader update.
#ifndef OTA_RAM_INFO_H_
#define OTA_RAM_INFO_H_

#include <stddef.h>
#include <stdint.h>

#include "ota_hybrid_handoff.h"

#define MOTA_RAM_INFO_ABI    1u
#define MOTA_RAM_INFO_MAGIC0 'M'
#define MOTA_RAM_INFO_MAGIC1 'O'
#define MOTA_RAM_INFO_MAGIC2 'T'
#define MOTA_RAM_INFO_MAGIC3 'A'
#define MOTA_RAM_INFO_MAGIC4 'R'
#define MOTA_RAM_INFO_MAGIC5 'A'
#define MOTA_RAM_INFO_MAGIC6 'M'
#define MOTA_RAM_INFO_MAGIC7 'A'

typedef struct {
  uint8_t  magic[8];
  uint16_t abi;
  uint16_t handoff_len;
  uint32_t arena_size;
} mota_ram_info_t;

typedef char mota_ram_info_size_must_be_16[(sizeof(mota_ram_info_t) == 16u) ? 1 : -1];
typedef char mota_ram_info_abi_offset_must_be_8[(offsetof(mota_ram_info_t, abi) == 8u) ? 1 : -1];
typedef char mota_ram_info_handoff_len_offset_must_be_10
  [(offsetof(mota_ram_info_t, handoff_len) == 10u) ? 1 : -1];
typedef char mota_ram_info_arena_size_offset_must_be_12
  [(offsetof(mota_ram_info_t, arena_size) == 12u) ? 1 : -1];

#if defined(MOTA_RAM_ARENA_SIZE) && MOTA_RAM_ARENA_SIZE > 0
  #if MOTA_RAM_ARENA_SIZE != MOTA_HYBRID_ARENA_SIZE
    #error "The mOTA retained arena ABI requires exactly 64 KiB"
  #endif
// Append optional application storage capabilities without changing either
// legacy MOTABLDR or MOTARAMA. Old board loaders can validate this successor
// using their exact existing identity, internal boot-update profile and RAM ABI.
typedef struct {
  mota_ram_info_t ram;
#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
  struct {
    uint8_t  magic[8];       // MOTASTOR
    uint16_t abi;            // 1
    uint16_t length;         // 16
    uint8_t  storage_flags;  // optional application storage (RAK NOR or Tower internal)
    uint8_t  reserved[3];
  } app;
#endif
#if defined(MOTA_GP37_RETAIN_LOW_RAM) && !defined(MOTA_GP37_LOCAL_PACK)
  // The existing Zephyr receiver requires an unchanged contiguous SD03
  // descriptor. Prefix it so older applications cannot grant a flash loan.
  uint8_t low_ram[8];
#endif
  uint8_t spill[8];  // MOTAFS01: work pages and read-only InternalFS page map.
#if defined(MOTA_PREAPP_PAGES)
  uint8_t preapp[8]; // MOTAGPxx immediately follows MOTAFS01.
#if defined(MOTA_RESIDENT_BRIDGE)
  uint8_t resident[8]; // MOTASD01 for GP24, MOTASD02/03 for GP37 without/with Zephyr.
#if defined(MOTA_GP37_ZEPHYR) || defined(MOTA_GP37_LOCAL_PACK)
  uint8_t s140_file_sha[32];   // SHA-256 of the exact signed file, APRV normalized to zero.
  uint8_t zephyr_file_sha[32];
#if defined(MOTA_STANDARD_PACK)
  uint32_t recovery_board;     // SD06 recovery family and legacy application ID.
  uint8_t removal[8];          // MOTARM01 permits the separate full-loan protocol.
  uint8_t roles[8];            // MOTARL01 accepts role-bound receivers.
#else
  uint8_t app_sha[32];         // Complete app, including EndF.
  uint8_t app2_sha[32];        // All zero when no second app was enrolled.
#if defined(MOTA_GP37_RECOVERY)
  uint32_t recovery_board;
  uint32_t recovery_size[2];
#endif
#endif
#endif
#endif
#endif
} mota_ram_capabilities_t;
#if defined(MOTA_GP37_ZEPHYR) || defined(MOTA_GP37_LOCAL_PACK)
#define MOTA_SD03_STORE_BYTES (offsetof(mota_ram_capabilities_t, spill) - 16u)
#if defined(MOTA_GP37_RECOVERY)
  #define MOTA_SD03_RECOVERY_BYTES 12u
#else
  #define MOTA_SD03_RECOVERY_BYTES 0u
#endif
_Static_assert(offsetof(mota_ram_capabilities_t, s140_file_sha) == MOTA_SD03_STORE_BYTES + 40u &&
               offsetof(mota_ram_capabilities_t, zephyr_file_sha) == MOTA_SD03_STORE_BYTES + 72u &&
#if defined(MOTA_STANDARD_PACK)
               offsetof(mota_ram_capabilities_t, recovery_board) == MOTA_SD03_STORE_BYTES + 104u &&
               sizeof(mota_ram_capabilities_t) == MOTA_SD03_STORE_BYTES + 124u, "Unexpected MOTASD06 offsets");
#else
               offsetof(mota_ram_capabilities_t, app_sha) == MOTA_SD03_STORE_BYTES + 104u &&
               offsetof(mota_ram_capabilities_t, app2_sha) == MOTA_SD03_STORE_BYTES + 136u &&
               sizeof(mota_ram_capabilities_t) == MOTA_SD03_STORE_BYTES + 168u + MOTA_SD03_RECOVERY_BYTES, "Unexpected MOTASD03 pin offsets");
#endif
#endif

#if defined(MOTA_RAK_AUTO_STORE) || defined(MOTA_SD_DUAL_STORE)
_Static_assert(offsetof(mota_ram_capabilities_t, app) + sizeof(((mota_ram_capabilities_t *)0)->app) == 32u,
               "MOTASTOR prefix size");
typedef char mota_app_storage_offset_must_be_16[(offsetof(mota_ram_capabilities_t, app) == 16u) ? 1 : -1];
#endif

extern const mota_ram_capabilities_t g_mota_ram_capabilities;
#define g_mota_ram_info (g_mota_ram_capabilities.ram)
#endif

#endif // OTA_RAM_INFO_H_
