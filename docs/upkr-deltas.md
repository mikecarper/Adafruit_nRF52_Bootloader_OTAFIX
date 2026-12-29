# Upkr deltas for OTAFIX

All packed nRF52840 board profiles support signed or unsigned Upkr in-place application
deltas (codec 3). The bootloader reads the same frames from internal flash,
retained RAM, SD or QSPI. The selected board and application must already
support the storage medium. This feature does not require an S140 loan.

Install a compatible MeshCore receiver using an ordinary update first.
Check for bit 3 in the `ota self` codec mask (normally `0xd`). An older
app can display its loader's mask even if the app cannot handle codec 3.
Use codec 2 with older receivers or OTAFIX 2.4.23. The SD06 S140 storage
extension covers all standard boards in 2.4.25. It requires
a paired receiver reporting `MCRFPK06` in `ota resident`.

On these SD06 boards, a complete Upkr `.mota` of at most 4096 bytes fits
in the last staging page. With S140 compressed, the loader preserves that
page for an approved update on a software reset, then restores S140 on
the next boot. Larger SD06 deltas use the hybrid flash and RAM handoff.
On loaders without the single-page fix, leave S140 intact for small deltas.

Use the nRF52 Upkr revision in [requirements-packed.txt](../tools/requirements-packed.txt)
on the packaging host. With the corresponding motatool build, select
`--patch-type in-place-upkr` and supply the same base and target as for
`in-place`. If signing, use the same trusted key. Both images must carry
nRF52 layout records and matching hardware and target IDs. Size against
live staging estimates. SD06 limits including EndF are 696 KiB
for S140 6.1.1 and 688 KiB for 7.3.0. Compression
depends on the two images. Check the full file size for staging. To minimize
radio packets, compare the number of DATA fragments, requests, proofs and
manifest packets for each candidate. The 2 KiB transport encoder can send
already-compressed blocks verbatim.

## RAK4631 compression results

We compared 24 complete LoRa repeater images. After each simulated update,
the OTAFIX host test reconstructed the target image byte for byte. Every
target includes a LoRa updater. These are size comparisons only. We did
not boot these pairs on hardware or transmit them over LoRa. Older
receivers predate Upkr, and some packages exceed internal storage.

**The tables measure the size of the package stored on the receiver.**
The delta stays compressed in the `.mota` file. OTAFIX checks every frame
before changing the application, then decodes one frame at a time as it
applies the delta in place. The nRF52 uses two 4 KiB buffers for this step.

Sizes include the `.mota` header, block hashes and trailer. The ratio is
the ordinary in-place delta size (codec 2) divided by the Upkr delta size
(codec 3). LoRa transport compression works separately on radio blocks.
It can reduce airtime without changing these stored sizes.

### Recent builds

The [README](../README.md) compares [667cd0b30](https://github.com/mikecarper/MeshCore/commit/667cd0b3015b3974ad603fe208955c562ef7a4ba) to [b34a4fdea](https://github.com/mikecarper/MeshCore/commit/b34a4fdea8275b0e33033830b36c601f068eee23).
Both revisions report 1.19.0. To see what splitting the same change does,
we also tested [f9cd299cb](https://github.com/mikecarper/MeshCore/commit/f9cd299cbfd6cb4a612d95e9da8e1a8500fbabb9) as an intermediate build. Each leg uses a
complete application of the same profile, with S140 intact.

| Upkr packages | Full | Reduced sensors | SD06 |
| --- | ---: | ---: | ---: |
| Direct | 30,928 B | 24,465 B | 11,276 B |
| First leg | 11,602 B | 11,351 B | 11,269 B |
| Second leg | 30,441 B | 24,535 B | 312 B |
| Both legs combined | 42,043 B | 35,886 B | 11,581 B |

Splitting the reduced-sensor update increased the total by 11,421 bytes.
The second Upkr file alone was 70 bytes larger than the direct update.

### Historical builds

Each entry shows **plain to Upkr in KiB (ratio, saved)**. The target
marked `b34a4fdea` is the local build above. The first row changes from
the original 1.16.05 repeater target to the reduced-sensor target.
The 1.15.0 image lacked a LoRa receiver, so it is excluded.

| MeshCore versions | Full | Reduced sensors |
| --- | ---: | ---: |
| 1.16.05 to 1.17.01 | - | 335.1 to 225.9 (1.48x, 32.6%) |
| 1.17.01 to 1.17.1.9 | - | 445.4 to 324.0 (1.37x, 27.3%) |
| 1.17.1.9 to 1.18.0.1 | 413.4 to 279.4 (1.48x, 32.4%) | 408.7 to 279.3 (1.46x, 31.7%) |
| 1.18.0.1 to 1.18.0.2 | 359.3 to 221.4 (1.62x, 38.4%) | 404.4 to 263.2 (1.54x, 34.9%) |
| 1.18.0.2 to 1.19.0.1 | 413.3 to 249.2 (1.66x, 39.7%) | 387.2 to 234.2 (1.65x, 39.5%) |
| 1.19.0.1 to 1.19.0.2 | 526.9 to 384.3 (1.37x, 27.1%) | 320.6 to 192.8 (1.66x, 39.9%) |
| 1.19.0.2 to b34a4fdea | 394.6 to 267.2 (1.48x, 32.3%) | 488.3 to 355.8 (1.37x, 27.1%) |
| 1.17.1.9 to b34a4fdea | 604.7 to 447.9 (1.35x, 25.9%) | 571.5 to 422.6 (1.35x, 26.1%) |
| 1.18.0.2 to b34a4fdea | 586.0 to 434.5 (1.35x, 25.9%) | 547.4 to 402.9 (1.36x, 26.4%) |

[All 39 comparisons, byte counts, firmware links and image hashes](rak4631-upkr-sizes.csv)

The reduced-sensor jump from 1.18.0.2 to `b34a4fdea` still takes 402.9 KiB
with Upkr. The in-place patch stores 62.9% of the target as literal bytes
before compression. The 1.19.0.1 and 1.19.0.2 intermediates leave second
legs of 393.0 and 355.8 KiB respectively. Neither fits even a hypothetical
276 KiB internal budget with S140 compressed. That estimate includes
112 KiB of flash, 64 KiB of retained RAM, up to 32 KiB of reusable pages
and 68 KiB from compressing S140. Only the paired SD06 receiver can
use that last 68 KiB. Check the receiver's reported storage before
planning a transfer.

### How we measured

We used the [motatool encoder](https://github.com/mikecarper/motatool/tree/52cb756d42dd62627e86f5ec37328915f3ca6f9d)
with the minimum whole-page workspace, 4 KiB segments, `upkr --nrf52 -4`
and 2 KiB mOTA blocks. For older layouts, we ran the encoder directly
and assembled the same unsigned containers with MeshCore motalib.
We verified both packages with motatool, simulated application with
OTAFIX and independently applied the plain patches with detools 0.53.0.
External staging in the simulator allows an oversized patch to be measured.

We used published firmware ZIPs for [1.16.05](https://github.com/mikecarper/MeshCore/releases/tag/v1.16.05-halo-keymind-dev-a45c43f2),
[1.17.01](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-v1.17.01-halo-keymind-cascade-dev-da7bfcf2),
[1.17.1.9](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-v1.17.1.9-halo-keymind-cascade-dev-88c85108),
[1.18.0.1](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-v1.18.0.1-halo-keymind-cascade-dev-03214a16),
[1.18.0.2](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-2-v1.18.0.2-halo-keymind-cascade-dev-a723af94),
[1.19.0.1](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-2-v1.19.0.1-halo-keymind-cascade-dev-d63a64a0)
and [1.19.0.2](https://github.com/mikecarper/MeshCore/releases/tag/lora-ota-v1.19.0.2-halo-keymind-cascade-dev-86ece2b4). Full uses
`RAK_4631_repeater_unified_lora_ota`. Reduced sensors uses
`RAK_4631_repeater_lora_ota_no_external_sensors` from 1.17.01 onward.
SD06 uses `RAK_4631_repeater_sd06`. Local builds passed the RAM budget
checks and the application bytes matched between HEX and DFU ZIP.

## Stored format

Application format 2, signed or unsigned delta, codec 3. The detools in-place CRLE
header (0x12 and its five sizes) stays readable. The rest is framed as follows.

1. A little-endian uint32 gives the original CRLE body length, 1 to 1048576 bytes.
2. Each frame starts with a little-endian uint16 stored length. The decoded
   length is the smaller of 4096 and the remaining body length. A stored
   length equal to the decoded length means raw bytes. A shorter nonzero
   length means one complete Upkr `--nrf52` stream without Thumb filtering.
3. The last frame ends exactly at the payload boundary. The payload size,
   block leaves, Merkle root and manifest describe the stored bytes.
   The target hash still describes the reconstructed firmware. Radio
   DEFLATE remains independent of this format.

MeshCore verifies the package (and its signature when signed) before approval. OTAFIX validates
the base and workspace, then decodes every frame before invalidating the
application. It replays frames into the in-place decoder using two 4 KiB
buffers outside retained staging memory. S140 backup and restore use the
existing SD06 path. An interruption during application rewrite can still
require DFU recovery.

Run `python3 test/upkr_delta_test.py` for signed and unsigned internal, SD and QSPI host
simulations, including malformed final frames and ordinary RAK3401 NOR. To exercise
an actual motatool pair of 696 KiB images, place them in one directory as
`app1.bin` and `app2.bin`. Pass that directory as `--pack` to
`test/s140_pack_test.py --standard --board rak3401 --delta update.mota`
or select `--board t096`. The simulator models receiver approval. Verify
the signer and container separately before a hardware test.
