// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// LevelDB-Env back end for the fs-order workloads.  This is the production
// path: every create/write/sync/rename/delete goes through leveldb::Env and
// therefore through the shipped platform Env implementation.
//
// LevelDB's Env has no positional write and no directory-sync primitive, so
// the workload's 8-byte values are appended as records (the same write model
// LevelDB's log uses) and Env's RenameFile implementation defines the rename
// durability semantics.  These limitations are reported by the factory for
// policies that cannot be expressed.

#include "util/fs_order_workload.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "leveldb/env.h"
#include "leveldb/slice.h"

namespace leveldb {
namespace fs_order {
namespace {

void EncodeRecord(uint64_t value, char bytes[8]) {
  for (int i = 0; i < 8; ++i) {
    bytes[i] = static_cast<char>((value >> (8 * i)) & 0xff);
  }
}

class EnvFileHandle : public FileHandle {
 public:
  EnvFileHandle(WritableFile* file, std::string path)
      : file_(file), path_(std::move(path)) {}

  ~EnvFileHandle() override { delete file_; }

  Status AppendRecord(uint64_t value) override {
    char bytes[8];
    EncodeRecord(value, bytes);
    return file_->Append(Slice(bytes, sizeof(bytes)));
  }

  Status Close() override {
    if (file_ == nullptr) return Status::OK();
    Status status = file_->Close();
    delete file_;
    file_ = nullptr;
    return status;
  }

  Status Sync() { return file_ == nullptr ? Status::OK() : file_->Sync(); }

 private:
  WritableFile* file_;
  std::string path_;
};

class EnvFileSystem : public FileSystem {
 public:
  EnvFileSystem(Env* env, SyncPolicy policy) : env_(env), policy_(policy) {}

  SyncPolicy policy() const override { return policy_; }

  Status CreateNewFile(const std::string& path, FileHandle** file) override {
    if (env_->FileExists(path)) {
      return Status::IOError(path, "file already exists");
    }
    WritableFile* writable = nullptr;
    Status status = env_->NewWritableFile(path, &writable);
    if (!status.ok()) return status;
    *file = new EnvFileHandle(writable, path);
    return Status::OK();
  }

  Status OpenAppendFile(const std::string& path, FileHandle** file) override {
    if (!env_->FileExists(path)) {
      return Status::IOError(path, "file does not exist");
    }
    WritableFile* writable = nullptr;
    Status status = env_->NewAppendableFile(path, &writable);
    if (!status.ok()) return status;
    *file = new EnvFileHandle(writable, path);
    return Status::OK();
  }

  Status RemoveFile(const std::string& path) override {
    return env_->RemoveFile(path);
  }

  Status RenameFile(const std::string& from,
                    const std::string& to) override {
    return env_->RenameFile(from, to);
  }

  Status SyncFile(FileHandle* file) override {
    if (policy_ == SyncPolicy::kNoSync) return Status::OK();
    return static_cast<EnvFileHandle*>(file)->Sync();
  }

  Status SyncDir(const std::string& path) override {
    // Env exposes no directory sync.  For every policy this factory accepts,
    // "no directory flush" is the truthful production behaviour, so this is a
    // no-op rather than a silently-substituted file sync.
    (void)path;
    return Status::OK();
  }

  Status ListDir(const std::string& path,
                 std::vector<std::string>* names) override {
    std::vector<std::string> children;
    Status status = env_->GetChildren(path, &children);
    if (!status.ok()) return status;
    for (const std::string& name : children) {
      if (name == "." || name == "..") continue;
      names->push_back(name);
    }
    return Status::OK();
  }

  Status ReadFileRecords(const std::string& path,
                         std::vector<uint64_t>* records) override {
    SequentialFile* file = nullptr;
    Status status = env_->NewSequentialFile(path, &file);
    if (!status.ok()) return status;
    std::string data;
    std::string scratch;
    for (;;) {
      Slice result;
      scratch.resize(8192);
      status = file->Read(scratch.size(), &result, &scratch[0]);
      if (!status.ok()) break;
      if (result.empty()) break;
      data.append(result.data(), result.size());
      if (result.size() < scratch.size()) break;
    }
    delete file;
    if (!status.ok()) return status;
    const size_t complete = data.size() - (data.size() % 8);
    for (size_t offset = 0; offset < complete; offset += 8) {
      uint64_t value = 0;
      for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(
                     static_cast<unsigned char>(data[offset + i]))
                 << (8 * i);
      }
      records->push_back(value);
    }
    return Status::OK();
  }

 private:
  Env* env_;
  SyncPolicy policy_;
};

}  // namespace

std::unique_ptr<FileSystem> NewEnvFileSystem(Env* env, SyncPolicy policy) {
  switch (policy) {
    case SyncPolicy::kNoSync:
    case SyncPolicy::kFileOnly:
    case SyncPolicy::kProduction:
      break;
    default:
      // kParentDir / kProductionWithDir request a directory flush that Env
      // cannot express; kExperimentalVolumeRoot is a raw-Win32 control.
      return nullptr;
  }
  return std::unique_ptr<FileSystem>(new EnvFileSystem(env, policy));
}

}  // namespace fs_order
}  // namespace leveldb
