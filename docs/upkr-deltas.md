# Upkr deltas for OTAFIX

All packed nRF52840 board profiles support signed or unsigned Upkr in-place application
deltas (codec 3). The bootloader reads the same frames from internal flash,
retained RAM, SD or QSPI. The selected board and application must already
support the storage medium. This feature does not require an S140 loan.

Install a compatible MeshCore receiver using an ordinary update first.
Check for bit 3 in the `ota self` codec mask (normally `0xd`). An older
app can display its loader's mask even if the app cannot handle codec 3.
Use codec 2 with older receivers or OTAFIX 2.4.23. The SD06 S140 storage
extension is still specific to RAK3401 Auto and Heltec T096. It requires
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
live staging estimates. The usual SD06
maximum application size of 696 KiB including EndF still applies. Compression
depends on the two images. Check the full file size for staging. To minimize
radio packets, compare the number of DATA fragments, requests, proofs and
manifest packets for each candidate. The 2 KiB transport encoder can send
already-compressed blocks verbatim.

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
