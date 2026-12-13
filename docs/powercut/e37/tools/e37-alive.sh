#!/usr/bin/env bash
# Show the newest trial dirs and their last-modified files, to confirm progress.
cd /d/yzd/leveldb-e2e-yhPf93BW/e37 || exit 2
for d in $(ls -dt */ | head -6); do
  echo "== $d $(ls "$d" 2>/dev/null | tr '\n' ' ')"
  ls -t "$d" 2>/dev/null | head -2 | while read f; do
    echo "    $f $(stat -c '%s %y' "$d/$f" 2>/dev/null | cut -c1-19,32-)"
  done
done
date
