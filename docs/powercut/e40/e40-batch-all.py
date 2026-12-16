"""E40 stage-6 offline batch: for every E34.2 pre-recovery image run the
transaction-chain decode and the strict pre-recovery MFT/I30 check, storing
per-trial JSON under e40/results and a run summary under e40/results/summary.json.

Reads only the archived *.img.gz; decompresses to a scratch copy that is
deleted immediately after the trial (declared discardable session temp).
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
    trials = sys.argv[1:]
    if not trials:
        trials = sorted(os.listdir(IMM))
        trials = [t for t in trials if os.path.isdir(os.path.join(IMM, t))]
    summary = []
    for t in trials:
        try:
            r = run_one(t)
        except Exception as exc:  # noqa: BLE001 - record and continue
            r = {"trial": t, "error": "%s: %s" % (type(exc).__name__, exc)}
        summary.append(r)
        print(json.dumps(r, ensure_ascii=False))
        sys.stdout.flush()
    with open(os.path.join(RES, "summary.json"), "w", encoding="utf-8",
              newline="\n") as fh:
        json.dump(summary, fh, ensure_ascii=False, indent=1)
    print("BATCH-DONE", len(summary))


if __name__ == "__main__":
    main()
