# E35 — Results (CURRENT publish, C1/C2/C3 x 30)

**Date:** 2026-12-01
**Branch:** `e34-ntfs-index-crash-replay`
**Plan:** [E35-PLAN.md](E35-PLAN.md)
**Status:** [E35-STATUS.md](E35-STATUS.md)
**Machine-readable:** [e35/results/c-matrix/aggregate.json](e35/results/c-matrix/aggregate.json), [e35/results/c-matrix/trials.csv](e35/results/c-matrix/trials.csv)

## What was run

90 trials on the school QEMU rig, C1/C2/C3 interleaved, 30 per arm, MSVC
probe, `MODE=immediate` (the E34.1 trigger: the guest dirties a fixed-offset
token right after the last API returns; the host kills QEMU, and the
`blklogwrites` journal is replayed to the last FLUSH barrier). The recovery
guest boots on the cut image, Windows performs its own NTFS replay, and the
probe reports the content of `CURRENT` (size, FNV-1a, hex tail).

Baseline: `e35-base.img` built by `MODE=prep` from inside the guest -
`/e35/db` containing `MANIFEST-000002` (25 B) and `CURRENT` =
`MANIFEST-000002\n` (16 B), both flushed, plus a parent-dir and volume-root
flush. Every trial starts from a fresh copy of that image.

The three publish shapes all do the same first two steps, exactly as
`WriteStringToFileSync` does: write `MANIFEST-000003\n` to `CURRENT.tmp`,
`FlushFileBuffers(tmp)`, close. They differ only after that:

| Arm | After the temp flush |
|---|---|
| **C1** | `MoveFileExW(tmp, CURRENT, MOVEFILE_REPLACE_EXISTING)`, nothing else |
| **C2** | the same rename, then `FlushFileBuffers(CURRENT)` |
| **C3** | `MoveFileExW(tmp, CURRENT, MOVEFILE_REPLACE_EXISTING \| MOVEFILE_WRITE_THROUGH)` - **the shape `util/env_windows.cc` ships** |

## Results

| Arm | P1 published | P0 old | P2 torn | P3 CURRENT absent | Valid |
|---|---|---|---|---|---|
| **C1** plain rename | 0 | **30** | 0 | 0 | 30 |
| **C2** rename + flush target | **30** | 0 | 0 | 0 | 30 |
| **C3** `MOVEFILE_WRITE_THROUGH` (shipped) | 2 | 20 | 0 | **8** | 30 |

* **C2**: zero failures in 30 trials, one-sided 95% upper bound on the
  failure rate **9.5%**.
* **C3**: 28/30 did not publish. The 8 `P3` cases are not torn files: after
  replay the directory contains `CURRENT.tmp` (16 B, intact) and
  `MANIFEST-000002`, but no `CURRENT` at all. Wilson 95% interval for the P3
  rate: **14.2% - 44.5%** (8/30 = 26.7%). C3's 2 published trials are the
  nondeterministic write-through landing E29/E30 also saw.

> **Superseded mechanism wording (kept only as history).** An earlier version
> of this section said the replace-style rename "removed the old name and never
> committed the new one". E36 showed that this was the visible symptom, not the
> mechanism. The T6 decoder-level reconstruction of the tested logs gives the
> rename's record sequence as: (1) `DeleteIndexEntryRoot` for the old `CURRENT`,
> (2) `DeleteIndexEntryRoot` for `CURRENT.tmp`, (3) `CreateAttribute` for the new
> `FILE_NAME` (`CURRENT`), (4) `UpdateFileNameRoot` to update the index root (in
> one observed trial `AddIndexEntryRoot(CURRENT)` appears instead), and
> (5) `ForgetTransaction`. The observed P3 recovery state corresponds to an
> intermediate phase after the deletion records and before the root update made
> the new name visible. E36-T3 also showed that this state survives a BEST cut
> (every submitted write applied) in 8/8 P3 trials, and E36-T5-lite showed that
> a brand-new target name is lost in 20/20 C3 trials — so the state is not a
> LAST-cut artefact and is not a replace-specific effect. This sequence is a
> decoder-level reconstruction from one NTFS build under one crash model, not a
> documented NTFS ordering guarantee and not a complete explanation of all NTFS
> rename recovery behaviour. See [E36-RESULTS.md](E36-RESULTS.md) §T3, §T5-lite
> and §T6, and [E36-AUDIT.md](E36-AUDIT.md) §3.1-3.3.

**E36 correction (2026-12-07, extended 2026-12-09).** The rate table above is
unchanged. In a P3 trial (`C3-imm-027`) and a P1 trial (`C3-imm-001`) the
pre-recovery index root still maps `CURRENT` to the old record (0x27) while the
`$LogFile` carries the rename to 0x28; the missing `CURRENT` appears only after
Windows' own replay. BEST-cut replay of all eight P3 journals still ends with
no `CURRENT` in 8/8, so the outcome is not an artefact of the last-FLUSH cut.
The fix (PR #4) stands; the mechanism is a replay-time effect localised by
E36-T6 to the phase sequence above. E36-T5-lite (2026-12-09) adds: a rename to
a brand-new name (no replace) also loses its target 20/20 under this shape,
while flushing the target publishes either name 20/20 — the defect is "the
rename add record never became durable", not the replace semantics.

### What this means for LevelDB

* `CURRENT` missing is worse than a lost commit: `DB::Open` reads `CURRENT`
  to find the manifest, so the database cannot be opened at all without
  manual repair. In this model the shipped publish shape produces that state
  in about a quarter of the cuts (8/30, Wilson 95% interval 14.2%–44.5%; not
  a universal rate).
* A flushed target (`C2`) published in all 30 trials here and in E36's delayed
  and brand-new-name arms; 30 zero-failure trials bound the failure rate at
  9.5%, not at zero. The cost is one extra `FlushFileBuffers` on the renamed
  `CURRENT` per version change (rare compared with SST writes), not per write.
* C1 (plain rename, no flush) always rolls back to the old `CURRENT`: the
  database opens, the acknowledged commit is lost - crash-consistent, not
  durable. That is the behaviour a filesystem without a directory fsync
  gives.

## Pilot for the other two commit steps (n=1 per arm, link validation only)

| Arm | Shape | Class |
|---|---|---|
| S1 | SST create + `FlushFileBuffers(sst)` | P1 (4096 B, FNV matches) |
| S0 | SST create, no flush | P0 (absent) |
| M1 | MANIFEST append + parent-dir + volume-root + file flush | P1 (record intact) |
| M0 | MANIFEST append, no flush | P0 (append invisible) |

Evidence: `e35/results/pilot/`. The S/M arms are **not** at 30 trials, so
they carry no rate; only the mechanism is confirmed (the E34-style flushes
do what the patch intends for those two steps).

## Harness notes

* 1 of 90 trials hung during boot (no probe event within 600 s, empty
  journal). The runner killed the guest and the trial was re-run
  successfully; the re-run is the one counted. Nothing else failed.
* Probe binary: MSVC build from CI run 46398217968, patched into both WIM
  indexes of a rebuild of the E34 WinPE ISO. The four ISO traps (missing
  `/BOOTMGR`, `genisoimage -N -d`, an orphan QEMU holding the image, the
  standard `etfsboot.com`) are recorded in [E35-STATUS.md](E35-STATUS.md).
* One retry of the classifier: "CURRENT absent" was first folded into P2;
  the 8 C3 cases are a distinct failure mode and now have their own class
  (P3). The per-trial CSV shows the raw size/sig/tail either way.

## What this does NOT establish

* Physical media: the storage model is QEMU `blklogwrites` with an offline
  last-FLUSH cut (E34-PLAN §15 applies in full); BEST-cut replay still models
  writes submitted to QEMU, not a physical power cut.
* SST and MANIFEST at 30 per arm: only one pilot trial each here; the 30-trial
  S/M arms are in [E36-RESULTS.md](E36-RESULTS.md) §S/M.
* Anything about a freshly created database directory, obsolete-file
  deletion, manifest rotation, compaction, or concurrent commits.
* That C2 is durable in general: 30 zero-failure trials bound the failure
  rate at 9.5%, not at zero, and the exact PR #4 combination (write-through
  rename **plus** target flush) was not itself a separate E35 arm.
* Any documented Windows API guarantee of namespace durability. These are
  observed outcomes under the tested QEMU/NTFS crash model.
