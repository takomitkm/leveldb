// e39-posix-probe.cpp - E39 POSIX (Linux ext4) guest probe for arms L-O.
//
// Same workload/verifier machinery as the Windows probe (this repository's
// own util/fs_order_*.cc), but the external evidence channel is the filesystem
// instead of the E34LOG volume: the host mounts the guest's evidence partition
// or reads it over the E11-style SSH channel.  The crash trigger is a marker
// file on a SEPARATE filesystem (never the tested one).
//
//   argv: <mode> <arm> <workload> <cut> <step> <trial> <data-dir> <evt-dir>
//   mode: prep | immediate | recover
//
// Build (linked, like the Windows probe):
//   g++ -std=c++17 -O2 -DE39_BUILD_ID='"<id>"' -I. -Iinclude \
//       -DLEVELDB_PLATFORM_POSIX=1 e39-posix-probe.cpp \
//       util/fs_order_workload.cc util/fs_order_posix.cc libleveldb.a \
//       -lcrc32c -lsnappy -lzstd -lpthread -o e39posixprobe
//
// Crash model (when wired into a Linux guest rig): host kills QEMU after the
// trigger file appears; blklogwrites journal replayed to LAST; ext4 replays
// its own journal on recovery boot.  Not a physical power cut.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

#include "leveldb/env.h"
#include "util/fs_order_workload.h"

#ifndef E39_BUILD_ID
#define E39_BUILD_ID "UNSET"
#endif

namespace {

std::string g_event_log;

unsigned long long NowTicks() {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (unsigned long long)ts.tv_sec * 10000000ULL + ts.tv_nsec / 100;
}

void Emit(const char* ev, const char* fmt, ...) {
  char body[1600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(body, sizeof body - 1, fmt, ap);
  va_end(ap);
  char line[2048];
  int n = snprintf(line, sizeof line - 1,
                   "{\"ev\":\"%s\",\"t\":%llu,%s}\n", ev, NowTicks(), body);
  if (n > 0) g_event_log += line;
}

std::string JsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    else if (c < 0x20 || c >= 0x7f) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", (unsigned)c);
      out += b;
      continue;
    }
    out += (char)c;
  }
  return out;
}

leveldb::fs_order::FileSystem* MakeFileSystem(const std::string& arm,
                                              leveldb::fs_order::PosixSyncMode mode) {
  using namespace leveldb::fs_order;
  if (arm == "L") return NewPosixFileSystem(SyncPolicy::kParentDir, mode).release();
  if (arm == "M") return NewPosixFileSystem(SyncPolicy::kParentDir, PosixSyncMode::kFdatasync).release();
  if (arm == "N") return NewPosixFileSystem(SyncPolicy::kFileOnly, mode).release();
  if (arm == "O") return NewPosixFileSystem(SyncPolicy::kNoSync, mode).release();
  return nullptr;
}

std::string WorkloadDir(const std::string& base, int w) {
  return base + "/w" + std::to_string(w);
}

void SnapshotDir(leveldb::fs_order::FileSystem* fs, const std::string& dir,
                 const char* set) {
  std::vector<std::string> names;
  leveldb::Status s = fs->ListDir(dir, &names);
  if (!s.ok()) {
    Emit(set, "\"ok\":false,\"err\":\"%s\"", JsonEscape(s.ToString()).c_str());
    return;
  }
  for (const std::string& name : names) {
    std::vector<uint64_t> records;
    leveldb::Status rs = fs->ReadFileRecords(dir + "/" + name, &records);
    if (!rs.ok()) {
      Emit("snapshot_bad", "\"set\":\"%s\",\"name\":\"%s\",\"err\":\"%s\"",
           set, JsonEscape(name).c_str(), JsonEscape(rs.ToString()).c_str());
      continue;
    }
    std::string recs;
    for (size_t i = 0; i < records.size(); ++i) {
      char b[24];
      snprintf(b, sizeof b, "%s%llu", i ? "," : "", (unsigned long long)records[i]);
      recs += b;
    }
    Emit("snapshot_entry", "\"set\":\"%s\",\"name\":\"%s\",\"records\":[%s]",
         set, JsonEscape(name).c_str(), recs.c_str());
  }
  Emit(set, "\"ok\":true,\"entries\":%d", (int)names.size());
}

bool WriteExternal(const std::string& path, const std::string& data) {
  FILE* f = fopen(path.c_str(), "w");
  if (!f) return false;
  size_t done = fwrite(data.data(), 1, data.size(), f);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  return done == data.size();
}

bool WriteTrigger(const std::string& evt_dir, const std::string& arm,
                  const std::string& trial) {
  return WriteExternal(evt_dir + "/E39TRIG-" + arm + "-" + trial,
                       "E34CUT," + arm + "," + trial + "," +
                           std::to_string(NowTicks()));
}

void WaitForCrashLoop() {
  for (int i = 0; i < 2000; ++i) {
    struct timespec ts = {0, 500 * 1000 * 1000};
    nanosleep(&ts, nullptr);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 8) {
    fprintf(stderr,
            "usage: %s <mode> <arm> <workload> <cut> <step> <trial> "
            "<data-dir> <evt-dir>\n", argv[0]);
    return 9;
  }
  const std::string mode = argv[1];
  const std::string arm = argv[2];
  const int w = atoi(argv[3]);
  const int cut = atoi(argv[4]);
  const uint64_t step = strtoull(argv[5], nullptr, 10);
  const std::string trial = argv[6];
  const std::string data_dir = argv[7];
  const std::string evt_dir = argv[8];
  const auto mode_used = leveldb::fs_order::PosixSyncMode::kFsync;

  leveldb::fs_order::FileSystem* fs = MakeFileSystem(arm, mode_used);
  if (fs == nullptr || w < 0 || w >= leveldb::fs_order::kNumWorkloads) {
    Emit("fatal", "\"reason\":\"unknown arm or workload\"");
    fprintf(stderr, "unknown arm or workload\n");
    return 3;
  }
  const std::string dir = WorkloadDir(data_dir, w);
  Emit("trial_start", "\"arm\":\"%s\",\"workload\":%d,\"wname\":\"%s\","
       "\"dir\":\"%s\",\"step\":%llu,\"cut\":%d,\"trial\":\"%s\",\"build_id\":\"%s\"",
       arm.c_str(), w, leveldb::fs_order::WorkloadName(w),
       JsonEscape(dir).c_str(), (unsigned long long)step, cut,
       JsonEscape(trial).c_str(), E39_BUILD_ID);
  Emit("runtime_identity", "\"build_id\":\"%s\",\"arm\":\"%s\"",
       E39_BUILD_ID, arm.c_str());

  if (mode == "prep") {
    Emit("prep_start", "\"dir\":\"%s\"", JsonEscape(data_dir).c_str());
    for (int i = 0; i < leveldb::fs_order::kNumWorkloads; ++i) {
      std::string wd = WorkloadDir(data_dir, i);
      leveldb::Env::Default()->CreateDir(wd);
      leveldb::Status s = leveldb::fs_order::GetWorkload(i)->Prepare(wd, fs);
      fs->SyncDir(wd);
      SnapshotDir(fs, wd, "prep_snapshot");
      Emit("prep_workload", "\"workload\":%d,\"ok\":%s", i,
           s.ok() ? "true" : "false");
    }
    Emit("prep_result", "\"ok\":true");
    WriteExternal(evt_dir + "/prep-e39.jsonl", g_event_log);
    WriteTrigger(evt_dir, "PREP", trial);
    WaitForCrashLoop();
    return 0;
  }

  if (mode == "recover") {
    Emit("recover_start", "\"arm\":\"%s\",\"workload\":%d,\"dir\":\"%s\"",
         arm.c_str(), w, JsonEscape(dir).c_str());
    SnapshotDir(fs, dir, "recover_snapshot");
    std::vector<std::string> failures;
    leveldb::Status vs = leveldb::fs_order::VerifyStrict(w, step, cut, dir, fs,
                                                         &failures);
    std::string fbuf;
    for (size_t i = 0; i < failures.size(); ++i) {
      if (i) fbuf += "; ";
      fbuf += failures[i];
    }
    Emit("recover_verify", "\"ok\":%s,\"readable\":%s,\"failures\":\"%s\"",
         (vs.ok() && failures.empty()) ? "true" : "false",
         vs.ok() ? "true" : "false", JsonEscape(fbuf).c_str());
    WriteExternal(evt_dir + "/recover-e39-" + arm + "-" + trial + ".jsonl",
                  g_event_log);
    WriteTrigger(evt_dir, arm, trial);
    WaitForCrashLoop();
    return 0;
  }

  // immediate: run steps, cut at the chosen sub, write evidence, trigger.
  {
    SnapshotDir(fs, dir, "pre_snapshot");
    leveldb::fs_order::Runner runner(fs, leveldb::fs_order::GetWorkload(w), dir);
    for (uint64_t k = 0; k < step; ++k) {
      leveldb::Status s = runner.Step(k);
      Emit("setup_step", "\"step\":%llu,\"ok\":%s",
           (unsigned long long)k, s.ok() ? "true" : "false");
      if (!s.ok()) return 6;
    }
    leveldb::fs_order::StepSession* session =
        leveldb::fs_order::GetWorkload(w)->BeginStep(fs, dir, step);
    Emit("sub_plan", "\"subs\":%d,\"cut\":%d", session->NumSubs(), cut);
    if (cut >= session->NumSubs()) {
      Emit("fatal", "\"reason\":\"cut beyond subs\"");
      return 3;
    }
    bool op_ok = true;
    for (int i = 0; i <= cut; ++i) {
      leveldb::Status s = session->Run(i);
      Emit("sub_end", "\"sub\":%d,\"name\":\"%s\",\"ok\":%s,\"err\":\"%s\"",
           i, session->SubName(i), s.ok() ? "true" : "false",
           JsonEscape(s.ToString()).c_str());
      if (!s.ok()) op_ok = false;
    }
    Emit("op_end", "\"status\":\"%s\"", op_ok ? "ok" : "sub-failed");
    // Session deliberately leaked: an open handle stays open across the kill.
  }
  WriteExternal(evt_dir + "/manifest-e39-" + arm + "-" + trial + "-" +
                    std::to_string(w) + std::to_string(cut) + ".jsonl",
                g_event_log);
  WriteTrigger(evt_dir, arm, trial);
  Emit("cut_ready", "\"ok\":true");
  WaitForCrashLoop();
  return 0;
}
