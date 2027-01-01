# Internal S140 storage

## Role-aware receivers

OTAFIX 2.4.26 appends `MOTARL01` after `MOTARM01`. It keeps
the 2.4.25 dedicated SD06 target for each board and accepts role-specific
targets when the hashed application body ends with two little-endian
32-bit words (recovery board ID, application target ID), then `MCRFRM01`
or `MCTail18`, then the 24-byte hybrid layout. The role ID must match
EndF. Only flags 16 and 48 identify an internal or adaptive hybrid layout.
During a loan the incoming application must keep the same target ID.
A recovery archive still uses the fixed board-specific return target.
The loader will not pair an old ordinary image without this record.
The receiver must finish migration before requesting a loan.

The five additional profiles below are excluded from the 2.4.26 release.
The development matrix adds Heltec Mesh Solar (`0x5A102120`), MeshPocket V2
(`0x5A102020`) and RC52 (`0x5A102220`) to the 23 original profiles.
The two RC52 display variants use the same recovery ID and distinct
application IDs. All three boards share USB VID/PID and S140 6.1.1.
Select the loader by board and serve only that board's return file.
The return target is the recovery ID plus two.

The Wio-WM1110 Dev Kit SDK carrier adds the fourth development profile.
It uses SWD, S140 7.3.0 and the private OTAFIX board key `0x574D1110`.
Its SD06 recovery ID is `0x5A102320`. Serve the S140 return file for
`0x5A102322`. The board has a serial bridge and uses BLE DFU while S140 is
intact. Use the combined SWD HEX built by MeshCore's
`tools/mota/package_wm1110_swd.py` on an erased device. Keep SWD available.

The ThinkNode M4 compile-only profile exercises S140 6.1.1 with internal
flash and retained RAM. Its recovery ID is `0x5A101420` and its return ID
is `0x5A101422`. The test loader retains a zero USB identity. Use the host
simulator only. The factory loader upgrade path is unverified.

The standard MeshTower V2 SD application ID `0x0A9DBBF0` pairs with
`0x5A000220` on the combined loader. The application enables S140 controls
when it selects internal staging. A pending recovery stays internal if a
card is inserted. Privileged bootloader updates still require SD.

## Standard bootloaders in 2.4.25

OTAFIX 2.4.25 enabled SD06 on its original 23 standard targets. The standard image keeps both BLE DFU services,
the existing storage drivers and the fixed 40 KiB allocation. Use the
board's bootloader-only `-bl.zip` for subsequent Nordic DFU upgrades.
The combined HEX is for wired provisioning. An ordinary app keeps its
usual update path while S140 is present.

**Leave S140 installed when external storage is available.** For LoRa
applications the [receiver builder](https://github.com/mikecarper/MeshCore/blob/keymindCascade/tools/mota/build_sd06_receivers.py)
uses [LittleFS on T1000-E and X1](meshtracker-x1-qualification.md),
dedicated raw QSPI on eight boards and automatic media selection on
both RAK Auto boards and MeshTower V2 SD. The other ten boards use
internal staging. On a RAK Auto or MeshTower without optional storage,
use `--no-media` only for an explicit internal SD06 test.

The capacities below apply to a [paired internal receiver](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md)
with the matching target ID, body hash and hybrid layout. Application
sizes include the layout and EndF.

**An internal SD06 repeater reuses the flash that a Companion may use
for ExtraFS.** On a 6.1.1 board the entire 100 KiB range
`0xD4000..0xECFFF` can be erased when packing. On 7.3.0 the reserve
starts one page earlier. Export contacts and channels before changing
roles. Reinstalling a Companion cannot bring erased records back.

| S140 | Application base | Maximum app | Verified packed reserve | Extra local space | Extra after full removal |
| --- | --- | ---: | --- | ---: | ---: |
| 6.1.1 | 0x26000 | 696 KiB | 0xD4000 to 0xECFFF | 68 KiB | 168 KiB |
| 7.3.0 | 0x27000 | 688 KiB | 0xD3000 to 0xECFFF | 68 KiB | 172 KiB |

The last two columns include 20 KiB of retained RAM. S140 7.3.0 is used on
MeshTracker X1, Minewsemi MX25LE01, SenseCAP Solar P1, T1000-E, Wio Tracker L1
and XIAO nRF52840 BLE. Other standard targets use 6.1.1.

For a local loan the nRF52 encodes S140 in blocks. The paired receiver
performs that step on RAK4631 Auto and T-Echo Lite. The other 21 loaders
encode it themselves. Every loader verifies the packed SHA-256 before
reusing flash. It can restore the pinned original after a cold reset.

Full removal requires `MOTARM01` in the loader and `MCRFRM01` immediately
before the hashed application layout. Only a paired software request can
erase a valid S140. The MBR stays installed. When neither stack copy is
usable, only a verified recovery-capable receiver can start without S140.
The receiver checks the return archive's target and the pinned S140
SHA-256. Signed files also require an enrolled signer. The receiver writes
the vectors last. The loader checks the entire restored image before BLE.
Keep wired recovery available in case the receiver itself is interrupted.

See the [2.4.26 tests](qualification-2.4.26.md),
[2.4.25 candidate checks](qualification-2.4.25.md) and the
[earlier 2.4.23 results](qualification-2.4.23.md) for bench coverage.

## Experimental GP37 field installation

Start with standard OTAFIX 2.4.22 and intact Nordic S140 6.1.1. The
field loader installs without SWD and keeps the 40 KiB bootloader at
0xF4000, S140 FWID 0x00B6 and the app at 0x26000.

Check `ota bootloader` first. Several boards share a USB VID/PID, so
match the loader name and hardware model before selecting a package.

| Repeater | Loader name | Make `BOARD` | Test `--board` |
| --- | --- | --- | --- |
| RAK3401 | `3401_DFU` | `wiscore_rak3401_auto` | `rak3401` |
| Heltec T096 | `T096_DFU` | `heltec_t096` | `t096` |
| GAT562 30S Mesh Kit | `GAT562_DFU` | `gat562` | `gat562_30s` |
| Heltec MeshTower V2 with microSD | `TOWER_V2_OTA` | `heltec_mesh_tower_v2_sdcard` | `tower_v2` |

Use the [MeshCore build and install guide](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_LOAN.md)
to generate a per-board SD03 resident.h with both application hashes, the
S140 and Zephyr hashes and their signed return files. Pass the header
as `MOTA_RESIDENT_CONFIG` and use a test version. Make selects
`MOTA_GP37_FIELD=1` and `MOTA_PREAPP_PAGES=37` automatically for extended
headers. Older GP37 field headers require both settings explicitly.
Keep the loader, both apps and both signed stack files together.

| Transport | Bootloader input | Who handles it |
| --- | --- | --- |
| MeshCore LoRa | Signed v3 .mota, 40 blocks | MeshCore verifies the signer, board and user approval. OTAFIX checks the staged image and requests the MBR copy. |
| Legacy BLE | Board-specific -bl.zip | Nordic Legacy DFU, with intact S140 |
| USB | update-*_mbr.uf2 or -bl.zip | UF2 mass storage or Nordic serial DFU |

Use the bootloader-only file. Bootloader updates over BLE require
Legacy DFU and an intact S140. Restore S140 and disable borrowing before
updating the bootloader. Install the ordinary app before reverting to
a stock loader.

An ordinary app with valid activation settings starts through S140.
The original paired probe profile always uses direct MBR dispatch.
The optional [GP37 BLE app recovery profile](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/REPEATER_DFU.md)
uses S140 for the bridge when available. It requires a clean reboot
before lending the full stack. During a middle-tier delta the verified
Zephyr receiver can recover either approved app over Nordic Secure DFU.
It cannot install a bootloader. The repeater requests the signed S140
return file in the next TempRadio window after app recovery or a
successful delta.

The separate [local S140 compression profile](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md)
uses an SD04 or SD05 loader and matching app on RAK3401 and T096. It lends 12
pages (48 KiB) by compressing S140 on the device before the transfer.
Bluetooth is unavailable until the loader restores the pinned S140 on
reboot. Recovery after an interrupted app install uses Nordic DFU.
This profile has no Zephyr receiver or full-stack loan.

### Five extra retained pages

Paired GP37 recovery apps default to an additional 20 KiB only while
S140 is inactive. Use `MESH_GP37_RETAIN_LOW_RAM=0` on the app side
to reproduce the legacy layout. The packaging tool
checks both images and sets `MOTA_GP37_RETAIN_LOW_RAM` in the loader
header. Do not set it separately. An active S140 keeps the entire
lower reservation. The MBR page and retained clock are excluded.

The 72-byte handoff record keeps its original layout. Its high map
byte counts the following 4 KiB units after the 64 KiB arena and the
two work pages, before any settings pages.

- `MOTASD05` uses up to five pages at 0x20001000..0x20005fff followed
  by twelve flash pages below the packed image. The decoder reuses
  that RAM after the delta reader finishes.
- `MOTALR20` immediately before `MOTAFS01MOTAGP37MOTASD03` selects
  24 flash pages with Zephyr or 37 with a full loan, followed by the
  five RAM pages. The prefix keeps the existing Zephyr app enrollment
  descriptor intact. A normal SD03 app cannot use this spill mapping.

The loader requires a software reset and checks the complete source
before app erase. Restart the transfer after power loss.

MeshTower V2 retains both microSD and internal staging. RAK3401
retains its automatic flash selection. Only the internal staging path
can borrow the 37 pages below the app. External slot selection and
rollback wait for S140 to be restored. On MeshTower V2 and GAT562,
a deliberate DFU button hold can request Legacy BLE with intact S140.
Double reset still selects wired recovery.

A large app can cover the normal staging area. An exact copy of the
installed loader left at 0xE2000 by a LoRa update is reusable when it
lies beyond the recorded app. A partial copy or other data does not
qualify. With no separate slot, single-bank DFU may require reinstalling
the app after the loader. Check INFO_UF2.TXT or the installed CRC after
reboot, then verify the running application.

Run `make -C test check` for synthetic DFU, staging and interrupted-copy
coverage. To replay real bootloader packages against the 2.4.22 source
and this field loader, place the 40 KiB loader.bin, resident.h, app.bin
and s140.mota in the same directory. Use the matching board and signed
file with `python3 test/gp37_field_test.py --board rak3401 --pack /path/to/pair --mota /path/to/loader.mota`.
Use the matching `--board` value from the table for each package.
