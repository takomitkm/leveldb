#!/usr/bin/env bash
# E38 matrix: a shared queue over N lanes; each line is one trial
#   "<ARM> <WIDX> <CUT> <STEP> <trial> <portbase>".
# A guard file refuses a rerun; a mkdir lock serialises queue pops.  Completed
# trial dirs are refused by e38-run.sh.  Run one matrix per arm family.
#   usage: e38-matrix.sh <order-file> <lane> <lanes> <port-base>
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
ORDER=${1:?order-file}; LANE=${2:-0}; LANES=${3:-1}; PB0=${4:-4700}
G="e38-matrix.$LANE.guard"; LOCK="e38-matrix.$LANE.lock"
PB=$((PB0 + LANE * 10))
if [ -e "$G" ]; then echo "ALREADY-RAN ($G)"; exit 9; fi
: > "$G"
lane() {
  local idx=0 ARM WIDX CUT STEP N item tries
  while :; do
    item=""; tries=0
    while ! mkdir "$LOCK" 2>/dev/null; do
      tries=$((tries+1)); [ "$tries" -ge 60 ] && { rm -rf "$LOCK" 2>/dev/null; tries=0; }
      sleep 1
    done
    if [ -s "$ORDER" ]; then item=$(sed -n "$((idx+1))p" "$ORDER"); fi
    rmdir "$LOCK"
    idx=$((idx+1))
    [ -z "$item" ] && break
    # skip lines not owned by this lane (round-robin by index)
    if [ $((idx % LANES)) -ne "$LANE" ]; then continue; fi
    set -- $item
    ARM=$1; WIDX=$2; CUT=$3; STEP=$4; N=$5
    echo "START lane=$LANE $ARM w$WIDX c$CUT s$STEP n$N $(date '+%H:%M:%S')"
    bash ./e38-run.sh "$ARM" "$WIDX" "$CUT" "$STEP" "$N" "$PB"
    echo "END   lane=$LANE $ARM w$WIDX c$CUT s$STEP n$N rc=$? $(date '+%H:%M:%S')"
  done
  echo "LANE_DONE $LANE $(date '+%F %T')"
}
lane
echo "MATRIX lane=$LANE finished $(date '+%F %T')"
