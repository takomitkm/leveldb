// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// Win32 back end for the fs-order workloads.  File content durability is
// FlushFileBuffers on the file handle; directory durability is a separate
// CreateFileW(FILE_FLAG_BACKUP_SEMANTICS) + FlushFileBuffers on the directory
// handle.  The production rename is the shipped env_windows.cc shape
// (MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH followed by a
// GENERIC_WRITE reopen and FlushFileBuffers of the target); the other
// policies keep a plain rename.

#include "util/fs_order_workload.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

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

Status WindowsError(const std::string& path, DWORD error) {
  return Status::IOError(path, "Windows error " + std::to_string(error));
}

class ScopedHandle {
 public:
  explicit ScopedHandle(HANDLE handle) : handle_(handle) {}
  ~ScopedHandle() {
    if (handle_ != INVALID_HANDLE_VALUE) ::CloseHandle(handle_);
  }
  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle& operator=(const ScopedHandle&) = delete;
  bool valid() const { return handle_ != INVALID_HANDLE_VALUE; }
  HANDLE get() const { return handle_; }

 private:
  HANDLE handle_;
};

void EncodeRecord(uint64_t value, unsigned char bytes[8]) {
  for (int i = 0; i < 8; ++i) {
    bytes[i] = static_cast<unsigned char>((value >> (8 * i)) & 0xff);
  }
}

class WindowsFileHandle : public FileHandle {
 public:
  WindowsFileHandle(HANDLE handle, std::string path)
      : handle_(handle), path_(std::move(path)) {}

  ~WindowsFileHandle() override {
    if (handle_ != INVALID_HANDLE_VALUE) ::CloseHandle(handle_);
  }

  Status AppendRecord(uint64_t value) override {
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    if (!::SetFilePointerEx(handle_, zero, nullptr, FILE_END)) {
      return WindowsError(path_, ::GetLastError());
    }
    unsigned char bytes[8];
    EncodeRecord(value, bytes);
    size_t written = 0;
    while (written < sizeof(bytes)) {
      DWORD n = 0;
      if (!::WriteFile(handle_, bytes + written,
                       static_cast<DWORD>(sizeof(bytes) - written), &n,
                       nullptr)) {
        return WindowsError(path_, ::GetLastError());
      }
      if (n == 0) return WindowsError(path_, ERROR_WRITE_FAULT);
      written += n;
    }
    return Status::OK();
  }

  Status Close() override {
    if (handle_ == INVALID_HANDLE_VALUE) return Status::OK();
    const HANDLE handle = handle_;
    handle_ = INVALID_HANDLE_VALUE;
    if (!::CloseHandle(handle)) return WindowsError(path_, ::GetLastError());
    return Status::OK();
  }

  HANDLE handle() const { return handle_; }
  const std::string& path() const { return path_; }

 private:
  HANDLE handle_;
  std::string path_;
};

class WindowsFileSystem : public FileSystem {
 public:
  explicit WindowsFileSystem(SyncPolicy policy) : policy_(policy) {}

  SyncPolicy policy() const override { return policy_; }

  Status CreateNewFile(const std::string& path, FileHandle** file) override {
    const std::wstring wide = Utf8ToWide(path);
    HANDLE handle = ::CreateFileW(
        wide.c_str(), GENERIC_READ | GENERIC_WRITE, kShareAll, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
      return WindowsError(path, ::GetLastError());
    }
    *file = new WindowsFileHandle(handle, path);
    return Status::OK();
  }

  Status OpenAppendFile(const std::string& path, FileHandle** file) override {
    const std::wstring wide = Utf8ToWide(path);
    HANDLE handle = ::CreateFileW(
        wide.c_str(), GENERIC_READ | GENERIC_WRITE, kShareAll, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
      return WindowsError(path, ::GetLastError());
    }
    *file = new WindowsFileHandle(handle, path);
    return Status::OK();
  }

  Status RemoveFile(const std::string& path) override {
    const std::wstring wide = Utf8ToWide(path);
    if (!::DeleteFileW(wide.c_str())) {
      return WindowsError(path, ::GetLastError());
    }
    return Status::OK();
  }

  Status RenameFile(const std::string& from,
                    const std::string& to) override {
    const std::wstring wfrom = Utf8ToWide(from);
    const std::wstring wto = Utf8ToWide(to);
    DWORD flags = MOVEFILE_REPLACE_EXISTING;
    if (WriteThroughRename()) flags |= MOVEFILE_WRITE_THROUGH;
    if (!::MoveFileExW(wfrom.c_str(), wto.c_str(), flags)) {
      return WindowsError(from, ::GetLastError());
    }
    if (!TargetFlushAfterRename()) return Status::OK();
    // Shipped env_windows.cc: reopen the renamed target and flush it.
    ScopedHandle target(::CreateFileW(
        wto.c_str(), GENERIC_WRITE, kShareAll, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!target.valid()) return WindowsError(to, ::GetLastError());
    if (!::FlushFileBuffers(target.get())) {
      return WindowsError(to, ::GetLastError());
    }
    return Status::OK();
  }

  Status SyncFile(FileHandle* file) override {
    if (policy_ == SyncPolicy::kNoSync) return Status::OK();
    WindowsFileHandle* handle = static_cast<WindowsFileHandle*>(file);
    if (!::FlushFileBuffers(handle->handle())) {
      return WindowsError(handle->path(), ::GetLastError());
    }
    return Status::OK();
  }

  Status SyncDir(const std::string& path) override {
    if (!DirectorySyncEnabled()) return Status::OK();
    Status status = FlushDirectory(path);
    if (status.ok() && policy_ == SyncPolicy::kExperimentalVolumeRoot) {
      status = FlushDirectory(VolumeRootOf(path));
    }
    return status;
  }

  Status ListDir(const std::string& path,
                 std::vector<std::string>* names) override {
    const std::wstring pattern = Utf8ToWide(path + "/*");
    WIN32_FIND_DATAW data;
    HANDLE find = ::FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
      return WindowsError(path, ::GetLastError());
    }
    for (;;) {
      const std::wstring name = data.cFileName;
      if (name != L"." && name != L"..") {
        names->push_back(WideToUtf8(name));
      }
      if (!::FindNextFileW(find, &data)) break;
    }
    ::FindClose(find);
    return Status::OK();
  }

  Status ReadFileRecords(const std::string& path,
                         std::vector<uint64_t>* records) override {
    const std::wstring wide = Utf8ToWide(path);
    ScopedHandle handle(::CreateFileW(wide.c_str(), GENERIC_READ, kShareAll,
                                      nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle.valid()) return WindowsError(path, ::GetLastError());
    LARGE_INTEGER size;
    if (!::GetFileSizeEx(handle.get(), &size)) {
      return WindowsError(path, ::GetLastError());
    }
    std::string data;
    data.reserve(static_cast<size_t>(size.QuadPart));
    char buffer[8192];
    for (;;) {
      DWORD n = 0;
      if (!::ReadFile(handle.get(), buffer, sizeof(buffer), &n, nullptr)) {
        return WindowsError(path, ::GetLastError());
      }
      if (n == 0) break;
      data.append(buffer, n);
      if (data.size() >= static_cast<size_t>(size.QuadPart)) break;
    }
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
  static constexpr DWORD kShareAll =
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

  // E39 dimension predicates - each policy name maps to an explicit choice
  // for every dimension instead of a single opaque "production" label.
  bool WriteThroughRename() const {
    switch (policy_) {
      case SyncPolicy::kProduction:
      case SyncPolicy::kProductionWithDir:
      case SyncPolicy::kWriteThroughNoTarget:
        return true;
      default:
        return false;
    }
  }

  bool TargetFlushAfterRename() const {
    switch (policy_) {
      case SyncPolicy::kProduction:
      case SyncPolicy::kProductionWithDir:
      case SyncPolicy::kPlainRenameTargetFlush:
        return true;
      default:
        return false;
    }
  }

  bool DirectorySyncEnabled() const {
    return policy_ == SyncPolicy::kParentDir ||
           policy_ == SyncPolicy::kProductionWithDir ||
           policy_ == SyncPolicy::kExperimentalVolumeRoot;
  }

  static Status FlushDirectory(const std::string& path) {
    ScopedHandle dir(::CreateFileW(
        Utf8ToWide(path).c_str(), GENERIC_WRITE, kShareAll, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!dir.valid()) return WindowsError(path, ::GetLastError());
    if (!::FlushFileBuffers(dir.get())) {
      return WindowsError(path, ::GetLastError());
    }
    return Status::OK();
  }

  static std::string VolumeRootOf(const std::string& path) {
    std::wstring wide = Utf8ToWide(path);
    wchar_t full[MAX_PATH * 4];
    const DWORD n = ::GetFullPathNameW(wide.c_str(),
                                       static_cast<DWORD>(sizeof(full) /
                                                          sizeof(full[0])),
                                       full, nullptr);
    if (n == 0 || n >= sizeof(full) / sizeof(full[0])) return path;
    std::wstring root(full, n);
    if (root.size() >= 3 && root[1] == L':') {
      root.resize(3);
      return WideToUtf8(root);
    }
    return WideToUtf8(root);
  }

  SyncPolicy policy_;
};

}  // namespace

std::unique_ptr<FileSystem> NewWindowsFileSystem(SyncPolicy policy) {
  return std::unique_ptr<FileSystem>(new WindowsFileSystem(policy));
}

}  // namespace fs_order
}  // namespace leveldb

#endif  // defined(_WIN32)
