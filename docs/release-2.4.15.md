# OTAFIX 2.4.15

Current release: [OTAFIX 2.4.17](release-2.4.17.md). [Download 2.4.17](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.17). Historical versions and qualification evidence below are retained as recorded.

[Download the standard bootloader for your board](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.15).
The packed version is `0x02040FFF`.

## Recovery and progress

- If a Legacy serial upload stops making progress for 20 seconds, the
  bootloader restarts the USB session. Wait for the USB port to reappear
  and start the upload again. The timeout allows the stock Adafruit
  uploader to prepare large applications. The idle timeout remains 12 minutes.
- A 15-second watchdog guards Bluetooth startup on all boards. If startup
  stalls, the bootloader tries the installed application or a pending restore.
  A bootloader-owned watchdog can add up to 15 seconds before the app starts.
  A watchdog already running keeps its existing settings.
- After an interrupted SoftDevice update, the bootloader checks the staged
  package at its saved address and resumes installation. Keep the radio
  powered throughout the update and reinstall the application afterward.
- The primary LED pulses on writes. Two flashes indicate a timeout and
  three indicate an interrupted or failed update. A solid LED during the
  watchdog wait indicates a verified application. Supported displays show
  transfer progress and restart status. A display timeout leaves recovery
  available over the permitted transports.

## Downloads

The [board manifest](bootloader-download-manifest.md) covers 24 standard
profiles. Choose the exact board. Use the bootloader UF2 for a supported
in-place update, the combined DFU ZIP for a wired reinstall or the HEX
for SWD. Keep the application installer and a settings backup before using
the combined ZIP. The standard edition accepts unsigned application updates.

The [signed-only edition](release-2.4.15-signed-only.md) requires an owner
key for Nordic DFU. The separate [recovery archive](recovery-allow-all.md)
contains 29 profiles, including historical RAK identities for migration.
Install an exact-board standard or personalized image for normal operation.

For LoRa bootloader updates, use the signed
`OTAFIX-2.4.15-bootloader-mota.zip` bundle and its matching
[updater](mota_signing.md).

## Hardware qualification

On a Mercerwood Heltec T096, interrupting serial DFU after 512 bytes
reopened USB in 21.59 seconds. Stock adafruit-nrfutil then installed the
710,972-byte application. The full CURRENT.UF2 readback, device identity,
contacts and channels matched the originals.

On a Mercerwood RAK3401, the combined USB DFU package was staged and
verified. A controlled reset with one S140 page erased simulated a power
interruption. The recovered SoftDevice and bootloader matched every byte
of the package. The test left shared USB power on.

A separate test stalled Bluetooth stack startup in RAM on the RAK3401.
The watchdog reset the board in 15.47 seconds and the application returned.
Flash readback matched the original application and 128 KiB of reserved
storage. SWD captured the write pulses in the primary LED's PWM sequence.
Host tests checked screen rendering. Panel output was not visually inspected.
