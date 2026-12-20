# OTAFIX 2.4.21

[Download the standard release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.21)

## Bluetooth updates in the Nordic app

On nRF52840 boards with a working application, manual Bluetooth
DFU now opens Legacy mode. Select the original **Legacy application ZIP**
for your exact board. This works with MeshCore and Meshtastic.

| What you want to install | How to start Bluetooth DFU |
| --- | --- |
| Legacy ZIP | Enter Bluetooth DFU with the board buttons. On supported MeshCore builds, use `start ota legacy`. |
| Secure ZIP or web flasher update | Use `start ota secure` on MeshCore builds that support it. The original `0xA8` application request also enables both services. |
| Application on a radio with no valid app | Bluetooth recovery offers both services. Use the ZIP for your updater and board. |

Already in Bluetooth DFU? Disconnect other apps and open **Switch Bluetooth
DFU mode** in the [web flasher](https://mikecarper.github.io/meshfirmware/).
Choose **Request Secure DFU** to enable both services or **Request Legacy
DFU** to offer Legacy alone. Select the radio and wait for it to reappear
before reconnecting in your updater. The change lasts one session, sends
no firmware and preserves signature requirements. Finish any active transfer
first. Earlier bootloaders require the entry methods above.

On GAT562 carriers with a joystick, hold the joystick down by itself, tap
RESET and release the joystick for Legacy mode. On older MeshCore builds,
`start ota` can still open both services. Check the command support in
your installed application.

On standard builds, if Nordic reports **INVALID OBJECT** at the start of a Legacy
application update, wait for the radio to reappear, select it again and
**retry the same ZIP once**. The bootloader recognizes the 14-byte Legacy
header with a matching SoftDevice ID before any erase. On disconnect it
restarts with just Legacy DFU for one session. Partial Secure transfers
remain resumable. If the problem persists, check the board and ZIP format.

The standard release accepts unsigned application updates. On signed-only
builds, manual entry also selects Legacy. Use a Legacy ZIP signed with the
owner's key or password. Both Bluetooth modes and Nordic USB serial DFU
enforce that signature for application and bootloader updates.

## Choosing a download

- Choose the exact board and storage profile from the [download manifest](bootloader-download-manifest.md).
  There are 23 standard profiles. The RAK3401 and RAK4631 use the Auto profiles.
- For compatible LoRa installs use `OTAFIX-2.4.21-bootloader-mota.zip`.
  The bundle contains signed bootloader updates. See the [LoRa guide](mota_signing.md).
- Reserve `OTAFIX-2.4.21-R_recovery.zip` for [profile recovery](recovery-allow-all.md).
  It contains 28 profiles. Keep the matching application available in case
  you need to reinstall it after updating the bootloader.

**Back up your identity, settings, contacts and channels before flashing.**
The [2.4.20 application size limits](release-2.4.20.md) still apply.
Large applications can overwrite stored data. The packed version is `0x020415FF`.

See the [RAK3401 Bluetooth retry tests](secure-dfu-all-boards-test.md#automatic-legacy-retry-on-rak3401-auto)
for the hardware checks and the Android library test.
