#!/usr/bin/env python3
"""E36 - union walk of a preimage's $LogFile: page scan + client chain.

Prints one JSON line per image with the rename-phase landmarks:
  del_current, del_tmp, create_attr, add_current, upd_fn_after_del, max_lsn,
  last_op.

Usage: python e36-walk.py --image vol.img [--volume-offset 1048576]
"""
import argparse
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def load_preimage():
    path = os.path.join(ROOT, "e34", "e34-preimage.py")
    spec = importlib.util.spec_from_file_location("e34_preimage", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def walk(pre, dec, img, offset):
    vol = pre.ImageVolume(img, offset)
    log = vol.read_logfile()
    vol.close()
    p = dec.LogFileParser(log)
    recs = {}
    for r in p.walk_chains():
        if r.get("lsn"):
            recs[r["lsn"]] = r
    lsn = p._client_restart_lsn()
    seen = set()
    while lsn and lsn not in seen and len(seen) < 2000:
        seen.add(lsn)
        got = p.read_client_data(lsn)
        if got is None:
            break
        cd, _rt, cid, tid = got
        try:
            rec = dec.ClientLogRecord(cd, lsn, cid, tid, p.cluster_size)
            d = p._record_to_dict(rec, dec.OpenAttrTable())
            d["lsn"] = lsn
            recs.setdefault(lsn, d)
        except Exception:  # noqa: BLE001 - skip undecodable records
            pass
        lsn = p._next_in_chain(lsn, None)
    rows = sorted(recs.values(), key=lambda r: r["lsn"])

    def name_of(r, key):
        ent = r.get(key) or {}
        return ent.get("file_name")

    del_cur = [r["lsn"] for r in rows if r.get("redo") == "DeleteIndexEntryRoot"
               and name_of(r, "undo_index_entry") == "CURRENT"]
    del_tmp = [r["lsn"] for r in rows if r.get("redo") == "DeleteIndexEntryRoot"
               and name_of(r, "undo_index_entry") == "CURRENT.tmp"]
    add_cur = [r["lsn"] for r in rows if r.get("redo") == "AddIndexEntryRoot"
               and name_of(r, "index_entry") == "CURRENT"]
    create = [r["lsn"] for r in rows if r.get("redo") == "CreateAttribute"]
    upd = [r["lsn"] for r in rows if r.get("redo") == "UpdateFileNameRoot"]
    first_del = del_cur[0] if del_cur else None
    return {
        "image": os.path.basename(img),
        "records": len(rows),
        "del_current": del_cur,
        "del_tmp": del_tmp,
        "add_current": add_cur,
        "create_attr_after_del": [x for x in create if first_del and x > first_del],
        "upd_fn_after_del": [x for x in upd if first_del and x > first_del],
        "max_lsn": rows[-1]["lsn"] if rows else None,
        "last_op": rows[-1]["redo"] if rows else None,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True)
    ap.add_argument("--volume-offset", type=int, default=1048576)
    args = ap.parse_args()
    pre = load_preimage()
    print(json.dumps(walk(pre, pre.dec, args.image, args.volume_offset),
                     ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())