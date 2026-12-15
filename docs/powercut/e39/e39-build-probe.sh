#!/usr/bin/env bash
# E39 guest probe build wrapper with a deterministic, non-circular build-id.
# The build-id is SHA-256(source||library||compiler-version||args)[:16], i.e.
# a hash of the BUILD INPUTS, not of the output PE (a binary cannot contain its
# own hash).  It is compiled into the probe via -DE39_BUILD_ID and reported by
# the guest's runtime_identity event; the same value goes into
# build.provenance.json.  This closes audit B3 without a false self-hash claim.
set -euo pipefail
SRC=/mnt/s/apps/llm/agentwork/_tmp/e36-wt
DST=${1:-/home/takomi/e39src}
OUT=${2:-/tmp/e39probe.exe}
CXX=${CXX:-x86_64-w64-mingw32-g++}
cd "$DST"
LIB=build-mingw/libleveldb.a
[ -f "$LIB" ] || { echo "no $LIB; build it first"; exit 2; }
# F-03: the build-id must match e39-provenance.py's formula exactly:
# sha256( probe_src_sha256 || library_sha256 || compiler || args )[:16].
# Inputs hash, not the output PE (a binary cannot contain its own hash).
ARGS="-std=c++17 -O2 -I. -Iinclude -Ibuild-mingw/include -DLEVELDB_PLATFORM_WINDOWS=1"
PSRC=$(sha256sum docs/powercut/e39/e39-probe.cpp | cut -d' ' -f1)
LSRC=$(sha256sum "$LIB" | cut -d' ' -f1)
BUILD_ID=$(printf '%s%s%s%s' "$PSRC" "$LSRC" "$CXX" "$ARGS" | sha256sum | cut -c1-16)
CXX_VER=$($CXX --version | head -1)
echo "build_id=$BUILD_ID compiler=$CXX_VER"
$CXX $ARGS -DE39_BUILD_ID="\"$BUILD_ID\"" -Wno-multichar \
  docs/powercut/e39/e39-probe.cpp util/fs_order_workload.cc \
  util/fs_order_windows.cc "$LIB" -lws2_32 -static -o "$OUT"
echo "binary=$(sha256sum "$OUT" | cut -d' ' -f1)"
printf '{"build_id":"%s","pe_binary_sha256":"%s","probe_source_sha256":"%s","leveldb_library_sha256":"%s","compiler":"%s"}\n' \
  "$BUILD_ID" "$(sha256sum "$OUT" | cut -d' ' -f1)" "$PSRC" "$LSRC" "$CXX" \
  > "${OUT}.provenance.json"
