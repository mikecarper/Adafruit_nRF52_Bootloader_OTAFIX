#------------------------------------------------------------------------------
# CONFIGURE
# - SDK_PATH     : path to SDK directory
#
# - SD_NAME            : e.g s132, s140
# - SD_VERSION         : SoftDevice version e.g 6.0.0
# - SD_HEX             : to bootloader hex binary
# - SIGNED_FW          : if bootloader will ONLY accept signed firmware
# - SIGNED_FW_QX/QY    : trusted P-256 public coordinates. Set both to verify signed
#                        packages alongside unsigned ones, or require signatures with SIGNED_FW=1.
# - SIGNED_FW_KEY      : PEM private key used to sign generated Legacy DFU ZIPs
# - DUAL_BLE_DFU       : enable Secure and Legacy BLE DFU on single-bank nRF52840 targets (default 1)
# - DUALBANK_FW        : If bootloader will implement a dual bank feature to allow autorecover from failed
# - FORCE_UF2          : if SIGNED_FW is 1, will force to include UF2 support (UNSECURE, UF2 does NOT validate signature!)
# - DEFAULT_TO_OTA_DFU : if entering DFU, by default enter OTA DFU instead of Serial DFU
# - RECOVERY_ALLOW_ALL_BOARDS : historical R_ recovery packaging and wire identity profile
# - DFU_USB_ENUMERATION_TIMEOUT_MS : no-valid-image USB grace period while VBUS is present
#------------------------------------------------------------------------------

PYTHON = python
DFU_USB_ENUMERATION_TIMEOUT_MS ?= 30000

# local customization
-include Makefile.user

RECOVERY_ALLOW_ALL_BOARDS ?= 0
DUAL_BLE_DFU ?= 1
ifneq ($(RECOVERY_ALLOW_ALL_BOARDS),0)
  ifneq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
    $(error RECOVERY_ALLOW_ALL_BOARDS must be 0 or 1)
  endif
endif
ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
  RECOVERY_VERSION_ARG := --recovery-allow-all-boards
  $(warning R_ recovery profile: manual bootloader replacement retains basic compatibility checks)
endif

# The dual-mode GP37 profile keeps the installed S140 and the normal
# application ABI. Other split profiles remain debugger-only experiments.
GP37_ID_wiscore_rak3401 := 0x5A340110
GP37_ID_wiscore_rak3401_auto := 0x5A340110
GP37_ID_heltec_t096 := 0x5A009610
GP37_ID_gat562 := 0x5A056210
GP37_ID_heltec_mesh_tower_v2_sdcard := 0x5A000210
# MeshCore encodes the retained RAM layout only after checking both apps.
# Infer the paired field profile from that generated header, never the board
# alone. Legacy headers retain their explicit profile selection.
ifneq ($(strip $(MOTA_RESIDENT_CONFIG)),)
  ifneq ($(findstring MOTA_GP37_RETAIN_LOW_RAM 1,$(file <$(MOTA_RESIDENT_CONFIG))),)
    MOTA_PREAPP_PAGES ?= 37
    MOTA_GP37_FIELD ?= 1
  endif
endif
ifeq ($(MOTA_GP37_FIELD),1)
  ifneq ($(MOTA_PREAPP_PAGES),37)
    $(error MOTA_GP37_FIELD requires the 37-page resident profile)
  endif
  ifeq ($(filter heltec_t096 wiscore_rak3401_auto gat562 heltec_mesh_tower_v2_sdcard,$(BOARD)),)
    $(error Unsupported GP37 field migration profile: $(BOARD))
  endif
  CFLAGS += -DMOTA_GP37_FIELD=1
  ifneq ($(filter gat562 heltec_mesh_tower_v2_sdcard,$(BOARD)),)
    CFLAGS += -DMOTA_GP37_BUTTON_BLE=1
  endif
endif
ifneq ($(MOTA_PREAPP_PAGES),)
  ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
    $(error Split loader requires MOTA_BOOTLOADER_TEST_BUILD=1)
  endif
  ifneq ($(filter 24 37,$(MOTA_PREAPP_PAGES)),)
    ifeq ($(strip $(MOTA_RESIDENT_CONFIG)),)
      $(error MOTAGP$(MOTA_PREAPP_PAGES) requires MOTA_RESIDENT_CONFIG)
    endif
  else ifneq ($(MOTA_PREAPP_PAGES),16)
    $(error Split loader requires MOTA_PREAPP_PAGES=16, 24 or 37)
  endif
  ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
    $(error Split loader requires a test version)
  endif
  ifneq ($(MOTA_GP37_FIELD),1)
    ifeq ($(filter heltec_t096 wiscore_rak3401,$(BOARD)),)
      $(error Split loader supports only heltec_t096 and wiscore_rak3401)
    endif
  endif
  ifneq ($(filter 1,$(RECOVERY_ALLOW_ALL_BOARDS) $(SIGNED_FW) $(DUALBANK_FW) $(DEBUG) $(SECURE_DFU_TEST)),)
    $(error Split loader requires the dedicated single-bank lab profile)
  endif
  ifneq ($(filter-out all clean,$(MAKECMDGOALS)),)
    $(error Split loaders must use make all)
  endif
  override DUAL_BLE_DFU := 0
  CFLAGS += -DMOTA_PREAPP_PAGES=$(MOTA_PREAPP_PAGES)
endif

# Resident migration uses per-board, per-build pins generated offline.
# Neither this image nor the GP16-only build is a production SD update.
ifneq ($(MOTA_RESIDENT_CONFIG),)
  ifeq ($(filter 24 37,$(MOTA_PREAPP_PAGES)),)
    $(error MOTA_RESIDENT_CONFIG requires MOTA_PREAPP_PAGES=24 or 37)
  endif
  ifeq ($(wildcard $(MOTA_RESIDENT_CONFIG)),)
    $(error Resident pin header missing)
  endif
  RESIDENT_ID := $(shell $(PYTHON) -c "import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest()[:16])" "$(MOTA_RESIDENT_CONFIG)")
  ifeq ($(RESIDENT_ID),)
    $(error Cannot identify the resident pin header)
  endif
  CFLAGS += -DMOTA_RESIDENT_BRIDGE=1 -include $(abspath $(MOTA_RESIDENT_CONFIG))
  ifeq ($(MOTA_PREAPP_PAGES),37)
    CFLAGS += -DMOTA_RESIDENT_BUILD_BOARD=$(GP37_ID_$(BOARD))
  else
    CFLAGS += -DMOTA_RESIDENT_BUILD_BOARD=$(if $(filter wiscore_rak3401,$(BOARD)),0x5A340100,0x5A009600)
  endif
endif

# Select the board before loading board-specific configuration.
BOARD_LIST := $(sort $(notdir $(patsubst %/,%,$(dir $(wildcard src/boards/*/board.mk)))))

ifeq ($(BOARD),)
  $(info You must provide a BOARD parameter with 'BOARD=')
  $(info Supported boards are:)
  $(foreach b,$(BOARD_LIST),$(info - $(b)))
  $(error BOARD not defined)
else ifeq ($(filter $(BOARD),$(BOARD_LIST)),)
  $(info Unknown board '$(BOARD)'. Supported boards are:)
  $(foreach b,$(BOARD_LIST),$(info - $(b)))
  $(error Invalid BOARD specified)
endif

# Board specific
-include src/boards/$(BOARD)/board.mk
ifeq ($(filter 1,$(SIGNED_FW) $(RECOVERY_ALLOW_ALL_BOARDS)),)
  ifeq ($(BOARD),t1000_e)
    CFLAGS += -DMOTA_TRACKER_SLOT=0x55
  else ifeq ($(BOARD),meshtracker_x1)
    CFLAGS += -DMOTA_TRACKER_SLOT=0x56
  endif
endif

# Match the early CMake exception: SD+NOR+internal is not a generic flag mix.
# Presence, including =0, matters because the C guards use defined(...).
mota_feature_flag = $(filter -D$(1) -D$(1)=%,$(CFLAGS))
ifneq ($(call mota_feature_flag,MOTA_RAK_SD_STORE),)
  ifneq ($(BOARD),wiscore_rak4631_auto)
    $(error RAK SD storage requires the exact combined RAK4631 adaptive profile)
  endif
  ifneq ($(MCU_SUB_VARIANT),nrf52840)
    $(error RAK SD storage requires the nRF52840 RAK4631 profile)
  endif
  $(foreach feature,MOTA_RAK_AUTO_STORE MOTA_QSPI_FLASH MOTA_SD_CARD MOTA_INTERNAL_BOOTLOADER_UPDATE,$(if $(call mota_feature_flag,$(feature)),,$(error RAK SD storage requires $(feature))))
  ifneq ($(call mota_feature_flag,MOTA_SD_BOOTLOADER_UPDATE)$(call mota_feature_flag,MOTA_QSPI_BOOTLOADER_UPDATE),)
    $(error Combined RAK SD application storage keeps bootloader self-update internal-only)
  endif
  ifneq ($(call mota_feature_flag,MOTA_SD_DUAL_STORE),)
    $(error RAK SD storage must not enable the MeshTower dual-store profile)
  endif
  ifeq ($(filter 65536 0x10000 0X10000,$(MOTA_RAM_ARENA_SIZE)),)
    $(error RAK SD storage requires the retained 65536-byte mOTA RAM arena)
  endif
endif
ifneq ($(call mota_feature_flag,MOTA_SD_CARD),)
  ifneq ($(call mota_feature_flag,MOTA_QSPI_FLASH),)
    ifeq ($(call mota_feature_flag,MOTA_RAK_SD_STORE),)
      $(error Combined SD/QSPI storage is qualified only for the RAK4631 adaptive profile)
    endif
  endif
endif

# Internal-update profiles (including adaptive RAK and combined Tower) reserve
# the fixed 64 KiB arena; external-only profiles retain historical full RAM.
ifneq ($(findstring -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1,$(CFLAGS)),)
MOTA_RAM_ARENA_SIZE ?= 65536
else
MOTA_RAM_ARENA_SIZE ?= 0
endif
ifneq ($(MOTA_RAM_ARENA_SIZE),0)
  ifneq ($(MCU_SUB_VARIANT),nrf52840)
    $(error MOTA_RAM_ARENA_SIZE requires an nRF52840 target)
  endif
  ifeq ($(findstring -DMOTA_INTERNAL_BOOTLOADER_UPDATE=1,$(CFLAGS))$(findstring -DMOTA_RAK_AUTO_STORE=1,$(CFLAGS)),)
    $(error MOTA_RAM_ARENA_SIZE requires the internal or RAK adaptive OTA profile)
  endif
  CFLAGS += -DMOTA_RAM_ARENA_SIZE=$(MOTA_RAM_ARENA_SIZE)
endif

SDK_PATH     = lib/sdk/components
ifeq ($(MOTA_APP_PREPARED_BOOTLOADER),1)
CFLAGS += -DMOTA_APP_PREPARED_BOOTLOADER=1
endif
ifeq ($(MOTA_APP_PREPARED_BOOTLOADER_ONLY),1)
CFLAGS += -DMOTA_APP_PREPARED_BOOTLOADER_ONLY=1
endif
SDK11_PATH   = lib/sdk11/components
TUSB_PATH    = lib/tinyusb/src
TCRYPT_PATH  = lib/tinycrypt/lib
NRFX_PATH    = lib/nrfx
SD_PATH      = lib/softdevice/$(SD_FILENAME)

# SD_VERSION can be overwritten by board.mk
ifndef SD_VERSION
	ifeq ($(MCU_SUB_VARIANT),nrf52833)
	SD_VERSION = 7.3.0
	else
	SD_VERSION = 6.1.1
	endif
endif

SD_FILENAME  = $(SD_NAME)_nrf52_$(SD_VERSION)
SD_HEX       = $(SD_PATH)/$(SD_FILENAME)_softdevice.hex

MBR_HEX			 = lib/softdevice/mbr/hex/mbr_nrf52_2.4.1_mbr.hex

# Detect the operating system
# The "OS" environment variable on Windows is always "Windows_NT"
# when running under a modern shell like cmd.exe or powershell
ifeq ($(OS),Windows_NT)
	NULL_DEVICE = NUL
else
	NULL_DEVICE = /dev/null
endif

# linker by MCU eg. nrf52840.ld
ifeq ($(DEBUG), 1)
  LD_FILE = linker/$(MCU_SUB_VARIANT)_debug.ld
else
  LD_FILE = linker/$(MCU_SUB_VARIANT).ld
endif

GIT_VERSION := $(shell git describe --dirty --always --tags)
MOTA_BOOTLOADER_VERSION := $(shell $(PYTHON) tools/derive_otafix_version.py "$(GIT_VERSION)" --hex $(RECOVERY_VERSION_ARG) $(if $(filter 1,$(DFU_KEY_TEMPLATE)),--signed-only) 2>$(NULL_DEVICE))
ifneq ($(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE),)
  ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
    $(error MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE requires MOTA_BOOTLOADER_TEST_BUILD=1)
  endif
  MOTA_BOOTLOADER_VERSION := $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)
  GIT_VERSION := $(GIT_VERSION)-test-version-$(MOTA_BOOTLOADER_VERSION)
endif
ifeq ($(MOTA_BOOTLOADER_VERSION),)
  $(error Cannot derive OTAFIX X.Y.Z[-preview.N] from GIT_VERSION='$(GIT_VERSION)')
endif
GIT_SUBMODULE_VERSIONS := $(shell git submodule status | cut -d" " -f3,4 | paste -s -d" " -)
GIT_VERSION_BASE := $(shell echo "$(GIT_VERSION)" | sed -E 's/-[0-9]+-g[0-9a-f]+(-dirty)?$$//')

# Keep full provenance in filenames, but bound on-device qualification/recovery text so
# dirty/test git descriptions do not crowd out code in the fixed 40 KiB region.
FIRMWARE_VERSION = $(GIT_VERSION)
FIRMWARE_VERSION_BASE = $(GIT_VERSION_BASE)
BLE_FIRMWARE_VERSION = $(FIRMWARE_VERSION) $(SD_NAME) $(SD_VERSION)
ifneq ($(call mota_feature_flag,MOTA_RAK_SD_STORE),)
  # Full packed major/minor/patch/channel, not a shortened Git tag. TEST_ and
  # recovery R_ below deliberately take precedence; filenames keep GIT_VERSION.
  FIRMWARE_VERSION = BL_$(MOTA_BOOTLOADER_VERSION)
  FIRMWARE_VERSION_BASE = $(FIRMWARE_VERSION)
endif
ifneq ($(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE),)
  FIRMWARE_VERSION = TEST_$(MOTA_BOOTLOADER_VERSION)
  FIRMWARE_VERSION_BASE = $(FIRMWARE_VERSION)
endif
ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
  FIRMWARE_VERSION = R_$(MOTA_BOOTLOADER_VERSION)
  FIRMWARE_VERSION_BASE = $(FIRMWARE_VERSION)
  BLE_FIRMWARE_VERSION = $(FIRMWARE_VERSION)
endif

# compiled file name
OUT_NAME = $(BOARD)_bootloader-$(GIT_VERSION)
ifneq ($(MOTA_PREAPP_PAGES),)
OUT_NAME := $(OUT_NAME)-preapp$(MOTA_PREAPP_PAGES)$(if $(filter 1,$(MOTA_GP37_FIELD)),-field)$(if $(RESIDENT_ID),-resident-$(RESIDENT_ID))
endif
ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
OUT_NAME = R_$(BOARD)_bootloader-$(patsubst R_%,%,$(GIT_VERSION))
endif

# merged file = compiled + sd
MERGED_FILE = $(OUT_NAME)_$(SD_NAME)_$(SD_VERSION)

UF2_FAMILY_ID_BOOTLOADER = 0xd663823c

#------------------------------------------------------------------------------
# Tool Configure
#------------------------------------------------------------------------------

# Default builds use the board-qualified release shared with CMake and CI.
# Effective CC/CROSS_COMPILE overrides remain available for qualification.
# Ordinary environment/file CC values are overwritten below, as before.
ARM_GCC_PREFERRED := $(shell $(PYTHON) tools/compiler_policy.py --board "$(BOARD)")
ARM_GCC_EFFECTIVE_CC_OVERRIDE :=
ifeq ($(origin CC),command line)
  ARM_GCC_EFFECTIVE_CC_OVERRIDE := 1
endif
ifeq ($(origin CC),override)
  ARM_GCC_EFFECTIVE_CC_OVERRIDE := 1
endif
ifeq ($(origin CC),environment override)
  ARM_GCC_EFFECTIVE_CC_OVERRIDE := 1
endif
ifeq ($(origin CROSS_COMPILE),undefined)
  ifneq ($(ARM_GCC_EFFECTIVE_CC_OVERRIDE),1)
    CROSS_COMPILE := $(shell $(PYTHON) tools/compiler_policy.py --board "$(BOARD)" --field prefix)
    ifeq ($(CROSS_COMPILE),)
      $(error Board-qualified Arm GNU $(ARM_GCC_PREFERRED) is unavailable; see compiler selection hint above)
    endif
  endif
endif

# Toolchain commands
CROSS_COMPILE ?= arm-none-eabi-
CC      = "$(CROSS_COMPILE)gcc"
AS      = "$(CROSS_COMPILE)as"
OBJCOPY = "$(CROSS_COMPILE)objcopy"
SIZE    = "$(CROSS_COMPILE)size"
GDB     = "$(CROSS_COMPILE)gdb"

ARM_GCC_VERSION := $(shell $(CC) -dumpfullversion -dumpversion 2>$(NULL_DEVICE))
ARM_GCC_MINIMUM := 14.2
ifneq ($(call mota_feature_flag,MOTA_RAK_SD_STORE),)
  ARM_GCC_MINIMUM := 15.3
endif
ARM_GCC_SUPPORTED := $(shell $(PYTHON) -c "import sys; p=tuple(map(int, sys.argv[1].split('.')[:2])); m=tuple(map(int, sys.argv[2].split('.'))); print(int(p >= m))" "$(ARM_GCC_VERSION)" "$(ARM_GCC_MINIMUM)" 2>$(NULL_DEVICE))
ifneq ($(ARM_GCC_SUPPORTED),1)
  $(error Arm GNU Toolchain $(ARM_GCC_MINIMUM).Rel1 or newer is required for $(BOARD); found '$(ARM_GCC_VERSION)'. Select arm-none-eabi-gcc on PATH or build Docker with --build-arg ARM_GNU_RELEASE=$(ARM_GCC_MINIMUM).rel1)
endif

# Object directories are created by multiple independent pattern rules. Plain
# Windows `mkdir` fails when another parallel job creates the same directory
# first, while cmd.exe does not accept the POSIX `-p` option. Python is already
# a required build dependency, so use its idempotent cross-platform primitive.
MKDIR = $(PYTHON) -c "import os,sys; os.makedirs(sys.argv[1], exist_ok=True)"

RM = rm -rf
CP = cp

# Flasher utility options
NRFUTIL ?= adafruit-nrfutil
NRFJPROG = nrfjprog
FLASHER ?= nrfjprog
PYOCD ?= pyocd

# Flasher will default to nrfjprog,
# Check for pyocd, error on unexpected value.
ifeq ($(FLASHER),nrfjprog)
  FLASH_CMD = $(NRFJPROG) --program $1 --sectoranduicrerase -f nrf52 --reset
  FLASH_NOUICR_CMD = $(NRFJPROG) --program $1 -f nrf52 --sectorerase --reset
  FLASH_ERASE_CMD = $(NRFJPROG) -f nrf52 --eraseall
else ifeq ($(FLASHER),pyocd)
  FLASH_CMD = $(PYOCD) flash -t $(MCU_SUB_VARIANT) $1
  FLASH_NOUICR_CMD = $(PYOCD) flash -t $(MCU_SUB_VARIANT) $1
  FLASH_ERASE_CMD = $(PYOCD) erase -t $(MCU_SUB_VARIANT) --chip
else
  $(error Unsupported flash utility: "$(FLASHER)")
endif

# auto-detect BMP on macOS, otherwise have to specify
BMP_PORT ?= $(shell ls -1 /dev/cu.usbmodem????????1 | head -1)
GDB_BMP = $(GDB) -ex 'target extended-remote $(BMP_PORT)' -ex 'monitor swdp_scan' -ex 'attach 1'

# Build directory
ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
BUILD = _build-recovery-allow-all/build-$(BOARD)
BIN = _bin/recovery-allow-all/$(BOARD)
else
BUILD = _build/build-$(BOARD)
BIN = _bin/$(BOARD)
endif

# MCU_SUB_VARIANT can be nrf52 (nrf52832), nrf52833, nrf52840
ifeq ($(MCU_SUB_VARIANT),nrf52)
  CFLAGS += -DNRF52 -DNRF52832_XXAA
  SD_NAME = s132
  DFU_DEV_REV = 0xADAF
  DFU_APP_DATA_RESERVED=7*4096
else ifeq ($(MCU_SUB_VARIANT),nrf52833)
  CFLAGS += -DNRF52833_XXAA
  DFU_DEV_REV = 52833
  DFU_APP_DATA_RESERVED=7*4096
  ifndef SD_NAME
		SD_NAME = s140
	endif
else ifeq ($(MCU_SUB_VARIANT),nrf52840)
  CFLAGS += -DNRF52840_XXAA
  DFU_DEV_REV = 52840
  # Keep the dual-bank split stable. Single-bank installs can use all application flash.
  DFU_APP_DATA_RESERVED=$(if $(filter 1,$(DUALBANK_FW)),10*4096,0)
  ifndef SD_NAME
		SD_NAME = s140
	endif
else
  $(error Sub Variant $(MCU_SUB_VARIANT) is unknown)
endif

ifeq ($(SD_NAME),s113)
  # Peripheral-only bench profile. Never emit a loader-only UF2 for a
  # stock S140 radio. Initial installation requires a matched stack.
  ifneq ($(MCU_SUB_VARIANT):$(SD_VERSION):$(MOTA_BOOTLOADER_TEST_BUILD),nrf52840:7.2.0:1)
    $(error S113 requires nrf52840, SD_VERSION=7.2.0 and MOTA_BOOTLOADER_TEST_BUILD=1)
  endif
  ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
    $(error S113 requires an explicit test version)
  endif
  ifneq ($(strip $(MOTA_PREAPP_PAGES)$(filter 1,$(SIGNED_FW) $(DUALBANK_FW) $(RECOVERY_ALLOW_ALL_BOARDS))),)
    $(error S113 is a separate single-bank bench profile)
  endif
  OUT_NAME := $(OUT_NAME)-s113
endif

SD_NAME_UPPER = $(subst s,S,${SD_NAME})
CFLAGS += -D$(SD_NAME_UPPER)
MOTA_SOFTDEVICE_FAMILY := $(patsubst s%,%,$(SD_NAME))
MOTA_SOFTDEVICE_FWID := $(shell $(PYTHON) tools/softdevice_fwid.py "$(SD_HEX)" 2>$(NULL_DEVICE))
MOTA_APP_BASE := $(shell $(PYTHON) tools/softdevice_fwid.py "$(SD_HEX)" --app-base 2>$(NULL_DEVICE))
ifeq ($(MOTA_SOFTDEVICE_FWID),)
  $(error Cannot derive SoftDevice FWID from '$(SD_HEX)')
endif
ifeq ($(MOTA_APP_BASE),)
  $(error Cannot derive application base from '$(SD_HEX)')
endif

#----------------------------------
ifeq ($(SD_NAME),s113)
  ifneq ($(MOTA_SOFTDEVICE_FWID):$(MOTA_APP_BASE),0x0102:0x0001C000)
    $(error S113 requires the 7.2.0 SoftDevice image with FWID 0x0102)
  endif
endif

# Split firmware still uses the SDK headers for Nordic MBR calls.
ifneq ($(MOTA_PREAPP_PAGES),)
ifneq ($(MOTA_GP37_FIELD),1)
MOTA_SOFTDEVICE_FAMILY := 0
MOTA_SOFTDEVICE_FWID := 0
endif
endif

# ANT_LICENSE_KEY handling
#----------------------------------
ifdef ANT_LICENSE_KEY
  CFLAGS += -DANT_LICENSE_KEY=\"$(ANT_LICENSE_KEY)\"
endif

#------------------------------------------------------------------------------
# SOURCE FILES
#------------------------------------------------------------------------------

# all files in src
C_SRC += \
  src/dfu_ble_svc.c \
  src/dfu_init.c \
  src/dfu_hardfault.c \
  src/dfu_image_policy.c \
  src/bootloader_settings_guard.c \
  src/flash_nrf5x.c \
  src/watchdog.c \
  src/main.c \
  src/screen.c \
  src/images.c \
  src/whole_bank.c \
  src/ota_delta.c \
  src/ota_qspi.c \
  src/ota_sd_spi.c \
  src/sha256.c \
  src/usb/uf2/bootloader_image.c \
  src/detools/detools.c \

ifeq ($(SECURE_DFU_RAK3401_TEST),1)
ifneq ($(BOARD),wiscore_rak3401)
$(error Use SECURE_DFU_TEST for boards other than wiscore_rak3401)
endif
SECURE_DFU_TEST := 1
endif

# Secure and Legacy BLE DFU qualification.
ifeq ($(SECURE_DFU_TEST),1)
ifneq ($(MOTA_BOOTLOADER_TEST_BUILD),1)
$(error SECURE_DFU_TEST requires MOTA_BOOTLOADER_TEST_BUILD=1)
endif
ifeq ($(strip $(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)),)
$(error SECURE_DFU_TEST requires an explicit test version)
endif
ifneq ($(MCU_SUB_VARIANT),nrf52840)
$(error SECURE_DFU_TEST requires nrf52840)
endif
ifneq ($(filter 1,$(DUALBANK_FW) $(RECOVERY_ALLOW_ALL_BOARDS)),)
$(error SECURE_DFU_TEST requires single-bank firmware outside the recovery profile)
endif
endif

ifeq ($(MCU_SUB_VARIANT),nrf52840)
ifeq ($(filter 1,$(DUALBANK_FW) $(RECOVERY_ALLOW_ALL_BOARDS)),)
CFLAGS += -DDFU_ACCEPT_SIGNED_FORMAT=1
ifneq ($(filter 1,$(DUAL_BLE_DFU) $(SECURE_DFU_TEST)),)
OTAFIX_DUAL_BLE := 1
endif
endif
endif

ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
PACKED_VARIANT := $(filter $(BOARD),$(file <tools/packed_recovery_boards.txt))
endif
ifneq ($(MOTA_PREAPP_PAGES),)
PACKED_VARIANT += $(BOARD)
endif
ifeq ($(DUALBANK_FW),1)
PACKED_VARIANT += $(filter $(BOARD),heltec_t096 heltec_t114)
endif
ifneq ($(strip $(PACKED_VARIANT) $(filter 1 lilygo_techo_lite muzi_base,$(OTAFIX_DUAL_BLE) $(BOARD))),)
ifneq ($(DEBUG),1)
OTAFIX_PACKED_CODE := 1
LD_FILE = linker/nrf52840_packed.ld
C_SRC += src/packed_boot.c src/packed_upkr.c src/boards/rak_oled.c lib/tinf/tinflate.c
IPATH += lib/tinf
CFLAGS += -DOTAFIX_PACKED_CODE=1 -includesrc/packed_runtime_irqs.h
endif
endif

SECURE_DFU_HW_VERSION := $(shell $(PYTHON) tools/secure_dfu_target.py $(BOARD) --hw-version)
ifeq ($(strip $(SECURE_DFU_HW_VERSION)),)
$(error Cannot derive Secure DFU target identity)
endif
CFLAGS += -DSECURE_DFU_HW_VERSION=$(SECURE_DFU_HW_VERSION)
ifeq ($(OTAFIX_DUAL_BLE),1)
ifeq ($(DEBUG)$(SIGNED_FW)$(FORCE_UF2),111)
$(error Signed BLE DFU with UF2 requires the standard flash layout)
endif
CFLAGS += -DDUAL_BLE_DFU=1 -DHCI_DFU_RECEIVE_ONLY=1
C_SRC += src/secure_dfu.c src/secure_dfu_ble.c
else ifneq ($(filter heltec_mesh_tower_v2_sdcard wiscore_rak4631_auto,$(BOARD)),)
ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)
CFLAGS += -DHCI_DFU_RECEIVE_ONLY=1
endif
endif

ifeq ($(DFU_HEADLESS),1)
CFLAGS += -DDFU_HEADLESS=1
endif
ifeq ($(DFU_COMPACT_UI),1)
CFLAGS += -DDFU_COMPACT_UI=1
endif

# A trusted public key enables verification. SIGNED_FW separately makes it mandatory.
ifneq ($(strip $(SIGNED_FW_QX)$(SIGNED_FW_QY)$(filter 1,$(SIGNED_FW) $(DFU_KEY_TEMPLATE))),)
ifeq ($(DFU_KEY_TEMPLATE),1)
ifneq ($(SIGNED_FW)$(OTAFIX_DUAL_BLE)$(filter 1,$(FORCE_UF2) $(RECOVERY_ALLOW_ALL_BOARDS) $(DEBUG)),11)
$(error DFU_KEY_TEMPLATE needs SIGNED_FW=1 and disables UF2, recovery builds and DEBUG)
endif
ifneq ($(strip $(SIGNED_FW_QX)$(SIGNED_FW_QY)$(SIGNED_FW_KEY)),)
$(error DFU_KEY_TEMPLATE cannot include a supplied signing key)
endif
CFLAGS += -DDFU_KEY_TEMPLATE=1
else
ifeq ($(and $(strip $(SIGNED_FW_QX)),$(strip $(SIGNED_FW_QY))),)
$(error Signed DFU verification requires both SIGNED_FW_QX and SIGNED_FW_QY)
endif
endif
DFU_VERIFY_SIGNATURES := 1
C_SRC += \
  $(TCRYPT_PATH)/source/ecc.c \
  $(TCRYPT_PATH)/source/ecc_dsa.c \
  $(TCRYPT_PATH)/source/utils.c
endif

# all files in boards
C_SRC += src/boards/boards.c

# nrfx
C_SRC += $(NRFX_PATH)/drivers/src/nrfx_power.c
C_SRC += $(NRFX_PATH)/drivers/src/nrfx_nvmc.c
C_SRC += src/system_nrf52.c

# SDK 11 files: serial + OTA DFU
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/bootloader.c
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/bootloader_settings.c
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/bootloader_util.c
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/dfu_transport_serial.c
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/dfu_transport_ble.c
ifeq ($(DUALBANK_FW), 1)
CFLAGS += -DDUALBANK_FW=1
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/dfu_dual_bank.c
else
C_SRC += $(SDK11_PATH)/libraries/bootloader_dfu/dfu_single_bank.c
endif
C_SRC += $(SDK11_PATH)/ble/ble_services/ble_dfu/ble_dfu.c
C_SRC += $(SDK11_PATH)/drivers_nrf/pstorage/pstorage_raw.c

# Latest SDK files: peripheral drivers
C_SRC += $(SDK_PATH)/libraries/timer/app_timer.c
C_SRC += $(SDK_PATH)/libraries/scheduler/app_scheduler.c
C_SRC += $(SDK_PATH)/libraries/util/app_error.c
C_SRC += $(SDK_PATH)/libraries/util/app_util_platform.c
C_SRC += $(SDK_PATH)/libraries/crc16/crc16.c
C_SRC += $(SDK_PATH)/libraries/hci/hci_mem_pool.c
C_SRC += $(SDK_PATH)/libraries/hci/hci_slip.c
C_SRC += $(SDK_PATH)/libraries/hci/hci_transport.c
C_SRC += $(SDK_PATH)/libraries/util/nrf_assert.c

# UART or USB Serial
ifeq ($(MCU_SUB_VARIANT),nrf52)

C_SRC += $(SDK_PATH)/libraries/uart/app_uart.c
C_SRC += $(SDK_PATH)/drivers_nrf/uart/nrf_drv_uart.c
C_SRC += $(SDK_PATH)/drivers_nrf/common/nrf_drv_common.c

IPATH += $(SDK11_PATH)/libraries/util
IPATH += $(SDK_PATH)/drivers_nrf/common
IPATH += $(SDK_PATH)/drivers_nrf/uart

else

# pinconfig is required for 840 for CF2
C_SRC += src/boards/$(BOARD)/pinconfig.c

# USB Application ( MSC + UF2 )
C_SRC += \
	src/usb/usb_desc.c \
	src/usb/msc_uf2.c \
	src/usb/uf2/bootloader_manifest.c \
	src/usb/uf2/ghostfat.c \
	src/usb/usb.c \
	src/usb/usb_wait.c

# TinyUSB stack
C_SRC += \
	$(TUSB_PATH)/portable/nordic/nrf5x/dcd_nrf5x.c \
	$(TUSB_PATH)/common/tusb_fifo.c \
	$(TUSB_PATH)/device/usbd.c \
	$(TUSB_PATH)/device/usbd_control.c \
	$(TUSB_PATH)/class/cdc/cdc_device.c \
	$(TUSB_PATH)/class/msc/msc_device.c \
	$(TUSB_PATH)/tusb.c
endif


#------------------------------------------------------------------------------
# Assembly Files
#------------------------------------------------------------------------------
ASM_SRC = $(NRFX_PATH)/mdk/gcc_startup_$(MCU_SUB_VARIANT).S
ifeq ($(MCU_SUB_VARIANT),nrf52840)
ASM_SRC = src/startup_nrf52840.S
endif

#------------------------------------------------------------------------------
# INCLUDE PATH
#------------------------------------------------------------------------------

# src
IPATH += \
  src \
  src/boards \
  src/boards/$(BOARD) \
  src/cmsis/include \
  src/usb \
  $(TUSB_PATH)

ifeq ($(DFU_VERIFY_SIGNATURES),1)
IPATH += \
  $(TCRYPT_PATH)/include
endif

# nrfx
IPATH += \
  $(NRFX_PATH) \
  $(NRFX_PATH)/mdk \
  $(NRFX_PATH)/hal \
  $(NRFX_PATH)/drivers/include \
  $(NRFX_PATH)/drivers/src

# sdk11 for cdc/ble dfu
IPATH += \
  $(SDK11_PATH)/libraries/bootloader_dfu/hci_transport \
  $(SDK11_PATH)/libraries/bootloader_dfu \
  $(SDK11_PATH)/drivers_nrf/pstorage \
  $(SDK11_PATH)/ble/common \
  $(SDK11_PATH)/ble/ble_services/ble_dfu \

# later sdk with updated drivers
IPATH += \
  $(SDK_PATH)/libraries/timer \
  $(SDK_PATH)/libraries/scheduler \
  $(SDK_PATH)/libraries/crc16 \
  $(SDK_PATH)/libraries/util \
  $(SDK_PATH)/libraries/hci/config \
  $(SDK_PATH)/libraries/uart \
  $(SDK_PATH)/libraries/hci \
  $(SDK_PATH)/drivers_nrf/delay

# SoftDevice
IPATH += \
  $(SD_PATH)/$(SD_FILENAME)_API/include \
  $(SD_PATH)/$(SD_FILENAME)_API/include/nrf52

#------------------------------------------------------------------------------
# Compiler Flags
#------------------------------------------------------------------------------

#flags common to all targets
# -flto: the MeshCore OTA in-place applier (detools + sha256 + ota_delta, ~6 KB) pushes the bootloader
# to the edge of the 39 KB region; display-UI boards (screen.c + images.c, e.g. heltec_t114) OVERFLOW
# without it. LTO recovers ~3-4 KB image-wide so OTA fits on every nRF52840 board (t114 ~95%, others
# ~88%). HW-validated on RAK4631: the LTO bootloader builds, boots, runs serial DFU, AND applies an
# in-place delta. NOTE: LTO REQUIRES ota_delta.c's volatile fl_read (the in-place readback aliases the
# nrfx flash write through a cast pointer; without volatile, LTO caches a stale read -> apply refused).
CFLAGS += \
	-std=gnu17 \
	-mthumb \
	-mabi=aapcs \
	-mcpu=cortex-m4 \
	-mfloat-abi=hard \
	-mfpu=fpv4-sp-d16 \
	-ggdb \
	-Oz \
	-fno-jump-tables \
	-flto \
	-flto-partition=one \
	-fno-partial-inlining \
	-ffunction-sections \
	-fdata-sections \
	-fshort-enums \
	-fstack-usage \
	-fno-strict-aliasing \
	-Wall \
	-Wextra \
	-Werror \
	-Wfatal-errors \
	-Werror-implicit-function-declaration \
	-Wfloat-equal \
	-Wundef \
	-Wshadow \
	-Wwrite-strings \
	-Wsign-compare \
	-Wmissing-format-attribute \
	-Wno-endif-labels \
	-Wunreachable-code

# MeshCore OTA: the bootloader only ever applies CRLE-compressed in-place .mota deltas, so drop the
# detools uncompressed-patch reader (saves flash in the size-constrained bootloader region).
CFLAGS += -DDETOOLS_CONFIG_IN_PLACE_RESUME=0
CFLAGS += -DDETOOLS_CONFIG_COMPRESSION_NONE=0

# Suppress warning caused by SDK
CFLAGS += -Wno-unused-parameter -Wno-expansion-to-defined

# Defined Symbol (MACROS)
CFLAGS += -D__HEAP_SIZE=0
CFLAGS += -D__START=main -D__STARTUP_CLEAR_BSS
CFLAGS += -DCONFIG_GPIO_AS_PINRESET

# Skip defining CONFIG_NFCT_PINS_AS_GPIOS if the device uses the NFCT.
ifneq ($(USE_NFCT),yes)
  CFLAGS += -DCONFIG_NFCT_PINS_AS_GPIOS
endif

CFLAGS += -DSOFTDEVICE_PRESENT
CFLAGS += -DUF2_VERSION_BASE='"$(FIRMWARE_VERSION_BASE)"'
CFLAGS += -DUF2_VERSION='"$(FIRMWARE_VERSION)"'
CFLAGS += -DBLEDIS_FW_VERSION='"$(BLE_FIRMWARE_VERSION)"'
CFLAGS += -DDFU_USB_ENUMERATION_TIMEOUT_MS=$(DFU_USB_ENUMERATION_TIMEOUT_MS)
CFLAGS += -DMOTA_BOOTLOADER_VERSION=$(MOTA_BOOTLOADER_VERSION)
CFLAGS += -DMOTA_SOFTDEVICE_FAMILY=$(MOTA_SOFTDEVICE_FAMILY)
CFLAGS += -DMOTA_SOFTDEVICE_FWID=$(MOTA_SOFTDEVICE_FWID)
CFLAGS += -DMOTA_APP_BASE=$(MOTA_APP_BASE)

ifeq ($(RECOVERY_ALLOW_ALL_BOARDS),1)
CFLAGS += -DRECOVERY_ALLOW_ALL_BOARDS=1
endif

ifeq ($(SIGNED_FW), 1)
CFLAGS += -DSIGNED_FW
endif
ifeq ($(DFU_VERIFY_SIGNATURES),1)
CFLAGS += -DDFU_VERIFY_SIGNATURES=1
CFLAGS += -DSIGNED_FW_QX='$(SIGNED_FW_QX)'
CFLAGS += -DSIGNED_FW_QY='$(SIGNED_FW_QY)'
endif

ifeq ($(FORCE_UF2), 1)
CFLAGS += -DFORCE_UF2
endif

ifeq ($(DEFAULT_TO_OTA_DFU), 1)
CFLAGS += -DDEFAULT_TO_OTA_DFU
endif

# Extract semantic version numbers (MAJOR.MINOR.PATCH) from GIT_VERSION.
# Supports tags like:
#   v1.2.3
#   1.2.3
#   1.2.3-147-gd71abcd
# If the version string does not match MAJOR.MINOR.PATCH, defaults to 0.0.0.
_VER3 := $(shell printf '%s\n' "$(patsubst S_%,%,$(patsubst R_%,%,$(GIT_VERSION)))" | sed -n \
	's/^v\{0,1\}\([0-9][0-9]*\)\.\([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2 \3/p')
_VER3 := $(if $(_VER3),$(_VER3),0 0 0)

# Split extracted version into individual numeric components
_VER_MAJ := $(word 1,$(_VER3))
_VER_MIN := $(word 2,$(_VER3))
_VER_PAT := $(word 3,$(_VER3))

# Pack MAJOR.MINOR.PATCH into a single 32-bit integer:
#   [31:16] MAJOR
#   [15:8]  MINOR
#   [7:0]   PATCH
# This value is stored in the bootloader version register and must be a valid C integer constant.
CFLAGS += -DMK_BOOTLOADER_VERSION='((($(_VER_MAJ)<<16)|($(_VER_MIN)<<8)|($(_VER_PAT))))'

# Debug option use RTT for printf
ifeq ($(DEBUG), 1)
  CFLAGS += -DCFG_DEBUG -DSEGGER_RTT_MODE_DEFAULT=SEGGER_RTT_MODE_BLOCK_IF_FIFO_FULL
  RTT_SRC = lib/SEGGER_RTT
  IPATH += $(RTT_SRC)/RTT
  C_SRC += $(RTT_SRC)/RTT/SEGGER_RTT.c
  DFU_APP_DATA_RESERVED = 0

	# expand bootloader address to 28KB/40KB of reserved app
  ifeq ($(MCU_SUB_VARIANT),nrf52840)
    CFLAGS += -DBOOTLOADER_REGION_START=0xEA000
  else
    CFLAGS += -DBOOTLOADER_REGION_START=0x6D000
  endif
endif

CFLAGS += -DDFU_APP_DATA_RESERVED=$(DFU_APP_DATA_RESERVED)

#------------------------------------------------------------------------------
# Linker Flags
#------------------------------------------------------------------------------

# Exact all-in-one RAK4631 pass choices must also reach the LTO link via CFLAGS.
# Other boards use the normal size options with their qualified compiler.
ifneq ($(filter $(BOARD),heltec_t096 heltec_t114 heltec_mesh_tower_v2_sdcard wiscore_rak3401_auto meshtracker_x1),)
CFLAGS += -fno-schedule-insns2 -fno-optimize-sibling-calls -fno-tree-loop-im -fno-tree-ter
endif
ifneq ($(filter $(BOARD),heltec_mesh_tower_v2_sdcard wiscore_rak3401_auto),)
CFLAGS += -fno-code-hoisting -fno-tree-dominator-opts -fno-tree-tail-merge
endif
ifeq ($(BOARD):$(DUALBANK_FW),heltec_t114:1)
# Keep the unpacked dual-bank display build within its fixed flash region.
CFLAGS += -DOTAFIX_SHARED_DELAY=1 -fno-code-hoisting -fno-tree-dominator-opts \
  -fno-tree-tail-merge -fno-schedule-insns -fno-if-conversion -mbranch-cost=2
endif
ifeq ($(BOARD):$(OTAFIX_DUAL_BLE),heltec_mesh_tower_v2_sdcard:1)
ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)
# Secure DFU with populated USB information files on the dual-storage MeshTower.
CFLAGS += -DOTAFIX_SHARED_DELAY=1 -fno-if-conversion -mbranch-cost=2
endif
endif
MOTA_COMPACT_SIZE_OPTIONS := -fno-schedule-insns -fno-schedule-insns2 -fno-code-hoisting \
  -fno-tree-ter -fno-tree-dominator-opts -fno-tree-tail-merge \
  -fno-optimize-sibling-calls -fno-if-conversion -mbranch-cost=3 \
  -fno-tree-loop-im -fearly-inlining -fno-move-loop-invariants
ifneq ($(call mota_feature_flag,MOTA_RAK_SD_STORE),)
CFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS)
endif
ifeq ($(filter lilygo_techo_lite muzi_base,$(BOARD)):$(OTAFIX_PACKED_CODE):$(OTAFIX_DUAL_BLE),$(BOARD):1:1)
ifneq ($(SIGNED_FW),1)
CFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS) -mslow-flash-data -fno-shrink-wrap -fno-caller-saves \
  -fno-reorder-blocks -fno-if-conversion2 -flto-partition=1to1 \
  -DOTAFIX_SHARED_DELAY=1
ifeq ($(BOARD):$(DFU_VERIFY_SIGNATURES),lilygo_techo_lite:1)
# Group data to reduce address loads in the optional-key e-paper build.
CFLAGS += -DDFU_COMPACT_UI=1 -fno-ipa-modref -fno-builtin-memcmp -fno-tree-dse -fno-optimize-strlen -fno-builtin-memcpy -fno-cse-follow-jumps -fno-data-sections
else ifeq ($(BOARD),lilygo_techo_lite)
CFLAGS += -fno-builtin-memcmp
endif
endif
endif
ifeq ($(filter heltec_t096 heltec_t114 heltec_rc52,$(BOARD)):$(OTAFIX_PACKED_CODE):$(OTAFIX_DUAL_BLE):$(DFU_VERIFY_SIGNATURES),$(BOARD):1:1:1)
ifneq ($(SIGNED_FW),1)
CFLAGS += -DOTAFIX_SHARED_DELAY=1
ifneq ($(filter heltec_t114 heltec_rc52,$(BOARD)),)
CFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS) -fno-ipa-modref -fno-builtin-memcmp -mslow-flash-data
endif
endif
endif
ifeq ($(BOARD):$(OTAFIX_DUAL_BLE),wiscore_rak4631_auto:1)
ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)
# Unsigned Secure DFU with populated USB information files on the three-backend RAK4631.
CFLAGS += -fno-builtin-memcmp -fno-ipa-modref
CFLAGS += -flto-partition=1to1 -fno-cse-follow-jumps
endif
endif
SECURE_BL_BOARDS := gat562_mesh_watch13 lilygo_techo_card nano_g2_ultra heltec_t1 \
  lilygo_t_impulse_plus lilygo_techo meshtiny pca10056 sensecap_solar_p1 thinknode_m1 \
  thinknode_m6 wio_tracker_l1 wiscore_rak3401_rak13302_w25q16 wiscore_rak4631_board_rak15001_slot_c \
  wiscore_rak4631_w25q16 xiao_nrf52840_ble xiao_nrf52840_ble_sense t1000_e meshtracker_x1 wiscore_rak3401_auto
ifneq ($(filter $(SECURE_BL_BOARDS),$(BOARD)),)
ifeq ($(OTAFIX_PACKED_CODE):$(OTAFIX_DUAL_BLE),1:1)
ifeq ($(filter 1,$(SIGNED_FW) $(DFU_COMPACT_UI)),)
ifneq ($(filter t1000_e meshtracker_x1 wiscore_rak3401_auto,$(BOARD)),)
CFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS)
else
CFLAGS += -fno-schedule-insns2 -fno-tree-ter -fno-optimize-sibling-calls
endif
CFLAGS += -fno-builtin-memcmp -fno-ipa-modref
ifeq ($(BOARD),wiscore_rak3401_auto)
# Keep the dual-service and Legacy-only paths inside the packed RAK3401 region.
CFLAGS += -fno-cse-follow-jumps
endif
endif
endif
endif
# Both adaptive RAKs execute from SRAM. Keep the larger instruction stream
# that packs smaller, including the new split application verification.
ifneq ($(filter wiscore_rak3401_auto wiscore_rak4631_auto,$(BOARD)),)
ifeq ($(OTAFIX_PACKED_CODE),1)
CFLAGS += -mslow-flash-data -fno-shrink-wrap -fno-reorder-blocks -fno-if-conversion2
endif
endif
# The standard loader must retain dual DFU, the board identity and ordinary
# artifact names. Lab pairs continue to use MOTA_RESIDENT_CONFIG above.
include tools/sd06_boards.mk
ifeq ($(OTAFIX_PACKED_CODE):$(OTAFIX_DUAL_BLE):$(SD_NAME),1:1:s140)
ifneq ($(filter 6.1.1 7.3.0,$(SD_VERSION)),)
ifeq ($(strip $(MOTA_PREAPP_PAGES) $(DFU_VERIFY_SIGNATURES) $(filter 1,$(SECURE_DFU_TEST) $(DFU_COMPACT_UI))),)
# External-only QSPI profiles also need a bootloader-only Legacy ZIP.
# Packaging must not enable the SD06 memory layout or S140 operations.
ifneq ($(call mota_feature_flag,MOTA_QSPI_BOOTLOADER_UPDATE),)
ifeq ($(filter 1,$(RECOVERY_ALLOW_ALL_BOARDS) $(SIGNED_FW)),)
STANDARD_QSPI_ZIP := 1
endif
endif
ifneq ($(SD06_$(BOARD)),)
ifneq ($(call mota_feature_flag,MOTA_QSPI_BOOTLOADER_UPDATE),)
MOTA_RAM_ARENA_SIZE := 65536
CFLAGS += -DMOTA_RAM_ARENA_SIZE=$(MOTA_RAM_ARENA_SIZE)
endif
ifneq ($(filter 65536 0x10000 0X10000,$(MOTA_RAM_ARENA_SIZE)),)
STANDARD_PACK := 1
CFLAGS += -DMOTA_PACK_TARGET=$(SD06_$(BOARD)) -includesrc/ota_standard_pack.h
ifneq ($(strip $(call mota_feature_flag,MOTA_QSPI_FLASH) $(call mota_feature_flag,MOTA_SD_CARD) $(filter t1000_e meshtracker_x1,$(BOARD))),)
CFLAGS += $(MOTA_COMPACT_SIZE_OPTIONS) -mslow-flash-data -fno-shrink-wrap \
          -fno-reorder-blocks -fno-if-conversion2 -fno-ipa-modref -fno-builtin-memcmp \
          -fno-cse-follow-jumps -flto-partition=1to1 -fno-tree-dse -fno-optimize-strlen -fno-caller-saves \
          -fno-builtin-memcpy -DOTAFIX_SHARED_DELAY=1 -fno-tree-pre -fno-tree-switch-conversion
endif
endif
endif
endif
endif
endif
LDFLAGS += \
	-Wl,--sort-section=alignment \
	$(CFLAGS) \
	-nostartfiles \
	-Wl,-L,linker \
	-Wl,--print-memory-usage \
	-Wl,-Map=$@.map -Wl,-cref -Wl,-gc-sections \
	-specs=nosys.specs -specs=nano.specs

# GNU ld evaluates DEFINED() while reading the linker script, so the arena
# symbol must appear before -T. Otherwise Make builds compile the hybrid path
# but silently retain the old full-RAM linker layout.
ifneq ($(MOTA_RAM_ARENA_SIZE),0)
LDFLAGS += -Wl,--defsym=__mota_ram_arena_size__=$(MOTA_RAM_ARENA_SIZE)
endif

LDFLAGS += -Wl,-T,$(LD_FILE)

LIBS += -lm -lc

#------------------------------------------------------------------------------
# Assembler flags
#------------------------------------------------------------------------------

ASFLAGS += $(filter-out -std=%,$(CFLAGS))

# Keep intermediates version-scoped, then guard that tree with a content-hashed
# build profile. GNU Make tracks source timestamps, but it does not notice that
# a command-line feature, signing key, SoftDevice, or compiler/linker flag
# changed. The profile stamp is rewritten only when one of those material
# inputs changes, so an identical invocation keeps the cache while a different
# invocation recompiles and relinks before replacing the same public artifact.
OBJECT_BUILD = $(BUILD)/obj-$(subst /,_,$(OUT_NAME))
PROFILE_STAMP = $(OBJECT_BUILD)/.build-profile.sha256

define BUILD_PROFILE_TEXT
format=1
BOARD=$(BOARD)
MCU_SUB_VARIANT=$(MCU_SUB_VARIANT)
GIT_VERSION=$(GIT_VERSION)
GIT_VERSION_BASE=$(GIT_VERSION_BASE)
GIT_SUBMODULE_VERSIONS=$(GIT_SUBMODULE_VERSIONS)
MOTA_BOOTLOADER_VERSION=$(MOTA_BOOTLOADER_VERSION)
MOTA_BOOTLOADER_TEST_BUILD=$(MOTA_BOOTLOADER_TEST_BUILD)
MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=$(MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE)
SD_NAME=$(SD_NAME)
SD_VERSION=$(SD_VERSION)
SD_FILENAME=$(SD_FILENAME)
SD_HEX=$(SD_HEX)
MOTA_SOFTDEVICE_FAMILY=$(MOTA_SOFTDEVICE_FAMILY)
MOTA_SOFTDEVICE_FWID=$(MOTA_SOFTDEVICE_FWID)
MOTA_APP_BASE=$(MOTA_APP_BASE)
MOTA_RAM_ARENA_SIZE=$(MOTA_RAM_ARENA_SIZE)
SIGNED_FW=$(SIGNED_FW)
DFU_KEY_TEMPLATE=$(DFU_KEY_TEMPLATE)
DUAL_BLE_DFU=$(OTAFIX_DUAL_BLE)
SECURE_DFU_TEST=$(SECURE_DFU_TEST)
DFU_HEADLESS=$(DFU_HEADLESS)
DFU_COMPACT_UI=$(DFU_COMPACT_UI)
SIGNED_FW_QX=$(SIGNED_FW_QX)
SIGNED_FW_QY=$(SIGNED_FW_QY)
DUALBANK_FW=$(DUALBANK_FW)
FORCE_UF2=$(FORCE_UF2)
DEFAULT_TO_OTA_DFU=$(DEFAULT_TO_OTA_DFU)
RECOVERY_ALLOW_ALL_BOARDS=$(RECOVERY_ALLOW_ALL_BOARDS)
DEBUG=$(DEBUG)
DFU_USB_ENUMERATION_TIMEOUT_MS=$(DFU_USB_ENUMERATION_TIMEOUT_MS)
USE_NFCT=$(USE_NFCT)
ANT_LICENSE_KEY=$(ANT_LICENSE_KEY)
DFU_APP_DATA_RESERVED=$(DFU_APP_DATA_RESERVED)
DFU_DEV_REV=$(DFU_DEV_REV)
UF2_FAMILY_ID_BOOTLOADER=$(UF2_FAMILY_ID_BOOTLOADER)
LD_FILE=$(LD_FILE)
CROSS_COMPILE=$(CROSS_COMPILE)
CC=$(CC)
ARM_GCC_VERSION=$(ARM_GCC_VERSION)
OBJCOPY=$(OBJCOPY)
SIZE=$(SIZE)
PYTHON=$(PYTHON)
NRFUTIL=$(NRFUTIL)
C_SRC=$(C_SRC)
ASM_SRC=$(ASM_SRC)
IPATH=$(IPATH)
CFLAGS=$(CFLAGS)
ASFLAGS=$(ASFLAGS)
LDFLAGS=$(LDFLAGS)
LIBS=$(LIBS)
endef

C_OBJECTS = $(addprefix $(OBJECT_BUILD)/,$(C_SRC:.c=.o))
ASM_OBJECTS = $(addprefix $(OBJECT_BUILD)/,$(ASM_SRC:.S=.o))

OBJECTS = $(C_OBJECTS) $(ASM_OBJECTS)
DEP_FILES = $(OBJECTS:.o=.d)

INC_PATHS = $(addprefix -I,$(IPATH))

-include $(DEP_FILES)

#------------------------------------------------------------------------------
# BUILD TARGETS
#------------------------------------------------------------------------------

.DEFAULT_GOAL := all
.PHONY: all build-profile clean copy-artifact flash flash-dfu flash-sd flash-mbr dfu-flash sd mbr gdbflash gdb FORCE

# default target to build
ifeq ($(SIGNED_FW),1)
  ifneq ($(strip $(SIGNED_FW_KEY)),)
    DEFAULT_DFU_ZIP = $(BUILD)/$(MERGED_FILE).zip
  else
    DEFAULT_DFU_ZIP = signed-package-skipped
  endif
else
  DEFAULT_DFU_ZIP = $(BUILD)/$(MERGED_FILE).zip
endif

ifeq ($(SD_NAME),s113)
all: $(BUILD)/$(MERGED_FILE).hex $(DEFAULT_DFU_ZIP)
else ifeq ($(MOTA_GP37_FIELD),1)
# Keep the original S140. A BL-only Nordic Legacy ZIP works over BLE and
# serial. MeshCore signs the 40 KiB image separately as a v3 .mota.
all: $(BUILD)/update-$(OUT_NAME)_mbr.uf2 $(BUILD)/$(OUT_NAME)-bl.zip
else ifneq ($(MOTA_PREAPP_PAGES),)
all: $(BUILD)/$(OUT_NAME)_mbr.hex
else
all: $(BUILD)/$(OUT_NAME).out $(BUILD)/$(OUT_NAME)_mbr.hex $(BUILD)/update-$(OUT_NAME)_mbr.uf2 $(BUILD)/$(MERGED_FILE).hex $(DEFAULT_DFU_ZIP)
endif

BOOTLOADER_ONLY_ZIP = $(filter 1,$(STANDARD_PACK) $(STANDARD_QSPI_ZIP))
ifneq ($(strip $(filter 1,$(MOTA_GP37_FIELD)) $(BOOTLOADER_ONLY_ZIP)),)
# Standard combined files remain available for provisioning. In-place
# Legacy updates preserve the verified S140 using the same 40 KiB image.
all: $(BUILD)/$(OUT_NAME)-bl.zip
$(BUILD)/$(OUT_NAME)-bl.zip: $(BUILD)/$(OUT_NAME).hex
	@$(NRFUTIL) dfu genpkg --dev-type 0x0052 --dev-revision $(DFU_DEV_REV) --bootloader $< $@
endif

.PHONY: signed-package-skipped
signed-package-skipped:
	@echo "Signed firmware built without a DFU ZIP; set SIGNED_FW_KEY to generate one"

# Materialize just the profile guard. This is useful to audit build-cache
# behavior without invoking the cross compiler.
build-profile: $(PROFILE_STAMP)

# Print out the value of a make variable.
# https://stackoverflow.com/questions/16467718/how-to-print-out-a-variable-in-makefile
print-%:
	@echo $* = $($*)

#------------------- Compile rules -------------------

# Create build directories
$(BUILD):
	@$(MKDIR) "$@"

$(OBJECT_BUILD):
	@$(MKDIR) "$@"

FORCE:

# Write the unhashed candidate directly through GNU Make so flag values do not
# pass through shell evaluation. Store only its SHA-256, and preserve the
# existing stamp's mtime when the profile is unchanged.
$(PROFILE_STAMP): FORCE | $(OBJECT_BUILD)
	$(file >$@.candidate,$(BUILD_PROFILE_TEXT))
	@set -e; \
	trap 'rm -f "$@.candidate" "$@.tmp"' 0 1 2 15; \
	profile_hash="$$($(PYTHON) -c 'import hashlib, pathlib, sys; print(hashlib.sha256(pathlib.Path(sys.argv[1]).read_bytes()).hexdigest())' "$@.candidate")"; \
	if test -r "$@" && test "$$(cat "$@")" = "$$profile_hash"; then \
		:; \
	else \
		printf '%s\n' "$$profile_hash" > "$@.tmp"; \
		mv -f "$@.tmp" "$@"; \
	fi; \
	rm -f "$@.candidate"; \
	trap - 0 1 2 15

clean:
	@$(RM) $(BUILD)
	@$(RM) $(BIN)

# linkermap must be install previously at https://github.com/hathach/linkermap
linkermap: $(BUILD)/$(OUT_NAME).out
	@linkermap -v $<.map

# Create objects from C SRC files
ifeq ($(OTAFIX_PACKED_CODE),1)
$(OBJECT_BUILD)/src/packed_boot.o $(OBJECT_BUILD)/src/packed_upkr.o: private CFLAGS += -mno-unaligned-access
$(OBJECT_BUILD)/lib/tinf/tinflate.o: private CFLAGS += -Wno-sign-compare -DNDEBUG -fno-lto -mno-unaligned-access
$(BUILD)/$(OUT_NAME).out: tools/pack_boot_code.py tools/requirements-packed.txt
.DELETE_ON_ERROR:
endif
ifneq ($(strip $(filter 37,$(MOTA_PREAPP_PAGES)) $(STANDARD_PACK)),)
# TinyUSB otherwise probes SD via a raw magic word inside disposable pages.
# GP37 never initializes USB while BLE owns the radio.
$(OBJECT_BUILD)/$(TUSB_PATH)/portable/nordic/nrf5x/dcd_nrf5x.o: private CFLAGS += -USOFTDEVICE_PRESENT
endif
$(OBJECT_BUILD)/%.o: %.c $(PROFILE_STAMP)
	@echo CC $(notdir $<)
	@$(MKDIR) "$(dir $@)"
	@$(CC) $(CFLAGS) $(INC_PATHS) -MMD -MP -MF $(@:.o=.d) -c -o $@ $<

# Assemble files
$(OBJECT_BUILD)/%.o: %.S $(PROFILE_STAMP)
	@echo AS $(notdir $<)
	@$(MKDIR) "$(dir $@)"
	@$(CC) -x assembler-with-cpp $(ASFLAGS) $(INC_PATHS) -MMD -MP -MF $(@:.o=.d) -c -o $@ $<

# Link
$(BUILD)/$(OUT_NAME).out: $(PROFILE_STAMP) $(OBJECTS) $(LD_FILE) linker/nrf_common.ld linker/nrf52840_layout.ld | $(BUILD)
	@echo LD $(notdir $@)
	@$(CC) -o $@ $(LDFLAGS) $(OBJECTS) -Wl,--start-group $(LIBS) -Wl,--end-group
ifeq ($(OTAFIX_PACKED_CODE),1)
	@$(PYTHON) tools/pack_boot_code.py $@ $(OBJCOPY)
endif
	@$(SIZE) $@

#------------------- Binary generator -------------------

# Create the bootloader-only hex (no MBR or SoftDevice).
$(BUILD)/$(OUT_NAME).hex: $(BUILD)/$(OUT_NAME).out tools/patch_bootloader_manifest.py
	@echo Create $(notdir $@)
	@$(OBJCOPY) -O ihex $< $@
ifneq ($(MCU_SUB_VARIANT),nrf52)
	@$(PYTHON) tools/patch_bootloader_manifest.py $@
	@$(PYTHON) tools/patch_bootloader_manifest.py $@ --verify
endif

# MBR + bootloader hex. The old `_nosd` name meant "no SoftDevice", but was
# easily mistaken for "no SD card support"; `_mbr` names what is present.
$(BUILD)/$(OUT_NAME)_mbr.hex: $(BUILD)/$(OUT_NAME).hex $(MBR_HEX) tools/hexmerge.py
	@echo Create $(notdir $@)
	@$(PYTHON) tools/hexmerge.py -o $@ $<:0: $(MBR_HEX):0:
ifneq ($(MCU_SUB_VARIANT),nrf52)
	@$(PYTHON) tools/patch_bootloader_manifest.py $@ --verify
endif

# Bootloader self-update UF2 containing the MBR + bootloader.
$(BUILD)/update-$(OUT_NAME)_mbr.uf2: $(BUILD)/$(OUT_NAME)_mbr.hex lib/uf2/utils/uf2conv.py
	@echo Create $(notdir $@)
	$(PYTHON) lib/uf2/utils/uf2conv.py -f $(UF2_FAMILY_ID_BOOTLOADER) -c -o $@ $<

# merge bootloader and sd hex together
$(BUILD)/$(MERGED_FILE).hex: $(BUILD)/$(OUT_NAME).hex $(SD_HEX) tools/hexmerge.py
	@echo Create $(notdir $@)
	@$(PYTHON) tools/hexmerge.py -o $@ $< $(SD_HEX)

# Create a bootloader+SD package for standard Nordic Legacy DFU clients. A
# signed-only bootloader must never publish an unsigned package by accident.
ifeq ($(SIGNED_FW),1)
  ifeq ($(strip $(SIGNED_FW_KEY)),)
.PHONY: missing-signed-fw-key
missing-signed-fw-key:
	@echo "SIGNED_FW=1 requires SIGNED_FW_KEY=<private-key.pem> to generate or flash a DFU ZIP" >&2
	@exit 2

$(BUILD)/$(MERGED_FILE).zip: missing-signed-fw-key $(BUILD)/$(OUT_NAME).hex $(SD_HEX)
  else
$(BUILD)/$(MERGED_FILE).zip: $(BUILD)/$(OUT_NAME).hex $(SD_HEX) $(SIGNED_FW_KEY) tools/generate_signed_legacy_dfu.py
	@$(PYTHON) tools/generate_signed_legacy_dfu.py --nrfutil "$(NRFUTIL)" \
		--key-file "$(SIGNED_FW_KEY)" --expected-qx "$(SIGNED_FW_QX)" \
		--expected-qy "$(SIGNED_FW_QY)" --dev-type 0x0052 \
		--dev-revision $(DFU_DEV_REV) --bootloader $< --softdevice $(SD_HEX) $@
  endif
else
$(BUILD)/$(MERGED_FILE).zip: $(BUILD)/$(OUT_NAME).hex $(SD_HEX)
	@$(NRFUTIL) dfu genpkg --dev-type 0x0052 --dev-revision $(DFU_DEV_REV) $(if $(filter s113,$(SD_NAME)),--sd-req $(MOTA_SOFTDEVICE_FWID)) --bootloader $< --softdevice $(SD_HEX) $@
endif

#-------------- Artifacts --------------
$(BIN):
	@$(MKDIR) "$@"

ifneq ($(BOOTLOADER_ONLY_ZIP),)
copy-artifact: $(BUILD)/$(OUT_NAME)-bl.zip
endif
copy-artifact: $(BUILD)/update-$(OUT_NAME)_mbr.uf2 $(BUILD)/$(MERGED_FILE).hex $(BUILD)/$(MERGED_FILE).zip | $(BIN)
	@$(CP) $(BUILD)/update-$(OUT_NAME)_mbr.uf2 $(BIN)
	@$(CP) $(BUILD)/$(MERGED_FILE).hex $(BIN)
	@$(PYTHON) tools/package_release_dfu.py "$(BUILD)/$(MERGED_FILE).zip" "$(BIN)/$(MERGED_FILE).zip"
ifneq ($(BOOTLOADER_ONLY_ZIP),)
	@$(PYTHON) tools/package_release_dfu.py "$(BUILD)/$(OUT_NAME)-bl.zip" "$(BIN)/$(OUT_NAME)-bl.zip"
endif

#--------------------------------------
# Flash Target
#--------------------------------------

check_defined = \
    $(strip $(foreach 1,$1, \
    $(call __check_defined,$1,$(strip $(value 2)))))
__check_defined = \
    $(if $(value $1),, \
    $(error Undefined make flag: $1$(if $2, ($2))))

# erase chip
erase:
	@echo Erasing flash
	$(call FLASH_ERASE_CMD)

# Flash the compiled
flash: $(BUILD)/$(OUT_NAME)_mbr.hex
	@echo Flashing: $(notdir $<)
	$(call FLASH_CMD,$<)

# flash SD only
sd: flash-sd
flash-sd:
	@echo Flashing: $(SD_HEX)
	$(call FLASH_NOUICR_CMD,$(SD_HEX))

# flash MBR only
mbr: flash-mbr
flash-mbr:
	@echo Flashing: $(MBR_HEX)
	$(call FLASH_NOUICR_CMD,$(MBR_HEX))

# flash using uf2
flash-uf2: $(BUILD)/update-$(OUT_NAME)_mbr.uf2
	@echo Flashing: $(notdir $<)
	python lib/uf2/utils/uf2conv.py -f $(UF2_FAMILY_ID_BOOTLOADER) --deploy $<

# dfu with adafruit-nrfutil using CDC interface
dfu-flash: flash-dfu
flash-dfu: $(if $(BOOTLOADER_ONLY_ZIP),$(BUILD)/$(OUT_NAME)-bl.zip,$(BUILD)/$(MERGED_FILE).zip)
	@:$(call check_defined, SERIAL, example: SERIAL=/dev/ttyACM0)
	$(NRFUTIL) --verbose dfu serial --package $< -p $(SERIAL) -b 115200 --singlebank --touch 1200

# flash skip crc magic ( app valid = 0x0001, crc = 0x0000 )
#flash-skip-crc:
# nrfjprog --memwr $(BOOT_SETTING_ADDR) --val 0x00000001 -f nrf52
#	nrfjprog --memwr 0xFF000 --val 0x00000001 -f nrf52
#	nrfjprog --memwr 0x7F000 --val 0x00000001 -f nrf52

#------------------- Debugging -------------------

gdbflash: $(BUILD)/$(MERGED_FILE).hex
	@echo Flashing: $<
	@$(GDB_BMP) -nx --batch -ex 'load $<' -ex 'compare-sections' -ex 'kill'

gdb: $(BUILD)/$(OUT_NAME).out
	$(GDB_BMP) $<
