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

## Independent failure modes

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

**First-page Bluetooth write.** On December 16, a working RAK3401 on
released 2.4.16 failed twice while receiving a 440,068-byte application
over Legacy DFU in 20-byte packets. The second attempt hit S140 6.1.1
assertion ID 1 at `0x14AA6`. This can happen independently of a pending
OEM record. The receiver had submitted a 4,080-byte write. The preview
limits each write to 256 bytes and holds the source buffer until the
final completion. It still erases one physical page at a time.

Preview `0x02041105` completed a 710,296-byte Legacy application transfer
on the same board using 20-byte packets. The application answered before
and after reset. Flash readback matched the full application. A separate
test confirmed three bursts of sixteen 243-byte packets across two page
boundaries. These are hardware checks of a local build.

## Buffer and power checks after the hardware run

The 4 KiB RAM buffer protects the start of the application. The 256-byte
limit applies to individual nRF52 SoftDevice writes. On Legacy Bluetooth
the 4,080-byte prefix in this failure takes 16 such writes. Later packets
already fit within 244 bytes. Secure Bluetooth buffers a 4 KiB object and
submits up to 240 bytes at a time. The web flasher's 512-byte USB packets
are split into two direct writes.

Each completed flash write is compared with the original buffer before
the next chunk is submitted. No second page buffer is needed. Host tests
inject corruption in the first and second 256-byte chunks and a four-byte
tail. None advances to the queued erase. Readback cannot prevent a
SoftDevice assertion before completion. The write size limit remains in
place for that reason.

The host tests exercise 7,875 combinations of Legacy payload width
(20 through 244 bytes), packet receipt interval and image size. They delay
flash completion and check the erase boundary, receipt offsets, final
buffer ownership and byte order.

A simulated power warning during the first 256-byte write previously
allowed another 17 writes and a page erase in the queued 4,480-byte test.
The flash queue now checks the power warning before dispatching each
operation, including retries. An operation already submitted can finish.
After the warning, queued work is refused. A failed erase cannot advance
the bank to the cleared state. These checks simulate a warning while the
processor is running. They do not test a physical power cut or guarantee
recovery of overwritten bytes on a single-bank board.

The [separate USB size tests](https://github.com/mikecarper/meshfirmware/blob/aec88dd/docs/test-results/rak3401-dfu-2026-12-15.md)
show why a bundled application could also fail repeatedly. The field
report lacked the application ZIP and the transfer log, so the tests
cannot establish which retry failed on that individual radio.
