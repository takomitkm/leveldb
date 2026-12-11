#!/usr/bin/env bash
# E36-SM decoder pass: decode the pre-recovery $LogFile of selected trials.
#   usage: e36-sm-decode-matrix.sh <order-file>
#     order line: <tag> <frs>    (S arms: frs=40 for 000003.sst,
#                                 M arms: frs=38 for MANIFEST-000002)
# Writes decode.json next to each trial's manifests and prints a summary.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ORDER=${1:?order file}
while read -r tag frs; do
  [ -n "${tag:-}" ] || continue
  case "$tag" in \#*) continue ;; esac
  if [ ! -f "e36-sm/$tag/vm-prerecover.img.gz" ]; then
    echo "-- $tag MISSING-PREIMAGE"; continue
  fi
  echo "== $tag frs=$frs"
  python e36-sm-decode.py --trial-dir "e36-sm/$tag" --frs "$frs" \
    --e34-dir e36-analysis/e34 \
    --out "e36-sm/$tag/decode.json" || echo "-- $tag DECODE-FAILED"
done < "$ORDER"
echo "SM-DECODE-DONE"