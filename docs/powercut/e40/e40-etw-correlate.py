#!/usr/bin/env python3
"""E40 stage 4 - correlate a create transaction's RCRD pages with host ETW
DiskIo writes and a successful flush barrier before the API returned.

Inputs:
  --tx <tx.json>           create_family_pages (RCRD page numbers in $LogFile)
  --logfile-image <bin>    the crashed $LogFile (to map page -> $LogFile offset)
  --volume <img>           the crashed volume image (to map $LogFile offset ->
                           physical device byte offset via MFT record 2 runlist)
  --volume-offset <n>      partition byte offset in the image (-1 auto)
  --etw <json>             output of e33_etw_analyze.parse_csv (writes/flushes/
                           flush_inits, FILETIME Clock-Time), for THIS trial
  --window <start_us,end_us>  guest manifest FILETIME window (100ns ticks) of
                           op_start..flush_end..API return for the same trial
  --out <json>

A page is COVERED iff, within the window, there is a DiskIo Write whose
[ByteOffset, ByteOffset+size) intersects the page's physical byte range, AND a
FlushInit/FlushBuffers pair (matched by IRP, same thread as the candidate flush
where known) that starts after that write and completes before the API return.

With no --etw, every page is UNPROVEN (never covered).  This tool does not
fabricate ETW data and does not fall back to the host blklogwrites journal.

Usage:
  python e40-etw-correlate.py --tx tx.json --volume img --etw etw.json \
      --window 134401909428757362,134401909429255369 --out corr.json
"""
import argparse
import json
import os
import sys
from typing import List, Optional

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from e34_preimage_shim import ImageVolume  # noqa: E402

import importlib.util as _ilu  # noqa: E402
_spec = _ilu.spec_from_file_location("e40_txdecode",
                                     os.path.join(HERE, "e40-txdecode.py"))
_tx = _ilu.module_from_spec(_spec)
_spec.loader.exec_module(_tx)


def page_physical_ranges(vol, volume_offset: int, pages: List[int]) -> List[dict]:
    """Map $LogFile RCRD page numbers to physical (device-relative) byte ranges.

    $LogFile runs come from MFT record 2 via ImageVolume.read_logfile's run
    walk; physical_offset = volume_offset + lcn * cluster_size + intra-run.
    The log's RCRD page N lives at file offset N * page_size; we translate that
    file offset into the runlist to get the LCN and intra-cluster offset.
    """
    rec2 = vol.read_mft_record(2)
    cs = vol.cluster_size
    rs = vol.record_size
    # Locate $LogFile $DATA runs exactly as e34-preimage does.
    import e33_mft  # noqa: E402
    fixed = e33_mft.apply_fixups(bytearray(rec2), rs)
    img = e33_mft.MftImage(bytes(fixed), cs)
    runs = []
    size = 0
    for a in img.attributes(fixed):
        if a["type_code"] == e33_mft.ATTR_DATA and a["nonresident"]:
            runs = a.get("runs", [])
            size = a.get("data_size", a.get("alloc_size", 0))
            break
    if not runs:
        return [{"page": p, "error": "no $LogFile runs"} for p in pages]

    page_size = 4096
    out = []
    for p in pages:
        foff = p * page_size
        if foff >= size:
            out.append({"page": p, "error": "page beyond $LogFile size"})
            continue
        # Walk runlist: runs are (start_vcn, length_in_clusters) relative.
        phys = None
        for ri, (svcn, lcn) in enumerate(runs):
            nxt = runs[ri + 1][0] if ri + 1 < len(runs) else None
            # length is the gap to the next start VCN; for the last run derive
            # from data size.
            if nxt is not None:
                run_len = nxt - svcn
            else:
                run_len = max(1, (size + cs - 1) // cs - svcn)
            if svcn <= foff // cs < svcn + run_len:
                intra = foff - (svcn * cs)
                phys = volume_offset + lcn * cs + intra
                break
        if phys is None:
            out.append({"page": p, "error": "offset not in runlist"})
        else:
            out.append({"page": p, "file_offset": foff,
                        "device_byte_offset": phys, "page_size": page_size,
                        "range": [phys, phys + page_size]})
    return out


def correlate(etw: Optional[dict], ranges: List[dict],
              window: Optional[List[int]]) -> dict:
    if not etw or not window:
        return {"covered": [], "unproven": [r["page"] for r in ranges],
                "reason": "no ETW data or no guest FILETIME window"}
    w0, w1 = window
    writes = etw.get("writes") or []
    flushes = etw.get("flushes") or []
    inits = etw.get("flush_inits") or []
    # FlushInit + FlushBuffers paired by IRP, same thread where known.
    init_by_irp = {}
    for e in inits:
        init_by_irp.setdefault(str(e.get("irp")), []).append(e)
    barriers = []
    for f in flushes:
        t = f.get("t")
        if t is None or not (w0 <= t <= w1):
            continue
        pairs = [i for i in init_by_irp.get(str(f.get("irp")), [])
                 if i.get("t") is not None and i["t"] <= t and
                 (f.get("thread") in (None, i.get("thread")))]
        if pairs and str(f.get("response", "0")) in ("0", "None", ""):
            barriers.append({"t_start": min(i["t"] for i in pairs),
                             "t_end": t, "irp": f.get("irp"),
                             "thread": f.get("thread")})
    covered, unproven = [], []
    detail = []
    for r in ranges:
        if "range" not in r:
            unproven.append(r["page"])
            detail.append({"page": r["page"], "ok": False,
                           "reason": r.get("error", "no range")})
            continue
        lo, hi = r["range"]
        hits = [w for w in writes if w.get("offset") is not None and
                w.get("size") is not None and w.get("t") is not None and
                w["offset"] < hi and w["offset"] + w["size"] > lo and
                w0 <= w["t"] <= w1 and str(w.get("response", "0")) in ("0", "None", "")]
        ok = False
        reason = "no DiskIo write in window"
        if hits:
            last_write = max(w["t"] for w in hits)
            after = [b for b in barriers if b["t_start"] >= last_write and
                     b["t_end"] <= w1]
            if after:
                ok = True
                reason = "write then flush barrier before API return"
            else:
                reason = "no successful flush barrier after write before return"
        (covered if ok else unproven).append(r["page"])
        detail.append({"page": r["page"], "ok": ok, "reason": reason,
                       "write_hits": len(hits), "barriers_in_window": len(barriers)})
    return {"covered": covered, "unproven": unproven, "detail": detail,
            "window": window, "barriers": barriers}


def main() -> int:
    ap = argparse.ArgumentParser(description="E40 ETW barrier correlation")
    ap.add_argument("--tx", required=True)
    ap.add_argument("--volume", required=True)
    ap.add_argument("--volume-offset", type=int, default=-1)
    ap.add_argument("--etw")
    ap.add_argument("--window", default=None,
                    help="start_us,end_us in FILETIME (100ns) ticks")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    tx = json.load(open(args.tx, encoding="utf-8"))
    etw = json.load(open(args.etw, encoding="utf-8")) if args.etw else None
    voff = args.volume_offset
    if voff < 0:
        voff = _tx.detect_volume_offset(args.volume)
    vol = ImageVolume(args.volume, voff)
    pages = tx.get("create_family_pages") or tx.get("create_segment_pages") or []
    try:
        ranges = page_physical_ranges(vol, voff, pages)
    finally:
        vol.close()
    window = None
    if args.window:
        a, b = args.window.split(",")
        window = [int(a), int(b)]
    result = {"tx": os.path.basename(args.tx), "volume_offset": voff,
              "pages": ranges,
              "correlation": correlate(etw, ranges, window)}
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(result, fh, ensure_ascii=False, indent=1)
    c = result["correlation"]
    print("pages=%s covered=%s unproven=%s reason=%s"
          % (pages, c.get("covered"), c.get("unproven"), c.get("reason", "-")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
