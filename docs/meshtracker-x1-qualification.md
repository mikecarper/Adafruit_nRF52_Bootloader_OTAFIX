# MeshTracker X1 and T1000-E update storage

[Current release and downloads](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

For USB installation in either direction and the limits of saved slots, see
[switching between MeshCore and Meshtastic](tracker-firmware-switching.md).

## LittleFS application updates in standard source builds

Matching MeshCore LoRa receivers stage approved application updates in
`/.meshcore-update.mota` on the 8 MiB GD25Q64. The X1 loader advertises
`MCX1OTA1` and reads the whole-chip LittleFS v1 volume. The T1000-E loader
advertises `MCT1OTA1` and reads the existing Reader volume starting at
0x3000. Its two saved firmware slots and scratch extent keep their raw
layout. Both loaders read the file without writing to external flash.

Check `ota qspi` and `ota self` on the receiver. The 1 MiB limit applies
to the container. Actual capacity depends on free space in the filesystem.
The app checks the board and package, including the signer for signed
updates, before a one-time software-reset handoff. The loader validates
the file chain and digest before applying a full image or an exact-base
delta. Older loaders keep internal staging.
Bootloader updates retain the original internal identity on both boards.

Host tests cover fragmented files, bad metadata and invalid reset reasons.
Both trackers passed [full and delta LoRa installs](qualification-2.4.23.md#signed-lora-updates-on-the-trackers)
on the Mercerwood bench. The X1 retained both saved firmware files.
The T1000-E retained a Reader file and a saved image in raw storage.
Use a matching MeshCore build that rechecks full-image support after
`ota cancel` when retrying a transfer.

## Original X1 profile

OTAFIX 2.4.13 includes MeshTracker X1 in the normal, recovery and signed
bootloader mOTA inventories. The profile retains the factory USB identity
and uses internal staging. Local testing covers Linux BLE application DFU
and wired application preservation.

The matching MeshCore Repeater and Room builds use the internal OTA staging
profile. Existing external-staging X1 applications cannot supply this handoff.
The X1 bootloader includes both its legacy package receiver and the verified
app-prepared `MOTARAW1` receiver by default. It does not require the raw path
when upgrading from existing X1 firmware.

## Confirmed contracts

- The manufacturer [MeshCore installation guide](https://wiki.seeedstudio.com/sensecap_meshtracker_x1_meshcore/)
  documents native USB/UF2, a real button-plus-USB entry sequence, and serial
  bootloader installation. Its [factory bootloader ZIP](https://files.seeedstudio.com/wiki/SenseCAP/Meshcore/MeshTrackerX1/Bootloader.zip)
  has CF2 USB identity **2886:0057** and board ID
  `nRF52840-MeshTracker-X1-v1`. This port preserves those identities.
- [MeshCore PR 3112](https://github.com/meshcore-dev/MeshCore/pull/3112) and
  [Meshtastic PR 10834](https://github.com/meshtastic/firmware/pull/10834)
  agree on red/green/blue LEDs **P0.03/P0.24/P0.28**, active high, and user
  button **P0.06**, active high with a pulldown. Red/green provide the ordinary
  bootloader status LEDs; blue is not touched. The existing common button
  implementation already supports active-high pulldown controls.
- A board-only held-button policy first probes USB using the existing bounded,
  serviced VBUS-settling/host-enumeration wait. A USB host gets UF2/CDC; no VBUS
  falls back to BLE after the 3-second settling bound, and a charger/no host
  falls back after the enumeration timeout. Explicit BLE, serial/UF2 and
  double-reset requests retain precedence. Non-X1 boards keep their existing
  policy; a one-shot cold VBUS read is deliberately avoided.
- The MeshCore board uses **S140 7.3.0**, application base `0x27000`. This port
  selects that SoftDevice version in both build systems, not the default 6.1.1.
  The existing v7 host apply tests exercise this application base.

## Deliberate storage and GPIO limits

The released 2.4.13 profile has `MOTA_INTERNAL_BOOTLOADER_UPDATE` only. It supports signed
bootloader self-updates and exact-base application deltas subject to the
internal workspace and retained-RAM limits. It does **not** support full
application mOTA images and does not advertise or probe QSPI.

The X1 physically has external flash. [MeshCore PR 3139](https://github.com/meshcore-dev/MeshCore/pull/3139)
supplies its pins and P0.15 flash enable, but its full boot-time rail contract
is not yet independently verified. Internal staging avoids that dependency
without asserting that the device lacks flash. A later external-storage port
needs its own compatibility decision; `X1INT_DFU` binds this profile's mOTA
identity to the internal layout. The name remains unchanged by promotion, so
existing exact-profile test images and future updates do not acquire a new
target identity. USB board ID is `0x28860057`, mOTA target `0xCDDA9FF9`.

In 2.4.13 there are no peripheral GPIO hooks. The flash rail and flash pins, GNSS,
sensors, RTC, haptic driver, buzzer, radio reset and charge/status inputs remain
undriven at reset. This limits speculative electrical behavior; it does not
prove that the product power controller will remain awake throughout DFU.

## Switching and LoRa updates

The combined loader uses [whole-bank switching](whole-bank-switching.md)
and retains the X1 and T1000-E LittleFS LoRa staging readers. The loader
writes only to verified, preallocated bank blocks when saving a snapshot.
Qualify on battery and USB with existing data and an interrupted switch.

## Earlier experimental slot readers

Earlier X1 test builds exposed `MC2SX1L1` alongside `MC2SLOT1`. A saved-slot
request or an external update handoff powers the GD25Q64 rail on P0.15.
The bootloader checks JEDEC
ID C8 40 17 and follows the saved LittleFS v1 file's 4 KiB block chain. It checks
the complete image hash against the internal record before the first application
erase, then verifies the installed bytes. The external device is read-only in
the bootloader. The normal LoRa staging identity stays `X1INT_DFU`.
[Seeed hardware diagram, page 4](https://files.seeedstudio.com/Bazaar/product_pdf/100019795.pdf#page=4)

The T1000-E has a separate `MC2ST1E1` reader. Its rail is P1.13. It recognizes
an application-provisioned raw store using the 16-byte `MCT1SLOT1GD25Q64` marker,
the otherwise erased first 8 KiB and the slot starts at 5, 6 and 7 MiB. The
application preserves both published slots while saving a new generation.
[T1000-E flash pin map](https://github.com/lyusupov/SoftRF/blob/e25313547f49654e4c23336ac08a6865e78d784b/software/firmware/source/SoftRF/src/platform/iomap/Seeed_T1000E.h#L65)

Earlier packed builds also exposed `MC2X1DZ1` (X1) or `MC2T1DZ1` (T1000-E).
The application may store independent 2 KiB DEFLATE blocks, keeping individual
blocks raw when compression would increase their size. X1 uses an ordinary
LittleFS file. On a newly provisioned T1000-E, the `MCT1SLOT2GD25Q64` marker
records the three equal, page-aligned extent sizes at the end of the chip.
Each extent begins with the length of its stored stream. Both readers check
the complete decoded image hash before copying any firmware page.

The host tests exercise both readers and interrupted page copies. Physical
qualification still needs a slot switch on battery and on USB with existing
user data, followed by a power interruption during a switch and recovery.

## Linux Legacy BLE application updates

For the internal-staging X1, use the Linux updater's expected name
`X1INT_DFU` and model `MeshTracker X1` with the exact BLE address and
application ZIP SHA-256. There is no bootloader update required for this fix.
The client handles the shortened `X1INT_DF` advertisement and the cached
`X1_OTA` name, but verifies the connected device's model and live Legacy DFU
revision `0x0008` before writing. The buttonless application reports `0x0001`
and is not a firmware-transfer target. The aliases are not enabled for
SoftDevice/bootloader recovery ZIPs.

With an authenticated Companion handoff, BlueZ may keep the Companion's
ordinary advertising name until the bootloader connection is established.
For X1 application packages only, an exact address and advertised Legacy
service permit a read-only connection even when the scan name is stale. This
path cannot begin transfer until BlueZ reports the full `X1INT_DFU` name on
that connected device, and the live model and revision checks also pass.

On 2026-11-23 the sealed X1 passed that discovery path both with writes
blocked and with a complete, application-only update. The target acknowledged
all 628,892 bytes and validated the image; the same physical USB device came
back as Companion `03214a16` with the preview.2 bootloader unchanged. This
does not qualify phone or browser Bluetooth update behavior.

## Physical LoRa bootloader updates on 2026-11-23

The same sealed X1 on Mercerwood ran the matching S140 v7 Repeater application,
installed through USB serial DFU with the bootloader left in place. Signed
40-block bootloader packages were downloaded from a separate sender over
LoRa. The test used local USB commands to confirm installation. With the exact
version/hash staged, the device refused an untrusted signer and an incorrect
operator hash before rebooting.

The test upgraded preview.2 to a local preview.3 build using the legacy
package, then upgraded preview.3 to a local preview.4 build using app-prepared
raw staging. Installed CRCs matched both candidates (`A85F96DA`, `3B573D16`),
and the second upgrade reported successful MBR handoff (`C8`). The X1 returned
to the same application digest (`F5EF2B18`) after each upgrade. The ephemeral
test signer was removed and the radios' original transmit powers and normal
radio modes were restored. No interruption was induced during the hardware
MBR write; rejection and replay tests use the host simulator.

An application-only serial DFU then booted the Room build. It reported the
exact Room OTA target `E87DA657`, the same installed preview.4 CRC
(`3B573D16`), and an empty signer allowlist. This was a Room startup and
identity check, not a second physical Room bootloader self-update.

## Physical regression checklist

For future local hardware validation, capture the exact production hardware
revision, factory USB descriptor and
`INFO_UF2.TXT`, then verify cold USB entry, button-plus-USB entry, BLE entry,
timeout-to-application and operation with and without USB power. Confirm that
the product's power/reset controller does not interrupt lengthy USB, BLE or
LoRa updates without additional GPIO servicing. Verify all untouched rails
and recovery behavior against the schematic/measurements.

Future hardware coverage should add application exact-base delta apply,
wrong-base and cross-board rejection, and interrupted apply/recovery.
No mOTA handoff from an external-staging application is compatible with
this profile.
Preserve identity/settings and perform the ordinary
[hardware checks](meshcore-hardware-coverage.md#hardware-checks-before-promotion)
when testing hardware.

## Source verification on 2026-11-11

Fresh CMake builds pass for X1 and the required T096/T114 display variants
with Arm GNU 15.3.Rel1, using explicit test version `0x02040CFE`.
X1 uses 38,450 of 40,784 executable flash bytes, including the flash load
of initialized RAM, and emits a CRC-verified 40 KiB image with
`X1INT_DFU`, S140 FWID `0x0123`, application base `0x27000` and layout ABI 1.
Its native USB bootloader-update UF2 is also generated and the production
image validators accept the exact built binary.

The X1 host suites compile production apply/self-update code and pass, covering internal
and authenticated hybrid deltas, full-application rejection, exact identity,
SoftDevice/layout checks, scratch faults, interrupted apply and MBR handoff.
Release/coverage regressions verify that X1 is no longer pending, retains its
exact mapping and cannot acquire a download unless all real release assets
exist. These are build/host checks, not a local hardware-test report.
