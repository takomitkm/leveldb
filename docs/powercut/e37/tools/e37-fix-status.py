# Remove the private Status::code() uses from the probe (bytes-exact edits).
import sys
p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
a = s.count(r',\"code\":%d')
b = s.count("static_cast<int>(s.code()), ")
s = s.replace(r',\"code\":%d', "").replace("static_cast<int>(s.code()), ", "")
open(p, "w", encoding="utf-8", newline="").write(s)
print("removed format fragments:", a, "argument fragments:", b, "left:", s.count("s.code()"))
