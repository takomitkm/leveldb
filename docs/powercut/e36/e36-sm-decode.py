#!/usr/bin/env python3
"""E36-SM - which $LogFile records explain the P2z (size durable, data zero) state?

The S/M trials kept their pre-recovery image (`vm-prerecover.img.gz`: the
volume after replaying the journal to the last FLUSH barrier, before Windows'
recovery boot).  This script decodes that image's $LogFile with the E33
parser (page scan + client chain, the same union T6 used) and reports every
record that targets the trial's file record, plus the counts of metadata ops.

Usage:
  python e36-sm-decode.py --trial-dir e36-sm/S0-imm-009 --frs 40 \
      --out e36-sm/S0-imm-009/decode.json

The FRS comes from the trial manifest (`file_record` & 0xFFFFFFFFFFFF):
000003.sst -> 40, MANIFEST-000002 -> 38 on this baseline.
"""
import argparse
import gzip
import importlib.util
import json
import os
import shutil
import sys
import tempfile


HERE = os.path.dirname(os.path.abspath(__file__))
E34_DIR = os.path.normpath(os.path.join(HERE, "..", "e34"))


def load_preimage(e34_dir=None):
    path = os.path.join(e34_dir or E34_DIR, "e34-preimage.py")
    spec = importlib.util.spec_from_file_location("e34_preimage", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


SIZE_OPS = {"SetNewAttributeSizes", "UpdateNonresidentValue",
            "InitializeFileRecordSegment", "CreateAttribute"}


def gather(parser, dec):
    recs = {}
    for r in parser.walk_chains():
        if r.get("lsn"):
            recs[r["lsn"]] = r
    lsn = parser._client_restart_lsn()
    seen = set()
    while lsn and lsn not in seen and len(seen) < 4000:
        seen.add(lsn)
        got = parser.read_client_data(lsn)
        if got is None:
            break
        cd, _rt, cid, tid = got
        try:
            rec = dec.ClientLogRecord(cd, lsn, cid, tid, parser.cluster_size)
            d = parser._record_to_dict(rec, dec.OpenAttrTable())
            d["lsn"] = lsn
            recs.setdefault(lsn, d)
        except Exception:  # noqa: BLE001 - skip undecodable records
            pass
        lsn = parser._next_in_chain(lsn, None)
    return sorted(recs.values(), key=lambda r: r["lsn"])


def decode(pre, dec, img, offset, frs):
    vol = pre.ImageVolume(img, offset)
    try:
        log_bytes = vol.read_logfile()
    finally:
        vol.close()
    parser = dec.LogFileParser(log_bytes)
    rows = gather(parser, dec)
    target = []
    for r in rows:
        hit = (r.get("target_frs") == frs or r.get("oat_record") == frs)
        if hit:
            target.append({k: r.get(k) for k in
                           ("lsn", "redo", "undo", "target_frs",
                            "target_kind", "stream_offset", "target_attr_idx",
                            "target_vcn", "oat_record")})
    ops = {}
    for r in rows:
        ops[r.get("redo") or "?"] = ops.get(r.get("redo") or "?", 0) + 1
    size_ops = [{"lsn": r["lsn"], "redo": r["redo"],
                 "target_frs": r.get("target_frs"),
                 "stream_offset": r.get("stream_offset")}
                for r in rows if r.get("redo") in SIZE_OPS]
    return {
        "frs": frs,
        "records_total": len(rows),
        "ops_total": ops,
        "target_records": target,
        "size_ops": size_ops,
        "client_restart_lsn": parser._client_restart_lsn(),
        "max_lsn": rows[-1]["lsn"] if rows else None,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--trial-dir", required=True)
    ap.add_argument("--frs", type=int, required=True)
    ap.add_argument("--image-name", default="vm-prerecover.img.gz")
    ap.add_argument("--volume-offset", type=int, default=1048576)
    ap.add_argument("--e34-dir", default=None,
                    help="directory holding e34-preimage.py (rig: e36-analysis/e34)")
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    src = os.path.join(args.trial_dir, args.image_name)
    tmp = tempfile.NamedTemporaryFile(
        prefix="e36sm-", suffix=".img", dir=args.trial_dir, delete=False)
    tmp.close()
    try:
        with gzip.open(src, "rb") as fh, open(tmp.name, "wb") as out:
            shutil.copyfileobj(fh, out, 1024 * 1024)
        pre = load_preimage(args.e34_dir)
        payload = decode(pre, pre.dec, tmp.name, args.volume_offset, args.frs)
        payload["trial_dir"] = os.path.basename(os.path.normpath(args.trial_dir))
        print("%-16s frs=%d records=%d target=%d size_ops=%d" % (
            payload["trial_dir"], args.frs, payload["records_total"],
            len(payload["target_records"]), len(payload["size_ops"])))
        for r in payload["target_records"]:
            print("  target lsn=%s redo=%s kind=%s off=%s" % (
                r["lsn"], r["redo"], r.get("target_kind"),
                r.get("stream_offset")))
        for r in payload["size_ops"]:
            print("  sizeop lsn=%s redo=%s frs=%s off=%s" % (
                r["lsn"], r["redo"], r.get("target_frs"),
                r.get("stream_offset")))
        if args.out:
            with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
                json.dump(payload, fh, ensure_ascii=False, indent=1)
    finally:
        try:
            os.unlink(tmp.name)
        except OSError:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
