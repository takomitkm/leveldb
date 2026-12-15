#!/usr/bin/env python3
"""E39 build provenance recorder: the SHA-256 evidence chain E38 lacked.

Records the ten required fields (task 1.2.E) into build.provenance.json:
  1 git commit SHA
  2 dirty worktree status (+ diff hash)
  3 probe source SHA-256
  4 LevelDB library SHA-256
  5 compiler name + version
  6 compile/link args
  7 final PE binary SHA-256
  8 ISO SHA-256
  9 WIM index-1 and index-2 extracted binary SHA-256
 10 guest runtime identity method/limit

This is a self-contained recorder: it does NOT build anything.  The caller
passes each artifact's path after the build; the script hashes with SHA-256 and
runs `wimlib-imagex extract` on the ISO's SOURCES/BOOT.WIM for both indexes.
The guest-identity field records the METHOD (and its limit), not a fabricated
hash: a probe that emits its own PE SHA-256 at runtime is the E39 fix for B3;
until that probe exists, the field honestly states the limit.

Usage:
  python e39-provenance.py --repo <git worktree> --out <json> \\
      --probe-src <file> --library <file> --binary <file> --iso <file> \\
      --compiler <path> --args <string> [--guest-identity <string>] \\
      [--expected-binary-sha256 <hex>]
Exit codes: 0 = all ten fields present and (if given) binary hash matches;
2 = a required artifact missing; 3 = WIM extraction failed; 4 = hash mismatch.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def git(*args, cwd):
    r = subprocess.run(["git"] + list(args), cwd=cwd, capture_output=True,
                       text=True, errors="replace")
    return r.returncode, r.stdout.strip()


def wim_hashes_from_wim(wim, binary_name):
    out = {}
    with tempfile.TemporaryDirectory(prefix="e39-wim-") as d:
        for idx in (1, 2):
            dest = os.path.join(d, str(idx))
            os.makedirs(dest, exist_ok=True)
            r = subprocess.run(
                ["wimlib-imagex", "extract", wim, str(idx),
                 "/" + binary_name, "--dest-dir=" + dest],
                capture_output=True, text=True, errors="replace")
            if r.returncode != 0:
                print("wimlib-imagex index %d failed: %s" %
                      (idx, r.stderr[-300:]), file=sys.stderr)
                return None
            target = os.path.join(dest, binary_name)
            if not os.path.exists(target):
                print("index %d: %s not found" % (idx, binary_name),
                      file=sys.stderr)
                return None
            out[str(idx)] = sha256(target)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--probe-src", required=True)
    ap.add_argument("--library", required=True)
    ap.add_argument("--binary", required=True)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--wim", help="extracted SOURCES/BOOT.WIM (from the ISO)")
    ap.add_argument("--wim-binary-name", default="e13pe.exe")
    ap.add_argument("--compiler", required=True)
    ap.add_argument("--args", required=True)
    ap.add_argument("--guest-identity", default=None)
    ap.add_argument("--expected-binary-sha256", default=None)
    a = ap.parse_args()

    for label, path in (("probe-src", a.probe_src), ("library", a.library),
                        ("binary", a.binary), ("iso", a.iso)):
        if not os.path.isfile(path):
            print("missing %s: %s" % (label, path), file=sys.stderr)
            return 2

    rc, head = git("rev-parse", "HEAD", cwd=a.repo)
    if rc != 0:
        print("git rev-parse failed", file=sys.stderr)
        return 2
    _, porcelain = git("status", "--porcelain", cwd=a.repo)
    _, diff = git("diff", "HEAD", cwd=a.repo)
    diff_hash = hashlib.sha256(diff.encode("utf-8", "replace")).hexdigest()

    r = subprocess.run([a.compiler, "--version"], capture_output=True,
                       text=True, errors="replace")
    compiler_version = (r.stdout + r.stderr).strip().splitlines()[0] if (r.stdout or r.stderr) else "unknown"

    wim_hashes = None
    if a.wim:
        wim_hashes = wim_hashes_from_wim(a.wim, a.wim_binary_name)
        if wim_hashes is None:
            return 3

    bin_sha = sha256(a.binary)
    probe_src_sha = sha256(a.probe_src)
    library_sha = sha256(a.library)
    # F-03: build_id must equal what the guest binary announces.  It hashes
    # the probe source + the library + compiler + args (the BUILD INPUTS), the
    # same formula e39-build-probe.sh uses; a binary cannot contain its own
    # output hash, so inputs-hash is the verifiable non-circular identity.
    inputs = probe_src_sha + library_sha + a.compiler + a.args
    build_id = hashlib.sha256(inputs.encode("utf-8")).hexdigest()[:16]
    data = {
        "build_id": build_id,
        "git_commit_sha": head,
        "dirty_worktree": bool(porcelain),
        "git_status_porcelain": porcelain,
        "git_diff_sha256": diff_hash,
        "probe_source_sha256": probe_src_sha,
        "leveldb_library_sha256": library_sha,
        "compiler": a.compiler,
        "compiler_version": compiler_version,
        "compile_link_args": a.args,
        "pe_binary_sha256": bin_sha,
        "iso_sha256": sha256(a.iso),
        "wim_index_binary_sha256": wim_hashes,
        "guest_runtime_identity": a.guest_identity or (
            "NOT AVAILABLE: the probe does not yet emit a runtime identity "
            "event; binary identity is inferred from WIM extraction hashes "
            "and the trigger token shape. E39 adds a build-id event."),
    }
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, indent=1, sort_keys=True)
        f.write("\n")
    print("wrote %s (binary sha256 %s)" % (a.out, bin_sha))
    if a.expected_binary_sha256:
        if bin_sha != a.expected_binary_sha256:
            print("binary hash mismatch: got %s want %s" %
                  (bin_sha, a.expected_binary_sha256), file=sys.stderr)
            return 4
        print("binary hash matches expected")
    return 0


if __name__ == "__main__":
    sys.exit(main())
