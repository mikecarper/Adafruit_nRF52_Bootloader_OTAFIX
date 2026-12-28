"""Guard the manual signed-only companion build against accidental publication."""

from pathlib import Path
import unittest


WORKFLOW = Path(__file__).resolve().parents[1] / ".github/workflows/signed-templates.yml"


class SignedTemplatesWorkflowTest(unittest.TestCase):
    def test_exact_tag_build_stays_an_actions_artifact(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIn("  workflow_dispatch:\n", workflow)
        self.assertIn("OTAFIX_SOURCE_TAG: v0.11.0-OTAFIX2.4.23", workflow)
        self.assertIn("OTAFIX_BOOT_VERSION: '0x020417FF'", workflow)
        self.assertIn('tag = os.environ["OTAFIX_SOURCE_TAG"]', workflow)
        self.assertIn('test "$GITHUB_REF_TYPE" = tag', workflow)
        self.assertIn('test "$(git describe --dirty --always --tags)" = "$OTAFIX_SOURCE_TAG"', workflow)
        self.assertIn("if len(QUALIFIED_BOARDS) != 23:", workflow)
        self.assertIn("tools/export_dfu_key_template.py", workflow)
        self.assertIn("test/packed_startup_test.py", workflow)
        self.assertIn("name: signed-template-release", workflow)
        self.assertNotIn("contents: write", workflow)
        self.assertNotIn("gh release", workflow)
        self.assertNotIn("softprops/action-gh-release", workflow)


if __name__ == "__main__":
    unittest.main()
