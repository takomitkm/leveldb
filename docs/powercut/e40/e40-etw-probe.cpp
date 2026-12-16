// e40-etw-probe.cpp - E40 stage-3 capability probe: can a plain Win32 C++
// process open the Microsoft-Windows-Kernel-Disk ETW provider via the native
// StartTrace/EnableTraceEx2 API, with NO logman.exe / wpr.exe / elevation?
//
// This is the WinPE route: WinPE runs as Administrator with UAC off, so the
// kernel provider's SeSystemProfilePrivilege requirement should be satisfied.
// Running the same binary on the host SSH session (Medium IL) is the negative
// control: StartTrace is expected to fail with ERROR_ACCESS_DENIED (5).
//
// Usage: e40-etw-probe.exe <output.etl>
//   output.etl : path on a writable volume (on the rig: E34LOG volume X:\)
// Exit 0 iff a session was started, the provider was enabled, and the session
// stopped cleanly.  Every step's Win32 error is printed to stdout.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>

#pragma comment(lib, "advapi32.lib")

// Microsoft-Windows-Kernel-Disk (queried on the rig host via logman).
static const GUID KERNEL_DISK = {
    0xC7BDE69A, 0xE1E0, 0x4177,
    {0xB6, 0xEF, 0x28, 0x3A, 0xD1, 0x52, 0x52, 0x71}};

static void Report(const char* step, DWORD rc) {
    printf("E40ETW step=%s rc=%lu\n", step, (unsigned long)rc);
    fflush(stdout);
}

// Find the E34LOG manifest volume so the result is readable from the host
// even though WinPE has no visible console (same channel the E34 probe uses).
static char FindManifestVolume() {
    char root[] = "A:\\";
    char label[256];
    for (root[0] = 'A'; root[0] <= 'Z'; ++root[0]) {
        if (GetVolumeInformationA(root, label, sizeof label,
                                  nullptr, nullptr, nullptr, nullptr, 0) &&
            _stricmp(label, "E34LOG") == 0) {
            return root[0];
        }
    }
    return 0;
}

static void WriteResult(const char* text) {
    char lv = FindManifestVolume();
    if (!lv) return;
    char path[64];
    snprintf(path, sizeof path, "%c:\\e40-etw-cap.txt", lv);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL |
                           FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n = (DWORD)strlen(text);
    WriteFile(h, text, n, &n, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
}

int main(int argc, char** argv) {
    // winpeshl.ini starts "X:\e13pe.exe" with NO arguments, so accept that:
    // write the ETL and the capability result to the E34LOG volume.
    char default_out[64];
    char lv = FindManifestVolume();
    if (lv) {
        snprintf(default_out, sizeof default_out, "%c:\\e40-etw.etl", lv);
    } else {
        snprintf(default_out, sizeof default_out, "X:\\e40-etw.etl");
    }
    const char* out = (argc >= 2) ? argv[1] : default_out;
    WriteResult("E40ETW BOOTED");
    wchar_t wout[1024];
    MultiByteToWideChar(CP_ACP, 0, out, -1, wout, 1024);

    static const wchar_t* SESSION = L"E40GuestEtw";
    const size_t props_len = sizeof(EVENT_TRACE_PROPERTIES) + 4096;
    EVENT_TRACE_PROPERTIES* props =
        (EVENT_TRACE_PROPERTIES*)calloc(1, props_len);
    if (!props) { Report("alloc", GetLastError()); return 8; }
    props->Wnode.BufferSize = (ULONG)props_len;
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->Wnode.ClientContext = 1;  // QPC
    props->LogFileMode = EVENT_TRACE_FILE_MODE_SEQUENTIAL;
    props->MaximumFileSize = 64;     // MB
    props->BufferSize = 64;          // KB
    props->MinimumBuffers = 8;
    props->MaximumBuffers = 16;
    props->FlushTimer = 1;
    props->LogFileNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    wcscpy((wchar_t*)((char*)props + props->LogFileNameOffset), wout);

    TRACEHANDLE h = 0;
    ULONG rc = StartTraceW(&h, SESSION, props);
    Report("StartTrace", rc);
    char result[512];
    snprintf(result, sizeof result,
             "E40ETW StartTrace=%lu ", (unsigned long)rc);
    if (rc != ERROR_SUCCESS) {
        strcat(result, "result=FAIL");
        WriteResult(result);
        free(props);
        return 1;
    }

    // Enable Microsoft-Windows-Kernel-Disk at Level=5 (Verbose), all keywords.
    ENABLE_TRACE_PARAMETERS ep;
    ZeroMemory(&ep, sizeof(ep));
    ep.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    ep.EnableProperty = 0;
    rc = EnableTraceEx2(h, &KERNEL_DISK, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                        5, 0, 0, 0, &ep);
    Report("EnableTraceEx2", rc);
    char tmp[96];
    snprintf(tmp, sizeof tmp, "EnableTraceEx2=%lu ", (unsigned long)rc);
    strcat(result, tmp);
    if (rc != ERROR_SUCCESS) {
        strcat(result, "result=FAIL");
        WriteResult(result);
        CloseTrace(h);
        free(props);
        return 2;
    }

    // Give the guest probe time to issue create work while the session runs.
    Sleep(3000);

    rc = EnableTraceEx2(h, &KERNEL_DISK, EVENT_CONTROL_CODE_DISABLE_PROVIDER,
                        5, 0, 0, 0, &ep);
    Report("DisableTraceEx2", rc);
    ULONG rc_disable = rc;
    rc = StopTraceW(h, SESSION, props);
    Report("StopTrace", rc);
    snprintf(tmp, sizeof tmp, "DisableTraceEx2=%lu StopTrace=%lu result=%s",
             (unsigned long)rc_disable, (unsigned long)rc,
             rc == ERROR_SUCCESS ? "OK" : "FAIL");
    strcat(result, tmp);
    WriteResult(result);
    free(props);
    printf("E40ETW %s\n", result);
    return rc == ERROR_SUCCESS ? 0 : 3;
}
