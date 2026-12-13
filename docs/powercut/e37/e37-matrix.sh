#!/usr/bin/env bash
# E37 pilot matrix. Each arm/target/delay gets its own numbered trials.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
cd "$T" || exit 2
B=/d/yzd/MSYS2/usr/bin/bash.exe
for spec in \
  "C4 CURRENT 0 1 2 3" "C4 CURRENT 100 1 2 3" "C4 CURRENT 1000 1 2 3" \
  "C4 XURRENT 0 1 2 3" "C4 XURRENT 100 1 2 3" "C4 XURRENT 1000 1 2 3" \
  "M2 append 0 1 2 3"; do
  set -- $spec; ARM=$1; NAME=$2; DELAY=$3; shift 3
  for n in "$@"; do
    echo "START $ARM $NAME d$DELAY n$n $(date '+%H:%M:%S')"
    "$B" -lc "cd /d/yzd/leveldb-e2e-yhPf93BW && bash ./e37-run.sh '$ARM' '$n' '$NAME' '$DELAY'"
    echo "END $ARM $NAME d$DELAY n$n rc=$? $(date '+%H:%M:%S')"
  done
done
echo MATRIX_DONE
