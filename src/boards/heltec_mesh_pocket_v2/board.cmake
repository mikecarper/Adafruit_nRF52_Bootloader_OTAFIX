set(MCU_VARIANT nrf52840)
set(DEVICE_NAME MESH_PKT_V2_OTA)
set(SD_VERSION 6.1.1)
set(OTAFIX_BOARD_QUALIFICATION_PENDING ON)
set(MOTA_INTERNAL_BOOTLOADER_UPDATE ON)

# V2 USB switching and DFU entry must be physically qualified before promotion.
if(NOT MOTA_BOOTLOADER_TEST_BUILD)
  message(FATAL_ERROR "MeshPocket V2 requires an explicit qualification build")
endif()
if(NOT DEFINED MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE OR
   MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE STREQUAL "")
  if(NOT OTAFIX_EXPERIMENTAL_PORT_PREVIEW)
    message(FATAL_ERROR "MeshPocket V2 qualification checks require an explicit test version")
  endif()
  execute_process(COMMAND git describe --exact-match --dirty --tags
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../../.."
    RESULT_VARIABLE _pocket_v2_tag_result OUTPUT_VARIABLE _pocket_v2_tag
    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  execute_process(COMMAND "${Python_EXECUTABLE}"
    "${CMAKE_CURRENT_LIST_DIR}/../../../tools/derive_otafix_version.py"
    "${_pocket_v2_tag}" --preview-only --hex
    RESULT_VARIABLE _pocket_v2_version_result OUTPUT_QUIET ERROR_QUIET)
  if(NOT _pocket_v2_tag_result EQUAL 0 OR NOT _pocket_v2_version_result EQUAL 0)
    message(FATAL_ERROR "MeshPocket V2 preview requires an exact clean OTAFIX preview tag")
  endif()
endif()
add_compile_definitions(OTAFIX_POCKET_V2_QUALIFICATION_ONLY=1)
