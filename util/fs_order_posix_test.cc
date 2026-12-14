// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// POSIX-specific fs-order tests: the raw POSIX adapter is exercised under
// every policy and with both fsync and fdatasync.  This is the Linux/macOS
// CI coverage for the seven small-scale workloads.

#include <unistd.h>

#include "util/fs_order_workload.h"

#if !defined(_WIN32)

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "leveldb/env.h"
#include "util/testutil.h"

namespace leveldb {
namespace fs_order {
namespace {

class FsOrderPosixTest : public testing::Test {
 protected:
  void SetUp() override {
    env_ = Env::Default();
    std::string base;
    ASSERT_LEVELDB_OK(env_->GetTestDirectory(&base));
    static std::atomic<int> counter{0};
    root_ = base + "/fs_order_posix_" + std::to_string(::getpid()) + "_" +
            std::to_string(counter.fetch_add(1));
    RemoveTree(root_);
    ASSERT_LEVELDB_OK(env_->CreateDir(root_));
  }

  void TearDown() override {
    if (!root_.empty()) RemoveTree(root_);
  }

  void RemoveTree(const std::string& path) {
    std::vector<std::string> names;
    if (env_->GetChildren(path, &names).ok()) {
      for (const std::string& name : names) {
        if (name == "." || name == "..") continue;
        env_->RemoveFile(path + "/" + name);
      }
    }
    env_->RemoveDir(path);
  }

  std::string MakeDir(const std::string& name) {
    const std::string path = root_ + "/" + name;
    RemoveTree(path);
    EXPECT_LEVELDB_OK(env_->CreateDir(path));
    return path;
  }

  Status Run(FileSystem* fs, int index, int steps, const std::string& dir) {
    Runner runner(fs, GetWorkload(index), dir);
    Status status = runner.Prepare();
    if (!status.ok()) return status;
    for (int step = 0; step < steps; ++step) {
      status = runner.Step(static_cast<uint64_t>(step));
      if (!status.ok()) return status;
      std::vector<std::string> failures;
      status = runner.Verify(&failures);
      if (!status.ok()) return status;
      if (!failures.empty()) {
        return Status::Corruption(WorkloadName(index) +
                                  std::string(": ") + failures.front());
      }
    }
    return Status::OK();
  }

  Env* env_ = nullptr;
  std::string root_;
};

TEST_F(FsOrderPosixTest, AllWorkloadsAllPoliciesBothSyncModes) {
  const SyncPolicy policies[] = {
      SyncPolicy::kNoSync,     SyncPolicy::kFileOnly,
      SyncPolicy::kParentDir,  SyncPolicy::kProduction,
      SyncPolicy::kProductionWithDir,
  };
  const PosixSyncMode modes[] = {PosixSyncMode::kFsync,
                                 PosixSyncMode::kFdatasync};
  for (int index = 0; index < kNumWorkloads; ++index) {
    for (SyncPolicy policy : policies) {
      for (PosixSyncMode mode : modes) {
        const std::string dir = MakeDir(
            std::string("w") + std::to_string(index) + "_" +
            SyncPolicyName(policy) + "_" + PosixSyncModeName(mode));
        std::unique_ptr<FileSystem> fs = NewPosixFileSystem(policy, mode);
        ASSERT_TRUE(fs != nullptr);
        ASSERT_LEVELDB_OK(Run(fs.get(), index, 2, dir))
            << WorkloadName(index) << " " << SyncPolicyName(policy) << " "
            << PosixSyncModeName(mode);
      }
    }
  }
}

TEST_F(FsOrderPosixTest, SyncDirOpensAndSyncsTheDirectoryItself) {
  const std::string dir = MakeDir("sync_dir_probe");
  std::unique_ptr<FileSystem> fs =
      NewPosixFileSystem(SyncPolicy::kParentDir, PosixSyncMode::kFsync);
  ASSERT_TRUE(fs != nullptr);
  ASSERT_LEVELDB_OK(fs->SyncDir(dir));
  // A missing directory must fail: a real directory open, not a file sync
  // replaced by a no-op.
  ASSERT_FALSE(fs->SyncDir(dir + "/does-not-exist").ok());
}

TEST_F(FsOrderPosixTest, VolumeRootPolicyIsNotAvailableOnPosix) {
  ASSERT_EQ(NewPosixFileSystem(SyncPolicy::kExperimentalVolumeRoot,
                               PosixSyncMode::kFsync),
            nullptr);
}

TEST_F(FsOrderPosixTest, UnicodeDirectoryPath) {
  const std::string dir = MakeDir("fs_order_unicode_中文_é");
  std::unique_ptr<FileSystem> fs =
      NewPosixFileSystem(SyncPolicy::kParentDir, PosixSyncMode::kFsync);
  ASSERT_TRUE(fs != nullptr);
  ASSERT_LEVELDB_OK(Run(fs.get(), 4, 2, dir));
}

}  // namespace
}  // namespace fs_order
}  // namespace leveldb

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#endif  // !defined(_WIN32)
