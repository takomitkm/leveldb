#!/usr/bin/env bash
# E36-T4 single trial: E35 runner plus a configurable delay between the
# guest's trigger write (right after the API returns) and the host kill.
#   usage: e36-t4.sh <arm> <trial> <delay_ms>
#     arm  C2 | C3 (publish only)
#     delay_ms  0 | 10 | 100 | 1000
# The delay lets the guest keep running after the API returned, so this models
# "crash N ms after return" and must never be pooled with E35's 0 ms arms.
# The target name and the /e35/db directory are derived by the probe from the
# op, so the SMBIOS serial stays short (it is capped near 64 bytes and a
# truncated string would silently drop MODE=immediate).
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; N=${2:?trial}; DELAY=${3:?delay-ms}
OP=publish
TAG="$ARM-d${DELAY}-$N"
D="e36-t4/$TAG"; mkdir -p "$D"
exec > "$D/run.log" 2>&1
echo "==== E36-T4 arm=$ARM delay=${DELAY}ms trial=$N $(date '+%H:%M:%S.%N') ===="

VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUT="$D/vm-prerecover.img"; RVM="$D/vm-recover.img"; RLOG="$D/logvol-recover.img"
rm -f "$VM" "$JRN" "$LOGVOL" "$CUT" "$RVM" "$RLOG"
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL"
truncate -s 1G "$JRN"

ARG="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=immediate"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso pe-e35.iso \
  -ArmArg "$ARG" -Port 4505 -SerialOut "$D/serial-trial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 4; }
echo "vm-pid=$PID"

python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --delay-ms "$DELAY" --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1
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
  -ArmArg "E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=recover" \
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
