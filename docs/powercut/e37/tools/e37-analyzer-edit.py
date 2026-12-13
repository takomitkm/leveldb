# Extend analyze_e37.py to the linked arms (L1 lsync, L2 lpub, probe r3).
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
edits = [
    (r'''               "LOGCOPY-FAIL", "EXISTS ")''',
     r'''               "LOGCOPY-FAIL", "EXISTS ", "GZIP-FAIL")'''),
    (r'''    "sst": "win32-manifest-production",
}''',
     r'''    "sst": "win32-manifest-production",
    # linked arms (probe r3): the Status of LevelDB's own Sync() / publication
    "lsync": "leveldb-Sync",
    "lpub": "leveldb-publish",
}'''),
    (r'''re.match(r"^(C4|M2)-(.+)-d(\d+)-(\d+)$", tag)''',
     r'''re.match(r"^(C4|M2|L1|L2)-(.+)-d(\d+)-(\d+)$", tag)'''),
    (r'''    op = start.get("op")
    name = start.get("name")
''',
     r'''    op = start.get("op")
    name = start.get("name")
    if op == "lsync":  # same content shapes as the mirrored append / sst ops
        op = "sst" if name == "MANIFEST-000003" else "append"
    elif op == "lpub":  # same content check as the mirrored publish op
        op = "publish"
'''),
    (r'''        probe = "r2"
''',
     r'''        probe = "r2"
    elif ptxt and re.search(r"^iso=pe-e37c\.iso$", ptxt, re.M):
        probe = "r3"
'''),
]
for old, new in edits:
    n = s.count(old)
    print("matches:", n, "|", old[:48].replace("\n", " "))
    if n != 1:
        sys.exit("edit anchor not unique")
    s = s.replace(old, new)
open(p, "w", encoding="utf-8", newline="").write(s)
print("edits applied")
