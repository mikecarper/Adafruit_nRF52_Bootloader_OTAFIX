# OTAFIX 2.4.18

This release adds support for MeshCore installers that carry a disposable copy of the bootloader. On compatible builds, the permanent application can use the same LoRa update as its ordinary application-only counterpart.

- The bootloader validates the full install before it records the permanent application's checksum. It writes one previously unused word in the settings page. It never erases that page or rewrites the application to reclaim storage.
- A low supply, interrupted write or missing marker leaves the original whole-bank checksum in force. MeshCore must verify the new record before reusing any installer space.
- Only matching MeshCore builds can take advantage of this. Installing 2.4.18 alone does not shrink an existing 2.4.17 image. After reusing that space, reinstall an ordinary application before reverting to an older bootloader.

Use the exact board profile. Back up settings first. For older bootloaders up to 2.4.15, use the supported USB or compatible LoRa update path. A SoftDevice plus bootloader DFU ZIP still needs a separate application install.

Qualification covers builds, emulated startup, and host tests for checksum verification, interrupted writes, and reusing the installer bytes. Physical upgrade and power-interruption tests remain outstanding.
