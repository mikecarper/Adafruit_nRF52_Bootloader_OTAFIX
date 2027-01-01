cmake_minimum_required(VERSION 3.17)
include(CMakePrintHelpers)
find_package(Python REQUIRED COMPONENTS Interpreter)

if (NOT DEFINED BOARD)
  message(FATAL_ERROR "BOARD is not defined")
endif ()

# include board specific
include(${CMAKE_CURRENT_LIST_DIR}/src/boards/${BOARD}/board.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/mota_storage_policy.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/mota_compiler_policy.cmake)

# toolchain set up
if (MCU_VARIANT STREQUAL "nrf5340_application")
  set(CMAKE_SYSTEM_PROCESSOR cortex-m33 CACHE INTERNAL "System Processor")
  set(JLINK_DEVICE nrf5340_xxaa_app)
else ()
  set(CMAKE_SYSTEM_PROCESSOR cortex-m4 CACHE INTERNAL "System Processor")
  set(JLINK_DEVICE ${MCU_VARIANT}_xxaa)
endif ()

include(${CMAKE_CURRENT_LIST_DIR}/cmake/toolchain/arm_gcc.cmake)

set(NRFX_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/nrfx)
set(SDK11_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/sdk11/components)
set(SDK_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/sdk/components)
set(SOFTDEVICE_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/softdevice)
set(MBR_HEX ${SOFTDEVICE_DIR}/mbr/hex/mbr_nrf52_2.4.1_mbr.hex)
set(TINYUSB_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/tinyusb/src)
set(TCRYPT_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/tinycrypt/lib)

option(DEFAULT_TO_OTA_DFU "Default to OTA DFU instead of Serial DFU" OFF)
option(SIGNED_FW "Require signed DFU packages" OFF)
option(DFU_KEY_TEMPLATE "Build an unpersonalized browser DFU key template" OFF)
option(DUALBANK_FW "Enable dual bank DFU support" OFF)
option(FORCE_UF2 "Force UF2 support even with SIGNED_FW" OFF)
option(RECOVERY_ALLOW_ALL_BOARDS "Historical R_ recovery packaging and wire identity profile" OFF)
option(DUAL_BLE_DFU "Enable Secure and Legacy BLE DFU on single-bank nRF52840 targets" ON)
option(SECURE_DFU_TEST "Qualify Secure and Legacy BLE DFU on the same bootloader" OFF)
option(DFU_HEADLESS "Use the status LED without the bootloader display" OFF)
option(DFU_COMPACT_UI "Show a simple waiting screen and omit USB drive information text" OFF)
option(MOTA_APP_PREPARED_BOOTLOADER "Accept an application-prepared bootloader image"
       "${MOTA_APP_PREPARED_BOOTLOADER_DEFAULT}")
option(MOTA_APP_PREPARED_BOOTLOADER_ONLY "Omit legacy bootloader package preparation" OFF)
# Keep existing RAK lab invocations working, without silently ignoring the old flag.
if (SECURE_DFU_RAK3401_TEST)
  if (NOT BOARD STREQUAL "wiscore_rak3401")
    message(FATAL_ERROR "Use SECURE_DFU_TEST for boards other than wiscore_rak3401")
  endif ()
  set(SECURE_DFU_TEST ON)
endif ()
set(OTAFIX_DUAL_BLE OFF)
set(DFU_ACCEPT_SIGNED_FORMAT OFF)
if (MCU_VARIANT STREQUAL "nrf52840" AND NOT DUALBANK_FW AND NOT RECOVERY_ALLOW_ALL_BOARDS)
  set(DFU_ACCEPT_SIGNED_FORMAT ON)
  if (DUAL_BLE_DFU OR SECURE_DFU_TEST)
    set(OTAFIX_DUAL_BLE ON)
  endif ()
endif ()
if (SECURE_DFU_TEST AND (NOT OTAFIX_DUAL_BLE OR NOT MOTA_BOOTLOADER_TEST_BUILD OR
    NOT DEFINED MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE))
  message(FATAL_ERROR "SECURE_DFU_TEST requires single-bank nrf52840 and an explicit test version")
endif ()
set(OTAFIX_PACKED_CODE OFF)
if (RECOVERY_ALLOW_ALL_BOARDS)
  set(recovery_packing_list "${CMAKE_CURRENT_LIST_DIR}/tools/packed_recovery_boards.txt")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${recovery_packing_list}")
  file(STRINGS "${recovery_packing_list}" packed_recovery_boards)
endif ()
if ((OTAFIX_DUAL_BLE OR BOARD MATCHES "^(lilygo_techo_lite|muzi_base)$"
     OR (RECOVERY_ALLOW_ALL_BOARDS AND BOARD IN_LIST packed_recovery_boards)
     OR (DUALBANK_FW AND BOARD MATCHES "^heltec_t(096|114)$"))
    AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(OTAFIX_PACKED_CODE ON)
elseif (OTAFIX_DUAL_BLE AND SIGNED_FW AND FORCE_UF2)
  message(FATAL_ERROR "Signed BLE DFU with UF2 requires the standard flash layout")
endif ()
set(DFU_USB_ENUMERATION_TIMEOUT_MS "30000" CACHE STRING
    "USB grace period for no-valid-image and explicit buttonless recovery, in milliseconds")
set(SIGNED_FW_QX "" CACHE STRING "Public key Qx (comma-separated bytes)")
set(SIGNED_FW_QY "" CACHE STRING "Public key Qy (comma-separated bytes)")
string(STRIP "${SIGNED_FW_QX}" SIGNED_FW_QX)
string(STRIP "${SIGNED_FW_QY}" SIGNED_FW_QY)
set(DFU_VERIFY_SIGNATURES OFF)
if (DFU_KEY_TEMPLATE)
  if (NOT SIGNED_FW OR NOT OTAFIX_DUAL_BLE OR FORCE_UF2 OR CMAKE_BUILD_TYPE STREQUAL "Debug"
      OR NOT SIGNED_FW_QX STREQUAL "" OR NOT SIGNED_FW_QY STREQUAL "")
    message(FATAL_ERROR "DFU_KEY_TEMPLATE requires signed-only nRF52840 DFU with an empty key slot")
  endif ()
  set(DFU_VERIFY_SIGNATURES ON)
elseif (SIGNED_FW OR NOT SIGNED_FW_QX STREQUAL "" OR NOT SIGNED_FW_QY STREQUAL "")
  if (SIGNED_FW_QX STREQUAL "" OR SIGNED_FW_QY STREQUAL "")
    message(FATAL_ERROR "Signed DFU verification requires both SIGNED_FW_QX and SIGNED_FW_QY")
  endif ()
  set(DFU_VERIFY_SIGNATURES ON)
endif ()

# Use the same board-bound SD06 application targets as Make. Keep the
# deployed storage lineage even on QSPI boards with a new hybrid arena.
set(sd06_table "${CMAKE_CURRENT_LIST_DIR}/tools/sd06_boards.mk")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sd06_table}")
file(STRINGS "${sd06_table}" sd06_record REGEX "^SD06_${BOARD} := 0x[0-9A-F]+$")
if (sd06_record AND OTAFIX_PACKED_CODE AND OTAFIX_DUAL_BLE AND NOT DFU_VERIFY_SIGNATURES
    AND NOT SECURE_DFU_TEST AND NOT DFU_COMPACT_UI)
  string(REGEX REPLACE "^.* := " "" sd06_target "${sd06_record}")
endif ()
if (MOTA_INTERNAL_BOOTLOADER_UPDATE OR MOTA_RAK_AUTO_STORE OR sd06_target)
  set(MOTA_RAM_ARENA_SIZE_DEFAULT 65536)
else ()
  set(MOTA_RAM_ARENA_SIZE_DEFAULT 0)
endif ()
set(MOTA_RAM_ARENA_SIZE "${MOTA_RAM_ARENA_SIZE_DEFAULT}" CACHE STRING
    "Fixed mOTA SRAM arena size in bytes (0 or 65536)")
if (NOT MOTA_RAM_ARENA_SIZE MATCHES "^(0|65536|0[xX]10000)$")
  message(FATAL_ERROR "MOTA_RAM_ARENA_SIZE must be 0 or 65536 (0x10000)")
endif ()
math(EXPR MOTA_RAM_ARENA_SIZE_BYTES "${MOTA_RAM_ARENA_SIZE}")
if (MOTA_RAM_ARENA_SIZE_BYTES GREATER 0 AND
    (NOT (MOTA_INTERNAL_BOOTLOADER_UPDATE OR MOTA_RAK_AUTO_STORE OR (sd06_target AND MOTA_QSPI_BOOTLOADER_UPDATE)) OR
     (MOTA_QSPI_FLASH AND NOT MOTA_RAK_AUTO_STORE AND NOT sd06_target) OR
     (MOTA_SD_CARD AND NOT (MOTA_SD_DUAL_STORE OR MOTA_RAK_SD_STORE)) OR
     NOT MCU_VARIANT STREQUAL "nrf52840"))
  message(FATAL_ERROR
    "The mOTA SRAM arena requires an internal or RAK adaptive nRF52840 target")
endif ()

if (NOT DFU_USB_ENUMERATION_TIMEOUT_MS MATCHES "^[0-9]+$")
  message(FATAL_ERROR "DFU_USB_ENUMERATION_TIMEOUT_MS must be a non-negative integer")
endif ()

set(UF2CONV_PY ${CMAKE_CURRENT_LIST_DIR}/lib/uf2/utils/uf2conv.py)
set(UF2_FAMILY_ID_BOOTLOADER 0xd663823c)

#-------------------
# Bootloader
#-------------------
if (NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
  set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "Build type" FORCE)
endif ()

project(Adafruit_nRF52_Bootloader C ASM)

mota_require_arm_gcc("${CMAKE_C_COMPILER_ID}" "${CMAKE_C_COMPILER_VERSION}")

set(CMAKE_EXECUTABLE_SUFFIX .elf)
set(STARTUP_SOURCE ${NRFX_DIR}/mdk/gcc_startup_${MCU_VARIANT}.S)
if (MCU_VARIANT STREQUAL "nrf52840")
  set(STARTUP_SOURCE src/startup_nrf52840.S)
endif ()
add_executable(bootloader
  # src
  src/dfu_ble_svc.c
  src/dfu_init.c
  src/dfu_hardfault.c
  src/dfu_image_policy.c
  src/bootloader_settings_guard.c
  src/flash_nrf5x.c
  src/watchdog.c
  src/main.c
  src/screen.c
  src/images.c
  src/ota_delta.c
  src/whole_bank.c
  src/sha256.c
  src/usb/uf2/bootloader_image.c
  src/detools/detools.c
  src/boards/boards.c
  # nrfx
  ${NRFX_DIR}/drivers/src/nrfx_power.c
  ${NRFX_DIR}/drivers/src/nrfx_nvmc.c
  src/system_nrf52.c
  # sdk 11
  ${SDK11_DIR}/libraries/bootloader_dfu/bootloader.c
  ${SDK11_DIR}/libraries/bootloader_dfu/bootloader_settings.c
  ${SDK11_DIR}/libraries/bootloader_dfu/bootloader_util.c
  ${SDK11_DIR}/libraries/bootloader_dfu/dfu_transport_serial.c
  ${SDK11_DIR}/libraries/bootloader_dfu/dfu_transport_ble.c
  ${SDK11_DIR}/ble/ble_services/ble_dfu/ble_dfu.c
  ${SDK11_DIR}/drivers_nrf/pstorage/pstorage_raw.c
  # latest sdk
  ${SDK_DIR}/libraries/timer/app_timer.c
  ${SDK_DIR}/libraries/scheduler/app_scheduler.c
  ${SDK_DIR}/libraries/util/app_error.c
  ${SDK_DIR}/libraries/util/app_util_platform.c
  ${SDK_DIR}/libraries/crc16/crc16.c
  ${SDK_DIR}/libraries/hci/hci_mem_pool.c
  ${SDK_DIR}/libraries/hci/hci_slip.c
  ${SDK_DIR}/libraries/hci/hci_transport.c
  ${SDK_DIR}/libraries/util/nrf_assert.c
  # startup
  ${STARTUP_SOURCE}
  )

if (DFU_KEY_TEMPLATE)
  target_compile_definitions(bootloader PRIVATE DFU_KEY_TEMPLATE=1)
endif ()
if (DFU_ACCEPT_SIGNED_FORMAT)
  target_compile_definitions(bootloader PRIVATE DFU_ACCEPT_SIGNED_FORMAT=1)
endif ()
# USB recovery reports use the same profile ID as Secure DFU on every build.
execute_process(COMMAND ${Python_EXECUTABLE}
  ${CMAKE_CURRENT_LIST_DIR}/tools/secure_dfu_target.py ${BOARD} --hw-version
  RESULT_VARIABLE SECURE_DFU_TARGET_RESULT OUTPUT_VARIABLE SECURE_DFU_HW_VERSION
  OUTPUT_STRIP_TRAILING_WHITESPACE)
if (NOT SECURE_DFU_TARGET_RESULT EQUAL 0)
  message(FATAL_ERROR "Cannot derive Secure DFU target identity")
endif ()
target_compile_definitions(bootloader PRIVATE SECURE_DFU_HW_VERSION=${SECURE_DFU_HW_VERSION})
if (OTAFIX_DUAL_BLE)
  target_sources(bootloader PRIVATE src/secure_dfu.c src/secure_dfu_ble.c)
  target_compile_definitions(bootloader PRIVATE DUAL_BLE_DFU=1 HCI_DFU_RECEIVE_ONLY=1)
elseif (NOT SIGNED_FW AND NOT DFU_COMPACT_UI AND
        BOARD MATCHES "^(heltec_mesh_tower_v2_sdcard|wiscore_rak4631_auto)$")
  # These Legacy builds with populated USB information files use serial solely for receiving DFU
  # packets and sending SLIP acknowledgments.
  target_compile_definitions(bootloader PRIVATE HCI_DFU_RECEIVE_ONLY=1)
endif ()

if (DFU_HEADLESS)
  target_compile_definitions(bootloader PRIVATE DFU_HEADLESS=1)
endif ()
if (BOARD STREQUAL "muzi_base")
  target_sources(bootloader PRIVATE src/boards/muzi_base/superio_oled.c)
endif ()
if (OTAFIX_PACKED_CODE)
  target_sources(bootloader PRIVATE src/packed_boot.c src/packed_upkr.c src/boards/rak_oled.c lib/tinf/tinflate.c)
  set_source_files_properties(src/packed_boot.c src/packed_upkr.c PROPERTIES COMPILE_OPTIONS "-mno-unaligned-access")
  set_source_files_properties(lib/tinf/tinflate.c PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare;-DNDEBUG;-fno-lto;-mno-unaligned-access")
  target_include_directories(bootloader PRIVATE lib/tinf)
  target_compile_definitions(bootloader PRIVATE OTAFIX_PACKED_CODE=1)
  target_compile_options(bootloader PRIVATE -include${CMAKE_CURRENT_LIST_DIR}/src/packed_runtime_irqs.h)
  set_property(TARGET bootloader APPEND PROPERTY LINK_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/linker/nrf52840_packed.ld ${CMAKE_CURRENT_LIST_DIR}/tools/pack_boot_code.py
    ${CMAKE_CURRENT_LIST_DIR}/tools/requirements-packed.txt)
endif ()
if (DFU_COMPACT_UI)
  target_compile_definitions(bootloader PRIVATE DFU_COMPACT_UI=1)
endif ()

if (MOTA_SD_CARD)
  target_sources(bootloader PUBLIC src/ota_sd_spi.c)
  target_compile_definitions(bootloader PUBLIC MOTA_SD_CARD=1)
endif ()

if (MOTA_SD_DUAL_STORE)
  if (NOT BOARD STREQUAL "heltec_mesh_tower_v2_sdcard" OR NOT MOTA_SD_CARD OR
      NOT MOTA_SD_BOOTLOADER_UPDATE OR NOT MOTA_INTERNAL_BOOTLOADER_UPDATE OR MOTA_QSPI_FLASH)
    message(FATAL_ERROR "SD dual storage requires the combined MeshTower V2 profile")
  endif ()
  target_compile_definitions(bootloader PUBLIC MOTA_SD_DUAL_STORE=1)
  # GCC's caller-save optimization grows this fixed-space dual backend.
  # Keep every USB/BLE recovery and validation path, but use normal call saves.
  target_compile_options(bootloader PRIVATE -fno-caller-saves)
  target_link_options(bootloader PRIVATE -fno-caller-saves)
endif ()

if (MOTA_QSPI_FLASH)
  target_sources(bootloader PUBLIC src/ota_qspi.c)
  target_compile_definitions(bootloader PUBLIC MOTA_QSPI_FLASH=1)
endif ()
if (NOT SIGNED_FW AND NOT RECOVERY_ALLOW_ALL_BOARDS AND
    (BOARD STREQUAL "t1000_e" OR BOARD STREQUAL "meshtracker_x1"))
  # These chips are slot readers only. Keep ordinary mOTA on the internal profile.
  target_sources(bootloader PRIVATE src/ota_qspi.c)
  if (BOARD STREQUAL "t1000_e")
    target_compile_definitions(bootloader PRIVATE MOTA_TRACKER_SLOT=0x55)
  else ()
    target_compile_definitions(bootloader PRIVATE MOTA_TRACKER_SLOT=0x56)
  endif ()
endif ()
if (MOTA_RAK_AUTO_STORE)
  if (NOT MOTA_QSPI_FLASH OR NOT BOARD MATCHES "^wiscore_rak(3401|4631)_auto$")
    message(FATAL_ERROR "RAK auto storage requires an exact RAK auto board with QSPI")
  endif ()
  target_compile_definitions(bootloader PUBLIC MOTA_RAK_AUTO_STORE=1)
endif ()
if (MOTA_RAK_SD_STORE)
  target_compile_definitions(bootloader PUBLIC MOTA_RAK_SD_STORE=1)
  # Lossless code-size choice for the fixed-envelope three-backend profile;
  # retain every USB/BLE recovery and update-validation path.
  target_compile_options(bootloader PRIVATE -fno-caller-saves)
  target_link_options(bootloader PRIVATE -fno-caller-saves)
endif ()

if (MOTA_QSPI_BOOTLOADER_UPDATE)
  if (NOT MOTA_QSPI_FLASH)
    message(FATAL_ERROR "MOTA_QSPI_BOOTLOADER_UPDATE requires MOTA_QSPI_FLASH")
  endif ()
  target_compile_definitions(bootloader PUBLIC MOTA_QSPI_BOOTLOADER_UPDATE=1)
endif ()

if (MOTA_APP_PREPARED_BOOTLOADER_ONLY AND NOT MOTA_APP_PREPARED_BOOTLOADER)
  message(FATAL_ERROR "Raw-only bootloader update requires MOTA_APP_PREPARED_BOOTLOADER")
endif ()
if (MOTA_APP_PREPARED_BOOTLOADER)
  target_compile_definitions(bootloader PRIVATE MOTA_APP_PREPARED_BOOTLOADER=1)
  if (MOTA_APP_PREPARED_BOOTLOADER_ONLY)
    target_compile_definitions(bootloader PRIVATE MOTA_APP_PREPARED_BOOTLOADER_ONLY=1)
  endif ()
endif ()

if (MOTA_SD_BOOTLOADER_UPDATE)
  if (NOT MOTA_SD_CARD)
    message(FATAL_ERROR "MOTA_SD_BOOTLOADER_UPDATE requires MOTA_SD_CARD")
  endif ()
  if (NOT MCU_VARIANT STREQUAL "nrf52840")
    message(FATAL_ERROR "MOTA_SD_BOOTLOADER_UPDATE requires the nRF52840 1 MiB flash layout")
  endif ()
  target_compile_definitions(bootloader PUBLIC MOTA_SD_BOOTLOADER_UPDATE=1)
endif ()

if (MOTA_INTERNAL_BOOTLOADER_UPDATE)
  if ((MOTA_QSPI_FLASH AND NOT MOTA_RAK_AUTO_STORE) OR
      (MOTA_SD_CARD AND NOT (MOTA_SD_DUAL_STORE OR MOTA_RAK_SD_STORE)))
    message(FATAL_ERROR "MOTA_INTERNAL_BOOTLOADER_UPDATE requires internal or RAK adaptive OTA storage")
  endif ()
  if (NOT MCU_VARIANT STREQUAL "nrf52840")
    message(FATAL_ERROR "MOTA_INTERNAL_BOOTLOADER_UPDATE requires the nRF52840 1 MiB flash layout")
  endif ()
  target_compile_definitions(bootloader PUBLIC MOTA_INTERNAL_BOOTLOADER_UPDATE=1)
endif ()

if (MOTA_RAM_ARENA_SIZE_BYTES GREATER 0)
  target_compile_definitions(bootloader PUBLIC
    MOTA_RAM_ARENA_SIZE=${MOTA_RAM_ARENA_SIZE_BYTES})
  target_link_options(bootloader PUBLIC
    "LINKER:--defsym=__mota_ram_arena_size__=${MOTA_RAM_ARENA_SIZE_BYTES}")
endif ()

if (DUALBANK_FW)
  target_compile_definitions(bootloader PUBLIC DUALBANK_FW=1)
  target_sources(bootloader PUBLIC
    ${SDK11_DIR}/libraries/bootloader_dfu/dfu_dual_bank.c
  )
else ()
  target_sources(bootloader PUBLIC
    ${SDK11_DIR}/libraries/bootloader_dfu/dfu_single_bank.c
  )
endif ()

if (DFU_VERIFY_SIGNATURES)
  target_sources(bootloader PUBLIC
    ${TCRYPT_DIR}/source/ecc.c
    ${TCRYPT_DIR}/source/ecc_dsa.c
    ${TCRYPT_DIR}/source/utils.c
  )

  target_include_directories(bootloader PUBLIC
    ${TCRYPT_DIR}/include
  )
endif ()

target_include_directories(bootloader PUBLIC
  src
  src/boards
  src/boards/${BOARD}
  src/cmsis/include
  src/usb
  ${TINYUSB_DIR}
  # nrfx
  ${NRFX_DIR}
  ${NRFX_DIR}/mdk
  ${NRFX_DIR}/hal
  ${NRFX_DIR}/drivers/include
  ${NRFX_DIR}/drivers/src
  # sdk 11 for cdc/ble dfu
  ${SDK11_DIR}/libraries/bootloader_dfu
  ${SDK11_DIR}/libraries/bootloader_dfu/hci_transport
  ${SDK11_DIR}/drivers_nrf/pstorage
  ${SDK11_DIR}/ble/common
  ${SDK11_DIR}/ble/ble_services/ble_dfu
  # later sdk with updated drivers
  ${SDK_DIR}/libraries/timer
  ${SDK_DIR}/libraries/scheduler
  ${SDK_DIR}/libraries/crc16
  ${SDK_DIR}/libraries/util
  ${SDK_DIR}/libraries/hci/config
  ${SDK_DIR}/libraries/hci
  ${SDK_DIR}/libraries/uart
  ${SDK_DIR}/drivers_nrf/delay
  # Softdevice
  ${SOFTDEVICE_DIR}/mbr/headers
  )

# Debug linker file
if (OTAFIX_PACKED_CODE)
  set(LD_FILE ${CMAKE_CURRENT_LIST_DIR}/linker/nrf52840_packed.ld)
elseif (CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(LD_FILE ${CMAKE_CURRENT_LIST_DIR}/linker/${MCU_VARIANT}_debug.ld)
else ()
  set(LD_FILE ${CMAKE_CURRENT_LIST_DIR}/linker/${MCU_VARIANT}.ld)
endif ()
set_property(TARGET bootloader APPEND PROPERTY LINK_DEPENDS ${LD_FILE}
  ${CMAKE_CURRENT_LIST_DIR}/linker/nrf_common.ld ${CMAKE_CURRENT_LIST_DIR}/linker/nrf52840_layout.ld)

target_link_options(bootloader PUBLIC
  "LINKER:-L,${CMAKE_CURRENT_LIST_DIR}/linker"
  "LINKER:--script=${LD_FILE}"
  "LINKER:--sort-section=alignment"
  -flto
  -flto-partition=one
  -fno-partial-inlining
  -Oz
  -fno-jump-tables
  -nostartfiles
  --specs=nosys.specs --specs=nano.specs
  )
target_compile_options(bootloader PUBLIC
  $<$<COMPILE_LANGUAGE:C>:-std=gnu17>
  -mabi=aapcs
  -Oz
  -fno-jump-tables
  -flto
  -flto-partition=one
  -fno-partial-inlining
  -fshort-enums
  -fstack-usage
  -fno-strict-aliasing
  -Wall
  -Wextra
  -Werror
  -Wfatal-errors
  -Werror-implicit-function-declaration
  -Wfloat-equal
  -Wundef
  -Wshadow
  -Wwrite-strings
  -Wsign-compare
  -Wmissing-format-attribute
  -Wno-endif-labels
  -Wunreachable-code
  # Suppress warning caused by SDK
  -Wno-unused-parameter -Wno-expansion-to-defined -Wno-array-bounds
  )

# Keep the board-specific pass choices after the common optimization options,
# including at LTO link time. The reviewed storage guard binds this to RAK4631.
if (MOTA_RAK_SD_SIZE_OPTIONS)
  target_compile_options(bootloader PRIVATE ${MOTA_RAK_SD_SIZE_OPTIONS})
  target_link_options(bootloader PRIVATE ${MOTA_RAK_SD_SIZE_OPTIONS})
endif ()
if (MOTA_MANUAL_DFU_SIZE_OPTIONS)
  target_compile_options(bootloader PRIVATE ${MOTA_MANUAL_DFU_SIZE_OPTIONS})
  target_link_options(bootloader PRIVATE ${MOTA_MANUAL_DFU_SIZE_OPTIONS})
endif ()
if (BOARD MATCHES "^(lilygo_techo_lite|muzi_base)$" AND OTAFIX_PACKED_CODE AND OTAFIX_DUAL_BLE AND
    NOT SIGNED_FW)
  # Keep the e-paper and OLED builds within the packed image. Preserving
  # basic block order and partitioning by source file improves compression.
  set(display_size_options ${MOTA_COMPACT_SIZE_OPTIONS}
    -mslow-flash-data -fno-shrink-wrap -fno-caller-saves
    -fno-reorder-blocks -fno-if-conversion2 -flto-partition=1to1)
  if (BOARD STREQUAL "lilygo_techo_lite" AND DFU_VERIFY_SIGNATURES)
    # Group data to reduce address loads in the optional-key e-paper build.
    target_compile_definitions(bootloader PRIVATE DFU_COMPACT_UI=1)
    list(APPEND display_size_options -fno-ipa-modref -fno-builtin-memcmp -fno-tree-dse -fno-optimize-strlen -fno-builtin-memcpy -fno-cse-follow-jumps -fno-data-sections)
  elseif (BOARD STREQUAL "lilygo_techo_lite")
    list(APPEND display_size_options -fno-builtin-memcmp)
  endif ()
  target_compile_options(bootloader PRIVATE ${display_size_options})
  target_compile_definitions(bootloader PRIVATE OTAFIX_SHARED_DELAY=1)
  target_link_options(bootloader PRIVATE ${display_size_options})
endif ()
if (BOARD MATCHES "^heltec_(t096|t114|rc52)$" AND OTAFIX_PACKED_CODE AND OTAFIX_DUAL_BLE AND
    DFU_VERIFY_SIGNATURES AND NOT SIGNED_FW)
  target_compile_definitions(bootloader PRIVATE OTAFIX_SHARED_DELAY=1)
  if (BOARD MATCHES "^heltec_(t114|rc52)$")
    set(heltec_key_options ${MOTA_COMPACT_SIZE_OPTIONS} -fno-ipa-modref -fno-builtin-memcmp -mslow-flash-data)
    target_compile_options(bootloader PRIVATE ${heltec_key_options})
    target_link_options(bootloader PRIVATE ${heltec_key_options})
  endif ()
endif ()
if (MOTA_SD_DUAL_STORE AND OTAFIX_DUAL_BLE AND NOT SIGNED_FW AND NOT DFU_COMPACT_UI)
  # Sharing the calibrated delay loop and using these branch options saved
  # 160 flash bytes in the MeshTower SD build with USB information files.
  target_compile_definitions(bootloader PRIVATE OTAFIX_SHARED_DELAY=1)
  target_compile_options(bootloader PRIVATE -fno-if-conversion -mbranch-cost=2)
  target_link_options(bootloader PRIVATE -fno-if-conversion -mbranch-cost=2)
endif ()
if (BOARD STREQUAL "wiscore_rak4631_auto" AND OTAFIX_DUAL_BLE AND NOT SIGNED_FW AND NOT DFU_COMPACT_UI)
  target_compile_options(bootloader PRIVATE -fno-builtin-memcmp -fno-ipa-modref -flto-partition=1to1 -fno-cse-follow-jumps)
  target_link_options(bootloader PRIVATE -fno-builtin-memcmp -fno-ipa-modref -flto-partition=1to1 -fno-cse-follow-jumps)
endif ()
# Keep both BLE receivers and guarded bootloader staging within the packed region.
set(secure_bl_boards
  gat562_mesh_watch13 lilygo_techo_card nano_g2_ultra heltec_t1
  lilygo_t_impulse_plus lilygo_techo meshtiny pca10056 sensecap_solar_p1 thinknode_m1
  thinknode_m6 wio_tracker_l1 wiscore_rak3401_rak13302_w25q16 wiscore_rak4631_board_rak15001_slot_c
  wiscore_rak4631_w25q16 xiao_nrf52840_ble xiao_nrf52840_ble_sense
  t1000_e meshtracker_x1 wiscore_rak3401_auto)
if (BOARD IN_LIST secure_bl_boards AND OTAFIX_PACKED_CODE AND OTAFIX_DUAL_BLE AND NOT SIGNED_FW AND NOT DFU_COMPACT_UI)
  set(secure_bl_size_options -fno-schedule-insns2 -fno-tree-ter -fno-optimize-sibling-calls)
  if (BOARD MATCHES "^(t1000_e|meshtracker_x1|wiscore_rak3401_auto)$")
    set(secure_bl_size_options ${MOTA_COMPACT_SIZE_OPTIONS})
  endif ()
  list(APPEND secure_bl_size_options -fno-builtin-memcmp -fno-ipa-modref)
  if (BOARD STREQUAL "wiscore_rak3401_auto")
    list(APPEND secure_bl_size_options -fno-cse-follow-jumps)
  endif ()
  target_compile_options(bootloader PRIVATE ${secure_bl_size_options})
  target_link_options(bootloader PRIVATE ${secure_bl_size_options})
endif ()

if (OTAFIX_PACKED_CODE AND BOARD MATCHES "^(wiscore_rak3401_auto|wiscore_rak4631_auto)$")
  set(tail_size_options -mslow-flash-data -fno-shrink-wrap -fno-reorder-blocks -fno-if-conversion2)
  target_compile_options(bootloader PRIVATE ${tail_size_options})
  target_link_options(bootloader PRIVATE ${tail_size_options})
endif ()

target_compile_definitions(bootloader PUBLIC
  DETOOLS_CONFIG_IN_PLACE_RESUME=0
  DETOOLS_CONFIG_COMPRESSION_NONE=0
  SOFTDEVICE_PRESENT
  CONFIG_GPIO_AS_PINRESET
  DFU_USB_ENUMERATION_TIMEOUT_MS=${DFU_USB_ENUMERATION_TIMEOUT_MS}
  __HEAP_SIZE=0
  __START=main
  __STARTUP_CLEAR_BSS
  )

if (NOT DEFINED USE_NFCT OR NOT USE_NFCT STREQUAL "yes")
  target_compile_definitions(bootloader PUBLIC CONFIG_NFCT_PINS_AS_GPIOS)
endif ()

if (DEFINED DEVICE_NAME)
  target_compile_definitions(bootloader PUBLIC DEVICE_NAME="${DEVICE_NAME}")
endif ()

if (SIGNED_FW)
  target_compile_definitions(bootloader PUBLIC SIGNED_FW)
endif ()
if (DFU_VERIFY_SIGNATURES)
  string(REPLACE " " "" SIGNED_FW_QX_STR "${SIGNED_FW_QX}")
  string(REPLACE " " "" SIGNED_FW_QY_STR "${SIGNED_FW_QY}")
  target_compile_definitions(bootloader PUBLIC
    DFU_VERIFY_SIGNATURES=1
    "SIGNED_FW_QX=${SIGNED_FW_QX_STR}"
    "SIGNED_FW_QY=${SIGNED_FW_QY_STR}"
  )
endif ()

if (FORCE_UF2)
  target_compile_definitions(bootloader PUBLIC FORCE_UF2)
endif ()

if (DEFAULT_TO_OTA_DFU)
  target_compile_definitions(bootloader PUBLIC DEFAULT_TO_OTA_DFU)
endif ()

if (TRACE_ETM STREQUAL "1")
  # ENABLE_TRACE will cause system_nrf5x.c to set up ETM trace
  target_compile_definitions(bootloader PUBLIC ENABLE_TRACE)
endif ()

if (MCU_VARIANT STREQUAL "nrf52")
  # UART transport
  target_sources(bootloader PUBLIC
    ${SDK_DIR}/libraries/uart/app_uart.c
    ${SDK_DIR}/drivers_nrf/uart/nrf_drv_uart.c
    ${SDK_DIR}/drivers_nrf/common/nrf_drv_common.c
    )
  target_include_directories(bootloader PUBLIC
    ${SDK11_DIR}/libraries/util
    ${SDK_DIR}/drivers_nrf/common
    ${SDK_DIR}/drivers_nrf/uart
    )
else ()
  # USB transport
  target_sources(bootloader PUBLIC
    src/boards/${BOARD}/pinconfig.c
    src/usb/msc_uf2.c
    src/usb/usb.c
    src/usb/usb_desc.c
    src/usb/usb_wait.c
    src/usb/uf2/bootloader_manifest.c
    src/usb/uf2/ghostfat.c
    # TinyUSB
    ${TINYUSB_DIR}/portable/nordic/nrf5x/dcd_nrf5x.c
    ${TINYUSB_DIR}/common/tusb_fifo.c
    ${TINYUSB_DIR}/device/usbd.c
    ${TINYUSB_DIR}/device/usbd_control.c
    ${TINYUSB_DIR}/class/cdc/cdc_device.c
    ${TINYUSB_DIR}/class/msc/msc_device.c
    ${TINYUSB_DIR}/tusb.c
    )
endif ()

#----------------------------------------------------
# MCU Variant differences
# Supported are: nrf52 (nrf52832), nrf52833, nrf52840
#----------------------------------------------------

# SD_VERSION can be overwritten by board.cmake
if(NOT DEFINED SD_VERSION)
  if(MCU_VARIANT STREQUAL "nrf52833")
    set(SD_VERSION 7.3.0)
  else()
    set(SD_VERSION 6.1.1)
  endif()
endif ()

if (MCU_VARIANT STREQUAL "nrf52")
  set(SD_NAME s132)
  set(DFU_DEV_REV 0xADAF)
  set(DFU_APP_DATA_RESERVED 7*4096)
  target_compile_definitions(bootloader PUBLIC NRF52 NRF52832_XXAA)
elseif (MCU_VARIANT STREQUAL "nrf52833")
  set(DFU_DEV_REV 52833)
  set(DFU_APP_DATA_RESERVED 7*4096)
  target_compile_definitions(bootloader PUBLIC NRF52833_XXAA)
  if (NOT DEFINED SD_NAME)
    set(SD_NAME s140)
  endif ()
elseif (MCU_VARIANT STREQUAL "nrf52840")
  set(DFU_DEV_REV 52840)
  # Keep the dual-bank split stable. Single-bank installs can use all application flash.
  if (DUALBANK_FW)
    set(DFU_APP_DATA_RESERVED 10*4096)
  else ()
    set(DFU_APP_DATA_RESERVED 0)
  endif ()
  target_compile_definitions(bootloader PUBLIC NRF52840_XXAA)
  if (NOT DEFINED SD_NAME)
    set(SD_NAME s140)
  endif ()
else ()
  message(FATAL_ERROR "MCU_VARIANT ${MCU_VARIANT} is unknown")
endif ()

# Keep the standard identity and both DFU services. A GP37 loan is only
# available to an internal receiver with matching SD06 metadata.
if (sd06_target AND SD_NAME STREQUAL "s140" AND SD_VERSION MATCHES "^(6[.]1[.]1|7[.]3[.]0)$"
    AND MOTA_RAM_ARENA_SIZE_BYTES EQUAL 65536)
  # The hybrid handoff must coexist with the external drivers and
  # snapshot decoders inside the same 40 KiB bootloader.
  if (MOTA_QSPI_FLASH OR MOTA_SD_CARD OR BOARD MATCHES "^(t1000_e|meshtracker_x1)$")
    set(pack_options ${MOTA_COMPACT_SIZE_OPTIONS} -mslow-flash-data -fno-shrink-wrap
        -fno-reorder-blocks -fno-if-conversion2 -fno-ipa-modref -fno-builtin-memcmp
        -fno-cse-follow-jumps -flto-partition=1to1 -fno-tree-dse -fno-optimize-strlen -fno-caller-saves
        -fno-builtin-memcpy -fno-tree-pre -fno-tree-switch-conversion)
    target_compile_definitions(bootloader PRIVATE OTAFIX_SHARED_DELAY=1)
    target_compile_options(bootloader PRIVATE ${pack_options})
    target_link_options(bootloader PRIVATE ${pack_options})
  endif ()
  target_compile_definitions(bootloader PRIVATE MOTA_PACK_TARGET=${sd06_target})
  target_compile_options(bootloader PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/src/ota_standard_pack.h")
  set_property(SOURCE "${TINYUSB_DIR}/portable/nordic/nrf5x/dcd_nrf5x.c"
               APPEND PROPERTY COMPILE_OPTIONS "-USOFTDEVICE_PRESENT")
endif ()

set(SD_FILENAME ${SD_NAME}_nrf52_${SD_VERSION})
set(SD_HEX ${SOFTDEVICE_DIR}/${SD_FILENAME}/${SD_FILENAME}_softdevice.hex)

string(TOUPPER ${SD_NAME} SD_NAME_UPPER)
target_compile_definitions(bootloader PUBLIC ${SD_NAME_UPPER})
target_include_directories(bootloader PUBLIC
  ${SOFTDEVICE_DIR}/${SD_FILENAME}/${SD_FILENAME}_API/include
  ${SOFTDEVICE_DIR}/${SD_FILENAME}/${SD_FILENAME}_API/include/nrf52
  )

# debug build
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
  target_sources(bootloader PUBLIC lib/SEGGER_RTT/RTT/SEGGER_RTT.c)
  target_include_directories(bootloader PUBLIC lib/SEGGER_RTT/RTT)
  target_compile_definitions(bootloader PUBLIC
    CFG_DEBUG
    SEGGER_RTT_MODE_DEFAULT=SEGGER_RTT_MODE_BLOCK_IF_FIFO_FULL
    DFU_APP_DATA_RESERVED=0
  )
  if (MCU_VARIANT STREQUAL "nrf52840")
    target_compile_definitions(bootloader PUBLIC BOOTLOADER_REGION_START=0xEA000)
  else ()
    target_compile_definitions(bootloader PUBLIC BOOTLOADER_REGION_START=0x6D000)
  endif ()
else ()
  target_compile_definitions(bootloader PUBLIC DFU_APP_DATA_RESERVED=${DFU_APP_DATA_RESERVED})
endif ()

#----------------------------------
# ANT_LICENSE_KEY handling
#----------------------------------
if (DEFINED ANT_LICENSE_KEY)
  target_compile_definitions(bootloader PUBLIC ANT_LICENSE_KEY=${ANT_LICENSE_KEY})
endif()

#----------------------------------
# Get UF2 version from git
#----------------------------------
execute_process(
  COMMAND git describe --dirty --always --tags
  WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
  OUTPUT_VARIABLE GIT_VERSION)
string(STRIP "${GIT_VERSION}" GIT_VERSION)
string(REGEX REPLACE "-[0-9]+-g[0-9a-f]+(-dirty)?$" "" GIT_VERSION_BASE "${GIT_VERSION}")

if(RECOVERY_ALLOW_ALL_BOARDS)
  set(RECOVERY_VERSION_ARG --recovery-allow-all-boards)
  target_compile_definitions(bootloader PUBLIC RECOVERY_ALLOW_ALL_BOARDS=1)
  message(WARNING "R_ recovery profile: manual bootloader replacement retains basic compatibility checks")
endif()

if(DFU_KEY_TEMPLATE)
  set(SIGNED_ONLY_VERSION_ARG --signed-only)
endif()

execute_process(
  COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/derive_otafix_version.py
          "${GIT_VERSION}" --hex ${RECOVERY_VERSION_ARG} ${SIGNED_ONLY_VERSION_ARG}
  RESULT_VARIABLE MOTA_VERSION_RESULT
  OUTPUT_VARIABLE MOTA_BOOTLOADER_VERSION
  ERROR_VARIABLE MOTA_VERSION_ERROR
  OUTPUT_STRIP_TRAILING_WHITESPACE)
if(DEFINED MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)
  if(NOT MOTA_BOOTLOADER_TEST_BUILD)
    message(FATAL_ERROR "MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE requires MOTA_BOOTLOADER_TEST_BUILD=ON")
  endif()
  set(MOTA_BOOTLOADER_VERSION ${MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE})
  string(APPEND GIT_VERSION "-test-version-${MOTA_BOOTLOADER_VERSION}")
elseif(NOT MOTA_VERSION_RESULT EQUAL 0 OR MOTA_BOOTLOADER_VERSION STREQUAL "")
  message(FATAL_ERROR "Cannot derive OTAFIX X.Y.Z[-preview.N] from '${GIT_VERSION}': ${MOTA_VERSION_ERROR}")
endif()
if(RECOVERY_ALLOW_ALL_BOARDS)
  set(BOOTLOADER_ARTIFACT_NAME "R_${BOARD}_bootloader")
  set_target_properties(bootloader PROPERTIES OUTPUT_NAME "${BOOTLOADER_ARTIFACT_NAME}")
else()
  set(BOOTLOADER_ARTIFACT_NAME bootloader)
endif()
execute_process(
  COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/softdevice_fwid.py
          "${SD_HEX}" --app-base
  RESULT_VARIABLE MOTA_APP_BASE_RESULT
  OUTPUT_VARIABLE MOTA_APP_BASE
  ERROR_VARIABLE MOTA_APP_BASE_ERROR
  OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT MOTA_APP_BASE_RESULT EQUAL 0 OR MOTA_APP_BASE STREQUAL "")
  message(FATAL_ERROR "Cannot derive application base from '${SD_HEX}': ${MOTA_APP_BASE_ERROR}")
endif()

if(NOT SD_NAME MATCHES "^s([0-9]+)$")
  message(FATAL_ERROR "Cannot derive SoftDevice family from SD_NAME='${SD_NAME}'")
endif()
set(MOTA_SOFTDEVICE_FAMILY ${CMAKE_MATCH_1})
execute_process(
  COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/softdevice_fwid.py "${SD_HEX}"
  RESULT_VARIABLE MOTA_FWID_RESULT
  OUTPUT_VARIABLE MOTA_SOFTDEVICE_FWID
  ERROR_VARIABLE MOTA_FWID_ERROR
  OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT MOTA_FWID_RESULT EQUAL 0 OR MOTA_SOFTDEVICE_FWID STREQUAL "")
  message(FATAL_ERROR "Cannot derive SoftDevice FWID from '${SD_HEX}': ${MOTA_FWID_ERROR}")
endif()

# Extract semantic version numbers (MAJOR.MINOR.PATCH) from GIT_VERSION.
# Supports tags like:
#   v1.2.3
#   1.2.3
#   1.2.3-147-gd71abcd
# If the version string does not match MAJOR.MINOR.PATCH, defaults to 0.0.0.
string(REGEX REPLACE "^[RS]_" "" SEMANTIC_GIT_VERSION "${GIT_VERSION}")
if(SEMANTIC_GIT_VERSION MATCHES "^v?([0-9]+)\\.([0-9]+)\\.([0-9]+)")
  set(RELEASE_VERSION_MAJOR ${CMAKE_MATCH_1})
  set(RELEASE_VERSION_MINOR ${CMAKE_MATCH_2})
  set(RELEASE_VERSION_PATCH ${CMAKE_MATCH_3})
else()
  set(RELEASE_VERSION_MAJOR 0)
  set(RELEASE_VERSION_MINOR 0)
  set(RELEASE_VERSION_PATCH 0)
endif()
math(EXPR MK_BOOTLOADER_VERSION "((${RELEASE_VERSION_MAJOR} << 16) | (${RELEASE_VERSION_MINOR} << 8) | ${RELEASE_VERSION_PATCH})")

cmake_print_variables(GIT_VERSION MK_BOOTLOADER_VERSION)

set(FIRMWARE_VERSION "${GIT_VERSION}")
set(FIRMWARE_VERSION_BASE "${GIT_VERSION_BASE}")
# Match Make: long dirty/test descriptions stay in artifact filenames, not
# in the fixed flash envelope. Only combined RAK production text uses the
# complete packed major/minor/patch/channel, rather than an arbitrarily long tag.
if (MOTA_RAK_SD_STORE AND BOARD STREQUAL "wiscore_rak4631_auto")
  set(FIRMWARE_VERSION "BL_${MOTA_BOOTLOADER_VERSION}")
  set(FIRMWARE_VERSION_BASE "${FIRMWARE_VERSION}")
endif ()
if(DEFINED MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)
  set(FIRMWARE_VERSION "TEST_${MOTA_BOOTLOADER_VERSION}")
  set(FIRMWARE_VERSION_BASE "${FIRMWARE_VERSION}")
endif()
set(BLE_FIRMWARE_VERSION "${FIRMWARE_VERSION} ${SD_NAME} ${SD_VERSION}")
if(RECOVERY_ALLOW_ALL_BOARDS)
  set(FIRMWARE_VERSION "R_${MOTA_BOOTLOADER_VERSION}")
  set(FIRMWARE_VERSION_BASE "${FIRMWARE_VERSION}")
  set(BLE_FIRMWARE_VERSION "${FIRMWARE_VERSION}")
endif()

target_compile_definitions(bootloader PUBLIC
  UF2_VERSION_BASE="${FIRMWARE_VERSION_BASE}"
  UF2_VERSION="${FIRMWARE_VERSION}"
  BLEDIS_FW_VERSION="${BLE_FIRMWARE_VERSION}"
  MK_BOOTLOADER_VERSION=${MK_BOOTLOADER_VERSION}
  MOTA_BOOTLOADER_VERSION=${MOTA_BOOTLOADER_VERSION}
  MOTA_SOFTDEVICE_FAMILY=${MOTA_SOFTDEVICE_FAMILY}
  MOTA_SOFTDEVICE_FWID=${MOTA_SOFTDEVICE_FWID}
  MOTA_APP_BASE=${MOTA_APP_BASE}
  )

# Add bin/hex output. For USB-capable targets the manifest patcher also emits a
# fixed-size binary for the bootloader region, avoiding a sparse UICR section
# turning objcopy's raw binary into a roughly 255 MB file.
if (MCU_VARIANT STREQUAL "nrf52")
  set(BOOTLOADER_BIN_COMMAND
    ${CMAKE_OBJCOPY}
    --remove-section=.uicrBootStartAddress
    --remove-section=.uicrMbrParamsPageAddress
    -Obinary
    $<TARGET_FILE:bootloader>
    $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.bin
    )
  set(BOOTLOADER_VERIFY_COMMAND ${CMAKE_COMMAND} -E true)
  set(BOOTLOADER_MERGED_VERIFY_COMMAND ${CMAKE_COMMAND} -E true)
else ()
  set(BOOTLOADER_BIN_COMMAND
    ${Python_EXECUTABLE}
    ${CMAKE_CURRENT_LIST_DIR}/tools/patch_bootloader_manifest.py
    $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex
    --bin-out
    $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.bin
    )
  set(BOOTLOADER_VERIFY_COMMAND
    ${Python_EXECUTABLE}
    ${CMAKE_CURRENT_LIST_DIR}/tools/patch_bootloader_manifest.py
    $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex
    --verify
    )
  set(BOOTLOADER_MERGED_VERIFY_COMMAND
    ${Python_EXECUTABLE}
    ${CMAKE_CURRENT_LIST_DIR}/tools/patch_bootloader_manifest.py
    $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}_mbr.hex
    --verify
    )
endif ()

if (OTAFIX_PACKED_CODE)
  add_custom_command(TARGET bootloader POST_BUILD
    COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/pack_boot_code.py
      $<TARGET_FILE:bootloader> ${CMAKE_OBJCOPY}
    VERBATIM)
endif ()
add_custom_command(TARGET bootloader POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -Oihex $<TARGET_FILE:bootloader> $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex
  COMMAND ${BOOTLOADER_BIN_COMMAND}
  COMMAND ${BOOTLOADER_VERIFY_COMMAND}
  # Slicing each Intel HEX input from address zero discards incompatible
  # execution-start records while retaining the default fail-on-data-overlap
  # merge policy.
  COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/hexmerge.py -o $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}_mbr.hex $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex:0: ${MBR_HEX}:0:
  COMMAND ${BOOTLOADER_MERGED_VERIFY_COMMAND}
  COMMAND ${Python_EXECUTABLE} ${UF2CONV_PY} -f ${UF2_FAMILY_ID_BOOTLOADER} -c -o $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}_mbr.uf2 $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}_mbr.hex
  VERBATIM)

#----------------------------------
# Flashing target
#----------------------------------
if (NOT DEFINED NRFJPROG)
  set(NRFJPROG nrfjprog)
endif()

add_custom_target(flash-bootloader
  DEPENDS bootloader
  COMMAND ${NRFJPROG} --program $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex --verify --sectoranduicrerase -f nrf52 --reset
  )

add_custom_target(flash-uf2
  DEPENDS bootloader
  COMMAND ${Python_EXECUTABLE} ${UF2CONV_PY} -f ${UF2_FAMILY_ID_BOOTLOADER} --deploy $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}_mbr.uf2
  )

add_custom_target(flash-sd
  DEPENDS flash-mbr
  COMMAND ${NRFJPROG} --program ${SD_HEX} --verify --sectorerase -f nrf52
  )

add_custom_target(flash-mbr
  COMMAND ${NRFJPROG} --program ${MBR_HEX} --verify --sectorerase -f nrf52
  )

add_custom_target(flash-erase
  COMMAND ${NRFJPROG} -f nrf52 --eraseall
  )

add_custom_target(flash-all
  DEPENDS bootloader flash-erase
  COMMAND ${NRFJPROG} --program ${SD_HEX} --verify --sectorerase -f nrf52
  COMMAND ${NRFJPROG} --program $<TARGET_FILE_DIR:bootloader>/${BOOTLOADER_ARTIFACT_NAME}.hex --verify --sectoranduicrerase -f nrf52 --reset
  )

# flash skip crc magic ( app valid = 0x0001, crc = 0x0000 )
#add_custom_target(flash-skip-crc
#  #COMMAND ${NRFJPROG} --memwr $(BOOT_SETTING_ADDR) --val 0x00000001 -f nrf52
#  COMMAND ${NRFJPROG} --memwr 0xFF000 --val 0x00000001 -f nrf52
#  #COMMAND ${NRFJPROG} --memwr 0x7F000 --val 0x00000001 -f nrf52
#  )
