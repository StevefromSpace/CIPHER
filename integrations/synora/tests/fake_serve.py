"""Fake `cipher --serve`: behaviour chosen by the request text."""
import json
import sys
import time

sys.stdin.reconfigure(encoding="utf-8")  # protocol is UTF-8 regardless of locale

for raw in sys.stdin:
    req = json.loads(raw)
    t = req["text"]
    if t == "die":
        sys.exit(1)
    if t == "hang":
        time.sleep(30)
    if t == "noise":
        print("starting up...", flush=True)
        continue
    if t == "double":
        print(json.dumps({"id": req["id"], "text": "a", "status": "ok"}), flush=True)
        print(json.dumps({"id": req["id"], "text": "b", "status": "ok"}), flush=True)
        continue
    resp = {"id": "wrong" if t == "badid" else req["id"], "text": "echo " + t,
            "status": "ok", "source": "local"}
    if t in ("busy", "too_long", "backend_unavailable", "timeout", "bad_request"):
        resp["status"] = t
    if t == "badstatus":
        resp["status"] = "weird"
    print(json.dumps(resp), flush=True)
