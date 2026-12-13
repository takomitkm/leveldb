#!/usr/bin/env bash
# Show the JSONL events of given trials (trial + recovery).
cd /d/yzd/leveldb-e2e-yhPf93BW/e37 || exit 2
for d in "$@"; do
  echo "== $d"
  grep -h -e '"ev":"trial_start"' -e '"ev":"op_start"' -e '"ev":"op_end"' -e '"ev":"flush_end"' -e '"ev":"recover_result"' "$d/manifest-trial.jsonl" "$d/manifest-recover.jsonl" 2>/dev/null | cut -c1-260
done
