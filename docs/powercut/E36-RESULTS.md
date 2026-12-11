# E36 — Results of the audit follow-up experiments

**Date:** 2026-12-07
**Audit:** [E36-AUDIT.md](E36-AUDIT.md) · **Plan:** [E36-PLAN.md](E36-PLAN.md)
**Status:** T0, T2, T3, T4, T5-lite, T6, S/M, T7 done; T1 first half done (audit in CI + FileObject feasibility).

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

## T6 — decoder-level reconstruction (closed on five samples)

Goal: replace "the log has only a delete record" with a record-by-record
account of the rename.  `e36-logdump.py` dumps index records; the first pass
found that a pure page scan misses records in some trials.  The fix is a
**union walker**: page scan plus the client-record chain from the client
restart LSN (`_client_restart_lsn` -> `_next_in_chain`).  With the union, the
five sampled preimages decode into a single, consistent phase sequence.

The rename's record sequence in this NTFS build (all LSNs in the log):

1. `DeleteIndexEntryRoot` for the old `CURRENT`
2. `DeleteIndexEntryRoot` for `CURRENT.tmp`
3. `CreateAttribute` with the new `FILE_NAME` (CURRENT)
4. `UpdateFileNameRoot` (index-root update; in one trial an
   `AddIndexEntryRoot(CURRENT)` appears instead)
5. `ForgetTransaction` (commit)

| Trial | Class | Step 1 delete | Step 2 delete | Step 3 create | Step 4 update | Step 5 commit | Last record |
|---|---|---|---|---|---|---|---|
| 003 | P0 | - | - | - | - | - | Noop |
| 027 | P3 | 8398764 | 8398824 | - | - | - | delete |
| 005 | P3 | 8398696 | 8398756 | 8398805 | - | - | CreateAttribute |
| 001 | P1 | 8398696 | 8398756 | 8398805 | 8398898 / 8398959 | yes | DirtyPageTableDump |
| 013 | P1 | 8399039 | 8398756 | 8399148 | 8399294 (+Add 8399172) | yes | ForgetTransaction |

So **P0 / P3 / P1 are exactly the three cut positions** relative to this
sequence: before the deletes / between the deletes and the index update /
after the commit.  P3 is "the rename stopped after deleting the old name and
creating the new FILE_NAME attribute, but before the root update made the new
name visible".  The earlier "replace removed the old name" wording was the
visible symptom; the phase model is the mechanism.

**Validation: all 30 C3 trials, 0 mismatches.**  The same union walk was run
over every C3 preimage (`e36-walk.py`, the rig-side copy in
`e36-analysis/`); the phase label derived from the log matched the recovery
outcome in **30/30** cases:

| Class | Trials | Durable log reaches |
|---|---:|---|
| P0 | 20 | before the rename's deletes |
| P3 | 8 | after the deletes, before the root update (2 of them also carry the new `CreateAttribute`) |
| P1 | 2 | after the root update and the commit |

Evidence: `e36/results/t6-walk/` (`walk-results.jsonl`, `phase-table.txt`).

Caveats: one NTFS build, one crash model; the union walker is an analysis
script (not yet part of the E33 pipeline); the P1/P0/P3 split is a statement
about **where the cut lands in the rename's record sequence**, not a claim about
NTFS's ordering guarantees.

## S/M — the two LevelDB write shapes, no flush vs flush (120 trials)

Added after T6.  The two shapes below are what LevelDB actually issues:
creating an SST file (`sst`) and appending one record to the MANIFEST
(`append`).  Each arm was run 30 times on the same baseline, cut immediately
after the API returned, replayed to the last FLUSH, and recovered by
Windows' own NTFS replay.  The four arms ran in parallel, one QEMU lane per
arm, each lane with its own monitor ports (4600/4610/4620/4630).

| Arm | API sequence | P0 old/absent | P1 new state | P2z size durable, data zero | n |
|---|---|---|---:|---:|---:|
| S0 | create + write 4 KiB, no flush | 23 | 0 | 7 | 30 |
| S1 | create + write 4 KiB, `FlushFileBuffers(file)` | 0 | **30** | 0 | 30 |
| M0 | append 4 KiB to MANIFEST, no flush | 23 | 0 | 7 | 30 |
| M1 | append 4 KiB, then parent-dir flush + volume-root flush + `FlushFileBuffers(file)` (the probe's three-step control) | 0 | **30** | 0 | 30 |

The flush audit confirms the arms did what they claim: S0/M0 recorded
`no-flush` 30/30, S1 `win32-file ok` 30/30 (err 0), M1 `win32-manifest` with
`dir_ok` + `root_ok` + `ok` 30/30; every `op_end` is `ok` (120/120).

**P2z is a distinct outcome, not "lost".**  In the no-flush arms the file is
present after replay **with the correct size but all newly written bytes are
zero**.  The classifier verifies this exactly against FNV-1a, not by eye:

* S0: `size=4096`, `sig=b93a0c83ce3b6325` = FNV-1a(4096 zero bytes).
* M0: `size=4121` (old 25 + 4096), `sig=c9fba2e8eba4e2b5` =
  FNV-1a(`"E35-SEED-MANIFEST-000002\n"` + 4096 zero bytes): the old 25-byte
  prefix is intact, only the appended region is zero.

Reading:

* **A file-level `FlushFileBuffers` is sufficient for both shapes** (30/30
  each; upper bound on failure 9.5%).  So is the probe's three-step Sync
  control (dir + volume-root + file flush; 30/30).  Note the shipped
  `util/env_windows.cc Sync()` on this branch is parent-dir flush +
  `FlushBuffer` + file flush — the volume-root step was withdrawn (E26: a
  non-elevated user cannot open a volume root with GENERIC_WRITE).  The M1
  arm is therefore a superset control, not a literal copy of the shipped
  sequence; since S1 shows the file flush alone suffices, the shipped
  sequence's missing root step does not change the S/M conclusion.
  This is the positive half of issue #1: the durability of a newly
  created or appended file does not need anything beyond the APIs LevelDB
  already calls.
* **No flush is not a clean rollback.**  7/30 in each arm (Wilson 95%
  11.8–40.9%) come back as a right-sized zero-filled file rather than as
  "absent"/"old".  A caller that only checks existence and length would accept
  that file; LevelDB's own checksum (SST) or log-record parsing (MANIFEST) is
  where the loss surfaces.  The earlier reports' durable/not-durable framing
  had no category for this state — S/M's content check does.
* The **identical 23/7 split** in both shapes says the size/extension record
  and the data write are decided independently at the cut: whichever part of
  the metadata reached a FLUSH barrier can come back without its data.
* **What S/M do not test:** renames (`CURRENT`).  The directory-level
  at-return guarantee that issue #1 is about is still the C-arm result
  (C2 30/30 P1, C3 0/30 publish; T4/T5/T6).

Evidence: `e36/results/sm/` (120 trial dirs with `manifest-trial.jsonl`,
`manifest-recover.jsonl`, `run.log`, kill receipts), `e36/results/sm-summary.json`,
`e36/results/sm-trials.csv`; runners `e36-sm.sh` / `e36-sm-matrix.sh` (port per
lane) and order `e36-sm-order.txt`.  One S1 trial (028) was rerun after a
harness-side directory collision between the rebalance lane and its original
lane; only the clean rerun is counted.  Journals (`journal.img.gz`) and
pre-recovery images stay on the rig under `e36-sm/<tag>/`.

Caveats: one NTFS build, QEMU `blklogwrites` + LAST-barrier cut; the P2z
mechanism is not decoded record-by-record yet (the retained journals are the
input for that next pass).

## T7 — decoder pass: which records separate P2z from P0 (12 samples)

Added after S/M.  The S/M trials kept their pre-recovery images, so the state
that comes back can be tied to the records the `$LogFile` still holds at the
cut.  Twelve trials were decoded (3 P2z + 3 P0 from each no-flush arm) with
the E33 parser, page scan plus client chain, reading each trial's own
`$LogFile` from its pre-recovery image.

| Arm | Class | FRS | Records in log | Target records after the client restart LSN | Target record chain |
|---|---|---:|---:|---:|---|
| S0 | P2z | 40 | 266–267 | 8 | `Noop -> InitializeFileRecordSegment -> DeleteAttribute -> ZeroEndOfFileRecord -> CreateAttribute -> SetNewAttributeSizes -> UpdateMappingPairs -> SetNewAttributeSizes` |
| S0 | P0 | 40 | 248–249 | **0** | (none) |
| M0 | P2z | 38 | 259–260 | 4 | `DeleteAttribute -> ZeroEndOfFileRecord -> CreateAttribute -> UpdateResidentValue` |
| M0 | P0 | 38 | 248–249 | **0** | (none) |

Two clean separations, identical in all three samples of each cell:

1. **P2z has the file's metadata records in the durable log; P0 has none.**
   The difference is not the log's overall length or its tail — it is whether
   the records that describe *this* file record (FRS 40 / 38) survived to the
   cut.  In P0 the last durable LSN is before the file's `InitializeFileRecordSegment`
   (for S0: max LSN 8398238–8398524, the file's own records start at 8398636).
2. **The zero-filled data is explained by what is absent, not by a truncation.**
   P2z carries the whole metadata chain — record init, attribute create, and
   two `SetNewAttributeSizes` — so replay can rebuild a right-sized file, but
   **no `UpdateNonresidentValue` record targets the file in any of the six
   P2z samples** (`nonres_on_target = 0`).  The data pages were never in a
   durable log record, so replay has size and no content: the observed state.
   `UpdateMappingPairs` (S0) is the mapping-pair update for the new
   allocation; it does not carry file data either.

Note on `ZeroEndOfFileRecord`: it appears in every P2z sample, before the
`CreateAttribute`/`UpdateResidentValue`.  Its name suggests data removal, but
it is a record about the end-of-file marker of the record it names, and it is
present in the P2z cases that *do* come back with the right size.  The
decoder cannot yet say whether it contributes to the zero fill or is part of
the normal create sequence; that needs the redo data, not just the op names.

So the P2z mechanism at this level is: **the metadata path to a right-sized
file became durable, the data write never did.**  That is a stronger statement
than "no flush loses the file": the file can exist with the correct length and
zero content, which is exactly the state an existence/length check accepts.

Limits: 12 samples of 120; op names only (redo payloads not decoded); one
NTFS build and the LAST-barrier cut.  The remaining 108 trials' journals are
on the rig if the cell-level claim needs a full count.

Evidence: `e36-sm-decode.py`, `e36-sm-decode-matrix.sh`,
`e36-sm-decode-order.txt`; per-trial `decode.json` under `e36-sm/<tag>/` on
the rig.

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
* Both LevelDB write shapes (new SST, MANIFEST append) publish 30/30 after a
  single `FlushFileBuffers(file)`, and the full `Sync()` shape (dir + root +
  file flush) also publishes 30/30.  The no-flush arms leave a right-sized
  **zero-filled** file 7/30 — a state an existence/length check would accept.

## What remains unresolved

* What NTFS replay does with the partial rename transaction once the cut lands
  at a phase boundary (T6 locates the boundary; the replay behaviour inside
  NTFS is still a black box).
* Whether any of this survives on a physical power cut or a non-QEMU stack
  (Tier-2; unchanged).
* E33.1 worker-thread attribution beyond writes (impossible with the current
  provider; needs a different ETW provider or a kernel-side trace).
* Whether `ZeroEndOfFileRecord` contributes to the P2z zero fill or is part of
  the ordinary create sequence.  T7 separates P2z from P0 by the presence of
  the file's metadata records and the absence of any non-resident data record;
  deciding the role of that one op needs the redo payloads decoded.
