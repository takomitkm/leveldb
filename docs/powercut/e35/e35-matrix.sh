#!/usr/bin/env bash
# E35 matrix: run every "arm op trial" line of an order file through
# e35-run.sh, skipping trials that already reached "==== DONE".
#   usage: e35-matrix.sh <order-file>
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?order file}
while read -r arm op n; do
  [ -n "${arm:-}" ] || continue
  case "$arm" in \#*) continue ;; esac
  d="e35-imm/$arm-imm-$n"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $op $n already done"
    continue
  fi
  rm -rf "$d"
  bash e35-run.sh "$arm" "$n" "$op"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $op $n OK"
  else
    echo "-- $arm $op $n FAILED"
  fi
done < "$ORDER"
echo "MATRIX-DONE"
