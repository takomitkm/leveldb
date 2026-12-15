#!/usr/bin/env python3
"""Self-test for e39-db-classifier.py (task 5.4).

Builds a synthetic DB trial dir and asserts:
  * full chain with all acknowledged commits readable -> PASS;
  * DB::Open failure -> FAIL (not INVALID);
  * one acknowledged commit missing -> FAIL (DB::Open alone is not enough);
  * incomplete evidence (no kill receipt / no LAST replay) -> INVALID.
Usage: python e39-db-classifier-selftest.py
"""
import copy
import importlib.util
import json
import os
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "dbc", os.path.join(HERE, "e39-db-classifier.py"))
C = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(C)

TICKS = 134417466156976200
HEADER_LEN = len("E39DB:0000:")
VLEN = 64


def base_trial(ack=3):
    t = [{"ev": "trial_start", "ack_total": ack, "arm": "E"},
         {"ev": "runtime_identity", "build_id": "X"},
         {"ev": "trial_start_dup_marker", "note": "no-op"}]
    t = [e for e in t if e["ev"] != "trial_start_dup_marker"]
    for i in range(ack):
        t.append({"ev": "db_ack", "i": i, "ok": True, "t": TICKS + i})
    t.append({"ev": "db_written", "done": ack, "ack_total": ack})
    return t


def base_recover(ack=3, good=None):
    good = ack if good is None else good
    r = [{"ev": "db_open", "ok": True, "status": "OK"},
         {"ev": "db_verify", "ack_total": ack, "good": good,
          "bad": ack - good, "ok": good == ack}]
    for i in range(good):
        r.append({"ev": "db_key", "i": i, "ok": True, "status": "OK",
                  "len": HEADER_LEN + VLEN})
    return r


def write(d, trial=None, recover=None, receipt=True, runlog=True):
    os.makedirs(d, exist_ok=True)
    for fn, rows in (("manifest-trial.jsonl", trial if trial is not None else base_trial()),
                     ("manifest-recover.jsonl", recover if recover is not None else base_recover())):
        with open(os.path.join(d, fn), "w", encoding="utf-8") as f:
            for r in rows:
                f.write(json.dumps(r) + "\n")
    if receipt:
        json.dump({"result": "detected", "token": "E34CUT,E,1,%d" % (TICKS + 100)},
                  open(os.path.join(d, "kill-receipt.json"), "w", encoding="utf-8"))
    if runlog:
        open(os.path.join(d, "run.log"), "w", encoding="utf-8").write(
            "replay: journal -> cut=LAST\n==== DONE\n")


def main():
    with tempfile.TemporaryDirectory(prefix="e39dbc-good-") as d:
        write(d)
        assert C.judge(d, legacy=True)["class"] == "PASS", C.judge(d, legacy=True)
        print("  PASS ok: full chain, all commits verified")
    with tempfile.TemporaryDirectory(prefix="e39dbc-open-") as d:
        r = base_recover(); r[0]["ok"] = False
        write(d, recover=r)
        assert C.judge(d, legacy=True)["class"] == "FAIL"
        print("  FAIL ok: DB::Open failed")
    with tempfile.TemporaryDirectory(prefix="e39dbc-missing-") as d:
        # DB::Open succeeds but one acknowledged commit is gone.
        write(d, recover=base_recover(good=2))
        assert C.judge(d, legacy=True)["class"] == "FAIL"
        print("  FAIL ok: acknowledged commit missing (Open alone insufficient)")
    with tempfile.TemporaryDirectory(prefix="e39dbc-inv-") as d:
        write(d, receipt=False)
        assert C.judge(d, legacy=True)["class"] == "INVALID"
        print("  INVALID ok: no kill receipt")
    with tempfile.TemporaryDirectory(prefix="e39dbc-nolast-") as d:
        write(d)
        open(os.path.join(d, "run.log"), "w", encoding="utf-8").write("no replay\n")
        assert C.judge(d, legacy=True)["class"] == "INVALID"
        print("  INVALID ok: no LAST replay")
    print("E39 DB classifier self-test: all assertions passed")


if __name__ == "__main__":
    main()
