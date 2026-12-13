#!/usr/bin/env bash
# Print the -l libraries of the rig's leveldb link lines.
cd /d/yzd/e37-src/build || exit 2
for f in CMakeFiles/env_windows_test.dir/link.txt CMakeFiles/leveldb.dir/link.txt; do
  [ -f "$f" ] && { echo "== $f"; grep -o -- '-l[A-Za-z0-9_+]*' "$f" | sort -u | tr '\n' ' '; echo; }
done
ls /d/yzd/MSYS2/ucrt64/lib/ | grep -i "^lib\(snappy\|zstd\|crc32c\|tbb\|brotli\|lz4\).*\.a$"
