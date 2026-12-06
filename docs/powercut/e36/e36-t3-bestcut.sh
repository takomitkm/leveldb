#!/usr/bin/env bash
# E36-T3: replay one E35 C3 journal with the BEST cut (keep every entry the
# device received) instead of LAST (last FLUSH), then run the same recovery
# guest on the result.  Used to decide whether the "no CURRENT" outcome is a
# property of the device state or of the LAST cut.
#
#   usage: e36-t3.sh <trial-number> [port]      (arm is always C3/publish)
#
# Writes e36-t3/C3-imm-<n>/manifest-recover.jsonl plus the comparison page.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
N=${1:?trial}; PORT=${2:-4509}
TAG="C3-imm-$N"
D="e36-t3/$TAG"; mkdir -p "$D"
exec > "$D/run.log" 2>&1
echo "==== E36-T3 BEST cut $TAG $(date '+%H:%M:%S') ===="

SRC="e35-imm/$TAG"
[ -s "$SRC/journal.img.gz" ] || { echo NO-JOURNAL; exit 3; }
[ -s e35-base.img ] || { echo NO-BASE; exit 3; }

# 1. BEST preimage: every entry in the journal, in order.
gzip -dc "$SRC/journal.img.gz" > "$D/jrn.img" || { echo GUNZIP-FAIL; exit 4; }
cp e35-base.img "$D/best-raw.img" || { echo COPY-FAIL; exit 4; }
python e14_analyze.py replay "$D/jrn.img" "$D/best-raw.img" "$D/best.img" 1000000 | tail -2
rm -f "$D/jrn.img" "$D/best-raw.img"
[ -s "$D/best.img" ] || { echo REPLAY-FAIL; exit 5; }

# 2. Page-level comparison: the directory's index root lives in the MFT
#    record written at 0x10D000 (8 KiB); the LAST image is the saved
#    vm-prerecover.img.gz of the same trial.
gzip -dc "$SRC/vm-prerecover.img.gz" | dd bs=1 skip=$((0x10D000)) count=8192 \
    of="$D/last-mft.bin" 2>/dev/null
dd if="$D/best.img" bs=1 skip=$((0x10D000)) count=8192 of="$D/best-mft.bin" 2>/dev/null
echo "mft differs: $(cmp -s "$D/last-mft.bin" "$D/best-mft.bin" && echo no || echo yes)"

# 3. Recovery boot on the BEST image (same guest, same arms as E35).
cp "$D/best.img" "$D/rvm.img"; cp /c/Users/YiZhidi/e34log2.img "$D/rlog.img"
truncate -s 1G "$D/recover-jrn.img"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$D/rvm.img" -Log "$D/recover-jrn.img" -LogDisk "$D/rlog.img" -Iso pe-e35.iso \
  -ArmArg "E34ARM=C3;OP=publish;TRIAL=$N;MODE=recover" -Port "$PORT" \
  -SerialOut "$D/serial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -z "$PID" ] && { echo NO-PID; exit 6; }
python e34-trigger-watch.py "$D/rlog.img" 3114496 600 change \
  --kill-pid "$PID" --out "$D/kill-receipt-rec.json" > "$D/detect-rec.txt" 2>&1
RC=$?
if [ "$RC" != 0 ]; then
  echo RECOVER-TIMEOUT
  powershell.exe -NoProfile -Command "Stop-Process -Id $PID -Force -ErrorAction SilentlyContinue"
  exit 7
fi
sleep 2
strings -n 20 "$D/rlog.img" 2>/dev/null | grep '^{"ev"' > "$D/manifest-recover.jsonl"
grep -q '"ev":"recover_result"' "$D/manifest-recover.jsonl" || { echo NO-RESULT; exit 8; }
grep '"ev":"recover_result"' "$D/manifest-recover.jsonl" | tail -1
rm -f "$D/rvm.img" "$D/rlog.img" "$D/best.img" "$D/recover-jrn.img"
echo "==== DONE $(date '+%H:%M:%S') ===="