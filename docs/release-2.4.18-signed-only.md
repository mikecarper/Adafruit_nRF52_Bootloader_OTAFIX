# OTAFIX 2.4.18 Signed-only (draft)

**Unpublished:** The GitHub signed-only companion remains a draft. Its 2.4.18 assets are not public. [Source tag](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/tree/v0.11.0-OTAFIX2.4.18) · [Standard 2.4.18 notes](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/v0.11.0-OTAFIX2.4.18/docs/release-2.4.18.md)

This optional edition requires an owner P-256 signature for Nordic USB serial and Bluetooth application updates. It omits UF2 firmware writes. Personalize the exact-board template with your public key before installation; an empty-key template is not usable. Back up the private key or exact password, and sign each application with the same key.

When the standard and signed-only assets are published, the [browser flasher](https://mikecarper.github.io/meshfirmware/) can pair the template with the matching standard DFU package and verify the personalized image. A combined SoftDevice and bootloader DFU ZIP requires a separate application install. The signed-only version is `0x020412FF`. See the [signing instructions](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/v0.11.0-OTAFIX2.4.18/docs/secure-dfu-all-boards-test.md#browser-owned-signing-keys) for key storage and LoRa key replacement.

<details>
<summary>Command line after publication</summary>

Use the [command-line helper](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/v0.11.0-OTAFIX2.4.18/tools/otafix_bootloader.py) with a published standard release and signed-only companion. It rejects draft releases. For a T1000-E with an existing P-256 key:

```sh
python3 otafix_bootloader.py --tag v0.11.0-OTAFIX2.4.18 --board t1000_e --signed-only --key owner.pem
python3 otafix_bootloader.py --sign-application application.zip --key owner.pem
```

Use `--list` to find another exact board profile. To derive the same key in the field, use `--password` instead of `--key owner.pem` in both commands and enter the same password.

</details>
