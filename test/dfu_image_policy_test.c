#include "dfu_image_policy.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "nrf_error.h"
#include "usb/uf2/bootloader_image.h"

#define APP_BASE       0x00026000UL
#define SD_IMAGE_SIZE  0x00002100UL
#define BL_IMAGE_SIZE  DFU_BL_IMAGE_MAX_SIZE
#define BOARD_ID       (((uint32_t)USB_DESC_VID << 16) | USB_DESC_UF2_PID)
#define BOOT_VERSION   0x02040404UL
#define LEGACY_MANIFEST_OFFSET 0x00000200UL
#if defined(NRF52832_XXAA)
  #define RAM_END 0x20010000UL
#elif defined(NRF52833_XXAA)
  #define RAM_END 0x20020000UL
#else
  #define RAM_END 0x20040000UL
#endif

#if defined(MOTA_GP37_FIELD)
#include "crc16.h"
#include "dfu_init.h"
static bool s140_verified;
bool ota_resident_has_s140(void) { return s140_verified; }
const bootloader_update_envelope_t bootloaderUpdateManifest = {
  .manifest = {.board_id = BOARD_ID, .device_name = DEVICE_NAME}
};
#elif defined(MOTA_GP37)
// Emulate a complete, pinned S140. Default dispatch and USB remain direct.
bool ota_resident_has_s140(void) { return true; }
#endif

static uint32_t runtime_app_base = APP_BASE;
static uint16_t runtime_fwid = 0x00B6U;
static uint8_t app_image[512];
static uint8_t sd_bl_image[SD_IMAGE_SIZE + BL_IMAGE_SIZE];

uint32_t dfu_policy_runtime_app_base(void) {
  return runtime_app_base;
}

uint16_t dfu_policy_runtime_softdevice_fwid(void) {
  return runtime_fwid;
}

static void write_u16(uint8_t* image, size_t offset, uint16_t value) {
  image[offset] = (uint8_t)value;
  image[offset + 1] = (uint8_t)(value >> 8);
}

static void write_u32(uint8_t* image, size_t offset, uint32_t value) {
  image[offset] = (uint8_t)value;
  image[offset + 1] = (uint8_t)(value >> 8);
  image[offset + 2] = (uint8_t)(value >> 16);
  image[offset + 3] = (uint8_t)(value >> 24);
}

static void make_app(void) {
  memset(app_image, 0xA5, sizeof(app_image));
  write_u32(app_image, 0, RAM_END);
  write_u32(app_image, 4, APP_BASE + 0x101UL);
}

static void make_softdevice(uint16_t fwid, uint32_t app_base) {
  memset(sd_bl_image, 0xFF, SD_IMAGE_SIZE);
  write_u32(sd_bl_image, 0, RAM_END);
  write_u32(sd_bl_image, 4, MBR_SIZE + 0x101UL);
  sd_bl_image[SD_INFO_STRUCT_SIZE_OFFSET] =
    SD_UNIQUE_STR_OFFSET + SD_UNIQUE_STR_SIZE - SOFTDEVICE_INFO_STRUCT_OFFSET;
  write_u32(sd_bl_image, SOFTDEVICE_INFO_STRUCT_OFFSET + sizeof(uint32_t),
            SD_MAGIC_NUMBER);
  write_u32(sd_bl_image, SD_SIZE_OFFSET, app_base);
  write_u16(sd_bl_image, SD_FWID_OFFSET, fwid);
  write_u32(sd_bl_image, SD_ID_OFFSET, MOTA_SOFTDEVICE_FAMILY);
}

static void seal_bootloader_manifest(uint8_t* image, size_t manifest_offset) {
  size_t const crc_offset =
    manifest_offset + offsetof(bootloader_update_manifest_t, crc32);
  write_u32(image, crc_offset, 0U);
  write_u32(image, crc_offset,
            bootloader_image_crc32(image, BL_IMAGE_SIZE, crc_offset));
}

static void make_bootloader(uint32_t boot_version, uint16_t fwid,
                            uint32_t app_base) {
  uint8_t* image = sd_bl_image + SD_IMAGE_SIZE;
  memset(image, 0xFF, BL_IMAGE_SIZE);
  write_u32(image, 0, RAM_END);
  write_u32(image, 4, BOOTLOADER_REGION_START + 0x101UL);

  size_t const manifest_offset =
    BL_IMAGE_SIZE - sizeof(bootloader_update_envelope_t);
  bootloader_update_envelope_t envelope;
  memset(&envelope, 0, sizeof(envelope));
  envelope.manifest.magic0 = BOOTLOADER_UPDATE_MANIFEST_MAGIC0;
  envelope.manifest.magic1 = BOOTLOADER_UPDATE_MANIFEST_MAGIC1;
  envelope.manifest.version = BOOTLOADER_UPDATE_MANIFEST_VERSION;
  envelope.manifest.header_size = sizeof(envelope.manifest);
  envelope.manifest.image_start = BOOTLOADER_REGION_START;
  envelope.manifest.image_size = BL_IMAGE_SIZE;
  envelope.manifest.board_id = BOARD_ID;
  memcpy(envelope.manifest.device_name, DEVICE_NAME, sizeof(DEVICE_NAME));
  envelope.extension.magic0 = BOOTLOADER_UPDATE_EXTENSION_MAGIC0;
  envelope.extension.magic1 = BOOTLOADER_UPDATE_EXTENSION_MAGIC1;
  envelope.extension.version = BOOTLOADER_UPDATE_EXTENSION_VERSION;
  envelope.extension.header_size = sizeof(envelope.extension);
  envelope.extension.boot_version = boot_version;
  envelope.extension.softdevice_family = MOTA_SOFTDEVICE_FAMILY;
  envelope.extension.softdevice_fwid = fwid;
  envelope.extension.app_base = app_base;
  envelope.extension.layout_abi = BOOTLOADER_UPDATE_LAYOUT_ABI;
  memcpy(image + manifest_offset, &envelope, sizeof(envelope));
  seal_bootloader_manifest(image, manifest_offset);
}

static void make_legacy_bootloader(void) {
  uint8_t* image = sd_bl_image + SD_IMAGE_SIZE;
  size_t const manifest_offset =
    BL_IMAGE_SIZE - sizeof(bootloader_update_envelope_t);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  memcpy(image + LEGACY_MANIFEST_OFFSET, image + manifest_offset,
         sizeof(bootloader_update_manifest_t));
  memset(image + manifest_offset, 0xFF, sizeof(bootloader_update_envelope_t));
  seal_bootloader_manifest(image, LEGACY_MANIFEST_OFFSET);
}

static dfu_start_packet_t start_packet(uint8_t mode, uint32_t sd_size,
                                       uint32_t bl_size, uint32_t app_size) {
  dfu_start_packet_t packet = {
    .dfu_update_mode = mode,
    .sd_image_size = sd_size,
    .bl_image_size = bl_size,
    .app_image_size = app_size,
  };
  return packet;
}

#if defined(MOTA_GP37_FIELD)
static void test_field_replacement(void) {
  dfu_start_packet_t packet = start_packet(DFU_UPDATE_BL, 0, BL_IMAGE_SIZE, 0);
  uint8_t* image = sd_bl_image + SD_IMAGE_SIZE;
  size_t const offset = BL_IMAGE_SIZE - sizeof(bootloader_update_envelope_t);
  uint32_t declared_size = 0;
  make_bootloader(0x020416FFu, runtime_fwid, APP_BASE);

  // A paired field loader can restore 2.4.22 without replacing S140.
  // Legacy BLE and serial share the same START, INIT and image policy.
  uint8_t init[14] = {0};
  write_u16(init, 0, 0x0052);
  write_u16(init, 2, 52840);
  write_u16(init, 8, 1);
  write_u16(init, 10, runtime_fwid);
  write_u16(init, 12, crc16_compute(image, BL_IMAGE_SIZE, NULL));
  s140_verified = false;
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_ERROR_NOT_SUPPORTED);
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_BL, BL_IMAGE_SIZE) == NRF_ERROR_INVALID_DATA);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  s140_verified = true;
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_SUCCESS);
  assert(declared_size == BL_IMAGE_SIZE);
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_BL, BL_IMAGE_SIZE) == NRF_SUCCESS);
  uint16_t crc;
  assert(dfu_init_postvalidate(image, BL_IMAGE_SIZE, &crc) == NRF_SUCCESS);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_SUCCESS);
  write_u16(init, 10, 0x0123);
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_BL, BL_IMAGE_SIZE) == NRF_ERROR_INVALID_DATA);
  write_u16(init, 10, DFU_SOFTDEVICE_ANY);
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_BL, BL_IMAGE_SIZE) == NRF_SUCCESS);
  write_u16(init, 2, 52833);
  assert(dfu_init_prevalidate(init, sizeof(init), DFU_UPDATE_BL, BL_IMAGE_SIZE) == NRF_ERROR_FORBIDDEN);

  make_bootloader(0x020417FFu, runtime_fwid, APP_BASE);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_SUCCESS);
  image[123] ^= 1;
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  // Even a valid CRC and matching VID/PID must not admit the other board.
  image[offset + offsetof(bootloader_update_manifest_t, device_name)] ^= 1;
  seal_bootloader_manifest(image, offset);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  make_bootloader(BOOT_VERSION, runtime_fwid + 1, APP_BASE);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  make_bootloader(BOOT_VERSION, runtime_fwid, APP_BASE + CODE_PAGE_SIZE);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  make_bootloader(BOOT_VERSION, runtime_fwid, APP_BASE);
  write_u16(image, offset + sizeof(bootloader_update_manifest_t) +
                     offsetof(bootloader_update_extension_t, layout_abi), 2);
  seal_bootloader_manifest(image, offset);
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  make_legacy_bootloader();
  assert(dfu_image_policy_validate(image, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  packet.bl_image_size -= 4;
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_ERROR_NOT_SUPPORTED);
  packet = start_packet(DFU_UPDATE_SD, SD_IMAGE_SIZE, 0, 0);
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_ERROR_NOT_SUPPORTED);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE, BL_IMAGE_SIZE, 0);
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_ERROR_NOT_SUPPORTED);
}
#endif

int main(void) {
  make_app();
  dfu_start_packet_t packet =
    start_packet(DFU_UPDATE_APP, 0, 0, sizeof(app_image));
  uint32_t declared_size = 0;
  assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_SUCCESS);
  assert(declared_size == sizeof(app_image));
#if defined(MOTA_PREAPP_PAGES)
  _Static_assert(DFU_BANK_0_REGION_START == 0x26000u, "USB DFU must not overwrite pre-app pages");
  assert(!is_sd_existed());
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) == NRF_SUCCESS);
  write_u32(app_image, 4, 0x16001u);
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) == NRF_ERROR_INVALID_DATA);
#if defined(MOTA_GP37_FIELD)
  test_field_replacement();
  puts(DEVICE_NAME " GP37 Legacy BLE/serial DFU and stock loader recovery passed");
#else
  for (unsigned mode = 1; mode <= (DFU_UPDATE_SD | DFU_UPDATE_BL); ++mode) {
    packet = start_packet(mode, mode & DFU_UPDATE_SD ? SD_IMAGE_SIZE : 0,
                          mode & DFU_UPDATE_BL ? BL_IMAGE_SIZE : 0, 0);
    assert(dfu_start_packet_validate(&packet, &declared_size) == NRF_ERROR_NOT_SUPPORTED);
  }
  puts("App-only USB DFU and fixed vector base passed");
#endif
  return 0;
#endif
  packet.dfu_update_mode = DFU_UPDATE_BL;
  assert(dfu_start_packet_validate(&packet, &declared_size) ==
         NRF_ERROR_NOT_SUPPORTED);
  packet = start_packet(DFU_UPDATE_APP, 0, 0, sizeof(app_image) - 1U);
  assert(dfu_start_packet_validate(&packet, &declared_size) ==
         NRF_ERROR_NOT_SUPPORTED);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, 0xFFFF6000UL,
                        DFU_BL_IMAGE_MAX_SIZE, 0);
  assert(dfu_start_packet_validate(&packet, &declared_size) ==
         NRF_ERROR_DATA_SIZE);

  packet = start_packet(DFU_UPDATE_APP, 0, 0, sizeof(app_image));
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) ==
         NRF_SUCCESS);

  packet.dfu_update_mode = DFU_UPDATE_BL;
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) ==
         NRF_ERROR_INVALID_DATA);
  packet = start_packet(DFU_UPDATE_APP, 0, 0, sizeof(app_image) - 1U);
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) ==
         NRF_ERROR_INVALID_DATA);
  make_app();
  write_u32(app_image, 4, APP_BASE + sizeof(app_image) + 1U);
  packet = start_packet(DFU_UPDATE_APP, 0, 0, sizeof(app_image));
  assert(dfu_image_policy_validate(app_image, sizeof(app_image), &packet) ==
         NRF_ERROR_INVALID_DATA);

  make_softdevice(runtime_fwid, runtime_app_base);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE,
                        BL_IMAGE_SIZE, 0);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_SUCCESS);

  write_u32(sd_bl_image, 4, MBR_SIZE + SD_IMAGE_SIZE + 1U);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_ERROR_INVALID_DATA);
  make_softdevice(runtime_fwid, runtime_app_base);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);

  // Compatibility, not monotonic ordering, governs manual updates.
  // Compatible older, equal, and newer bootloaders are all intentional.
  make_bootloader(0x01000001UL, runtime_fwid, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_SUCCESS);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_SUCCESS);
  make_bootloader(0x03000001UL, runtime_fwid, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_SUCCESS);

  // Metadata is optional, but recognizable malformed metadata is rejected in
  // both normal and historical recovery builds.
  make_legacy_bootloader();
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_SUCCESS);
  uint8_t* bootloader = sd_bl_image + SD_IMAGE_SIZE;
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  size_t const manifest_offset =
    BL_IMAGE_SIZE - sizeof(bootloader_update_envelope_t);
  write_u32(bootloader,
            manifest_offset + sizeof(bootloader_update_manifest_t) +
              offsetof(bootloader_update_extension_t, magic1),
            0U);
  seal_bootloader_manifest(bootloader, manifest_offset);
  packet = start_packet(DFU_UPDATE_BL, 0, BL_IMAGE_SIZE, 0);
  assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);

  make_legacy_bootloader();
  assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) ==
         NRF_SUCCESS);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE,
                        BL_IMAGE_SIZE, 0);

  make_bootloader(BOOT_VERSION, runtime_fwid + 1U, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) == NRF_ERROR_INVALID_DATA);

  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  sd_bl_image[SD_ID_OFFSET] ^= 1U;
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_ERROR_INVALID_DATA);

  make_softdevice(runtime_fwid, runtime_app_base);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  write_u32(sd_bl_image, SD_ID_OFFSET, 0x00010000UL | MOTA_SOFTDEVICE_FAMILY);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_ERROR_INVALID_DATA);

  make_softdevice(runtime_fwid, runtime_app_base + CODE_PAGE_SIZE);
  packet = start_packet(DFU_UPDATE_SD, SD_IMAGE_SIZE, 0, 0);
  assert(dfu_image_policy_validate(sd_bl_image, SD_IMAGE_SIZE, &packet) ==
         NRF_ERROR_INVALID_DATA);

  // Even an otherwise valid same-family SD-only image must keep the exact
  // runtime FWID: manual bootloader replacement does not relax this ABI check.
  make_softdevice(runtime_fwid + 1U, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, SD_IMAGE_SIZE, &packet) ==
         NRF_ERROR_INVALID_DATA);

  make_softdevice(runtime_fwid, runtime_app_base);
  assert(dfu_image_policy_validate(sd_bl_image, SD_IMAGE_SIZE, &packet) ==
         NRF_SUCCESS);

  make_softdevice(runtime_fwid, runtime_app_base);
  make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE + 1U,
                        BL_IMAGE_SIZE - 1U, 0);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) ==
         NRF_ERROR_INVALID_DATA);

  size_t const board_offset =
    BL_IMAGE_SIZE - sizeof(bootloader_update_envelope_t) +
    offsetof(bootloader_update_manifest_t, board_id);
  uint32_t const foreign_board = BOARD_ID == 0x239A0029UL ? 0x239A0071UL : 0x239A0029UL;
  write_u32(bootloader, board_offset, foreign_board);
  packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE,
                        BL_IMAGE_SIZE, 0);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) == NRF_ERROR_INVALID_DATA);

  // Product names may change, but a recognized incompatible VID/PID still
  // rejects the image. Shared VID/PID alone remains a compatibility identity.
  for (unsigned int shared_id = 0; shared_id < 2; shared_id++) {
    make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
    write_u32(bootloader, board_offset, shared_id ? BOARD_ID : foreign_board);
    char const foreign_name[BOOTLOADER_UPDATE_DEVICE_NAME_SIZE] = "4631_DFU";
    memcpy(bootloader + manifest_offset + offsetof(bootloader_update_manifest_t, device_name),
           foreign_name, sizeof(foreign_name));
    seal_bootloader_manifest(bootloader, manifest_offset);
    uint32_t const expected_result = shared_id ? NRF_SUCCESS : NRF_ERROR_INVALID_DATA;
    packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE, BL_IMAGE_SIZE, 0);
    assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) == expected_result);
    packet = start_packet(DFU_UPDATE_BL, 0, BL_IMAGE_SIZE, 0);
    assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == expected_result);

    // Supplied SoftDevice/layout declarations remain authoritative.
    size_t const extension_offset = manifest_offset + sizeof(bootloader_update_manifest_t);
    write_u16(bootloader, extension_offset + offsetof(bootloader_update_extension_t, softdevice_fwid),
              runtime_fwid + 1U);
    seal_bootloader_manifest(bootloader, manifest_offset);
    assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
    write_u16(bootloader, extension_offset + offsetof(bootloader_update_extension_t, softdevice_fwid),
              runtime_fwid);
    write_u16(bootloader, extension_offset + offsetof(bootloader_update_extension_t, layout_abi),
              BOOTLOADER_UPDATE_LAYOUT_ABI + 1U);
    seal_bootloader_manifest(bootloader, manifest_offset);
    assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  }

  // Sense and non-Sense share the bootloader pins, storage and SD layout.
  // Their two USB identities are intentionally compatible with each other.
  if (BOARD_ID == 0x28860044UL || BOARD_ID == 0x28860045UL) {
    make_bootloader(BOOT_VERSION, runtime_fwid, runtime_app_base);
    write_u32(bootloader, board_offset, BOARD_ID ^ 1U);
    seal_bootloader_manifest(bootloader, manifest_offset);
    packet = start_packet(DFU_UPDATE_BL, 0, BL_IMAGE_SIZE, 0);
    assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == NRF_SUCCESS);
  }

  // Pre-manifest releases need no wrapper, CF2 record or full 40 KiB padding.
  // Include the 39,000-byte RAK 2.3 ZIP length, in BL-only and combined DFU.
  const uint32_t raw_sizes[] = {12U, 512U, 39000U, BL_IMAGE_SIZE};
  make_softdevice(runtime_fwid, runtime_app_base);
  for (size_t i = 0; i < sizeof(raw_sizes) / sizeof(raw_sizes[0]); i++) {
    const uint32_t size = raw_sizes[i];
    memset(bootloader, 0xA5, BL_IMAGE_SIZE);
    write_u32(bootloader, 0, RAM_END);
    write_u32(bootloader, 4, BOOTLOADER_REGION_START + 9U);
    packet = start_packet(DFU_UPDATE_BL, 0, size, 0);
    assert(dfu_image_policy_validate(bootloader, size, &packet) == NRF_SUCCESS);
    packet = start_packet(DFU_UPDATE_SD | DFU_UPDATE_BL, SD_IMAGE_SIZE, size, 0);
    assert(dfu_image_policy_validate(sd_bl_image, SD_IMAGE_SIZE + size, &packet) == NRF_SUCCESS);
  }

  // A manifest-free bootloader does not waive SD family validation.
  sd_bl_image[SD_ID_OFFSET] ^= 1U;
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) == NRF_ERROR_INVALID_DATA);
  make_softdevice(runtime_fwid, runtime_app_base);

  // A matching bootloader may accompany a deliberate same-family SD migration.
  // The SD-only exact FWID rule remains independent of this path.
  make_softdevice(runtime_fwid + 1U, runtime_app_base + CODE_PAGE_SIZE);
  assert(dfu_image_policy_validate(sd_bl_image, sizeof(sd_bl_image), &packet) == NRF_SUCCESS);
  packet = start_packet(DFU_UPDATE_SD, SD_IMAGE_SIZE, 0, 0);
  assert(dfu_image_policy_validate(sd_bl_image, SD_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);

  // Flash bounds, word alignment and startup vectors apply to every build.
  packet = start_packet(DFU_UPDATE_BL, 0, BL_IMAGE_SIZE + 4U, 0);
  assert(dfu_image_policy_validate(bootloader, BL_IMAGE_SIZE, &packet) == NRF_ERROR_INVALID_DATA);
  packet = start_packet(DFU_UPDATE_BL, 0, 38999U, 0);
  assert(dfu_image_policy_validate(bootloader, 38999U, &packet) == NRF_ERROR_INVALID_DATA);
  packet = start_packet(DFU_UPDATE_BL, 0, 4U, 0);
  assert(dfu_image_policy_validate(bootloader, 4U, &packet) == NRF_ERROR_INVALID_DATA);
  packet = start_packet(DFU_UPDATE_BL, 0, 39000U, 0);
  write_u32(bootloader, 0, RAM_END + 8U);
  assert(dfu_image_policy_validate(bootloader, 39000U, &packet) == NRF_ERROR_INVALID_DATA);
  write_u32(bootloader, 0, RAM_END);
  write_u32(bootloader, 4, BOOTLOADER_REGION_START + 39001U);
  assert(dfu_image_policy_validate(bootloader, 39000U, &packet) == NRF_ERROR_INVALID_DATA);
  write_u32(bootloader, 4, BOOTLOADER_REGION_START + 8U);
  assert(dfu_image_policy_validate(bootloader, 39000U, &packet) == NRF_ERROR_INVALID_DATA);
  write_u32(bootloader, 4, BOOTLOADER_REGION_START - 1U);
  assert(dfu_image_policy_validate(bootloader, 39000U, &packet) == NRF_ERROR_INVALID_DATA);

  puts("Legacy DFU image policy: PASS");
  return 0;
}
