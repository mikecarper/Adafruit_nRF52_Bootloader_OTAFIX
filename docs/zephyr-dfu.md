# Independent Companion recovery

The experimental RAK3401, Heltec T096, GAT562 30S and MeshTower V2 SD
loaders build with the `examples/zephyr_rak3401/zdfu` project in MeshCore.
See its `README-signed.md` for physical test coverage. Use its
`build_set.py` and keep each matched set together. The tool creates
per-board configuration headers and runs Make with the GP37 field
packaging flags, board ID and explicit test versions. The header selects
`MOTA_ZDFU` in place of the GP37 repeater policy. No released loader
recognizes this format. Use only a test board with working USB recovery.

The MBR and 40 KiB loader remain at their usual addresses. Legacy DFU
with S140 can install the preview loader and then an application package
containing the Zephyr receiver. A verified full package in the app slot
is the durable source for the copy in either direction. On restart,
`src/ota_zdfu.inc` checks the entire source before changing any low
pages, skips pages that already match and checks the destination digest.
No transfer or recovery metadata is stored in Companion settings.

The loader exports an uncompressed `MCZBL001MCZDFU01` descriptor with
the receiver page count and SHA-256 digests of the receiver, native
application and optional exact successor. Legacy DFU runs only with
the original verified S140. With Zephyr resident the loader starts
the receiver on a Secure DFU request or invalid app hash. USB DFU
remains available through an explicit wired recovery request.

The receiver stages a loader at 0xc8000-0xd1fff without touching the
active application or Bluetooth NVS. Preview.3 accepts a software reset
with marker 0x63 only for the exact pinned preview.4 digest and adequate
power. The MBR performs the bootloader copy. Preview.4 has no successor
pin. The return package restores S140 and requests Legacy DFU for
reinstallation of the original application before reverting the loader.
Use separate matched builds for production qualification. This test
chain does not authorize arbitrary future releases.

Run `python3 test/zdfu_transition_test.py` for simulated power cuts,
write failures, bad layouts and the authorized MBR handoff. The actual
Bluetooth service, flash writer and transport tests live with MeshCore.

## Signed MCZDFU02 profile

The matching MeshCore checkout includes
`examples/zephyr_rak3401/zdfu/README-signed.md` with build instructions.
The original MCZDFU01 set remains separate. In MCZDFU02 the descriptor
contains the page count, SHA-256 of the padded receiver and SHA-256 of
its public key (P-256 X and Y, 32 bytes each in big-endian order).
The previously reserved successor digest field stays zero.

The build pins a Thumb verifier address inside the receiver and checks
its bounds at compile time. Only call this address after validating the
entire receiver on this boot. Its ABI is
`uint32_t verify(bool loader, uint8_t expected_sha256[32])`. It runs on
the loader stack before Zephyr initialization and returns zero or the
authenticated image length. OTAFIX checks length, range and actual image
SHA-256. The receiver verifies the signed Nordic init command, image
type, device and vectors. For a loader it also checks the board-bound
BLMF, BLM2, a strictly newer version and matching receiver descriptor.

The 640 KiB application ends at or below 0xc6000. Independent records
at 0xc6000 and 0xc7000 hold the app and staged loader commands. Each
contains a 32-bit little-endian length and at most 256 command bytes.
The 40 KiB loader stage, MBR handoff, migration capsules, S140 and
physical USB recovery rules remain unchanged. Only the independent
receiver requires signed commands. The initial Legacy installation
still requires trusted board-specific files.
