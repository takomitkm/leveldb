// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#include "util/fs_order_workload.h"

#include "docs/powercut/e39/e39_state_table_generated.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace leveldb {
namespace fs_order {
namespace {

std::string Join(const std::string& dir, uint64_t id) {
  return dir + "/" + std::to_string(id);
}

// Strict decimal file-name parser: no leading zeros, no sign, no overflow.
// This mirrors the original tool's `std::to_string(i) == filename` check.
bool ParseDecimalName(const std::string& name, uint64_t* value) {
  if (name.empty()) return false;
  if (name.size() > 1 && name[0] == '0') return false;
  uint64_t v = 0;
  for (char c : name) {
    if (c < '0' || c > '9') return false;
    const uint64_t digit = static_cast<uint64_t>(c - '0');
    if (v > (UINT64_MAX - digit) / 10) return false;
    v = v * 10 + digit;
  }
  *value = v;
  return true;
}

// A step expressed as a list of named, stateful sub-operations.  Each closure
// owns the handles it opened by holding them in the shared |state|, which the
// session keeps alive; a crash-rig trial that leaks the session therefore
// leaves the operation's handles open, exactly as a real crash would.
class FunctionStep : public StepSession {
 public:
  struct Sub {
    const char* name;
    std::function<Status()> run;
  };
  explicit FunctionStep(std::vector<Sub> subs) : subs_(std::move(subs)) {}

  int NumSubs() const override { return static_cast<int>(subs_.size()); }
  const char* SubName(int sub) const override { return subs_[sub].name; }
  Status Run(int sub) override { return subs_[sub].run(); }

 private:
  std::vector<Sub> subs_;
};

// Keeps the FileHandle opened during a step alive until the session dies.
struct HandleState {
  FileHandle* file = nullptr;
};

Status CreateEmptyFile(FileSystem* fs, const std::string& path) {
  FileHandle* file = nullptr;
  Status status = fs->CreateNewFile(path, &file);
  if (!status.ok()) return status;
  status = fs->SyncFile(file);
  Status close = file->Close();
  if (status.ok()) status = close;
  return status;
}

Status CreateFileWithValue(FileSystem* fs, const std::string& path,
                           uint64_t value) {
  FileHandle* file = nullptr;
  Status status = fs->CreateNewFile(path, &file);
  if (!status.ok()) return status;
  status = file->AppendRecord(value);
  if (status.ok()) status = fs->SyncFile(file);
  Status close = file->Close();
  if (status.ok()) status = close;
  return status;
}

Status LoadDirectory(FileSystem* fs, const std::string& dir,
                     std::map<uint64_t, std::vector<uint64_t>>* files,
                     std::vector<std::string>* failures) {
  std::vector<std::string> names;
  Status status = fs->ListDir(dir, &names);
  if (!status.ok()) return status;
  for (const std::string& name : names) {
    uint64_t id = 0;
    if (!ParseDecimalName(name, &id)) {
      failures->push_back("directory entry '" + name +
                          "' is not a canonical decimal file name");
      continue;
    }
    std::vector<uint64_t> records;
    const Status read = fs->ReadFileRecords(Join(dir, id), &records);
    if (!read.ok()) {
      failures->push_back("entry '" + name +
                          "' is not a readable regular file: " +
                          read.ToString());
      continue;
    }
    (*files)[id] = std::move(records);
  }
  return Status::OK();
}

std::vector<uint64_t> SortedIds(
    const std::map<uint64_t, std::vector<uint64_t>>& files) {
  std::vector<uint64_t> ids;
  ids.reserve(files.size());
  for (const auto& entry : files) ids.push_back(entry.first);
  return ids;
}

bool CheckConsecutive(const std::vector<uint64_t>& ids,
                      std::vector<std::string>* failures) {
  bool ok = true;
  for (size_t i = 0; i + 1 < ids.size(); ++i) {
    if (ids[i] + 1 != ids[i + 1]) {
      failures->push_back("files are not consecutive: " +
                          std::to_string(ids[i]) + " and " +
                          std::to_string(ids[i + 1]));
      ok = false;
    }
  }
  return ok;
}

// Returns the last complete record of file |id|.  Sets *ok=false (and does not
// touch *value) when the file is missing or has no complete record; the caller
// uses |what| to phrase the invariant message.
bool LastRecord(const std::map<uint64_t, std::vector<uint64_t>>& files,
                uint64_t id, uint64_t* value, std::vector<std::string>* failures,
                const char* what) {
  const auto it = files.find(id);
  if (it == files.end()) {
    failures->push_back(std::string(what) + " file '" + std::to_string(id) +
                        "' is missing");
    return false;
  }
  if (it->second.empty()) {
    failures->push_back(std::string(what) + " file '" + std::to_string(id) +
                        "' has no complete record");
    return false;
  }
  *value = it->second.back();
  return true;
}

class CreateBeforeDelete : public Workload {
 public:
  const char* Name() const override { return "create_before_delete"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    return CreateEmptyFile(fs, Join(dir, 0));
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto state = std::make_shared<HandleState>();
    const std::string next = Join(dir, step + 1);
    const std::string cur = Join(dir, step);
    std::vector<FunctionStep::Sub> subs;
    // create i+1; the handle stays open through the syncs and is closed
    // before the old file is removed, exactly like the create-before-delete
    // ordering the MySQL tool documents.
    subs.push_back({"create", [fs, next, state]() {
                      return fs->CreateNewFile(next, &state->file);
                    }});
    subs.push_back(
        {"sync-file", [fs, state]() { return fs->SyncFile(state->file); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"close", [state]() { return state->file->Close(); }});
    subs.push_back(
        {"delete-old", [fs, cur]() { return fs->RemoveFile(cur); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() < 1 || files.size() > 3) {
      failures->push_back("expected one to three files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    CheckConsecutive(SortedIds(files), failures);
    return Status::OK();
  }
};

class DeleteBeforeCreate : public Workload {
 public:
  const char* Name() const override { return "delete_before_create"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    return CreateEmptyFile(fs, Join(dir, 0));
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto state = std::make_shared<HandleState>();
    const std::string cur = Join(dir, step);
    const std::string next = Join(dir, step + 1);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back(
        {"delete-old", [fs, cur]() { return fs->RemoveFile(cur); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"create", [fs, next, state]() {
                      return fs->CreateNewFile(next, &state->file);
                    }});
    subs.push_back(
        {"sync-file", [fs, state]() { return fs->SyncFile(state->file); }});
    subs.push_back({"close", [state]() { return state->file->Close(); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() > 1) {
      failures->push_back("expected zero or one file, found " +
                          std::to_string(files.size()));
    }
    return Status::OK();
  }
};

class RenameBeforeRename : public Workload {
 public:
  const char* Name() const override { return "rename_before_rename"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    Status status = CreateEmptyFile(fs, Join(dir, 0));
    if (status.ok()) status = CreateEmptyFile(fs, Join(dir, 1));
    return status;
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    const std::string from = Join(dir, step);
    const std::string to = Join(dir, step + 2);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back(
        {"rename", [fs, from, to]() { return fs->RenameFile(from, to); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() != 2) {
      failures->push_back("expected exactly two files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    CheckConsecutive(SortedIds(files), failures);
    return Status::OK();
  }
};

class RenameBeforeWriteToAnotherFile : public Workload {
 public:
  const char* Name() const override {
    return "rename_before_write_to_another_file";
  }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    Status status = CreateFileWithValue(fs, Join(dir, 0), 2);
    if (status.ok()) status = CreateFileWithValue(fs, Join(dir, 1), 1);
    return status;
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto state = std::make_shared<HandleState>();
    const std::string from = Join(dir, step);
    const std::string to = Join(dir, step + 2);
    const std::string other = Join(dir, step + 1);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back(
        {"rename", [fs, from, to]() { return fs->RenameFile(from, to); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"open-other", [fs, other, state]() {
                      return fs->OpenAppendFile(other, &state->file);
                    }});
    subs.push_back({"write-other",
                    [state, step]() {
                      return state->file->AppendRecord(step + 3);
                    }});
    subs.push_back(
        {"sync-other", [fs, state]() { return fs->SyncFile(state->file); }});
    subs.push_back({"close-other", [state]() { return state->file->Close(); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() != 2) {
      failures->push_back("expected exactly two files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    const std::vector<uint64_t> ids = SortedIds(files);
    if (!CheckConsecutive(ids, failures)) return Status::OK();
    const uint64_t n = ids[0];
    uint64_t a = 0;
    uint64_t b = 0;
    if (!LastRecord(files, n, &a, failures, "renamed")) return Status::OK();
    if (!LastRecord(files, n + 1, &b, failures, "written")) return Status::OK();
    // Before the rename file n held value n; the rename moved it to n+2, so a
    // recovered file n must still carry either its pre-rename value n or the
    // value n+2 that arrived by rename; a mismatch is a torn namespace.
    if (a != n && a != n + 2) {
      failures->push_back("file " + std::to_string(n) + " holds " +
                          std::to_string(a) + ", expected " +
                          std::to_string(n) + " or " + std::to_string(n + 2));
    }
    if (b != n + 1) {
      failures->push_back("file " + std::to_string(n + 1) + " holds " +
                          std::to_string(b) + ", expected " +
                          std::to_string(n + 1));
    }
    return Status::OK();
  }
};

class RenameBeforeWriteToLog : public Workload {
 public:
  const char* Name() const override { return "rename_before_write_to_log"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    Status status = CreateFileWithValue(fs, Join(dir, 0), 1);
    if (status.ok()) status = CreateEmptyFile(fs, Join(dir, 1));
    return status;
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto state = std::make_shared<HandleState>();
    const std::string from = Join(dir, step + 1);
    const std::string to = Join(dir, step + 2);
    const std::string log = Join(dir, 0);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back(
        {"rename", [fs, from, to]() { return fs->RenameFile(from, to); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"open-log", [fs, log, state]() {
                      return fs->OpenAppendFile(log, &state->file);
                    }});
    subs.push_back({"write-log",
                    [state, step]() {
                      return state->file->AppendRecord(step + 2);
                    }});
    subs.push_back(
        {"sync-log", [fs, state]() { return fs->SyncFile(state->file); }});
    subs.push_back({"close-log", [state]() { return state->file->Close(); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() != 2) {
      failures->push_back("expected exactly two files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    if (files.find(0) == files.end()) {
      failures->push_back("the log file '0' is missing");
      return Status::OK();
    }
    uint64_t n = 0;
    if (!LastRecord(files, 0, &n, failures, "log")) return Status::OK();
    const std::vector<uint64_t> ids = SortedIds(files);
    const uint64_t other = ids[0] == 0 ? ids[1] : ids[0];
    // The log's last record n means "the rename to name n has been logged";
    // the other file is either still under name n or already renamed to n+1.
    if (other != n && other != n + 1) {
      failures->push_back("log record says the other file should be " +
                          std::to_string(n) + " or " + std::to_string(n + 1) +
                          ", but its name is " + std::to_string(other));
    }
    return Status::OK();
  }
};

class DeleteBeforeWriteToLog : public Workload {
 public:
  const char* Name() const override { return "delete_before_write_to_log"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    return CreateFileWithValue(fs, Join(dir, 0), 0);
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto create_state = std::make_shared<HandleState>();
    auto log_state = std::make_shared<HandleState>();
    const std::string cur = Join(dir, step + 1);
    const std::string log = Join(dir, 0);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back({"create", [fs, cur, create_state]() {
                      return fs->CreateNewFile(cur, &create_state->file);
                    }});
    subs.push_back({"sync-create", [fs, create_state]() {
                      return fs->SyncFile(create_state->file);
                    }});
    subs.push_back(
        {"close", [create_state]() { return create_state->file->Close(); }});
    subs.push_back(
        {"delete", [fs, cur]() { return fs->RemoveFile(cur); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"open-log", [fs, log, log_state]() {
                      return fs->OpenAppendFile(log, &log_state->file);
                    }});
    subs.push_back({"write-log",
                    [log_state, step]() {
                      return log_state->file->AppendRecord(step + 1);
                    }});
    subs.push_back(
        {"sync-log", [fs, log_state]() { return fs->SyncFile(log_state->file); }});
    subs.push_back(
        {"close-log", [log_state]() { return log_state->file->Close(); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() < 1 || files.size() > 2) {
      failures->push_back("expected one or two files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    if (files.find(0) == files.end()) {
      failures->push_back("the log file '0' is missing");
      return Status::OK();
    }
    uint64_t n = 0;
    if (!LastRecord(files, 0, &n, failures, "log")) return Status::OK();
    if (files.size() == 2) {
      const std::vector<uint64_t> ids = SortedIds(files);
      const uint64_t other = ids[0] == 0 ? ids[1] : ids[0];
      // The log says file n+1 was created then deleted.  A surviving file
      // other than n+1 means either a stale pre-delete name or a lost record.
      if (other != n + 1) {
        failures->push_back("log record says file " + std::to_string(n + 1) +
                            " was deleted, but a file named " +
                            std::to_string(other) + " is still present");
      }
    }
    return Status::OK();
  }
};

class CreateBeforeWriteToLog : public Workload {
 public:
  const char* Name() const override { return "create_before_write_to_log"; }

  Status Prepare(const std::string& dir, FileSystem* fs) override {
    Status status = CreateFileWithValue(fs, Join(dir, 0), 1);
    if (status.ok()) status = CreateEmptyFile(fs, Join(dir, 1));
    return status;
  }

  StepSession* BeginStep(FileSystem* fs, const std::string& dir,
                         uint64_t step) override {
    auto create_state = std::make_shared<HandleState>();
    auto log_state = std::make_shared<HandleState>();
    const std::string old = Join(dir, step + 1);
    const std::string cur = Join(dir, step + 2);
    const std::string log = Join(dir, 0);
    std::vector<FunctionStep::Sub> subs;
    subs.push_back(
        {"delete-old", [fs, old]() { return fs->RemoveFile(old); }});
    subs.push_back({"create", [fs, cur, create_state]() {
                      return fs->CreateNewFile(cur, &create_state->file);
                    }});
    subs.push_back({"sync-create", [fs, create_state]() {
                      return fs->SyncFile(create_state->file);
                    }});
    subs.push_back(
        {"close", [create_state]() { return create_state->file->Close(); }});
    subs.push_back(
        {"sync-dir", [fs, dir]() { return fs->SyncDir(dir); }});
    subs.push_back({"open-log", [fs, log, log_state]() {
                      return fs->OpenAppendFile(log, &log_state->file);
                    }});
    subs.push_back({"write-log",
                    [log_state, step]() {
                      return log_state->file->AppendRecord(step + 2);
                    }});
    subs.push_back(
        {"sync-log", [fs, log_state]() { return fs->SyncFile(log_state->file); }});
    subs.push_back(
        {"close-log", [log_state]() { return log_state->file->Close(); }});
    return new FunctionStep(std::move(subs));
  }

  Status Verify(const std::string& dir, FileSystem* fs,
                std::vector<std::string>* failures) const override {
    std::map<uint64_t, std::vector<uint64_t>> files;
    Status status = LoadDirectory(fs, dir, &files, failures);
    if (!status.ok()) return status;
    if (files.size() < 1 || files.size() > 3) {
      failures->push_back("expected one, two or three files, found " +
                          std::to_string(files.size()));
      return Status::OK();
    }
    if (files.find(0) == files.end()) {
      failures->push_back("the log file '0' is missing");
      return Status::OK();
    }
    uint64_t n = 0;
    if (!LastRecord(files, 0, &n, failures, "log")) return Status::OK();
    const std::vector<uint64_t> ids = SortedIds(files);
    if (files.size() == 2) {
      const uint64_t other = ids[0] == 0 ? ids[1] : ids[0];
      // The log says file n was created.  It is either still there or the
      // next file (n+1) replaced it (delete-before-create ordering).
      if (other != n && other != n + 1) {
        failures->push_back("log record says file " + std::to_string(n) +
                            " was created, but the file name is " +
                            std::to_string(other));
      }
    } else if (files.size() == 3) {
      if (ids[0] != 0 || ids[1] != n || ids[2] != n + 1) {
        failures->push_back("log record says file " + std::to_string(n) +
                            " was created, but the file names are " +
                            std::to_string(ids[0]) + ", " +
                            std::to_string(ids[1]) + " and " +
                            std::to_string(ids[2]));
      }
    }
    return Status::OK();
  }
};

}  // namespace

const char* SyncPolicyName(SyncPolicy policy) {
  switch (policy) {
    case SyncPolicy::kNoSync:
      return "no-sync";
    case SyncPolicy::kFileOnly:
      return "file-only";
    case SyncPolicy::kParentDir:
      return "parent-dir";
    case SyncPolicy::kProduction:
      return "production";
    case SyncPolicy::kProductionWithDir:
      return "production+dir";
    case SyncPolicy::kExperimentalVolumeRoot:
      return "experimental-volume-root";
    case SyncPolicy::kWriteThroughNoTarget:
      return "wt-no-target";
    case SyncPolicy::kPlainRenameTargetFlush:
      return "plain-rename-target-flush";
    case SyncPolicy::kPlainRenameOnly:
      return "plain-rename-only";
  }
  return "unknown";
}

bool ParseSyncPolicy(const std::string& name, SyncPolicy* policy) {
  if (name == "no-sync") {
    *policy = SyncPolicy::kNoSync;
  } else if (name == "file-only") {
    *policy = SyncPolicy::kFileOnly;
  } else if (name == "parent-dir") {
    *policy = SyncPolicy::kParentDir;
  } else if (name == "production") {
    *policy = SyncPolicy::kProduction;
  } else if (name == "production+dir") {
    *policy = SyncPolicy::kProductionWithDir;
  } else if (name == "experimental-volume-root") {
    *policy = SyncPolicy::kExperimentalVolumeRoot;
  } else if (name == "wt-no-target") {
    *policy = SyncPolicy::kWriteThroughNoTarget;
  } else if (name == "plain-rename-target-flush") {
    *policy = SyncPolicy::kPlainRenameTargetFlush;
  } else if (name == "plain-rename-only") {
    *policy = SyncPolicy::kPlainRenameOnly;
  } else {
    return false;
  }
  return true;
}

const char* PosixSyncModeName(PosixSyncMode mode) {
  return mode == PosixSyncMode::kFdatasync ? "fdatasync" : "fsync";
}

const char* WorkloadName(int index) {
  switch (index) {
    case 0:
      return "create_before_delete";
    case 1:
      return "delete_before_create";
    case 2:
      return "rename_before_rename";
    case 3:
      return "rename_before_write_to_another_file";
    case 4:
      return "rename_before_write_to_log";
    case 5:
      return "delete_before_write_to_log";
    case 6:
      return "create_before_write_to_log";
  }
  return nullptr;
}

Workload* GetWorkload(int index) {
  static CreateBeforeDelete create_before_delete;
  static DeleteBeforeCreate delete_before_create;
  static RenameBeforeRename rename_before_rename;
  static RenameBeforeWriteToAnotherFile rename_before_write_to_another_file;
  static RenameBeforeWriteToLog rename_before_write_to_log;
  static DeleteBeforeWriteToLog delete_before_write_to_log;
  static CreateBeforeWriteToLog create_before_write_to_log;
  switch (index) {
    case 0:
      return &create_before_delete;
    case 1:
      return &delete_before_create;
    case 2:
      return &rename_before_rename;
    case 3:
      return &rename_before_write_to_another_file;
    case 4:
      return &rename_before_write_to_log;
    case 5:
      return &delete_before_write_to_log;
    case 6:
      return &create_before_write_to_log;
  }
  return nullptr;
}

Workload* GetWorkloadByName(const std::string& name) {
  for (int i = 0; i < kNumWorkloads; ++i) {
    if (name == WorkloadName(i)) return GetWorkload(i);
  }
  return nullptr;
}

Runner::Runner(FileSystem* fs, Workload* workload, std::string dir)
    : fs_(fs), workload_(workload), dir_(std::move(dir)) {}

Status Runner::Prepare() { return workload_->Prepare(dir_, fs_); }

Status Runner::Step(uint64_t step) { return workload_->Step(dir_, fs_, step); }

Status Runner::Verify(std::vector<std::string>* failures) const {
  return workload_->Verify(dir_, fs_, failures);
}

// --------------------------------------------------------- E39 strict verify
//
// The E38 per-workload Verify() functions check only coarse shape (file count,
// consecutive names, last record) and cannot reject, e.g., a file "999" in
// step 0 or a wrong record value.  VerifyStrict() loads the actual directory
// into a canonical {name -> [records]} state and requires an exact match with
// one of the generated allowed states for (workload, step).  The allowed-state
// table is GENERATED from the same declarative model the Python classifier
// uses, so neither side can drift from the other (E38's failure mode).
Status VerifyStrict(int widx, uint64_t step, int cut, const std::string& dir,
                    FileSystem* fs, std::vector<std::string>* failures) {
  if (widx < 0 || widx >= kNumWorkloads) {
    return Status::InvalidArgument("VerifyStrict: workload out of range");
  }
  std::vector<std::string> names;
  Status status = fs->ListDir(dir, &names);
  if (!status.ok()) return status;

  std::map<std::string, std::vector<uint64_t>> observed;
  for (const std::string& name : names) {
    std::vector<uint64_t> records;
    Status rs = fs->ReadFileRecords(dir + "/" + name, &records);
    if (!rs.ok()) return rs;
    observed[name] = std::move(records);
  }

  const std::vector<e39_generated::State> allowed =
      e39_generated::AllowedStates(widx, step, cut);
  if (allowed.empty()) {
    return Status::InvalidArgument("VerifyStrict: no model for w/step/cut");
  }

  for (const e39_generated::State& candidate : allowed) {
    if (candidate.size() != observed.size()) continue;
    bool match = true;
    for (const e39_generated::FileState& fs_entry : candidate) {
      const auto it = observed.find(fs_entry.name);
      if (it == observed.end() ||
          it->second.size() != fs_entry.records.size()) {
        match = false;
        break;
      }
      size_t i = 0;
      for (uint64_t expected : fs_entry.records) {
        if (it->second[i++] != expected) {
          match = false;
          break;
        }
      }
      if (!match) break;
    }
    if (match) return Status::OK();
  }

  if (failures != nullptr) {
    std::string observed_str = "{";
    for (const auto& entry : observed) {
      observed_str += entry.first + ":[";
      for (size_t i = 0; i < entry.second.size(); ++i) {
        if (i) observed_str += ",";
        observed_str += std::to_string(entry.second[i]);
      }
      observed_str += "],";
    }
    observed_str += "}";
    failures->push_back("state " + observed_str +
                        " is not an allowed state for workload " +
                        std::to_string(widx) + " step " +
                        std::to_string(step));
  }
  return Status::OK();  // an invariant violation is a failure message, not an IO error
}

}  // namespace fs_order
}  // namespace leveldb
