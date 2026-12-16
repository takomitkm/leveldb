#!/usr/bin/env python3
"""E40 stage-4 guest-ETW correlator.

Consumes the WinPE guest ETL (exported to CSV by tracerpt), the trial manifest
(FILETIME boundaries), and the tx decode (create_family_pages).  Verifies the
Conclusion-B barrier link for each create-transaction RCRD page:

  page -> physical $LogFile byte offset -> DiskIo Write in ETL -> FlushBuffers
  event after that write -> all before the API's flush_end (success) return.

Emits a per-page record and an overall verdict.  Event-ID semantics for the
manifest-free Kernel-Disk ETL (WinPE 19041): 10=WriteInit, 11=Write,
14=FlushBuffers -- cross-checked against E33.1's host ETL event sequence and
against the independently computed physical offset of $LogFile RCRD page 2.

Usage:
  python e40-guest-correlate.py --csv guest.csv --manifest manifest.jsonl \
      --tx tx.json --offset 2148016128 --page 2 --out corr.json
"""
import argparse
import csv
import json


def read_events(path):
    out = []
    with open(path, encoding="utf-8", errors="replace", newline="") as fh:
        rd = csv.reader(fh)
        header = [h.strip() for h in next(rd, [])]
        i_name = header.index("Event Name") if "Event Name" in header else 0
        i_id = header.index("Event ID") if "Event ID" in header else 2
        i_clock = header.index("Clock-Time") if "Clock-Time" in header else 17
        for r in rd:
            if len(r) <= max(i_name, i_id, i_clock):
                continue
            if "Kernel-Disk" not in r[i_name]:
                continue
            try:
                eid = int(r[i_id].strip())
                t = int(r[i_clock].strip())
            except ValueError:
                continue
            payload = [v.strip() for v in r[20:]]
            nums = []
            for v in payload:
                try:
                    nums.append(int(v, 0) if v.lower().startswith("0x") else int(v))
                except ValueError:
                    nums.append(None)
            out.append({"id": eid, "t": t, "payload": payload, "nums": nums})
    return out


def read_manifest(path):
    events = []
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            try:
                events.append(json.loads(line))
            except ValueError:
                continue
    return events


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", required=True)
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--tx", default=None)
    ap.add_argument("--offset", type=int, required=True,
                    help="physical byte offset of the target RCRD page")
    ap.add_argument("--page", type=int, default=2)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    evs = read_events(args.csv)
    man = read_manifest(args.manifest)
    tx = json.load(open(args.tx, encoding="utf-8")) if args.tx else {}

    def one(ev):
        return next((e for e in man if e.get("ev") == ev), None)

    es, fs, fe = one("etw_start"), one("flush_start"), one("flush_end")
    etws = one("etw_stop")
    w0 = es.get("t") if es else 0
    w1 = (fe.get("t") if fe else 0) or (etws.get("t") if etws else 0)

    # Event 11 = DiskIo Write; payload[3] = ByteOffset (see e40-guest-etw.py).
    writes = [e for e in evs if e["id"] == 11 and len(e["nums"]) > 3
              and e["nums"][3] == args.offset and w0 <= e["t"] <= w1]
    # Event 14 = FlushBuffers; its Clock-Time is the barrier completion.
    flushes = [e for e in evs if e["id"] == 14 and w0 <= e["t"] <= w1]
    after = [f for f in flushes if not writes or f["t"] >= max(w["t"] for w in writes)]
    before_api = [f for f in after if fe and f["t"] <= fe["t"]]
    api_ok = bool(fe and fe.get("ok") is True)

    verdict = bool(writes and before_api and api_ok)
    result = {
        "page": args.page, "offset": args.offset,
        "window": {"etw_start": w0, "flush_start": fs.get("t") if fs else None,
                   "flush_end": fe.get("t") if fe else None,
                   "etw_stop": etws.get("t") if etws else None},
        "api_flush_ok": api_ok,
        "diskio_writes": [{"t": w["t"], "offset": w["nums"][3],
                           "size": w["nums"][1]} for w in writes],
        "flush_events": [{"t": f["t"]} for f in flushes],
        "flush_after_write": len(after),
        "flush_before_api_return": len(before_api),
        "verdict": "STRICT_PASS" if verdict else "BARRIER_UNPROVEN",
        "classifier_etw_input": [{
            "trial": tx.get("image", ""), "page": args.page,
            "diskio_written": bool(writes),
            "barrier_after_write": bool(after),
            "barrier_before_api_return": bool(before_api),
            "barrier_ok": api_ok,
        }],
    }
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(result, fh, ensure_ascii=False, indent=1)
    print("page=%d offset=%d writes=%d flushes=%d after=%d before_api=%d "
          "api_ok=%s verdict=%s"
          % (args.page, args.offset, len(writes), len(flushes), len(after),
             len(before_api), api_ok, result["verdict"]))


if __name__ == "__main__":
    main()
