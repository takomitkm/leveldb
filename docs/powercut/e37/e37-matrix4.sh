#!/usr/bin/env bash
# E37 matrix v4 (linked probe r3): four QEMU lanes pull trials from one queue.
#   lane ports: 4640 / 4650 / 4660 / 4670 (+2 for each recovery boot)
#   runner:     e37-run4.sh (pe-e37c.iso)
# Groups: L1 append (NAME=2) 100..129, L2 replace CURRENT 100..129,
#         L1 new MANIFEST-000003 (NAME=3) 100..109, L2 brand-new XURRENT
#         100..109.  The first ten cycles cover all four groups, so an
#         interrupted run leaves every group with similar coverage.
#
# A rerun cannot touch earlier results: the guard file refuses a second start
# and e37-run4.sh refuses an existing trial tag.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
G=e37-matrix4.guard
LOCK=e37-matrix4.lock
Q=e37-matrix4-queue.txt
if [ -e "$G" ]; then echo "ALREADY-RAN ($G exists)"; exit 9; fi
date '+%F %T' > "$G"
: > "$Q"
for i in $(seq 100 129); do
  echo "L1 lsync 0 2 $i" >> "$Q"
  echo "L2 lpub 0 CURRENT $i" >> "$Q"
  [ "$i" -le 109 ] && echo "L1 lsync 0 3 $i" >> "$Q"
  [ "$i" -le 109 ] && echo "L2 lpub 0 XURRENT $i" >> "$Q"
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
    bash ./e37-run4.sh "$ARM" "$OP" "$N" "$DELAY" "$NAME" "$PB"
    echo "END   lane=$PB $ARM $OP $NAME d$DELAY n$N rc=$? $(date '+%H:%M:%S')"
  done
}
for pb in 4640 4650 4660 4670; do lane "$pb" & done
wait
echo "MATRIX4_DONE $(date '+%F %T') queue-left=$(wc -l < "$Q")"
