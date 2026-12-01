MCU_SUB_VARIANT = nrf52840
SD_VERSION = 6.1.1
CFLAGS += -DDEVICE_NAME='"RC52_DFU"'
CFLAGS += -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1

ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
$(error Heltec RC52 requires an explicit qualification build)
endif
ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
$(error Heltec RC52 requires an explicit test version)
endif
CFLAGS += -DOTAFIX_RC52_COMPILE_ONLY=1
