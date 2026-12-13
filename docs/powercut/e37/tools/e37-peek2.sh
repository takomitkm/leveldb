#!/usr/bin/env bash
# Show the tail of run.log and the directory listing of given trials.
cd /d/yzd/leveldb-e2e-yhPf93BW/e37 || exit 2
for d in "$@"; do
  echo "== $d"
  ls "$d" | tr '\n' ' '; echo
  tail -3 "$d/run.log" 2>/dev/null
done
date
