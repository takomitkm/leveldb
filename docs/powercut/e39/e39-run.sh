#!/usr/bin/env bash
# E39 single trial: strict runner.  Fixes the E38 defects found in audit A:
#   * set -e + explicit per-stage rc (a late failure is fatal, never exit 0);
#   * status.json written atomically as the LAST action (rc/status/stage/hashes);
#   * DONE marker only on a complete chain;
#   * SHA-256 (not MD5) for source / ISO / baseline;
#   * a guard file and EXISTS check preserve an incomplete trial for retry with
#     a NEW tag (never overwrite an existing trial directory).
#   usage: e39-run.sh <ARM> <WIDX> <CUT> <STEP> <trial> <port-base>
set -euo pipefail
T=/d/yzd/leveldb-e2e-yhPf93BW
export PATH="/d/yzd/MSYS2/ucrt64/bin:/d/yzd/MSYS2/usr/bin:/usr/bin:$PATH"
cd "$T" || exit 2
ARM=${1:?arm}; WIDX=${2:?0-6}; CUT=${3:?0-8}; STEP=${4:-0}; N=${5:?trial}; PB=${6:-4700}
ISO=pe-e39.iso
PROBE_SRC=/d/yzd/e39-probe-src.cpp
NAME2="${WIDX}${CUT}"
TAG="E39-$ARM-w${WIDX}s${STEP}c${CUT}-$N"
D="e39/$TAG"
if [ -e "$D" ]; then echo "EXISTS $D (refusing to overwrite; use a NEW trial number)"; exit 9; fi
mkdir -p "$D" || exit 3
exec > "$D/run.log" 2>&1

status() {
  # $1 = OK | FAILED ; $2 = stage name ; $3 = rc
  local st=$1 stage=$2 rc=$3
  printf '{"trial":"%s","arm":"%s","workload":%s,"step":%s,"cut":%s,"status":"%s","stage_failed":"%s","rc":%s,"finished_utc":"%s","iso_sha256":"%s","base_sha256":"%s"}\n' \
    "$TAG" "$ARM" "$WIDX" "$STEP" "$CUT" "$st" "$stage" "$rc" \
    "$(date -u '+%FT%TZ')" "${ISO_SHA:-}" "${BASE_SHA:-}" \
    > "$D/status.json.tmp"
  mv -f "$D/status.json.tmp" "$D/status.json"
}
fail() { echo "FAILED stage=$1 rc=$2"; status FAILED "$1" "$2"; exit "$2"; }

echo "==== E39 arm=$ARM w=$WIDX step=$STEP cut=$CUT trial=$N port=$PB $(date '+%H:%M:%S.%N') ===="
command -v sha256sum >/dev/null || fail sha256sum 2
ISO_SHA=$(sha256sum "$ISO" | cut -d' ' -f1)
BASE_SHA=$(sha256sum e39-base.img | cut -d' ' -f1)
SRC_SHA=$(sha256sum "$PROBE_SRC" | cut -d' ' -f1)
{
  echo "probe_src=$PROBE_SRC"
  echo "probe_src_sha256=$SRC_SHA"
  echo "iso=$ISO"
  echo "iso_sha256=$ISO_SHA"
  echo "iso_bytes=$(stat -c %s "$ISO")"
  echo "base=e39-base.img"
  echo "base_sha256=$BASE_SHA"
  echo "runner=e39-run.sh"
  echo "arm=$ARM workload=$WIDX step=$STEP cut=$CUT trial=$N"
  echo "started=$(date '+%F %T')"
} > "$D/probe.txt"
# F-03: bind the trial to a build - copy the build provenance (PE/SHA-256/
# build_id) into the trial dir so the classifier can verify the guest's
# runtime_identity build_id against it.
[ -f e39-build.provenance.json ] && cp e39-build.provenance.json "$D/build.provenance.json" \
  || { echo "WARN: no e39-build.provenance.json; classifier will reject"; }

VM="$D/vm-raw.img"; JRN="$D/journal.img"; LOGVOL="$D/logvol.img"
CUTIMG="$D/vm-prerecover.img"; RLOG="$D/logvol-recover.img"
cp e39-base.img "$VM" || fail copy-vm 3
cp /c/Users/YiZhidi/e34log2.img "$LOGVOL" || fail copy-logvol 3
truncate -s 1G "$JRN" || fail truncate-journal 3
ARG="E34ARM=$ARM;OP=fs;TRIAL=$N;MODE=immediate;NAME=$NAME2;STEP=$STEP"
OUT=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$VM" -Log "$JRN" -LogDisk "$LOGVOL" -Iso "$ISO" \
  -ArmArg "$ARG" -Port "$PB" -SerialOut "$D/serial-trial.log" 2>&1)
PID=$(printf '%s' "$OUT" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -n "$PID" ] || fail no-pid 4
echo "vm-pid=$PID"
python e34-trigger-watch.py "$LOGVOL" 3114496 600 token \
  --kill-pid "$PID" --delay-ms 0 --out "$D/kill-receipt.json" > "$D/detect.txt" 2>&1 \
  || fail trigger-timeout 5
sleep 2
REPLAY_OUT=$(python e14_analyze.py replay "$JRN" "$VM" "$CUTIMG" LAST 2>&1 | tee /dev/stderr)
[ "${PIPESTATUS[0]:-1}" = 0 ] || fail replay-rc 6
printf '%s' "$REPLAY_OUT" | grep -qE 'cut=LAST' || fail replay-not-last 6
[ -s "$CUTIMG" ] || fail replay-empty 6
gzip -1 -c "$CUTIMG" > "$D/vm-prerecover.img.gz" || fail gzip-cut 6
rm -f "$VM"
cp /c/Users/YiZhidi/e34log2.img "$RLOG" || fail copy-recover-logvol 7
ARGR="E34ARM=$ARM;OP=fs;TRIAL=$N;MODE=recover;NAME=$NAME2;STEP=$STEP"
OUT2=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$T/e34-launch2.ps1" \
  -Disk "$CUTIMG" -Log "$JRN" -LogDisk "$RLOG" -Iso "$ISO" \
  -ArmArg "$ARGR" -Port "$((PB+2))" -SerialOut "$D/serial-recover.log" 2>&1)
PID2=$(printf '%s' "$OUT2" | grep -oE 'pid=[0-9]+' | head -1 | cut -d= -f2)
[ -n "$PID2" ] || fail no-recover-pid 7
python e34-trigger-watch.py "$RLOG" 3114496 600 change \
  --kill-pid "$PID2" --out "$D/kill-receipt-rec.json" \
  > "$D/detect-rec.txt" 2>&1 || fail recover-trigger-timeout 7
sleep 2
strings -n 20 "$LOGVOL" 2>/dev/null | grep '^{"ev"' > "$D/manifest-trial.jsonl" || fail empty-trial-manifest 8
strings -n 20 "$RLOG" 2>/dev/null | grep '^{"ev"' > "$D/manifest-recover.jsonl" || fail empty-recover-manifest 8
gzip -1 -c "$JRN" > "$D/journal.img.gz" || fail gzip-journal 8
rm -f "$JRN" "$CUTIMG" "$RLOG"
echo "==== DONE $(date '+%H:%M:%S.%N') ===="
status OK all-stages 0
