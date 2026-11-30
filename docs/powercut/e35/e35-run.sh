#!/usr/bin/env bash
# E35 single trial: launch -> kill on the fixed-offset trigger -> replay to
# the last FLUSH barrier -> recovery boot (Windows' own replay) -> collect.
#   usage: e35-run.sh <arm> <trial> <op> <name> [content]
#     arm      A | B | M | W
#     op       sst | append | publish
#     name     000003.sst | MANIFEST-000002 | CURRENT
#     content  publish only (default MANIFEST-000003)
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; N=${2:?trial}; OP=${3:?op}; NAME=${4:?name}
CONTENT=${5:-MANIFEST-000003}
TAG="$ARM-imm-$N"
D="e35-imm/$TAG"; mkdir -p "$D"
exec > "$D/run.log" 2>&1
echo "==== E35 arm=$ARM op=$OP name=$NAME trial=$N $(date '+%H:%M:%S.%N') ===="

VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUT="$D/vm-prerecover.img"; RVM="$D/vm-recover.img"; RLOG="$D/logvol-recover.img"
rm -f "$VM" "$JRN" "$LOGVOL" "$CUT" "$RVM" "$RLOG"
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL"
truncate -s 1G "$JRN"

ARG="E34ARM=$ARM;OP=$OP;REL=e35/db;NAME=$NAME;CONTENT=$CONTENT;TRIAL=$N;MODE=immediate"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso pe-e35.iso \
  -ArmArg "$ARG" -Port 4505 -SerialOut "$D/serial-trial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
echo "vm-pid=$PID"

python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
RC=$?
echo "watch rc=$RC"
cat "$D/detect.txt"
if [ "$RC" != 0 ]; then
  echo "TRIGGER-TIMEOUT"
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
fi
sleep 2

# journal replay to the last FLUSH barrier (the power-cut image)
python e14_analyze.py replay "$JRN" "$VM" "$CUT" LAST 2>&1 | tail -2
[ -s "$CUT" ] || { echo REPLAY-FAIL; exit 5; }

# Recovery boot: Windows' own NTFS replay; the probe reports content + sig.
cp "$CUT" "$RVM"; cp /c/Users/YiZhidi/e34log2.img "$RLOG"
OUT2=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$RVM" -Log "$JRN" -LogDisk "$RLOG" -Iso pe-e35.iso \
  -ArmArg "E34ARM=$ARM;OP=$OP;REL=e35/db;NAME=$NAME;CONTENT=$CONTENT;TRIAL=$N;MODE=recover" \
  -Port 4507 -SerialOut "$D/serial-recover.log" 2>&1)
PID2=$(printf '%s' "$OUT2" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
if [ -n "$PID2" ]; then
  python e34-trigger-watch.py "$RLOG" 3114496 600 change \
    --kill-pid "$PID2" --out "$D/kill-receipt-rec.json" \
    > "$D/detect-rec.txt" 2>&1 || echo "recover trigger timeout"
  sleep 2
fi

strings -n 20 "$LOGVOL" 2>/dev/null | grep '^{"ev"' > "$D/manifest-trial.jsonl"
strings -n 20 "$RLOG"   2>/dev/null | grep '^{"ev"' > "$D/manifest-recover.jsonl"
gzip -1 -c "$CUT" > "$D/vm-prerecover.img.gz" && rm -f "$CUT"
gzip -1 -c "$JRN" > "$D/journal.img.gz" && rm -f "$JRN"
rm -f "$VM" "$RVM" "$RLOG"
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
