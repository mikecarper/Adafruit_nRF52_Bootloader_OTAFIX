# OTAFIX 2.4.16

This release candidate uses packed version `0x020410FF`.

## Updating a radio

Back up your settings and keep a copy of the application for your exact board.
For a radio on 2.4.15 or earlier, use a supported wired update or an existing
compatible LoRa bootloader update. The older Secure Bluetooth service only
accepts applications.

Once the standard 2.4.16 bootloader is installed, a compatible flasher can
send future bootloader updates over Nordic Secure DFU. The radio checks
the board, SoftDevice, layout, version, image integrity and staging space.
Use USB if there is insufficient space. Keep the radio powered through the
restart and check the installed version afterward.

The standard edition still accepts unsigned applications. It supports Legacy
and Secure Bluetooth DFU, USB serial and UF2. The optional signed-only
edition requires an owner key and omits UF2 writes. Pair its template with
the standard package for the same board and version before installation.

XIAO nRF52840 BLE and Sense share [one standard download](../README.md#seeed-xiao-nrf52840-and-sense).
An updated Sense reports USB `2886:0044`. If an older Sense loader rejects
the UF2, use the serial DFU ZIP for the shared profile.

## Saved firmware slots

With compatible MeshCore firmware, both A and B can use [compressed
storage](../README.md#compressed-ab-storage) on supported external flash or SD.
Keep the card installed through restart. The bootloader verifies the original
image before replacing the application. The full image still needs to fit in
internal flash. Existing uncompressed images remain readable.

## If a transfer stops

- **Bluetooth** leaves a progressing transfer alone. After 60 seconds
  without progress, the loader drops a stalled connection. Reconnect with
  the same package. Secure DFU can resume an object when the offset and
  checksum match. Legacy DFU restarts the transfer.
- **USB** can take over after a separate 60-second Bluetooth reconnect
  window when a cable is pending and wired updates are enabled. If the
  host cannot enumerate the radio, recovery can return to Bluetooth.
  The overall idle timeout remains 12 minutes.
- **Cancel update & restart** is available after reconnecting to a Secure
  Bluetooth transfer that stopped before erase, with a valid app still present.
  For USB, opening Advanced options checks the selected DFU port automatically.
- **Details** shows the installed profile, storage support, SoftDevice and
  last update outcome. Exact profile matches narrow recovery choices. Shared
  hardware still needs confirmation. Power loss can clear the report.
- **Start current firmware** leaves an idle DFU session if the installed
  app is valid. Saved slots are offered only when available. The radio
  checks the chosen image before starting it. See the
  [recovery controls](../README.md#recover-a-radio-in-dfu-mode).

## Recovery changes

Secure Bluetooth DFU waits for the first complete data object and its
execute command before starting an application erase. After writes start,
an interrupted in-place update can require a full reinstall. Keep the
radio powered. A journaled copy from external storage rechecks its source
and skips pages that already match. Interrupted trials can use the saved
previous image.

After three consecutive application watchdog or CPU lockup resets with
the retained counter intact, the loader enters recovery. Pending trial
rollback takes priority. Compatible MeshCore apps acknowledge a healthy
startup after ten seconds of operation and completion of any trial. A later
crash starts a fresh count. Older applications still run without the marker.

On nRF52840, a low supply warning blocks new
erases. LED patterns distinguish verification, stalled transfers and
repeated resets on supported boards.

The bootloader now uses Thumb-aware Upkr compression internally. Existing
application formats and the 40 KiB bootloader area stay the same.

## Qualification

- A Mercerwood RAK3401 Auto running the earlier 2.4.16 candidate reconnected at 1, 4,095
  and 4,096 received bytes with matching checksums. A 4,095-byte stall
  disconnected after 60.1 seconds despite status polling. The radio refused
  startup during the partial transfer. Resetting before the first data
  execute left the 710,296-byte application intact.
- In a separate run the USB port returned 61.36 seconds after Bluetooth
  disconnected. A second status read recovered the stall record. The
  radio also accepted an idle Bluetooth start and rejected an unavailable
  slot B.
- Flash readback matched the original application, SoftDevice, MBR,
  MBR parameters and UICR. All seven original application files matched.
  Repeated bench resets triggered MeshCore regulator fallback. Restoring
  both regulators to automatic and rebooting returned both to DC-DC with
  zero reported crashes. MeshCore retained one new regulator settings file.
- Before combining the XIAO downloads, local checks covered 24 standard profiles, 29 recovery
  profiles and 24 signed-only templates. The standard HEX, ZIP and UF2
  bootloader bytes matched. The LoRa packaging rehearsal used a temporary
  test key. Production signing and publishing are separate steps.
- With compressed slot support, all 40 source targets built locally and
  passed reset emulation. The updated manifest maps 41 hardware names to
  23 standard downloads. Some source targets are for testing or recovery only.
- Host tests cover the added pre-erase cancellation, health marker, profile
  matching and warm-reset outcome reporting. These additions have not been
  retested on the physical RAK3401.
- The Bluetooth bench used Linux. iPhone and Bluefy behavior, actual
  supply drops and physical slot switching were not tested on this radio.
  Host tests and emulation cover additional boards and failure cases.
