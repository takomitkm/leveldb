# E38 — Cross-platform fs-order durability workloads and the Windows crash rig

**Date:** 2026-12-14
**Branch:** `e34-ntfs-index-crash-replay`
**Predecessor:** [E37-RESULTS.md](E37-RESULTS.md) (the production-shape linked arms)
**Reference workload:** MySQL PR #895 comment `6942852689` (the `fs-order` tool:
seven create/rename/delete-vs-sync orderings, checked after a power-cycle)

## Scope and intent

This pass turns the read-only audit of LevelDB's own durability code plus the
MySQL `fs-order` scenario ideas into:

1. a **portable** workload library (`util/fs_order_*.{h,cc}`) with seven
   state machines, per-sub-step control, a verifier, and three platform
   back ends (POSIX, raw Win32, and the **production `leveldb::Env`**);
2. **CI-runnable** unit tests on Linux and Windows for the seven workloads,
   the MANIFEST `Sync()` call order, the Windows non-elevated path, and the
   CURRENT publication fault injection;
3. a **crash-rig** arm set (E38) that runs the seven workloads, and the real
   production Env path, under the QEMU + `blklogwrites` + Windows-NTFS-replay
   model already proven in E34–E37.

The `fs-order` **source code** is not copied: the comment carries an Oracle
copyright with no BSD grant. Only the seven scenarios, their state transitions
and their invariants are re-implemented here, in LevelDB's style and license,
and every invariant was re-audited (see the table below).

## Audit baseline (what already existed before this pass)

**POSIX** (`util/env_posix.cc`):
`WindowsWritableFile`/`PosixWritableFile::Sync()` order is
`SyncDirIfManifest()` → `FlushBuffer()` → `SyncFd(fd_)`; `SyncDirIfManifest()`
opens the parent with `O_RDONLY` and calls `SyncFd`, i.e. a real directory fd.
`SetCurrentFile()` (`db/filename.cc`) writes `TempFileName` = `<db>/000003.dbtmp`
via `WriteStringToFileSync` then `RenameFile`. POSIX `RenameFile` is a plain
`std::rename` and does **not** sync the parent directory. `env_posix_test.cc`
had **no** test of the MANIFEST directory-sync behaviour; `env_test.cc`
`ReadWrite` only exercised file write/Sync/Close/read round-trip.

**Windows** (`util/env_windows.cc`):
`Sync()` = `SyncDirIfManifest()` (parent dir opened `GENERIC_WRITE` +
`FILE_FLAG_BACKUP_SEMANTICS`, flushed) → `FlushBuffer()` →
`FlushFileBuffers(handle)`. `RenameFile()` = `MoveFileExW(REPLACE_EXISTING|
WRITE_THROUGH)` → reopen target `GENERIC_WRITE` → `FlushFileBuffers(target)`.
Because `IsManifest()` matches only the basename prefix `MANIFEST`, the temp
file `000003.dbtmp` does **not** trigger a directory flush, so the shipped
CURRENT publication contains **no** parent-directory flush at all — its
namespace durability rests entirely on the write-through rename plus the target
flush. Existing Windows tests: `ManifestSyncDoesNotRequireVolumeRootWrite`
(non-elevated red/green, added in E37), `ManifestSyncFlushesDirectory` (live
smoke), and the `CurrentPublishTest` suite on `MemEnv` (cleanup semantics, not
NTFS crash consistency). None of these assert the **order** of the four Sync
sub-steps, and none ran the seven fs-order scenarios.

## Gap → what this pass adds

| Area | Before | Added by E38 |
|---|---|---|
| MANIFEST `Sync()` order (POSIX) | untested | `env_posix_test.cc`: order, non-manifest skip, repeat, dir-open/dir-flush/file-write/file-flush failure injection, fd-leak guard |
| MANIFEST `Sync()` order (Windows) | untested | `env_windows_test.cc`: same five, plus handle-leak guard via `GetProcessHandleCount` |
| Production Env path for CURRENT | `MemEnv` only | `fs_order_test.cc` drives workloads through the real `leveldb::Env`; E38 rig runs it on NTFS |
| Seven fs-order scenarios | none | `util/fs_order_*` portable library + CI tests on both platforms |
| Sync-policy separation | conflated | explicit `no-sync`/`file-only`/`parent-dir`/`production`/`production+dir`/`experimental-volume-root`; POSIX `fsync`/`fdatasync` kept separate; Windows has no fake `fdatasync` |

## The test seam (small, not a mock framework)

`util/env_test_hooks.{h,cc}` adds one file-scope function pointer
`env_internal::g_sync_hook`, called at the four `Sync()` sub-steps (dir-open,
dir-flush, file-write, file-flush) in `env_posix.cc` and `env_windows.cc`.
Production builds leave it null; every call site is one predictable branch
(`RunSyncHook` returns 0). Tests install a hook to assert the **order** and to
inject a failure at a chosen sub-step, then check the error propagates, the
same handle stays usable afterwards, and no descriptor/handle leaks on the
error path. This is the "range-limited seam" the plan asked for, not a global
API mock.

## Evidence layers (kept separate; never substituted)

| Layer | What it proves | What it does NOT prove |
|---|---|---|
| `fs_order_test.cc` on `leveldb::Env` | the seven state machines and the verifier logic run correctly through the production API, in-process | anything about durability across a crash |
| `env_posix/windows_test` Sync-order + fault injection | the shipped code calls the four sub-steps in the documented order and returns errors | real disk durability |
| E38 crash rig, `R/D/O` arms (raw Win32) | the Win32 primitives publish under the tested model | that the product uses that exact hand sequence |
| E38 crash rig, `E/Z/Y` arms (**production Env**) | the shipped `Env::Sync`/`RenameFile` publish under the tested model | a documented Windows guarantee; a physical power cut |
| physical power-cut | — | **not performed in any pass; not claimed** |

The raw-Win32 arms (`R/D/O`) are a **control** to compare against; they never
stand in for the production-Env arms (`E/Z/Y`), which are the product path.

## Seven workloads: transitions and invariants

All data files hold append-only 8-byte records; a file's value is its last
record (a trailing partial record is a torn append tail and is ignored, like a
log reader). File names are strictly decimal (`to_string(i)==name`). Each
workload's `Prepare()` and every sub-operation's return status are checked;
operations that fail stop the trial (never silently ignored). `analyze_e38.py`
re-derives the invariant **independently** from the recovery snapshot and flags
a `BADG` disagreement against the guest's own verify.

| # | Workload | Step sub-ops (crash can cut at any) | Recovered-state invariant |
|---|---|---|---|
| 0 | `create_before_delete` | create(i+1), sync-file, sync-dir, close, unlink(i) | 1–3 files, consecutive numbers |
| 1 | `delete_before_create` | unlink(i), sync-dir, create(i+1), sync-file, close | 0 or 1 file |
| 2 | `rename_before_rename` | rename(i→i+2), sync-dir | exactly 2 files, consecutive |
| 3 | `rename_before_write_to_another_file` | rename(i→i+2), sync-dir, open(i+1), write(i+3), sync, close | file n holds n or n+2; file n+1 holds n+1 |
| 4 | `rename_before_write_to_log` | rename(i+1→i+2), sync-dir, log write(i+2), sync, close | log value n ⇒ other file is n or n+1 |
| 5 | `delete_before_write_to_log` | create(i+1), sync, close, unlink(i+1), sync-dir, log write(i+1), sync, close | survivor (if any) is n+1, the deleted name |
| 6 | `create_before_write_to_log` | unlink(i+1), create(i+2), sync, close, sync-dir, log write(i+2), sync, close | survivor is n or n+1; if both, they are exactly {n, n+1} |

These match the original tool's allowed old/new/intermediate states; the
`write_to_another_file` value model is restated for append-only records
(the original used `pwrite` at offset 0, which `leveldb::Env` does not expose).

## Status

- Portable workload library + POSIX/Env Windows/CI tests: **implemented, built
  and green** — Linux WSL full run: `leveldb_tests` 272/272, `env_posix_test`
  32/32, ctest 5/5 (including `fs_order_test`, `fs_order_posix_test`); Windows
  files cross-compile clean under MinGW and the guest probe links against the
  tree's own `libleveldb.a` with the production `SyncDirIfManifest` /
  `WindowsEnv::RenameFile` / `WriteStringToFileSync` symbols present.
- Fork CI on `987ab44`: **17/17 check-runs success**, including `win-quick`
  (`fs_order_test` 6/6, `fs_order_windows_test` 5/5, `env_windows_test`
  11 passed + 1 skipped — the non-elevated case honestly skipped because the
  hosted runner is elevated, not counted as a pass) and the full macOS 26
  clang debug/release matrix (an initial macOS build failure from referencing
  `fdatasync` on a platform without it was found by CI and fixed by guarding
  the call under `HAVE_FDATASYNC`, matching `env_posix.cc`).
- E38 crash rig on the school machine: `pe-e38.iso` built with the E37 recipe
  (probe injected into both WIM indexes; extracted copy md5-matches the local
  probe) and md5-verified on the rig. Two real-rig defects were found and fixed
  during the prep/pilot bring-up, both recorded here rather than hidden:
  (1) the first probe revision wrote the crash trigger to a newly created
  `TRIGGER.TXT` seeked to offset 3114496, but the host watcher polls the
  **pre-baked `E34TRIG` file at that fixed volume offset** — the token landed
  at volume offset 6232064 and the watcher timed out; the probe now opens
  `E34TRIG` with `OPEN_EXISTING` and writes from offset 0, byte-for-byte like
  `e35-probe.cpp`. (2) `e38-run.sh` used `mkdir` for the per-trial directory,
  which fails when the `e38/` parent does not exist yet; changed to `mkdir -p`.
  With both fixes, `e38-prep.sh` completed successfully: `prep_result ok=true`,
  `e38-base.img` sha256 `0e4d4769...` and a `detected` kill receipt carrying
  `E34CUT,PREP,0,...`.
- First production-Env pilot trial (`E38-E-w0s0c0-1`, arm E / workload
  `create_before_delete` / step 0 / cut 0 = crash right after `create`):
  **completed end to end and classified PASS**. The guest ran the real
  `leveldb::Env` create through the linked workload, the host kill receipt
  (`E34CUT,E,1,...`) shows a detected/terminated QEMU, the journal was replayed
  to `LAST`, and the recovery boot reported a readable snapshot with
  `recover_verify ok=true`; `analyze_e38.py` independently re-derived the
  invariant from the snapshot and agreed (PASS, not BADG/INVALID). The raw
  evidence (both manifests, both kill receipts, `run.log`, `probe.txt`) is in
  `docs/powercut/e38/results/E38-E-w0s0c0-1/` with `pilot.csv`/`pilot.json`.
  This proves the probe/classifier chain on a real VM; it is one trial, not a
  reliability claim.
- Full trial matrix: **pending** (see the matrix-size note below).
- CI integration: new suites run in the Windows quick gate and full matrix; the
  production-Env crash result is rig-only (hosted runners cannot power-cycle a
  VM).

Nothing here claims a physical power cut or a documented Windows
namespace-durability guarantee. The Windows API contract remains unconfirmed
pending Microsoft's response (see E36/E37).
