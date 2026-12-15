// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// Portable tests for the seven fs-order workloads.  The same file is compiled
// and run on Linux, macOS and Windows: it uses leveldb::Env for directory
// setup and, as the production path, for the workload itself.

#include "util/fs_order_workload.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "leveldb/env.h"
#include "leveldb/status.h"
#include "util/testutil.h"

#if !defined(_WIN32)
#include <unistd.h>
#else
#include <process.h>
#define getpid _getpid
#endif

namespace leveldb {
namespace fs_order {
namespace {

void EncodeRecords(const std::vector<uint64_t>& values, std::string* out) {
  for (uint64_t value : values) {
    for (int i = 0; i < 8; ++i) {
      out->push_back(static_cast<char>((value >> (8 * i)) & 0xff));
    }
  }
}

Status CreateRecords(Env* env, const std::string& path,
                     const std::vector<uint64_t>& values) {
  WritableFile* file = nullptr;
  Status status = env->NewWritableFile(path, &file);
  if (!status.ok()) return status;
  std::string bytes;
  EncodeRecords(values, &bytes);
  if (!bytes.empty()) status = file->Append(Slice(bytes));
  Status close = file->Close();
  delete file;
  if (status.ok()) status = close;
  return status;
}

class FsOrderTest : public testing::Test {
 protected:
  void SetUp() override {
    env_ = Env::Default();
    std::string base;
    ASSERT_LEVELDB_OK(env_->GetTestDirectory(&base));
    // The name is unique per process (pid), so a rerun cannot collide with a
    // directory a previous run left behind; the cleanup below handles a crash
    // inside this same pid's earlier test.
    static std::atomic<int> counter{0};
    root_ = base + "/fs_order_test_" + std::to_string(::getpid()) + "_" +
            std::to_string(counter.fetch_add(1));
    RemoveTree(root_);
    ASSERT_LEVELDB_OK(env_->CreateDir(root_));
  }

  void TearDown() override {
    if (!root_.empty()) RemoveTree(root_);
  }

  std::string MakeDir(const std::string& name) {
    const std::string path = root_ + "/" + name;
    env_->RemoveDir(path);
    EXPECT_LEVELDB_OK(env_->CreateDir(path));
    return path;
  }

  void RemoveTree(const std::string& path) {
    std::vector<std::string> names;
    if (env_->GetChildren(path, &names).ok()) {
      for (const std::string& name : names) {
        if (name == "." || name == "..") continue;
        const std::string child = path + "/" + name;
        // Recurse into the per-workload sub-directories MakeDir creates.
        std::vector<std::string> grand;
        if (env_->GetChildren(child, &grand).ok()) {
          for (const std::string& g : grand) {
            if (g == "." || g == "..") continue;
            env_->RemoveFile(child + "/" + g);
          }
          env_->RemoveDir(child);
        } else {
          env_->RemoveFile(child);
        }
      }
    }
    env_->RemoveDir(path);
  }

  Status RunWorkload(FileSystem* fs, int index, int steps,
                     const std::string& dir) {
    Runner runner(fs, GetWorkload(index), dir);
    Status status = runner.Prepare();
    if (!status.ok()) return status;
    for (int i = 0; i < steps; ++i) {
      status = runner.Step(static_cast<uint64_t>(i));
      if (!status.ok()) return status;
      std::vector<std::string> failures;
      status = runner.Verify(&failures);
      if (!status.ok()) return status;
      if (!failures.empty()) {
        return Status::Corruption("workload invariant failed: " +
                                  failures.front());
      }
    }
    return Status::OK();
  }

  Env* env_ = nullptr;
  std::string root_;
};

TEST_F(FsOrderTest, WorkloadNamesAreStable) {
  ASSERT_EQ(kNumWorkloads, 7);
  ASSERT_STREQ(WorkloadName(0), "create_before_delete");
  ASSERT_STREQ(WorkloadName(1), "delete_before_create");
  ASSERT_STREQ(WorkloadName(2), "rename_before_rename");
  ASSERT_STREQ(WorkloadName(3), "rename_before_write_to_another_file");
  ASSERT_STREQ(WorkloadName(4), "rename_before_write_to_log");
  ASSERT_STREQ(WorkloadName(5), "delete_before_write_to_log");
  ASSERT_STREQ(WorkloadName(6), "create_before_write_to_log");
  for (int i = 0; i < kNumWorkloads; ++i) {
    ASSERT_EQ(GetWorkloadByName(WorkloadName(i)), GetWorkload(i));
  }
  ASSERT_EQ(GetWorkloadByName("no_such_workload"), nullptr);
}

// Every reachable in-process state (after 0, 1, 2 and 3 steps) must satisfy
// the verifier: this is the pre-crash self-check of the state transitions.
TEST_F(FsOrderTest, VerifierAcceptsReachableStates) {
  for (int index = 0; index < kNumWorkloads; ++index) {
    const std::string dir = MakeDir(std::string("reachable_") +
                                    std::to_string(index));
    std::unique_ptr<FileSystem> fs =
        NewEnvFileSystem(env_, SyncPolicy::kProduction);
    ASSERT_TRUE(fs != nullptr) << WorkloadName(index);
    Runner runner(fs.get(), GetWorkload(index), dir);
    ASSERT_LEVELDB_OK(runner.Prepare()) << WorkloadName(index);
    std::vector<std::string> failures;
    ASSERT_LEVELDB_OK(runner.Verify(&failures)) << WorkloadName(index);
    ASSERT_TRUE(failures.empty()) << WorkloadName(index) << ": "
                                  << failures.front();
    for (int step = 0; step < 3; ++step) {
      ASSERT_LEVELDB_OK(runner.Step(static_cast<uint64_t>(step)))
          << WorkloadName(index) << " step " << step;
      failures.clear();
      ASSERT_LEVELDB_OK(runner.Verify(&failures)) << WorkloadName(index);
      ASSERT_TRUE(failures.empty())
          << WorkloadName(index) << " step " << step << ": "
          << failures.front();
    }
  }
}

// A recovered directory must be rejected when a specific invariant does not
// hold.  Each case constructs a plausible post-crash directory by hand.
TEST_F(FsOrderTest, VerifierRejectsInvalidStates) {
  std::unique_ptr<FileSystem> fs =
      NewEnvFileSystem(env_, SyncPolicy::kProduction);
  ASSERT_TRUE(fs != nullptr);

  struct Case {
    int index;
    std::vector<std::string> files;
    std::vector<std::vector<uint64_t>> records;
    const char* needle;
  };
  const std::vector<Case> cases = {
      // create_before_delete: an empty directory (create lost, delete kept).
      {0, {}, {}, "one to three files"},
      // create_before_delete: non-consecutive survivors.
      {0, {"0", "2"}, {{}, {}}, "not consecutive"},
      // delete_before_create: two files cannot survive the ordered step.
      {1, {"0", "1"}, {{}, {}}, "zero or one file"},
      // rename_before_rename: one file is not the two-file invariant.
      {2, {"0"}, {{}}, "exactly two files"},
      // rename_before_write_to_another_file: wrong value in the renamed file.
      {3, {"0", "1"}, {{7}, {1}}, "holds 7"},
      // rename_before_write_to_log: the log points at a missing name.
      {4, {"0", "9"}, {{5}, {}}, "log record says"},
      // delete_before_write_to_log: a stale file that the log says was deleted.
      {5, {"0", "1"}, {{1}, {}}, "was deleted"},
      // create_before_write_to_log: a file the log does not know about.
      {6, {"0", "5"}, {{2}, {}}, "was created"},
  };

  for (size_t i = 0; i < cases.size(); ++i) {
    const Case& c = cases[i];
    const std::string dir =
        MakeDir("invalid_" + std::to_string(i) + "_" +
                std::to_string(c.index));
    for (size_t f = 0; f < c.files.size(); ++f) {
      ASSERT_LEVELDB_OK(
          CreateRecords(env_, dir + "/" + c.files[f], c.records[f]));
    }
    Runner runner(fs.get(), GetWorkload(c.index), dir);
    std::vector<std::string> failures;
    ASSERT_LEVELDB_OK(runner.Verify(&failures));
    ASSERT_FALSE(failures.empty()) << "case " << i << " (" << c.needle << ")";
    bool found = false;
    for (const std::string& failure : failures) {
      if (failure.find(c.needle) != std::string::npos) found = true;
    }
    ASSERT_TRUE(found) << "case " << i << ": expected '" << c.needle
                       << "' in '" << failures.front() << "'";
  }
}

// The production Env path executes every workload for three steps.
TEST_F(FsOrderTest, EnvProductionRunsAllWorkloads) {
  for (int index = 0; index < kNumWorkloads; ++index) {
    const std::string dir =
        MakeDir("env_production_" + std::to_string(index));
    std::unique_ptr<FileSystem> fs =
        NewEnvFileSystem(env_, SyncPolicy::kProduction);
    ASSERT_TRUE(fs != nullptr);
    ASSERT_LEVELDB_OK(RunWorkload(fs.get(), index, 3, dir))
        << WorkloadName(index);
  }
}

TEST_F(FsOrderTest, EnvPoliciesThatNeedDirectorySyncAreRejected) {
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kParentDir), nullptr);
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kProductionWithDir), nullptr);
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kExperimentalVolumeRoot),
            nullptr);
  // E39 Win32-only dimension controls have no Env/POSIX equivalent.
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kWriteThroughNoTarget), nullptr);
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kPlainRenameTargetFlush), nullptr);
  ASSERT_EQ(NewEnvFileSystem(env_, SyncPolicy::kPlainRenameOnly), nullptr);
}

TEST_F(FsOrderTest, PolicyNamesRoundTrip) {
  const SyncPolicy policies[] = {
      SyncPolicy::kNoSync,             SyncPolicy::kFileOnly,
      SyncPolicy::kParentDir,          SyncPolicy::kProduction,
      SyncPolicy::kProductionWithDir,  SyncPolicy::kExperimentalVolumeRoot,
      SyncPolicy::kWriteThroughNoTarget, SyncPolicy::kPlainRenameTargetFlush,
      SyncPolicy::kPlainRenameOnly,
  };
  for (SyncPolicy policy : policies) {
    SyncPolicy parsed = SyncPolicy::kNoSync;
    ASSERT_TRUE(ParseSyncPolicy(SyncPolicyName(policy), &parsed));
    ASSERT_EQ(parsed, policy);
  }
  SyncPolicy parsed = SyncPolicy::kNoSync;
  ASSERT_FALSE(ParseSyncPolicy("fsync", &parsed));
}

// E39 strict verifier: it must accept every legal state and reject the
// E38 shape-verifier false positives (wrong name, wrong value, stray file,
// step-shape confusion).  States are written directly to a fresh directory
// with the production Env; VerifyStrict loads them back and checks against
// the generated exact-state table.
class StrictVerifyTest : public testing::Test {
 protected:
  void SetUp() override {
    env_ = Env::Default();
    std::string base;
    ASSERT_LEVELDB_OK(env_->GetTestDirectory(&base));
    static std::atomic<int> counter{0};
    root_ = base + "/fs_strict_" + std::to_string(::getpid()) + "_" +
            std::to_string(counter.fetch_add(1));
    Clear();
    ASSERT_LEVELDB_OK(env_->CreateDir(root_));
  }
  void TearDown() override {
    if (!root_.empty()) Clear();
  }
  void Clear() {
    std::vector<std::string> names;
    if (env_->GetChildren(root_, &names).ok()) {
      for (const std::string& n : names) {
        if (n == "." || n == "..") continue;
        const std::string p = root_ + "/" + n;
        std::vector<std::string> sub;
        if (env_->GetChildren(p, &sub).ok()) {
          for (const std::string& g : sub) {
            if (g == "." || g == "..") continue;
            env_->RemoveFile(p + "/" + g);
          }
          env_->RemoveDir(p);
        } else {
          env_->RemoveFile(p);
        }
      }
    }
    env_->RemoveDir(root_);
  }
  void WriteState(const std::map<std::string, std::vector<uint64_t>>& state) {
    for (const auto& entry : state) {
      WritableFile* f = nullptr;
      ASSERT_LEVELDB_OK(env_->NewWritableFile(root_ + "/" + entry.first, &f));
      std::string bytes;
      EncodeRecords(entry.second, &bytes);
      if (!bytes.empty()) ASSERT_LEVELDB_OK(f->Append(bytes));
      ASSERT_LEVELDB_OK(f->Close());
      delete f;
    }
  }
  bool StrictOk(int w, uint64_t step, int cut,
                const std::map<std::string, std::vector<uint64_t>>& state) {
    Clear();
    if (!env_->CreateDir(root_).ok()) return false;
    WriteState(state);
    std::unique_ptr<FileSystem> fs = NewEnvFileSystem(env_, SyncPolicy::kProduction);
    if (fs == nullptr) return false;
    std::vector<std::string> failures;
    Status s = VerifyStrict(w, step, cut, root_, fs.get(), &failures);
    return s.ok() && failures.empty();
  }

  Env* env_ = nullptr;
  std::string root_;
};

TEST_F(StrictVerifyTest, AcceptsExactLegalStates) {
  ASSERT_TRUE(StrictOk(0, 0, 0, {{"0", {}}}));
  ASSERT_TRUE(StrictOk(0, 0, 1, {{"0", {}}, {"1", {}}}));
  ASSERT_TRUE(StrictOk(2, 0, 1, {{"1", {}}, {"2", {}}}));
  ASSERT_TRUE(StrictOk(3, 0, 5, {{"1", {1, 3}}, {"2", {2}}}));
  ASSERT_TRUE(StrictOk(5, 0, 8, {{"0", {0, 1}}}));
  ASSERT_TRUE(StrictOk(6, 1, 8, {{"0", {1, 2, 3}}, {"3", {}}}));
}

// Audit F-02: the strict verifier must be CUT-AWARE - a state that requires
// a sub-operation LATER than |cut| is rejected even if it is legal at a later
// cut of the same step.  (A state produced by an earlier sub may still be
// lost at a later cut - losing effects is legal; gaining future effects is
// not.)
TEST_F(StrictVerifyTest, RejectsStatesFromLaterCuts) {
  // W5 step0 cut0: only `create w1` has run; the FINAL state {0:(0,1)}
  // requires the log write, which happens at sub 6 - must be rejected.
  ASSERT_FALSE(StrictOk(5, 0, 0, {{"0", {0, 1}}}));
  // W3 step0 cut0: the rename has run; the FINAL state {1:(1,3),2:(2,)}
  // requires the later append (sub 3) - must be rejected.
  ASSERT_FALSE(StrictOk(3, 0, 0, {{"1", {1, 3}}, {"2", {2}}}));
  // W6 step1 cut0 (delete-old only): the final {0:(1,2,3),3:()} needs the
  // log write at sub 6 - rejected.
  ASSERT_FALSE(StrictOk(6, 1, 0, {{"0", {1, 2, 3}}, {"3", {}}}));
  // The same final state IS legal at the final cut (8) - positive control.
  ASSERT_TRUE(StrictOk(6, 1, 8, {{"0", {1, 2, 3}}, {"3", {}}}));
}

TEST_F(StrictVerifyTest, RejectsE38FalsePositives) {
  // The exact counterexamples the E38 shape-verifiers accepted.
  ASSERT_FALSE(StrictOk(0, 0, 0, {{"999", {}}}));            // wrong name
  ASSERT_FALSE(StrictOk(0, 0, 0, {{"0", {999}}}));           // wrong record value
  ASSERT_FALSE(StrictOk(1, 0, 4, {{"999", {42}}}));          // wrong name+value
  ASSERT_FALSE(StrictOk(2, 0, 1, {{"5", {}}, {"6", {}}}));   // step-shape confusion
  ASSERT_FALSE(StrictOk(3, 0, 5, {{"1", {99, 3}}, {"2", {2}}}));  // impossible history
  ASSERT_FALSE(StrictOk(4, 0, 5, {{"0", {1, 2}}, {"2", {999}}}));  // stray value
  ASSERT_FALSE(StrictOk(5, 0, 8, {{"0", {999}}}));           // log value never written
  ASSERT_FALSE(StrictOk(6, 0, 8, {{"0", {7}}}));             // log value never written
}

}  // namespace
}  // namespace fs_order
}  // namespace leveldb

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
