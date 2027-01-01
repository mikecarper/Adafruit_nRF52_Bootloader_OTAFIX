# Switch between MeshCore and another nRF52840 app

Save MeshCore in **B**. Import the other app in **A**. This lets you get
back to MeshCore from idle USB DFU with **four quick taps** on boards
with a connected DFU button. Four taps always request B.

## Check compatibility first

The rebuilt 2.4.26 bootloader and matching Full Companion support
two applications and LoRa OTA in the same loader. Use the
[installation and recovery guide](whole-bank-switching.md) to check for
`MC2BANK1`, provision A over USB and start either application. The original
2.4.26 files use a different storage format. Upgrading only the loader
does not provision a pair or convert earlier snapshots.

| OTAFIX profiles with A/B and LoRa OTA | Where the two images live |
| --- | --- |
| MeshTracker X1, T1000-E | Built-in flash, using the tracker-specific slot layout |
| T-Echo, T-Echo Lite, ThinkNode M1 and M6, Solar P1, PCA10056, Wio Tracker L1, XIAO nRF52840 | Compatible external NOR or LittleFS storage |
| MeshTower V2 SD | microSD |
| RAK3401 Auto, RAK4631 Auto | Supported NOR add-on, or RAK15002 microSD on RAK4631 |

This table describes the loader. The app managing the slots must support
the particular storage wiring and layout. Keep the same card or module
installed. An internal-only board cannot use this procedure.

Use trusted app-only UF2 files for the same board and installed S140.
Both must start at 0x26000 with S140 6.1.1 or 0x27000 with 7.3.0.
The initial Companion must leave 0xD3000 free. The guest must end by
0xF4000 and leave the reserved external storage intact. Check radio
wiring, board variant and flash ownership separately. A matching UF2
family alone cannot establish compatibility.

Each switch saves the full app and all internal settings below the
bootloader, including the entire 128 KiB settings area. The first boot
of A starts with erased space beyond its app. Later switches restore
that app's saved bytes. External files remain shared. Back up keys and
settings first and keep the same storage attached while operating.
A guest that reformats the storage can destroy both snapshots.

## Switching after setup

Enter USB DFU, then select A or B using the flasher or the
[serial controls](serial-dfu-exit.md#start-a-saved-slot). On a board with
a configured DFU button, four taps within two seconds in idle USB DFU
request B. Wait for the copy and restart before disconnecting power.
If a LoRa update is awaiting confirmation, finish it before switching.
