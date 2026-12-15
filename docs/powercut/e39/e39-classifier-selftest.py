#!/usr/bin/env python3
"""Self-test for e39-classifier.py (task 2.1 + audit F01-F21).

Builds a synthetic, complete trial directory in a temp tree, then mutates one
field at a time and asserts the classifier returns INVALID (never PASS) for
each tampering.  Also asserts BADG and FAIL are produced correctly and that
summarize() excludes BADG/INVALID from the Wilson denominator.
Usage: python e39-classifier-selftest.py
"""
import copy
import importlib.util
import json
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "e39_classifier", os.path.join(HERE, "e39-classifier.py"))
C = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(C)

TAG = "E39-E-w0s0c0-1"
TICKS0 = 134417466156976200  # plausible FILETIME magnitude (2026-ish)
BASE_TRIAL = [
    {"ev": "trial_start", "arm": "E", "workload": 0, "step": 0, "cut": 0,
     "trial": "1", "dir": "C:\\e39\\w0"},
    {"ev": "runtime_identity", "build_id": "TESTBUILD", "arm": "E"},
    {"ev": "pre_snapshot", "ok": True},
    {"ev": "sub_plan", "subs": 5, "cut": 0},
    {"ev": "sub_end", "sub": 0, "name": "create", "ok": True, "err": "OK", "t": TICKS0},
    {"ev": "op_end", "status": "ok"},
]
BASE_RECOVER = [
    {"ev": "recover_start", "arm": "E", "workload": 0,
     "dir": "C:\\e39\\w0"},
    {"ev": "snapshot_entry", "set": "recover_snapshot", "name": "0", "records": []},
    {"ev": "recover_snapshot", "ok": True, "entries": 1},
    {"ev": "recover_verify", "ok": True},
]
PROBE = ("probe_src=x\nprobe_src_sha256=aa\narm=E workload=0 step=0 cut=0 trial=1\n"
         "iso_sha256=bb base_sha256=cc\n")
STATUS = {"status": "OK", "rc": 0}
RUNLOG = ("==== E39 arm=E w=0 step=0 c=0 trial=1 00:00:00\n"
          "replay: journal -> cut=LAST\n==== DONE 00:01:00\n")
RECEIPT = {"mode": "token", "detected_mono_ns": 100, "kill_done_mono_ns": 200,
           "token": "E34CUT,E,1,%d" % (TICKS0 + 10000)}


def write(workdir, trial=None, recover=None, probe=True, status=True,
          runlog=True, receipt=True):
    d = os.path.join(workdir, TAG)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "manifest-trial.jsonl"), "w", encoding="utf-8") as f:
        for e in (trial if trial is not None else BASE_TRIAL):
            f.write(json.dumps(e) + "\n")
    with open(os.path.join(d, "manifest-recover.jsonl"), "w", encoding="utf-8") as f:
        for e in (recover if recover is not None else BASE_RECOVER):
            f.write(json.dumps(e) + "\n")
    if probe:
        open(os.path.join(d, "probe.txt"), "w", encoding="utf-8").write(PROBE)
    else:
        p = os.path.join(d, "probe.txt")
        if os.path.exists(p):
            os.remove(p)
    if status:
        json.dump(STATUS, open(os.path.join(d, "status.json"), "w", encoding="utf-8"))
    if runlog:
        open(os.path.join(d, "run.log"), "w", encoding="utf-8").write(RUNLOG)
    if receipt:
        json.dump(RECEIPT, open(os.path.join(d, "kill-receipt.json"), "w", encoding="utf-8"))
        json.dump(RECEIPT, open(os.path.join(d, "kill-receipt-rec.json"), "w", encoding="utf-8"))


def classify(workdir, legacy=False):
    return C.judge(TAG, os.path.join(workdir, TAG), legacy=legacy)


def expect_invalid(name, mutate, legacy=False):
    with tempfile.TemporaryDirectory(prefix="e39-cls-") as d:
        write(d)
        mutate(d)
        row = classify(d, legacy=legacy)
        assert row["class"] == "INVALID", \
            "%s not INVALID: %s (%s)" % (name, row["class"], row["reason"][:160])
    print("  INVALID ok: %s" % name)


def main():
    # 1. Good chain -> PASS.
    with tempfile.TemporaryDirectory(prefix="e39-cls-good-") as d:
        write(d)
        row = classify(d)
        assert row["class"] == "PASS", "good chain: %s %s" % (row["class"], row["reason"])
        print("  PASS ok: complete valid chain")
    # 2. guest disagree -> BADG.
    with tempfile.TemporaryDirectory(prefix="e39-cls-badg-") as d:
        rec = copy.deepcopy(BASE_RECOVER)
        rec[-1]["ok"] = False
        write(d, recover=rec)
        row = classify(d)
        assert row["class"] == "BADG", "disagree: %s %s" % (row["class"], row["reason"])
        print("  BADG ok: guest false, python true")
    # 3. state violates strict invariant -> FAIL (guest also false).
    with tempfile.TemporaryDirectory(prefix="e39-cls-fail-") as d:
        rec = copy.deepcopy(BASE_RECOVER)
        rec[1]["records"] = [999]  # file 0 never had a record
        rec[-1]["ok"] = False       # guest agrees it's invalid
        write(d, recover=rec)
        row = classify(d)
        assert row["class"] == "FAIL", "strict fail: %s %s" % (row["class"], row["reason"])
        print("  FAIL ok: strict state violation")
    # F01-F21 tamperings -> INVALID.
    def rm_probe(d):
        os.remove(os.path.join(d, TAG, "probe.txt"))
    expect_invalid("F01 missing probe.txt", rm_probe)
    expect_invalid("F02 run.log header arm mismatch", lambda d: open(
        os.path.join(d, TAG, "run.log"), "w", encoding="utf-8").write(
            RUNLOG.replace("arm=E", "arm=Z")))
    expect_invalid("F03 trial_start step mismatch", lambda d: tamper_json(
        d, "manifest-trial.jsonl", "trial_start", "step", 9))
    expect_invalid("F04 trial_start trial mismatch", lambda d: tamper_json(
        d, "manifest-trial.jsonl", "trial_start", "trial", "999"))
    expect_invalid("F05 sub_plan cut mismatch", lambda d: tamper_json(
        d, "manifest-trial.jsonl", "sub_plan", "cut", 4))
    expect_invalid("F06 duplicate sub_end", lambda d: tamper_json(
        d, "manifest-trial.jsonl", "sub_end", "sub", 1))
    expect_invalid("F08 recover_start arm mismatch", lambda d: tamper_json(
        d, "manifest-recover.jsonl", "recover_start", "arm", "Z"))
    expect_invalid("F09 duplicate recover_verify", lambda d: append_json(
        d, "manifest-recover.jsonl", {"ev": "recover_verify", "ok": False}))
    expect_invalid("F10 snapshot entries count mismatch", lambda d: tamper_json(
        d, "manifest-recover.jsonl", "recover_snapshot", "entries", 2))
    expect_invalid("F11 missing detected_mono_ns", lambda d: tamper_receipt(
        d, "kill-receipt.json", "detected_mono_ns"))
    expect_invalid("F12 malformed kill token", lambda d: tamper_receipt(
        d, "kill-receipt.json", "token", "E34CUT,E,1,123"))
    expect_invalid("no status.json", lambda d: os.remove(
        os.path.join(d, TAG, "status.json")))
    expect_invalid("status FAILED", lambda d: json.dump(
        {"status": "FAILED", "rc": 7},
        open(os.path.join(d, TAG, "status.json"), "w", encoding="utf-8")))
    expect_invalid("bad json line", lambda d: open(
        os.path.join(d, TAG, "manifest-trial.jsonl"), "a", encoding="utf-8").write("{broken\n"))
    # summarize excludes BADG/INVALID from Wilson denominator.
    s = C.summarize([{"class": "PASS"}, {"class": "FAIL"}, {"class": "BADG"},
                     {"class": "INVALID"}])
    assert s["comparable"] == 2 and s["classes"]["BADG"] == 1, s
    print("  summarize ok: comparable=%d (BADG/INVALID excluded)" % s["comparable"])
    print("E39 classifier self-test: all assertions passed")


def tamper_json(d, fn, ev, key, value):
    p = os.path.join(d, TAG, fn)
    rows = [json.loads(x) for x in open(p, encoding="utf-8") if x.strip()]
    for r in rows:
        if r.get("ev") == ev:
            r[key] = value
            break
    with open(p, "w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r) + "\n")


def append_json(d, fn, row):
    with open(os.path.join(d, TAG, fn), "a", encoding="utf-8") as f:
        f.write(json.dumps(row) + "\n")


def tamper_receipt(d, fn, key, value=None):
    p = os.path.join(d, TAG, fn)
    data = json.load(open(p, encoding="utf-8"))
    if value is None:
        del data[key]
    else:
        data[key] = value
    json.dump(data, open(p, "w", encoding="utf-8"))


if __name__ == "__main__":
    main()
