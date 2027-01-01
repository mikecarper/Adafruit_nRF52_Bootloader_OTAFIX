# Switch between MeshCore and another nRF52840 app

Save MeshCore in **B**. Import the other app in **A**. This lets you get
back to MeshCore from idle USB DFU with **four quick taps** on boards
with a connected DFU button. Four taps always request B.

## Check compatibility first

You need OTAFIX 2.4.26, a matching MeshCore Full Companion with separate
settings support, and enough usable external storage for both applications.
An ordinary A/B snapshot shares settings. Use the explicit paired import
below to keep settings separate. Upgrading only the loader does not create
slots, install another app or convert existing snapshots.

| OTAFIX profiles with the paired reader | Where the two images live |
| --- | --- |
| MeshTracker X1, T1000-E | Built-in flash, using the tracker-specific slot layout |
| T-Echo, T-Echo Lite, ThinkNode M1 and M6, Solar P1, PCA10056, Wio Tracker L1, XIAO nRF52840 | Compatible external NOR or LittleFS storage |
| MeshTower V2 SD | microSD |
| RAK3401 Auto, RAK4631 Auto | Supported NOR add-on, or RAK15002 microSD on RAK4631 |

This table describes the loader. The app managing the slots must support
the particular storage wiring and layout. Keep the same card or module
installed. An internal-only board cannot use this procedure.

Only use trusted, application-only firmware built for the exact hardware
and installed SoftDevice. The app must start at the same address as
MeshCore (0x26000 for S140 6.1.1 or 0x27000 for 7.3.0) and end before
0xD3000. Both apps run with full access to flash. A valid UF2 and a
matching hash cannot prove board compatibility or prevent another app
from erasing storage. Never import a factory reset, combined image,
bootloader, SoftDevice or filesystem eraser. Do not use an app that
repartitions internal or external storage or updates itself in place.

OTAFIX exchanges the seven 4 KiB pages at 0xED000-0xF3FFF with a saved
copy at 0xE3000-0xE9FFF. It uses 0xE2000 as scratch and a restartable
journal at 0xD3000. The other app may use 0xEA000-0xECFFF for its own
cache. Other memory, including MeshCore's external contact files and the
two firmware images, must be left alone. These are separate settings,
not a security boundary. Restore a backup before changing storage layouts.

## Set up the pair once

1. Export MeshCore contacts, identity, channels and settings. Keep a known
   working application installer and the correct S140 package offline.
   Back up any existing slots you intend to replace. Use stable power.
2. Install the board's OTAFIX and paired-capable Companion. Connect to the
   [web flasher](https://mikecarper.github.io/meshfirmware/). Open **Dual boot**.
   Check the storage and use **Reserve slots** if offered. Do not format
   an existing volume. Stop if storage, layout or the installed loader
   is unavailable.
3. Save the running MeshCore image to **B**. The local equivalent is
   `ota slot save B`. Verify `ota slots` reports `active=B`. If you have
   already saved this same image as A, resolve that existing pair first.
4. Select the application-only UF2 for **A**. Check the exact board, size,
   address and hash. Confirm replacement of A. Wait for verification.
   This step leaves B running. The first start of A has fresh settings.
5. Choose **Restart into A**, or use `ota boot A <8-hex hash>` with
   the A prefix reported by `ota slots`. Wait for the application to
   finish starting before disconnecting power. Configure the other app.
6. To return, enter USB DFU, release the entry button and tap four times
   within two seconds while idle. Alternatively use **Start firmware from
   USB DFU** and select B. Wait for the copy and verify `active=B`.
   Select A again from MeshCore or from idle DFU. A transfer in progress,
   low power, a missing image, a changed running app or an invalid image
   can prevent the switch. Keep power connected and retry with the same
   storage after an interruption.

### Seeed tracker examples

For [Meshtastic 2.8.4.f14ced3 Alpha](https://github.com/meshtastic/firmware/releases/tag/v2.8.4.f14ced3)
extract the nRF52840 archive. Use the exact file below. Both trackers can
report the same USB ID. Their firmware is different.

| Board | Application UF2 | Enter USB DFU from the other app |
| --- | --- | --- |
| [MeshTracker X1](https://wiki.seeedstudio.com/x1_get_started_for_meshtastic/) | `firmware-seeed_mesh_tracker_X1-2.8.4.f14ced3.uf2` | Hold the front button while attaching USB and through startup. |
| [T1000-E](https://wiki.seeedstudio.com/sensecap_t1000_e/) | `firmware-tracker-t1000-e-2.8.4.f14ced3.uf2` | Hold the button and quickly attach, detach and reattach the magnetic data connector. Hold for at least three seconds on OTAFIX. |

You can also request DFU from a supported client. A 1200-baud serial
touch worked on the bench X1. Check that the bootloader is idle before
requesting B. The X1 test used the USB request for B. The physical
gestures and the T1000-E pair still need hands-on verification.

## Replace an app or go back to ordinary slots

Return to MeshCore and back up both apps first. The local command
`ota slots unpair <A-prefix><B-prefix>` takes both current eight-digit
hex prefixes joined together. It deletes the A entry and the other app's
private internal settings and cache. It keeps B and live MeshCore settings.
It does not securely erase old external image data. Recheck `ota slots`
before installing another image. For normal USB reinstallation use the
[application UF2 procedure](https://meshtastic.org/docs/getting-started/flashing-firmware/nrf52/drag-n-drop/)
and restore the backup belonging to that application.
