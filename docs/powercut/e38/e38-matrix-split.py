#!/usr/bin/env python3
"""Split an E38 trial order file into per-lane files (round-robin).

Usage: python e38-matrix-split.py <order-file> <lanes> <prefix>
Writes <prefix>.lane0 .. <prefix>.lane(lanes-1).  An order line is
  <ARM> <WIDX> <CUT> <STEP> <trial>   (blank lines / # comments ignored).
"""
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    order, lanes, prefix = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    lines = []
    with open(order, encoding="utf-8") as f:
        for line in f:
            text = line.strip()
            if text and not text.startswith("#"):
                lines.append(text)
    files = [open("%s.lane%d" % (prefix, i), "w", encoding="utf-8", newline="\n")
             for i in range(lanes)]
    try:
        for idx, line in enumerate(lines):
            files[idx % lanes].write(line + "\n")
    finally:
        for f in files:
            f.close()
    print("split %d trials into %d lanes" % (len(lines), lanes))


if __name__ == "__main__":
    main()
