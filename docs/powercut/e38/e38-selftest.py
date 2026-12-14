#!/usr/bin/env python3
"""Self-test for the E38 invariant re-check in analyze_e38.py.

For each of the seven workloads it (a) simulates the in-process steps so the
directory is always valid, asserting invariant()==True, and (b) feeds specific
post-crash directories that must be rejected, asserting invariant()==False with
a reason.  It also drives judge() over a synthetic trial directory to confirm
the harness-evidence gate turns a bad chain into INVALID rather than PASS.

This is the "crash-before verifier self-check" the plan requires; it runs on
any machine, no rig needed.  Usage: python e38-selftest.py
"""
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze_e38 as A  # noqa: E402


def write_jsonl(path, rows):
    import json
    with open(path, "w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r) + "\n")


def e(name, records):
    return {"name": name, "records": records}


def check_pass(widx, entries, label):
    ok, reason = A.invariant(widx, entries)
    assert ok, "PASS case %s (w%d) failed: %s" % (label, widx, reason)


def check_fail(widx, entries, label):
    ok, _ = A.invariant(widx, entries)
    assert not ok, "FAIL case %s (w%d) was accepted" % (label, widx)


def main():
    # --- create_before_delete (w0): 1-3 consecutive files
    check_pass(0, [e("0", []), e("1", [])], "two consecutive")
    check_pass(0, [e("5", [])], "one file")
    check_pass(0, [e("2", []), e("3", []), e("4", [])], "three consecutive")
    check_fail(0, [], "empty")
    check_fail(0, [e("0", []), e("1", []), e("2", []), e("3", [])], "four files")
    check_fail(0, [e("0", []), e("2", [])], "gap")
    check_fail(0, [e("tmp", [])], "non-decimal name")

    # --- delete_before_create (w1): 0 or 1 file
    check_pass(1, [], "empty")
    check_pass(1, [e("3", [])], "one file")
    check_fail(1, [e("3", []), e("4", [])], "two files")

    # --- rename_before_rename (w2): exactly 2 consecutive
    check_pass(2, [e("4", []), e("5", [])], "two consecutive")
    check_fail(2, [e("4", [])], "one file")
    check_fail(2, [e("4", []), e("6", [])], "gap")

    # --- rename_before_write_to_another_file (w3): values must agree with names
    # file n holds n or n+2; file n+1 holds n+1.
    check_pass(3, [e("0", [2]), e("1", [1])], "n=0 a=n+2 b=n+1")
    check_pass(3, [e("2", [2]), e("3", [3])], "n=2 a=n b=n+1")
    check_fail(3, [e("0", [7]), e("1", [1])], "renamed file wrong value")
    check_fail(3, [e("0", [0]), e("1", [9])], "written file wrong value")
    check_fail(3, [e("0", []), e("1", [1])], "renamed file empty")

    # --- rename_before_write_to_log (w4): log n => other is n or n+1
    check_pass(4, [e("0", [5]), e("5", [])], "other==n")
    check_pass(4, [e("0", [5]), e("6", [])], "other==n+1")
    check_fail(4, [e("0", [5]), e("9", [])], "other unrelated")
    check_fail(4, [e("1", []), e("2", [])], "no log file 0")

    # --- delete_before_write_to_log (w5): surviving file must be n+1
    check_pass(5, [e("0", [3])], "log only")
    check_pass(5, [e("0", [3]), e("4", [])], "stale= n+1")
    check_fail(5, [e("0", [3]), e("9", [])], "survivor not n+1")
    check_fail(5, [e("1", []), e("2", [])], "no log file 0")

    # --- create_before_write_to_log (w6): file n was created
    check_pass(6, [e("0", [4])], "log only")
    check_pass(6, [e("0", [4]), e("4", [])], "other==n")
    check_pass(6, [e("0", [4]), e("5", [])], "other==n+1")
    check_pass(6, [e("0", [4]), e("4", []), e("5", [])], "n and n+1")
    check_fail(6, [e("0", [4]), e("8", [])], "other unrelated")
    check_fail(6, [e("0", [4]), e("5", []), e("6", [])], "wrong triple")

    print("invariant re-check: all cases correct")

    # --- judge() gate: a complete good chain => PASS; a broken chain => INVALID.
    good_dir = tempfile.mkdtemp(prefix="e38-selftest-good-")
    tag = "E38-E-w0s0c0-1"
    os.mkdir(os.path.join(good_dir, tag))
    d = os.path.join(good_dir, tag)
    # cut 0 of w0 step0 = subs [create] ; recovered: files 0 and 1 (consecutive)
    write_jsonl(os.path.join(d, "manifest-trial.jsonl"), [
        {"ev": "trial_start", "arm": "E", "workload": 0, "dir": "C:\\e38\\w0"},
        {"ev": "pre_snapshot", "ok": True},
        {"ev": "sub_plan", "subs": 5, "cut": 0},
        {"ev": "sub_end", "sub": 0, "name": "create", "ok": True},
        {"ev": "op_end", "status": "ok"},
    ])
    write_jsonl(os.path.join(d, "manifest-recover.jsonl"), [
        {"ev": "recover_start", "arm": "E", "workload": 0},
        {"ev": "snapshot_entry", "set": "recover_snapshot", "name": "0", "records": []},
        {"ev": "snapshot_entry", "set": "recover_snapshot", "name": "1", "records": []},
        {"ev": "recover_snapshot", "ok": True, "entries": 2},
        {"ev": "recover_verify", "ok": True},
    ])
    with open(os.path.join(d, "run.log"), "w", encoding="utf-8") as f:
        f.write("replay: journal -> cut=LAST\n==== DONE\n")
    with open(os.path.join(d, "kill-receipt.json"), "w", encoding="utf-8") as f:
        f.write('{"result":"detected","detected_mono_ns":100,"kill_done_mono_ns":200,'
                '"token":"E34CUT,E,1,%s"}' % ("1" * 18))
    with open(os.path.join(d, "kill-receipt-rec.json"), "w", encoding="utf-8") as f:
        f.write('{"result":"detected","detected_mono_ns":100,"kill_done_mono_ns":200,'
                '"token":"E34CUT,E,1,%s"}' % ("1" * 18))
    row = A.judge(tag, d)
    assert row["class"] == "PASS", "good chain classified %s: %s" % (row["class"], row["reason"])
    print("judge() good chain -> PASS")

    # guest says ok but independent re-check disagrees => BADG (verifier self-check)
    write_jsonl(os.path.join(d, "manifest-recover.jsonl"), [
        {"ev": "recover_start", "arm": "E", "workload": 0},
        {"ev": "snapshot_entry", "set": "recover_snapshot", "name": "0", "records": []},
        {"ev": "snapshot_entry", "set": "recover_snapshot", "name": "2", "records": []},
        {"ev": "recover_snapshot", "ok": True, "entries": 2},
        {"ev": "recover_verify", "ok": True},
    ])
    row = A.judge(tag, d)
    assert row["class"] == "BADG", "disagreement not caught: %s" % row["class"]
    print("judge() guest/py disagreement -> BADG")

    # a missing sub_end => INVALID (harness gate).  tag c0 means cut 0, so the
    # probe must have emitted exactly one sub_end; emit none.
    write_jsonl(os.path.join(d, "manifest-trial.jsonl"), [
        {"ev": "trial_start", "arm": "E", "workload": 0, "dir": "C:\\e38\\w0"},
        {"ev": "pre_snapshot", "ok": True},
        {"ev": "sub_plan", "subs": 5, "cut": 0},
        {"ev": "op_end", "status": "ok"},
    ])
    row = A.judge(tag, d)
    assert row["class"] == "INVALID" and "sub_end" in row["reason"], \
        "missing sub_end not caught: %s %s" % (row["class"], row["reason"])
    print("judge() incomplete sub evidence -> INVALID")
    shutil.rmtree(good_dir)
    print("E38 classifier self-test: all assertions passed")


if __name__ == "__main__":
    main()
