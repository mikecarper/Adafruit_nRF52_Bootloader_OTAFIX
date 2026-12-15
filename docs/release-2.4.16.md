# OTAFIX 2.4.16

[Find your board](https://mikecarper.github.io/meshfirmware/) · [Standard downloads](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.16) · [Signed-only templates](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/S_v0.11.0-OTAFIX2.4.16)

**Upgrading from 2.4.15 or earlier?** Use a supported USB update or a
compatible LoRa bootloader package. The older Nordic Secure Bluetooth
service only takes applications. Once standard 2.4.16 is installed,
a compatible flasher can send future bootloader updates over that service.

## What changed since [2.4.15](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.15)

| | 2.4.15 | 2.4.16 |
| --- | --- | --- |
| Secure Bluetooth DFU | Application updates | Also accepts compatible bootloader-only updates on standard single-bank nRF52840 builds with space to stage them |
| Bluetooth recovery | Startup watchdog and idle timeout | Also drops a stalled transfer after 60 seconds without progress. A separate 60-second window allows Bluetooth reconnection before a waiting USB host takes over |
| Recovery controls | USB serial startup controls | Check the installed profile, available storage and last outcome over USB or Secure Bluetooth. Start a valid app or available slot over Bluetooth and cancel an interrupted Secure transfer before erase |
| Startup failures | Bluetooth startup watchdog | Also enters recovery after three consecutive app watchdog or lockup resets. Compatible MeshCore apps clear the counter after a healthy startup |
| Saved firmware | Uncompressed slots | Compressed A/B images on supported external flash or SD with compatible firmware. Existing uncompressed images still work |
| Downloads | 24 standard profiles, separate XIAO builds | 23 standard profiles for 41 MeshCore hardware names. XIAO nRF52840 BLE and Sense share one download |

The standard edition still accepts unsigned applications and supports
Legacy and Secure Bluetooth DFU, USB serial and UF2. The 20-second Legacy
serial stall timeout and 12-minute idle timeout are unchanged. The loader
now uses Thumb-aware Upkr compression within the same 40 KiB area.

<details>
<summary>Compare with oltaco OTAFIX 2.3 (Board Package 1.4)</summary>

This compares [oltaco’s project](https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX)
at its [2.3 release](https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/0.9.2-OTAFIX2.3-BP1.4)
with the standard 2.4.16 build. The projects use separate release series.

| Feature | oltaco 2.3 | This fork, 2.4.16 |
| --- | --- | --- |
| Wired updates | USB serial and UF2 on supported boards | Both, with USB recovery status and board-specific bootloader packages |
| Bluetooth | Nordic Legacy DFU, larger packets on compatible clients and on-demand erase | Legacy plus Nordic Secure DFU for compatible browsers, including Bluefy. Secure transfers can resume after a matching offset and checksum |
| Failed updates | Defaults to Bluetooth DFU when no valid app is present | Adds stall detection, reconnect time, USB handoff and a last-outcome report across warm resets |
| MeshCore | Standard board-specific DFU files | Also offers signed LoRa bootloader packages, compressed saved apps and trial rollback on compatible configurations |

Use the package for your exact board and installed SoftDevice. A shared
board name alone does not establish that two packages are interchangeable.

</details>

## Choosing a download

- **Standard** is the usual choice. Save your settings and the exact application installer first. Use the board’s bootloader UF2 for a supported in-place update. The combined serial DFU ZIP replaces the SoftDevice and requires reinstalling the application. The HEX is for SWD.
- **LoRa** uses the signed `OTAFIX-2.4.16-bootloader-mota.zip` bundle and its [matching updater](mota_signing.md).
- **Signed-only** requires a personal key for Nordic application updates and omits UF2 writes. [Personalize the template](release-2.4.16-signed-only.md) with the standard package for the same board and version.
- **Recovery** has [28 profiles](recovery-allow-all.md), including five historical RAK profiles. Use a normal image for regular operation.

[XIAO BLE and Sense](../README.md#seeed-xiao-nrf52840-and-sense) both use
`xiao_nrf52840_ble`. An updated Sense reports USB `2886:0044`. If an older
Sense rejects the UF2, use the shared serial DFU ZIP. MeshTower V2 and V2H
continue to use `heltec_mesh_tower_v2_sdcard` for both internal and SD staging.

Keep power connected through restart. Check `get bootloader.ver` in a
compatible MeshCore app for OTAFIX 2.4.16 (packed version `0x020410FF`).

## If a transfer stops

Reconnect with the same package. Secure Bluetooth can resume when the
offset and checksum match. Legacy Bluetooth restarts the transfer.
The 60-second stall limit only applies while progress has stopped.

Before the first data object executes, you can cancel a disconnected
Secure Bluetooth application update and restart a valid app. After erase
starts, an interrupted in-place update may need a complete reinstall.
[Recovery controls](../README.md#recover-a-radio-in-dfu-mode) show available
startup targets and the last outcome. Power loss can clear this report.

For [saved slots](../README.md#compressed-ab-storage), leave the card installed
through restart. The full application must fit in internal flash. An interrupted
copy rechecks its source and skips matching pages. Pending trial rollback
takes priority over repeated-reset recovery. On nRF52840, a low supply
warning blocks new erases.

## Testing

- All 40 source targets passed local build and reset emulation. Ten source ports remain outside the release pending hardware qualification.
- Nine connected nRF52 devices ran 2.4.16 and returned to their original applications. The bench included a RAK3401, GAT562, MeshPocket, MeshTower V2, T096, MeshTracker X1, T1000-E, WisMesh Tag and Pro Micro nRF52840.
- On the RAK3401, we interrupted a 710,296-byte Secure Bluetooth application transfer at byte 228,123. After reconnecting about 15 seconds later, the sender resumed at the same offset with a matching checksum. The app started and readback matched the original application and all eight application files.
- Earlier RAK3401 tests covered disconnects at 1, 4,095 and 4,096 bytes. A stalled connection dropped after 60.1 seconds despite status polling. In a separate test USB returned 61.36 seconds after disconnect.
- The Bluetooth test used Linux. It did not exercise iPhone or Bluefy, physical supply drops or every board and storage combination. Host tests and emulation cover additional recovery paths.
