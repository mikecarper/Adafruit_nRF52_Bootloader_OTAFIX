# OTAFIX 2.4.23

**Withdrawn.** These notes describe the 2.4.23 build. For current downloads
and installation instructions, see the [stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

**Already running 2.4.23?** Keep using ordinary codec 2 application deltas.
See [upgrading directly to 2.4.25](release-2.4.25.md) for the planned update.

- **RAK3401 Auto and Heltec T096** can temporarily use 48 KiB more flash and 20 KiB more RAM for compatible MeshCore LoRa updates. Legacy and Secure Bluetooth DFU remain available.
- **MeshTracker X1 and T1000-E** can receive full applications and deltas over LoRa using external flash. Both need matching MeshCore firmware.

**Upgrading a RAK3401 Auto or T096 by Nordic DFU?** Use the board-specific **`-bl.zip`** and keep S140 6.1.1 installed. Back up settings and keep the matching application ready.

<details>
<summary>Storage, compatibility and recovery</summary>

The same 23 standard profiles fit in the existing 40 KiB bootloader area.
RAK3401 Auto and T096 compress S140 locally for compatible updates.
The loader checks the restored stack before Bluetooth starts. These profiles
reject DFU packages that include a SoftDevice. The combined HEX remains
available for initial programming. Use the [standard compression guide](gp37-field.md#standard-bootloaders)
for details.

The trackers use up to 1 MiB of available LittleFS space for the signed
application package. X1 shares its existing filesystem. T1000-E shares
the Reader volume and keeps saved builds in their existing raw storage.
Bootloader self-updates still use internal staging. See the
[tracker storage guide](meshtracker-x1-qualification.md).
Use a MeshCore build with the `ota cancel` fix when retrying a full
image after a timeout.

If the device stays in DFU after a bootloader update, install its matching
application. See [USB update behavior](release-2.4.22.md) and
[Bluetooth mode selection](release-2.4.21.md).

See the [build and physical radio results](qualification-2.4.23.md).

</details>
