#!/usr/bin/env bash
# Leave only the C4 entries in the running E37 matrix queue.  The M2 entries
# are removed (not run) because the M2 arm of probe build r1 is not the exact
# production sequence; they will be rerun with the corrected probe.
# Uses the same lock the lanes use, so no lane can pop while we rewrite.
set -uo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
LOCK=e37-matrix2.lock
Q=e37-matrix2-queue.txt
cd "$T" || exit 2
tries=0
until mkdir "$LOCK" 2>/dev/null; do
  tries=$((tries + 1)); [ "$tries" -ge 60 ] && exit 4; sleep 1
done
cp "$Q" "$Q.before-c4only"
grep '^C4 ' "$Q" > "$Q.new"
mv "$Q.new" "$Q"
rmdir "$LOCK"
echo "queue now: $(wc -l < "$Q") lines, C4=$(grep -c '^C4' "$Q") M2=$(grep -c '^M2' "$Q")"
head -3 "$Q"
