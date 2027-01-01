# Host test for the MeshCore .mota in-place apply - runs the REAL bootloader apply (ota_delta.c) over a
# simulated flash, NO hardware. See README.md.
#
#   make check                                  # apply the committed vector, assert success
#   ./apply_sim <base.img> <delta.mota> <new.img>   # debug any scenario (e.g. real firmware images)

CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter
SANITIZER_CFLAGS = -std=c11 -O1 -g -Wall -Wextra -Wno-unused-parameter \
	-fsanitize=address,undefined -fno-omit-frame-pointer
override CFLAGS += -DDETOOLS_CONFIG_IN_PLACE_RESUME=0
SRC      = ../src
INC      = -I $(SRC) -I $(SRC)/detools
PSTORAGE_SRC = ../lib/sdk11/components/drivers_nrf/pstorage/pstorage_raw.c
PSTORAGE_INC = -I pstorage_stubs -I ../lib/sdk11/components/drivers_nrf/pstorage -I $(SRC)
PEER_DATA_INC = -I $(SRC) \
	-I ../lib/sdk11/components/libraries/bootloader_dfu \
	-I ../lib/sdk11/components/libraries/util \
	-I ../lib/nrfx/mdk -I $(SRC)/cmsis/include
S132_V6_INC = -I ../lib/softdevice/s132_nrf52_6.1.1/s132_nrf52_6.1.1_API/include \
	-I ../lib/softdevice/s132_nrf52_6.1.1/s132_nrf52_6.1.1_API/include/nrf52
S140_V6_INC = -I ../lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include \
	-I ../lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include/nrf52
S140_V7_INC = -I ../lib/softdevice/s140_nrf52_7.3.0/s140_nrf52_7.3.0_API/include \
	-I ../lib/softdevice/s140_nrf52_7.3.0/s140_nrf52_7.3.0_API/include/nrf52
DFU_INIT_INC = -I $(SRC) -I ../lib/sdk11/components/libraries/bootloader_dfu \
	-I ../lib/sdk/components/libraries/util \
	-I ../lib/sdk/components/libraries/crc16 \
	-I ../lib/nrfx/mdk -I $(SRC)/cmsis/include $(S140_V6_INC) \
	-I ../lib/tinycrypt/lib/include
DFU_INIT_FLAGS = -DNRF52840_XXAA -DS140 -DSVCALL_AS_NORMAL_FUNCTION \
	-DDFU_APP_DATA_RESERVED=0xA000
DFU_INIT_HOST_WARNINGS = -Wno-implicit-function-declaration -Wno-pointer-to-int-cast \
	-Wno-unused-variable

apply_sim: apply_sim.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
           $(SRC)/ota_delta.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST $(INC) apply_sim.c $(SRC)/detools/detools.c $(SRC)/sha256.c -o $@

# Regression test for the -flto flash-readback aliasing bug (positive + negative behaviour + source guard).
readback_test: readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
               $(SRC)/ota_delta.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST $(INC) readback_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c -o $@

readback_test_v7: readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
                  $(SRC)/ota_delta.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_NRF52_APP_BASE=0x00027000u $(INC) \
		readback_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c -o $@

readback_preapp_test: override CFLAGS += -DMOTA_PREAPP_PAGES=16
readback_internal_test readback_preapp_test: $(SRC)/ota_preapp.h readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
                        $(SRC)/usb/uf2/bootloader_image.c $(SRC)/usb/uf2/bootloader_image.h \
                        $(SRC)/ota_delta.h $(SRC)/ota_layout.h $(SRC)/ota_hybrid_handoff.h \
                        $(SRC)/ota_ram_info.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_INTERNAL_BOOTLOADER_UPDATE \
		-DMOTA_RAM_ARENA_SIZE=65536 \
		-DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 -DDEVICE_NAME='"3401_DFU"' $(INC) \
		readback_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

# A QSPI bootloader must also accept the internal-flash handoff used by
# existing MeshCore firmware, without attempting to initialize external flash.
readback_qspi_internal_test: readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
    $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_QSPI_FLASH -DMOTA_QSPI_BOOTLOADER_UPDATE \
		-DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x00DA -DDEVICE_NAME='"LTECARD_DFU"' $(INC) \
		readback_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

X1_INTERNAL_FLAGS = -DOTA_DELTA_HOST_TEST -DMOTA_INTERNAL_BOOTLOADER_UPDATE \
	-DMOTA_RAM_ARENA_SIZE=65536 -DMOTA_NRF52_APP_BASE=0x00027000u \
	-DUSB_DESC_VID=0x2886 -DUSB_DESC_UF2_PID=0x0057 -DDEVICE_NAME='"X1INT_DFU"'
readback_x1_internal_v7_test: readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
    $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c $(SRC)/crc32.h \
    $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) $(X1_INTERNAL_FLAGS) $(INC) readback_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@
bootloader_mota_raw_x1_test bootloader_mota_raw_qspi_test bootloader_mota_raw_sd_test \
bootloader_mota_raw_only_rak_test: override CFLAGS += -DMOTA_APP_PREPARED_BOOTLOADER=1
bootloader_mota_raw_only_rak_test: override CFLAGS += -DMOTA_APP_PREPARED_BOOTLOADER_ONLY=1

bootloader_mota_x1_internal_v7_test bootloader_mota_raw_x1_test: bootloader_mota_test.c $(SRC)/ota_delta.c \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c \
    $(SRC)/crc32.h $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) $(X1_INTERNAL_FLAGS) -DTEST_GENERIC_INTERNAL=1 \
		-DTEST_HW_ID='"NRF_BL_28860057_X1INT_DFU"' -DTEST_TARGET_ID=0xCDDA9FF9u \
		-DTEST_SOFTDEVICE_FWID=0x0123u $(INC) bootloader_mota_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

SOLAR_INTERNAL_FLAGS = -DOTA_DELTA_HOST_TEST -DMOTA_INTERNAL_BOOTLOADER_UPDATE \
	-DMOTA_RAM_ARENA_SIZE=65536 -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0071 \
	-DDEVICE_NAME='"SOLARINT_DFU"'
readback_solar_internal_test: readback_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
    $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c $(SRC)/crc32.h \
    $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) $(SOLAR_INTERNAL_FLAGS) $(INC) readback_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@
bootloader_mota_solar_internal_test: bootloader_mota_test.c $(SRC)/ota_delta.c \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c \
    $(SRC)/crc32.h $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) $(SOLAR_INTERNAL_FLAGS) -DTEST_GENERIC_INTERNAL=1 \
		-DTEST_HW_ID='"NRF_BL_239A0071_SOLARINT_DFU"' -DTEST_TARGET_ID=0xA980F844u \
		$(INC) bootloader_mota_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_image_recovery_test: override CFLAGS += -DRECOVERY_ALLOW_ALL_BOARDS=1
bootloader_image_test bootloader_image_recovery_test: bootloader_image_test.c $(SRC)/usb/uf2/bootloader_image.c \
                       $(SRC)/usb/uf2/bootloader_image.h
	$(CC) $(CFLAGS) -I $(SRC) bootloader_image_test.c $(SRC)/usb/uf2/bootloader_image.c -o $@

sd_apply_test: sd_apply_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
               $(SRC)/ota_delta.h $(SRC)/ota_layout.h $(SRC)/ota_sd_auth.h $(SRC)/ota_sd_spi.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_SD_CARD $(INC) sd_apply_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c -o $@

TOWER_DUAL_FLAGS = -DOTA_DELTA_HOST_TEST -DMOTA_SD_CARD -DMOTA_SD_DUAL_STORE \
	-DMOTA_SD_BOOTLOADER_UPDATE -DMOTA_INTERNAL_BOOTLOADER_UPDATE -DMOTA_RAM_ARENA_SIZE=65536 \
	-DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0071 -DDEVICE_NAME='"TOWER_V2_OTA"'
tower_dual_sd_test: TOWER_TEST_SRC=sd_apply_test.c
tower_dual_internal_test: TOWER_TEST_SRC=readback_test.c
tower_dual_boot_sd_test tower_dual_boot_internal_test: TOWER_TEST_SRC=bootloader_mota_test.c
tower_dual_boot_internal_test: override CFLAGS += -DTEST_DUAL_INTERNAL=1
tower_dual_sd_test tower_dual_internal_test tower_dual_boot_sd_test tower_dual_boot_internal_test: \
    sd_apply_test.c readback_test.c bootloader_mota_test.c $(wildcard $(SRC)/ota*.h) \
    $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c
	$(CC) $(CFLAGS) $(TOWER_DUAL_FLAGS) $(INC) $(TOWER_TEST_SRC) \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

.PHONY: check-tower-dual
check-tower-dual: tower_dual_sd_test tower_dual_internal_test tower_dual_boot_sd_test tower_dual_boot_internal_test
	./tower_dual_sd_test
	./tower_dual_internal_test
	./tower_dual_boot_sd_test
	./tower_dual_boot_internal_test

qspi_apply_test: sd_apply_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
                 $(SRC)/ota_delta.h $(SRC)/ota_layout.h $(SRC)/ota_qspi.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_QSPI_FLASH $(INC) sd_apply_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c -o $@

rak_auto_apply_4631_test rak_auto_hybrid_4631_test: RAK_AUTO_BOARD=4631
rak_auto_apply_3401_test rak_auto_hybrid_3401_test: RAK_AUTO_BOARD=3401
rak_auto_apply_4631_test rak_auto_apply_3401_test: sd_apply_test.c $(SRC)/ota_delta.c \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/ota_qspi.h $(SRC)/ota_hybrid_handoff.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_QSPI_FLASH -DMOTA_RAK_AUTO_STORE \
		-DMOTA_RAK_AUTO_RAK$(RAK_AUTO_BOARD) -DMOTA_RAM_ARENA_SIZE=65536 \
		-DMOTA_INTERNAL_BOOTLOADER_UPDATE -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 \
		-DDEVICE_NAME='"$(RAK_AUTO_BOARD)_DFU"' $(INC) \
		sd_apply_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

rak_auto_hybrid_4631_test rak_auto_hybrid_3401_test: readback_test.c $(SRC)/ota_delta.c \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/ota_qspi.h $(SRC)/ota_hybrid_handoff.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_QSPI_FLASH -DMOTA_RAK_AUTO_STORE \
		-DMOTA_RAK_AUTO_RAK$(RAK_AUTO_BOARD) -DMOTA_RAM_ARENA_SIZE=65536 \
		-DMOTA_INTERNAL_BOOTLOADER_UPDATE -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 \
		-DDEVICE_NAME='"$(RAK_AUTO_BOARD)_DFU"' $(INC) \
		readback_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_recovery_test: override CFLAGS += -DRECOVERY_ALLOW_ALL_BOARDS=1
bootloader_mota_test bootloader_mota_recovery_test bootloader_mota_raw_qspi_test: bootloader_mota_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
                      $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c \
                      $(SRC)/usb/uf2/bootloader_image.h $(SRC)/ota_bl_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_QSPI_FLASH -DMOTA_QSPI_BOOTLOADER_UPDATE \
		-DMOTA_QSPI_XIAO_IDENTITY=1 -DUSB_DESC_VID=0x2886 -DUSB_DESC_UF2_PID=0x0044 -DDEVICE_NAME='"XIAO_DFU"' $(INC) \
		bootloader_mota_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_internal_test: bootloader_mota_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
                               $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c \
                               $(SRC)/usb/uf2/bootloader_image.h $(SRC)/ota_bl_info.h $(SRC)/ota_layout.h \
                               $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_INTERNAL_BOOTLOADER_UPDATE \
		-DMOTA_RAM_ARENA_SIZE=65536 \
		-DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 -DDEVICE_NAME='"3401_DFU"' $(INC) \
		bootloader_mota_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_rak_auto_3401_test: RAK_AUTO_BOARD=3401
bootloader_mota_rak_auto_3401_test: RAK_AUTO_TARGET=0x23818A80u
bootloader_mota_rak_auto_4631_test bootloader_mota_raw_only_rak_test: RAK_AUTO_BOARD=4631
bootloader_mota_rak_auto_4631_test bootloader_mota_raw_only_rak_test: RAK_AUTO_TARGET=0x2D0DF000u
bootloader_mota_rak_auto_3401_test bootloader_mota_rak_auto_4631_test bootloader_mota_raw_only_rak_test: bootloader_mota_test.c \
    $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
    $(SRC)/usb/uf2/bootloader_image.c $(SRC)/ota_bl_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_INTERNAL_BOOTLOADER_UPDATE \
		-DMOTA_QSPI_FLASH -DMOTA_RAK_AUTO_STORE -DMOTA_RAK_AUTO_RAK$(RAK_AUTO_BOARD) \
		-DMOTA_RAM_ARENA_SIZE=65536 -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 \
		-DDEVICE_NAME='"$(RAK_AUTO_BOARD)_DFU"' \
		-DTEST_HW_ID='"NRF_BL_239A0029_$(RAK_AUTO_BOARD)_DFU"' \
		-DTEST_TARGET_ID=$(RAK_AUTO_TARGET) $(INC) bootloader_mota_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_rak_recovery_3401_test: RAK_AUTO_BOARD=3401
bootloader_mota_rak_recovery_3401_test: RAK_AUTO_TARGET=0xD04AB3ABu
bootloader_mota_rak_recovery_4631_test: RAK_AUTO_BOARD=4631
bootloader_mota_rak_recovery_4631_test: RAK_AUTO_TARGET=0xFEEAFD1Bu
bootloader_mota_rak_recovery_3401_test bootloader_mota_rak_recovery_4631_test: bootloader_mota_test.c \
    $(SRC)/ota_delta.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
    $(SRC)/usb/uf2/bootloader_image.c $(SRC)/ota_bl_info.h $(SRC)/ota_layout.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DRECOVERY_ALLOW_ALL_BOARDS=1 \
		-DMOTA_INTERNAL_BOOTLOADER_UPDATE \
		-DMOTA_QSPI_FLASH -DMOTA_RAK_AUTO_STORE -DMOTA_RAK_AUTO_RAK$(RAK_AUTO_BOARD) \
		-DMOTA_RAM_ARENA_SIZE=65536 -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 \
		-DDEVICE_NAME='"$(RAK_AUTO_BOARD)_AUTO_DFU"' \
		-DTEST_HW_ID='"NRF_BL_239A0029_$(RAK_AUTO_BOARD)_AUTO_DFU"' \
		-DTEST_TARGET_ID=$(RAK_AUTO_TARGET) $(INC) bootloader_mota_test.c \
		$(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_qspi_generic_test: override CFLAGS += -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0029 \
	-DDEVICE_NAME='"3401_W25Q16_DFU"' -DTEST_HW_ID='"NRF_BL_239A0029_3401_W25Q16_DFU"' -DTEST_TARGET_ID=0xFEF255E8u
bootloader_mota_qspi_generic_v7_test: override CFLAGS += -DUSB_DESC_VID=0x2886 -DUSB_DESC_UF2_PID=0x0044 \
	-DDEVICE_NAME='"SCAP_DFU"' -DTEST_HW_ID='"NRF_BL_28860044_SCAP_DFU"' -DTEST_TARGET_ID=0xD677B472u \
	-DMOTA_NRF52_APP_BASE=0x27000u -DTEST_SOFTDEVICE_FWID=0x0123u
bootloader_mota_techo_lite_test: override CFLAGS += -DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x00DA \
	-DDEVICE_NAME='"LTEL_DFU"' -DTEST_HW_ID='"NRF_BL_239A00DA_LTEL_DFU"' -DTEST_TARGET_ID=0xDFF3CD4Eu
bootloader_mota_qspi_generic_test bootloader_mota_qspi_generic_v7_test bootloader_mota_techo_lite_test: bootloader_mota_test.c $(SRC)/ota_delta.c \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DTEST_GENERIC_QSPI -DMOTA_QSPI_FLASH -DMOTA_QSPI_BOOTLOADER_UPDATE $(INC) \
		bootloader_mota_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o $@

bootloader_mota_sd_test bootloader_mota_raw_sd_test: bootloader_mota_test.c $(SRC)/ota_delta.c $(SRC)/detools/detools.c \
                         $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c \
                         $(SRC)/usb/uf2/bootloader_image.h $(SRC)/ota_bl_info.h $(SRC)/ota_layout.h \
                         $(SRC)/ota_sd_auth.h $(SRC)/ota_sd_boot_token.h $(SRC)/ota_sd_spi.h
	$(CC) $(CFLAGS) -DOTA_DELTA_HOST_TEST -DMOTA_SD_CARD -DMOTA_SD_BOOTLOADER_UPDATE \
		-DUSB_DESC_VID=0x239A -DUSB_DESC_UF2_PID=0x0071 -DDEVICE_NAME='"TOWER_V2_OTA"' $(INC) \
		bootloader_mota_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

softdevice_fwid_test: softdevice_fwid_test.c $(SRC)/ota_softdevice_fwid.h
	$(CC) $(CFLAGS) -I $(SRC) softdevice_fwid_test.c -o $@

dfu_init_bounds_test: dfu_init_bounds_test.c $(SRC)/dfu_init.c ../lib/sdk/components/libraries/crc16/crc16.c
	$(CC) $(CFLAGS) $(DFU_INIT_HOST_WARNINGS) $(DFU_INIT_FLAGS) $(DFU_INIT_INC) \
		-DSDK_COMMON_H__ '-DNRF_MODULE_ENABLED(module)=1' $^ -o $@

dfu_init_s113_test: dfu_init_s113_test.c $(SRC)/dfu_init.c ../lib/sdk/components/libraries/crc16/crc16.c
	$(CC) $(CFLAGS) $(DFU_INIT_HOST_WARNINGS) $(DFU_INIT_FLAGS) $(DFU_INIT_INC) \
		-DSDK_COMMON_H__ '-DNRF_MODULE_ENABLED(module)=1' $< $(lastword $^) -o $@

dfu_init_signed_bounds_test: dfu_init_bounds_test.c dfu_init_signed_under_test.c \
                             $(SRC)/dfu_init.c $(SRC)/sha256.c
	$(CC) $(CFLAGS) $(DFU_INIT_HOST_WARNINGS) -DSIGNED_FW $(DFU_INIT_FLAGS) $(DFU_INIT_INC) \
		dfu_init_bounds_test.c dfu_init_signed_under_test.c $(SRC)/sha256.c -o $@

qspi_alignment_test: qspi_alignment_test.c $(SRC)/ota_qspi_alignment.h
	$(CC) $(CFLAGS) -I $(SRC) qspi_alignment_test.c -o $@

qspi_wake_test: qspi_wake_test.c $(SRC)/ota_qspi_wake.h $(SRC)/ota_qspi.c
	$(CC) $(CFLAGS) -I $(SRC) qspi_wake_test.c -o $@

usb_wait_test: usb_wait_test.c $(SRC)/usb/usb_wait.c $(SRC)/usb/usb_wait.h
	$(CC) $(CFLAGS) -DUSB_WAIT_HOST_TEST -I $(SRC)/usb usb_wait_test.c $(SRC)/usb/usb_wait.c -o $@

dfu_timeout_test: dfu_timeout_test.c $(SRC)/dfu_timeout.h
	$(CC) $(CFLAGS) -I $(SRC) dfu_timeout_test.c -o $@

uf2_write_state_test: uf2_write_state_test.c $(SRC)/usb/uf2/uf2_app_flash.h \
                      $(SRC)/usb/uf2/uf2_transfer_state.h
	$(CC) $(CFLAGS) -I $(SRC)/usb/uf2 uf2_write_state_test.c -o $@

uf2_volume_test: UF2_VOLUME_FLAGS = -DMOTA_QSPI_BOOTLOADER_UPDATE
uf2_volume_auto_test: UF2_VOLUME_FLAGS = -DMOTA_INTERNAL_BOOTLOADER_UPDATE -DMOTA_RAK_AUTO_STORE
uf2_volume_empty_test: UF2_VOLUME_FLAGS = -DDFU_COMPACT_UI
uf2_volume_signed_test: UF2_VOLUME_FLAGS = -DSIGNED_FW -DFORCE_UF2 -DDFU_COMPACT_UI
uf2_volume_signed_cdc_test: UF2_VOLUME_FLAGS = -DSIGNED_FW
UF2_VOLUME_TESTS = uf2_volume_test uf2_volume_auto_test uf2_volume_standard_test uf2_volume_empty_test uf2_volume_signed_test uf2_volume_signed_cdc_test
$(UF2_VOLUME_TESTS): uf2_volume_test.c $(SRC)/dfu_status.h $(SRC)/usb/tusb_config.h $(SRC)/usb/dfu_write_owner.h $(SRC)/usb/uf2/ghostfat.c $(wildcard uf2_stubs/*.h) \
                 $(wildcard $(SRC)/usb/uf2/*.h)
	$(CC) $(CFLAGS) -Wno-int-to-pointer-cast -DNRF52840_XXAA $(UF2_VOLUME_FLAGS) \
		-I uf2_stubs -I . -I $(SRC) -I $(SRC)/usb/uf2 uf2_volume_test.c -o $@

bootloader_settings_guard_test: bootloader_settings_guard_test.c \
                                $(SRC)/bootloader_settings_guard.c \
                                $(SRC)/bootloader_settings_guard.h
	$(CC) $(CFLAGS) -I $(SRC) \
		-I ../lib/sdk11/components/libraries/bootloader_dfu \
		-I ../lib/sdk/components/libraries/crc16 \
		bootloader_settings_guard_test.c $(SRC)/bootloader_settings_guard.c -o $@

dfu_image_policy_recovery_test: override CFLAGS += -DRECOVERY_ALLOW_ALL_BOARDS=1
dfu_image_policy_preapp_test: override CFLAGS += -DMOTA_PREAPP_PAGES=16
dfu_image_policy_gp37_test: override CFLAGS += -DMOTA_PREAPP_PAGES=37 -DMOTA_RESIDENT_BRIDGE=1
dfu_image_policy_preapp_test dfu_image_policy_gp37_test: override CFLAGS += -DMOTA_APP_BASE=0x26000 \
    -DMOTA_RAM_ARENA_SIZE=65536 -DMOTA_INTERNAL_BOOTLOADER_UPDATE
dfu_image_policy_test dfu_image_policy_recovery_test dfu_image_policy_preapp_test dfu_image_policy_gp37_test: dfu_image_policy_test.c $(SRC)/dfu_image_policy.c \
                       $(SRC)/dfu_image_policy.h $(SRC)/usb/uf2/bootloader_image.c
	$(CC) $(CFLAGS) $(DFU_INIT_HOST_WARNINGS) $(DFU_INIT_FLAGS) \
		-DDFU_IMAGE_POLICY_HOST_TEST -DMOTA_SOFTDEVICE_FAMILY=140 \
		-DDEVICE_NAME='"T096_DFU"' $(DFU_INIT_INC) \
		-I $(SRC)/boards -I $(SRC)/boards/heltec_t096 \
		dfu_image_policy_test.c $(SRC)/dfu_image_policy.c \
		$(SRC)/usb/uf2/bootloader_image.c -o $@

dfu_entry_test: dfu_entry_test.c $(SRC)/dfu_entry.h
	$(CC) $(CFLAGS) -I $(SRC) dfu_entry_test.c -o $@

peer_data_layout_test: peer_data_layout_test.c $(SRC)/dfu_ble_peer_data_layout.h \
                       ../lib/sdk11/components/libraries/bootloader_dfu/dfu_ble_svc.h
	$(CC) $(CFLAGS) -DSVCALL_AS_NORMAL_FUNCTION -DNRF52840_XXAA -DS140 $(PEER_DATA_INC) $(S140_V6_INC) peer_data_layout_test.c -o $@

peer_data_layout_nrf52_test: peer_data_layout_test.c $(SRC)/dfu_ble_peer_data_layout.h \
                             ../lib/sdk11/components/libraries/bootloader_dfu/dfu_ble_svc.h
	$(CC) $(CFLAGS) -DSVCALL_AS_NORMAL_FUNCTION -DNRF52 -DNRF52832_XXAA -DS132 $(PEER_DATA_INC) $(S132_V6_INC) peer_data_layout_test.c -o $@

peer_data_layout_nrf52833_test: peer_data_layout_test.c $(SRC)/dfu_ble_peer_data_layout.h \
                                ../lib/sdk11/components/libraries/bootloader_dfu/dfu_ble_svc.h
	$(CC) $(CFLAGS) -DSVCALL_AS_NORMAL_FUNCTION -DNRF52833_XXAA -DS140 $(PEER_DATA_INC) $(S140_V7_INC) peer_data_layout_test.c -o $@

pstorage_busy_test: pstorage_busy_test.c $(PSTORAGE_SRC) $(SRC)/dfu_power.h $(SRC)/dfu_status.h $(wildcard pstorage_stubs/*.h)
	$(CC) $(CFLAGS) -Wno-int-to-pointer-cast -DNRF52_SERIES -DNRF52840_XXAA $(PSTORAGE_INC) \
		pstorage_busy_test.c $(PSTORAGE_SRC) -o $@

ota_rollback_record_test: ota_rollback_record_test.c $(SRC)/ota_rollback_record.h
	$(CC) $(CFLAGS) $(INC) $< -o $@

t114_display_probe_test: DISPLAY_PROBE_BOARD = heltec_t114
techo_lite_display_probe_test: DISPLAY_PROBE_BOARD = lilygo_techo_lite
rc52_display_probe_test: DISPLAY_PROBE_BOARD = heltec_rc52
rc52_display_probe_test: CFLAGS += -DOTAFIX_RC52_QUALIFICATION_ONLY=1
DISPLAY_PROBE_TESTS = t114_display_probe_test techo_lite_display_probe_test rc52_display_probe_test
$(DISPLAY_PROBE_TESTS): display_probe_test.c $(SRC)/boards/display_probe.h \
  $(SRC)/boards/heltec_t114/board.h $(SRC)/boards/lilygo_techo_lite/board.h $(SRC)/boards/heltec_rc52/board.h
	$(CC) $(CFLAGS) $(INC) -I $(SRC)/boards/$(DISPLAY_PROBE_BOARD) -DOTAFIX_PACKED_CODE=1 $< -o $@

rak_oled_test: rak_oled_test.c $(SRC)/dfu_status.h $(SRC)/boards/rak_oled.c $(SRC)/boards/oled_twim.h \
  $(SRC)/boards/wisblock_oled.h $(SRC)/boards/wiscore_rak3401_auto/board.h \
  $(SRC)/boards/wiscore_rak3401/board.h $(SRC)/dfu_wait_labels.h
	$(CC) $(CFLAGS) $(INC) -I ../lib/nrfx/hal -I $(SRC)/boards/wiscore_rak3401_auto -DOTAFIX_PACKED_CODE=1 $< -o $@

muzi_superio_test: muzi_superio_test.c $(SRC)/boards/muzi_base/superio_oled.c \
  $(SRC)/boards/muzi_base/board.h $(SRC)/dfu_wait_labels.h
	$(CC) $(CFLAGS) $(INC) -I $(SRC)/boards $< -o $@

check: ota_rollback_record_test rak_oled_test muzi_superio_test dfu_init_s113_test
check: $(DISPLAY_PROBE_TESTS)
check: apply_sim readback_test readback_test_v7 readback_internal_test readback_preapp_test bootloader_image_test sd_apply_test qspi_apply_test bootloader_mota_test bootloader_mota_internal_test bootloader_mota_sd_test softdevice_fwid_test dfu_init_bounds_test dfu_init_signed_bounds_test qspi_alignment_test qspi_wake_test usb_wait_test dfu_timeout_test uf2_write_state_test bootloader_settings_guard_test dfu_image_policy_test dfu_entry_test peer_data_layout_test peer_data_layout_nrf52_test peer_data_layout_nrf52833_test pstorage_busy_test
	./ota_rollback_record_test
	./rak_oled_test
	./muzi_superio_test
	./t114_display_probe_test
	./techo_lite_display_probe_test
	./rc52_display_probe_test
	python3 version_derivation_test.py
	python3 startup_vector_test.py
	python3 bootloader_write_policy_test.py
	python3 dfu_session_start_test.py
	python3 dfu_utility_test.py
	python3 ble_recovery_test.py
	python3 legacy_ble_recovery_test.py
	python3 dfu_hardfault_test.py
	python3 build_profile_test.py
	python3 docker_build_test.py
	python3 build_all_test.py
	python3 manifest_patcher_test.py
	python3 resident_bridge_test.py
	python3 resident_bridge_test.py --pages 37
	python3 resident_bridge_test.py --pages 37 --zephyr
	python3 resident_bridge_test.py --pages 37 --zephyr --field --board rak3401
	python3 resident_bridge_test.py --pages 37 --zephyr --field --board rak3401 --unsigned-s140-fixture
	python3 resident_bridge_test.py --pages 37 --zephyr --field --board t096
	python3 resident_bridge_test.py --pages 37 --zephyr --field --board gat562_30s
	python3 resident_bridge_test.py --pages 37 --zephyr --field --board tower_v2
	python3 gp37_field_dfu_test.py
	python3 upkr_delta_test.py
	python3 zdfu_transition_test.py
	python3 cf2_guard_test.py
	python3 peer_data_linker_test.py
	python3 bootloader_handoff_test.py
	python3 softdevice_activation_test.py
	python3 t1000_button_entry_test.py
	python3 ble_advertising_test.py
	python3 ble_dis_layout_test.py
	python3 ble_gatt_cache_test.py
	python3 ble_connection_policy_test.py
	python3 serial_dfu_erase_test.py
	python3 sd_spi_guard_test.py
	python3 rak_sd_store_test.py
	python3 rak_sd_binary_admission_test.py
	python3 compiler_policy_test.py
	python3 rak_spi_driver_test.py
	python3 ble_dfu_shared_test.py
	python3 tinflate_test.py
	python3 shared_helpers_test.py
	python3 lfclk_source_test.py
	python3 svc_ipa_guard_test.py
	python3 legacy_dfu_bounds_test.py
	python3 dfu_flash_limits_test.py
	python3 hci_dfu_wire_test.py
	python3 serial_dfu_exit_test.py
	python3 secure_dfu_test.py
	python3 secure_dfu_ble_test.py
	python3 dual_ble_dfu_test.py
	python3 secure_dfu_uploader_test.py
	python3 rak4631_battery_dfu_test.py
	python3 pack_boot_code_test.py
	python3 secure_dfu_target_test.py
	python3 signed_secure_dfu_test.py
	python3 legacy_ble_dfu_host_test.py
	python3 signed_legacy_package_test.py
	python3 usb_descriptor_test.py
	python3 usb_scsi_dispatch_test.py
	python3 screen_render_test.py
	python3 usb_task_budget_test.py
	python3 ../lib/tinyusb/test/otafix/nrf5x_power_test.py
	python3 ../lib/tinyusb/test/otafix/breakpoint_header_test.py
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --quiet-mode 0
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --quiet-mode 0
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-clear-active
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-clear-active
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-abort-stale
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-abort-stale
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-stall-dma
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-stall-dma
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-abort-sibling
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-abort-sibling
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-abort-epoch
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-abort-epoch
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --quiet-mode 1
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --quiet-mode 1
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-quiet-status
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-quiet-status
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-quiet-stall
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-quiet-stall
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --negative-quiet-masked
	python3 ../lib/tinyusb/test/otafix/nrf5x_dma_test.py --iso 0 --negative-quiet-masked
	python3 ../lib/tinyusb/test/otafix/ep0_setup_test.py
	python3 ../lib/tinyusb/test/otafix/clear_halt_test.py
	python3 ../lib/tinyusb/test/otafix/msc_status_test.py
	python3 ../lib/tinyusb/test/otafix/msc_drain_test.py --negative-old --negative-reset-guard
	python3 uf2_243_differential_test.py
	python3 uf2_handoff_test.py
	python3 manual_uf2_integrity_test.py
	python3 uf2_eject_test.py
	python3 uf2_drive_hil_test.py
	python3 uf2conv_discovery_test.py
	python3 test_otafix_mota_update.py
	python3 ../tools/test_otafix_mota_update.py
	python3 bootloader_mota_release_test.py
	python3 bootloader_download_manifest_test.py
	python3 board_coverage_test.py
	python3 pending_board_profiles_test.py
	python3 package_release_dfu_test.py
	python3 recovery_release_test.py
	python3 recovery_release_provenance_test.py
	python3 recovery_workflow_test.py
	python3 ../tools/check_internal_bootloader_targets.py
	python3 internal_bootloader_targets_test.py
	python3 ../tools/check_board_coverage.py
	@echo
	./apply_sim vectors/base.img vectors/delta.mota vectors/new.img
	@echo
	./readback_test
	@echo
	./readback_test_v7
	@echo
	./readback_internal_test
	./readback_preapp_test
	./readback_qspi_internal_test
	./readback_x1_internal_v7_test
	./readback_solar_internal_test
	@echo
	./bootloader_image_test
	./bootloader_image_recovery_test
	@echo
	./sd_apply_test
	@echo
	./qspi_apply_test
	./rak_auto_apply_4631_test
	./rak_auto_apply_3401_test
	./rak_auto_hybrid_4631_test
	./rak_auto_hybrid_3401_test
	@echo
	./bootloader_mota_test
	./bootloader_mota_recovery_test
	@echo
	./bootloader_mota_internal_test
	./bootloader_mota_x1_internal_v7_test
	./bootloader_mota_solar_internal_test
	./bootloader_mota_rak_auto_3401_test
	./bootloader_mota_rak_auto_4631_test
	./bootloader_mota_rak_recovery_3401_test
	./bootloader_mota_rak_recovery_4631_test
	@echo
	./bootloader_mota_sd_test
	./bootloader_mota_qspi_generic_test
	./bootloader_mota_qspi_generic_v7_test
	./bootloader_mota_techo_lite_test
	@echo
	./softdevice_fwid_test
	@echo
	./dfu_init_bounds_test
	./dfu_init_s113_test
	./dfu_init_signed_bounds_test
	@echo
	./qspi_alignment_test
	@echo
	./qspi_wake_test
	@echo
	./usb_wait_test
	@echo
	./dfu_timeout_test
	@echo
	./uf2_write_state_test
	./uf2_volume_test
	./uf2_volume_auto_test
	./uf2_volume_standard_test
	./uf2_volume_empty_test
	./uf2_volume_signed_test
	./uf2_volume_signed_cdc_test
	@echo
	./bootloader_settings_guard_test
	@echo
	./dfu_image_policy_test
	./dfu_image_policy_recovery_test
	./dfu_image_policy_preapp_test
	./dfu_image_policy_gp37_test
	@echo
	./dfu_entry_test
	@echo
	./peer_data_layout_test
	./peer_data_layout_nrf52_test
	./peer_data_layout_nrf52833_test
	@echo
	./pstorage_busy_test

sanitize:
	$(MAKE) clean
	$(MAKE) CFLAGS="$(SANITIZER_CFLAGS)" check

clean:
	rm -f dfu_init_s113_test
	rm -f tracker_t1000_slot_test tracker_x1_slot_test
	rm -f bootloader_mota_raw_x1_test bootloader_mota_raw_qspi_test bootloader_mota_raw_sd_test bootloader_mota_raw_only_rak_test
	rm -f readback_qspi_internal_test
	rm -f ota_rollback_record_test rak_oled_test muzi_superio_test
	rm -f readback_x1_internal_v7_test bootloader_mota_x1_internal_v7_test
	rm -f readback_solar_internal_test bootloader_mota_solar_internal_test
	rm -f tower_dual_sd_test tower_dual_internal_test tower_dual_boot_sd_test tower_dual_boot_internal_test
	rm -f bootloader_mota_rak_auto_3401_test bootloader_mota_rak_auto_4631_test
	rm -f bootloader_mota_rak_recovery_3401_test bootloader_mota_rak_recovery_4631_test
	rm -f rak_auto_apply_4631_test rak_auto_apply_3401_test rak_auto_hybrid_4631_test rak_auto_hybrid_3401_test
	rm -f $(UF2_VOLUME_TESTS)
	rm -f bootloader_mota_techo_lite_test
	rm -f bootloader_mota_qspi_generic_test bootloader_mota_qspi_generic_v7_test
	rm -f bootloader_image_recovery_test dfu_image_policy_recovery_test dfu_image_policy_preapp_test dfu_image_policy_gp37_test bootloader_mota_recovery_test
	rm -f apply_sim readback_test readback_test_v7 readback_internal_test readback_preapp_test bootloader_image_test sd_apply_test qspi_apply_test bootloader_mota_test bootloader_mota_internal_test bootloader_mota_sd_test softdevice_fwid_test dfu_init_bounds_test dfu_init_signed_bounds_test qspi_alignment_test qspi_wake_test usb_wait_test dfu_timeout_test uf2_write_state_test bootloader_settings_guard_test dfu_image_policy_test dfu_entry_test peer_data_layout_test peer_data_layout_nrf52_test peer_data_layout_nrf52833_test pstorage_busy_test

.PHONY: check sanitize clean check-prepared-bootloader

check-prepared-bootloader: bootloader_mota_raw_x1_test bootloader_mota_raw_qspi_test \
  bootloader_mota_raw_sd_test bootloader_mota_raw_only_rak_test
	@set -e; for test in $^; do ./$$test; done

# These executables include the retained handoff headers and/or image validator.
# Rebuild them when the shared CRC implementation changes, not only its callers.
apply_sim readback_test readback_test_v7 readback_internal_test readback_qspi_internal_test \
rak_auto_apply_4631_test rak_auto_apply_3401_test rak_auto_hybrid_4631_test rak_auto_hybrid_3401_test \
bootloader_image_test bootloader_image_recovery_test sd_apply_test qspi_apply_test \
bootloader_mota_test bootloader_mota_internal_test bootloader_mota_sd_test \
bootloader_mota_qspi_generic_test bootloader_mota_qspi_generic_v7_test bootloader_mota_techo_lite_test \
bootloader_mota_recovery_test dfu_image_policy_test dfu_image_policy_recovery_test dfu_image_policy_preapp_test dfu_image_policy_gp37_test: $(SRC)/crc32.h
dfu_image_policy_preapp_test dfu_image_policy_gp37_test: $(SRC)/ota_preapp.h ../lib/sdk11/components/libraries/bootloader_dfu/dfu_types.h

bootloader_mota_rak_auto_3401_test bootloader_mota_rak_auto_4631_test \
bootloader_mota_rak_recovery_3401_test bootloader_mota_rak_recovery_4631_test: \
    $(SRC)/crc32.h $(SRC)/ota_hybrid_handoff.h $(SRC)/ota_ram_info.h \
    $(SRC)/usb/uf2/bootloader_image.h
rak_auto_apply_4631_test rak_auto_apply_3401_test rak_auto_hybrid_4631_test rak_auto_hybrid_3401_test: \
    $(SRC)/usb/uf2/bootloader_image.c $(SRC)/usb/uf2/bootloader_image.h

check: bootloader_image_recovery_test dfu_image_policy_recovery_test dfu_image_policy_preapp_test dfu_image_policy_gp37_test bootloader_mota_recovery_test
check: bootloader_mota_qspi_generic_test bootloader_mota_qspi_generic_v7_test bootloader_mota_techo_lite_test
check: bootloader_mota_rak_auto_3401_test bootloader_mota_rak_auto_4631_test
check: bootloader_mota_rak_recovery_3401_test bootloader_mota_rak_recovery_4631_test
check: $(UF2_VOLUME_TESTS)
check: check-tower-dual
check: check-prepared-bootloader
check: rak_auto_apply_4631_test rak_auto_apply_3401_test rak_auto_hybrid_4631_test rak_auto_hybrid_3401_test
check: readback_x1_internal_v7_test bootloader_mota_x1_internal_v7_test
check: readback_solar_internal_test bootloader_mota_solar_internal_test
check: readback_qspi_internal_test

tracker_t1000_slot_test: TRACKER_MEDIA=0x55
tracker_x1_slot_test: TRACKER_MEDIA=0x56
tracker_t1000_slot_test tracker_x1_slot_test: TRACKER_CODEC=-DMOTA_TRACKER_DEFLATE_HOST_TEST -I../lib/tinf ../lib/tinf/tinflate.c
tracker_t1000_slot_test tracker_x1_slot_test: ../lib/tinf/tinflate.c
tracker_t1000_slot_test tracker_x1_slot_test: tracker_slot_test.c $(SRC)/ota_delta.c $(wildcard $(SRC)/ota*.h) \
    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c
	$(CC) $(CFLAGS) -DMOTA_TRACKER_SLOT=$(TRACKER_MEDIA) -DOTA_DELTA_HOST_TEST -DMOTA_ROLLBACK_HOST_TEST \
	  -DMOTA_NRF52_APP_BASE=0x27000 -DMOTA_RAM_ARENA_SIZE=65536 -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1 $(INC) tracker_slot_test.c $(SRC)/detools/detools.c $(SRC)/sha256.c \
	  $(SRC)/usb/uf2/bootloader_image.c $(TRACKER_CODEC) -o $@

.PHONY: check-tracker-slots
check-tracker-slots: tracker_t1000_slot_test tracker_x1_slot_test
	python3 -B slot_catalog_test.py
	./tracker_t1000_slot_test
	./tracker_x1_slot_test
check: check-tracker-slots

.PHONY: check-whole-banks
check: check-whole-banks
check-whole-banks:
	@set -e; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for medium in SD_CARD QSPI_FLASH; do \
	  $(CC) $(CFLAGS) $(INC) -DOTA_DELTA_HOST_TEST -DWB_HOST -DWB_MOTA_TEST \
	    -DMOTA_ROLLBACK_HOST_TEST -DMOTA_$$medium whole_bank_mota_test.c \
	    $(SRC)/detools/detools.c $(SRC)/sha256.c $(SRC)/usb/uf2/bootloader_image.c -o "$$tmp/combo"; \
	  "$$tmp/combo"; \
	done; \
	$(CC) $(CFLAGS) $(INC) whole_bank_test.c $(SRC)/sha256.c -o "$$tmp/power"; \
	"$$tmp/power"
