#!/usr/bin/env python3
"""E36-SM - classify the S0/S1/M0/M1 trials, separating the zero-fill state.

The generic classifier (e35-classify.py) labels a present-but-wrong file P2.
For the no-flush arms the observed P2 state is specific and must be reported
separately:

  P2z  the file's size is durable but the newly written bytes are all zero:
       * op=sst:    size == payload and sig == FNV-1a(zeros(payload))
       * op=append: size == old_size + payload and
                    sig == FNV-1a(seed + zeros(payload)), where `seed` is the
                    baseline MANIFEST body recovered from a P0 append trial
                    (the recovery report's 32-byte tail holds the whole
                   25-byte seed when the append did not land).

Usage:
  python e36-sm-verify.py --work-dir e36-sm \
      --out e36-sm-summary.json --trials-csv e36-sm-trials.csv
"""
import argparse
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
E35_DIR = os.path.normpath(os.path.join(HERE, "..", "e35"))


def load_classifier():
    path = os.path.join(E35_DIR, "e35-classify.py")
    spec = importlib.util.spec_from_file_location("e35_classify", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def recover_seed(trials):
    """Baseline MANIFEST bytes from a P0 append trial (tail is the whole file)."""
    for t in trials:
        info, rec, _ = t
        if info.get("op") == "append" and rec.get("report") \
                and rec.get("size") == info.get("old_size"):
            tail = (rec.get("tail") or "").lower()
            if tail:
                return bytes.fromhex(tail)
    return None


def zero_subclass(cls, info, rec, seed, fnv):
    if cls != "P2":
        return cls
    op = info.get("op")
    payload = int(info.get("payload") or 0)
    if payload <= 0:
        return cls
    if op in ("sst", "create"):
        if rec.get("size") == payload \
                and rec.get("sig") == "%016x" % fnv(b"\0" * payload):
            return "P2z"
    elif op == "append" and seed is not None:
        want = (info.get("old_size") or 0) + payload
        if rec.get("size") == want \
                and rec.get("sig") == "%016x" % fnv(seed + b"\0" * payload):
            return "P2z"
    return cls


def wilson(successes, n, z=1.959963984540054):
    if n <= 0:
        return None, None
    p = successes / n
    denom = 1.0 + z * z / n
    center = (p + z * z / (2.0 * n)) / denom
    half = z * ((p * (1.0 - p) / n + z * z / (4.0 * n * n)) ** 0.5) / denom
    return round(max(0.0, center - half), 4), round(min(1.0, center + half), 4)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--work-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--trials-csv", default=None)
    args = ap.parse_args()
    cl = load_classifier()

    trials = []
    for tag in sorted(os.listdir(args.work_dir)):
        d = os.path.join(args.work_dir, tag)
        if not os.path.isdir(d):
            continue
        tm = os.path.join(d, "manifest-trial.jsonl")
        if not os.path.exists(tm):
            print("%-16s MISSING-MANIFEST" % tag)
            continue
        info = cl.summarize_trial(cl.read_events(tm))
        rec = cl.summarize_recovery(
            cl.read_events(os.path.join(d, "manifest-recover.jsonl")))
        trials.append((tag, info, rec, cl.classify(info, rec)))

    seed = recover_seed([(i, r, v) for _, i, r, v in trials])
    rows = []
    for tag, info, rec, verdict in trials:
        cls = zero_subclass(verdict["class"], info, rec, seed, cl.fnv1a)
        rows.append({"tag": tag, "arm": info.get("arm"), "op": info.get("op"),
                     "payload": int(info.get("payload") or 0),
                     "old_size": info.get("old_size"),
                     "size": rec.get("size"), "sig": rec.get("sig"),
                     "class": cls, "reasons": verdict["reasons"]})
        print("%-16s %-3s %-6s size=%-5s %s" %
              (tag, cls, info.get("op"), rec.get("size"),
               verdict["reasons"][0]))

    groups = {}
    for r in rows:
        groups.setdefault("%s/%s" % (r["arm"], r["op"]), []).append(r)
    per_arm = {}
    for key, group in sorted(groups.items()):
        counts = {c: 0 for c in ("P0", "P1", "P2", "P2z", "P3", "PX")}
        for r in group:
            counts[r["class"]] = counts.get(r["class"], 0) + 1
        valid = len(group) - counts["PX"]
        lo, hi = wilson(counts["P1"], valid) if valid else (None, None)
        unobserved = None
        if valid and counts["P1"] in (0, valid):
            unobserved = cl.upper_bound(valid)
        per_arm[key] = {
            "trials": len(group), "valid_trials": valid, "classes": counts,
            "publish_rate": round(counts["P1"] / valid, 4) if valid else None,
            "publish_wilson_95": [lo, hi],
            "exact_upper_95_on_unobserved_outcome": unobserved,
        }

    payload = {"trials_total": len(rows), "per_arm": per_arm,
               "recovered_seed_hex": seed.hex() if seed else None,
               "note": "P2z = size durable, newly written bytes all zero; "
                       "P2 = present but the zero-fill model does not match"}
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=1)
    if args.trials_csv:
        with open(args.trials_csv, "w", encoding="utf-8", newline="\n") as fh:
            fh.write("tag,arm,op,payload,old_size,size,sig,class,reason\n")
            for r in rows:
                fh.write("%s,%s,%s,%s,%s,%s,%s,%s,%s\n" % (
                    r["tag"], r["arm"], r["op"], r["payload"],
                    r["old_size"] or "", r["size"] or "", r["sig"] or "",
                    r["class"], r["reasons"][0].replace(",", ";")))
    print("\n%-6s %-6s %-3s %-3s %-3s %-3s %s" %
          ("arm", "op", "P0", "P1", "P2", "P2z", "n"))
    for key, v in sorted(per_arm.items()):
        c = v["classes"]
        arm, op = key.split("/")
        print("%-6s %-6s %-3d %-3d %-3d %-3d %d" %
              (arm, op, c["P0"], c["P1"], c["P2"], c["P2z"], v["trials"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
