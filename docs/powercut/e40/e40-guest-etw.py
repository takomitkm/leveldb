#!/usr/bin/env python3
"""Parse a WinPEguest Kernel-Disk ETL exported by tracerpt to CSV.

Guest ETLs render events with Event Name 'Microsoft-Windows-Kernel-Disk' and
numeric Event IDs (10=WriteInit?, 11=Write, 14=Flush...), unlike the host E33
ETLs whose Event Name is 'DiskIo'.  This tool emits a normalised event list:
{t, id, opcode, task, offset, size, extra} so e40-etw-correlate can consume it.

Usage: python e40-guest-etw.py --csv guest.csv --out events.json
"""
import argparse
import csv
import json
import re

# Kernel-Disk manifest-free event IDs observed in WinPE 19041 guest ETLs.
# Printed for review rather than hard-asserted: the ID->meaning mapping here
# is inferred from (id, argument shape) and cross-checked against the known
# physical offset of $LogFile RCRD page 2 (2148016128 in trial B-13).
ID_HINTS = {
    10: "WriteInit_or_ReadInit",
    11: "Write_or_Read",
    12: "WriteComplete_or_ReadComplete",
    14: "FlushInit_or_FlushBuffers",
}


def first_int(text):
    if text is None:
        return None
    m = re.search(r"-?\d+", str(text))
    return int(m.group()) if m else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    rows = []
    with open(args.csv, encoding="utf-8", errors="replace", newline="") as fh:
        rd = csv.reader(fh)
        header = [h.strip() for h in next(rd, [])]
        def col(name):
            return header.index(name) if name in header else None
        i_name, i_id = col("Event Name"), col("Event ID")
        i_clock, i_op = col("Clock-Time"), col("Opcode")
        i_task, i_user = col("Task"), col("User Data")
        for r in rd:
            if max(i_name or 0, i_id or 0, i_clock or 0) >= len(r):
                continue
            name = r[i_name].strip()
            if "Kernel-Disk" not in name:
                continue
            eid = first_int(r[i_id])
            raw = r[i_user] if i_user is not None and i_user < len(r) else ""
            nums = [int(x) for x in re.findall(r"-?\d+", raw) if len(x) <= 12]
            rows.append({
                "t": first_int(r[i_clock]), "id": eid,
                "opcode": first_int(r[i_op]) if i_op is not None else None,
                "task": first_int(r[i_task]) if i_task is not None else None,
                "hint": ID_HINTS.get(eid, "other"),
                "args": nums[:10],
            })
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(rows, fh, ensure_ascii=False, indent=1)
    print("events=%d ids=%s" % (len(rows),
          sorted({r["id"] for r in rows if r["id"] is not None})))
    for r in rows:
        print("t=%s id=%s %-24s args=%s" %
              (r["t"], r["id"], r["hint"], r["args"]))


if __name__ == "__main__":
    main()
