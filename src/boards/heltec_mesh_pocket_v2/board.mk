MCU_SUB_VARIANT = nrf52840
SD_VERSION = 6.1.1
CFLAGS += -DDEVICE_NAME='"MESH_PKT_V2_OTA"'
CFLAGS += -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1

# V2 USB switching and DFU entry must be physically qualified before promotion.
ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
$(error MeshPocket V2 requires an explicit qualification build)
endif
ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
  ifneq ($(OTAFIX_EXPERIMENTAL_PORT_PREVIEW),1)
    $(error MeshPocket V2 qualification checks require an explicit test version)
  endif
  pocket_v2_preview_tag := $(shell git describe --exact-match --dirty --tags 2>/dev/null)
  pocket_v2_preview_version := $(shell $(PYTHON) tools/derive_otafix_version.py "$(pocket_v2_preview_tag)" --preview-only --hex 2>/dev/null)
  ifeq ($(pocket_v2_preview_version),)
    $(error MeshPocket V2 preview requires an exact clean OTAFIX preview tag)
  endif
endif
CFLAGS += -DOTAFIX_POCKET_V2_QUALIFICATION_ONLY=1
