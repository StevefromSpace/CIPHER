"""Unit tests for the voice setup doctor parsing, with all probes mocked."""

import io
import subprocess
import unittest
from unittest import mock

from integrations.voice import doctor


class TestParseOllamaTags(unittest.TestCase):
    def test_returns_sorted_model_names(self):
        payload = '{"models": [{"name": "qwen2.5:3b"}, {"name": "gemma4:e2b"}]}'
        self.assertEqual(doctor.parse_ollama_tags(payload), ["gemma4:e2b", "qwen2.5:3b"])

    def test_skips_entries_without_name(self):
        payload = '{"models": [{"size": 1}, {"name": "a:1"}, "bad"]}'
        self.assertEqual(doctor.parse_ollama_tags(payload), ["a:1"])

    def test_rejects_invalid_json(self):
        with self.assertRaises(ValueError):
            doctor.parse_ollama_tags("not json")

    def test_rejects_missing_models_list(self):
        with self.assertRaises(ValueError):
            doctor.parse_ollama_tags('{"other": []}')


class TestCheckOllama(unittest.TestCase):
    def _opener(self, body=None, error=None):
        def opener(url, timeout):
            self.assertEqual(url, "http://127.0.0.1:11434/api/tags")
            if error is not None:
                raise OSError(error)
            return io.BytesIO(body.encode("utf-8"))

        return opener

    def test_reports_pass_with_models(self):
        ok, lines = doctor.check_ollama(self._opener('{"models": [{"name": "qwen2.5:3b"}]}'))
        self.assertTrue(ok)
        self.assertIn("PASS", lines[0])
        self.assertIn("qwen2.5:3b", lines[0])

    def test_reports_missing_when_unreachable(self):
        ok, lines = doctor.check_ollama(self._opener(error="connection refused"))
        self.assertFalse(ok)
        self.assertTrue(lines[0].startswith("MISSING"))
        self.assertIn("ollama serve", lines[0])

    def test_reports_missing_when_no_models(self):
        ok, lines = doctor.check_ollama(self._opener('{"models": []}'))
        self.assertFalse(ok)
        self.assertIn("ollama pull", lines[0])


class TestCheckOptionalPackages(unittest.TestCase):
    def test_marks_present_and_missing(self):
        present = {"sounddevice", "faster_whisper"}
        results = doctor.check_optional_packages(lambda name: object() if name in present else None)
        lines = {passed: [] for passed in (True, False)}
        for passed, line in results:
            lines[passed].append(line)
        self.assertTrue(any("sounddevice" in line for line in lines[True]))
        self.assertTrue(any("faster-whisper" in line for line in lines[True]))
        self.assertTrue(any("pip install kokoro-onnx" in line for line in lines[False]))


class TestCheckSapi(unittest.TestCase):
    def test_pass_when_voices_listed(self):
        run = mock.Mock(return_value=subprocess.CompletedProcess([], 0, stdout="2\n", stderr=""))
        with mock.patch.object(doctor.sys, "platform", "win32"):
            ok, line = doctor.check_sapi(run)
        self.assertTrue(ok)
        self.assertIn("2 voice", line)

    def test_missing_when_powershell_fails(self):
        run = mock.Mock(side_effect=OSError("no powershell"))
        with mock.patch.object(doctor.sys, "platform", "win32"):
            ok, line = doctor.check_sapi(run)
        self.assertFalse(ok)
        self.assertTrue(line.startswith("MISSING"))


class TestCheckPythonVersion(unittest.TestCase):
    def test_passes_on_supported_version(self):
        ok, line = doctor.check_python_version((3, 11, 4))
        self.assertTrue(ok)
        self.assertIn("3.11", line)

    def test_fails_on_old_version(self):
        ok, line = doctor.check_python_version((3, 8, 0))
        self.assertFalse(ok)
        self.assertTrue(line.startswith("MISSING"))


if __name__ == "__main__":
    unittest.main()
