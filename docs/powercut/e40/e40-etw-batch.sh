#!/usr/bin/env bash
# E40 stage-6: same-trial ETW batch on the school rig.
#
# For each (arm, workload) runs one immediate-crash trial on the rig with an
# ISO whose \e13pe.exe is the statically linked ETW-enabled e40-probe.exe,
# cuts power at the trigger token, then extracts the guest ETL + manifest from
# the FAT32 E34LOG volume and correlates them to a STRICT_PASS /
# BARRIER_UNPROVEN verdict.  E34.2 evidence is never overwritten.
#
# Prereqs on the rig:
#   - pe-e40-static.iso  (built via e40-build-iso.sh + e40-isopatch.py)
#   - e34-base.img, C:\Users\YiZhidi\e34log2.img (preformatted E34LOG FAT32)
#   - e34-launch2.ps1, e34-trigger-watch.py, e40/e40-fat-extract.py,
#     e40/e40-guest-correlate.py
#
# Usage: e40-etw-batch.sh [port-base] [arms] [trial-start]
#   e40-etw-batch.sh 4840 "B C" 100
#
# The target RCRD page physical offset (2148016128 = $LogFile page 2) is
# constant across these trials (same base image); recompute with
# e40-etw-correlate.py if the base image changes.
set -uo pipefail
T=${E40_TASK:-/d/yzd/leveldb-e2e-yhPf93BW}
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
OUT="e40/etw-trials"; mkdir -p "$OUT"
ISO=${E40_ISO:-pe-e40-static.iso}
BASE=${E40_BASE:-e34-base.img}
LOGVOL_SRC=${E40_LOGVOL_SRC:-/c/Users/YiZhidi/e34log2.img}
OFFSET=${E40_PAGE_OFFSET:-2148016128}
PB=${1:-4840}
ARMS=${2:-"B C"}
NSTART=${3:-100}
port=$PB
n=$NSTART
for arm in $ARMS; do
  for w in 0 2 3 4 5 6; do
    trial="$n"; n=$((n+1))
    TAG="$arm-$w-$trial"
    D="$OUT/$TAG"; mkdir -p "$D"
    echo "=== START $TAG $(date '+%H:%M:%S')"
    VM="$D/vm.img"; JRN="$D/journal.img"; LOG="$D/logvol.img"
    cp "$BASE" "$VM" || { echo COPY-FAIL; continue; }
    cp "$LOGVOL_SRC" "$LOG" || { echo LOGCOPY-FAIL; continue; }
    truncate -s 4G "$JRN" || { echo TRUNC-FAIL; continue; }
    ARG="E34ARM=$arm;OP=create;TOPO=large;TRIAL=$trial;MODE=immediate;NAME=$w$trial"
    O=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
       -Disk "$VM" -Log "$JRN" -LogDisk "$LOG" -Iso "$ISO" \
       -ArmArg "$ARG" -Port "$port" -SerialOut "$D/serial.log" 2>&1)
    PID=$(printf '%s' "$O" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
    [ -n "$PID" ] || { echo "NO-PID $O"; port=$((port+2)); continue; }
    python e34-trigger-watch.py "$LOG" 3114496 600 token \
      --kill-pid "$PID" --delay-ms 0 --out "$D/kill.json" \
      > "$D/detect.txt" 2>&1 || echo "TRIGGER-TIMEOUT $TAG"
    sleep 2
    # Extract ETL + manifest (FAT32 short names).
    python e40/e40-fat-extract.py --image "$LOG" --name E40.ETL \
      --out "$D/guest.etl" > "$D/extract.log" 2>&1
    python e40/e40-fat-extract.py --image "$LOG" --name MANIFE~1.JSO \
      --out "$D/manifest.jsonl" >> "$D/extract.log" 2>&1
    if [ -s "$D/guest.etl" ] && [ -s "$D/manifest.jsonl" ]; then
      powershell.exe -NoProfile -Command "tracerpt '$D/guest.etl' -o '$D/guest.csv' -of CSV" \
        > "$D/tracerpt.log" 2>&1
      python e40/e40-guest-correlate.py --csv "$D/guest.csv" \
        --manifest "$D/manifest.jsonl" --offset "$OFFSET" --page 2 \
        --out "$D/corr.json" > "$D/corr.txt" 2>&1 || true
      cat "$D/corr.txt"
    fi
    rm -f "$VM" "$JRN" "$LOG"
    port=$((port+2))
    echo "=== END $TAG $(date '+%H:%M:%S')"
  done
done
echo "ETW-BATCH-DONE"
