#!/usr/bin/env python3
"""E35 - classify and aggregate the SST / MANIFEST / CURRENT trials.

Each trial directory holds the two external manifests written by the probe:

  manifest-trial.jsonl    trial_start / op_end / flush_end (complete through
                          flush_end before the cut)
  manifest-recover.jsonl  recover_start / recover_entry / recover_result, the
                          latter with size + FNV-1a + the last 32 bytes in
                          hex, read by the recovery guest after Windows'
                          replay

The classes are content-based, not presence-based:

  P1 published   the new state is what LevelDB would read
  P0 old         the previous state is intact (for CURRENT: still points at
                 the old manifest - crash-consistent, not durable)
  P2 corrupt     neither state (torn file, unreadable)
  PX invalid     missing evidence

Usage:
    python e35-classify.py --work-dir <dir> --out aggregate.json \
        [--trials-csv trials.csv] [--only P]
"""
import argparse
import csv
import glob
import json
import os
import sys
from typing import Dict, List, Optional


def read_events(path: str) -> List[dict]:
    out = []
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            try:
                out.append(json.loads(line))
            except json.JSONDecodeError:
                continue
    return out


def summarize_trial(events: List[dict]) -> dict:
    info = {"arm": None, "op": None, "name": None, "payload": 0,
            "content": None, "old_size": None, "flush_status": None,
            "op_status": None}
    for ev in events:
        kind = ev.get("ev")
        if kind == "trial_start":
            info["arm"] = ev.get("arm")
            info["op"] = ev.get("op")
            info["name"] = ev.get("name")
            info["payload"] = int(ev.get("payload") or 0)
        elif kind == "op_start":
            if ev.get("content") is not None:
                info["content"] = ev["content"]
        elif kind == "op_end":
            info["op_status"] = ev.get("status")
            if ev.get("old_size") is not None:
                info["old_size"] = int(ev["old_size"])
        elif kind == "flush_end":
            info["flush_status"] = ev.get("status")
    return info


def summarize_recovery(events: List[dict]) -> dict:
    out = {"present": None, "size": None, "sig": None, "tail": None,
           "entries": None, "report": False}
    for ev in events:
        if ev.get("ev") == "recover_result":
            out["report"] = True
            out["present"] = bool(ev.get("present"))
            out["size"] = int(ev.get("size") or 0)
            out["sig"] = ev.get("sig")
            out["tail"] = ev.get("tail")
            out["entries"] = ev.get("entries")
    return out


def fnv1a(data: bytes) -> int:
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def hex_tail(data: bytes, n: int = 32) -> str:
    return data[-n:].hex() if data else ""


def classify(info: dict, rec: dict) -> dict:
    op = info.get("op")
    if not rec["report"]:
        return {"class": "PX", "reasons": ["no recovery report"]}
    size = rec["size"]
    tail = (rec["tail"] or "").lower()
    if op in ("sst", "create"):
        payload = info["payload"]
        want = fnv1a(b"E" * payload)
        if rec["present"] and size == payload and rec["sig"] == "%016x" % want:
            return {"class": "P1", "reasons": ["size and content match"],
                    "expected_size": payload}
        if not rec["present"] or size == 0:
            return {"class": "P0", "reasons": ["absent after replay"]}
        return {"class": "P2",
                "reasons": ["present but size/content differ"],
                "expected_size": payload}
    if op == "append":
        payload = info["payload"]
        want_tail = hex_tail(b"R" * payload)
        if size == info["old_size"]:
            return {"class": "P0", "reasons": ["append not visible"]}
        if tail.endswith(want_tail):
            return {"class": "P1", "reasons": ["appended record present"]}
        return {"class": "P2",
                "reasons": ["size changed but the record is not intact"],
                "tail": tail, "expected_tail": want_tail}
    if op == "publish":
        old = (info.get("content_old") or "MANIFEST-000002") + "\n"
        new = (info.get("content") or "MANIFEST-000003") + "\n"
        # A missing CURRENT is its own failure mode: LevelDB cannot open the
        # database at all, which is worse than a rollback to the old name.
        nm = info.get("name") or "CURRENT"
        if not rec["present"] or size == 0:
            return {"class": "P3",
                    "reasons": ["%s is absent after replay" % nm]}
        if tail == hex_tail(new.encode()):
            return {"class": "P1", "reasons": ["%s holds the new name" % nm]}
        if nm == "CURRENT" and tail == hex_tail(old.encode()):
            return {"class": "P0", "reasons": ["%s holds the old name" % nm]}
        return {"class": "P2",
                "reasons": ["%s holds neither the old nor the new name" % nm],
                "tail": tail}
    return {"class": "PX", "reasons": ["unknown op %r" % op]}


def upper_bound(n: int, confidence: float = 0.95) -> Optional[float]:
    if n <= 0:
        return None
    return round(1.0 - (1.0 - confidence) ** (1.0 / n), 4)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--work-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--trials-csv", default=None)
    ap.add_argument("--only", default="")
    args = ap.parse_args()

    rows = []
    tags = sorted(os.path.basename(p) for p in
                  glob.glob(os.path.join(args.work_dir, "*"))
                  if os.path.isdir(p))
    for tag in tags:
        if args.only and args.only not in tag:
            continue
        d = os.path.join(args.work_dir, tag)
        tm = os.path.join(d, "manifest-trial.jsonl")
        rm = os.path.join(d, "manifest-recover.jsonl")
        if not os.path.exists(tm):
            print("%-24s MISSING-MANIFEST" % tag)
            continue
        info = summarize_trial(read_events(tm))
        rec = summarize_recovery(read_events(rm))
        verdict = classify(info, rec)
        rows.append({"tag": tag, "trial": info, "recovery": rec,
                     "verdict": verdict})
        print("%-24s %-3s %-8s %s" % (tag, verdict["class"],
                                      info.get("op"), verdict["reasons"][0]))

    groups: Dict[str, List[dict]] = {}
    for r in rows:
        key = "%s/%s" % (r["trial"].get("arm") or "?", r["trial"].get("op") or "?")
        groups.setdefault(key, []).append(r)

    per_arm = {}
    for key, group in sorted(groups.items()):
        counts = {c: 0 for c in ("P0", "P1", "P2", "P3", "PX")}
        for r in group:
            counts[r["verdict"]["class"]] += 1
        valid = len(group) - counts["PX"]
        failures = counts["P0"] + counts["P2"] + counts["P3"]
        per_arm[key] = {
            "trials": len(group),
            "valid_trials": valid,
            "classes": counts,
            "failure_probability_upper_bound_95": (
                upper_bound(valid) if valid and failures == 0 else None),
        }

    payload = {"trials_total": len(rows), "per_arm": per_arm,
               "note": "P0 = previous state intact (crash-consistent, not "
                       "durable); the bound applies only to arms with no "
                       "P0/P2 outcomes"}
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=1)

    if args.trials_csv:
        with open(args.trials_csv, "w", encoding="utf-8", newline="") as fh:
            wr = csv.writer(fh, lineterminator="\n")
            wr.writerow(["tag", "arm", "op", "class", "flush_status",
                         "size", "sig", "tail", "reason"])
            for r in rows:
                t, rec, v = r["trial"], r["recovery"], r["verdict"]
                wr.writerow([r["tag"], t.get("arm"), t.get("op"),
                             v["class"], t.get("flush_status"),
                             rec.get("size"), rec.get("sig"),
                             rec.get("tail"), v["reasons"][0]])

    print("e35-classify: %d trials, %d groups" % (len(rows), len(per_arm)))
    for key, e in sorted(per_arm.items()):
        print("  %-10s trials=%-3d P0=%-3d P1=%-3d P2=%-3d P3=%-3d PX=%-3d ub95=%s"
              % (key, e["trials"], e["classes"]["P0"], e["classes"]["P1"],
                 e["classes"]["P2"], e["classes"]["P3"],
                 e["classes"]["PX"],
                 e["failure_probability_upper_bound_95"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
