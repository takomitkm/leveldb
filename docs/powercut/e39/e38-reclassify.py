#!/usr/bin/env python3
"""Reclassify E38 archived trials with the strict E39 state-table verifier.

Reads the archived manifest-trial.jsonl / manifest-recover.jsonl of each trial,
extracts (workload, step, cut) from the trial_start event and the recovered
directory snapshot, and checks it against e39_state_table.check().

This NEVER modifies the original E38 evidence or its all.csv/all.json.  It
writes a separate e38-reclassified.(csv,json) next to this script so the
original 36/36 weak-shape PASS can be compared side by side with the strict
result, exactly as the E39 task requires.
"""
import csv
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e39_state_table as st  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "e38")
RESULTS = os.path.join(ROOT, "results")
OUTDIR = os.path.dirname(os.path.abspath(__file__))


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


def one(events, ev):
    return next((e for e in events if e.get("ev") == ev), None)


def parse_tag(tag):
    import re
    m = re.match(r"^E38-([EZYRDO])-w(\d)s(\d+)c(\d)-(\d+)$", tag)
    if not m:
        return None
    return int(m.group(2)), int(m.group(3)), int(m.group(4))


def main():
    rows = []
    for tag in sorted(os.listdir(RESULTS)):
        d = os.path.join(RESULTS, tag)
        if not (tag.startswith("E38-") and os.path.isdir(d)):
            continue
        parsed = parse_tag(tag)
        trial = load_jsonl(os.path.join(d, "manifest-trial.jsonl"))
        rec = load_jsonl(os.path.join(d, "manifest-recover.jsonl"))
        start = one(trial, "trial_start") or {}
        if parsed is None:
            rows.append({"tag": tag, "verdict": "INVALID",
                         "reason": "tag parse failed"})
            continue
        widx_tag, step_tag, cut_tag = parsed
        widx = start.get("workload", widx_tag)
        step = start.get("step", step_tag)
        cut = start.get("cut", cut_tag)
        rstart = one(rec, "recover_start") or {}
        verify = one(rec, "recover_verify") or {}
        snap_ok = one(rec, "recover_snapshot")
        obs = {}
        for e in rec:
            if e.get("ev") == "snapshot_entry" and e.get("set") == "recover_snapshot":
                obs[e["name"]] = tuple(e.get("records", []))
        problems = []
        if (widx, step, cut) != (widx_tag, step_tag, cut_tag):
            problems.append("tag/event mismatch: tag=%s event=%s" %
                            ((widx_tag, step_tag, cut_tag), (widx, step, cut)))
        if snap_ok is None or snap_ok.get("ok") is not True:
            problems.append("recover_snapshot not ok")
        if verify.get("ok") is not True:
            problems.append("guest recover_verify ok=%s" % verify.get("ok"))
        if problems:
            rows.append({"tag": tag, "workload": widx, "step": step, "cut": cut,
                         "verdict": "INVALID", "reason": "; ".join(problems)})
            continue
        ok, reason = st.check(widx, step, cut, obs)
        rows.append({"tag": tag, "workload": widx, "step": step, "cut": cut,
                     "verdict": "PASS" if ok else "STRICT_FAIL",
                     "reason": reason,
                     "snapshot": json.dumps(obs, sort_keys=True)})

    fields = ["tag", "workload", "step", "cut", "verdict", "reason", "snapshot"]
    csv_path = os.path.join(OUTDIR, "e38-reclassified.csv")
    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)
    verdicts = {}
    for r in rows:
        verdicts[r["verdict"]] = verdicts.get(r["verdict"], 0) + 1
    summary = {"total": len(rows), "verdicts": verdicts,
               "note": "STRICT_FAIL = the archived recovery state is NOT in "
                       "the exact allowed-state set for its (workload, step, "
                       "cut); original E38 all.csv is untouched."}
    with open(os.path.join(OUTDIR, "e38-reclassified.json"), "w",
              encoding="utf-8") as f:
        json.dump(summary, f, indent=1, sort_keys=True)
        f.write("\n")
    print("reclassified %d trials: %s" % (len(rows), verdicts))
    for r in rows:
        if r["verdict"] != "PASS":
            print("  %s w%s s%s c%s: %s %s" %
                  (r["tag"], r["workload"], r["step"], r["cut"],
                   r["verdict"], r["reason"]))


if __name__ == "__main__":
    main()
