"""Fake `cipher --serve` for dashboard tests: behaviour chosen by the request text.

Like the real one it keeps reading stdin while a request is in flight, so a cancel line can arrive.
"""
import json
import queue
import sys
import threading

sys.stdin.reconfigure(encoding="utf-8")  # protocol is UTF-8 regardless of locale
lines = queue.Queue()


def reader():
    for raw in sys.stdin:
        lines.put(json.loads(raw))
    lines.put(None)


def send(obj):
    print(json.dumps(obj), flush=True)


threading.Thread(target=reader, daemon=True).start()
while True:
    req = lines.get()
    if req is None:
        sys.exit(0)  # EOF on stdin: clean exit, like cipher
    if req.get("cancel"):
        continue  # a cancel for something no longer in flight is dropped
    t = req["text"]
    if t == "die":
        sys.exit(1)
    if t == "hang":
        threading.Event().wait(30)
    if t == "slow":
        cancelled = False
        while not cancelled:
            nxt = lines.get()
            cancelled = nxt is None or (nxt.get("cancel") and nxt["id"] == req["id"])
        send({"id": req["id"], "text": "Okay, stopped.", "status": "cancelled"})
        continue
    resp = {"id": req["id"], "text": "echo %s|%s" % (req.get("session"), t), "status": "ok",
            "source": "local", "notes_saved": "notes/plan.md"}
    if t == "badstatus":
        resp["status"] = "weird"
    if t == "badid":
        resp["id"] = "wrong"
    if t == "__due_reminders__":
        resp["text"] = ""
    if t in ("busy", "too_long", "backend_unavailable", "timeout", "bad_request"):
        resp["status"] = t
    send(resp)
