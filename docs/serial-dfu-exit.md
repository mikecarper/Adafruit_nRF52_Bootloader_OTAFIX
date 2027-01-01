# Return from serial DFU to the installed application

The restart-only control returns an idle OTAFIX serial DFU session to its
existing application. It does not start a firmware transfer, erase or program
flash, activate a pending image, change settings, or clear an interrupted
transfer. An updater can use it before reconnecting to capture a fresh settings
backup.

Send one Nordic HCI vendor packet using reliable sequence **0**, the normal
HCI header checksum, CRC16 and SLIP framing. Its payload is exactly 16 bytes:

```text
06 00 00 00 4f 54 41 46 49 58 2d 45 58 49 54 31
```

The first word is little-endian packet type `6`; the remaining twelve bytes
are ASCII `OTAFIX-EXIT1`. The receiver checks the complete HCI framing and CRC
before recognizing this exact payload. Short, oversized, or altered requests
do not qualify for the control path.

This one control is sequence-neutral: the receiver delivers it even when its
sequence differs from the next ordinary DFU packet, and does not advance that
sequence. The HCI acknowledgement contains the unchanged next receive sequence.
An older idle bootloader expects sequence `1`, so a sequence `0` request is
ignored and leaves the normal uploader's initial state intact. Do not send
START, INIT, DATA, STOP, or an activation command to try to force a return.

The transport acknowledgement proves receipt only. It is not a capability or
success response: older bootloaders can acknowledge without understanding the
control, and a supported bootloader can refuse the idle-exit gate. Never treat
an acknowledgement, port close, or disconnect as proof that the application
started. Wait for its application port, read its role and public identity, and
match any identity previously established for the intended radio before taking
a backup.

The serial handler queues the validated request. The scheduler checks the
same transport ownership conditions as an idle disk eject. The current-app request
requires the update lifecycle to be idle, no serial/BLE bank transfer, no
unfinished or active UF2 session, no Secure DFU session, and a valid existing
application. A refused request leaves DFU available. A queued firmware write takes precedence, including one received after the request.
A permitted request closes the serial transport before leaving DFU;
it does not invoke DFU transfer validation/activation or a settings write.

Send it only on an explicitly selected idle bootloader connection, once per
user request. If the application does not return, keep the connection and offer
a normal physical reset or disk eject. Do not automatically retry the control
or reset a radio with an active or interrupted firmware operation.

Host regressions cover the real HCI/SLIP path, CRC and exact payload checks,
sequence preservation, scheduler-only execution, rejected busy/invalid states,
and queued START versus exit ordering. On the Mercerwood T096, an explicit
idle exit returned the application USB port in 1.51 seconds on the
[2.4.14 preview 2 build](release-2.4.14.md#hardware-qualification).

## Retrying a stalled upload

In the development build, Legacy serial DFU waits up to 30 seconds for the
first INIT packet after START. This allows the stock Adafruit uploader to
pause while preparing a large image. Once INIT begins, 15 seconds without
progress triggers a restart. The timer starts again when flash preparation
finishes. [OTAFIX 2.4.15](release-2.4.15.md) and
[2.4.16](release-2.4.16.md) use 20 seconds for both phases.

Keep USB connected, wait for the port to return, check the same board
identity and restart the upload from the beginning. An idle port without
a transfer keeps the normal 12-minute timeout.

## Start a saved slot

### Discover the installed boot controls

On the selected bootloader port, SLIP-frame the four bytes `2b 0d 00 c8`.
This read-only HCI type 13 request leaves the firmware transfer sequence and
idle timeout untouched. An idle bootloader replies with four SLIP-framed
bytes: `40 | flags`, `0d`, `00`, and the two's-complement header checksum.
Bit 0 advertises starting the current application, bit 1 advertises selecting
saved slots A and B, and bit 2 advertises four button taps to start slot B.
The flags describe the controls compiled into the installed bootloader.
The usual validity and saved-slot checks take place when a control is used.
Older bootloaders and busy sessions can stay silent. An ordinary HCI ACK
does not advertise any of these controls.

With a slot-capable standard bootloader, an explicitly selected idle USB DFU
port also accepts `OTAFIX-SLOTA` or `OTAFIX-SLOTB` in place of the twelve
ASCII bytes `OTAFIX-EXIT1`. The type, sequence, length, checksum, CRC and SLIP
framing are identical. Signed-only, recovery-bridge and storage-less builds
only implement the existing application request.

The bootloader checks whether the selected slot is published and leaves an
unavailable selection in DFU. An eligible choice triggers a fresh reset before
opening storage or changing internal flash. The bootloader checks the slot
contents and installed application before replacement and verifies the
installed result. Keep the radio powered while it restores a different build.

In the meshfirmware flasher, select the DFU port and open **Advanced options &
troubleshooting → Start firmware from USB DFU**. To use the meshfirmware
Python helper instead, supply the selected port and the radio's USB serial:

```sh
python tools/otafix_boot_app.py --port COM8 --expected-serial YOUR_USB_SERIAL --slot B
```

The slot argument accepts `current`, `A` or `B` and defaults to `current`.
On boards with a configured user button, press and release it four times within
two seconds while DFU is idle to request slot B. Three taps still reboot normally.
An HCI ACK only confirms receipt. USB reappearance confirms application mode.
Reconnect and check the running app's identity and version. For the
combined loader, see [whole-bank provisioning](whole-bank-switching.md).
