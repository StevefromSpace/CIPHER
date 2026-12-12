"""Non-blocking JSON-lines link to `cipher --serve` (stdlib only; child-process stdin/stdout, no sockets)."""

import collections
import json
import os
import queue
import subprocess
import threading
from typing import Optional, Sequence

_EOF = object()
MAX_PENDING_LINES = 256  # reply lines buffered before the oldest is dropped
MAX_LINE_CHARS = 1 << 20
MAX_ABANDONED = 256  # cancelled ids remembered; oldest forgotten beyond this


class LinkDead(Exception):
    pass


class CipherLink:
    def __init__(self, command: Sequence[str], cwd: Optional[str] = None):
        self._command, self._cwd = list(command), cwd
        self._proc: Optional[subprocess.Popen] = None
        self._lines: "queue.Queue" = queue.Queue(maxsize=MAX_PENDING_LINES)
        self._next_id = 0
        self._abandoned: "collections.OrderedDict[str, None]" = collections.OrderedDict()  # cancelled ids

    def start(self) -> None:
        self._proc = subprocess.Popen(
            self._command, cwd=self._cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, encoding="utf-8", bufsize=1)
        threading.Thread(target=self._pump, args=(self._proc, self._lines), daemon=True).start()

    @staticmethod
    def _pump(proc, lines) -> None:
        # Bounded readline: a child emitting an endless line must not exhaust memory.
        for line in iter(lambda: proc.stdout.readline(MAX_LINE_CHARS), ""):
            _put_drop_oldest(lines, line)
        _put_drop_oldest(lines, _EOF)

    def _write(self, obj: dict) -> None:
        if self._proc is None or self._proc.poll() is not None:
            raise LinkDead("cipher process is not running")
        try:
            self._proc.stdin.write(json.dumps(obj, ensure_ascii=False) + "\n")
            self._proc.stdin.flush()
        except OSError as exc:
            raise LinkDead(str(exc))

    def send(self, session: str, text: str) -> str:
        self._next_id += 1
        req_id = str(self._next_id)
        self._write({"id": req_id, "session": session, "text": text})
        return req_id

    def cancel(self, session: str, req_id: str) -> None:
        """Ask CIPHER to cancel. Older builds may answer bad_request or ignore it: either is harmless."""
        self._abandoned[req_id] = None
        while len(self._abandoned) > MAX_ABANDONED:
            self._abandoned.popitem(last=False)
        self._write({"id": req_id, "session": session, "cancel": True})

    def poll(self, timeout: float = 0) -> Optional[dict]:
        """Next reply dict, or None. Non-JSON lines and replies to cancelled ids are skipped."""
        while True:
            try:
                line = self._lines.get(timeout=timeout) if timeout else self._lines.get_nowait()
            except queue.Empty:
                return None
            if line is _EOF:
                self._lines.put(_EOF)
                raise LinkDead("cipher process exited")
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if not isinstance(msg, dict):
                continue
            if msg.get("status") == "cancelled":
                continue  # cancel acknowledgement: never a reply the voice loop acts on
            rid = msg.get("id")
            if isinstance(rid, str) and rid in self._abandoned:
                del self._abandoned[rid]  # the cancelled request's reply arrived; forget the id
                continue
            return msg

    def close(self) -> None:
        proc, self._proc = self._proc, None
        if proc is None:
            return
        try:
            proc.stdin.close()
            proc.wait(timeout=2)
        except (OSError, subprocess.TimeoutExpired):
            proc.kill()
            proc.wait()


def _put_drop_oldest(lines: "queue.Queue", item) -> None:
    """Never block the reader thread: when full, discard the oldest buffered item."""
    while True:
        try:
            lines.put_nowait(item)
            return
        except queue.Full:
            try:
                lines.get_nowait()
            except queue.Empty:
                pass


def conf_cwd(conf: Optional[str]) -> Optional[str]:
    """cipher reads `cipher.conf` from its working directory, so run it in the config's folder."""
    return os.path.dirname(os.path.abspath(conf)) if conf else None
