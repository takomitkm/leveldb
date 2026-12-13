#!/usr/bin/env bash
# Prove that a sparse copy of the baseline is byte-identical to the baseline,
# and report how many bytes it actually occupies.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
S=e37-sparse-check.img
if [ -e "$S" ]; then echo "CHECK_FILE_EXISTS $S"; exit 3; fi
start=$(date +%s)
cp --sparse=always e35-base.img "$S" || { echo COPY_FAIL; exit 4; }
echo "copy_seconds=$(( $(date +%s) - start ))"
if cmp e35-base.img "$S"; then echo "SPARSE_COPY_IDENTICAL"; else echo "SPARSE_COPY_DIFFERS"; fi
echo "apparent=$(stat -c %s "$S") allocated=$(du -B1 "$S" | cut -f1)"
