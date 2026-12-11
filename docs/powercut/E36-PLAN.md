# E36 plan — experiments that separate model artefacts from implementation behaviour

**Date:** 2026-12-07
**Inputs:** [E36-AUDIT.md](E36-AUDIT.md) (weaknesses W1–W9).
**Rule for this plan:** no experiment may use a successful recovery as proof of
an exact durability boundary, and no experiment may treat a same-thread barrier
as proof that no worker thread persisted anything.

Priority order: **T3 → T2 → T4 → T1 → T5**. T3 and T2 are offline (existing
images/journals, no new trials) and decide whether the P3 headline is an NTFS
behaviour or an artefact of the cut; they must run before any new claims.

## T3 — BEST-cut replay of the P3 journals (offline, no rig time)

**Question:** is "no `CURRENT` after recovery" a property of the *device
state* or of *our cut*?

* **Hypothesis H3a (model artefact):** with a BEST cut (keep every write the
  device received, ignore the last-FLUSH rule) the pre-recovery image replays
  to a state whose recovery keeps `CURRENT` — old or new — and P3 disappears.
* **Hypothesis H3b (device state):** even with a BEST cut the recovered state
  has no `CURRENT`; the inconsistency is on the device, not introduced by the
  cut.
* **Independent variable:** cut mode (`LAST` vs `BEST`) — one flag in
  `e14_analyze.py replay`.
* **Controlled:** the same 8 P3 journals + base images; same probe binary, same
  recovery guest, same classifier.
* **API sequence:** unchanged (E35 C3: temp write + flush, rename with
  `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH`).
* **Crash point:** unchanged (post-return token, host kill).
* **Expected observations:**
  * H3a: LAST → P3; BEST → P0/P1.  *H3b*: LAST and BEST both → P3.
  * Mixed results inside the 8 would themselves be informative (report per
    trial).
* **Raw evidence required:** for each of the 8 trials, both preimages; the
  decoded journal (entry list with flags) for both cuts; the recovery listing;
  a page-level dump of the directory's index root (name → file-record).
* **Supports:** a statement about the *device state* vs the *cut*. **Cannot
  support:** any claim about physical power loss (the model is still
  submission-order).
* **Cost:** ~1 h offline; no rig.

## T2 — FUA: does the model drop writes a real device would keep? (offline)

**Question:** do the E34/E35 journals contain FUA writes, and does the LAST cut
drop FUA-durable writes?

* **Hypothesis H2a:** no FUA entries appear in the tested windows → the model's
  FUA gap is theoretical for these flows.
* **Hypothesis H2b:** FUA entries appear after the last FLUSH → the current
  cut is pessimistic and must be changed to "last FLUSH **or FUA write**".
* **IV:** presence/position of `F_FUA` entries relative to the last `F_FLUSH`.
* **Controlled:** all 90 E35 journals + the 90 E34 journals (kept as
  `journal.img.gz`).
* **API sequence / crash point:** unchanged (analysis only).
* **Expected:** a count table: per arm, FUA count, FUA-after-last-FLUSH count,
  and whether any P3/P0 outcome correlates with it.
* **Raw evidence:** `e14_analyze.py decode` output for all journals (or a
  summary CSV), plus the modified cut implementation and its selftest.
* **Supports:** whether the model's cut rule can explain any outcome.
  **Cannot support:** anything about the device's own FUA handling.
* **Cost:** ~1 h offline.

## T4 — post-API delay sweep on C2 and C3 (rig, 60–90 trials)

**Question:** if durability only appears after the lazy writer runs, how long
does it take; i.e. is the E35 C3 20/30 "old name" a *window* effect or a
*missing flush* effect?

* **Hypothesis H4a:** with a 100 ms / 1 s delay before the kill, C3's outcome
  distribution moves toward P1 (the lazy writer got there) — the API returns
  before the data is durable, and the earlier window merely sampled that.
* **Hypothesis H4b:** with a delay, C3 stays P0/P3 (no background flush ever
  covers the rename) — the rename itself is not durable and time does not
  help.
* **IV:** delay between the token write and the kill (0 ms as today, 10, 100,
  1000 ms), arms C2 (positive control) and C3.
* **Controlled:** same baseline, same probe, same classifier; 10–15 trials per
  (arm, delay).
* **API sequence:** C2 = temp write + flush + rename + `FlushFileBuffers(CURRENT)`;
  C3 = temp write + flush + `MoveFileExW(..., WRITE_THROUGH)`.
* **Crash point:** **after the API returns + delay** (the token is written
  after a `Sleep(delay)` following the rename). This deliberately *weakens*
  the "immediate" property; it is a separate arm and must never be pooled with
  E35's 0 ms arms.
* **Expected:** C2 P1 at every delay (already 30/30 at 0). C3: if H4a, P1 grows
  with delay; if H4b, P0/P3 persist.
* **Raw evidence:** per trial: journal, kill receipt (with the delay), listing,
  and the preimage.
* **Supports:** a statement about *when* the rename becomes durable in this
  model. **Cannot support:** "the API does/does not guarantee durability" —
  that needs a documented contract, which is E36-T5's topic.
* **Cost:** ~1.5 h rig (delay 1000 ms × 15 × 2 arms ≈ 90 trials).
* **Note:** this experiment is the only one that can turn "P3 happened" into
  "P3 is a race with the lazy writer" or rule that out.

## T1 — harden E33.1 attribution (CI + local; no rig)

**Question:** can a write or flush issued by a worker thread be associated with
the file operation, without relying on `IssuingThreadId`?

* **Hypothesis H1a:** `FileObject` correlation (write's `FileObject` == the
  target file's object, plus IRP ordering) reproduces or exceeds the
  thread-based L3 count, and does so without a thread rule.
* **Hypothesis H1b:** `FileObject` is not populated for NTFS metadata writes
  (or not comparable across processes) → the fallback is IRP/page correlation
  plus an explicit "attribution limitation" statement.
* **IV:** correlation key (thread / FileObject / IRP-only), collector scope
  (per-arm session vs process-wide), with/without loss accounting.
* **Controlled:** the existing 15 arms × 20 reps; same ETLs (re-analysis), then
  one re-run with the new collector if needed.
* **API sequence / crash point:** unchanged (E33.1 has no crash).
* **Expected:** per-arm L3 counts under each key; a table of disagreements;
  an explicit count of events whose `FileObject` is 0/unknown.
* **Raw evidence:** the re-analysis JSON per call; the ETL's session
  statistics (buffers, `EventsLost`); the new collector configuration.
* **Also in this item (W1/W2):**
  1. Move the thread rule into `evaluate_call` *or* run `e33_audit.py` as a CI
     step (currently neither).
  2. Add an `EventsLost`/buffer check; fail the run if the trace is incomplete.
  3. Catalogue which payload fields exist per event (no assumptions): dump one
     event of each type from the ETL and assert the layout before parsing.
* **Supports:** a defensible statement of what the per-call attribution can and
  cannot see. **Cannot support:** causal proof — state that explicitly
  (W5).
* **Cost:** ~0.5 day, mostly CI.

## T5 — minimal reproducer for the missing-`CURRENT` state (rig)

**Question:** which ingredient is necessary for P3?

* **Hypotheses:**
  * H5a: the pre-existing `CURRENT` (replace semantics) is required — a rename
    to a *new* name never loses the entry.
  * H5b: the presence of `CURRENT.tmp` (a second entry in the same index) is
    required.
  * H5c: the rename must be the *last* operation before the cut (no following
    operation in the window) — a second operation flushes the first.
  * H5d: it is independent of all of the above (a genuine NTFS ordering issue
    at this crash point).
* **IV:** (a) target exists / does not exist; (b) temp left behind / removed
  before the rename; (c) a follow-up no-op flush arm; (d) directory size
  (resident index vs `$INDEX_ALLOCATION`).
* **Controlled:** same baseline shape, 30 trials per cell, interleaved.
* **API sequence:** the C3 sequence with the single IV changed.
* **Crash point:** post-return token, 0 ms delay (same as E35).
* **Expected:** a 2×2×2 table of P0/P1/P3 rates; H5a predicts P3 = 0 without a
  pre-existing target; H5b predicts P3 = 0 when the temp is removed first.
* **Raw evidence:** per trial journals + preimages + listings, as in E35.
* **Supports:** narrowing the mechanism. **Cannot support:** a general
  statement about `MOVEFILE_WRITE_THROUGH` beyond these shapes.
* **Cost:** ~4–6 h rig (8 cells × 30).

## T0 — re-run the acceptance audit on the existing artifact (offline)

Blocked here by the artifact download (0 bytes on four attempts). Deliverable:
`e33_audit.py` output on `e33-artifacts-45302569338`, plus a per-call count of
L3 calls that are thread-matched vs only cross-thread. This is a *verification
of the report's own claim* (10/10), not a new experiment.

## What would change which conclusion

| Observation | Conclusion that changes |
|---|---|
| T3: BEST cut restores `CURRENT` | E35's "shipped shape loses CURRENT" becomes "the LAST cut's truncation of the log tail does"; the fix (PR #4) is still right for durability but the failure mode is the model's |
| T3: BEST cut still has no `CURRENT` | E35's headline stands as a device-state statement; escalate mechanism to (b)/(d) |
| T2: FUA entries after last FLUSH | the LAST cut is pessimistic; quantify how much and consider a FUA-aware cut for all published numbers |
| T4: C3 → P1 with delay | C3's 20/30 is a window effect; the "API returns before durable" claim becomes stronger, not weaker |
| T4: C3 stays P0/P3 | the write-through rename never becomes durable on its own; PR #4's flush is the only fix in this model |
| T1: FileObject works | E33.1 can state worker-thread attribution; re-run L3 counts |
| T1: FileObject unavailable | E33.1 must state the limitation and drop the word "causal" |

## Non-goals (unchanged from the review)

* No LevelDB storage changes in this task (PR #4 stands alone).
* No physical power-loss validation.
* No rewriting E33.1/E34/E35 numbers; corrections go in new sections that cite
  the old ones.
* Do not merge C1/C2/C3 or A/B/C results into a single claim.