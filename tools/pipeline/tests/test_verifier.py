"""Unit tests for Verifier: stale binaries, build failures, and isolated builds."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.pipeline.verifier import Verifier


class TestVerifier(unittest.TestCase):
    def setUp(self):
        self.temp_dir = Path(tempfile.mkdtemp())
        self.verifier = Verifier(target_dir=self.temp_dir)

    def test_detect_code_changes(self):
        detect = self.verifier._detect_code_changes
        self.assertFalse(detect(["docs/README.md"]))
        self.assertFalse(detect([".gitignore"]))

        self.assertTrue(detect(["src/cipher_core.cpp"]))
        self.assertTrue(detect(["include/cipher/cipher_core.hpp"]))
        self.assertTrue(detect(["CMakeLists.txt"]))
        # Paths with spaces/unicode (quoted in diff headers) are still classified
        self.assertTrue(detect(["src/my dir/\u00e9.cpp"]))

    @patch.object(Verifier, "build_worktree")
    def test_build_failure_reported(self, mock_build):
        mock_build.return_value = {"success": False, "error": "fatal error: include/cipher/version.hpp not found"}

        results = self.verifier.run_tests(modified_files=["src/cipher_core.cpp"])

        self.assertFalse(results["all_passed"])
        self.assertFalse(results.get("build_passed", True))
        self.assertIn("Worktree build FAILED", results["summary"])
        self.assertIn("fatal error", results["error_details"][0])

    @patch.object(Verifier, "build_worktree")
    def test_stale_or_missing_binary(self, mock_build):
        mock_build.return_value = {"success": True, "build_dir": self.temp_dir / "build"}

        results = self.verifier.run_tests(modified_files=["src/cipher_core.cpp"])

        self.assertFalse(results["all_passed"])
        self.assertTrue(results["built_from_worktree"])
        self.assertIn("stale or uncompiled binary", results["error_details"][0])

    def test_docs_only_uses_baseline_without_compiling(self):
        with patch.object(self.verifier, "build_worktree") as mock_build:
            results = self.verifier.run_tests(modified_files=["docs/GUIDE.md"])
            mock_build.assert_not_called()
            self.assertFalse(results["is_code_change"])
            self.assertFalse(results["built_from_worktree"])

    def test_docs_only_never_executes_worktree_binaries(self):
        planted = self.temp_dir / "build"
        planted.mkdir()
        with patch("tools.pipeline.verifier.subprocess.run") as run:
            self.verifier.run_tests(modified_files=["docs/GUIDE.md"])
        for call in run.call_args_list:
            self.assertFalse(str(call.args[0][0]).startswith(str(planted)))


if __name__ == "__main__":
    unittest.main()
