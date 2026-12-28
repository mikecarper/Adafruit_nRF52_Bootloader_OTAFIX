# OTAFIX 2.4.23 qualification

The [release notes](release-2.4.23.md) cover upgrade choices. These checks
use the production version `0x020417FF` from a local tag. The earlier
packed LoRa tests used preview 9 and are listed separately.

## Build and package checks

- Make and CMake built all 30 board configurations with Arm GNU 15.3.Rel1.
  The standard release includes 23 profiles. Startup emulation covered
  the CMake builds and the packaged Make images for all 23 profiles.
- The standard set has 23 UF2 files, 23 combined HEX files, 23 combined
  ZIPs and two bootloader-only ZIPs. On RAK3401 Auto and T096 the
  `-bl.zip` keeps the installed S140 6.1.1. Both loaders still support
  Legacy and Secure Bluetooth DFU.
- Verified 23 signed-only templates and 28 recovery profiles, including
  five historical recovery targets. Rebuilt all three sets and compared
  the output bytes. The T096 and T114 CMake images also matched.
- Built signed, dual-bank, signed dual-bank and recovery variants on
  T096, T114 and T-Echo Lite with both build systems.
- Ran the normal and sanitizer host suites with DFU emulation and the
  RAK4631 Auto image. Both passed the native checks and 587 Python tests.
  The separate mOTA updater suite passed 30 tests.
- A local release fixture exercised both CLIs and the web flasher with
  all 23 profiles, including ZIP selection, BLE conversion and template
  personalization. A disposable key signed the 23-profile mOTA rehearsal.
  Production signing requires the release workflow.
- The Meshfirmware production build passed 21 targeted Chromium tests for
  the bootloader, Bluetooth DFU and ZIP converter with simulated devices.

### Executable flash remaining

Both builds use a 40,784-byte executable region inside the existing
40 KiB bootloader allocation. The remainder holds configuration and the
manifest. RAK3401 Auto has the least room among the boards below.

| Board | Make free bytes | CMake free bytes |
| --- | ---: | ---: |
| RAK3401 Auto | 81 | 50 |
| Heltec T096 | 2,054 | 2,034 |
| Heltec T114 | 2,234 | 2,209 |
| MeshTracker X1 | 586 | 581 |
| T1000-E | 519 | 511 |

## Mercerwood radio checks

### Signed LoRa updates on the trackers

A GAT562 served signed test packages over LoRa. Each tracker booted
with S140 7.3.0 and the 2.4.23 loader, installed a full application
from LittleFS, then installed a 12 KiB delta. The table shows the
application hash reported by `ota self` after each reboot.

| Tracker | Full package bytes | After full install | After delta |
| --- | ---: | --- | --- |
| MeshTracker X1 | 649,906 | `aed836d544f96d71` | `67979f64a8c21af9` |
| T1000-E | 612,898 | `9fea70d0b22cb65e` | `117c9d35cada02ab` |

X1 used 911.5 MHz, 500 kHz bandwidth, SF5 and a 64-symbol preamble.
It completed the transfer after the sender restarted. T1000-E timed out
requesting the manifest at SF5. It passed at the same frequency and
bandwidth with SF7, a 96-symbol preamble and +5 dBm on both ends.

The timeout exposed a MeshCore issue. After `ota cancel`, the application
treated the full image as unsupported even though LittleFS was available.
The corrected receiver consults the installed bootloader's tracker
capability again (MeshCore `95c3cfa99`). With the source offline, the
T1000-E reproduced the manifest timeout. It accepted the same full image
after cancellation and the sender's return, without a reboot between attempts.

Temporary diagnostic applications checked file names, sizes and contents
before and after the updates. Both trackers retained a 12,544-byte test
file. X1 also retained all seven original files, including two saved images
totaling 1,236,101 bytes. The T1000-E started with empty storage. A saved
609,928-byte application in its first raw extent passed readback verification.
The raw extents, header and Reader contents matched the original checks
after test data removal. Both radios removed the test signer.

These checks cover data preservation across application installs. They
do not cover power loss during installation or an A/B rollback.

### Bluetooth application updates

Both radios received the board-specific `-bl.zip` over USB serial and
reported OTAFIX 2.4.23. The RAK required an application reinstall. The
bootloader reported S140 6.1.1 (FWID `0x00B6`) on both radios.

| Board | Original loader | Secure | Legacy | Application bytes | CRC32 after each install |
| --- | --- | --- | --- | ---: | --- |
| RAK3401 Auto | 2.4.21 | Pass | Pass | 643,872 | `34ae4390` |
| Heltec T096 | 2.4.19 | Pass | Pass | 581,476 | `e7216df1` |

Each test transferred a complete application from Linux over Bluetooth.
After each reboot the USB diagnostics matched the expected length and CRC.
These transfers exercised the standard dual-service bootloaders. The radio
tests used the Linux DFU clients. Web package checks ran separately.

### Mounted USB drive

All nine copies passed across eight boards. The bench included RAK3401
Auto, T096, MeshPocket, MeshTower V2, WisMesh Tag, GAT562, MeshTracker X1
and T1000-E. On the initial serial bootloader upgrade, the RAK3401 Auto,
MeshTower V2 and GAT562 needed an application reinstall.

Each copy used the Linux USB mass-storage driver, a mounted volume, a file
copy, sync and unmount. The test checked kernel logs, the returning USB
identity and `get bootloader.ver` before and after the copy.

The RAK3401 Auto switched from the original application to a 712,704-byte
test image and back. SWD readback matched both writes, including the
224 bytes of erased-value padding on the return copy. The other radios
reinstalled their existing applications. Entry used `uf2reset`.

### Packed LoRa updates on preview 9

The [MeshCore bench report](https://github.com/mikecarper/MeshCore/blob/e29888fa9/docs/test-results/fhss_tempradio_ota_2026-12-27.md)
records signed 12 KiB deltas on the RAK3401 Auto and T096. On the RAK,
a 696 KiB application had 176 KiB available before compression and
244 KiB during the update. A 228 KiB delta installed successfully. Both
boards returned to uncompressed S140. The preview used OTAFIX `88960d5`,
the same firmware source as this candidate.
