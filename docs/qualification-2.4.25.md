# OTAFIX 2.4.25 candidate qualification

See the [upgrade notes](release-2.4.25.md) and the
[standard compatibility checklist](../README.md#standard-release-compatibility).
These results cover local builds and test equipment. Production packaging,
signing and publication are separate.

## Expanded S140 candidate

**Hold the release.** The initial December 29, 2026 UTC run covered OTAFIX
`5cb6ba8`, the receiver code in [MeshCore `06081dbfe`](https://github.com/mikecarper/MeshCore/commit/06081dbfea190f03637bfc1bdd223704e68ae9c3)
and motatool
`94da395` for application updates. Arm GNU 15.3.Rel1 built the loaders
from an isolated checkout with a local version tag and no push remote.
The version is `0x020419FF`. This exercise did not create a public tag or
production signatures. [OTAFIX CI](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52440991502)
and [MeshCore CI](https://github.com/mikecarper/MeshCore/actions/runs/52456557982)
passed on the earlier revisions. Check CI again on the updated branches.

The follow-up used the local USB staging fix on OTAFIX `099baa1` and
the new PCA10056 profile on MeshCore `4eabc4cd2`. It rebuilt both sets of
loaders, repeated startup, package, removal and reinstall simulations,
and checked all 22 existing receiver builds plus the new DK build.
Only the [X1 and GAT562 USB tests](#usb-staging-on-meshtracker-x1-and-gat562)
ran on hardware with this later loader. The other bench results and
application tool tests below are from the initial run.

### Builds and simulations

| Check | Result |
| --- | --- |
| Standard builds | 23/23 CMake and 23/23 Make. T-Echo Lite had the least executable flash free, 76 and 71 bytes respectively. |
| Startup emulation | 180 passed across the 23 CMake binaries, 50 inapplicable. |
| Loader records | All 46 binaries matched their board, S140 version, recovery hashes, layout and SD06 capabilities. Storage and codec support were preserved against the archived 2.4.23 and 2.4.24 bundles. All 23 Make bootloader-only ZIPs contained the expected 40 KiB image. |
| Bootloader mOTA | The release workflow's motatool `65032857` produced 46 verified test packages using an ephemeral key. The 2.4.22, 2.4.23 and 2.4.24 staging simulations accepted both T096 images, checked the exact MBR source and rejected mismatched images. |
| Receiver firmware | 23/23 PlatformIO builds passed RAM, compiled BLE handoff, EndF identity, page count, pack and removal markers, layout and size checks. Application HEX and DFU ZIP bytes matched on all 23. The PCA10056 DK build assumes the Semtech SX1262MB2DAS shield. Its 614,344-byte application leaves 98,360 flash bytes and an estimated 14,884 RAM bytes free. Radio operation on that hardware remains untested. |
| Local pack and restore | Simulated cuts at 85 compression and 124 restoration points on 6.1.1, and 88 and 128 on 7.3.0. The separate receiver encoder reproduced the pinned 6.1.1 stream. |
| Full removal | The host loader refused unmarked receivers. For every one of the 23 board identities, signed and unsigned codec 3 deltas of approximately 343 KiB applied without S140 and the simulated receiver restarted directly. These 46 tests use synthetic applications at each layout's size limit. |
| Reinstall | The host store exercised real signed and unsigned return files for all 23 CMake loaders. It checked board binding, rejected mismatched targets, retried an interrupted prefix write and restored the pinned Nordic bytes. |
| Application tools | 73 motatool tests and 55 MeshCore packaging tests passed. The LoRa CLI ran 330 tests with two skips. The CLI repair pin and install guides now specify `94da395`. It verified all 23 CMake bootloader packages but could not build either RAK Auto package. Keep the workflow's separate packaging pin. |

The T096 and T1 SD06 receivers retain 32 clients and 32 forwarding rules
using a 16-color indexed framebuffer. Their RAM margins were 2,475 and
3,619 bytes respectively. T114 had the smallest RAM margin at 1,420 bytes.
The Wio Tracker L1 had the smallest application flash margin at 28,816 bytes.
These are build estimates. The 93 RAM tests and the display, allocation,
handoff and profile regression suites passed. The complete bootloader
`make -C test check` suite also passed on the source revision. Physical
display inspection and extended load tests are still open.

### Automated bench checks

The T096 bootloader image SHA-256 was
`6672a1268295b1fec71f3996decd31eecdcc3fae8792d7d671410e0a69919720`.
Each of 2.4.22, 2.4.23 and 2.4.24 upgraded directly by USB serial DFU.
The original Companion returned without reinstallation in all three cases.
USB diagnostics confirmed S140 FWID `0x00B6` and 581,476 application bytes
with CRC32 `E7216DF1`. The saved identity, settings, empty contact list
and 40 channel records matched.

Using the [same application files as the earlier 2.4.22 comparison](#standard-application-compatibility),
the expanded T096 candidate passed software-requested Legacy and Secure
BLE, USB serial and mounted UF2. The UF2 result was 581,632 bytes with
CRC32 `B8F955EC`. Manual USER + RESET was excluded from this automated run.
The GAT562 sent both blocks of the ordinary unsigned codec 2 update over
LoRa. The T096 accepted local `ota installhash` approval and returned
`B8`, body hash `96A384147D33CBF4` and CRC32 `7DD7FA97`. No new key
was required.

With the SD06 receiver on T096, `ota resident pack on` compressed S140
on the device and reported `preapp=49152 lowram=20480`. GAT562 then sent
a 324-byte, single-block unsigned codec 3 package over LoRa. After
`ota installhash`, the T096 reported `B8`, target body hash
`DEED33CB30ADFBDA` and `resident=s140 loan=off` without a separate
restore command. USB diagnostics confirmed 672,444 bytes with CRC32
`67AB0CCB` and FWID `0x00B6`. After restoring Companion, another Secure
Bluetooth DFU transfer passed with the original 581,476-byte image, CRC32
`E7216DF1` and all 40 channels intact. This small patch exercises
automatic restoration. It does not need the extra capacity.

The T096 radio test used receiver body `6E31D9FC1F8DDF60` before the
[RS232 shutdown fix](https://github.com/mikecarper/MeshCore/commit/e29f9496c32c551edc6370fdd5f2b05c38362148).
The final T096 receiver body is `1DB26671C0C74B55`. All five SD06 profiles
that include the bridge rebuilt successfully with 16 more bytes of flash
and unchanged RAM margins. Host tests covered repeated bridge shutdown,
another owner reopening the port and the board closing it first. The
radio test did not exercise RS232 or run on the rebuilt T096 receiver.

The local candidate replaced an earlier 2.4.25 bench image on six more
units. WisMesh Tag, MeshTower V2, MeshPocket and Pro Micro booted their
original application directly. MeshTracker X1 and GAT562 were still in
DFU at the ten-second check, so the test harness reinstalled their
saved application ZIPs. All six matched the original
application CRC after these checks. Pro Micro ran a USB test application.
The initial run did not capture the staging pages or check application
validity before reinstalling. A [USB replay](#usb-staging-on-meshtracker-x1-and-gat562)
reproduced both returns and captured the DFU state before recovery.

WisMesh Tag, MeshTower V2 and MeshPocket on S140 6.1.1 and MeshTracker X1
on 7.3.0 ran the matching SD06 repeater. Each compressed S140 locally,
reported `preapp=49152 lowram=20480`, and returned to
`resident=s140 loan=off` after `ota resident pack off`. USB diagnostics
confirmed the matching FWID after the original applications were restored.

**GAT562 watchdog reset fixed.** The original reduced-sensor receiver
(`3235146B7F118C37`) and a full-sensor build (`B036E8425E1B111B`) lost
USB communication before packing. Two instrumented boots stalled in the
sensor loop 6.44 seconds after startup. The watchdog reset the board.
The shared sensor manager had closed the GPS UART before the board driver
tried to close it again. Removing the second close passed the host test,
including a negative control that reinstated it.

Both corrected receivers (`1FFF6BBE1110FCCA` and `A2BEA6CE6714C4FD`)
stayed responsive through the previous reset interval. The reduced-sensor
receiver passed local S140 compression and restoration. It reported
`preapp=49152 lowram=20480` while packed and `resident=s140 loan=off`
afterwards. The original repeater returned with CRC32 `DD05813E`, S140
FWID `0x00B6`, identity and settings intact.

**Companion data loss during a role change.** On MeshPocket the one
contact and all 40 channel records matched immediately after the loader
upgrade and before changing applications. After the SD06 pack test and
reinstalling Companion, the contact and two custom channels were missing.
The entire internal ExtraFS range overlaps the 6.1.1 compressed-stack
reserve. The contact and both channels were restored from the pre-test
export. All records matched byte for byte after a further restart.
Do not promise data preservation across this role change.

The host store test uses simulated flash and the real staged-file layout.
It does not exercise radio transport, live signer enrollment or physical
NVMC writes. The startup tests cover loader startup, separate from the
host loader state-machine and receiver checks.

### USB staging on MeshTracker X1 and GAT562

With the original applications back on both boards after the SD06 tests,
we repeated the Legacy USB bootloader-only update between `09809e5` and
`5cb6ba8` in both directions. Both boards started with a valid application.
After each transfer the new loader reported USB transport, `DFU_SAVED`,
entry bit `0x40` (invalid application) and zero recorded size and CRC.
Both stayed in DFU through a second check after 20 seconds. The installed
loader had fallen back to single-bank staging in application flash.

The GAT562 application ended at `0xCA8D4`, overlapping the default slot
at `0xCA000` by 2,260 bytes. The X1 application fit below the slot, but
all ten pages contained data and the slot did not match the installed
loader. Neither board had ten consecutive blank alternate pages. On both,
the entire upper compressed copy matched the pinned S140 file after
restoration. Those measurements describe the replay. The exact contents
of the original run's staging pages are unknown.

The corrected loader can borrow `0xE2000..0xEC000` (end exclusive) from
that duplicate after validating the application, its recorded bounds,
the live S140 and the full compressed copy. An active loan or incomplete
copy does not qualify. The loader already on the device chooses the slot.
Installing the fix through an older loader still required reinstalling
the saved application on both boards. Keep an application backup for
older loaders and for layouts with no usable slot.

Once the fix was installed, both boards passed consecutive CMake-to-Make
and Make-to-CMake USB bootloader updates. Both applications were running
at ten seconds each time. Diagnostics showed `DFU_LOADER_INSTALLED` and
the original CRC32 values, `243D2614` on X1 and `DD05813E` on GAT562.
Identities, settings and the X1's 40 channel records matched. These
updates kept the same applications throughout. Switching application
roles still carries the ExtraFS risk described above.

### Repeating the artifact comparison

To repeat the artifact comparison, pass directories with one subdirectory
per board and the two archived mOTA bundles to the matrix test. Run the
receiver check from the matching MeshCore checkout with the archive and PlatformIO
dependencies installed.

```sh
python3 test/sd06_matrix_test.py --cmake "$CMAKE_ROOT" --make "$MAKE_ROOT" \
  --previous "$ARCHIVE_23" --previous "$ARCHIVE_24"
python3 test/sd06_removal_test.py --cmake "$CMAKE_ROOT" --meshcore ../MeshCore
python3 test/upkr_delta_test.py
export OTAFIX_ROOT="$PWD"
cd ../MeshCore
python3 test/test_sd06.py
python3 test/test_sd06_receivers.py
python3 tools/mota/build_sd06_receivers.py --output "$RECEIVER_ROOT"
OTAFIX_SD06_BUILDS="$CMAKE_ROOT" python3 test/test_ota_store_flash_nrf52_hybrid.py -k sd06
```

## Earlier candidate build and host tests

Source revision `37aef4f` includes the single-page fix from `b35eff4`.
The [development CI run](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52393992376)
used a test version. The local CMake builds used Arm GNU 15.3.Rel1 and
test version `0x02041901`. No test override images were flashed.

| Standard board | Executable flash free | Startup tests passed | Inapplicable |
| --- | ---: | ---: | ---: |
| Heltec T096 | 2,446 bytes | 8 | 2 |
| Heltec T114 | 2,703 bytes | 8 | 2 |
| RAK3401 Auto | 400 bytes | 9 | 1 |

- The release tools and updater passed 107 tests. Both tracker slot
  executables and five slot catalog tests passed.
- The dual-service, Legacy client and Secure DFU suites passed 137 tests.
  The connection policy and advertising layout checks passed.
- The host simulations exercised signed and unsigned Upkr packages,
  intact and compressed S140, and 85 compression and 124 restoration
  interruption points. The checks compared the resulting application
  and S140 with their expected images.
- The MeshCore LoRa tools at `d2322ef28` passed 70 checks and motatool
  at `e917cad` passed 21. With local updates to MeshCore's hybrid storage,
  RAK SD and packed reply tests, another 200 checks passed. One skipped
  because the optional RAK4631 build was absent.
- With the 2.4.25 fixture fixes and withdrawn-version tests applied locally,
  the meshfirmware web suite passed 2,106 tests. One optional test
  skipped because its public erase reference was absent. A fresh Vite
  build passed 21 targeted Chromium tests with simulated devices. The
  command-line updater passed 32 radio and UF2 tests.
- The manual signed-template workflow expects the clean tag
  `v0.11.0-OTAFIX2.4.25` and version `0x020419FF`. The workflow test
  validates those settings. Signed-only hardware qualification is separate.

## Standard application compatibility

This earlier Mercerwood comparison used a single Heltec T096 with S140 6.1.1
(FWID `0x00B6`). The baseline loader came from the checksum-verified
[2.4.22 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.22).
Only its 40 KiB bootloader payload was installed to preserve S140.
The candidate in this section predates the expanded SD06 build.

| Bootloader | Version | SHA-256 of the 40 KiB image |
| --- | --- | --- |
| Stable | `0x020416FF` | `9ecf295300878d5df903130e6a3fb37e76b440b30d6c1e633d70c9c0bfbda116` |
| Candidate | `0x020419FF` | `e975ef80c806e44c965187fae5c696d557c4f7daac090d26bacecc857b045707` |

Bluetooth and USB tests reinstall the same unsigned MeshCore Companion
v1.19.0 application, 581,476 bytes with CRC32 `E7216DF1`. A pass requires
the correct protocol, a successful transfer, the application responding
after reboot and matching image length and CRC. The UF2 transfer padded
the final 256-byte block to 581,632 bytes with CRC32 `B8F955EC`.

Both runs use the repository's Legacy and Secure BLE clients,
adafruit-nrfutil 0.5.3.post16 and the mounted-drive test. The table
below identifies the input files so a repeat can use the same bytes.

| Application file | SHA-256 |
| --- | --- |
| Legacy ZIP for Bluetooth and USB | `8a19278f3a936518469fcb3c80460fec34ed4899c9d5eda7d9954a7d866b299d` |
| Secure ZIP | `70961759405c427059955b2436441e81b7323755bae3c3ce630f228da56a832c` |
| Application UF2 | `0e379cefc43d67f8c0051554b7ca2eafc4c106cbf94ea2d4ffd376f9026fea34` |
| LoRa delta | `6d080042a0760367049d883a1f9fb1f726793f94ef4ef0862ed8801382fa48f4` |

| Application update | 2.4.22 | 2.4.25 |
| --- | --- | --- |
| Manual USER + RESET, Legacy Bluetooth ZIP | Passed | Passed |
| Secure Bluetooth ZIP via `start ota secure` | Passed | Passed |
| USB serial Legacy ZIP | Passed | Passed |
| Mounted USB application UF2 | Passed | Passed |
| MeshCore LoRa, ordinary unsigned delta | Passed | Passed |

Manual entry advertised Legacy alone on both loaders. Both accepted
the same unsigned files without a mode switch, conversion or new key.
On the Pi Zero 2 W, Legacy DATA averaged 5.85 kB/s on 2.4.22 and
6.33 kB/s on 2.4.25. The adaptive receipt windows differed, so these
single runs do not establish a performance change. The USB serial tool
reported 59.6 and 59.5 seconds respectively. The mounted UF2 tests took
34.7 and 36.0 seconds including application return.

### Separate Bluetooth timing experiment

The T096 display reports decimal kB/s. With 244-byte writes and a
four-packet receipt window on 2.4.25, the Pi initially sent about
5.8 kB/s at the default 15 ms interval. During the same transfer,
host requests for 11.25 ms and 20 ms reduced throughput to about
2.0 and 1.2 kB/s respectively. Changing back to 15 ms and adjusting
the event length did not give a sustained improvement. The client
timed out waiting for the receipt at 300,608 bytes. These changes
applied only to that connection. The standard client and bootloader
settings remain unchanged.

USB serial DFU restored the original Companion application. Its CRC,
settings and channel records matched. The Pi kernel logged controller
command timeouts, and discovery failed before the next transfer. Power
cycling the Bluetooth adapter through BlueZ did not recover it. Rebinding
the Pi's Bluetooth UART driver for that adapter restored discovery.
On a fresh connection using the default settings, `start ota legacy`
and the original ZIP completed successfully. The DATA phase took
93.637 seconds (6.21 kB/s). USB diagnostics again reported 581,476 bytes
and CRC32 `E7216DF1`.

### LoRa receiver and approval

The SD06-specific receiver reported an incompatible resident layout on
2.4.22 and rejected the manifest before downloading any blocks. The test
session was cancelled. The original Companion did not expose the local
LoRa installation commands.

The comparison uses a GAT562 source and the same ordinary T096 repeater
on both loaders. This is a bench build of MeshCore v1.19.0 at `d2322ef28`,
environment `Heltec_t096_repeater_lora_ota_no_external_sensors`. The
default build missed the runtime RAM requirement by 4,381 bytes. The
test build used 16 clients and 32 flood filter slots and passed the RAM
check with 10,395 bytes to spare.

The unsigned codec 2 delta is 2,733 bytes. It adds a 32-byte test marker
before the layout record and updates the EndF version and hash. The
starting body hash is `C68E2A147557334A`. The expected result is
`96A384147D33CBF4`, 663,872 bytes with CRC32 `7DD7FA97`. The operator
uses the local USB console to request the package over LoRa and approve
it with `ota installhash` and the full normalized container SHA-256.

The first candidate run reused the staged package. After `ota cancel`
confirmed the receive slot was clear, the repeat matched the baseline.
Both fresh runs took seven seconds to download two data blocks over LoRa
at 911.5 MHz, 500 kHz bandwidth, SF7 and CR5. The source counted 137
compressed payload bytes in each run. Both receivers returned `B8`,
reported the target body hash and matched the expected size and CRC
through USB diagnostics.

## Previously installed 2.4.23 and 2.4.24

The T096 booted the original Companion application on each archived
loader. For each starting version, USB serial DFU installed the same
40 KiB 2.4.25 bootloader-only ZIP payload directly.

| Installed loader | Version after upgrade | Companion after restart | Application reinstall |
| --- | --- | --- | --- |
| 2.4.23 (`0x020417FF`) | `0x020419FF` | 581,476 bytes, CRC32 `E7216DF1` | None |
| 2.4.24 (`0x020418FF`) | `0x020419FF` | 581,476 bytes, CRC32 `E7216DF1` | None |

Both upgrades preserved the S140 firmware ID `0x00B6`, hardware ID,
application identity, radio settings and all 40 channel records. The
contact list was empty throughout. This direct hardware test covers
the T096 only. The five application update comparisons above used
2.4.22 and 2.4.25.

The same 12 Bluetooth and USB host suites passed against the sources for
2.4.23 (`4a48102`), 2.4.24 (`699d5a9`) and the candidate (`37aef4f`).
They cover advertising and connection policy, Legacy and Secure BLE,
serial DFU erase and exit, UF2 writes, eject, application handoff and
USB storage commands.

The catalog checks used the archived manifests and bootloader bundles.
The web flasher and command-line updater selected the correct 2.4.25
profile for all 46 archived board and version combinations against a
test catalog. The CLI validated both archived T096 ZIPs. T096
and RAK3401 Auto selected the stack-preserving `-bl.zip`. Web tests
cover T096 version strings, USB reporting and the download initiated by
clicking the update button. Neither withdrawn version receives a downgrade
offer when the catalog lists 2.4.22 as stable. A T114 check confirms that
matching USB and INFO_UF2 reports do not trigger a reinstall.

Offline tests replayed an ordinary application delta using the expanded
staging area of each release. Both reconstructed the expected 696 KiB
image. The internal bootloader staging tests for 2.4.22, 2.4.23 and
2.4.24 also accepted the T096 candidate in a format 3 package signed
with a disposable test key. These simulations checked the image passed
to the MBR and rejected incorrect identities, layouts and corrupt data.

## Separate one-page regression

In the earlier [single-page fix](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/commit/b35eff4)
retest, the original unsigned Upkr packages on RAK3401 Auto and T096
installed with S140 compressed. Both boards returned `B8`, matched the
expected application CRC and restored S140. This exercises a capability
introduced after 2.4.22.

## Release work remaining

- Bench-test the PCA10056 receiver with the Semtech SX1262MB2DAS shield.
  Complete physical tests for the other untested boards.
- With independent wired recovery, check interrupted recovery, explicit
  removal, direct boot with BLE disabled, a large application delta and
  reinstall over LoRa. Verify BLE DFU returns and check the stack hash.
  Test unavailable files, wrong-board files and untrusted signatures.
- Repeat manual T096 USER + RESET entry on the expanded candidate.
  Check stored data and recovery for the supported role transitions.
  Test the documented Companion backup and restore procedure on every
  supported transition.
- Check CI on the updated branches and repeat the T096 test on the final
  receiver, including RS232 shutdown and restart.
- Build from the clean tag `v0.11.0-OTAFIX2.4.25`. The manual
  [Build workflow](../.github/workflows/githubci.yml) with
  `release_build` enabled produces production artifacts, the signed
  bootloader mOTA bundle and recovery files without publishing.
- Verify the release images against the tested versions and check
  package hashes, signatures, board identities and all 23
  bootloader-only ZIPs. Check the published manifest and update offers
  before marking the release Latest.
- Qualify the optional signed-only edition separately with its configured
  key. The standard unsigned application tests do not cover that edition.
