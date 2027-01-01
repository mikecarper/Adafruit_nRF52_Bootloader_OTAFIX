# App switching and LoRa OTA on nRF52840

One standard OTAFIX image per supported external-storage board contains
both the LoRa update engine and the A/B switcher. Check for `MC2BANK1`
before setup. The earlier 2.4.26 build has a different slot format.
USB and Bluetooth DFU and the board's existing mOTA update paths remain
available. Restore S140 before switching applications on a board that can
temporarily reclaim its pages. A pending LoRa trial or rollback takes priority.

Use a fresh pair. The `MC2BANK1` format replaces the experimental
`MC2SLOT1` catalogs, DEFLATE slots, seven-page swaps and Bluetooth
slot trials. There is no automatic import. Back up data before changing
formats. Switching from idle DFU and LoRa rollback are separate operations.

## What moves

The loader restores bytes from the end of S140 up to, but excluding, the
bootloader at 0xF4000. The start is 0x26000 (824 KiB) or 0x27000 (820 KiB).
This includes the old 0xD3000 journal page, 100 KiB at 0xD4000 and the
28 KiB primary settings at 0xED000. Nothing is added twice. The first
guest install starts with erased bytes after its UF2. On later switches
each app gets its own last saved contents. No files are interpreted.

Both apps must target the same board, radio wiring and installed S140.
A UF2 family ID, filename or successful round trip cannot prove that.
The snapshot does not include external data, UICR, the MBR, S140 or the
bootloader. Guest firmware that reformats or writes to the reserved
external space can destroy a slot. The assignments are not a sandbox.
Treat removable media as containing private settings and keys. The
snapshots are not encrypted.

The map reserves 416 blocks of 4096 bytes (1,664 KiB), plus filesystem
overhead or a raw NOR allocation marker. Each block includes a 16-byte
allocation tag. Each slot has one header block and 207 payload blocks,
enough for 206 incompressible pages. Reservation size is fixed. On a
switch, the loader encodes each page directly into a stream of blocks.
It omits erased pages, uses run-length compression only when smaller,
and skips writes of identical blocks. Initial guest upload uses literal
pages and an implicit erased tail. No full-bank RAM buffer is needed.

## Updating a paired radio

Use the normal LoRa OTA procedure in a receiving application such as a
Keymind repeater. A Full Companion can serve LoRa updates to peers. It
also provisions the pair via USB. A different application must implement
its own compatible receiver to initiate an update. Applying a LoRa package
keeps the current slot selected. Its updated app and settings are saved
together on the next switch. The other slot stays untouched.

On raw NOR the first part of the chip holds the LoRa package. With a
2 MiB chip there are 380 KiB left after reserving the two banks and their
marker. Use a delta that fits this space. Larger chips allow larger packages.
When a separate rollback image would exceed this space, the receiver can
use the obsolete external payload of the active bank. The loader checks
the rollback image against the running app before installing and reads
past each block's ownership tag. An unconfirmed LoRa trial prevents slot
switching. SD and filesystem storage also need space for their update files.

## Installation

Use a backed-up bench radio. Changing the bootloader or switching apps
writes flash. Have wired recovery available. Start with a clean reservation
area, an empty journal page at 0xD3000, and room for the entire allocation.
Setup refuses to overwrite an existing reservation.

1. Select the exact board from the rebuilt 2.4.26 files. Verify its
   SHA-256 against the matching `bootloader-manifest.json`. The version
   string alone cannot identify this rebuild. An earlier 2.4.26 install
   cannot take this build as a newer LoRa bootloader update.

2. Install the matching whole-bank loader using the board's usual supported
   DFU path. In MeshCore, build and install the matching Full Companion as B.

   ```sh
   bash build.sh build-firmware MeshTracker_X1_companion_radio_full \
       --firmware-version v1.19.0.3-dual --profile cascade \
       --radio-preset usa-cascade-fixed --standard
   ```

   For RAK4631 use the SD build for RAK15002, or set MESHCORE_SLOT_NOR=1
   for add-on NOR. Use the RAK3401 NOR configuration on that board.
   MeshTower V2 uses SD. Keep the same storage installed. Setup creates
   MCBANKS.BIN on SD, uses one-block files under /mc_fw_slots on LittleFS,
   or uses reserved NOR extents. Do not move, defragment, edit, truncate
   or delete these files. T1000-E requires a blank chip or enough erased
   space within its existing firmware reservation. A smaller existing
   partition is refused to protect Reader data.

3. From this repository, inspect an app-only nRF52840 UF2 and the connected
   Companion. Use Python with pyserial. Confirm the exact board and guest
   storage use independently. Board IDs can be shared by several models.

   ```sh
   python tools/whole_bank.py guest.uf2 --port /dev/ttyACM0
   ```

   To write the guest, add `--stage-for 0x28860057` for the X1 example,
   substituting the checked board ID. Leave power connected until staging
   finishes. A partial first upload can leave a reservation that needs
   manual recovery. The installer never silently reuses or erases it.
   An occupied setup page can contain old app data even when its first
   word is erased. Back up and identify the contents before any cleanup.

4. Enter USB DFU. Use the flasher's **Start firmware from USB DFU** control
   to choose A. The first switch saves the entire live B bank, verifies both
   copies and installs A. Enter DFU again and choose B to return. On boards
   with a configured user button, four taps within two seconds while USB DFU
   is idle request B. See [DFU controls](serial-dfu-exit.md). Opening the
   DFU drive alone does not switch apps. Flashing another UF2 is a new
   installation and can replace the descriptor.

## Recovery and tests

The loader validates allocation tags, the sector map, both headers,
application vectors and both expanded SHA-256 digests before an internal
erase. A pending intent is appended in unused space after Nordic's
settings in the 0xFF000 page. A verified temporary copy in the first
application page protects the intent across settings-page erasure.
The new settings are sealed against the executable length only after
readback of the restored bank, so later settings changes do not break
normal boot. An interrupted restore revalidates and resumes on reset.
A missing or damaged medium can require DFU recovery. A torn external
erase that destroys an allocation tag fails closed. Never force reuse of
an unrecognized block.

During LoRa OTA the loader invalidates the app without erasing the map.
Before the first application write it checks that a recovery record will
fit outside the image and the delta workspace. It uses unused space after
the rollback header, with a second entry for rollback. Without a rollback
journal it requires a completely erased staging page at 0xD3000 or
0xEC000. If neither location is safe, the loader refuses the install.

An app can replace the 92-byte rollback record while retaining both old
entries in the rest of that page. At the start of the next update, the
loader verifies the READY record, the current app and the external backup.
It then clears stale entries and verifies the rewritten page before changing
the phase to INSTALLING. A pending rollback never recycles its journal.

After verifying the new image, the loader writes the slot map, active
slot, snapshot digests, image size and image SHA-256 to the journal.
It writes the commit marker last. Only then can it erase 0xFF000.
After a reset, it checks the record CRC and hashes the installed image
before restoring the map and Nordic boot settings. The loader writes the
valid application word last and then retires the record. Recovery can
itself be interrupted and repeated. An earlier interruption during patching
can still require ordinary LoRa rollback or DFU. Keep power connected.

Run the integrated SD and NOR tests, then exercise a guest and matching
Companion UF2 on Linux without flashing.

```sh
make -C test check-whole-banks
python test/whole_bank_integration.py ../MeshCore guest.uf2 companion.uf2
```

This uses the real Python uploader, Companion receive code and bootloader
engine with simulated I/O. It tests both S140 boundaries, media selectors,
power interruption, rejected records and multi-switch byte comparisons.
The MeshCore LittleFS test is `python test/test_x1_boot_slot_files.py`.
Neither test exercises real flash timings, buttons, power rails or guest
software behavior on a physical board.

## Bench results for the 2.4.26 development loader

These tests used local development builds. All three versions below
contain both the LoRa installer and the A/B switcher. The production
packages exclude the reset and recovery instrumentation.

On 2027-01-01 a MeshTower V2 with microSD ran a Full Companion in slot B
and a Full repeater in slot A. A GAT562 served the deltas over LoRa.
The bench used USB DFU for slot requests. When a test node is in emergency
sleep, check `get power.emergency` and use `set power.awake 30` for the
maintenance window. Verify the temporary radio on both ends before starting.

- Test 0x02041A1D forced a processor reset immediately after erasing
  0xFF000 on the 20-block update 80445752. Recovery reopened USB DFU
  with a verified 704568-byte app, CRC32 386B08B6. The unconfirmed install
  rolled back to E9C3A69E929CFA4B. This exercised the reset path, with
  USB power still connected.
- The following install exposed retained entries from both commits. It
  entered Bluetooth DFU with the previous app intact. A one-off bench
  recovery build (0x02041A1F) checked the reservation owner, saved map
  and installed image before recovering the radio. The original pairing
  remained in use. Neither instrumented build belongs in release packages.
- The uninstrumented loader 0x02041A20 installed 80445752 over LoRa,
  reporting DBBF3788563FC8D5. It then installed F635FEBB over LoRa,
  reporting 7255427A5F2CCE85. Both reported apply result 0xB8 and
  retained the repeater's identity, frequency, preamble, TX power and
  repeat setting. USB DFU switched from A to B and back to A without
  reprovisioning. The Companion matched its original identity and 40
  channels. The updated repeater returned with CRC32 CE186309. Allow
  about 90 seconds per switch on this board and card.

The SD and QSPI host tests interrupt the settings commit and its recovery
at 112 points, including partial writes, partial erases and a second cut
during recovery. They also replay three successive update and rollback
cycles with a new READY record over old checkpoint bytes. The separate
switch test covers 224 simulated interruptions. These tests do not qualify
other board designs or physical brownouts.
