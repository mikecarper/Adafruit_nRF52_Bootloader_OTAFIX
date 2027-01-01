# OTAFIX 2.4.26 qualification

## Additional boards

The standard catalog now includes nine more profiles. Each has a unique
loader name. Some share USB IDs. Use the exact board name in the manifest.
The added profiles have software tests. Physical testing remains outstanding.

| Standard profiles | LoRa update storage | Hardware checks still needed |
| --- | --- | --- |
| MeshPocket V2 | Internal | V2 USB routing, buttons and BLE entry |
| Mesh Solar | Internal | Power, reset and watchdog during long updates |
| RadioCore RC52 | Internal | Vendor USB ID and optional T108 detection |
| GAT562 Mesh Watch13 | QSPI | Buttons, motor off, flash power |
| MeshTiny | QSPI | Buttons and flash. The 1 MiB MT001 cannot hold two banks. |
| T-Echo Card, T-Impulse Plus | QSPI | Flash power, controls and NFC on Card |
| Muzi Base, Nano G2 Ultra | QSPI | Carrier variants, button entry and flash |

All nine need hardware update and power interruption testing. A/B setup also
requires a compatible application and 1,664 KiB of reserved external storage
plus overhead. The six new QSPI profiles stage updates externally and do not
borrow S140 pages. The three internal profiles support S140 compression
and removal with matching receivers.

Use the separate SWD archive for the Seeed Wio-WM1110 Dev Kit. It contains
first-install images with S140 7.3.0, the same WM1110 bootloader and one
MeshCore application per HEX. Use only one image on a backed-up, erased
board. The CH340C is a UART bridge. Keep an SWD probe for recovery.
ThinkNode M4 and M8 remain excluded pending board identification.

The exact 2.4.26 tag builds use `SOURCE_DATE_EPOCH=1798802337` for the
USB volume timestamp to preserve the earlier 2.4.26 binaries. Export this
value before building locally.

To reproduce the WM1110 bootloader from the exact clean release tag, run
`cmake -S . -B build-wm1110 -DBOARD=wio_wm1110 -DOTAFIX_SWD_INSTALLER=ON`
and `cmake --build build-wm1110`. Pass `build-wm1110/bootloader.hex`, the
Nordic S140 7.3.0 HEX with MBR and a matching WM1110 application DFU ZIP to
MeshCore's `tools/mota/package_wm1110_swd.py`. Only the resulting combined
HEX is intended for first installation. A USB UF2 cannot provision this board.

## Combined A/B and LoRa OTA rebuild

The original rebuild used `MC2BANK1` on all 13 profiles with external
storage. See the [test log and limitations](whole-bank-switching.md#bench-results-for-the-2426-development-loader)
for the local test versions, package IDs and checksums.

- A MeshTower V2 on microSD recovered from an injected CPU reset after
  the Nordic settings page erase and rolled back an unconfirmed update.
  The next install exposed stale journal entries. After the fix, an
  uninstrumented loader applied two successive LoRa updates from a
  GAT562. Switching between the updated repeater and the Full Companion
  preserved both identities, the repeater settings and 40 channels.
- SD and QSPI tests exercised 112 interruption points during LoRa commits
  and recovery. The switch tests exercised 224 simulated interruptions.
  A host round trip used the Companion receiver, Python uploader and
  bootloader with real UF2 files.
- The bench used USB DFU requests and continuous power. Physical power
  cuts, four taps, other boards and third-party firmware were not tested
  on the rebuilt loader. Previous X1 tests used the older slot format.
  See the draft for the exact production commit and build checks.

## Earlier 2.4.26 candidates

The results below are historical. The [initial workflow](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/53099981125)
built [ebef12c](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/commit/ebef12c).
The [first production build](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/53108759586)
used [0ccd37c](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/commit/0ccd37c).
The previous stable release used for comparison was [2.4.25](qualification-2.4.25.md).

### Application updates on Heltec T096

For each transport the same T096 received the same file on both versions
using the same updater. The bootloader-only USB upgrade from 2.4.25 to
2.4.26 preserved the installed application. The radio rebooted into the
updated application after each transfer.

| Method | Input | 2.4.25 | 2.4.26 |
| --- | --- | --- | --- |
| Legacy Bluetooth DFU | Unsigned Legacy Companion ZIP, 686840 bytes unpacked | Pass | Pass |
| Secure Bluetooth DFU | Unsigned Secure ZIP, same Companion bytes | Pass | Pass |
| USB serial DFU | Legacy Companion ZIP | Pass | Pass |
| USB drive | Companion UF2, 686848 bytes after padding | Pass | Pass |
| MeshCore LoRa | Unsigned two-block codec 2 repeater delta, 2733 bytes | Pass | Pass |

The GAT562 served the delta to the same T096 repeater build (1.19.0,
3 December 2026). The receiver authorized that exact package with
`ota installhash`. After restart, the reported application hash prefix
changed from `c68e2a147557334a` to `96a384147d33cbf4`. USB diagnostics
confirmed 663872 bytes and CRC32 `7dd7fa97`. The original Companion
application, identity, settings and channel records were restored.

Bluetooth entry used `start ota legacy` and `start ota secure`.
No new signing, key or ZIP conversion was needed. The remote tests did
not physically press a button. Button policy was checked in software.

### Saved A/B firmware on microSD and external flash

On each board the test selected B, switched to A, then back to B on
2.4.25. It upgraded the loader by USB and repeated the round trip on
2.4.26. The application reported the expected slot and rejected requests
with an incorrect hash. After each switch, bootloader diagnostics checked
the installed length and CRC32 against the source image.

| Board and medium | A (bytes, CRC32) | B (bytes, CRC32) |
| --- | --- | --- |
| MeshTower V2 microSD | Full repeater, 703544, `feb81955` | Reduced repeater, 697912, `e5de06db` |
| MeshTracker X1 LittleFS | Companion, 702056, `36b99705` | Companion, 702000, `7e69b432` |

MeshTower V2 used two new files on the same mounted card. The X1 used
two pre-existing saved images. A previous S140 restore had left a
redundant packed copy covering the X1's internal slot journal. The
application initially reported owned storage but unavailable slots.
An explicit `ota slots setup` in a development MeshCore build verified
both the active S140 and the packed copy using the loader's full SHA-256
values, then reclaimed only the journal page. Both saved images became
available without rewriting them. **This repair requires compatible
application firmware. Installing 2.4.26 alone does not perform it.**

The X1 bootloader upgrade then needed the application region for staging.
The radio remained in DFU until the saved B application ZIP was reinstalled.
Both stored slots remained available. The original applications, identities,
contacts, channel records and radio settings were checked again after
restoration. These were MeshCore builds. See the [tracker guide](tracker-firmware-switching.md)
for a change to or from stock Meshtastic.

### Stock Meshtastic on the bench X1

A development loader and Full Companion saved MeshCore in B (703020
bytes, CRC32 `757f001e`). The manual importer loaded the unmodified
[Meshtastic alpha](https://github.com/meshtastic/firmware/releases/tag/v2.8.4.f14ced3)
in A (525056 bytes, CRC32 `66f6b459`). Two B-A-B cycles passed. The
second Meshtastic boot retained a test owner name, eight channel records
and the LoRa settings with region unset. MeshCore retained the public
identity, two contacts and 40 channels. USB DFU requested B both times.
Host tests exercise the button policy and inject interruptions at all
21 settings journal steps on both tracker layouts. There was no physical
four-tap or T1000-E radio test.

### Earlier build and host checks

- All 23 production bootloader-only ZIPs contained the same 40960 bytes
  as independent local Make builds of the tag. UF2, HEX and Nordic ZIP
  checks agreed for every profile. CMake checks included both Heltec
  display controllers, T096 and T114.
- Verified the signatures on the 23 LoRa bootloader packages. Checked
  profile selection for 23 boards using the 2.4.22 through 2.4.26
  inventories, including the two withdrawn versions. Checked the separate
  28-profile recovery archive and browser selection.
- Host checks, sanitizer runs and 30 updater tests passed. The removal
  simulator exercised signed and unsigned deltas for 101 board and
  application combinations, including restart without S140. The 21
  loader-side encoders ran 172 compression and restore cases with
  simulated power cuts. RAK4631 Auto and T-Echo Lite encode in the
  application and are outside that encoder count.
- Verified compression, full removal and S140 return with 22 Full or
  Reduced application images on six board profiles. These operations
  used simulation. The release bench did not remove S140 on live radios.
- Compared saved-slot, trial and compression markers against 2.4.25
  on every standard loader. The 13 profiles with slot support were
  RAK3401 Auto, RAK4631 Auto, MeshTower V2 SD, T-Echo, T-Echo Lite,
  PCA10056, Solar P1, ThinkNode M1 and M6, Wio Tracker L1, XIAO nRF52840,
  T1000-E and X1. The host tests included both tracker layouts, corrupt
  catalogs, interrupted writes, foreign journal data and a valid running
  app that matched neither saved slot. Hardware coverage was limited to
  the boards listed above.
