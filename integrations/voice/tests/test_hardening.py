import contextlib
import io
import queue
import types
import unittest
from unittest import mock

from integrations.voice import CipherLink
from integrations.voice import core, link
from integrations.voice.__main__ import main, report_adapter_errors
from integrations.voice import real_adapters


class FakeProc:
    def __init__(self, lines):
        self.stdout = io.StringIO("".join(lines))


class PumpBoundTest(unittest.TestCase):
    def test_pump_keeps_newest_lines_when_reader_outruns_consumer(self):
        # Arrange
        lines = queue.Queue(maxsize=link.MAX_PENDING_LINES)
        proc = FakeProc(f"{i}\n" for i in range(300))
        # Act
        CipherLink._pump(proc, lines)
        drained = []
        while not lines.empty():
            drained.append(lines.get_nowait())
        # Assert
        self.assertEqual(len(drained), link.MAX_PENDING_LINES)
        self.assertIs(drained[-1], link._EOF)
        self.assertEqual(drained[0], "45\n")


class AbandonedSetTest(unittest.TestCase):
    def _link(self):
        cl = CipherLink(["cipher"])
        cl._write = lambda obj: None
        return cl

    def test_reply_for_cancelled_id_is_dropped_and_forgotten(self):
        # Arrange
        cl = self._link()
        cl.cancel("s", "r1")
        cl._lines.put('{"id": "r1", "text": "late"}\n')
        cl._lines.put('{"id": "r2", "text": "ok"}\n')
        # Act
        reply = cl.poll(0)
        # Assert
        self.assertEqual(reply["id"], "r2")
        self.assertNotIn("r1", cl._abandoned)

    def test_abandoned_set_is_size_capped_oldest_first(self):
        cl = self._link()
        for i in range(link.MAX_ABANDONED + 44):
            cl.cancel("s", f"id{i}")
        self.assertEqual(len(cl._abandoned), link.MAX_ABANDONED)
        self.assertNotIn("id0", cl._abandoned)
        self.assertIn(f"id{link.MAX_ABANDONED + 43}", cl._abandoned)


class MainValidationTest(unittest.TestCase):
    def _exit_code(self, argv):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            with self.assertRaises(SystemExit) as ctx:
                main(argv)
        return ctx.exception.code, err.getvalue()

    def test_piper_model_starting_with_dash_is_rejected(self):
        code, err = self._exit_code(["--cipher", "x", "--piper-model", "-evil"])
        self.assertEqual(code, 2)
        self.assertIn("--piper-model", err)

    def test_missing_config_file_is_rejected(self):
        code, err = self._exit_code(["--cipher", "x", "--config", "no/such/cipher.conf"])
        self.assertEqual(code, 2)
        self.assertIn("file not found", err)

    def test_config_must_be_named_cipher_conf(self):
        import os, tempfile
        with tempfile.TemporaryDirectory() as d:
            bad = os.path.join(d, "evil.conf")
            open(bad, "w").close()
            code, err = self._exit_code(["--cipher", "x", "--config", bad])
        self.assertEqual(code, 2)
        self.assertIn("cipher.conf", err)

    def test_missing_cipher_exe_is_rejected(self):
        code, err = self._exit_code(["--cipher", "no/such/cipher.exe", "--text-mode"])
        self.assertEqual(code, 2)
        self.assertIn("--cipher", err)


class ProcessLaunchTest(unittest.TestCase):
    def test_piper_in_cwd_is_rejected(self):
        import os
        with mock.patch("shutil.which", return_value=os.path.join(os.getcwd(), "piper.exe")):
            with self.assertRaises(real_adapters.AdapterUnavailable):
                real_adapters._resolve_piper()

    def test_powershell_path_is_absolute_on_windows(self):
        import os, sys
        if sys.platform == "win32":
            self.assertTrue(os.path.isabs(real_adapters._powershell_exe()))

    def test_pump_bounds_line_length(self):
        import io
        proc = types.SimpleNamespace(stdout=io.StringIO("x" * (link.MAX_LINE_CHARS + 5) + "\n"))
        q = queue.Queue()
        link.CipherLink._pump(proc, q)
        self.assertLessEqual(len(q.get_nowait()), link.MAX_LINE_CHARS)


class SttModelTest(unittest.TestCase):
    def test_model_name_is_announced_on_stderr_before_load(self):
        loaded = []
        fake_fw = types.SimpleNamespace(WhisperModel=lambda *a, **k: loaded.append(a) or object())
        fake_np = object()
        with mock.patch.object(real_adapters, "_need",
                               side_effect=lambda mod, pip: fake_np if mod == "numpy" else fake_fw):
            with contextlib.redirect_stderr(io.StringIO()) as err:
                real_adapters.FasterWhisperStt("tiny.en")
        self.assertEqual(err.getvalue().strip(),
                         "[voice] loading STT model tiny.en (first use may download it from the internet)")
        self.assertEqual(loaded, [("tiny.en",)])

    def test_known_model_passes_pinned_revision_when_supported(self):
        captured = {}

        def fake_whisper_model(model_size_or_path, device="auto", compute_type="default", revision=None,
                               local_files_only=False):
            captured["args"] = (model_size_or_path, device, compute_type, revision, local_files_only)
            return object()

        fake_fw = types.SimpleNamespace(WhisperModel=fake_whisper_model)
        with mock.patch.object(real_adapters, "_need",
                               side_effect=lambda mod, pip: object() if mod == "numpy" else fake_fw):
            real_adapters.FasterWhisperStt("small.en")
        self.assertEqual(captured["args"][0], "small.en")
        self.assertEqual(captured["args"][3], real_adapters.PINNED_STT_REVISIONS["small.en"])
        self.assertFalse(captured["args"][4])

    def test_local_directory_sets_local_files_only(self):
        import tempfile
        captured = {}

        def fake_whisper_model(model_size_or_path, device="auto", compute_type="default", revision=None,
                               local_files_only=False):
            captured["args"] = (model_size_or_path, revision, local_files_only)
            return object()

        fake_fw = types.SimpleNamespace(WhisperModel=fake_whisper_model)
        with tempfile.TemporaryDirectory() as tmp:
            with mock.patch.object(real_adapters, "_need",
                                   side_effect=lambda mod, pip: object() if mod == "numpy" else fake_fw):
                real_adapters.FasterWhisperStt(tmp)
        self.assertEqual(captured["args"], (tmp, None, True))


class DescribeTest(unittest.TestCase):
    def test_describe_prefixes_type_and_truncates_message(self):
        text = core._describe(ValueError("x" * 500))
        self.assertEqual(text, "ValueError: " + "x" * 120)


if __name__ == "__main__":
    unittest.main()


class ReportAdapterErrorsTest(unittest.TestCase):
    def test_prints_only_adapters_with_errors(self):
        out = []
        bad = types.SimpleNamespace(last_error=lambda: "OSError: boom")
        good = types.SimpleNamespace(last_error=lambda: None)
        report_adapter_errors(bad, good, write=out.append)
        self.assertEqual(len(out), 1)
        self.assertIn("STT last error: OSError: boom", out[0])

    def test_silent_when_adapters_lack_last_error(self):
        out = []
        report_adapter_errors(object(), object(), write=out.append)
        self.assertEqual(out, [])
