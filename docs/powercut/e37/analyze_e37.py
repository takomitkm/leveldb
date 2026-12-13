#!/usr/bin/env python3
"""Classify E37 trials from the raw evidence files each trial directory keeps.

Usage: python analyze_e37.py <trials-dir> [out.csv] [out.json]

A trial is counted only when every step of the harness is evidenced:
  * op_end is ok and the candidate flush (flush_end) reports ok / err 0;
  * the kill receipt shows the guest was terminated after the trigger that the
    probe writes once the candidate flush has returned;
  * run.log shows a journal replay cut at LAST and a DONE marker;
  * the recovery boot (Windows' own NTFS replay) reported a result.
Anything else is PX (invalid) with its reason.  An invalid trial is never
classified by its recovered state.  Raw data is not modified.

Classes (E36 definitions):
  P0  old state intact            P1  new state
  P2  torn / neither              P2z right size, newly written bytes zero
  P3  the published name is absent
"""
import csv
import glob
import json
import os
import re
import sys

FNV_BASIS = 0xCBF29CE484222325
FNV_PRIME = 1099511628211
MASK = (1 << 64) - 1
OLD_MANIFEST = b"E35-SEED-MANIFEST-000002\n"
OLD_CURRENT = b"MANIFEST-000002\n"
CLASSES = ("P0", "P1", "P2", "P2z", "P3", "PX")
BAD_MARKERS = ("TRIGGER-TIMEOUT", "REPLAY-FAIL", "COPY-FAIL", "NO-PID",
               "LOGCOPY-FAIL", "EXISTS ", "GZIP-FAIL")
FLUSH_STATUS = {
    "publish": "win32-file",
    "append": "win32-manifest-production",
    "sst": "win32-manifest-production",
    # linked arms (probe r3): the Status of LevelDB's own Sync() / publication
    "lsync": "leveldb-Sync",
    "lpub": "leveldb-publish",
    "lcommit": "leveldb-commit",
}


def fnv1a(data):
    h = FNV_BASIS
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & MASK
    return "%016x" % h


def load_jsonl(path):
    out = []
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            try:
                out.append(json.loads(line))
            except ValueError:
                pass
    return out


def load_json(path):
    text = read_text(path)
    if text is None:
        return None
    try:
        return json.loads(text)
    except ValueError:
        return None


def read_text(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def one(events, ev):
    return next((e for e in events if e.get("ev") == ev), None)


def parse_tag(tag):
    """C4-CURRENT-d0-12 -> (arm, target, delay, trial); None if not a tag."""
    m = re.match(r"^(C4|M2|L1|L2|L3)-(.+)-d(\d+)-(\d+)$", tag)
    if not m:
        return None
    return m.group(1), m.group(2), int(m.group(3)), int(m.group(4))


def check_kill(receipt, arm, trial_no, after_time, label):
    """Return (problems, facts) for one kill receipt."""
    problems = []
    facts = {}
    if not receipt:
        return ["%s: no kill receipt" % label], facts
    if receipt.get("result") != "detected" or not receipt.get("kill_done_mono_ns"):
        problems.append("%s: guest not killed (%s)" % (label, receipt.get("result")))
        return problems, facts
    latency = (receipt["kill_done_mono_ns"] - receipt["detected_mono_ns"]) / 1e6
    facts[label + "_latency_ms"] = round(latency, 1)
    facts[label + "_delay_ms"] = receipt.get("delay_ms")
    token = str(receipt.get("token") or "").split(",")
    if len(token) < 4:
        problems.append("%s: unparsable token" % label)
        return problems, facts
    if token[1] != arm or token[2] != str(trial_no):
        problems.append("%s: token is for %s/%s" % (label, token[1], token[2]))
    if after_time is None:
        return problems, facts
    # The token carries the FILETIME tick count (%llu, 18 digits for any date
    # between 2003 and 2280); the rest of the field is zero padding.
    stamp = int(token[3][:18]) if re.match(r"\d{18,}$", token[3]) else None
    if stamp is None:
        problems.append("%s: token has no timestamp" % label)
    else:
        facts[label + "_after_flush_ms"] = round((stamp - after_time) / 1e4, 2)
        if stamp < after_time:
            problems.append("%s: trigger predates flush_end" % label)
    return problems, facts


def classify(start, result, op_start):
    """Return (class, reason) from the recovered content, or (None, None)."""
    if not result or not result.get("ok"):
        return None, None
    op = start.get("op")
    name = start.get("name")
    if op == "lsync":  # same content shapes as the mirrored append / sst ops
        op = "sst" if name == "MANIFEST-000003" else "append"
    elif op == "lpub":  # same content check as the mirrored publish op
        op = "publish"
    payload = int(start.get("payload") or 0)
    # op_start carries the published content for the publish op.
    start = dict(start, content=op_start.get("content") or start.get("content"))
    present = bool(result.get("present"))
    size = int(result.get("size") or 0)
    sig = str(result.get("sig") or "")
    tail = str(result.get("tail") or "")
    if op == "publish":
        if not present or size == 0:
            return "P3", "%s absent" % name
        new = (start.get("content") or "MANIFEST-000003")
        if tail.endswith((new + "\n").encode().hex()):
            return "P1", "%s holds new name" % name
        if tail.endswith(OLD_CURRENT.hex()):
            return "P0", "%s holds old name" % name
        return "P2", "%s holds neither old nor new" % name
    if op == "append":
        if not present:
            return "P3", "%s absent" % name
        full = OLD_MANIFEST + b"R" * payload
        if size == len(OLD_MANIFEST) and sig == fnv1a(OLD_MANIFEST):
            return "P0", "append not present, old content intact"
        if size == len(full) and sig == fnv1a(full):
            return "P1", "append durable"
        if size == len(full) and sig == fnv1a(OLD_MANIFEST + bytes(payload)):
            return "P2z", "size durable, appended bytes zero"
        return "P2", "size=%d, content matches neither state" % size
    if op == "sst":
        if not present:
            return "P0", "%s absent" % name
        if size == payload and sig == fnv1a(b"E" * payload):
            return "P1", "new file durable"
        if size == payload and sig == fnv1a(bytes(payload)):
            return "P2z", "size durable, file bytes zero"
        return "P2", "size=%d, content matches neither state" % size
    return "PX", "unknown op %s" % op


def judge(tag, d):
    """Return one dict describing the trial in directory d."""
    parsed = parse_tag(tag)
    row = {"tag": tag, "class": "PX", "reason": "", "group": tag}
    if not parsed:
        row["reason"] = "tag does not name an arm/target/delay/trial"
        return row
    arm, target, delay, trial_no = parsed
    row["group"] = "%s %s d%d" % (arm, target, delay)
    trial = load_jsonl(os.path.join(d, "manifest-trial.jsonl"))
    rec = load_jsonl(os.path.join(d, "manifest-recover.jsonl"))
    runlog = read_text(os.path.join(d, "run.log"))
    start = one(trial, "trial_start")
    op_end = one(trial, "op_end")
    flush = one(trial, "flush_end")
    problems = []
    if start is None:
        problems.append("no trial_start")
        start = {}
    if op_end is None:
        problems.append("no op_end")
    elif op_end.get("status") != "ok":
        problems.append("op_end status=%s err=%s" % (op_end.get("status"), op_end.get("err")))
    op = start.get("op")
    op_start = one(trial, "op_start") or {}
    if flush is None:
        problems.append("no flush_end (candidate flush never ran)")
    else:
        row["flush_status"] = flush.get("status")
        row["flush_ok"] = flush.get("ok")
        if flush.get("status") != FLUSH_STATUS.get(op) or flush.get("ok") is not True:
            problems.append("flush_end status=%s ok=%s err=%s dir_ok=%s" % (
                flush.get("status"), flush.get("ok"), flush.get("err"), flush.get("dir_ok")))
    row["rename_flags"] = op_end.get("rename_flags") if op_end else None
    # Probe builds: r1 = pe-e37.iso (M2 flushed the parent directory AFTER the
    # data write, with a GENERIC_READ|FILE_APPEND_DATA handle); r2 = pe-e37b.iso
    # (M2 in production order, GENERIC_WRITE directory handle, presync_dir
    # event).  r3 = pe-e37c.iso and r4 = pe-e37d.iso link this repository's
    # Windows env (arms L1/L2); r3 ran the linked ops in the wrong directory.
    # The file is written by e37-run3.sh / e37-run4.sh; older trials fall
    # back to r1.
    probe = "r1"
    ptxt = read_text(os.path.join(d, "probe.txt"))
    for rev, iso in (("r2", "pe-e37b.iso"), ("r3", "pe-e37c.iso"), ("r4", "pe-e37d.iso"), ("r5", "pe-e37e.iso")):
        if ptxt and re.search(r"^iso=%s$" % re.escape(iso), ptxt, re.M):
            probe = rev
    row["probe"] = probe
    if arm == "M2":
        pre = one(trial, "presync_dir")
        if ptxt is None:
            probe = "r2" if pre is not None else "r1"
            row["probe"] = probe
        if probe == "r2":
            if pre is None:
                problems.append("probe r2 but no presync_dir event")
            elif pre.get("dir_ok") is not True or pre.get("dir_err") != 0:
                problems.append("presync_dir ok=%s err=%s" % (pre.get("dir_ok"), pre.get("dir_err")))
    row["group"] += " [probe %s]" % probe
    # trial_start carries no trial number; the tag is the only source for it.
    p, facts = check_kill(load_json(os.path.join(d, "kill-receipt.json")),
                          start.get("arm"), trial_no, flush.get("t") if flush else None, "kill")
    problems += p
    p, recfacts = check_kill(load_json(os.path.join(d, "kill-receipt-rec.json")),
                             start.get("arm"), trial_no, None, "recovery")
    problems += p
    facts.update(recfacts)
    row.update(facts)
    if start.get("arm") != arm:
        problems.append("trial_start is arm=%s" % start.get("arm"))
    # Every E37 trial must run on the E35 baseline directory of the baseline
    # image (file record 281474976710693), and the file under test must be in
    # its baseline state before the operation.  (E37 smoke trial
    # L1-MANIFEST-000002-d0-99 ran in the E34 directory; reading its events
    # caught it, this check makes the classifier catch it too.)
    if start and start.get("dir") != "C:\\e35\\db":
        problems.append("trial ran in %s, not C:\\e35\\db" % start.get("dir"))
    dirinfo = one(trial, "dir_info") or {}
    if dirinfo.get("dir_record") != 281474976710693:
        problems.append("dir_record=%s, baseline directory is 281474976710693" % dirinfo.get("dir_record"))
    target = start.get("name")
    if op == "append" and op_end is not None and op_end.get("status") == "ok" \
            and op_end.get("old_size") != 25:
        problems.append("append target was %s bytes, not the 25-byte seed" % op_end.get("old_size"))
    if op_start:
        seed = {"MANIFEST-000002": 25, "CURRENT": 16}.get(target) if op in ("lsync", "lpub") else None
        if seed is not None and not (op_start.get("existed") is True and op_start.get("old_size") == seed):
            problems.append("target %s before the op: existed=%s size=%s, want %d-byte seed" % (
                target, op_start.get("existed"), op_start.get("old_size"), seed))
        if op in ("lsync", "lpub") and target in ("MANIFEST-000003", "XURRENT") \
                and op_start.get("existed") is not False:
            problems.append("target %s already existed before the op" % target)
    if runlog is None:
        problems.append("no run.log")
    else:
        if not re.search(r"^replay: .*cut=LAST", runlog, re.M):
            problems.append("run.log has no LAST replay")
        if "==== DONE" not in runlog:
            problems.append("run.log has no DONE marker")
        hit = [m for m in BAD_MARKERS if m in runlog]
        if hit:
            problems.append("run.log: " + ", ".join(hit))
    rstart = one(rec, "recover_start")
    result = one(rec, "recover_result")
    if rstart is None:
        problems.append("no recover_start")
    elif rstart.get("expect") != start.get("name"):
        problems.append("recovery looked for %s, trial used %s" % (rstart.get("expect"), start.get("name")))
    if result is None:
        problems.append("no recover_result")
    else:
        row["size"] = result.get("size")
        row["sig"] = result.get("sig")
        row["entries"] = result.get("entries")
    if problems:
        row["reason"] = "; ".join(problems)
        return row
    klass, reason = classify(start, result, op_start)
    if klass is None:
        row["reason"] = "recover_result not ok"
        return row
    if op == "lcommit":
        payload = int(start.get("payload") or 0)
        pair = one(rec, "recover_pair")
        if pair is None:
            row["class"] = "PX"
            row["reason"] = "lcommit but no recover_pair event"
            return row
        row["pair"] = "%s/%s" % (pair.get("manifest_sig"), pair.get("current_tail"))
        m_ok = (pair.get("manifest_size") == payload and
                pair.get("manifest_sig") == fnv1a(b"E" * payload))
        c_ok = (pair.get("current_size") == 16 and
                pair.get("current_sig") == fnv1a(b"MANIFEST-000003\n"))
        if not (m_ok and c_ok):
            row["class"] = "P2"
            row["reason"] = "lcommit pair wrong: manifest_ok=%s current_ok=%s" % (m_ok, c_ok)
            return row
        # The pair check decides L3; classify() only looked at the MANIFEST.
        klass = "P1"
        reason = "new MANIFEST and CURRENT both intact"
    row["class"] = klass
    row["reason"] = reason
    return row


def summarize(rs):
    """Per-group counts with a Wilson 95% interval on the P1 rate."""
    n = sum(1 for r in rs if r["class"] != "PX")
    k = sum(1 for r in rs if r["class"] == "P1")
    z = 1.959964
    if n == 0:
        low = high = None
    else:
        p = k / n
        denom = 1 + z * z / n
        center = (p + z * z / (2 * n)) / denom
        half = z * ((p * (1 - p) / n + z * z / (4 * n * n)) ** 0.5) / denom
        low, high = max(0.0, center - half), min(1.0, center + half)
    return {
        "trials": len(rs),
        "valid_trials": n,
        "invalid_trials": len(rs) - n,
        "classes": {c: sum(1 for r in rs if r["class"] == c) for c in CLASSES},
        "p1_rate": (k / n) if n else None,
        "p1_wilson_95": [round(low, 4), round(high, 4)] if n else None,
        "exact_upper_95_on_unobserved_outcome": (round(1 - 0.05 ** (1 / n), 4) if n else None),
    }


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    root = sys.argv[1]
    rows = [judge(os.path.basename(d), d)
            for d in sorted(glob.glob(os.path.join(root, "*"))) if os.path.isdir(d)]
    fields = ["tag", "group", "probe", "class", "reason", "rename_flags", "flush_status",
              "flush_ok",
              "kill_after_flush_ms", "kill_latency_ms", "kill_delay_ms",
              "recovery_latency_ms", "size", "sig", "entries"]
    groups = {}
    for r in rows:
        groups.setdefault(r["group"], []).append(r)
    for g in sorted(groups):
        rs = groups[g]
        counts = {c: sum(1 for r in rs if r["class"] == c) for c in CLASSES}
        valid = sum(v for k, v in counts.items() if k != "PX")
        print("%-28s valid=%-3d %s" % (g, valid, {k: v for k, v in counts.items() if v}))
        for r in rs:
            print("    %-26s %-3s %s" % (r["tag"], r["class"], r["reason"]))
    print()
    if len(sys.argv) > 2:
        with open(sys.argv[2], "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=fields, extrasaction="ignore")
            w.writeheader()
            w.writerows(rows)
        print("wrote", sys.argv[2], len(rows), "rows")
    if len(sys.argv) > 3:
        summary = {
            "trials_total": len(rows),
            "per_group": {g: summarize(rs) for g, rs in sorted(groups.items())},
            "invalid": {r["tag"]: r["reason"] for r in rows if r["class"] == "PX"},
            "note": "P2z = size durable, newly written bytes all zero; P2 = neither old "
                    "nor new state; P3 = the published name is absent; PX = invalid trial "
                    "(not counted); P1_wilson_95 = Wilson score interval on the P1 rate "
                    "over valid trials",
        }
        with open(sys.argv[3], "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=1, sort_keys=True)
            f.write("\n")
        print("wrote", sys.argv[3])


if __name__ == "__main__":
    main()
