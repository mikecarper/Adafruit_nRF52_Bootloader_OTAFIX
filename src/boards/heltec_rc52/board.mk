MCU_SUB_VARIANT = nrf52840
SD_VERSION = 6.1.1
CFLAGS += -DDEVICE_NAME='"RC52_DFU"'
CFLAGS += -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1

# Factory DFU entry and display detection must be physically qualified before promotion.
ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
$(error Heltec RC52 requires an explicit qualification build)
endif
ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
  ifneq ($(OTAFIX_EXPERIMENTAL_PORT_PREVIEW),1)
    $(error Heltec RC52 qualification checks require an explicit test version)
  endif
  rc52_preview_tag := $(shell git describe --exact-match --dirty --tags 2>/dev/null)
  rc52_preview_version := $(shell $(PYTHON) tools/derive_otafix_version.py "$(rc52_preview_tag)" --preview-only --hex 2>/dev/null)
  ifeq ($(rc52_preview_version),)
    $(error Heltec RC52 preview requires an exact clean OTAFIX preview tag)
  endif
endif
CFLAGS += -DOTAFIX_RC52_QUALIFICATION_ONLY=1
