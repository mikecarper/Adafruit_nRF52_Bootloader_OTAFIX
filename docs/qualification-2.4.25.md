# OTAFIX 2.4.25 qualification

See the [upgrade notes](release-2.4.25.md) and the
[standard compatibility checklist](../README.md#standard-release-compatibility).

## Production release

The [standard release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.25) uses the same
[motatool revision](https://github.com/mikecarper/motatool/commit/52cb756d42dd62627e86f5ec37328915f3ca6f9d)
as the MeshCore LoRa updater. The [production build](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52619735631)
covered 23 standard profiles and 28 recovery profiles. Verification covered
the bootloader-only ZIPs, package signatures, board identities and update
offers from 2.4.22, 2.4.23 and 2.4.24. All 23 production bootloader images
matched local builds of the release tag byte for byte. Compared with
the earlier bench builds, only the USB drive creation and update times
differed in the unpacked image. Hardware coverage varies by board.

## Expanded S140 candidate

The initial December 29, 2026 UTC run covered OTAFIX
`5cb6ba8`, the receiver code in [MeshCore `06081dbfe`](https://github.com/mikecarper/MeshCore/commit/06081dbfea190f03637bfc1bdd223704e68ae9c3)
and motatool
`94da395` for application updates. Arm GNU 15.3.Rel1 built the loaders
from an isolated checkout with a local version tag and no push remote.
The version is `0x020419FF`. This exercise did not create a public tag or
production signatures. [OTAFIX CI](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52440991502)
and [MeshCore CI](https://github.com/mikecarper/MeshCore/actions/runs/52456557982)
passed on the earlier revisions.

The follow-up used the USB staging fix committed as OTAFIX `d822ba2` and
the new PCA10056 profile committed as MeshCore `aacd1c225`. It rebuilt both sets of
loaders, repeated startup, package, removal and reinstall simulations,
and checked all 22 existing receiver builds plus the new DK build.
The [X1 and GAT562 USB tests](#usb-staging-on-meshtracker-x1-and-gat562)
and the [automated retest](#automated-retest-with-the-usb-staging-fix)
used the corrected loader. The earlier bench results remain below for comparison.
The local build used a private qualification tag on `9d545c0`. The
tracked files that differ from `d822ba2` are documentation and tests.
The [OTAFIX build](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52478001902)
and [MeshCore tests](https://github.com/mikecarper/MeshCore/actions/runs/52477996793)
passed on these follow-up revisions.

### LoRa application storage

The revised MeshCore builder selects external storage when available.
All 23 receiver packages passed the identity, storage layout, RAM,
application size and HEX/ZIP checks. The matrix test matched each
receiver to both its CMake and Make loader and checked storage and
codec compatibility against the 2.4.23 and 2.4.24 bundles. This run
used local changes on MeshCore `aacd1c225` and OTAFIX `d822ba2`.

| Default receiver | Boards | Result |
| --- | --- | --- |
| QSPI LittleFS | T1000-E, MeshTracker X1 | Both images contained the board-specific loader marker and `/.meshcore-update.mota`. Neither contained the SD06 pack or removal markers. |
| Raw QSPI | T-Echo, T-Echo Lite, PCA10056, SenseCAP Solar P1, ThinkNode M1 and M6, Wio Tracker L1, XIAO nRF52840 BLE | All eight passed. The DK application uses target `0x35C05372`, 604,148 bytes and the onboard MX25R6435F. Its shield and flash still need a bench test. |
| Automatic | RAK3401 Auto, RAK4631 Auto, MeshTower V2 SD | All three passed. The two unified RAK profiles use the Full sensor size settings from MeshCore's release script. Bare PlatformIO settings exceeded the RAM budget on both. |
| Internal SD06 | The ten remaining boards | The generated profiles were unchanged. Rechecking the ten previous application packages passed. |

The package checker rejected all 13 earlier internal images for the
external and automatic profiles. It also rejected both tracker loaders
with the file reader marker removed. The 133 MeshCore regression tests
and host loader tests for the tracker files, QSPI, RAK Auto and MeshTower
passed. RAK4631 Auto had the smallest application margin at 12,484 bytes.

The three internal test profiles for boards with optional media also
matched their earlier builds. Use these only for explicit tests without
the add-on storage. The earlier all-SD06 runs below tested loader
recovery and capacity.

### LoRa storage bench tests

The December 29 UTC follow-up used the receiver selection in MeshCore
`f9cd299cb`. [MeshCore CI](https://github.com/mikecarper/MeshCore/actions/runs/52583894017)
and [OTAFIX CI](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/actions/runs/52583900299)
passed. OTAFIX `81ff866` adds package checks and documentation to
`d822ba2`. The tests below used the corrected 2.4.25 loader and left
S140 in place.

GAT562 served unsigned application packages over LoRa. The one-block
Upkr delta (codec 3) adds a 32-byte test marker to the exact base.
The full package (codec 0) returns to the original receiver build.
Each install used local hash approval with zero enrolled keys. After
startup we checked the body hash, then read the application size and
CRC from the USB loader and checked startup again. These tests used
USB for setup and verification and did not require SWD.

| Receiver | Detected storage | Delta CRC32 | Full CRC32 |
| --- | --- | --- | --- |
| T1000-E | 1 MiB QSPI LittleFS | `cb0a70c2` | `3a7ee3f3` (298 blocks) |
| MeshTracker X1 | 1 MiB QSPI LittleFS | `b2745923` | `e85b279a` (316 blocks) |
| RAK3401 Auto | No external NOR detected, 200 KiB internal capacity | `4620716e` | The 675,560-byte image exceeds internal capacity |
| RAK4631 Auto | W25Q16 header, JEDEC `EF4015`, 2 MiB QSPI | `b913bbad` (15-block retest) | Cancelled at 1/342 blocks |
| MeshTower V2 SD | SD primary, 958.9 MiB free | `a81c975c` | `a1be29dc` (326 blocks) |

The T1000-E stopped progressing at 2/298 blocks with SF5. We cancelled
that download, verified the empty receive slot and retried at SF7. All
298 blocks arrived and the 609,108-byte application passed readback. A
separate diagnostic reader matched the file digest and verified the
609,928-byte saved image. Removing the test file and saved image
returned storage to its original empty state. Companion retained its
identity and all 40 channel slots across the role changes and reboot.

The X1 received the full 646,800-byte application at SF7. With the
test file present, all eight files matched the pre-transfer digest.
After removing the test file, the original seven files (1,250,117
bytes, including both saved firmware images) matched their baseline.

The Batocera RAK4631 first identified the W25Q16 on 2.4.19. A USB
bootloader-only upgrade to 2.4.25 preserved the original repeater
(702,624 bytes, CRC32 `eafc4c75`) and S140 6.1.1. The 700,220-byte
Auto receiver selected QSPI. Its first LoRa delta reached the expected
body hash and USB CRC `2ce51e5d`. We entered USB diagnostics early
in the trial. The next boot restored the original receiver hash
`5da3f2b03c2d260e` and reported `AC`. A matching CRC alone cannot
establish a persistent install.

For the retest, GAT562 served the 30,408-byte Upkr delta to MeshCore
`b466a671d` at 924.1 MHz, 125 kHz, SF9 and CR5. All 15 blocks arrived
in 282 seconds. The RAK4631 reported QSPI and `B8`. We waited for 30
seconds of application uptime before resetting for diagnostics. USB
reported 700,268 bytes and CRC32 `b913bbad`. The updated receiver hash
`bec9aac67e2f861b` matched again after reboot.

On the same pair at 500 kHz, the RAK4631 did not see the full package
at SF7, SF8 or SF9. At 125 kHz and SF9 it listed `8b0efa0a` for the
correct application target and began receiving into QSPI. We cancelled
at 1/342 blocks. The receiver reported an empty download slot and the
same running hash. The full install passed in simulation only.

On MeshTower, `get power.emergency` explained the initial zero-packet
result. At about 2.95 V and 0% charge, automatic emergency mode had
put the radio to sleep. After upgrading the earlier `5cb6ba8` loader,
we used a timed USB `set power.awake` request for each transfer.
Emergency protection remained enabled. At 919.5 MHz, 500 kHz, SF7,
CR5 and a 96-symbol preamble, the radio received both packages.
The full 665,684-byte image took about 12 minutes. Both installs
passed USB readback and a second boot with SD selected.

The nRF52 receiver needs five seconds of healthy mesh loops to confirm
an OTA trial. Emergency sleep could skip the confirmation call. The
[MeshCore fix](https://github.com/mikecarper/MeshCore/commit/b466a671d)
keeps the loop running while a trial is pending. The watchdog and
battery cutoff still apply. MeshTower received this build as a
seven-block Upkr delta. With no further wake request after install,
the radio returned to sleep at 0% charge. USB reported 665,716 bytes
and CRC32 `24145463`. The application hash `89735dd71d431eda` matched
again after reboot. Restoring Companion returned the original 492,704
bytes (CRC32 `465234af`), identity and all 40 channel slots.

We rebuilt all 23 receivers at MeshCore `b466a671d` and checked them
against the 46 Make and CMake images and both prior release bundles
(2.4.23 and 2.4.24). The smallest remaining flash margin was 12,436
bytes on RAK4631 Auto. The lowest estimated RAM margin was 1,420
bytes on T114. [motatool `2798b03`](https://github.com/mikecarper/motatool/commit/2798b03)
reported the expected environment for all 23 application target IDs.

The 2.4.25 host simulator applied the marker delta and full image on
both RAK Auto profiles with QSPI and on MeshTower with SD. All six runs
produced the expected application bytes.
The simulator also applied the RAK4631 and MeshTower deltas to
`b466a671d` and the full packages back to `f9cd299cb` byte for byte.
The RAK3401 still needs a test with external NOR installed.

### Companion restore retest

On MeshPocket, the Linux and Chromium exports each contained two
contacts and 40 channel slots. The test added a temporary contact
and channel, backed them up, removed just those entries and restored
them. Chromium used the binary Companion interface over a forwarded
USB serial connection. The selective import merged the channel into
the first free slot. Linux restored the saved slot.

Both clients at meshfirmware `8309d97` reported success even though
the contact's four-byte `lastmod` changed on readback and after reboot.
The browser sent 144 bytes and the Linux library ended its command
after the GPS coordinates. The fixes in
[meshfirmware `4c38451`](https://github.com/mikecarper/meshfirmware/commit/4c38451)
send and verify all 148 bytes. Both clients retained the complete
contact and channel contents after reboot. We removed the test entries
and restarted. The original contact and all 40 slots matched the
initial binary capture. Chromium also restored the Linux archive.
The Linux client restored a timestamp-only change from the Chromium
archive and the record matched after reboot. This test
did not replace the identity or restore messages.

All seven devices finished the initial run with their original
applications, identities and radio settings. The four Companion
devices also matched their pre-test contacts and channels.

### Builds and simulations

| Check | Result |
| --- | --- |
| Standard builds | 23/23 CMake and 23/23 Make. T-Echo Lite had the least executable flash free, 76 and 71 bytes respectively. |
| Startup emulation | 180 passed across the 23 CMake binaries, 50 inapplicable. |
| Loader records | All 46 binaries matched their board, S140 version, recovery hashes, layout and SD06 capabilities. Storage and codec support were preserved against the archived 2.4.23 and 2.4.24 bundles. All 23 Make bootloader-only ZIPs contained the expected 40 KiB image. |
| Bootloader mOTA | The release workflow's motatool `65032857` produced 46 verified test packages using an ephemeral key. The 2.4.22, 2.4.23 and 2.4.24 staging simulations accepted both T096 images, checked the exact MBR source and rejected mismatched images. |
| Earlier internal SD06 test firmware | 23/23 PlatformIO builds passed RAM, compiled BLE handoff, EndF identity, page count, pack and removal markers, layout and size checks. Application HEX and DFU ZIP bytes matched on all 23. The PCA10056 DK build assumes the Semtech SX1262MB2DAS shield. Its 614,344-byte application leaves 98,360 flash bytes and an estimated 14,884 RAM bytes free. Radio operation on that hardware remains untested. |
| Local pack and restore | Simulated cuts at 85 compression and 124 restoration points on 6.1.1, and 88 and 128 on 7.3.0. The separate receiver encoder reproduced the pinned 6.1.1 stream. |
| Full removal | The host loader refused unmarked receivers. For every one of the 23 board identities, signed and unsigned codec 3 deltas of approximately 343 KiB applied without S140 and the simulated receiver restarted directly. These 46 tests use synthetic applications at each layout's size limit. |
| Reinstall | The host store exercised real signed and unsigned return files for all 23 CMake loaders. It checked board binding, rejected mismatched targets, retried an interrupted prefix write and restored the pinned Nordic bytes. |
| Application tools | 73 motatool tests and 55 MeshCore packaging tests passed. The LoRa CLI ran 330 tests with two skips. The CLI repair pin and install guides used `94da395` for that run. It verified all 23 CMake bootloader packages but could not build either RAK Auto package. The [production build](#production-release) now uses one motatool revision for both tasks. |

The T096 and T1 SD06 receivers retain 32 clients and 32 forwarding rules
using a 16-color indexed framebuffer. Their RAM margins were 2,475 and
3,619 bytes respectively. T114 had the smallest RAM margin at 1,420 bytes.
In that internal test set, Wio Tracker L1 had the smallest application
flash margin at 28,816 bytes.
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

**Why it happens.** MeshPocket's Companion allocates 25 flash pages
(`0xD4000..0xECFFF`, 100 KiB) to ExtraFS. [Local S140 compression](../src/ota_s140_pack.inc)
erases those same pages before writing 101,976 bytes of aligned compressed
data. The number of saved contacts makes no difference to that erase.
The 641,476-byte SD06 repeater ends at `0xC29C4` (exclusive), leaving
17 whole pages (68 KiB) before ExtraFS. Moving the entire 25-page copy
into that gap would require eight more pages (32 KiB). The primary
filesystem starts at `0xED000`, outside the packed reserve.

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

### Automated retest with the USB staging fix

On December 29 UTC the bench used the same CMake loader images as the
follow-up build checks. All Bluetooth entry in this run was requested
by software. Only the RAK3401 had independent SWD recovery. The two
sealed 7.3.0 boards remained closed. The X1 used USB only.

**RAK3401 Auto, S140 6.1.1.** Installing the corrected loader through
the previous loader required reinstalling the original repeater. The
application CRC32 `34AE4390`, identity and radio settings matched.
SWD readback of the new loader matched the candidate. After loading the
SD06 receiver (body `7104BFCF88116C06`), explicit removal erased all
37 stack pages. SWD confirmed every byte was `FF`. The repeater booted
again after reset with `resident=absent`, 151,552 bytes of pre-application
flash and 20,480 bytes of low RAM. Its estimate rose from 220 to 388 KiB.
`pack off` directed the operator to the separate restore command.

GAT562 served a 340,265-byte unsigned codec 3 test delta over LoRa.
The fixture uses literal segments to exceed local compression capacity.
After all 166 blocks arrived, local `ota installhash` approval produced
`B8` and the receiver restarted without S140. The 670,436 bytes read
through SWD matched the expected image, body `9DEE10278BA061FE` and
CRC32 `02EC867D`.

**Return failures on the RAK3401.** With the source offline, the request
timed out waiting for the manifest. After cancellation the receiver
accepted another request. The GAT562 then offered two files separately
under the same S140 MID `0A058357`. One was the T096 return file and the
other a RAK3401 file signed with an unenrolled test key. Both produced
`failed (invalid manifest)` before any payload blocks were accepted.
The receiver remained on `9DEE10278BA061FE` with the stack absent.

After repeated block retries, we stopped the correct unsigned source at
13 of 148 blocks and reset the RAK3401. It booted the same updated
receiver without S140 and accepted another restore request.

**Interrupted flash write.** On the next transfer the RAK3401 reached
the final 13-page write of the verified stack. An SWD probe confirmed
S140 data at `0xD000` while the stack vectors at `0x1000` were still
absent. A controlled reset at that point booted the same updated
receiver with `resident=absent`. Power remained connected.

**Unsigned reinstall.** The GAT562 served the same 148-block RAK3401
archive over LoRa again. The receiver reported `resident=s140 loan=off`
with no enrolled keys. The MBR, S140, UICR and corrected bootloader
matched the saved bytes. The SHA-256 of the 37 S140 pages was
`2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695`.
The updated receiver passed another reboot and CRC check. Legacy BLE
DFU then reinstalled the original unsigned repeater. USB diagnostics
confirmed FWID `0x00B6`, 643,872 application bytes and CRC32 `34AE4390`.
The original v1.19.0 repeater reports that LoRa OTA is disabled in
that build. The removal, delta and return tests used the paired SD06
receiver. The final check verified the saved repeater's own response.

**T096.** The existing unsigned Legacy and Secure Bluetooth ZIPs and
Legacy USB serial ZIP produced the original 581,476-byte application,
CRC32 `E7216DF1`. The mounted UF2 produced 581,632 bytes, CRC32
`B8F955EC`. On SD06 receiver `1DB26671C0C74B55`, UART 2 reported
RS232 running, stopped, stopped a second time, running again and finally
stopped. The saved setting and live state matched on every check. This
exercised the bridge lifecycle without a physical serial peer.

With S140 compressed locally, a one-block, 323-byte unsigned codec 3
delta arrived over LoRa from the GAT562. After local `ota installhash`
approval the T096 reported `B8`, body `237D57A8A1D602AF` and
`resident=s140 loan=off`. USB diagnostics confirmed FWID `0x00B6`,
672,460 application bytes and CRC32 `8BE8FE12`.
An unsigned 2,730-byte codec 2 delta in two blocks returned the radio to
the exact 672,428-byte SD06 receiver, CRC32 `711A6243` and body
`1DB26671C0C74B55`.
The first `ota self` query after the diagnostic reset returned
`Unknown command`. Two subsequent queries matched the expected body,
with S140 active and RS232 off. Reinstalling Companion returned the
original CRC, identity, radio settings and all 40 channel slots after
reboot. The contact list was empty before and after the test.

**Companion records.** Before switching roles, the Linux meshfirmware
backup tool (`8309d97`) exported the T096, WisMesh Tag, MeshPocket and
MeshTracker X1 records. All four JSON archives verified against their
node keys. The tool reports partial backups because the API excludes
messages and some settings. These are unsuitable for a full wipe.
Independent binary exports captured every contact and 40 channel slots
per board. Identity replacement stayed disabled.

The Tag and X1 each had zero contacts and retained all channel slots
after local compression, restoration, Companion reinstallation and
restart. On MeshPocket the one contact and channels 2 and 3 disappeared
again. The Linux restore tool recovered the channels and contact. After
reboot, only the contact's `lastmod` differed. The client omitted that
field when adding the contact. Rewriting the full saved binary contact
record restored the original timestamp. A second reboot confirmed exact
contact and channel bytes. The browser import UI was not exercised.

At handoff, all six radios in this run used the corrected candidate with their
original applications, identities and radio settings. Both repeaters
had temporary tuning off. A final read of all four Companion radios
matched every saved contact and channel byte.

**Interruption simulations.** Temporary host fixtures used the actual 23
receiver images to test 880 interrupted removal writes and 857 return
page boundaries. The loader enabled BLE only with a complete verified
stack. In the receiver store, interrupting each of the 13 prefix writes
after 0, 4, 2,048 or 4,092 bytes and retrying passed for both unsigned
and signed archives on all 23 boards (2,392 cases). These cases include
both the X1 and T1000-E. With the actual X1 and T1000-E receiver images,
the host loader also applied unsigned codec 3 fixtures of 351,568 and
351,903 bytes respectively and verified direct restart without S140.

### T1000-E, S140 7.3.0 over USB and LoRa

**Storage used in the test.** The loader included both `MCT1OTA1`
and `MOTASD06`. In the earlier application update test, the ordinary
LoRa receiver reported `QSPI LittleFS` and `QSPI store:1024K`. Its
application updates used [external flash](meshtracker-x1-qualification.md).
The SD06 receiver tested here used internal flash and RAM. MeshCore's
[staging selection](https://github.com/mikecarper/MeshCore/blob/aacd1c225/src/helpers/ota/OtaFlashLayout_nrf52.h#L14-L24)
excludes the external tracker path when `MESH_GP37_STANDARD_PACK` is set.
The original Companion stored contacts and channels in internal ExtraFS.

The follow-up on December 29 UTC used the sealed T1000-E without SWD.
The corrected bootloader-only USB update preserved the original Companion,
CRC32 `96E611F8`, identity and 40 channel slots. The contact list was
empty. On SD06 receiver `D5AD48C2481F86A4`, local compression freed
49,152 bytes of flash and 20,480 bytes of RAM. Local restoration returned
`resident=s140 loan=off`. The GAT562 delivered a one-block test file
over LoRa. We cancelled it before installation.

Explicit removal reported `resident=absent`, 155,648 bytes of flash and
20,480 bytes of low RAM. The update estimate increased from 256 to
428 KiB. USB DFU reported FWID `0x0000` and the original SD06 receiver
CRC32 `F1557B89`. The first `ota resident` query after exiting diagnostics
returned `Unknown command`. A retry four seconds later confirmed the
receiver was running without S140.

The GAT562 sent a 351,903-byte unsigned codec 3 fixture in 172 blocks.
The receiver reported a 394-second download. After local
`ota installhash` approval the loader returned `B8`. The radio booted
body `5F3DD1FF2B0B053A` without S140. USB DFU confirmed FWID `0x0000`,
628,712 application bytes and CRC32 `A98E9471`. The same application
and stack state were present after another restart.

With no source, the request timed out waiting for the manifest. The
T1000-E rejected the X1 return file and a T1000-E file signed with an
unenrolled key before receiving any payload blocks. Both files contained
the same pinned Nordic bytes and had MID `9913D410`.

We stopped the correct unsigned source with 7 of 152 blocks received.
The first serial reboot request produced no observed USB disconnect.
Entering and exiting USB DFU confirmed a restart. The updated receiver
returned with the same application CRC, no active download and S140
still absent. This interrupted the transfer before the flash write.

The retry downloaded all 152 blocks of the unsigned T1000-E archive
over LoRa in 174 seconds. Its payload matched the pinned 7.3.0 SHA-256
`52102c1f530069395431dab626cf618310dd54ce579b8bf25aba1908526afd0b`.
The receiver and loader verified the return on device. USB diagnostics
reported FWID `0x0123` and the same application CRC32 `A98E9471`. The
receiver reported `resident=s140 loan=off` after another reboot. This
run did not independently read back the flash through SWD.

**Companion recovery.** Software-requested Legacy BLE DFU restored the
509,836-byte original Companion. USB diagnostics confirmed CRC32
`96E611F8` and FWID `0x0123`. Channel slot 1 had been populated after
the loader update and was empty when Companion returned. The 7.3.0
packed reserve (`0xD3000..0xECFFF`) includes all 25 pages of internal
ExtraFS. This run did not isolate which operation first erased the
channel. The Linux restore tool recovered it from the verified export.
After another reboot, all 40 channel slots matched byte for byte and
the contact list was still empty. The T1000-E and GAT562 finished with
their original applications, identities and radio settings.

### Repeating the artifact comparison

Use absolute paths for the loader build directories, the two archived
mOTA bundles and a fresh receiver output directory. Install the archive
and PlatformIO dependencies in the matching MeshCore checkout. Run the
following commands from the bootloader checkout.

```sh
export OTAFIX_ROOT="$PWD"
cd ../MeshCore
python3 test/test_sd06.py
python3 test/test_sd06_receivers.py
python3 tools/mota/build_sd06_receivers.py --output "$RECEIVER_ROOT"
OTAFIX_SD06_BUILDS="$CMAKE_ROOT" python3 test/test_ota_store_flash_nrf52_hybrid.py -k sd06
cd "$OTAFIX_ROOT"
python3 test/sd06_matrix_test.py --cmake "$CMAKE_ROOT" --make "$MAKE_ROOT" \
  --previous "$ARCHIVE_23" --previous "$ARCHIVE_24" \
  --meshcore ../MeshCore --receivers "$RECEIVER_ROOT"
python3 test/sd06_removal_test.py --cmake "$CMAKE_ROOT" --meshcore ../MeshCore
python3 test/upkr_delta_test.py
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

## Follow-up testing

- Complete the [LoRa storage tests](#lora-storage-bench-tests) with
  external NOR on a RAK3401 and a full image on the RAK4631.
  Bench-test the PCA10056 with the Semtech SX1262MB2DAS shield. Complete
  physical tests for the other untested boards.
- The [T1000-E test](#t1000-e-s140-730-over-usb-and-lora) interrupted a
  download. For 7.3.0 coverage of a reset during the final flash write
  and independent readback, use an unsealed board with wired recovery.
- Manual T096 USER + RESET entry was covered by earlier testing and was
  not repeated for the release build.
- Check [contact timestamps](#companion-restore-retest), populated
  contact lists and channels after reboot on the remaining supported
  Companion role transitions.
- Qualify the optional signed-only edition separately with its configured
  key. The standard unsigned application tests do not cover that edition.
