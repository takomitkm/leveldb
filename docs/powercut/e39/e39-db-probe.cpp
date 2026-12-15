/*
 * e39-db-probe.cpp - E39 database-level crash probe.
 *
 * Unlike E37/E38 (which checked the file/namespace state), this probe drives
 * the REAL LevelDB database and checks, after NTFS replay, that:
 *   - DB::Open succeeds;
 *   - every WriteBatch that returned with WriteOptions.sync=true before the
 *     crash (the "acknowledged set", recorded on the external E34LOG volume)
 *     is readable;
 *   - each acknowledged value has the expected deterministic content/hash;
 *   - a reopened DB has no missing SST / WAL / CURRENT reference (a failed
 *     read of any acknowledged key is reported as a specific FAIL).
 *
 * It links the repository's own libleveldb.a (no hand-built write sequence).
 * The CLI is through the E34 SMBIOS serial string, same as the E34-E38 probes:
 *   E34ARM=<arm>;OP=db;TRIAL=<n>;MODE=immediate|recover|prep;ACK=<k>;STEP=<s>
 * The data volume (label E13SYS) holds <vol>:\e39db ; the E34LOG volume holds
 * the external manifest and the fixed-offset trigger (never the test DB dir).
 *
 * Trial: DB::Open, then write ACK ordered WriteBatch(es) with sync=true, each
 * key "kXXXX" -> a deterministic value; after the last returned write the
 * probe emits the acknowledged set to E34LOG and dirties E34TRIG; the host
 * kills QEMU.  MODE=recover reopens the DB, reads all acknowledged keys and
 * emits db_open / db_verify events with per-key results.
 *
 * Crash model: QEMU process kill + blklogwrites LAST replay + Windows NTFS
 * log replay - NOT a physical power cut.  Compiled only with E39_LINK_LEVELDB.
 */
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "leveldb/db.h"
#include "leveldb/env.h"
#include "leveldb/write_batch.h"

#ifndef E39_BUILD_ID
#define E39_BUILD_ID "UNSET"
#endif

static std::string g_event_log;
static HANDLE g_serial = INVALID_HANDLE_VALUE;

static std::string WideToUtf8(const wchar_t* w) {
  if (!w) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
  s.resize((size_t)n - 1);
  return s;
}
static std::string JsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == 0x5C) out += "\\\\";
    else if (c == 0x22) out += "\\\"";
    else if (c < 0x20 || c >= 0x7f) { char b[8]; snprintf(b, sizeof b, "\\u%04x", (unsigned)c); out += b; }
    else out += (char)c;
  }
  return out;
}
static unsigned long long NowTicks() {
  FILETIME ft; GetSystemTimePreciseAsFileTime(&ft);
  return ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}
static void Emit(const char* ev, const char* fmt, ...) {
  char body[1600];
  va_list ap; va_start(ap, fmt); vsnprintf(body, sizeof body - 1, fmt, ap); va_end(ap);
  char line[2048];
  int n = snprintf(line, sizeof line - 1, "{\"ev\":\"%s\",\"t\":%llu,%s}\r\n",
                   ev, NowTicks(), body);
  if (n > 0) g_event_log += line;
}
static void OpenSerial() {
  for (int i = 0; i < 100; ++i) {
    g_serial = CreateFileA("COM1", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (g_serial != INVALID_HANDLE_VALUE) break;
    Sleep(100);
  }
}
static std::string SmbiosField(const char* key) {
  typedef UINT(WINAPI* pGFT)(DWORD, DWORD, PVOID, UINT);
  pGFT gft = (pGFT)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetSystemFirmwareTable");
  if (!gft) return std::string();
  UINT need = gft('RSMB', 0, nullptr, 0);
  if (!need || need > (1u << 20)) return std::string();
  static BYTE buf[1 << 20];
  if (gft('RSMB', 0, buf, need) != need) return std::string();
  const char* hit = nullptr; size_t klen = strlen(key);
  for (UINT i = 0; i + klen <= need; ++i)
    if (memcmp(buf + i, key, klen) == 0) { hit = (const char*)(buf + i); break; }
  if (!hit) return std::string();
  std::string out(hit + klen);
  size_t stop = out.find(';');
  if (stop != std::string::npos) out = out.substr(0, stop);
  return out;
}
static char FindVolume(const char* label) {
  for (char c = 'C'; c <= 'Z'; ++c) {
    char root[4] = {c, ':', '\\', 0};
    char lbl[64] = {0}, fs[16] = {0};
    if (GetVolumeInformationA(root, lbl, sizeof lbl, nullptr, nullptr, nullptr,
                              fs, sizeof fs) && _stricmp(lbl, label) == 0) return c;
  }
  return 0;
}
static bool WriteExternal(const std::string& path, const std::string& data) {
  HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  size_t done = 0; bool ok = true;
  while (done < data.size()) {
    DWORD w = 0;
    if (!WriteFile(h, data.data() + done, (DWORD)(data.size() - done), &w, nullptr) || w == 0) { ok = false; break; }
    done += w;
  }
  if (ok) ok = FlushFileBuffers(h) != 0;
  CloseHandle(h);
  return ok;
}
static bool WriteTrigger(char lv, const std::string& arm, const std::string& trial,
                         unsigned long long ticks) {
  if (!lv) return false;
  std::string path = std::string(1, lv) + ":\\E34TRIG";
  HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  char buf[51]; memset(buf, ' ', sizeof buf);
  int n = snprintf(buf, sizeof buf, "E34CUT,%s,%s,%llu", arm.c_str(), trial.c_str(), ticks);
  if (n < 0) n = 0;
  if (n > (int)sizeof buf) n = (int)sizeof buf;
  DWORD w = 0;
  bool ok = WriteFile(h, buf, (DWORD)n, &w, nullptr) && w == (DWORD)n;
  FlushFileBuffers(h); CloseHandle(h);
  return ok;
}
static void WaitForCrashLoop() { for (int i = 0; i < 2000; ++i) Sleep(500); }

// FNV-1a 64 over a string (same convention as the E35-E38 probes): the guest
// reports the value's digest so the Python classifier can verify content
// WITHOUT trusting the guest's own ok flag (audit F-05).
static unsigned long long Fnv64(const std::string& s) {
  unsigned long long h = 0xcbf29ce484222325ULL;
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
  return h;
}

// Deterministic value for batch i: "E39DB:<i>:" + repeated marker char.
static std::string ValueFor(int i) {
  char head[64];
  snprintf(head, sizeof head, "E39DB:%04d:", i);
  return std::string(head) + std::string(64, (char)('A' + (i % 26)));
}
static std::string KeyFor(int i) {
  char k[32]; snprintf(k, sizeof k, "k%04d", i); return std::string(k);
}

int main() {
  OpenSerial();
  const std::string arm = SmbiosField("E34ARM=");
  const std::string mode = SmbiosField("MODE=");
  const std::string trial = SmbiosField("TRIAL=");
  const std::string ack_s = SmbiosField("ACK=");
  const std::string step_s = SmbiosField("STEP=");
  const int ack_total = ack_s.empty() ? 8 : atoi(ack_s.c_str());
  const int step = step_s.empty() ? 0 : atoi(step_s.c_str());

  char dv = FindVolume("E13SYS");
  char lv = FindVolume("E34LOG");
  if (!dv) { Emit("fatal", "\"reason\":\"no E13SYS volume\""); return 3; }
  std::string dbpath = std::string(1, dv) + ":\\e39db";

  Emit("trial_start", "\"arm\":\"%s\",\"mode\":\"%s\",\"trial\":\"%s\","
       "\"ack_total\":%d,\"step\":%d,\"build_id\":\"%s\",\"db\":\"%s\"",
       arm.c_str(), mode.c_str(), JsonEscape(trial).c_str(), ack_total, step,
       E39_BUILD_ID, JsonEscape(dbpath).c_str());
  Emit("runtime_identity", "\"build_id\":\"%s\",\"arm\":\"%s\"", E39_BUILD_ID, arm.c_str());

  if (mode == "recover") {
    leveldb::Options opt;
    leveldb::DB* db = nullptr;
    leveldb::Status s = leveldb::DB::Open(opt, dbpath, &db);
    Emit("db_open", "\"ok\":%s,\"status\":\"%s\"",
         s.ok() ? "true" : "false", JsonEscape(s.ToString()).c_str());
    if (!s.ok()) {
      WriteExternal(std::string(1, lv) + ":\\recover-db-" + trial + ".jsonl", g_event_log);
      WriteTrigger(lv, arm, trial, NowTicks());
      WaitForCrashLoop();
      return 5;
    }
    int good = 0, bad = 0;
    for (int i = 0; i < ack_total; ++i) {
      std::string value;
      leveldb::Status rs = db->Get(leveldb::ReadOptions(), KeyFor(i), &value);
      bool ok = rs.ok() && value == ValueFor(i);
      if (ok) ++good; else ++bad;
      // The digest is over the RAW READ VALUE, not over the expectation: a
      // corrupted-but-right-length value shows a different fnv and the
      // classifier FAILs the trial even though ok is true.
      Emit("db_key", "\"i\":%d,\"ok\":%s,\"status\":\"%s\",\"len\":%d,"
           "\"fnv\":\"%016llx\"",
           i, ok ? "true" : "false", JsonEscape(rs.ToString()).c_str(),
           (int)value.size(), Fnv64(value));
    }
    Emit("db_verify", "\"ack_total\":%d,\"good\":%d,\"bad\":%d,\"ok\":%s",
         ack_total, good, bad, (bad == 0) ? "true" : "false");
    delete db;
    WriteExternal(std::string(1, lv) + ":\\recover-db-" + trial + ".jsonl", g_event_log);
    WriteTrigger(lv, arm, trial, NowTicks());
    WaitForCrashLoop();
    return bad == 0 ? 0 : 6;
  }

  // Trial: fresh DB dir is provided by the baseline image (MODE=prep creates
  // an empty one).  Open, write ACK sync=true batches, optionally compact,
  // then trigger.
  leveldb::Options opt;
  opt.create_if_missing = true;
  leveldb::DB* db = nullptr;
  leveldb::Status s = leveldb::DB::Open(opt, dbpath, &db);
  if (!s.ok()) { Emit("fatal", "\"reason\":\"DB::Open failed\",\"status\":\"%s\"",
                      JsonEscape(s.ToString()).c_str()); return 4; }
  leveldb::WriteOptions wo; wo.sync = true;
  int done = 0;
  for (int i = 0; i < ack_total; ++i) {
    leveldb::WriteBatch batch;
    batch.Put(KeyFor(i), ValueFor(i));
    s = db->Write(wo, &batch);
    if (!s.ok()) break;
    ++done;
    Emit("db_ack", "\"i\":%d,\"ok\":true", i);
    // STEP selects which batch-to-batch boundary to crash at; only batches
    // with i < ack_total and a returned sync=true Write are acknowledged.
    if (step > 0 && i + 1 == step) break;
  }
  if (done > 0 && step == 0) {
    leveldb::Slice begin(KeyFor(0)), end(KeyFor(done));
    db->CompactRange(&begin, &end);  // force SST + MANIFEST + CURRENT shape
    Emit("db_compact", "\"ok\":true,\"done\":%d", done);
  }
  Emit("db_written", "\"done\":%d,\"ack_total\":%d", done, ack_total);
  bool mok = WriteExternal(std::string(1, lv) + ":\\manifest-db-" + arm +
                           "-" + trial + ".jsonl", g_event_log);
  bool tok = WriteTrigger(lv, arm, trial, NowTicks());
  Emit("cut_ready", "\"manifest\":%s,\"trigger\":%s",
       mok ? "true" : "false", tok ? "true" : "false");
  delete db;
  WaitForCrashLoop();
  return (mok && tok) ? 0 : 7;
}
