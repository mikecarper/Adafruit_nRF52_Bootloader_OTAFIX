#!/usr/bin/env python3
"""Verify download identities, storage variants and rejection of unsafe catalogs."""

import copy
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from build_bootloader_download_manifest import build_manifest
from build_bootloader_mota_release import LEGACY_RAK_PROFILES
from check_board_coverage import lookup_product, product_index
import otafix_bootloader as cli


class DownloadManifestTests(unittest.TestCase):
    def setUp(self):
        self.mapping = json.loads((ROOT / "docs/bootloader_profiles.json").read_text())
        tag = "v0.11.0-OTAFIX2.4.10"
        base = "https://github.com/" + self.mapping["repository"]
        self.release = {"tag_name": tag, "html_url": base + "/releases/tag/" + tag,
                        "draft": False, "prerelease": False, "assets": []}
        for profile in self.mapping["profiles"]:
            prefix = profile["id"] + "_bootloader-" + tag
            cmake = (ROOT / "src/boards" / profile["id"] / "board.cmake").read_text()
            sd_version = "7.3.0" if "set(SD_VERSION 7.3.0)" in cmake else "6.1.1"
            for name in ("update-" + prefix + "_mbr.uf2", prefix + "_s140_" + sd_version + ".zip",
                         prefix + "_s140_" + sd_version + ".hex"):
                self.release["assets"].append({"name": name, "size": 100,
                    "digest": "sha256:" + "a" * 64,
                    "browser_download_url": base + "/releases/download/" + tag + "/" + name})

    def test_external_only_bootloader_zip_requires_exact_qspi_layout(self):
        flags = b"MOTABLDR" + bytes.fromhex("03000d000e000000")
        self.assertTrue(cli.preserves_stack(flags + b"MC2BANK1"))
        self.assertTrue(cli.preserves_stack(b"MOTASD06"))
        for payload in (flags, b"MC2BANK1", flags * 2 + b"MC2BANK1",
                        b"x" + flags + b"MC2BANK1", flags.replace(b"\x0e", b"\x0a") + b"MC2BANK1"):
            self.assertFalse(cli.preserves_stack(payload))

    def test_all_normal_profiles_and_exact_storage(self):
        manifest = build_manifest(self.release, self.mapping)
        self.assertEqual(32, len(manifest["profiles"]))
        profiles = {p["id"]: p for p in manifest["profiles"]}
        self.assertNotIn("heltec_mesh_tower_v2", profiles)
        self.assertNotIn("xiao_nrf52840_ble_sense", profiles)
        self.assertIn("Xiao_nrf52_Sense", profiles["xiao_nrf52840_ble"]["meshcoreHardware"])
        for board, storage in (("heltec_t096", "internal"), ("heltec_t114", "internal"),
                ("heltec_mesh_tower_v2_sdcard", "sd"),
                ("wiscore_rak3401_auto", "adaptive"), ("wiscore_rak4631_auto", "adaptive")):
            self.assertEqual(storage, profiles[board]["storage"])
            self.assertEqual({"uf2", "zip", "hex"}, set(profiles[board]["files"]))
        self.assertEqual("4631_DFU", profiles["wiscore_rak4631_auto"]["deviceName"])

    def test_resident_stack_profiles_require_the_exact_bootloader_only_zip(self):
        self.release = json.loads(json.dumps(self.release).replace("2.4.10", "2.4.23"))
        boards = {"wiscore_rak3401_auto", "heltec_t096"}
        for board in boards:
            asset = next(a for a in self.release["assets"] if a["name"].startswith(board + "_")
                         and a["name"].endswith(".zip"))
            self.release["assets"].append(json.loads(json.dumps(asset).replace("_s140_6.1.1.zip", "-bl.zip")))
        profiles = build_manifest(self.release, self.mapping)["profiles"]
        self.assertEqual({p["id"] for p in profiles if "bootloaderZip" in p["files"]}, boards)
        for profile in profiles:
            if profile["id"] in boards:
                self.assertTrue(profile["files"]["zip"]["name"].endswith("_s140_6.1.1.zip"))
                self.assertTrue(profile["files"]["bootloaderZip"]["name"].endswith("-bl.zip"))
        self.release["assets"].pop()
        with self.assertRaisesRegex(ValueError, "bootloaderZip"):
            build_manifest(self.release, self.mapping)

    def test_all_profiles_preserve_both_s140_versions_from_2425(self):
        release = json.loads(json.dumps(self.release).replace("2.4.10", "2.4.25"))
        for asset in list(release["assets"]):
            if asset["name"].endswith(".zip"):
                suffix = asset["name"][asset["name"].index("_s140_"):]
                release["assets"].append(json.loads(json.dumps(asset).replace(suffix, "-bl.zip")))
        profiles = build_manifest(release, self.mapping)["profiles"]
        self.assertEqual(len(profiles), 32)
        for p in profiles:
            self.assertEqual(p["files"]["bootloaderZip"]["name"],
                             f"{p['id']}_bootloader-{release['tag_name']}-bl.zip")
        release["assets"].pop()
        with self.assertRaisesRegex(ValueError, "bootloaderZip"):
            build_manifest(release, self.mapping)

    def test_cli_does_not_fall_back_to_combined_or_cross_board_zip(self):
        board = "heltec_t096"
        release = json.loads(json.dumps(self.release).replace("2.4.10", "2.4.23"))
        profile = next(p for p in build_manifest(self.release, self.mapping)["profiles"] if p["id"] == board)
        manifest = {"tag": release["tag_name"], "repository": cli.REPO, "profiles": [profile]}
        combined = json.loads(json.dumps(profile["files"]["zip"]).replace("2.4.10", "2.4.23"))
        profile["files"]["zip"] = combined
        standalone = json.loads(json.dumps(combined).replace("_s140_6.1.1.zip", "-bl.zip"))

        def download(source, name):
            if name == "bootloader-manifest.json":
                return json.dumps(manifest).encode(), {}
            self.assertEqual(name, standalone["name"])
            return b"standalone", dict(browser_download_url=standalone["url"], size=standalone["size"],
                                       digest="sha256:" + standalone["sha256"])

        with patch.object(cli, "release", return_value=release), patch.object(cli, "release_asset", download):
            with self.assertRaisesRegex(ValueError, "bootloader-only"):
                cli.get_standard(None, board)
            profile["files"]["bootloaderZip"] = {**standalone, "name": "R_" + standalone["name"]}
            with self.assertRaisesRegex(ValueError, "bootloader-only"):
                cli.get_standard(None, board)
            profile["files"]["bootloaderZip"] = standalone
            self.assertEqual(cli.get_standard(None, board)[2], b"standalone")

    def test_recovery_assets_are_not_normal_downloads(self):
        extra = copy.deepcopy(self.release["assets"][0])
        extra["name"] = extra["name"].replace("update-", "update-R_")
        self.release["assets"].append(extra)
        manifest = build_manifest(self.release, self.mapping)
        self.assertNotIn("update-R_", manifest["profiles"][0]["files"]["uf2"]["name"])

    def test_retail_variants_share_one_download_set_and_application_key(self):
        products = product_index(build_manifest(self.release, self.mapping))
        groups = (
            ("LilyGo T-Echo", "LilyGo T-Echo Plus", "lilygo_techo", "LilyGo_T-Echo", "6.1.1"),
            ("Heltec MeshPocket 5000 mAh", "Heltec MeshPocket 10000 mAh",
             "heltec_mesh_pocket", "Mesh_pocket", "6.1.1"),
            ("SenseCAP Solar Node P1", "SenseCAP Solar Node P1-Pro",
             "sensecap_solar_p1", "SenseCap_Solar", "7.3.0"),
            ("MinewSemi ME25LS01-4Y10TD", "MinewSemi ME25LS01-4Y10TD e-ink",
             "minewsemi_mx25le01", "Minewsemi_me25ls01", "7.3.0"),
        )
        for name, variant, board, key, sd in groups:
            with self.subTest(variant=variant):
                profile = products[name.casefold()]
                self.assertIs(profile, products[variant.casefold()])
                self.assertEqual(profile["id"], board)
                self.assertEqual(profile["meshcoreHardware"], [key])
                self.assertTrue(profile["files"]["uf2"]["name"].startswith(f"update-{board}_bootloader-"))
                self.assertTrue(profile["files"]["zip"]["name"].endswith(f"_s140_{sd}.zip"))
        self.assertIn("files", products["heltec meshpocket v2"])
        for name in ("Heltec MeshPocket V2", "heltec_meshpocket_v2"):
            result = lookup_product(self.mapping, name)
            self.assertEqual(result["id"], "heltec_mesh_pocket_v2")
            self.assertEqual(result["status"], "normal")
            self.assertNotIn("files", result)

    def test_case_insensitive_duplicate_retail_names_are_rejected(self):
        self.mapping["profiles"][0]["productNames"] = ["LILYGO T-ECHO PLUS"]
        with self.assertRaisesRegex(ValueError, "ambiguous product name"):
            build_manifest(self.release, self.mapping)

    def test_lookup_by_id_label_hardware_and_retail_alias(self):
        catalog = build_manifest(self.release, self.mapping)
        for section in ("profiles", "unavailableProfiles"):
            for profile in catalog[section]:
                for name in (profile["id"], profile["label"], *profile["meshcoreHardware"],
                             *profile.get("productNames", [])):
                    with self.subTest(name=name):
                        result = lookup_product(catalog, name.upper())
                        self.assertEqual(profile["id"], result["id"])
                        self.assertEqual(profile["meshcoreHardware"], result["meshcoreHardware"])
                        self.assertNotIn("files", result)
                        if section == "profiles":
                            self.assertEqual("normal", result["status"])
                        else:
                            self.assertEqual(profile["qualification"]["status"], result["status"])
                            self.assertEqual(profile["reason"], result["reason"])
        for product, board in (
                ("Heltec T114 without display", "heltec_t114"),
                ("LilyGo T-Echo Lite without shell", "lilygo_techo_lite"),
                ("Seeed Wio Tracker L1 Pro 1W", "wio_tracker_l1"),
                ("Wio Tracker L1 Lite", "wio_tracker_l1"),
                ("Wio Tracker L1 Pro", "wio_tracker_l1"),
                ("T-Echo Plus", "lilygo_techo"),
                ("T-Echo Card", "lilygo_techo_card"),
                ("GAT562 Mesh Tracker Pro", "gat562"),
                ("RAK3401", "wiscore_rak3401_auto"),
                ("R1 Neo", "wiscore_rak4631_auto"),
                ("Heltec RC52 with display", "heltec_rc52"),
                ("Muzi Base Duo SuperIO", "muzi_base")):
            self.assertEqual(lookup_product(catalog, product)["id"], board)

    def test_historical_ids_and_unknown_products_have_no_normal_recommendation(self):
        for board in LEGACY_RAK_PROFILES:
            result = lookup_product(self.mapping, board)
            self.assertEqual((board, "historical-recovery-only"), (result["id"], result["status"]))
            self.assertTrue(result["reason"])
            self.assertNotIn("files", result)
        self.assertEqual(lookup_product(self.mapping, "Heltec_tower_v2")["status"], "retired")
        for name in ("RAK", "R1 Neo Plus"):
            self.assertIsNone(lookup_product(self.mapping, name))

    def test_cross_section_names_and_historical_ids_cannot_be_shadowed(self):
        unavailable = self.mapping["unavailableProfiles"][0]
        for name in ("LILYGO T-ECHO PLUS", "RAK_4631",
                     "WISCORE_RAK3401_AUTO", "Heltec T096", "wiscore_rak4631_board"):
            with self.subTest(name=name):
                unavailable["productNames"] = [name]
                with self.assertRaisesRegex(ValueError, "ambiguous product name"):
                    build_manifest(self.release, self.mapping)

    def test_x1_requires_actual_assets_not_a_synthetic_download(self):
        self.release["assets"] = [asset for asset in self.release["assets"]
                                  if not asset["name"].startswith("meshtracker_x1_")]
        with self.assertRaisesRegex(ValueError, "meshtracker_x1: expected one exact zip asset"):
            build_manifest(self.release, self.mapping)

    def test_legacy_rak_release_identity_does_not_claim_supplemental_sd(self):
        # Current source flags must not retroactively grant an old release SD
        # support. Neither filenames nor the preserved adaptive identity prove
        # the exact device image contains a valid MOTASDRA capability marker.
        manifest = build_manifest(self.release, self.mapping)
        rak = next(p for p in manifest["profiles"] if p["id"] == "wiscore_rak4631_auto")
        self.assertEqual("adaptive", rak["storage"])
        self.assertEqual("4631_DFU", rak["deviceName"])
        self.assertNotIn("RAK15002", rak["label"])
        self.assertNotIn("sd", rak["label"].lower())

    def test_carrier_aliases_and_real_port_gaps(self):
        manifest = build_manifest(self.release, self.mapping)
        aliases = {h: p["id"] for p in manifest["profiles"] for h in p["meshcoreHardware"]}
        for h in ("ikoka_stick_nrf_33dbm", "ikoka_nano_nrf_30dbm",
                  "ikoka_handheld_nrf_e22_30dbm_096", "solarxiao_33S"):
            self.assertEqual("xiao_nrf52840_ble", aliases[h])
        for h in ("WioTrackerL1", "WioTrackerL1Eink", "WioTrackerL1-1W"):
            self.assertEqual("wio_tracker_l1", aliases[h])
        wio = next(p for p in manifest["profiles"] if p["id"] == "wio_tracker_l1")
        self.assertEqual("WTL1_DFU", wio["deviceName"])
        self.assertEqual("qspi", wio["storage"])
        self.assertTrue(wio["files"]["uf2"]["name"].startswith("update-wio_tracker_l1_bootloader-"))
        self.assertTrue(wio["files"]["zip"]["name"].endswith("_s140_7.3.0.zip"))
        self.assertEqual("heltec_mesh_tower_v2_sdcard", aliases["Heltec_tower_v2_sdcard"])
        gaps = {h: p for p in manifest["unavailableProfiles"] for h in p["meshcoreHardware"]}
        self.assertEqual(4, len(gaps))
        self.assertEqual("meshtracker_x1", aliases["MeshTracker_X1"])
        self.assertEqual("internal", next(p for p in manifest["profiles"]
                                         if p["id"] == "meshtracker_x1")["storage"])
        x1 = next(p for p in manifest["profiles"] if p["id"] == "meshtracker_x1")
        self.assertEqual("X1INT_DFU", x1["deviceName"])
        self.assertTrue(x1["files"]["zip"]["name"].endswith("_s140_7.3.0.zip"))
        self.assertTrue(x1["files"]["hex"]["name"].endswith("_s140_7.3.0.hex"))
        for h in ("GAT562_Mesh_Watch13", "LilyGo_T-Echo_Card", "heltec_meshpocket_v2",
                  "heltec_rc52", "heltec_rc52_without_display"):
            self.assertIn(h, aliases)
        for h in ("wio_wm1110", "ThinkNode_M8", "Heltec_tower_v2", "ThinkNode_M4"):
            self.assertNotIn(h, aliases)
            self.assertTrue(gaps[h]["reason"])
            self.assertNotIn("files", gaps[h])

    def test_unavailable_profile_cannot_shadow_a_download(self):
        self.mapping["unavailableProfiles"][0]["meshcoreHardware"].append("Xiao_nrf52")
        with self.assertRaisesRegex(ValueError, "ambiguous hardware"):
            build_manifest(self.release, self.mapping)
        self.mapping["unavailableProfiles"][0]["meshcoreHardware"].pop()
        self.mapping["unavailableProfiles"][0]["reason"] = ""
        with self.assertRaisesRegex(ValueError, "invalid unavailable"):
            build_manifest(self.release, self.mapping)

    def test_missing_or_ambiguous_file_rejected(self):
        self.release["assets"].append(copy.deepcopy(self.release["assets"][0]))
        with self.assertRaisesRegex(ValueError, "expected one exact uf2"):
            build_manifest(self.release, self.mapping)
        self.release["assets"] = self.release["assets"][1:-1]
        with self.assertRaisesRegex(ValueError, "expected one exact uf2"):
            build_manifest(self.release, self.mapping)

    def test_bad_url_or_digest_rejected(self):
        for field, value in (("browser_download_url", "https://example.com/file.uf2"),
                             ("digest", None)):
            release = copy.deepcopy(self.release)
            release["assets"][0][field] = value
            with self.assertRaises(ValueError):
                build_manifest(release, self.mapping)

    def test_ambiguous_hardware_or_incomplete_coverage_rejected(self):
        self.mapping["profiles"][1]["meshcoreHardware"] = self.mapping["profiles"][0]["meshcoreHardware"]
        with self.assertRaisesRegex(ValueError, "ambiguous hardware"):
            build_manifest(self.release, self.mapping)
        self.mapping["profiles"].pop()
        with self.assertRaisesRegex(ValueError, "every normal release profile"):
            build_manifest(self.release, self.mapping)


if __name__ == "__main__":
    unittest.main()
