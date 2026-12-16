"""Classify every E40 offline trial result and produce a per-arm tally.

Reads e40/results/<trial>.tx.json and <trial>.mft.json plus the archived
manifest-recover.jsonl from E34.2.  No ETW file is supplied => any trial whose
chain+recovery are intact lands in BARRIER_UNPROVEN (the E40 gap), never
STRICT_PASS.  Prints a per-arm breakdown and writes results/classification.json.
"""
import json
import os
import sys

T = os.path.join("D:\\", "yzd", "leveldb-e2e-yhPf93BW")
E40 = os.path.join(T, "e40")
RES = os.path.join(E40, "results")
IMM = os.path.join(T, "e34-imm")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import importlib.util as _ilu  # noqa: E402
_spec = _ilu.spec_from_file_location("e40_classifier",
                                     os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                  "e40-classifier.py"))
clf = _ilu.module_from_spec(_spec)
_spec.loader.exec_module(clf)


def load(p):
    with open(p, encoding="utf-8", errors="replace") as f:
        return json.load(f)


def main():
    rows = []
    for fn in sorted(os.listdir(RES)):
        if not fn.endswith(".tx.json"):
            continue
        trial = fn[:-len(".tx.json")]
        tx = load(os.path.join(RES, trial + ".tx.json"))
        mft = load(os.path.join(RES, trial + ".mft.json"))
        rec_path = os.path.join(IMM, trial, "manifest-recover.jsonl")
        rec = clf.load_jsonl(rec_path)
        r = clf.classify(trial, tx, mft, rec, None, None)
        rows.append({"trial": trial, "arm": trial.split("-")[0],
                     "class": r["class"], "reasons": r["reasons"]})
        print("%-12s %s" % (trial, r["class"]))
    byarm = {}
    for r in rows:
        d = byarm.setdefault(r["arm"], {})
        d[r["class"]] = d.get(r["class"], 0) + 1
    print("=== per-arm tally")
    for a in sorted(byarm):
        print("  %s: %s" % (a, byarm[a]))
    out = {"count": len(rows), "by_arm": byarm, "trials": rows}
    with open(os.path.join(RES, "classification.json"), "w",
              encoding="utf-8", newline="\n") as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
    print("CLASSIFY-DONE", len(rows))


if __name__ == "__main__":
    main()
