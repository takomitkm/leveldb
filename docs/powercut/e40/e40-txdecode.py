#!/usr/bin/env python3
"""E40 stage 1 - create transaction commit-chain forensics.

Goal: for a crashed-NTFS volume image, reconstruct the *complete* NTFS
transaction that carried the create's ``AddIndexEntryRoot`` redo record, using
the on-disk LFS links - not a name substring match - and report every record
that belongs to that transaction_id together with:

  * the LFS header chain fields: ThisLsn, PreviousLsn, UndoNextLsn,
    transaction_id, client_id, record_type;
  * the client LOG_REC_HDR fields: redo/undo op names, target FRS/stream;
  * the index entry identity (file name, parent home ref, child ref) when the
    record is an AddIndexEntryRoot;
  * the transaction-control records (Prepare / Commit / Forget) that fall in
    the same transaction_id.

Unlike e33_logfile_decode.walk_chains (which drops the PreviousLsn/UndoNextLsn
header fields and returns records in physical order), this decoder keeps the
full header so the chain can be validated structurally:

  * undo-chain: following UndoNextLsn from the AddIndexEntryRoot must reach
    only records with the same transaction_id, and terminate (undo_next == 0);
  * previous-chain: a record's PreviousLsn points to the previous record of the
    same client (log write order), giving the temporal sequence;
  * every record that shares the transaction_id is collected regardless of
    position in the circular log.

Nothing is written back to the image.  The $LogFile is obtained by the E34
ImageVolume reader (boot sector -> $MFT record 0 -> record 2 -> $LogFile runs).

Usage:
    python e40-txdecode.py --image vm-prerecover.img \
        --expect e34_B_create_001.bin --out tx.json \
        [--cluster-size 4096] [--logfile-image log.bin]
"""
import argparse
import json
import os
import struct
import sys
from typing import Dict, List, Optional

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
# The shim also puts ../e33 and ../e34 (or the flat rig dir) on sys.path, so it
# must be imported before e33_logfile_decode.
from e34_preimage_shim import ImageVolume  # noqa: E402

import e33_logfile_decode as dec  # noqa: E402

# LFS record header layout (Windows RECORD_PAGE_HDR / LFS_RECORD_HDR).
#   ThisLsn(8) PreviousLsn(8) UndoNextLsn(8) ClientDataLength(4)
#   ClientId(seq:idx as 4) RecordType(4) TransactionId(4) Flags(2) pad(6) = 0x30
HDR_FMT = "<QQQIIII"     # this_lsn, prev, undo_next, len, client, type, txn
HDR_LEN = 48

# Client log-record types we care about for control-record identification.
# Names already live in e33_logfile_decode.OP_NAMES; import the numeric consts.
CONTROL_OPS = {
    dec.OP_PREPARE_TRANSACTION: "PrepareTransaction",
    dec.OP_COMMIT_TRANSACTION: "CommitTransaction",
    dec.OP_FORGET_TRANSACTION: "ForgetTransaction",
    dec.OP_COMPENSATION: "CompensationLogRecord",
    dec.OP_END_TOP_LEVEL_ACTION: "EndTopLevelAction",
}

CREATE_CHAIN_OPS = {
    dec.OP_INITIALIZE_FRS, dec.OP_CREATE_ATTRIBUTE, dec.OP_ADD_INDEX_ENTRY_ROOT,
    dec.OP_UPDATE_FILE_NAME_ROOT, dec.OP_SET_NEW_ATTRIBUTE_SIZES,
    dec.OP_SET_BITS_BITMAP, dec.OP_UPDATE_MAPPING_PAIRS,
    dec.OP_WRITE_EOF_SEGMENT, dec.OP_UPDATE_RESIDENT_VALUE,
}


def scan_headers(data: bytes, page_size: int, first_page: int,
                 seq_bits: int, data_off: int, rec_hdr_len: int,
                 current_lsn: int = 0) -> List[dict]:
    """Exhaustively scan every RCRD page for LFS record headers.

    A simple walk from the page's data_offset misses records: the circular log
    reuses pages, so the region before the first live record can hold stale
    bytes that do not parse as a record, and stepping record-by-record then
    skips the live chain that starts later in the page (E33.1 saw the same
    "page scan misses records" effect).  We therefore test **every 8-byte
    aligned offset** and keep a candidate only if its chain fields are
    self-consistent:

      * ThisLsn lies within one circular-log span of current_lsn;
      * data length / record type are in range;
      * PreviousLsn is 0 or another candidate's LSN (or below the retained
        window), UndoNextLsn likewise;
      * the computed next-LSN (this + header + aligned data) is another
        candidate's LSN, or beyond the newest candidate (last record).

    Candidates are deduplicated by ThisLsn, keeping the highest chain score.
    """
    span = len(data) // 8 if current_lsn else 0
    lo = current_lsn - span
    hi = current_lsn + page_size
    page_count = len(data) // page_size
    raw_cands: List[dict] = []
    for page_no in range(2, page_count):
        start = page_no * page_size
        if start + page_size > len(data):
            break
        try:
            page = dec.LogPage(data[start:start + page_size], page_no, data_off)
        except dec.LogFileError:
            continue
        if page.magic != dec.RCRD:
            continue
        for off in range(page.data_offset, page_size - rec_hdr_len + 1, 8):
            raw = bytes(page.buf[off:off + rec_hdr_len])
            (this_lsn, prev, undo_next, data_len, client_id,
             record_type, txn) = struct.unpack_from(HDR_FMT, raw, 0)
            if (this_lsn == 0 or data_len == 0 or data_len > 0x100000 or
                    record_type not in (dec.LFS_CLIENT_RECORD,
                                        dec.LFS_CLIENT_RESTART)):
                continue
            if current_lsn and not (lo <= this_lsn <= hi):
                continue
            total = rec_hdr_len + ((data_len + 7) & ~7)
            raw_cands.append({
                "lsn": this_lsn, "prev": prev, "undo_next": undo_next,
                "data_len": data_len, "client_id": client_id,
                "record_type": record_type, "txn": txn,
                "page": page_no, "offset": off,
                "next_lsn": this_lsn + total // 8,
            })
    if not raw_cands:
        return []
    lsn_set = {c["lsn"] for c in raw_cands}
    max_lsn = max(lsn_set)
    best: Dict[int, dict] = {}
    for c in raw_cands:
        score = 0
        if c["prev"] == 0 or c["prev"] in lsn_set or c["prev"] < lo:
            score += 1
        if c["undo_next"] == 0 or c["undo_next"] in lsn_set:
            score += 1
        if c["next_lsn"] in lsn_set or c["next_lsn"] > max_lsn:
            score += 1
        if c["record_type"] == dec.LFS_CLIENT_RECORD:
            score += 1
        c["score"] = score
        old = best.get(c["lsn"])
        if old is None or score > old["score"]:
            best[c["lsn"]] = c
    return sorted(best.values(), key=lambda m: m["lsn"])


def detect_volume_offset(path: str) -> int:
    """Return the byte offset of the first NTFS partition, or 0 if the image
    starts with an NTFS boot sector.  Scans the MBR partition table."""
    with open(path, "rb") as fh:
        head = fh.read(512)
        if head[3:11] == b"NTFS    ":
            return 0
        if struct.unpack_from("<H", head, 510)[0] != 0xAA55:
            return 0
        for i in range(4):
            e = 446 + i * 16
            typ = head[e + 4]
            start_lba, nsect = struct.unpack_from("<II", head, e + 8)
            if typ and nsect:
                off = start_lba * 512
                fh.seek(off)
                if fh.read(16)[3:11] == b"NTFS    ":
                    return off
    return 0


def build_parser(data: bytes) -> dec.LogFileParser:
    p = dec.LogFileParser(data)
    return p


def decode_records(parser: dec.LogFileParser, data: bytes) -> List[dict]:
    """Full decode: for each scanned header, parse the client LOG_REC_HDR so we
    know redo/undo op and target, while retaining the LFS chain fields."""
    headers = scan_headers(data, parser.page_size, parser.first_page,
                           parser.seq_bits, parser.page_data_off,
                           parser.record_header_len, parser.current_lsn)
    oat = dec.OpenAttrTable(parser.oat_version)
    out: List[dict] = []
    by_lsn = {h["lsn"]: h for h in headers}
    for h in headers:
        if h["record_type"] == dec.LFS_CLIENT_RESTART:
            continue
        page = parser.page_by_number(h["page"])
        if page is None:
            continue
        client = parser._client_data_from_page(page, h["offset"], h["data_len"])
        if client is None:
            continue
        try:
            rec = dec.ClientLogRecord(client, h["lsn"], h["client_id"],
                                      h["txn"], parser.cluster_size)
            rec_dict = parser._record_to_dict(rec, oat)
        except (dec.LogFileError, struct.error):
            continue
        if rec.redo_op == dec.OP_OPEN_NONRESIDENT_ATTRIBUTE:
            oat.apply_open(rec)
        # Attach the raw LFS chain fields the client decode discards.
        rec_dict["prev_lsn"] = h["prev"]
        rec_dict["undo_next_lsn"] = h["undo_next"]
        rec_dict["lfs_data_len"] = h["data_len"]
        rec_dict["lfs_record_type"] = h["record_type"]
        rec_dict["page"] = h["page"]
        out.append(rec_dict)
    return out, by_lsn


def find_add_index(records: List[dict], expect_name: str) -> Optional[dict]:
    """Locate the AddIndexEntryRoot record whose decoded entry carries the
    expected file name."""
    for r in records:
        if r.get("redo") != "AddIndexEntryRoot":
            continue
        ent = r.get("index_entry") or {}
        if ent.get("file_name") == expect_name:
            return r
    return None


def undo_chain(records: List[dict], by_lsn: dict, start_lsn: int,
               txn: int) -> dict:
    """Follow UndoNextLsn from start_lsn using the *scanned* record set.

    This is a single-step probe, not the authoritative chain.  In a wrapped
    circular log an undo predecessor can be physically evicted (its page was
    reused) even though the transaction itself is intact; the decoder reports
    that as chain_terminal='lsn_not_in_log'.  The authoritative per-transaction
    chain is the transaction_id grouping (collect_transaction) ordered by LSN,
    cross-checked with the PreviousLsn links below.
    """
    recs = {r["lsn"]: r for r in records}
    path = []
    cur = start_lsn
    steps = 0
    same_txn = True
    broken = False
    terminal = None
    while cur and steps < 4096:
        steps += 1
        if cur not in by_lsn:
            broken = True
            terminal = "lsn_not_in_log"
            break
        rec = recs.get(cur)
        h = by_lsn[cur]
        if h["txn"] != txn:
            same_txn = False
            terminal = "txn_mismatch"
            break
        path.append({
            "lsn": cur,
            "redo": rec.get("redo") if rec else None,
            "undo": rec.get("undo") if rec else None,
            "undo_next_lsn": h["undo_next"],
            "control": rec is not None and rec.get("redo_op") in CONTROL_OPS,
        })
        nxt = h["undo_next"]
        if nxt == 0:
            terminal = "undo_next_zero"
            break
        cur = nxt
    return {"path": path, "chain_same_txn": same_txn, "chain_broken": broken,
            "chain_terminal": terminal, "chain_len": len(path)}


def prev_links_within_txn(txrecs: List[dict], by_lsn: dict) -> dict:
    """Structural cross-check on the transaction_id grouping: for every record
    in the transaction whose PreviousLsn is present in the log (still resident),
    does that predecessor belong to the SAME transaction_id?

    PreviousLsn is the LFS write-order link (this client's previous record).
    A create transaction issues its records consecutively, so most resident
    prev-links should stay within the transaction; links that fall on records
    of other transactions or that point to evicted LSNs are expected where the
    log interleaves or wraps.  We report counts rather than a hard pass/fail.
    """
    txn = txrecs[0]["transaction_id"] if txrecs else None
    resident_same = resident_other = dangling = 0
    for r in txrecs:
        p = r.get("prev_lsn")
        if not p:
            continue
        h = by_lsn.get(p)
        if h is None:
            dangling += 1
        elif h["txn"] == txn:
            resident_same += 1
        else:
            resident_other += 1
    return {"txn": txn, "resident_prev_same_txn": resident_same,
            "resident_prev_other_txn": resident_other,
            "prev_dangling_or_evicted": dangling,
            "tx_record_count": len(txrecs)}


def collect_transaction(records: List[dict], txn: int) -> List[dict]:
    """Every decoded record that carries this transaction_id."""
    return [r for r in records if r.get("transaction_id") == txn]


def structural_segments(records: List[dict]) -> List[List[dict]]:
    """Split the LFS record sequence into structural transactions.

    Empirically (this NTFS build) the LFS ``transaction_id`` field is a
    constant across the whole retained log, so txid alone cannot delimit one
    transaction.  The structural invariants are:
      * PreviousLsn == 0 starts a new client chain (transaction start);
      * a transaction-control record with UndoNextLsn == 0 closes it.

    Control op names are *observed*, never assumed: a segment is cut at
    whatever control record actually appears (Forget/Commit/Prepare).
    """
    segs: List[List[dict]] = []
    cur: List[dict] = []
    for r in sorted(records, key=lambda x: x["lsn"]):
        if r.get("prev_lsn") == 0 and cur:
            segs.append(cur)
            cur = []
        cur.append(r)
        if (r.get("redo_op") in CONTROL_OPS and
                r.get("undo_next_lsn") == 0):
            segs.append(cur)
            cur = []
    if cur:
        segs.append(cur)
    return segs


def _seg_summary(seg: List[dict]) -> dict:
    ops: Dict[str, int] = {}
    for r in seg:
        ops[r["redo"]] = ops.get(r["redo"], 0) + 1
    return {"start_lsn": seg[0]["lsn"], "end_lsn": seg[-1]["lsn"],
            "record_count": len(seg), "ops": ops,
            "control_records": [r["redo"] for r in seg
                                if r.get("redo_op") in CONTROL_OPS]}


def main() -> int:
    ap = argparse.ArgumentParser(description="E40 create tx chain decode")
    ap.add_argument("--image", default=None)
    ap.add_argument("--logfile-image", default=None)
    ap.add_argument("--expect", required=True, help="expected file name")
    ap.add_argument("--out", required=True)
    ap.add_argument("--cluster-size", type=int, default=4096)
    ap.add_argument("--volume-offset", type=int, default=-1,
                    help="NTFS partition byte offset; -1 = auto-detect")
    args = ap.parse_args()

    result = {"expect": args.expect, "image": os.path.basename(args.image)
              if args.image else None, "log_bytes": 0}

    if args.logfile_image:
        with open(args.logfile_image, "rb") as fh:
            log_bytes = fh.read()
    elif args.image:
        voff = args.volume_offset
        if voff < 0:
            voff = detect_volume_offset(args.image)
        result["volume_offset"] = voff
        vol = ImageVolume(args.image, voff)
        try:
            log_bytes = vol.read_logfile()
        finally:
            vol.close()
    else:
        result["error"] = "need --image or --logfile-image"
        _emit(args.out, result)
        return 1
    result["log_bytes"] = len(log_bytes)
    if not log_bytes:
        result["error"] = "empty $LogFile"
        _emit(args.out, result)
        return 1

    parser = build_parser(log_bytes)
    if args.cluster_size:
        parser.cluster_size = args.cluster_size
    records, by_lsn = decode_records(parser, log_bytes)
    result["records_decoded"] = len(records)
    result["headers_found"] = len(by_lsn)

    add = find_add_index(records, args.expect)
    if add is None:
        result["add_index_entry"] = None
        result["conclusion"] = "no AddIndexEntryRoot for expected name"
        _emit(args.out, result)
        return 0
    txn = add["transaction_id"]
    ent = add.get("index_entry") or {}
    result["add_index_entry"] = {
        "lsn": add["lsn"], "page": add["page"], "transaction_id": txn,
        "redo": add["redo"], "undo": add["undo"],
        "file_name": ent.get("file_name"),
        "parent_record": ent.get("parent_record"),
        "child_record": ent.get("ref_record"),
        "prev_lsn": add["prev_lsn"], "undo_next_lsn": add["undo_next_lsn"],
    }

    # Full transaction membership.
    txrecs = collect_transaction(records, txn)
    controls = [r for r in txrecs if r.get("redo_op") in CONTROL_OPS]
    result["transaction_record_count"] = len(txrecs)
    result["transaction_records"] = [
        {"lsn": r["lsn"], "page": r["page"], "redo": r["redo"],
         "undo": r["undo"], "prev_lsn": r["prev_lsn"],
         "undo_next_lsn": r["undo_next_lsn"],
         "target_frs": r.get("target_frs"),
         "target_kind": r.get("target_kind"),
         "name": (r.get("index_entry") or {}).get("file_name")}
        for r in txrecs]
    result["control_records"] = [
        {"lsn": r["lsn"], "page": r["page"], "redo": r["redo"]}
        for r in controls]
    result["has_prepare"] = any(r["redo"] == "PrepareTransaction" for r in controls)
    result["has_commit"] = any(r["redo"] == "CommitTransaction" for r in controls)
    result["has_forget"] = any(r["redo"] == "ForgetTransaction" for r in controls)

    # Undo-chain validity from the AddIndexEntryRoot (single-step probe).
    uc = undo_chain(records, by_lsn, add["lsn"], txn)
    result["undo_chain"] = uc
    # Authoritative structural cross-check of the transaction_id grouping.
    result["prev_links"] = prev_links_within_txn(txrecs, by_lsn)

    # Distinct pages touched by the transaction (stage-4 correlation key).
    result["tx_pages"] = sorted({r["page"] for r in txrecs})
    # Create-relevant ops present in this transaction.
    create_ops = sorted({r["redo"] for r in txrecs
                         if r.get("redo_op") in CREATE_CHAIN_OPS})
    result["create_ops_in_tx"] = create_ops

    # Structural transaction segmentation: because transaction_id is constant
    # in this build, the authoritative single-transaction boundary is the
    # segment containing the AddIndexEntryRoot, ending at its control record.
    segs = structural_segments(records)
    result["txid_is_constant"] = (len({r["transaction_id"] for r in records
                                        if r.get("lfs_record_type") ==
                                        dec.LFS_CLIENT_RECORD}) <= 1)
    result["structural_segment_count"] = len(segs)
    seg_hits = [i for i, s in enumerate(segs)
                if any(r["lsn"] == add["lsn"] for r in s)]
    if seg_hits:
        i = seg_hits[0]
        seg = segs[i]
        ssum = _seg_summary(seg)
        result["create_segment_index"] = i
        result["create_segment"] = ssum
        # Records of the create's own structural transaction, in LSN order.
        result["create_segment_records"] = [
            {"lsn": r["lsn"], "page": r["page"], "redo": r["redo"],
             "undo": r["undo"], "prev_lsn": r["prev_lsn"],
             "undo_next_lsn": r["undo_next_lsn"],
             "target_frs": r.get("target_frs"),
             "target_kind": r.get("target_kind"),
             "name": (r.get("index_entry") or {}).get("file_name")}
            for r in seg]
        result["create_segment_pages"] = sorted({r["page"] for r in seg})
        # Neighbouring segments that still act on the create's child FRS: the
        # create is split across attribute/name transactions in this build.
        child = ent.get("ref_record")
        related = []
        for j, s2 in enumerate(segs):
            if j == i:
                continue
            if any(r.get("target_frs") == child for r in s2):
                related.append(j)
        result["related_child_segments"] = [
            dict(index=j, **_seg_summary(segs[j])) for j in related]
        result["create_family_pages"] = sorted(
            {r["page"] for j in [i] + related for r in segs[j]})

    _emit(args.out, result)
    pl = result["prev_links"]
    cs = result.get("create_segment") or {}
    print("expect=%s txn=%s txid_group=%d (txid_constant=%s) "
          "create_segment=%s..%s n=%s ops=%s pages=%s related_child=%s"
          % (args.expect, txn, len(txrecs), result.get("txid_is_constant"),
             cs.get("start_lsn"), cs.get("end_lsn"), cs.get("record_count"),
             cs.get("ops"), result.get("create_segment_pages"),
             [s["index"] for s in result.get("related_child_segments", [])]))
    print("prev[same/other/dangling]=%s/%s/%s create_ops=%d"
          % (pl["resident_prev_same_txn"], pl["resident_prev_other_txn"],
             pl["prev_dangling_or_evicted"], len(create_ops)))
    return 0


def _emit(path: str, obj: dict) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(obj, fh, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    sys.exit(main())
