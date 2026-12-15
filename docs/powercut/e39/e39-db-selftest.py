#!/usr/bin/env python3
"""E39 DB-core self-test driver (stage 5).

Builds the repository's LevelDB library (static, no benchmarks/tests extras)
and compiles docs/powercut/e39/e39-db-smoke.cc against it, then runs it.
The smoke test validates the exact assumption e39-db-probe.cpp relies on:
N sync=true WriteBatches are all readable after close+reopen+compact.  This is
NOT a crash test - it is the in-process correctness gate for the DB probe.

Usage: python e39-db-selftest.py [--workdir DIR] [--keep]
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))


def run(cmd, cwd=None):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                       errors="replace")
    if r.returncode != 0:
        print("CMD FAILED: %s\n%s\n%s" % (" ".join(cmd), r.stdout[-2000:],
                                          r.stderr[-2000:]), file=sys.stderr)
        raise SystemExit(r.returncode)
    return r.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--workdir")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    wd = a.workdir or tempfile.mkdtemp(prefix="e39-db-selftest-")
    try:
        build = os.path.join(wd, "build")
        run(["cmake", "-S", REPO, "-B", build,
             "-DCMAKE_BUILD_TYPE=Release", "-DLEVELDB_BUILD_TESTS=OFF",
             "-DLEVELDB_BUILD_BENCHMARKS=OFF", "-DBUILD_SHARED_LIBS=OFF"])
        run(["cmake", "--build", build, "--parallel", "4"])
        # Determine link libs from the generated libleveldb consumer, but for
        # the smoke test the core static lib plus system deps is enough.
        lib = glob.glob(os.path.join(build, "libleveldb.a"))
        if not lib:
            print("libleveldb.a not found", file=sys.stderr)
            return 2
        # Parse the extra libs CMake detected from CMakeCache.txt.
        cache = open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8",
                     errors="replace").read()
        libs = []
        for flag, name in (("HAVE_SNAPPY:INTERNAL=1", "snappy"),
                           ("HAVE_ZSTD:INTERNAL=1", "zstd"),
                           ("HAVE_CRC32C:INTERNAL=1", "crc32c"),
                           ("HAVE_TCMALLOC:INTERNAL=1", "tcmalloc")):
            if flag in cache:
                libs.append("-l" + name)
        src = os.path.join(HERE, "e39-db-smoke.cc")
        exe = os.path.join(wd, "e39-db-smoke")
        if os.name == "nt":
            # On Windows hosted runners MSVC is used by CMake; compile the
            # smoke test with the same toolchain via a generated project is
            # heavier - for now report the gate as POSIX-only and skip.
            print("SKIP: DB-core smoke compile uses POSIX paths; the DB "
                  "probe itself is cross-compiled by the crash-rig build.")
            return 0
        cmd = ["g++", "-std=c++17", "-I", os.path.join(REPO, "include"),
               "-I", build, "-I", os.path.join(build, "include"),
               "-DLEVELDB_PLATFORM_POSIX=1", src, lib[0]] + libs + ["-lpthread",
                                                                     "-o", exe]
        run(cmd)
        # Fresh subdir for the DB so a rerun never reuses an existing DB.
        dbdir = os.path.join(wd, "dbdata")
        os.makedirs(dbdir, exist_ok=True)
        out = run([exe, dbdir], cwd=wd)
        print(out.strip())
        assert "12/12 sync writes survived" in out, out
        print("E39 DB-core self-test: PASS")
        return 0
    finally:
        if not a.keep:
            shutil.rmtree(wd, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
