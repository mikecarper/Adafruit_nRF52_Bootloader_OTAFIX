# OTAFIX 2.4.14 Signed-only

Choose this edition if you want the bootloader to require your signature
for every Nordic USB serial or Bluetooth application update. For USB
drag-and-drop recovery and ordinary unsigned updates, choose the
[standard 2.4.14 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.14).

In the [browser flasher](https://mikecarper.github.io/meshfirmware/), select
your exact board, open the signed-only bootloader option and provide your
P-256 key. Save the key backup. Install the personalized bootloader and
use the same key to sign the application you reinstall.

The [signed-only downloads](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/S_v0.11.0-OTAFIX2.4.14)
provide exact-board templates and the command-line helper. The version is
`0x02040EFF`. The flasher pairs each template with its matching standard
2.4.14 DFU package and verifies the personalized image before transfer.
See the [signing instructions](secure-dfu-all-boards-test.md#browser-owned-signing-keys)
for key storage and LoRa key replacement.

## Command line

Download `otafix_bootloader.py` from the signed-only release. To prepare a
T1000-E update with an existing signing key, run the following commands in
the download folder. Use `--list` to find the profile for another board.

```sh
python3 otafix_bootloader.py --tag v0.11.0-OTAFIX2.4.14 --board t1000_e --signed-only --key owner.pem
python3 otafix_bootloader.py --sign-application application.zip --key owner.pem
```
