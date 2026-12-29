# OTAFIX 2.4.25 candidate

**Unpublished.** [2.4.22 is the stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).
Versions [2.4.23](release-2.4.23.md) and [2.4.24](release-2.4.24.md)
were withdrawn. Neither is an upgrade prerequisite.

## Upgrading from 2.4.22, 2.4.23 or 2.4.24

If you already installed 2.4.23 or 2.4.24, keep it in place until the
2.4.25 release is available. Upgrade directly using your board's file.
There is no need to go back to 2.4.22 first. Both direct upgrades
[passed on a Heltec T096](qualification-2.4.25.md#previously-installed-2423-and-2424)
with the application and settings intact.

While running 2.4.23, use ordinary codec 2 deltas. On 2.4.24, leave S140
intact for Upkr packages of 4,096 bytes or less on RAK3401 Auto and
Heltec T096. On a paired SD06 repeater, check that `ota resident`
reports `resident=s140 loan=off` before starting the update.

Back up your identity, settings, contacts and channels. Keep the application
installer for your exact board available. A bootloader UF2 can use application
flash [when there is no separate 40 KiB slot](release-2.4.22.md). If the
device stays in DFU, reinstall the matching application and check its settings.

**RAK3401 Auto and Heltec T096** need the exact board's **bootloader-only
`-bl.zip`** for Nordic bootloader DFU. Keep S140 6.1.1 installed. These
loaders reject DFU packages containing a SoftDevice. The combined HEX is
for initial programming.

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
- **RAK3401 Auto and T096.** A [paired receiver](gp37-field.md#standard-bootloaders)
  reporting `MCRFPK06` can temporarily use another 48 KiB of flash and
  20 KiB of RAM by compressing S140 locally. Install a compatible SD06
  loader before using this receiver. On 2.4.22, keep an ordinary receiver
  for LoRa updates. The paired receiver's application limit is
  696 KiB including the EndF trailer. The loader now preserves an approved
  Upkr package of up to 4,096 bytes during the handoff with S140 compressed.
  Keep power connected through installation and stack restoration.
- **MeshTracker X1 and T1000-E.** Matching receivers can stage full
  applications and deltas in [external LittleFS](meshtracker-x1-qualification.md).
  The package must fit both the available space and the 1 MiB limit.
  Bootloader updates still use internal staging.

Compatible receivers can approve signed or unsigned application packages.
Use a trusted source and verify the expected hash before approving an
unsigned update. The receiver checks signatures on signed packages.
Official bootloader mOTA bundles remain signed.

See the [qualification record](qualification-2.4.25.md) for the comparison
with 2.4.22 and the limits of the tests.
