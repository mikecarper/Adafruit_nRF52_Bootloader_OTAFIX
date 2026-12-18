# OTAFIX 2.4.18 hardware qualification

## Evidence by revision

On 2026-12-18 the operator confirmed that the T096 buttons work. The
report does not identify a specific binary or include timings for a second
RESET during startup. Keep this distinct from a timed reset test.

The 2026-12-18 firmware at `82f6774` passed USB serial bootloader
installation, mounted UF2 application writes and readback on GAT562 30S,
RAK3401 Auto, T096, T1000-E, MeshTracker X1, WisMesh Tag, MeshPocket,
MeshTower V2 SD and a ProMicro USB fixture. A T1000-E host FAT read error
during reboot prompted a byte check and a second successful mounted write.
Both repeaters installed a signed application delta over LoRa. With the
stock one-second serial acknowledgement timeout, the first bootloader
packet took 233 ms on GAT562 and 226 ms on RAK3401 Auto. The GAT562
previously took 4.4 seconds when the staging decision hashed the app.

The release workflows use the last firmware source change for USB volume
timestamps. Changes to the signing helper and documentation can then be
checked against the same device binaries. See the
[release results](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.18)
for the completed Bluetooth and LoRa runs.

The 2026-12-17 MercerWoodMesh run used the original candidate at
`39b26294de89fb659e86ce7b6f912b7b4c44975a`. Eight MeshCore radios and a
ProMicro USB fixture upgraded from 2.4.17. All ten mounted UF2 writes
passed, including both directions on a RAK3401 Auto. The original application
lengths and checksums were restored. A GAT562 30S resumed a Secure BLE
application update after disconnecting at 4,096 bytes. A RAK3401 Auto
verified installer space reclamation with the bootloader already installed.
Two initial serial transfers needed retries. This run did not cover
signed-only hardware, power loss, or the later Nordic staging and button
changes. These results do not qualify binaries from a different commit.

The final release notes should identify the exact revision tested and list
any tests without physical coverage. See the [2.4.18 release notes](release-2.4.18.md)
for the changes under test.

## Physical checks for each new candidate

| Target and check | Result | Evidence to collect |
| --- | --- | --- |
| Heltec T096 (ST7735S): two fast physical RESET presses, including a second press during bootloader startup | NOT RUN | Pin-press timing, USB drive identity and version, display state, and return to the original app. |
| Heltec T114 (ST7789): same fast double-RESET and startup check | NOT RUN | The same observations on the other display controller. |
| Compatible MeshCore combined installer on an exact board profile | NOT RUN | Exact installer and permanent-app hashes, verified permanent-app size/CRC before and after sealing and reclaim, booted app identity, firmware report, and a `CURRENT.UF2` readback that describes the permanent app rather than the disposable installer. Preserve a settings backup. |
| RAK3401 Auto and RAK4631 Auto: signed successor bootloader using the upper internal staging slot | NOT RUN | For each board, show the verified live app ends below the slot, the usual slot is too small, and the full upper 40 KiB starts erased. Record exact-board package hash/signature, installed bootloader version and CRC, and unchanged app bytes and identity after installation. |
| RAK3401 Auto and RAK4631 Auto: interrupted upper-slot transfer and installation | NOT RUN | Controlled power-cut point, before/after flash and settings readback, boot and recovery outcome. A partially written upper slot must not be treated as a reusable verified package after power loss; restore through a known-good supported path. Also exercise the erased-slot and live-app-boundary rejection gates before any destructive write. |
| Mounted UF2 application update | NOT RUN | Use the [physical drive-copy gate](../test/README.md#physical-usb-drive-copy-gate): both directions on a wired RAK3401 with distinct hash-pinned apps and SWD payload comparison, plus an S140 7.3.0 board. Keep the runner JSON report, flush and kernel I/O results, application USB return, and CLI version reply. |

Record both T096 and T114 CMake build results with the final exact-tag
artifacts. A successful build does not demonstrate physical display behavior.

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
