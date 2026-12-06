#!/usr/bin/env bash
# E36-T4 matrix: run "arm trial delay_ms" lines (op is always publish).
#   usage: e36-t4-matrix.sh <order-file>
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?order file}
while read -r arm n delay; do
  [ -n "${arm:-}" ] || continue
  case "$arm" in \#*) continue ;; esac
  d="e36-t4/$arm-d${delay}-$n"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm d=$delay $n already done"; continue
  fi
  rm -rf "$d"
  bash e36-t4.sh "$arm" "$n" "$delay"
  if grep -q "==== DONE" "$d/run.log" 2>/dev/null; then
    echo "-- $arm d=$delay $n OK"
  else
    echo "-- $arm d=$delay $n FAILED"
  fi
done < "$ORDER"
echo "T4-MATRIX-DONE"
