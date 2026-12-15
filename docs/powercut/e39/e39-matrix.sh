#!/usr/bin/env bash
# E39 matrix lane runner: reads a pre-split lane order file and runs each
# trial with e39-run.sh, collecting a per-lane tally of ok/fail/skip so a
# failed trial cannot hide behind a "finished" line (audit A3/A6).
# A guard file refuses a rerun; completed trials are skipped with --skip-done
# (based on status.json status==OK, audit A7).
#   usage: e39-matrix.sh <lane-order-file> <lane> <port-base> [--skip-done]
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?lane-order-file}; LANE=${2:-0}; PB=${3:-4800}; SKIP=${4:-}
G="e39-matrix.lane${LANE}.guard"
if [ -e "$G" ]; then echo "ALREADY-RAN ($G)"; exit 9; fi
: > "$G"
ok=0; failed=0; skipped=0; total=0
echo "LANE=$LANE order=$ORDER port=$PB trials=$(wc -l < "$ORDER") $(date '+%F %T')"
while read -r ARM WIDX CUT STEP N; do
  [ -z "${ARM:-}" ] && continue
  total=$((total+1))
  TAG="E39-$ARM-w${WIDX}s${STEP}c${CUT}-$N"
  if [ "$SKIP" = "--skip-done" ] && [ -f "e39/$TAG/status.json" ] \
     && grep -q '"status":"OK"' "e39/$TAG/status.json" 2>/dev/null; then
    echo "SKIP-DONE $TAG"; skipped=$((skipped+1)); continue
  fi
  echo "START lane=$LANE $ARM w$WIDX c$CUT s$STEP n$N $(date '+%H:%M:%S')"
  bash ./e39-run.sh "$ARM" "$WIDX" "$CUT" "$STEP" "$N" "$PB"
  rc=$?
  echo "END   lane=$LANE rc=$rc $(date '+%H:%M:%S')"
  if [ "$rc" = 0 ]; then ok=$((ok+1)); else failed=$((failed+1)); fi
done < "$ORDER"
echo "LANE-TALLY lane=$LANE total=$total ok=$ok failed=$failed skipped=$skipped"
if [ "$failed" -gt 0 ]; then
  echo "MATRIX lane=$LANE FAILED ($failed trials) $(date '+%F %T')"
  exit 1
fi
echo "MATRIX lane=$LANE finished OK $(date '+%F %T')"
