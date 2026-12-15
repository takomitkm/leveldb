/*
 * e39-probe.cpp - E39 guest probe: the seven fs-order workloads under the
 *                 E34/E35/E36/E37/E38 crash rig, with the E39 fine-grained
 *                 sync-policy matrix, the E39 strict verifier and a runtime
 *                 build-id event.
 *
 * Derived from e38-probe.cpp (frozen for E38 evidence); E38's weak Verify()
 * is replaced by VerifyStrict() driven by the generated state table, and the
 * external-channel/trigger/replay mechanics are unchanged.
 *
 *                 E34/E35/E36/E37 crash rig, driven by this repository's own
 *                 portable workload code.
 *
 * This probe is built ONLY with -DE38_LINK_LEVELDB and links libleveldb.a
 * from the same tree together with util/fs_order_workload.cc and
 * util/fs_order_windows.cc.  Nothing is hand-mirrored: the seven workload
 * state machines and the verifier are the very code the CI unit tests run on
 * Linux and Windows, and the file/directory/rename primitives are the real
 * ones (leveldb::Env / Win32), selected per arm:
 *
 *   arm  driver                        sync policy
 *   E    leveldb::Env (production)     kProduction   (Env Sync + shipped RenameFile)
 *   Z    leveldb::Env (production)     kNoSync
 *   Y    leveldb::Env (production)     kFileOnly
 *   R    raw Win32 (fs_order_windows)  kProduction   (FlushFileBuffers +
 *                                      write-through rename + target flush)
 *   D    raw Win32                     kParentDir    (file flush + parent-dir flush)
 *   O    raw Win32                     kNoSync       (control: nothing flushed)
 *
 * A trial runs steps 0..STEP-1 of workload NAME completely, then runs
 * sub-operations 0..CUT of step STEP and is killed before sub CUT+1: the
 * crash point is a (workload, step, sub) triple, and every sub-operation's
 * return is its own event line.  The step session is deliberately never
 * destroyed, so the handle a create/open sub left open is still open when
 * the VM dies - the same shape as an interrupted real call.
 *
 * Recovery boot (MODE=recover) re-opens the same directory, snapshots every
 * entry and its complete records, and runs the workload's Verify() - the
 * post-crash check is the invariant machinery, not a presence check.
 *
 * Parameters arrive through the SMBIOS system serial string (the guest has
 * neither network nor environment), exactly like the E34/E35/E37 probes:
 *   E34ARM=E;OP=fs;TRIAL=1;MODE=immediate;NAME=03;STEP=0
 * NAME is two decimal digits: workload index (0-6) and sub index (0-8).
 * MODE=prep creates and durably flushes <data>:\\e38\\w0..w6 (the seven
 * initial states); the data-disk image left behind becomes e38-base.img.
 *
 * Same crash model as E34-E37: QEMU + blklogwrites, the host kills the QEMU
 * process once the fixed-offset trigger lands, the journal is replayed to
 * the LAST FLUSH barrier, and Windows replays its own NTFS log on the
 * recovery boot.  This is a process-kill crash model, not a physical power
 * cut.
 *
 * Derived from e35-probe.cpp (frozen for E35/E37 evidence).
 */
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "leveldb/env.h"
#include "util/fs_order_workload.h"

// Compiled in via -DE39_BUILD_ID="\"<sha256-prefix>\"" at build time; the
// build wrapper derives it from the PE binary's SHA-256.  Default is a clear
// "unset" marker so a trial can never claim an identity it was not built with.
#ifndef E39_BUILD_ID
#define E39_BUILD_ID "UNSET"
#endif

static std::string g_event_log;
static HANDLE g_serial = INVALID_HANDLE_VALUE;
static bool g_immediate = false;

/* ---------------------------------------------------------------- helpers */

static std::string WideToUtf8(const wchar_t* w) {
  if (!w) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
  s.resize((size_t)n - 1);
  return s;
}

static std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return std::wstring();
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  w.resize((size_t)n - 1);
  return w;
}

static std::string JsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == 0x5C) {
      out += "\\\\";
    } else if (c == 0x22) {
      out += "\\\"";
    } else if (c < 0x20 || c >= 0x7f) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", (unsigned)c);
      out += b;
    } else {
      out += (char)c;
    }
  }
  return out;
}

static unsigned long long NowTicks() {
  FILETIME ft;
  GetSystemTimePreciseAsFileTime(&ft);
  return ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static void Emit(const char* ev, const char* fmt, ...) {
  char body[1600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(body, sizeof body - 1, fmt, ap);
  va_end(ap);
  char line[2048];
  int n = snprintf(line, sizeof line - 1,
                   "{\"ev\":\"%s\",\"t\":%llu,%s}\r\n", ev, NowTicks(), body);
  if (n <= 0) return;
  g_event_log += line;
  if (!g_immediate && g_serial != INVALID_HANDLE_VALUE) {
    DWORD w = 0;
    WriteFile(g_serial, line, (DWORD)n, &w, nullptr);
    FlushFileBuffers(g_serial);
  }
}

static void OpenSerial() {
  for (int i = 0; i < 100; ++i) {
    g_serial = CreateFileA("COM1", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (g_serial != INVALID_HANDLE_VALUE) break;
    Sleep(100);
  }
  if (g_serial == INVALID_HANDLE_VALUE) return;
  DCB dcb;
  memset(&dcb, 0, sizeof dcb);
  dcb.DCBlength = sizeof dcb;
  if (GetCommState(g_serial, &dcb)) {
    dcb.BaudRate = 115200;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    SetCommState(g_serial, &dcb);
  }
}

/* Keep the guest alive until the host kills it. */
static void WaitForCrashLoop() {
  for (int i = 0; i < 2000; ++i) Sleep(500);
}

/* ---------------------------------------------------------------- SMBIOS */

static std::string SmbiosField(const char* key) {
  typedef UINT(WINAPI* pGFT)(DWORD, DWORD, PVOID, UINT);
  pGFT gft = (pGFT)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                  "GetSystemFirmwareTable");
  if (!gft) return std::string();
  UINT need = gft('RSMB', 0, nullptr, 0);
  if (!need || need > (1u << 20)) return std::string();
  static BYTE buf[1 << 20];
  if (gft('RSMB', 0, buf, need) != need) return std::string();
  const char* hit = nullptr;
  size_t klen = strlen(key);
  for (UINT i = 0; i + klen <= need; ++i) {
    if (memcmp(buf + i, key, klen) == 0) {
      hit = (const char*)(buf + i);
      break;
    }
  }
  if (!hit) return std::string();
  std::string out(hit + klen);
  size_t stop = out.find(';');
  if (stop != std::string::npos) out = out.substr(0, stop);
  return out;
}

/* The E38 data volume is the NTFS volume labelled E13SYS (as in E35/E37). */
static char FindDataVolume() {
  for (char c = 'C'; c <= 'Z'; ++c) {
    char root[4] = {c, ':', '\\', 0};
    char lbl[64] = {0};
    char fs[16] = {0};
    if (GetVolumeInformationA(root, lbl, sizeof lbl, nullptr, nullptr, nullptr,
                              fs, sizeof fs)) {
      if (_stricmp(fs, "NTFS") == 0 && _stricmp(lbl, "E13SYS") == 0) return c;
    }
  }
  return 0;
}

static char FindManifestVolume() {
  for (char c = 'C'; c <= 'Z'; ++c) {
    char root[4] = {c, ':', '\\', 0};
    char lbl[64] = {0};
    char fs[16] = {0};
    if (GetVolumeInformationA(root, lbl, sizeof lbl, nullptr, nullptr, nullptr,
                              fs, sizeof fs)) {
      if (_stricmp(lbl, "E34LOG") == 0) return c;
    }
  }
  return 0;
}

static bool WriteExternal(const std::string& path, const std::string& data) {
  HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  size_t done = 0;
  bool ok = true;
  while (done < data.size()) {
    DWORD w = 0;
    if (!WriteFile(h, data.data() + done, (DWORD)(data.size() - done), &w,
                   nullptr) ||
        w == 0) {
      ok = false;
      break;
    }
    done += w;
  }
  if (ok) ok = FlushFileBuffers(h) != 0;
  CloseHandle(h);
  return ok;
}

static bool WriteTrigger(char lv, const std::string& arm,
                         const std::string& trial, unsigned long long ticks) {
  if (!lv) return false;
  /* E34TRIG is a pre-existing file baked into the E34LOG baseline image at a
   * fixed volume offset (3114496); the host watcher polls that offset.  Write
   * from offset 0 with OPEN_EXISTING exactly like e35-probe.cpp does - do not
   * create a new file and do not seek, or the token lands at a different
   * volume offset and the watcher times out. */
  std::string path = std::string(1, lv) + ":\\E34TRIG";
  HANDLE th = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                          nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                          nullptr);
  if (th == INVALID_HANDLE_VALUE) return false;
  char buf[51];
  memset(buf, ' ', sizeof buf);
  int n = snprintf(buf, sizeof buf, "E34CUT,%s,%s,%llu", arm.c_str(),
                   trial.c_str(), ticks);
  if (n < 0) n = 0;
  if (n > (int)sizeof buf) n = (int)sizeof buf;
  DWORD w = 0;
  bool ok = WriteFile(th, buf, (DWORD)n, &w, nullptr) && w == (DWORD)n;
  FlushFileBuffers(th);
  CloseHandle(th);
  return ok;
}

/* ---------------------------------------------------------------- drivers */

static leveldb::fs_order::FileSystem* MakeFileSystem(const std::string& arm) {
  using namespace leveldb::fs_order;
  // A group: production leveldb::Env.  B group: raw Win32 controls with
  // every sync dimension isolated (see E39-MATRIX.md).  Both are driven by
  // the repository's own adapters - no Win32 calls are hand-mirrored here.
  if (arm == "A") return NewEnvFileSystem(leveldb::Env::Default(), SyncPolicy::kProduction).release();
  if (arm == "B") return NewEnvFileSystem(leveldb::Env::Default(), SyncPolicy::kFileOnly).release();
  if (arm == "C") return NewEnvFileSystem(leveldb::Env::Default(), SyncPolicy::kNoSync).release();
  if (arm == "D") return NewWindowsFileSystem(SyncPolicy::kParentDir).release();
  if (arm == "E") return NewWindowsFileSystem(SyncPolicy::kProduction).release();
  if (arm == "F") return NewWindowsFileSystem(SyncPolicy::kWriteThroughNoTarget).release();
  if (arm == "G") return NewWindowsFileSystem(SyncPolicy::kPlainRenameTargetFlush).release();
  if (arm == "H") return NewWindowsFileSystem(SyncPolicy::kPlainRenameOnly).release();
  if (arm == "I") return NewWindowsFileSystem(SyncPolicy::kFileOnly).release();
  if (arm == "J") return NewWindowsFileSystem(SyncPolicy::kNoSync).release();
  if (arm == "K") return NewWindowsFileSystem(SyncPolicy::kExperimentalVolumeRoot).release();
  // L/M/N/O are POSIX arms: they run on the separate Linux ext4 guest path,
  // not this Windows probe.  Refuse them here rather than silently using a
  // Win32 adapter for a POSIX policy.
  return nullptr;
}

static std::string WorkloadDir(char dv, int w) {
  char d[64];
  snprintf(d, sizeof d, "%c:\\e39\\w%d", dv, w);
  return std::string(d);
}

/* Every entry of |dir| with its complete 8-byte records.  The pre-op
 * snapshot lets the classifier reject a trial that did not start from the
 * baseline state; the recovery snapshot is the evidence behind Verify. */
static void SnapshotDir(leveldb::fs_order::FileSystem* fs,
                        const std::string& dir, const char* set) {
  std::vector<std::string> names;
  leveldb::Status s = fs->ListDir(dir, &names);
  if (!s.ok()) {
    Emit(set, "\"ok\":false,\"err\":\"%s\"", JsonEscape(s.ToString()).c_str());
    return;
  }
  for (size_t i = 0; i < names.size(); ++i) {
    const std::string path = dir + "/" + names[i];
    std::vector<uint64_t> records;
    leveldb::Status rs = fs->ReadFileRecords(path, &records);
    if (!rs.ok()) {
      Emit("snapshot_bad", "\"set\":\"%s\",\"name\":\"%s\",\"err\":\"%s\"", set,
           JsonEscape(names[i]).c_str(), JsonEscape(rs.ToString()).c_str());
      continue;
    }
    std::string recs;
    for (size_t r = 0; r < records.size(); ++r) {
      char b[24];
      snprintf(b, sizeof b, "%s%llu", r ? "," : "",
               (unsigned long long)records[r]);
      recs += b;
    }
    Emit("snapshot_entry", "\"set\":\"%s\",\"name\":\"%s\",\"records\":[%s]",
         set, JsonEscape(names[i]).c_str(), recs.c_str());
  }
  Emit(set, "\"ok\":true,\"entries\":%d", (int)names.size());
}

/* ---------------------------------------------------------------- prep */

static bool RunPrep(char dv) {
  Emit("prep_start", "\"dir\":\"%c:\\\\e39\"", dv);
  std::string root = std::string(1, dv) + ":\\e39";
  CreateDirectoryW(Utf8ToWide(root).c_str(), nullptr);
  leveldb::fs_order::FileSystem* fs =
      leveldb::fs_order::NewWindowsFileSystem(leveldb::fs_order::SyncPolicy::kParentDir)
          .release();
  bool ok = true;
  for (int w = 0; w < leveldb::fs_order::kNumWorkloads; ++w) {
    const std::string dir = WorkloadDir(dv, w);
    CreateDirectoryW(Utf8ToWide(dir).c_str(), nullptr);
    leveldb::Status s =
        leveldb::fs_order::GetWorkload(w)->Prepare(dir, fs);
    if (!s.ok()) {
      ok = false;
      Emit("prep_fail", "\"workload\":%d,\"name\":\"%s\",\"err\":\"%s\"", w,
           leveldb::fs_order::WorkloadName(w),
           JsonEscape(s.ToString()).c_str());
    }
    /* Make the baseline durable: the Prepare calls already flushed file
     * content through the policy; add the directory flush and (prep-only)
     * the volume-root flush.  Trials never touch the volume root. */
    fs->SyncDir(dir);
    fs->SyncDir(root);
    char volroot[4] = {dv, ':', '\\', 0};
    HANDLE r = CreateFileA(volroot, GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                           nullptr);
    if (r != INVALID_HANDLE_VALUE) {
      FlushFileBuffers(r);
      CloseHandle(r);
    }
    SnapshotDir(fs, dir, "prep_snapshot");
    Emit("prep_workload", "\"workload\":%d,\"name\":\"%s\",\"ok\":%s", w,
         leveldb::fs_order::WorkloadName(w), s.ok() ? "true" : "false");
  }
  Emit("prep_result", "\"ok\":%s", ok ? "true" : "false");
  char lv = FindManifestVolume();
  if (lv) {
    WriteExternal(std::string(1, lv) + ":\\prep-e39.jsonl", g_event_log);
    WriteTrigger(lv, "PREP", "0", NowTicks());
  }
  return ok;
}

/* ---------------------------------------------------------------- main */

int main() {
  OpenSerial();

  const std::string arm = SmbiosField("E34ARM=");
  const std::string mode = SmbiosField("MODE=");
  const std::string trial = SmbiosField("TRIAL=");
  const std::string name = SmbiosField("NAME=");
  const std::string step_s = SmbiosField("STEP=");
  g_immediate = (mode == "immediate");

  char dv = FindDataVolume();
  if (!dv) {
    Emit("fatal", "\"reason\":\"no E13SYS data volume\"");
    return 3;
  }

  if (mode == "prep") {
    bool ok = RunPrep(dv);
    WaitForCrashLoop();
    return ok ? 0 : 5;
  }

  if (name.size() != 2) {
    Emit("fatal", "\"reason\":\"NAME must be two digits\"");
    return 3;
  }
  const int w = name[0] - '0';
  const int cut = name[1] - '0';
  if (w < 0 || w >= leveldb::fs_order::kNumWorkloads || cut < 0 || cut > 8) {
    Emit("fatal", "\"reason\":\"NAME digits out of range\"");
    return 3;
  }
  const uint64_t step =
      step_s.empty() ? 0 : (uint64_t)strtoull(step_s.c_str(), nullptr, 10);

  leveldb::fs_order::FileSystem* fs = MakeFileSystem(arm);
  leveldb::fs_order::Workload* workload = leveldb::fs_order::GetWorkload(w);
  if (fs == nullptr || workload == nullptr) {
    Emit("fatal", "\"reason\":\"unknown arm or workload\"");
    return 3;
  }
  const std::string dir = WorkloadDir(dv, w);

  if (mode == "recover") {
    Emit("recover_start", "\"arm\":\"%s\",\"workload\":%d,\"wname\":\"%s\","
         "\"dir\":\"%s\"",
         arm.c_str(), w, leveldb::fs_order::WorkloadName(w),
         JsonEscape(dir).c_str());
    SnapshotDir(fs, dir, "recover_snapshot");
    std::vector<std::string> failures;
    leveldb::Status vs = leveldb::fs_order::VerifyStrict(
        w, step, cut, dir, fs, &failures);
    std::string fbuf;
    for (size_t i = 0; i < failures.size(); ++i) {
      if (i) fbuf += "; ";
      fbuf += failures[i];
    }
    Emit("recover_verify", "\"ok\":%s,\"readable\":%s,\"failures\":\"%s\"",
         (vs.ok() && failures.empty()) ? "true" : "false",
         vs.ok() ? "true" : "false", JsonEscape(fbuf).c_str());
    char lv = FindManifestVolume();
    if (lv) {
      WriteExternal(std::string(1, lv) + ":\\recover-e39-" + arm + "-" +
                        trial + "-" + name + ".jsonl",
                    g_event_log);
      WriteTrigger(lv, arm, trial.empty() ? std::string("R") : trial,
                   NowTicks());
    }
    WaitForCrashLoop();
    return 0;
  }

  /* Trial: prove the baseline state, run the steps, cut at the chosen sub. */
  Emit("trial_start", "\"arm\":\"%s\",\"workload\":%d,\"wname\":\"%s\","
       "\"dir\":\"%s\",\"step\":%llu,\"cut\":%d,\"trial\":\"%s\","
       "\"build_id\":\"%s\"",
       arm.c_str(), w, leveldb::fs_order::WorkloadName(w),
       JsonEscape(dir).c_str(), (unsigned long long)step, cut,
       JsonEscape(trial).c_str(), E39_BUILD_ID);
  // E39 runtime identity (audit B3): the guest announces its own build-id on
  // every boot.  It is compiled in from the same source as the ISO binary, so
  // the classifier can bind the observed trial to a specific build rather
  // than inferring identity from the trigger token shape.  The PE SHA-256 is
  // recorded out-of-band in build.provenance.json (the guest cannot hash its
  // own mapped image reliably on WinPE).
  Emit("runtime_identity", "\"build_id\":\"%s\",\"arm\":\"%s\"",
       E39_BUILD_ID, arm.c_str());
  {
    HANDLE probe = CreateFileW(
        Utf8ToWide(dir).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (probe == INVALID_HANDLE_VALUE) {
      Emit("fatal", "\"reason\":\"target directory missing; trial invalid\"");
      return 3;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    unsigned long long dir_record = 0;
    if (GetFileInformationByHandle(probe, &fi)) {
      dir_record = ((unsigned long long)fi.nFileIndexHigh << 32) |
                   fi.nFileIndexLow;
    }
    CloseHandle(probe);
    Emit("dir_info", "\"dir_record\":%llu", dir_record);
  }
  SnapshotDir(fs, dir, "pre_snapshot");

  leveldb::fs_order::Runner runner(fs, workload, dir);
  for (uint64_t k = 0; k < step; ++k) {
    leveldb::Status s = runner.Step(k);
    Emit("setup_step", "\"step\":%llu,\"ok\":%s,\"err\":\"%s\"",
         (unsigned long long)k, s.ok() ? "true" : "false",
         JsonEscape(s.ToString()).c_str());
    if (!s.ok()) {
      Emit("fatal", "\"reason\":\"setup step failed\"");
      return 6;
    }
  }

  leveldb::fs_order::StepSession* session =
      workload->BeginStep(fs, dir, step);
  const int subs = session->NumSubs();
  Emit("sub_plan", "\"subs\":%d,\"cut\":%d", subs, cut);
  if (cut >= subs) {
    Emit("fatal", "\"reason\":\"cut beyond the step's sub-operations\"");
    return 3;
  }
  bool op_ok = true;
  for (int i = 0; i <= cut; ++i) {
    leveldb::Status s = session->Run(i);
    Emit("sub_end", "\"sub\":%d,\"name\":\"%s\",\"ok\":%s,\"err\":\"%s\"", i,
         session->SubName(i), s.ok() ? "true" : "false",
         JsonEscape(s.ToString()).c_str());
    if (!s.ok()) op_ok = false;
  }
  /* The session is intentionally leaked: its handle stays open across the
   * crash, matching an interrupted operation. */
  Emit("op_end", "\"status\":\"%s\"", op_ok ? "ok" : "sub-failed");

  char lv = FindManifestVolume();
  std::string tname = trial.empty() ? std::string("1") : trial;
  /* The full event log (through op_end) must be durable on the E34LOG volume
   * BEFORE the trigger is dirtied; the host kills the VM on the trigger. */
  bool mok =
      lv && WriteExternal(std::string(1, lv) + ":\\manifest-e39-" + arm + "-" +
                              tname + "-" + name + ".jsonl",
                          g_event_log);
  bool tok_ok = WriteTrigger(lv, arm, tname, NowTicks());
  Emit("cut_ready", "\"arm\":\"%s\",\"manifest\":%s,\"trigger\":%s",
       arm.c_str(), mok ? "true" : "false", tok_ok ? "true" : "false");
  if (!mok || !tok_ok) {
    Emit("fatal", "\"reason\":\"immediate trigger failed\"");
  }
  WaitForCrashLoop();
  return 0;
}
