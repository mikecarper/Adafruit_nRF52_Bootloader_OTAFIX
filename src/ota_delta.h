// MeshCore `.mota` delta-apply for the nRF52 bootloader (single-slot, in-place).
//
// Called once per boot, just before the app jump. If MeshCore staged + approved an application update
// and asked us to apply it (GPREGRET == GPREGRET_OTA_APPLY, with GPREGRET2 selecting the safe staging ceiling), we:
// scan flash for the `.mota`, confirm it is APPROVED and built for the *currently flashed* firmware
// (base_hash vs the running image's EndF body hash),
// clear the approval flag (so a failure never retries), apply the detools in-place patch over the app
// region, verify the result hashes to the manifest image_hash, and update the bootloader settings so
// the new image boots. On any failure after the (non-destructive) base check we leave the settings
// invalid -> the bootloader falls through to DFU (UF2-recoverable); we never boot an unverified image.
//
// GPREGRET_BOOTLOADER_APPLY instead validates an exact-board format-v3 full bootloader container. XIAO
// reads it from QSPI into the fixed MBR scratch range. MeshTower V2 reads it from SD and first proves
// its unreserved scratch range is above the hash-bound live app. Eligible internal-only nRF52840 targets
// compact the payload forward in the same ED000 staging slot. Every path verifies the final raw source
// before invoking Nordic MBR COPY_BL.
#ifndef OTA_DELTA_H_
#define OTA_DELTA_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Returns true iff a pending update was applied + committed (caller should reset to boot it).
// Returns false if there was nothing to do, or it failed (caller continues the normal boot/DFU path).
bool ota_delta_check_and_apply(void);

#if defined(MOTA_RESIDENT_BRIDGE)
enum {
  OTA_RESIDENT_HALT,     // unknown or interrupted resident, never enter SD
  OTA_RESIDENT_READY,    // verified boot state, continue normally
  OTA_RESIDENT_RECOVER,  // GP37 requires recovery to a pinned application
  OTA_RESIDENT_RESET,    // transaction complete, restart with clean hardware
  OTA_RESIDENT_PROBE,    // verified low Zephyr image, direct MBR forwarding
};
int ota_resident_boot(void);
#endif

#if ((defined(NRF52840_XXAA) && !defined(OTA_DELTA_HOST_TEST)) || \
     defined(MOTA_ROLLBACK_HOST_TEST)) && \
    (defined(MOTA_SD_CARD) || defined(MOTA_QSPI_FLASH))
#define MOTA_ROLLBACK_ENABLED 1
#endif
#if defined(MOTA_ROLLBACK_ENABLED) || defined(MOTA_TRACKER_SLOT)
#define MOTA_HAS_RESTORE_RECORD 1
#if !defined(SIGNED_FW) && !(defined(RECOVERY_ALLOW_ALL_BOARDS) && RECOVERY_ALLOW_ALL_BOARDS)
#define MOTA_DUAL_BOOT_ENABLED 1
#if !defined(OTA_DELTA_HOST_TEST) || defined(WB_HOST)
#define MOTA_WHOLE_BANKS 1
bool wb_pending(void);
bool wb_apply(void);
bool wb_live(void);
bool wb_rollback_busy(void);
bool wb_invalidate(void);
bool wb_reserve(unsigned size, unsigned journal, unsigned limit);
bool wb_commit_app(unsigned size, const uint8_t *hash);
bool wb_app_matches(unsigned size, const uint8_t *hash);
bool wb_recover(void);
#else
#define MOTA_CATALOG_SLOTS 1
#if defined(MOTA_ROLLBACK_ENABLED) && (defined(OTAFIX_PACKED_CODE) || defined(MOTA_EXTERNAL_DEFLATE_HOST_TEST))
#define MOTA_EXTERNAL_SLOT_DEFLATE 1
#endif
#endif
// 0 = A, 1 = B. Availability is read-only. Select after a hardware reset,
// with USB and the SoftDevice off, before running the verified copy.
bool ota_slot_available(uint8_t slot);
enum { OTA_SLOT_REJECTED, OTA_SLOT_ARMED, OTA_SLOT_CURRENT };
uint8_t ota_slot_select(uint8_t slot, bool valid_app);
#endif
bool ota_rollback_pending(void);
bool ota_rollback_cancel(void);
#endif

#if defined(MOTA_INTERNAL_BOOTLOADER_UPDATE) || defined(MOTA_SD_BOOTLOADER_UPDATE) || \
    defined(MOTA_QSPI_BOOTLOADER_UPDATE)
// Recompute the live application's EndF body hash and require the inclusive
// image end at or below limit. Used by LoRa/SD scratch safety and the
// legacy/manual UF2 staging guard.
bool ota_delta_live_app_fits_below(uint32_t limit);
#endif

#ifdef __cplusplus
}
#endif

#endif // OTA_DELTA_H_
