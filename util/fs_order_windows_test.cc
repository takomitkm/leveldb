// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// Windows-specific fs-order tests: the raw Win32 adapter is exercised under
// every policy.  Directory durability uses a real directory handle with
// FILE_FLAG_BACKUP_SEMANTICS; the production rename is the shipped
// write-through + target-flush shape.

#include "util/fs_order_workload.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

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

std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int len = ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                        static_cast<int>(text.size()),
                                        nullptr, 0);
  if (len <= 0) return std::wstring();
  std::wstring wide(static_cast<size_t>(len), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                        static_cast<int>(text.size()), &wide[0], len);
  return wide;
}

std::string WideToUtf8(const std::wstring& text) {
  if (text.empty()) return std::string();
  const int len = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                        static_cast<int>(text.size()), nullptr,
                                        0, nullptr, nullptr);
  if (len <= 0) return std::string();
  std::string narrow(static_cast<size_t>(len), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                        static_cast<int>(text.size()), &narrow[0], len,
                        nullptr, nullptr);
  return narrow;
}

class FsOrderWindowsTest : public testing::Test {
 protected:
  void SetUp() override {
    env_ = Env::Default();
    std::string base;
    ASSERT_LEVELDB_OK(env_->GetTestDirectory(&base));
    static std::atomic<int> counter{0};
    root_ = base + "/fs_order_windows_" +
            std::to_string(::GetCurrentProcessId()) + "_" +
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
        const std::string child = path + "/" + name;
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

TEST_F(FsOrderWindowsTest, AllWorkloadsAllPolicies) {
  const SyncPolicy policies[] = {
      SyncPolicy::kNoSync,            SyncPolicy::kFileOnly,
      SyncPolicy::kParentDir,         SyncPolicy::kProduction,
      SyncPolicy::kProductionWithDir, SyncPolicy::kWriteThroughNoTarget,
      SyncPolicy::kPlainRenameTargetFlush, SyncPolicy::kPlainRenameOnly,
  };
  for (int index = 0; index < kNumWorkloads; ++index) {
    for (SyncPolicy policy : policies) {
      const std::string dir =
          MakeDir(std::string("w") + std::to_string(index) + "_" +
                  SyncPolicyName(policy));
      std::unique_ptr<FileSystem> fs = NewWindowsFileSystem(policy);
      ASSERT_TRUE(fs != nullptr);
      ASSERT_LEVELDB_OK(Run(fs.get(), index, 2, dir))
          << WorkloadName(index) << " " << SyncPolicyName(policy);
    }
  }
}

TEST_F(FsOrderWindowsTest, SyncDirUsesADirectoryHandle) {
  const std::string dir = MakeDir("sync_dir_probe");
  std::unique_ptr<FileSystem> fs =
      NewWindowsFileSystem(SyncPolicy::kParentDir);
  ASSERT_TRUE(fs != nullptr);
  ASSERT_LEVELDB_OK(fs->SyncDir(dir));
  ASSERT_FALSE(fs->SyncDir(dir + "/does-not-exist").ok());
}

TEST_F(FsOrderWindowsTest, ProductionRenameMovesTheContent) {
  const std::string dir = MakeDir("production_rename");
  std::unique_ptr<FileSystem> fs =
      NewWindowsFileSystem(SyncPolicy::kProduction);
  ASSERT_TRUE(fs != nullptr);
  FileHandle* from = nullptr;
  ASSERT_LEVELDB_OK(fs->CreateNewFile(dir + "/from", &from));
  ASSERT_LEVELDB_OK(from->AppendRecord(0x1122334455667788ULL));
  ASSERT_LEVELDB_OK(fs->SyncFile(from));
  ASSERT_LEVELDB_OK(from->Close());
  ASSERT_LEVELDB_OK(fs->RenameFile(dir + "/from", dir + "/to"));
  std::vector<uint64_t> records;
  ASSERT_LEVELDB_OK(fs->ReadFileRecords(dir + "/to", &records));
  ASSERT_EQ(records.size(), 1u);
  ASSERT_EQ(records[0], 0x1122334455667788ULL);
  ASSERT_FALSE(fs->ReadFileRecords(dir + "/from", &records).ok());
}

TEST_F(FsOrderWindowsTest, UnicodeDirectoryPath) {
  const std::wstring wide_root = Utf8ToWide(root_);
  const std::wstring wide_dir = wide_root + L"/fs_order_unicode_中文_é";
  ASSERT_TRUE(::CreateDirectoryW(wide_dir.c_str(), nullptr) != 0);
  const std::string dir = WideToUtf8(wide_dir);
  std::unique_ptr<FileSystem> fs =
      NewWindowsFileSystem(SyncPolicy::kParentDir);
  ASSERT_TRUE(fs != nullptr);
  ASSERT_LEVELDB_OK(Run(fs.get(), 4, 2, dir));
}

// The volume-root policy is a pure experimental control.  It is only
// meaningful on a volume whose root this process can open with GENERIC_WRITE;
// when the environment refuses that (the ordinary non-elevated case), the
// test reports a skip instead of pretending to pass.
TEST_F(FsOrderWindowsTest, ExperimentalVolumeRootPolicy) {
  const std::wstring wide_root = Utf8ToWide(root_);
  wchar_t full[4096];
  const DWORD n = ::GetFullPathNameW(wide_root.c_str(),
                                     static_cast<DWORD>(sizeof(full) /
                                                        sizeof(full[0])),
                                     full, nullptr);
  ASSERT_GT(n, 0u);
  std::wstring volume(full, n);
  ASSERT_GE(volume.size(), 3u);
  volume.resize(3);
  HANDLE root = ::CreateFileW(volume.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (root == INVALID_HANDLE_VALUE) {
    GTEST_SKIP() << "volume root refuses GENERIC_WRITE; error "
                 << ::GetLastError();
  }
  ::CloseHandle(root);
  const std::string dir = MakeDir("volume_root");
  std::unique_ptr<FileSystem> fs =
      NewWindowsFileSystem(SyncPolicy::kExperimentalVolumeRoot);
  ASSERT_TRUE(fs != nullptr);
  ASSERT_LEVELDB_OK(Run(fs.get(), 0, 2, dir));
}

}  // namespace
}  // namespace fs_order
}  // namespace leveldb

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#endif  // defined(_WIN32)
