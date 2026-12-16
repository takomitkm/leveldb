#!/usr/bin/env python3
"""Read-only FAT32 file extractor for an E34LOG volume image.

The rig's E34LOG evidence volume is FAT32 (not NTFS), so e40-extract-etl.py
(which walks $MFT) cannot read it.  This tool parses the FAT32 BPB, root
directory and FAT chain to extract a named file without mounting anything.

Usage: python e40-fat-extract.py --image logvol.img --name E40-ETW.ETL --out out.etl
"""
import argparse
import struct
import sys

SECTOR = 512


def get_u16(d, o):
    return struct.unpack_from("<H", d, o)[0]


def get_u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--offset", type=int, default=1048576,
                    help="byte offset of the FAT32 volume in the image")
    args = ap.parse_args()
    img = open(args.image, "rb").read()[args.offset:]

    # Boot sector: FAT32 BPB starts at 0x0B.
    bps = get_u16(img, 0x0B)
    spc = img[0x0D]
    reserved = get_u16(img, 0x0E)
    nfats = img[0x10]
    fat_sz16 = get_u16(img, 0x16)
    fat_sz32 = get_u32(img, 0x24)
    fat_sz = fat_sz32 if fat_sz32 else fat_sz16
    root_cluster = get_u32(img, 0x2C)
    fat_start = reserved * bps
    data_start = (reserved + nfats * fat_sz) * bps
    cluster_bytes = spc * bps
    print("bps=%d spc=%d fat_start=%d data_start=%d root_cluster=%d"
          % (bps, spc, fat_start, data_start, root_cluster))

    def fat_entry(n):
        return get_u32(img, fat_start + n * 4) & 0x0FFFFFFF

    def cluster_data(n):
        off = data_start + (n - 2) * cluster_bytes
        return img[off:off + cluster_bytes]

    def read_chain(start):
        out = bytearray()
        seen = set()
        n = start
        while 2 <= n < 0x0FFFFFF8 and n not in seen:
            seen.add(n)
            out.extend(cluster_data(n))
            n = fat_entry(n)
        return bytes(out)

    # Root directory is a cluster chain (FAT32).
    root = read_chain(root_cluster)
    want = args.name.upper().encode("ascii")
    found = None
    for off in range(0, len(root), 32):
        e = root[off:off + 32]
        if len(e) < 32 or e[0] == 0x00:
            break
        if e[0] == 0xE5 or e[11] == 0x0F:  # deleted / LFN
            continue
        base = e[0:8].rstrip(b" ")
        ext = e[8:11].rstrip(b" ")
        name = base + (b"." + ext if ext else b"")
        if name.upper() == want:
            cluster = (get_u16(e, 0x14) << 16) | get_u16(e, 0x1A)
            size = get_u32(e, 0x1C)
            found = (cluster, size)
            break
    if not found:
        print("NOT-FOUND")
        return 1
    cluster, size = found
    data = read_chain(cluster)[:size]
    with open(args.out, "wb") as fh:
        fh.write(data)
    print("FOUND cluster=%d bytes=%d -> %s" % (cluster, len(data), args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
