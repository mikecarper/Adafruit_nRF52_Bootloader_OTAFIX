# Signed Upkr deltas for OTAFIX 2.4.24 development builds

Use this optional format with a matching SD06 MeshCore repeater on RAK3401
Auto (target `5A340120`) or Heltec T096 (`5A009620`). Check for `MCRFPK06`
in `ota resident` and bit 3 in the `ota self` codec mask (normally `0xd`).
Both the installed application and bootloader must support codec 3.
Use an ordinary signed in-place update to install a compatible receiver
first. OTAFIX 2.4.23 accepts ordinary codec 2 deltas.

Use the nRF52 Upkr revision in [requirements-packed.txt](../tools/requirements-packed.txt)
on the packaging host. With the corresponding motatool build, select
`--patch-type in-place-upkr` and supply the same base, target and signing key
as for `in-place`. Size against live staging estimates. The usual SD06
maximum application size of 696 KiB including EndF still applies. Compression
depends on the two images. Compare complete container lengths before sending.

## Stored format

Application format 2, signed delta, codec 3. The detools in-place CRLE
header (0x12 and its five sizes) stays readable. The rest is framed as follows.

1. A little-endian uint32 gives the original CRLE body length, 1 to 1048576 bytes.
2. Each frame starts with a little-endian uint16 stored length. The decoded
   length is the smaller of 4096 and the remaining body length. A stored
   length equal to the decoded length means raw bytes. A shorter nonzero
   length means one complete Upkr `--nrf52` stream without Thumb filtering.
3. The last frame ends exactly at the payload boundary. The payload size,
   block leaves, Merkle root and signed manifest describe the stored bytes.
   The target hash still describes the reconstructed firmware. Radio
   DEFLATE remains independent of this format.

MeshCore verifies the signed package before approval. OTAFIX validates
the base and workspace, then decodes every frame before invalidating the
application. It replays frames into the in-place decoder using two 4 KiB
buffers outside retained staging memory. S140 backup and restore use the
existing SD06 path. An interruption during application rewrite can still
require DFU recovery.

Run `python3 test/upkr_delta_test.py` for the host simulation. To exercise
an actual motatool pair of 696 KiB images, place them in one directory as
`app1.bin` and `app2.bin`. Pass that directory as `--pack` to
`test/s140_pack_test.py --standard --board rak3401 --delta update.mota`
or select `--board t096`. The simulator models receiver approval. Verify
the signer and container separately before a hardware test.
