# OTAFIX 2.4.24

**Withdrawn.** These notes describe the 2.4.24 build. For current downloads
and installation instructions, see the [stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

**Already running 2.4.24?** On RAK3401 Auto and Heltec T096, leave S140
intact for Upkr packages up to 4,096 bytes. See the
[2.4.25 candidate notes](release-2.4.25.md) for the fix and direct upgrade.

All 23 standard nRF52840 bootloaders can apply [signed Upkr application
deltas](upkr-deltas.md) from the storage their boards support. The bootloader
expands the patch a frame at a time during installation. MeshCore can still
use DEFLATE on individual 2 KiB radio blocks when that saves space.

## LoRa data packets measured at Mercerwood

| Receiver | Storage | Ordinary delta | Upkr delta | Reduction |
| --- | --- | ---: | ---: | ---: |
| RAK3401 Auto | Internal flash and retained RAM | 65 | 57 | 12.3% |
| MeshTracker X1 | External QSPI | 68 | 59 | 13.2% |

Each comparison used the same base, target and sender on that link. We added
12 KiB of sample firmware data after the application code and updated its
version and hash. We downloaded the ordinary delta without installing it,
cleared the session, then installed the Upkr delta. Both used adaptive
DEFLATE. The sender counted DATA packets including retries. Discovery,
requests and proofs are separate. Savings vary with the firmware pair.

## Compatibility

- Install an Upkr-aware MeshCore receiver with an ordinary update first.
  A bootloader reporting `codecs=0xd` cannot by itself upgrade the receiver.
- Choose a signed codec 3 package only when the sender, receiver and
  bootloader support it. Codec 2 still works. Full images and bootloader
  updates use their existing formats.
- Back up settings and keep the application installer available. On
  RAK3401 Auto and T096, use the board-specific `-bl.zip` for Nordic DFU
  and keep S140 6.1.1 installed.
- Keep power connected during installation. A reset during an in-place
  rewrite can require local DFU recovery.
