# OTAFIX 2.4.13

The source tag is `v0.11.0-OTAFIX2.4.13` and the packed bootloader version
is `0x02040DFF`.

[Download OTAFIX 2.4.13](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.13)

## Changes

- The MeshCore wired data lock covers bootloader USB recovery. With a compatible
  application that reports `app+DFU`, a wired recovery request selects BLE DFU.
  Wireless admin can unlock the device and reboot to restore wired access.
- The combined RAK4631 profile supports application rollback with compatible
  MeshCore firmware and an external backup. A healthy application confirms the
  trial. A stalled trial can restore the verified backup.
- Standard nRF52840 images support Secure and Legacy BLE DFU alongside USB
  recovery. The default configuration accepts signed and unsigned application
  packages. A configured public key enables signature verification. Official
  bootloader mOTA packages remain signed.
- `CURRENT.UF2` exports the installed application and SoftDevice. With the same
  SoftDevice installed, copy the saved backup onto the recovery drive as a new
  file such as `UPDATE.UF2`. Standard images populate `INFO_UF2.TXT` and
  `INDEX.HTM`.
- MeshTracker X1 uses the `X1INT_DFU` identity with S140 7.3.0 and internal
  staging. Use an application that supports the matching update handoff.
- The Wio Tracker L1 family shares one download. A Pro 1W already using
  `WTLP_DFU` needs the documented local USB migration before using `WTL1_DFU`
  LoRa packages. The Heltec T114, T-Echo Lite, and RAK3401 Auto check for an
  optional display during bootloader recovery.
- Compatible Seeed XIAO nRF52840 and XIAO Sense devices can migrate to one
  shared image. Follow the identity-specific migration instructions for
  older LoRa receivers.

## Downloads

- 24 normal profiles with exact-board UF2, combined SoftDevice/bootloader
  DFU ZIP and SWD HEX files. Use the [download manifest](bootloader-download-manifest.md)
  for profile selection and checksums.
- `OTAFIX-2.4.13-bootloader-mota.zip` contains 24 signed LoRa bootloader
  packages with checksums and an inventory.
- `OTAFIX-2.4.13-R_recovery.zip` contains 29 recovery profiles. Use the
  bridge for the installed identity when a migration requires one.

## Qualification

All 40 source profiles built locally. Ten hardware-pending profiles, including
Heltec RC52 and Muzi Base, are excluded from downloads. Physical update tests
on T-Echo Plus and the Minew e-paper carrier and the Wio L1 Pro 1W migration
remain pending. Physical display detection on the T114 and T-Echo Lite
remains unqualified on this release image.

The exact release image on the Mercerwood RAK3401 passed mounted USB
enumeration, application and SoftDevice readback against SWD, and restore
from a new UF2 file. The CDC transport acknowledged a no-write probe.
The wired lock selected Legacy BLE DFU. Wireless unlock restored USB
access and the original application and SoftDevice matched readback.

On the earlier `7d98ed5` qualification build, a combined RAK4631 on
header-wired W25Q16 confirmed a healthy application and restored the original
application after a deliberately stalled trial. The original application and
SoftDevice matched readback. Physical rollback on RAK15002 microSD and other
NOR layouts, card removal, and deliberate power loss during rollback remain
unqualified. The Mercerwood bench has no RAK15002 and uses ganged USB power.

See the [board and variant inventory](../supported_boards.md),
[RAK4631 qualification](rak4631-all-in-one-qualification.md), and
[MeshTracker X1 qualification](meshtracker-x1-qualification.md).
