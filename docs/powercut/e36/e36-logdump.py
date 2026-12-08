#!/usr/bin/env python3
"""E36 - dump every index record the $LogFile decoder can see, in LSN order.

The pre-recovery wrapper (e34-preimage.py) reports a per-name state; this tool
prints the full record list so a missing half of a rename can be located
record by record.

Usage:
  python e36-logdump.py --image vol.img [--volume-offset 1048576] --out dump.json
"""
import argparse
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def load_preimage():
    path = os.path.normpath(os.path.join(HERE, "..", "e34", "e34-preimage.py"))
    spec = importlib.util.spec_from_file_location("e34_preimage", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True)
    ap.add_argument("--volume-offset", type=int, default=0)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    pre = load_preimage()
    dec = pre.dec
    vol = pre.ImageVolume(args.image, args.volume_offset)
    try:
        log_bytes = vol.read_logfile()
    finally:
        vol.close()

    parser = dec.LogFileParser(log_bytes)
    records = parser.walk_chains()
    rows = []
    for r in records:
        if not r.get("index_op"):
            continue
        ent = r.get("index_entry") or {}
        undo_ent = r.get("undo_index_entry") or {}
        rows.append({
            "lsn": r.get("lsn"),
            "transaction_id": r.get("transaction_id"),
            "redo": r.get("redo"),
            "undo": r.get("undo"),
            "index_name": ent.get("file_name"),
            "index_ref": ent.get("file_ref"),
            "undo_name": undo_ent.get("file_name"),
            "undo_ref": undo_ent.get("file_ref"),
            "target_frs": r.get("target_frs"),
            "oat_record": r.get("oat_record"),
            "target_page": r.get("raw_log_page"),
            "page_byte_offset": r.get("raw_log_page_byte_offset"),
        })
    rows.sort(key=lambda x: (x["lsn"] is None, x["lsn"]))
    payload = {"image": os.path.basename(args.image),
               "records_total": len(records),
               "index_records": len(rows),
               "rows": rows}
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=1)
    print("e36-logdump: %d records, %d index records" % (len(records), len(rows)))
    names = {}
    for r in rows:
        for key in ("index_name", "undo_name"):
            nm = r.get(key)
            if nm:
                names.setdefault(nm, []).append(r.get("redo"))
    for name in sorted(names):
        print("  %-24s %s" % (name, names[name]))
    return 0


if __name__ == "__main__":
    sys.exit(main())