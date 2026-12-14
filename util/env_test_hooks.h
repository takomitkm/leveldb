// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.
//
// A deliberately small test seam for the Sync() ordering tests.  Production
// builds leave g_sync_hook null and every call below is a single predictable
// branch.  Tests set a hook to observe the order of the directory open,
// directory flush, data write and file flush, or to inject one failure at a
// chosen step.  The return value is the platform error code to report (errno
// on POSIX, GetLastError on Windows); zero means "proceed".

#ifndef STORAGE_LEVELDB_UTIL_ENV_TEST_HOOKS_H_
#define STORAGE_LEVELDB_UTIL_ENV_TEST_HOOKS_H_

#include <string>

namespace leveldb {
namespace env_internal {

enum class SyncStep {
  kDirOpen,
  kDirFlush,
  kFileWrite,
  kFileFlush,
};

using SyncHook = unsigned long (*)(SyncStep step, const std::string& path);

extern SyncHook g_sync_hook;

inline unsigned long RunSyncHook(SyncStep step, const std::string& path) {
  return g_sync_hook == nullptr ? 0 : g_sync_hook(step, path);
}

}  // namespace env_internal
}  // namespace leveldb

#endif  // STORAGE_LEVELDB_UTIL_ENV_TEST_HOOKS_H_
