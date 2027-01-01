# OTAFIX 2.4.26

This rebuild is in draft. The earlier 2.4.26 files used a different
slot format. Verify the SHA-256 from the new download manifest and check
for `MC2BANK1` on boards with A/B storage. An older final 2.4.26 cannot
install this rebuild as a newer LoRa bootloader update.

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

- Select the exact board and storage profile. The 32 standard profiles
  include the previous 23 plus GAT562 Mesh Watch 13, MeshPocket V2,
  Mesh Solar, RC52, T-Impulse Plus, T-Echo Card, MeshTiny, Muzi Base and
  Nano G2 Ultra. The additions have build and emulation coverage.
  Physical testing on those boards is still pending.
- The separate Wio-WM1110 Dev Kit archive requires SWD for initial
  installation. Choose one combined HEX for the desired application.
  The four choices share a single bootloader. ThinkNode M4 and M8
  remain pending.
- For Nordic DFU with the correct S140 installed, choose the board's
  **-bl.zip**. For supported LoRa bootloader updates use the signed
  **OTAFIX-2.4.26-bootloader-mota.zip** bundle and its updater.
  The separate recovery archive is for recovery procedures.
- Save the current application installer before a USB update. Without a
  free 40 KiB staging area, the installed loader can use the application
  region. If the radio stays in DFU, reinstall the matching application.
  Check `get bootloader.ver` for `OTAFIX2.4.26` after restart.

## Saved firmware

The 19 profiles with A/B support combine switching and LoRa OTA in
one loader. Switching also requires enough usable storage and matching
firmware. A matching Full Companion provisions B and imports an app-only
UF2 into A. Each switch saves the outgoing application and all its internal
settings up to the bootloader, compressing one page at a time. This includes
the entire 128 KiB settings region. The two snapshots reserve 1,664 KiB
plus storage overhead. A 1 MiB flash chip, such as the one on MeshTiny,
cannot hold the pair. The snapshots contain unencrypted private data.

A separate recovery record protects the slot map when a LoRa update
rewrites the Nordic settings page. Repeated updates and rollbacks can
reuse the journal. Finish any active trial before requesting a switch.

Back up both apps and provision a fresh pair. Earlier catalogs and
seven-page swaps cannot be imported. Use only compatible apps that
preserve the storage reservation. Read the [setup and recovery guide](whole-bank-switching.md)
and [board list and button instructions](tracker-firmware-switching.md).

On RAK3401 Auto, RAK4631 Auto and T-Echo Lite the USB drive retains
CURRENT.UF2 and a shorter INFO_UF2.TXT with version and board ID.
The website shortcut was removed on those profiles. T-Echo Lite now
pulses the active-low LEDs directly and keeps the e-paper display.
