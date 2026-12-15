#!/usr/bin/env python3
"""Self-test for the E39/E38 matrix generator and order/lane files.

Asserts (the A8 positive property, made machine-checkable):
  * order file has no blank/comment lines beyond the expected trials;
  * every non-comment line has the 5 fields ARM WIDX CUT STEP TRIAL;
  * WIDX in 0..6, CUT in 0..8, TRIAL unique;
  * the union of all lane files equals the order file as a multiset;
  * lane counts sum to the order count.
Usage: python e39-matrix-selftest.py
"""
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
E38 = os.path.join(HERE, "..", "e38")


def read_lines(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            t = line.strip()
            if t and not t.startswith("#"):
                out.append(t)
    return out


def main():
    order = read_lines(os.path.join(E38, "e38-order-E.txt"))
    assert len(order) == 35, "order has %d lines, want 35" % len(order)
    trials = set()
    for line in order:
        parts = line.split()
        assert len(parts) == 5, "bad order line: %r" % line
        arm, w, cut, step, n = parts
        assert arm in "EZYRDO" and len(arm) == 1, line
        assert 0 <= int(w) <= 6 and 0 <= int(cut) <= 8, line
        assert int(step) >= 0 and int(n) > 0, line
        assert n not in trials, "duplicate trial id %s" % n
        trials.add(n)
    lane_files = sorted(
        os.path.join(E38, p) for p in os.listdir(E38)
        if p.startswith("e38-order-E.lane"))
    assert len(lane_files) == 4, "want 4 lane files, got %d" % len(lane_files)
    union = []
    for lf in lane_files:
        union += read_lines(lf)
    assert collections.Counter(union) == collections.Counter(order), \
        "lane union != order (missing=%s extra=%s)" % (
            set(order) - set(union), set(union) - set(order))
    print("matrix self-test: %d order lines, %d lanes, union matches, "
          "trials unique" % (len(order), len(lane_files)))


if __name__ == "__main__":
    main()
