#!/usr/bin/env python3
"""E35 - analysis self-tests (no rig, no crash image needed).

Builds synthetic per-trial manifests in a temporary directory and checks that
e35-classify.py turns them into the right P classes:

  * sst with matching size+FNV          -> P1
  * sst absent after replay             -> P0
  * sst present but truncated           -> P2
  * append visible, record intact       -> P1
  * append not visible                  -> P0
  * append visible but tail torn        -> P2
  * publish with the new CURRENT        -> P1
  * publish with the old CURRENT        -> P0
  * publish with neither (torn)         -> P2
  * missing recovery report             -> PX

Run: python e35-selftest.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CLASSIFY = os.path.join(HERE, "e35-classify.py")
FAILURES = []


def check(what: str, ok: bool) -> None:
    print(("  ok   " if ok else "  FAIL ") + what)
    if not ok:
        FAILURES.append(what)


def fnv1a(data: bytes) -> str:
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def write_trial(root: str, tag: str, arm: str, op: str, payload: int,
                content: str = None, old_size: int = None,
                recovery: dict = None) -> None:
    d = os.path.join(root, tag)
    os.makedirs(d)
    start = {"ev": "trial_start", "arm": arm, "op": op,
             "name": {"sst": "000003.sst", "append": "MANIFEST-000002",
                      "publish": "CURRENT"}.get(op, "x"),
             "payload": str(payload)}
    if content is not None:
        start["content"] = content
    op_end = {"ev": "op_end", "status": "ok"}
    if old_size is not None:
        op_end["old_size"] = old_size
    with open(os.path.join(d, "manifest-trial.jsonl"), "w",
              encoding="utf-8", newline="\n") as fh:
        for ev in (start, {"ev": "op_start"}, op_end,
                   {"ev": "flush_end", "status": "win32-file", "ok": True}):
            fh.write(json.dumps(ev) + "\n")
    rm = os.path.join(d, "manifest-recover.jsonl")
    with open(rm, "w", encoding="utf-8", newline="\n") as fh:
        if recovery is not None:
            fh.write(json.dumps({"ev": "recover_start"}) + "\n")
            fh.write(json.dumps(dict({"ev": "recover_result", "ok": True,
                                      "entries": 2}, **recovery)) + "\n")


def run_classify(work: str) -> dict:
    out = os.path.join(work, "aggregate.json")
    res = subprocess.run([sys.executable, CLASSIFY, "--work-dir", work,
                          "--out", out], capture_output=True, text=True,
                         encoding="utf-8", errors="replace")
    if res.returncode != 0:
        print(res.stdout[-800:])
        print(res.stderr[-800:])
        raise SystemExit("e35-classify failed")
    with open(out, encoding="utf-8") as fh:
        return json.load(fh)


def classes_for(work: str) -> dict:
    """tag -> P class, from the classifier's CSV output."""
    csv_path = os.path.join(work, "trials.csv")
    res = subprocess.run([sys.executable, CLASSIFY, "--work-dir", work,
                          "--out", os.path.join(work, "aggregate.json"),
                          "--trials-csv", csv_path], capture_output=True,
                         text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0:
        raise SystemExit("e35-classify failed: " + res.stderr[-400:])
    out = {}
    with open(csv_path, encoding="utf-8") as fh:
        next(fh)
        for line in fh:
            parts = line.rstrip("\n").split(",")
            if len(parts) >= 4:
                out[parts[0]] = parts[3]
    return out


def main() -> int:
    print("E35 self-tests")
    root = tempfile.mkdtemp(prefix="e35-selftest-")
    try:
        write_trial(root, "S1-imm-001", "S1", "sst", 64,
                    recovery={"present": True, "size": 64,
                              "sig": fnv1a(b"E" * 64),
                              "tail": (b"E" * 32).hex()})
        write_trial(root, "S0-imm-002", "S0", "sst", 64,
                    recovery={"present": False, "size": 0, "sig": "",
                              "tail": ""})
        write_trial(root, "S1-imm-003", "S1", "sst", 64,
                    recovery={"present": True, "size": 32,
                              "sig": fnv1a(b"E" * 32),
                              "tail": (b"E" * 32).hex()})

        seed = b"E35-SEED-MANIFEST-000002\n"
        good = seed + b"R" * 100
        torn = seed + b"R" * 60 + b"\x00" * 40
        write_trial(root, "M1-imm-001", "M1", "append", 100, old_size=len(seed),
                    recovery={"present": True, "size": len(good),
                              "sig": fnv1a(good), "tail": good[-32:].hex()})
        write_trial(root, "M0-imm-002", "M0", "append", 100, old_size=len(seed),
                    recovery={"present": True, "size": len(seed),
                              "sig": fnv1a(seed), "tail": seed[-32:].hex()})
        write_trial(root, "M1-imm-003", "M1", "append", 100, old_size=len(seed),
                    recovery={"present": True, "size": len(torn),
                              "sig": fnv1a(torn), "tail": torn[-32:].hex()})

        old = b"MANIFEST-000002\n"
        new = b"MANIFEST-000003\n"
        write_trial(root, "C3-imm-001", "C3", "publish", 0,
                    content="MANIFEST-000003",
                    recovery={"present": True, "size": len(new),
                              "sig": fnv1a(new), "tail": new.hex()})
        write_trial(root, "C1-imm-002", "C1", "publish", 0,
                    content="MANIFEST-000003",
                    recovery={"present": True, "size": len(old),
                              "sig": fnv1a(old), "tail": old.hex()})
        write_trial(root, "C2-imm-003", "C2", "publish", 0,
                    content="MANIFEST-000003",
                    recovery={"present": True, "size": 9, "sig": fnv1a(b"MANIFEST-"),
                              "tail": b"MANIFEST-".hex()})
        write_trial(root, "C1-imm-005", "C1", "publish", 0,
                    content="MANIFEST-000003",
                    recovery={"present": False, "size": 0, "sig": "", "tail": ""})
        write_trial(root, "C3-imm-004", "C3", "publish", 0,
                    content="MANIFEST-000003", recovery=None)

        got = classes_for(root)
        expect = {
            "S1-imm-001": "P1", "S0-imm-002": "P0", "S1-imm-003": "P2",
            "M1-imm-001": "P1", "M0-imm-002": "P0", "M1-imm-003": "P2",
            "C3-imm-001": "P1", "C1-imm-002": "P0", "C2-imm-003": "P2",
            "C1-imm-005": "P3", "C3-imm-004": "PX",
        }
        for tag, want in expect.items():
            check("%s -> %s" % (tag, want), got.get(tag) == want)

        agg = run_classify(root)
        arm_keys = sorted(agg["per_arm"])
        check("groups are arm/op", arm_keys == sorted([
            "S1/sst", "S0/sst", "M1/append", "M0/append",
            "C3/publish", "C1/publish", "C2/publish"]))
        check("a zero-failure group reports the 95% bound",
              agg["per_arm"]["C3/publish"]["failure_probability_upper_bound_95"]
              is not None)
        check("a group with P2 has no bound",
              agg["per_arm"]["C2/publish"]
              ["failure_probability_upper_bound_95"] is None)
        check("PX trials do not count as valid",
              agg["per_arm"]["C3/publish"]["valid_trials"] == 1)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print("")
    if FAILURES:
        print("%d FAILED: %s" % (len(FAILURES), ", ".join(FAILURES)))
        return 1
    print("all E35 self-tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
