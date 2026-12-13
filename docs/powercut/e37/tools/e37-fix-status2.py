# Remove the remaining private Status::code() uses (argument followed by a
# line break), joining the continuation line.
import re, sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
s, n = re.subn(r"static_cast<int>\(s\.code\(\)\),[ \t]*\n[ \t]*", "", s)
open(p, "w", encoding="utf-8", newline="").write(s)
print("removed:", n, "left:", s.count("s.code()"))
