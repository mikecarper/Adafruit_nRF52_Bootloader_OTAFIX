# Signing OTAFIX bootloader mOTA packages

Use the signed `OTAFIX-<version>-bootloader-mota.zip` bundle from the
[latest stable release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/latest).
Replace the example version in the commands below with your downloaded
version. The [2.4.21 notes](release-2.4.21.md) record the supported profiles
and outstanding RAK15002/NOR interruption checks for that release.

Bootloader `.mota` files are privileged format-3 packages. They must contain a
full, exact-board 40 KiB bootloader image and a valid Ed25519 signature from a
key trusted by the running MeshCore application. Ordinary UF2, serial/BLE DFU,
and SWD installation do not use this mOTA signer.

## Official OTAFIX release key

The official OTAFIX release signing public key is:

```text
272564CC588D3D122285A15E6E2566D2ABE7177BB7EA1D1E41B23B29F0F85D2D
```

Add it once from the MeshCore device console:

```text
ota key add 272564CC588D3D122285A15E6E2566D2ABE7177BB7EA1D1E41B23B29F0F85D2D
ota key
```

The second command lists the trusted keys so the addition can be confirmed.
Only the public key is distributed. The official private key is stored outside
the source tree and in the repository's release-only GitHub Actions secret.

The **released 2.4.8/2.4.9** adaptive RAK3401 and RAK4631 profiles
(`*_AUTO_DFU`, ABI 2) do not support bootloader mOTA. They lock
`0xF4000..0x100000` before starting the application, including the MBR parameter
page at `0xFE000`. A physical RAK3401 test confirmed an MBR bus fault with the
installed bootloader unchanged. These installed identities require the
[local recovery bridge](recovery-allow-all.md) to change to the new compatible
identity.

The **OTAFIX 2.4.21 normal compatible RAK images** support signed bootloader
mOTA and retain `3401_DFU` / `4631_DFU`, ABI 3, and storage flags `0A`.
Existing standard board devices can install them as ordinary signed bootloader
updates, without a migration bridge. There is one normal `*_auto` image per
physical RAK model. Updated unified applications detect optional external NOR
through a separate capability record; bootloader packages always stage
internally. See the [2.4.21 release notes](release-2.4.21.md) and
[hardware qualification](hardware-qualification-2.4.10-rak-auto.md).
The repaired adaptive `R_` recovery builds accept signed bootloader `.mota`
packages for their exact historical `*_AUTO_DFU` identities after they have
been installed locally. They cannot use normal `*_DFU` packages to migrate
identity over LoRa.

All curated profiles support application deltas. Full **application** `.mota`
images require external NOR or microSD; internal-only staging, including the
adaptive RAK fallback, supports deltas only. The retained RAM arena increases
delta capacity without enabling internal full application installs. See the
[complete board feature audit](update-feature-audit.md) for the released matrix
and the storage and transport limits.

MeshCore 1.17.1.5's lean LoRa
target and 1.17.1.7's unified target have different mOTA target IDs. Use an
exact-base delta for lean-to-lean LoRa upgrades only when it fits staging.
An exact-base delta from the published `26303793` 1.17.1.5 lean image to
the `2d03e098` 1.17.1.7 lean image exceeds the authenticated hybrid flash/RAM
staging area. Use local application UF2 or DFU for that version jump and when
changing to the unified target.

The SWD trace and restoration checks are in
[the adaptive RAK hardware result](rak-adaptive-recovery-hardware-20260927.md).

After trusting the key, use MeshCore's explicit bootloader flow:

```text
ota pull <MID8> flash
# Wait until ota status reports that the download is ready.
ota bootloader
ota bootloader install <MID8> <HASH16>
```

Copy `MID8` and `HASH16` from the device output. A bootloader package is never
automatically installed. Verify the exact physical board and storage profile;
the current combined `heltec_mesh_tower_v2_sdcard` image preserves the
SD-primary contract. Historical internal-only `heltec_mesh_tower_v2` units
need a one-time local migration; their shared target ID does not authorize a
cross-profile LoRa update. See [MeshTower migration](meshtower-dual-storage.md).

The official bundle includes the `gat562` selector for the GAT562 30S Kit,
Mesh Tracker Pro, EVB Pro / 30S Pod, and Solar Relay carriers. It uses board ID
`0x239A0029`, device name `GAT562_DFU`, hardware ID
`NRF_BL_239A0029_GAT562_DFU`, derived package target `0xD50D2D44`, and the
internal `0x0A` storage profile. Its qualified image uses S140 6.1.1 (family
140, FWID `0x00B6`, application base `0x00026000`, and layout ABI 1). Do not
use it for the GAT562 Mesh Watch 13; that carrier has populated QSPI flash and
requires a separate exact profile.

Older GAT562 installations that still report the legacy `4631_DFU` identity
cannot accept this package remotely: exact identity matching deliberately
prevents a bootloader package from changing board identity. Migrate once with
the exact GAT562 bootloader through local USB/BLE DFU or SWD. After that
GAT562-bound bootloader reports `GAT562_DFU`, later signed `gat562` packages can
use the remote bootloader-update flow.

## Menu-driven release check and LoRa update

`tools/otafix_mota_update.py` reads `get bootloader.ver` and `ota bootloader`
from a directly connected MeshCore target, queries the latest GitHub release,
and reports whether an update is needed. Its install menu downloads the signed
bundle, verifies GitHub and package SHA-256 digests, requires the pinned
official signer, selects by the bootloader's exact target identity and storage
capability, and runs the explicit LoRa bootloader workflow.

Install `meshcli`, `motatool`, and PySerial first. Then run:

```bash
python3 -m pip install --user pyserial
python3 tools/otafix_mota_update.py
```

For the current Android app, use the separate
[MeshCore Open 9.5.5 RC2 release](https://github.com/mikecarper/meshcore-open/releases/tag/v9.5.5-rc.2).
From OTAFIX 2.4.9 onward, releases do not bundle the app or the field kit.

OTAFIX 2.4.6 also publishes
`GAT562-OTAFIX-2.4.6-LoRa-field-kit.zip`. That archive is a phone-driven field
kit for the exact `gat562` profile: Android talks over encrypted Bluetooth to
a local Full Companion, which serves the signed package to the remote GAT562
over LoRa. The kit includes builds for either a XIAO nRF52840 plus Wio-SX1262
or a second GAT562 30S Mesh Kit. The file remains on the phone, so neither
source uses external storage; the XIAO's 2 MB external flash is not part of the
transfer. The remote GAT562 is not connected by USB. The archive also contains
the official key, manifest, checksums, and a GAT562 30S LoRa-OTA receiver
application for pre-deployment or recovery.

The target must report board `239A0029`, target `D50D2D44`, name
`GAT562_DFU`, ABI 3, and capability `0A`. Stop for legacy `4631_DFU`, any other
target, or a GAT562 Mesh Watch 13. The archive's `README.txt` contains the full
direct and routed phone recipe with the exact release MID and image hash. The
app refuses a bootloader install unless the remote staged values exactly match
the locally validated package.

For other boards, or when assembling a separate offline kit, the updater can
use a previously downloaded official bundle without querying GitHub. Direct
serial mode removes the `meshcli` dependency but still requires PySerial:

```bash
python3 tools/otafix_mota_update.py \
  --direct-serial \
  --release-bundle OTAFIX-2.4.21-bootloader-mota.zip \
  --motatool /path/to/motatool
```

The default interactive flow asks for the target serial port, update action,
LoRa source, RF hop count, and bandwidth. It keeps frequency `909.950 MHz` and
SF5 unless they are overridden. A non-interactive version check is also
available:

For a Companion source, the updater resets the shared USB stream through
Binary mode before entering the text terminal, so it works with both older
Binary-first firmware and current ASCII-first Full Companion firmware. It does
not report the seeder as running until the source answers the initial `COUNT`
request. An attachment error or a source owned by another transport fails
before catalog discovery begins.

```bash
python3 tools/otafix_mota_update.py \
  --target-serial /dev/serial/by-id/TARGET \
  --check-only
```

Pin the source and radio choices when desired:

```bash
python3 tools/otafix_mota_update.py \
  --target-serial /dev/serial/by-id/TARGET \
  --source-serial /dev/serial/by-id/SOURCE \
  --source-mode companion \
  --frequency 909.950 --sf 5 --bandwidth 500 --hops 1
```

The bandwidth menu offers 500, 250, 125, and 62.5 kHz. These conservative
end-to-end estimates include discovery, the 41,330-byte transfer, verification,
apply, and reboot. The BW500/SF5 one-hop baseline is grounded in four physical
2.4.2-to-2.4.3 runs that transferred in 67 to 89 seconds; narrower bandwidths
and additional hops are scaled estimates rather than guarantees.

| RF hops | BW500 | BW250 | BW125 | BW62.5 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1m45s-3m10s | 2m50s-4m50s | 5m00s-8m10s | 9m20s-14m50s |
| 2 | 2m34s-4m25s | 4m28s-7m20s | 8m15s-13m10s | 15m50s-24m50s |
| 3 | 3m23s-5m40s | 6m05s-9m50s | 11m30s-18m10s | 22m20s-34m50s |
| 4 | 4m12s-6m55s | 7m43s-12m20s | 14m45s-23m10s | 28m50s-44m50s |

Frequency, bandwidth, and transmit power must be legal at the operating
location. Every intermediate relay must already be on the same TempRadio tuple;
the script controls only the selected source and directly connected target.
Use `--temp-radio frequency,bw,sf,cr,minutes` only when the complete tuple must
be overridden.

The updater never chooses by a similar product name and never invents the
privileged install confirmation. It parses MID and hash from the device after
download and requires them to match the independently verified release
manifest. Success requires the new version, unchanged target identity,
`blup:C8`, and cleared staging after reboot.

## Create a key for a custom OTAFIX variant

Use the same commit from `mikecarper/motatool` main as MeshCore and the
OTAFIX release workflow. Build the tool and create a private Ed25519 keypair.

```bash
git clone https://github.com/mikecarper/motatool.git
cd motatool
git checkout 52cb756d42dd62627e86f5ec37328915f3ca6f9d
cargo build --release --locked
umask 077
./target/release/motatool keygen --out custom-otafix.key
chmod 600 custom-otafix.key
```

This writes:

- `custom-otafix.key`: the private 32-byte signing seed. Keep it secret, back
  it up securely, and never place it in firmware, a release, or source control.
- `custom-otafix.key.pub`: the public key. Distribute this file and add its
  hexadecimal value to each target device with `ota key add`.

Build one exact-board package from the immutable release HEX:

```bash
./target/release/motatool build-bootloader \
  --fw heltec_t114_bootloader-v0.11.0-OTAFIX2.4.21_s140_6.1.1.hex \
  --board heltec_t114 \
  --sign custom-otafix.key \
  --fw-version 2.4.21.255 \
  --out update-heltec_t114_bootloader-v0.11.0-OTAFIX2.4.21.mota

./target/release/motatool verify \
  update-heltec_t114_bootloader-v0.11.0-OTAFIX2.4.21.mota \
  --pub custom-otafix.key.pub
```

The version is derived from the embedded BLM2 metadata. `--fw-version` is only
an assertion and a mismatch is rejected. A stable `X.Y.Z` release uses channel
255; preview `N` uses channel `N`.

A custom board identity or storage profile must also be added to the qualified
inventories in motatool and MeshCore. Merely choosing a similar existing board
is unsafe and is rejected by the board-bound manifest checks.

## Automated official release bundle

The release workflow supplies its protected signing secret to the release-only
packaging job. The local equivalent is:

```bash
python3 tools/build_bootloader_mota_release.py \
  --artifacts-dir _release \
  --output-dir _mota-release \
  --motatool /path/to/motatool \
  --sign-key /secure/path/otafix-release.key \
  --public-key tools/otafix_mota_release.pub \
  --tag v0.11.0-OTAFIX2.4.21
```

The builder creates and verifies all qualified packages, requires the signer to
match the published public key, writes an inventory and SHA-256 checksums, and
produces one release ZIP. The private key is never copied into that output.
