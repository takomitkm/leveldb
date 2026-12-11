#!/usr/bin/env bash
# E36-SM single trial: E35 runner with a per-lane monitor port.
#   usage: e36-sm.sh <arm> <trial> <op> <port-base>
#     arm  S0 | S1 (op sst) | M0 | M1 (op append)
# The trial/recover QEMU instances get ports <port-base> and <port-base>+2 so
# several lanes can coexist on one host.  Everything else (dirs, images, the
# watcher) is already per-trial.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; N=${2:?trial}; OP=${3:?op}; PB=${4:-4600}
TAG="$ARM-imm-$N"
D="e36-sm/$TAG"; mkdir -p "$D"
exec > "$D/run.log" 2>&1
echo "==== E36-SM arm=$ARM op=$OP trial=$N port=$PB $(date '+%H:%M:%S.%N') ===="

VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUT="$D/vm-prerecover.img"; RVM="$D/vm-recover.img"; RLOG="$D/logvol-recover.img"
rm -f "$VM" "$JRN" "$LOGVOL" "$CUT" "$RVM" "$RLOG"
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL"
truncate -s 1G "$JRN"

ARG="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=immediate"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso pe-e35.iso \
  -ArmArg "$ARG" -Port "$PB" -SerialOut "$D/serial-trial.log" 2>&1)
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
  -ArmArg "E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=recover" \
  -Port "$((PB+2))" -SerialOut "$D/serial-recover.log" 2>&1)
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
