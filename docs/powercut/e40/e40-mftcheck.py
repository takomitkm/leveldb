#!/usr/bin/env python3
"""E40 stage 2 - strict pre-recovery $MFT / $I30 check (raw parse, no dir enum).

For a crashed NTFS volume image we read, by hand:

  * the parent directory's MFT record (the one named by the log's index entry
    ``parent_record``), its $INDEX_ROOT and every $INDEX_ALLOCATION INDX block;
  * the child MFT record (the log's ``child_record``), its flags / $FILE_NAME.

and report whether the created file's directory entry is present in the
parent's $I30 *before* any recovery.  This is the strict form: it never mounts
the volume and never calls a directory-enumeration API - it walks the raw
on-disk index structures.

Two things are deliberately distinguished:

  child_record_exists    the MFT record slot is allocated/in-use with a
                         $FILE_NAME naming the expected file (the create's
                         file record may already be written);
  i30_entry_present      the parent directory index actually contains an
                         entry for the name.  A create whose AddIndexEntryRoot
                         is still only in $LogFile must show i30_entry_present
                         = false pre-recovery, and true after NTFS replay.

Usage:
    python e40-mftcheck.py --image vm-prerecover.img --out mft.json \
        --expect e34_B_create_001.bin --parent-record 66 --child-record 36
"""
import argparse
import json
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from e34_preimage_shim import ImageVolume  # noqa: E402

import e33_mft  # noqa: E402

INDX = b"INDX"


def parse_index_entries(buf: bytes, base: int, limit: int) -> list:
    """Walk NTFS_DE entries in an index block; return names and refs."""
    out = []
    pos = base
    while pos + 0x18 <= limit:
        try:
            e_ref, e_size, e_key, e_flags = struct.unpack_from("<QHHH", buf, pos)
        except struct.error:
            break
        if e_size < 0x18 or pos + e_size > len(buf):
            break
        entry = {"ref": e_ref, "record": e_ref & 0xFFFFFFFFFFFF,
                 "seq": (e_ref >> 48) & 0xFFFF,
                 "size": e_size, "key": e_key, "flags": e_flags,
                 "file_name": None, "parent_record": None}
        if not (e_flags & 0x2) and e_key >= 0x42 and pos + 0x10 + 0x42 <= len(buf):
            fn = pos + 0x10
            parent = struct.unpack_from("<Q", buf, fn)[0]
            nl = buf[fn + 0x40]
            raw = buf[fn + 0x42:fn + 0x42 + nl * 2]
            if len(raw) == nl * 2:
                entry["file_name"] = raw.decode("utf-16-le", errors="replace")
                entry["parent_record"] = parent & 0xFFFFFFFFFFFF
        out.append(entry)
        if e_flags & 0x2:  # last entry
            break
        pos += e_size
    return out


def read_index_root(vol, rec: bytearray, mft: e33_mft.MftImage) -> dict:
    """Resident $INDEX_ROOT -> entries."""
    for a in mft.attributes(rec):
        if a["type_code"] != e33_mft.ATTR_ROOT:
            continue
        off = a["offset_in_record"]
        attr = bytes(rec[off:off + a["length"]])
        val = a["data_offset"]
        # INDEX_ROOT: attr_type(4) collation(4) index_block_size(4) clusters(1) pad(3)
        if val + 0x10 > len(attr):
            return {"error": "index root short", "entries": []}
        entries_off = struct.unpack_from("<I", attr, val + 0x10)[0]
        index_len = struct.unpack_from("<I", attr, val + 0x14)[0]
        base = val + 0x10 + entries_off
        limit = val + 0x10 + index_len
        if limit > len(attr):
            limit = len(attr)
        return {"entries": parse_index_entries(attr, base, limit),
                "index_block_size": struct.unpack_from("<I", attr, val + 8)[0]}
    return {"entries": [], "absent": True}


def read_index_allocation(vol, rec: bytearray, mft: e33_mft.MftImage,
                          volume_offset: int) -> dict:
    """Nonresident $INDEX_ALLOCATION -> every INDX block's entries."""
    blocks = []
    for a in mft.attributes(rec):
        if a["type_code"] != e33_mft.ATTR_ALLOC:
            continue
        lcns = a.get("lcns", [])
        if not lcns:
            return {"blocks": [], "error": "no lcns"}
        cluster = mft.cluster_size
        # Read each INDX block (index_block_size from the $INDEX_ROOT, default
        # 4096); blocks are contiguous in the stream but LCNs can be scattered.
        # The allocation is a sequence of index_block_size buffers; we read
        # cluster by cluster and slice.
        raw = bytearray()
        for lcn in lcns:
            vol.fh.seek(volume_offset + lcn * cluster)
            raw.extend(vol.fh.read(cluster))
        block_size = 4096
        n = len(raw) // block_size
        for i in range(n):
            blk = bytes(raw[i * block_size:(i + 1) * block_size])
            if blk[:4] != INDX:
                continue
            try:
                buf = bytearray(blk)
                buf, usa_end = _fixup(buf)
            except Exception:  # noqa: BLE001
                continue
            # INDX: magic(4) usa(4) lsn(8) vcn(8) then INDEX_HEADER at 0x18
            if 0x18 + 0x10 > len(buf):
                continue
            entries_off = struct.unpack_from("<I", buf, 0x18)[0]
            index_len = struct.unpack_from("<I", buf, 0x24)[0]
            base = 0x18 + entries_off
            limit = 0x18 + index_len
            if limit > len(buf):
                limit = len(buf)
            ent = parse_index_entries(buf, base, limit)
            blocks.append({"vcn": struct.unpack_from("<Q", buf, 0x10)[0],
                           "entries": ent})
    return {"blocks": blocks}


def _fixup(buf: bytearray):
    usa_off, usa_cnt = struct.unpack_from("<HH", buf, 4)
    if usa_cnt < 2 or (usa_cnt - 1) * 512 > len(buf):
        raise ValueError("bad usa")
    seq = bytes(buf[usa_off:usa_off + 2])
    for i in range(1, usa_cnt):
        at = i * 512 - 2
        if bytes(buf[at:at + 2]) != seq:
            raise ValueError("usa mismatch")
        stored = bytes(buf[usa_off + i * 2:usa_off + i * 2 + 2])
        buf[at:at + 2] = stored
    return buf, usa_off + usa_cnt * 2


def main() -> int:
    ap = argparse.ArgumentParser(description="E40 pre-recovery MFT/I30 check")
    ap.add_argument("--image", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--expect", required=True)
    ap.add_argument("--parent-record", type=int, required=True)
    ap.add_argument("--child-record", type=int, required=True)
    ap.add_argument("--volume-offset", type=int, default=-1)
    args = ap.parse_args()

    import importlib.util as _ilu
    _spec = _ilu.spec_from_file_location(
        "e40_txdecode", os.path.join(HERE, "e40-txdecode.py"))
    _tx = _ilu.module_from_spec(_spec)
    _spec.loader.exec_module(_tx)
    voff = args.volume_offset
    if voff < 0:
        voff = _tx.detect_volume_offset(args.image)
    vol = ImageVolume(args.image, voff)
    result = {"image": os.path.basename(args.image), "volume_offset": voff,
              "expect": args.expect, "parent_record": args.parent_record,
              "child_record": args.child_record}
    try:
        # Read the two raw MFT records via the volume's own run map and pack
        # them into an MftImage (avoids materialising the whole $MFT stream).
        numbers = [args.parent_record, args.child_record]
        blobs = bytearray()
        for n in numbers:
            raw = vol.read_mft_record(n)
            blobs.extend(raw)
        mft = e33_mft.MftImage.from_packed(
            bytes(blobs), numbers, vol.record_size, vol.cluster_size)

        parent = mft.record(args.parent_record)
        child = mft.record(args.child_record)
        info = {"parent": None, "child": None, "i30_entry_present": False}
        if parent is None:
            info["parent"] = {"missing": True}
        else:
            ctx = mft.index_context(args.parent_record)
            ir = read_index_root(vol, parent, mft)
            ia = read_index_allocation(vol, parent, mft, voff)
            names = []
            for e in ir.get("entries", []):
                if e.get("file_name"):
                    names.append(e["file_name"])
            for b in ia.get("blocks", []):
                for e in b.get("entries", []):
                    if e.get("file_name"):
                        names.append(e["file_name"])
            info["parent"] = {"in_use": mft.record_flag_in_use(parent),
                              "file_name": mft.file_name(parent),
                              "i30_nonresident": ctx.get("i30_nonresident")
                              if ctx else None,
                              "index_root_entries": len(ir.get("entries", [])),
                              "index_alloc_blocks": len(ia.get("blocks", [])),
                              "names": names}
            info["i30_entry_present"] = args.expect in names
        if child is None:
            info["child"] = {"missing": True}
        else:
            info["child"] = {"in_use": mft.record_flag_in_use(child),
                             "file_name": mft.file_name(child),
                             "seq": mft.record_seq(child)}
        result.update(info)
    finally:
        vol.close()
    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(result, fh, ensure_ascii=False, indent=1)
    print("expect=%s parent_in_use=%s parent_name=%r child_in_use=%s "
          "child_name=%r i30_entry_present=%s names=%s"
          % (args.expect, (result.get("parent") or {}).get("in_use"),
             (result.get("parent") or {}).get("file_name"),
             (result.get("child") or {}).get("in_use"),
             (result.get("child") or {}).get("file_name"),
             result.get("i30_entry_present"),
             ((result.get("parent") or {}).get("names") or [])[:6]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
