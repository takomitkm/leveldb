#!/usr/bin/env bash
# E36-SM matrix shard: run every <lanes>-th "arm op trial" line of an order
# file.  Each shard is one parallel lane with its own monitor-port base.
#   usage: e36-sm-matrix.sh <order-file> <lane> <lanes> <port-base>
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?order file}; LANE=${2:?lane}; LANES=${3:?lanes}; PB=${4:?port base}
i=0
while read -r arm op n; do
  [ -n "${arm:-}" ] || continue
  case "$arm" in \#*) continue ;; esac
  idx=$i
  i=$((i + 1))
  if [ $((idx % LANES)) -ne "$LANE" ]; then
    continue
  fi
  d="e36-sm/$arm-imm-$n"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $op $n already done"
    continue
  fi
  rm -rf "$d"
  bash e36-sm.sh "$arm" "$n" "$op" "$PB"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $op $n OK"
  else
    echo "-- $arm $op $n FAILED"
  fi
done < "$ORDER"
echo "SM-LANE-$LANE-DONE"
