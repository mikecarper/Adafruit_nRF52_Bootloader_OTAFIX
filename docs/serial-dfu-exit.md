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

The serial handler only queues the validated request. The scheduler calls the
same `bootloader_dfu_exit_if_idle()` gate used by an idle disk eject. That gate
requires the update lifecycle to be idle, no serial/BLE bank transfer, no
unfinished or active UF2 session, no Secure DFU session, and a valid existing
application. A refused request leaves DFU available. A permitted request closes
the serial transport and discards later queued packets before leaving DFU;
it does not invoke DFU transfer validation/activation or a settings write.

Send it only on an explicitly selected idle bootloader connection, once per
user request. If the application does not return, keep the connection and offer
a normal physical reset or disk eject. Do not automatically retry the control
or reset a radio with an active or interrupted firmware operation.

Host regressions cover the real HCI/SLIP path, CRC and exact payload checks,
sequence preservation, scheduler-only execution, rejected busy/invalid states,
and queued START versus exit ordering. T096 and T114 test-version builds are
also required; physical serial-exit qualification remains a separate step.
