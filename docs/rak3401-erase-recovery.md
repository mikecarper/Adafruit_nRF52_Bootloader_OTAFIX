# RAK3401 DFU recovery regression

The radio can have a valid executable in its application bank after a factory erase.
On released OTAFIX 2.4.16, the S140 v6 erase program passed the bootloader's
vector and checksum checks. A request to start the current image ran the erase
program again and returned the radio to DFU. Seeing the port disconnect does
not establish that MeshCore started.

## Bench checks

Use an expendable RAK3401 with a verified backup and SWD recovery. Keep a
copy of the exact application ZIP. This procedure deliberately erases data.

1. Start with a working repeater. Record the board, application, bootloader,
   identity and settings. Read back internal flash and UICR.
2. Test the Bluetooth handoff separately. Capture the result of the
   buttonless control write and check for the DFU advertisement, even if
   the client reports an error. Record the transfer receipt and validation.
3. Install the same application twice **before** any factory erase. After
   each attempt, compare the full application payload and query `board`,
   `ver` and `get bootloader.ver`. Repeat the queries after reset.
4. Install the factory erase ZIP. Check that it ran once by reading storage.
   On its return to DFU, check the available startup targets. The current
   image must be unavailable. A stale start-current command must leave the
   DFU interface running. Repeat with the USB cable disconnected from the
   host if testing Bluetooth recovery.
5. Complete the selected application install. Confirm the application
   answers before recording success. Restore the bench and compare the
   saved flash, UICR, settings and application identity.

## Observations on 2026-12-15

The tested RAK3401 used S140 6.1.1, loader profile `0x54177DC5`, MeshCore
repeater revision `b1c50171` (710,296 application bytes) and the 59,744-byte
S140 v6 erase utility. Both pre-erase USB installs passed on 2.4.16.
The web controller, using a serial bridge and simulated browser port events
from physical USB re-enumeration, sent the retained application after erase
and MeshCore answered. The patched loader also passed the stale start-current
check. The restored 1 MiB flash and UICR matched the originals.

The Bluetooth client on the Linux bench saw ATT error 14 during the original
application handoff even though DFU appeared. With the MeshCore acknowledgement
fix, the client received the reply and completed a Legacy BLE application
install. The original phone client and the reporter's exact ZIP were unavailable.
These tests do not establish why either of the reported pre-erase installs failed.

The loader filter covers only the known size and CRC32 pairs in
`src/dfu_utility.h`. Recheck new utility releases against their extracted
payloads and test them on hardware before adding their signatures.
