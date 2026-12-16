// Native messaging host for the "Chrome GPU Auto" extension.
// Request:  {"cmd":"dgpu"} | {"cmd":"igpu"} | {"cmd":"status"}
// Reply:    {"ok":true,"pref":1|2|0,"changed":true|false,"killed":<pid>,"msg":"..."}
// dgpu/igpu set the Windows per-app GPU preference for the calling chrome.exe and, when it
// changed, end only Chrome's GPU process: Chrome starts a new one on the chosen GPU.
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <cstdio>
#include <string>
#include <vector>
#include <io.h>
#include <fcntl.h>

static FILE* logf_ = nullptr;
static void logf(const char* fmt, ...) {
    if (!logf_) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(logf_, "%04d-%02d-%02d %02d:%02d:%02d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    va_list a; va_start(a, fmt); vfprintf(logf_, fmt, a); va_end(a);
    fputc('\n', logf_); fflush(logf_);
}

static std::wstring imagePath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[MAX_PATH * 2]; DWORD n = MAX_PATH * 2;
    std::wstring r = QueryFullProcessImageNameW(h, 0, buf, &n) ? std::wstring(buf, n) : L"";
    CloseHandle(h); return r;
}

static std::wstring commandLine(DWORD pid) {
    using NtQIP = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static auto q = (NtQIP)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h || !q) { if (h) CloseHandle(h); return L""; }
    std::vector<BYTE> buf(64 * 1024); ULONG got = 0;
    NTSTATUS s = q(h, 60 /*ProcessCommandLineInformation*/, buf.data(), (ULONG)buf.size(), &got);
    CloseHandle(h);
    if (s < 0) return L"";
    auto* us = (UNICODE_STRING*)buf.data();
    return std::wstring(us->Buffer, us->Length / sizeof(wchar_t));
}

struct Proc { DWORD pid, parent; std::wstring exe; };
static std::vector<Proc> snapshot() {
    std::vector<Proc> v;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{sizeof e};
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) v.push_back({e.th32ProcessID, e.th32ParentProcessID, e.szExeFile});
    CloseHandle(s); return v;
}

// The browser process: first chrome.exe among this host's ancestors (Chrome starts us through cmd.exe).
static DWORD findBrowser(const std::vector<Proc>& ps) {
    DWORD pid = GetCurrentProcessId();
    for (int depth = 0; depth < 6; depth++) {
        DWORD parent = 0;
        for (auto& p : ps) if (p.pid == pid) parent = p.parent;
        if (!parent) return 0;
        for (auto& p : ps) if (p.pid == parent && _wcsicmp(p.exe.c_str(), L"chrome.exe") == 0) return parent;
        pid = parent;
    }
    return 0;
}

static const wchar_t* kPrefKey = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
static int readPref(const std::wstring& exe) {
    wchar_t v[128]; DWORD n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, kPrefKey, exe.c_str(), RRF_RT_REG_SZ, nullptr, v, &n) != ERROR_SUCCESS) return 0;
    const wchar_t* p = wcsstr(v, L"GpuPreference=");
    return p ? _wtoi(p + 14) : 0;
}
static bool writePref(const std::wstring& exe, int pref) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPrefKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    std::wstring v = L"GpuPreference=" + std::to_wstring(pref) + L";";
    LONG r = RegSetValueExW(k, exe.c_str(), 0, REG_SZ, (const BYTE*)v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k); return r == ERROR_SUCCESS;
}

static std::string readMessage() {
    uint32_t len = 0;
    if (fread(&len, 4, 1, stdin) != 1 || len > 1024 * 1024) return "";
    std::string s(len, '\0');
    if (fread(&s[0], 1, len, stdin) != len) return "";
    return s;
}
static void sendMessage(const std::string& s) {
    uint32_t len = (uint32_t)s.size();
    fwrite(&len, 4, 1, stdout); fwrite(s.data(), 1, len, stdout); fflush(stdout);
}

int main() {
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    logf_ = _wfopen((std::wstring(tmp) + L"chrome-gpu-auto.log").c_str(), L"a");

    std::string msg = readMessage();
    std::string cmd = msg.find("\"dgpu\"") != std::string::npos ? "dgpu"
                    : msg.find("\"igpu\"") != std::string::npos ? "igpu" : "status";

    auto ps = snapshot();
    DWORD browser = findBrowser(ps);
    std::wstring exe = browser ? imagePath(browser) : L"";
    if (exe.empty()) {
        logf("%s: browser process not found", cmd.c_str());
        sendMessage("{\"ok\":false,\"msg\":\"browser process not found\"}");
        return 1;
    }
    int pref = readPref(exe), want = pref;
    bool changed = false; DWORD killed = 0;
    if (cmd != "status") {
        want = cmd == "dgpu" ? 2 : 1;
        if (want != pref) {
            if (!writePref(exe, want)) { logf("%s: registry write failed", cmd.c_str()); sendMessage("{\"ok\":false,\"msg\":\"registry write failed\"}"); return 1; }
            changed = true;
            for (auto& p : ps) {
                if (p.parent != browser || _wcsicmp(p.exe.c_str(), L"chrome.exe")) continue;
                if (commandLine(p.pid).find(L"--type=gpu-process") == std::wstring::npos) continue;
                HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, p.pid);
                if (h && TerminateProcess(h, 0)) killed = p.pid;
                if (h) CloseHandle(h);
                break;
            }
        }
    }
    logf("%s: pref %d -> %d, gpu process ended: %lu", cmd.c_str(), pref, want, killed);
    char out[256];
    snprintf(out, sizeof out, "{\"ok\":true,\"pref\":%d,\"changed\":%s,\"killed\":%lu}", want, changed ? "true" : "false", killed);
    sendMessage(out);
    return 0;
}
