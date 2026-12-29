# OTAFIX 2.4.25 candidate

**Unpublished. Requalification is in progress for the expanded S140 changes.** [2.4.22 is the stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).
Versions [2.4.23](release-2.4.23.md) and [2.4.24](release-2.4.24.md)
were withdrawn. Neither is an upgrade prerequisite.

## Upgrading from 2.4.22, 2.4.23 or 2.4.24

If you already installed 2.4.23 or 2.4.24, keep it in place until the
2.4.25 release is available. Upgrade directly using your board's file.
The [automated T096 bench tests](qualification-2.4.25.md#expanded-s140-candidate)
upgraded directly from all three versions to the expanded candidate.
The Companion application, identity, settings and channel records survived
each upgrade. No intermediate release was needed.

While running 2.4.23, use ordinary codec 2 deltas. On 2.4.24, leave S140
intact for Upkr packages of 4,096 bytes or less on RAK3401 Auto and
Heltec T096. On a paired SD06 repeater, check that `ota resident`
reports `resident=s140 loan=off` before starting the update.

Back up your identity, settings, contacts and channels. Keep the application
installer for your exact board available. Legacy bootloader DFU and
[bootloader UF2](release-2.4.22.md) can use application flash when there
is no separate 40 KiB slot. If the device stays in DFU, reinstall the
matching application and check its settings.

For **all 23 standard boards**, use the exact board's **bootloader-only
`-bl.zip`** for Nordic bootloader DFU. Keep the matching S140 version
installed. Reserve the combined HEX for initial wired programming.
Restore a removed stack before upgrading the bootloader. The installed
loader chooses the staging location. Earlier builds on MeshTracker X1
and GAT562 used application flash when no separate 40 KiB slot was
available. Reinstalling the saved applications restored normal operation.
The updated candidate can reuse part of a verified duplicate SD06 copy
after S140 is restored. [USB tests on both boards](qualification-2.4.25.md#usb-staging-on-meshtracker-x1-and-gat562)
preserved the original applications once the fix was installed.

**Switching from Companion to an SD06 repeater can erase contacts and
channels.** On boards with internal ExtraFS, local S140 compression
erases all 100 KiB used for those records, even with a nearly empty
contact list. Restoring S140 does not restore Companion data.
Follow the [Companion backup and recovery steps](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md#saving-and-recovering-companion-records)
before switching. On MeshPocket, the bootloader upgrade
preserved all records. After the repeater test the original Companion
needed its custom channels and contact restored from the export.
The Linux restore tool recovered the contact and both channels, but the
contact's last-modified timestamp changed. At meshfirmware `8309d97`,
both Linux and the browser omit that timestamp during restore. The
[MeshPocket retest](qualification-2.4.25.md#companion-restore-retest)
verified both clients with [meshfirmware `4c38451`](https://github.com/mikecarper/meshfirmware/commit/4c38451).
Use a client containing that fix for timestamp recovery.
On the [T1000-E](qualification-2.4.25.md#t1000-e-s140-730-over-usb-and-lora),
channel slot 1 also needed restoring after the internal SD06 test. All
40 channel slots matched the backup after reboot. The subsequent
[QSPI receiver test](qualification-2.4.25.md#lora-storage-bench-tests)
preserved all 40 slots without a restore.

For application updates, keep using the [file for your updater](../README.md#updating-an-application).
Standard builds accept unsigned Legacy and Secure ZIPs. Manual Bluetooth
entry with a valid application defaults to Legacy. Use `start ota secure`
on compatible MeshCore firmware for Secure DFU. USB serial takes a Legacy
ZIP and the mounted USB drive takes a UF2.

## LoRa application updates

The 23 standard nRF52840 profiles keep the 40 KiB bootloader allocation.

- **External storage.** Leave S140 installed for LoRa application updates
  on boards with external flash. T1000-E and MeshTracker X1 use a file
  on [external LittleFS](meshtracker-x1-qualification.md). Check for
  `QSPI LittleFS` in `ota qspi` and `QSPI store:1024K` in `ota self`.
  The package must fit the free space and the 1 MiB file limit.
  Tracker bootloader updates still use internal staging. Companion
  contacts and channels can also be stored internally.
- **Dedicated flash and optional media.** T-Echo, T-Echo Lite, ThinkNode
  M1 and M6, SenseCAP Solar P1, Wio Tracker L1, XIAO nRF52840 BLE and
  PCA10056 use raw QSPI. The RAK Auto boards and MeshTower V2 SD select
  compatible media at runtime. Check the selected store before starting
  a transfer. The remaining ten boards use internal staging.
- **Trial startup.** Let the application confirm the update before
  rebooting for diagnostics. In the [RAK4631 retest](qualification-2.4.25.md#lora-storage-bench-tests)
  we waited for 30 seconds of application uptime. For radios with
  emergency power management, use a receiver with the
  [trial confirmation fix](https://github.com/mikecarper/MeshCore/commit/b466a671d).
- **Smaller deltas.** [Upkr](upkr-deltas.md) compresses in-place application
  patches on supported storage. Use codec 3 only with a compatible sender,
  receiver and loader. An older MeshCore application can report the loader's
  `codecs=0xd` without supporting Upkr itself. Upgrade that application
  first using an ordinary codec 2 delta or another supported method.
- **Local compression.** The standard loader on each board includes
  [SD06 support](gp37-field.md#standard-bootloaders). An internal-flash
  receiver reporting `MCRFPK06` can borrow 48 KiB of flash and 20 KiB of RAM.
  The nRF52 compresses S140 on the radio and verifies a recovery copy before
  lending any pages. The loader preserves an approved single-page Upkr
  update and restores Bluetooth locally after the update.
- **Full removal.** A newer paired receiver can explicitly remove S140
  and use all 37 or 38 pages plus 20 KiB of RAM. Bluetooth, including
  BLE DFU, remains unavailable across resets until S140 is reinstalled.
  The paired receiver and loader check the exact board and pinned stack.
  Return archive signing is optional. A signed file must verify against
  a key enrolled on the receiver.
  Prepare and verify the return archive and wired recovery access first.
  Only use the enhanced receiver after the loader has been upgraded.
  The limit including EndF is 696 KiB for S140 6.1.1 and 688 KiB for 7.3.0.

The [MeshCore receiver builder](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md#receiver-builds)
selects the storage profile for each board. Use a paired SD06 application
only on internal storage. Earlier SD06 bench images for fixed-flash
boards bypassed the external store.
On GAT562, use a receiver built with the GPS UART shutdown fix.
Earlier SD06 builds could stop responding after GPS discovery.
The Nordic PCA10056 DK profile requires a Semtech SX1262MB2DAS shield.
The [qualification record](qualification-2.4.25.md) distinguishes
receiver builds from hardware results.

Compatible receivers can approve signed or unsigned application packages.
Use a trusted source and verify the expected hash before approving an
unsigned update. The receiver checks signatures on signed packages.
Official bootloader mOTA bundles remain signed.
