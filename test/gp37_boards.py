"""Independent host expectations for each GP37 field bootloader profile."""

from typing import NamedTuple


class Profile(NamedTuple):
    pid: int
    name: str
    target: int
    directory: str
    flags: tuple = ()


BOARDS = {
    "rak3401": Profile(0x0029, "3401_DFU", 0x5A340110, "wiscore_rak3401_auto",
                       ("-DMOTA_QSPI_FLASH", "-DMOTA_RAK_AUTO_STORE", "-DMOTA_RAK_AUTO_RAK3401")),
    "t096": Profile(0x0071, "T096_DFU", 0x5A009610, "heltec_t096"),
    "gat562_30s": Profile(0x0029, "GAT562_DFU", 0x5A056210, "gat562"),
    "tower_v2": Profile(0x0071, "TOWER_V2_OTA", 0x5A000210, "heltec_mesh_tower_v2_sdcard",
                        ("-DMOTA_SD_CARD", "-DMOTA_SD_DUAL_STORE", "-DMOTA_SD_BOOTLOADER_UPDATE")),
}
