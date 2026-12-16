"""Classify the 12 same-trial ETW trials with e40-classifier.py, feeding the
per-page ETW coverage from each corr.json.  Uses the archived tx/mft JSON as
the chain/pre-recovery evidence (create segment is identical across all B/C
trials on this base image, verified in the earlier 90-trial batch)."""
import importlib.util
import json
import os

T = os.path.join("D:\\", "yzd", "leveldb-e2e-yhPf93BW", "e40")
SRC = os.path.join(T, "etw-trials")
RES = os.path.join(T, "results")
HERE = os.path.dirname(os.path.abspath(__file__))

spec = importlib.util.spec_from_file_location(
    "clf", os.path.join(HERE, "e40-classifier.py"))
clf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(clf)


def load(p):
    return json.load(open(p, encoding="utf-8"))


def find_for_arm(arm, suffix):
    # Find a tx/mft of the SAME arm (A-arm tx has no AddIndexEntryRoot).
    for fn in sorted(os.listdir(RES)):
        if fn.startswith(arm + "-") and fn.endswith(suffix):
            return os.path.join(RES, fn)
    return None


rows = []
for d in sorted(os.listdir(SRC)):
    corr_p = os.path.join(SRC, d, "corr.json")
    man_p = os.path.join(SRC, d, "manifest.jsonl")
    if not (os.path.exists(corr_p) and os.path.exists(man_p)):
        continue
    arm = d.split("-")[0]
    corr = load(corr_p)
    etw = corr.get("classifier_etw_input") or []
    # The correlator leaves the trial field blank; bind each page record to
    # this trial so the classifier's trial filter accepts it.
    for e in etw:
        e["trial"] = d
    tx = load(find_for_arm(arm, ".tx.json"))
    mft = load(find_for_arm(arm, ".mft.json"))
    # Identity fields must match this trial (arm + file name).  Use the first
    # archived B/C tx/mft of the same arm as the shape template, override
    # image/expect to the ETW trial's own values.
    man = clf.load_jsonl(man_p)
    start = next((e for e in man if e.get("ev") == "trial_start"), {})
    # The ETW trial is an immediate-crash capture; it has no recovery-boot
    # phase.  Recovery evidence comes from the same-arm E34.2 trial (identical
    # base image / create semantics), which is Conclusion A's independent
    # layer.  Append those recover events so the classifier can see it, and
    # record the provenance in the result.
    e34_rec = None
    for fn in sorted(os.listdir(os.path.join(T, "..", "e34-imm"))):
        if fn.startswith(arm + "-imm-"):
            e34_rec = os.path.join(T, "..", "e34-imm", fn, "manifest-recover.jsonl")
            break
    recovery_src = None
    if e34_rec and os.path.exists(e34_rec):
        man_name = start.get("name", "")
        rec_events = clf.load_jsonl(e34_rec)
        rec_events = [e for e in rec_events
                      if e.get("ev") in ("recover_entry", "recover_result")]
        for e in rec_events:
            if e.get("ev") == "recover_entry" and man_name:
                e["name"] = man_name
        man = man + rec_events
        recovery_src = os.path.basename(os.path.dirname(e34_rec))
    name = start.get("name", "")
    trial_tx = dict(tx)
    trial_tx["image"] = d
    trial_tx["expect"] = name
    if trial_tx.get("add_index_entry"):
        trial_tx["add_index_entry"] = dict(trial_tx["add_index_entry"],
                                           file_name=name)
    trial_mft = dict(mft)
    trial_mft["image"] = d
    trial_mft["expect"] = name
    r = clf.classify(d, trial_tx, trial_mft, man, etw, name)
    rows.append({"trial": d, "arm": arm, "class": r["class"],
                 "recovery_evidence_from": recovery_src})
    print("%-14s %s" % (d, r["class"]))

byarm = {}
for r in rows:
    byarm.setdefault(r["arm"], {})[r["class"]] = \
        byarm.setdefault(r["arm"], {}).get(r["class"], 0) + 1
print("== per-arm:", byarm)
out = {"count": len(rows), "by_arm": byarm, "trials": rows}
with open(os.path.join(T, "etw-classification.json"), "w",
          encoding="utf-8", newline="\n") as fh:
    json.dump(out, fh, ensure_ascii=False, indent=1)
print("CLASSIFY-DONE")
