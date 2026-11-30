"""Fake `cipher --serve` with cancel support: replies `echo <text>`; `slow` sleeps first.

A cancel line is answered with status "cancelled" plus an unknown extra field.
"""
import json
import sys
import time

sys.stdin.reconfigure(encoding="utf-8")

for raw in sys.stdin:
    req = json.loads(raw)
    if req.get("cancel"):
        print(json.dumps({"id": req["id"], "text": "", "status": "cancelled", "future": 1}), flush=True)
        continue
    if req["text"] == "slow":
        time.sleep(0.3)
    print(json.dumps({"id": req["id"], "text": "echo " + req["text"], "status": "ok", "source": "local"}), flush=True)
