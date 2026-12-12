# E35 — Status

**Date:** 2026-11-30
**Plan:** [E35-PLAN.md](E35-PLAN.md) | **Results:** [E35-RESULTS.md](E35-RESULTS.md)
**Branch:** `e34-ntfs-index-crash-replay`

## Where it stands

| Stage | State |
|---|---|
| Probe (`e35-probe.cpp`: sst / append / publish, arms S0/S1/M0/M1/C1/C2/C3, content signature, `MODE=prep`) | in tree; MSVC build green (runs 46377499103, 46378452468, 46398217968) |
| `pe-e35.iso` (probe in both WIM indexes, `/e13pe.exe`) | built; sha256 `4342b98d…` for the MSVC probe |
| Baseline `e35-base.img` (`MODE=prep`, MSVC probe) | built; `/e35/db` = `MANIFEST-000002` (25 B, sig `cddc0f5798a7a2b5`) + `CURRENT` = `MANIFEST-000002\n` (16 B, sig `58b51b0d0e9a8a89`) |
| Pilot, one trial per arm | **7/7 done**, table below |
| Matrix, C1/C2/C3 x 30 (90 trials) | **done, 90/90 valid**; see [E35-RESULTS.md](E35-RESULTS.md) |
| S0/S1/M0/M1 x 30 | **done as E36 S/M** (120 trials): 30/30 published with file flush in both shapes; 23/30 old-or-absent + 7/30 right-sized zero-filled without flush. See [E36-RESULTS.md](E36-RESULTS.md) §S/M. |

## Matrix result (C1/C2/C3 x 30)

| Arm | P1 | P0 | P3 (CURRENT absent) | Bound |
|---|---|---|---|---|
| C1 plain rename, no flush | 0 | 30 | 0 | n/a |
| C2 rename + flush CURRENT | 30 | 0 | 0 | p <= 9.5% |
| C3 `MOVEFILE_WRITE_THROUGH` (shipped) | 2 | 20 | **8** | n/a (Wilson 14.2%-44.5% for P3) |

The shipped shape loses `CURRENT` entirely in 8/30 cuts - `CURRENT.tmp`
survives, `CURRENT` does not - which leaves the database unopenable.

## Pilot result (one trial per arm; link validation only, not evidence)

| Arm | Shape | Class | Why |
|---|---|---|---|
| S1 | SST create + `FlushFileBuffers(file)` | **P1** | 4096 B, FNV matches the written payload |
| S0 | SST create, no flush | P0 | absent after replay |
| M1 | MANIFEST append + parent-dir + volume-root + file flush | **P1** | appended record intact at the tail |
| M0 | MANIFEST append, no flush | P0 | append not visible |
| C1 | CURRENT temp+flush+plain rename, nothing after | **P0** | CURRENT still holds the old name |
| C2 | same + `FlushFileBuffers(CURRENT)` | **P1** | CURRENT holds the new name |
| C3 | same + `MoveFileExW(..., MOVEFILE_WRITE_THROUGH)` (the shipped shape) | **P0** | CURRENT still holds the old name |

What the pilot says at n=1: the shipped CURRENT publish does not survive the
cut, while flushing the renamed target does. This matches E29/E30 (a
write-through rename issues no flush). The matrix is what turns this into a
rate with a bound; one trial per arm is not evidence of anything.

Evidence: `e35/results/pilot/` (both manifests per trial, `aggregate.json`,
`trials.csv`).

## ISO build notes (each one cost a failed boot)

1. **`/BOOTMGR` must be extracted explicitly.** `xorriso -osirrox on -indev
   pe-e34N.iso -extract / tree` silently skipped it; the rebuilt disc then had
   no loader. Extract `/BOOTMGR` by name.
2. **genisoimage needs `-N -d`.** Without them the ISO9660 names carry `;1`
   and a trailing `.`, and CDBOOT stops with `Couldn't find BOOTMGR` even
   though the file is on the disc. Diagnosed by QEMU `screendump` + OCR of the
   screen, because WinPE's COM1 is dead on this rig.
3. **A timed-out guest must be killed.** MSYS `ps` does not list native
   Windows processes, so a QEMU left running by a failed runner keeps the ISO
   and disk images open; replacing the ISO then fails with "Device or resource
   busy" and the fault looks like a file-permission problem. `e35-prep.sh` and
   `e35-run.sh` kill the guest on trigger timeout; check
   `Get-Process qemu-system-x86_64` before blaming the filesystem.
4. The boot image is the standard `etfsboot.com` (4096 B, identical to the one
   in `e15iso/tree/boot/`); the E34 ISO embedded the same blob, so the E34
   disc's El Torito entry and ours match byte for byte.
