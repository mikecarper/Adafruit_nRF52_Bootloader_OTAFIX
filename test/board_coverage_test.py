#!/usr/bin/env python3
"""Keep all missing hardware classified and qualification metadata fail-closed."""

import copy
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_board_coverage import validate_coverage


class CoverageTests(unittest.TestCase):
    def setUp(self):
        self.mapping = json.loads((ROOT / "docs/bootloader_profiles.json").read_text())

    def candidate(self, board):
        return next(item for item in self.mapping["unavailableProfiles"] if item["id"] == board)

    def test_all_hardware_is_honestly_classified(self):
        self.assertEqual({"releasedProfiles": 32, "releasedHardware": 54,
                          "pendingProfiles": 2, "pendingHardware": 2,
                          "swdProfiles": 1, "swdHardware": 1,
                          "blockedProfiles": 0, "blockedHardware": 0,
                          "retiredProfiles": 1, "retiredHardware": 1},
                         validate_coverage(self.mapping))
        x1 = next(item for item in self.mapping["profiles"] if item["id"] == "meshtracker_x1")
        self.assertEqual(["MeshTracker_X1"], x1["meshcoreHardware"])
        self.assertNotIn("meshtracker_x1", {item["id"] for item in self.mapping["unavailableProfiles"]})

    def test_pending_port_cannot_be_omitted(self):
        self.mapping["unavailableProfiles"].remove(self.candidate("thinknode_m4"))
        with self.assertRaisesRegex(ValueError, "every pending source"):
            validate_coverage(self.mapping)

    def test_source_and_storage_cannot_be_substituted(self):
        for field, value in (("sourceBoard", "wio_tracker_l1"), ("storage", "qspi")):
            with self.subTest(field=field):
                mapping = copy.deepcopy(self.mapping)
                next(item for item in mapping["unavailableProfiles"] if item["id"] ==
                     "thinknode_m4")["qualification"][field] = value
                with self.assertRaises(ValueError):
                    validate_coverage(mapping)

    def test_unavailable_cannot_claim_files_or_physical_qualification(self):
        pending = self.candidate("thinknode_m4")
        pending["files"] = {"uf2": {"url": "https://example.invalid/not-qualified.uf2"}}
        with self.assertRaisesRegex(ValueError, "cannot claim qualified downloads"):
            validate_coverage(self.mapping)
        del pending["files"]
        pending["qualification"]["hardwareQualified"] = True
        with self.assertRaisesRegex(ValueError, "cannot claim qualified downloads"):
            validate_coverage(self.mapping)

    def test_unknown_identity_must_not_be_reported_as_verified(self):
        self.candidate("thinknode_m8")["qualification"]["factoryIdentity"] = "verified"
        with self.assertRaisesRegex(ValueError, "verified identity is invalid"):
            validate_coverage(self.mapping)

    def test_released_ports_preserve_hardware_limits(self):
        promoted = [p for p in self.mapping["profiles"] if p.get("hardwareQualified") is False]
        self.assertEqual(len(promoted), 9)
        rc52 = next(p for p in promoted if p["id"] == "heltec_rc52")
        self.assertEqual(rc52["factoryIdentity"], "vendor-documented")
        rc52["factoryIdentity"] = "verified"
        with self.assertRaisesRegex(ValueError, "preserve identity"):
            validate_coverage(self.mapping)

    def test_blocked_profile_cannot_pretend_to_have_source(self):
        self.candidate("wio_wm1110")["qualification"]["status"] = "source-blocked"
        with self.assertRaisesRegex(ValueError, "blocked metadata disagrees"):
            validate_coverage(self.mapping)

    def test_retired_tower_requires_local_exact_replacement(self):
        self.candidate("heltec_mesh_tower_v2")["qualification"]["localMigrationOnly"] = False
        with self.assertRaisesRegex(ValueError, "local-only replacement"):
            validate_coverage(self.mapping)

    def test_metadata_requires_evidence_and_remaining_blockers(self):
        self.candidate("thinknode_m4")["qualification"]["blockers"] = []
        with self.assertRaisesRegex(ValueError, "explicit blockers and primary evidence"):
            validate_coverage(self.mapping)


if __name__ == "__main__":
    unittest.main()
