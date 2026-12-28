# Bootloader `.mota` apply - host simulation test

See the [2.4.23 qualification results](../docs/qualification-2.4.23.md) and the
[latest published release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

Validates the nRF52 in-place delta apply (`src/ota_delta.c` + the vendored `detools` decoder + `sha256`)
**on the host, without hardware**. It compiles the real `ota_delta_check_and_apply()` with the
`OTA_DELTA_HOST_TEST` shims, lays out a RAM "flash" exactly like the device (running image at `APP_BASE`,
a staged `.mota` bottom-aligned below its selected ceiling, `GPREGRET`/`GPREGRET2` set), runs the apply,
and checks the result against the expected new image. Every decision point (EndF scan, `.mota` scan, base
check, detools return code, post-hash) is printed, so a failing apply is debuggable here instead of via
flash-and-pray on a board.

## Run

`make check` also builds the image and Legacy DFU policy tests with and without
`RECOVERY_ALLOW_ALL_BOARDS=1`. They cover shared VID/PID with differing names,
different board IDs, CRC/vector rejection, unchanged SoftDevice/layout policy,
and strict remote identity checks while the manual recovery bridge is enabled.
Build helper/version tests verify separate recovery labels and release routing.

`shared_helpers_test.py` compiles the production shared CRC, SHA-256 and watchdog
helpers. It compares CRCs and chunked/unaligned hashes against Python's zlib and
hashlib, covers partial/out-of-range/wrapped manifest CRC masks and SHA padding
boundaries, and exercises every watchdog channel mask with a register stub.
The existing apply/readback suites separately check live flash versus staging.

`uf2_volume_test` compiles production `ghostfat.c` with T-Echo Lite's board
identity and host flash shims. The volume tests check that `CURRENT.UF2`
has a zero length and no starting cluster, both FAT copies agree, and raw
reads of every free sector return zero. Standard volumes also check the
contents of `INFO_UF2.TXT` and `INDEX.HTM`. Compact volumes check their
two empty markers. The signed profile exposes CDC, with a UF2 drive only
when explicitly enabled. `bootloader_mota_techo_lite_test` exercises the exact
T-Echo Lite identity through the bootloader-update failure-mode suite. These
are host tests, not a replacement for the physical USB gate below.

```bash
make check        # apply the committed vector (apply_sim) + the LTO-readback regression (readback_test)
make sanitize     # rebuild and run the complete host suite with ASan and UBSan
```

`make check` also runs `docker_build_test.py`. It checks the Dockerfile,
architecture-specific GCC 14.2 pins, and the actual installer shell with
download/extract/filesystem commands replaced by harmless test functions.
Checksum mismatch, download failure and unsupported architecture must stop
before extraction. It also guards the Node.js CF2 and Python signing/test
dependencies and a modern native compiler for sanitizer tests, which the
Dockerfile checks while building the image. These contracts are not a
substitute for building/running the Docker image on an
installed Docker engine; see the root README's Docker instructions to run
the complete host suite in a container.

## Physical USB drive-copy gate

`make check` models the MSC/UF2 state machine, but a host model cannot qualify
the Linux block layer, FAT mount, writeback, USB command timing, or physical
disconnect/re-enumeration path. A release candidate must therefore also copy a
real application UF2 through the mounted bootloader drive. Merely running
`uf2reset`, observing the volume, or installing the application by serial/BLE
DFU does not satisfy this gate.

Use `tools/uf2_drive_hil.py` on the hardware controller. First run it without
`--execute`; that validates the exact artifact and selected application USB
identity without changing the board. The runner claims that USB path for the
host user and rejects a concurrent HIL run on the same port. It requires the
bootloader block device to disappear, not just unmount, before verifying the
returning application. This does not replace the lab's radio reservations.
This RAK3401 example uses S140 6.1.1's
`0x26000` application base:

```bash
python3 tools/uf2_drive_hil.py \
  --board wiscore_rak3401_auto \
  --port /dev/serial/by-id/usb-EXACT_RAK3401_ID \
  --serial EXACT_NONRESERVED_RADIO_SERIAL \
  --application /path/to/RAK_3401_repeater.uf2 \
  --sha256 EXACT_64_CHARACTER_SHA256 \
  --family 0xADA52840 \
  --app-base 0x26000 \
  --expect-before-reply CURRENT_APPLICATION_VERSION_TEXT \
  --expect-reply EXPECTED_APPLICATION_VERSION_TEXT \
  --report /path/to/rak3401-uf2-drive.json
```

Repeat the same command with `--execute` only after the preflight identifies
the intended board and artifact. The physical runner then:

1. Records the application's USB serial, VID/PID, physical USB topology, and
   exact pre-update CLI version text.
2. Sends the real local `uf2reset` command.
3. Selects only the same physical board with the boot VID/PID and FAT volume
   label compiled into that board's `board.h`, and derives the production
   application ceiling from its MCU layout.
4. Mounts the volume if needed, revalidates its source, copies the application
   UF2 through the filesystem, and runs `sync -f` on that mount.
5. Requires the original application USB identity and the expected CLI version
   text to return, and rejects new kernel FAT, lost-write, offline-device, or
   block I/O errors.

The controller must provide passwordless `sudo -n` for mount, copy, sync,
unmount, and `dmesg`, and ModemManager must be stopped. A run using
`--skip-kernel-log` is diagnostic only and does not qualify a release. If the
copy fails after the settings-valid word is cleared, leave the board in
recovery and restore the application by a separately hash-pinned serial, BLE,
or SWD path.

Run both update directions on the wired RAK3401 using two distinct application
artifacts and exact hashes, then compare the installed application payload to
each UF2 through SWD. The return run proves downgrades/reinstalls do not depend
on already-erased flash. Also run at least one S140 7.3.0 target with
`--app-base 0x27000` (XIAO nRF52840 or T1000-E). When the complete Mercerwood
rig is available, record one passing drive-copy result for every connected
USB-capable board in the candidate qualification document. Add
`--companion-terminal` when the installed application is a Full Companion;
the runner then uses the same state-independent STOP/START terminal entry that
is covered by the cross-role `uf2reset` tests.

The internal, SD and QSPI application tests check the advertised codec mask
and reject unsupported codecs and malformed frames before changing the application.
Run `python3 upkr_delta_test.py` for signed and unsigned codec 3 coverage,
including the RAK4631 storage selectors and ordinary RAK3401 NOR. On
RAK3401 Auto and Heltec T096, the SD06 tests apply a one-page delta with
S140 both intact and compressed, then exercise a larger hybrid delta. They
check that an unapproved page still triggers S140 restoration and compare
the installed app and restored S140 with the original input files. The host
simulates receiver approval. A passing test does not establish that a particular
MeshCore receiver will approve an unsigned package over LoRa. The historical DEFLATE
experiment also used ID 3. Its packages are incompatible with Upkr.
The regression suite keeps ordinary codec 2, full-image, geometry and
bootloader-update checks.

**Windows Upkr tests**

From the repository root, run `python test/upkr_delta_test.py` in PowerShell.
Use Python with `cryptography` and `intelhex`, a native MinGW GCC or compatible
Clang, and the [pinned Upkr encoder](../tools/requirements-packed.txt).
The runner honors `CC`, otherwise it looks for `cc`, `gcc`, then `clang`.
It checks `_build/host-tools/bin/upkr.exe` before searching `PATH`.

The Windows run exercises both signed and unsigned codec 3 fixtures and
verifies signed manifests with the test Ed25519 key. It skips the separate
codec 2 and full-image baseline runs and the Linux sanitizer flags. No WSL or
radio is needed for this test.

Debug an arbitrary scenario (e.g. the real firmware that misbehaved on a device):

```bash
make apply_sim
./apply_sim <base.img> <delta.mota> <expected_new.img>

# Exercise the SD-backed bootloader path with a real full or delta package.
make sd_apply_test
./sd_apply_test <base.img> <full-or-delta.mota> <expected_new.img>

# Exercise raw external-QSPI staging with the same full/delta checks.
make qspi_apply_test
./qspi_apply_test <base.img> <full-or-delta.mota> <expected_new.img>

# Exercise generic internal staging and signed bootloader-package validation.
make readback_internal_test bootloader_mota_internal_test
./readback_internal_test
./bootloader_mota_internal_test

# Exercise signed MeshTower V2 microSD bootloader-package validation.
make bootloader_mota_sd_test
./bootloader_mota_sd_test

# Reproduce the complete SD handoff against an exact signed release package.
# The harness models APRV, retained authorization/token, and raw payload +365.
MOTA_EXACT_PACKAGE=/path/to/exact-bootloader.mota ./bootloader_mota_sd_test
```

The internal tests exercise one shared `0xED000` staging ceiling. An ordinary `0x6A/0xED` delta is
bottom-aligned dynamically, and every detools write remains below its actual container start. This
includes a large valid delta, an overlapping detools geometry that must fail before invalidation, and
the ordinary-path full-image firewall. The signed bootloader test requires the exact 41,330-byte
format-3 container at `0xE2000`, validates its hash-bound live-app boundary and exact `0x0A` continuity
capability, then forward-compacts the payload from `+365` in the same slot to the raw 40 KiB MBR source
`0xE2000..0xEC000`. It verifies every page/readback and simulates power loss after each of the ten
destination pages, proving the application and installed bootloader stay byte-identical, settings are
untouched, the trigger is consumed, and a partial slot cannot retry.

The SD bootloader test pins the MeshTower V2 identity, exact `0x09` (`SD|BOOT_UPDATE`) capability, and
distinct `GPREGRET2=0x53` source marker. It supplies the exact 72-byte `MOTASDA2` retained-RAM record,
proves the record is zero-consumed before any SD access, and rejects wrong purpose/format, geometry,
CRC, normalized full-container hash, and a self-consistent A-to-B removable-media swap. Because the SD
backend is read-only, `APRV` remains on the card, but the consumed RAM authorization and
`GPREGRET=0x6B` make the file inert on a normal reset. A separate 64-byte internal token binds the signed
manifest's full `image_hash` for format-3 bootloader updates and page zero consumes that token.
It checks the independently hashed live `EndF` and CRC-bound bank-size boundary before every possible
scratch erase, both full and in-place successor codecs, readback/full-image verification, all ten page-level
power cuts, and preservation of ordinary SD application updates through `0xED000` even though bootloader
scratch begins at `0xE0000`.

The bootloader-image tests require a board-bound, whole-image-CRC `BLMF`, accept
the historical relocated BLMF-only recovery form, and require `BLM2`
compatibility metadata to occupy the final 76-byte canonical envelope whenever
that metadata is consumed. They reject undersized input, ambiguous valid
identities, malformed v2 metadata, and decoys. The format-3 suites additionally
reject outer/embedded version disagreement, SoftDevice FWID, application-base,
and layout mismatch and loss of either required successor codec, while proving
that compatible equal-version reinstalls and downgrades are accepted.
`manifest_patcher_test.py` independently enforces the fixed v2 offset in the
HEX post-link tool. `dfu_image_policy_test` checks the equivalent Legacy DFU
role/split policy against application vectors, staged SoftDevice metadata, and
the exact board identity.

`cf2_guard_test.py` exercises the supported OTAFIX CF2 wrapper with raw BIN and UF2 images using the
production `0x9F50` CF2 / `0x9FB4` manifest layout. It preserves read-only inspection, refuses
BLMF-protected mutation without changing the file, exercises legacy mutation through the transactional
Node `fs` shim, and rejects growth beyond the pre-existing zero-padded CF2 span.

The suite also exercises the no-valid-image USB recovery wait: no VBUS falls through to BLE without any
delay, a USB host has the full 30-second default grace period to enumerate, enumeration at the deadline
is accepted, and VBUS removal stops the wait immediately.

The UF2 write-state test verifies that the bootloader atomically clears the
application-valid settings word before erasing any out-of-order target page,
that different UF2 block numbers cannot alias one flash destination, and that
completion requires contiguous application coverage plus valid vectors. It
also checks that pre-application blocks in an imported application UF2
byte-match the installed SoftDevice before the writer accepts them.
This keeps an interrupted image unbootable even while its vector page is still
intact. Hardware A/B testing showed that OTAFIX 2.4.3's partial-NVMC application
erase could disconnect a XIAO nRF52840 on its first UF2 sector, while OTAFIX
2.4.2's complete-page erase accepted and synced the identical sector. The
regression tests therefore require the proven complete-page path and reject the
partial-erase helper. TinyUSB retains its normal global drain-to-empty behavior.
Only an MSC WRITE10 callback that consumed fewer bytes than it received is
deferred outside the USB event queue, and at most one previously pending MSC
retry runs after each complete real-event drain. Deferred work is bound to a
monotonic generation so a retry sampled before BOT/bus reset cannot consume a
new WRITE accepted while the real-event queue drains. The task-budget model
covers that reset/new-command race as well as
the ten page erases used by bootloader staging and proves they require ten loop
passes with at most one roughly 85 ms erase per pass instead of one
approximately 850 ms stall. It does not model every block in an application
image. The separate write-state test uses compact synthetic geometry to cover
busy retries, idempotent committed-block retransmission, completion counting,
terminal geometry/kind aborts, and clearing every transfer/page mask at an
explicit USB/MSC session reset. The production caller compares retransmitted
application bytes with flash before accepting them; a conflicting same-geometry
image remains fail-closed.

`uf2_243_differential_test.py` is the explicit synthetic A/B for the released
regression. It binds its legacy model to the exact tagged 2.4.3 source and
injects the hardware-observed disconnect at that source's first partial-NVMC
operation. The 2.4.3 policy has already invalidated settings and cannot program
the first application block; the 2.4.4 complete-page policy never reaches the
fault and completes the same synthetic one-block image. A sensitivity case
also proves the legacy model completes when the injected hardware fault is
disabled. This is a deterministic regression guard, not an electrical model
of the nRF52840 USB and NVMC peripherals; the mounted-drive HIL gate remains
the proof that the real host/device path works.

The production volume test copies a new application to a sector that older
bootloaders used for the firmware export. It checks the programmed bytes,
accepts a matching retransmission, and rejects a conflicting block before it can
overwrite flash. A raw USB read of the same sector still returns zero.

The hardware lineage has two distinct first-sector failures. Released OTAFIX
2.4.3 (`243b061`) introduced the unsafe 2 ms partial-NVMC erase path; exact
OTAFIX 2.4.2 (`20f976f`) accepted and synced the same sector with a complete
page erase. The later XIAO candidate identified by
`0.11.0-OTAFIX2.4.3-3-gffb1580-dirty-test-version-0x02040401` had already
restored `nrfx_nvmc_page_erase()`, but its global one-event TinyUSB budget still
failed. The exact installed bootloader-only ZIP SHA-256 was
`fcd7933afdc3c9dd8d24707084f5106b3612ed162939c02d68440f518d6fdbf6`;
the embedded 40 KiB bootloader SHA-256 was
`652bb243654bd3d500392e43d015f325061ccb56c418d862f410306c06238b6d`.
It failed before image completion, so that case is an MSC receive/retry
scheduling failure rather than the clean application-handoff path tested below.
Packed test version `0x02040402` identifies the first corrected MSC-local retry
candidate lineage. Command-lifecycle and generation-bound reset hardening uses
the distinct packed version `0x02040403` for current qualification.

The OTAFIX 2.4.5 BLE cache regression models the old rejected Service Changed
range and requires a populated runtime range whose pending state clears only
after successful queueing. It also guards retry events, disconnect cleanup,
and nonfatal optional MTU/data-length replies. The release-tool tests build a
synthetic one-board GAT562 field kit, require one top-level extraction
directory, a single-ABI Android APK, verified Full Companion UF2/DFU pairs for
both XIAO and GAT562 sources, the pinned GAT562 receiver prerequisite, exact
identity gating, and content checksums. Historical nonrelease 2.4.5
qualification used packed version `0x02040501`.

### Experimental MBR-only hybrid staging

The Make-only lab profile supports `heltec_t096` and `wiscore_rak3401`.
Build each with the board-qualified compiler and host packer installed.

```sh
make BOARD=heltec_t096 MOTA_PREAPP_PAGES=16 MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x020416FE all
make -C test readback_preapp_test dfu_image_policy_preapp_test
(cd test && ./readback_preapp_test && ./dfu_image_policy_preapp_test)
```

The `*-preapp16_mbr.hex` output is for a clean SWD installation with a
separately verified backup. The HEX omits S140, the application and activation
settings. Applying a sparse HEX alone will leave any old S140 installation in
place. A surviving S140 signature or v6/v7 size word halts startup. The app
must link at `0x26000` and use its own controller and NVMC flash driver. The
MBR and activation settings remain protected. This profile supports USB app
recovery when unlocked. BLE recovery, loader replacement and SoftDevice
installation are disabled. Keep SWD available to restore the original layout.

The loader advertises `MOTAGP16` immediately after `MOTAFS01`. A format-2
hybrid source starts with its ordinary flash prefix, then 64 KiB of retained
SRAM, two work pages, up to sixteen dedicated pages starting at `0x16000`,
then the selected settings pages. The high byte of the handoff's reserved
field counts the dedicated pages in ascending order, including a final partial
page. Bits 1 through 6 still select settings pages. The exact count and the
full container digest are checked before application writes. The extra 64 KiB
is staging space only. No page is borrowed based on its erased contents.

### Two-way resident migration on the same fixed app

Build the pinned GP24 loader with the generated board-specific header.
The header must define `MOTA_RESIDENT_PREAPP_PAGES` as 24.

```sh
make BOARD=heltec_t096 MOTA_PREAPP_PAGES=24 MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x020416FE \
  MOTA_RESIDENT_CONFIG=/absolute/path/resident.h all
```

The loader uses the MBR and the same application at `0x26000` for both
residents. Only this SWD-installed bridge advertises `MOTAFS01MOTAGP24MOTASD01`.
With the compact Zephyr image installed, 24 pages from `0x0E000` through
`0x25FFF` provide 96 KiB for authenticated staging after retained SRAM
and both work pages, before settings spill. The standalone GP16 loader
cannot perform this transition.

Stock OTAFIX 2.4.22 permits remote loader replacement only with the same
SoftDevice identity and flash layout. This lab loader uses layout ABI 2.
Install it by SWD with a matching GP24 app and the exact S140 6.1.1 or
compact Zephyr resident. The radio can then switch residents over LoRa.
Keep the original backup and SWD access available for recovery.

Build the pins from independently signature-verified full v2 packages for
the correct board. The loader verifies the complete container against that
offline pin, normalizing only APRV. It also requires APRV to be present, the
correct source resident, exact app digest through EndF, valid flash bounds,
and a fresh software reset with GPREGRET `0x69`. It never uses addresses
from an incoming packet to choose a destination.

To keep both directions available after an app update, include the second
app in the header before building the loader. `MOTA_RESIDENT_APP2_SIZE`
and `MOTA_RESIDENT_APP2_SHA` are optional as a pair. As with
`MOTA_RESIDENT_APP_SIZE` and `MOTA_RESIDENT_APP_SHA`, count every byte
through EndF and use the full 32-byte SHA-256 initializer. Two builds can
have equal sizes. Both must target this board and support GP24 migration.

The app controls approval of an app delta. The GP24 loader requires an
exact match for a pinned output size and SHA-256 with either value of the
signed flag. A mismatch returns `0xBD` before any flash write. The
loader verifies the reconstructed bytes before activation. A single-pin
loader therefore cannot accept a different app over LoRa. To authorize
a third app, provision a loader with the new pair by SWD. The gate covers
LoRa app deltas. A replacement app installed by USB must also match a pin
to switch residents.

| Target | Resident bytes | Stage start | Payload offset |
| --- | ---: | ---: | ---: |
| Compact Zephyr | 53,248 | 0xDF000 | 413 |
| S140 6.1.1 | 151,552 | 0xDF000 | 797 |

The app may occupy up to 696 KiB (712,704 bytes through EndF), ending at
`0xD4000`. This leaves 100 KiB before the settings boundary at `0xED000`.
Both directions use the top 14 pages for the header, leaves, first 53,248
payload bytes and five-byte trailer. S140's last 98,304 payload bytes are
staged directly at `0x0E000` through `0x25FFF` while Zephyr is active. Its
trailer is stored at `0xEC31D`. The loader hashes the original wire order on
every attempt, including the in-place tail before the trailer. It never
erases or rewrites the tail while restoring S140. Installing Zephyr clears
those 24 pages before they can be reused for staging.

Up to 32 migrations use append-only records in activation-page slack
starting at `0xFF080`. The loader never erases the page to make room.
A completed normal application install resets that journal. After a power
cut, a durable pending record takes precedence over every DFU or application
request. The loader rechecks the pinned app and package and resumes copying
different pages. Corruption can still require SWD recovery. GPREGRET2 reports
`0xB8` on completion and `0xBF` on failure.

A fresh software reset with GPREGRET `0x68` starts only the verified Zephyr
resident at `0x1000`. The probe returns to the normal app using `0x6D`.
The `0x57` request still selects USB. On S140 the reserved low pages stay
unavailable for staging. The loader initializes the genuine SoftDevice and
forwards interrupts to the app through its normal API. On Zephyr it uses
MBR interrupt forwarding without any SoftDevice calls.

```sh
python3 test/resident_bridge_test.py
python3 test/resident_bridge_test.py --board rak3401 --pack /path/to/verified/pack
```

The first command uses a synthetic app at the exact size limit and checks
that the compiler rejects one extra byte. It also checks corruption in each
tail page before migration and a changed tail after a simulated power loss.
The second replays the board-specific `app.bin`, `zephyr.mota`, `s140.mota` and
`resident.h`, including interruptions in every low-flash erase and write.
Include `app2.bin` when replaying paired pins. Add `--delta /path/to/app.mota`
to replay a separately verified delta from `app.bin` to `app2.bin`. When the
delta overlaps the app, the simulator derives the flash prefix from the
detools workspace. It replays each supported placement, including up to
three scattered settings pages. With a 696 KiB app, a 704 KiB workspace
and a 176 KiB delta, the flash prefix starts at `0xD6000`. The last 12 KiB
occupy settings pages 2, 4 and 6 on S140 or three GP24 pages on Zephyr.

The simulator exercises
both directions on each app and reactivates the first app. A separate
detools test uses the repository's two fixture apps, verifies rejection
of unpinned outputs without flash changes, then updates the app and switches
the resident twice. The host models approval for signed and unsigned deltas
and tests the loader's checks only.

### GP37 app staging in the entire S140 region

Use this separate SWD-only profile for a standalone app that runs at
`0x26000` and never calls S140. It requires the correct board pins and
`MOTA_RESIDENT_PREAPP_PAGES=37`. With only S140 enrolled the loader advertises
`MOTAFS01MOTAGP37MOTASD02`. To enable an intermediate level, supply both
`MOTA_RESIDENT_ZEPHYR_SHA` and `MOTA_RESIDENT_ZEPHYR_FILE_SHA`. This announces
`MOTAFS01MOTAGP37MOTASD03` followed by four consecutive 32-byte SHA-256
digests. In order, they identify the exact S140 and Zephyr files
(APRV normalized to zero), then the first and second apps through EndF.
Only the second app slot may be all zero, meaning no second app was enrolled.
These raw pins allow the client to check compatibility before transfer.
RAK3401 uses board ID `0x5A340110` and T096 uses `0x5A009610`. The S140
container target is that ID plus two. Zephyr uses the GP24 packed binary
in a new signed container for the GP37 ID plus one. Supply exact
application pins through EndF and the independently verified S140 and
S140 container digests as for GP24.

```sh
make BOARD=wiscore_rak3401 MOTA_PREAPP_PAGES=37 MOTA_BOOTLOADER_TEST_BUILD=1 \
  MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x020416FE \
  MOTA_RESIDENT_CONFIG=/absolute/path/resident.h all
```

The MBR forwards interrupts directly to the verified app on every normal
boot. S140 runs only for explicitly requested BLE DFU after a full match
of the SHA-256 pin for all 151,552 bytes. Erased, abandoned and partially staged
low pages leave the pinned app and USB available. USB locks still apply.
An unpinned app cannot boot, even after a wired transfer. Use an exact
pinned app for recovery. Keep SWD access and a full backup available.

A running app can stage a signed delta in the low pages without first
changing boot modes. Applying the delta still requires a software reset
and a valid 72-byte hybrid handoff. The loader checks the exact count of
low pages in the high byte of `reserved` and the settings page mask in
bits 1 through 6. The stream fills 64 KiB of SRAM, two workspace pages,
the applicable low pages and finally selected settings pages. The loader
independently checks flash after reset, selecting one of three layouts.

- A complete pinned S140 owns all 37 low pages. Staging skips them.
- A pinned Zephyr occupies 13 pages. The 24 pages from `0xE000` through
  `0x25FFF` are staging space, even if partially written.
- Otherwise all 37 pages from `0x1000` through `0x25FFF` are staging space.
  If a torn write damaged Zephyr, the loader checks the new source geometry
  and full staged digest before accepting a delta.

The MBR occupies the protected first 4 KiB and is never staging space.

For a 696 KiB app and 704 KiB detools workspace, the flash prefix starts
at `0xD6000` and occupies 92 KiB. Representative replay cases follow.

| Delta | Low pages used | Settings pages | Map |
| --- | ---: | ---: | --- |
| 180 KiB with intact S140 | 0 | 4 | `0x001E` |
| 180 KiB without S140 | 4 | 0 | `0x0400` |
| 276 KiB with Zephyr | 24 | 4 | `0x181E` |
| 328 KiB without a resident | 37 | 4 | `0x251E` |

Restoring S140 requires the exact pinned GP37 package and software-reset
request `0x69`. The `--unsigned-s140-fixture` test pins a synthetic unsigned
package. Changing the signed flag after pinning invalidates the file hash.
The loader authenticates the top 14 pages and the 24
in-place tail pages exactly as in GP24, journals the operation and only
copies the first 13 S140 pages. An interrupted restore resumes before
app dispatch and rechecks the package. Damage to a pending source or
journal can require SWD recovery.

With MOTASD03, the same software-reset request also accepts the pinned
Zephyr package. On success either resident activation returns GPREGRET2
`0xA9`. Ordinary app deltas still return `0xB8`. A fresh software reset with
`0x68` enters the verified Zephyr probe only when both the app and the
resident are recognized. The probe is a separate BLE demonstration. Nordic
BLE DFU requires the full S140. MOTASD02 keeps its original `0xB8` success
result for S140 activation and rejects the probe request.

```sh
python3 test/resident_bridge_test.py --pages 37
python3 test/resident_bridge_test.py --pages 37 --zephyr
python3 test/resident_bridge_test.py --pages 37 --board t096 --pack "$P/pair" \
  --delta "$P/loan/forward.mota"
python3 test/resident_bridge_test.py --pages 37 --board t096 --pack "$P/pair" \
  --delta "$P/loan/reverse.mota" --reverse
```

The synthetic test covers page-count boundaries, torn low pages, missing
or corrupt pins and power cuts during S140 restoration. Signed replay uses
a separately verified directory with `app.bin`, `app2.bin`, `s140.mota`
and `resident.h`. Include `zephyr.mota` with MOTASD03. The host emulates
app approval and checks the loader's handling of that approval. It does
not test radio transmission.

### GP37 local S140 compression (SD04 and SD05)

Generate a matched app pair and a packed capacity fixture with the
[MeshCore bench instructions](https://github.com/mikecarper/MeshCore/blob/keymindCascade/examples/zephyr_rak3401/S140_PACK.md).
Use `--board rak3401` or `--board t096` with the corresponding pair.
Use the `packed` fixture for SD04 and `packed-ram` for SD05. The latter
uses five more 4 KiB units of retained RAM while S140 is inactive.

```sh
python3 test/s140_pack_test.py --board rak3401 --pack "$P/pair" --delta "$P/delta/forward.mota"
```

The test runs the loader's encoder and decoder on S140 6.1.1. It checks
the two pinned images, simulated power cuts at each flash operation,
corrupt archives, invalid vectors, wired DFU selection and restoration
after a full-capacity hybrid delta. The host emulates the radio's
approval and checks the BLE entry request. It does not run a BLE stack.

### GP37 field installation

Use `--board rak3401`, `--board t096`, `--board gat562_30s` or
`--board tower_v2`. The last two select the GAT562 30S and Heltec MeshTower
V2 SD profiles. The Tower replay checks both internal and SD staging. RAK
and Tower also exercise external slot and rollback policy with S140 present,
damaged and restored.

```sh
python3 test/gp37_field_dfu_test.py
python3 test/zdfu_transition_test.py
python3 test/resident_bridge_test.py --pages 37 --field --zephyr --board gat562_30s
python3 test/gp37_field_test.py --board tower_v2 --pack "$P/pair" --mota "$P/pair/loader.mota"
```

For a signed application pair, use `--pack "$P/pair"` with
`resident_bridge_test.py`. Repeat `--delta` for each verified delta
between the same two applications. Add `--reverse` when all the supplied
deltas go from `app2.bin` back to `app.bin`.

`gp37_field_test.py` needs `loader.bin`, `resident.h`, `app.bin` and `s140.mota`
from the same build, Python `cryptography` and the OTAFIX 2.4.22 commit in
local Git history. It checks the supplied v3 signature against the embedded
public key, then replays the app's approval and bootloader handoff against
the released and current source. It checks the exact bytes presented to
the MBR and rejection of mismatched boards, damaged packages and incompatible
layouts. The physical MBR copy and MeshCore's signer authorization are
outside this host test.

### Historical qualification

The OTAFIX 2.4.6 hybrid-source tests split authenticated format-2 application
containers at a page-aligned boundary between internal flash and the fixed top
64 KiB SRAM arena. They exercise reads across the boundary, full-container
hashing with normalized approval bytes, one-shot record consumption, exact
software-reset and geometry gates, RAM-read failures, power-cut safety, and
candidate bootloader capability continuity. Every preflight failure must leave
the current application and settings valid. Nonrelease 2.4.6 qualification
uses packed version `0x02040601`.

The UF2 clean-handoff regression keeps a completed application invalid until
TinyUSB has acknowledged the final write and either the volume stays idle for
one second, an explicit eject status reaches the host, or the host physically
disconnects. Later FAT/directory writes and `SYNCHRONIZE CACHE` move the idle
boundary; cache sync is deliberately not an immediate reset boundary because
Linux can still have virtual-FAT bios queued after its status. Bootloader-family
UF2 keeps its immediate validated `COPY_BL` path. The model pins the full
CBW-to-CSW lifecycle for delayed WRITE10, READ10, and built-in commands, plus a
BOT/bus reset which releases an abandoned command and incomplete eject without
blessing or cancelling a complete pending image. Abort/session-reset paths
still cancel rather than bless an incomplete image.

The Legacy serial DFU tests exercise the HCI wire format and the firmware
handler. A rejected packet leaves the receive sequence available for a retry.
Accepted intermediate DATA advances the sequence, and a failed final check
withholds the STOP acknowledgement. The erase regression checks page-paced
writes on USB CDC and hardware UART for both banks, and the independent MSC
retry for UF2 files.

The Legacy DFU bounds regression also pins HCI's physical and declared payload
length checks, serial START framing, queue publication order, coherent update
mode/size tuples, and overflow-safe INIT/DATA word-count arithmetic. The USB
descriptor regression verifies that CDC-only enumeration safely shortens the
shared CDC+MSC descriptor prefix and preserves the existing uppercase chip-ID
serial encoding; sharing that prefix keeps the hardened dual-bank image inside
the fixed bootloader envelope.

`dual_ble_dfu_test.py` registers the production Legacy and Secure services
on one simulated BLE device. It checks the advertised UUIDs, name, Legacy
replies, Secure resume, and rejection of writes from a competing protocol.
It also runs the signed single-bank receiver through erase completion and
DATA for each protocol. A CRC-only Legacy INIT and a bad P-256 signature
must leave the erase count at zero.

Signed Legacy BLE DFU builds acknowledge a validated START without erasing
flash, authenticate the complete INIT packet, and only then enter flash
preparation. BLE defers its INIT-success response until that preparation
callback completes; authentication failures therefore leave the installed
application untouched. Serial retains its host-required START/erase ordering.

The pstorage regression compiles the production raw driver against a deterministic SoftDevice flash
mock. It verifies that an immediate `NRF_ERROR_BUSY` waits for and ignores the preceding operation's
event, retries without completing the wrong queue entry, and propagates lazy-erase enqueue failures
instead of leaving the DFU packet buffer permanently active. It also covers fatal synchronous and
asynchronous rollback, full-ring callback enqueue, nested callback attribution, command-bound lazy
erase identity, exactly-once abort callbacks for every accepted pending packet, and multi-page clears
used by dual-bank OTA. It also pins strict buffered-store FIFO ordering while a pending store is in
flight, including stores submitted from its callback, so a final DFU packet cannot overtake older
accepted packets or report completion before they are programmed. A later clear is backpressured until
that accepted store FIFO drains, and a store accepted reentrantly during an abort callback is kicked
after the original abort snapshot instead of being left idle without a future flash event.

The DFU-entry regression pins the buttonless handoff contract: legacy `B1`
direct-jump entry must bounce through a hardware reset, while reset-based BLE,
serial, UF2, and normal boots must not reset again. A source-level guard also
requires that conversion before board initialization, requires the UF2
settings-invalidating zero-word write to precede page erase, and fixes the
bootloader-copy sequence as continuation, settings finalization, completion
indication, stale transport-magic clear, then system reset. The replacement
image therefore cannot re-enter BLE DFU because of the `0xA8` request left by
the prior transport callback. Completed BLE, UF2, and CDC application updates
all tear down their active transport and reset before application startup, so
none direct-jumps with live USB, SoftDevice, or radio state. The same guard
requires non-BLE recovery to disable the SoftDevice before TinyUSB/direct NVMC,
uses a complete-page erase rather than the hardware-failing partial path, and
keeps no-application USB recovery sensitive to VBUS removal so it can fall back
to BLE.

The BLE-advertising regression pins the 31-byte Legacy DFU layout. Flags and the
128-bit DFU service UUID must be inserted before the local name, leaving eight
name bytes. Longer board names, including MeshTower V2's `TOWER_V2_OTA`, must
use the shortened-name AD type instead of silently dropping the UUID.

The BLE Device Information regression preserves the historical manufacturer,
model, and firmware characteristic registration order. Their value handles
remain `0x0018`, `0x001A`, and `0x001C`, respectively, so bonded phones and
BlueZ hosts with a cached Legacy DFU GATT layout can still identify an updated
bootloader. The compact implementation keeps each value in SoftDevice-owned
storage rather than retaining pointers to initialization data.

The LF-clock regression requires `board_init()` to stop, select, and start the
internal RC oscillator in that order. It separately pins the SoftDevice BLE
configuration to calibrated LFRC with the 16/2 calibration intervals and
250-ppm accuracy. A board definition therefore cannot silently make boot
timers or BLE recovery depend on a missing or misconfigured external crystal.

The Make build-profile regression uses a stub Arm toolchain, so it runs on a
host without Arm GCC 14. It proves that identical profiles reuse objects while
changes to the SoftDevice, signing policy or public key, dual-bank/UF2/DFU/debug
features, USB timeout, source selection, or compiler/linker flags rewrite a
content-hashed stamp and force both recompilation and relinking. The persisted
stamp contains only a SHA-256 digest. The same regression pins nonrelease CI to
the documented `0x02040A05` restored recovery information qualification lineage and rejects
reuse of failed candidate ID `0x02040401` as an active override. It also pins
bounded `TEST_<packed-version>` on-device qualification text while requiring
full Git/test provenance in filenames (recovery retains its `R_` label), and
ordinary CI toolchain installs to Arm GNU Toolchain 14.2.Rel1, selecting
15.3.Rel1 only for the combined `wiscore_rak4631_auto` normal/recovery matrix.
`compiler_policy_test.py` checks that exact-board minimum and the matching
compile/LTO flags with CMake policy scripts and a harmless Make compiler stub.
The Docker installer tests also cover the explicit, SHA256-pinned
`ARM_GNU_RELEASE=15.3.rel1` option. The build-profile regression requires Make and
CMake to build the signed-plus-dual-bank `heltec_t096` and `heltec_t114`
profiles, keeps
`-Oz`, and rejects the unsafe `-fmerge-all-constants` and optional
`-fipa-pta` size flags. It also prevents restoration of the obsolete global
`-fno-ipa-modref` workaround now that every bundled Nordic SVC wrapper carries
its own `noipa` and memory barriers.
The unsigned RAK4631 Auto, the T-Echo Lite with an optional verification key,
and 15 packed dual-BLE profiles use this flag to fit the available flash.
The tests check the board list and build conditions in both Make and CMake.

The historical field-kit regression guards the pinned radio versions, target
identity, capabilities, UF2/DFU consistency, and provenance for old releases.
From OTAFIX 2.4.9 onward, releases do not build or publish the MeshCore Open
field kit. Get the app from the separate MeshCore Open release linked in
`docs/mota_signing.md`. These checks do not claim physical-radio qualification.

The all-board helper regression keeps each board in an isolated build
directory and resolves the exact current `OUT_NAME`; an older versioned `.out`
left beside it can neither cause a false failure nor be reported as the current
result. CI's board matrix remains the permanent compile/link envelope check for
every curated target. The volume tests also exercise application and bootloader
UF2 writes with populated information files and with compact markers.

The BLE-connection-policy regression keeps connection-parameter ownership with
the central and forbids a fatal CONNECTED-time GAP update. It requires both
DATA-phase latency options to remain fail-open and re-applies them after a
central connection-parameter update only while firmware DATA is active, so an
update cannot silently restore the bonded-path throughput regression or undo
the intentional flash-priority latency during START erasure. It also requires
every DATA exit (validation, final/error callback, transport close, disconnect,
and a new START) to restore both local and negotiated-slave-latency policy.

The Legacy BLE DFU host regression exercises the identity-gated recovery
client without hardware. It binds the exact ZIP bytes to their SHA-256 and
manifest/init CRC, requires address/name/service/DIS-model identity, rejects
short, ahead, stale, missing, malformed, and out-of-order receipts, and covers
both application and SoftDevice-plus-bootloader package geometry. Adaptive PRN
changes occur only at exact cumulative receipt boundaries; zero and nonfinite
timing samples are rejected. Its levels are
bounded by packet size: 20--60-byte accumulated writes use 8/16/32, 64-byte
writes use 8/16, and larger direct-to-pstorage writes use 4/8 so they cannot
outrun the target's eight-packet lazy-erase FIFO. Two clean exact receipts
within a 125 ms notification allowance plus the actual payload time at 1600
B/s trigger one adjacent safe-level probe. Two clean neutral receipts at a
nonmaximum window can trigger the same bounded probe, avoiding a
receipt-overhead trap seen at 864--871 B/s with 244-byte XIAO writes. One clean
receipt slower than the same allowance plus 800 B/s payload time demotes one
level. A probe keeps a first sample
that is over 10 percent better, rolls back a first sample that is over 10
percent worse (or materially slow), and otherwise compares at most two probe
receipts against the lower-window baseline. A failed probe or a real slow
demotion from a previously kept level blocks every further increase for that
DFU session, even after fast-looking jitter, while additional slow exact
receipts may continue down through the remaining safe levels. This prevents
PRN churn without disabling the initial probe or safe downward negotiation.
The host vectors pin both the physically observed 2110
B/s fast path and the 870 B/s
neutral path, including improved, degraded, rollback, and no-reprobe cases,
while proving 244-byte writes never exceed PRN8. BlueZ readiness vectors
require an exact service/characteristic identity, strict integer capability
values, finite bounded polling, and canonical disconnect-race failures. DATA
progress separately records sent, exact-receipt-confirmed, and final-response-
confirmed bytes, while phase timing includes the final RECEIVE response.
The lab-only pre-START pause is finite and nonnegative, performs no DFU write,
and fails if the exact link disconnects while paused. It exists so an external
hardware harness can prove one bounded connection update before START; it is
not an in-DATA speed-control mechanism.

The retained-peer-data regression compiles the exact S132 v6, S140 v7, and S140 v6 Nordic types used by
nRF52832, nRF52833, and nRF52840 and pins the Bluefruit BLEDfu ABI: 60 bytes of peer data at
`0x20007F80`, followed by its CRC16 at offset 60. A static test checks every release and debug linker
script so LTO or input-section ordering cannot place the CRC before the data again.

The QSPI alignment test exercises the nRF52840 EasyDMA boundary adapter with one-, three-, and five-byte
unaligned reads, multi-window reads, end-of-device tails, and the unaligned four-byte approval clear at
container offset 201. It also verifies that the read-modify-program path preserves adjacent bytes and
rejects attempts to change NOR bits from zero back to one.

The QSPI wake test verifies the mode-0 GPIO wake stream reconstructs the opcode-only `0xAB` command,
retains the conservative 50-us CS-high guards, and occurs before the pins are assigned to QSPI and
`TASK_ACTIVATE` is issued. This prevents a prior probe's deep-power-down command from deadlocking the
next QSPI activation.

The apply tests run against both S140 v6 (`APP_BASE=0x26000`) and S140 v7 (`0x27000`) layouts. They
also prove that the `0xED000` expanded-window hint works and missing/mismatched hints fail without
touching the running application.

`base.img` / `expected_new.img` are flat app images (`BODY||EndF`, what lives at `APP_BASE`); for an nRF52
build you can get one from `firmware.hex` with `intelhex` (`ih.tobinarray(start=ih.minaddr())`). Build the
`.mota` with `tools/motatool` (in the MeshCore repo).

## Why this exists

Real-hardware apply debugging is slow and brick-prone (reflash + LoRa fetch per iteration). This harness
caught a real bug: in-place deltas were built with `--inplace-memory = FS_START - APP_BASE` (`0xAE000`),
but the apply workspace is `[APP_BASE, mota_addr)` - the staged `.mota` sits *inside* that span, so detools
overran the workspace and returned `DETOOLS_IO_FAILED`; the device just rebooted with nothing applied. The
correct value (`MOTA_NRF52_INPLACE_MEMORY = 0x98000`, leaving room below `FS_START` for the staged `.mota`)
makes the apply succeed - proven here in seconds. To exercise that workspace boundary, run `apply_sim` with
a realistic (~550 KB) image; the tiny committed vector validates the apply *pipeline* (parse / scan / base
check / detools decode / result hash).

## `readback_test` - the `-flto` flash-readback regression

A second, HW-confirmed bug: in-place apply *reads back flash it just wrote* (the output overlaps the
input). The write goes through `nrfx_nvmc_words_write`; the readback through `fl_read` ->
`memcpy(dst, (const void*)(uintptr_t)addr, n)`. Same flash, two different pointer provenances - so
whole-program `-flto` decides they can't alias and caches a **stale** read, the post-hash sees pre-decode
bytes, and the apply is silently refused (the old firmware boots). The fix: `fl_read` reads through a
`volatile` pointer. `-fno-strict-aliasing` does *not* cover it (provenance, not type aliasing).

A plain host run can't reproduce the miscompile - here `otah_read`/`otah_write_words` hit the *same* C
array, an obvious alias the compiler never gets wrong. So `readback_test` guards the apply path six ways:

1. **positive** - coherent readback => the apply succeeds, commits, and matches the expected image.
2. **result retention** - models the reset after a successful apply and proves a second normal boot leaves
   `GPREGRET2=0xB8` intact for the application to report.
3. **negative** - it *injects* the exact failure mode (workspace reads return stale pre-write bytes) and
   asserts the apply **fails safe**: the bank stays invalid, returns false (-> DFU, never a corrupt boot).
4. **bounds/geometry** - rejects wraparound callback ranges, wrapped container size/leaf arithmetic, and
   impossible detools flash geometry before invalidating settings or modifying the current application.
5. **staging handoff** - proves expanded and legacy packages apply only with their matching GPREGRET2
   ceiling hint; missing or mismatched hints leave the running application untouched.
6. **source guard** - asserts the device `fl_read` still reads through `volatile`. This is the only check
   that catches a "someone reverted the fix" regression (1/3 can't, on the host). Verified: flipping
   `fl_read` back to a plain `memcpy` turns the suite red.

## Regenerating the committed vector

`test/vectors/{base.img,new.img,delta.mota}` are built from the MeshCore reference (`tools/mota/motalib`)
with a small synthetic firmware and an in-place delta (`memory_size = 0x98000`, `segment_size = 4096`,
`crle`). Regenerate if the `.mota`/EndF format changes.
