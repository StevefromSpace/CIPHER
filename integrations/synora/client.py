"""Mock Synora client: drives `cipher --serve` over JSON lines (stdlib only).

CIPHER is an optional alternative backend. Any failure yields a result with
use_primary=True so the caller falls back to Synora's PRIMARY model.
"""

import json
import queue
import subprocess
import threading
from dataclasses import dataclass
from typing import Optional, Sequence

STATUSES = ("ok", "bad_request", "too_long", "busy", "timeout", "backend_unavailable")
SOURCES = ("local", "cloud")
FALLBACK_TEXT = "One moment please."
_EOF = object()


@dataclass(frozen=True)
class SynoraResult:
    text: str
    status: str  # a protocol status, or "fallback" when the client itself gave up
    use_primary: bool  # True: Synora must answer with its primary model
    reason: str = ""
    source: Optional[str] = None


def _fallback(reason: str) -> SynoraResult:
    return SynoraResult(FALLBACK_TEXT, "fallback", True, reason)


class SynoraClient:
    def __init__(self, command: Sequence[str] = ("cipher", "--serve"), timeout: float = 35.0):
        self._command = list(command)
        self._timeout = timeout
        self._proc: Optional[subprocess.Popen] = None
        self._lines: "queue.Queue" = queue.Queue()
        self._next_id = 0

    def _start(self) -> None:
        self._proc = subprocess.Popen(
            self._command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, encoding="utf-8", bufsize=1,
        )
        self._lines = queue.Queue()
        threading.Thread(target=self._pump, args=(self._proc, self._lines), daemon=True).start()

    @staticmethod
    def _pump(proc, lines) -> None:
        for line in proc.stdout:
            lines.put(line)
        lines.put(_EOF)

    def close(self) -> None:
        """Close stdin (CIPHER exits 0 on EOF); kill if it does not."""
        proc, self._proc = self._proc, None
        if proc is None:
            return
        try:
            proc.stdin.close()
            proc.wait(timeout=2)
        except (OSError, subprocess.TimeoutExpired):
            proc.kill()
            proc.wait()

    def _abort(self, reason: str) -> SynoraResult:
        proc, self._proc = self._proc, None  # next ask() respawns
        if proc is not None:
            proc.kill()
            proc.wait()
        return _fallback(reason)

    def ask(self, session: str, text: str) -> SynoraResult:
        if self._proc is None or self._proc.poll() is not None:
            try:
                self._start()
            except OSError as exc:
                return _fallback(f"spawn_failed: {exc}")
        self._next_id += 1
        req_id = str(self._next_id)
        request = json.dumps({"id": req_id, "session": session, "text": text}, ensure_ascii=False)
        try:
            self._proc.stdin.write(request + "\n")
            self._proc.stdin.flush()
        except OSError:
            return self._abort("process_died")
        try:
            line = self._lines.get(timeout=self._timeout)
        except queue.Empty:
            return self._abort("client_timeout")  # a late reply would break id pairing
        if line is _EOF:
            return self._abort("process_died")
        return self._parse(line, req_id)

    def _parse(self, line: str, req_id: str) -> SynoraResult:
        try:
            msg = json.loads(line)
        except ValueError:
            return self._abort("non_protocol_line")
        if (not isinstance(msg, dict) or msg.get("id") != req_id
                or not isinstance(msg.get("text"), str)
                or msg.get("status") not in STATUSES):
            return self._abort("protocol_violation")
        source = msg.get("source")
        if source not in SOURCES:
            source = None
        status = msg["status"]
        return SynoraResult(msg["text"], status, status != "ok", source=source)
