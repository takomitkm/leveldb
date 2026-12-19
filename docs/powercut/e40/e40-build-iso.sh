#!/usr/bin/env bash
# E40: build a WinPE ISO with the ETW-enabled e40-probe.exe as \e13pe.exe.
#
# MUST run under Linux (WSL Ubuntu), NOT Windows host: the working recipe uses
# the Linux wimlib-imagex with forward-slash WIM paths.  Windows wimlib with
# backslash paths does NOT reliably replace an existing \e13pe.exe.
#
# Produces a WIM with the probe swapped in BOTH image indexes; the caller then
# patches it into the original ISO in-place with e40-isopatch.py (do NOT rebuild
# the ISO -- its hidden El-Torito boot image breaks on rebuild).
#
# The probe MUST be statically linked (-static-libgcc -static-libstdc++), else
# WinPE (which lacks libgcc_s_seh-1.dll / libstdc++-6.dll) cannot load it.
# See WINPE-PROBE-TROUBLESHOOTING.md.
#
# Usage: e40-build-iso.sh <src.iso> <probe.exe> <out.wim>
#   src.iso   original WinPE ISO (e.g. pe-e34I.iso)
#   probe.exe statically linked e40-probe.exe
#   out.wim   output WIM (feed to e40-isopatch.py --E40_WIM_NAME)
set -euo pipefail
SRC=${1:?src.iso}; PROBE=${2:?probe.exe}; OUT=${3:?out.wim}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
xorriso -osirrox on -indev "$SRC" -extract / "$W/tree" >/dev/null 2>&1
chmod -R u+w "$W/tree"
WIM="$W/tree/SOURCES/BOOT.WIM"
[ -f "$WIM" ] || { echo "no SOURCES/BOOT.WIM in $SRC"; exit 2; }
cp "$PROBE" "$W/probe.exe"
for IDX in 1 2; do
  wimlib-imagex update "$WIM" "$IDX" --command="delete /e13pe.exe" >/dev/null 2>&1 || true
  wimlib-imagex update "$WIM" "$IDX" --command="add $W/probe.exe /e13pe.exe" >/dev/null 2>&1
done
# Verify the swap took and that the probe has no MinGW runtime DLL deps.
wimlib-imagex extract "$WIM" 2 /e13pe.exe --to-stdout > "$W/ver.exe" 2>/dev/null
echo "verify bytes=$(stat -c %s "$W/ver.exe")"
if objdump -p "$W/ver.exe" 2>/dev/null | grep -qiE 'libgcc_s_seh|libstdc\+\+-6'; then
  echo "ERROR: probe still imports MinGW runtime DLLs; rebuild with -static-libgcc -static-libstdc++"
  exit 3
fi
cp "$WIM" "$OUT"
echo "wrote $OUT ($(stat -c %s "$OUT") bytes)"
