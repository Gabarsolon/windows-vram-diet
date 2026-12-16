// Injector for the research hook DLL. Admin + SeDebugPrivilege.
//   inject  <pid|dwm>  <full path to hook.dll>      LoadLibrary into the process
//   eject   <pid|dwm>  <full path to hook.dll>      FreeLibrary it out
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>

static DWORD FindDwm() {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = {sizeof e};
    DWORD found = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"dwm.exe") != 0) continue;
        DWORD s = 0;
        if (ProcessIdToSessionId(e.th32ProcessID, &s) && s == session) {
            found = e.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return found;
}

static bool EnableDebug() {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return false;
    LUID luid;
    LookupPrivilegeValueA(nullptr, SE_DEBUG_NAME, &luid);
    TOKEN_PRIVILEGES tp = {1, {{luid, SE_PRIVILEGE_ENABLED}}};
    bool ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) &&
              GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

static FARPROC Loader(const char* name) {
    return GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name);
}

int main(int argc, char** argv) {
    if (argc < 4) return fprintf(stderr, "usage: %s inject|eject <pid|dwm> <dll>\n", argv[0]), 2;
    const bool eject = strcmp(argv[1], "inject") != 0;
    DWORD pid = _stricmp(argv[2], "dwm") == 0 ? FindDwm() : (DWORD)atoi(argv[2]);
    if (!pid) return fprintf(stderr, "process not found\n"), 1;
    const char* dll = argv[3];
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES)
        return fprintf(stderr, "dll not found: %s\n", dll), 1;

    if (!EnableDebug()) fprintf(stderr, "warning: SeDebugPrivilege not enabled\n");
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                  PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
                              FALSE, pid);
    if (!proc) return fprintf(stderr, "OpenProcess %lu failed: %lu\n", pid, GetLastError()), 1;

    if (eject) {
        // Find the module's remote base by matching the DLL's file name.
        char leaf[MAX_PATH];
        const char* slash = strrchr(dll, '\\');
        strcpy(leaf, slash ? slash + 1 : dll);
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        MODULEENTRY32 m = {sizeof m};
        HMODULE remote = nullptr;
        for (BOOL ok = Module32First(snap, &m); ok; ok = Module32Next(snap, &m))
            if (_stricmp(m.szModule, leaf) == 0) {
                remote = m.hModule;
                break;
            }
        CloseHandle(snap);
        if (!remote) return fprintf(stderr, "module not loaded in target\n"), 1;
        HANDLE t = CreateRemoteThread(proc, nullptr, 0, (LPTHREAD_START_ROUTINE)Loader("FreeLibrary"),
                                      remote, 0, nullptr);
        WaitForSingleObject(t, 5000);
        printf("ejected from pid %lu\n", pid);
        return 0;
    }

    size_t bytes = strlen(dll) + 1;
    void* remoteStr = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT, PAGE_READWRITE);
    WriteProcessMemory(proc, remoteStr, dll, bytes, nullptr);
    HANDLE t = CreateRemoteThread(proc, nullptr, 0, (LPTHREAD_START_ROUTINE)Loader("LoadLibraryA"),
                                  remoteStr, 0, nullptr);
    if (!t) return fprintf(stderr, "CreateRemoteThread failed: %lu\n", GetLastError()), 1;
    WaitForSingleObject(t, 5000);
    DWORD remoteModule = 0;
    GetExitCodeThread(t, &remoteModule);
    printf("injected into pid %lu (LoadLibrary -> 0x%lx)\n", pid, remoteModule);
    return 0;
}
