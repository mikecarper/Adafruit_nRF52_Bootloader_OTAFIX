MCU_SUB_VARIANT = nrf52840
SD_VERSION = 7.3.0
USE_NFCT = yes
CFLAGS += -DDEVICE_NAME='"WM1110_OTA"'
CFLAGS += -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1
ifneq ($(OTAFIX_SWD_INSTALLER),1)
ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
$(error WM1110 SWD provisioning requires OTAFIX_SWD_INSTALLER=1 for an exact-tag build)
endif
ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
$(error WM1110 SWD provisioning requires an explicit test version)
endif
endif
CFLAGS += -DOTAFIX_WM1110_SWD=1
