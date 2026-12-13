#!/usr/bin/env bash
# E37 single trial (v5): linked probe r5, arm L3 (a full commit shape).
#   e37-run5.sh <trial> <delay-ms> <port-base>
# Boots pe-e37e.iso.  The guest calls NewWritableFile(MANIFEST-000003),
# Append, Sync, Close, then leveldb::SetCurrentFile(env, dir, 3), back to
# back; recovery reports both files in recover_pair.  An existing trial
# tag is refused.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
N=${1:?trial}; DELAY=${2:-0}; PB=${3:-4505}
ARM=L3; OP=lcommit; NAME=MANIFEST-000003
ISO=pe-e37e.iso
PROBE_SRC=/d/yzd/e37-probe5-src.cpp
TAG="$ARM-$NAME-d${DELAY}-$N"
D="e37/$TAG"
if [ -e "$D" ]; then echo "EXISTS $D (refusing to overwrite)"; exit 9; fi
mkdir "$D" || exit 3
exec > "$D/run.log" 2>&1
echo "==== E37 arm=$ARM op=$OP name=$NAME delay=${DELAY}ms trial=$N port=$PB iso=$ISO $(date '+%H:%M:%S.%N') ===="
{
  echo "probe_src=$PROBE_SRC"
  echo "probe_md5=$(md5sum "$PROBE_SRC" | cut -d' ' -f1)"
  echo "iso=$ISO"
  echo "iso_md5=$(md5sum "$ISO" | cut -d' ' -f1)"
  echo "iso_bytes=$(stat -c %s "$ISO")"
  echo "runner=e37-run5.sh"
  echo "started=$(date '+%F %T')"
} > "$D/probe.txt"
VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUT="$D/vm-prerecover.img"; RLOG="$D/logvol-recover.img"
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL" || { echo LOGCOPY-FAIL; exit 3; }
truncate -s 1G "$JRN"
ARG="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=immediate;NAME=$NAME"
ARGR="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=recover;NAME=$NAME"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso "$ISO" \
  -ArmArg "$ARG" -Port "$PB" -SerialOut "$D/serial-trial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
echo "vm-pid=$PID"
python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --delay-ms "$DELAY" --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
RC=$?
echo "watch rc=$RC"; cat "$D/detect.txt"
if [ "$RC" != 0 ]; then
  echo TRIGGER-TIMEOUT
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
fi
sleep 2
python e14_analyze.py replay "$JRN" "$VM" "$CUT" LAST 2>&1 | tail -2
[ -s "$CUT" ] || { echo REPLAY-FAIL; exit 5; }
gzip -1 -c "$CUT" > "$D/vm-prerecover.img.gz" || { echo GZIP-FAIL; exit 6; }
rm -f "$VM"
cp /c/Users/YiZhidi/e34log2.img "$RLOG"
OUT2=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$CUT" -Log "$JRN" -LogDisk "$RLOG" -Iso "$ISO" \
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
rm -f "$CUT" "$RLOG"
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
