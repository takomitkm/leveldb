#!/usr/bin/env bash
# Fetch only text evidence from each completed E37 trial (no images).
set -uo pipefail
RIG=school-guest
BASE=D:/yzd/leveldb-e2e-yhPf93BW/e37
LOCAL=/tmp/e37-text
mkdir -p "$LOCAL"
list=$(ssh -o BatchMode=yes -o ConnectTimeout=10 "$RIG" "cd /d D:\yzd\leveldb-e2e-yhPf93BW\e37 && dir /b" | tr -d '\r')
for t in $list; do
  d="$LOCAL/$t"; mkdir -p "$d"
  for f in manifest-trial.jsonl manifest-recover.jsonl run.log detect.txt detect-rec.txt kill-receipt.json kill-receipt-rec.json; do
    scp -q -o BatchMode=yes -o ConnectTimeout=10 "$RIG:$BASE/$t/$f" "$d/$f" 2>/dev/null || true
  done
done
echo FETCH_DONE
