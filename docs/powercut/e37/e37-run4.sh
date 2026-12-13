#!/usr/bin/env bash
# E37 single trial (v4): the linked probe and a lighter I/O path.
#   e37-run4.sh <arm> <op> <trial> <delay-ms> <name|-> <port-base> [probe-src] [iso]
#     L1 lsync  NAME 2 = append to MANIFEST-000002, 3 = new MANIFEST-000003
#     L2 lpub   NAME CURRENT (replace) or XURRENT (brand-new name)
# Differences from v3:
#   * pe-e37d.iso carries probe r4, which links this repository's own Windows
#     env and calls SetCurrentFile() / WritableFile::Sync() directly;
#   * the pre-crash image is archived (gzip) BEFORE the recovery boot, and the
#     recovery boot then runs on that same image instead of on a byte-for-byte
#     second copy.  The archived image is therefore identical to what the
#     earlier runners archived.
# An existing trial tag is refused.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; OP=${2:?op}; N=${3:?trial}; DELAY=${4:-0}
NAME=${5:--}; PB=${6:-4505}
PROBE_SRC=${7:-/d/yzd/e37-probe4-src.cpp}
ISO=${8:-pe-e37d.iso}
case "$ARM-$OP-$NAME" in
  L1-lsync-2|L1-lsync-3|L2-lpub-CURRENT|L2-lpub-XURRENT) ;;
  *) echo "unsupported arm/op/name $ARM/$OP/$NAME"; exit 2 ;;
esac
case "$ARM-$OP-$NAME" in
  L1-lsync-2) TARGET=MANIFEST-000002 ;;
  L1-lsync-3) TARGET=MANIFEST-000003 ;;
  *) TARGET=$NAME ;;
esac
TAG="$ARM-$TARGET-d${DELAY}-$N"
D="e37/$TAG"
if [ -e "$D" ]; then echo "EXISTS $D (refusing to overwrite)"; exit 9; fi
mkdir "$D" || exit 3
exec > "$D/run.log" 2>&1
echo "==== E37 arm=$ARM op=$OP name=$TARGET delay=${DELAY}ms trial=$N port=$PB iso=$ISO $(date '+%H:%M:%S.%N') ===="
{
  echo "probe_src=$PROBE_SRC"
  echo "probe_md5=$(md5sum "$PROBE_SRC" | cut -d' ' -f1)"
  echo "iso=$ISO"
  echo "iso_md5=$(md5sum "$ISO" | cut -d' ' -f1)"
  echo "iso_bytes=$(stat -c %s "$ISO")"
  echo "runner=e37-run4.sh"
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
# archive first: the recovery boot below writes to this image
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
