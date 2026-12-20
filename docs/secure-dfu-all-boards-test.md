# Secure and Legacy BLE DFU on nRF52840

[Current release and downloads](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).

See the [2.4.16 candidate notes](release-2.4.16.md) for Bluetooth
bootloader upgrade prerequisites and recovery after a lost connection.

Manual Bluetooth entry on 2.4.21 builds with a valid application selects
Legacy DFU. Signed-only builds require the owner's signature in both modes.
Explicit Secure entry and automatic recovery advertise
both Nordic Secure DFU (`FE59`) and Legacy DFU
(`00001530-1212-efde-1523-785feabcd123`). Enter Bluetooth DFU once and
connect with an updater for the package you have. The first protocol command
selects the protocol for that connection. The bootloader preserves a resumable
Secure transfer across a disconnect. A Legacy transfer that has accepted START
sizes restarts from the beginning after a disconnect.

### Switching an idle Bluetooth DFU session

Builds with mode switching accept an OTAFIX request on the Legacy control
point (`00001531-1212-efde-1523-785feabcd123`), which both modes expose.
Subscribe to notifications, then use a write with response as the first
command on a fresh connection. Send exactly two bytes.

| Request | Services after disconnect and restart |
| --- | --- |
| `D7 AB` | Secure (`FE59`) and Legacy |
| `D7 72` | Legacy only |

Expect `10 D7 01` before disconnecting. An ATT write acknowledgement alone
does not confirm the request. Older OTAFIX builds return `10 D7 03`.
Malformed requests and busy links can return `10 D7 06` or an ATT error.
Reconnect and discover the services again. Cached advertisements can
still list the previous services. Test both directions on the same radio
without sending a firmware object. Confirm that an existing Legacy session
and a resumable Secure transfer refuse the change. Signed-only builds
continue to require a valid signature in both modes.

### Choosing a package

Use a Secure DFU package for the Secure service or a Legacy DFU package for
the Legacy service. The included `tools/otafix_legacy_ble_dfu.py` selects Legacy
explicitly. Nordic's Android DFU library tries Secure first when it recognizes
both services. [Nordic Android service selection](https://github.com/NordicSemiconductor/Android-DFU-Library/blob/main/lib/dfu/src/main/java/no/nordicsemi/android/dfu/DfuServiceProvider.java)

In a standard single-bank nRF52840 build, Secure BLE accepts signed and unsigned
Secure application ZIPs. Legacy BLE and USB serial both accept unsigned Legacy
0.5 and signed Legacy 0.8 application ZIPs. Secure BLE checks the SHA-256 and
vectors. Legacy DFU checks the CRC or the length and hash in the signed-format
header. The default build checks package integrity without authenticating
the signer. UF2 checks the target and flash addresses. The USB lock controls
both wired paths.
LoRa bootloader self-updates use a separate authenticated package.

To authenticate signed ZIPs while also permitting unsigned updates, provide
both `SIGNED_FW_QX` and `SIGNED_FW_QY` and leave `SIGNED_FW` off. Each coordinate
is 32 comma-separated public-key bytes in big-endian order. Normal release
builds can take these values from GitHub Actions repository variables of the
same names. When a verification key is configured, a bad signature rejects
the entire signed package. Set `SIGNED_FW` on to require a signature for DFU ZIPs.

Install the packed-build dependencies with
`python -m pip install -r tools/requirements-packed.txt` and
`cargo install --git https://github.com/mikecarper/upkr --rev 89e489c18e47cda1d95c9c3e7394646c61a17cfa --locked --force upkr`. Standard builds include
both Bluetooth services. For a Legacy-only build, set
`DUAL_BLE_DFU=OFF` in CMake or `DUAL_BLE_DFU=0` in Make. The historical
recovery and dual-bank profiles use Legacy BLE. The `SECURE_DFU_TEST`
qualification flag and its RAK3401-only alias still require an explicit test version.

In the earlier qualification at `de96001`, all 38 nRF52840 boards fit the signed dual-service build with USB drag-and-drop
enabled, both with compact USB files and with populated information files.
The RAK4631 Auto had the smallest flash margin in each run, with 630 bytes
free in the compact build and 405 bytes free with populated information files.
Both used the optional OLED waiting screen. Unsigned dual-service builds also
fit on all 38 boards in both configurations. The RAK4631 Auto had 3,687 bytes
free with compact USB files and 3,514 bytes free with populated files.

The preceding figures describe that earlier build. Current standard builds
also support Nordic's generated-CRC descriptor and both DFU package formats.

## USB recovery

Copy the board's application or bootloader UF2 onto the recovery drive as a
new file. `CURRENT.UF2` is a read-only backup of the installed application
and SoftDevice. The filesystem records its size when USB starts, using the
bounded application region if the recorded size is missing or invalid.
Cached writes to the backup's clusters are ignored. With the same SoftDevice
installed, copy the backup onto the drive as a new file to restore the
application. Standard builds populate `INFO_UF2.TXT` and `INDEX.HTM`.
The restored filesystem uses a new FAT serial number so the host reloads
the directory and cluster chain.

Set `DFU_COMPACT_UI=ON` in CMake or `DFU_COMPACT_UI=1` in Make for a
smaller waiting screen and a drive with an empty `INFO_UF2.TXT` and a
populated `CURRENT.UF2`. USB serial and drag-and-drop recovery remain available.

In an earlier sizing trial, removing UF2 firmware export saved 256
executable flash bytes in each of these builds. Windows CMake and Linux Make
produced the same totals with both USB information files populated.

| Board and BLE profile | With firmware export | With empty `CURRENT.UF2` | Saved | Free |
| --- | ---: | ---: | ---: | ---: |
| RAK4631 Auto, Legacy | 40,229 | 39,973 | 256 | 811 |
| RAK4631 Auto, unsigned Secure | 40,778 | 40,522 | 256 | 262 |
| Heltec Mesh Tower V2 SD, unsigned Secure | 40,734 | 40,478 | 256 | 306 |

The Heltec T096, T114, and T1 show **USB DFU** or **BLE DFU** while waiting.
While idle, the bottom row shows [how to switch modes](../README.md#switching-between-usb-and-ble)
or `USB locked`. Check that the hint stays visible after USB enumeration
and gives way to connection, transfer and error messages. On a T096 or T114
hold USER, tap RESET once, then release USER when the mode changes. Repeat
from BLE on battery. Check the 30-second countdown, late USB connection,
fallback without a host, and locked USB behavior. A button-initiated USB
probe waits the full interval even with no cable. Automatic startup keeps
its shorter battery-only wait.
The T114 probes its optional ST7789V2 over the panel's SPI data line and
turns off panel power when it gets no valid reply. [T114 panel specification](https://resource.heltec.cn/download/Mesh_Node_T114/1.14inch%20LH114T-IF03%20VER%20C.pdf)

The T-Echo Lite detects the optional SSD1681 e-paper panel and refreshes
the DFU label in the background. Its release builds, including keyed,
dual-bank, and recovery profiles, pack the bootloader code with a Thumb
call filter and Upkr to fit the display in flash.
For the T-Echo Lite build that accepts unsigned updates and also verifies
an optional public key, the compact drive keeps `CURRENT.UF2`, leaves
`INFO_UF2.TXT` empty and omits `INDEX.HTM`. This optional-key build has
room for the mode label only. It uses GPIO for the panel and LEDs. The
green LED pulses during writes and lights steadily at restart. The blue
LED blinks while idle and stays on during transfers and errors. The PWM
patterns below apply to the other builds.
Standard and signed-only builds show the mode-switch directions while idle.
The standard build without a key keeps both information files.
`DFU_HEADLESS=ON` or `DFU_HEADLESS=1` omits the display driver.
[T-Echo Lite display specification](https://wiki.lilygo.cc/datasheet/GDEM0122T61.pdf)

The RC52 qualification image checks the optional T108 controller ID before
turning on the backlight. The Muzi Base Uno/Duo qualification image checks for
the SuperIO SH1107 before enabling its 12 V OLED supply. Each family uses the
same image with or without the accessory. Physical qualification is pending.

On boards with native USB, plugging a data cable into an unlocked board with
no bootable application starts USB recovery if Bluetooth DFU is idle.
While a phone is connected, it keeps control. After it disconnects, the
bootloader gives it 60 seconds to reconnect before trying a pending USB
cable. With no data cable, Bluetooth recovery stays available.
A charger returns the board to Bluetooth after the USB enumeration window.
On T1000-E and MeshTracker X1, a physical double reset also uses this USB
probe. The next build extends this to all boards with native USB and double
reset. A data host keeps USB recovery available, and a wall charger falls
back to Bluetooth after 30 seconds.

**RAK3401 with standard OTAFIX 2.4.12.** An interrupted Legacy Bluetooth
upload can leave the receiver busy. It may reject a fresh START even if
the phone sees it again. START can also erase the first 4 KiB before the
phone sends any firmware. The six-minute timeout cannot boot an erased app.

1. Once the transfer has stopped, disconnect other Bluetooth clients. With
   independent power, unplug USB and press Reset **once**. On 2.4.12 a
   double reset selects USB even on battery.
2. If the repeater starts, send `start ota` from its admin console. If the
   app is invalid, the bootloader should offer Bluetooth after probing for
   USB. Allow about three seconds on battery or 30 seconds on a charger.
3. Scan for `3401_DFU` in a Legacy-capable DFU app. Send the matching
   application ZIP from the beginning. The green LED alone cannot confirm
   advertising. If the radio remains missing, use USB recovery.

**Double-reset fallback in the next build.** After an interrupted
upload, try reconnecting first. A reset discards partial Secure DFU data
held in RAM. If needed, press Reset twice within half a second. A computer
that recognizes the board keeps USB recovery active. Without a USB host,
the board switches to Bluetooth after the probe above. Explicit transport
requests and the wired data lock still take precedence.

To leave an idle UF2 drive, eject it in the operating system. Once the host
acknowledges eject, the bootloader starts the installed application if it
passes its validity checks. With no bootable application, eject switches to
Bluetooth DFU even if the cable remains attached. An incomplete copy leaves
USB recovery available for another attempt.
DFU reboots after 12 minutes without firmware-update activity. Reading the
drive or scanning its directory does not extend this interval. A valid
application starts after the reboot. A board without a valid application
starts Bluetooth recovery. Reconnect USB to switch back while Bluetooth is idle.

## Packed startup tests for 2.4.16 qualification

On December 14, 2026 the Mercerwood Pi ran three decoders on the RAK3401
using SWD and RAM only. All decoded the same 50,364 bytes of Thumb-filtered
RAK3401 Auto code. Five runs per decoder produced CRC-32 `ecdf0840` each time.
The CPU cycle counter at 64 MHz measured decoding with code and input in RAM.
The timings exclude CRC verification, hardware setup and application startup.

| Encoder | Compressed bytes | Decode time |
| --- | ---: | ---: |
| Zopfli DEFLATE, 1,000 iterations | 37,018 | 269.4 ms |
| Raw LZMA1 | 34,154 | 273.9 ms |
| [Upkr](https://github.com/exoticorn/upkr) 0.2.3, `-9 -p 2` | 35,008 | 391.8 ms |

Upkr took 122.4 ms longer than DEFLATE. LZMA produced the smallest stream,
but its reference decoder alone took 3,832 bytes. Upkr left the most space
for bootloader features after counting the decoder. The radio restarted
with its original application and OTAFIX 2.4.15. Physical cold boot and
Bluetooth transfers with the new bootloader remain to be tested.

CMake qualification builds saved 1,441 to 3,086 bytes across all 40 standard
profiles. The figures below include the decoder and the packed record.
The executable limit is 40,784 bytes. The packaged bootloader stays 40 KiB.

| Board | DEFLATE used | Upkr used | Upkr free |
| --- | ---: | ---: | ---: |
| RAK3401 | 38,589 | 36,015 | 4,769 |
| RAK3401 Auto | 40,612 | 37,780 | 3,004 |
| RAK4631 Auto | 40,674 | 37,896 | 2,888 |
| Heltec T096 | 38,684 | 36,153 | 4,631 |
| Heltec T114 | 40,493 | 37,865 | 2,919 |
| T1000-E | 40,223 | 38,782 | 2,002 |
| MeshTracker X1 | 40,528 | 38,889 | 1,895 |

All 40 profiles passed the applicable Cortex-M4 startup checks in
`test/packed_startup_test.py`. The T096, T114 and T-Echo Lite each also
passed with an optional key, signed-only, dual-bank, signed dual-bank
and recovery builds. Existing tracker snapshots still use DEFLATE.

## Bluetooth recovery changes for 2.4.16 qualification

The following changes are in source builds. Installing a new application
alone leaves the existing bootloader in place.

- A phone that stays connected without DFU progress for 60 seconds loses the
  connection. A slow upload can run much longer while packets arrive. Pending
  flash writes and final settings commits take precedence. Secure DFU can
  resume on the same powered session. Restart a Legacy transfer from byte zero.
- Legacy DFU sends packet receipts when queued flash writes finish. It can
  acknowledge bytes buffered in RAM before the first page is full. Busy
  notifications retry in the main loop so the idle timer keeps running.
- After validation and a Legacy activation request, the bootloader asks the
  phone to disconnect before activating. If the disconnect event is lost,
  activation proceeds after five seconds. Secure DFU keeps its final reply.
- After disconnect, the separate 60-second USB handoff window gives the
  phone first chance to reconnect. The 12-minute inactivity timer still
  governs leaving DFU. No timer can start an invalid application.
- The bootloader restarts advertising on unexpected termination of its own
  advertising set. While idle it also tries to rearm the set once per minute
  in case that event was missed. A live connection or shutdown blocks rearming.

| Primary LED on equipped boards | Meaning |
| --- | --- |
| One short flash per second | Bluetooth DFU waiting for a connection |
| Slow breathing | Connected |
| Short bright pulses | Writing |
| Two flashes together | Timeout or stalled phone |
| Three flashes together | Interrupted update or other failure |
| Solid during restart | Finishing the update |

The pattern is a local hint. Confirm discovery with a scan and installation
by checking the running application's version.

### Read-only diagnostic request

Enable FE59 control point notifications and send one byte `D0` before
starting a transfer. The reply is `60 D0 01 01 reason low high`. The fourth
byte is the schema version. The final two bytes give usable bootloader
separate staging capacity in little-endian bytes, either zero or 40,960.
In the 2.4.18 test build, zero can mean the bootloader needs the application
bank or that this profile cannot self-update over Secure DFU. Keep the
matching MeshCore ZIP available. Check [staging and fallback](../README.md#keeping-meshcore-during-a-bootloader-update)
before sending a bootloader. Application
updates have a separate limit. The receiver rechecks space before writing.
The query leaves transfer ownership, offsets and activity timers unchanged.
Earlier OTAFIX receivers can return `60 D0 02` for an unsupported request.

Reason codes are 0 for no recorded issue, 2 for idle timeout, 3 for image
rejection, 4 for link loss, 5 for Bluetooth startup failure, 6 for insufficient
space, 7 for integrity failure and 8 for a stalled phone. The most recent
reason survives reconnects in DFU and a controlled retry reset via the
existing RAM hint. Power loss can clear it.

### Android compatibility check

Run the host test with JDK 17, Nordic's Android DFU 2.11.0 AAR and Android SDK 35.

```sh
python3 test/android_dfu_choice_test.py --aar "$DFU_AAR" --android-jar "$ANDROID_JAR"
```

The real Android service selector sees a simulated GATT table with both
services and selects Secure. On Linux, add `--zip "$SECURE_ZIP" --gson "$GSON_JAR"`
to check the browser download with Nordic's archive reader.
For radio qualification, also test a real phone.
Scan for the exact board, send an application-only Secure ZIP, interrupt
after a receipt and reconnect. Confirm the offset and final application
version. Repeat with a Legacy-specific sender and check for a clean restart.
Hold an idle connection open past 60 seconds and verify it becomes
discoverable again. Check a powered USB cable separately from a data host.

Press the DFU or user button three times in two seconds to reboot sooner
while DFU is idle. Release the button used to enter DFU before tapping.
On dual-slot boards with a user button, four short presses in the same
two-second window select saved firmware B. Release the button after each
press. The bootloader debounces each press and release for 30 ms and accepts
presses up to half a second. With three taps it waits for the window to end,
then reboots normally. If B is missing, four taps leave the radio in DFU.
After finishing or canceling a transfer, release the button and start a new
sequence. Presses during a transfer are ignored.
Use the page-turn button on ThinkNode M1, or the D1 button on an attached XIAO
expansion board. A dedicated hardware Reset button cannot select B.

## Signed BLE trial

Add `SIGNED_FW=ON` and the P-256 public coordinates in
`SIGNED_FW_QX` and `SIGNED_FW_QY` to a CMake test build to authenticate
the Nordic init command before flash is erased. Use `SIGNED_FW=1` with
Make. Generate the ZIP with `--sign-key`, `--expected-qx`, and
`--expected-qy` using the coordinates compiled into that bootloader.

Signed builds also support signed Legacy USB serial DFU. To enable physical
USB drag-and-drop recovery in a signed build, set `FORCE_UF2=ON`.
That drive accepts compatible unsigned UF2 files after its existing USB lock,
board, address and image checks.

Resume retains metadata, CRCs and the partial 4 KiB object in static RAM during
the same powered DFU session. Reconnecting resumes at the saved byte offset.
The 12-minute idle reset, a transport reset or loss of power clears that state.
No heap allocation or change to the 64 KiB mOTA arena is involved.

### Browser-owned signing keys

The release build can export a 40 KiB signed-only template for each normal
nRF52840 profile. `DFU_KEY_TEMPLATE=1 SIGNED_FW=1` (Make) or
`-DDFU_KEY_TEMPLATE=ON -DSIGNED_FW=ON` (CMake) builds the empty P-256
public-key slot. The empty slot rejects signatures. The flasher checks the
released asset hash and exact board, fills the slot and recomputes the
whole-image CRC. The CF2 record and SoftDevice stay byte-identical.
The resulting bootloader requires signatures on Nordic DFU and omits USB
mass-storage firmware writes.

The browser can generate a key with a private PEM backup, import a P-256
private key, or use a public key for a signer kept elsewhere. If the signing
key is lost, the flasher can package a bootloader containing a replacement
public key as a signed format-3 `.mota`. A MeshCore admin with working LoRa
access can trust the package's one-time Ed25519 signer, install the board-bound
image, and remove that temporary signer after verification.

### RAK4631 Auto with signed Bluetooth updates and USB drag-and-drop

Use Arm GNU 15.3.Rel1 and install the pinned packer dependencies with
`python -m pip install -r tools/requirements-packed.txt` and
`cargo install --git https://github.com/mikecarper/upkr --rev 89e489c18e47cda1d95c9c3e7394646c61a17cfa --locked --force upkr`. Make and CMake both use
the nRF52 fork of Upkr with `--nrf52 -l 10`. The bootloader includes the matching decoder. The packed record contains the
original CRC-32, a 16-bit compressed length, and one Upkr stream.
Supply the public coordinates of the key used to sign the test application ZIP. The board keeps its `4631_DFU` identity, signed Legacy USB
serial DFU, and the internal, SPI NOR and RAK15002 microSD staging paths.
Bluetooth clients can select either DFU service on the same board.

```sh
cmake -S . -B _build-rak-packed -G Ninja -DBOARD=wiscore_rak4631_auto \
  -DSECURE_DFU_TEST=ON -DSIGNED_FW=ON -DDFU_COMPACT_UI=ON -DFORCE_UF2=ON \
  -DMOTA_BOOTLOADER_TEST_BUILD=ON -DMOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040CFE \
  -DSIGNED_FW_QX="$QX" -DSIGNED_FW_QY="$QY"
cmake --build _build-rak-packed
```

Make accepts the same board, coordinates and test version with each boolean
set to `1`. The combined BLE profile stores compressed executable code in
bootloader flash. The historical signed RAK4631 Auto build with the OLED expanded into
43,696 bytes of working RAM at `0x20018000`. The reset routine checks the
expanded CRC and restores the interrupt mask before entering the bootloader. The flash
vectors, stackless fault handler, application-callable peer-data service, and
board capability records remain available in flash. The separate 64 KiB
retained staging area starts at `0x20030000`.

| Historical DEFLATE qualification build | Executable flash used | Space left in 40,784 bytes |
| --- | ---: | ---: |
| Previous Secure-only BLE build with OLED, Windows CMake | 38,079 bytes | 2,705 bytes free |
| Both BLE services with OLED and USB recovery, Windows CMake | 40,154 bytes | 630 bytes free |
| Same dual-service CMake build with `DFU_HEADLESS=ON` | 39,458 bytes | 1,326 bytes free |
| Both BLE services with OLED and USB recovery, Linux Make | 40,166 bytes | 618 bytes free |

Measurements include initialized data, decoder, compressed bytes, and headers.
For the same 43,696-byte CMake program and the same 1,000 Zopfli iterations,
one stream saves 1,427 bytes over separate 8 KiB streams, including their
length fields. Larger streams share earlier repeated sequences.
The flash slot is padded with erased bytes, so the linker's summary shows it
fully reserved. The packer reports the actual usage and rejects overflow. The
normal packager stamps the raw bootloader image and the HEX and UF2 artifacts.
The ELF provides debugging symbols. Compression and the test public key can
affect the exact size.

The Cortex-M4 startup regression runs from the final BIN and covers normal
startup, corrupt packed code, interrupt state, the inherited watchdog, retained
RAM, and the application peer-data service. Install the optional `unicorn` 2.x
package to run it.

```sh
python test/packed_startup_test.py --elf _build-rak-packed/bootloader.elf \
  --image _build-rak-packed/bootloader.bin
```

The packed RAK3401 Auto and RAK4631 Auto builds show **USB DFU** or **BLE DFU** on an
optional 128x64 WisBlock I2C OLED. It tries addresses 0x3C and 0x3D, shows
RESET-only directions while idle and releases the I2C peripheral before
application startup. A missing or unresponsive screen leaves recovery available.

The qualification used a temporary signing key. Emulated ARM checks also
exercised signature acceptance and rejection, application UF2 writes, and
staging the full bootloader UF2. Physical RAK4631 USB and BLE transfers,
cold boot and external storage operation remain to be tested on this build.
The startup decoder checks input and output bounds, back-references, the
end marker and the final rANS state. It feeds the inherited watchdog every
4 KiB, including during long matches. Startup checks the expanded CRC before
executing RAM code. The T1000-E and X1 keep tinf for existing DEFLATE snapshots.
[tinf source and license](https://github.com/jibsen/tinf/tree/9929246b87f0946b124cfa2a89894b8943b0b072)

### Battery-only BLE update on RAK4631 Auto

This bench test replaces the application on a physical RAK4631 Auto. Use a
known-good RAK4631 application with a recognizable version or startup message.
The board must already have the signed Secure DFU bootloader built with your
P-256 public key. The previous qualification's temporary private key was
discarded. Use the same `QX` and `QY` values as your own bootloader build.

1. Generate the signed package. Set `SIGN_KEY` to your matching private PEM
   file and `APP_BIN` to the intended application binary. The generator checks
   the original entry point, pads the binary to exactly 729,528 bytes with
   erased flash bytes, and signs that image. Record the printed `zip_sha256`.

   ```sh
   openssl pkey -in "$SIGN_KEY" -pubout -out rak4631-bench-public.pem
   python3 tools/generate_secure_dfu_test.py --rak4631-battery \
     --board wiscore_rak4631_auto --application "$APP_BIN" --output rak4631-battery.zip \
     --sign-key "$SIGN_KEY" --expected-qx "$QX" --expected-qy "$QY"
   ```

2. Disconnect USB and any external power or debugger. Power the board from its
   battery, enter a fresh BLE DFU session, and confirm the known device
   advertises `4631_DFU`. On the Linux Bluetooth host with Bleak and
   `cryptography` installed, set `DFU_ADDRESS` to that board's known BLE
   address and `ZIP_SHA256` to the recorded digest. Start the transfer once.

   ```sh
   python3 tools/otafix_secure_ble_dfu_test.py --rak4631-battery \
     --address "$DFU_ADDRESS" --package rak4631-battery.zip --sha256 "$ZIP_SHA256" \
     --public-key rak4631-bench-public.pem
   ```

3. Keep USB unplugged. The sender checks the byte offset and CRC throughout
   the upload, reports `ERASE_BOUNDARY_CROSSED` after the second 4 KiB object,
   and reports `TRANSFER_CONFIRMED` after the final EXECUTE acknowledgment and
   disconnect. A preexisting upload or interrupted connection requires a fresh
   run. Confirm the installed application starts on battery by reading its
   expected version over its normal application interface or observing a
   distinctive startup message. Record that result alongside the transfer log.

`python3 test/rak4631_battery_dfu_test.py` runs the automated regression on a
computer. It transfers the same byte count through the sender and signed
firmware receiver, then compares simulated flash with the source image. Battery
power, the physical Bluetooth link, and application startup require the board
procedure above.

## Build and package

From a clean release tag, the board name is enough to select the standard
unsigned build. For example, build the Heltec T096 and package its application
for the Secure BLE service with these commands.

```sh
cmake -S . -B cmake-build-t096 -DBOARD=heltec_t096
cmake --build cmake-build-t096
python tools/generate_secure_dfu_test.py --board heltec_t096 \
  --application application.bin --output t096-secure.zip
```

For qualification on an untagged working tree, specify a test version.

```sh
cmake -S . -B cmake-build-secure-t096 -DBOARD=heltec_t096 \
  -DSECURE_DFU_TEST=ON -DMOTA_BOOTLOADER_TEST_BUILD=ON \
  -DMOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040709
cmake --build cmake-build-secure-t096

python tools/build_all.py --secure-dfu-test --test-version 0x02040709 \
  --build-root _build-secure-test --keep-build --jobs 3
```

Use the application built for that board and its configured SoftDevice. The
generator derives the stock board's S140 FWID and application base from the
checked-in SoftDevice image. Custom SoftDevice overrides are not inferred.
The ZIP uses STORE compression for compatibility with the Zephyr sender and
Nordic phone apps. It is not a Legacy BLE or serial-DFU package.

The board-name CRC32 is the Secure `hw_version` compatibility ID, except that
`wiscore_rak3401` retains `0x3401` for existing phone packages. USB VID/PIDs are
not used because some boards share them. Tests check all current IDs for
collisions, both SoftDevice versions and wrong-board rejection. These IDs are
not cryptographic authentication.

The identity-gated bench sender accepts `--board`, `--name`, `--address` and an
exact package `--sha256`. Defaults preserve the original RAK3401 lab invocation.
It does not enter DFU or infer permission to flash another device.

## Shared-code cleanup follow-up — 2026-09-12

All **27/27** Secure-only configurations now link on Windows and Linux with
Arm GNU 14.2.1, the same `0x02040709` test version and
`SOURCE_DATE_EPOCH=1789119612`. Their BIN, HEX, MBR HEX and MBR UF2 files match
byte-for-byte: **108/108 artifact hashes** agree.

| Board | Before (bytes) | After (bytes) | Saved | Free |
| --- | ---: | ---: | ---: | ---: |
| SD MeshTower | 41,317 | 40,745 | 572 | 39 |
| T096 | 40,747 | 40,287 | 460 | 497 |
| T114 | 41,148 | 40,656 | 492 | 128 |

The fresh SD baseline measured 41,317 bytes, four more than the earlier report
below. This comparison uses the fresh before/after linker maps, including the
initialized-data load image. The 40,784-byte limit, CF2/manifest locations,
bootloader origin, RAM layout and enabled features did not change.

**The requested 1–2 KiB savings target has not been reached.** SD MeshTower
now fits, but 39 bytes is not a useful growth margin or a release qualification.
No feature shedding, buffer-size reduction or larger flash envelope was used.

The retained changes share CRC-32 and inherited-watchdog reload implementations,
share the mOTA streaming SHA loop while keeping live-flash reads distinct from
staging, simplify SHA padding/length serialization, and selectively outline
SHA initialization, object transitions, UF2 dispatch and board initialization.
Broad inlining/compiler experiments and individually larger variants were
discarded; global compiler flags and vendor submodule revisions are unchanged.

Validation for this follow-up:

- Full Linux `make -B check` with native C harnesses rebuilt under ASan/UBSan:
  pass. Includes internal/SD/QSPI apply, hybrid handoff, flash readback, malformed
  images, UF2 state and recovery policy tests.
- Shared-helper tests (5), Secure protocol tests (15) and BLE adapter tests (17):
  pass on Windows and again with instrumented production code on Linux.
  Independent CRC/SHA oracles cover unaligned input, chunk/padding boundaries,
  64-bit length encoding, masked-CRC edge cases and every watchdog channel mask.
- Normal Legacy control builds for SD MeshTower/T096/T114 also fit on both
  systems; their BIN hashes match. Free space is 368/826/457 bytes respectively.
- No hardware flashing or fresh hardware qualification was performed for this
  cleanup. Earlier hardware results below apply to the earlier image, not this
  newly linked image.

## Initial fit results, before shared-code cleanup — 2026-09-12

Arm GNU 14.2.1, CMake MinSizeRel, test version `0x02040709`, source base `8f55f28`
plus the accompanying changes. `SOURCE_DATE_EPOCH=1789119612` was identical on
Windows and Linux. All 27 configurations were attempted on both systems;
24 linked successfully and their BIN, HEX, MBR HEX and UF2 hashes matched exactly.

Flash below includes initialized data as well as code/read-only data. The
linker's printed `FLASH Used Size` omits the data load image and must not be
used by itself to decide whether a nearly-full image fits. The fixed executable
limit is **40,784 bytes**; no CF2/manifest boundary or bootloader origin moved.

| Board | Executable flash (bytes) | Remaining (bytes) |
| --- | ---: | ---: |
| gat562 | 40236 | 548 |
| heltec_mesh_pocket | 39986 | 798 |
| heltec_mesh_tower_v2 | 40185 | 599 |
| heltec_t096 | 40747 | 37 |
| heltec_t1 | 40746 | 38 |
| keepteen_lt1 | 39985 | 799 |
| lilygo_techo | 40544 | 240 |
| minewsemi_mx25le01 | 40073 | 711 |
| pca10056 | 40560 | 224 |
| promicro_nrf52840 | 40095 | 689 |
| sensecap_solar_p1 | 40448 | 336 |
| t1000_e | 39963 | 821 |
| thinknode_m1 | 40444 | 340 |
| thinknode_m3 | 39979 | 805 |
| thinknode_m6 | 40460 | 324 |
| wio_tracker_l1 | 40400 | 384 |
| wiscore_rak3401 | 40115 | 669 |
| wiscore_rak3401_rak13302_w25q16 | 40628 | 156 |
| wiscore_rak4631_board | 40243 | 541 |
| wiscore_rak4631_board_rak15001_slot_c | 40732 | 52 |
| wiscore_rak4631_w25q16 | 40708 | 76 |
| wismesh_tag | 40238 | 546 |
| xiao_nrf52840_ble | 40689 | 95 |
| xiao_nrf52840_ble_sense | 40695 | 89 |

Not fitting yet (including the initialized data load):

| Board | Required flash (bytes) | Over limit (bytes) |
| --- | ---: | ---: |
| lilygo_techo_lite | 40788 | 4 |
| heltec_t114 | 41148 | 364 |
| heltec_mesh_tower_v2_sdcard | 41313 | 529 |

Do not flash failed/partial builds or treat these results as an all-board release.
The very small margins on several successful boards also warrant more room
before production. Omitting serial/CDC DFU from the test profile is a possible
next tradeoff, but has not been implemented or silently selected.

The code-size reductions bound LTO inlining at the protocol interfaces, use
direct little-endian receipt stores and check fixed canonical protobuf wrapper
and SHA-256 prefixes without repeated general-purpose parsing. SHA-256, CRC,
offset checks, flash-error latching, receipt queues and final-EXECUTE activation
guards remain in place.

## Validation

- All 61 host protocol, BLE adapter, sender and target/package tests pass on
  Windows and Linux; the six all-board build-helper tests pass on Windows.
- The complete existing Linux `make -C test check` suite passed; the 56 core,
  adapter and sender tests also passed with AddressSanitizer/UBSan.
- Linux Make compiled and packaged the Secure RAK3401 profile as well as the
  CMake matrix above. Make and CMake are separate build products; only the
  Windows/Linux CMake products are claimed byte-identical.
- The unchanged Legacy T096 and T114 control profiles both compiled. The
  build-profile mock harness requires symlink privileges unavailable on this
  Windows host; its eight tests passed on Linux instead.

## Automatic Legacy retry on RAK3401 Auto

On December 19, 2026, the MercerWoodMesh Pi tested the post-2.4.20 build
`0x020414FE` over Bluetooth. For each ZIP, it sent the 14-byte Legacy init
packet to Secure DFU, received `60 04 05` and disconnected. SWD readback
confirmed that the entire 1 MiB of flash was unchanged after each rejection.
The next connection to the same address offered Legacy DFU alone. Both
applications booted and matched their ZIP payloads byte for byte over SWD.

| Application | Bytes verified | Time from retry scan to disconnect |
| --- | ---: | ---: |
| MeshCore RAK3401 unified Full repeater `d63a64a0` | 696,884 | 165 s |
| Meshtastic RAK3401 1W `2.8.3.65961e2` | 739,112 | 176 s |

The Pi used 20-byte packets. In a separate retry without the SWD readback
pause, it found the radio 0.92 seconds after disconnect and connected to
Legacy DFU after 1.53 seconds. Nordic's Android service selection was
tested separately on a host JVM. No phone was connected during the hardware test.

## MercerWoodMesh Pi hardware results

The SWD-connected RAK3401 was identity-checked before programming. Only its
`0xF4000..0xFE000` bootloader region was replaced, then read back independently.
The installed 40,960-byte Secure09 image has SHA-256
`43f61fc6de13adb4849edc74b1bfab721e75cb1f8c81207acd86cfebf41610a4`.
The existing independently qualified Pi BLE sender drove the actual receiver;
these tests did not simulate the bootloader's state machine.

Passed on this physical board:

- Secure FE59 advertised/discovered; the Legacy BLE DFU service was absent.
- Wrong-board metadata rejected before erase/write; full flash remained identical.
- Correct metadata with deliberately corrupted payload rejected at final SHA-256
  verification; new CREATE requests stayed blocked until reset.
- A partial 820-byte transfer was measured by SELECT/CRC, then reset through the
  debugging wires. Both command and data offsets returned to zero.
- The real 617,216-byte application upload was disconnected at byte **228,123**.
  Reconnection reported exactly that offset and CRC `D0E8D281`, then continued.
- After every image byte had arrived, the sender deliberately omitted the final
  DATA EXECUTE and disconnected. Reconnection reported offset **617,216** and CRC
  `73F578E7`; it sent **zero** DATA bytes, re-executed and received confirmation.
- Independent final SWD readback matched the full original application and the
  new bootloader. MBR, SoftDevice, filesystem, MBR parameters and UICR were
  unchanged. The original companion application booted with its original name
  and radio configuration.

The RAK3401 is left running that original application with the Secure09 test
bootloader installed. The paused MQTT bridge and ModemManager services were
restored. The unrelated memory-soak service remained active. Private flash/UICR
captures stay on the Pi; no keys or full-node captures are included here.

Two harness-only issues were corrected during the run: ownership of root-created
SWD captures, and consuming a queued PRN receipt as an explicit checksum reply.
The latter reset case was rerun with an independently measured pre-reset cursor;
the failed harness attempt is not counted as a passing test.

This is hardware evidence for **RAK3401**, not hardware certification of the
other 26 boards. No new phone-app test or LoRa mOTA transfer was performed in
this run. Reset loses resume state by design; no cross-power-cycle resume is
claimed. Three oversized configurations still block an all-board release.
