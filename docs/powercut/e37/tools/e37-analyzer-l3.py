# Teach analyze_e37.py about arm L3 (lcommit).
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
edits = [
    (r'''m = re.match(r"^(C4|M2|L1|L2)-(.+)-d(\d+)-(\d+)$", tag)''',
     r'''m = re.match(r"^(C4|M2|L1|L2|L3)-(.+)-d(\d+)-(\d+)$", tag)'''),
    (r'''    "lpub": "leveldb-publish",
}''',
     r'''    "lpub": "leveldb-publish",
    "lcommit": "leveldb-commit",
}'''),
    ('''    for rev, iso in (("r2", "pe-e37b.iso"), ("r3", "pe-e37c.iso"), ("r4", "pe-e37d.iso")):''',
     '''    for rev, iso in (("r2", "pe-e37b.iso"), ("r3", "pe-e37c.iso"), ("r4", "pe-e37d.iso"), ("r5", "pe-e37e.iso")):'''),
]
for old, newtext in edits:
    n = s.count(old)
    print("matches:", n, "|", old[:45].replace("\n", " "))
    if n != 1:
        sys.exit("anchor not unique")
    s = s.replace(old, newtext)
old = '''    klass, reason = classify(start, result, op_start)
    if klass is None:
        row["reason"] = "recover_result not ok"
        return row'''
newtext = '''    klass, reason = classify(start, result, op_start)
    if klass is None:
        row["reason"] = "recover_result not ok"
        return row
    if op == "lcommit":
        pair = one(rec, "recover_pair")
        if pair is None:
            row["class"] = "PX"
            row["reason"] = "lcommit but no recover_pair event"
            return row
        row["pair"] = "%s/%s" % (pair.get("manifest_sig"), pair.get("current_tail"))
        m_ok = (pair.get("manifest_size") == payload and
                pair.get("manifest_sig") == fnv1a(b"E" * payload))
        c_ok = (pair.get("current_size") == 16 and
                pair.get("current_sig") == fnv1a(b"MANIFEST-000003\n"))
        if not (m_ok and c_ok):
            row["class"] = "P2"
            row["reason"] = "lcommit pair wrong: manifest_ok=%s current_ok=%s" % (m_ok, c_ok)
            return row
        reason = "new MANIFEST and CURRENT both intact"'''
assert s.count(old) == 1, s.count(old)
s = s.replace(old, newtext)
open(p, "w", encoding="utf-8", newline="").write(s)
print("L3 edits applied")
