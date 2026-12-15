// E39 DB-probe core-logic smoke test (no crash, no rig): validates the exact
// assumption e39-db-probe.cpp relies on - that N sync=true WriteBatches with
// deterministic keys/values are all readable after closing and reopening the
// DB, and that CompactRange does not lose any.  Uses the real libleveldb.
#include <cstdio>
#include <string>
#include "leveldb/db.h"
#include "leveldb/write_batch.h"

static std::string KeyFor(int i) { char k[32]; snprintf(k, sizeof k, "k%04d", i); return k; }
static std::string ValueFor(int i) {
  char h[64]; snprintf(h, sizeof h, "E39DB:%04d:", i);
  return std::string(h) + std::string(64, (char)('A' + (i % 26)));
}

int main(int argc, char** argv) {
  if (argc < 2) { printf("usage: e39-db-smoke <fresh-dir>\n"); return 9; }
  // Path from argv[1] (a fresh temp dir supplied by the self-test driver),
  // so the test never assumes a fixed writable home directory.
  const std::string path = std::string(argv[1]) + "/db";
  {
    leveldb::Options opt; opt.create_if_missing = true;
    leveldb::DB* db = nullptr;
    auto s = leveldb::DB::Open(opt, path, &db);
    if (!s.ok()) { printf("open1 FAIL %s\n", s.ToString().c_str()); return 1; }
    leveldb::WriteOptions wo; wo.sync = true;
    for (int i = 0; i < 12; ++i) {
      leveldb::WriteBatch b; b.Put(KeyFor(i), ValueFor(i));
      s = db->Write(wo, &b);
      if (!s.ok()) { printf("write %d FAIL %s\n", i, s.ToString().c_str()); return 2; }
    }
    leveldb::Slice a(KeyFor(0)), z(KeyFor(12));
    db->CompactRange(&a, &z);
    delete db;
  }
  {
    leveldb::Options opt; leveldb::DB* db = nullptr;
    auto s = leveldb::DB::Open(opt, path, &db);
    if (!s.ok()) { printf("open2 FAIL %s\n", s.ToString().c_str()); return 3; }
    int good = 0;
    for (int i = 0; i < 12; ++i) {
      std::string v; s = db->Get(leveldb::ReadOptions(), KeyFor(i), &v);
      if (!s.ok() || v != ValueFor(i)) { printf("get %d FAIL %s\n", i, s.ToString().c_str()); return 4; }
      ++good;
    }
    printf("DB smoke: 12/12 sync writes survived close+reopen+compact\n");
    delete db;
  }
  return 0;
}
