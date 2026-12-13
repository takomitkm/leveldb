/*
 * e37-rootopen.cpp - does THIS process token get GENERIC_WRITE on a volume
 * root?  Prints one line per argument.  The open is the same call the
 * pre-3668b56 SyncDirIfManifest() issued before its volume-root flush
 * (GENERIC_WRITE, share-all, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS); a
 * failure there made that Sync() return an error for every MANIFEST.  The
 * handle is only opened and closed - nothing is flushed.
 *
 * Build (Windows, MinGW):  g++ -std=c++17 -O2 -static e37-rootopen.cpp -o e37-rootopen.exe
 * Run:  e37-rootopen.exe C:\ D:\
 */
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

static void PrintIntegrityLabel() {
  char label[64] = "unavailable";
  HANDLE token = INVALID_HANDLE_VALUE;
  DWORD len = 0;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &len);
    if (len > 0) {
      TOKEN_MANDATORY_LABEL* info =
          static_cast<TOKEN_MANDATORY_LABEL*>(malloc(len));
      if (info != nullptr) {
        if (GetTokenInformation(token, TokenIntegrityLevel, info, len, &len)) {
          PSID sid = info->Label.Sid;
          unsigned char count = *GetSidSubAuthorityCount(sid);
          snprintf(label, sizeof label, "S-1-16-%lu",
                   static_cast<unsigned long>(*GetSidSubAuthority(sid, count - 1)));
        }
        free(info);
      }
    }
    CloseHandle(token);
  }
  TOKEN_ELEVATION elevation{};
  DWORD returned = 0;
  BOOL queried = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
                 GetTokenInformation(token, TokenElevation, &elevation,
                                     sizeof(elevation), &returned);
  if (queried) CloseHandle(token);
  BOOL admin = FALSE;
  PSID admins = nullptr;
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
                               DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                               &admins)) {
    CheckTokenMembership(nullptr, admins, &admin);
    FreeSid(admins);
  }
  printf("TokenIsElevated=%lu queried=%d AdministratorsMember=%d IntegrityLabel=%s\n",
         queried ? elevation.TokenIsElevated : 9999, queried, admin, label);
}

/* The arguments are ASCII drive roots ("C:\", "D:\"), so a char-by-char
 * widening is enough; a narrow main() also keeps the default MinGW entry
 * point (wmain would need -municode). */
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    std::wstring root;
    for (const char* p = argv[i]; *p != '\0'; ++p) root += static_cast<wchar_t>(*p);
    SetLastError(0);
    HANDLE h = CreateFileW(root.c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                           nullptr);
    DWORD err = GetLastError();
    if (h == INVALID_HANDLE_VALUE) {
      printf("%s -> OPEN FAILED GetLastError=%lu\n", argv[i], err);
    } else {
      CloseHandle(h);
      printf("%s -> OPEN ok\n", argv[i]);
    }
  }
  PrintIntegrityLabel();
  return 0;
}
