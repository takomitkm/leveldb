#!/usr/bin/env bash
# E37 single trial (v3): the probe build r2 ISO and a provenance record.
#   e37-run3.sh <arm> <op> <trial> <delay-ms> <name|-> <port-base> [probe-src] [iso]
# Same protocol as e37-run2.sh.  Differences: boots pe-e37b.iso (probe r2, the
# M2 arm in production order) and writes probe.txt (md5 of the probe source
# and of the ISO) into the trial directory.  An existing trial tag is refused.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; OP=${2:?op}; N=${3:?trial}; DELAY=${4:-0}
NAME=${5:--}; PB=${6:-4505}
PROBE_SRC=${7:-/d/yzd/e37-probe2-src.cpp}
ISO=${8:-pe-e37b.iso}
case "$ARM-$OP" in
  C4-publish|M2-append|M2-sst) ;;
  *) echo "unsupported arm/op $ARM/$OP"; exit 2 ;;
esac
if [ "$NAME" = "-" ]; then
  case "$OP" in
    append)  TARGET=MANIFEST-000002 ;;
    sst)     TARGET=000003.sst ;;
    publish) TARGET=CURRENT ;;
  esac
else
  TARGET=$NAME
fi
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
  echo "baseline_md5_doc=see E37-RESULTS.md (e35-base.img, E35 baseline)"
  echo "started=$(date '+%F %T')"
} > "$D/probe.txt"
VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUT="$D/vm-prerecover.img"; RVM="$D/vm-recover.img"; RLOG="$D/logvol-recover.img"
cp e35-base.img "$VM" || { echo COPY-FAIL; exit 3; }
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL" || { echo LOGCOPY-FAIL; exit 3; }
truncate -s 1G "$JRN"
ARG="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=immediate"
ARGR="E34ARM=$ARM;OP=$OP;TRIAL=$N;MODE=recover"
if [ "$NAME" != "-" ]; then
  ARG="$ARG;NAME=$NAME"
  ARGR="$ARGR;NAME=$NAME"
fi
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
cp "$CUT" "$RVM"; cp /c/Users/YiZhidi/e34log2.img "$RLOG"
OUT2=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$RVM" -Log "$JRN" -LogDisk "$RLOG" -Iso "$ISO" \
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
gzip -1 -c "$CUT" > "$D/vm-prerecover.img.gz" && rm -f "$CUT"
gzip -1 -c "$JRN" > "$D/journal.img.gz" && rm -f "$JRN"
rm -f "$VM" "$RVM" "$RLOG"
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
