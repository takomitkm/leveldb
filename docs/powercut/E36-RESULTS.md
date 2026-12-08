# E36 — Results of the audit follow-up experiments

**Date:** 2026-12-07
**Audit:** [E36-AUDIT.md](E36-AUDIT.md) · **Plan:** [E36-PLAN.md](E36-PLAN.md)
**Status:** T0, T2, T3, T4, T5-lite done; T1 first half done (audit in CI + FileObject feasibility).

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

## T5-lite — is "replace an existing name" required for the missing target?

50 trials, `NAME=` as the independent variable: `CURRENT` replaces a name
that already exists in the baseline; `XURRENT` renames to a name that does
not exist, so there is no old entry to replace.  Same baseline elsewhere.

| Arm | Target | P0 old kept | P1 published | P3 target absent | n |
|---|---|---:|---:|---:|---:|
| C2 (rename + flush target) | XURRENT | 0 | **20** | 0 | 20 |
| C3 (`MOVEFILE_WRITE_THROUGH`) | CURRENT | 4 | 0 | 6 | 10 |
| C3 | XURRENT | 0 | 0 | **20** | 20 |

Reading:

* **C3 loses a brand-new name 20/20.**  The missing-target state does not
  require replacing an existing entry; it is the general case "the rename's
  add record never became durable".  With a pre-existing target the old entry
  can survive (P0, 4/10 here) because that half of the replace did not land
  either; without one, the outcome is always P3.
* **C2 publishes a brand-new name 20/20.**  Flushing the renamed target is
  sufficient regardless of whether the target existed.
* Across both C3 cells, 0/30 published (upper bound on publishing: 9.5%);
  this is consistent with E35's 2/30 and firms up "the write-through shape
  does not publish".
* The P0/P3 mix for the CURRENT control (4/6 at n=10) differs from E35's
  20/2/8 at n=30 — run-to-run variation, not a new effect.  T5's cells are
  10–20 trials and are not rates.

Evidence: `e36/results/t5-name/` (`trials.csv`, `aggregate.json`).

## T6 — decoder-level reconstruction, first pass

Goal: replace "the log has only a delete record" with a record-by-record
account of the rename.  `e36-logdump.py` dumps every index record
(`walk_chains` + `index_entry`/`undo_index_entry`) in LSN order; five preimages
were decoded (C3: P1 001/013, P0 003, P3 005/027).

| Trial | Class | Delete(CURRENT) | Add(CURRENT) | Last record in the decode |
|---|---|---|---|---|
| 013 | P1 | 8399039 | **8399172** (`AddIndexEntryRoot`) | ForgetTransaction |
| 001 | P1 | 8398696 | not decodable (name only in a `CreateAttribute` redo at 8398805) | DirtyPageTableDump |
| 027 | P3 | 8398764 | none | DeleteIndexEntryRoot (second delete) |
| 003 | P0 | none | none | Noop |
| 005 | P3 | not decodable | not decodable | ForgetTransaction |

Reading:

* Where the records decode, the class tracks **how far the durable log reaches
  into the rename's record sequence**: P1 includes records after the deletes
  (Add CURRENT / UpdateFileNameRoot / ForgetTransaction), P3 stops at the
  deletes, P0 never reached them.  This is the "phase cut" model in concrete
  form and is consistent with T5 (the add record is the missing half).
* **Two of the five samples cannot be reconstructed at all** (001, 005): the
  records that must have existed are not visible in the circular `$LogFile`
  snapshot.  The E33/E34 vocabulary already says "not found is not never
  written"; this is that limitation at record level.  A record-level causal
  claim for every trial is therefore **not possible with this decoder**.
* What would close it: capture the `$LogFile` state inside the guest at the
  cut (before later log writes roll it over), or a decoder that reconciles log
  wraps by sequence number.  Both are new instrumentation, not an analysis
  tweak.

Net: T6 narrows the mechanism to "the cut lands between the rename's delete
phase and its add/commit phase" for the trials it can read, and shows that the
remaining gap is a measurement-coverage limit, not (yet) an NTFS ordering
claim.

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
* The exact NTFS record sequence that leaves the add record durable in
  neither cut (T5 narrows the condition to "no flush after the rename", not
  to replace semantics) still needs a decoder-level reconstruction.
  T5's cells are 10-20 trials and are not rates.
