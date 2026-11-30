import os
import sys
import unittest

from integrations.synora import SynoraClient

FAKE = os.path.join(os.path.dirname(__file__), "fake_serve.py")


def make_client(timeout=5.0):
    return SynoraClient([sys.executable, FAKE], timeout=timeout)


class TestSynoraClient(unittest.TestCase):
    def setUp(self):
        self.c = make_client()
        self.addCleanup(self.c.close)

    def test_ok_round_trip_unicode_and_source(self):
        r = self.c.ask("s1", "what is ½?")
        self.assertEqual((r.status, r.text, r.use_primary, r.source),
                         ("ok", "echo what is ½?", False, "local"))

    def test_ids_paired_over_multiple_requests(self):
        self.assertFalse(self.c.ask("s", "a").use_primary)
        self.assertFalse(self.c.ask("s", "b").use_primary)

    def test_error_statuses_use_primary(self):
        for s in ("busy", "too_long", "backend_unavailable", "timeout", "bad_request"):
            r = self.c.ask("s", s)
            self.assertEqual((r.status, r.use_primary), (s, True))

    def test_protocol_violations_fall_back_and_recover(self):
        for t, reason in (("noise", "non_protocol_line"), ("badid", "protocol_violation"),
                          ("badstatus", "protocol_violation"), ("die", "process_died")):
            r = self.c.ask("s", t)
            self.assertEqual((r.status, r.use_primary, r.reason), ("fallback", True, reason), t)
            self.assertFalse(self.c.ask("s", "after").use_primary)  # respawned

    def test_duplicate_response_detected_on_next_request(self):
        self.assertFalse(self.c.ask("s", "double").use_primary)
        self.assertTrue(self.c.ask("s", "next").use_primary)

    def test_timeout(self):
        c = make_client(timeout=0.3)
        self.addCleanup(c.close)
        r = c.ask("s", "hang")
        self.assertEqual((r.status, r.reason, r.use_primary), ("fallback", "client_timeout", True))

    def test_missing_command(self):
        r = SynoraClient(["definitely-not-a-real-binary-xyz"]).ask("s", "hi")
        self.assertTrue(r.use_primary)
        self.assertTrue(r.reason.startswith("spawn_failed"))


if __name__ == "__main__":
    unittest.main()
