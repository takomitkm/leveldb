#!/usr/bin/env bash
cd /d/yzd/leveldb-e2e-yhPf93BW/e37 || exit 2
for d in $(ls -dt L3-*/ | head -6); do
  echo "== $d"
  tail -2 "$d/run.log" 2>/dev/null | cut -c1-150
done
date
