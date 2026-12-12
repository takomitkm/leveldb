# E35 — LevelDB's real commit order under the power cut (pre-registered)

**Date:** 2026-11-30
**Status:** harness implemented, no trials yet
**Depends on:** E34.2 (immediate trigger, journal last-FLUSH cut, R0–RX
classification), E17/E21 (`FlushFileBuffers(parent dir)` flushes an empty set;
the volume-root flush is what moves namespace metadata), E29/E30
(`MOVEFILE_WRITE_THROUGH` issues no flush).

> **E36 correction (2026-12-11, updated 2026-12-12):** the E36 branch of
> `util/env_windows.cc` no longer performs the volume-root flush inside
> `Sync()` — it was withdrawn (E26: a non-elevated user cannot open a volume
> root with GENERIC_WRITE). GitHub `main` after PR #4 still contains the root
> step; that difference does not affect the S/M file-content result. M1 ran
> as a three-step *superset* control (parent-dir + volume-root + file flush).
> The S/M results do not depend on the root step: a file-level
> `FlushFileBuffers` alone publishes 30/30 in both shapes under the tested
> model. See E36-RESULTS § S/M.

## Implementation status

| Piece | State |
|---|---|
| `e35-probe.cpp` (sst/append/publish, arms S0/S1/M0/M1/C1/C2/C3, content signature, `MODE=prep`) | in tree; MSVC build green (runs 46377499103, 46378452468, 46398217968), mingw build clean |
| `e35-prep.sh` / `e35-run.sh` / `e35-matrix.sh` | in tree; **run on the rig** |
| `e35-classify.py` (P0/P1/P2/PX, aggregate + per-trial CSV) | in tree; 14 self-tests in `e35-selftest.py` |
| WinPE ISO with the E35 probe (`pe-e35.iso`) | **built** (MSVC probe in both WIM indexes; the boot traps are in [E35-STATUS.md](E35-STATUS.md)) |
| E35 baseline (`e35-base.img`) | **built** with `MODE=prep` and the MSVC probe |
| Pilot, one trial per arm | **7/7 done**: S1/M1/C2 = P1, S0/M0/C1/C3 = P0 |
| Matrix | **C1/C2/C3 x 30 done** ([E35-RESULTS.md](E35-RESULTS.md)); S0/S1/M0/M1 x 30 not started |

## Question

`util/env_windows.cc` in this repo implements the Windows dir-flush patch:
`WritableFile::Sync()` flushes the parent directory **and the volume root**
when the file is a manifest, and `RenameFile()` uses
`MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.

Do those calls make LevelDB's three commit steps durable when a power cut
lands immediately after the last API returns?

* **E35-A** SST create + sync
* **E35-B** MANIFEST append + sync
* **E35-C** CURRENT publish: `WriteStringToFileSync(tmp)` then
  `RenameFile(tmp, CURRENT)`

This is the experiment E33/E34 were built for: E34 measured a bare file
create; LevelDB never does a bare create, it does these three steps in order
and only then acknowledges the write.

## Precondition (from the E34 process)

* The database directory already exists and is itself durable: every trial
  starts from a fresh copy of a baseline image that already contains
  `/e35/db`, `MANIFEST-000002` and `CURRENT = MANIFEST-000002\n`.
* **A freshly created database directory is not covered here** (it is a
  separate group: the directory's own entry has to be durable before
  anything inside it can be).
* Obsolete-file deletion (`DeleteObsoleteFiles`) is not covered.

## Shapes as implemented (pin the source commit in the report)

| Step | Calls the env actually makes |
|---|---|
| SST | `CreateFileW(CREATE_ALWAYS)` + `WriteFile` + `WritableFile::Sync` = `FlushBuffer` + `FlushFileBuffers(file)`; **not** a manifest, so no directory/root flush |
| MANIFEST | `WriteFile` append + `Sync` = `SyncDirIfManifest` (parent-dir flush + volume-root flush) + `FlushFileBuffers(file)` |
| CURRENT | `WriteStringToFileSync(tmp)` (create + write + `FlushFileBuffers(tmp)`) then `RenameFile` = `MoveFileExW(REPLACE_EXISTING\|WRITE_THROUGH)` |

## Arms (30 trials each, randomised and interleaved)

| Arm | Operation | Candidate durability step |
|---|---|---|
| **S0** | create `000003.sst`, write 4 MiB | none (control) |
| **S1** | create `000003.sst`, write 4 MiB | `FlushFileBuffers(sst)` |
| **M0** | append one ~100 B record to `MANIFEST-000002` | none (control) |
| **M1** | append one ~100 B record | parent-dir flush + volume-root flush + `FlushFileBuffers(manifest)`, in that order |
| **C1** | write `000003.dbtmp` = `MANIFEST-000003\n`, flush it, rename to `CURRENT` | nothing after the rename |
| **C2** | same | `FlushFileBuffers(CURRENT)` after the rename |
| **C3** | same | `MoveFileExW(..., MOVEFILE_WRITE_THROUGH)` (the shipped shape) |

Crash point: the E34.1 immediate trigger — the probe dirties the fixed-offset
token right after the last arm API returns; the host kills QEMU
(`TerminateProcess`), and the journal is replayed to the last FLUSH barrier.

## Read-back (recovery guest, after Windows' own replay)

Presence is not enough; the experiments check content:

* **S**: file size == 4 MiB and FNV-1a of the whole file matches the written
  content; a truncated or absent file is not "published".
* **M**: `size == old_size + record_size` and the tail bytes equal the
  appended record; `old_size` is recorded from the manifest at `op_start`.
* **C**: the content of `CURRENT` is compared byte for byte with
  `MANIFEST-000002\n` (old) and `MANIFEST-000003\n` (new); the temp name's
  presence is recorded separately.

## Classes

| Class | Meaning |
|---|---|
| **P1 published** | the new state is what LevelDB would read after recovery |
| **P0 old** | the previous state is intact (CURRENT still points at the old manifest) — crash-consistent, not durable |
| **P2 corrupt** | torn/partial content (for CURRENT: neither of the two exact strings — a database that would not open) |
| **PX invalid** | missing evidence (no manifest / no recovery report) |

The reported figure per arm is the count in each class plus the one-sided
95% upper bound on "P0+P2" for arms with zero such outcomes (3/N: 9.5% at 30).

## What E35 would establish

* Whether the shipped `Sync()` sequence (parent-dir + volume-root flush)
  makes a MANIFEST append survive — the step the patch claims.
* Whether the shipped CURRENT publish survives: if C3 lands in P0, a
  re-opened LevelDB rolls back to the previous manifest after a successful
  `Put`+`fsync`, which is the durability contract failing at the publish
  step, not at the data steps.
* Which of the three CURRENT variants is actually sufficient in this model
  (C1 vs C2 vs C3), i.e. whether flushing the renamed target adds anything
  over `MOVEFILE_WRITE_THROUGH`.

## What E35 would NOT establish

* Physical-media behaviour: same QEMU `blklogwrites` model and last-FLUSH cut
  as E34.
* Anything about a freshly created database directory, delete of obsolete
  files, manifest rotation, compaction, or multi-threaded commits.
* That a "P1 at 30/30" arm is durable in general: 30 zero-failure trials
  bound the failure rate at 9.5%, no more.
* That a P0 outcome means data loss to the application — LevelDB falls back
  to the previous manifest; what is lost is the acknowledged commit.

## Artifacts

* Probe: `e35-probe.cpp` (E34 probe plus `append` and `publish` ops and the
  content signature in recovery mode).
* Runner: `e35-run.sh` / `e35-matrix.sh` (same launch → trigger-kill → replay
  → recover → decode path as `e34-run-immediate.sh`).
* Analysis: per-trial JSON with the read-back signature, `e35-aggregate.py`
  with the P0/P1/P2 table and bounds.
* Machine-readable: `e35/results/aggregate.json`, `trials.csv`.
