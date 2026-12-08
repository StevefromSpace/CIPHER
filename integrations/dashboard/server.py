"""Browser dashboard for `cipher --serve` (stdlib only, loopback only).

python -m integrations.dashboard.server --cipher <exe> [--config <cipher.conf>] [--port N (0 = random)]

One static page (index.html) plus two JSON endpoints that bridge to a single
`cipher --serve` subprocess over the JSON-lines contract in docs/CIPHER_API.md.
"""

import argparse
import base64
import hashlib
import http.client
import json
import os
import queue
import re
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Optional, Sequence

MAX_BODY = 48 * 1024  # HTTP body cap; cipher itself caps a request line at 64 KiB
MAX_LINE = 64 * 1024
STATUSES = ("ok", "bad_request", "too_long", "busy", "timeout", "cancelled", "backend_unavailable")
REPLY_FIELDS = ("id", "text", "status", "source", "notes_saved")  # whitelist: unknown fields are not forwarded
ID_RE = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "index.html")
UNAVAILABLE = "Sorry, I cannot answer right now."
TIMEOUT_TEXT = "Sorry, that took too long. Please ask again."


def _fail(rid: str, status: str, text: str):
    return (504 if status == "timeout" else 502), {"id": rid, "text": text, "status": status}


class Bridge:
    """One long-lived `cipher --serve`; replies are paired to requests by id.

    Any timeout, protocol violation or early exit kills the process; the next ask respawns it
    (a late reply would otherwise pair with the wrong request).
    """

    def __init__(self, command: Sequence[str], timeout: float = 40.0, cwd: Optional[str] = None):
        self._command = list(command)
        self._timeout = timeout
        self._cwd = cwd
        self._lock = threading.Lock()
        self._proc: Optional[subprocess.Popen] = None
        self._pending = {}  # id -> (proc, queue of (http_status, body)); guarded by _lock

    # -- process management (call with _lock held) --
    def _start(self) -> None:
        proc = subprocess.Popen(
            self._command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, encoding="utf-8", bufsize=1, cwd=self._cwd)
        self._proc = proc
        threading.Thread(target=self._pump, args=(proc,), daemon=True).start()

    def _kill(self, proc: subprocess.Popen, why: str) -> None:
        if self._proc is proc:
            self._proc = None
        proc.kill()
        proc.wait()
        proc.stdin.close()
        self._fail_all(proc, why)

    def _fail_all(self, proc: subprocess.Popen, why: str) -> None:
        for rid, (p, q) in list(self._pending.items()):
            if p is proc:
                del self._pending[rid]
                q.put(_fail(rid, "backend_unavailable", UNAVAILABLE))

    def _pump(self, proc: subprocess.Popen) -> None:
        for line in proc.stdout:
            with self._lock:
                if not self._deliver(proc, line):
                    self._kill(proc, "protocol violation")
                    return
        proc.stdout.close()
        with self._lock:  # EOF
            if self._proc is proc:
                self._proc = None
            self._fail_all(proc, "exited")

    def _deliver(self, proc: subprocess.Popen, line: str) -> bool:
        """False on a protocol violation (the caller then kills the process)."""
        try:
            msg = json.loads(line)
        except ValueError:
            return False
        if not isinstance(msg, dict) or not isinstance(msg.get("id"), str) or not isinstance(msg.get("text"), str):
            return False
        entry = self._pending.pop(msg["id"], None)
        if entry is None or entry[0] is not proc:
            if entry is not None:
                self._pending[msg["id"]] = entry
            return False
        if msg.get("status") not in STATUSES:
            entry[1].put(_fail(msg["id"], "backend_unavailable", UNAVAILABLE))
            return False
        entry[1].put((200, {k: msg[k] for k in REPLY_FIELDS if isinstance(msg.get(k), str)}))
        return True

    # -- API --
    def ask(self, rid: str, session: str, text: str):
        """Returns (http_status, body). Blocks until the reply, a timeout, or a failure."""
        q: "queue.Queue" = queue.Queue(maxsize=2)
        with self._lock:
            if rid in self._pending:
                return 409, {"error": "request id already in flight"}
            if self._proc is None or self._proc.poll() is not None:
                try:
                    self._start()
                except OSError:
                    return _fail(rid, "backend_unavailable", UNAVAILABLE)
            proc = self._proc
            self._pending[rid] = (proc, q)
            try:
                proc.stdin.write(json.dumps({"id": rid, "session": session, "text": text}, ensure_ascii=False) + "\n")
                proc.stdin.flush()
            except (OSError, ValueError):
                self._kill(proc, "write failed")
        try:
            return q.get(timeout=self._timeout)
        except queue.Empty:
            with self._lock:
                self._pending.pop(rid, None)
                if self._proc is proc:
                    self._kill(proc, "timeout")
            return _fail(rid, "timeout", TIMEOUT_TEXT)

    def cancel(self, rid: str) -> bool:
        """Asks cipher to stop request `rid`. The ask() call still returns the `cancelled` reply."""
        with self._lock:
            entry = self._pending.get(rid)
            if entry is None:
                return False
            try:
                entry[0].stdin.write(json.dumps({"id": rid, "cancel": True}) + "\n")
                entry[0].stdin.flush()
            except (OSError, ValueError):
                self._kill(entry[0], "write failed")
                return False
            return True

    def close(self) -> None:
        """Close stdin (cipher exits 0 on EOF); kill it if it does not."""
        with self._lock:
            proc, self._proc = self._proc, None
        if proc is None:
            return
        try:
            proc.stdin.close()
            proc.wait(timeout=5)
        except (OSError, subprocess.TimeoutExpired):
            proc.kill()
            proc.wait()
        with self._lock:
            self._fail_all(proc, "closed")


class Handler(BaseHTTPRequestHandler):
    timeout = 10  # per-connection socket timeout: a stalled client cannot hold a thread
    server_version = "CipherDashboard"

    def log_message(self, *_):  # request lines would include user text paths only, but keep the console quiet
        pass

    def _send(self, status: int, body: bytes, ctype: str, extra=()):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, status: int, obj) -> None:
        self._send(status, json.dumps(obj, ensure_ascii=False).encode("utf-8"), "application/json; charset=utf-8")

    def _guard(self, is_post: bool) -> bool:
        """DNS-rebinding and CSRF checks; sends 403 and returns False when they fail."""
        host = (self.headers.get("Host") or "").lower()
        origin = self.headers.get("Origin")
        if host not in self.server.allowed_hosts or (origin is None and is_post) or \
                (origin is not None and origin != "http://" + host):
            self._json(403, {"error": "forbidden"})
            return False
        return True

    def do_GET(self):
        if not self._guard(False):
            return
        if self.path != "/" and self.path != "/index.html":
            return self._json(404, {"error": "not found"})
        self._send(200, self.server.page, "text/html; charset=utf-8", [("Content-Security-Policy", self.server.csp),
                   ("Referrer-Policy", "no-referrer"), ("X-Frame-Options", "DENY")])

    def _read_json(self):
        """Parsed body, or None after sending the error response."""
        if (self.headers.get("Content-Type") or "").split(";")[0].strip().lower() != "application/json":
            self._json(415, {"error": "content type must be application/json"})
            return None
        length = self.headers.get("Content-Length")
        if length is None or not length.isdigit():
            self._json(411, {"error": "content-length required"})
            return None
        if int(length) > MAX_BODY:
            self._json(413, {"error": "request too large"})
            self.close_connection = True  # the unread body must not be parsed as the next request
            return None
        try:
            body = json.loads(self.rfile.read(int(length)).decode("utf-8"))
        except (ValueError, OSError):
            body = None
        if not isinstance(body, dict):
            self._json(400, {"error": "body must be a JSON object"})
            return None
        return body

    def do_POST(self):
        if not self._guard(True):
            return
        if self.path not in ("/api/ask", "/api/cancel"):
            return self._json(404, {"error": "not found"})
        body = self._read_json()
        if body is None:
            return
        rid = body.get("id")
        if not isinstance(rid, str) or not ID_RE.match(rid):
            return self._json(400, {"error": "bad id"})
        if self.path == "/api/cancel":
            return self._json(200, {"ok": True}) if self.server.bridge.cancel(rid) else self._json(404, {"error": "no such request in flight"})
        session = body.get("session", "default")
        text = body.get("text")
        if not isinstance(session, str) or not ID_RE.match(session) or not isinstance(text, str) or not text.strip():
            return self._json(400, {"error": "bad session or text"})
        if len(json.dumps({"id": rid, "session": session, "text": text}, ensure_ascii=False).encode("utf-8")) > MAX_LINE:
            return self._json(413, {"error": "request too large"})
        status, reply = self.server.bridge.ask(rid, session, text)
        self._json(status, reply)


def _csp(page: bytes) -> str:
    """Inline script/style allowed only by hash; nothing else, no network but this origin."""
    def h(tag):
        m = re.search(rb"<%s>(.*?)</%s>" % (tag, tag), page, re.S)
        return "'sha256-%s'" % base64.b64encode(hashlib.sha256(m.group(1)).digest()).decode()
    return ("default-src 'none'; script-src %s; style-src %s; connect-src 'self'; "
            "base-uri 'none'; form-action 'none'; frame-ancestors 'none'" % (h(b"script"), h(b"style")))


def make_server(bridge: Bridge, port: int) -> ThreadingHTTPServer:
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)  # loopback only, never 0.0.0.0
    with open(PAGE, "rb") as f:
        server.page = f.read()
    server.csp = _csp(server.page)
    server.bridge = bridge
    p = server.server_address[1]
    server.allowed_hosts = {"127.0.0.1:%d" % p, "localhost:%d" % p}
    return server


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cipher", required=True, help="path to the cipher executable")
    ap.add_argument("--config", help="path to cipher.conf; cipher runs in its folder and reads it from there")
    ap.add_argument("--port", type=int, default=8765, help="port on 127.0.0.1 (0 = random free port)")
    ap.add_argument("--timeout", type=float, default=40.0, help="seconds to wait for one reply (above tutor_timeout_seconds)")
    args = ap.parse_args(argv)
    cwd = os.path.dirname(os.path.abspath(args.config)) if args.config else None
    bridge = Bridge([args.cipher, "--serve"], timeout=args.timeout, cwd=cwd)
    server = make_server(bridge, args.port)
    print("CIPHER dashboard: http://127.0.0.1:%d/  (Ctrl+C to stop)" % server.server_address[1], flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        bridge.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
