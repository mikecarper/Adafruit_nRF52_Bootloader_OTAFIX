# OTAFIX 2.4.14

[Download the standard bootloader for your board](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.14).
The full version tag is `v0.11.0-OTAFIX2.4.14`. A radio reporting the packed
version shows `0x02040EFF`.

## Recovery after an interrupted update

- An idle radio with a bootable application restarts it after 12 minutes.
  On boards with a DFU or user button, three short presses within two seconds
  restart it sooner. A radio with no valid application returns to Bluetooth
  recovery. A USB data connection provides a wired recovery path on unlocked
  boards.
- A Secure Bluetooth DFU upload can resume at the acknowledged byte offset
  while the board stays powered in the same DFU session. Disconnecting during
  the first partial 4 KiB page preserves the installed application.
- Application updates respect the detected settings storage boundary. When
  the layout is uncertain the bootloader uses the smaller application area.
  Choose a compatible build that fits this area. Serial DFU now withholds
  acknowledgement when the bootloader rejects an image. You can retry with
  a smaller image in the same DFU session. After a successful transfer,
  the bootloader gives USB up to 50 milliseconds to deliver the final
  acknowledgement before restarting.
- Compatible Companion firmware can stage a new application in slot B and
  keep its working application in slot A on supported hardware. An idle
  bootloader with a user button and a valid B slot also accepts four taps
  to start B. Slot availability depends on the board's storage, its existing
  contents and the application. See [saved-slot controls](serial-dfu-exit.md).

## Choosing a download

Use the [board manifest](bootloader-download-manifest.md) to match your board
to its UF2, combined SoftDevice/bootloader DFU ZIP or SWD HEX. The standard
bootloader supports USB recovery and both Secure and Legacy Bluetooth DFU.
Keep a copy of the application's settings and its exact-board firmware
before a combined SoftDevice/bootloader update. Reinstall the application
afterward and check its version and identity.

If a board on 2.4.13 runs stock firmware and copying the bootloader UF2
leaves the old version installed, use the exact-board USB DFU ZIP to make
the first upgrade. Version 2.4.14 can also stage a bootloader UF2 when
it can verify the stock application boundary and the scratch space.

Buttonless entry into Bluetooth DFU also depends on the running application.
On the T1000-E, a compatible Companion accepted `start ota`; the older
1.18.0-dev-db54a6ad Companion needed manual DFU entry or USB.

Use `OTAFIX-2.4.14-bootloader-mota.zip` for the signed LoRa bootloader
packages. The separate `OTAFIX-2.4.14-R_recovery.zip` contains temporary
bridges for migrating installed bootloader identities.
[LoRa update instructions](mota_signing.md) · [Recovery bridge selection](recovery-allow-all.md)

## Hardware qualification

On the 2.4.14 preview 2 build, the Mercerwood T1000-E resumed a Bluetooth
update at byte 2,048 and completed the 674,176-byte transfer. In a separate
run, abandoning the transfer at byte 2,048 returned the tracker to its
previous application after about 12 minutes. The Companion identity,
test contact and two channel records matched after the tests. The Bluetooth
central was a Raspberry Pi running BlueZ.

On a RAK3401, independent flash readback confirmed that sending 3,584 bytes
over USB left the application's first 4 KiB intact. A full serial retry and
a UF2 installation succeeded. The Heltec T096 returned from idle serial DFU
to its application in 1.51 seconds on request. Both radios ran their original
applications after testing.

On the MeshTracker X1, the revised serial handler rejected a 720,104-byte
image at the start of the transfer. The protected range allowed 708,608
application bytes. A 547,968-byte Room Server image then succeeded on the
same port in the same DFU session. After reboot, the running application,
radio identity and storage layout matched the original.

The T1000-E also completed a Bluetooth recovery to its original 606,016-byte
Companion application with an occupied rollback journal. USB readback
confirmed the original application hash, identity and channel records.
The tracker kept its existing storage contents. A/B staging requires a
usable rollback journal as well as enough space for both application slots.

On the MeshTracker X1, a Companion using the legacy storage layout staged
and booted a 677,460-byte candidate on external flash. The healthy
candidate became the active application. A second candidate withheld its
health confirmation. The watchdog restarted the board, and the previous
working application returned with its original identity. The board's
expanded layout contained an unrecognized journal header. Testing used
the verified free legacy journal and preserved the expanded page.

On the RAK3401, the board-specific USB ZIP upgraded the bootloader while
running stock firmware without an OTA trailer. The 2.4.14 UF2 then installed
successfully. Independent flash readback matched the bootloader, the original
stock application and 128 KiB of reserved storage.
