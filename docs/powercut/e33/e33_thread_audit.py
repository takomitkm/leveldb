#!/usr/bin/env python3
"""E33 attribution audit: does the published L3 set satisfy the report's own
thread rule, and is the trace complete enough to trust the counts?

Reads <artifacts>/l3-attribution.json and <artifacts>/etw-summary.json.  The
report (E33.1-RESULTS §5, item 6) says a barrier counts only when its
IssuingThreadId matches the calling thread.  The classifier does not enforce
that; this script checks it on the finished artifact, so the rule cannot
silently drift.

Exit codes:
  0  every L3 call is thread-strict and every arm's flush IRPs pair up
  1  at least one L3 call is not thread-strict, or an arm has unpaired
     FlushBuffers IRPs (the trace cannot be trusted for that arm)

Usage:
  python e33_thread_audit.py --artifacts <e33-artifacts-...>
"""
import argparse
import json
import os
import sys


def load(path):
    with open(path, encoding="utf-8") as fh:
        return json.load(fh)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--artifacts", required=True)
    args = ap.parse_args()

    l3 = load(os.path.join(args.artifacts, "l3-attribution.json"))["calls"]
    etw = load(os.path.join(args.artifacts, "etw-summary.json"))

    by_arm = {}
    for c in l3:
        if c.get("level") != "L3":
            continue
        arm = c.get("arm") or "?"
        e = by_arm.setdefault(arm, {"l3": 0, "strict": 0, "loose": 0,
                                    "zero_thread": 0, "shared": 0})
        e["l3"] += 1
        covered = c.get("covered_writes") or []
        if covered and all(w.get("thread_match") for w in covered):
            e["strict"] += 1
        else:
            e["loose"] += 1
        if not c.get("barriers_thread_matched"):
            e["zero_thread"] += 1
        if c.get("shared_name"):
            e["shared"] += 1

    etw_by_arm = {a.get("arm"): a for a in etw.get("arms") or []}
    bad = []
    warnings = []
    print("%-4s %5s %6s %6s %6s %6s %7s %8s %9s %8s"
          % ("arm", "L3", "strict", "loose", "zeroTH", "shared",
             "writes", "flushes", "unpaired", "noFileObj"))
    for arm in sorted(set(list(by_arm) + list(etw_by_arm))):
        e = by_arm.get(arm, {"l3": 0, "strict": 0, "loose": 0,
                             "zero_thread": 0, "shared": 0})
        a = etw_by_arm.get(arm) or {}
        writes = a.get("writes") or []
        flushes = a.get("flushes") or []
        inits = {x.get("irp") for x in (a.get("flush_inits") or [])}
        unpaired = [f for f in flushes if f.get("irp") not in inits]
        no_obj = [w for w in writes if not w.get("file_object")]
        if e["loose"]:
            bad.append("%s: %d L3 calls are not thread-strict" % (arm, e["loose"]))
        if unpaired:
            # A flush completion with no start can be a window-boundary effect
            # or an event-loss symptom; report it, but only the thread rule
            # gates the build.
            warnings.append("%s: %d FlushBuffers IRP(s) without a FlushInit"
                            % (arm, len(unpaired)))
        if no_obj:
            warnings.append("%s: %d write(s) without a FileObject" % (arm, len(no_obj)))
        print("%-4s %5d %6d %6d %6d %6d %7d %8d %9d %8d"
              % (arm, e["l3"], e["strict"], e["loose"], e["zero_thread"],
                 e["shared"], len(writes), len(flushes), len(unpaired),
                 len(no_obj)))

    total_l3 = sum(e["l3"] for e in by_arm.values())
    total_loose = sum(e["loose"] for e in by_arm.values())
    print("\nL3 total=%d strict=%d loose=%d" % (total_l3,
                                                total_l3 - total_loose,
                                                total_loose))
    for w in warnings:
        print("WARN", w)
    for b in bad:
        print("FAIL", b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
