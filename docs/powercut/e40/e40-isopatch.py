#!/usr/bin/env python3
"""E40: replace the BOOT.WIM inside a WinPE ISO in place.

Rebuilding the ISO (genisoimage/xorriso) breaks its hidden El-Torito boot
image, so instead we locate the BOOT.WIM file entry in the primary ISO9660
directory and overwrite that extent with the new WIM, zero-padded to the
original entry length.  The ISO's directory records (extent/length) and boot
catalog stay valid as long as the new WIM is no larger than the original
entry.

Reuses the ISO9660 reader/patcher from e34-iso-inject.py (its constructor also
needs Joliet, which pe-e34I.iso lacks, so we build the object with
primary_root only).

Usage:
  python e40-isopatch.py --iso pe-e34I.iso --wim new.wim --out pe-e40.iso \
      [--inject-tool /path/to/e34-iso-inject.py]
"""
import argparse
import importlib.util
import os
import sys

DEFAULT_INJECT = os.path.join("D:\\", "yzd", "e34tools", "e34-iso-inject.py")


def main() -> int:
    ap = argparse.ArgumentParser(description="E40 in-place BOOT.WIM ISO patch")
    ap.add_argument("--iso", required=True, help="source WinPE ISO")
    ap.add_argument("--wim", required=True, help="replacement BOOT.WIM")
    ap.add_argument("--out", required=True, help="output ISO (copy + patch)")
    ap.add_argument("--inject-tool", default=DEFAULT_INJECT,
                    help="path to e34-iso-inject.py (ISO9660 reader/patcher)")
    args = ap.parse_args()

    spec = importlib.util.spec_from_file_location("inject", args.inject_tool)
    inj = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(inj)

    iso = inj.Iso9660.__new__(inj.Iso9660)
    iso.path = args.iso
    iso.fh = open(args.iso, "rb")
    iso.primary_root = iso._root_dir(iso._find_primary())
    iso.joliet_root = None
    entries = iso.walk(*iso.primary_root)
    hits = [e for e in entries if e["name"].upper() == "BOOT.WIM"]
    print("BOOT.WIM entries:", [(e["extent"], e["length"]) for e in hits])
    iso.close()
    if len(hits) != 1:
        raise SystemExit("expected exactly one BOOT.WIM, got %d" % len(hits))
    payload = open(args.wim, "rb").read()
    print("new WIM bytes:", len(payload), "extent bytes:", hits[0]["length"])
    if len(payload) > hits[0]["length"]:
        raise SystemExit("new WIM (%d) exceeds ISO extent (%d); recompress it"
                         % (len(payload), hits[0]["length"]))
    inj.patch_content(args.iso, args.out, hits[0], payload)
    print("WROTE", args.out, os.path.getsize(args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
