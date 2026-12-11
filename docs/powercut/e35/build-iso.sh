#!/usr/bin/env bash
# E35 - build pe-e35.iso from the extracted WinPE tree used by E34.
#
#   usage: build-iso.sh <probe.exe> <tree> <out.iso> [boot-image-in-tree] [wim-index ...]
#
# Runs inside a Linux environment (the rig's WSL or the CI guest) because the
# proven ISO recipe is genisoimage's; xorriso rebuilds of this WinPE produced
# non-booting images (E34 notes).  wimlib-imagex must be installed
# (`apt-get install -y wimtools genisoimage`).
#
# The tree is the one behind pe-e34N.iso: BOOT/{BCD,BOOT.SDI}, BOOTMGR and
# SOURCES/BOOT.WIM (xorriso -extract / silently skipped /BOOTMGR - extract it
# explicitly).  The probe is installed as /e13pe.exe in the given WIM indexes
# (default: every index), which is how the E34 probe was wired.
set -euo pipefail

PROBE=${1:?probe exe}
TREE=${2:?tree directory}
OUT=${3:?output iso}
BOOTIMG=${4:-BOOT/ETFSBOOT.COM}
if [ "$#" -ge 4 ]; then shift 4; else shift 3; fi

[ -f "$PROBE" ] || { echo "no probe: $PROBE" >&2; exit 2; }
WIM=$(find "$TREE" -maxdepth 2 -iname boot.wim | head -1)
[ -n "$WIM" ] || { echo "no boot.wim under: $TREE" >&2; exit 2; }

if [ "$#" -gt 0 ]; then
  INDEXES=("$@")
else
  # Every "Index:" line in the WIM info is an image to patch.
  mapfile -t INDEXES < <(wimlib-imagex info "$WIM" | sed -n 's/^Index:[[:space:]]*\([0-9]\+\).*/\1/p')
fi
[ "${#INDEXES[@]}" -gt 0 ] || { echo "no WIM indexes found" >&2; exit 2; }

cp --preserve=all "$WIM" "$WIM.bak-$(date +%Y%m%d-%H%M%S)"
for i in "${INDEXES[@]}"; do
  echo "== patch WIM index $i with $PROBE"
  wimlib-imagex update "$WIM" "$i" \
    --command="add $PROBE /e13pe.exe" || { echo "wim update $i failed" >&2; exit 3; }
done

echo "== build $OUT"
# -N -d are required: without them genisoimage appends ";1"/"." to the
# ISO9660 names and CDBOOT dies with "Couldn't find BOOTMGR" even though the
# file is on the disc (measured 2026-11-30).
genisoimage -o "$OUT" -b "$BOOTIMG" -no-emul-boot \
  -boot-load-size 8 -c BOOT/BOOT.CATALOG -J -joliet-long -l \
  -relaxed-filenames -iso-level 3 -d -N -V PETEST "$TREE"
echo "iso: $(stat -c %s "$OUT") bytes"
sha256sum "$OUT"
