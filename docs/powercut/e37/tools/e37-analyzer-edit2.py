# Always tag the group with the probe revision, not only for arm M2.
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
old = '''        row["group"] += " [probe %s]" % probe
'''
new = '''    row["group"] += " [probe %s]" % probe
'''
assert s.count(old) == 1, s.count(old)
s = s.replace(old, new)
old2 = '''    row["probe"] = probe
    if arm == "M2":'''
new2 = '''    row["probe"] = probe
    if arm == "M2":'''
assert s.count(old2) == 1
open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
