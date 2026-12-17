# OTAFIX 2.4.18

- Fast double RESET presses now reach the USB drive, including presses during bootloader startup.
- Compatible MeshCore installers can reclaim their embedded bootloader after the permanent application is verified.
- RAK3401 Auto and RAK4631 Auto can use an erased upper staging slot for a later bootloader update when the live app is too large for the usual slot.
- Firmware reports and `CURRENT.UF2` describe the permanent app after installer space is reclaimed.

<details>
<summary>Compatibility and recovery details</summary>

The bootloader seals the permanent app with one previously unused settings word after checking the full install. An incomplete seal keeps the original full image checksum. Only matching MeshCore builds can reuse installer space. Installing this bootloader alone does not shrink an existing app.

After reusing installer space, reinstall an ordinary application before reverting to an older bootloader. Use the exact board profile. Back up settings first. A SoftDevice plus bootloader DFU ZIP still needs a separate application install.

The upper staging slot is used only when its entire 40 KiB range is erased and the verified app ends before it. An interrupted transfer can retry during the same boot. After power loss with a partial upper slot, use another supported update path.

Reset causes containing both a pin event and a fault are ambiguous. Two further RESET presses are required to enter USB mode.

</details>

Builds, emulated startup, and host tests cover these changes. Physical upgrade and power interruption tests remain outstanding.
