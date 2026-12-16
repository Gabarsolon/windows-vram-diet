// Research hook DLL, injected into dwm.exe. IAT-hooks dwmcore.dll's import of
// D3D11CreateDevice. What it does on each call is read live from a mode file, so
// the behaviour can change without rebuilding or re-injecting:
//
//   passthrough  call the real D3D11CreateDevice unchanged (proves the pipeline)
//   on12         return a D3D11On12 device instead (textures still in VRAM)
//   on12-l0      on12, and redirect DWM's own render-target textures to system
//                memory (D3D12 L0 heap, wrapped) -- the VRAM-saving experiment
//
// A watchdog thread restores the IAT after a timeout so the system self-heals:
// the next device DWM creates is normal again.
//
// Mode file:    C:\ProgramData\dwm-igpu\mode.txt
// Log file:     C:\ProgramData\dwm-igpu\hook.log
// Eject:        create C:\ProgramData\dwm-igpu\eject.txt
#define NOMINMAX
#include <windows.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdio>
#include <cstdarg>

static const char* kMode = "C:\\ProgramData\\dwm-igpu\\mode.txt";
static const char* kLog = "C:\\ProgramData\\dwm-igpu\\hook.log";
static const char* kEject = "C:\\ProgramData\\dwm-igpu\\eject.txt";

typedef HRESULT(WINAPI* D3D11CreateDevice_t)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                             const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                             D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT(WINAPI* D3D11On12CreateDevice_t)(IUnknown*, UINT, const D3D_FEATURE_LEVEL*, UINT,
                                                 IUnknown**, UINT, UINT, ID3D11Device**,
                                                 ID3D11DeviceContext**, D3D_FEATURE_LEVEL*);
typedef HRESULT(WINAPI* CreateTexture2D_t)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*,
                                           const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);

static D3D11CreateDevice_t g_realCreate = nullptr;
static void** g_iatSlot = nullptr;
static ID3D11On12Device* g_on12 = nullptr;
static ID3D12Device* g_d12 = nullptr;
static CreateTexture2D_t g_realTex = nullptr;
static volatile LONG g_redirected = 0, g_redirectBytes = 0, g_fallbackTex = 0;

static void Log(const char* fmt, ...) {
    FILE* f = fopen(kLog, "a");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fclose(f);
}

static void ReadMode(char* out, size_t n) {
    out[0] = 0;
    FILE* f = fopen(kMode, "r");
    if (!f) {
        strncpy(out, "passthrough", n);
        return;
    }
    if (fgets(out, (int)n, f)) {
        char* nl = strpbrk(out, "\r\n ");
        if (nl) *nl = 0;
    }
    fclose(f);
}

// --- texture redirect, used in on12-l0 mode ---------------------------------
static HRESULT WINAPI CreateTexture2DHook(ID3D11Device* device, const D3D11_TEXTURE2D_DESC* desc,
                                          const D3D11_SUBRESOURCE_DATA* init,
                                          ID3D11Texture2D** out) {
    const bool plainRT = desc && out && !init && desc->Usage == D3D11_USAGE_DEFAULT &&
                         (desc->BindFlags & D3D11_BIND_RENDER_TARGET) && desc->MiscFlags == 0 &&
                         desc->CPUAccessFlags == 0 && desc->ArraySize == 1 && desc->MipLevels == 1 &&
                         desc->SampleDesc.Count == 1;
    if (plainRT && g_on12 && g_d12) {
        D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_CUSTOM};
        heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
        heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;  // system memory
        D3D12_RESOURCE_DESC rd = {D3D12_RESOURCE_DIMENSION_TEXTURE2D};
        rd.Width = desc->Width;
        rd.Height = desc->Height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = (DXGI_FORMAT)desc->Format;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (desc->BindFlags & D3D11_BIND_UNORDERED_ACCESS)
            rd.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ID3D12Resource* res = nullptr;
        HRESULT hr = g_d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                    IID_PPV_ARGS(&res));
        if (SUCCEEDED(hr)) {
            D3D11_RESOURCE_FLAGS rf = {desc->BindFlags, desc->MiscFlags, desc->CPUAccessFlags, 0};
            hr = g_on12->CreateWrappedResource(res, &rf, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               IID_PPV_ARGS(out));
            if (SUCCEEDED(hr)) {
                ID3D11Resource* raw = *out;
                g_on12->AcquireWrappedResources(&raw, 1);  // keep on the D3D11 side for DWM
                res->Release();
                InterlockedIncrement(&g_redirected);
                InterlockedExchangeAdd(&g_redirectBytes,
                                       (LONG)((desc->Width * desc->Height * 8) >> 10));  // KB, FP16-ish
                return S_OK;
            }
            res->Release();
        }
        InterlockedIncrement(&g_fallbackTex);
    }
    return g_realTex(device, desc, init, out);
}

static void HookDeviceVtable(ID3D11Device* device) {
    void** vtbl = *reinterpret_cast<void***>(device);
    if (vtbl[5] == (void*)CreateTexture2DHook) return;
    g_realTex = (CreateTexture2D_t)vtbl[5];
    DWORD old;
    VirtualProtect(&vtbl[5], sizeof(void*), PAGE_READWRITE, &old);
    vtbl[5] = (void*)CreateTexture2DHook;
    VirtualProtect(&vtbl[5], sizeof(void*), old, &old);
    Log("  CreateTexture2D vtable hooked (was %p)", (void*)g_realTex);
}

// --- the device-creation hook -----------------------------------------------
static HRESULT MakeOn12(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels,
                        UINT nLevels, ID3D11Device** outDev, D3D_FEATURE_LEVEL* outFL,
                        ID3D11DeviceContext** outCtx, bool redirect) {
    ID3D12Device* d12 = nullptr;
    HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12));
    if (FAILED(hr)) return Log("  D3D12CreateDevice 0x%08lx", hr), hr;
    D3D12_COMMAND_QUEUE_DESC qd = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue* queue = nullptr;
    hr = d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) return d12->Release(), Log("  CreateCommandQueue 0x%08lx", hr), hr;
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    auto create = (D3D11On12CreateDevice_t)GetProcAddress(d3d11, "D3D11On12CreateDevice");
    IUnknown* queues[] = {queue};
    UINT on12Flags = flags & ~(D3D11_CREATE_DEVICE_SINGLETHREADED);
    hr = create(d12, on12Flags, levels, nLevels, queues, 1, 0, outDev, outCtx, outFL);
    queue->Release();
    if (FAILED(hr)) return d12->Release(), Log("  D3D11On12CreateDevice 0x%08lx", hr), hr;
    if (g_on12) g_on12->Release();
    (*outDev)->QueryInterface(IID_PPV_ARGS(&g_on12));
    if (g_d12) g_d12->Release();
    g_d12 = d12;
    Log("  D3D11On12 device %p, on12 %p, redirect=%d", (void*)*outDev, (void*)g_on12, redirect);
    if (redirect) HookDeviceVtable(*outDev);
    return S_OK;
}

static HRESULT WINAPI CreateHook(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE sw, UINT flags,
                                 const D3D_FEATURE_LEVEL* levels, UINT nLevels, UINT sdk,
                                 ID3D11Device** outDev, D3D_FEATURE_LEVEL* outFL,
                                 ID3D11DeviceContext** outCtx) {
    char mode[64];
    ReadMode(mode, sizeof mode);
    Log("D3D11CreateDevice intercepted: adapter=%p flags=0x%x nLevels=%u mode=%s", (void*)adapter,
        flags, nLevels, mode);
    if ((strcmp(mode, "on12") == 0 || strcmp(mode, "on12-l0") == 0) && outDev && adapter) {
        HRESULT hr = MakeOn12(adapter, flags, levels, nLevels, outDev, outFL, outCtx,
                              strcmp(mode, "on12-l0") == 0);
        if (SUCCEEDED(hr)) return hr;
        Log("  on12 failed, falling back to real device");
    }
    HRESULT hr = g_realCreate(adapter, type, sw, flags, levels, nLevels, sdk, outDev, outFL, outCtx);
    Log("  real D3D11CreateDevice -> 0x%08lx dev=%p", hr, outDev ? (void*)*outDev : nullptr);
    return hr;
}

// --- IAT patching ------------------------------------------------------------
static void** FindIatSlot(HMODULE module, const char* dll, const char* fn) {
    auto base = reinterpret_cast<BYTE*>(module);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name; imp++) {
        const char* name = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(name, dll) != 0) continue;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto addrs = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            auto by = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (strcmp(by->Name, fn) == 0) return reinterpret_cast<void**>(&addrs->u1.Function);
        }
    }
    return nullptr;
}

static void Install() {
    HMODULE dwmcore = GetModuleHandleW(L"dwmcore.dll");
    if (!dwmcore) {
        Log("dwmcore.dll not loaded yet");
        return;
    }
    g_iatSlot = FindIatSlot(dwmcore, "d3d11.dll", "D3D11CreateDevice");
    if (!g_iatSlot) {
        Log("D3D11CreateDevice IAT slot not found");
        return;
    }
    g_realCreate = reinterpret_cast<D3D11CreateDevice_t>(*g_iatSlot);
    DWORD old;
    VirtualProtect(g_iatSlot, sizeof(void*), PAGE_READWRITE, &old);
    *g_iatSlot = reinterpret_cast<void*>(CreateHook);
    VirtualProtect(g_iatSlot, sizeof(void*), old, &old);
    Log("IAT hooked: slot %p was %p now %p", (void*)g_iatSlot, (void*)g_realCreate,
        (void*)CreateHook);
}

static void Restore() {
    if (g_iatSlot && g_realCreate) {
        DWORD old;
        VirtualProtect(g_iatSlot, sizeof(void*), PAGE_READWRITE, &old);
        *g_iatSlot = reinterpret_cast<void*>(g_realCreate);
        VirtualProtect(g_iatSlot, sizeof(void*), old, &old);
        Log("IAT restored");
    }
}

static DWORD WINAPI Worker(LPVOID) {
    Log("=== hook loaded into pid %lu ===", GetCurrentProcessId());
    DeleteFileA(kEject);
    Install();
    for (int i = 0; i < 600; i++) {  // up to 10 min, then self-heal
        Sleep(1000);
        if (GetFileAttributesA(kEject) != INVALID_FILE_ATTRIBUTES) {
            Log("eject requested");
            break;
        }
        if (i % 5 == 0 && g_redirected)
            Log("  redirected %ld RT textures (~%ld MB in RAM), %ld fell back", g_redirected,
                g_redirectBytes >> 10, g_fallbackTex);
    }
    Restore();
    Log("=== worker exiting; FreeLibrary to unload ===");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        Restore();
    }
    return TRUE;
}
