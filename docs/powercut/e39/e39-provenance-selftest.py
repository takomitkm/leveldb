#!/usr/bin/env python3
"""Self-test for e39-provenance.py (task 2.1: provenance self-test).

Creates a tiny synthetic artifact set in a temp dir, runs the recorder, and
asserts all ten required fields are present with correct SHA-256 values and
that a wrong --expected-binary-sha256 is rejected (exit 4), without needing a
compiler/WIM.  Usage: python e39-provenance-selftest.py
"""
import hashlib
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "e39-provenance.py")


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def main():
    with tempfile.TemporaryDirectory(prefix="e39-prov-test-") as d:
        paths = {}
        for name in ("probe.cpp", "libleveldb.a", "probe.exe", "pe.iso"):
            p = os.path.join(d, name)
            with open(p, "wb") as f:
                f.write(("content of " + name).encode("utf-8"))
            paths[name] = p
        a_dir = os.path.join(d, "gitrepo")
        os.makedirs(a_dir)
        subprocess.run(["git", "init", "-q"], cwd=a_dir, check=True)
        subprocess.run(["git", "-c", "user.email=a@b", "-c", "user.name=a",
                        "commit", "-q", "--allow-empty", "-m", "init"],
                       cwd=a_dir, check=True)
        out = os.path.join(d, "build.provenance.json")
        cmd = [sys.executable, SCRIPT, "--repo", a_dir, "--out", out,
               "--probe-src", paths["probe.cpp"], "--library", paths["libleveldb.a"],
               "--binary", paths["probe.exe"], "--iso", paths["pe.iso"],
               "--compiler", "python", "--args", "-std=c++17 -O2"]
        # --compiler python: `python --version` gives a version string, enough
        # to exercise the field without a real C++ compiler.
        r = subprocess.run(cmd, capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        data = json.load(open(out, encoding="utf-8"))
        for field in ("git_commit_sha", "dirty_worktree", "probe_source_sha256",
                      "leveldb_library_sha256", "compiler_version",
                      "compile_link_args", "pe_binary_sha256", "iso_sha256",
                      "wim_index_binary_sha256", "guest_runtime_identity"):
            assert field in data, "missing field " + field
        assert data["probe_source_sha256"] == sha(paths["probe.cpp"])
        assert data["leveldb_library_sha256"] == sha(paths["libleveldb.a"])
        assert data["pe_binary_sha256"] == sha(paths["probe.exe"])
        assert data["iso_sha256"] == sha(paths["pe.iso"])
        assert len(data["git_commit_sha"]) == 40
        print("provenance self-test: 10 fields present, hashes correct")
        # mismatch detection
        r2 = subprocess.run(cmd + ["--expected-binary-sha256", "0" * 64],
                            capture_output=True, text=True)
        assert r2.returncode == 4, ("mismatch not detected: rc=%s" % r2.returncode)
        print("provenance self-test: binary hash mismatch correctly rejected")


if __name__ == "__main__":
    main()
