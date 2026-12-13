#!/usr/bin/env bash
# Leave nothing in the matrix v3 queue (mirrored M2 r2 cross-check): the
# in-flight trials finish, then the lanes stop.  Uses the lanes' own lock.
set -uo pipefail
cd /d/yzd/leveldb-e2e-yhPf93BW || exit 2
LOCK=e37-matrix3.lock
Q=e37-matrix3-queue.txt
tries=0
until mkdir "$LOCK" 2>/dev/null; do
  tries=$((tries + 1)); [ "$tries" -ge 60 ] && exit 4; sleep 1
done
before=$(wc -l < "$Q")
cp "$Q" "$Q.before-empty-m3"
: > "$Q.new"
mv "$Q.new" "$Q"
rmdir "$LOCK"
echo "matrix3 queue: $before -> $(wc -l < "$Q") lines"
