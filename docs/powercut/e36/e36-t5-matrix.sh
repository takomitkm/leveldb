#!/usr/bin/env bash
# E36-T5 matrix: run "arm name trial" lines (op is always publish).
#   usage: e36-t5-matrix.sh <order-file>
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?order file}
while read -r arm name n; do
  [ -n "${arm:-}" ] || continue
  case "$arm" in \#*) continue ;; esac
  d="e36-t5/$arm-$name-$n"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $name $n already done"; continue
  fi
  rm -rf "$d"
  bash e36-t5.sh "$arm" "$n" "$name"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm $name $n OK"
  else
    echo "-- $arm $name $n FAILED"
  fi
done < "$ORDER"
echo "T5-MATRIX-DONE"
