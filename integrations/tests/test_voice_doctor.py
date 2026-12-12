"""Unit tests for the voice setup doctor parsing, with all probes mocked."""

import os
import subprocess
import tempfile
import unittest
from unittest import mock

from integrations.voice import doctor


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


class TestReadCipherConf(unittest.TestCase):
    def test_parses_key_values_and_skips_comments(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "cipher.conf")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write("# ollama_port = 11434\nollama_port = 11500\n\nmemory_file = a.txt\n")
            config = doctor.read_cipher_conf(path)
        self.assertEqual(config, {"ollama_port": "11500", "memory_file": "a.txt"})

    def test_missing_file_gives_empty_config(self):
        self.assertEqual(doctor.read_cipher_conf(os.path.join("no", "such", "cipher.conf")), {})


class TestCheckLocalModel(unittest.TestCase):
    def test_ollama_port_fails_with_migration_message(self):
        ok, lines = doctor.check_local_model({"ollama_port": "11434"})
        self.assertFalse(ok)
        self.assertEqual(lines, [doctor.OLLAMA_REMOVED_LINE])
        self.assertIn("ollama_port is no longer supported; use llama_model_path", lines[0])

    def test_ollama_port_fails_even_with_llama_model(self):
        ok, lines = doctor.check_local_model({"ollama_port": "11434", "llama_model_path": "m.gguf"})
        self.assertFalse(ok)
        self.assertEqual(lines, [doctor.OLLAMA_REMOVED_LINE])

    def test_llama_model_passes_for_existing_gguf_file(self):
        with tempfile.TemporaryDirectory() as folder:
            model = os.path.join(folder, "model.gguf")
            open(model, "wb").close()
            ok, lines = doctor.check_local_model({"llama_model_path": model})
        self.assertTrue(ok)
        self.assertTrue(lines[0].startswith("PASS"))

    def test_llama_model_fails_when_file_missing(self):
        with tempfile.TemporaryDirectory() as folder:
            ok, lines = doctor.check_local_model({"llama_model_path": os.path.join(folder, "gone.gguf")})
        self.assertFalse(ok)
        self.assertTrue(lines[0].startswith("MISSING"))
        self.assertIn("not found", lines[0])

    def test_llama_model_fails_when_not_gguf(self):
        with tempfile.TemporaryDirectory() as folder:
            model = os.path.join(folder, "model.bin")
            open(model, "wb").close()
            ok, lines = doctor.check_local_model({"llama_model_path": model})
        self.assertFalse(ok)
        self.assertIn(".gguf", lines[0])

    def test_frontier_only_is_info_and_passes(self):
        ok, lines = doctor.check_local_model({})
        self.assertTrue(ok)
        self.assertIn("frontier-only mode", lines[0])


if __name__ == "__main__":
    unittest.main()
