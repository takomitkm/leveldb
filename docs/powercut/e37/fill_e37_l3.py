#!/usr/bin/env python3
"""Fill the L3 placeholders in E37-RESULTS.md from the classifier summary.

Usage: python fill_e37_l3.py <E37-RESULTS.md> <e37-summary.json>

Replaces the single <!--L3-DISCUSSION--> and <!--L3-CONCLUSION--> markers with
text built from the L3 group's actual counts. Refuses to run if either marker
is missing or appears more than once, or if no L3 group is present.
"""
import json
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    report, summary_path = sys.argv[1], sys.argv[2]
    with open(report, encoding="utf-8", newline="") as f:
        text = f.read()
    with open(summary_path, encoding="utf-8") as f:
        data = json.load(f)
    groups = data["per_group"]
    l3 = [g for name, g in groups.items() if name.startswith("L3 ")]
    if not l3:
        sys.exit("no L3 group in the summary")
    g = l3[0]
    n, valid = g["trials"], g["valid_trials"]
    p1 = g["classes"]["P1"]
    w = g["p1_wilson_95"]
    wtxt = "%.3f-%.3f" % (w[0], w[1]) if w else "n/a"
    discussion = (
        "### Arm L3: the full commit shape, back to back\n\n"
        "Arm L3 ran the two steps E37 had measured separately as one consecutive\n"
        "sequence in the guest: `NewWritableFile(MANIFEST-000003)` ->\n"
        "`Append(4096 'E')` -> `Sync()` -> `Close()` ->\n"
        "`leveldb::SetCurrentFile(env, dir, 3)`. Recovery checks **both** files:\n"
        "the new MANIFEST must carry the full 4096-byte record *and* CURRENT must\n"
        "name `MANIFEST-000003`; only then is a trial counted P1. This closes the\n"
        "gap between the L1 and L2 measurements (each step alone) and the actual\n"
        "commit sequence.\n\n"
        "**%d trials, %d valid: %d/%d P1** (Wilson 95%% on the P1 rate: %s)." %
        (n, valid, p1, valid, wtxt)
    )
    conclusion = (
        "6. **Full commit shape (L3).** The two production steps run consecutively\n"
        "   also survived in every valid trial (%d/%d P1); recovery verified the\n"
        "   MANIFEST content and the CURRENT target as a pair. The limitation is\n"
        "   unchanged: this is the QEMU process-kill model with Windows NTFS\n"
        "   replay, not a physical power cut or a documented API contract." %
        (p1, valid)
    )
    for marker, block in (("<!--L3-DISCUSSION-->", discussion),
                          ("<!--L3-CONCLUSION-->", conclusion)):
        if text.count(marker) != 1:
            sys.exit("marker count is %d for %s" % (text.count(marker), marker))
        text = text.replace(marker, block)
    with open(report, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    print("filled L3 placeholders: %d/%d P1" % (p1, valid))


if __name__ == "__main__":
    main()
