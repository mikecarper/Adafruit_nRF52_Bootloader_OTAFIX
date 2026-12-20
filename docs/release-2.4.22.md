# OTAFIX 2.4.22

Standard single-bank nRF52840 bootloaders now allow a USB bootloader UF2
update even when no separate 40 KiB slot fits. The bootloader still looks
for a way to keep the app first.

**Back up your settings and have the matching app ready before copying.**
If no separate slot fits, the bootloader marks the app invalid and uses
ten pages of application flash below ExtraFS. Reinstall the app after the
update. An interrupted copy or a file that fails final validation can also
require an app reinstall. The bootloader still checks the board and image
before replacing itself.

## Upgrading from 2.4.21

The installed bootloader controls the copy. If 2.4.21 refuses a bootloader
UF2 because it cannot find a separate slot, use the matching Nordic DFU ZIP
over USB serial or Bluetooth. The new fallback applies to subsequent
bootloader updates once 2.4.22 is installed.

[Application size limits](release-2.4.20.md), [Bluetooth mode selection](release-2.4.21.md),
LoRa updates, signed-only builds and dual-bank behavior are unchanged.
Crash recovery still defaults to Legacy Bluetooth when the app passes
validation. Without a valid app, Bluetooth recovery offers both services.
