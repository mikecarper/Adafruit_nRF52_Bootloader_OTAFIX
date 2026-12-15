# Supported Boards

The [OTAFIX 2.4.16 release](https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/releases/tag/v0.11.0-OTAFIX2.4.16)
provides 23 normal profiles, including MeshTracker X1 and the shared Wio
Tracker L1 profile. Use the [download manifest](docs/bootloader-download-manifest.md)
for exact files and checksums. The recovery archive contains 28 profiles.
Ten source ports, including Heltec RC52 and ThinkNode M4, await hardware
qualification. See the [release notes](docs/release-2.4.16.md) for test coverage.

## Adafruit Boards

| Board | Name | VID PID | URL |
| --- | --- | --- | --- |

## 3rd Party Boards

| Board | Name | VID PID | URL |
| --- | --- | --- | --- |
| gat562 | MTools Tec GAT562 | 0x239A:0x0029 | https://github.com/gat-iot/GAT562-family |
| heltec_mesh_pocket | Heltec MeshPocket original, 5000 and 10000 mAh | 0x239A:0x0071 | https://heltec.org/project/mesh-pocket/ |
| heltec_mesh_tower_v2_sdcard | Heltec MeshTower V2, default combined SD/internal profile | 0x239A:0x0071 | https://heltec.org/project/meshtower/ |
| heltec_t096 | HT-n5262G | 0x239A:0x0071 | https://heltec.org/project/t096/ |
| heltec_t1 | Heltec Mesh Node T1 | 0x239A:0x0071 | https://heltec.org/project/mesh-node-t1/ |
| heltec_t114 | HT-n5262 | 0x239A:0x0071 | https://heltec.org/project/mesh-node-t114/ |
| keepteen_lt1 | Keepteen LT1 | 0x239A:0x00B3 | https://www.keepteen.com/ |
| lilygo_techo | LilyGo T-Echo and T-Echo Plus (Plus hardware test pending) | 0x239A:0x0029 | https://github.com/Xinyuan-LilyGO/LilyGo-T-Echo |
| lilygo_techo_lite | LilyGo T-Echo Lite | 0x239A:0x00DA | https://lilygo.cc/products/t-echo-lite |
| meshtracker_x1 | Seeed MeshTracker X1, internal staging | 0x2886:0x0057 | https://wiki.seeedstudio.com/sensecap_meshtracker_x1_meshcore/ |
| minewsemi_mx25le01 | MinewSemi MX25LE01 dev board (ME25LS01-4Y10TD), with or without external e-paper (e-paper carrier test pending) | 0x239A:0x0029 | https://www.minewsemi.com |
| pca10056 | Nordic nRF52840 DK | 0x239A:0x00DA | https://www.nordicsemi.com/Products/Development-hardware/nRF52840-DK |
| promicro_nrf52840 | ProMicro NRF52840 | 0x239A:0x00B3 | https://www.nologo.tech/product/otherboard/NRF52840.html |
| sensecap_solar_p1 | Seeed SenseCAP Solar Node P1 and P1-Pro | 0x2886:0x0044 | https://wiki.seeedstudio.com/meshtastic_solar_node/ |
| t1000_e | Seeed T1000-E for Meshtastic | 0x2886:0x0057 | https://www.seeedstudio.com/SenseCAP-Card-Tracker-T1000-E-for-Meshtastic-p-5913.html |
| thinknode_m1 | ELECROW ThinkNodeM1 | 0x239A:0x00DA | https://www.elecrow.com |
| thinknode_m3 | ELECROW ThinkNode-M3 | 0x239A:0x00DA | https://www.elecrow.com |
| thinknode_m6 | ELECROW ThinkNodeM6 | 0x239A:0x00DA | https://www.elecrow.com |
| wio_tracker_l1 | Seeed Wio Tracker L1, Lite, Pro, E-Ink, and Pro 1W | 0x2886:0x1667 | https://wiki.seeedstudio.com/get_started_with_meshtastic_wio_tracker_l1/ |
| wiscore_rak3401_auto | WisBlock RAK3401, compatible adaptive internal/NOR | 0x239A:0x0029 | https://docs.rakwireless.com/product-categories/wisblock/rak3401/overview/ |
| wiscore_rak4631_auto | WisBlock RAK4631, compatible internal/NOR/RAK15002 application storage | 0x239A:0x0029 | https://docs.rakwireless.com/product-categories/wisblock/rak4631/overview/ |
| wismesh_tag | WisMesh Tag | 0x239A:0x0029 | https://store.rakwireless.com/products/wismesh-tag-meshtastic-gps-lora-tracker-ip66 |
| xiao_nrf52840_ble | Seeed XIAO nRF52840 BLE and Sense | 0x2886:0x0044 | https://www.seeedstudio.com/ |
| xiao_nrf52840_ble_sense | Seeed XIAO Sense (historical identity, use the shared BLE download) | 0x2886:0x0045 | https://www.seeedstudio.com/ |

**Heltec MeshPocket V2** has a separate hardware-untested preview
(`heltec_mesh_pocket_v2`, BLE name `MESH_PKT_V2_OTA`). Use the V2 files only.
The two revisions share USB IDs. On V2, P0.13 is I2C data and P0.20 selects
the USB data path. The preview uses S140 6.1.1 and internal staging.
See [Heltec's V2 pin map](https://github.com/HelTecAutomation/Heltec_nRF52/tree/b69d5fb6cc497555047467a36e7a256aa1b6bd56/variants/HT-mesh-pocket-v2).

See [combined MeshTower migration and qualification](docs/meshtower-dual-storage.md)
before changing a Tower's storage profile. The historical internal-only target
is source-only; current downloads use the combined SD-primary profile. Its
shared identity does not authorize cross-profile LoRa installation.

The five historical dedicated RAK profiles remain in the 2.4.16 recovery
archive for installed-identity migration. They are not competing normal
downloads. The historical internal-only Tower is excluded from that archive.
See [recovery instructions](docs/recovery-allow-all.md).

## Internal app-preserving bootloader-update identities

The X1 entry describes its bootloader/package contract. A matching released
internal-staging MeshCore X1 application and LoRa bootloader-update handoff
still require separate integration.

This source-level inventory includes historical targets; it is not the normal
download list above. These nRF52840 targets have no enabled SD/QSPI OTA store
and use the internal `0x0A`
(`STAGE_CEILING|BOOT_UPDATE`) storage profile with the shared `0xED000` staging ceiling.
The target ID is the little-endian first 32 bits of SHA-256 over the complete 32-byte NUL-padded
`NRF_BL_%08X_<DEVICE_NAME>` field. `tools/check_internal_bootloader_targets.py` regenerates this inventory
from both build systems and fails on an unsafe target, noncanonical name, or collision.

| Board target | Manifest board ID | Exact DEVICE_NAME | Derived `.mota` target |
| --- | --- | --- | --- |
| gat562 | 0x239A0029 | GAT562_DFU | 0xD50D2D44 |
| heltec_mesh_pocket | 0x239A0071 | MESH_POCKET_OTA | 0x059277F4 |
| heltec_mesh_tower_v2 | 0x239A0071 | TOWER_V2_OTA | 0x1150F50E |
| heltec_t096 | 0x239A0071 | T096_DFU | 0x42354C85 |
| heltec_t1 | 0x239A0071 | T1_DFU | 0xFC556FFC |
| heltec_t114 | 0x239A0071 | T114_DFU | 0x0C3F2902 |
| keepteen_lt1 | 0x239A00B3 | KeepteenLT1_OTA | 0xDB2E7B51 |
| minewsemi_mx25le01 | 0x239A0029 | MX25_DFU | 0x026AA982 |
| meshtracker_x1 | 0x28860057 | X1INT_DFU | 0xCDDA9FF9 |
| promicro_nrf52840 | 0x239A00B3 | PROM_DFU | 0xAF79E8CC |
| t1000_e | 0x28860057 | T1KE_DFU | 0xE6F5F03F |
| thinknode_m3 | 0x239A00DA | TNM3_DFU | 0x0CA41DB2 |
| wiscore_rak3401 | 0x239A0029 | 3401_DFU | 0x23818A80 |
| wiscore_rak4631_board (including carrier aliases) | 0x239A0029 | 4631_DFU | 0x2D0DF000 |
| wismesh_tag | 0x239A0029 | RTAG_DFU | 0xC72E9C9C |

The shared XIAO BLE and Sense build uses QSPI storage and a raw board-ID target.
This table covers internal staging only.
