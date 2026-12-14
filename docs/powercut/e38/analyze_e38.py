#!/usr/bin/env python3
"""Classify E38 fs-order crash-rig trials from the raw evidence in each dir.

Usage: python analyze_e38.py <trials-dir> [out.csv] [out.json]

Every trial is a crash cut at a (workload, step, sub) point.  A trial counts
only when the whole harness chain is evidenced:
  * trial_start, pre_snapshot (ok), sub_plan present;
  * every sub 0..cut reported ok (the operations under test actually ran);
  * op_end is ok;
  * the kill receipt shows the guest was terminated after the trigger the
    probe writes once the last sub returned (timestamp compared);
  * run.log has a LAST replay and a DONE marker, no failure marker;
  * the recovery boot produced recover_start, a readable recover_snapshot and
    a recover_verify.
Anything else is INVALID with its reason; an invalid trial is never judged by
its recovered state.

Outcome classes:
  PASS   the recovered directory satisfies the workload invariant
  FAIL   the invariant does not hold
  BADG   the guest's own verify and this independent re-check disagree

The invariant is re-derived here (a second implementation) from the recovery
snapshot entries (file name -> complete 8-byte records), then cross-checked
against the guest's recover_verify.ok.  Disagreement is reported as BADG, not
silently accepted: that comparison is a verifier self-check.  Raw data is not
modified.  This rig is a QEMU process-kill crash model with Windows' own NTFS
replay; it is not a physical power cut and not a documented Windows API
guarantee.
"""
import csv
import glob
import json
import os
import re
import sys

WORKLOAD_NAMES = [
    "create_before_delete",
    "delete_before_create",
    "rename_before_rename",
    "rename_before_write_to_another_file",
    "rename_before_write_to_log",
    "delete_before_write_to_log",
    "create_before_write_to_log",
]
ARM_DRIVER = {
    "E": "env-production",
    "Z": "env-nosync",
    "Y": "env-fileonly",
    "R": "win32-production",
    "D": "win32-parentdir",
    "O": "win32-nosync",
}
BAD_MARKERS = ("TRIGGER-TIMEOUT", "REPLAY-FAIL", "COPY-FAIL", "NO-PID",
               "LOGCOPY-FAIL", "EXISTS ", "GZIP-FAIL")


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


def read_text(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def one(events, ev):
    return next((e for e in events if e.get("ev") == ev), None)


def all_of(events, ev):
    return [e for e in events if e.get("ev") == ev]


def parse_tag(tag):
    m = re.match(r"^E38-([EZYRDO])-w(\d)s(\d+)c(\d)-(\d+)$", tag)
    if not m:
        return None
    return m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5))


# ----------------------------------------------------------- invariant re-check
def parse_names(entries):
    # entries: list of {"name":..., "records":[...]} with decimal names only.
    files = {}
    bad = []
    for e in entries:
        name = e["name"]
        if not re.fullmatch(r"(0|[1-9]\d*)", name):
            bad.append("non-decimal name '%s'" % name)
            continue
        files[int(name)] = e["records"]
    return files, bad


def invariant(widx, entries):
    """Return (ok, reason) for the recovered directory."""
    files, bad = parse_names(entries)
    if bad:
        return False, "; ".join(bad)
    ids = sorted(files)

    def last(i):
        return files[i][-1] if files.get(i) else None

    if widx == 0:  # create_before_delete
        if not (1 <= len(ids) <= 3):
            return False, "expected 1-3 files, got %d" % len(ids)
        for a, b in zip(ids, ids[1:]):
            if a + 1 != b:
                return False, "not consecutive: %d and %d" % (a, b)
        return True, ""
    if widx == 1:  # delete_before_create
        if len(ids) > 1:
            return False, "expected 0-1 files, got %d" % len(ids)
        return True, ""
    if widx == 2:  # rename_before_rename
        if len(ids) != 2:
            return False, "expected exactly 2 files, got %d" % len(ids)
        if ids[0] + 1 != ids[1]:
            return False, "not consecutive: %d and %d" % (ids[0], ids[1])
        return True, ""
    if widx == 3:  # rename_before_write_to_another_file
        if len(ids) != 2 or ids[0] + 1 != ids[1]:
            return False, "expected 2 consecutive files, got %s" % ids
        n = ids[0]
        a = last(n)
        b = last(n + 1)
        if a is None:
            return False, "renamed file %d has no record" % n
        if b is None:
            return False, "written file %d has no record" % (n + 1)
        if a != n and a != n + 2:
            return False, "file %d holds %s, want %d or %d" % (n, a, n, n + 2)
        if b != n + 1:
            return False, "file %d holds %s, want %d" % (n + 1, b, n + 1)
        return True, ""
    if widx == 4:  # rename_before_write_to_log
        if len(ids) != 2:
            return False, "expected 2 files, got %d" % len(ids)
        if 0 not in files:
            return False, "log file 0 missing"
        n = last(0)
        if n is None:
            return False, "log file 0 has no record"
        other = ids[1] if ids[0] == 0 else ids[0]
        if other != n and other != n + 1:
            return False, "log says %s or %s, other file is %d" % (n, n + 1, other)
        return True, ""
    if widx == 5:  # delete_before_write_to_log
        if not (1 <= len(ids) <= 2):
            return False, "expected 1-2 files, got %d" % len(ids)
        if 0 not in files:
            return False, "log file 0 missing"
        n = last(0)
        if n is None:
            return False, "log file 0 has no record"
        if len(ids) == 2:
            other = ids[1] if ids[0] == 0 else ids[0]
            if other != n + 1:
                return False, "log says file %d deleted, but %d present" % (n + 1, other)
        return True, ""
    if widx == 6:  # create_before_write_to_log
        if not (1 <= len(ids) <= 3):
            return False, "expected 1-3 files, got %d" % len(ids)
        if 0 not in files:
            return False, "log file 0 missing"
        n = last(0)
        if n is None:
            return False, "log file 0 has no record"
        if len(ids) == 2:
            other = ids[1] if ids[0] == 0 else ids[0]
            if other != n and other != n + 1:
                return False, "log says file %d created, got %d" % (n, other)
        elif len(ids) == 3:
            if ids != [0, n, n + 1]:
                return False, "log says file %d created, got %s" % (n, ids)
        return True, ""
    return False, "unknown workload %d" % widx


def snapshot_entries(events, set_name):
    out = []
    for e in events:
        if e.get("ev") == "snapshot_entry" and e.get("set") == set_name:
            out.append({"name": e["name"], "records": e.get("records", [])})
    return out


def check_kill(receipt, arm, trial_no, after_ticks, label):
    problems = []
    facts = {}
    if not receipt:
        return ["%s: no kill receipt" % label], facts
    if receipt.get("result") != "detected" or not receipt.get("kill_done_mono_ns"):
        problems.append("%s: guest not killed (%s)" % (label, receipt.get("result")))
        return problems, facts
    latency = (receipt["kill_done_mono_ns"] - receipt["detected_mono_ns"]) / 1e6
    facts[label + "_latency_ms"] = round(latency, 1)
    token = str(receipt.get("token") or "").split(",")
    if len(token) < 4:
        problems.append("%s: unparsable token" % label)
        return problems, facts
    if token[1] != arm or token[2] != str(trial_no):
        problems.append("%s: token is for %s/%s" % (label, token[1], token[2]))
    stamp = int(token[3][:18]) if re.match(r"\d{18,}$", token[3]) else None
    if stamp is None:
        problems.append("%s: token has no timestamp" % label)
    elif after_ticks is not None and stamp < after_ticks:
        problems.append("%s: trigger predates the last sub" % label)
    return problems, facts


def judge(tag, d):
    row = {"tag": tag, "class": "INVALID", "reason": "", "group": tag}
    parsed = parse_tag(tag)
    if not parsed:
        row["reason"] = "tag does not name an arm/workload/step/cut/trial"
        return row
    arm, widx, step, cut, trial_no = parsed
    row["group"] = "%s w%d (%s) step%d cut%d" % (arm, widx, WORKLOAD_NAMES[widx], step, cut)
    row["driver"] = ARM_DRIVER.get(arm, "unknown")

    trial = load_jsonl(os.path.join(d, "manifest-trial.jsonl"))
    rec = load_jsonl(os.path.join(d, "manifest-recover.jsonl"))
    runlog = read_text(os.path.join(d, "run.log"))
    start = one(trial, "trial_start")
    problems = []
    if start is None:
        problems.append("no trial_start")
        start = {}
    if start.get("arm") != arm:
        problems.append("trial_start arm=%s" % start.get("arm"))
    if start.get("workload") != widx:
        problems.append("trial_start workload=%s" % start.get("workload"))
    if start.get("dir") != "C:\\e38\\w%d" % widx:
        problems.append("trial ran in %s" % start.get("dir"))

    # baseline state proven
    pre_ok = one(trial, "pre_snapshot")
    if pre_ok is None or pre_ok.get("ok") is not True:
        problems.append("pre_snapshot not ok")

    # the operations under test all ran
    sub_plan = one(trial, "sub_plan")
    subs = all_of(trial, "sub_end")
    if sub_plan is None:
        problems.append("no sub_plan")
    else:
        if cut >= sub_plan.get("subs", 0):
            problems.append("cut %d >= subs %d" % (cut, sub_plan.get("subs", 0)))
    if len(subs) != cut + 1:
        problems.append("expected %d sub_end, got %d" % (cut + 1, len(subs)))
    failed_sub = next((s for s in subs if s.get("ok") is not True), None)
    if failed_sub is not None:
        problems.append("sub %s (%s) ok=false: %s" %
                        (failed_sub.get("sub"), failed_sub.get("name"), failed_sub.get("err")))
    op_end = one(trial, "op_end")
    if op_end is None or op_end.get("status") != "ok":
        problems.append("op_end status=%s" % (op_end.get("status") if op_end else None))

    # kill timing relative to the last sub
    last_sub_ticks = subs[-1].get("t") if subs else None
    p, facts = check_kill(json_load(os.path.join(d, "kill-receipt.json")),
                          arm, trial_no, last_sub_ticks, "kill")
    problems += p
    p2, f2 = check_kill(json_load(os.path.join(d, "kill-receipt-rec.json")),
                        arm, trial_no, None, "recovery")
    problems += p2
    facts.update(f2)
    row.update(facts)

    # crash image + replay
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

    # recovery evidence
    rstart = one(rec, "recover_start")
    if rstart is None:
        problems.append("no recover_start")
    elif rstart.get("workload") != widx:
        problems.append("recovery looked at workload %s" % rstart.get("workload"))
    recover_entries = snapshot_entries(rec, "recover_snapshot")
    rec_snap_ok = one(rec, "recover_snapshot")
    bad_entries = [e for e in rec if e.get("ev") == "snapshot_bad"]
    if rec_snap_ok is None or rec_snap_ok.get("ok") is not True:
        problems.append("recover_snapshot not ok")
    if bad_entries:
        problems.append("recover has unreadable entry: %s" % bad_entries[0].get("err"))

    if problems:
        row["reason"] = "; ".join(problems)
        return row

    # independent invariant re-check from the recovery snapshot
    ok, reason = invariant(widx, recover_entries)
    guest = one(rec, "recover_verify")
    guest_ok = guest.get("ok") if guest else None
    row["guest_ok"] = guest_ok
    row["py_ok"] = ok
    row["entries"] = len(recover_entries)
    if guest is None:
        row["class"] = "INVALID"
        row["reason"] = "no recover_verify event"
        return row
    if guest_ok != ok:
        row["class"] = "BADG"
        row["reason"] = "guest verify=%s but independent re-check=%s (%s)" % (
            guest_ok, ok, reason or "holds")
        return row
    if ok:
        row["class"] = "PASS"
        row["reason"] = "invariant holds after replay"
    else:
        row["class"] = "FAIL"
        row["reason"] = reason
    return row


def json_load(path):
    text = read_text(path)
    if text is None:
        return None
    try:
        return json.loads(text)
    except ValueError:
        return None


def summarize(rs):
    n = sum(1 for r in rs if r["class"] != "INVALID")
    p = sum(1 for r in rs if r["class"] == "PASS")
    z = 1.959964
    if n == 0:
        low = high = None
    else:
        fr = p / n
        denom = 1 + z * z / n
        center = (fr + z * z / (2 * n)) / denom
        half = z * ((fr * (1 - fr) / n + z * z / (4 * n * n)) ** 0.5) / denom
        low, high = max(0.0, center - half), min(1.0, center + half)
    return {
        "attempted": len(rs),
        "valid": n,
        "invalid": len(rs) - n,
        "classes": {c: sum(1 for r in rs if r["class"] == c)
                    for c in ("PASS", "FAIL", "BADG", "INVALID")},
        "pass_rate": (p / n) if n else None,
        "pass_wilson_95": [round(low, 4), round(high, 4)] if n else None,
    }


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    root = sys.argv[1]
    rows = [judge(os.path.basename(d), d)
            for d in sorted(glob.glob(os.path.join(root, "*"))) if os.path.isdir(d)]
    fields = ["tag", "group", "driver", "class", "reason", "guest_ok", "py_ok",
              "entries", "kill_latency_ms", "recovery_latency_ms"]
    groups = {}
    for r in rows:
        groups.setdefault(r["group"], []).append(r)
    for g in sorted(groups):
        rs = groups[g]
        s = summarize(rs)
        print("%-34s valid=%-3d %s" % (g, s["valid"], {k: v for k, v in s["classes"].items() if v}))
        for r in rs:
            print("    %-30s %-7s %s" % (r["tag"], r["class"], r["reason"]))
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
            "invalid": {r["tag"]: r["reason"] for r in rows if r["class"] == "INVALID"},
            "disagreement": {r["tag"]: r["reason"] for r in rows if r["class"] == "BADG"},
            "note": "PASS = recovered directory satisfies the workload invariant "
                    "(guest Verify and this independent re-check agree); FAIL = "
                    "invariant violated; BADG = guest and re-check disagree; "
                    "INVALID = harness evidence incomplete (not counted).",
        }
        with open(sys.argv[3], "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=1, sort_keys=True)
            f.write("\n")
        print("wrote", sys.argv[3])


if __name__ == "__main__":
    main()
