# E36 — Results of the audit follow-up experiments

**Date:** 2026-12-07
**Audit:** [E36-AUDIT.md](E36-AUDIT.md) · **Plan:** [E36-PLAN.md](E36-PLAN.md)
**Status:** T0, T2, T3, T4 done; T1 first half done (audit in CI + FileObject feasibility); T5 not run.

This file reports what the follow-up measurements changed. Historical numbers
in E33.1/E34/E35 are not rewritten; corrections are appended to those reports
where they are needed.

## T0 — E33.1 rerun artifact, recomputed

Artifact of run 45302569338 (`bd09612`), `l3-attribution.json`, 900 calls:

| Level | Calls |
|---|---:|
| L0 | 86 |
| L1 | 713 |
| L3 | 101 |

* Per-arm L3 counts equal E33.1 §6's reproducibility table exactly
  (B 9, C 8, D 7, E 10, F 9, G 9, H 7, I 4, K 15, M 6, N 10, O 7).
* **101/101 L3 calls are thread-strict** (every covered write has
  `thread_match=true`; no L3 call lacks a thread-matched barrier).  Applying
  the report's own §5.6 rule changes nothing for this artifact.
* `shared_name=true` in 65 of 101 L3 calls.
* E33.1 §7's prose counts ("119 of 900", "81 of the 119") match neither this
  artifact (101, 65) nor §6's table (sum 101).  They are unsourced; the per-arm
  table is the reproducible number.

## T2 — FUA in all 180 journals

Streamed decode of 90 E34 + 90 E35 journals, validated against
`e14_analyze.read_records` (0 mismatches):

* **Zero FUA entries** in every arm; no discard, no mark.
* 5,964 entries total: 4,360 writes (`flags=0`) and 1,604 flushes (`flags=1`).
* Every journal has **exactly one write after its last FLUSH**, and that last
  entry is a write in all 180.

Consequence: the "cut at last FLUSH" rule drops that one trailing write in
every trial, but it never drops an FUA-durable write in this dataset.  W6 is
not exercised; the FUA-aware cut stays a future-work item.

## T3 — BEST-cut replay of the eight P3 trials

Eight C3 P3 journals replayed with **BEST** (every entry the device received)
and run through the same recovery guest:

| Trials | LAST | BEST |
|---|---|---|
| C3-imm-002/005/006/008/014/017/027/030 | P3 (8/8) | **P3 (8/8)** |

So the missing `CURRENT` is **not** an artefact of the LAST cut: it reproduces
when every submitted write is applied.  For trial 002:

* The pre-recovery image's directory index root still maps `CURRENT` to the
  old record 0x27 (the page was not the thing that removed it).
* The BEST image's `$LogFile` decode finds one `CURRENT` record: redo
  `DeleteIndexEntryRoot`, LSN 8398696; the LAST image's log has no `CURRENT`
  record left (`overwritten`).
* Both recoveries end with `CURRENT.tmp` + `MANIFEST-000002` and no `CURRENT`.

The removal therefore happens during Windows' replay/mount, and the outcome is
robust to the cut.  E35-RESULTS carries the corresponding correction block;
E35's rate and PR #4 are unaffected.

## T4 — post-API delay sweep (C2/C3 × 100/1000 ms × 10)

40/40 trials valid, one trial per cell counted:

| Arm | Delay | P0 old | P1 published | P3 no CURRENT |
|---|---|---:|---:|---:|
| C2 (rename + flush CURRENT) | 100 ms | 0 | **10** | 0 |
| C2 | 1000 ms | 0 | **10** | 0 |
| C3 (`MOVEFILE_WRITE_THROUGH`) | 100 ms | 5 | **0** | 5 |
| C3 | 1000 ms | 9 | **0** | 1 |

For comparison, E35's 0 ms C3 cell was 20 P0 / 2 P1 / 8 P3 over 30 trials.

Reading:

* **C3 never publishes at any delay** (0/20 at 100/1000 ms; 2/30 at ~10 ms).
  A longer window does not let a background flush rescue the write-through
  rename — the missing flush is the cause, not the timing.
* The C3 P0/P3 split is window-dependent and noisy at n=10: P3 is a transient
  partial state (5/10 at 100 ms, 1/10 at 1 s), while P0 (rollback to the old
  `CURRENT`) is the stable long-window outcome.
* C2 is P1 in all 20 delayed trials, consistent with its 30/30 at 0 ms.

Conclusion: H4a (lazy-writer race) is not supported; H4b (no background flush
ever covers the rename) is supported within this model.

## T1 — attribution hardening (first half)

* `e33_thread_audit.py` + a workflow step: the report's thread rule is now a
  build gate, and per-arm write/flush completeness is printed on every run.
  On the rerun artifact the gate passes (101/101 strict) and reports one
  unpaired `FlushBuffers` IRP in arm C and one in arm L (warnings).
* `FileObject` feasibility: present on `DiskIo/Write`, **absent from
  `FlushBuffers`/`FlushInit`** — it can filter writes but cannot attribute a
  flush to a file across threads.  A "FileObject causal L3" would still rest
  on IRP/order heuristics, i.e. the same limitation the review named.

## What became stronger

* E33.1's L3 set is thread-strict on the shipped rerun artifact; the rule is
  now enforced by a gate rather than by prose.
* E34/E35's journals are FUA-free; the cut rule does not discard FUA-durable
  writes in this dataset.
* The E35 P3 outcome is not a cut artefact; it survives BEST and is produced
  by replay/mount.
* The shipped CURRENT publish shape does not publish at 0, 100 or 1000 ms —
  the fix must add a flush, not wait.

## What remains unresolved

* The exact NTFS record sequence that turns "old CURRENT in the page + rename
  in the log" into "no CURRENT after replay" (T5, minimal reproducer).
* Whether any of this survives on a physical power cut or a non-QEMU stack
  (Tier-2; unchanged).
* E33.1 worker-thread attribution beyond writes (impossible with the current
  provider; needs a different ETW provider or a kernel-side trace).
* E36's T5 has not been run; the C3 rate at 30/arm remains 20/2/8.  T4's
  cells are 10 trials each and are not a rate.
