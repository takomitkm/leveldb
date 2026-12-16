#!/usr/bin/env python3
"""E40 stage 7 - strict classifier for the create-transaction evidence chain.

Labels (mutually exclusive, evaluated in order):

  INVALID                input missing / malformed / identity mismatch
  TRANSACTION_INCOMPLETE the create transaction chain is not complete in $LogFile
  BARRIER_UNPROVEN      the tx record pages were never tied to an ETW-observed
                        DiskIo write before a successful flush barrier & API return
  RECOVERY_FAIL         Windows native recovery did not restore the entry
  STRICT_PASS           all of the above closed (Conclusion B for one trial)

This classifier does NOT reuse or modify E34's R0..R4 labels.  R4 ("log has
the index record + recovery correct") is weaker: it never required the flush
barrier / DiskIo / full-chain checks.  A trial can be E34-R4 and still be
E40-BARRIER_UNPROVEN, which is exactly the gap E40 closes.

The ETW correlation input (--etw <file>) is a JSON list of per-page records:
  [{"page": 2, "diskio_written": true, "barrier_after_write": true,
    "barrier_before_api_return": true, "barrier_ok": true, "trial": "..."}]
A page is "covered" only if all four booleans are true AND trial matches.
When --etw is absent, no page is covered => BARRIER_UNPROVEN (never PASS).

Usage:
  python e40-classifier.py --trial B-imm-001 --tx tx.json --mft mft.json \
      --recover manifest-recover.jsonl [--etw etw.json] --out result.json
Selftest:
  python e40-classifier.py --selftest
"""
import argparse
import json
import os
import sys
from typing import List, Optional


def load(p: Optional[str]):
    if not p or not os.path.exists(p):
        return None
    with open(p, encoding="utf-8", errors="replace") as fh:
        return json.load(fh)


def load_jsonl(p: Optional[str]) -> List[dict]:
    out = []
    if not p or not os.path.exists(p):
        return out
    with open(p, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            try:
                out.append(json.loads(line))
            except ValueError:
                continue
    return out


def classify(trial: str, tx: Optional[dict], mft: Optional[dict],
             recover_events: List[dict], etw: Optional[list],
             expect_name: Optional[str] = None) -> dict:
    # --- INVALID: input identity / shape -----------------------------------
    if not tx or not mft:
        return {"class": "INVALID", "reasons": ["missing tx.json or mft.json"]}
    if tx.get("image") and mft.get("image") and tx["image"] != mft["image"]:
        return {"class": "INVALID",
                "reasons": ["tx/mft refer to different images"]}
    if tx.get("expect") != mft.get("expect"):
        return {"class": "INVALID", "reasons": ["expect name mismatch"]}
    add = tx.get("add_index_entry")
    if not add:
        # No AddIndexEntryRoot in the retained log (e.g. the E34 arm-A
        # no-flush negative control).  This is a meaningful forensic outcome,
        # not a malformed input: the create transaction chain is incomplete.
        return {"class": "TRANSACTION_INCOMPLETE",
                "reasons": ["no AddIndexEntryRoot in the retained $LogFile "
                            "(negative control or overwritten chain)"]}
    if expect_name and add.get("file_name") != expect_name:
        return {"class": "INVALID", "reasons": [
            "AddIndexEntryRoot name != expected (%r != %r)"
            % (add.get("file_name"), expect_name)]}
    if add.get("parent_record") != mft.get("parent_record"):
        return {"class": "INVALID", "reasons": ["parent ref mismatch"]}
    if add.get("child_record") != mft.get("child_record"):
        return {"class": "INVALID", "reasons": ["child ref mismatch"]}

    # --- TRANSACTION_INCOMPLETE --------------------------------------------
    seg = tx.get("create_segment") or {}
    ops = seg.get("ops") or {}
    prev = tx.get("prev_links") or {}
    incomplete = []
    # Full chain must contain both the long-name AddIndexEntryRoot and the
    # FRS initialisation, and be closed by a control record (observed here as
    # ForgetTransaction; not hardcoded to that exact op).
    if ops.get("AddIndexEntryRoot", 0) < 1:
        incomplete.append("no AddIndexEntryRoot in the create segment")
    if ops.get("InitializeFileRecordSegment", 0) < 1:
        incomplete.append("no InitializeFileRecordSegment in the create segment")
    if not any(c in ("ForgetTransaction", "CommitTransaction",
                     "PrepareTransaction")
               for c in (seg.get("control_records") or [])):
        incomplete.append("create segment has no transaction-control record")
    if prev.get("prev_dangling_or_evicted", 0) != 0:
        incomplete.append("dangling PreviousLsn links in the transaction")
    if prev.get("resident_prev_other_txn", 0) != 0:
        incomplete.append("PreviousLsn crossed into another transaction")
    if incomplete:
        return {"class": "TRANSACTION_INCOMPLETE", "reasons": incomplete,
                "add": add, "create_segment": seg}

    # Strict pre-recovery state: entry not already durable, so recovery must
    # come from log replay (this is the gap E34-R4 did not require).
    if mft.get("i30_entry_present") is True:
        return {"class": "TRANSACTION_INCOMPLETE", "reasons": [
            "I30 entry already present pre-recovery with a replay tx chain "
            "(inconsistent input)"]}

    # --- BARRIER_UNPROVEN ---------------------------------------------------
    pages = tx.get("create_family_pages") or tx.get("create_segment_pages") or []
    covered = []
    missing = []
    if not etw:
        missing = list(pages)
    else:
        by_page = {e.get("page"): e for e in etw
                   if isinstance(e, dict) and e.get("trial") in (None, trial)}
        for pg in pages:
            e = by_page.get(pg) or {}
            ok = (e.get("diskio_written") is True and
                  e.get("barrier_after_write") is True and
                  e.get("barrier_before_api_return") is True and
                  e.get("barrier_ok") is True)
            (covered if ok else missing).append(pg)
    if missing:
        return {"class": "BARRIER_UNPROVEN", "reasons": [
            "no ETW-observed write+flush barrier coverage for RCRD page(s) %s"
            % missing], "add": add, "create_segment": seg,
            "pages_covered": covered, "pages_missing": missing}

    # --- RECOVERY_FAIL ------------------------------------------------------
    recovered = [e for e in recover_events
                 if e.get("ev") == "recover_entry" and
                 e.get("name") == add["file_name"]]
    result = [e for e in recover_events if e.get("ev") == "recover_result"]
    if not recovered or not result or not result[-1].get("ok"):
        return {"class": "RECOVERY_FAIL", "reasons": [
            "native recovery did not report the entry present"],
            "add": add, "pages_covered": covered}

    return {"class": "STRICT_PASS", "reasons": [
        "chain complete; every create RCRD page written before a successful "
        "flush barrier and before API return; native recovery restored entry"],
        "add": add, "create_segment": seg, "pages_covered": covered,
        "conclusion": "B"}


def main() -> int:
    ap = argparse.ArgumentParser(description="E40 strict classifier")
    ap.add_argument("--trial", default="")
    ap.add_argument("--tx")
    ap.add_argument("--mft")
    ap.add_argument("--recover")
    ap.add_argument("--etw")
    ap.add_argument("--expect")
    ap.add_argument("--out")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    tx = load(args.tx)
    mft = load(args.mft)
    rec = load_jsonl(args.recover)
    etw = load(args.etw)
    r = classify(args.trial, tx, mft, rec, etw, args.expect)
    r["trial"] = args.trial
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(r, fh, ensure_ascii=False, indent=1)
    print("%s %s" % (args.trial, r["class"]))
    return 0


# ---- selftest: 13 negative cases + 1 positive -----------------------------

def _base_tx():
    return {"image": "B-imm-001.img", "expect": "e34_B_create_001.bin",
            "add_index_entry": {"file_name": "e34_B_create_001.bin",
                                "parent_record": 66, "child_record": 36},
            "create_segment": {"ops": {"AddIndexEntryRoot": 2,
                                       "InitializeFileRecordSegment": 1},
                               "control_records": ["ForgetTransaction"]},
            "prev_links": {"prev_dangling_or_evicted": 0,
                           "resident_prev_other_txn": 0},
            "create_family_pages": [2]}


def _base_mft():
    return {"image": "B-imm-001.img", "expect": "e34_B_create_001.bin",
            "parent_record": 66, "child_record": 36,
            "i30_entry_present": False}


def _base_rec():
    return [{"ev": "recover_entry", "name": "e34_B_create_001.bin"},
            {"ev": "recover_result", "ok": True}]


def _base_etw():
    return [{"trial": "B-imm-001", "page": 2, "diskio_written": True,
             "barrier_after_write": True, "barrier_before_api_return": True,
             "barrier_ok": True}]


def selftest() -> int:
    cases = []

    def add(label, want, tx="__base__", mft="__base__", rec="__base__",
            etw="__base__", expect=None):
        cases.append((label, want,
                      _base_tx() if tx == "__base__" else tx,
                      _base_mft() if mft == "__base__" else mft,
                      _base_rec() if rec == "__base__" else rec,
                      _base_etw() if etw == "__base__" else etw,
                      expect))

    add("positive", "STRICT_PASS")
    # 1 missing tx
    add("missing-tx", "INVALID", tx=None)
    # 2 missing mft
    add("missing-mft", "INVALID", mft=None)
    # 3 no AddIndexEntryRoot => incomplete chain (arm-A negative control),
    #    not INVALID (INVALID is reserved for corrupt/mismatched inputs)
    t = _base_tx()
    t["add_index_entry"] = None
    add("no-add", "TRANSACTION_INCOMPLETE", tx=t)
    # 3b corrupt input (tx missing expected field) stays INVALID
    t = _base_tx()
    del t["expect"]
    add("corrupt-tx", "INVALID", tx=t)
    # 4 name mismatch
    add("name-mismatch", "INVALID", expect="other.bin")
    # 5 parent mismatch
    m = _base_mft()
    m["parent_record"] = 5
    add("parent-mismatch", "INVALID", mft=m)
    # 6 child mismatch
    m = _base_mft()
    m["child_record"] = 5
    add("child-mismatch", "INVALID", mft=m)
    # 7 no InitializeFileRecordSegment
    t = _base_tx()
    t["create_segment"]["ops"] = {"AddIndexEntryRoot": 2}
    add("no-init", "TRANSACTION_INCOMPLETE", tx=t)
    # 8 no AddIndexEntryRoot in segment
    t = _base_tx()
    t["create_segment"]["ops"] = {"InitializeFileRecordSegment": 1}
    add("no-add-in-seg", "TRANSACTION_INCOMPLETE", tx=t)
    # 9 no control record
    t = _base_tx()
    t["create_segment"]["control_records"] = []
    add("no-control", "TRANSACTION_INCOMPLETE", tx=t)
    # 10 dangling prev link
    t = _base_tx()
    t["prev_links"]["prev_dangling_or_evicted"] = 1
    add("dangling-prev", "TRANSACTION_INCOMPLETE", tx=t)
    # 11 PreviousLsn crossed into another transaction
    t = _base_tx()
    t["prev_links"]["resident_prev_other_txn"] = 1
    add("cross-tx-prev", "TRANSACTION_INCOMPLETE", tx=t)
    # 12 no ETW evidence at all
    add("no-etw", "BARRIER_UNPROVEN", etw=[])
    # 13 ETW write without a flush barrier
    e = _base_etw()
    e[0]["barrier_after_write"] = False
    add("write-no-barrier", "BARRIER_UNPROVEN", etw=e)
    # 14 barrier completed after the API returned
    e = _base_etw()
    e[0]["barrier_before_api_return"] = False
    add("barrier-after-return", "BARRIER_UNPROVEN", etw=e)
    # 15 recovery did not report the entry
    add("recovery-missing", "RECOVERY_FAIL", rec=[])
    # 16 recovery result failed
    r = _base_rec()
    r[-1]["ok"] = False
    add("recovery-failed", "RECOVERY_FAIL", rec=r)

    ok = 0
    for label, want, tx, mft, rec, etw, expect in cases:
        got = classify("B-imm-001", tx, mft, rec, etw, expect)["class"]
        flag = "OK " if got == want else "BAD"
        print("%s %-22s want=%-22s got=%s" % (flag, label, want, got))
        if got == want:
            ok += 1
    print("selftest %d/%d" % (ok, len(cases)))
    return 0 if ok == len(cases) else 1


if __name__ == "__main__":
    sys.exit(main())
