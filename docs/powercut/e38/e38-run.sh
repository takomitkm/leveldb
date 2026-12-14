#!/usr/bin/env bash
# E38 single trial: linked probe (e38probe.exe in pe-e38.iso), fs-order arm.
#   e38-run.sh <ARM> <WIDX> <CUT> <STEP> <trial> <port-base>
# WIDX is 0..6 (workload), CUT is the sub-operation (0..8) to crash after,
# STEP is which step of the workload to cut in (default 0).  Runs steps
# 0..STEP-1 fully, then subs 0..CUT of step STEP; the host kills QEMU once the
# trigger lands (after the last sub returned).  Recovery boot runs Verify().
# Requires e38-base.img (from e38-prep.sh).
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; WIDX=${2:?0-6}; CUT=${3:?0-8}; STEP=${4:-0}; N=${5:?trial}; PB=${6:-4700}
ISO=pe-e38.iso
PROBE_SRC=/d/yzd/e38-probe-src.cpp
NAME2="${WIDX}${CUT}"          # probe reads NAME as two digits: workload+cut
TAG="E38-$ARM-w${WIDX}s${STEP}c${CUT}-$N"
D="e38/$TAG"
if [ -e "$D" ]; then echo "EXISTS $D (refusing to overwrite)"; exit 9; fi
mkdir -p "$D" || exit 3
exec > "$D/run.log" 2>&1
echo "==== E38 arm=$ARM w=$WIDX step=$STEP cut=$CUT trial=$N port=$PB $(date '+%H:%M:%S.%N') ===="
{
  echo "probe_src=$PROBE_SRC"
  echo "probe_md5=$(md5sum "$PROBE_SRC" | cut -d' ' -f1)"
  echo "iso=$ISO"
  echo "iso_md5=$(md5sum "$ISO" | cut -d' ' -f1)"
  echo "iso_bytes=$(stat -c %s "$ISO")"
  echo "base=e38-base.img"
  echo "base_md5=$(md5sum e38-base.img | cut -d' ' -f1)"
  echo "runner=e38-run.sh"
  echo "arm=$ARM workload=$WIDX step=$STEP cut=$CUT trial=$N"
  echo "started=$(date '+%F %T')"
} > "$D/probe.txt"
VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUTIMG="$D/vm-prerecover.img"; RLOG="$D/logvol-recover.img"
cp e38-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL" || { echo LOGCOPY-FAIL; exit 3; }
truncate -s 1G "$JRN"
ARG="E34ARM=$ARM;OP=fs;TRIAL=$N;MODE=immediate;NAME=$NAME2;STEP=$STEP"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso "$ISO" \
  -ArmArg "$ARG" -Port "$PB" -SerialOut "$D/serial-trial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
echo "vm-pid=$PID"
python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --delay-ms 0 --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
RC=$?
echo "watch rc=$RC"; cat "$D/detect.txt"
if [ "$RC" != 0 ]; then
  echo TRIGGER-TIMEOUT
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
fi
sleep 2
python e14_analyze.py replay "$JRN" "$VM" "$CUTIMG" LAST 2>&1 | tail -2
[ -s "$CUTIMG" ] || { echo REPLAY-FAIL; exit 5; }
gzip -1 -c "$CUTIMG" > "$D/vm-prerecover.img.gz" || { echo GZIP-FAIL; exit 6; }
rm -f "$VM"
cp /c/Users/YiZhidi/e34log2.img "$RLOG"
ARGR="E34ARM=$ARM;OP=fs;TRIAL=$N;MODE=recover;NAME=$NAME2;STEP=$STEP"
OUT2=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$CUTIMG" -Log "$JRN" -LogDisk "$RLOG" -Iso "$ISO" \
  -ArmArg "$ARGR" -Port "$((PB+2))" -SerialOut "$D/serial-recover.log" 2>&1)
PID2=$(printf '%s' "$OUT2" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
if [ -n "$PID2" ]; then
  python e34-trigger-watch.py "$RLOG" 3114496 600 change \
    --kill-pid "$PID2" --out "$D/kill-receipt-rec.json" \
    > "$D/detect-rec.txt" 2>&1 || echo "recover trigger timeout"
  sleep 2
fi
strings -n 20 "$LOGVOL" 2>/dev/null | grep '^{"ev"' > "$D/manifest-trial.jsonl"
strings -n 20 "$RLOG" 2>/dev/null | grep '^{"ev"' > "$D/manifest-recover.jsonl"
gzip -1 -c "$JRN" > "$D/journal.img.gz" && rm -f "$JRN"
rm -f "$CUTIMG" "$RLOG"
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
