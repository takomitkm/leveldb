#!/usr/bin/env python3
"""Render the E37 result tables from the analyzer output.

Usage: python render_e37_tables.py <e37-summary.json> [<trials.csv>]

The tables are generated from the classified evidence, so no number in the
report is transcribed by hand.  Everything it prints is derived from the
per-trial classification in analyze_e37.py.
"""
import csv
import json
import re
import sys


def group_order(name):
    """Sort key: arm (C4, L1, L2, M2), then target, then delay."""
    arm = name.split(" ", 1)[0]
    order = {"C4": 0, "L1": 1, "L2": 2, "M2": 3}
    return (order.get(arm, 9), name)


def fmt_counts(summary):
    return summary["classes"]


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="utf-8") as f:
        data = json.load(f)
    groups = data["per_group"]
    print("| Arm / shape | Probe | n | valid | P0 | P1 | P2 | P2z | P3 | PX | P1 rate | Wilson 95% |")
    print("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|")
    for name in sorted(groups, key=group_order):
        g = groups[name]
        c = g["classes"]
        m = re.search(r" \[probe (r[0-9]+)\]$", name)
        probe = m.group(1) if m else "?"
        label = name[:m.start()] if m else name
        rate = "n/a" if g["p1_rate"] is None else "%.3f" % g["p1_rate"]
        w = g["p1_wilson_95"]
        wtxt = "n/a" if w is None else "%.3f-%.3f" % (w[0], w[1])
        print("| %s | %s | %d | %d | %d | %d | %d | %d | %d | %d | %s | %s |" % (
            label, probe, g["trials"], g["valid_trials"], c["P0"], c["P1"], c["P2"],
            c["P2z"], c["P3"], c["PX"], rate, wtxt))
    print()
    invalid = data.get("invalid") or {}
    if invalid:
        print("Invalid trials (not counted):")
        for tag in sorted(invalid):
            print("* `%s` - %s" % (tag, invalid[tag]))
    if len(sys.argv) > 2:
        with open(sys.argv[2], encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f))
        print()
        print("Per-trial table:")
        print("| Tag | Probe | Class | Size | FNV-1a | Reason |")
        print("|---|---|---|---:|---|---|")
        for r in rows:
            print("| `%s` | %s | %s | %s | `%s` | %s |" % (
                r["tag"], r["probe"], r["class"], r.get("size", ""),
                r.get("sig", ""), r["reason"]))


if __name__ == "__main__":
    main()
