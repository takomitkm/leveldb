#!/usr/bin/env bash
# E38 matrix: one lane reads a pre-split order file and runs each trial with
# e38-run.sh.  Lines are "<ARM> <WIDX> <CUT> <STEP> <trial>"; splitting is done
# once by e38-matrix-split.py (round-robin) so no cross-process queue lock is
# needed - a shared mutable queue caused lanes to race over the same line.
# A guard file refuses a rerun; completed trial dirs are refused by e38-run.sh
# (dir exists -> exit 9), so a resumed lane can skip them with --skip-done.
#   usage: e38-matrix.sh <lane-order-file> <lane> <port-base> [--skip-done]
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?lane-order-file}; LANE=${2:-0}; PB=${3:-4700}; SKIP=${4:-}
G="e38-matrix.lane${LANE}.guard"
if [ -e "$G" ]; then echo "ALREADY-RAN ($G)"; exit 9; fi
: > "$G"
echo "LANE=$LANE order=$ORDER port=$PB trials=$(wc -l < "$ORDER") $(date '+%F %T')"
while read -r ARM WIDX CUT STEP N; do
  [ -z "$ARM" ] && continue
  TAG="E38-$ARM-w${WIDX}s${STEP}c${CUT}-$N"
  if [ "$SKIP" = "--skip-done" ] && [ -d "e38/$TAG" ]; then
    echo "SKIP-DONE $TAG $(date '+%H:%M:%S')"
    continue
  fi
  echo "START lane=$LANE $ARM w$WIDX c$CUT s$STEP n$N $(date '+%H:%M:%S')"
  bash ./e38-run.sh "$ARM" "$WIDX" "$CUT" "$STEP" "$N" "$PB"
  echo "END   lane=$LANE rc=$? $(date '+%H:%M:%S')"
done < "$ORDER"
echo "MATRIX lane=$LANE finished $(date '+%F %T')"
