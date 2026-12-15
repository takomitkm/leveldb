#!/usr/bin/env python3
"""Self-test for the generated E39 order files (task 3.2 matrix integrity).

Asserts: every tier file parses, trial numbers are unique within a tier,
each line's arm/cut/workload is valid, the pilot covers every arm x main
workload exactly once, and the confirmation tier gives each decisive
(policy, workload) combination exactly 30 repeats.
Usage: python e39-order-selftest.py
"""
import collections
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "gen", os.path.join(HERE, "e39-gen-orders.py"))
GEN = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(GEN)


def load(name):
    out = []
    with open(os.path.join(HERE, name), encoding="utf-8") as f:
        for line in f:
            t = line.strip()
            if not t or t.startswith("#"):
                continue
            p = t.split()
            assert len(p) == 5, t
            out.append((p[0], int(p[1]), int(p[2]), int(p[3]), int(p[4])))
    return out


def main():
    pilot = load("e39-order-pilot.txt")
    breadth = load("e39-order-breadth.txt")
    confirmation = load("e39-order-confirmation.txt")
    for tier, rows in (("pilot", pilot), ("breadth", breadth),
                       ("confirmation", confirmation)):
        trials = [r[4] for r in rows]
        assert len(trials) == len(set(trials)), "%s: duplicate trial id" % tier
        for arm, w, cut, step, n in rows:
            assert arm in GEN.ARMS, (tier, arm)
            assert 0 <= w <= 6, (tier, w)
            assert cut in GEN.CUTS[w], (tier, w, cut)
            assert step >= 0, (tier, step)
    assert len(pilot) == len(GEN.ARMS) * len(GEN.MAIN_WORKLOADS)
    pilot_pairs = collections.Counter((a, w) for a, w, _, _, _ in pilot)
    assert all(v == 1 for v in pilot_pairs.values())
    decisive = ["A", "C", "E", "F", "G"]
    conf = collections.Counter((a, w) for a, w, _, _, _ in confirmation
                               if a in decisive)
    assert len(conf) == len(decisive) * 7, len(conf)
    assert all(v == 30 for v in conf.values()), set(conf.values())
    print("order self-test: pilot=%d breadth=%d confirmation=%d, "
          "confirmation repeats=30 per (arm,workload)" %
          (len(pilot), len(breadth), len(confirmation)))


if __name__ == "__main__":
    main()
