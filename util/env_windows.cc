// Copyright (c) 2018 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

// Prevent Windows headers from defining min/max macros and instead
// use STL.
#ifndef NOMINMAX
#define NOMINMAX
#endif  // ifndef NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <vector>

#include "leveldb/env.h"
#include "leveldb/slice.h"
#include "port/port.h"
#include "port/thread_annotations.h"
#include "util/env_windows_test_helper.h"
#include "util/logging.h"
#include "util/mutexlock.h"
#include "util/windows_logger.h"

namespace leveldb {

namespace {

UINT PathCodePage() {
#if LEVELDB_WINDOWS_UTF8_PATHS
  return CP_UTF8;
#else
  // Match the code page used by the original narrow Win32 file APIs.
  return ::AreFileApisANSI() ? CP_ACP : CP_OEMCP;
#endif
}

std::wstring WideCharPathFromNarrow(const std::string& source) {
  if (source.empty()) {
    // This check is important since MultiByteToWideChar uses return value
    // 0 to indicate an error condition.
    return std::wstring();
  }
  const int source_len = static_cast<int>(source.size());

  const int kWCharBufSize = 1024;
  if (source_len < kWCharBufSize) {
    wchar_t wchar_buf[kWCharBufSize];

    // When using CP_UTF8, dwFlags can be set to 0 or MB_ERR_INVALID_CHARS.
    // Setting it to 0 means that invalid characters in the source string will
    // be replaced by the encoded version of U+FFDD. We prefer that here instead
    // of having the possibility of ERROR_INVALID_FLAGS being returned.
    const int out_size = MultiByteToWideChar(
        /*CodePage=*/PathCodePage(), /*dwFlags=*/0,
        /*lpMultiByteStr=*/source.c_str(), /*cbMultiByte=*/source_len,
        /*lpWideCharStr*/wchar_buf, /*cchWideChar=*/kWCharBufSize);
    if (out_size) {
      const std::wstring out(wchar_buf, static_cast<size_t>(out_size));
      return out;
    }
    assert(GetLastError() == ERROR_INSUFFICIENT_BUFFER);
  }

  // If the first attempt with a fixed-size stack buffer fails, we make one
  // call to calculate the necessary buffer size, heap-allocate it and then
  // call MultiByteToWideChar again passing that buffer.
  const int out_size = MultiByteToWideChar(
      /*CodePage=*/PathCodePage(), /*dwFlags=*/0,
      /*lpMultiByteStr=*/source.c_str(), /*cbMultiByte=*/source_len,
      /*lpWideCharStr=*/nullptr, /*cchWideChar=*/0);
  assert(out_size > 0);

  const std::wstring out(static_cast<size_t>(out_size), '\0');
  const int final_out_size = MultiByteToWideChar(
      /*CodePage=*/PathCodePage(), /*dwFlags=*/0,
      /*lpMultiByteStr=*/source.c_str(), /*cbMultiByte=*/source_len,
      /*lpWideCharStr=*/const_cast<wchar_t*>(out.data()),
      /*cchWideChar=*/out_size);
  (void)final_out_size;
  assert(out_size == final_out_size);
  return out;
}

std::string WideCharPathToNarrow(const std::wstring& source) {
  if (source.empty()) {
    // This check is important since WideCharToMultiByte uses return value
    // 0 to indicate an error condition.
    return "";
  }
  const int source_len = (int)source.size();

  // When using CP_UTF8, dwFlags can only be set to 0 or WC_ERR_INVALID_CHARS.
  const int out_size = WideCharToMultiByte(
      /*CodePage=*/PathCodePage(), /*dwFlags=*/0,
      /*lpWideCharStr=*/source.c_str(), /*cchWideChar=*/source_len,
      /*lpMultiByteStr=*/0, /*cbMultiByte=*/0,
      /*lpDefaultChar=*/nullptr, /*lpUsedDefaultChar=*/nullptr);

  std::string out(static_cast<size_t>(out_size), '\0');
  const int final_out_size = WideCharToMultiByte(
      /*CodePage=*/PathCodePage(), /*dwFlags=*/0,
      /*lpWideCharStr=*/source.c_str(), /*cchWideChar=*/source_len,
      /*lpMultiByteStr=*/const_cast<char *>(out.data()), /*cbMultiByte=*/out_size,
      /*lpDefaultChar=*/nullptr, /*lpUsedDefaultChar=*/nullptr);

  (void)final_out_size;
  assert(out_size == final_out_size);
  return out;
}

constexpr const size_t kWritableFileBufferSize = 65536;

// Up to 1000 mmaps for 64-bit binaries; none for 32-bit.
constexpr int kDefaultMmapLimit = (sizeof(void*) >= 8) ? 1000 : 0;

// Can be set by by EnvWindowsTestHelper::SetReadOnlyMMapLimit().
int g_mmap_limit = kDefaultMmapLimit;

std::string GetWindowsErrorMessage(DWORD error_code) {
  std::string message;
  char* error_text = nullptr;
  // Use MBCS version of FormatMessage to match return value.
  size_t error_text_size = ::FormatMessageA(
      FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, error_code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<char*>(&error_text), 0, nullptr);
  if (!error_text) {
    return message;
  }
  message.assign(error_text, error_text_size);
  ::LocalFree(error_text);
  return message;
}

Status WindowsError(const std::string& context, DWORD error_code) {
  if (error_code == ERROR_FILE_NOT_FOUND || error_code == ERROR_PATH_NOT_FOUND)
    return Status::NotFound(context, GetWindowsErrorMessage(error_code));
  return Status::IOError(context, GetWindowsErrorMessage(error_code));
}

class ScopedHandle {
 public:
  ScopedHandle(HANDLE handle) : handle_(handle) {}
  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle(ScopedHandle&& other) noexcept : handle_(other.Release()) {}
  ~ScopedHandle() { Close(); }

  ScopedHandle& operator=(const ScopedHandle&) = delete;

  ScopedHandle& operator=(ScopedHandle&& rhs) noexcept {
    if (this != &rhs) handle_ = rhs.Release();
    return *this;
  }

  bool Close() {
    if (!is_valid()) {
      return true;
    }
    HANDLE h = handle_;
    handle_ = INVALID_HANDLE_VALUE;
    return ::CloseHandle(h);
  }

  bool is_valid() const {
    return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
  }

  HANDLE get() const { return handle_; }

  HANDLE Release() {
    HANDLE h = handle_;
    handle_ = INVALID_HANDLE_VALUE;
    return h;
  }

 private:
  HANDLE handle_;
};

// Helper class to limit resource usage to avoid exhaustion.
// Currently used to limit read-only file descriptors and mmap file usage
// so that we do not run out of file descriptors or virtual memory, or run into
// kernel performance problems for very large databases.
class Limiter {
 public:
  // Limit maximum number of resources to |max_acquires|.
  Limiter(int max_acquires)
      :
#if !defined(NDEBUG)
        max_acquires_(max_acquires),
#endif  // !defined(NDEBUG)
        acquires_allowed_(max_acquires) {
    assert(max_acquires >= 0);
  }

  Limiter(const Limiter&) = delete;
  Limiter operator=(const Limiter&) = delete;

  // If another resource is available, acquire it and return true.
  // Else return false.
  bool Acquire() {
    int old_acquires_allowed =
        acquires_allowed_.fetch_sub(1, std::memory_order_relaxed);

    if (old_acquires_allowed > 0) return true;

    acquires_allowed_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }

  // Release a resource acquired by a previous call to Acquire() that returned
  // true.
  void Release() {
    int old_acquires_allowed =
        acquires_allowed_.fetch_add(1, std::memory_order_relaxed);

    // Silence compiler warnings about unused arguments when NDEBUG is defined.
    (void)old_acquires_allowed;
    // If the check below fails, Release() was called more times than acquire.
    assert(old_acquires_allowed < max_acquires_);
  }

 private:
#if !defined(NDEBUG)
  // Catches an excessive number of Release() calls.
  const int max_acquires_;
#endif  // !defined(NDEBUG)

  // The number of available resources.
  //
  // This is a counter and is not tied to the invariants of any other class, so
  // it can be operated on safely using std::memory_order_relaxed.
  std::atomic<int> acquires_allowed_;
};

class WindowsSequentialFile : public SequentialFile {
 public:
  WindowsSequentialFile(std::string filename, ScopedHandle handle)
      : handle_(std::move(handle)), filename_(std::move(filename)) {}
  ~WindowsSequentialFile() override {}

  Status Read(size_t n, Slice* result, char* scratch) override {
    size_t nread = 0;
    while (nread < n) {
      DWORD bytes_read = 0;
      const size_t bytes_left = n - nread;
      // DWORD is 32-bit, but size_t could technically be larger. However
      // leveldb files are limited to leveldb::Options::max_file_size which is
      // clamped to 1<<30 or 1 GiB.
      assert(bytes_left <= std::numeric_limits<DWORD>::max());
      if (!::ReadFile(handle_.get(), scratch + nread,
                      static_cast<DWORD>(bytes_left), &bytes_read, nullptr)) {
        return WindowsError(filename_, ::GetLastError());
      }
      if (bytes_read == 0) {
        break;  // EOF
      }
      nread += bytes_read;
    }

    *result = Slice(scratch, nread);
    return Status::OK();
  }

  Status Skip(uint64_t n) override {
    LARGE_INTEGER distance;
    distance.QuadPart = n;
    if (!::SetFilePointerEx(handle_.get(), distance, nullptr, FILE_CURRENT)) {
      return WindowsError(filename_, ::GetLastError());
    }
    return Status::OK();
  }

 private:
  const ScopedHandle handle_;
  const std::string filename_;
};

class WindowsRandomAccessFile : public RandomAccessFile {
 public:
  WindowsRandomAccessFile(std::string filename, ScopedHandle handle)
      : handle_(std::move(handle)), filename_(std::move(filename)) {}

  ~WindowsRandomAccessFile() override = default;

  Status Read(uint64_t offset, size_t n, Slice* result,
              char* scratch) const override {
    // ReadFile takes a DWORD length, so a single call cannot ask for 4 GiB
    // or more: the request would truncate (2^32 becomes zero) and report an
    // empty read for data that is actually there.  Serve large requests in
    // chunks, accumulating a short read when the file ends early - exactly
    // the short-read semantics the single-call version had.
    static const DWORD kMaxChunkSize = std::numeric_limits<DWORD>::max();
    size_t total_read = 0;
    while (total_read < n) {
      const uint64_t chunk_offset = offset + total_read;
      const size_t remaining = n - total_read;
      const DWORD chunk_size = static_cast<DWORD>(
          remaining < kMaxChunkSize ? remaining : kMaxChunkSize);
      DWORD bytes_read = 0;
      OVERLAPPED overlapped = {0};
      overlapped.OffsetHigh = static_cast<DWORD>(chunk_offset >> 32);
      overlapped.Offset = static_cast<DWORD>(chunk_offset);
      if (!::ReadFile(handle_.get(), scratch + total_read, chunk_size,
                      &bytes_read, &overlapped)) {
        const DWORD error_code = ::GetLastError();
        if (error_code != ERROR_HANDLE_EOF) {
          *result = Slice(scratch, 0);
          return Status::IOError(filename_,
                                 GetWindowsErrorMessage(error_code));
        }
        break;  // EOF: report the bytes accumulated so far.
      }
      if (bytes_read == 0) {
        break;  // Nothing more to give.
      }
      total_read += bytes_read;
      if (bytes_read < chunk_size) {
        break;  // Short read: report it, as the single-call version did.
      }
    }

    *result = Slice(scratch, total_read);
    return Status::OK();
  }

 private:
  const ScopedHandle handle_;
  const std::string filename_;
};

class WindowsMmapReadableFile : public RandomAccessFile {
 public:
  // base[0,length-1] contains the mmapped contents of the file.
  WindowsMmapReadableFile(std::string filename, char* mmap_base, size_t length,
                          Limiter* mmap_limiter)
      : mmap_base_(mmap_base),
        length_(length),
        mmap_limiter_(mmap_limiter),
        filename_(std::move(filename)) {}

  ~WindowsMmapReadableFile() override {
    ::UnmapViewOfFile(mmap_base_);
    mmap_limiter_->Release();
  }

  Status Read(uint64_t offset, size_t n, Slice* result,
              char* scratch) const override {
    if (offset + n > length_) {
      *result = Slice();
      return WindowsError(filename_, ERROR_INVALID_PARAMETER);
    }

    *result = Slice(mmap_base_ + offset, n);
    return Status::OK();
  }

 private:
  char* const mmap_base_;
  const size_t length_;
  Limiter* const mmap_limiter_;
  const std::string filename_;
};

// Returns true only when the process explicitly opts into the documented
// degrade mode for the manifest directory sync by setting
// LEVELDB_WINDOWS_ALLOW_NO_DIR_SYNC=1. The value is read from the process
// environment on every call (not cached), so embedding processes and tests can
// toggle it without rebuilding or restarting. Only the exact value "1" enables
// the mode; anything else (including unset) keeps the fail-closed default.
bool ManifestDirSyncDegradeEnabled() {
  wchar_t value[2];
  const DWORD length =
      ::GetEnvironmentVariableW(L"LEVELDB_WINDOWS_ALLOW_NO_DIR_SYNC", value, 2);
  return length == 1 && value[0] == L'1';
}

class WindowsWritableFile : public WritableFile {
 public:
  WindowsWritableFile(std::string filename, ScopedHandle handle)
      : pos_(0),
        handle_(std::move(handle)),
        is_manifest_(IsManifest(filename)),
        filename_(std::move(filename)),
        dirname_(Dirname(filename_)) {}

  ~WindowsWritableFile() override = default;

  Status Append(const Slice& data) override {
    size_t write_size = data.size();
    const char* write_data = data.data();

    // Fit as much as possible into buffer.
    size_t copy_size = std::min(write_size, kWritableFileBufferSize - pos_);
    std::memcpy(buf_ + pos_, write_data, copy_size);
    write_data += copy_size;
    write_size -= copy_size;
    pos_ += copy_size;
    if (write_size == 0) {
      return Status::OK();
    }

    // Can't fit in buffer, so need to do at least one write.
    Status status = FlushBuffer();
    if (!status.ok()) {
      return status;
    }

    // Small writes go to buffer, large writes are written directly.
    if (write_size < kWritableFileBufferSize) {
      std::memcpy(buf_, write_data, write_size);
      pos_ = write_size;
      return Status::OK();
    }
    return WriteUnbuffered(write_data, write_size);
  }

  Status Close() override {
    Status status = FlushBuffer();
    if (!handle_.Close() && status.ok()) {
      status = WindowsError(filename_, ::GetLastError());
    }
    return status;
  }

  Status Flush() override { return FlushBuffer(); }

  Status Sync() override {
    // Mirror env_posix.cc: before the manifest itself is flushed, its
    // directory entry must be durable, so that new files referred to by the
    // manifest are already in the filesystem when the manifest lands.
    // (env_windows.cc used to claim no parent-directory sync was needed; a
    // power failure could in fact leave a created manifest's entry unflushed
    // even though its data reached the disk.)
    Status status = SyncDirIfManifest();
    if (!status.ok()) {
      return status;
    }

    status = FlushBuffer();
    if (!status.ok()) {
      return status;
    }

    if (!::FlushFileBuffers(handle_.get())) {
      return Status::IOError(filename_,
                             GetWindowsErrorMessage(::GetLastError()));
    }
    return Status::OK();
  }

 private:
  // The Windows equivalent of POSIX fsync() on a directory: FlushFileBuffers()
  // on a directory handle. The handle needs GENERIC_WRITE (a read-only
  // directory handle fails with ERROR_ACCESS_DENIED) and
  // FILE_FLAG_BACKUP_SEMANTICS (required to open a directory at all); no
  // administrator privilege is involved. Verified empirically on NTFS.
  //
  // Failure policy (checklist item BC-19): a directory whose ACL denies the
  // access this open requires (some restricted directories still allow every
  // child-file operation a database performs) fails the sync and, with it, the
  // whole Sync(). A process may opt into a documented degrade mode with
  // LEVELDB_WINDOWS_ALLOW_NO_DIR_SYNC=1: when the directory open fails with
  // ERROR_ACCESS_DENIED only, the directory-entry flush is skipped and the
  // manifest data flush below still runs. The degrade reduces durability
  // (the directory entry is no longer guaranteed to persist) and applies to
  // nothing else; every other error code still fails closed.
  Status SyncDirIfManifest() {
    Status status;
    if (!is_manifest_) {
      return status;
    }

    ScopedHandle dir(::CreateFileW(
        WideCharPathFromNarrow(dirname_).c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!dir.is_valid()) {
      const DWORD error = ::GetLastError();
      if (error == ERROR_ACCESS_DENIED && ManifestDirSyncDegradeEnabled()) {
        return status;
      }
      return WindowsError(dirname_, error);
    }
    if (!::FlushFileBuffers(dir.get())) {
      return WindowsError(dirname_, ::GetLastError());
    }

    // Volume-root flush: triggers the metadata writeback that the
    // parent-directory flush alone does not.  E17/E21 measured (QEMU + real
    // Windows kernel, four 100-rep runs) that a parent-directory
    // FlushFileBuffers issues a disk FlushBuffers IRP per call but NTFS does
    // not write the new file's MFT record or directory index in response -
    // the namespace entry is not made durable.  A volume-root flush issues
    // the same flush IRP AND causes the metadata writeback.  Without it, the
    // directory entry may be lost after a power failure.
    std::wstring root = VolumeRootOf(WideCharPathFromNarrow(dirname_));
    if (root.empty()) {
      // Cannot determine the volume root (e.g. unsupported path); skip
      // rather than fail - the parent-directory flush above still ran.
      return status;
    }
    ScopedHandle vol(::CreateFileW(
        root.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!vol.is_valid()) {
      return WindowsError(dirname_, ::GetLastError());
    }
    if (!::FlushFileBuffers(vol.get())) {
      return WindowsError(dirname_, ::GetLastError());
    }
    return status;
  }

  // Extracts the drive-letter prefix from a wide path, e.g. "D:\" from
  // "D:\db\MANIFEST-001".  Does not use GetVolumePathNameW because its
  // MinGW and MSVC declarations differ in the number of parameters, which
  // breaks cross-platform compilation.  UNC paths (\\server\share\) and
  // mounted folders are not handled: the function returns an empty string
  // and the caller skips the volume-root flush (graceful degradation; the
  // parent-directory flush above still ran).
  static std::wstring VolumeRootOf(const std::wstring& wide_path) {
    size_t colon = wide_path.find(L':');
    if (colon > 0 && colon != std::wstring::npos &&
        colon + 1 < wide_path.size() &&
        wide_path[colon + 1] == L'\\') {
      return wide_path.substr(0, colon + 2);
    }
    return L"";
  }

  static std::string Dirname(const std::string& filename) {
    std::string::size_type separator_pos = filename.find_last_of("/\\");
    if (separator_pos == std::string::npos) {
      return std::string(".");
    }
    return filename.substr(0, separator_pos);
  }

  static std::string Basename(const std::string& filename) {
    std::string::size_type separator_pos = filename.find_last_of("/\\");
    if (separator_pos == std::string::npos) {
      return filename;
    }
    return filename.substr(separator_pos + 1);
  }

  static bool IsManifest(const std::string& filename) {
    // std::string::starts_with() is C++20; this tree builds as C++17.
    return Basename(filename).rfind("MANIFEST", 0) == 0;
  }

  Status FlushBuffer() {
    Status status = WriteUnbuffered(buf_, pos_);
    pos_ = 0;
    return status;
  }

  Status WriteUnbuffered(const char* data, size_t size) {
    DWORD bytes_written;
    if (!::WriteFile(handle_.get(), data, static_cast<DWORD>(size),
                     &bytes_written, nullptr)) {
      return Status::IOError(filename_,
                             GetWindowsErrorMessage(::GetLastError()));
    }
    return Status::OK();
  }

  // buf_[0, pos_-1] contains data to be written to handle_.
  char buf_[kWritableFileBufferSize];
  size_t pos_;

  ScopedHandle handle_;
  bool is_manifest_;
  const std::string filename_;
  const std::string dirname_;
};

// Lock or unlock the entire file as specified by |lock|. Returns true
// when successful, false upon failure. Caller should call ::GetLastError()
// to determine cause of failure
bool LockOrUnlock(HANDLE handle, bool lock) {
  if (lock) {
    return ::LockFile(handle,
                      /*dwFileOffsetLow=*/0, /*dwFileOffsetHigh=*/0,
                      /*nNumberOfBytesToLockLow=*/MAXDWORD,
                      /*nNumberOfBytesToLockHigh=*/MAXDWORD);
  } else {
    return ::UnlockFile(handle,
                        /*dwFileOffsetLow=*/0, /*dwFileOffsetHigh=*/0,
                        /*nNumberOfBytesToLockLow=*/MAXDWORD,
                        /*nNumberOfBytesToLockHigh=*/MAXDWORD);
  }
}

class WindowsFileLock : public FileLock {
 public:
  WindowsFileLock(ScopedHandle handle, std::string filename)
      : handle_(std::move(handle)), filename_(std::move(filename)) {}

  const ScopedHandle& handle() const { return handle_; }
  const std::string& filename() const { return filename_; }

 private:
  const ScopedHandle handle_;
  const std::string filename_;
};

class WindowsEnv : public Env {
 public:
  WindowsEnv();
  ~WindowsEnv() override {
    static const char msg[] =
        "WindowsEnv singleton destroyed. Unsupported behavior!\n";
    std::fwrite(msg, 1, sizeof(msg), stderr);
    std::abort();
  }

  Status NewSequentialFile(const std::string& filename,
                           SequentialFile** result) override {
    *result = nullptr;
    DWORD desired_access = GENERIC_READ;
    DWORD share_mode = FILE_SHARE_READ;
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    ScopedHandle handle = ::CreateFileW(
        wfilename.c_str(), desired_access, share_mode,
        /*lpSecurityAttributes=*/nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
        /*hTemplateFile=*/nullptr);
    if (!handle.is_valid()) {
      return WindowsError(filename, ::GetLastError());
    }

    *result = new WindowsSequentialFile(filename, std::move(handle));
    return Status::OK();
  }

  Status NewRandomAccessFile(const std::string& filename,
                             RandomAccessFile** result) override {
    *result = nullptr;
    DWORD desired_access = GENERIC_READ;
    DWORD share_mode = FILE_SHARE_READ;
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    ScopedHandle handle =
        ::CreateFileW(wfilename.c_str(), desired_access, share_mode,
                      /*lpSecurityAttributes=*/nullptr, OPEN_EXISTING,
                      FILE_ATTRIBUTE_READONLY,
                      /*hTemplateFile=*/nullptr);
    if (!handle.is_valid()) {
      return WindowsError(filename, ::GetLastError());
    }
    if (!mmap_limiter_.Acquire()) {
      *result = new WindowsRandomAccessFile(filename, std::move(handle));
      return Status::OK();
    }

    LARGE_INTEGER file_size;
    Status status;
    if (!::GetFileSizeEx(handle.get(), &file_size)) {
      mmap_limiter_.Release();
      return WindowsError(filename, ::GetLastError());
    }

    ScopedHandle mapping =
        ::CreateFileMappingW(handle.get(),
                             /*security attributes=*/nullptr, PAGE_READONLY,
                             /*dwMaximumSizeHigh=*/0,
                             /*dwMaximumSizeLow=*/0,
                             /*lpName=*/nullptr);
    if (mapping.is_valid()) {
      void* mmap_base = ::MapViewOfFile(mapping.get(), FILE_MAP_READ,
                                        /*dwFileOffsetHigh=*/0,
                                        /*dwFileOffsetLow=*/0,
                                        /*dwNumberOfBytesToMap=*/0);
      if (mmap_base) {
        *result = new WindowsMmapReadableFile(
            filename, reinterpret_cast<char*>(mmap_base),
            static_cast<size_t>(file_size.QuadPart), &mmap_limiter_);
        return Status::OK();
      }
    }
    mmap_limiter_.Release();
    return WindowsError(filename, ::GetLastError());
  }

  Status NewWritableFile(const std::string& filename,
                         WritableFile** result) override {
    DWORD desired_access = GENERIC_WRITE;
    DWORD share_mode = 0;  // Exclusive access.
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    ScopedHandle handle = ::CreateFileW(
        wfilename.c_str(), desired_access, share_mode,
        /*lpSecurityAttributes=*/nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
        /*hTemplateFile=*/nullptr);
    if (!handle.is_valid()) {
      *result = nullptr;
      return WindowsError(filename, ::GetLastError());
    }

    *result = new WindowsWritableFile(filename, std::move(handle));
    return Status::OK();
  }

  Status NewAppendableFile(const std::string& filename,
                           WritableFile** result) override {
    DWORD desired_access = FILE_APPEND_DATA;
    DWORD share_mode = 0;  // Exclusive access.
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    ScopedHandle handle = ::CreateFileW(
        wfilename.c_str(), desired_access, share_mode,
        /*lpSecurityAttributes=*/nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
        /*hTemplateFile=*/nullptr);
    if (!handle.is_valid()) {
      *result = nullptr;
      return WindowsError(filename, ::GetLastError());
    }

    *result = new WindowsWritableFile(filename, std::move(handle));
    return Status::OK();
  }

  bool FileExists(const std::string& filename) override {
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    return GetFileAttributesW(wfilename.c_str()) != INVALID_FILE_ATTRIBUTES;
  }

  Status GetChildren(const std::string& directory_path,
                     std::vector<std::string>* result) override {
    const std::wstring wdirectory_path = WideCharPathFromNarrow(directory_path);

    const std::wstring find_pattern = wdirectory_path + L"\\*";
    WIN32_FIND_DATAW find_data;
    HANDLE dir_handle = ::FindFirstFileW(find_pattern.c_str(), &find_data);
    if (dir_handle == INVALID_HANDLE_VALUE) {
      DWORD last_error = ::GetLastError();
      if (last_error == ERROR_FILE_NOT_FOUND) {
        return Status::OK();
      }
      return WindowsError(directory_path, last_error);
    }
    do {
      wchar_t base_name[_MAX_FNAME];
      wchar_t ext[_MAX_EXT];

      if (!_wsplitpath_s(find_data.cFileName, nullptr, 0, nullptr, 0, base_name,
                        ARRAYSIZE(base_name), ext, ARRAYSIZE(ext))) {
        result->emplace_back(WideCharPathToNarrow(std::wstring(base_name) + ext));
      }
    } while (::FindNextFileW(dir_handle, &find_data));
    DWORD last_error = ::GetLastError();
    ::FindClose(dir_handle);
    if (last_error != ERROR_NO_MORE_FILES) {
      return WindowsError(directory_path, last_error);
    }
    return Status::OK();
  }

  Status RemoveFile(const std::string& filename) override {
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    if (!::DeleteFileW(wfilename.c_str())) {
      return WindowsError(filename, ::GetLastError());
    }
    return Status::OK();
  }

  Status CreateDir(const std::string& dirname) override {
    const std::wstring wdirname = WideCharPathFromNarrow(dirname);
    if (!::CreateDirectoryW(wdirname.c_str(), nullptr)) {
      return WindowsError(dirname, ::GetLastError());
    }
    return Status::OK();
  }

  Status RemoveDir(const std::string& dirname) override {
    const std::wstring wdirname = WideCharPathFromNarrow(dirname);
    if (!::RemoveDirectoryW(wdirname.c_str())) {
      return WindowsError(dirname, ::GetLastError());
    }
    return Status::OK();
  }

  Status GetFileSize(const std::string& filename, uint64_t* size) override {
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    WIN32_FILE_ATTRIBUTE_DATA file_attributes;
    if (!::GetFileAttributesExW(wfilename.c_str(), GetFileExInfoStandard,
                                &file_attributes)) {
      return WindowsError(filename, ::GetLastError());
    }
    ULARGE_INTEGER file_size;
    file_size.HighPart = file_attributes.nFileSizeHigh;
    file_size.LowPart = file_attributes.nFileSizeLow;
    *size = file_size.QuadPart;
    return Status::OK();
  }

  Status RenameFile(const std::string& from, const std::string& to) override {
    const std::wstring wfrom = WideCharPathFromNarrow(from);
    const std::wstring wto = WideCharPathFromNarrow(to);
    // MOVEFILE_REPLACE_EXISTING covers both the "target absent" and the
    // "target exists" cases in one atomic operation, so the separate
    // MoveFile/ReplaceFile dance (and ReplaceFile's
    // ERROR_UNABLE_TO_REMOVE_REPLACED) is not needed.
    // MOVEFILE_WRITE_THROUGH makes the rename durable before returning, so a
    // later deletion of obsolete files cannot be persisted ahead of it and a
    // crash cannot leave CURRENT pointing at a manifest that was already
    // deleted (google/leveldb#195).
    if (!::MoveFileExW(wfrom.c_str(), wto.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      return WindowsError(from, ::GetLastError());
    }
    // E35 (the power-cut rig: QEMU + blklogwrites, immediate trigger, 30
    // trials per shape) measured that MOVEFILE_WRITE_THROUGH alone does not
    // make this rename durable: 20/30 cuts rolled CURRENT back to the old
    // manifest and 8/30 left no CURRENT at all (the replace removed the old
    // name and the new one never landed), which leaves the database
    // unopenable.  Flushing the renamed target published 30/30.  The
    // write-through flag is kept because it orders the rename against the
    // deletion of obsolete files (google/leveldb#195); the flush is what
    // makes it durable.
    ScopedHandle target(::CreateFileW(
        wto.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS,
        nullptr));
    if (!target.is_valid()) {
      return WindowsError(to, ::GetLastError());
    }
    if (!::FlushFileBuffers(target.get())) {
      return WindowsError(to, ::GetLastError());
    }
    return Status::OK();
  }

  Status LockFile(const std::string& filename, FileLock** lock) override {
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    *lock = nullptr;
    Status result;
    ScopedHandle handle = ::CreateFileW(
        wfilename.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
        /*lpSecurityAttributes=*/nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (!handle.is_valid()) {
      result = WindowsError(filename, ::GetLastError());
    } else if (!LockOrUnlock(handle.get(), true)) {
      result = WindowsError("lock " + filename, ::GetLastError());
    } else {
      *lock = new WindowsFileLock(std::move(handle), filename);
    }
    return result;
  }

  Status UnlockFile(FileLock* lock) override {
    WindowsFileLock* windows_file_lock =
        reinterpret_cast<WindowsFileLock*>(lock);
    if (!LockOrUnlock(windows_file_lock->handle().get(), false)) {
      return WindowsError("unlock " + windows_file_lock->filename(),
                          ::GetLastError());
    }
    delete windows_file_lock;
    return Status::OK();
  }

  void Schedule(void (*background_work_function)(void* background_work_arg),
                void* background_work_arg) override;

  void StartThread(void (*thread_main)(void* thread_main_arg),
                   void* thread_main_arg) override {
    std::thread new_thread(thread_main, thread_main_arg);
    new_thread.detach();
  }

  Status GetTestDirectory(std::string* result) override {
    const wchar_t* env = _wgetenv(L"TEST_TMPDIR");
    if (env && env[0] != L'\0') {
      *result = WideCharPathToNarrow(env);
      return Status::OK();
    }

    wchar_t tmp_path[MAX_PATH];
    const DWORD length = GetTempPathW(ARRAYSIZE(tmp_path), tmp_path);
    if (length == 0 || length >= ARRAYSIZE(tmp_path)) {
      return WindowsError("GetTempPath", length == 0 ? ::GetLastError()
                                                   : ERROR_INSUFFICIENT_BUFFER);
    }
    std::stringstream ss;
    ss << WideCharPathToNarrow(tmp_path) << "leveldbtest-"
       << std::this_thread::get_id();
    *result = ss.str();

    // Directory may already exist
    CreateDir(*result);
    return Status::OK();
  }

  Status NewLogger(const std::string& filename, Logger** result) override {
    // Append like the POSIX O_APPEND logger so the LOG file survives
    // re-opening; "N" keeps the handle non-inheritable.
    const std::wstring wfilename = WideCharPathFromNarrow(filename);
    std::FILE* fp = _wfopen(wfilename.c_str(), L"aN");
    if (fp == nullptr) {
      *result = nullptr;
      return WindowsError(filename, ::GetLastError());
    } else {
      *result = new WindowsLogger(fp);
      return Status::OK();
    }
  }

  uint64_t NowMicros() override {
    // GetSystemTimePreciseAsFileTime() is only available on Windows 8 and
    // later. Resolve it at runtime so that older systems can still load the
    // module, and fall back to the lower-resolution GetSystemTimeAsFileTime()
    using GetSystemTimePreciseAsFileTimeFn = void(WINAPI*)(LPFILETIME);
    static const GetSystemTimePreciseAsFileTimeFn get_system_time_precise =
        []() -> GetSystemTimePreciseAsFileTimeFn {
      HMODULE kernel32 = ::GetModuleHandleA("Kernel32.dll");
      return kernel32 ? reinterpret_cast<GetSystemTimePreciseAsFileTimeFn>(
                            ::GetProcAddress(
                                kernel32, "GetSystemTimePreciseAsFileTime"))
                      : nullptr;
    }();

    FILETIME ft;
    if (get_system_time_precise != nullptr) {
      get_system_time_precise(&ft);
    } else {
      ::GetSystemTimeAsFileTime(&ft);
    }
    // Each tick represents a 100-nanosecond intervals since January 1, 1601
    // (UTC).
    uint64_t num_ticks =
        (static_cast<uint64_t>(ft.dwHighDateTime) << 32) + ft.dwLowDateTime;
    return num_ticks / 10;
  }

  void SleepForMicroseconds(int micros) override {
    std::this_thread::sleep_for(std::chrono::microseconds(micros));
  }

 private:
  void BackgroundThreadMain();

  static void BackgroundThreadEntryPoint(WindowsEnv* env) {
    env->BackgroundThreadMain();
  }

  // Stores the work item data in a Schedule() call.
  //
  // Instances are constructed on the thread calling Schedule() and used on the
  // background thread.
  //
  // This structure is thread-safe because it is immutable.
  struct BackgroundWorkItem {
    explicit BackgroundWorkItem(void (*function)(void* arg), void* arg)
        : function(function), arg(arg) {}

    void (*const function)(void*);
    void* const arg;
  };

  port::Mutex background_work_mutex_;
  port::CondVar background_work_cv_ GUARDED_BY(background_work_mutex_);
  bool started_background_thread_ GUARDED_BY(background_work_mutex_);

  std::queue<BackgroundWorkItem> background_work_queue_
      GUARDED_BY(background_work_mutex_);

  Limiter mmap_limiter_;  // Thread-safe.
};

// Return the maximum number of concurrent mmaps.
int MaxMmaps() { return g_mmap_limit; }

WindowsEnv::WindowsEnv()
    : background_work_cv_(&background_work_mutex_),
      started_background_thread_(false),
      mmap_limiter_(MaxMmaps()) {}

void WindowsEnv::Schedule(
    void (*background_work_function)(void* background_work_arg),
    void* background_work_arg) {
  background_work_mutex_.Lock();

  // Start the background thread, if we haven't done so already.
  if (!started_background_thread_) {
    started_background_thread_ = true;
    std::thread background_thread(WindowsEnv::BackgroundThreadEntryPoint, this);
    background_thread.detach();
  }

  // If the queue is empty, the background thread may be waiting for work.
  if (background_work_queue_.empty()) {
    background_work_cv_.Signal();
  }

  background_work_queue_.emplace(background_work_function, background_work_arg);
  background_work_mutex_.Unlock();
}

void WindowsEnv::BackgroundThreadMain() {
  while (true) {
    background_work_mutex_.Lock();

    // Wait until there is work to be done.
    while (background_work_queue_.empty()) {
      background_work_cv_.Wait();
    }

    assert(!background_work_queue_.empty());
    auto background_work_function = background_work_queue_.front().function;
    void* background_work_arg = background_work_queue_.front().arg;
    background_work_queue_.pop();

    background_work_mutex_.Unlock();
    background_work_function(background_work_arg);
  }
}

// Wraps an Env instance whose destructor is never created.
//
// Intended usage:
//   using PlatformSingletonEnv = SingletonEnv<PlatformEnv>;
//   void ConfigurePosixEnv(int param) {
//     PlatformSingletonEnv::AssertEnvNotInitialized();
//     // set global configuration flags.
//   }
//   Env* Env::Default() {
//     static PlatformSingletonEnv default_env;
//     return default_env.env();
//   }
template <typename EnvType>
class SingletonEnv {
 public:
  SingletonEnv() {
#if !defined(NDEBUG)
    env_initialized_.store(true, std::memory_order_relaxed);
#endif  // !defined(NDEBUG)
    static_assert(sizeof(env_storage_) >= sizeof(EnvType),
                  "env_storage_ will not fit the Env");
    static_assert(std::is_standard_layout_v<SingletonEnv<EnvType>>);
    static_assert(
        offsetof(SingletonEnv<EnvType>, env_storage_) % alignof(EnvType) == 0,
        "env_storage_ does not meet the Env's alignment needs");
    static_assert(alignof(SingletonEnv<EnvType>) % alignof(EnvType) == 0,
                  "env_storage_ does not meet the Env's alignment needs");
    new (env_storage_) EnvType();
  }
  ~SingletonEnv() = default;

  SingletonEnv(const SingletonEnv&) = delete;
  SingletonEnv& operator=(const SingletonEnv&) = delete;

  Env* env() { return reinterpret_cast<Env*>(&env_storage_); }

  static void AssertEnvNotInitialized() {
#if !defined(NDEBUG)
    assert(!env_initialized_.load(std::memory_order_relaxed));
#endif  // !defined(NDEBUG)
  }

 private:
  alignas(EnvType) char env_storage_[sizeof(EnvType)];
#if !defined(NDEBUG)
  static std::atomic<bool> env_initialized_;
#endif  // !defined(NDEBUG)
};

#if !defined(NDEBUG)
template <typename EnvType>
std::atomic<bool> SingletonEnv<EnvType>::env_initialized_;
#endif  // !defined(NDEBUG)

using WindowsDefaultEnv = SingletonEnv<WindowsEnv>;

}  // namespace

void EnvWindowsTestHelper::SetReadOnlyMMapLimit(int limit) {
  WindowsDefaultEnv::AssertEnvNotInitialized();
  g_mmap_limit = limit;
}

Env* Env::Default() {
  static WindowsDefaultEnv env_container;
  return env_container.env();
}

}  // namespace leveldb
