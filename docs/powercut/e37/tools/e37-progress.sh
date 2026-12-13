#!/usr/bin/env bash
# Print the v4 matrix's END lines with their wall-clock gaps, to see whether the
# four lanes are keeping pace.
cd /d/yzd/leveldb-e2e-yhPf93BW || exit 2
echo "END count: $(grep -c '^END' /d/yzd/e37-matrix4.log)"
grep '^END' /d/yzd/e37-matrix4.log | awk '{print $NF, $0}' | sort | tail -6 | cut -c1-110
echo "START count: $(grep -c '^START' /d/yzd/e37-matrix4.log)"
echo "queue left: $(wc -l < e37-matrix4-queue.txt)"
date
