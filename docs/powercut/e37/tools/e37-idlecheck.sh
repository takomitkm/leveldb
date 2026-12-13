#!/usr/bin/env bash
# Report the v4 matrix state once, quietly (for polling).
n=$(grep -c '^END' /d/yzd/e37-matrix4.log 2>/dev/null)
f=$(grep -c '^MATRIX4_DONE' /d/yzd/e37-matrix4.log 2>/dev/null)
echo "end=${n:-0} done=${f:-0} $(date '+%H:%M:%S')"
