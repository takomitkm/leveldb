"""Summarise all E40 same-trial ETW trials: per-arm verdict tally, plus copy
the correlation JSONs and SHA-256 manifest into the repo results directory.

Reads the rig-side e40/etw-trials/*/corr.json produced by e40-etw-batch.sh.
"""
import hashlib
import json
import os
import shutil
import sys
from collections import Counter

T = os.path.join("D:\\", "yzd", "leveldb-e2e-yhPf93BW")
SRC = os.path.join(T, "e40", "etw-trials")
DST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "e40")

rows = []
for d in sorted(os.listdir(SRC)):
    p = os.path.join(SRC, d, "corr.json")
    if not os.path.exists(p):
        continue
    c = json.load(open(p, encoding="utf-8"))
    rows.append({"trial": d, "arm": d.split("-")[0],
                 "verdict": c.get("verdict"),
                 "writes": len(c.get("diskio_writes") or []),
                 "flushes": len(c.get("flush_events") or []),
                 "offset": c.get("offset"),
                 "api_ok": c.get("api_flush_ok")})
    # Copy correlation + manifest + ETL for the repo archive.
    for fn in ("corr.json", "manifest.jsonl", "guest.etl", "guest.csv"):
        s = os.path.join(SRC, d, fn)
        if os.path.exists(s):
            shutil.copy2(s, os.path.join(DST, "etw-%s-%s" % (d, fn)))

byarm = {}
for r in rows:
    byarm.setdefault(r["arm"], Counter())[r["verdict"]] += 1
print("trials=%d" % len(rows))
for a in sorted(byarm):
    print("  arm %s: %s" % (a, dict(byarm[a])))
print("all offsets:", sorted({r["offset"] for r in rows}))
print("all STRICT_PASS:", all(r["verdict"] == "STRICT_PASS" for r in rows))

manifest = os.path.join(DST, "e40-etw-trials-manifest.json")
with open(manifest, "w", encoding="utf-8", newline="\n") as fh:
    json.dump({"count": len(rows), "by_arm": {a: dict(c) for a, c in byarm.items()},
               "trials": rows}, fh, ensure_ascii=False, indent=1)
h = hashlib.sha256(open(manifest, "rb").read()).hexdigest()
print("manifest sha256=%s" % h)
