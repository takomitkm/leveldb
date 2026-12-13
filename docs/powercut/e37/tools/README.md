# E37 host-side working tools

This directory archives the **host-side helper scripts** used while running the
E37 experiments. They are kept for provenance and debugging, not as the
canonical entry points: the scripts that actually define a trial, a matrix,
the classification, and the report tables live at the [parent directory](../)
(`e37-run*.sh`, `e37-matrix*.sh`, `analyze_e37.py`, `render_e37_tables.py`,
`fill_e37_l3.py`, `e37-textpack.sh`, `e37-pack.sh`).

Most files here were written and run on the local host (not the crash rig).
They are grouped below by what they were for.

## Guest image and probe build
- `e37-iso-build.sh` — build a WinPE ISO in WSL with `wimlib-imagex update`
  (inject `/e13pe.exe`) + `genisoimage`; used for probe r5 / `pe-e37e.iso`.
- `e37-probe-cc.sh` — compile-check the probe in both configurations (plain
  and `-DE37_LINK_LEVELDB`) with WSL MinGW.
- `e37-linklibs.sh` — list the libraries CMake linked into the leveldb test,
  used to diagnose the missing `-lzstd -lsnappy` at link time.
- `e37probe2.cmd`, `e37probe3.cmd`, `e37probe4.cmd`, `e37probe5.cmd` —
  rig-side build wrappers for probe revisions r2–r5 (the final source is the
  repository's `e35-probe.cpp`).
- `e37-prefix-env_windows.cc` — the pre-fix (41d8199) `env_windows.cc` used
  for the non-elevated red/green control.

## Probe-source editing (one-shot)
- `e37-analyzer-edit.py`, `e37-analyzer-edit2.py`, `e37-analyzer-l3.py` —
  applied exact-anchor edits to the classifier (arm revisions, L3 support).
- `e37-fix-status.py`, `e37-fix-status2.py` — removed private
  `Status::code()` accesses when adding the linked arms.
- `e37-probe-fix4.py` — added the linked ops' default directory and baseline
  facts after the r3 smoke trial ran in the wrong directory.

## Rig-side inspection
- `e37-alive.sh`, `e37-idlecheck.sh`, `e37-m5alive.sh`, `e37-m5wait3.sh`,
  `e37-progress.sh` — check whether a matrix is still advancing (trial
  directories, END count, queue length).
- `e37-peek.sh`, `e37-peek2.sh`, `e37-evpeek.sh` — print selected JSONL events
  of a trial directory.
- `e37-sparsecheck.sh` — tested whether a sparse baseline copy is
  byte-identical (it was, but on this volume it had no holes).
- `e37-symbols.sh` — `nm -C` check that the linked guest binary contains
  `SetCurrentFile`, `WriteStringToFileSync` and `SyncDirIfManifest`.

## Evidence collection
- `e37fetch.sh`, `e37fetch2.sh` — pull the text evidence from the rig into
  `/tmp` (first per-file with scp, then as one tar archive).

Nothing in this directory is required to reproduce a classification from the
archived trial directories: `analyze_e37.py ../results out.csv out.json`
does that on its own.
