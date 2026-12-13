#!/usr/bin/env python3
"""Fill the E37 report's table placeholder with the rendered tables.

Usage: python fill_e37_report.py <E37-RESULTS.md> <tables.txt>

Replaces the single <!--TABLES--> marker with the given text.  Refuses to run
when the marker is absent or appears more than once.
"""
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    report, tables = sys.argv[1], sys.argv[2]
    with open(report, encoding="utf-8", newline="") as f:
        text = f.read()
    with open(tables, encoding="utf-8", newline="") as f:
        block = f.read().rstrip("\n")
    marker = "<!--TABLES-->"
    if text.count(marker) != 1:
        sys.exit("marker count is %d, want 1" % text.count(marker))
    text = text.replace(marker, block)
    with open(report, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    print("filled %s with %d bytes of tables" % (report, len(block)))


if __name__ == "__main__":
    main()
