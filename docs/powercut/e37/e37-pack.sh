#!/usr/bin/env bash
# Copy the E37 evidence (text only, no disk images) and the scripts that
# produced it into docs/powercut/e37/ of the worktree.  Refuses to overwrite.
set -uo pipefail
WT=S:/apps/llm/agentwork/_tmp/e36-wt
DST="$WT/docs/powercut/e37"
SRC=/tmp/e37-fetch/e37
HOST=/tmp/e37-host
if [ -e "$DST" ]; then echo "DST_EXISTS $DST"; exit 3; fi
mkdir -p "$DST/results" "$DST/host"
n=0
for t in "$SRC"/*/; do
  tag=$(basename "$t")
  mkdir "$DST/results/$tag"
  cp "$t"/* "$DST/results/$tag/"
  n=$((n + 1))
done
cp /tmp/e37-run.sh /tmp/e37-matrix.sh /tmp/e37matrix.cmd \
   /tmp/e37-run2.sh /tmp/e37-matrix2.sh /tmp/e37matrix2.cmd /tmp/e37-queue-c4only.sh \
   /tmp/e37-queue-empty.sh /tmp/e37-queue-empty-m3.sh /tmp/e37-run3.sh /tmp/e37-matrix3.sh \
   /tmp/e37-chain3.sh /tmp/e37matrix3.cmd /tmp/e37-run4.sh /tmp/e37-matrix4.sh \
   /tmp/e37-chain4.sh /tmp/e37matrix4.cmd /tmp/e37-run5.sh /tmp/e37-matrix5.sh \
   /tmp/e37matrix5.cmd /tmp/e37-textpack.sh /tmp/e37-pack.sh \
   /tmp/e37-baseline-md5.sh /tmp/e37prefix2.cmd /tmp/e37envtest3.cmd "$DST/"
cp "$WT/.tmp/analyze_e37.py" "$DST/analyze_e37.py"
cp "$WT/.tmp/render_e37_tables.py" "$WT/.tmp/fill_e37_l3.py" "$DST/"
cp /tmp/e37-rootopen.cpp "$DST/host/"
cp "$HOST/envtest3.out" "$DST/host/"
cp "$HOST/baseline-md5.txt" "$HOST/linked-symbols.txt" "$DST/host/" 2>/dev/null || true
echo "PACK_DONE trials=$n files=$(find "$DST" -type f | wc -l) bytes=$(du -sb "$DST" | cut -f1)"
