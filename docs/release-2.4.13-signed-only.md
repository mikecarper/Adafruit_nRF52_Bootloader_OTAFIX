# OTAFIX 2.4.13 Signed-only

This companion release uses source tag `S_v0.11.0-OTAFIX2.4.13` and packed
version `0x02040DFF`. Standard 2.4.13 remains the default release. The
24 board-specific templates require a user-supplied P-256 public key before
installation.

The personalized bootloader requires valid signatures for Secure BLE DFU,
Legacy BLE DFU, and USB serial DFU. It omits USB mass-storage firmware
updates. The MeshCore LoRa bootloader update path uses its existing Ed25519
trust list and admin approval.

## Browser flasher

Choose the exact nRF52840 board. **Standard OTAFIX bootloader** loads the
regular release ZIP. **Signed-only OTAFIX bootloader** accepts a generated
key, an imported private or public PEM, or a passphrase and recovery ID.
Leave the ID empty for a new passphrase-derived key. Save the displayed
ID and the phrase to recreate the key. The flasher
downloads a private PEM backup when it generates a key and stores a
non-exportable signing key in the browser.

Prepare the signed-only bootloader and review the usual board and reinstall
checks. After installing the bootloader, sign the matching application ZIP
using **Sign loaded application** before reinstalling it via serial DFU.

With a running, compatible MeshCore application, an authenticated LoRa
admin can replace a lost BLE signing key. The browser prepares a signed
bootloader `.mota` carrying the replacement public key and shows the
temporary signer enrollment and installation steps.

## Command line

Download `otafix_bootloader.py` from this release. List exact board IDs and
prepare the standard DFU ZIP with Python 3.

```sh
python3 otafix_bootloader.py --list
python3 otafix_bootloader.py --board heltec_t114
```

Install Python's `cryptography` package for signed-only preparation.
Generate a private key or import your own P-256 PEM.

```sh
python3 otafix_bootloader.py --board heltec_t114 --signed-only --generate-key owner.pem
python3 otafix_bootloader.py --board heltec_t114 --signed-only --key owner.pem
python3 otafix_bootloader.py --board heltec_t114 --signed-only --passphrase-key owner.pem
```

The passphrase option prompts in the terminal and prints the recovery ID.
Pass the original ID with `--recovery-id` to recreate a key. The browser and
CLI use the same derivation. Common passwords make signing keys easier to
guess.

Use the prepared ZIP with the normal DFU review and install flow, or pass
`--port` to invoke `adafruit-nrfutil` against an explicitly selected DFU port.
Keep the private PEM secure and plan to reinstall a compatible signed application
after the combined SoftDevice and bootloader update. Sign a Legacy application
ZIP with the same private key before transfer.

```sh
python3 otafix_bootloader.py --sign-application application.zip --key owner.pem
```

For LoRa key replacement, add `--mota-sign-key trusted-ed25519.key` to prepare
a `.mota` with motatool. The running MeshCore target must trust the Ed25519
public key. Use the target's reported MID and hash to confirm installation.

## Qualification

These are board-bound signed-only templates. The standard release notes
record hardware qualification for the standard images. Secure template
qualification verifies exact board and layout identity, key insertion,
whole-image CRC, and signed LoRa package validation. Physical installation
of the signed-only images remains pending.
