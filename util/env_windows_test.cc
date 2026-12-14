// Copyright (c) 2018 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

// Prevent Windows headers from defining min/max macros and instead
// use STL (mirrors the include guard in util/env_windows.cc).
#ifndef NOMINMAX
#define NOMINMAX
#endif  // ifndef NOMINMAX
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "leveldb/env.h"
#include "port/port.h"
#include "util/env_test_hooks.h"
#include "util/env_windows_test_helper.h"
#include "util/testutil.h"

namespace leveldb {

static const int kMMapLimit = 4;

class EnvWindowsTest : public testing::Test {
 public:
  static void SetFileLimits(int mmap_limit) {
    EnvWindowsTestHelper::SetReadOnlyMMapLimit(mmap_limit);
  }

  EnvWindowsTest() : env_(Env::Default()) {}

  Env* env_;
};

TEST_F(EnvWindowsTest, TestOpenOnRead) {
  // Write some test data to a single file that will be opened |n| times.
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  std::string test_file = test_dir + "/open_on_read.txt";

  FILE* f = std::fopen(test_file.c_str(), "w");
  ASSERT_TRUE(f != nullptr);
  const char kFileData[] = "abcdefghijklmnopqrstuvwxyz";
  fputs(kFileData, f);
  std::fclose(f);

  // Open test file some number above the sum of the two limits to force
  // leveldb::WindowsEnv to switch from mapping the file into memory
  // to basic file reading.
  const int kNumFiles = kMMapLimit + 5;
  leveldb::RandomAccessFile* files[kNumFiles] = {0};
  for (int i = 0; i < kNumFiles; i++) {
    ASSERT_LEVELDB_OK(env_->NewRandomAccessFile(test_file, &files[i]));
  }
  char scratch;
  Slice read_result;
  for (int i = 0; i < kNumFiles; i++) {
    ASSERT_LEVELDB_OK(files[i]->Read(i, 1, &read_result, &scratch));
    ASSERT_EQ(kFileData[i], read_result[0]);
  }
  for (int i = 0; i < kNumFiles; i++) {
    delete files[i];
  }
  ASSERT_LEVELDB_OK(env_->RemoveFile(test_file));
}

// RenameFile must atomically replace an existing target. The previous
// MoveFile/ReplaceFile sequence failed with ERROR_UNABLE_TO_REMOVE_REPLACED
// in that case (google/leveldb#775). This is a live-namespace test only: it
// checks replace semantics and visibility, not crash durability (google/
// leveldb#195's durability question is not observable from a unit test).
TEST_F(EnvWindowsTest, TestRenameFileReplacesExisting) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  std::string from = test_dir + "/rename_from.txt";
  std::string to = test_dir + "/rename_to.txt";

  {
    WritableFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewWritableFile(from, &f));
    ASSERT_LEVELDB_OK(f->Append("new-content"));
    ASSERT_LEVELDB_OK(f->Close());
    delete f;
  }
  {
    WritableFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewWritableFile(to, &f));
    ASSERT_LEVELDB_OK(f->Append("old-content"));
    ASSERT_LEVELDB_OK(f->Close());
    delete f;
  }

  // Target exists: the rename must replace it in a single step.
  ASSERT_LEVELDB_OK(env_->RenameFile(from, to));
  ASSERT_FALSE(env_->FileExists(from));

  {
    SequentialFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewSequentialFile(to, &f));
    char buf[32];
    Slice result;
    ASSERT_LEVELDB_OK(f->Read(sizeof(buf) - 1, &result, buf));
    ASSERT_EQ("new-content", result.ToString());
    delete f;
  }

  // Renaming to a non-existent target must work too.
  std::string to2 = test_dir + "/rename_to2.txt";
  ASSERT_LEVELDB_OK(env_->RenameFile(to, to2));
  ASSERT_FALSE(env_->FileExists(to));
  ASSERT_LEVELDB_OK(env_->RemoveFile(to2));
}

// Converts a UTF-8 path to a wide-char path the same way the WindowsEnv
// implementation does, so the test probes the file system exactly through
// the encoding path the production code uses.
static std::wstring Utf8ToWidePath(const std::string& path) {
  if (path.empty()) {
    return std::wstring();
  }
  const int path_len = static_cast<int>(path.size());
  const int wide_len =
      ::MultiByteToWideChar(/*CodePage=*/CP_UTF8, /*dwFlags=*/0,
                            path.c_str(), path_len, nullptr, 0);
  if (wide_len <= 0) {
    return std::wstring();
  }
  std::wstring wide_path(static_cast<size_t>(wide_len), L'\0');
  ::MultiByteToWideChar(/*CodePage=*/CP_UTF8, /*dwFlags=*/0,
                        path.c_str(), path_len, &wide_path[0], wide_len);
  return wide_path;
}

// Opens |path| with an independent handle created directly with CreateFileW
// (never through Env), reads the whole file, and closes the handle. Going
// around Env means the read cannot be satisfied by any state the environment
// may hold in-process; it must come from the file system namespace itself.
// The handle is opened with full sharing so the probe never perturbs the
// file for later checks.
static ::testing::AssertionResult ReadViaIndependentHandle(
    const std::string& path, std::string* contents) {
  const std::wstring wide_path = Utf8ToWidePath(path);
  const DWORD kShareAll =
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  ::HANDLE handle = ::CreateFileW(
      wide_path.c_str(), GENERIC_READ, kShareAll,
      /*lpSecurityAttributes=*/nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
      /*hTemplateFile=*/nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return ::testing::AssertionFailure()
           << "independent CreateFileW(" << path << ") failed, error "
           << ::GetLastError();
  }
  contents->clear();
  char buffer[256];
  for (;;) {
    DWORD bytes_read = 0;
    if (!::ReadFile(handle, buffer, sizeof(buffer), &bytes_read, nullptr)) {
      const DWORD read_error = ::GetLastError();
      ::CloseHandle(handle);
      return ::testing::AssertionFailure()
             << "ReadFile(" << path << ") failed, error " << read_error;
    }
    if (bytes_read == 0) {
      break;
    }
    contents->append(buffer, static_cast<size_t>(bytes_read));
  }
  ::CloseHandle(handle);
  return ::testing::AssertionSuccess();
}

// Enumerates |directory| with an independent FindFirstFileW loop, returning
// the entry names. This walks the directory index itself instead of asking
// for one file by name, so it is a different code path from GetFileAttributes
// or CreateFile. Only the test's own ASCII file names are compared, so the
// per-character static_cast below is lossless for the names it checks.
static ::testing::AssertionResult ListDirViaFindFirstFile(
    const std::string& directory, std::vector<std::string>* names) {
  const std::wstring pattern = Utf8ToWidePath(directory + "/*");
  ::WIN32_FIND_DATAW find_data;
  ::HANDLE dir_handle = ::FindFirstFileW(pattern.c_str(), &find_data);
  if (dir_handle == INVALID_HANDLE_VALUE) {
    return ::testing::AssertionFailure()
           << "FindFirstFileW(" << directory << "/*) failed, error "
           << ::GetLastError();
  }
  names->clear();
  ::DWORD last_error = ERROR_SUCCESS;
  for (;;) {
    const std::wstring wide_name(find_data.cFileName);
    std::string name;
    name.reserve(wide_name.size());
    for (size_t i = 0; i < wide_name.size(); ++i) {
      name.push_back(static_cast<char>(wide_name[i]));
    }
    names->push_back(name);
    if (!::FindNextFileW(dir_handle, &find_data)) {
      last_error = ::GetLastError();
      break;
    }
  }
  ::FindClose(dir_handle);
  if (last_error != ERROR_NO_MORE_FILES) {
    return ::testing::AssertionFailure()
           << "FindNextFileW(" << directory << "/*) failed, error "
           << last_error;
  }
  return ::testing::AssertionSuccess();
}

// RenameFile must return only after the new name is fully visible in the
// file system namespace, and must replace an existing target in one atomic
// MOVEFILE_REPLACE_EXISTING step.  This test checks live namespace visibility,
// replacement and independent reads/enumeration only.  It does NOT prove
// crash durability: a unit test cannot stage a controlled power loss, and the
// power-cut rig (docs/powercut/) is what measured post-crash behaviour.  In
// particular, do not read a green result here as "the rename survives a power
// cut"; that is E35/E36's subject, and even there the Windows API contract is
// unconfirmed.  What this test pins down instead:
//   a) immediately after RenameFile returns, a fresh handle opened directly
//      with CreateFileW (not through Env) reads the new contents, and the
//      metadata-only path (GetFileAttributesW) agrees the name exists;
//   b) an existing target whose Env handle has been closed beforehand is
//      replaced, and both an Env handle and an independent handle read the
//      new contents afterwards (the google/leveldb#775 replace path);
//   c) the new name is visible to an independent FindFirstFileW enumeration
//      of the parent directory, and the old name is gone from it.
TEST_F(EnvWindowsTest, TestRenameFileDurableSemantics) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const char kFromName[] = "rename_durable_from.txt";
  const char kToName[] = "rename_durable_to.txt";
  std::string from = test_dir + "/" + kFromName;
  std::string to = test_dir + "/" + kToName;
  std::string missing = test_dir + "/rename_durable_missing.txt";
  // Ignore errors: start from a clean slate if a previous run left files.
  env_->RemoveFile(from);
  env_->RemoveFile(to);

  {
    WritableFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewWritableFile(from, &f));
    ASSERT_LEVELDB_OK(f->Append("new-content"));
    ASSERT_LEVELDB_OK(f->Close());
    delete f;
  }
  {
    WritableFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewWritableFile(to, &f));
    ASSERT_LEVELDB_OK(f->Append("old-content"));
    ASSERT_LEVELDB_OK(f->Close());
    delete f;
  }

  // (b precondition) The target is readable through Env until now. Windows
  // refuses to replace a file while any handle is open on it, so close the
  // handle first, exactly like the DB lifecycle (reader closes, then
  // compaction/LogAndApply renames over the file).
  {
    SequentialFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewSequentialFile(to, &f));
    char buf[32];
    Slice result;
    ASSERT_LEVELDB_OK(f->Read(sizeof(buf) - 1, &result, buf));
    ASSERT_EQ("old-content", result.ToString());
    delete f;
  }

  // Target exists: one atomic MOVEFILE_REPLACE_EXISTING step (google/
  // leveldb#775).  Durability across a power cut is not asserted here; see
  // the file-header note on this test's scope.
  ASSERT_LEVELDB_OK(env_->RenameFile(from, to));
  ASSERT_FALSE(env_->FileExists(from));

  // (a) A fresh, independent handle must see the new contents right away,
  // and the metadata-only query must agree that the name exists.
  std::string contents;
  ASSERT_TRUE(ReadViaIndependentHandle(to, &contents));
  ASSERT_EQ("new-content", contents);
  const std::wstring wide_to = Utf8ToWidePath(to);
  ASSERT_NE(INVALID_FILE_ATTRIBUTES, ::GetFileAttributesW(wide_to.c_str()));

  // (b) After the replace, both an Env handle and a second independent
  // handle read the new contents.
  {
    SequentialFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewSequentialFile(to, &f));
    char buf[32];
    Slice result;
    ASSERT_LEVELDB_OK(f->Read(sizeof(buf) - 1, &result, buf));
    ASSERT_EQ("new-content", result.ToString());
    delete f;
  }
  std::string contents_again;
  ASSERT_TRUE(ReadViaIndependentHandle(to, &contents_again));
  ASSERT_EQ("new-content", contents_again);

  // (c) The new name is visible to an independent directory enumeration,
  // and the old name is gone from it.
  std::vector<std::string> names;
  ASSERT_TRUE(ListDirViaFindFirstFile(test_dir, &names));
  bool seen_to = false;
  bool seen_from = false;
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i] == kToName) {
      seen_to = true;
    }
    if (names[i] == kFromName) {
      seen_from = true;
    }
  }
  ASSERT_TRUE(seen_to);
  ASSERT_FALSE(seen_from);

  // Error-path quality: renaming a source that does not exist must report
  // failure instead of silently succeeding.
  ASSERT_FALSE(env_->RenameFile(missing, to).ok());

  ASSERT_LEVELDB_OK(env_->RemoveFile(to));
}

static void LogToLogger(Logger* logger, const char* format, ...) {
  std::va_list arguments;
  va_start(arguments, format);
  logger->Logv(format, arguments);
  va_end(arguments);
}

// Sync() on a MANIFEST file must flush the directory entry first, like the
// POSIX side's SyncDirIfManifest(): the parent directory is opened with
// GENERIC_WRITE | FILE_FLAG_BACKUP_SEMANTICS and flushed with
// FlushFileBuffers().  Non-manifest files take the plain path.
//
// Regression guard: Sync() must NOT depend on opening the *volume root* with
// GENERIC_WRITE.  That open fails with ERROR_ACCESS_DENIED for a non-elevated
// user on a typical volume, and an earlier revision propagated the failure
// into every MANIFEST Sync.  A green result on an elevated account proves
// nothing, so this test verifies the token is unelevated and skips otherwise.
// It does not claim to prove anything about ACLs on volumes where the
// unelevated user happens to be granted GENERIC_WRITE.
TEST_F(EnvWindowsTest, ManifestSyncDoesNotRequireVolumeRootWrite) {
  HANDLE token = INVALID_HANDLE_VALUE;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
    GTEST_SKIP() << "OpenProcessToken failed; cannot verify elevation state";
  }
  TOKEN_ELEVATION elevation{};
  DWORD returned = 0;
  BOOL queried = ::GetTokenInformation(token, TokenElevation, &elevation,
                                       sizeof(elevation), &returned);
  ::CloseHandle(token);
  if (!queried || returned != sizeof(elevation)) {
    GTEST_SKIP() << "GetTokenInformation(TokenElevation) unavailable";
  }
  if (elevation.TokenIsElevated) {
    GTEST_SKIP() << "test process is elevated; cannot assert non-elevated "
                    "volume-root access";
  }

  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));

  // Document the environment: on the tested non-elevated token the root open
  // should be denied; if it is permitted, the Sync assertion still holds but
  // the test no longer discriminates the original regression.
  std::wstring root = Utf8ToWidePath(test_dir);
  const std::wstring::size_type colon = root.find(L':');
  if (colon != std::wstring::npos && colon + 1 < root.size() &&
      root[colon + 1] == L'\\') {
    const std::wstring drive = root.substr(0, colon + 2);
    HANDLE h = ::CreateFileW(drive.c_str(), GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE |
                                 FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const bool root_openable = (h != INVALID_HANDLE_VALUE);
    if (root_openable) {
      ::CloseHandle(h);
    }
    std::fprintf(stderr,
                 "ManifestSyncDoesNotRequireVolumeRootWrite: non-elevated "
                 "token; volume root %s openable with GENERIC_WRITE\n",
                 root_openable ? "IS" : "is NOT");
  }

  std::string manifest = test_dir + "/MANIFEST-000998";
  WritableFile* f = nullptr;
  ASSERT_LEVELDB_OK(env_->NewWritableFile(manifest, &f));
  ASSERT_LEVELDB_OK(f->Append("manifest-data"));
  // The assertion that matters: Sync() must succeed without elevation.
  ASSERT_LEVELDB_OK(f->Sync());
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));
}

// Sync() on a MANIFEST file must flush the directory entry first, like the
// POSIX side's SyncDirIfManifest(): the directory is opened with
// GENERIC_WRITE | FILE_FLAG_BACKUP_SEMANTICS and flushed with
// FlushFileBuffers(). Non-manifest files take the plain path.
TEST_F(EnvWindowsTest, ManifestSyncFlushesDirectory) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));

  std::string manifest = test_dir + "/MANIFEST-000999";
  WritableFile* f = nullptr;
  ASSERT_LEVELDB_OK(env_->NewWritableFile(manifest, &f));
  ASSERT_LEVELDB_OK(f->Append("manifest-data"));
  ASSERT_LEVELDB_OK(f->Sync());  // exercises SyncDirIfManifest()
  ASSERT_LEVELDB_OK(f->Append("more"));
  ASSERT_LEVELDB_OK(f->Sync());
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));

  std::string log = test_dir + "/000999.log";
  ASSERT_LEVELDB_OK(env_->NewWritableFile(log, &f));
  ASSERT_LEVELDB_OK(f->Append("log-data"));
  ASSERT_LEVELDB_OK(f->Sync());
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  ASSERT_LEVELDB_OK(env_->RemoveFile(log));
}

// The LOG file must survive being re-opened: the POSIX logger opens with
// O_APPEND, while the Windows logger used fopen("wN"), which truncated the
// log at every open and destroyed the previous run's diagnostics.
TEST_F(EnvWindowsTest, LoggerAppendsAcrossOpens) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  std::string log_file = test_dir + "/append_logger_test.log";
  env_->RemoveFile(log_file);  // Start from a clean slate if one is left over.

  Logger* logger = nullptr;
  ASSERT_LEVELDB_OK(env_->NewLogger(log_file, &logger));
  LogToLogger(logger, "%s", "first open");
  delete logger;

  ASSERT_LEVELDB_OK(env_->NewLogger(log_file, &logger));
  LogToLogger(logger, "%s", "second open");
  delete logger;

  std::string contents;
  ASSERT_LEVELDB_OK(ReadFileToString(env_, log_file, &contents));
  EXPECT_NE(std::string::npos, contents.find("first open"));
  EXPECT_NE(std::string::npos, contents.find("second open"));
  ASSERT_LEVELDB_OK(env_->RemoveFile(log_file));
}

// A read request of 4 GiB or more cannot be served by one ReadFile call:
// the length parameter is a DWORD, and 2^32 truncates to zero, reporting an
// empty read for data that is actually there.  The non-mmap reader must
// serve such requests in chunks and return the bytes available as a short
// read.  The test only needs a small file: a chunked implementation stops
// at its short read and never touches the buffer beyond the file size.
TEST_F(EnvWindowsTest, HugeReadRequestServedInChunks) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  std::string test_file = test_dir + "/huge_read_request.txt";

  const char kFileData[] = "abcdefghijklmnopqrstuvwxyz";
  {
    WritableFile* f = nullptr;
    ASSERT_LEVELDB_OK(env_->NewWritableFile(test_file, &f));
    ASSERT_LEVELDB_OK(f->Append(kFileData));
    ASSERT_LEVELDB_OK(f->Close());
    delete f;
  }

  // Open one more handle than the mmap limit so the handle used below is
  // backed by WindowsRandomAccessFile (plain ReadFile), not an mmap view.
  const int kNumFiles = kMMapLimit + 1;
  leveldb::RandomAccessFile* files[kNumFiles] = {0};
  for (int i = 0; i < kNumFiles; i++) {
    ASSERT_LEVELDB_OK(env_->NewRandomAccessFile(test_file, &files[i]));
  }

  const size_t kHugeRequest = size_t(1) << 32;  // DWORD cast turns this into 0.
  // The RandomAccessFile contract requires the scratch buffer to cover the
  // whole request; the read below stops at the file's end, so only the first
  // 26 bytes are ever written to.
  std::unique_ptr<char[]> scratch(new (std::nothrow) char[kHugeRequest]);
  if (scratch == nullptr) {
    GTEST_SKIP() << "could not commit the 4 GiB scratch buffer this test needs";
  }
  Slice read_result;
  ASSERT_LEVELDB_OK(
      files[kNumFiles - 1]->Read(0, kHugeRequest, &read_result, scratch.get()));
  ASSERT_EQ(sizeof(kFileData) - 1, read_result.size());
  ASSERT_EQ(0, std::memcmp(kFileData, read_result.data(), read_result.size()));

  // A request straddling EOF behaves the same from a non-zero offset.
  ASSERT_LEVELDB_OK(
      files[kNumFiles - 1]->Read(3, kHugeRequest, &read_result, scratch.get()));
  ASSERT_EQ(sizeof(kFileData) - 1 - 3, read_result.size());
  ASSERT_EQ(0, std::memcmp(kFileData + 3, read_result.data(),
                           sizeof(kFileData) - 1 - 3));

  for (int i = 0; i < kNumFiles; i++) {
    delete files[i];
  }
  ASSERT_LEVELDB_OK(env_->RemoveFile(test_file));
}

namespace {

struct SyncTrace {
  std::vector<std::string> steps;
  std::vector<std::string> paths;
  int fail_step = -1;
  unsigned long fail_code = 0;
};

SyncTrace* g_trace = nullptr;

const char* SyncStepName(env_internal::SyncStep step) {
  switch (step) {
    case env_internal::SyncStep::kDirOpen:
      return "dir-open";
    case env_internal::SyncStep::kDirFlush:
      return "dir-flush";
    case env_internal::SyncStep::kFileWrite:
      return "file-write";
    case env_internal::SyncStep::kFileFlush:
      return "file-flush";
  }
  return "unknown";
}

unsigned long TraceSyncHook(env_internal::SyncStep step,
                            const std::string& path) {
  if (g_trace == nullptr) return 0;
  g_trace->steps.push_back(SyncStepName(step));
  g_trace->paths.push_back(path);
  if (static_cast<int>(g_trace->steps.size()) - 1 == g_trace->fail_step) {
    return g_trace->fail_code;
  }
  return 0;
}

class ScopedSyncHook {
 public:
  explicit ScopedSyncHook(SyncTrace* trace) {
    g_trace = trace;
    env_internal::g_sync_hook = TraceSyncHook;
  }
  ~ScopedSyncHook() {
    env_internal::g_sync_hook = nullptr;
    g_trace = nullptr;
  }
};

void SyncExistingFile(Env* env, const std::string& path, SyncTrace* trace) {
  WritableFile* file = nullptr;
  ASSERT_LEVELDB_OK(env->NewWritableFile(path, &file));
  ASSERT_LEVELDB_OK(file->Append("manifest-data"));
  {
    ScopedSyncHook hook(trace);
    ASSERT_LEVELDB_OK(file->Sync());
  }
  ASSERT_LEVELDB_OK(file->Close());
  delete file;
}

}  // namespace

TEST_F(EnvWindowsTest, ManifestSyncOrder) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const std::string manifest = test_dir + "/MANIFEST-000777";
  SyncTrace trace;
  SyncExistingFile(env_, manifest, &trace);
  ASSERT_EQ(trace.steps.size(), 4u);
  ASSERT_EQ(trace.steps[0], "dir-open");
  ASSERT_EQ(trace.steps[1], "dir-flush");
  ASSERT_EQ(trace.steps[2], "file-write");
  ASSERT_EQ(trace.steps[3], "file-flush");
  ASSERT_EQ(trace.paths[0], test_dir);
  ASSERT_EQ(trace.paths[1], test_dir);
  ASSERT_EQ(trace.paths[2], manifest);
  ASSERT_EQ(trace.paths[3], manifest);
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));
}

TEST_F(EnvWindowsTest, NonManifestSyncSkipsDirectory) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const std::string log = test_dir + "/000777.log";
  SyncTrace trace;
  SyncExistingFile(env_, log, &trace);
  ASSERT_EQ(trace.steps.size(), 2u);
  ASSERT_EQ(trace.steps[0], "file-write");
  ASSERT_EQ(trace.steps[1], "file-flush");
  ASSERT_LEVELDB_OK(env_->RemoveFile(log));
}

TEST_F(EnvWindowsTest, ManifestSyncRepeatedCallsRepeatTheOrder) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const std::string manifest = test_dir + "/MANIFEST-000778";
  WritableFile* file = nullptr;
  ASSERT_LEVELDB_OK(env_->NewWritableFile(manifest, &file));
  ASSERT_LEVELDB_OK(file->Append("first"));
  SyncTrace trace;
  {
    ScopedSyncHook hook(&trace);
    ASSERT_LEVELDB_OK(file->Sync());
    ASSERT_LEVELDB_OK(file->Append("second"));
    ASSERT_LEVELDB_OK(file->Sync());
  }
  ASSERT_EQ(trace.steps.size(), 8u);
  for (int call = 0; call < 2; ++call) {
    ASSERT_EQ(trace.steps[call * 4 + 0], "dir-open");
    ASSERT_EQ(trace.steps[call * 4 + 1], "dir-flush");
    ASSERT_EQ(trace.steps[call * 4 + 2], "file-write");
    ASSERT_EQ(trace.steps[call * 4 + 3], "file-flush");
  }
  ASSERT_LEVELDB_OK(file->Close());
  delete file;
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));
}

TEST_F(EnvWindowsTest, ManifestSyncFailuresAreReturned) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const std::string manifest = test_dir + "/MANIFEST-000779";
  WritableFile* file = nullptr;
  ASSERT_LEVELDB_OK(env_->NewWritableFile(manifest, &file));
  ASSERT_LEVELDB_OK(file->Append("data"));
  const unsigned long codes[] = {ERROR_ACCESS_DENIED, ERROR_IO_DEVICE,
                                 ERROR_WRITE_FAULT, ERROR_IO_DEVICE};
  for (int fail_step = 0; fail_step < 4; ++fail_step) {
    SyncTrace trace;
    trace.fail_step = fail_step;
    trace.fail_code = codes[fail_step];
    ScopedSyncHook hook(&trace);
    ASSERT_FALSE(file->Sync().ok()) << "fail_step=" << fail_step;
  }
  ASSERT_LEVELDB_OK(file->Sync());
  ASSERT_LEVELDB_OK(file->Close());
  delete file;
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));
}

TEST_F(EnvWindowsTest, ManifestSyncFailureDoesNotLeakHandles) {
  std::string test_dir;
  ASSERT_LEVELDB_OK(env_->GetTestDirectory(&test_dir));
  const std::string manifest = test_dir + "/MANIFEST-000780";
  WritableFile* file = nullptr;
  ASSERT_LEVELDB_OK(env_->NewWritableFile(manifest, &file));
  ASSERT_LEVELDB_OK(file->Append("data"));
  DWORD before = 0;
  ASSERT_TRUE(::GetProcessHandleCount(::GetCurrentProcess(), &before) != 0);
  {
    SyncTrace trace;
    trace.fail_step = 1;  // directory flush: the directory handle is open
    trace.fail_code = ERROR_IO_DEVICE;
    ScopedSyncHook hook(&trace);
    for (int i = 0; i < 200; ++i) {
      trace.steps.clear();
      trace.paths.clear();
      EXPECT_FALSE(file->Sync().ok());
    }
  }
  DWORD after = 0;
  ASSERT_TRUE(::GetProcessHandleCount(::GetCurrentProcess(), &after) != 0);
  EXPECT_LE(after, before + 4)
      << "handle count grew from " << before << " to " << after;
  ASSERT_LEVELDB_OK(file->Sync());
  ASSERT_LEVELDB_OK(file->Close());
  delete file;
  ASSERT_LEVELDB_OK(env_->RemoveFile(manifest));
}

}  // namespace leveldb

int main(int argc, char** argv) {
  // All tests currently run with the same read-only file limits.
  leveldb::EnvWindowsTest::SetFileLimits(leveldb::kMMapLimit);
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
