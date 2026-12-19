# OTAFIX 2.4.20

## Larger application installs

A RAK3401 could reject the Meshtastic 2.8.3 1-watt UF2 when an earlier
application or saved data occupied upper flash. Windows could report a
copy error even with a valid source file. The new single-bank nRF52840
bootloader accepts a replacement application up to the start of the
bootloader at `0xF4000`, regardless of existing data in that space.

**Back up your node identity, settings, contacts and channels first.**
UF2 and Nordic DFU application installs can overwrite both MeshCore
filesystems without a prompt. An application that needs internal storage
must still leave room for it. A full-size image leaves no internal space
for these filesystems. Entering DFU alone does not install an application.

| Installed SoftDevice | Application start | Maximum payload | Application-only UF2 blocks |
| --- | --- | ---: | ---: |
| S140 6.1.1 | `0x26000` | 824 KiB | 3,296 |
| S140 7.3.0 | `0x27000` | 820 KiB | 3,280 |

Each 512-byte UF2 block carries 256 bytes of firmware. The limits above
apply to the application payload. On S140 6.1.1, images above 696 KiB
can reach ExtraFS and images above 796 KiB can reach the primary filesystem.
Both thresholds are 4 KiB lower on S140 7.3.0.

An application UF2 that declares more blocks than the installed
SoftDevice permits fails before erasing flash. The USB drive remains
available for a smaller UF2 in the same session. Other malformed transfers
can still require a reset before retrying.

The MBR, SoftDevice, bootloader and its two reserved pages remain outside
the application range. A valid recorded application can be read back up to
the new limit through `CURRENT.UF2`. The fallback for unknown image lengths
keeps its previous limit. The Bluetooth stack, pairing, update protocols
and LoRa staging layout are unchanged.

## Installation

Download the [standard release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.20)
for the exact board and storage profile. Install the bootloader first.
Keep a matching application ready to reinstall if the device stays in DFU.
The RAK3401 Auto drive is labelled `3401A`. Check `INFO_UF2.TXT` for
`OTAFIX2.4.20` before retrying the application UF2.
This 2.4.20 build replaces the earlier 2.4.20 download. Radios already
running the earlier build need the replacement bootloader to gain the
oversized-file retry fix. The version text remains `OTAFIX2.4.20`.

Use the [recovery bridge](recovery-allow-all.md) only to repair an incorrect
board profile. The signed bootloader mOTA bundle is for compatible LoRa
updates. It contains bootloaders, not application firmware.
