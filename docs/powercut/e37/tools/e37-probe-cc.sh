#!/usr/bin/env bash
# Compile checks for the probe, both configurations.
set -uo pipefail
WT=/mnt/s/apps/llm/agentwork/_tmp/e36-wt
W=/tmp/e37cc
SRC=$WT/docs/powercut/e35/e35-probe.cpp
mkdir -p "$W" && cd "$W"
echo "== plain (CI / rehearsal configuration) =="
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -static -o probe-plain.exe "$SRC" -lws2_32 2>&1 | grep -v "pragma comment\|multichar\|RSMB\|\^~\|cast-function-type\|gft = \|(NtFlushBuffersFileEx_t)GetProcAddress\|GetModuleHandleA(\"ntdll\|^ *[0-9]* |\|^ *|" ; echo "plain rc=${PIPESTATUS[0]}"
echo "== linked configuration (-DE37_LINK_LEVELDB), compile only =="
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -DE37_LINK_LEVELDB -I"$WT/include" -I"$WT" -c "$SRC" -o probe-linked.o 2>&1 | grep -i "error\|warning" | grep -v "pragma comment\|multichar\|cast-function-type"; echo "linked-compile rc=${PIPESTATUS[0]}"
ls -la probe-plain.exe probe-linked.o 2>&1 | awk '{print $5, $9}'
