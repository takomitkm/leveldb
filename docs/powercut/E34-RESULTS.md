# E34 / E34.2 — Results (immediate trigger; create/large complete)

**Date:** 2026-11-27
**Branch:** `e34-ntfs-index-crash-replay`
**Plan:** [E34-PLAN.md](E34-PLAN.md)
**Status:** [E34-STATUS.md](E34-STATUS.md)
**Machine-readable:** [e34/results/aggregate-e34.2.json](e34/results/aggregate-e34.2.json), [e34/results/trials-e34.2.csv](e34/results/trials-e34.2.csv)

This file reports the **E34.2 matrix**: 90 trials with the immediate crash
trigger, three arms of 30 each (`create` / large topology). The earlier
42-trial batch (0–6 s E34LOG poll) and the 22-trial PowerShell-kill batch are
superseded; both are quarantined on the rig with explanations and are excluded
from this ledger.

## What a valid trial means here

Each trial is one sequence, all of it on the school QEMU rig:

1. **trial** — WinPE boots with the E34 probe on a fresh copy of the E34
   baseline disk. The probe performs the namespace operation and the
   arm-specific candidate flush, then writes the manifest (complete through
   `flush_end`) to the **separate E34LOG volume** with `WRITE_THROUGH`, and
   finally dirties a pre-allocated trigger file at a **fixed byte offset** in
   that same volume image. The host watches that offset unbuffered and
   force-kills QEMU via `TerminateProcess` the moment the token appears.
2. **replay** — the QEMU `blklogwrites` journal is replayed up to the
   **last FLUSH barrier**. Writes the guest issued but never flushed are
   dropped.
3. **recover** — the same WinPE boots on a copy of that replayed image with
   `MODE=recover`, so **Windows performs its own NTFS log replay**, and the
   probe reports the recovered directory listing over the external channel.
4. **analysis** — the pre-recovery image is decoded offline (the `$LogFile`
   index records) and its **raw namespace is dumped with pytsk3** (no mount,
   no replay), then the trial is classified R0–RX.

**Measured power-cut latency** (all 90 kill receipts):

| Segment | min | p50 | p95 | max |
|---|---|---|---|---|
| detection → `TerminateProcess` call | 3 µs | 3 µs | 5 µs | 9 µs |
| call → QEMU process exit | 8 ms | 9 ms | 17 ms | 301 ms |

So the power cut lands **~9–17 ms** after the candidate API returned in the
typical trial (one outlier at 301 ms), versus **0–6 s** with the old E34LOG
polling. This is the closure of the gap that E34-PLAN §7 flagged as the
primary open item.

## The matrix

| Arm | Candidate flush | Trials (valid) | Classes | Zero-failure bound |
|---|---|---|---|---|
| **A** | none (control) | 30 (30) | **30 R1** | n/a (30 failures) |
| **B** | `FlushFileBuffers(target file)` | 30 (30) | **30 R4** | `p <= 9.5%` |
| **C** | `FlushFileBuffers(parent directory)` | 30 (30) | **30 R4** | `p <= 9.5%` |

No `FAILED` markers, no `NO-PID`, no trigger timeouts. Every trial had an
intact evidence chain: external manifest on the E34LOG volume, kept
pre-recovery image, `$LogFile` decode, a raw-namespace dump of that image
(90/90 `error=None`, i.e. the directory was opened, not merely unreadable),
and a recovery listing produced by Windows after its own replay.

## Where the entry actually was: raw namespace vs replay

The raw (no-replay) namespace of each pre-recovery image was dumped for all
90 trials, so "the flush put the entry on the platter" can be separated from
"NTFS's replay rebuilt the entry":

| Arm | Raw namespace before any mount | Recovered after Windows' replay | Recovery source |
|---|---|---|---|
| **A** (no flush) | empty in **30/30** | absent `30/30` (R1) | n/a (lost) |
| **B** (`FlushFileBuffers(file)`) | empty in **30/30** | present `30/30` (R4) | **replayed 30/30** |
| **C** (`FlushFileBuffers(parent dir)`) | empty in **30/30** | present `30/30` (R4) | **replayed 30/30** |

Not one of the 90 images had the directory entry in its `$I30` home pages
after the cut. In all 60 recovered trials the entry came back **only** through
Windows' own `$LogFile` replay, which independently corroborates the log
decode (the matching `AddIndexEntryRoot` record was present in all 60).
Per-trial detail: `e34/results/trials-e34.2.csv` (`recovery_source` column).

## What this establishes

* **The no-flush control loses the confirmed create 30/30** under the
  immediate trigger. Under the earlier 0–6 s window it lost only 9/30 — that
  9/30 was writeback luck inside the window, not a property of the no-flush
  shape. With the window closed, the discrimination is absolute: **a directory
  entry whose creation was not followed by a flush is lost every time**.
* **Both flush shapes preserve the confirmed create 30/30** (`p <= 9.5%` per
  arm). The pre-recovery `$LogFile` independently carried the matching
  `AddIndexEntryRoot` record in **all 60** flush-arm trials.
* **The mechanism is the shared log, not the index page — now measured, not
  inferred.** The raw namespace was empty in **30/30 of every arm**, including
  both flush arms: the parent-directory flush does not write the `$I30` home
  page (consistent with E17/E21 and E33.1's "L3 but no L4"), and neither does
  the target-file flush. What the candidate flush makes durable is the
  `$LogFile` record; NTFS's replay then rebuilds the entry from it. So the
  guarantee these trials support is crash-consistency through journal replay —
  the same contract a POSIX filesystem's `fsync` gives — not "the index page
  is on the platter when the API returns".

## What this does NOT establish

* **Durability at the exact instant of API return.** The kill lands 9–17 ms
  after the flush returned (301 ms in one trial). This is two orders of
  magnitude tighter than 0–6 s, but it is still not a same-instant kill.
* **An equivalence proof** between the flush shapes: zero losses in 30/30 each
  bounds the per-arm failure rate at 9.5%, but it does not prove the APIs are
  equivalent in all conditions.
* **Applicability to other workloads.** Only `create` on the large topology is
  covered. LevelDB's real commit order (SST create → MANIFEST append →
  CURRENT rename) was the next experiment, run as **E35** (see
  [E35-RESULTS.md](E35-RESULTS.md)).
* **Arm I, arm K, rename/delete, small topology, secondary crash points** —
  not run.
* **Physical media.** The storage model is QEMU `blklogwrites` with an
  offline last-FLUSH cut; E34-PLAN §15 applies in full.

## Harness defects found during E34 (all fixed, trials quarantined)

1. **A byte copy of the device file is not a power cut** — replaced with the
   journal last-FLUSH replay.
2. **Arm A was not a control** — the create path flushed the file
   unconditionally; removed.
3. **PowerShell `Stop-Process` costs ~2.3 s of cold start** — 22 E34.2 trials
   ran with this and were quarantined in `e34-invalid/e34.2-slowkill/`;
   replaced with a native `TerminateProcess` watcher (the 90-trial matrix
   above).
4. **The buffered reader in the trigger watcher kept returning the cached
   placeholder** — fixed with `buffering=0` so every poll is a fresh OS read.

## Acceptance criteria (E34-PLAN §14) — status

| Criterion | Status |
|---|---|
| Crash mechanism and storage cache model recorded and verified | Yes for this rig |
| Power off without a graceful guest shutdown | Yes: native `TerminateProcess` on the trigger |
| Every valid trial keeps a pre-recovery disk image | Yes |
| `$LogFile` decode and recovery check repeatable | Yes: plus a raw-namespace dump of all 90 images (`error=None` 90/90) |
| Every trial has an independently recorded manifest | Yes: E34LOG volume, never the tested volume |
| Both large and small topology have results | **No**: only large |
| Every primary arm reaches the required count | **Yes for A/B/C**: 30 each; arm I and K not run |
| All failed and invalid trials retained and explained | Yes |
| Final report separates observed behaviour from unprovable guarantees | Yes |

## What is still open

* **E35** — the real LevelDB commit order (SST create + sync → MANIFEST
  append + sync → CURRENT rename), which is the actual engineering question;
  **done** ([E35-RESULTS.md](E35-RESULTS.md), corrections in
  [E36-RESULTS.md](E36-RESULTS.md)).
* Arm I and the arm K control; `rename`/`delete`; the small topology; the
  secondary crash points of §7.
* A same-instant kill (not yet achievable — the minimum measured delay is
  ~8 ms from detection to process exit).

## Reproduce

```
bash e34-matrix-immediate.sh      # runs the interleaved order in e34-imm-order.txt
bash e34-stage.sh <cell>          # preserve evidence + SHA-256 + decode
python dump-namespaces.py --list list.txt --work-dir work --out ns.jsonl \
    --host school-guest           # raw namespace per image; resumable
python e34-classify-all.py --work-dir work --out-dir out
python e34-aggregate.py --trials 'out/*.json' --out aggregate.json \
    --trials-csv trials.csv
```

Analysis (Python + pytsk3 on any host): `e34-collect.py`, `dump-namespaces.py`,
`e34-aggregate.py`. The 120-trial pre-immediate record is in
`e34/results/aggregate-20261126.json` and `trials-20261126.csv`; the
90-trial immediate record is `aggregate-e34.2.json` / `trials-e34.2.csv`.

## E36 update (2026-12-07) — which arms are model-decided

* The pre-recovery image is a replay of the journal to the **last FLUSH**, not
  the state at the kill: every write after the last barrier is dropped by
  construction.  Arm **A** (no flush) therefore loses 30/30 *because the model
  has no barrier to keep*, not because NTFS was observed not to write.  It is
  a worst-case control, not a measurement of NTFS behaviour.  Arms B/C, where
  a flush follows the operation, are the informative arms.
* All 180 journals were scanned (E36-T2): **zero FUA entries**.  The cut's
  FUA gap (it parses FUA but cuts only on FLUSH) does not discard any
  FUA-durable write in this dataset.
* Trace-side caveat for any follow-up: the tested-disk journal records
  requests at submission; the model assumes the device honoured FLUSH
  ordering.  That assumption is unchanged and remains part of the model's
  limits.
