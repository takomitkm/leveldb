# E37 — The production shapes on the crash rig (linked arms) and the C4 arm

**Date:** 2026-12-13
**Branch:** `e34-ntfs-index-crash-replay` (local HEAD at the time of the run:
`bd940b5`; the probe change of this pass is committed separately)
**Predecessor:** [E36-RESULTS.md](E36-RESULTS.md) §"Proposed arm: E37 / C4"
**Evidence:** [`docs/powercut/e37/`](e37/) (trial directories, the runners, the
classifier, the host-side test output)

**Status: the experiments below ran on the rig; every number in the tables is
produced by `analyze_e37.py` from the raw per-trial evidence, and the tables
are rendered from its output (`render_e37_tables.py`), not transcribed.**

## What this pass was for

E36 left one production claim unmeasured: the shipped Windows sequence on this
branch is

1. `WindowsWritableFile::Sync()` → `SyncDirIfManifest()` (parent-directory
   flush, `GENERIC_WRITE` handle, **no volume-root flush**) → `FlushBuffer()`
   (the buffered record is written) → `FlushFileBuffers(file)`;
2. `WindowsEnv::RenameFile()` → `MoveFileExW(MOVEFILE_REPLACE_EXISTING |
   MOVEFILE_WRITE_THROUGH)` → reopen the target with `GENERIC_WRITE` →
   `FlushFileBuffers(target)`;
3. `SetCurrentFile()` → `WriteStringToFileSync(000003.dbtmp)` →
   `RenameFile(000003.dbtmp, CURRENT)`.

E36 measured the *pieces* (C2 = plain rename + target flush, C3 = write-through
alone, M1 = dir + volume-root + file flush as a superset control) but never the
combination the product actually executes, and never the MANIFEST shape
without the volume-root step. E36 therefore left the production shape as
"expected to publish, not independently validated", and this pass is the
measurement of that claim.

Two additional questions were on the table:

* does the shipped `Sync()` still work for a **non-elevated** user whose
  volume root cannot be opened with `GENERIC_WRITE` (the reason the
  volume-root step was removed)?
* is the `LogAndApply()` cleanup fix (`3668b56`) covered by executable tests?

The second is answered by the unit tests, not by the crash rig; it is reported
here only to keep the five conclusions together.

## Method

### Two ways of asking the same question

Hand-mirroring the Win32 calls in the guest probe is what E35/E36 did, and it
is fragile: while preparing this pass, the hand-mirrored M2 arm turned out to
differ from the production code in two ways (the order of the directory flush
relative to the data write, and the access rights of the directory handle),
and the first linked build ran in the wrong directory. Both were found by
reading the raw events, and both are recorded below. The decisive arm
therefore mirrors nothing: the guest program links this repository's own
Windows environment and calls it.

| Arm | What the guest program does | What is measured |
|---|---|---|
| **L1** (`OP=lsync`) | `Env::NewAppendableFile()` (append to the existing `MANIFEST-000002`) or `Env::NewWritableFile()` (create `MANIFEST-000003`), then `Append()`, `Sync()`, `Close()` | the production MANIFEST `Sync()`, including `SyncDirIfManifest()` |
| **L2** (`OP=lpub`) | `leveldb::SetCurrentFile(env, dir, 3)` for `CURRENT`; the same two calls (`WriteStringToFileSync` + `RenameFile`) for a brand-new name | the production CURRENT publication |
| **L3** (`OP=lcommit`) | `NewWritableFile(MANIFEST-000003)` → `Append(4096 'E')` → `Sync()` → `Close()` → `leveldb::SetCurrentFile(env, dir, 3)`, back to back | the full production commit shape: the two steps above, run consecutively |
| **C4** (`OP=publish`) | hand-mirrored: write `CURRENT.tmp`, flush it, `MoveFileExW(REPLACE_EXISTING\|WRITE_THROUGH)`, reopen the target `GENERIC_WRITE`, flush it | the PR #4 rename combination, for comparison with E35/E36 |
| **M2** (`OP=append`/`OP=sst`) | hand-mirrored: parent-directory flush with a `GENERIC_WRITE` handle, then the data write, then the file flush | the production `Sync()` shape without LevelDB in the guest |

The linked build is selected with `-DE37_LINK_LEVELDB`; the plain build (what
CI and the rehearsal build) is unaffected. The linked binary was produced on
the rig from the same source tree the tests were built from, and the copy
inside the ISO was verified byte-for-byte against it. The binary also carries
the production symbols themselves — `leveldb::SetCurrentFile`,
`leveldb::WriteStringToFileSync` and `WindowsWritableFile::SyncDirIfManifest`
are all present in `nm -C` output of the guest executable
(`host/linked-symbols.txt`), so the calls are the repository's, not a
look-alike.

### The exact API sequence that was exercised

Read off the shipped source (`util/env_windows.cc`, `db/filename.cc`) of this
branch, in call order:

**`WindowsWritableFile::Sync()`** — used for the MANIFEST (arm L1):

1. `SyncDirIfManifest()` — only when the file's base name starts with
   `MANIFEST`: `CreateFileW(dirname, GENERIC_WRITE,
   FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, OPEN_EXISTING,
   FILE_FLAG_BACKUP_SEMANTICS)` and `FlushFileBuffers(dir)`. **No volume-root
   open and no volume-root flush** (removed in `3668b56`).
2. `FlushBuffer()` — `WriteFile(handle_, buf_, pos_)`.
3. `FlushFileBuffers(handle_)`.

**`WindowsEnv::RenameFile()`**:

1. `MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
2. `CreateFileW(to, GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE|
   FILE_SHARE_DELETE, OPEN_EXISTING,
   FILE_ATTRIBUTE_NORMAL|FILE_FLAG_BACKUP_SEMANTICS)`.
3. `FlushFileBuffers(target)`.

**`SetCurrentFile()`** (arm L2) — and one detail worth stating, because it is
easy to assume otherwise:

1. `WriteStringToFileSync(env, "MANIFEST-000003\n", "<db>/000003.dbtmp")` →
   `CreateFileW(tmp, GENERIC_WRITE, share 0, CREATE_ALWAYS)`, `Append()`,
   `Sync()`, `Close()`.
2. `RenameFile(tmp, "<db>/CURRENT")` → the three calls above.

The temporary file is named **`000003.dbtmp`**, not `MANIFEST-000003.dbtmp`:
`IsManifest()` only looks at the base name's `MANIFEST` prefix, so the
temporary file's `Sync()` performs **no parent-directory flush**, and
`RenameFile()` does not flush the parent directory either. The shipped
CURRENT publication therefore contains **no directory flush at all**; its
namespace durability rests entirely on the write-through rename and the
target flush. Arm L2 exercised exactly that sequence, and arm C4 exercised
the same two calls mirrored by hand (with `CURRENT.tmp` as the source name).

### Crash model (unchanged from E34/E35/E36)

* QEMU 11.1.2, TCG, `-smp 8`, 4 GiB, WinPE 19041 guest, the rig's QEMU build.
* The tested disk runs through `blklogwrites`; the crash is a **terminated QEMU
  process** (`TerminateProcess`), not a power cut and not a physical failure.
  Windows' own NTFS replay then runs when the image is booted again.
* The journal is replayed offline to the **last FLUSH barrier** (`e14_analyze.py
  replay ... LAST`), and the result is the image the recovery boot sees.
* This is a *process kill* crash model. It does not simulate a power cut, and
  nothing here is evidence about one.

### Baseline

Every trial starts from the same copy of the E35 baseline image:

```
e35-base.img  md5 4d500734ed1f6f5c571c2f145f2167e8  4294967296 bytes
```

The baseline holds `C:\e35\db` (file record `281474976710693`) with
`MANIFEST-000002` = 25 bytes (`E35-SEED-MANIFEST-000002\n`) and `CURRENT` =
16 bytes (`MANIFEST-000002\n`). The classifier rejects any trial that did not
run in that directory, that did not see that directory record, or whose target
was not in its baseline state before the operation.

### Probe revisions (and what each one cost)

| Probe | ISO | Content | Trials it produced |
|---|---|---|---|
| r1 | `pe-e37.iso` | C4 + M2 as first written (M2 flushed the parent directory *after* the data write, with a `GENERIC_READ\|FILE_APPEND_DATA` handle) | the C4 pilot and the invalid M2 arm |
| r2 | `pe-e37b.iso` | M2 in production order (`GENERIC_WRITE` directory handle, directory flush *before* the data write) | the M2 cross-check arm |
| r3 | `pe-e37c.iso` | r2 + the linked arms L1/L2 | the first linked smoke trial only — **invalid**: the linked ops had no default directory and ran in `C:\e34\large`, where `NewAppendableFile` created a new file instead of appending to the seed. It was caught by reading the events, not by the classifier, which is why the classifier now checks the directory and the baseline size. |
| r4 | `pe-e37d.iso` | r3 + the default directory for the linked ops + the baseline facts (`existed`, `old_size`) in the events | all reported L1/L2 trials |
| r5 | `pe-e37e.iso` | r4 + the linked arm L3 (`OP=lcommit`: MANIFEST `Sync()` then `SetCurrentFile()` back to back, verified as a pair) | all reported L3 trials |

The invalid trials are kept in the evidence (they are part of the record) and
are reported as invalid, not counted.

### Classification

`analyze_e37.py` re-derives every outcome from the raw evidence of each trial
directory and counts a trial only when the whole chain is evidenced:

* `op_end` is `ok` and the flush under test reported success;
* the kill receipt shows the guest was terminated after the trigger the probe
  writes **once the operation under test has returned** (the trigger's
  timestamp is compared with the operation's own timestamp, so a kill that
  precedes the operation is rejected);
* `run.log` shows a journal replay cut at `LAST` and a `DONE` marker, with no
  timeout or replay failure;
* the recovery boot reported a result, for the file the trial operated on.

Anything else is **PX (invalid)** and is not counted. The content classes are
E36's: `P0` old state intact, `P1` new state, `P2` neither, `P2z` right size
but the newly written bytes are zero, `P3` the published name is absent.

The signatures are FNV-1a over the whole recovered file and are compared
against the *expected* content byte for byte (for example
`FNV-1a("E35-SEED-MANIFEST-000002\n" + "R" * 4096)`), so a right-sized file
with the wrong bytes cannot pass.

## Results

| Arm / shape | Probe | n | valid | P0 | P1 | P2 | P2z | P3 | PX | P1 rate | Wilson 95% |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| C4 CURRENT d0 | r1 | 16 | 16 | 0 | 16 | 0 | 0 | 0 | 0 | 1.000 | 0.806-1.000 |
| C4 CURRENT d100 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| C4 CURRENT d1000 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| C4 XURRENT d0 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| C4 XURRENT d100 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| C4 XURRENT d1000 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| L1 MANIFEST-000002 d0 | r3 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | n/a | n/a |
| L1 MANIFEST-000002 d0 | r4 | 31 | 31 | 0 | 31 | 0 | 0 | 0 | 0 | 1.000 | 0.890-1.000 |
| L1 MANIFEST-000003 d0 | r4 | 10 | 10 | 0 | 10 | 0 | 0 | 0 | 0 | 1.000 | 0.723-1.000 |
| L2 CURRENT d0 | r4 | 31 | 31 | 0 | 31 | 0 | 0 | 0 | 0 | 1.000 | 0.890-1.000 |
| L2 XURRENT d0 | r4 | 10 | 10 | 0 | 10 | 0 | 0 | 0 | 0 | 1.000 | 0.723-1.000 |
| M2 MANIFEST-000002 d0 | r1 | 3 | 3 | 0 | 3 | 0 | 0 | 0 | 0 | 1.000 | 0.439-1.000 |
| M2 MANIFEST-000002 d0 | r2 | 9 | 9 | 0 | 9 | 0 | 0 | 0 | 0 | 1.000 | 0.701-1.000 |
| M2 MANIFEST-000003 d0 | r1 | 4 | 4 | 0 | 4 | 0 | 0 | 0 | 0 | 1.000 | 0.510-1.000 |
| M2 MANIFEST-000003 d0 | r2 | 7 | 7 | 0 | 7 | 0 | 0 | 0 | 0 | 1.000 | 0.646-1.000 |
| M2 append d0 | r1 | 3 | 0 | 0 | 0 | 0 | 0 | 0 | 3 | n/a | n/a |
| L3 MANIFEST-000003 d0 | r5 | 31 | 31 | 0 | 31 | 0 | 0 | 0 | 0 | 1.000 | 0.890-1.000 |

Invalid trials (not counted):
* `L1-MANIFEST-000002-d0-99` - trial ran in C:\e34\large, not C:\e35\db; dir_record=281474976710722, baseline directory is 281474976710693; target MANIFEST-000002 before the op: existed=None size=None, want 25-byte seed
* `M2-append-d0-1` - op_end status=append-open-failed err=2; no flush_end (candidate flush never ran)
* `M2-append-d0-2` - op_end status=append-open-failed err=2; no flush_end (candidate flush never ran)
* `M2-append-d0-3` - op_end status=append-open-failed err=2; no flush_end (candidate flush never ran)

### Arm L3: the full commit shape, back to back

Arm L3 ran the two steps E37 had measured separately as one consecutive
sequence in the guest: `NewWritableFile(MANIFEST-000003)` ->
`Append(4096 'E')` -> `Sync()` -> `Close()` ->
`leveldb::SetCurrentFile(env, dir, 3)`. Recovery checks **both** files:
the new MANIFEST must carry the full 4096-byte record *and* CURRENT must
name `MANIFEST-000003`; only then is a trial counted P1. This closes the
gap between the L1 and L2 measurements (each step alone) and the actual
commit sequence.

**31 trials, 31 valid: 31/31 P1** (Wilson 95% on the P1 rate: 0.890-1.000).

### One worked example per linked arm

The point of the linked arms is that nothing in the guest re-implements the
calls, so the evidence shows the operation's own return value. From
`L1-MANIFEST-000002-d0-98` and `L2-CURRENT-d0-98` (the two smoke trials that
validated the r4 probe; both are counted, their full event logs are in the
evidence directory):

```
L1  trial_start  op=lsync  name=MANIFEST-000002  dir=C:\e35\db
    dir_info     dir_record=281474976710693
    op_start     target=MANIFEST-000002  existed=true  old_size=25
    op_end       status=ok
    flush_end    status=leveldb-Sync  ok=true  text="OK"
    recover      present=1  size=4121  sig=97b2e3146bd0a2b5
                 tail=5252...52   (= FNV-1a of the 25-byte seed + 4096 'R')

L2  trial_start  op=lpub  name=CURRENT  dir=C:\e35\db
    dir_info     dir_record=281474976710693
    op_start     target=CURRENT  existed=true  old_size=16
    op_end       status=ok  text="OK"          (= SetCurrentFile's Status)
    flush_end    status=leveldb-publish  ok=true
    recover      present=1  size=16  sig=58b1c10d0e97bbc4
                 tail=4d414e49464553542d3030303030330a  (= "MANIFEST-000003\n")
```

The `dir_record` and the `existed`/`old_size` facts are what let the
classifier reject a trial that ran somewhere else or on a different file (the
r3 smoke trial failed exactly that check). The `sig` values are compared
against the expected content, not merely recorded.

## The non-elevated Windows check (host side, not the crash rig)

E36 removed the volume-root flush from `Sync()` because a non-elevated user
cannot reliably open the volume root with `GENERIC_WRITE`. That claim needs a
test where the volume root really *is* refused; running the test on a volume
whose root happens to be writable proves nothing.

The check was run on a real Windows host (`WIN11-HV1`) with the ordinary
non-elevated user token, in four combinations: the current `env_windows.cc`
and the pre-fix one (`41d8199`, with the volume-root flush), each with the
database on a volume whose root refuses the open and on one whose root allows
it.

| `env_windows.cc` | Database on | Volume root with `GENERIC_WRITE` | `EnvWindowsTest.ManifestSync*` |
|---|---|---|---|
| current (`bd940b5`) | `C:` | refused (`GetLastError=5`) | **2 passed** (6 ms, 15 ms) |
| pre-fix (`41d8199`) | `C:` | refused (`GetLastError=5`) | **2 failed** — both at `f->Sync()` |
| pre-fix (`41d8199`) | `D:` | allowed | 2 passed (the first `Sync()` took 29.8 s) |
| current (`bd940b5`) | `D:` | allowed | 2 passed (31 ms, 200 ms) |

The token was verified, not assumed: `TokenIsElevated=0`,
`IsInRole(Administrator)=False`, integrity label `S-1-16-8192`
(Medium Mandatory Level), user `WIN11-HV1\YiZhidi` (SID
`S-1-5-21-3567303470-1614347750-3208076449-1004`). No ACL on any volume was
modified; the refusal is the volume's own default state, and the `D:` column
is the control that shows the same test passing where the root is writable —
which is exactly why a `D:`-only run would have been uninformative.

A separate probe (`host/e37-rootopen.cpp`) opens the volume root with the same
call the pre-fix code used, and only opens and closes it; it never flushes.

The `C:` row is the discriminating one: on the volume whose root refuses the
open, the shipped code passes and the pre-fix code fails at `Sync()`. The
failure is the propagation of the volume-root open error that E36 removed.

## What the crash rig did and did not test

* Tested: the shipped `Sync()` and `RenameFile()` sequences, on a guest that
  runs this repository's own Windows environment, under a QEMU process kill
  plus Windows' own NTFS replay.
* Not tested: a physical power cut; a non-NTFS filesystem; a different NTFS
  build than the guest's; the `LogAndApply()` sequence with its own MANIFEST
  bookkeeping (the rig's MANIFEST is a synthetic seed file, and the CURRENT
  publication is `SetCurrentFile()` without a preceding MANIFEST write);
  multi-file database consistency (only the file under test is inspected).

## Conclusions

Five independent questions, answered separately. The first four are
experiment results; the fifth is a documentation question that no measurement
here can answer.

1. **Database cleanup correctness (unit level).** `VersionSet::LogAndApply()`
   must never delete a MANIFEST that `CURRENT` may already reference. The
   shipped code tracks whether `SetCurrentFile()` was entered and retains the
   MANIFEST after a failed publication, and five fault-injection tests in
   `db/version_set_test.cc` (pre-rename failure, post-rename open failure,
   post-rename flush failure, new-name publication failure, and the normal
   path) exercise that decision against a `MemEnv`. These are deterministic
   unit tests; they say nothing about the crash rig and are not counted in
   the table above.

2. **Windows native compatibility and non-elevated permission behaviour.** The
   shipped `Sync()` was run on a real Windows host with a genuinely
   non-elevated token on a volume whose root refuses `GENERIC_WRITE`: it
   passes, and the pre-fix code fails at `Sync()` on the same volume with the
   same token (table in the previous section). The ordinary user case is
   therefore covered, and the removal of the volume-root flush is what makes
   it work.

3. **MANIFEST file-content durability.** Arm L1 runs the shipped
   `WritableFile::Sync()` (parent-directory flush, no volume root) on the
   MANIFEST, both appending to the existing file and creating a new one, and
   arm M2 runs the same shape hand-mirrored. Under the tested crash model the
   appended/created content came back intact in every valid trial (table
   above), including the zero-filled `P2z` state that the no-flush arms
   produced in E36.

4. **CURRENT namespace-publication crash durability.** Arm L2 runs
   `leveldb::SetCurrentFile()` itself — the temp-file write, the write-through
   rename and the target flush — and arm C4 runs the hand-mirrored PR #4
   combination. Both published under the tested crash model in every valid
   trial (table above). This is an **observed outcome under a QEMU process-kill
   crash model with Windows' own NTFS replay**; it is not a documented Windows
   guarantee and it is not a physical power-cut result.

5. **The official Windows API contract (unchanged by this pass).** Whether
   `MOVEFILE_WRITE_THROUGH` plus `FlushFileBuffers(target)` is a *documented*
   namespace-durability guarantee, and what NTFS guarantees for a rename that
   is interrupted mid-transaction, is still Microsoft's to answer. Nothing
   measured here establishes a documented contract, and the Windows API
   documentation does not state one. The experiments raise confidence in the
   shipped sequence; they do not close the documentation question.

6. **Full commit shape (L3).** The two production steps run consecutively
   also survived in every valid trial (31/31 P1); recovery verified the
   MANIFEST content and the CURRENT target as a pair. The limitation is
   unchanged: this is the QEMU process-kill model with Windows NTFS
   replay, not a physical power cut or a documented API contract.

## What this pass does not show

* Nothing here is evidence about a physical power cut. The rig kills the QEMU
  process and then lets Windows replay its own NTFS logs.
* The rig's MANIFEST is a synthetic seed file; the CURRENT publication is
  `SetCurrentFile()` without the MANIFEST bookkeeping that precedes it in a
  real commit. The two together were not tested as one sequence.
* Only the file under test is inspected after recovery. A database-level
  consistency check (reopen the DB, read every table) is not part of this rig.
* The sample sizes are per-arm counts of trials, not statistical claims; with
  n = 30 and no failure, the Wilson 95% interval on the publish rate still
  has a lower bound of 0.886.


## Reproducing

The rig-side scripts are in [`e37/`](e37/): `e37-run*.sh` and
`e37-matrix*.sh` (one trial, one matrix), `e37-textpack.sh` (collect the text
evidence), `analyze_e37.py` (classify), `render_e37_tables.py` (render the
tables above). The host-side scripts are in [`e37/host/`](e37/host/):
`e37envtest3.cmd` (the non-elevated green/red matrix), `e37prefix2.cmd` (the
pre-fix control build) and `e37-rootopen.cpp` (the volume-root open probe).

The guest artifacts and their checksums (`host/baseline-md5.txt`):

```
e35-base.img  md5 4d500734ed1f6f5c571c2f145f2167e8  4294967296 bytes
e34log2.img   md5 d91f1af8c7ece4d1594c1b45053bb56f  134217728 bytes
pe-e37.iso    md5 f7b64e0947b86dfb5c39e12dadc6e684  (probe r1)
pe-e37b.iso   md5 370401e4e7117779b8d30d7193dfb2c1  (probe r2)
pe-e37c.iso   md5 713ef1b9429204e0b4cf3ab5dd73e404  (probe r3)
pe-e37d.iso   md5 019c561344b22bb9c9c37d9f883acf3e  (probe r4)
pe-e37e.iso   md5 7e6b9da8464a59f94f69c37d0db86029  (probe r5)
```

Every trial directory carries `probe.txt` with the probe source's md5, the
ISO's md5 and the ISO's size, so a result can always be tied to the exact
guest program that produced it. The classification is deterministic:
`python analyze_e37.py <e37-text-dir> out.csv out.json` re-derives every
table above from the raw per-trial evidence, and `render_e37_tables.py`
formats it.
