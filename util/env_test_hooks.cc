// Copyright (c) 2026 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#include "util/env_test_hooks.h"

namespace leveldb {
namespace env_internal {

SyncHook g_sync_hook = nullptr;

}  // namespace env_internal
}  // namespace leveldb
