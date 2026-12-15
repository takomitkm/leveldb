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
VALUE_LEN = 64


def fnv64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def expected_value(i):
    return "E39DB:%04d:" % i + chr(ord("A") + (i % 26)) * VALUE_LEN


def base_trial(ack=3):
    t = [{"ev": "trial_start", "ack_total": ack, "arm": "E"},
         {"ev": "runtime_identity", "build_id": "X"},
         {"ev": "trial_start_dup_marker", "note": "no-op"}]
    t = [e for e in t if e["ev"] != "trial_start_dup_marker"]
    for i in range(ack):
        t.append({"ev": "db_ack", "i": i, "ok": True, "t": TICKS + i})
    t.append({"ev": "db_written", "done": ack, "ack_total": ack})
    return t


def base_recover(ack=3, good=None, corrupt_key=None):
    good = ack if good is None else good
    r = [{"ev": "db_open", "ok": True, "status": "OK"},
         {"ev": "db_verify", "ack_total": ack, "good": good,
          "bad": ack - good, "ok": good == ack}]
    for i in range(good):
        value = expected_value(i).encode("utf-8")
        if corrupt_key is not None and i == corrupt_key:
            # same length, wrong content (guest would still say ok=true only
            # if it lied; here we simulate a lying guest to prove the
            # classifier catches it via the digest)
            value = (b"X" * (VALUE_LEN + 11))
        r.append({"ev": "db_key", "i": i, "ok": True, "status": "OK",
                  "len": len(value), "fnv": fnv64(value)})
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
    with tempfile.TemporaryDirectory(prefix="e39dbc-corrupt-") as d:
        # F-05: DB::Open ok, all keys present, guest claims ok=true and the
        # length matches, but one value's CONTENT is corrupted - the digest
        # check must still FAIL it.
        write(d, recover=base_recover(corrupt_key=1))
        row = C.judge(d, legacy=True)
        assert row["class"] == "FAIL", row
        print("  FAIL ok: corrupted value with ok=true/length-correct (digest)")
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
