"""E40 stage-6 offline batch: for every E34.2 pre-recovery image run the
transaction-chain decode and the strict pre-recovery MFT/I30 check, storing
per-trial JSON under e40/results and a run summary under e40/results/summary.json.

Reads only the archived *.img.gz; decompresses to a scratch copy that is
deleted immediately after the trial (declared discardable session temp).

Usage:
  python e40-batch-all.py [--skip-done] [trial ...]
  --skip-done  skip trials that already have BOTH <trial>.tx.json and
               <trial>.mft.json in results/ (idempotent resume); their prior
               summary rows are preserved and merged into summary.json.
"""
import gzip
import json
import os
import subprocess
import sys
import time

T = os.path.join("D:\\", "yzd", "leveldb-e2e-yhPf93BW")
E40 = os.path.join(T, "e40")
IMM = os.path.join(T, "e34-imm")
WORK = os.path.join(E40, "work")
RES = os.path.join(E40, "results")
os.makedirs(WORK, exist_ok=True)
os.makedirs(RES, exist_ok=True)


def decompress(src, dst):
    with gzip.open(src, "rb") as fi, open(dst, "wb") as fo:
        while True:
            b = fi.read(1 << 22)
            if not b:
                break
            fo.write(b)


def run_one(trial):
    arm = trial.split("-")[0]
    num = trial.split("-")[2]
    name = "e34_%s_create_%s.bin" % (arm, num)
    gz = os.path.join(IMM, trial, "vm-prerecover.img.gz")
    img = os.path.join(WORK, trial + ".img")
    t0 = time.time()
    decompress(gz, img)
    tx_out = os.path.join(RES, trial + ".tx.json")
    mft_out = os.path.join(RES, trial + ".mft.json")
    rc1 = subprocess.call([sys.executable, os.path.join(E40, "e40-txdecode.py"),
                           "--image", img, "--expect", name,
                           "--out", tx_out], cwd=E40)
    rc2 = subprocess.call([sys.executable, os.path.join(E40, "e40-mftcheck.py"),
                           "--image", img, "--out", mft_out, "--expect", name,
                           "--parent-record", "66", "--child-record", "36"],
                          cwd=E40)
    try:
        os.remove(img)
    except OSError:
        pass
    return {"trial": trial, "arm": arm, "name": name,
            "txdecode_rc": rc1, "mftcheck_rc": rc2,
            "seconds": round(time.time() - t0, 1)}


def main():
    skip_done = "--skip-done" in sys.argv[1:]
    trials = [a for a in sys.argv[1:] if a != "--skip-done"]
    if not trials:
        trials = sorted(os.listdir(IMM))
        trials = [t for t in trials if os.path.isdir(os.path.join(IMM, t))]
    summary = []
    # With --skip-done, preserve prior rows so summary.json stays complete.
    prior = os.path.join(RES, "summary.json")
    if skip_done and os.path.exists(prior):
        with open(prior, encoding="utf-8", errors="replace") as fh:
            try:
                summary = json.load(fh)
            except ValueError:
                summary = []
    done = {r.get("trial") for r in summary if isinstance(r, dict)}
    for t in trials:
        tx_p = os.path.join(RES, t + ".tx.json")
        mft_p = os.path.join(RES, t + ".mft.json")
        if skip_done and os.path.exists(tx_p) and os.path.exists(mft_p):
            if t not in done:
                summary.append({"trial": t, "arm": t.split("-")[0],
                                "status": "already-done"})
            print("SKIP-DONE", t)
            continue
        try:
            r = run_one(t)
        except Exception as exc:  # noqa: BLE001 - record and continue
            r = {"trial": t, "error": "%s: %s" % (type(exc).__name__, exc)}
        summary = [s for s in summary if not (isinstance(s, dict)
                                              and s.get("trial") == t)]
        summary.append(r)
        print(json.dumps(r, ensure_ascii=False))
        sys.stdout.flush()
    with open(os.path.join(RES, "summary.json"), "w", encoding="utf-8",
              newline="\n") as fh:
        json.dump(summary, fh, ensure_ascii=False, indent=1)
    print("BATCH-DONE", len(summary))


if __name__ == "__main__":
    main()
