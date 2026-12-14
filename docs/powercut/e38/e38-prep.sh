#!/usr/bin/env bash
# E38 baseline: boot the E38 ISO once with MODE=prep.  The probe creates
# <data>:\e38\w0..w6 with each workload's initial state, flushes file content,
# the parent directories and (prep-only) the volume root, then stops through
# the fixed-offset trigger.  The data-disk image left behind is e38-base.img.
#   usage: e38-prep.sh [tag]
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
N=${1:-prep1}
D="e38-prep/$N"; mkdir -p "$D"
exec > "$D/prep.log" 2>&1
echo "==== E38 prep $N $(date '+%H:%M:%S.%N') ===="
VM="$D/vm.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
rm -f "$VM" "$JRN" "$LOGVOL"
# The E38 base is built on the E35 base (same E13SYS volume, C:\e35 tree kept
# for the L-arms); prep only adds C:\e38.
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL"
truncate -s 1G "$JRN"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso pe-e38.iso \
  -ArmArg "E34ARM=prep;OP=fs;TRIAL=$N;MODE=prep;NAME=00;STEP=0" \
  -Port 4701 -SerialOut "$D/serial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
RC=$?
if [ "$RC" != 0 ]; then
  echo PREP-TRIGGER-TIMEOUT
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
  exit 5
fi
sleep 2
strings -n 20 "$LOGVOL" | grep '^{"ev"' > "$D/manifest-prep.jsonl"
grep -q '"ev":"prep_result"' "$D/manifest-prep.jsonl" || { echo PREP-FAIL; exit 6; }
grep '"ev":"prep_result"' "$D/manifest-prep.jsonl" | tail -1
# The data disk is the durable baseline (prep flushed dir + volume root).
mv "$VM" e38-base.img || { echo BASELINE-FAIL; exit 7; }
gzip -1 -c "$LOGVOL" > "$D/logvol.img.gz" && rm -f "$LOGVOL" "$JRN"
sha256sum e38-base.img > e38-base.sha256
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
