#!/usr/bin/env bash
# Pack the text evidence of every E37 trial into one archive (no disk images).
# In-progress trials only lack entries; nothing is modified in e37/.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/usr/bin:$PATH"
cd "$T" || exit 2
find e37 -maxdepth 2 -type f \( -name 'manifest-*.jsonl' -o -name 'run.log' \
  -o -name 'detect*.txt' -o -name 'kill-receipt*.json' -o -name 'probe.txt' \) \
  -print0 | tar -czf /d/yzd/e37-text.tgz --null -T - || { echo PACK_FAIL; exit 3; }
stat -c %s /d/yzd/e37-text.tgz
