# OTAFIX 2.4.17 Signed-only

Choose this edition if you want the bootloader to require your signature
for every Nordic USB serial or Bluetooth application update. For USB
drag-and-drop recovery and ordinary unsigned updates, choose the
[standard 2.4.17 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.17).

In the [browser flasher](https://mikecarper.github.io/meshfirmware/), select
your exact board and the signed-only option. Generate a P-256 key, import
one or derive it from a password or sentence. Keep a backup of the key or
the exact password. Install the personalized bootloader and sign each
application with the same key. The template itself cannot be flashed.

The [signed-only downloads](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/S_v0.11.0-OTAFIX2.4.17)
provide exact-board templates and the command-line helper. The version is
`0x020411FF`. The flasher pairs each template with its matching standard
2.4.17 DFU package and verifies the personalized image before transfer.
See the [signing instructions](secure-dfu-all-boards-test.md#browser-owned-signing-keys)
for key storage and LoRa key replacement.

For changes since 2.4.16 and the comparison with oltaco's release,
see the [standard release notes](release-2.4.17.md).

## Command line

Download `otafix_bootloader.py` from the signed-only release. To prepare a
T1000-E update with an existing signing key, run the following commands in
the download folder. Use `--list` to find the profile for another board.

```sh
python3 otafix_bootloader.py --tag v0.11.0-OTAFIX2.4.17 --board t1000_e --signed-only --key owner.pem
python3 otafix_bootloader.py --sign-application application.zip --key owner.pem
```

To derive the same key in the field, use `--password` in place of
`--key owner.pem` in both commands. Enter the same password when prompted.

## Matching files

Each template is named for its matching standard board profile. Use the
2.4.17 ZIP for that profile. A different board or version must be selected
and personalized separately.
