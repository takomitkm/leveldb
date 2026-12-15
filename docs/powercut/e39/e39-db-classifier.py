#!/usr/bin/env python3
"""E39 database-level crash trial classifier (task 5.4).

A DB trial PASSes only if the FULL evidence chain is present:
  * trial manifest has trial_start (with ack_total) + db_written + acknowledged
    db_ack events (one per sync=true Write that returned before the crash);
  * kill receipt shows QEMU was killed after the last db_ack;
  * run.log has a LAST replay and a completion marker, no failure markers;
  * recovery manifest has db_open ok=true and db_verify with bad==0 and
    good == the number of acknowledged writes;
  * each db_key event is ok=true with the deterministic value length.
DB::Open alone is NOT enough; file existence is NOT enough; a single missing
acknowledged commit is FAIL.  INVALID is reserved for incomplete evidence.
Usage: python e39-db-classifier.py <dir> [--legacy]
"""
import argparse
import json
import os
import re
import sys

BAD_MARKERS = ("TRIGGER-TIMEOUT", "REPLAY-FAIL", "COPY-FAIL", "NO-PID",
               "FAILED stage=", "NO-REC")
TOKEN_RE = re.compile(r"^E34CUT,[^,]+,[^,]+,(\d{18})0*$")
VALUE_LEN = 64  # ValueFor() appends 64 marker chars after the header
HEADER = "E39DB:%04d:"  # ValueFor() prefix


def fnv64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def expected_value(i):
    return HEADER % i + chr(ord("A") + (i % 26)) * VALUE_LEN


def load_jsonl(path):
    out, errors = [], 0
    if not os.path.exists(path):
        return out, errors
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line.strip():
                continue
            try:
                out.append(json.loads(line))
            except ValueError:
                errors += 1
    return out, errors


def read_text(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def one(events, ev, problems, label):
    found = [e for e in events if e.get("ev") == ev]
    if len(found) != 1:
        problems.append("%s: expected 1 %s, got %d" % (label, ev, len(found)))
        return None
    return found[0]


def judge(d, legacy=False):
    tag = os.path.basename(d.rstrip("/\\"))
    trial, te = load_jsonl(os.path.join(d, "manifest-trial.jsonl"))
    rec, re_ = load_jsonl(os.path.join(d, "manifest-recover.jsonl"))
    runlog = read_text(os.path.join(d, "run.log"))
    receipt_path = os.path.join(d, "kill-receipt.json")
    receipt = None
    if os.path.exists(receipt_path):
        try:
            receipt = json.load(open(receipt_path, encoding="utf-8"))
        except ValueError:
            pass
    problems = []
    if te or re_:
        problems.append("bad json lines trial=%d recover=%d" % (te, re_))

    start = one(trial, "trial_start", problems, "trial")
    written = one(trial, "db_written", problems, "trial")
    acks = [e for e in trial if e.get("ev") == "db_ack"]
    if start is None or written is None:
        return {"tag": tag, "class": "INVALID", "reason": "; ".join(problems)}
    ack_total = start.get("ack_total")
    done = written.get("done")
    if not isinstance(ack_total, int) or ack_total <= 0:
        problems.append("bad ack_total %r" % ack_total)
    if done is None or done < 1:
        problems.append("no acknowledged writes (done=%r)" % done)
    # exactly 'done' db_ack events with indices 0..done-1, all ok
    idx = sorted(e.get("i") for e in acks)
    if idx != list(range(done or 0)):
        problems.append("db_ack indices %s != 0..%d" % (idx, (done or 1) - 1))
    if any(e.get("ok") is not True for e in acks):
        problems.append("some db_ack ok!=true")
    last_t = max((e.get("t", 0) for e in acks), default=None)

    # kill after the last acknowledged write
    if not receipt or receipt.get("result") != "detected":
        problems.append("no/invalid kill receipt")
    else:
        tok = receipt.get("token", "")
        m = TOKEN_RE.match(tok)
        if not m:
            problems.append("malformed kill token %r" % tok)
        elif last_t is not None and int(m.group(1)) < last_t:
            problems.append("kill trigger predates last db_ack")

    if runlog is None:
        problems.append("no run.log")
    else:
        if not re.search(r"^replay: .*cut=LAST", runlog, re.M):
            problems.append("no LAST replay")
        if not legacy and "DONE" not in runlog:
            problems.append("no completion marker")
        for m in BAD_MARKERS:
            if m in runlog:
                problems.append("run.log marker %s" % m)

    dbopen = one(rec, "db_open", problems, "recover")
    verify = one(rec, "db_verify", problems, "recover")
    keys = [e for e in rec if e.get("ev") == "db_key"]
    if problems:
        return {"tag": tag, "class": "INVALID", "reason": "; ".join(problems[:8])}

    if not dbopen.get("ok"):
        return {"tag": tag, "class": "FAIL",
                "reason": "DB::Open failed after replay: %s" % dbopen.get("status")}
    if verify.get("bad") != 0 or verify.get("good") != done:
        return {"tag": tag, "class": "FAIL",
                "reason": "db_verify good=%s bad=%s want good=%s" %
                          (verify.get("good"), verify.get("bad"), done)}
    kidx = sorted(e.get("i") for e in keys)
    if kidx != list(range(done)):
        return {"tag": tag, "class": "FAIL",
                "reason": "db_key indices %s != 0..%d" % (kidx, done - 1)}
    for e in keys:
        i = e.get("i")
        exp = expected_value(int(i)).encode("utf-8") if isinstance(i, int) else b""
        if e.get("ok") is not True or e.get("len") != len(exp):
            return {"tag": tag, "class": "FAIL",
                    "reason": "db_key %s ok=%s len=%s" %
                              (i, e.get("ok"), e.get("len"))}
        # F-05: verify CONTENT independently - the digest is over the raw
        # value the guest read; a corrupted-but-right-length value fails here
        # even though the guest reported ok=true.
        if str(e.get("fnv")) != fnv64(exp):
            return {"tag": tag, "class": "FAIL",
                    "reason": "db_key %s content fnv=%s want %s" %
                              (i, e.get("fnv"), fnv64(exp))}
    return {"tag": tag, "class": "PASS", "reason": "all acknowledged commits verified",
            "done": done}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("dir")
    ap.add_argument("--legacy", action="store_true")
    a = ap.parse_args()
    row = judge(a.dir, a.legacy)
    print(json.dumps(row, sort_keys=True))


if __name__ == "__main__":
    main()
