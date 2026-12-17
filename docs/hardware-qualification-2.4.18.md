# OTAFIX 2.4.18 hardware qualification

**Status: NOT RUN.** No physical 2.4.18 upgrade, reset, installer-reclaim,
mounted-drive write, or power-interruption result is recorded here. Host tests,
emulation, and builds do not count as a physical pass. See the
[2.4.18 release notes](release-2.4.18.md) for the behavior under test.

## Available hardware at this workspace

Inventory on 2026-12-17 from the Windows workspace, using `Get-PnpDevice`,
`Get-CimInstance Win32_SerialPort`, `Get-Volume`, and `Get-Command`:

- No identifiable nRF/RAK/Heltec USB device, J-Link probe, or UF2 drive was found.
  The only serial port was the PC's `COM1`.
- `nrfjprog`, J-Link tools, and `arm-none-eabi-gcc` were unavailable on `PATH`;
  `meshcli` was installed.
- Earlier qualification documents describe devices on a MercerWoodMesh
  Raspberry Pi. That remote controller and its present device inventory were
  not inspected. Historical connections are not evidence of current access.

No board was flashed or power-cycled for this inventory.

## Physical checks still required

| Target and check | Result | Evidence to collect |
| --- | --- | --- |
| Heltec T096 (ST7735S): two fast physical RESET presses, including a second press during bootloader startup | NOT RUN | Pin-press timing, USB drive identity and version, display state, and return to the original app. |
| Heltec T114 (ST7789): same fast double-RESET and startup check | NOT RUN | The same observations on the other display controller. |
| Compatible MeshCore combined installer on an exact board profile | NOT RUN | Exact installer and permanent-app hashes, verified permanent-app size/CRC before and after sealing and reclaim, booted app identity, firmware report, and a `CURRENT.UF2` readback that describes the permanent app rather than the disposable installer. Preserve a settings backup. |
| RAK3401 Auto and RAK4631 Auto: signed successor bootloader using the upper internal staging slot | NOT RUN | For each board, show the verified live app ends below the slot, the usual slot is too small, and the full upper 40 KiB starts erased. Record exact-board package hash/signature, installed bootloader version and CRC, and unchanged app bytes and identity after installation. |
| RAK3401 Auto and RAK4631 Auto: interrupted upper-slot transfer and installation | NOT RUN | Controlled power-cut point, before/after flash and settings readback, boot and recovery outcome. A partially written upper slot must not be treated as a reusable verified package after power loss; restore through a known-good supported path. Also exercise the erased-slot and live-app-boundary rejection gates before any destructive write. |
| Mounted UF2 application update | NOT RUN | Use the [physical drive-copy gate](../test/README.md#physical-usb-drive-copy-gate): both directions on a wired RAK3401 with distinct hash-pinned apps and SWD payload comparison, plus an S140 7.3.0 board. Keep the runner JSON report, flush and kernel I/O results, application USB return, and CLI version reply. |

The T096 and T114 CMake builds are required separately by `AGENTS.md`. Record
both build results with the final exact-tag artifacts; this document makes no
claim that either physical display variant has been tested.

## Running and recording the gate

Use a known-good recovery route, exact board identity, and hash-pinned backup
before a destructive test. The Linux-only `tools/uf2_drive_hil.py` validates the
application and selected USB identity without writing when run without
`--execute`. Run its preflight first; use `--execute` only for the identified
board and artifact. The [test instructions](../test/README.md#physical-usb-drive-copy-gate)
require passwordless `sudo -n` for mount/copy/sync/unmount/`dmesg`, stopped
ModemManager, and a real kernel I/O-error check. `--skip-kernel-log` does not
qualify a release.

For each physical result, record the date, controller, board profile, USB serial
and path, SoftDevice, source commit and tag, artifact SHA-256, starting app and
bootloader identities, exact operation and interruption point, raw runner/log
location, final app and bootloader hashes or CRCs, and the restoration state.
Mark a check PASS only after its on-device evidence is captured; retain FAIL and
recovery evidence separately. Do not relabel a preview or host-model result as
an exact 2.4.18 hardware result.
