# OTAFIX 2.4.25 candidate qualification

See the [upgrade notes](release-2.4.25.md) and the
[standard compatibility checklist](../README.md#standard-release-compatibility).
These results cover local builds and test equipment. Production packaging,
signing and publication are separate.

## Expanded S140 candidate

**Release blocked pending requalification.** This section covers the
working tree based on OTAFIX `1ad2e8a`, MeshCore `a98369b0d`, motatool
`e917cad` and meshfirmware `6c1c312`. Earlier radio results below predate
this expansion. The test builds used Arm GNU 15.3.Rel1 and the packed
test version `0x02041901`. No expanded test image was flashed.

| Check | Result |
| --- | --- |
| Standard builds | 23/23 CMake and 23/23 Make. T-Echo Lite was tightest at 89 and 111 executable bytes free respectively. |
| Startup emulation | 180 passed across the 23 CMake binaries, 50 inapplicable. |
| Loader records | All 46 binaries matched the target, SoftDevice, layout, original and packed hashes, RAM and removal capability. Comparison with the archived 2.4.23 and 2.4.24 bundles found no loss of storage flags or codecs. |
| Receiver firmware | RAK3401 Auto, RAK4631 Auto, T-Echo Lite, Heltec T096, T114 and T1000-E built in PlatformIO with SD06 and passed their RAM checks. |
| Local pack and restore | Simulated cuts at 85 compression and 124 restoration points on 6.1.1, and 88 and 128 on 7.3.0. The separate receiver encoder produced the same pinned 6.1.1 stream. |
| Full removal | The host loader refused unmarked older receivers. RAK3401 Auto, T096 and T1000-E fixtures applied signed and unsigned codec 3 deltas of approximately 343 KiB without S140. The paired receiver restarted with BLE disabled. |
| Signed reinstall | Generated and verified return archives for all 23 targets using disposable keys. The host receiver store checked each compiled CMake loader, rejected unsigned and wrong-target manifests, staged the signed file and retried an interrupted prefix write. All 23 restored the exact stack bytes. |
| Tools | MeshCore LoRa CLI tests passed with 2 skips. All 55 browser test scripts passed. The meshfirmware web suite passed 2,107 tests with 1 skip. The Python updater passed 15 tests. |

The host store test uses simulated flash and the real staged-file layout.
It does not exercise radio transport, live signer enrollment or physical
NVMC writes. The startup tests cover loader startup, separate from the
host loader state-machine and receiver checks.

To repeat the artifact comparison, pass directories with one subdirectory
per board and the two archived mOTA bundles to the matrix test. Run the
receiver check from the matching MeshCore checkout with the signed archive
dependencies installed.

```sh
python3 test/sd06_matrix_test.py --cmake "$CMAKE_ROOT" --make "$MAKE_ROOT" \
  --previous "$ARCHIVE_23" --previous "$ARCHIVE_24"
python3 test/upkr_delta_test.py
export OTAFIX_ROOT="$PWD"
cd ../MeshCore
python3 test/test_sd06.py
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

The Mercerwood comparison uses a single Heltec T096 with S140 6.1.1
(FWID `0x00B6`). The baseline loader came from the checksum-verified
[2.4.22 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.22).
Only its 40 KiB bootloader payload was installed to preserve S140.
The candidate is the corrected local 2.4.25 bench build.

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

- Build and qualify matching internal SD06 receiver firmware for the
  remaining boards. Confirm hardware IDs, layouts and RAM budgets on each.
- Bench-test each standard profile with wired recovery available. Check
  local pack, a normal reboot, interrupted recovery, explicit removal,
  direct boot with BLE disabled, a large application delta and signed
  reinstall over LoRa. Verify BLE DFU returns and the stack hash matches.
  Test missing, wrong-board and untrusted return files before deployment.
- Repeat the direct 2.4.22, 2.4.23 and 2.4.24 upgrade checks and the
  application, settings, storage, USB and dual BLE regressions on the new
  images. The earlier T096 evidence below the expansion results covers
  the previous candidate only.
- Run CI with the changes to OTAFIX, MeshCore, motatool and meshfirmware.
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
