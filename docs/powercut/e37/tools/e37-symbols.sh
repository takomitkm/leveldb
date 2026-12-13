#!/usr/bin/env bash
# Prove the linked guest binary contains this repository's own env and the
# CURRENT publication path (not a re-implementation).
export PATH="/d/yzd/MSYS2/ucrt64/bin:$PATH"
B=/d/yzd/e37probe4.exe
for sym in "SetCurrentFile" "WriteStringToFileSync" "WindowsWritableFile" "SyncDirIfManifest" "WindowsEnv"; do
  n=$(nm -C "$B" 2>/dev/null | grep -c "$sym")
  echo "$sym symbols: $n"
done
nm -C "$B" 2>/dev/null | grep -E "leveldb::SetCurrentFile|leveldb::WriteStringToFileSync" | head -4
