# OTAFIX for nRF52

## Smaller MeshCore updates over LoRa with Upkr

**OTAFIX decompresses the delta as it applies the update in place.**
The sender compresses the patch with Upkr, and the receiver stores it
compressed. The nRF52 unpacks one frame at a time, so the whole patch
never needs to fit in memory uncompressed.

Even with LoRa transport compression off, Upkr saves staging space on the
device. In this simulated RAK4631 update, the three builds saved **70% to 76%**.

| RAK4631 repeater | Plain delta | Upkr delta | Ratio | Saved |
| --- | ---: | ---: | ---: | ---: |
| Full | 102.0 KiB | 30.2 KiB | 3.38x | 70.4% |
| Reduced sensors | 84.3 KiB | 23.9 KiB | 3.53x | 71.7% |
| SD06 | 46.6 KiB | 11.0 KiB | 4.23x | 76.4% |

These sizes include the entire `.mota` file. Both builds in each pair
report MeshCore 1.19.0. The larger jump from 1.18.0.1 to 1.18.0.2 saved
**34.9%** on the reduced-sensor repeater.
[Compare 39 updates](docs/upkr-deltas.md#rak4631-compression-results).

The 32 standard profiles support signed and unsigned Upkr deltas with a
compatible MeshCore receiver. [Check your board](#update-capabilities-by-board)
or [set up Upkr](docs/upkr-deltas.md).

### How this fork differs

This fork builds on [Adafruit](https://github.com/adafruit/Adafruit_nRF52_Bootloader),
[oltaco's Bluetooth DFU improvements](https://github.com/oltaco/Adafruit_nRF52_Bootloader_OTAFIX)
and [vk496's in-place updater](https://github.com/vk496/Adafruit_nRF52_Bootloader_OTAFIX/tree/feature/ota-delta-apply).
It adds Upkr, MeshCore bootloader updates over LoRa and S140 recovery.
For the Meshtastic Android updater and factory erase files, see
[Meshtastic's bootloader](https://github.com/meshtastic/nRF52_Bootloader).

## A/B firmware switching

**Keep MeshCore in slot B and run a second app in slot A.** For example,
you can switch between MeshCore and Meshtastic on a MeshTracker X1.
The same bootloader handles LoRa OTA. When you switch, OTAFIX saves the
outgoing app and its entire 128 KiB internal settings area, compressing one
page at a time. It verifies both snapshots before restoring the other app
with its own settings.

1. **Check compatibility.** Both apps must match your board and installed
   S140 version. Look for `MC2BANK1` and allow 1,664 KiB plus overhead on
   supported onboard flash, add-on flash or microSD.
2. **Set up the pair.** Back up your data, install the matching MeshCore
   Full Companion in B, then [import an app-only UF2 into A over USB](docs/whole-bank-switching.md#installation).
3. **Switch apps.** Enter USB DFU and select A or B in the flasher.
   On boards with a configured DFU button, **four taps within two seconds**
   while USB DFU is idle always request B. Keep power connected until restart.

External files are shared. Both apps must leave the reserved storage intact.
Snapshots can contain unencrypted keys, so keep removable media secure.

See the [board and storage guide for X1, T1000-E and other radios](docs/tracker-firmware-switching.md)
and [how LoRa updates work with a pair](docs/whole-bank-switching.md#updating-a-paired-radio).

## OTAFIX 2.4.26

[Download OTAFIX 2.4.26](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.26)
for your exact board. Back up your application and settings first.
Keep the matching application handy. A [2.4.22 bootloader UF2 update](docs/release-2.4.22.md)
can use application flash when there is no separate 40 KiB slot.
See [application limits and recovery](docs/release-2.4.21.md) and
[RAK3401 recovery](docs/rak3401-legacy-handoff.md).

Standard OTAFIX accepts unsigned application ZIPs with both Nordic Legacy
and Secure DFU. Use the [ZIP format for your updater](#updating-an-application).
Official LoRa **bootloader** updates use the signed mOTA bundle.

For the first upgrade from 2.4.15 or earlier, use a supported USB or LoRa
bootloader update. Standard 2.4.21 and later can receive future bootloader updates
over Secure Bluetooth on compatible boards. The optional
[2.4.18 signed-only edition](docs/release-2.4.18-signed-only.md) requires a
personal key for Nordic application updates.

**Upgrading the bootloader over Nordic DFU?** Use your board's `-bl.zip`
to keep the matching S140 installed. See the [release notes](docs/release-2.4.26.md)
and [qualification record](docs/qualification-2.4.26.md).

Standard repeaters, room servers and sensors with a compatible MeshCore
[role record](docs/gp37-field.md#role-aware-receivers) can now use S140
compression and removal during internal staging. External storage keeps
S140 in place. Export contacts and channels before switching roles because
[the recovery area overlaps internal ExtraFS](docs/gp37-field.md#standard-bootloaders-in-2425).

## Reversible wired DFU lock

MeshCore admins can send `set usb.lock on` over LoRa and then `reboot`.
On a compatible bootloader, `get usb.lock` reports `app+DFU`. While locked,
USB/serial DFU entry requests and recovery buttons select Bluetooth DFU.
Normal boots and LoRa update or rollback continue to follow their usual paths.
Send `set usb.lock off` and `reboot` from the wireless admin connection to
restore wired access. New boards start unlocked.

MeshCore mirrors the optional `MCULOCK1` entry in the two fixed 128-byte
Adafruit littlefs v1 superblocks of InternalFS. OTAFIX reads it before
choosing a transport. Either copy keeps the lock active if an unlock was
interrupted. The lock covers wired firmware updates through OTAFIX while the
policy is present. Bluetooth DFU and physical debug access retain their
existing authorization requirements.

## Update capabilities by board

Firmware pickers can use the release's [exact-board JSON download manifest](docs/bootloader-download-manifest.md)
for individual bootloader UF2, DFU ZIP and SWD HEX links, sizes and checksums.

To find the bootloader for a model in this source tree, run
`python3 tools/check_board_coverage.py --product "LilyGo T-Echo Plus"`.
Models that share hardware resolve to one profile. Use the application
firmware for the exact device you own.

The [MeshCore hardware coverage audit](docs/meshcore-hardware-coverage.md)
includes verified XIAO/Ikoka/SolarXiao and Wio L1 carrier aliases. The [nine additions](docs/qualification-2.4.26.md#additional-boards)
are standard downloads with physical tests outstanding. The Wio-WM1110
Dev Kit uses a separate SWD installer. ThinkNode M4 and M8 remain pending.

See the [complete update feature audit](docs/update-feature-audit.md) for the
historical 2.4.12 profile matrix. All curated profiles have application delta support.
Full application `.mota` installs require external NOR or microSD. RAK `auto`
images from 2.4.8/2.4.9 lack bootloader `.mota` and need the local identity
migration below. Current images retain populated USB information files and
detailed Heltec recovery screens.

## Separate allow-all recovery builds

For devices stuck with another board's OTAFIX bootloader, an opt-in
`RECOVERY_ALLOW_ALL_BOARDS=1` bridge is available for every board. Normal releases
remain board-protected. See [recovery instructions and Linux build/release steps](docs/recovery-allow-all.md)
before using it: first install the bridge matching the **installed bootloader**,
then the normal bootloader matching the **physical board**. Recovery packages are
separately labelled and must not be left installed for normal operation.

Use the `-R_recovery.zip` archive from the
[latest stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest)
for current bridges. It includes the legacy MeshCore Bluetooth DFU reset
fallback. The [historical 2.4.11 correction](docs/release-2.4.11-recovery-correction.md)
records its original Nordic nRF Connect and MeshCore Open qualification,
including unchanged settings and the one-time DFU ZIP bootstrap for older
applications without `EndF`.

## Updating an application

Standard single-bank nRF52840 builds accept signed and unsigned application
ZIPs on the same radio. Choose the format that matches the updater and board.

| Connection | Application file |
| --- | --- |
| Bluetooth, Nordic Secure DFU | Secure DFU application ZIP |
| Bluetooth, Nordic Legacy DFU | Legacy DFU application ZIP |
| USB serial | Legacy DFU application ZIP |
| USB drag-and-drop | Application UF2 for the board |

**Back up your node identity, settings, contacts and channels before flashing.**
Single-bank nRF52840 application updates
over UF2 or Nordic DFU can overwrite stored data without prompting. With S140
6.1.1, an application starting at `0x26000` can use **824 KiB** up to the
bootloader at `0xF4000`. That is 3,296 blocks in an application-only UF2.
Images over 696 KiB reach MeshCore ExtraFS, and images over 796 KiB reach
the primary filesystem. An application starting at `0x27000` has 820 KiB.

**After installing a combined SoftDevice and bootloader ZIP**, install the
matching application next. On a RAK3401 in DFU, use **Update** with an
application-only build in the [web flasher](https://mikecarper.github.io/meshfirmware/).
Avoid another erase. [RAK3401 recovery tests](docs/rak3401-legacy-handoff.md)
explain why the bootloader can report an image error even after installation.

Nordic's Android app can [choose Secure DFU first](https://github.com/NordicSemiconductor/Android-DFU-Library/blob/3d1c42b43fb6e1ebbb514843fd7ad044cf6a8c4d/lib/dfu/src/main/java/no/nordicsemi/android/dfu/DfuServiceProvider.java#L45-L55)
when both services are present. For dual-service mode on standard OTAFIX
2.4.13 or later, choose **Nordic app ZIP (Secure DFU)** in the web flasher
or [convert an unsigned Legacy application ZIP](https://mikecarper.github.io/meshfirmware/convert.html)
for your exact board. USB serial and Legacy Bluetooth clients use the original ZIP.

On OTAFIX 2.4.21, 2.4.22, 2.4.25 and 2.4.26, manual Bluetooth entry
with a valid application defaults to **Legacy only**. The behavior of `start ota` depends
on the installed MeshCore build. Use the Legacy
ZIP in the Nordic app. On GAT562 carriers with a joystick, hold it down
by itself, tap RESET and release it to request Legacy explicitly.

Use `start ota secure` for a Nordic Secure DFU ZIP or the web flasher.
It enables both services for one session. The existing application handoff
(`0xA8`) and automatic recovery without a valid application keep both services
so a radio with no CLI can still accept Secure DFU. `start ota legacy`
explicitly requests Legacy alone (`0x72`). On signed-only builds, sign the
Legacy ZIP with your own key or password. Both Bluetooth modes and Nordic
USB serial DFU require the owner's signature on those builds.

**Already in Bluetooth DFU?** On OTAFIX 2.4.21 or later, disconnect
other apps and open **Switch Bluetooth DFU mode** in the web flasher.
Choose **Request Secure DFU** for the flasher or a Nordic Secure ZIP, or
**Request Legacy DFU** for an original Legacy ZIP in the Nordic app.
Select the radio, wait for it to reappear, then select it in your updater.
The choice lasts one session and leaves signature requirements unchanged.
Earlier versions require the entry methods above.

On standard builds, if Nordic reports `INVALID OBJECT` at the start of
a MeshCore or Meshtastic Legacy application update, wait for the
radio to reappear, select it again and **retry the same ZIP once**. When
the bootloader recognizes a matching Legacy header before erasing flash,
it restarts in Legacy-only Bluetooth DFU on disconnect.

The USB lock controls access to both wired paths. With the default settings, DFU checks
the image integrity and accepts either ZIP format without authenticating the
signer. Set both `SIGNED_FW_QX` and `SIGNED_FW_QY` to verify signed ZIPs
against a trusted P-256 public key while still accepting unsigned updates.
UF2 uses its own board and address checks. For build dependencies and package checks,
see the [DFU guide](docs/secure-dfu-all-boards-test.md).

### Bluetooth bootloader updates from Bluefy

This source adds Nordic Secure DFU bootloader updates to the standard
single-bank nRF52840 build. OTAFIX 2.4.15 and earlier support application
updates only on that service. First install a compatible bootloader using
the existing USB instructions. Future updates can use **Update bootloader**
in the [web flasher](https://mikecarper.github.io/meshfirmware/) when the
running Companion reports an older compatible release.

The phone sends only the 40 KiB bootloader from the verified release ZIP.
The receiver checks the board, installed SoftDevice, layout, version and
whole-image integrity. See [when the app survives a bootloader update](#keeping-meshcore-during-a-bootloader-update)
before starting. Keep power connected through the MBR copy and restart. Reconnect
to check the installed version. The standard build accepts unsigned packets.
The Secure DFU service name alone does not imply signature verification.

In development builds with a UF2 drive, copy the board's application or
bootloader UF2 onto the drive to install it. Save `CURRENT.UF2` to back up
the installed application and SoftDevice. With the same SoftDevice
installed, copy the backup onto the drive as a new file to restore the
application. Standard builds populate `INFO_UF2.TXT` and `INDEX.HTM`.
Compact builds leave INFO empty and omit INDEX. See the
[USB recovery qualification](docs/secure-dfu-all-boards-test.md#usb-recovery).

An idle serial DFU session can return to its existing, verified application
without installing firmware. Updaters can send the
[restart-only serial control](docs/serial-dfu-exit.md), then reconnect and read
the application's identity before taking a fresh settings backup. The request
stays in DFU when an update is active or the application is invalid. Older
bootloaders ignore it and still need a normal reset or disk eject.

## Development build qualification

### Standard release compatibility

Before marking a standard build **Latest**, repeat each supported application
update on the previous stable release and the candidate. For each test, use
the same board, starting application, updater, file and credentials. Confirm
the updated application boots.

- Test Nordic Legacy and Secure Bluetooth DFU separately with their matching
  unsigned application ZIPs. Include manual button entry with a valid app.
- Test USB serial with a Legacy ZIP and USB drag-and-drop with a UF2.
- Test MeshCore LoRa updates. Record the receiver version, update type and
  admin approval used.

Hold the release if a working update now requires a mode switch, ZIP
conversion, a new key or an extra signing step. Keep new features that
require additional setup out of the standard release. Test the optional
signed-only edition separately with its configured key.

### Development builds and withdrawn releases

OTAFIX [2.4.23](docs/release-2.4.23.md) and [2.4.24](docs/release-2.4.24.md)
were withdrawn. Their storage and [Upkr delta tests](docs/upkr-deltas.md)
describe development builds. The [experimental GP37 repeater](docs/gp37-field.md)
and [Zephyr Companion](docs/zephyr-dfu.md) each use their own matched packages.

Development pushes on `feature/ota-delta-apply`, as well as `master`, pull
requests, and manual runs, build with packed test version `0x02040A05`
(restored recovery information qualification). This is not a release tag or a production version override.
The board matrix checks Make and CMake for every curated board; host tests,
sanitizers, and signed/dual-bank/recovery T096 and T114 profiles remain required.
Explicit qualification overrides display `TEST_0x02040A05` on-device, with
the full Git/test description retained in filenames. This keeps growing Git
descriptions from overflowing the signed display builds; production version
text, signature checks, and the fixed linker envelope are unchanged.

From OTAFIX 2.4.9 onward, releases do not bundle MeshCore Open or a field kit.
Get the Android app from the separate
[MeshCore Open 9.5.5 RC2 release](https://github.com/mikecarper/meshcore-open/releases/tag/v9.5.5-rc.2).

These are build/host checks, not new physical LoRa, phone DFU, cold-start, or
bootloader rollback qualification. No release is published by a push.

## Changes in OTAFIX 2.4.6

OTAFIX 2.4.6 adds an authenticated retained-RAM handoff for MeshCore
application `.mota` updates on internal-only nRF52840 profiles.

- The bootloader reserves its top 64 KiB SRAM window at
  `0x20030000..0x20040000`. A compatible MeshCore application can keep a
  page-aligned container prefix in internal flash and the final 64 KiB or less
  in that RAM window across the software reset into OTAFIX. This extends the
  flash-only staging limit without requiring QSPI, microSD, or source-radio
  storage. Ordinary applications may still use all physical RAM when they are
  not using this handoff.
- The 72-byte handoff is copied and zero-consumed before validation. OTAFIX
  requires an exact software-reset reason, fixed geometry, CRC32 and inverse,
  exact container length, and the application's normalized full-container
  SHA-256 before any application write. Malformed, stale, power-cycled, or
  substituted data fails closed and leaves the installed application valid.
- Internal-only bootloader `.mota` updates require the candidate to retain the
  same RAM-handoff capability and stack boundary. Version ordering remains
  unrestricted among compatible bootloaders. To deliberately return an
  internal-only board from 2.4.6 to a pre-arena release, use its exact-board
  dedicated `_mbr.uf2`, Legacy DFU package, or SWD instead of a bootloader
  `.mota`. QSPI and microSD profiles retain their previous RAM layout and
  bootloader `.mota` compatibility rules.
- Space-constrained display builds now show a compact white `DFU` mark in USB
  and BLE recovery mode instead of an ambiguous color-bar pattern. The compact
  path renders directly into display lines to stay inside the fixed envelope.
  The opt-in signed-plus-dual-bank compatibility build uses its board status
  LED only. MeshCore and the release artifacts do not enable dual-bank DFU;
  standard release builds retain the on-screen mark.
  OTAFIX 2.4.10 restores the model, version, transport and update instructions
  through a direct line renderer; the special signed-plus-dual-bank build
  continues to use its status LED.
- Make and CMake now both reserve the physical 64 KiB arena: the Make linker
  definition is ordered before GNU ld reads the linker script, with regression
  coverage preventing a hybrid build from silently retaining the old stack
  boundary.
- The GAT562 field kit is phone-driven and includes Full Companion source
  firmware for either a XIAO nRF52840 plus Wio-SX1262 or a second GAT562 30S.
  The phone owns the `.mota`; the source uses a 256-byte RAM bridge and does
  not use the XIAO's 2 MB external flash.

Nonrelease 2.4.6 qualification uses packed version `0x02040601`; the stable
release uses `0x020406FF`. OTAFIX 2.4.6 also includes the 2.4.5 Android GATT
cache fix and the 2.4.4 correction for the 2.4.3 mounted-drive application-UF2
regression.

## Changes in OTAFIX 2.4.5

OTAFIX 2.4.5 is a focused Legacy BLE DFU interoperability release. OTAFIX
2.4.4 does not contain this correction.

- Fixed the bonded application-to-bootloader reconnect that could make Nordic's
  Android DFU client stop at `GATT INVALID HANDLE` while reading DFU Version.
  The old bootloader requested a Service Changed indication with unpopulated
  start/end handles, the SoftDevice rejected it, and the error was discarded.
  Android could then reuse the application's cached DFU Version handle after
  the device had reset into a different bootloader GATT layout.
- Service Changed now covers the runtime-populated DFU-through-Device-
  Information handle range. It remains pending through temporary ATT/security
  conflicts and retries after connection, system-attribute, encryption, and
  MTU events until the SoftDevice successfully queues the indication.
- Optional data-length and MTU negotiation failures no longer reset an
  otherwise usable DFU connection. The central initiates optional procedures;
  the target replies best-effort and keeps the mandatory baseline link usable.
- Added a synthetic regression that reproduces the rejected 2.4.4 handle range
  and stale Android read, plus cache-retry and optional-procedure policy tests.
  Nonrelease CI uses packed qualification version `0x02040501`; the stable
  2.4.5 release uses `0x020405FF`.

### Updating an older bootloader

The correction takes effect after OTAFIX 2.4.5 is installed. During a one-time
upgrade, a device still running 2.4.3 or 2.4.4 is necessarily executing the old
BLE code. If a phone already fails at `GATT INVALID HANDLE`, install the exact-
board 2.4.5 artifact with signed bootloader `.mota`, the dedicated
`update-..._mbr.uf2`, serial Legacy DFU, the hardened XIAO BLE updater, or SWD.
Do not rely on repeated phone-cache clearing to repair the target-side bug.

The OTAFIX 2.4.3 mounted-drive warning also remains in force: update the
bootloader before copying a MeshCore application `.uf2` to the mounted UF2
drive. A dedicated exact-board `update-..._mbr.uf2` is a bootloader-family
payload on a separate guarded path and is permitted.

## Changes in OTAFIX 2.4.4

The current nonrelease hardware results, image margins, and measured DFU
timings are recorded in
[`docs/hardware-qualification-0x02040405.md`](docs/hardware-qualification-0x02040405.md).
Candidate `0x02040404` is retained as a
[disqualification record](docs/hardware-qualification-0x02040404.md) after its
compact Device Information layout broke cached Legacy DFU handles.

### Update the bootloader before updating MeshCore

If a device has OTAFIX 2.4.3, update its bootloader to OTAFIX 2.4.4 before
updating MeshCore.

Do not copy a MeshCore application `.uf2` onto the mounted bootloader drive
while OTAFIX 2.4.3 is installed. The problem is this mounted-drive application
copy path; it is not a general USB problem. Exact-board bootloader updates can
still use signed `.mota`, `update-..._mbr.uf2`, serial/BLE Legacy DFU ZIP, or
SWD. The combined Legacy DFU ZIP requires MeshCore to be reinstalled. After
OTAFIX 2.4.4 is installed, a normal MeshCore application UF2 can be copied to
the mounted drive.

- Compatible bootloader releases can now be installed in either direction.
  Signed `.mota` candidates still require exact outer/embedded version
  agreement, and privileged `.mota` and Legacy DFU updates retain board
  identity, SoftDevice FWID/family, application-base, layout-ABI, and complete
  cryptographic/integrity validation. Neither path requires the candidate
  version to be newer, so equal-version reinstall and deliberate rollback are
  supported without weakening cross-board or cross-layout rejection. A
  SoftDevice-only Legacy DFU is limited to an exact FWID/layout reinstall; a
  SoftDevice migration requires its matching board-bound bootloader in the
  same combined image.
- Signed Legacy DFU no longer erases destination flash on the unauthenticated
  START tuple. It authenticates the complete standard Nordic DFU 0.8 init
  packet first, then prepares flash and reports INIT completion. Image role and
  START split are rechecked from the received application vectors,
  SoftDevice metadata, and board-bound bootloader envelope before activation.
  `SIGNED_FW_KEY=<unencrypted-P-256-key.pem>` now creates a standard signed ZIP
  through the modern-Python wrapper in `tools/generate_signed_legacy_dfu.py`;
  a signed build without a private key deliberately emits no unsigned ZIP.
- Bootloader settings are now CRC-sealed and committed geometry-first with the
  validity marker last. Interrupted writes cannot turn erased geometry into an
  enormous CRC range or pending swap. Application UF2 completion additionally
  requires unique target addresses, contiguous coverage from the application
  base, plausible vectors, and persists the actual image size and CRC.
  Application-family UF2 blocks below that base must byte-match the installed
  SoftDevice, so copying `CURRENT.UF2` remains harmless while SoftDevice
  migration stays on the board-bound combined Legacy DFU path.
- BLE DATA reassembly retains partial words between ATT fragments instead of
  padding each fragment, bounds the stream to START's declared length, clears
  non-resumable bytes on disconnect, and never rounds a negotiated MTU above
  the peer request. The microSD SPI backend now has a bounded peripheral wait
  and services only enabled inherited watchdog channels while polling.
- Size-constrained production builds use GCC 14.2's `-Oz` with LTO and hardened
  Nordic SVC wrappers, keeping both display-controller variants inside the
  fixed bootloader envelope without nonconforming constant merging or the
  optional whole-program points-to pass. The wrapper-local IPA barriers replace
  the old image-wide `-fno-ipa-modref` workaround, allowing safe size recovery
  in ordinary code.
- In OTAFIX 2.4.4 through 2.4.9, targets with internal, QSPI, or microSD bootloader self-update support expose
  a compact UF2 recovery volume to keep the fail-closed updater inside the
  fixed bootloader envelope. `INFO_UF2.TXT` and `INDEX.HTM` are visible but
  intentionally zero bytes long; their directory entries do not allocate data
  clusters. This is expected, not a failed flash. `CURRENT.UF2` readback and
  UF2 drag-and-drop writes still work. Use the USB identity, signed bootloader
  manifest, or board-specific package name instead of the empty info file to
  identify the installed bootloader. OTAFIX 2.4.10 restores populated info/index
  files on every profile, using fixed directory metadata to keep the code small.
- BLE application DATA reception now clears this bootloader's local connection
  latency and best-effort disables inherited slave latency for the active
  connection. This does **not** request a new GAP interval or override the
  phone's accepted link parameters; it makes the target attend every available
  connection event while DATA is active. Two bonded XIAO nRF52840 transfers
  improved from about 0.88 kB/s to 3.52--3.53 kB/s while the controller still
  reported the same 30 ms interval and latency 4. Errors from either local
  SoftDevice option fail open so older supported stacks retain the usable link.
  The policy is explicitly entered by `RECEIVE_APP_DATA`, restored on START,
  validation, completion, error, close, or disconnect, and re-applied after a
  connection-parameter update only while that live DATA phase remains active.
- `tools/otafix_legacy_ble_dfu.py` adapts its protocol PRN/write window up or
  down only at exact cumulative receipt boundaries. Every increase is a
  bounded adjacent-level probe; a failed probe rolls back once and blocks
  further increases for that transfer instead of oscillating. The helper also
  waits at most three seconds for BlueZ's separately cached characteristic
  view of the acquired ATT MTU to catch up. The wait requires the exact same
  service collection and characteristic object, rejects malformed capability
  values and clock bounds, aborts on disconnect, and safely retains 20-byte
  writes on timeout. Progress distinguishes bytes sent from bytes confirmed by
  an exact receipt or final RECEIVE response, and reports DATA-phase timing
  separately from end-to-end DFU timing. This sender adaptation is deliberately
  separate from GAP connection-parameter negotiation. An older connected-time
  GAP request was removed because a PHY or data-length procedure could make it
  return busy and reset a fatal-checking bootloader; do not reintroduce an
  unconditional connection update. The optional `--lab-pre-start-pause`
  exposes a bounded hardware-test window after identity/MTU checks but before
  the first DFU write. It does not negotiate anything itself and remains zero
  in production; a lab harness must verify any single connection update before
  allowing START.
- TinyUSB keeps its normal drain-to-empty event behavior for USB control, CDC,
  and MSC traffic. An MSC WRITE10 callback that consumes fewer bytes than it
  received now retains its endpoint buffer outside the global USB event queue
  and is retried once on the next bootloader-loop pass. Each buffered retry has
  a monotonic generation which survives transport reset; BOT/bus reset clears
  the buffered work, and a stale main-loop snapshot cannot consume a different
  WRITE accepted after that reset. This prevents
  bootloader staging from chaining ten complete page erases into one
  approximately 850 ms `tud_task()` call without starving unrelated USB
  events.
- Application and bootloader-staging updates use the proven complete-page NVMC
  erase. Hardware A/B testing found that exact OTAFIX 2.4.2 accepted and synced
  the first application UF2 sector, while exact 2.4.3 disconnected on that
  sector after switching to partial-page erases. A later 2.4.4 candidate
  restored complete-page erasure but still failed because it limited the
  *entire* TinyUSB task to one event per loop. The corrected scheduler drains
  every real USB event and limits only the deferred MSC retry. Each retry now
  performs at most one complete page erase (about 85 ms on nRF52840/833), with
  a complete USB queue drain between busy retries.
- Legacy serial DFU acknowledges each accepted packet after processing it. An
  image outside the board's application region stops at START, and a fitting
  image can be retried on the same port. USB CDC and hardware UART erase each
  destination page as needed. The sender waits for the acknowledgement while
  the bootloader writes each packet.
The XIAO failure used for the second scheduler correction was not a released
2.4.4 image. Its exact INFO string was
`0.11.0-OTAFIX2.4.3-3-gffb1580-dirty-test-version-0x02040401`, identifying a
dirty candidate built from `ffb1580` with packed test version `0x02040401`.
The installed bootloader-only Legacy DFU ZIP was
`xiao-2.4.4-cleanhandoff-bootloader-only.zip` (SHA-256
`fcd7933afdc3c9dd8d24707084f5106b3612ed162939c02d68440f518d6fdbf6`);
its 40 KiB bootloader payload has SHA-256
`652bb243654bd3d500392e43d015f325061ccb56c418d862f410306c06238b6d`.
That candidate already called `nrfx_nvmc_page_erase()`, but carried the global
one-event TinyUSB budget. It disconnected during the first application-sector
transaction, before a complete image or application-completion handoff existed.
Its BLE-only recovery state was therefore the intended fail-closed result, not
evidence of a late handoff bug. The first MSC-local retry qualification build
used packed test version `0x02040402`. The command-lifecycle and generation-
bound reset hardening described above uses the distinct packed test version
`0x02040403`, so hardware readback cannot confuse those candidates. Test-only
candidates are not release artifacts.

## Changes in OTAFIX 2.4.3

- The MBR bootloader/SoftDevice replacement path now clears its stale BLE-entry
  request and performs a hardware reset after bank finalization. A replacement
  bootloader therefore cannot loop back into BLE DFU.
- Every completed BLE, CDC, or UF2 application install now resets after
  transport teardown, so the application cannot inherit live radio or USB
  peripheral state. USB CDC/UF2 startup also disables any inherited SoftDevice,
  preventing direct NVMC access from faulting on the first settings write or
  page erase.
- Application UF2 reception invalidates the saved application state before its
  first target-page erase, programs only after erase completion, and accepts a
  retransmitted block only when flash already contains the same bytes. OTAFIX
  2.4.3 attempted to split nRF52840/833 page erases into 2 ms partial-NVMC
  retries; hardware testing later proved that path unsafe, so OTAFIX 2.4.4
  restores complete-page erasure.
- Application UF2 completion now waits until the final WRITE10 status has
  reached the host and then honors an explicit eject, physical disconnect, or
  one second without further filesystem/SCSI activity. `SYNCHRONIZE CACHE`
  restarts that idle interval rather than disconnecting immediately because
  Linux can still have virtual-FAT bios queued after its status. This lets
  `cp`/`sync` finish before reset. TinyUSB reports every valid command's full
  CBW-to-CSW lifetime, including delayed WRITE10 data, READ10, and built-in
  commands; BOT/bus reset explicitly releases an abandoned command without
  blessing an image or a half-completed eject. Validated bootloader-family UF2
  keeps its immediate Nordic `COPY_BL` handoff.
- A mounted no-application USB recovery session exits when VBUS is removed, so
  its reset can select battery-powered BLE recovery without a physical reset
  button.
- TinyUSB's nRF5x startup-race fix and a post-SoftDevice HFCLK retry are pinned
  together on the repository's compatible 0.12-era fork.
- Production builds require Arm GNU Toolchain 14.2.Rel1 or newer, use the Nordic
  startup directly, retain GCC's size-reducing builtins, and use one whole-program
  LTO partition. Nonrelease CI and dirty-tree qualification builds carry an
  explicit test-only packed version instead of producing release candidates.
- Make intermediates are guarded by a content-hashed build-profile stamp. A
  repeated identical build reuses its object cache, while changing SoftDevice,
  signing keys or policy, dual-bank/UF2/DFU/debug options, the USB enumeration
  timeout, source selection, or compiler/linker flags forces recompilation and
  relinking. Public artifact names remain unchanged; use a distinct `BUILD=`
  directory when retaining multiple feature variants side by side.

## Changes in OTAFIX 2.4.2

- Release builds use Arm GNU Toolchain 14.2.Rel1 with the cumulative,
  hardware-qualified A/B/C size improvements: ordinary `-Os`, no
  compiler-generated jump tables, and linker alignment-based section sorting.
  The Make and CMake build paths carry the same flags.
- BLE direct-jump entry is bridged through a real reset before OTA startup,
  clearing nRF52840 ACL state while retaining compatibility with installed
  buttonless applications.
- Raw pstorage preserves FIFO order across BUSY retries, lazy erases, callback
  reentrancy, and multi-page clears; retained BLE peer data also uses the
  application-compatible data/CRC layout.
- Host regressions cover reset entry, retained peer layout/linker placement,
  pstorage failure paths, callback reentrancy, and multi-page erase sequencing.

## Changes in OTAFIX 2.4.1 preview.15

- No functional source change from preview.14. This forward-version rebuild is
  the remote candidate used to qualify the corrected monotonic bootloader-update
  path after locally provisioning preview.14.

## Changes in OTAFIX 2.4.1 preview.14

- **Correct runtime SoftDevice continuity check**
  Read the installed FWID with Nordic's required `SD_FWID_GET(MBR_SIZE)` base.
  Preview.13 incorrectly used a zero base, reading the instruction halfword at
  `0x200C` instead of the S140 information field at `0x300C`; remote bootloader
  updates therefore failed closed with `C5` after a successful verified copy.
  An exact-package host regression now reproduces that failure and proves the
  corrected path reaches the MBR handoff.

## Changes in OTAFIX 2.4.1 preview.13

- **Authenticated SD source handoff without filesystem-sector ownership**
  New SD-capable bootloaders do not read or write a sector-1 handoff. Before resetting, the authenticated application writes one 72-byte `MOTASDA2` record at retained RAM `0x20006008` (inside an 80-byte application `PERSISTENT_RAM` region beginning at `0x20006000`). The record binds purpose and format, first LBA, the exact `ceil(container_length/512)` sector count, exact container length, application-observed card capacity, and SHA-256 of the complete container with only `APRV` bytes 201..204 normalized to zero; CRC32 and its complement cover bytes 0..63. OTAFIX copies and zero-consumes this record before its first SD access. The compact boot SPI reader bounds every access against the authenticated LBA/count/capacity geometry and the card itself, but does not issue a second CSD-capacity query; a replacement card with incompatible capacity therefore fails on the first out-of-range/card read, while identical authorized bytes on another card are not a substitution. Missing, stale, wrong-purpose, corrupt, power-cycled, or geometrically inconsistent records fail closed without SD access or application writes. Both ordinary format-2 SD application updates and format-3 SD bootloader updates require this authorization, so a removable card/controller cannot swap authenticated container A for self-consistent container B across reset. The format-3 path additionally retains the `MOTASDBL` internal-flash payload token at `0xE0000` as defense in depth before scratch compaction.

- **Machine-bound bootloader compatibility and version metadata**
  Every new 40 KiB raw bootloader ends with an authoritative 76-byte envelope at raw offset `0x9FB4` (`0xFDFB4` in flash). Bytes 0..43 remain the preview.12-compatible `BLMF` record and whole-image CRC; adjacent bytes 44..75 are `BLM2`/`SOFT` v2 metadata containing the true packed boot version, SoftDevice family/FWID, application base, layout ABI, zero compatibility flags, and zero reserved bytes. Linker assertions fix this envelope at the image end and prevent the 88-byte CF2 configuration from overlapping it. Preview.13 originally required strictly newer remote versions; OTAFIX 2.4.4 retains exact signed outer/embedded agreement and compatibility checks but intentionally permits forward, equal, or reverse version order. The running bootloader reads the installed FWID with Nordic's required `SD_FWID_GET(MBR_SIZE)` base; using a zero base reads `0x200C` rather than the actual SoftDevice information field at `0x300C`. Incompatible recovery remains an explicit exact-board combined Legacy DFU, local USB, or SWD operation.

  Released images are board-bound and must not be modified afterward with the generic CF2 patcher. Any CF2 mutation invalidates the whole-image CRC, and expanding the record can overwrite the fixed envelope. `tools/otafix_cf2.py IMAGE` is the supported read-only inspector and refuses protected mutation before invoking the bundled tool; direct bundled-patcher writes are unsupported. Board configuration changes belong in `pinconfig.c` before rebuilding and repatching the manifest CRC.

  Release versions are derived only from an exact canonical `OTAFIXX.Y.Z-preview.N` tag (`X<<24|Y<<16|Z<<8|N`, `N=1..254`) or stable `OTAFIXX.Y.Z` (`...|0xFF`). Dirty, git-distance, untagged, zero-channel, and all-ones versions fail the build. An explicit test-only override requires test-build mode and brands the build string; such artifacts are never release or live-flash candidates.

## Changes in OTAFIX 2.4.1 preview.11

- **Internal-flash, application-preserving bootloader self-update**
  Eligible internal-only nRF52840 targets can install an exact-board raw 40 KiB bootloader image without replacing the running application. This path is nRF52840-only: smaller nRF52 flash geometries cannot provide the 11-page shared window needed to hold the exact 41,330-byte package and then its 40 KiB raw form while retaining a usable application, and the build rejects other MCUs. Internal targets use the transport-neutral storage flags `0x0A` (`STAGE_CEILING|BOOT_UPDATE`) and the normal expanded handoff `GPREGRET2=0xED`; absence of the SD/QSPI bits means internal staging. Their signed hardware identity is the exact 32-byte NUL-padded field `NRF_BL_%08X_<DEVICE_NAME>`, and the package target is the little-endian first 32 bits of SHA-256 over that complete field. The embedded bootloader manifest must still match the installed board ID and all 16 device-name bytes exactly. Format 3 deliberately makes older/v2 application installers reject a bootloader package instead of treating its payload as an application.

  Application deltas and bootloader packages mutually exclusively reuse the normal internal window below `0xED000`; there is no second reserved raw-image bank. `GPREGRET=0x6A` selects an ordinary format-2 application delta, bottom-aligned dynamically below `0xED000`, and detools workspace ends at the actual container start. `GPREGRET=0x6B` selects the exact format-3 bootloader package. Its fixed 41,330-byte geometry bottom-aligns at `0xE2000`; the 40 KiB payload begins 365 bytes later. The bootloader reads each complete source page before erasing the lower destination page, compacting the payload forward in place to the page-aligned MBR source `0xE2000..0xEC000`. It independently requires a hash-valid live `EndF`, inclusive application end at or below `0xE2000`, and exact package geometry before the first compaction erase.

  The running application authenticates the package signature and writes `APRV`; the bootloader rechecks the source, target/identity/geometry, vector table, complete payload SHA-256, board-bound embedded manifest/CRC, and exactly one valid incoming `MOTABLDR` continuity marker before modifying the slot. It consumes the trigger and clears approval first, verifies every compacted page, the complete raw SHA-256, and the embedded metadata again, then asks the Nordic MBR to replace the bootloader. A reset before MBR can damage only the staged package: the application and installed bootloader remain byte-identical, and the consumed trigger prevents retry. Retained results are: `C1` gate entered, `C2` source/container/approval missing, `C3` package policy, identity, or live-app boundary rejected, `C4` vectors/payload integrity rejected, `C5` embedded manifest/CRC or continuity capability rejected, `C6` approval clear failed, `C7` in-place compaction/readback failed, `C8` MBR handoff has begun, and `C9` MBR unexpectedly returned.

  For a bootloader UF2, nRF52840 first looks for a separate 40 KiB slot. It checks the default range at `0xCA000..0xD4000` (end exclusive) and can use ten contiguous blank pages above it. See [what happens when no slot fits](#keeping-meshcore-during-a-bootloader-update) before copying a file.

  If 2.4.13 refuses a bootloader UF2 while running a stock application without a firmware trailer, save the radio's settings, install the exact board's bootloader-only ZIP over USB serial DFU, then reinstall the application and check its settings. Use the same route when there is too little staging space. Earlier bootloaders can use `0xE0000` for manual UF2 staging and overwrite internal ExtraFS there.

  Internal bootloader updates require nRF52840 Make/CMake definitions proving the fixed layout and exact staging backend. [The supported target inventory](supported_boards.md#internal-app-preserving-bootloader-update-identities) includes MeshTracker X1's dedicated S140 7.3.0 internal-staging profile included in 2.4.13. The X1 uses external flash for compatible saved application slots. Full application mOTA remains unsupported on its internal staging profile. `tools/check_internal_bootloader_targets.py` validates canonical identities and derived-target collision freedom. Populated flash alone does not authorize another board's QSPI mapping or an external-staging application handoff: use an exact matching profile and storage contract. The non-watch GAT562 carriers use internal staging; Watch13 needs its dedicated QSPI profile. Other pending ports remain excluded from normal releases as recorded in the [coverage audit](docs/meshcore-hardware-coverage.md).

  OTAFIX 2.4.25 supports [external LittleFS staging](docs/meshtracker-x1-qualification.md) for full application images and deltas on compatible X1 and T1000-E receivers. Bootloader self-updates retain their internal staging identity.

- **MeshTower V2 microSD bootloader self-update**
  The exact `heltec_mesh_tower_v2_sdcard` target can accept signed format-3 bootloader packages from the contiguous raw-sector SD run named by the retained-RAM authorization above. Its identity is board ID `0x239A0071`, device name `TOWER_V2_OTA`, hardware ID `NRF_BL_239A0071_TOWER_V2_OTA`, and package target `0x1150F50E`. The installed and candidate `MOTABLDR` capability profile is exactly `0x09` (`SD|BOOT_UPDATE`), and bootloader apply uses the distinct `GPREGRET2=0x53` source marker. The LoRa packet type remains `0x0C`.

  This target does not reserve scratch in its linker layout, and ordinary SD full images and deltas retain the normal application limit at `0xED000`. Before any scratch erase, the bootloader independently finds the first hash-valid live `EndF`, requires its inclusive end to be at or below `0xE0000`, and recomputes the body hash stored in that trailer. If a valid bootloader setting has a nonzero application CRC, its complete recorded bank must also fit below `0xE0000`; an early valid EndF cannot hide CRC-covered trailing bytes. A missing, oversized, or hash-invalid live image fails with the application and installed bootloader untouched. It then copies the raw 40 KiB candidate to `0xE0000..0xEA000`, verifies each page, the complete SHA-256, the exact embedded board manifest/CRC, and a successor marker retaining both full and in-place codecs before asking the Nordic MBR to copy it.

  Removable-media approval is bound first by the consumed `MOTASDA2` retained-RAM record and then, for bootloader payloads, by a checksummed 64-byte internal-flash token containing the full 32-byte `image_hash` from the exact signed manifest buffer. OTAFIX requires the retained container hash, token hash, parsed manifest hash, staged payload SHA-256, and final scratch SHA-256 to agree. Therefore switching the card or file between any reads cannot authorize different bytes. Copying raw page zero consumes the flash token. The read-only SD backend still leaves the signed file and `APRV` bytes on the card, but both the retained-RAM authorization and `GPREGRET=0x6B` are consumed before validation or scratch work. A normal reset cannot retry an interrupted copy; a running application may deliberately recompute a fresh authorization and re-arm only after authenticating a new update command. This differs from QSPI/internal staging, where approval can be cleared in place.

## Changes in OTAFIX 2.4.1 preview.10

- **LoRa-delivered XIAO bootloader self-update**
  The `xiao_nrf52840_ble` and `xiao_nrf52840_ble_sense` targets can install an exact-board raw 40 KiB bootloader image from their onboard QSPI OTA store without modifying the application. Bootloader packages use the fixed-layout `.mota` manifest with `format_ver=3`, exact `FULL|SIGNED|BOOTLOADER` flags, a nonzero firmware version, full codec, SHA-256, 1024-byte blocks, zero `base_hash`, and the exact NUL-padded identity `XIAO_BL_28860044` or `XIAO_BL_28860045`. Format 3 deliberately makes older/v2 application installers reject the package instead of treating its payload as an application.

  The running application authenticates the package signature and writes `APRV`; the bootloader then requires the signed-package policy marker, exact QSPI handoff, target/identity/geometry, vector table, complete payload SHA-256, board-bound embedded manifest/CRC, and an incoming `MOTABLDR` marker that preserves ABI 3 plus QSPI bootloader-update capability. It copies the image pagewise to the reserved internal scratch range `0xE0000..0xEA000`, verifies every write and the complete scratch image, powers down QSPI, and only then asks the Nordic MBR to replace the bootloader. The app and old bootloader remain bootable through every pre-MBR failure or reset. Because that scratch range is reserved, these capable XIAO builds also cap ordinary full/delta application writes below `0xE0000`; other boards retain their existing limit.

  The trigger is `GPREGRET=0x6B` with QSPI handoff `GPREGRET2=0x51`. Retained results are: `C1` gate entered, `C2` source/container/approval missing, `C3` package policy or identity rejected, `C4` vectors/payload integrity rejected, `C5` embedded manifest/CRC or continuity capability rejected, `C6` approval clear failed, `C7` scratch copy/readback failed, `C8` QSPI is released and MBR handoff has begun, and `C9` MBR unexpectedly returned. A normal post-update boot preserves `C8` (or the failure code) for the application to report.

- **Bootloader vector validation**
  Both UF2 and LoRa bootloader-update paths now require an aligned initial stack pointer in nRF RAM and a Thumb reset handler inside the exact bootloader region before accepting an image.

## Changes in OTAFIX 2.4.1 preview.9

- **Persistent MeshCore OTA apply result**
  A normal boot after an OTA apply no longer replaces the retained `GPREGRET2` success or failure code with a pre-gate diagnostic. This preserves `0xB8` success and failure details long enough for the application to report the actual bootloader result.

- **Reliable buttonless USB recovery window**
  Deliberate serial-only (`GPREGRET=0x4E`, including a 1200-baud touch) and UF2 (`GPREGRET=0x57`) entry now allow the full configured 30-second USB enumeration window before returning to a valid application. Once a host mounts, DFU remains available until an update completes or USB is unplugged. MakeCode-style single-tap recovery intentionally retains its brief 3-second window, while button/double-reset recovery remains unbounded.

- **Reliable raw-QSPI resume after deep power-down**
  The bootloader now sends an opcode-only `0xAB` wake as mode-0 GPIO SPI, with conservative CS-high timing guards, before assigning the pins to QSPI and issuing `TASK_ACTIVATE`. This prevents a successful probe or rejected handoff from leaving the NOR asleep and causing the next boot or probe to time out during QSPI activation. Connected QSPI pads are restored to the Nordic high-drive configuration before peripheral handoff; RAK15001 IO2/IO3 remain disconnected.

- **QSPI write and recovery completion hardening**
  External-NOR page programs and interrupted-operation recovery now poll SR1/WIP to completion before verification, deep power-down, reset, or optional rail removal. Unaligned staging reads and the unaligned approval clear are adapted to the nRF52840 EasyDMA word-alignment rules, and timeout paths keep CS inactive without cutting power from a potentially busy flash.

## Changes in OTAFIX 2.4.1 preview.8

- **USB-first recovery with automatic BLE fallback**
  When no valid application is installed, the bootloader first checks for an active USB data host. An enumerated host receives serial/UF2 DFU. The first three seconds of the 30-second recovery window allow VBUS status to settle during cold USB power-up; battery-only power then falls back to BLE OTA. VBUS-powered devices keep the rest of the window for host enumeration or VM USB passthrough. Builds can override the window with `DFU_USB_ENUMERATION_TIMEOUT_MS`.

- **Persistent application CRC validation**
  BLE/serial DFU now saves the CRC that was validated during installation, allowing the bootloader to verify application integrity on subsequent boots.

- **Clean reboot after application DFU**
  A successfully installed BLE, serial, or UF2 application now starts after a hardware reset, ensuring clean SoftDevice, radio, USB, and peripheral state. Interrupted updates still re-enter recovery DFU.

- **Reliable BLE OTA connection settings**
  Uses a 15-30 ms preferred connection interval with zero slave latency and lets the phone control connection updates, avoiding both the earlier throughput regression and connection-update races.

- **Board-configurable bootloader display layouts**
  The status-screen renderer now supports arbitrary integer font scaling and board-level coordinates. This keeps the 240x135 ST7789 layout while fitting the complete UF2 and BLE status screens on 160x80 ST7735 panels.

- **WisBlock RAK3401 support**
  Adds a current CMake/Make target with the correct nRF52840 rail voltage, base-board LEDs, and BLE identity. It retains the factory RAK4631 bootloader's legacy `0x239A:0x0029` UF2 identity for immediate device compatibility while using the board-specific `3401_DFU` manifest identity for safe self-updates.

- **Heltec Mesh Node T1 support**
  Adds both build systems, the two bootloader buttons, and the complete 160x80 display layout. For immediate factory-device compatibility, this target explicitly retains Heltec's legacy `0x239A:0x0071` UF2 identity while using the board-specific `T1_DFU` manifest identity for safe self-updates.

- **Heltec MeshTower V2 support**
  Adds a dedicated headless target with the correct status LED, user button, and external-watchdog feed. Both the standard-power V2 and high-power V2H use this target.

- **MeshTower V2 microSD self-updates**
  The `heltec_mesh_tower_v2_sdcard` target reads the authenticated contiguous sector run named by retained RAM from the onboard microSD socket and applies either a full MeshCore `.mota` image or an in-place delta. The card holds the download, while application writes remain bounded below InternalFS at `0xED000`. Build it with `make BOARD=heltec_mesh_tower_v2_sdcard`; it must be paired with MeshCore's SD-card firmware target.

- **Raw-QSPI MeshCore repeater self-updates**
  Exact-board targets for XIAO nRF52840 BLE/Sense, original LilyGo T-Echo, LilyGo T-Echo Lite, Nordic PCA10056, ThinkNode M1/M6, Wio Tracker L1, SenseCAP Solar Node P1, and qualified RAK external-flash configurations can read a verified raw `.mota` from external flash and apply either a full image or an in-place delta. They must be paired with a matching application build that writes the authenticated raw-QSPI handoff; a board merely exposing QSPI-named GPIO is not supported.

  The `lilygo_techo_lite` target uses the current T-Echo Lite QSPI routing (SCK P0.04, CS P0.12, IO0 P0.06, IO1 P0.08, IO2 P1.09, and IO3 P0.26) and switches its active-high RT9080 rail on P0.30 around flash access. Its 4 MiB production parts use more than one JEDEC memory-type value, so the bootloader validates the reported capacity instead of requiring one exact signature.

  The `pca10056` target uses the nRF52840 DK's dedicated MX25R6435F routing (SCK P0.19, CS P0.17, and IO0..IO3 on P0.20..P0.23). It requires the exact `C2:28:17` JEDEC signature and uses the board-qualified 8 MHz clock.

  The RAK15001 Slot C target remains `wiscore_rak4631_board_rak15001_slot_c`. It uses 8 MHz standard SPI over the nRF52840 QSPI peripheral, requires the exact `C8:40:15` GD25Q16 JEDEC ID, and leaves QSPI IO2/IO3 disconnected. WP# and HOLD# use the module's onboard pull-ups, so the bootloader does not drive WB_IO4. The Slot C deployment contract avoids the RAK12501 GNSS module's RESET/1PPS lines whether GNSS occupies its supported Slot A or D. Do not combine it with Ethernet, SD, or another WisBlock SPI module because the sensor slots share SPI and chip-select.

  The RAK3401/RAK13302 target is `wiscore_rak3401_rak13302_w25q16`. It shares SCK P0.03, MOSI P0.30, and MISO P0.29 with the 1 W radio, gives the W25Q16 its own CS on P0.31, and drives the radio's active-low NSS on P0.26 high before any flash wake or QSPI access. It requires exact JEDEC `EF:40:15` at 8 MHz and leaves QSPI IO2/IO3 disconnected, so the breakout must hold WP# and HOLD# high. The dedicated mapping leaves the Slot A GPS UART/PPS pins untouched. Pair it only with MeshCore environment `RAK_3401_repeater_rak13302_w25q16_lora_ota` and hardware ID `RAK3401_RAK13302_W25Q16`; other RAK3401 builds retain internal staging and do not advertise this external store.

  The matching RAK4631 target is `wiscore_rak4631_w25q16`. It uses the same W25Q16 SCK/MOSI/MISO/CS pins, exact JEDEC signature, and 8 MHz clock, but has no auxiliary-CS guard because the RAK4631's internal LoRa radio is on a separate SPI bus. Its mapping also leaves Slot A GPS UART/PPS untouched. Pair it only with MeshCore environment `RAK_4631_repeater_w25q16_lora_ota` and hardware ID `RAK4631_W25Q16`; it is not interchangeable with either the ordinary RAK4631 or RAK15001 Slot C loader.

  The adaptive `wiscore_rak4631_auto` target pairs with MeshCore `RAK_4631_repeater_unified_lora_ota` and supports internal staging, W25Q16 on P0.31, or RAK15001 Slot C on P0.26. The adaptive `wiscore_rak3401_auto` target pairs with `RAK_3401_repeater_unified_lora_ota` and supports internal staging or W25Q16 on P0.31; it keeps radio NSS P0.26 high during flash access. W25Q16 may use the original WisBlock SPI bus (SCK P0.03, DI P0.30, DO P0.29) or only the 2.54 mm headers (CLK J10 TX1/P0.16, DO J10 RX1/P0.15, DI J11 IO1/P0.17, CS J11 AIN1/P0.31). The header layout gives up UART1 GPS/PPS, while I2C sensors remain available. Both layouts require a physical CS-to-3.3 V pull-up. The app detects the exact NOR ID, refuses ambiguous dual-NOR wiring, and sends separate handoff markers for RAK15001 and header W25Q16. The loader selects the indicated bus and checks the exact JEDEC ID before reading an update. Both targets reserve 64 KiB of retained RAM for internal hybrid updates.

  **OTAFIX 2.4.10: one compatible image per RAK model.** The normal `*_auto`
  images retain `3401_DFU` / `4631_DFU`, apply ABI 3, codecs `0x0005`, and
  bootloader storage flags `0x0A`. Existing standard `board` devices can install
  the matching signed `.mota` as an ordinary bootloader update. No identity
  migration, recovery bridge, or external flash is required for that path.
  Standard non-LoRa MeshCore applications and their Bluetooth DFU ZIPs remain
  supported; use a LoRa-enabled application to receive `.mota` packages.

  Optional external application storage is advertised in a separate `MOTASTOR`
  record beside the existing `MOTARAMA` record. Updated unified MeshCore builds
  recognize it and use the detected NOR for application updates. Bootloader
  packages always stage in internal flash. Successor bootloaders must retain the
  optional storage record and the 64 KiB arena. Older applications continue to
  see the standard internal bootloader contract.

  The 2.4.21 standard release publishes `wiscore_rak3401_auto` and
  `wiscore_rak4631_auto` only. The old `board` and dedicated external profiles
  remain buildable for maintenance. The separate recovery ZIP keeps bridges
  for installed historical identities, including `*_AUTO_DFU`; those older
  adaptive ABI 2 loaders cannot self-update and need local recovery before
  using the compatible image. See [recovery instructions](docs/recovery-allow-all.md)
  and [the qualification record](docs/hardware-qualification-2.4.10-rak-auto.md).

  MeshCore 1.17.1.5 published the lean
  `RAK_4631_repeater_lora_ota_no_external_sensors` LoRa target. MeshCore
  1.17.1.7 also publishes `RAK_4631_repeater_unified_lora_ota`. These have
  different mOTA target IDs, so an in-place LoRa delta cannot switch between
  them. Lean-to-lean LoRa upgrades need an exact-base delta that fits the
  staging space. An exact-base delta from the published `26303793` 1.17.1.5
  lean image to the `2d03e098` 1.17.1.7 lean image is too large for the
  authenticated hybrid flash/RAM staging area; even the `306feebe` 1.17.1.6
  intermediate leaves the final hop too large.
  Use local application UF2 or
  DFU for that version jump and when switching to the unified target.


  The ordinary RAK4631 and RAK3401 targets retain internal staging. Heltec T114 is excluded because its public schematics mark the MX25R1635F U9 footprint optional, so the standard target cannot assume it is populated.

- **Fail-closed bootloader UF2 updates**
  Bootloader self-update files now carry a board-bound manifest and a CRC32 over the complete bootloader region. The receiver verifies the UICR addresses, legacy VID/PID, unique DFU device identity, manifest, and CRC before asking the MBR to copy the image. This distinguishes boards such as the T1, T096, T114, and MeshTower even though their factory bootloaders share a VID/PID. A bootloader containing this check intentionally rejects older self-update UF2 files that do not have the manifest; newly generated files remain installable by older bootloaders.

## Changes in OTAFIX 2.4

- **In-place OTA delta apply**  
  Adds on-device application of compact firmware *delta* updates (MeshCore `.mota` containers), letting a device with no A/B slot update over a low-bandwidth link without transferring a full image.  
  After the running application stages a verified, approved `.mota` in free flash and reboots with the apply trigger set, the bootloader locates it, re-checks that the delta was built against the exact running firmware (the `.mota` `base_hash` vs the `EndF` trailer of the current app), applies the patch in place with the bundled [detools](https://github.com/eerimoq/detools) decoder, and verifies the result against the manifest `image_hash` before marking the new image valid.  
  The trigger is a dedicated `GPREGRET` magic set only on approval, so normal boots never scan or apply. Any failure (no trigger, base mismatch, bad patch, post-apply hash mismatch) leaves the bank invalid and falls through to OTA DFU - an interrupted apply can never boot a corrupt image.

## Changes in OTAFIX 2.2

- **Use maximum TX power for BLE**  
  Changed BLE TX power to be set to +8 for nRF52840.

- **New boards**  
  Elecrow ThinkNode M1, M3, M6  
  LilyGo T-Echo  
  Minewsemi MX25LE01  
  Seeed SenseCAP Solar Node P1\
  Heltec T096

## Changes in OTAFIX 2.1

- **Defaults to OTA DFU mode**  
  When no valid application is present, the bootloader defaults to OTA DFU mode.  
  This prevents devices from becoming stuck in UF2 mode after a failed OTA update.

- **High-MTU BLE support**  
  Enables larger DFU packets for improved throughput when supported by the client.  
  The Android DFU app and [`dfu.py`](https://github.com/recrof/nrf_dfu_py) support large packets; the iOS DFU app is limited to 20-byte packets.

- **Lazy flash erase**  
  Flash pages are erased on demand during the transfer instead of upfront, significantly reducing the delay during DFU initialisation before the transfer begins.

- **Small-packet accumulation**  
  Packets smaller than 64 bytes are combined at the transport layer and written to flash in chunks of up to 240 bytes.  
  This improves OTA performance from iOS devices and other small-packet DFU hosts by reducing flash write overhead.

- **Automatic application boot after OTA over USB**  
  When connected to a USB host, devices now automatically reboot into the application after a successful OTA update, instead of requiring a manual reset.

- **Unique BLE advertising names per board**  
  In OTA DFU mode, devices use a board-specific name instead of the generic
  `AdaDFU`. See [BLE advertising names](#ble-advertising-names).

---

## Boards supported
- MTools Tec GAT562 family (30S Kit, Mesh Tracker Pro, EVB Pro / 30S Pod, and Solar Relay)
- Elecrow ThinkNode M1
- Elecrow ThinkNode M3
- Elecrow ThinkNode M6
- Heltec Automation Mesh Node T114 / HT-nRF5262
- Heltec Automation Mesh Node T096 / HT-n5262G
- Heltec Automation Mesh Node T1
- Heltec Automation Mesh Pocket
- Heltec Automation MeshTower V2 / V2H
- Keepteen LT1
- LilyGo T-Echo
- LilyGo T-Echo Lite
- Minewsemi MX25LE01
- Nordic PCA10056 (nRF52840 DK)
- Nologo ProMicro NRF52840 (aka SuperMini NRF52840)
- RAK 3401
- RAK 4631
- RAK WisMesh Tag
- Seeed Studio SenseCAP Card Tracker T1000-E
- Seeed SenseCAP Solar Node P1
- Seeed Studio Wio Tracker L1, L1 E-Ink, and L1 Pro 1W ([1W migration](docs/meshcore-hardware-coverage.md#wio-tracker-l1-pro-1w-migration))
- Seeed Studio XIAO nRF52840 BLE ([See note](#notes-on-xiao-nrf52840-ble))
- Seeed Studio XIAO nRF52840 BLE SENSE

If there is another nRF52840-based board you would like to see supported please raise a github issue and we can make it happen.

## Experimental S113 build

This bench profile supports the nRF52840 with Nordic S113 7.2.0
(FWID 0x0102) at the standard 0x1000 SoftDevice address. It moves
the application start to 0x1c000 while retaining the 40 KiB OTAFIX
region. Use the matching S113 native MeshCore Companion. A stock S140
application, loader-only UF2 or GP37 image cannot perform the migration.

Use Make with a separate output directory. Set `S113_DIR` to the absolute
path of the extracted Nordic package containing
`s113_nrf52_7.2.0_softdevice.hex` and `s113_nrf52_7.2.0_API/include`.
With nRF5 SDK 17.0.2 these correspond to the HEX file under
`components/softdevice/s113/hex` and the matching `headers` directory.
Keep the Nordic license with the downloaded files.

```sh
out=$(mktemp -d)
make BOARD=heltec_t096 BUILD="$out/loader" SD_NAME=s113 SD_VERSION=7.2.0 \
  SD_PATH="$S113_DIR" MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02041708 all
python3 -B test/softdevice_activation_test.py \
  --s113 "$S113_DIR/s113_nrf52_7.2.0_softdevice.hex"
make -C test dfu_init_s113_test
./test/dfu_init_s113_test
```

The test version is local. The default S113 build produces the combined
HEX and ZIP and skips the loader-only UF2. The Legacy ZIP requires the
installed S113 FWID. The loader rejects wildcard Legacy ZIPs to avoid
accepting applications linked for the overlapping S140 address range.
The activation test simulates same-family updates, including interrupted
copies. It does not establish that a field unit can switch families.

## Keeping MeshCore during a bootloader update

The **installed** bootloader controls this behavior. Older Legacy DFU
receivers can erase MeshCore even when installing the new bootloader.
Have a matching application ZIP and a backup of your settings ready.

In 2.4.21, single-bank nRF52840 Nordic BLE and USB serial
bootloader updates first look for 40 KiB outside the running app. A compatible
MeshCore Companion checks LittleFS before a DFU reboot. When possible it
clears stale data from ten consecutive free flash pages. It skips pages
already blank. The bootloader checks the app boundary and scans for ten
erased pages below the primary filesystem. After a successful copy it verifies
the new loader and erases the borrowed ExtraFS pages. Keep power connected
until restart. An interruption can leave a partial image in those pages.

OTAFIX 2.4.25 can also use ten pages of a redundant SD06 compressed
copy after restoring S140. The installed loader must verify the live S140
and the entire compressed copy against their pinned hashes. The sealed
application must end before the copy. A partial match or an active loan
does not qualify. See the [X1 and GAT562 USB tests](docs/qualification-2.4.25.md#usb-staging-on-meshtracker-x1-and-gat562).

**If no slot fits, Nordic DFU uses application flash.** Reinstall MeshCore
afterward if the board stays in DFU. A Legacy ZIP containing the same
SoftDevice can reuse it after byte comparison. A mismatch during a staged
update stops the transfer. Use the matching package for the installed stack.

**Bootloader UF2 on standard single-bank nRF52840 builds starting with 2.4.22.**
When no separate slot fits, the bootloader marks the app invalid before
erasing the ten pages at `0xCA000..0xD4000` (end exclusive). This leaves
ExtraFS and the primary filesystem outside the erase range. The app needs
reinstalling even if the copy stops or the file fails final validation.
The board and image checks still run before replacing the bootloader.
Signed-only, dual-bank and LoRa update policies are unchanged.

**Already running 2.4.21?** It still refuses a bootloader UF2 without a
separate slot. Use the matching Nordic DFU ZIP over USB serial or Bluetooth
and have the application ready to reinstall.

## Switching between USB and BLE

On the Heltec T096, T114 and T1, the large label shows the current mode.
The bottom line tells you how to switch. Wait for any update to finish first.

To switch either way, **hold USER and tap RESET once**. Keep holding USER
until the screen changes, then release it. From MeshCore or USB this enters
BLE. From BLE it checks for a USB host, so connect a USB data cable to a
computer. A button request gives you **30 seconds** to connect. The USB
countdown stops as soon as the computer recognizes the device. If no data
host responds, DFU returns to BLE. `USB locked` keeps the radio in BLE.

On a RAK Auto carrier with only RESET, use battery power and disconnect USB
before double-tapping RESET for BLE. Allow time for the USB check to finish.

If your MeshCore Companion has an **Updates** page, you can skip RESET.
On the T096, double-tap USER from the first home page with the display awake.
At **Hold to Select DFU Mode**, hold USER until you see **Release USER**.
Release to open the selector. Tap once to switch between BLE and USB.
Double-tap to exit to MeshCore, or hold and release to start the displayed mode.
For USB, connect a data cable to a computer first.
On updated Companion builds, use `start ota` for Legacy Bluetooth,
`start ota secure` for Secure DFU and `uf2reset` for USB.

## BLE advertising names

These are the configured bootloader names, not the running MeshCore names.
Legacy advertisements may shorten them to reserve room for the DFU service
UUID. Select by service and verify the connected board metadata before an
update; neither a name nor a shared USB VID/PID alone identifies an exact board.

| Board | Configured OTA DFU name |
| --- | --- |
| Elecrow ThinkNode M1 | `TNM1_DFU` |
| Elecrow ThinkNode M3 | `TNM3_DFU` |
| Elecrow ThinkNode M6 | `TNM6_DFU` |
| Heltec T096 | `T096_DFU` |
| Heltec T1 | `T1_DFU` |
| Heltec T114 | `T114_DFU` |
| Heltec Mesh Pocket | `MESH_POCKET_OTA` |
| Heltec MeshTower V2 / V2H | `TOWER_V2_OTA` |
| Keepteen LT1 | `KeepteenLT1_OTA` |
| LILYGO T-Echo | `LGTE_DFU` |
| LILYGO T-Echo Lite | `LTEL_DFU` |
| Minewsemi MX25LE01 | `MX25_DFU` |
| Nordic PCA10056 | `N056_DFU` |
| ProMicro NRF52840 | `PROM_DFU` |
| RAK 3401 | `3401_DFU` |
| RAK 4631 | `4631_DFU` |
| RAK WisMesh Tag | `RTAG_DFU` |
| Seeed SenseCAP Solar Node P1 | `SCAP_DFU` |
| Seeed T1000e | `T1KE_DFU` |
| Seeed Wio Tracker L1, L1 E-Ink, and L1 Pro 1W | `WTL1_DFU` |
| XIAO NRF52 BLE / SENSE | `XIAO_DFU` |

---

## Recover a radio in DFU mode

While the radio advertises in DFU mode, open **Advanced options & troubleshooting**
in a compatible web flasher, expand **Bluetooth DFU recovery & diagnostics**, and choose
**Check Bluetooth radio**. Select the radio's DFU name. If a Secure Bluetooth
update stopped before the first erase, **Cancel update & restart** discards
the unfinished transfer and starts the existing app. To resume instead,
reconnect with the same package.

For USB, select the DFU port and open **Advanced options & troubleshooting**.
The flasher checks the loader automatically. Open **Start firmware from USB DFU**
to see the result. In either workflow, **Details** shows the installed profile,
storage configuration, SoftDevice, last update and any available error or byte
counts. Received bytes may still be in RAM. Reading the report preserves the transfer.

OTAFIX 2.4.17 adds an idle image check over USB and Secure BLE.
It reports whether the application passes the loader's checks, identifies known
erase utilities and pending SoftDevice updates, and includes the recorded size
and computed CRC32 when the image bounds are known. Reset flags can accumulate
until the application clears them. Startup fault counts cover consecutive
watchdog or lockup resets after application handoff. A valid checksum alone
cannot establish that MeshCore started.

The read-only USB request `2e 0d 00 c5` returns `52 cd 00 e1` followed by
the same 12 bytes as the Secure BLE `d6` response after `60 d6 01`.
Send these only to a newer idle loader. No addresses or lengths are accepted.

| Offset | Contents, little endian |
| --- | --- |
| 0 | Schema 1 |
| 1 | Bits 0-3 indicate valid application, erase utility, pending SoftDevice, size and CRC available |
| 2 | Bit 7 indicates boot context available. Bits 0-4 record reset pin, watchdog, software, lockup and wake from off. Bits 5-6 count startup faults |
| 3 | Bits 0-7 record double reset, DFU button, Bluetooth request, serial request, USB drive request, copy recovery, application unavailable and single tap |
| 4-7 | Image size in bytes |
| 8-11 | IEEE CRC32 of the image in flash |

For older versions, [check CURRENT.UF2](https://mikecarper.github.io/meshfirmware/#check-uf2)
from the USB drive before starting an unknown image. After factory erase, install
the matching application with **Update**. Starting the eraser can erase settings again.

On an idle radio, select **Start current firmware** to leave DFU.
Under **Saved firmware & details**, a slot button requests a verified copy. Keep the radio
powered until the application returns. The acknowledgement confirms receipt
of the request. Reconnect to check which firmware started. A missing or
changed card, an unsaved running image or a failed integrity check can prevent
a slot change. Bluetooth controls require the OTAFIX Secure DFU service.

### App switching and LoRa OTA

Finish any pending LoRa trial or rollback before [switching apps](#ab-firmware-switching).
If a switch loses power, reconnect the same storage and restart the radio.
The loader rechecks both snapshots before resuming the restore.
See [recovery and tests](docs/whole-bank-switching.md#recovery-and-tests).

### Automatic recovery

- Three consecutive watchdog or CPU lockup resets following an application
  handoff enter USB recovery with Bluetooth fallback. A pending trial rollback
  takes priority. Bluetooth defaults to Legacy when the app still passes
  validation. Without a valid app, recovery offers both services.
  Compatible MeshCore apps mark startup healthy after ten seconds in the
  main loop and any required trial confirmation. A later watchdog reset
  starts a fresh count. The bootloader does not measure elapsed time
  between resets. Apps that leave the startup marker armed can accumulate
  failures even days apart. Clearing the marker, pressing RESET, restarting
  normally or losing power clears the count.
- After a power cut during a journaled slot copy, leave the original storage
  in place. The loader rechecks the source, skips matching pages, rewrites
  incomplete pages and checks the full result. An interrupted trial install
  restores the verified previous image. An in-place upload held only in RAM
  needs a new transfer after power loss.
- On nRF52840, a supply warning at 1.8 V blocks new erases. Connect stable
  power and restart. This measures the MCU supply. A regulated battery can
  still run out without warning.
- On boards with a primary status LED, one short pulse per second means BLE
  discovery. A slow fade means connected. Rapid pulses track writes, and a
  steady two flashes per second indicates verification. Groups of two, three
  or four identify timeout, failed transfer or repeated app resets respectively.

### Recovery protocol

On the Secure DFU control point, enable notifications and write the single
byte `D0` to read the existing status. Write `D1` for the detailed record.
A successful response is 15 bytes, starting with `60 D1 01 01`, then the reason,
transport and stage (one byte each), followed by two little-endian uint32
counters for received and expected bytes. The codes are in
[`src/dfu_status.h`](src/dfu_status.h). Older bootloaders may only support
`D0`. These queries do not select a transfer protocol or extend its timeout.

The 12-byte payload of a successful `D2` reply starts with schema 1,
feature flags, state flags and a reserved zero. The last eight bytes contain
the application size limit and packed OTAFIX version as little-endian uint32
values. See [dfu_recovery.h](src/dfu_recovery.h) for flags. The size is an
upper bound. Board, storage, signing and image checks still apply.
`D3 01 TT A5` is a write with response for the installed application (00),
slot A (01) or slot B (02). A busy receiver refuses the request. A disconnect
before notification completion cancels the pending action.

USB query `2C 0D 00 C7` and its response use SLIP framing. Response header
`50 8D 01 22` precedes the D2 and D1 payloads, in that order. The original
four-byte startup capability probe remains available.

Starting in 2.4.16, Secure Bluetooth query `D4` replies with `60 D4 01`.
USB query `2D 0D 00 C6` replies with `51 CD 00 E2` using SLIP. Both headers
precede the same 12-byte little-endian report.

| Offset | Meaning |
| --- | --- |
| 0 | Schema 1 |
| 1 | Storage flags, low to high, for internal, QSPI, SD, adaptive store, tracker slots, dual boot, dual bank and RAM staging |
| 2-3 | Installed S140 SoftDevice firmware ID |
| 4-7 | Secure DFU hardware ID of the installed build |
| 8-10 | Last outcome, reason and transport, one byte each |
| 11 | Bit 0 allows Bluetooth cancellation. Bit 1 identifies a temporary recovery loader. |

Storage flags describe compiled support. They cannot establish which storage
is populated or distinguish carriers that share a build. Confirm the physical
board before writing. A missing result is zero. The [result codes](src/dfu_result.h)
distinguish transfer completion, startup confirmation and rollback. Rollback
reasons 1, 2 and 3 mean unconfirmed startup, interrupted installation and
failure to start the trial. The result and its inverse live in retained RAM.
At application handoff, 12 bytes starting at `0x20006084` carry the startup
marker and result. Power loss or another app reusing that area can clear them.

After reconnecting over Secure Bluetooth, read `D4` again. If bit 0 is set,
`D5 01 00 A5` requests cancellation with a write response. The loader
checks again after the acceptance notification drains. A disconnect before
that point preserves the resumable session. Once flash preparation starts,
the loader refuses cancellation.

## Building from source (Docker)

The Docker image includes the [nRF52 fork of Upkr](https://github.com/mikecarper/upkr).
For a native build, install it with `cargo install --git https://github.com/mikecarper/upkr --rev 89e489c18e47cda1d95c9c3e7394646c61a17cfa --locked --force upkr`
and keep the Cargo bin directory on PATH. Upkr packs the bootloader's RAM code.
OTAFIX 2.4.25 also supports signed or unsigned
[Upkr in-place application deltas](docs/upkr-deltas.md). Application ZIP,
UF2 and tracker snapshot formats stay unchanged.

The Docker environment installs Arm GNU Toolchains **14.2.Rel1 and 15.3.Rel1**,
with pinned archive checksums for Linux x86_64 and AArch64. It includes Make and
CMake, Node.js for CF2 inspection, and the Python DFU/signing dependencies.
The firmware sources and initialized submodules come from your mounted
checkout, not from a separately downloaded source tree.

The Debian 13 base supplies a modern native sanitizer runtime for host tests.
The ARM firmware compilers are separately downloaded and checksum pinned.

Make, CMake, CI and `tools/build_all.py` select each board's qualified compiler
from `tools/compiler_policy.json`. The selection applies to normal, recovery,
and display feature builds. C sources use GNU C17 with both compiler releases.
All current boards select 15.3.Rel1 after the complete board comparison.
See [GCC 15 board qualification](docs/gcc15-board-qualification.md) for the
per-board size comparisons and validation limits.
The combined `wiscore_rak4631_auto` profile also requires at least 15.3 for
explicit compiler qualification builds, retaining its complete update features.
Both compilers are available in the default image, so an all-board build can
select the appropriate release for every board.

For a smaller image containing only one compiler, use:

```sh
docker build --build-arg ARM_GNU_INSTALL_BOTH=0 \
  --build-arg ARM_GNU_RELEASE=15.3.rel1 -t otafix-gcc15 .
```

On a native host, set `ARM_GNU_TOOLCHAIN_14_2` and `ARM_GNU_TOOLCHAIN_15_3` to
their installation directories, or put a board's selected compiler on `PATH`.
Default builds reject a different compiler family with an installation hint.
The all-board helper checks all selected compilers before clearing outputs.
Use a fresh CMake build directory when a board's selected compiler changes.
For controlled compiler comparisons, Make accepts an explicit `CROSS_COMPILE`
prefix, CMake accepts `-DARM_GNU_PREFIX=/path/to/arm-none-eabi-`, and the all-board
helper accepts `--compiler-release 15.3.Rel1`. These overrides retain the
minimum compiler guards; they do not change the qualified compiler table.

To keep that combined RAK inside the fixed bootloader space, its production
UF2 information and BLE firmware text use `BL_0xXXXXXXXX`: the complete packed
OTAFIX major, minor, patch and release channel (for example,
`BL_0x02040CFF` means 2.4.12 stable; `BL_0x02040C01` means 2.4.12 preview1).
The authenticated manifest keeps the same packed version, and artifact
filenames retain the full Git tag/provenance. Qualification builds still show
the larger `TEST_` label, recovery builds keep `R_`, and other boards' labels
are unchanged.

```sh
git submodule update --init --recursive
docker build -t otafix-build .
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/src" -w /src \
  otafix-build make BOARD=wismesh_tag all
```

The command above requires a clean, exact OTAFIX release tag. For an untagged
merge or modified development checkout, explicitly mark the build as a test:

```sh
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/src" -w /src \
  otafix-build make BOARD=wismesh_tag MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040C01 all
```

That packed version is for qualification only; this command does not create
or publish a release. Replace `BOARD=` with the exact directory name under
`src/boards/`. Output is written to `_build/build-<board>/`, including the
dedicated bootloader `update-<board>_bootloader-<version>_mbr.uf2` and Legacy
DFU ZIP. Choose the update pathway using the instructions below, especially
when upgrading from 2.4.3; do not substitute an application updater UF2.

For CMake, use the same container and mounted checkout with
`cmake -S . -B cmake-build-<board> -DBOARD=<board>`, then
`cmake --build cmake-build-<board>`. Development CMake builds also need
`-DMOTA_BOOTLOADER_TEST_BUILD=ON` and
`-DMOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040C01` at configure time.

Run the host regression suite inside the same image, without hardware or
network access:

```sh
docker run --rm --network none --user "$(id -u):$(id -g)" \
  -v "$PWD:/src" -w /src otafix-build make -B -C test check
docker run --rm --network none --user "$(id -u):$(id -g)" \
  -v "$PWD:/src" -w /src otafix-build make -C test sanitize
```

`-B` rebuilds native test executables instead of reusing binaries from a
different host environment. These simulations do not replace the physical
USB drive-copy and radio update qualification tests.

## Installation

**IMPORTANT:** If a procedure below says that the application must be reinstalled
and the device was running MeshCore Companion or Ripple firmware, follow the
MeshCore web flasher's erase/install flow. It selects the board-specific erase
firmware needed to clear ExtraFS. Do not substitute a generic erase image. The
signed bootloader `.mota` path and an accepted exact-board bootloader-update UF2
do not perform that erase during a same-layout update.

The recommended way to install the bootloader is using the UF2 file.  
1. Download the `update-*_mbr.uf2` release file for your exact board.
2. Connect to a computer with a USB data cable. On boards with a **RESET** button, press it twice within half a second. If the drive doesn't appear, try MeshCore's `uf2reset` command where supported.
3. Copy the UF2 file to the drive.

The `_mbr` file contains the MBR and bootloader. The exact board target determines internal, SD-card, and QSPI apply support. Packages ending in `_s140_<version>.zip` also contain the SoftDevice.

For Bluetooth updates with a client that selects **Legacy DFU**, choose the
exact-board Legacy application or combined SoftDevice+bootloader ZIP.
Unsigned builds emit DFU 0.5 ZIPs. A signed-only build needs
Python's `cryptography` package and an unencrypted NIST P-256 private key that
matches `SIGNED_FW_QX`/`SIGNED_FW_QY`:

```bash
cargo install --git https://github.com/mikecarper/upkr --rev 89e489c18e47cda1d95c9c3e7394646c61a17cfa --locked --force upkr
python3 -m pip install adafruit-nrfutil intelhex cryptography -r tools/requirements-packed.txt
make BOARD=heltec_t096 SIGNED_FW=1 \
  SIGNED_FW_QX='<32 comma-separated bytes>' \
  SIGNED_FW_QY='<32 comma-separated bytes>' \
  SIGNED_FW_KEY=/secure/path/signing-key.pem all
```

The resulting DFU 0.8 ZIP is signed in the standard Nordic Legacy format. The
private key is used only for package generation and must not be committed.

Use the [latest stable OTAFIX release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest)
and its exact-board download manifest. Check the required internal, SD, or QSPI
apply mode before installing.

Self-update-capable MeshCore targets can use the signed full bootloader `.mota`
bundle attached to current releases. Trust the official public key once, then
run the menu-driven `tools/otafix_mota_update.py` release checker/updater or use
MeshCore's explicit bootloader installation commands. See
[mOTA signing and custom keys](docs/mota_signing.md) for the official key,
menu and radio options, estimated transfer times, exact-board safety rules, and
instructions for signing a custom OTAFIX variant.

### Historical 2.4.6 field recipe: update a GAT562 bootloader over LoRa

For current bootloader packages, use the latest stable signed bundle and the
updater above. This archived recipe requires the separate 2.4.6 field kit.

Download `GAT562-OTAFIX-2.4.6-LoRa-field-kit.zip` and its `.sha256` sidecar from
the OTAFIX 2.4.6 release. This is a phone-driven update:

```text
Android phone -- encrypted Bluetooth --> local Full Companion source
local XIAO or second GAT562 ---- LoRa --> remote GAT562 repeater
```

**Do not connect the remote GAT562 target by USB.** It stays remote and receives
the bootloader package over LoRa. The local source can be a XIAO nRF52840 plus
Wio-SX1262 or a second GAT562 30S Mesh Kit running the included Full Companion
firmware. The `.mota` stays on the phone and is streamed in small blocks over
Bluetooth, so neither source relies on external file storage. In particular,
the XIAO's 2 MB external flash is not used by this transfer path.

The field kit contains every file for the example: an isolated arm64 Android
MeshCore Open field APK, protocol-v14 Full Companion ZIP/UF2 files for both the
XIAO and alternative GAT562 source, the signed GAT562 bootloader `.mota`, the
official signing key and checksums, and a GAT562 30S Mesh Kit LoRa-OTA receiver
application ZIP/UF2 for pre-deployment provisioning. The receiver application
is a prerequisite, not part of the field transfer: a GAT562 without the
MeshCore `ota` commands cannot bootstrap LoRa receiving over LoRa.

The package is only for the GAT562 30S Kit, Mesh Tracker Pro, EVB Pro / 30S
Pod, and Solar Relay carriers reporting this exact bootloader identity:

```text
board=239A0029 target=D50D2D44 name=GAT562_DFU abi=3 caps=0A
```

Stop if the node reports `4631_DFU`, any different target, or is a GAT562 Mesh
Watch 13. A legacy `4631_DFU` installation needs a one-time local exact-board
migration; the signed LoRa path deliberately cannot change identity.

1. Extract the kit on the Android phone and install the included **MeshCore
   Open OTAFIX Field** APK. It has a separate application ID and can coexist
   with a normal MeshCore Open install.
2. Power either included Full Companion source with its antenna: a XIAO
   nRF52840 plus Wio-SX1262, or a second GAT562 30S Mesh Kit. Pair the field app
   to it over Bluetooth and require **Encrypted mOTA channel: Ready**. Installing
   Full Companion replaces that source radio's current application role. If it
   runs OTAFIX 2.4.3, install the application with the Serial DFU ZIP or update
   its bootloader first; do not use application-UF2 drive copy. The included
   source builds use Bluetooth pairing PIN `123456`.
3. In the app, open the remote GAT562 under **Repeater Management**, log in as
   admin, and use its remote CLI to run `ota bootloader`. Require the identity
   above. Use `ota key` and, only if needed, add the full official key from the
   kit with `ota key add <64-hex-public-key>`.
4. Open **LoRa OTA**, choose
   `update-gat562_bootloader-0.11.0-OTAFIX2.4.6.mota`, and set the normal and
   temporary paths. For a direct link, both paths are Direct and no controlled
   intermediate is added.
5. Select a legal temporary radio tuple. The tested fast example is 909.950
   MHz, BW500, SF5, CR5, with a 120-minute recovery window. Tap **Test radios
   and start source**.
6. Tap **Pull** beside the exact MID shown for the validated package, keep the
   app foregrounded and Bluetooth connected, and wait for target-confirmed
   completion. Match the MID against the field kit's `README.txt` and
   `manifest.json`.
7. Tap **Install and reboot**. The app independently requires the remote
   `staged:ready` MID and image-hash prefix to equal that locally validated
   package before it sends the explicit bootloader approval command. A
   mismatch stops the install.
8. After the GAT562 returns to the mesh, verify `get bootloader.ver` reports
   OTAFIX 2.4.6 and `ota status` contains `blup:C8` and `no download`.

The bootloader path preserves MeshCore and node data. A direct BW500/SF5 run
normally takes about 1m45s to 3m10s including verification and reboot. The
included `README.txt` covers routed links, three-minute safety handoffs,
pre-deployment provisioning, exact hashes, and recovery.

### Example: ordinary RAK4631 from an older OTAFIX to 2.4.21

This example upgrades an ordinary RAK4631 with the `4631_DFU` bootloader
identity to the normal compatible `wiscore_rak4631_auto` image. That image
retains the identity and internal bootloader staging contract. It is not for
a RAK3401, WisMesh Tag, historical `4631_AUTO_DFU`, or dedicated external
RAK identities; those need the matching migration or recovery procedure.
All filenames below are on the
[OTAFIX 2.4.21 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.21).

**Do not do this while OTAFIX 2.4.3 is installed:** do not drag any application
`.uf2`, such as a MeshCore application UF2, onto the mounted `RAK4631` drive.
That is the affected application-write pathway. The dedicated exact-board
`update-..._mbr.uf2` listed below is a bootloader payload handled by a separate
path; it is not the prohibited application UF2.

The available paths have different preservation guarantees:

| Path | Release artifact | Application and node data |
| --- | --- | --- |
| Signed LoRa bootloader update | `OTAFIX-2.4.21-bootloader-mota.zip`, containing `update-wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21.mota` | Preserved by design |
| Dedicated USB bootloader-family UF2 (not an application UF2) | `update-wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2` | Preserved if a separate slot fits. See [overwrite behavior by installed version](#keeping-meshcore-during-a-bootloader-update). |
| Serial or BLE Legacy DFU | `wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.zip` | Application must be reinstalled; application-owned data is not guaranteed |
| SWD sector programming | `wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.hex` | Normally preserved without a chip recover; a recover erases everything |

Back up the node before using a path that does not guarantee preservation. A
MeshCore application ZIP only replaces MeshCore and does not upgrade OTAFIX.
Conversely, `OTAFIX-2.4.21-bootloader-mota.zip` is an archive of signed `.mota`
packages and metadata; it is not a Nordic Legacy DFU ZIP and must not be given
to a Serial/BLE DFU client.

#### Option 1: signed LoRa `.mota` (recommended preservation path)

Use this when the existing MeshCore application is running and supports the
bootloader OTA commands. The compatible RAK4631 uses guarded internal-flash
staging for this package. It replaces only the 40 KiB bootloader; it does not
replace S140 6.1.1, MeshCore, the node identity, settings, messages, or ExtraFS.

1. Connect the RAK4631 target and a separate LoRa source radio to the host.
2. Ensure `meshcli`, `motatool`, and PySerial are installed and on `PATH`.
3. From this repository, run:

   ```bash
   python3 tools/otafix_mota_update.py
   ```

4. Select the RAK4631 as the target, choose **Download, verify, and install
   latest over LoRa**, and select the source radio. For a direct one-hop link,
   BW500/SF5 normally takes about 1 minute 45 seconds to 3 minutes 10 seconds
   end to end.
5. If asked, approve the official OTAFIX public key. The updater downloads the
   release bundle, verifies its hashes and signature, matches the package to
   `4631_DFU`, stages it, displays the staged MID and image hash, and asks once
   more before installation.
6. After the RAK4631 reboots, run the updater again with `--check-only`, or run
   `get bootloader.ver` in the MeshCore CLI. It should report OTAFIX 2.4.21
   (`0x020415FF`).

The equivalent manual MeshCore sequence, after a compatible source is serving
the exact package, is:

```text
ota key add 272564CC588D3D122285A15E6E2566D2ABE7177BB7EA1D1E41B23B29F0F85D2D
ota pull <MID8> flash
ota status
ota bootloader
ota bootloader install <MID8> <HASH16>
```

Use the exact MID and hash returned by the node. Do not guess or copy values
from another board or release.

#### Option 2: exact-board USB bootloader-update UF2 (not the prohibited application UF2)

Use this for a local USB upgrade when the RAK4631 exposes its UF2 volume.

1. Download
   `update-wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2`.
2. Enter UF2 mode with MeshCore's `uf2reset` command or a double reset.
3. Confirm that the mounted volume belongs to the ordinary RAK4631, then copy
   the UF2 to it and wait for the device to reboot.
4. Confirm `get bootloader.ver` reports OTAFIX 2.4.21.

The installed version controls [whether this bootloader UF2 can overwrite
the application](#keeping-meshcore-during-a-bootloader-update). Back up your
settings and keep a matching application image available.

#### Option 3: Legacy serial DFU with `meshfirmware` or `adafruit-nrfutil`

This is a recovery-capable path, not an application-preserving bootloader-only
update. The release ZIP contains S140 6.1.1 plus OTAFIX 2.4.21, and Legacy DFU
uses application flash while replacing the bootloader.

With [meshfirmware](https://github.com/mikecarper/meshfirmware), select
**Custom**, select **nrf52**, and choose
`wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.zip`. Use
**flash-update (write only)**. Do not choose **flash-wipe + flash** unless a
factory reset is intentional. Linux automatically classifies a custom nRF52
ZIP as `flash-update`; Windows may ask when the filename is ambiguous.

The direct command, after putting the exact RAK4631 serial port into DFU, is:

```bash
adafruit-nrfutil dfu serial \
  -pkg wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.zip \
  -p <RAK4631-DFU-serial-port> -b 115200 -sb
```

Wait for the replacement bootloader to finish its second enumeration. Then
reinstall the exact ordinary-RAK4631 MeshCore application ZIP. For Companion or
Ripple, follow the MeshCore web flasher's board-specific erase/install flow.
Finally verify `get bootloader.ver` after MeshCore is running again.

#### Option 4: Legacy BLE DFU from a phone, XIAO updater, or Linux host

Issue `start ota` while the current MeshCore application is still running, or
use the bootloader's automatic BLE recovery when no valid application remains.
Then send
`wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.zip` with one
of these Legacy DFU senders:

- Nordic's [nRF Device Firmware Update](https://www.nordicsemi.com/Products/Development-tools/nRF-Device-Firmware-Update)
  phone app when the installed loader only offers Legacy DFU
- the [XIAO nRF52 updater](https://github.com/mikecarper/xiao_nrf52_updater);
- `tools/otafix_legacy_ble_dfu.py` on a Linux host, supplying its required exact
  BLE address, advertised name, Device Information model, and package SHA-256.

OTAFIX 2.4.5 and later correct the target-side GATT cache transition after one
of them is installed. If an older bootloader stops a phone attempt at
`GATT INVALID HANDLE`, use the signed LoRa `.mota`, dedicated bootloader UF2,
serial DFU, hardened XIAO sender, or SWD for this one-time bootstrap.

The transport changes from USB serial to BLE, but the ZIP's effect does not:
the SoftDevice and bootloader are replaced, the MeshCore application must be
reinstalled, and application-owned data is not guaranteed. Send the matching
ordinary-RAK4631 MeshCore application ZIP afterward, then verify the version.

#### Option 5: SWD

Use SWD when local DFU is unavailable or when deliberately provisioning with a
hardware debugger. If the nRF52840 is not readback-protected, sector programming
the combined release HEX normally leaves application sectors untouched:

```bash
nrfjprog --family NRF52 \
  --program wiscore_rak4631_auto_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.hex \
  --verify --sectorerase
nrfjprog --family NRF52 --reset
```

Do not add `--recover` or a chip erase when preservation matters. If protection
or corruption requires `nrfjprog --recover`, the recover erases MeshCore,
identity, settings, messages, and ExtraFS. Program the same exact combined HEX,
reset, and perform a clean ordinary-RAK4631 MeshCore installation afterward.

For new RAK installations, select the normal `wiscore_rak4631_auto` or
`wiscore_rak3401_auto` profile. These retain the ordinary `4631_DFU` and
`3401_DFU` identities. Historical dedicated external and `*_AUTO_DFU`
identities remain represented by matching local recovery bridges in
`OTAFIX-2.4.21-R_recovery.zip`. Use the
[recovery instructions](docs/recovery-allow-all.md) for the one-time identity
transition, then install the normal image for the physical board. Do not
cross-flash a signed `.mota` package to change identity.

These legacy UF2 links match the 2.4.21 example above. For current files, use
the [web flasher](https://mikecarper.github.io/meshfirmware/) or the
[latest stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

- [Heltec T1 UF2](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/download/v0.11.0-OTAFIX2.4.21/update-heltec_t1_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2)
- [Heltec T096 UF2](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/download/v0.11.0-OTAFIX2.4.21/update-heltec_t096_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2)
- [Heltec T114 UF2](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/download/v0.11.0-OTAFIX2.4.21/update-heltec_t114_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2)
- [Heltec MeshTower V2 combined UF2](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/download/v0.11.0-OTAFIX2.4.21/update-heltec_mesh_tower_v2_sdcard_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2)
- [WisBlock RAK3401 compatible UF2](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/download/v0.11.0-OTAFIX2.4.21/update-wiscore_rak3401_auto_bootloader-v0.11.0-OTAFIX2.4.21_mbr.uf2)

An internal-only Tower requires the one-time local profile migration described
in [combined MeshTower migration](docs/meshtower-dual-storage.md), even though
its target ID matches the current combined profile. Use the manifest for
all other boards and verify file checksums before installation.

If you installed the wrong bootloader, follow the
[board recovery instructions](docs/recovery-allow-all.md). If your RAK3401 Auto
or T096 already runs 2.4.23, 2.4.24 or 2.4.25, its loader
rejects DFU packages containing a SoftDevice. Use the exact board's
bootloader-only `-bl.zip` for Nordic bootloader DFU and keep S140 6.1.1.

---

## Troubleshooting

### Device does not appear as a USB drive or serial port

If the device does not show up on your computer after flashing the bootloader or performing an OTA update, it may be **waiting in OTA DFU mode**.

In **OTAFIX 2.4.1 preview.8** and above, a device without a valid application chooses its recovery transport automatically:
- Connected to an active USB data host: serial and UF2 DFU remain available.
- Running on battery: BLE OTA starts after the three-second VBUS settle interval.
- Connected to USB power without a data host: BLE OTA starts after the 30-second USB detection window.
- On current builds, removing VBUS from an enumerated no-application USB session exits that session and resets into BLE recovery; no reset-button press is required.

Preview.7 offers USB only briefly before falling back to BLE. Other older OTAFIX builds may fall directly
to BLE. On those versions, a host or VM that attaches too slowly can miss the USB window even though the
cable supplies power.

**What to do:**
- On preview.8 or newer, connect the device to a computer with a data-capable USB cable and wait for the UF2 drive or serial port, **or** perform an OTA update using a supported DFU app.
- On preview.7 or older releases, explicitly request UF2/serial mode using **double-reset**, or perform a BLE OTA update.

This behavior keeps computer-based recovery available without leaving battery-powered devices stuck waiting for USB.

---

### Manual bootloader handoff and hard recovery

A Legacy DFU bootloader or SoftDevice-plus-bootloader update has two distinct
handoffs. The MBR first copies the replacement bootloader and starts it
directly. The replacement then finalizes the pending bank and performs one
intentional hardware reset before starting USB, BLE, or direct flash work.
It clears the prior transport's retained BLE-entry request before that reset.
During that sequence the USB drive and serial port may disappear and
re-enumerate. Wait for the second enumeration, then confirm the exact model and
board ID in `INFO_UF2.TXT` before copying application firmware.

Older Legacy DFU receivers use the application bank as temporary storage.
See [when to reinstall MeshCore](#keeping-meshcore-during-a-bootloader-update)
after the bootloader is stable. The signed internal, SD, and QSPI
bootloader-update paths described above use their own guarded staging layouts
and have different preservation guarantees.

For a device that shows as an unknown USB device, has no serial port, or does
not expose its UF2 drive:

1. Remove USB and every other power source, including the battery, for at least
   five seconds. A VM-side USB detach is not a hardware power cycle.
2. Reconnect with a known data cable, wait through the recovery window, and use
   the board's double-reset gesture if necessary.
3. If serial DFU is available, install only the exact-board combined package:

   ```bash
   adafruit-nrfutil dfu serial -pkg <exact-board-s140-package.zip> \
     -p <serial-port> -b 115200 -sb
   ```

4. If the device remains an unknown USB device and does not advertise BLE DFU
   after a true power cycle, use SWD. This erases the application and ExtraFS:

   ```bash
   nrfjprog --family NRF52 --recover
   nrfjprog --family NRF52 --program <matching-s140-softdevice.hex> --verify --sectorerase
   nrfjprog --family NRF52 --program <exact-board-bootloader_mbr.hex> --verify --sectorerase
   nrfjprog --family NRF52 --reset
   ```

Do not substitute a similarly named board or rely on a changing drive letter.
Resolve the USB serial number and verify the board-bound package before every
write.

BLE scanners should select the Legacy DFU service UUID, not depend on the full
advertised name. OTAFIX reserves the UUID before adding the local name to the
31-byte legacy advertising payload. Flags, UUID, and field overhead leave eight
name bytes, so longer names use the BLE shortened-name type; connect and read
board metadata before writing firmware. Older bootloaders that advertised a
long name before the UUID could silently omit the UUID and may require an exact
MAC or MAC+1 filter for recovery.

If USB enumeration works but serial DFU never acknowledges START and copied
application UF2 files do not change flash, do not replace only
`dcd_nrf5x.c` with a newer TinyUSB version. The newer Nordic atomic-EasyDMA
driver depends on its matching TinyUSB core; a partial backport onto this
repository's vendored TinyUSB 0.12 stack can lose host-to-device completion
handling even though a USB capture shows successful bulk OUT transactions.
Upgrade the TinyUSB core and controller driver together. OTAFIX keeps the
compatible vendored driver and pins a minimal backport of upstream TinyUSB
commit `6af4ee2c5` for the independent post-SoftDevice HFCLK retry. The
`mikecarper/tinyusb` fork's `otafix-0.12-nrf5x` branch also backports the Nordic
anomaly 199 DMA latch, DMA-safe SETUP reads and captured control direction, and
stale OUT cancellation across clear-halt. These use the pinned TinyUSB 0.12-era
core and preserve the MSC-local deferred WRITE10 retry used by this bootloader's
flash-erasure state machine. The generic TinyUSB task retains its upstream
drain-to-empty behavior. Register-level DMA, stall and power regressions run
through `test/Makefile` against the production controller source.
The bootloader disables unused isochronous transfers with
`CFG_TUD_NRF5X_ISO=0`; the generic driver keeps them enabled by default.

If the first valid UF2 flash sector instead makes an older bootloader reset,
while ordinary non-UF2 disk traffic remains stable, the recovery path may have
entered USB with the SoftDevice still enabled. Direct NVMC access is forbidden
in that state. Current builds explicitly disable the SoftDevice before TinyUSB
startup and use the hardware-proven complete-page erase; install the corrected
bootloader over BLE or SWD before retrying application UF2. If Legacy DFU
used the application bank, reinstall the matching application afterward.

---

### OTA update fails with `Error: Operation Failed`

If an OTA update consistently fails early with `Error: Operation Failed`, this is often caused by BLE stack incompatibilities when **Request High MTU** is enabled.

**What to try:**
- Experiment with different PRN settings. Try 12, 8, 1, or even off altogether!
- Disable **Request High MTU** in your DFU app

While high MTU significantly improves performance on supported devices, it is not required for a successful OTA update.

---

## Recommended OTA DFU settings

To perform the OTA update you can use **nRF Device Firmware Update**  
([Android](https://play.google.com/store/apps/details?id=no.nordicsemi.android.dfu&hl=en&gl=US) / [iOS](https://apps.apple.com/sa/app/device-firmware-update/id1624454660))  
or **nRF Connect**  
([Android](https://play.google.com/store/apps/details?id=no.nordicsemi.android.mcp&hl=en&gl=US) / [iOS](https://apps.apple.com/gb/app/nrf-connect-for-mobile/id1054362403)).

On Android, enable **Keep bond** in Nordic's DFU app to retain an existing
pairing when the firmware also preserves its bonds.
[Android pairing report](https://github.com/meshtastic/nRF52_Bootloader/issues/124)

OTAFIX 2.4.21 asks for a 15 ms Bluetooth interval once during data transfer
when the link is slower. The phone or computer can decline. Flash writes
have time between radio events, and the bootloader waits for pending
writes before sending Legacy packet receipts.

For **OTAFIX 2.0**, the following settings are recommended (these may change - feel free to experiment and report your findings):

<table>
<tr>
<td valign="top">

**Packet Receipt Notification (PRN):** ON  
**Number of packets:** 8  
**Reboot time:** 0ms  
**Scan timeout:** 2000ms  
**Request high MTU:** ON for Android (See notes below) / Not available on iOS  
**Disable resume:** ON  
**Prepare object delay:** 0ms  
**Force scanning:** ON  
**Keep bond:** OFF  
**External MCU DFU:** OFF  

**Notes:**
- Some Android devices and BLE stacks do not behave well with **Request high MTU** enabled.  
  If the transfer fails early with `ERROR: Operation Failed`, retry with **Request high MTU turned OFF**.
- Keep Packet Receipt Notification enabled with no more than 8 packets. Higher values can overrun the bootloader's receive and flash queues on faster phones.

</td>
</tr>
</table>

[Recommended settings for versions prior to 2.0 can be found here](docs/oldsettings.md).

**IMPORTANT:**  
On <u>older versions</u> of the bootloader, performing an OTA update while the device was connected to a computer USB host would complete successfully but **would not automatically boot into the new application firmware**, requiring a manual reset.  
This issue is fixed in **OTAFIX 2.0**.

---

## OTA update on a MeshCore repeater

First you will need to login to the repeater and issue the `start ota` CLI command.

Choose the [application ZIP format for your updater](#updating-an-application).
Select your device (for example, `ProMicro_OTA` or `RAK4631_OTA`) and start the transfer.

---

## Donations

Although it's not necessary, if you find this useful please consider donating to support my work!

[![Ko-Fi](https://img.shields.io/badge/Ko--fi-F16061?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/oltaco)

---

## Seeed XIAO nRF52840 and Sense

Use the **Seeed XIAO nRF52840 BLE / Sense** download for either module on OTAFIX 2.4.21.
Both use the same pins, memory layout and SoftDevice. The shared image reports
USB `2886:0044`, volume `XIAO-BOOT` and Bluetooth name `XIAO_DFU`. A Sense
originally reporting `2886:0045` will use those same identifiers after updating.

Older loaders can require an exact board ID for UF2. If a Sense rejects the
shared UF2, use the serial DFU ZIP with a compatible installed loader. Older
release manifests still identify the separate Sense package.
