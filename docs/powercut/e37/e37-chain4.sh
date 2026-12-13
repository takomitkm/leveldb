#!/usr/bin/env bash
# Start matrix v4 (linked probe r4) as soon as the previous matrix has
# finished, so the rig never runs more than four QEMU lanes at once.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
for i in $(seq 1 720); do
  grep -q '^MATRIX3_DONE' /d/yzd/e37-matrix3.log 2>/dev/null && break
  sleep 20
done
grep -q '^MATRIX3_DONE' /d/yzd/e37-matrix3.log 2>/dev/null || { echo CHAIN_TIMEOUT; exit 4; }
echo "CHAIN_START $(date '+%F %T')"
exec bash ./e37-matrix4.sh
