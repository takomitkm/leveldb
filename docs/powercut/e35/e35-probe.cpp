/*
 * e35-probe.cpp - E35 guest probe: LevelDB's three commit steps (SST sync,
 *                MANIFEST append+sync, CURRENT temp+sync+rename) under the
 *                same external-channel and immediate-trigger harness as E34.
 *
 * Build (Windows, MSVC):
 *   cl /nologo /EHsc /W3 /O2 e35-probe.cpp /Fe35probe.exe ws2_32.lib
 * Build (Windows, MinGW):
 *   g++ -O2 -std=c++17 e35-probe.cpp -o e35probe.exe -lws2_32
 *
 * Derived from e34-probe.cpp (which stays frozen for E34's evidence).  New
 * operations:
 *   OP=sst      alias of the E34 create path: create + write PAYLOAD bytes of
 *               'E'.  Arms A/S0 (no flush) / B/S1 (FlushFileBuffers(file)).
 *   OP=append   append PAYLOAD bytes of 'R' to an EXISTING file (the
 *               MANIFEST).  Arms A/M0 (no flush) / M2 (production shape of
 *               this branch's MANIFEST Sync(), call for call: the parent
 *               directory flushed with the GENERIC_WRITE handle of
 *               SyncDirIfManifest(), then the data write, then the file
 *               flush; no volume root.  OP=sst with arm M2 is the same
 *               sequence for a brand-new file.) / M/M1
 *               (three-step control:
 *               parent-dir flush + volume-root flush + FlushFileBuffers(file);
 *               the volume-root step is not in the E36 branch's shipped
 *               Sync(); GitHub main after PR #4 still has it).
 *   OP=publish  write CONTENT+"\n" to <NAME>.tmp, FlushFileBuffers(temp)
 *               (this is WriteStringToFileSync), close, then rename to NAME
 *               (CURRENT).  Arms:
 *                 A  plain MoveFileExW(REPLACE_EXISTING), no later flush
 *                 B  plain rename, then FlushFileBuffers(CURRENT)
 *                 W  MoveFileExW(REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)
 *                 C3 same as W (shipped write-through alone)
 *                 C4 production shape: W + reopen target GENERIC_WRITE
 *                    with production sharing flags + FlushFileBuffers(target)
 *
 * E37 linked build (g++ -DE37_LINK_LEVELDB e35-probe.cpp libleveldb.a):
 *   OP=lsync   arm L1.  The production MANIFEST Sync() done by this
 *              repository's own Windows env: NAME=2 appends to the existing
 *              MANIFEST-000002 (NewAppendableFile), NAME=3 creates
 *              MANIFEST-000003 (NewWritableFile); then Append, Sync, Close.
 *   OP=lpub    arm L2.  The production CURRENT publication: NAME=CURRENT
 *              calls leveldb::SetCurrentFile() itself; another NAME makes
 *              the same two calls publish a brand-new name.
 *   OP=lcommit arm L3.  One full production commit shape, back to back:
 *              NewWritableFile(MANIFEST-000003) -> Append(4096 'E') ->
 *              Sync() (the real WindowsWritableFile::Sync()) -> Close() ->
 *              leveldb::SetCurrentFile(env, dir, 3).  Recovery checks BOTH
 *              files: the new MANIFEST must carry the full 4096-byte record
 *              and CURRENT must name MANIFEST-000003.
 *   These linked ops mirror nothing; the arms above (C4, M2) are hand-mirrored
 *   and are kept for comparison with E35/E36.
 *
 * Recovery mode additionally reports a content signature (FNV-1a over the
 * file, size, hex tail) so the classifier can tell "old content", "new
 * content" and "torn content" apart - presence alone is not enough for E35.
 *
 * In the WinPE guest (the E14/E17 rig) there is no environment and no
 * network, so the trial parameters come from the SMBIOS system serial string
 * ("E34ARM=S1;OP=sst;REL=e35/db;TRIAL=1"), exactly like the E17 probe
 * reads "E17ARM=<n>;REPS=<r>".  The data volume is the NTFS volume labelled
 * E13SYS.  REL is a path under that volume (forward slashes accepted).
 *
 * Configuration from the environment (used when there is no SMBIOS, e.g. in
 * the CI rehearsal):
 *   E34_DIR       target directory (on the test volume)
 *   E35_REL       target directory relative to the data volume
 *   E34_ARM       A|B|C|F|I|K|M|W
 *   E34_OP        create|append|publish|sst|rename|delete
 *   E34_NAME      unique file name for this trial
 *   E34_PAYLOAD   payload bytes to write
 *   E35_CONTENT   publish content (default MANIFEST-000003)
 *   E34_CTRL_HOST controller host (default 127.0.0.1)
 *   E34_CTRL_PORT controller port
 *   E34_VOLUME    volume letter for the root-flush control arm
 *   E34_DONE      optional host-side file the probe touches when the trial is
 *                 over (rehearsal mode only; never on the test volume)
 *
 * Every event goes over the TCP channel to the host controller, which keeps
 * its own log.  The probe never writes a manifest to the test volume.
 *
 * After the candidate flush returns, the probe reports the result and then
 * blocks, so the controller can cut the power at the configured moment.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef E37_LINK_LEVELDB
/* E37 linked build only (see the E37 ops below): the guest program calls this
 * repository's own Windows env instead of mirroring its Win32 calls.  The CI
 * and rehearsal builds leave E37_LINK_LEVELDB undefined and get the plain
 * probe. */
#include "db/filename.h"
#include "leveldb/env.h"

namespace leveldb {
// Defined in db/filename.cc; SetCurrentFile() uses it, no header exports it.
Status WriteStringToFileSync(Env* env, const Slice& data,
                             const std::string& fname);
}  // namespace leveldb
#endif

#pragma comment(lib, "ws2_32.lib")

namespace {

SOCKET g_sock = INVALID_SOCKET;

void EnvOr(const char* name, const char* dflt, std::string* out) {
  char buf[512];
  DWORD n = GetEnvironmentVariableA(name, buf, (DWORD)sizeof buf);
  if (n == 0 || n >= sizeof buf) {
    *out = dflt;
  } else {
    out->assign(buf, n);
  }
}

bool ConnectController() {
  std::string host, port;
  EnvOr("E34_CTRL_HOST", "127.0.0.1", &host);
  EnvOr("E34_CTRL_PORT", "45000", &port);

  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;

  struct addrinfo hints;
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;

  struct addrinfo* res = nullptr;
  if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0) return false;

  for (struct addrinfo* p = res; p; p = p->ai_next) {
    SOCKET s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (s == INVALID_SOCKET) continue;
    if (connect(s, p->ai_addr, (int)p->ai_addrlen) == 0) {
      g_sock = s;
      break;
    }
    closesocket(s);
  }
  freeaddrinfo(res);
  return g_sock != INVALID_SOCKET;
}

void SendAll(const char* data, size_t len) {
  size_t done = 0;
  while (done < len) {
    int n = send(g_sock, data + done, (int)(len - done), 0);
    if (n <= 0) return;
    done += (size_t)n;
  }
}

/* Minimal JSON string escaping: paths and file names from the environment
 * can contain backslashes and quotes, which must not break the event line. */
std::string JsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == 0x5C) {              /* backslash */
      out += "\\\\";
    } else if (c == 0x22) {       /* quote */
      out += "\\\"";
    } else if (c == 0x0A) {       /* newline */
      out += "\\n";
    } else if (c == 0x0D) {       /* carriage return */
      out += "\\r";
    } else if (c == 0x09) {       /* tab */
      out += "\\t";
    } else if (c < 0x20) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", (unsigned)c);
      out += b;
    } else {
      out += (char)c;
    }
  }
  return out;
}

/* ---------------------------------------------------------------- SMBIOS */
/* The E17 rig passes its arm through the SMBIOS system serial string; the
 * E34 probe does the same with "E34ARM=<arm>;OP=<op>;TOPO=<topology>". */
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
    if (memcmp(buf + i, key, klen) == 0) { hit = (const char*)(buf + i); break; }
  }
  if (!hit) return std::string();
  std::string out(hit + klen);
  size_t stop = out.find(';');
  if (stop != std::string::npos) out = out.substr(0, stop);
  return out;
}

/* --------------------------------------------------------- data volume */
/* The rig's data disk carries the NTFS volume labelled E13SYS. */
static char FindDataVolume() {
  for (char c = 'C'; c <= 'Z'; ++c) {
    char root[4] = {c, ':', '\\', 0};
    char lbl[64] = {0};
    char fs[16] = {0};
    if (GetVolumeInformationA(root, lbl, sizeof lbl, nullptr, nullptr,
                              nullptr, fs, sizeof fs)) {
      if (_stricmp(fs, "NTFS") == 0 && _stricmp(lbl, "E13SYS") == 0) return c;
    }
  }
  return 0;
}

/* The manifest lives on its own small volume (label E34LOG), never on the
 * tested volume: a manifest write there would add an index entry to the very
 * directory tree being measured.  The host polls the volume image for the
 * E34DONE marker and cuts the power. */
static char FindManifestVolume() {
  for (char c = 'C'; c <= 'Z'; ++c) {
    char root[4] = {c, ':', '\\', 0};
    char lbl[64] = {0};
    char fs[16] = {0};
    if (GetVolumeInformationA(root, lbl, sizeof lbl, nullptr, nullptr,
                              nullptr, fs, sizeof fs)) {
      if (_stricmp(lbl, "E34LOG") == 0) return c;
    }
  }
  return 0;
}

/* ------------------------------------------------------- serial channel */
static HANDLE g_serial = INVALID_HANDLE_VALUE;

static void OpenSerial() {
  /* serial.sys is present in this WinPE image, but the 16550 may not be up
   * yet when winpeshl starts us, so retry instead of giving up on the first
   * attempt (the earlier harness opened once and then silently wrote nowhere
   * for 120 trials). */
  for (int i = 0; i < 100; ++i) {
    g_serial = CreateFileA("COM1", GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           0, nullptr);
    if (g_serial != INVALID_HANDLE_VALUE) break;
    Sleep(100);
  }
  if (g_serial == INVALID_HANDLE_VALUE) return;
  /* A raw-handle open ships with baud 0; without an explicit DCB the
   * WriteFile calls fail silently.  115200/8N1 keeps the trigger token's
   * transmission time in the millisecond range. */
  DCB dcb;
  memset(&dcb, 0, sizeof dcb);
  dcb.DCBlength = sizeof dcb;
  if (GetCommState(g_serial, &dcb)) {
    dcb.BaudRate = 115200;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fInX = FALSE;
    dcb.fOutX = FALSE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    SetCommState(g_serial, &dcb);
  }
}

static void SerialWrite(const char* data, size_t len) {
  if (g_serial == INVALID_HANDLE_VALUE) return;
  DWORD w = 0;
  WriteFile(g_serial, data, (DWORD)len, &w, nullptr);
  FlushFileBuffers(g_serial);
}

/* One JSON line per event.  The controller stores it verbatim. */
std::string g_event_log;

/* Immediate-crash mode (E34.1).  The serial line is then reserved for the
 * short trigger token: every extra byte there delays the power cut by its
 * transmission time, so the full event lines go only to the manifest and to
 * the TCP channel. */
bool g_immediate = false;

void Emit(const char* ev, const char* fmt, ...) {
  char body[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(body, sizeof body - 1, fmt, ap);
  va_end(ap);

  FILETIME ft;
  GetSystemTimePreciseAsFileTime(&ft);
  unsigned long long ticks =
      ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;

  char line[2048];
  int n = snprintf(line, sizeof line - 1,
                   "{\"ev\":\"%s\",\"t\":%llu,\"tid\":%lu,\"pid\":%lu,%s}\r\n",
                   ev, ticks, GetCurrentThreadId(), GetCurrentProcessId(), body);
  if (n <= 0) return;
  g_event_log += line;
  if (!g_immediate) {
    SerialWrite(line, (size_t)n); /* COM1 channel (the QEMU rig) */
  }
  if (g_sock != INVALID_SOCKET) {
    SendAll(line, (size_t)n);   /* TCP channel (CI rehearsal) */
  }
}

/* Write the accumulated event log to the E34LOG volume with WRITE_THROUGH so
 * it is durable before anything tells the host to cut the power. */
static bool WriteManifest(char lv, const std::string& arm,
                          const std::string& op, const std::string& name) {
  if (!lv) return false;
  char mdir[8] = {lv, ':', '\\', 0};
  CreateDirectoryA(mdir, nullptr);
  std::string mpath = std::string(1, lv) + ":\\manifest-" + arm + "-" + op +
                      "-" + name + ".jsonl";
  HANDLE mh = CreateFileA(mpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                          nullptr, CREATE_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                          nullptr);
  if (mh == INVALID_HANDLE_VALUE) return false;
  DWORD w = 0;
  bool ok = WriteFile(mh, g_event_log.data(),
                      (DWORD)g_event_log.size(), &w, nullptr) &&
            w == (DWORD)g_event_log.size();
  FlushFileBuffers(mh);
  CloseHandle(mh);
  return ok;
}

/* The E34.1 trigger: a file pre-allocated once inside the volume image and
 * overwritten in place at offset 0 -- no truncation, so the cluster never
 * moves and the host can poll one fixed byte offset in the image.  The old
 * E34DONE poll cost 0-6 s; this costs the host's poll interval. */
static bool WriteTrigger(char lv, const std::string& arm,
                         const std::string& trial, unsigned long long ticks) {
  if (!lv) return false;
  std::string tpath = std::string(1, lv) + ":\\E34TRIG";
  HANDLE th = CreateFileA(tpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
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

std::string WideToUtf8(const wchar_t* w) {
  if (!w) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
  s.resize((size_t)n - 1);
  return s;
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return std::wstring();
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  w.resize((size_t)n - 1);
  return w;
}

bool WriteAll(HANDLE h, const char* buf, DWORD len) {
  DWORD done = 0;
  while (done < len) {
    DWORD n = 0;
    if (!WriteFile(h, buf + done, len - done, &n, nullptr)) return false;
    if (n == 0) break;
    done += n;
  }
  return done == len;
}

HANDLE OpenDirectory(const std::wstring& path) {
  return CreateFileW(path.c_str(), GENERIC_READ | FILE_APPEND_DATA,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

/* Arm M2 mirrors the production MANIFEST Sync() of util/env_windows.cc call
 * for call, so it must not reuse OpenDirectory() above: production's
 * SyncDirIfManifest() opens the parent directory with GENERIC_WRITE (and
 * share-all, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS), not with
 * GENERIC_READ | FILE_APPEND_DATA.  Production order is
 *   SyncDirIfManifest() -> FlushBuffer() -> FlushFileBuffers(file),
 * i.e. the directory is flushed BEFORE the buffered record is written.  The
 * M2 arm therefore flushes the directory here (before the data write) and
 * CandidateFlush() then only flushes the file.  There is no volume-root
 * flush anywhere in the arm. */
static bool g_m2_dir_ok = false;
static DWORD g_m2_dir_err = 0;

static void PreSyncForM2(const std::string& arm, const std::wstring& dir) {
  g_m2_dir_ok = false;
  g_m2_dir_err = 0;
  if (arm != "M2") return;
  HANDLE d = CreateFileW(dir.c_str(), GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                         nullptr);
  if (d == INVALID_HANDLE_VALUE) {
    g_m2_dir_err = GetLastError();
  } else {
    g_m2_dir_ok = FlushFileBuffers(d) != 0;
    g_m2_dir_err = g_m2_dir_ok ? 0 : GetLastError();
    CloseHandle(d);
  }
  Emit("presync_dir",
       "\"arm\":\"M2\",\"dir_ok\":%s,\"dir_err\":%lu",
       g_m2_dir_ok ? "true" : "false", g_m2_dir_err);
}

/* The $I30:$INDEX_ALLOCATION stream.  E33.1 found that this needs
 * FILE_FLAG_BACKUP_SEMANTICS; without it the open fails with
 * ERROR_ACCESS_DENIED. */
HANDLE OpenIndexStream(const std::wstring& dir) {
  std::wstring path = dir + L":$I30:$INDEX_ALLOCATION";
  return CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

std::string FileIdentity(HANDLE h) {
  BY_HANDLE_FILE_INFORMATION fi;
  if (h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h, &fi)) {
    return "\"file_record\":0";
  }
  unsigned long long idx =
      ((unsigned long long)fi.nFileIndexHigh << 32) | fi.nFileIndexLow;
  char buf[128];
  snprintf(buf, sizeof buf, "\"file_record\":%llu", idx);
  return buf;
}

/* Content signature: size, FNV-1a 64 over the whole file, and the last up to
 * 32 bytes in hex.  E35 has to tell "old content", "new content" and "torn
 * content" apart; a presence check cannot. */
void FileSignature(const std::wstring& path, unsigned long long* size_out,
                   unsigned long long* fnv_out, std::string* tail_hex) {
  *size_out = 0;
  *fnv_out = 0;
  tail_hex->clear();
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  LARGE_INTEGER li;
  if (GetFileSizeEx(h, &li)) *size_out = (unsigned long long)li.QuadPart;
  unsigned long long fnv = 0xcbf29ce484222325ULL;
  std::string tail;
  char buf[1 << 16];
  DWORD n = 0;
  while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) {
    for (DWORD i = 0; i < n; ++i) {
      fnv ^= (unsigned char)buf[i];
      fnv *= 1099511628211ULL;
    }
    tail.append(buf, n);
    if (tail.size() > 32) tail.erase(0, tail.size() - 32);
  }
  CloseHandle(h);
  *fnv_out = fnv;
  static const char* kHex = "0123456789abcdef";
  for (size_t i = 0; i < tail.size(); ++i) {
    unsigned char c = (unsigned char)tail[i];
    tail_hex->push_back(kHex[c >> 4]);
    tail_hex->push_back(kHex[c & 0x0f]);
  }
}

/* The candidate flush for this arm.  Returns the API status text. */
std::string CandidateFlush(const std::string& arm, const std::wstring& dir,
                           HANDLE file_handle) {
  char buf[256];
  DWORD err;
  if (arm == "A" || arm == "S0" || arm == "M0" || arm == "C1") {
    snprintf(buf, sizeof buf, "\"status\":\"no-flush\",\"ok\":true");
    return buf;
  }
  if (arm == "B" || arm == "S1" || arm == "C2" || arm == "C4") {
    BOOL ok = FlushFileBuffers(file_handle);
    err = ok ? 0 : GetLastError();
    snprintf(buf, sizeof buf, "\"status\":\"win32-file\",\"ok\":%s,\"err\":%lu",
             ok ? "true" : "false", err);
    return buf;
  }
  if (arm == "C") {
    HANDLE d = OpenDirectory(dir);
    if (d == INVALID_HANDLE_VALUE) {
      snprintf(buf, sizeof buf,
               "\"status\":\"win32-dir\",\"ok\":false,\"err\":%lu", GetLastError());
      return buf;
    }
    BOOL ok = FlushFileBuffers(d);
    err = ok ? 0 : GetLastError();
    CloseHandle(d);
    snprintf(buf, sizeof buf, "\"status\":\"win32-dir\",\"ok\":%s,\"err\":%lu",
             ok ? "true" : "false", err);
    return buf;
  }
  if (arm == "F" || arm == "I") {
    HANDLE s = OpenIndexStream(dir);
    if (s == INVALID_HANDLE_VALUE) {
      snprintf(buf, sizeof buf,
               "\"status\":\"i30-stream\",\"ok\":false,\"err\":%lu", GetLastError());
      return buf;
    }
    if (arm == "F") {
      BOOL ok = FlushFileBuffers(s);
      err = ok ? 0 : GetLastError();
      CloseHandle(s);
      snprintf(buf, sizeof buf, "\"status\":\"win32-i30\",\"ok\":%s,\"err\":%lu",
               ok ? "true" : "false", err);
      return buf;
    }
    /* arm I: NtFlushBuffersFileEx(flags = 8, FLUSH_AND_PURGE) */
    typedef LONG(WINAPI* NtFlushBuffersFileEx_t)(HANDLE, ULONG, PVOID, ULONG,
                                                 void*);
    static NtFlushBuffersFileEx_t fn =
        (NtFlushBuffersFileEx_t)GetProcAddress(
            GetModuleHandleA("ntdll.dll"), "NtFlushBuffersFileEx");
    if (!fn) {
      CloseHandle(s);
      snprintf(buf, sizeof buf,
               "\"status\":\"ntex-i30-8\",\"ok\":false,\"err\":0");
      return buf;
    }
    unsigned char iosb[16];
    memset(iosb, 0, sizeof iosb);
    LONG st = fn(s, 8, nullptr, 0, iosb);
    CloseHandle(s);
    snprintf(buf, sizeof buf,
             "\"status\":\"ntex-i30-8\",\"ok\":%s,\"ntstatus\":\"0x%08lX\"",
             (st >= 0) ? "true" : "false", (unsigned long)(st & 0xFFFFFFFF));
    return buf;
  }
  if (arm == "K") {
    /* Volume root: the E26-withdrawn control, kept as a control only. */
    std::string vol;
    EnvOr("E34_VOLUME", "D:", &vol);
    std::wstring root = Utf8ToWide(vol) + L"\\";
    HANDLE r = OpenDirectory(root);
    if (r == INVALID_HANDLE_VALUE) {
      snprintf(buf, sizeof buf,
               "\"status\":\"win32-root\",\"ok\":false,\"err\":%lu", GetLastError());
      return buf;
    }
    BOOL ok = FlushFileBuffers(r);
    err = ok ? 0 : GetLastError();
    CloseHandle(r);
    snprintf(buf, sizeof buf, "\"status\":\"win32-root\",\"ok\":%s,\"err\":%lu",
             ok ? "true" : "false", err);
    return buf;
  }
  if (arm == "M2") {
    /* E37 MANIFEST production shape, second half of Sync(): the parent
     * directory was flushed by PreSyncForM2() before the data was written
     * (production order), so only the file flush is left.  NO volume-root
     * flush.  Mirrors util/env_windows.cc SyncDirIfManifest() +
     * FlushBuffer() + FlushFileBuffers(handle_) on this branch. */
    BOOL fok = FlushFileBuffers(file_handle);
    err = fok ? 0 : GetLastError();
    snprintf(buf, sizeof buf,
             "\"dir_ok\":%s,\"dir_err\":%lu,"
             "\"status\":\"win32-manifest-production\",\"ok\":%s,\"err\":%lu",
             g_m2_dir_ok ? "true" : "false", g_m2_dir_err,
             (g_m2_dir_ok && fok) ? "true" : "false", err);
    return buf;
  }
  if (arm == "M" || arm == "M1") {
    /* E35/E36 three-step Sync control: parent-dir flush, volume-root flush,
     * then FlushFileBuffers(file).  This is a superset of the shipped
     * util/env_windows.cc Sync() on this E36 branch, which is parent-dir
     * flush + FlushBuffer + file flush: the volume-root step was withdrawn
     * here (E26; a non-elevated user cannot open a volume root with
     * GENERIC_WRITE). GitHub main after PR #4 still has the root step.
     * E17/E21 found the parent-dir flush carries no metadata writeback and
     * the volume-root flush is the one that does, so all three steps are
     * reported separately. */
    char steps[192];
    int n = 0;
    DWORD derr = 0, rerr = 0;
    bool dok = false, rok = false, fok = false;
    HANDLE d = OpenDirectory(dir);
    if (d == INVALID_HANDLE_VALUE) {
      derr = GetLastError();
    } else {
      dok = FlushFileBuffers(d) != 0;
      derr = dok ? 0 : GetLastError();
      CloseHandle(d);
    }
    n += snprintf(steps + n, sizeof steps - (size_t)n,
                  "\"dir_ok\":%s,\"dir_err\":%lu,", dok ? "true" : "false", derr);
    std::wstring root;
    if (dir.size() >= 2 && dir[1] == L':') root = dir.substr(0, 3);
    if (!root.empty()) {
      HANDLE r = OpenDirectory(root);
      if (r == INVALID_HANDLE_VALUE) {
        rerr = GetLastError();
      } else {
        rok = FlushFileBuffers(r) != 0;
        rerr = rok ? 0 : GetLastError();
        CloseHandle(r);
      }
    }
    n += snprintf(steps + n, sizeof steps - (size_t)n,
                  "\"root_ok\":%s,\"root_err\":%lu,", rok ? "true" : "false", rerr);
    fok = FlushFileBuffers(file_handle) != 0;
    err = fok ? 0 : GetLastError();
    snprintf(buf, sizeof buf,
             "%s\"status\":\"win32-manifest\",\"ok\":%s,\"err\":%lu",
             steps, (dok && rok && fok) ? "true" : "false", err);
    return buf;
  }
  if (arm == "W" || arm == "C3") {
    /* The write-through was requested on the rename itself; no later flush. */
    snprintf(buf, sizeof buf, "\"status\":\"no-flush-write-through\",\"ok\":true");
    return buf;
  }
  snprintf(buf, sizeof buf, "\"status\":\"unknown-arm\",\"ok\":false,\"err\":0");
  return buf;
}

/* Keep the channel open so the controller knows the guest is alive. */
void WaitForCrash(int seconds) {
  for (int i = 0; i < seconds * 2; i++) {
    Sleep(500);
    char ping[64];
    int n = snprintf(ping, sizeof ping, "{\"ev\":\"wait\",\"t\":0}\r\n");
    if (n > 0) SendAll(ping, (size_t)n);
  }
}

/* Create the trial file with a known payload (and flush it), so the
 * rename/delete workloads start from a durable, initialised source. */
HANDLE MakeSourceFile(const std::wstring& path, DWORD payload,
                       const char* tag) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
  std::string blob(payload, 'E');
  if (payload) WriteAll(h, blob.data(), payload);
  (void)tag;
  FlushFileBuffers(h);
  return h;
}

}  // namespace

int main() {
  std::string dir, arm, op, name, payload_s, done_path, vol;
  std::string content;
  EnvOr("E34_DIR", "", &dir);
  EnvOr("E34_ARM", "", &arm);
  EnvOr("E34_OP", "", &op);
  EnvOr("E34_NAME", "", &name);
  EnvOr("E34_PAYLOAD", "4096", &payload_s);
  EnvOr("E34_DONE", "", &done_path);
  EnvOr("E34_VOLUME", "", &vol);
  EnvOr("E35_CONTENT", "MANIFEST-000003", &content);

  /* The QEMU rig passes the trial parameters through SMBIOS; the CI rehearsal
   * uses the environment.  SMBIOS wins when both are present. */
  std::string sb_arm = SmbiosField("E34ARM=");
  std::string sb_op = SmbiosField("OP=");
  std::string sb_topo = SmbiosField("TOPO=");
  std::string sb_trial = SmbiosField("TRIAL=");
  std::string sb_mode = SmbiosField("MODE=");
  std::string sb_rel = SmbiosField("REL=");
  std::string sb_name = SmbiosField("NAME=");
  std::string sb_content = SmbiosField("CONTENT=");
  g_immediate = (sb_mode == "immediate");
  if (!sb_arm.empty()) arm = sb_arm;
  if (!sb_op.empty()) op = sb_op;
  if (!sb_name.empty()) name = sb_name;
  if (!sb_content.empty()) content = sb_content;
  std::string rel = sb_rel;
  if (rel.empty()) EnvOr("E35_REL", "", &rel);
  if (arm.empty()) arm = "A";
  if (op.empty()) op = "create";
  /* Defaults keep the SMBIOS serial string short (see the name derivation
   * below): the E35 ops always live in /e35/db. */
  if (rel.empty() && (op == "sst" || op == "append" || op == "publish" ||
                      op == "prep" || op == "lsync" || op == "lpub" ||
                      op == "lcommit")) {
    rel = "e35/db";
  }
  if (op == "prep" && name.empty()) name = "prep";

  OpenSerial();

  /* The data volume is the NTFS volume labelled E13SYS (the rig's disk). */
  std::string topo = sb_topo.empty() ? std::string("large") : sb_topo;
  char dv = FindDataVolume();
  if (dir.empty()) {
    if (!dv) {
      Emit("fatal", "\"reason\":\"no E13SYS data volume\"");
      return 3;
    }
    char d[256];
    if (!rel.empty()) {
      std::string r = rel;
      for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] == '/') r[i] = '\\';
      }
      snprintf(d, sizeof d, "%c:\\%s", dv, r.c_str());
    } else {
      snprintf(d, sizeof d, "%c:\\e34\\%s", dv,
               topo == "small" ? "small" : "large");
    }
    dir = d;
    /* The target directory is pre-baked in the baseline disk and is NOT
     * created here: creating it would add an index entry to the very
     * directory tree under measurement.  If it is missing, the trial is
     * invalid.  MODE=prep is the exception: its job is to create the
     * directory that later trials copy, so the check does not apply. */
    if (sb_mode != "prep") {
      HANDLE probe = OpenDirectory(Utf8ToWide(dir));
      if (probe == INVALID_HANDLE_VALUE) {
        Emit("fatal", "\"reason\":\"target directory missing; trial invalid\"");
        return 3;
      }
      CloseHandle(probe);
    }
  }
  if (name.empty()) {
    std::string trial = sb_trial.empty() ? std::string("1") : sb_trial;
    /* E35 op names are fixed targets; deriving them keeps the SMBIOS serial
     * string short (it is capped near 64 bytes, and a truncated string would
     * silently drop MODE=immediate). */
    if (op == "sst") {
      name = "000003.sst";
    } else if (op == "append") {
      name = "MANIFEST-000002";
    } else if (op == "publish") {
      name = "CURRENT";
    } else {
      name = "e34_" + arm + "_" + op + "_" + trial + ".bin";
    }
  }
#ifdef E37_LINK_LEVELDB
  /* The linked ops take a one-character target code where needed so the
   * SMBIOS serial string stays short: lsync "2"/"3", lcommit "C". */
  std::string lsync_code;
  if (op == "lsync") {
    lsync_code = name;
    name = (lsync_code == "3") ? "MANIFEST-000003" : "MANIFEST-000002";
  }
  if (op == "lcommit") {
    name = "MANIFEST-000003";  /* both files are inspected in recovery */
  }
#endif
  if (vol.empty()) {
    vol = std::string(1, dv ? dv : 'D') + ":";
  }

  /* The TCP controller is optional: the QEMU guest has no network, and the
   * COM1 and manifest channels carry the evidence there. */
  if (!ConnectController()) {
    Emit("note", "\"reason\":\"no TCP controller; using COM1 and the "
         "manifest file\"");
  }

  std::wstring wdir = Utf8ToWide(dir);
  std::wstring wname = Utf8ToWide(name);
  std::wstring wpath = wdir + L"\\" + wname;
  DWORD payload = (DWORD)strtoul(payload_s.c_str(), nullptr, 10);

  /* E35 baseline preparation (MODE=prep): create the database directory and
   * the previous state every trial starts from - a MANIFEST-000002 and a
   * CURRENT that points at it - then flush the directory and the volume root
   * so the baseline itself is durable.  Run once on a copy of the E34
   * baseline image; that copy becomes the E35 baseline. */
  if (sb_mode == "prep") {
    Emit("prep_start", "\"dir\":\"%s\"", JsonEscape(dir).c_str());
    std::wstring parent = wdir;
    size_t cut = parent.find_last_of(L"\\/");
    if (cut != std::wstring::npos) {
      parent = parent.substr(0, cut);
      if (!parent.empty() && parent.back() != L':') CreateDirectoryW(parent.c_str(), nullptr);
    }
    CreateDirectoryW(wdir.c_str(), nullptr);
    /* temp name is CURRENT.tmp; CURRENT only ever exists through a rename */
    DeleteFileW((wdir + L"\\CURRENT").c_str());
    DeleteFileW((wdir + L"\\CURRENT.tmp").c_str());
    const char* kManifest = "MANIFEST-000002";
    const char* kOldCurrent = "MANIFEST-000002\n";
    bool ok = true;
    {
      std::wstring mp = wdir + L"\\" + Utf8ToWide(kManifest);
      HANDLE mh = CreateFileW(mp.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
      if (mh == INVALID_HANDLE_VALUE) {
        ok = false;
      } else {
        std::string body = "E35-SEED-MANIFEST-000002\n";
        ok = WriteAll(mh, body.data(), (DWORD)body.size());
        if (!FlushFileBuffers(mh)) ok = false;
        CloseHandle(mh);
      }
    }
    {
      std::wstring tp = wdir + L"\\CURRENT.tmp";
      std::wstring cp = wdir + L"\\CURRENT";
      HANDLE th = CreateFileW(tp.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
      if (th == INVALID_HANDLE_VALUE) {
        ok = false;
      } else {
        ok = WriteAll(th, kOldCurrent, (DWORD)strlen(kOldCurrent)) && ok;
        if (!FlushFileBuffers(th)) ok = false;
        CloseHandle(th);
        if (!MoveFileExW(tp.c_str(), cp.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
          ok = false;
        }
      }
    }
    {
      /* Make the baseline namespace durable: parent dir + volume root. */
      HANDLE cp = CreateFileW((wdir + L"\\CURRENT").c_str(),
                              GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      std::string st = CandidateFlush("M", wdir, cp);
      if (cp != INVALID_HANDLE_VALUE) CloseHandle(cp);
      Emit("prep_flush", "%s", st.c_str());
    }
    unsigned long long msz = 0, mfnv = 0, csz = 0, cfnv = 0;
    std::string mtail, ctail;
    FileSignature(wdir + L"\\" + Utf8ToWide(kManifest), &msz, &mfnv, &mtail);
    FileSignature(wdir + L"\\CURRENT", &csz, &cfnv, &ctail);
    Emit("prep_result",
         "\"ok\":%s,\"manifest_size\":%llu,\"manifest_sig\":\"%016llx\","
         "\"current_size\":%llu,\"current_sig\":\"%016llx\",\"current_tail\":\"%s\"",
         ok ? "true" : "false", msz, mfnv, csz, cfnv, ctail.c_str());
    /* Record the prep manifest on the external volume, then stop the guest
     * through the same fixed-offset trigger the trials use. */
    {
      char lv = FindManifestVolume();
      if (lv) {
        std::string mpath = std::string(1, lv) + ":\\prep-" + arm + "-" + name + ".jsonl";
        HANDLE mh = CreateFileA(mpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                                nullptr);
        if (mh != INVALID_HANDLE_VALUE) {
          DWORD w = 0;
          WriteFile(mh, g_event_log.data(), (DWORD)g_event_log.size(), &w, nullptr);
          FlushFileBuffers(mh);
          CloseHandle(mh);
        }
      }
    }
    FILETIME pt;
    GetSystemTimePreciseAsFileTime(&pt);
    unsigned long long pticks =
        ((unsigned long long)pt.dwHighDateTime << 32) | pt.dwLowDateTime;
    WriteTrigger(FindManifestVolume(), arm, sb_trial.empty() ? "prep" : sb_trial,
                 pticks);
    WaitForCrash(600);
    closesocket(g_sock);
    WSACleanup();
    return ok ? 0 : 5;
  }

  /* Recovery mode: the guest boots on the CRASHED volume, Windows performs
   * its own NTFS log replay when the volume is mounted, and the probe then
   * reports the recovered namespace over the external channel.  This is the
   * E34-PLAN section 10 procedure; the probe must not repair anything. */
  if (sb_mode == "recover") {
    Emit("recover_start", "\"dir\":\"%s\",\"expect\":\"%s\"",
         JsonEscape(dir).c_str(), JsonEscape(name).c_str());
    HANDLE d = OpenDirectory(wdir);
    if (d == INVALID_HANDLE_VALUE) {
      Emit("recover_result", "\"ok\":false,\"err\":%lu,\"present\":false",
           GetLastError());
    } else {
      WIN32_FIND_DATAW fd;
      HANDLE find = FindFirstFileW((wdir + L"\\*").c_str(), &fd);
      int count = 0;
      int present = 0;
      while (find != INVALID_HANDLE_VALUE) {
        std::wstring wn = fd.cFileName;
        if (wn != L"." && wn != L"..") {
          count++;
          if (wn == wname) present = 1;
          std::string n8 = WideToUtf8(wn.c_str());
          Emit("recover_entry", "\"name\":\"%s\",\"size\":%lu,\"dir\":%d",
               JsonEscape(n8).c_str(), (unsigned long)fd.nFileSizeLow,
               (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0);
        }
        if (!FindNextFileW(find, &fd)) break;
      }
      if (find != INVALID_HANDLE_VALUE) FindClose(find);
      /* Read the content back, if the file is there.  E35 compares the
       * signature with the old and the new content, so a torn file is
       * visible instead of counting as "present". */
      unsigned long long fsize = 0;
      unsigned long long ffnv = 0;
      std::string ftail;
      FileSignature(wpath, &fsize, &ffnv, &ftail);
#ifdef E37_LINK_LEVELDB
      /* L3 checks the *pair*: the new MANIFEST's content and the name CURRENT
       * actually points at after replay (not just that CURRENT exists). */
      if (op == "lcommit") {
        std::wstring cw = wdir + L"\\CURRENT";
        unsigned long long csz = 0, cfnv = 0;
        std::string ctail;
        FileSignature(cw, &csz, &cfnv, &ctail);
        Emit("recover_pair",
             "\"manifest_size\":%llu,\"manifest_sig\":\"%016llx\","
             "\"current_size\":%llu,\"current_sig\":\"%016llx\","
             "\"current_tail\":\"%s\"",
             fsize, ffnv, csz, cfnv, ctail.c_str());
      }
#endif
      Emit("recover_result",
           "\"ok\":true,\"present\":%d,\"entries\":%d,\"size\":%llu,"
           "\"sig\":\"%016llx\",\"tail\":\"%s\"",
           present ? 1 : 0, count, fsize, ffnv, ftail.c_str());
      CloseHandle(d);
    }
    /* Write the recovery manifest to the external volume and stop. */
    {
      std::string manifest = g_event_log;
      char lv = FindManifestVolume();
      if (lv) {
        std::string mpath = std::string(1, lv) + ":\\recover-" + arm + "-" +
                            op + "-" + name + ".jsonl";
        HANDLE mh = CreateFileA(mpath.c_str(), GENERIC_WRITE,
                                FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                                nullptr);
        if (mh != INVALID_HANDLE_VALUE) {
          DWORD w = 0;
          WriteFile(mh, manifest.data(), (DWORD)manifest.size(), &w, nullptr);
          FlushFileBuffers(mh);
          CloseHandle(mh);
        }
        std::string dpath = std::string(1, lv) + ":\\E34DONE";
        HANDLE dh = CreateFileA(dpath.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                                nullptr);
        if (dh != INVALID_HANDLE_VALUE) {
          const char* tag = "E34DONE";
          DWORD w = 0;
          WriteFile(dh, tag, (DWORD)strlen(tag), &w, nullptr);
          FlushFileBuffers(dh);
          CloseHandle(dh);
        }
      }
      /* E34.1: the recovery guest uses the same fixed-offset trigger so the
       * host can stop it deterministically once the listing is recorded.
       * Unconditional: MODE=recover means g_immediate is false, but the
       * runner still uses the trigger watcher for this phase. */
      {
        FILETIME rf;
        GetSystemTimePreciseAsFileTime(&rf);
        unsigned long long rticks =
            ((unsigned long long)rf.dwHighDateTime << 32) | rf.dwLowDateTime;
        WriteTrigger(FindManifestVolume(), arm,
                     sb_trial.empty() ? std::string("R") : sb_trial, rticks);
      }
      Emit("E34DONE", "\"arm\":\"%s\",\"op\":\"%s\"", arm.c_str(),
           op.c_str());
    }
    WaitForCrash(120);
    closesocket(g_sock);
    WSACleanup();
    return 0;
  }

  Emit("trial_start",
       "\"arm\":\"%s\",\"op\":\"%s\",\"name\":\"%s\",\"dir\":\"%s\",\"payload\":%lu",
       arm.c_str(), op.c_str(), JsonEscape(name).c_str(),
       JsonEscape(dir).c_str(), payload);

  {
    HANDLE d = OpenDirectory(wdir);
    if (d != INVALID_HANDLE_VALUE) {
      BY_HANDLE_FILE_INFORMATION fi;
      if (GetFileInformationByHandle(d, &fi)) {
        unsigned long long idx =
            ((unsigned long long)fi.nFileIndexHigh << 32) | fi.nFileIndexLow;
        Emit("dir_info", "\"dir_record\":%llu,\"vol_serial\":%lu", idx,
             fi.dwVolumeSerialNumber);
      } else {
        Emit("dir_info", "\"dir_record\":0,\"err\":%lu", GetLastError());
      }
      CloseHandle(d);
    } else {
      Emit("dir_info", "\"dir_record\":0,\"err\":%lu", GetLastError());
    }
  }

  std::string op_status = "ok";
  DWORD op_err = 0;
  std::string final_name = name;

  if (op == "create" || op == "sst") {
    Emit("op_start", "\"op\":\"create\"");
    HANDLE h = INVALID_HANDLE_VALUE;
    if (arm == "M2") {
      /* Production NewWritableFile(): GENERIC_WRITE, exclusive, CREATE_ALWAYS. */
      h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, nullptr);
    } else {
      h = CreateFileW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) {
      op_err = GetLastError();
      op_status = "create-failed";
      Emit("op_end", "\"op\":\"create\",\"status\":\"%s\",\"err\":%lu",
           op_status.c_str(), op_err);
    } else {
      /* M2 follows the production Sync() order: the parent-directory flush
       * comes before the data write (which stands in for FlushBuffer()). */
      PreSyncForM2(arm, wdir);
      std::string blob(payload, 'E');
      if (payload) WriteAll(h, blob.data(), payload);
      /* Do NOT flush the file here: arm A is the no-candidate-flush control
       * and arm B is defined as FlushFileBuffers(target file).  An
       * unconditional file-level flush would make arm A identical to arm B. */
      std::string ident = FileIdentity(h);
      Emit("op_end", "\"op\":\"create\",\"status\":\"ok\",%s,\"final_name\":\"%s\"",
           ident.c_str(), JsonEscape(final_name).c_str());
      Emit("flush_start", "\"arm\":\"%s\"", arm.c_str());
      std::string st = CandidateFlush(arm, wdir, h);
      Emit("flush_end", "\"arm\":\"%s\",%s", arm.c_str(), st.c_str());
      CloseHandle(h);
    }
  } else if (op == "append") {
    /* E35-B: append one record to the EXISTING MANIFEST.  The file itself is
     * durable on the baseline image, so only the appended record is under
     * test. */
    Emit("op_start", "\"op\":\"append\"");
    HANDLE h = INVALID_HANDLE_VALUE;
    if (arm == "M2") {
      /* Production NewAppendableFile(): FILE_APPEND_DATA, exclusive,
       * OPEN_ALWAYS. */
      h = CreateFileW(wpath.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, nullptr);
    } else {
      h = CreateFileW(wpath.c_str(), GENERIC_READ | FILE_APPEND_DATA,
                      FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) {
      op_err = GetLastError();
      op_status = "append-open-failed";
      Emit("op_end", "\"op\":\"append\",\"status\":\"%s\",\"err\":%lu",
           op_status.c_str(), op_err);
    } else {
      /* M2 follows the production Sync() order: the parent-directory flush
       * comes before the data write (which stands in for FlushBuffer()). */
      PreSyncForM2(arm, wdir);
      LARGE_INTEGER li;
      unsigned long long old_size = 0;
      if (GetFileSizeEx(h, &li)) old_size = (unsigned long long)li.QuadPart;
      std::string blob(payload, 'R');
      bool wrote = payload == 0 || WriteAll(h, blob.data(), payload);
      std::string ident = FileIdentity(h);
      if (!wrote) {
        op_err = GetLastError();
        op_status = "append-write-failed";
        Emit("op_end", "\"op\":\"append\",\"status\":\"%s\",\"err\":%lu",
             op_status.c_str(), op_err);
      } else {
        Emit("op_end", "\"op\":\"append\",\"status\":\"ok\",%s,"
             "\"old_size\":%llu,\"final_name\":\"%s\"",
             ident.c_str(), old_size, JsonEscape(final_name).c_str());
        Emit("flush_start", "\"arm\":\"%s\"", arm.c_str());
        std::string st = CandidateFlush(arm, wdir, h);
        Emit("flush_end", "\"arm\":\"%s\",%s", arm.c_str(), st.c_str());
      }
      CloseHandle(h);
    }
  } else if (op == "publish") {
    /* E35-C: WriteStringToFileSync(temp) then RenameFile(temp, CURRENT).
     * The temp flush is unconditional (LevelDB always syncs the temp file);
     * the arm only changes what follows the rename. */
    std::wstring wtmp = wpath + L".tmp";
    Emit("op_start", "\"op\":\"publish\",\"content\":\"%s\"",
         JsonEscape(content).c_str());
    HANDLE h = CreateFileW(wtmp.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    bool wrote = false;
    if (h == INVALID_HANDLE_VALUE) {
      op_err = GetLastError();
      op_status = "temp-create-failed";
    } else {
      std::string blob = content + "\n";
      wrote = WriteAll(h, blob.data(), (DWORD)blob.size());
      BOOL fok = FlushFileBuffers(h);   /* WriteStringToFileSync */
      if (!fok) {
        op_err = GetLastError();
        wrote = false;
      }
      CloseHandle(h);
    }
    if (!wrote) {
      Emit("op_end", "\"op\":\"publish\",\"status\":\"%s\",\"err\":%lu",
           op_status == "ok" ? "temp-write-failed" : op_status.c_str(), op_err);
    } else {
      DWORD flags = MOVEFILE_REPLACE_EXISTING;
      if (arm == "W" || arm == "C3" || arm == "C4") {
        flags |= MOVEFILE_WRITE_THROUGH;
      }
      BOOL rok = MoveFileExW(wtmp.c_str(), wpath.c_str(), flags);
      if (!rok) {
        op_err = GetLastError();
        op_status = "rename-failed";
        Emit("op_end", "\"op\":\"publish\",\"status\":\"%s\",\"err\":%lu",
             op_status.c_str(), op_err);
      } else {
        Emit("op_end", "\"op\":\"publish\",\"status\":\"ok\","
             "\"rename_flags\":%lu,\"final_name\":\"%s\"",
             (unsigned long)flags, JsonEscape(final_name).c_str());
        HANDLE th = INVALID_HANDLE_VALUE;
        if (arm == "B" || arm == "M" || arm == "M1" || arm == "C2") {
          /* These arms flush a file handle; the temp handle is closed, so
           * open the file the rename just published. */
          th = CreateFileW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        } else if (arm == "C4") {
          /* Exact production shape: write-through rename followed by the
           * GENERIC_WRITE reopen and file flush used by RenameFile(). */
          th = CreateFileW(wpath.c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE |
                               FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS,
                           nullptr);
        }
        Emit("flush_start", "\"arm\":\"%s\"", arm.c_str());
        std::string st = CandidateFlush(
            arm, wdir, th != INVALID_HANDLE_VALUE ? th : h);
        Emit("flush_end", "\"arm\":\"%s\",%s", arm.c_str(), st.c_str());
        if (th != INVALID_HANDLE_VALUE) CloseHandle(th);
      }
    }
  } else if (op == "rename") {
    /* The source must exist and be durable before the rename. */
    std::wstring wsrc = wdir + L"\\" + Utf8ToWide(name);
    std::wstring wdst = wdir + L"\\" + Utf8ToWide(name + ".ren");
    final_name = name + ".ren";
    HANDLE src = MakeSourceFile(wsrc, payload, "rename-src");
    Emit("op_start", "\"op\":\"rename\",\"src\":\"%s\"",
         JsonEscape(name).c_str());
    BOOL ok = MoveFileExW(wsrc.c_str(), wdst.c_str(), 0);
    if (!ok) {
      op_err = GetLastError();
      op_status = "rename-failed";
      Emit("op_end", "\"op\":\"rename\",\"status\":\"%s\",\"err\":%lu",
           op_status.c_str(), op_err);
    } else {
      /* The handle opened before the rename still refers to the file. */
      std::string ident = FileIdentity(src);
      Emit("op_end", "\"op\":\"rename\",\"status\":\"ok\",%s,\"final_name\":\"%s\"",
           ident.c_str(), JsonEscape(final_name).c_str());
      Emit("flush_start", "\"arm\":\"%s\"", arm.c_str());
      std::string st = CandidateFlush(arm, wdir, src);
      Emit("flush_end", "\"arm\":\"%s\",%s", arm.c_str(), st.c_str());
    }
    if (src != INVALID_HANDLE_VALUE) CloseHandle(src);
  } else if (op == "delete") {
    HANDLE target = MakeSourceFile(wpath, payload, "delete-tgt");
    Emit("op_start", "\"op\":\"delete\"");
    BOOL ok = DeleteFileW(wpath.c_str());
    if (!ok) {
      op_err = GetLastError();
      op_status = "delete-failed";
      Emit("op_end", "\"op\":\"delete\",\"status\":\"%s\",\"err\":%lu",
           op_status.c_str(), op_err);
    } else {
      std::string ident = FileIdentity(target);
      Emit("op_end", "\"op\":\"delete\",\"status\":\"ok\",%s,\"final_name\":\"%s\"",
           ident.c_str(), JsonEscape(final_name).c_str());
      Emit("flush_start", "\"arm\":\"%s\"", arm.c_str());
      std::string st = CandidateFlush(arm, wdir, target);
      Emit("flush_end", "\"arm\":\"%s\",%s", arm.c_str(), st.c_str());
    }
    if (target != INVALID_HANDLE_VALUE) CloseHandle(target);
#ifdef E37_LINK_LEVELDB
  } else if (op == "lsync") {
    /* E37 linked arm L1: the production MANIFEST Sync(), performed by this
     * repository's own Windows env (util/env_windows.cc).  Nothing is
     * mirrored here - NewWritableFile / NewAppendableFile, Append, Sync and
     * Close are LevelDB's calls, in LevelDB's order.  Sync() is the step
     * under test; its Status is the flush result. */
    leveldb::Env* env = leveldb::Env::Default();
    const std::string npath = dir + "/" + name;
    const bool is_new = lsync_code == "3";
    /* Baseline facts for the classifier: the append target must be the
     * 25-byte seed MANIFEST-000002, the new-file target must not exist. */
    unsigned long long old_size = 0;
    BOOL existed = FALSE;
    {
      HANDLE h = CreateFileW(wpath.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER li;
        existed = TRUE;
        if (GetFileSizeEx(h, &li)) old_size = (unsigned long long)li.QuadPart;
        CloseHandle(h);
      }
    }
    Emit("op_start",
         "\"op\":\"lsync\",\"target\":\"%s\",\"payload\":%lu,"
         "\"existed\":%s,\"old_size\":%llu",
         JsonEscape(name).c_str(), payload, existed ? "true" : "false", old_size);
    leveldb::WritableFile* file = nullptr;
    leveldb::Status s = is_new ? env->NewWritableFile(npath, &file)
                               : env->NewAppendableFile(npath, &file);
    if (!s.ok()) {
      op_status = "leveldb-open-failed";
      Emit("op_end", "\"op\":\"lsync\",\"status\":\"%s\",\"text\":\"%s\"",
           op_status.c_str(), JsonEscape(s.ToString()).c_str());
    } else {
      s = file->Append(std::string(payload, is_new ? 'E' : 'R'));
      if (!s.ok()) {
        op_status = "leveldb-append-failed";
        Emit("op_end", "\"op\":\"lsync\",\"status\":\"%s\",\"text\":\"%s\"",
             op_status.c_str(), JsonEscape(s.ToString()).c_str());
      } else {
        Emit("op_end", "\"op\":\"lsync\",\"status\":\"ok\",\"final_name\":\"%s\"",
             JsonEscape(final_name).c_str());
        Emit("flush_start", "\"arm\":\"%s\",\"op\":\"lsync\"", arm.c_str());
        s = file->Sync();
        Emit("flush_end",
             "\"arm\":\"%s\",\"op\":\"lsync\",\"status\":\"leveldb-Sync\","
             "\"ok\":%s,\"text\":\"%s\"",
             arm.c_str(), s.ok() ? "true" : "false",
             JsonEscape(s.ToString()).c_str());
      }
      leveldb::Status c = file->Close();
      if (!c.ok()) {
        Emit("note", "\"reason\":\"Close failed\",\"text\":\"%s\"",
             JsonEscape(c.ToString()).c_str());
      }
      delete file;
    }
  } else if (op == "lpub") {
    /* E37 linked arm L2: the production CURRENT publication.  For CURRENT
     * this is leveldb::SetCurrentFile() itself (write MANIFEST-000003\n to
     * 000003.dbtmp with WriteStringToFileSync, then RenameFile to CURRENT).
     * For another NAME it is the same two calls from SetCurrentFile's body
     * with the brand-new target.  Nothing is mirrored. */
    leveldb::Env* env = leveldb::Env::Default();
    unsigned long long old_size = 0;
    BOOL existed = FALSE;
    {
      HANDLE h = CreateFileW(wpath.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER li;
        existed = TRUE;
        if (GetFileSizeEx(h, &li)) old_size = (unsigned long long)li.QuadPart;
        CloseHandle(h);
      }
    }
    Emit("op_start",
         "\"op\":\"lpub\",\"content\":\"MANIFEST-000003\",\"target\":\"%s\","
         "\"existed\":%s,\"old_size\":%llu",
         JsonEscape(name).c_str(), existed ? "true" : "false", old_size);
    leveldb::Status s;
    if (name == "CURRENT") {
      s = leveldb::SetCurrentFile(env, dir, 3);
    } else {
      const std::string tmp = leveldb::TempFileName(dir, 3);
      s = leveldb::WriteStringToFileSync(env, "MANIFEST-000003\n", tmp);
      if (s.ok()) s = env->RenameFile(tmp, dir + "/" + name);
    }
    if (!s.ok()) op_status = "leveldb-publish-failed";
    Emit("op_end", "\"op\":\"lpub\",\"status\":\"%s\",\"text\":\"%s\"",
         (s.ok() ? "ok" : op_status.c_str()), JsonEscape(s.ToString()).c_str());
    Emit("flush_start", "\"arm\":\"%s\",\"op\":\"lpub\"", arm.c_str());
    Emit("flush_end",
         "\"arm\":\"%s\",\"op\":\"lpub\",\"status\":\"leveldb-publish\","
         "\"ok\":%s,\"final_name\":\"%s\"",
         arm.c_str(), s.ok() ? "true" : "false",
         JsonEscape(final_name).c_str());
  } else if (op == "lcommit") {
    /* E37 linked arm L3: one full production commit shape, back to back,
     * with nothing between the two steps except SetCurrentFile's own work.
     * The cut happens after the second step returns. */
    leveldb::Env* env = leveldb::Env::Default();
    const std::string mpath = dir + "/MANIFEST-000003";
    Emit("op_start", "\"op\":\"lcommit\",\"manifest\":\"MANIFEST-000003\","
         "\"payload\":%lu", payload);
    leveldb::WritableFile* file = nullptr;
    leveldb::Status s = env->NewWritableFile(mpath, &file);
    if (s.ok()) s = file->Append(std::string(payload, 'E'));
    if (s.ok()) s = file->Sync();
    if (s.ok()) s = file->Close();
    delete file;
    Emit("sync_end", "\"op\":\"lcommit\",\"status\":\"leveldb-Sync\","
         "\"ok\":%s,\"text\":\"%s\"",
         s.ok() ? "true" : "false", JsonEscape(s.ToString()).c_str());
    if (s.ok()) s = leveldb::SetCurrentFile(env, dir, 3);
    if (!s.ok()) op_status = "leveldb-commit-failed";
    Emit("op_end", "\"op\":\"lcommit\",\"status\":\"%s\",\"text\":\"%s\"",
         (s.ok() ? "ok" : op_status.c_str()), JsonEscape(s.ToString()).c_str());
    Emit("flush_start", "\"arm\":\"%s\",\"op\":\"lcommit\"", arm.c_str());
    Emit("flush_end",
         "\"arm\":\"%s\",\"op\":\"lcommit\",\"status\":\"leveldb-commit\","
         "\"ok\":%s,\"final_name\":\"CURRENT\"",
         arm.c_str(), s.ok() ? "true" : "false");
#endif
  } else {
    op_status = "unknown-op";
    Emit("op_end", "\"op\":\"%s\",\"status\":\"unknown-op\"", op.c_str());
  }

  /* E34.1: cut the power the moment the candidate API has returned.  The
   * manifest (complete through flush_end) is made durable first, then the
   * fixed-offset trigger is dirtied; the host polls that offset in the volume
   * image and force-kills QEMU.  Nothing else runs in the guest afterwards. */
  if (g_immediate) {
    char lv = FindManifestVolume();
    std::string trial = sb_trial.empty() ? std::string("1") : sb_trial;
    bool mok = WriteManifest(lv, arm, op, name);
    FILETIME cft;
    GetSystemTimePreciseAsFileTime(&cft);
    unsigned long long cticks =
        ((unsigned long long)cft.dwHighDateTime << 32) | cft.dwLowDateTime;
    bool tok_ok = WriteTrigger(lv, arm, trial, cticks);
    /* Optional faster path: a short token on COM1.  If the serial port is
     * dead this writes nowhere and the fixed-offset trigger still works. */
    char tok[64];
    int tn = snprintf(tok, sizeof tok, "E34CUT,%s,%s\n", arm.c_str(),
                      trial.c_str());
    if (tn > 0) SerialWrite(tok, (size_t)tn);
    if (!mok || !tok_ok) {
      Emit("fatal", "\"reason\":\"immediate trigger failed\",\"manifest\":%s,"
           "\"trigger\":%s", mok ? "true" : "false",
           tok_ok ? "true" : "false");
    }
    WaitForCrash(600);
    closesocket(g_sock);
    WSACleanup();
    return 0;
  }

  Emit("trial_end",
       "\"arm\":\"%s\",\"op\":\"%s\",\"status\":\"%s\",\"err\":%lu,"
       "\"final_name\":\"%s\"",
       arm.c_str(), op.c_str(), op_status.c_str(), op_err,
       JsonEscape(final_name).c_str());

  /* External evidence channel (E34-PLAN section 8).  The manifest must NOT
   * be on the tested volume -- writing it there would add an index entry to
   * the very directory tree under measurement.  Write it to the dedicated
   * E34LOG volume, flush it, then touch a small E34DONE marker that the host
   * polls on that same independent volume image. */
  {
    std::string manifest = g_event_log;
    char lv = FindManifestVolume();
    if (lv) {
      char mdir[8] = {lv, ':', '\\', 0};
      CreateDirectoryA(mdir, nullptr);
      /* The JSON event log is the ledger-grade manifest. */
      std::string mpath = std::string(1, lv) + ":\\manifest-" +
                          arm + "-" + op + "-" + name + ".jsonl";
      HANDLE mh = CreateFileA(mpath.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                              nullptr);
      if (mh != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(mh, manifest.data(), (DWORD)manifest.size(), &w, nullptr);
        FlushFileBuffers(mh);
        CloseHandle(mh);
      }
      /* The marker is written LAST, after the manifest is durable, so the
       * host cutting power on seeing it cannot race the manifest write. */
      std::string dpath = std::string(1, lv) + ":\\E34DONE";
      HANDLE dh = CreateFileA(dpath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                              nullptr);
      if (dh != INVALID_HANDLE_VALUE) {
        const char* tag = "E34DONE";
        DWORD w = 0;
        WriteFile(dh, tag, (DWORD)strlen(tag), &w, nullptr);
        FlushFileBuffers(dh);
        CloseHandle(dh);
      }
    } else {
      /* No independent volume: emit the marker over the external channels
       * only.  The host sees nothing in that case and the trial is invalid
       * (RX), rather than silently writing evidence to the tested volume. */
      Emit("fatal", "\"reason\":\"no E34LOG manifest volume; evidence chain invalid\"");
    }
    Emit("E34DONE", "\"arm\":\"%s\",\"op\":\"%s\"", arm.c_str(),
         op.c_str());
  }

  if (!done_path.empty()) {
    /* Rehearsal mode only: the controller is told the trial is over. */
    HANDLE h = CreateFileW(Utf8ToWide(done_path).c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    Emit("rehearsal_done", "\"arm\":\"%s\"", arm.c_str());
    WaitForCrash(5);
  } else {
    Emit("awaiting_crash", "\"arm\":\"%s\"", arm.c_str());
    WaitForCrash(600);
  }

  closesocket(g_sock);
  WSACleanup();
  return 0;
}
