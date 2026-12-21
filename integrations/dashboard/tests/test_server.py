import http.client
import json
import os
import sys
import threading
import unittest

from integrations.dashboard.server import MAX_BODY, Bridge, make_server

FAKE = os.path.join(os.path.dirname(__file__), "fake_serve.py")


class DashboardCase(unittest.TestCase):
    timeout = 5.0

    def setUp(self):
        self.bridge = Bridge([sys.executable, FAKE], timeout=self.timeout)
        self.server = make_server(self.bridge, 0)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.stop)

    def stop(self):
        self.server.shutdown()
        self.server.server_close()
        self.bridge.close()

    def request(self, method, path, body=None, headers=None, host=None, origin="same"):
        h = {"Host": host or "127.0.0.1:%d" % self.port}
        if origin == "same":
            origin = "http://" + h["Host"]
        if origin is not None and method == "POST":
            h["Origin"] = origin
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
            h["Content-Type"] = "application/json"
        h.update(headers or {})
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        conn.request(method, path, body=body, headers=h)
        resp = conn.getresponse()
        data = resp.read()
        conn.close()
        return resp, data

    def ask(self, text, rid="r1", session="s1", **kw):
        resp, data = self.request("POST", "/api/ask", {"id": rid, "session": session, "text": text}, **kw)
        return resp.status, json.loads(data)


class TestPage(DashboardCase):
    def test_binds_loopback_only(self):
        self.assertEqual(self.server.server_address[0], "127.0.0.1")

    def test_page_has_csp_and_no_external_or_innerhtml(self):
        resp, data = self.request("GET", "/")
        page = data.decode()
        self.assertEqual(resp.status, 200)
        csp = resp.getheader("Content-Security-Policy")
        self.assertIn("default-src 'none'", csp)
        self.assertIn("connect-src 'self'", csp)
        self.assertIn("sha256-", csp)
        self.assertEqual(resp.getheader("X-Content-Type-Options"), "nosniff")
        self.assertNotIn("innerHTML", page)
        self.assertNotIn("outerHTML", page)
        self.assertNotIn("insertAdjacentHTML", page)
        self.assertNotIn("document.write", page)
        self.assertNotIn("http://", page)
        self.assertNotIn("https://", page)

    def test_unknown_path_404(self):
        self.assertEqual(self.request("GET", "/nope")[0].status, 404)


class TestOriginAndHost(DashboardCase):
    def test_rebinding_host_rejected(self):
        self.assertEqual(self.request("GET", "/", host="evil.example:%d" % self.port)[0].status, 403)
        status, _ = self.ask("hi", host="evil.example", origin="http://evil.example")
        self.assertEqual(status, 403)

    def test_localhost_name_allowed(self):
        host = "localhost:%d" % self.port
        self.assertEqual(self.request("GET", "/", host=host)[0].status, 200)
        self.assertEqual(self.ask("hi", host=host)[0], 200)

    def test_post_needs_matching_origin(self):
        self.assertEqual(self.ask("hi", origin=None)[0], 403)
        self.assertEqual(self.ask("hi", origin="http://evil.example")[0], 403)
        self.assertEqual(self.ask("hi", origin="null")[0], 403)

    def test_get_with_foreign_origin_rejected(self):
        resp, _ = self.request("GET", "/", headers={"Origin": "http://evil.example"})
        self.assertEqual(resp.status, 403)

    def test_no_cors_headers(self):
        resp, _ = self.request("GET", "/")
        self.assertIsNone(resp.getheader("Access-Control-Allow-Origin"))
        self.assertEqual(self.request("OPTIONS", "/api/ask")[0].status, 501)


class TestAsk(DashboardCase):
    def test_round_trip_unicode_and_passthrough(self):
        status, body = self.ask("what is ½?")
        self.assertEqual(status, 200)
        self.assertEqual(body, {"id": "r1", "text": "echo s1|what is ½?", "status": "ok",
                                "source": "local", "notes_saved": "notes/plan.md"})

    def test_backend_statuses_pass_through(self):
        for s in ("busy", "too_long", "backend_unavailable", "timeout", "bad_request"):
            status, body = self.ask(s, rid="x" + s)
            self.assertEqual((status, body["status"]), (200, s))

    def test_validation(self):
        bad = [{"text": "hi"}, {"id": "", "text": "hi"}, {"id": "a b", "text": "hi"}, {"id": "a" * 65, "text": "hi"},
               {"id": "a", "text": 5}, {"id": "a", "text": "hi", "session": ""}, {"id": "a", "text": "hi", "session": 3},
               {"id": "a", "text": "   "}, [1]]
        for payload in bad:
            self.assertEqual(self.request("POST", "/api/ask", payload)[0].status, 400, payload)

    def test_not_json_and_wrong_content_type(self):
        h = {"Content-Type": "application/json"}
        self.assertEqual(self.request("POST", "/api/ask", b"{nope", headers=h)[0].status, 400)
        resp, _ = self.request("POST", "/api/ask", b'{"id":"a","text":"hi"}', headers={"Content-Type": "text/plain"})
        self.assertEqual(resp.status, 415)

    def test_size_cap_and_missing_length(self):
        h = {"Content-Type": "application/json"}
        self.assertEqual(self.request("POST", "/api/ask", b"x" * (MAX_BODY + 1), headers=h)[0].status, 413)
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        conn.putrequest("POST", "/api/ask", skip_host=True)
        conn.putheader("Host", "127.0.0.1:%d" % self.port)
        conn.putheader("Origin", "http://127.0.0.1:%d" % self.port)
        conn.putheader("Content-Type", "application/json")
        conn.endheaders()
        self.assertEqual(conn.getresponse().status, 411)
        conn.close()

    def test_duplicate_pending_id_conflicts(self):
        t = threading.Thread(target=self.ask, args=("slow",), kwargs={"rid": "dup"})
        t.start()
        self.addCleanup(t.join)
        for _ in range(100):
            if "dup" in self.bridge._pending:
                break
            threading.Event().wait(0.05)
        self.assertEqual(self.ask("hi", rid="dup")[0], 409)
        self.request("POST", "/api/cancel", {"id": "dup"})


class TestCancel(DashboardCase):
    def test_cancel_in_flight_request(self):
        result = {}
        t = threading.Thread(target=lambda: result.update(r=self.ask("slow", rid="c1")))
        t.start()
        resp = None
        for _ in range(100):  # the ask must be registered before it can be cancelled
            resp, _ = self.request("POST", "/api/cancel", {"id": "c1"})
            if resp.status == 200:
                break
            threading.Event().wait(0.05)
        t.join(10)
        self.assertEqual(resp.status, 200)
        self.assertEqual(result["r"][1]["status"], "cancelled")

    def test_cancel_unknown_id_404(self):
        self.assertEqual(self.request("POST", "/api/cancel", {"id": "nope"})[0].status, 404)
        self.assertEqual(self.request("POST", "/api/cancel", {"id": 5})[0].status, 400)


class TestFailureRecovery(DashboardCase):
    timeout = 2.5  # must cover python startup of the fake on a loaded machine

    def test_timeout_kills_and_respawns(self):
        status, body = self.ask("hang", rid="h1")
        self.assertEqual((status, body["status"]), (504, "timeout"))
        self.assertEqual(self.ask("hi", rid="h2")[0], 200)

    def test_process_death_then_respawn(self):
        status, body = self.ask("die", rid="d1")
        self.assertEqual((status, body["status"]), (502, "backend_unavailable"))
        self.assertEqual(self.ask("hi", rid="d2")[0], 200)

    def test_protocol_violations_fail_and_recover(self):
        for text in ("badstatus", "badid"):
            status, body = self.ask(text, rid="v1")
            self.assertEqual((status, body["status"]), (502, "backend_unavailable"), text)
            self.assertEqual(self.ask("hi", rid="v2")[0], 200)

    def test_spawn_failure(self):
        self.bridge._command = ["definitely-not-a-real-binary-xyz"]
        self.bridge.close()
        status, body = self.ask("hi")
        self.assertEqual((status, body["status"]), (502, "backend_unavailable"))


class TestShutdown(DashboardCase):
    def test_close_ends_subprocess_cleanly(self):
        self.ask("hi")
        proc = self.bridge._proc
        self.assertIsNone(proc.poll())
        self.bridge.close()
        self.assertEqual(proc.poll(), 0)  # EOF on stdin, exit 0, not killed


class TestReminders(DashboardCase):
    def test_page_includes_due_reminders_poll_and_endpoint_accepts_it(self):
        resp, raw = self.request("GET", "/")
        self.assertEqual(resp.status, 200)
        html = raw.decode("utf-8")
        self.assertIn("__due_reminders__", html)
        self.assertIn("setInterval(pollReminders, 15000)", html)

        status, body = self.ask("__due_reminders__", rid="rem1-abc")
        self.assertEqual(status, 200)
        self.assertEqual(body["status"], "ok")
        self.assertEqual(body["text"], "")


if __name__ == "__main__":
    unittest.main()
