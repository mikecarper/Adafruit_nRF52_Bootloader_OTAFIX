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
channels.** The two applications use the same flash for different purposes.
Follow the [Companion backup and recovery steps](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md#saving-and-recovering-companion-records)
before switching. On MeshPocket, the bootloader upgrade
preserved all records. After the repeater test the original Companion
needed its custom channels and contact restored from the export.

For application updates, keep using the [file for your updater](../README.md#updating-an-application).
Standard builds accept unsigned Legacy and Secure ZIPs. Manual Bluetooth
entry with a valid application defaults to Legacy. Use `start ota secure`
on compatible MeshCore firmware for Secure DFU. USB serial takes a Legacy
ZIP and the mounted USB drive takes a UF2.

## LoRa application updates

The 23 standard nRF52840 profiles keep the 40 KiB bootloader allocation.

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
- **MeshTracker X1 and T1000-E.** Matching receivers can stage full
  applications and deltas in [external LittleFS](meshtracker-x1-qualification.md).
  The package must fit both the available space and the 1 MiB limit.
  Bootloader updates still use internal staging.

The current MeshCore receiver builder covers all 23 radio profiles.
On GAT562, use a receiver built with the GPS UART shutdown fix.
Earlier SD06 builds could stop responding after GPS discovery.
The Nordic PCA10056 DK profile requires a Semtech SX1262MB2DAS shield.
The [qualification record](qualification-2.4.25.md) distinguishes
receiver builds from hardware results.

Compatible receivers can approve signed or unsigned application packages.
Use a trusted source and verify the expected hash before approving an
unsigned update. The receiver checks signatures on signed packages.
Official bootloader mOTA bundles remain signed.
