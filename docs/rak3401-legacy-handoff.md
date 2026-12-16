# RAK3401 recovery after Bluetooth DFU

If the radio already reports OTAFIX 2.4.16, leave the bootloader in place.
Connect the DFU port to the [web flasher](https://mikecarper.github.io/meshfirmware/),
choose the matching RAK3401 hardware and role, and use **Update** with an
application-only build that fits. Skip factory erase. Check the application
version after reconnecting. A factory eraser can itself appear bootable.

## Hardware tests on 2026-12-15

One physical RAK3401 received the published combined
`wiscore_rak3401_auto_bootloader-v0.11.0-OTAFIX2.4.16_s140_6.1.1.zip`
over Legacy Bluetooth DFU from each of the following starting versions.
The package SHA-256 was
`b5894a3f7bc7afd6074f192ee996efce13ce27b2028ef914c9011f44cad7e804`.

| Starting loader | Result after activation |
| --- | --- |
| [RAK OEM 0.4.2](https://github.com/RAKWireless/WisBlock/releases/tag/0.4.2) | Installed 2.4.16, then reported image rejected. Tested with debugger-requested DFU entry and 20-byte Bluetooth packets after a large-packet timeout. |
| 0.9.2-OTAFIX2.3-BP1.4 | Installed 2.4.16, then reported image rejected. A subsequent application-only USB flash booted the Keymind Cascade Full repeater, verified by CLI. |
| OTAFIX 2.4.12 | Installed 2.4.16 and finalized. No bootable application remained. |
| OTAFIX 2.4.15 | Installed 2.4.16 and finalized. The official v1.19.0 repeater and Keymind Cascade repeater both subsequently started over USB. |

[RAK documents the shared RAK3401 and RAK4631 OEM loader](https://docs.rakwireless.com/product-categories/wisblock/rak3401/bootloader-update/).
The combined transfer stages 191,976 bytes beginning at the application
address `0x26000`. A second installation is required for MeshCore.

## Two separate failures

**Legacy update record.** OEM 0.4.2 and 0.9.2 left identical settings pages
at `0xFF000`. Both saved zero in the image CRC field after validating the
transfer. The actual CRC16 was `0x2A11`. SWD readback matched the complete
staged package, the installed 151,016-byte S140 and the installed 40,960-byte
bootloader. Released 2.4.16 still treated the copy as pending and retried
validation on restart.

The local test build finalized a replay of the captured record on the
board with its own matching staged and installed bytes. It accepts this
legacy record only to confirm a completed copy. It cannot initiate a copy
from the unchecked record. Host tests reject mismatched bytes, invalid
layout and invalid checksums on sealed records.

**Bluetooth retry.** With both services present, sending the official
`RAK_3401_repeater-v1.19.0-a292187.zip` Legacy init packet over Secure DFU
returned `60 04 05` (invalid object). After reconnect, 2.4.16 still reported
all 14 rejected command bytes, keeping the receiver reserved for Secure DFU.
The patched radio returned zero bytes on reconnect. Partial commands and
transfers that have started writing retain their existing recovery behavior.
Use the correct ZIP format for the selected service.

The [separate USB size tests](https://github.com/mikecarper/meshfirmware/blob/aec88dd/docs/test-results/rak3401-dfu-2026-12-15.md)
show why a bundled application could also fail repeatedly. The field
report lacked the application ZIP and the transfer log, so the tests
cannot establish which retry failed on that individual radio.
