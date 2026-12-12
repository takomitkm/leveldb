# E36 audit — what E33.1 / E34 / E35 actually measure, and where the claims overreach

**Date:** 2026-12-07
**Trigger:** external technical review: E33.1 correlates persistence with the
*issuing thread*, while NTFS may write or flush through system worker threads;
missing same-thread correlation does not prove that nothing persisted, and a
successful recovery does not pin the exact durability point.
**Scope of this document:** audit only. No historical result is rewritten, no
test is changed. Proposed experiments are in [E36-PLAN.md](E36-PLAN.md).

## 0. What was read (and what was not)

| Artefact | Revision | How |
|---|---|---|
| E33.1 harness: workflow, WPR profile, `run-e33.ps1`, `e33_etw_analyze.py`, `e33_integrate.py`, `e33_audit.py` | branch `e33-ntfs-i30-log-attribution`, head `1e37ba0` | source read line by line |
| E33.1 rerun | run [45302569338](https://github.com/takomitkm/leveldb/actions/runs/45302569338), head `bd09612` | run metadata + full step log |
| E34/E35 harness: `e34-probe.cpp`, `e34-run-immediate.sh`, `e14_analyze.py`, runner/collector | branch `e34-ntfs-index-crash-replay`, head `071a5aa` | source read |
| E35 journals (blklogwrites) | `C3-imm-001` (P1), `C3-imm-027` (P3), `C2-imm-001` | decoded with `e14_analyze.py decode` |
| E35 pre-recovery images | `C3-imm-001`, `C3-imm-027` | raw scan (UTF-16 names + index-root file references) |

The rerun artifact (45302569338, 374 MB) was downloaded and re-analysed for
this audit (T0): see §1.7. The E33.1 prose claims its acceptance audit ran
10/10 on the *first* run's artifact; that claim is not reproducible from CI
(see W1).

**Environment separation (must not be conflated):**

| Experiment | Where | OS build | What is observed |
|---|---|---|---|
| E33.1 | GitHub `windows-latest` | Windows Server 2025, 26100 | ETW DiskIo events; no crash |
| E34 / E35 | school QEMU rig | WinPE 19041 / Win10 22H2 | `blklogwrites` journal + offline replay + Windows recovery |

## 1. E33.1 — instrumentation and attribution as built

### 1.1 What is collected

* **Provider:** only `Microsoft-Windows-Kernel-Disk` (plus a custom marker
  provider that is **not used** — the rerun log says
  `Tracer : wpr-diskio (Microsoft-Windows-Kernel-Disk (no markers))`; the
  custom `e33-profile.wprp` was rejected earlier and is dead code).
  Consequence: the session uses the built-in DiskIO profile's buffer sizes
  and keywords, not the 512 KB × 256 collector declared in the `.wprp`.
* **Event payload** (`e33_etw_analyze.py:33-47`, validated against tracerpt
  XML): `DiskNumber, IrpFlags, TransferSize, ByteOffset, FileObject, Irp,
  HighResResponseTime, IssuingThreadId`. **No ProcessId, no file name, no
  volume** in the payload; `FileObject` is present and currently unused.
* **No NTFS provider**: NTFS's own decisions (log commits, index updates) are
  visible only as disk writes, never as NTFS events.

### 1.2 How a call is attributed (`e33_integrate.py`)

* **Window:** `[op_start_ft, flush_end_ft]` from the rig's FILETIME columns in
  `arm-<X>-ops.csv` (`run-e33.ps1:674-770`), not from ETW markers.
* **Writes:** map `ByteOffset` → `(stream, page)` and keep writes to the pages
  of the call's decoded `$LogFile` records (`evaluate_call`, ~line 270-300).
* **Barrier:** pair `FlushInit` with `FlushBuffers` by **IRP**, require
  completion `≤ flush_end_ft` (`barrier_pairs`, line 228-252).
* **`thread_match`:** computed at line 298-302, stored per covered write
  (line 321-323) and counted (`barriers_thread_matched`, line 361) —
  **but it is not part of the level predicate**: line 335 is
  `elif covered and call["api_ok"]: level = "L3"`, and `covered` is built
  from `completion_before_return` (line 310-325), which contains barriers from
  **any** thread.

### 1.3 Report vs code vs CI

| Place | What it says |
|---|---|
| `E33.1-RESULTS.md:104` (§5, L3 definition, item 6) | a barrier counts only if its `IssuingThreadId` **matches the calling thread** ("rules out background flushes") |
| `e33_integrate.py:335` | does **not** enforce that; any-thread barrier can make a call L3 |
| `e33_audit.py:98-107` (check 5) | *post hoc* assertion: every covered write of every L3 call must have `thread_match` — this is the only place the rule exists |
| `.github/workflows/e33-tier1-ntfs-log.yml` (steps 23-100) | **never runs `e33_audit.py`** — Environment, SHA, decoder selftests, arms, parse ETW, decode/attribute, upload |

So the reported L3 numbers were produced by a classifier that does not apply
the report's own rule; whether the numbers satisfy it depends on an audit that
CI never runs. (The report claims 10/10 locally; unverifiable from the run.)

### 1.4 Completeness and event loss

Nothing in the pipeline measures ETW loss: no `EventsLost`, no buffer-full
statistics, no expected-vs-captured comparison. The tracer "selftest" only
checks that a probe ETL contains **some** DiskIo rows
(`run-e33.ps1:294-315`). Consequences for the levels:

* **L1** ("the record exists, its page was not written") is bounded by the
  **trace window** (session start → stop + 250 ms, `Stop-ArmTrace`): a write
  after the stop, or a dropped event, is indistinguishable from "never
  written".
* **L3** is bounded by the same window and by the thread rule above.
* The `$LogFile` snapshot is taken after the arm and the log is circular, so
  the decode covers a suffix (13–18 of 20 names for the busiest arms — the
  report says this).

### 1.5 Claim-to-evidence table (E33.1)

| Claim in E33.1 | Evidence in the artifact | Assumption it rests on | Verdict here |
|---|---|---|---|
| "No arm reaches L4 (index home page written in-window)" (`:141`) | 0 target home-page writes in every arm; `target-page-writes.csv` | the offset→page mapping is correct; no events lost; trace covered the window | **supported for the tested window**, but "0 in window" ≠ "never written"; loss is unmeasured |
| "L3 is a minority: 119/900" (`:176`) | per-call `FlushInit/FlushBuffers` IRP pair completing before return | barrier belongs to this call (order + thread) | **conservative if anything**: if NTFS hands the flush to a worker thread, a genuine barrier is dropped (L3 under-count); the code does not enforce the thread rule, so without the audit the reverse (a foreign barrier counted) is possible too |
| "delete targets disambiguated by window, 0 exceptions" (`:184`) | shared names resolved by the per-call window | window boundaries correct | **supported** |
| "markers unused; FILETIME is the correlation base" (`:196`) | rerun log: `wpr-diskio (no markers)` | FILETIME and ETW Clock-Time share the 100 ns base | **supported** |
| "a call's page is written only when NTFS happens to write it inside the sub-ms window" (`:176`) | write timestamps vs windows | in-window writes are the only relevant ones | **circular as stated**: a write *after* the window is by definition not "inside"; the sentence explains the count but is not an independent finding |
| "L5 untested; survival needs Tier-2" (`:200`) | — | — | **supported** |

### 1.7 T0 result — the rerun artifact, re-analysed

`l3-attribution.json` from run 45302569338 (`bd09612`), 900 calls:

| Level | Calls |
|---|---:|
| L0 | 86 |
| L1 | 713 |
| L3 | 101 |

* The **per-arm L3 counts match the report's reproducibility table exactly**
  (B 9, C 8, D 7, E 10, F 9, G 9, H 7, I 4, K 15, M 6, N 10, O 7; sum 101).
* **All 101 L3 calls are thread-strict**: every covered write has
  `thread_match=true`, and no L3 call has zero thread-matched barriers. So for
  *this* artifact, applying the report's §5.6 rule would change nothing
  (strict 101 == loose 101). The rule is still not enforced by the classifier
  and the audit is still not in CI (W1), but the quoted rerun numbers do not
  depend on that gap.
* `shared_name=true` in 65 of the 101 L3 calls.
* **§7's prose says "119 of 900" and "81 of the 119"**. Neither number matches
  the rerun artifact (101 and 65), and 119 does not match §6's own table
  (sum 101). Both are presumably from the *first* run (45297618762), whose
  artifact is not the one shipped with the branch and was not re-analysed
  here. §7 should name the run for its counts.

### 1.8b CI run of the audit step (2026-12-08)

Run [48082990387](https://github.com/takomitkm/leveldb/actions/runs/48082990387)
(`e34-ntfs-index-crash-replay`, workflow `e33-tier1-ntfs-log`) completed green
with the audit step in place:

* **L3 total = 100, strict = 100, loose = 0** — the gate passes on a fresh run,
  not just on the re-analysed rerun artifact.
* Unpaired `FlushBuffers` IRPs: **A 1, D 1, F 1** (the rerun artifact had C 1,
  L 1).  The arms differ per run, which supports the "window-boundary or
  event-loss symptom" reading rather than a fixed defect; the audit now makes
  it visible every run.
* Per-arm L3 counts vary run to run (B 7, C 10, ...), as E33.1 §7 already says.

### 1.9 FileObject feasibility check (on the rerun artifact)

`etw-summary.json` was scanned field by field:

| Event | Fields present | FileObject? |
|---|---|---|
| `DiskIo/Write` | `t, disk, flags, size, offset, file_object, irp, response, thread` | yes (252 distinct values over 15 arms) |
| `DiskIo/FlushBuffers` | `t, disk, flags, response, irp, thread` | **no** |
| `DiskIo/FlushInit` | `t, irp, thread` | **no** |

So FileObject can filter **writes** to the object whose pages are the target
and thereby remove writes belonging to other streams, but it **cannot** tie a
flush completion to a file object: neither flush event carries one. The only
flush-to-request key is the IRP, and the only file-side key is the write's
FileObject + IRP. A "FileObject-based L3" would therefore have to define which
flush belongs to which file by temporal/IRP order — the same heuristic it was
meant to replace. This is the concrete form of reviewer concern D: with the
current provider there is no cross-thread causal edge from a flush back to the
original file operation. The strongest defensible statement is "a write on the
target's file object inside the window was followed by a barrier that completed
before return" — correlation, not causation.

### 1.8 T1 result — the audit now runs, and the trace has a measurable gap

`e33_thread_audit.py` (new) re-checks the finished artifact and is wired into
`e33-tier1-ntfs-log.yml` after the attribution step:

* **Thread rule: pass.** 101 L3 calls, 101 thread-strict, 0 loose. So the
  report's §5.6 rule holds on this artifact even though the classifier does not
  enforce it; the gate now makes a future drift a red build instead of a
  silent inconsistency.
* **Completeness: two gaps found.** Arm C has 1 `FlushBuffers` IRP with no
  matching `FlushInit`, and so does arm L (1 each; arm C has 64 flushes, arm L
  has 3). These are reported as warnings, not failures — a missing start can
  be a window-boundary effect or an event-loss symptom, and this artifact does
  not distinguish them. It is the first quantitative instance of W2.

### 1.6 E33.1 weaknesses

* **W1 (high).** The L3 rule in the report (§5.6) is not implemented; the only
  enforcement is an audit script that CI does not run. Either the audit must
  run in CI or the rule must move into `evaluate_call`.
* **W2 (high).** No event-loss accounting anywhere; L1/N-writes cannot be
  separated from "trace was incomplete".
* **W3 (medium).** L1 is trace-window-bounded; the report's phrasing
  ("its page was not written inside the call's own window") is correct, but
  downstream readers use L1 as "not persisted".
* **W4 (medium).** `FileObject` is available and unused. It is the one
  correlation key that survives a thread switch (a worker writing on behalf of
  a file carries the file's object), so the reviewer's concern has a
  *better* answer than thread ID and it is not implemented.
* **W5 (low, but real).** Barrier "causality" is order + thread, which is a
  heuristic; a concurrent unrelated flush can satisfy it. The report's word
  "causal order" is stronger than the test.

## 2. E34 — model, and which arms are model-bound

Harness: `blklogwrites` on the tested data disk only; the E34LOG volume
(manifest + trigger) is a second raw disk, not logged.

* **Crash point is after the API returns.** The probe writes the manifest,
  stamps `flush_end`-time, dirties the fixed-offset token
  (`e34-probe.cpp:757-768`), and the host kills on token detection
  (`e34-run-immediate.sh:35`; receipt: detect→kill 3 µs, exit 9 ms p50).
  The token is written *after* the candidate API returned, and the guest does
  nothing else before the kill, so the injection point is
  `return + token-write + poll(≤5 ms) + kill`.
* **The image is not "the state at the kill".** The runner produces the
  pre-recovery image by replaying the journal **up to the last FLUSH**
  (`e34-run-immediate.sh:49`; `e14_analyze.py:81-84`), i.e. worst-case: every
  byte written after the last barrier is dropped.
* **FUA is parsed but not honoured.** `e14_analyze.py:26-27` defines
  `F_FLUSH=1, F_FUA=2` and the decoder prints both tags, but the cut takes the
  last `F_FLUSH` only (`:81-84`). A write issued with FUA *after* the last
  FLUSH is durable on a real device but is dropped by this model. Not yet
  quantified whether NTFS issues such writes in these flows (E36-PLAN §2).
* **Submission-order logging.** `blklogwrites` appends an entry when a request
  is submitted; the model assumes the device honoured FLUSH ordering (a FLUSH
  completion implies all prior writes are durable). That assumption is
  standard, but it is an assumption, and it is not stated in E34-RESULTS.

### 2.1 T2 result — FUA does not occur in these journals

All 180 journals (90 E34 + 90 E35) were streamed and decoded (validated
against `e14_analyze.read_records`, 0 mismatches): **zero FUA entries** in
every arm (A/B/C and C1/C2/C3). The flag histogram over 5,964 entries is
only `flags=0` (4,360 writes) and `flags=1` (1,604 flushes); no discard, no
mark. Every journal has **exactly one write after its last FLUSH**, and in
all 180 that last entry is `flags=0`.

So W6 (the FUA cut gap) is **not exercised by these flows**: the current
"cut at last FLUSH" drops the same single trailing write in every journal,
but it never drops an FUA-durable write. The FUA-aware cut remains a
correctness improvement for future workloads, not a correction to any E34/E35
number.

**Consequence for the arms:**

* Arm **A** (no flush) losing 30/30 is **decided by the model**: with no
  barrier after the operation, the replay necessarily drops the operation's
  writes. It is a valid *worst-case* control, not a measurement of what NTFS
  wrote. E34-RESULTS says "not physical media" but not this.
* Arms **B/C** (a flush after the op) surviving 30/30 is the informative
  result: the flush is the last barrier, the log record is behind it, replay
  rebuilds the entry. The raw-namespace dump (empty in 30/30 of all arms) is
  what makes the mechanism claim ("log replay, not the index page") measured
  rather than inferred.

## 3. E35 — the P3 finding does not survive the audit as worded

E35-RESULTS (`:43`) says: "The 8 `P3` cases are not torn files … the replace
removed the old name and the new one never landed." **The images contradict
that sentence.**

New measurements made for this audit (offline, on the saved artefacts of
`C3-imm-027`, a P3 trial, and `C3-imm-001`, a P1 trial):

1. **Journal tails are structurally identical.** `C3-imm-027` has 29 entries
   with the last `FLUSH` at index 27 followed by one 4 KB `RSTR` write (28);
   `C3-imm-001` has 27 entries with the last `FLUSH` at 25 followed by one
   4 KB `RSTR` write (26). Both trailing writes are dropped by the LAST cut.
   The cut position therefore **does not discriminate** P1 from P3.
2. **Both pre-recovery images still contain the old `CURRENT`.** Scanning the
   directory's index root (the 8 KB MFT-record write at offset 0x10D000):
   `CURRENT → record 0x27`, `MANIFEST-000002 → record 0x26`, identical in
   both images. The `$LogFile` in the same images contains the rename's new
   entry (`CURRENT → 0x28`). Note that this directory is small enough that its
   index is **resident** in the MFT record (`$INDEX_ROOT`), so the write that
   matters here is that MFT write; the journal's single `INDX` write (offset
   537808896) belongs to another directory and is not the entry's home page.
   E33.1's "L4" (home-page write) covers both shapes — `$INDEX_ALLOCATION`
   for the large fixture, the MFT record for the small one — and reports 0 for
   both.
3. **P3's missing `CURRENT` is produced by Windows' own replay**, on top of an
   image whose index root still has `CURRENT`: the recovery guest's listing
   reports `CURRENT.tmp` + `MANIFEST-000002` and no `CURRENT`.

So the actionable statement is: **the cut leaves the old entry in place and the
rename in the log; replay then consumes that log and, in 8/30 C3 trials, ends
with no `CURRENT` at all.** "The replace removed the old name" is false for
these images; what remains is a *log-tail / replay* interaction.

Candidate explanations, none of them established yet:

* **(a) Truncated log tail.** The LAST cut drops the trailing `RSTR` page (the
  restart page). If replay's view of the valid LSN range comes from a restart
  page that is older than the records it needs — or newer than records that
  were dropped — replay can apply part of the rename.
* **(b) Replay behaviour under an inconsistent tail** (NTFS applying the
  delete half of an index-update record without the insert half).
* **(c) Model artefact** of submission-order logging (a write logged before a
  FLUSH that had not completed).
* **(d) A genuine NTFS ordering violation** (page write before log durable).

The discriminator is cheap and offline: **replay the same journals with a BEST
cut** (keep everything the device received) and re-run the recovery. If P3
disappears, (a)/(c) — a model artefact of the cut — is indicated; if it
persists, the device state itself is inconsistent and (b)/(d) move up.

Also note: arm **C1** (plain rename, no post-rename flush) returning 30/30
"old name" is model-decided for the same reason as E34 arm A — the last
barrier is the temp-file flush, which precedes the rename. C1's value is as a
control, not as a measurement.

## 3.1 T3 result — the missing `CURRENT` survives the BEST cut

The T3 experiment (E36-PLAN) replayed the same 8 P3 journals with **BEST**
(keep every entry the device received; the trailing `RSTR` write included)
and ran the same recovery guest:

| Trial | LAST | BEST |
|---|---|---|
| C3-imm-002/005/006/008/014/017/027/030 | P3 | **P3 (8/8)** |

So the missing `CURRENT` is **not an artefact of cutting at the last FLUSH**:
it reproduces when every write submitted to the device is applied. The cut
position changes the *log content* (in trial 002 the BEST image's `$LogFile`
decode finds one `CURRENT` record, redo `DeleteIndexEntryRoot`, LSN 8398696,
where the LAST image's log has no `CURRENT` record left — `overwritten`), but
both end with no `CURRENT` after the recovery mount.

This sharpens, and partially corrects, E35-RESULTS `:43`: the pre-recovery
index root still holds the old `CURRENT` (the replace did not remove it on the
page), and the removal happens during Windows' replay/mount. The *outcome*
(no `CURRENT`) is robust to the cut; the *mechanism* is a replay-time effect
whose exact record sequence is still open (E36-PLAN T5).

**Still open:** whether the exact PR #4 combination (write-through rename plus
target-flush) behaves the same as the C2 arm, and whether any documented Windows
API contract backs the observed publication effect. See
[E36-RESULTS.md](E36-RESULTS.md) §T3/§T5-lite for results and caveats.

What this does **not** establish: that a real power cut would produce the same
device state. BEST keeps every entry *submitted* to QEMU; a real device may
have completed a different subset. It removes the cut-rule artefact from the
explanation, nothing more.

### 3.2 T4 result — time does not rescue the write-through rename

40 delayed C2/C3 trials (100 and 1000 ms between the token write and the
kill): C2 stays P1 (10/10 and 10/10), C3 never publishes (0/10 at 100 ms,
0/10 at 1000 ms; E35's 0 ms was 2/30).  The C3 P0/P3 split moves with the
window (5 P0 / 5 P3 at 100 ms; 9 P0 / 1 P3 at 1 s), so P3 is a transient
partial state rather than the stable outcome.  The missing flush, not the
timing, is what makes C3 non-durable.  Details in
[E36-RESULTS.md](E36-RESULTS.md) §T4.

### 3.3 T5-lite result — the missing name is not a replace artefact

| Arm | Target | P0 | P1 | P3 | n |
|---|---|---|---:|---:|---:|
| C2 | XURRENT (new name) | 0 | 20 | 0 | 20 |
| C3 | CURRENT (replace) | 4 | 0 | 6 | 10 |
| C3 | XURRENT (new name) | 0 | 0 | 20 | 20 |

C3 loses a brand-new name 20/20: the missing-target state is the general
"rename add record did not land", not a consequence of replacing an existing
entry. The 4 P0 cases in the CURRENT control are the replace-specific half
(old entry kept when neither half landed). C2 publishes either name 20/20.
This supersedes the "replace removed the old name" reading completely and
sharpens E35's mechanism section. These are small samples under one crash
model, not universal probabilities. T6 later reconstructed the phase sequence
for the rename records; that reconstruction is a decoder-level observation,
not a documented NTFS ordering guarantee. See
[E36-RESULTS.md](E36-RESULTS.md) §T5-lite and §T6.

## 4. Weakness summary

| # | Where | Weakness | Severity | Fixable without new hardware |
|---|---|---|---|---|
| W1 | E33.1 | report's thread rule not implemented; audit not in CI | high | yes |
| W2 | E33.1 | no event-loss accounting | high | yes |
| W3 | E33.1 | L1 is trace-window-bounded, read as "not persisted" | medium | partly (widen window, record loss) |
| W4 | E33.1 | `FileObject` unused; worker-thread correlation unsolved | medium | yes |
| W5 | E33.1 | "causal order" is order+thread heuristic | low | yes (FileObject+IRP) |
| W6 | E34/E35 | FUA-durable writes after the last FLUSH would be dropped | **not exercised**: 0 FUA entries in all 180 journals (T2) | low | optional FUA-aware cut for future workloads |
| W7 | E34/E35 | "lost/rollback 30/30" for no-flush arms is model-decided | high (interpretation) | no code change needed; wording + a delayed-kill arm |
| W8 | E35 | P3 causal sentence contradicted by the images | high | yes (BEST-cut replay, offline) |
| W9 | E34/E35 | submission-order logging assumption unstated | low | document |
| W10 | E33.1 | §7 counts (119 L3, 81 shared-name) are unsourced and match neither the rerun artifact (101, 65) nor §6's table (101); only the per-arm table is reproducible | medium | yes (state the run per number) |

## 5. What this audit does **not** conclude

* It does **not** say E34/E35 are invalid: the informative arms (B/C, C2) stand.
* It does **not** say the missing `CURRENT` is an NTFS bug; T3–T6 localise the
  observed state to a replay-time phase of the rename, but the NTFS-internal
  replay behaviour remains a black box and is not an ordering contract.
* It does **not** say the E33.1 L3 numbers are wrong; it says the rule printed
  in the report is not the rule in the code, and the audit that bridges them
  is not part of CI.
* It does **not** establish a documented Windows namespace-durability
  guarantee. The experiments support target-file flushing under the tested
  model only; the API contract remains unconfirmed pending Microsoft's
  response.