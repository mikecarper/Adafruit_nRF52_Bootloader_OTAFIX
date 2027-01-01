# OTAFIX 2.4.26

[Download 2.4.26](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.26)
or use the [web flasher](https://mikecarper.github.io/meshfirmware/).
The [qualification record](qualification-2.4.26.md) separates tests on
physical radios from build and simulation results.

## What changes

A standard MeshCore repeater, room server or sensor can use S140 compression
and full removal with a compatible application that stages updates in internal
flash. This works for Full and Reduced builds carrying the
[board and role record](gp37-field.md#role-aware-receivers).
OTAFIX checks the recovery board, running application and incoming target.
It also accepts the previously paired SD06 target for each board.
An older ordinary app without the record keeps its previous capabilities.

| Active application storage | S140 behavior |
| --- | --- |
| Internal, compatible role record | Compression can create staging space. Full removal needs a matching return file. |
| External flash or microSD | Leave S140 installed. Use the external storage. |
| MeshTower V2 with adaptive firmware | Use microSD when available. Without usable media, the internal rules apply. Finish pending recovery on internal storage even if a card is inserted. |

**Back up the identity, settings, contacts and channels before changing
roles.** The packed copy can overwrite Companion ExtraFS records.
Bluetooth requires S140. Verify that S140 is restored and migration is
idle before upgrading the bootloader. Installing 2.4.26 alone leaves
the SoftDevice in place.

## Upgrade the bootloader

- Select the exact board and storage profile. The 23 standard profiles
  are the same as in 2.4.25. The lab profiles for Mesh Solar, MeshPocket
  V2, RC52, Wio-WM1110 and ThinkNode M4 are outside this release.
- For Nordic DFU with the correct S140 installed, choose the board's
  **-bl.zip**. For supported LoRa bootloader updates use the signed
  **OTAFIX-2.4.26-bootloader-mota.zip** bundle and its updater.
  The separate recovery archive is for recovery procedures.
- Save the current application installer before a USB update. Without a
  free 40 KiB staging area, the installed loader can use the application
  region. If the radio stays in DFU, reinstall the matching application.
  Check `get bootloader.ver` for `OTAFIX2.4.26` after restart.

## Saved firmware

All 13 standard profiles with A/B storage add an explicit paired mode.
A compatible app can save MeshCore in B and import a second application
in A. The loader exchanges the two internal settings volumes with a
restartable journal. Ordinary MeshCore slots continue to share settings.
See [switching applications](tracker-firmware-switching.md) for storage
requirements, four-tap return to B, and X1 and T1000-E instructions.

On RAK3401 Auto, RAK4631 Auto and T-Echo Lite the USB drive retains
CURRENT.UF2 and a shorter INFO_UF2.TXT with version and board ID.
The website shortcut was removed on those profiles. T-Echo Lite now
pulses the active-low LEDs directly and keeps the e-paper display.
