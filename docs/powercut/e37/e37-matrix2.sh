#!/usr/bin/env bash
# E37 matrix v2: four QEMU lanes pull trials from one shared queue.
#   lane ports: 4640 / 4650 / 4660 / 4670 (+2 for each recovery boot)
# Queue order is round-robin over the three groups, so an interrupted run
# leaves similar coverage in every group instead of finishing one first.
#
# A rerun cannot touch earlier results: the guard file refuses a second start
# and e37-run2.sh refuses an existing trial tag.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
G=e37-matrix2.guard
LOCK=e37-matrix2.lock
Q=e37-matrix2-queue.txt
if [ -e "$G" ]; then echo "ALREADY-RAN ($G exists)"; exit 9; fi
date '+%F %T' > "$G"
: > "$Q"
# groups: M2 append 10..39, M2 new MANIFEST-000003 10..39, C4 CURRENT d0 10..35
for i in $(seq 10 39); do
  echo "M2 append 0 - $i" >> "$Q"
  echo "M2 sst 0 MANIFEST-000003 $i" >> "$Q"
  [ "$i" -le 35 ] && echo "C4 publish 0 CURRENT $i" >> "$Q"
done
echo "QUEUE $(wc -l < "$Q") trials $(date '+%F %T')"

lane() {
  local PB=$1 item tries ARM OP DELAY NAME N
  while :; do
    item=""
    tries=0
    while ! mkdir "$LOCK" 2>/dev/null; do
      # a lane killed inside the critical section leaves the lock behind
      tries=$((tries + 1))
      [ "$tries" -ge 60 ] && { rmdir "$LOCK" 2>/dev/null; tries=0; }
      sleep 1
    done
    if [ -s "$Q" ]; then
      item=$(head -n 1 "$Q")
      sed -i '1d' "$Q"
    fi
    rmdir "$LOCK"
    [ -z "$item" ] && break
    set -- $item; ARM=$1; OP=$2; DELAY=$3; NAME=$4; N=$5
    echo "START lane=$PB $ARM $OP $NAME d$DELAY n$N $(date '+%H:%M:%S')"
    bash ./e37-run2.sh "$ARM" "$OP" "$N" "$DELAY" "$NAME" "$PB"
    echo "END   lane=$PB $ARM $OP $NAME d$DELAY n$N rc=$? $(date '+%H:%M:%S')"
  done
}
for pb in 4640 4650 4660 4670; do lane "$pb" & done
wait
echo "MATRIX2_DONE $(date '+%F %T') queue-left=$(wc -l < "$Q")"
