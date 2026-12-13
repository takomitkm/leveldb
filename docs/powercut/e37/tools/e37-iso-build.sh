#!/usr/bin/env bash
# Build a probe ISO in WSL from the untouched E34 boot.wim.
#   e37-iso-build.sh <probe-exe-in-Temp> <iso-name> <work-dir-name>
# Same ISO options as the r1 build; nothing in e37iso-local/ is modified.
set -euo pipefail
EXE=/mnt/c/Users/takomi/AppData/Local/Temp/$1
D=/mnt/c/Users/takomi/AppData/Local/Temp/$3
S=/mnt/c/Users/takomi/AppData/Local/Temp/e37iso-local
if [ -e "$D" ]; then echo "WORKDIR_EXISTS $D"; exit 3; fi
mkdir -p "$D/tree/BOOT" "$D/tree/SOURCES" "$D/verify"
cp "$EXE" "$D/probe.exe"
cp "$S/BOOTMGR" "$D/tree/BOOTMGR"
cp "$S/BCD" "$S/BOOT.SDI" "$S/ETFSBOOT.COM" "$D/tree/BOOT/"
cp "$S/boot.wim" "$D/tree/SOURCES/BOOT.WIM"
for idx in 1 2; do
  wimlib-imagex update "$D/tree/SOURCES/BOOT.WIM" "$idx" \
    --command="add $D/probe.exe /e13pe.exe" > "$D/wim-update-$idx.log" 2>&1
  echo "wim update index $idx rc=$?"
done
cd "$D/tree"
genisoimage -o "$D/$2" -b BOOT/ETFSBOOT.COM -no-emul-boot -boot-load-size 8 \
  -c BOOT/BOOT.CATALOG -J -joliet-long -l -relaxed-filenames -iso-level 3 -d -N -V PETEST . \
  > "$D/geniso.log" 2>&1
echo "genisoimage rc=$?"
for idx in 1 2; do
  wimlib-imagex extract "$D/tree/SOURCES/BOOT.WIM" "$idx" /e13pe.exe \
    --dest-dir="$D/verify/$idx" --no-acls >> "$D/verify.log" 2>&1
  md5sum "$D/verify/$idx/e13pe.exe"
done
md5sum "$D/probe.exe" "$D/$2"
stat -c '%s %n' "$D/$2"
