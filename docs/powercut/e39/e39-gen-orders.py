#!/usr/bin/env python3
"""Generate the E39 three-tier trial order files (pilot/breadth/confirmation).

The matrix dimensions are (adapter/policy, workload 0..6, step, sub-cut,
repetition).  Policies are encoded as single-character arms understood by
e39-probe.cpp (see E39-MATRIX.md §2).  Each generated file is a list of
  ARM WIDX CUT STEP TRIAL
lines.  Trial numbers are globally unique within a tier file; repeats get
fresh trial numbers so no trial dir is ever overwritten.

Usage: python e39-gen-orders.py <outdir>
"""
import os
import sys

ARMS = {
    # A group: production leveldb::Env (never hand-substituted)
    "A": ("env", "production"),
    "B": ("env", "file-only"),
    "C": ("env", "no-sync"),
    # B group: raw Win32 controls (never substitute for the Env group)
    "D": ("win32", "parent-dir"),
    "E": ("win32", "production"),
    "F": ("win32", "wt-no-target"),
    "G": ("win32", "plain-rename-target-flush"),
    "H": ("win32", "plain-rename-only"),
    "I": ("win32", "file-only"),
    "J": ("win32", "no-sync"),
    "K": ("win32", "experimental-volume-root"),
    # C group: POSIX controls (fsync/file+dir/fdatasync+dir)
    "L": ("posix", "parent-dir:fsync"),
    "M": ("posix", "parent-dir:fdatasync"),
    "N": ("posix", "file-only:fsync"),
    "O": ("posix", "no-sync"),
}

# Key sub-operation cut points per workload (from the strict state table):
# each workload's step-0 sub list length and the cuts that separate an
# operation from its sync/next operation.
CUTS = {
    0: [0, 2, 4],        # create, sync-dir, delete
    1: [0, 1, 4],        # delete, sync-dir, create+close
    2: [0, 1],           # rename, sync-dir
    3: [0, 1, 3, 5],     # rename, sync-dir, write, close
    4: [0, 1, 3, 5],     # rename, sync-dir, log write, close
    5: [0, 3, 5, 8],     # create, delete, log write, close
    6: [0, 3, 5, 8],     # delete-old, create, log write, close
}
MAIN_WORKLOADS = [0, 2, 3, 4, 5, 6]


def write_order(path, entries):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# E39 order: ARM WIDX CUT STEP TRIAL (generated, do not hand-edit)\n")
        for i, (arm, w, cut, step, trial) in enumerate(entries, 1):
            assert arm in ARMS, arm
            assert 0 <= w <= 6 and cut in CUTS[w], (w, cut)
            f.write("%s %d %d %d %d\n" % (arm, w, cut, step, trial))
    return len(entries)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)

    # Tier 1 pilot: every arm x 6 main workloads, one cut each, trial 1..N.
    pilot = []
    n = 1
    for arm in ARMS:
        for w in MAIN_WORKLOADS:
            pilot.append((arm, w, CUTS[w][0], 0, n))
            n += 1
    write_order(os.path.join(out, "e39-order-pilot.txt"), pilot)

    # Tier 2 breadth: every arm x all 7 workloads x key cuts x 3 repeats,
    # interleaved by (cut-index, repeat) so policies are not run in blocks.
    breadth = []
    n = 1
    maxcuts = max(len(v) for v in CUTS.values())
    for repeat in range(3):
        for ci in range(maxcuts):
            for w in range(7):
                if ci >= len(CUTS[w]):
                    continue
                for arm in ARMS:
                    breadth.append((arm, w, CUTS[w][ci], 0, n))
                    n += 1
    write_order(os.path.join(out, "e39-order-breadth.txt"), breadth)

    # Tier 3 confirmation: for the decisive contrast arms only
    # (Env production A, Env no-sync C, Win32 production E, Win32
    # wt-no-target F, Win32 plain-rename-target-flush G), all 7 workloads
    # at their most decisive cut x 30 repeats, round-robin across policy.
    decisive = ["A", "C", "E", "F", "G"]
    confirmation = []
    n = 1
    for rep in range(30):
        for w in range(7):
            # the last cut is the most decisive (operation fully returned)
            cut = CUTS[w][-1]
            for arm in decisive:
                confirmation.append((arm, w, cut, 0, n))
                n += 1
    write_order(os.path.join(out, "e39-order-confirmation.txt"), confirmation)

    print("pilot=%d breadth=%d confirmation=%d arms=%d" %
          (len(pilot), len(breadth), len(confirmation), len(ARMS)))


if __name__ == "__main__":
    main()
