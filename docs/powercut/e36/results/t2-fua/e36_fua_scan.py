#!/usr/bin/env python3
"""E36/T2 - FUA audit for E34/E35 blklogwrites journals.

Streams gzip-compressed journal images; only the superblock and the entries
recorded in it are decompressed, so the 1-4 GiB mostly-empty images are never
materialised on disk.

On-disk layout (confirmed against docs/powercut/e14_analyze.py and the
journals themselves):
  superblock, one sector (512 B observed): magic u64, version u64,
      nr_entries u64, sectorsize u32, zero padding to sectorsize
  entry, starting at sector 1: 32-byte header (sector u64, nr_sectors u64,
      flags u64, data_len u64), padded to sectorsize, followed by
      nr_sectors * sectorsize bytes of data when nr_sectors > 0 and the entry
      is not DISCARD.
      data_len was 0 in every observed entry; e14_analyze.read_records also
      sizes the payload by nr_sectors, not by data_len.

Flags: 1=FLUSH, 2=FUA, 4=DISCARD, 8=MARK.

Output columns:
  arm,trial,entries,flushes,fua,discard,last_flush_index,last_entry_flags,
  fua_after_last_flush,fua_entries_after_last_flush,tail_flags

  last_flush_index              index of the last entry with flags&1, or -1
  last_entry_flags              flags value of the last entry, or -1 if empty
  fua_after_last_flush          count of entries with flags&2 and index > last_flush_index
  fua_entries_after_last_flush  semicolon-separated indices of those entries, '' if none
  tail_flags                    last up-to-20 entries, one tag per entry:
                                F=FLUSH U=FUA D=DISCARD M=MARK W=write .=no-op

Usage:
  python e36_fua_scan.py --roots <e34-imm> <e35-imm> --out fua.csv --summary
  python e36_fua_scan.py --roots <e34-imm> <e35-imm> --arms A,B,C,C1,C2,C3 --out fua.csv
  python e36_fua_scan.py --dump-prefix <journal.img.gz> <out.img>
"""

import argparse
import csv
import gzip
import os
import struct
import sys
import time

MAGIC = 0x6A736677736872
ENTRY_SZ = 32
F_FLUSH = 1
F_FUA = 2
F_DISCARD = 4
F_MARK = 8


def _read_exact(f, n):
    """Read exactly n bytes, raising EOFError on a short stream."""
    b = f.read(n)
    if len(b) < n:
        raise EOFError("unexpected EOF with %d bytes left" % (n - len(b)))
    return b


def _skip(f, n):
    """Discard n bytes without building one large buffer."""
    while n > 0:
        b = f.read(min(n, 1 << 20))
        if not b:
            raise EOFError("unexpected EOF while skipping %d bytes" % n)
        n -= len(b)


def _tag(flags, nr):
    tags = ""
    if flags & F_FLUSH:
        tags += "F"
    if flags & F_FUA:
        tags += "U"
    if flags & F_DISCARD:
        tags += "D"
    if flags & F_MARK:
        tags += "M"
    if tags:
        return tags
    return "W" if nr else "."


class JournalStats(object):
    def __init__(self, path):
        self.path = path
        self.magic = None
        self.version = None
        self.header_entries = None
        self.sectorsize = None
        self.flags = []
        self.nrs = []
        self.discard = 0
        self.dlen_nonzero = 0
        self.data_bytes = 0
        self.bytes_consumed = 0
        self.truncated_at = None

    @property
    def entries(self):
        return len(self.flags)

    @property
    def flushes(self):
        return sum(1 for f in self.flags if f & F_FLUSH)

    @property
    def fua(self):
        return sum(1 for f in self.flags if f & F_FUA)

    @property
    def last_flush_index(self):
        last = -1
        for i, f in enumerate(self.flags):
            if f & F_FLUSH:
                last = i
        return last

    @property
    def last_entry_flags(self):
        return self.flags[-1] if self.flags else -1

    @property
    def fua_after_last_flush(self):
        lf = self.last_flush_index
        return sum(1 for i, f in enumerate(self.flags)
                   if (f & F_FUA) and i > lf)

    @property
    def fua_indices_after_last_flush(self):
        lf = self.last_flush_index
        return [i for i, f in enumerate(self.flags)
                if (f & F_FUA) and i > lf]

    @property
    def tail_flags(self):
        return "".join(_tag(f, nr) for f, nr in
                       list(zip(self.flags, self.nrs))[-20:])


def scan_journal(path):
    """Parse one gzip journal. Never materialises the data payloads."""
    st = JournalStats(path)
    with gzip.open(path, "rb") as f:
        hdr = _read_exact(f, 64)
        st.magic, st.version, st.header_entries, st.sectorsize = \
            struct.unpack_from("<QQQI", hdr, 0)
        if st.magic != MAGIC:
            raise ValueError("bad magic %#x in %s" % (st.magic, path))
        if st.sectorsize < ENTRY_SZ:
            raise ValueError("bad sectorsize %d in %s" % (st.sectorsize, path))
        _skip(f, st.sectorsize - 64)
        for i in range(st.header_entries):
            rh = f.read(ENTRY_SZ)
            if len(rh) < ENTRY_SZ:
                st.truncated_at = i
                break
            _sector, nr, fl, dlen = struct.unpack("<QQQQ", rh)
            _skip(f, st.sectorsize - ENTRY_SZ)
            data_len = nr * st.sectorsize if (nr and not (fl & F_DISCARD)) else 0
            if dlen:
                st.dlen_nonzero += 1
            _skip(f, data_len)
            st.data_bytes += data_len
            st.flags.append(fl)
            st.nrs.append(nr)
            if fl & F_DISCARD:
                st.discard += 1
        st.bytes_consumed = f.tell()
    return st


def dump_prefix(src_gz, dst):
    """Decompress exactly one journal's meaningful prefix to a plain file.

    Helper for validating against e14_analyze.py, which needs a seekable file.
    Only header + entries are written (a few hundred KB, not the 1-4 GiB image).
    """
    st = scan_journal(src_gz)
    with gzip.open(src_gz, "rb") as f, open(dst, "wb") as out:
        left = st.bytes_consumed
        while left > 0:
            b = f.read(min(left, 1 << 20))
            if not b:
                raise EOFError("short gzip stream while dumping prefix")
            out.write(b)
            left -= len(b)
    return st


def arm_of(trial):
    return trial.split("-imm-")[0] if "-imm-" in trial else trial


def discover(roots, arms_filter):
    found = []
    for root in roots:
        if not os.path.isdir(root):
            raise SystemExit("not a directory: %s" % root)
        for name in sorted(os.listdir(root)):
            path = os.path.join(root, name, "journal.img.gz")
            if not os.path.isfile(path):
                continue
            arm = arm_of(name)
            if arms_filter and arm not in arms_filter:
                continue
            found.append((arm, name, path))
    return found


def write_csv(rows, out_path):
    fields = ["arm", "trial", "entries", "flushes", "fua", "discard",
              "last_flush_index", "last_entry_flags", "fua_after_last_flush",
              "fua_entries_after_last_flush", "tail_flags"]
    fh = sys.stdout if out_path == "-" else open(out_path, "w",
                                                 encoding="utf-8", newline="")
    try:
        w = csv.DictWriter(fh, fieldnames=fields)
        w.writeheader()
        for st in rows:
            w.writerow({
                "arm": arm_of(os.path.basename(os.path.dirname(st.path))),
                "trial": os.path.basename(os.path.dirname(st.path)),
                "entries": st.entries,
                "flushes": st.flushes,
                "fua": st.fua,
                "discard": st.discard,
                "last_flush_index": st.last_flush_index,
                "last_entry_flags": st.last_entry_flags,
                "fua_after_last_flush": st.fua_after_last_flush,
                "fua_entries_after_last_flush":
                    ";".join(str(i) for i in st.fua_indices_after_last_flush),
                "tail_flags": st.tail_flags,
            })
    finally:
        if fh is not sys.stdout:
            fh.close()


def print_summary(rows):
    order = {}
    for arm in ("A", "B", "C", "C1", "C2", "C3", "M0", "M1", "S0", "S1"):
        order[arm] = len(order)
    groups = {}
    for st in rows:
        arm = arm_of(os.path.basename(os.path.dirname(st.path)))
        groups.setdefault(arm, []).append(st)
    print("\narm  journals  total_fua  journals_fua_after  max_fua_after  "
          "total_flushes  entries  max_entries")
    for arm in sorted(groups, key=lambda a: (order.get(a, 99), a)):
        g = groups[arm]
        print("%-4s %8d  %9d  %18d  %13d  %13d  %7d  %11d" % (
            arm, len(g),
            sum(x.fua for x in g),
            sum(1 for x in g if x.fua_after_last_flush > 0),
            max((x.fua_after_last_flush for x in g), default=0),
            sum(x.flushes for x in g),
            sum(x.entries for x in g),
            max((x.entries for x in g), default=0)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--roots", nargs="*", default=[],
                    help="directories containing <trial>/journal.img.gz")
    ap.add_argument("--journals", nargs="*", default=[],
                    help="explicit journal.img.gz paths")
    ap.add_argument("--arms", default="",
                    help="comma-separated arm filter (e.g. A,B,C,C1,C2,C3)")
    ap.add_argument("--out", default="fua.csv")
    ap.add_argument("--summary", action="store_true")
    ap.add_argument("--dump-prefix", nargs=2, metavar=("JOURNAL_GZ", "OUT_IMG"))
    args = ap.parse_args()

    if args.dump_prefix:
        st = dump_prefix(args.dump_prefix[0], args.dump_prefix[1])
        print("dumped %d bytes (%d entries) -> %s" %
              (st.bytes_consumed, st.entries, args.dump_prefix[1]))
        return 0

    arms_filter = set(a.strip() for a in args.arms.split(",") if a.strip())
    targets = list(args.journals)
    if args.roots:
        targets += [p for _, _, p in discover(args.roots, arms_filter)]
    if not targets:
        raise SystemExit("no journals: pass --roots and/or --journals")

    rows = []
    bad = 0
    t0 = time.time()
    for i, path in enumerate(targets, 1):
        st = scan_journal(path)
        rows.append(st)
        if st.truncated_at is not None or st.entries != st.header_entries:
            bad += 1
            print("WARN %s: entries=%d header_entries=%d truncated_at=%s" %
                  (path, st.entries, st.header_entries, st.truncated_at),
                  file=sys.stderr)
        if st.dlen_nonzero:
            print("WARN %s: %d entries have data_len != 0 (e14 sizes by nr_sectors)"
                  % (path, st.dlen_nonzero), file=sys.stderr)
        if i % 20 == 0 or i == len(targets):
            print("scanned %d/%d (%.1fs)" % (i, len(targets), time.time() - t0),
                  file=sys.stderr)
    write_csv(rows, args.out)
    if args.summary:
        print_summary(rows)
    print("wrote %d rows -> %s; %d truncated; %.1fs" %
          (len(rows), args.out, bad, time.time() - t0), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
