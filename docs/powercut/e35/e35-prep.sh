#!/usr/bin/env bash
# E35 baseline: boot the E35 ISO once with MODE=prep, which creates /e35/db
# with MANIFEST-000002 and CURRENT (both flushed, plus a parent-dir and
# volume-root flush), then stops the guest through the fixed-offset trigger.
# The data-disk image left behind is the baseline every trial copies.
#   usage: e35-prep.sh [trial-tag]
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
N=${1:-prep1}
D="e35-prep/$N"; mkdir -p "$D"
exec > "$D/prep.log" 2>&1
echo "==== E35 prep $N $(date '+%H:%M:%S.%N') ===="

VM="$D/vm.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
rm -f "$VM" "$JRN" "$LOGVOL"
cp e34-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL"
truncate -s 1G "$JRN"

OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso pe-e35.iso \
  -ArmArg "E34ARM=prep;OP=prep;TRIAL=$N;MODE=prep" \
  -Port 4503 -SerialOut "$D/serial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
RC=$?
if [ "$RC" != 0 ]; then
  # A timed-out guest must not be left running: it keeps the ISO and the
  # disk images open, so the next upload/rename fails with a sharing error.
  echo PREP-TRIGGER-TIMEOUT
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
  exit 5
fi
sleep 2
strings -n 20 "$LOGVOL" | grep '^{"ev"' > "$D/manifest-prep.jsonl"
grep -q '"ev":"prep_result"' "$D/manifest-prep.jsonl" || { echo PREP-FAIL; exit 6; }
grep '"ev":"prep_result"' "$D/manifest-prep.jsonl" | tail -1

# The data disk is the durable baseline: no replay, the flush already
# happened and the kill only drops page-cache writes we did not request.
mv "$VM" e35-base.img || { echo BASELINE-FAIL; exit 7; }
gzip -1 -c "$LOGVOL" > "$D/logvol.img.gz" && rm -f "$LOGVOL" "$JRN"
sha256sum e35-base.img > e35-base.sha256
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
