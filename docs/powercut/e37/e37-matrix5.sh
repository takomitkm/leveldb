#!/usr/bin/env bash
# E37 matrix v5: 30 L3 trials over four lanes, one shared queue, duel
# guard/lock refuse a rerun.  N=200..229.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
G=e37-matrix5.guard; LOCK=e37-matrix5.lock; Q=e37-matrix5-queue.txt
if [ -e "$G" ]; then echo "ALREADY-RAN ($G exists)"; exit 9; fi
date '+%F %T' > "$G"; : > "$Q"
for i in $(seq 200 229); do echo "0 $i" >> "$Q"; done
echo "QUEUE $(wc -l < "$Q") trials $(date '+%F %T')"
lane() {
  local PB=$1 item tries N DELAY
  while :; do
    item=""; tries=0
    while ! mkdir "$LOCK" 2>/dev/null; do
      tries=$((tries + 1)); [ "$tries" -ge 60 ] && { rmdir "$LOCK" 2>/dev/null; tries=0; }
      sleep 1
    done
    if [ -s "$Q" ]; then item=$(head -n 1 "$Q"); sed -i '1d' "$Q"; fi
    rmdir "$LOCK"
    [ -z "$item" ] && break
    set -- $item; DELAY=$1; N=$2
    echo "START lane=$PB L3 d$DELAY n$N $(date '+%H:%M:%S')"
    bash ./e37-run5.sh "$N" "$DELAY" "$PB"
    echo "END   lane=$PB L3 d$DELAY n$N rc=$? $(date '+%H:%M:%S')"
  done
}
for pb in 4640 4650 4660 4670; do lane "$pb" & done
wait
echo "MATRIX5_DONE $(date '+%F %T') queue-left=$(wc -l < "$Q")"
