# OTAFIX 2.4.16

[Web flasher](https://mikecarper.github.io/meshfirmware/) · [Find your board](../supported_boards.md) · [Signed-only templates](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/S_v0.11.0-OTAFIX2.4.16)

**Upgrading from 2.4.15 or older?** Use USB or compatible LoRa for this bootloader update.

### New since 2.4.15

- Faster Bluetooth and support for future bootloader updates.
- Better recovery from stalled transfers and boot loops.
- Compressed A/B slots and one XIAO BLE/Sense download.

<details>
<summary>Changes since 2.4.15 in detail</summary>

| Area | What changed in 2.4.16 |
| --- | --- |
| Bluetooth speed | On slower links, Legacy and Secure DFU request a 15 ms interval once during data transfer. The phone or computer decides. Shorter radio events leave time for flash writes. |
| Bluetooth updates | The standard single-bank nRF52840 build can now receive a compatible bootloader by Secure DFU. Previously this service only accepted apps. USB is still available if staging space is too small. |
| Stalls | After 60 seconds without progress, Bluetooth disconnects. A separate 60-second reconnect window lets you resume before a waiting USB host takes over. Neither timer limits a progressing transfer. |
| Recovery | Read profile, SoftDevice, storage, capacity and the last result via USB or Secure Bluetooth. Restart the current app or a saved slot over Bluetooth. Cancel an interrupted Secure transfer before erase. |
| Legacy Bluetooth | Flash writes drain before packet receipts. The link closes before activation. A RAK3401 double reset can fall back to Bluetooth without a USB host. |
| Startup | Three consecutive app watchdog or lockup resets enter recovery. Trial rollback takes priority. Compatible apps clear the counter after ten healthy seconds and trial confirmation. |
| Power loss | Interrupted external copies recheck their source and skip matching pages. A low MCU supply warning blocks new nRF52840 erases. LEDs distinguish verification, stalls and repeated resets. |
| Storage | Both slots can use independently compressed blocks on supported external flash or SD. Raw slots still work. The full app must fit internally. |
| Downloads | XIAO BLE and Sense share one profile. This reduces 24 standard downloads to 23 and 29 recovery profiles to 28. |
| Size | Thumb-aware Upkr replaces the previous bootloader compressor. The bootloader still occupies 40 KiB. |

Both Bluetooth protocols, USB serial, UF2 and unsigned app support remain in the standard edition. The 20-second serial stall timer, 15-second Bluetooth startup watchdog and 12-minute idle timer are unchanged.

[2.4.15 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.15) · [All changes since 2.4.15](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/compare/v0.11.0-OTAFIX2.4.15...v0.11.0-OTAFIX2.4.16)

</details>

<details>
<summary>Full comparison with oltaco OTAFIX 2.3 (Board Package 1.4)</summary>

[oltaco’s 2.3 release](https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/0.9.2-OTAFIX2.3-BP1.4) already provides USB serial, UF2, Nordic Legacy Bluetooth DFU, board-specific Bluetooth names, large packets, small-packet buffering, on-demand erase and Bluetooth recovery when the application is missing. It includes the T096, T1, RAK3401 and ST7735 display support.

The following changes span this fork’s entire 2.4 series through 2.4.16. Hardware, installed firmware and storage determine which features are available. [Full source comparison with oltaco 2.3](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/compare/oltaco:0.9.2-OTAFIX2.3-BP1.4...v0.11.0-OTAFIX2.4.16)

#### Bluetooth

- **Two protocols in one image.** Keep Nordic Legacy for existing clients and use Secure DFU for compatible browsers, including Bluefy. The first protocol selected owns the transfer.
- **Resume and cancel.** Secure DFU checks the byte offset and CRC on reconnect. For an in-place app update, the first page stays intact until the first full object executes. Cancel before erase to return to a valid app. Legacy restarts from the beginning.
- **Slow connections.** Request a 15 ms interval once after the transfer starts. Reserve 7.5 ms for each connection event and stop skipping 50 events during flash operations. A refused request leaves the link usable. See [Meshtastic #120](https://github.com/meshtastic/nRF52_Bootloader/pull/120) and [Adafruit #430](https://github.com/adafruit/Adafruit_nRF52_Bootloader/pull/430).
- **Transfer pacing.** Buffer 16 incoming packets, wait for flash operations before Legacy receipts, retry busy or timed-out writes and handle page boundaries. Reset partial Legacy state on disconnect and drain the final response before activation.
- **Phone handoff.** Preserve the bonded peer record at a fixed address, refresh cached GATT services and recover older MeshCore buttonless handoffs through a reset. A startup watchdog handles a Bluetooth stack that never reaches advertising.
- **Stalls and handoff.** A stalled Bluetooth session disconnects after 60 seconds without progress. A separate 60-second reconnect period precedes takeover by a waiting USB host. USB insertion does not interrupt an active transfer.
- **Bootloader updates.** A compatible standard loader can stage the exact 40 KiB bootloader over Secure DFU, check its identity, stack, version, space and integrity, then restart into the installer.

#### USB, UF2 and serial

- **Cable recovery.** Detect a USB data host on entry or after a cable is connected. Return to Bluetooth if the host never enumerates. A charger alone need not trap the radio in USB recovery.
- **USB reliability.** Recover from controller startup races, delayed power events, stale transfers, resets, stalls and failed mass-storage commands. Keep USB inactive once Bluetooth takes over.
- **Serial DFU.** Validate frame lengths, order and checksums. Acknowledge accepted packets, allow the final reply to leave before reset and restart a stalled upload after 20 seconds.
- **UF2 writes.** Check the family, addresses, layout, block sequence and conflicting duplicates. Protect readback sectors from cached host writes. Wait for completed USB write status before committing the application.
- **Readback.** Standard builds expose board information and a sized, read-only `CURRENT.UF2` covering the app and SoftDevice. With the same SoftDevice, restore by copying the saved file under a new name. This does not back up contacts or channels.
- **Exit controls.** Eject an idle UF2 drive or start the current app or a saved slot from serial DFU. Host directory reads do not keep the radio in DFU indefinitely.

#### MeshCore and LoRa

- **Application updates.** Apply full images from compatible external NOR or SD storage and in-place deltas on all standard profiles. Internal flash and retained RAM can stage compatible deltas. The bootloader checks the base and final image.
- **Bootloader self-update.** The signed LoRa bundle covers all standard profiles. Compatible radios stage a board-specific image, verify it, then use the Nordic MBR to replace the loader while preserving the app when the layout permits.
- **Storage handoff.** Validate approved flash, retained RAM and SD locations, including the SD source and contiguous sectors. Handle switched flash power, deep sleep and write completion. A shared target ID alone does not authorize a different storage layout.
- **Update results.** MeshCore can read the last apply outcome. USB and Secure Bluetooth report profile, storage, space, SoftDevice, progress, error and rollback information. Reading diagnostics leaves the active transfer intact. Power loss can clear retained reports.

#### Saved applications and data

- **Settings protection.** Detect the application storage boundary before erasing. Use a conservative limit on unknown layouts and reject an oversized image. Keep a separate settings backup before reinstalling.
- **A/B slots.** Compatible apps allocate storage and can keep the working app in A while staging B. The bootloader checks the saved image before copying it to internal flash. Without an available slot, supported updates run in place.
- **Compression.** Save both apps in independent 2 KiB compressed blocks on supported NOR, SD or LittleFS layouts. Existing raw images remain readable. The bootloader follows the space allocated by firmware.
- **Rollback.** A compatible app confirms a healthy trial. Watchdog failure or an interrupted trial can restore the previous verified image. A journaled copy resumes by checking the source and rewriting incomplete pages.
- **Build options.** Optional internal dual-bank builds remain separate from external A/B storage. Activation and rollback depend on the installed layout.

#### Recovery, power and feedback

- **Idle recovery.** After 12 minutes without update activity, restart a valid app or return to recovery. On supported boards, three taps within two seconds restart idle DFU. Four taps request a valid saved B slot.
- **Boot loops.** Enter recovery after three consecutive app watchdog or CPU lockup resets while the counter is retained. Compatible MeshCore firmware acknowledges healthy startup. Older applications still start without this marker.
- **Interrupted installs.** Resume a staged SoftDevice replacement from its recorded location. Check application vectors, image bounds and available CRCs before boot. Clear stale entry flags and reset cleanly after installation.
- **Power and peripherals.** Service inherited watchdogs, reset on bootloader faults and block new erases on a low nRF52840 supply warning. Bound display waits and release the I²C peripheral before launching the app.
- **Visible progress.** Supported TFT, OLED and e-paper panels show transport and progress. Detailed displays add erase, write, verify and restart stages, rate and ETA. LEDs distinguish discovery, connection, writes, verification, timeout, failure and repeated resets.

#### Board coverage

- **17 to 23 standard profiles.** Seven additional downloads cover GAT562, Heltec MeshPocket, MeshTower V2, Keepteen LT1, T-Echo Lite, MeshTracker X1 and Nordic PCA10056. The two XIAO downloads merge into one. The [manifest](bootloader-download-manifest.md) maps 41 MeshCore hardware names.
- **RAK3401 and RAK4631.** One Auto image per family retains the standard DFU identity and internal bootloader staging. Compatible apps can use optional external flash. RAK4631 also supports RAK15002 SD application staging. Historical fixed storage identities have separate recovery paths.
- **MeshTower V2 and V2H.** One combined image supports SD and internal staging. With matching MeshCore firmware, use `set sdcard off` and reboot for internal mode. Old internal-only loaders require a local migration.
- **XIAO and Wio.** BLE and Sense share a XIAO build with compatible Ikoka and SolarXiao aliases. Wio Tracker L1 variants share a profile. Older Sense or Pro 1W identities may need local migration. SenseCAP Solar P1 remains separate.
- **Trackers and displays.** Correct T1000-E wake-button handling and improve cable-free recovery on T1000-E and X1. Use board-specific display layouts and probe optional screens where supported. Ten additional source ports await physical qualification.

#### Signing, installation and tooling

- **Standard policy.** Accept unsigned applications and compatible signed packages. Signature verification requires a configured trust key. The Nordic Secure DFU protocol name alone does not guarantee authentication.
- **Owner keys.** Personalize a separate signed-only template with a P-256 key using the browser or command line. This edition requires signed Nordic app updates and omits UF2 writes.
- **Local repair.** Allow compatible older bootloaders through manual update paths. Validate recognized metadata, vectors and bounds. The separate recovery bundle covers 28 installed profiles, including five historical RAK configurations.
- **Access policy.** Compatible MeshCore systems can lock wired DFU and re-enable it remotely. This fork allows application-driven loader replacement, so the running app must be trusted. The MBR and bootloader settings remain protected.
- **Distribution.** Exact-board HEX, DFU ZIP and UF2 assets include a machine-readable manifest and SHA-256 checksums. LoRa packages include the matching updater, inventory and public signing key.
- **Build and test.** Thumb-aware Upkr packs the loader into the existing 40 KiB region. Tagged build versions, compiler checks, Make and CMake builds, reset emulation, host tests, sanitizers and physical-radio tests check the release.

[Board coverage and limitations](meshcore-hardware-coverage.md) · [Project history](../changelog.md) · [Earlier 2.4 changes](../README.md#changes-in-otafix-246)

</details>

<details>
<summary>Installation and recovery</summary>

Back up settings and keep the exact app installer. Choose your board’s bootloader UF2 for a supported in-place update. The combined serial DFU ZIP replaces the SoftDevice and requires reinstalling the app. HEX files are for SWD.

For LoRa, use `OTAFIX-2.4.16-bootloader-mota.zip` with the [matching updater](mota_signing.md). For signed-only, [personalize the template](release-2.4.16-signed-only.md) first. The [recovery bundle](recovery-allow-all.md) is for repairs.

Use `xiao_nrf52840_ble` for both XIAO modules. A Sense that rejects the UF2 needs the shared serial ZIP. Use `heltec_mesh_tower_v2_sdcard` for MeshTower V2 and V2H.

Keep power connected through restart. Check `get bootloader.ver` for OTAFIX 2.4.16 (`0x020410FF`). If interrupted, reconnect using the same package. After an in-place erase you may need a full reinstall. [Recovery controls](../README.md#recover-a-radio-in-dfu-mode)

</details>

<details>
<summary>Test results and limits</summary>

- All 40 source targets passed local build and reset emulation. The 23 signed-only templates passed startup and board-pairing checks.
- Nine connected radios ran 2.4.16 candidates and returned to their original applications. The bench covered RAK3401, GAT562, MeshPocket, MeshTower V2, T096, MeshTracker X1, T1000-E, WisMesh Tag and Pro Micro nRF52840.
- On a RAK3401 candidate, a 710,296-byte Secure Bluetooth app transfer resumed at byte 228,123 with the correct CRC after a 15-second disconnect. Startup, app readback, eight application files and checked settings matched. Canceling a separate transfer at 3,840 bytes also preserved them.
- Additional RAK3401 tests covered disconnects at 1, 4,095 and 4,096 bytes. A stalled connection dropped after 60.1 seconds despite status polling. USB returned 61.36 seconds after disconnect in a separate test.
- On RAK3401, the bootloader moved a Linux connection from 48.75 to 15 ms. Secure DFU transferred the 710,296-byte app in 155.7 seconds at 36.5 kbps with 244-byte writes. The original app and data matched after restart. Speeds vary by host.
- Bluetooth testing used Linux. iPhone, Bluefy, physical supply drops and every board and storage combination were outside this test.

</details>
