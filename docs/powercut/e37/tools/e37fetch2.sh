#!/usr/bin/env bash
# Fetch the packed E37 text evidence and unpack it under /tmp/e37-text.
set -uo pipefail
LOCAL=/tmp/e37-fetch
ARCHIVE=/tmp/e37-text.tgz
mkdir -p "$LOCAL"
ssh -o BatchMode=yes -o ConnectTimeout=15 school-guest "D:\yzd\MSYS2\usr\bin\bash.exe -lc \"bash /d/yzd/leveldb-e2e-yhPf93BW/e37-textpack.sh\"" 2>/dev/null | tr -d '\r' | tail -1
scp -q -o BatchMode=yes -o ConnectTimeout=15 school-guest:D:/yzd/e37-text.tgz "$ARCHIVE" || { echo SCP_FAIL; exit 2; }
tar -xzf "$ARCHIVE" -C "$LOCAL" || { echo EXTRACT_FAIL; exit 3; }
echo "FETCH_DONE dirs=$(ls "$LOCAL" | wc -l) files=$(find "$LOCAL" -type f | wc -l)"
