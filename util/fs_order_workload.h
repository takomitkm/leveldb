// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// A portable implementation of the seven fs-order workloads described in
// MySQL PR #895 (comment 6942852689), with the crash-state invariants
// re-derived for this tree.  The workload logic is independent of the
// platform I/O layer: FileSystem implementations provide POSIX, Win32 and
// LevelDB-Env back ends.
//
// Every data file produced by these workloads is a sequence of 8-byte
// little-endian records.  A file's "value" is its last complete record; a
// trailing partial record is a torn append tail and is ignored, like a log
// reader ignores an incomplete final record.  The original tool wrote a
// fixed 8-byte word at offset 0 (`pwrite`/`pread`); LevelDB's Env has no
// positional-write primitive, so this implementation uses append-only
// records instead.  The invariants are the same: they compare the last
// record with the current namespace state.

#ifndef STORAGE_LEVELDB_UTIL_FS_ORDER_WORKLOAD_H_
#define STORAGE_LEVELDB_UTIL_FS_ORDER_WORKLOAD_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "leveldb/status.h"

namespace leveldb {

class Env;

namespace fs_order {

// The sync policy applied by a FileSystem implementation.
//
// The names deliberately keep the individual steps separate; "production"
// never means "all of these":
//   kNoSync                    no file flush, no directory flush, plain rename
//   kFileOnly                  file content flush, no directory flush
//   kParentDir                 file content flush + parent-directory flush
//   kProduction                LevelDB's shipped path for these files: file
//                              content flush + the platform's production
//                              RenameFile semantics (POSIX: plain rename;
//                              Windows: write-through rename + target flush);
//                              no directory flush
//   kProductionWithDir         production plus an explicit parent-directory
//                              flush at the workload's sync points (an
//                              experimental combination, not shipped)
//   kExperimentalVolumeRoot    Windows-only control: file flush + parent-dir
//                              flush + volume-root flush, plain rename.  This
//                              is a pure experimental control; it is not a
//                              product sync path and must not be used by
//                              ordinary-user tests.
enum class SyncPolicy {
  kNoSync = 0,
  kFileOnly = 1,
  kParentDir = 2,
  kProduction = 3,
  kProductionWithDir = 4,
  kExperimentalVolumeRoot = 5,
  // E39 fine-grained controls: each isolates ONE dimension so the crash
  // matrix can attribute a difference to a specific call.  Values are
  // appended so E38's serialized policy numbers stay valid.
  kWriteThroughNoTarget = 6,  // file flush + MOVEFILE_WRITE_THROUGH rename,
                              // NO reopen/target flush (the E36 C3 shape)
  kPlainRenameTargetFlush = 7,  // file flush + plain rename + reopen/target flush
  kPlainRenameOnly = 8,         // file flush + plain rename, no target flush
};

const char* SyncPolicyName(SyncPolicy policy);
bool ParseSyncPolicy(const std::string& name, SyncPolicy* policy);

// POSIX sync primitive selection.  Windows has only FlushFileBuffers, so this
// selection is meaningful only for the POSIX back end.
enum class PosixSyncMode {
  kFsync = 0,
  kFdatasync = 1,
};

const char* PosixSyncModeName(PosixSyncMode mode);

// An open file.  Records are appended at the end.
class FileHandle {
 public:
  virtual ~FileHandle() = default;
  virtual Status AppendRecord(uint64_t value) = 0;
  virtual Status Close() = 0;
};

// Platform I/O abstraction.  Paths are UTF-8 and use '/' separators; the
// platform implementations translate them as needed.
class FileSystem {
 public:
  virtual ~FileSystem() = default;
  virtual SyncPolicy policy() const = 0;

  // Creates a new empty file; fails if it already exists.
  virtual Status CreateNewFile(const std::string& path, FileHandle** file) = 0;
  // Opens an existing file for appending.
  virtual Status OpenAppendFile(const std::string& path, FileHandle** file) = 0;
  virtual Status RemoveFile(const std::string& path) = 0;
  virtual Status RenameFile(const std::string& from,
                            const std::string& to) = 0;
  // Flushes file content according to the policy.  The handle stays open.
  virtual Status SyncFile(FileHandle* file) = 0;
  // Flushes the directory namespace according to the policy.
  virtual Status SyncDir(const std::string& path) = 0;
  // Lists regular-file names (no "." / "..") in a directory.
  virtual Status ListDir(const std::string& path,
                         std::vector<std::string>* names) = 0;
  // Reads all complete 8-byte records of a regular file.
  virtual Status ReadFileRecords(const std::string& path,
                                 std::vector<uint64_t>* records) = 0;
};

// One of the seven workloads.

// A single step of a workload, split into individual filesystem
// sub-operations.  Sub-operations run in index order; the session stops at the
// first failure.  Crash rigs cut inside a step by running subs [0, k) and
// then forcing the crash without destroying the session, so the on-disk state
// corresponds exactly to "sub k returned, nothing after it ran".
class StepSession {
 public:
  virtual ~StepSession() = default;
  virtual int NumSubs() const = 0;
  // Short stable name of the sub-operation (e.g. "create", "sync-dir"),
  // used in crash-rig event records.
  virtual const char* SubName(int sub) const = 0;
  virtual Status Run(int sub) = 0;
  // Runs every sub-operation in order.
  Status RunAll() {
    for (int i = 0; i < NumSubs(); ++i) {
      Status status = Run(i);
      if (!status.ok()) return status;
    }
    return Status::OK();
  }
};

class Workload {
 public:
  virtual ~Workload() = default;
  virtual const char* Name() const = 0;

  // Creates the initial directory state in |dir|, which must exist and be
  // empty.  File contents are flushed through |fs|; callers that need a
  // durable baseline should pass a FileSystem with kParentDir (and flush the
  // volume root themselves where the platform needs it).
  virtual Status Prepare(const std::string& dir, FileSystem* fs) = 0;

  // Opens step |step| as a session of sub-operations.  The caller owns the
  // returned pointer; destroying it releases any handle the session opened.
  // On the crash path the caller deliberately leaks the session (never
  // destroys it) so the file handle stays open across the forced crash,
  // matching how a real crash interrupts an in-progress operation.
  virtual StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                                 uint64_t step) = 0;

  // Executes step |step| completely (all sub-operations).  Equivalent to
  // BeginStep + RunAll + delete.
  Status Step(const std::string& dir, FileSystem* fs, uint64_t step) {
    std::unique_ptr<StepSession> session(BeginStep(fs, dir, step));
    return session->RunAll();
  }

  // Re-derives the state from the actual directory and checks the invariant.
  // Returns a non-OK status only when the directory cannot be read; invariant
  // violations are appended to |failures| (each a specific sentence).
  virtual Status Verify(const std::string& dir, FileSystem* fs,
                        std::vector<std::string>* failures) const = 0;
};

// E39 strict verifier: checks the directory state against the EXACT allowed
// state set for (workload index, step), generated from the declarative model
// in docs/powercut/e39/e39_state_table.py (see e39_state_table_generated.h).
// Unlike the E38 per-workload Verify(), this rejects wrong names, wrong record
// values, stray files and step-shape confusion.  |step| is required because
// "is file k/value v legal" cannot be decided without knowing which step the
// crash interrupted.
Status VerifyStrict(int workload_index, uint64_t step, int cut,
                    const std::string& dir, FileSystem* fs,
                    std::vector<std::string>* failures);

constexpr int kNumWorkloads = 7;

// Index and name mapping (stable, used by the crash-rig probe):
//   0 create_before_delete
//   1 delete_before_create
//   2 rename_before_rename
//   3 rename_before_write_to_another_file
//   4 rename_before_write_to_log
//   5 delete_before_write_to_log
//   6 create_before_write_to_log
const char* WorkloadName(int index);
Workload* GetWorkload(int index);
Workload* GetWorkloadByName(const std::string& name);

// Executes Prepare()/Step()/Verify() for one workload in one directory.
class Runner {
 public:
  Runner(FileSystem* fs, Workload* workload, std::string dir);
  Status Prepare();
  Status Step(uint64_t step);
  Status Verify(std::vector<std::string>* failures) const;
  Workload* workload() const { return workload_; }
  const std::string& dir() const { return dir_; }

 private:
  FileSystem* fs_;
  Workload* workload_;
  std::string dir_;
};

// Platform back ends.  Each returns nullptr when unsupported on this build.
std::unique_ptr<FileSystem> NewPosixFileSystem(SyncPolicy policy,
                                               PosixSyncMode sync_mode);
std::unique_ptr<FileSystem> NewWindowsFileSystem(SyncPolicy policy);
// Drives the operations through a real leveldb::Env.  Only kNoSync, kFileOnly
// and kProduction are meaningful: Env has no directory-sync primitive, so
// kProduction means "whatever the shipped Env does" (including its RenameFile
// implementation), not "add a directory flush".
std::unique_ptr<FileSystem> NewEnvFileSystem(Env* env, SyncPolicy policy);

}  // namespace fs_order
}  // namespace leveldb

#endif  // STORAGE_LEVELDB_UTIL_FS_ORDER_WORKLOAD_H_
