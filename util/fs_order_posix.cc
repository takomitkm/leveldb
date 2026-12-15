// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// POSIX back end for the fs-order workloads.  Files and directories are
// distinct descriptors here: SyncFile() uses fsync/fdatasync on the file
// descriptor, SyncDir() opens the directory itself and syncs that descriptor
// (it never pretends a file sync is a directory sync).

#include "util/fs_order_workload.h"

#if !defined(_WIN32)

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include "port/port.h"  // for HAVE_FDATASYNC / HAVE_FULLFSYNC from port_config.h

namespace leveldb {
namespace fs_order {
namespace {

constexpr int kOpenBaseFlags =
#ifdef O_CLOEXEC
    O_CLOEXEC;
#else
    0;
#endif

Status PosixError(const std::string& path, int err) {
  return Status::IOError(path, std::strerror(err));
}

Status SyncFd(int fd, const std::string& path, PosixSyncMode mode) {
#if HAVE_FULLFSYNC
  // Match env_posix.cc: on macOS fsync() alone does not survive a power
  // failure; fcntl(F_FULLFSYNC) does, with a fallback when unsupported.
  if (::fcntl(fd, F_FULLFSYNC) == 0) return Status::OK();
#endif  // HAVE_FULLFSYNC
#if HAVE_FDATASYNC
  // fdatasync() must only be referenced where it exists (a C++ ternary
  // requires both operands to compile, even the untaken one, and macOS has no
  // fdatasync).  env_posix.cc guards it the same way.
  const int result =
      (mode == PosixSyncMode::kFdatasync) ? ::fdatasync(fd) : ::fsync(fd);
#else
  // No fdatasync() on this platform: kFdatasync degrades to fsync() (the same
  // fallback env_posix.cc uses), never a compile error.
  (void)mode;
  const int result = ::fsync(fd);
#endif  // HAVE_FDATASYNC
  if (result != 0) return PosixError(path, errno);
  return Status::OK();
}

void EncodeRecord(uint64_t value, unsigned char bytes[8]) {
  for (int i = 0; i < 8; ++i) {
    bytes[i] = static_cast<unsigned char>((value >> (8 * i)) & 0xff);
  }
}

class PosixFileHandle : public FileHandle {
 public:
  PosixFileHandle(int fd, std::string path)
      : fd_(fd), path_(std::move(path)) {}

  ~PosixFileHandle() override {
    if (fd_ >= 0) ::close(fd_);
  }

  Status AppendRecord(uint64_t value) override {
    unsigned char bytes[8];
    EncodeRecord(value, bytes);
    size_t written = 0;
    while (written < sizeof(bytes)) {
      const ssize_t n = ::write(fd_, bytes + written, sizeof(bytes) - written);
      if (n < 0) {
        if (errno == EINTR) continue;
        return PosixError(path_, errno);
      }
      if (n == 0) return PosixError(path_, EIO);
      written += static_cast<size_t>(n);
    }
    return Status::OK();
  }

  Status Close() override {
    if (fd_ < 0) return Status::OK();
    const int result = ::close(fd_);
    fd_ = -1;
    if (result != 0) return PosixError(path_, errno);
    return Status::OK();
  }

  int fd() const { return fd_; }
  const std::string& path() const { return path_; }

 private:
  int fd_;
  std::string path_;
};

class PosixFileSystem : public FileSystem {
 public:
  PosixFileSystem(SyncPolicy policy, PosixSyncMode sync_mode)
      : policy_(policy), sync_mode_(sync_mode) {}

  SyncPolicy policy() const override { return policy_; }

  Status CreateNewFile(const std::string& path, FileHandle** file) override {
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | kOpenBaseFlags,
                          S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP);
    if (fd < 0) return PosixError(path, errno);
    *file = new PosixFileHandle(fd, path);
    return Status::OK();
  }

  Status OpenAppendFile(const std::string& path, FileHandle** file) override {
    const int fd = ::open(path.c_str(), O_RDWR | O_APPEND | kOpenBaseFlags);
    if (fd < 0) return PosixError(path, errno);
    *file = new PosixFileHandle(fd, path);
    return Status::OK();
  }

  Status RemoveFile(const std::string& path) override {
    if (::unlink(path.c_str()) != 0) return PosixError(path, errno);
    return Status::OK();
  }

  Status RenameFile(const std::string& from,
                    const std::string& to) override {
    // POSIX production RenameFile is a plain rename: it does not sync the
    // parent directory.  kProduction therefore keeps the plain rename.
    if (::rename(from.c_str(), to.c_str()) != 0) {
      return PosixError(from, errno);
    }
    return Status::OK();
  }

  Status SyncFile(FileHandle* file) override {
    if (policy_ == SyncPolicy::kNoSync) return Status::OK();
    PosixFileHandle* handle = static_cast<PosixFileHandle*>(file);
    return SyncFd(handle->fd(), handle->path(), sync_mode_);
  }

  Status SyncDir(const std::string& path) override {
    if (!DirectorySyncEnabled()) return Status::OK();
    const int fd = ::open(path.c_str(), O_RDONLY | kOpenBaseFlags);
    if (fd < 0) return PosixError(path, errno);
    const Status status = SyncFd(fd, path, sync_mode_);
    const int close_result = ::close(fd);
    if (status.ok() && close_result != 0) return PosixError(path, errno);
    return status;
  }

  Status ListDir(const std::string& path,
                 std::vector<std::string>* names) override {
    DIR* dir = ::opendir(path.c_str());
    if (dir == nullptr) return PosixError(path, errno);
    errno = 0;
    while (struct dirent* entry = ::readdir(dir)) {
      const std::string name = entry->d_name;
      if (name == "." || name == "..") continue;
      names->push_back(name);
    }
    const int read_err = errno;
    ::closedir(dir);
    if (read_err != 0) return PosixError(path, read_err);
    return Status::OK();
  }

  Status ReadFileRecords(const std::string& path,
                         std::vector<uint64_t>* records) override {
    const int fd = ::open(path.c_str(), O_RDONLY | kOpenBaseFlags);
    if (fd < 0) return PosixError(path, errno);
    struct stat st;
    if (::fstat(fd, &st) != 0) {
      const int err = errno;
      ::close(fd);
      return PosixError(path, err);
    }
    if (!S_ISREG(st.st_mode)) {
      ::close(fd);
      return Status::IOError(path, "not a regular file");
    }
    std::string data;
    char buffer[8192];
    for (;;) {
      const ssize_t n = ::read(fd, buffer, sizeof(buffer));
      if (n < 0) {
        if (errno == EINTR) continue;
        const int err = errno;
        ::close(fd);
        return PosixError(path, err);
      }
      if (n == 0) break;
      data.append(buffer, static_cast<size_t>(n));
    }
    ::close(fd);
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
  bool DirectorySyncEnabled() const {
    return policy_ == SyncPolicy::kParentDir ||
           policy_ == SyncPolicy::kProductionWithDir;
  }

  SyncPolicy policy_;
  PosixSyncMode sync_mode_;
};

}  // namespace

std::unique_ptr<FileSystem> NewPosixFileSystem(SyncPolicy policy,
                                               PosixSyncMode sync_mode) {
  // These are Win32-only controls (they name MOVEFILE_WRITE_THROUGH / target
  // reopen steps that have no POSIX equivalent).  Refuse them rather than
  // silently degrading to a policy that means something else.
  if (policy == SyncPolicy::kExperimentalVolumeRoot ||
      policy == SyncPolicy::kWriteThroughNoTarget ||
      policy == SyncPolicy::kPlainRenameTargetFlush ||
      policy == SyncPolicy::kPlainRenameOnly) {
    return nullptr;
  }
  return std::unique_ptr<FileSystem>(new PosixFileSystem(policy, sync_mode));
}

}  // namespace fs_order
}  // namespace leveldb

#endif  // !defined(_WIN32)
