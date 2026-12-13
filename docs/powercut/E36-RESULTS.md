# E36 — Results of the audit follow-up experiments

**Date:** 2026-12-07
**Audit:** [E36-AUDIT.md](E36-AUDIT.md) · **Plan:** [E36-PLAN.md](E36-PLAN.md)
**Status:** T0, T2, T3, T4, T5-lite, T6, S/M, T7 done; T1 first half done (audit in CI + FileObject feasibility).

**Branch note (2026-12-12):** these results live on
`e34-ntfs-index-crash-replay` (local HEAD `41d8199`), which is ahead of but
not identical to GitHub `main`. PR [#4](https://github.com/takomitkm/leveldb/pull/4)
was merged into `main` separately as
[7793d9a](https://github.com/takomitkm/leveldb/commit/7793d9a); its target-flush
change was checked against the merged source, not against this branch's
`util/env_windows.cc`.

**Production sequence reconciled (2026-12-12):** this branch's `Sync()` omits
the volume-root flush, and the production `util/env_windows.cc` on the working
branch was brought in line with that conclusion — `SyncDirIfManifest()` is now
a parent-directory flush only, and `VolumeRootOf()` was removed because it
became unused. Merged `main` still carried the volume-root flush with
propagated errors; that is the discrepancy this pass resolved. PR #4's
`RenameFile` is the same in both trees, except that the target reopen now asks
for `GENERIC_WRITE` only (the `FlushFileBuffers` contract) rather than
`GENERIC_READ | GENERIC_WRITE`. Where the distinction matters it is called out
below.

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
robust to the cut. BEST keeps every write *submitted* to QEMU; it is not a
physical power-cut model. E35-RESULTS carries the corresponding correction
block; E35's rate and PR #4 are unaffected.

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
  These 20 + 30 trials support target flushing as an effective publication
  mechanism *in this model*; they are not stable rates for other workloads.

Conclusion: H4a (lazy-writer race) is not supported; H4b (no background flush
ever covers the rename) is supported within this model. The observed P0/P3
proportions are window- and run-dependent (5/10 → 1/10 P3 from 100 ms to 1 s;
the E35 0 ms cell was 20 P0 / 2 P1 / 8 P3 over 30 trials), not stable rates.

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
  does not publish" in these trials.
* The P0/P3 mix for the CURRENT control (4/6 at n=10) differs from E35's
  20/2/8 at n=30 — run-to-run variation, not a new effect. T5's cells are
  10–20 trials and are not rates; a brand-new name lost 20/20 here does not
  establish a universal probability.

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
2. `DeleteIndexEntryRoot` for `CURRENT.tmp` (the probe's synthetic source
   name; a real LevelDB publication renames `000003.dbtmp` — see the
   correction in the failure-semantics section below. The record pattern does
   not depend on the source name.)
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
NTFS's ordering guarantees. The 30/30 phase-label/recovery match is an observed
correlation under this model, not an NTFS ordering contract, and the sequence is
a decoder-level reconstruction rather than a complete explanation of NTFS
rename recovery.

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

* **A file-level `FlushFileBuffers` published the tested SST shape** (S1:
  30/30; upper bound on failure 9.5%). The MANIFEST arm that published 30/30
  was **M1 = parent-directory flush + volume-root flush + file flush**; E36
  did **not** isolate MANIFEST append + file-only flush. Earlier text in this
  section claimed the file flush alone sufficed for *both* shapes; that
  overstates M1. E34 B (create + target-file flush, 30/30) and E36 S1 together
  support the *hypothesis* that file-level flush is sufficient for the tested
  new-file and file-content cases, but they are different workloads and the
  MANIFEST file-only shape remains a separate follow-up. The production
  `util/env_windows.cc Sync()` is parent-dir flush + `FlushBuffer` + file
  flush and deliberately performs **no** volume-root step (see §Implementation
  interpretation). M1 is a *superset control*, so S/M does not establish that
  the root step is required; neither does it prove the file-only MANIFEST
  shape. This is evidence for file-content durability of a newly created or
  appended file under the tested model, not a Windows API namespace-durability
  guarantee.
* **No flush is not a clean rollback.** 7/30 in each arm (Wilson 95%
  11.8–40.9%) come back as a right-sized zero-filled file rather than as
  "absent"/"old". A caller that only checks existence and length would accept
  that file; LevelDB's own checksum (SST) or log-record parsing (MANIFEST) is
  where the loss surfaces. The earlier reports' durable/not-durable framing
  had no category for this state — S/M's content check does.
* The **identical 23/7 split** in both shapes says the size/extension record
  and the data write are decided independently at the cut: whichever part of
  the metadata reached a FLUSH barrier can come back without its data.

* **What S/M do not test:** renames (`CURRENT`). The C-arm results cover
  namespace publication (C2 30/30 at 0 ms plus 20/20 delayed and 20/20
  brand-new-name; C3 0/30 published across those cells), and remain separate
  from these file-content results.
* **M1 is a superset control**, not a prescription for production code: it
  adds a volume-root flush to the probe sequence. It does not show that the
  shipped implementation needs or can use volume-root flushing. The
  production `Sync()` performs no volume-root flush (a non-elevated user
  cannot reliably open the volume root with `GENERIC_WRITE`, and propagating
  that error would break every MANIFEST Sync); S/M does not prove the root
  step is required for the tested file-content outcomes.
* The unresolved role of `ZeroEndOfFileRecord` is preserved below (§T7): it
  appears in every P2z sample, but the decoder cannot yet determine whether it
  contributes to the zero fill or is part of the ordinary create sequence.

Caveats: these are small, model-specific samples (30 per arm; upper bound on
failure ≈9.5%), not universal probabilities. One NTFS build, QEMU
`blklogwrites` + LAST-barrier cut; the P2z mechanism is not decoded
record-by-record for all 120 trials.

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

## Implementation interpretation: what PR #4 does and what E36 actually tested

PR [#4](https://github.com/takomitkm/leveldb/pull/4) (merged as
[7793d9a](https://github.com/takomitkm/leveldb/commit/7793d9a)) changes only
`WindowsEnv::RenameFile` in `util/env_windows.cc`. The current production
sequence is:

1. `MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`;
2. `CreateFileW(to, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE |
   FILE_SHARE_DELETE, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL |
   FILE_FLAG_BACKUP_SEMANTICS, nullptr)`;
3. `FlushFileBuffers(target)`;
4. any failure of the open or the flush returns `Status::IOError` — error
   handling is not weakened.

The reopen asks for `GENERIC_WRITE` only, which is what the `FlushFileBuffers`
contract requires; the merged PR #4 originally asked for
`GENERIC_READ | GENERIC_WRITE`, and that extra read access was dropped here
because nothing in the call needs it. The mask change does not alter the
tested outcome class: the E35/C2 probe opened the target with
`GENERIC_READ | GENERIC_WRITE`, and `GENERIC_WRITE` is a subset of that.

Comparing that with the experiment arms:

| Shape | Rename | Post-rename flush | E36 evidence |
|---|---|---|---|
| C2 | `MOVEFILE_REPLACE_EXISTING` | `FlushFileBuffers(CURRENT)` after reopening the target | 30/30 at 0 ms, 10/10 + 10/10 delayed, 20/20 brand-new name |
| C3 | `MOVEFILE_REPLACE_EXISTING \| MOVEFILE_WRITE_THROUGH` | none | 0/30 published at 0 ms, 0/20 delayed, 0/20 brand-new name |
| Production (PR #4) | same as C3 **plus** reopening the target and flushing it | yes, on the reopened target | **not a separate E36 arm** |

The experiments therefore support **target flushing as an effective
publication mechanism under the tested model**. They do not independently
validate the exact production combination: E36 did not run a trial with
`MOVEFILE_WRITE_THROUGH` and a target flush together. Nor do they show that
adding the flush to `MOVEFILE_WRITE_THROUGH` has a stronger or identical
*documented* contract — the Windows API guarantee for namespace durability
remains unconfirmed pending Microsoft's response. `MOVEFILE_WRITE_THROUGH`
should not be removed merely because C3 alone performed poorly here: in the
existing implementation it may serve a separate ordering purpose (the code
cites ordering against obsolete-file deletion, google/leveldb#195), and no
E36 arm isolated that role.

### Post-rename failure semantics (the rename already happened)

The target reopen and flush run **after** `MoveFileExW` succeeded. So when
step 2 or step 3 fails, `RenameFile` returns an error but the namespace change
has already been made — a failed `RenameFile` does **not** mean the old target
is still intact. The caller-visible states are:

* `MoveFileExW` fails → nothing changed; the error is a true pre-rename
  failure and the old target remains.
* reopen/flush fails → the new name exists (the rename committed) but its
  durability is unconfirmed; the old name is gone.

`SetCurrentFile` (`db/filename.cc`) wraps this as: write `000003.dbtmp`
(`TempFileName` = `<db>/<number>.dbtmp`), flush it via `WriteStringToFileSync`,
then `RenameFile(tmp, CURRENT)`; on any error it calls `env->RemoveFile(tmp)`,
which fails harmlessly (the tmp name no longer exists after a successful
rename) and the error propagates. `LogAndApply` (`db/version_set.cc`) used to
treat every failed `SetCurrentFile` as a failed install and delete
`new_manifest_file`, which could leave `CURRENT` pointing at a deleted
MANIFEST after a post-rename error.

**Correction (2026-12-13, found while building the E37 linked probe):** the
source name in the rename is `000003.dbtmp`, not `CURRENT.tmp` — this document
and the T6 decoder text used the probe's synthetic name. The records in step 2
above are for that probe's rename; a real LevelDB publication renames
`000003.dbtmp`. The phase sequence is unchanged (the rename's record pattern
does not depend on the source name), but any statement that the published
sequence "renames CURRENT.tmp" is wrong. The temp file's base name does not
start with `MANIFEST`, so its `Sync()` performs **no** parent-directory flush
(`IsManifest()` only matches the `MANIFEST` prefix) — the production CURRENT
publication contains no directory flush at all, which is why the E37/L2 arm
(`SetCurrentFile` called directly) is the authoritative measurement.

**Fixed on this branch:** `LogAndApply` now tracks whether `SetCurrentFile()`
was entered. Cleanup behaviour is unchanged for failures before that point;
once publication has been attempted, the MANIFEST handles are closed but the
new MANIFEST is retained. A failed `RenameFile()` still reports the error;
callers should not assume the old target is intact, but the referenced MANIFEST
is no longer deleted by the cleanup path. An unreferenced MANIFEST is
acceptable and reclaimed by obsolete-file cleanup.

**Pre-opening the rename source was evaluated and not implemented.** Opening
the source with `GENERIC_WRITE` before `MoveFileExW` could move an ACL/sharing
open failure before the namespace mutation, but Windows rename of an existing
target requires the source and target handles to be opened with compatible
sharing (notably `FILE_SHARE_DELETE`); pre-opening adds new sharing conflicts
with existing LevelDB callers (several rename paths operate on files that may
still have handles open) and does not remove post-rename `FlushFileBuffers`
failures. The conservative-retention fix above addresses the actual data-loss
hazard without changing rename semantics.

### Access requirements and API limits

* `FlushFileBuffers` needs a handle opened with write access. The production
  reopen uses `GENERIC_WRITE`; if the effective file ACL does not grant that,
  the reopen fails and `RenameFile` returns an error (with the post-rename
  side effect above). This does not inherently require administrator
  privileges or UAC elevation, but it is not guaranteed to work under every
  ACL configuration.
* Sharing violations or incompatible existing handles remain possible failure
  modes. The reopen requests `FILE_SHARE_READ | FILE_SHARE_WRITE |
  FILE_SHARE_DELETE`; if another handle is incompatible, `CreateFileW` fails
  and the error must be propagated, not suppressed.
* The implementation does **not** open a volume handle. `FILE_FLAG_BACKUP_SEMANTICS`
  is present on the ordinary-file reopen; the API uses it to allow directory
  handles to be opened, and it is not itself a durability guarantee. Removing
  it from the reopened file would be a code change requiring its own review —
  this document does not propose one.
* `FlushFileBuffers(target)` should not be described as an officially
  documented *parent-directory* flush. The API documentation does not
  explicitly establish that guarantee; the C2 result is an observed outcome
  under the tested QEMU/NTFS crash model.

## Proposed arm: E37 / C4 — the exact production shape (**run in E37**)

E36 did **not** test the exact production sequence. C2 tested plain rename +
target flush; the shipped code uses write-through rename + target flush. A
dedicated arm must run the real sequence rather than infer it from C2.

**Proposed E37 (a.k.a. C4), on the existing QEMU rig:**

* API sequence, exactly as `WindowsEnv::RenameFile` now does it:
  1. `MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`;
  2. reopen the target with `GENERIC_WRITE` and `FILE_SHARE_READ |
     FILE_SHARE_WRITE | FILE_SHARE_DELETE`;
  3. `FlushFileBuffers(target)`.
* Two target variants, as in T5-lite: **replace** an existing name
  (`CURRENT`) and **publish a brand-new** name (`XURRENT`).
* Two crash windows where practical: immediate (right after the API returns)
  and delayed (100 ms and 1000 ms, as T4).
* Same crash model and classifier as E35/E36 (immediate trigger, journal cut
  at the last FLUSH, Windows' own NTFS replay, content signature).
* **Dedicated MANIFEST production-shape arm:** create/write the MANIFEST
  using the actual LevelDB sequence, flush the parent directory (if it remains
  in production), flush the MANIFEST file, and deliberately **do not** flush
  the volume root; then verify namespace and file contents after crash/replay.
  Compare directly with the existing M1 superset control (dir + root + file
  flush), since E36 did not isolate MANIFEST append + file-only flush.

**Status: run — see [E37-RESULTS.md](E37-RESULTS.md).** E37 executed this
proposal on the same rig, with the C4 arm as specified above and, in addition,
two arms that do not mirror the Win32 calls at all: the guest program links
this repository's own Windows environment and calls `WritableFile::Sync()`
(arm L1) and `leveldb::SetCurrentFile()` (arm L2). The E37 report also
records which of the proposed variants were and were not run, the invalid
trials, and the limits of the crash model.

## What became stronger

* E33.1's L3 set is thread-strict on the shipped rerun artifact; the rule is
  now enforced by a gate rather than by prose.
* E34/E35's journals are FUA-free; the cut rule does not discard FUA-durable
  writes in this dataset.
* The E35 P3 outcome is not a cut artefact; it survives BEST and is produced
  by replay/mount.
* The shipped CURRENT publish shape does not publish at 0, 100 or 1000 ms —
  the fix must add a flush, not wait.
* E34 B (create + target-file flush) and E36 S1 (SST create/write + file
  flush) each publish 30/30. E36 M1 (MANIFEST append + parent-dir + volume-root
  + file flush) publishes 30/30 as a superset control; no file-only MANIFEST
  arm was run. The no-flush arms leave a right-sized **zero-filled** file 7/30
  — a state an existence/length check would accept.

**Bottom line:** the experiments support target-file flushing as an effective
publication mechanism under the tested model, but the Windows API guarantee for
namespace durability remains unconfirmed pending Microsoft's response. (E37
measured the shipped combination itself; it does not change that the
*documented* API guarantee is still unanswered.)

## What remains unresolved

* What NTFS replay does with the partial rename transaction once the cut lands
  at a phase boundary (T6 locates the boundary; the replay behaviour inside
  NTFS is still a black box). The observed phase mapping is not an NTFS
  ordering contract.
* Whether `FlushFileBuffers` on the renamed target is a documented namespace
  publication guarantee (as opposed to an observed effect under this model),
  and whether `MOVEFILE_WRITE_THROUGH` plus a target flush has a stronger or
  identical documented contract. Both await Microsoft's response.
* Whether any of this survives on a physical power cut or a non-QEMU stack
  (Tier-2; unchanged).
* E33.1 worker-thread attribution beyond writes (impossible with the current
  provider; needs a different ETW provider or a kernel-side trace).
* Whether `ZeroEndOfFileRecord` contributes to the P2z zero fill or is part of
  the ordinary create sequence. T7 separates P2z from P0 by the presence of
  the file's metadata records and the absence of any non-resident data record;
  deciding the role of that one op needs the redo payloads decoded.
* Whether the exact PR #4 sequence (write-through rename **plus** target
  flush) survives this rig; no E36 arm tested that combination. **Answered in
  E37** ([E37-RESULTS.md](E37-RESULTS.md)): the C4 arm ran it, the linked
  arms ran the shipped `RenameFile` and `Sync()` themselves, and arm L3 ran
  `Sync()` + `SetCurrentFile()` back to back (31/31 P1) — the complete commit
  shape, verified as a MANIFEST-content + CURRENT-target pair.
