// Test tool: capture one monitor on the GPU that renders it and present it fullscreen
// on another monitor through that monitor's GPU. Frames cross between the GPUs
// through system memory. Built to measure VRAM, not to be used daily: no cursor,
// no HDR, no input handling.
//
//   mirror --list                       adapters and their monitors
//   mirror --devices                    every display source and the monitor on it
//   mirror --layout V P                 only V (primary, 2560x1440 at 165 Hz) and P, not saved
//   mirror --attach N W H HZ X          add \\.\DISPLAYN to the desktop at X,0
//   mirror --primary N                  make \\.\DISPLAYN the primary monitor
//   mirror --move N                     move top-level windows onto \\.\DISPLAYN
//   mirror --run SRC DST SECONDS        show \\.\DISPLAYSRC on \\.\DISPLAYDST
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

struct Screen {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;
    DXGI_OUTPUT_DESC desc;
};

static std::vector<Screen> Screens(bool print) {
    std::vector<Screen> screens;
    ComPtr<IDXGIFactory1> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        DXGI_ADAPTER_DESC1 ad;
        adapter->GetDesc1(&ad);
        if (print)
            wprintf(L"%ls  luid=0x%08lx_0x%08lx\n", ad.Description, ad.AdapterLuid.HighPart,
                    ad.AdapterLuid.LowPart);
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++) {
            Screen s;
            s.adapter = adapter;
            output.As(&s.output);
            output->GetDesc(&s.desc);
            const RECT& r = s.desc.DesktopCoordinates;
            if (print)
                wprintf(L"  %ls %ldx%ld at %ld,%ld\n", s.desc.DeviceName, r.right - r.left,
                        r.bottom - r.top, r.left, r.top);
            screens.push_back(s);
        }
    }
    return screens;
}

static bool Find(int number, Screen& found) {
    std::wstring name = L"\\\\.\\DISPLAY" + std::to_wstring(number);
    for (auto& s : Screens(false))
        if (name == s.desc.DeviceName) {
            found = s;
            return true;
        }
    fwprintf(stderr, L"no monitor %ls\n", name.c_str());
    return false;
}

static int Devices() {
    DISPLAY_DEVICEW device = {sizeof device};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); i++) {
        DISPLAY_DEVICEW monitor = {sizeof monitor};
        if (!EnumDisplayDevicesW(device.DeviceName, 0, &monitor, 0)) continue;
        wprintf(L"%ls  %ls  attached=%d  %ls\n", device.DeviceName, device.DeviceString,
                !!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP), monitor.DeviceID);
    }
    return 0;
}

static int Attach(int number, int width, int height, int hz, int x) {
    std::wstring target = L"\\\\.\\DISPLAY" + std::to_wstring(number);
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    mode.dmPelsWidth = width;
    mode.dmPelsHeight = height;
    mode.dmDisplayFrequency = hz;
    mode.dmPosition.x = x;
    mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    ChangeDisplaySettingsExW(target.c_str(), &mode, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET,
                             nullptr);
    LONG result = ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    printf("attach: %ld\n", result);
    return result != DISP_CHANGE_SUCCESSFUL;
}

static int Layout(int virtualNumber, int physicalNumber) {
    UINT32 pathCount = 0, modeCount = 0;
    GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    LONG result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount,
                                     modes.data(), nullptr);
    if (result) return printf("query: %ld\n", result), 1;
    std::vector<DISPLAYCONFIG_PATH_INFO> keep;
    std::vector<DISPLAYCONFIG_MODE_INFO> used;
    for (UINT32 i = 0; i < pathCount; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {};
        name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        name.header.size = sizeof name;
        name.header.adapterId = paths[i].sourceInfo.adapterId;
        name.header.id = paths[i].sourceInfo.id;
        DisplayConfigGetDeviceInfo(&name.header);
        const int number = _wtoi(name.viewGdiDeviceName + wcslen(L"\\\\.\\DISPLAY"));
        if (number != virtualNumber && number != physicalNumber) continue;
        auto& source = modes[paths[i].sourceInfo.modeInfoIdx].sourceMode;
        source.position.x = number == virtualNumber ? 0 : 2560;
        source.position.y = 0;
        if (number == virtualNumber) {
            source.width = 2560;
            source.height = 1440;
            paths[i].targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            paths[i].targetInfo.refreshRate = {165, 1};
            paths[i].targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_UNSPECIFIED;
        }
        // SetDisplayConfig rejects mode entries that no kept path points to.
        DISPLAYCONFIG_PATH_INFO path = paths[i];
        used.push_back(modes[path.sourceInfo.modeInfoIdx]);
        path.sourceInfo.modeInfoIdx = (UINT32)used.size() - 1;
        if (path.targetInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
            used.push_back(modes[path.targetInfo.modeInfoIdx]);
            path.targetInfo.modeInfoIdx = (UINT32)used.size() - 1;
        }
        keep.push_back(path);
    }
    result = SetDisplayConfig((UINT32)keep.size(), keep.data(), (UINT32)used.size(), used.data(),
                              SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES);
    printf("layout: %zu paths, result %ld\n", keep.size(), result);
    return result != 0;
}

static int MakePrimary(int number) {
    std::wstring target = L"\\\\.\\DISPLAY" + std::to_wstring(number);
    DEVMODEW primary = {};
    primary.dmSize = sizeof primary;
    if (!EnumDisplaySettingsW(target.c_str(), ENUM_CURRENT_SETTINGS, &primary)) return 1;
    const POINTL origin = primary.dmPosition;
    std::vector<std::wstring> names = {target};  // the new primary has to be set first
    DISPLAY_DEVICEW device = {sizeof device};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); i++)
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && target != device.DeviceName)
            names.push_back(device.DeviceName);
    for (auto& name : names) {
        DEVMODEW mode = {};
        mode.dmSize = sizeof mode;
        EnumDisplaySettingsW(name.c_str(), ENUM_CURRENT_SETTINGS, &mode);
        mode.dmPosition.x -= origin.x;
        mode.dmPosition.y -= origin.y;
        mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
        DWORD flags = CDS_UPDATEREGISTRY | CDS_NORESET;
        if (target == name) flags |= CDS_SET_PRIMARY;
        ChangeDisplaySettingsExW(name.c_str(), &mode, nullptr, flags, nullptr);
    }
    LONG result = ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    printf("set primary: %ld\n", result);
    return result != DISP_CHANGE_SUCCESSFUL;
}

static BOOL CALLBACK MoveWindowTo(HWND window, LPARAM param) {
    const RECT& to = *reinterpret_cast<const RECT*>(param);
    if (!IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER) ||
        !GetWindowTextLengthW(window) || (GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;
    const bool maximized = IsZoomed(window);
    if (maximized) ShowWindow(window, SW_RESTORE);
    SetWindowPos(window, nullptr, to.left + 40, to.top + 40, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (maximized) ShowWindow(window, SW_MAXIMIZE);
    return TRUE;
}

static int Run(int source, int destination, int seconds) {
    Screen from, to;
    if (!Find(source, from) || !Find(destination, to)) return 1;

    ComPtr<ID3D11Device> readDevice, showDevice;
    ComPtr<ID3D11DeviceContext> read, show;
    HRESULT hr = D3D11CreateDevice(from.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr,
                                   0, D3D11_SDK_VERSION, &readDevice, nullptr, &read);
    if (FAILED(hr)) return printf("source device 0x%08lx\n", hr), 1;
    hr = D3D11CreateDevice(to.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                           D3D11_SDK_VERSION, &showDevice, nullptr, &show);
    if (FAILED(hr)) return printf("target device 0x%08lx\n", hr), 1;

    ComPtr<IDXGIOutputDuplication> duplication;
    hr = from.output->DuplicateOutput(readDevice.Get(), &duplication);
    if (FAILED(hr)) return printf("duplicate 0x%08lx\n", hr), 1;

    const RECT area = to.desc.DesktopCoordinates;
    const UINT width = area.right - area.left, height = area.bottom - area.top;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"dwm-igpu-mirror";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                  wc.lpszClassName, L"", WS_POPUP, area.left, area.top, width,
                                  height, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(window, SW_SHOWNOACTIVATE);

    ComPtr<IDXGIFactory2> factory;
    to.adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain;
    hr = factory->CreateSwapChainForHwnd(showDevice.Get(), window, &desc, nullptr, nullptr, &chain);
    if (FAILED(hr)) return printf("swap chain 0x%08lx\n", hr), 1;

    ComPtr<ID3D11Texture2D> staging;
    D3D11_TEXTURE2D_DESC source2d = {};
    ULONGLONG end = GetTickCount64() + seconds * 1000ULL;
    unsigned frames = 0;
    while (GetTickCount64() < end) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        DXGI_OUTDUPL_FRAME_INFO info;
        ComPtr<IDXGIResource> resource;
        hr = duplication->AcquireNextFrame(100, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) return printf("acquire 0x%08lx after %u frames\n", hr, frames), 1;
        ComPtr<ID3D11Texture2D> image;
        resource.As(&image);
        if (!staging) {
            image->GetDesc(&source2d);
            if (source2d.Width != width || source2d.Height != height)
                return printf("size mismatch %ux%u vs %ux%u\n", source2d.Width, source2d.Height,
                              width, height), 1;
            D3D11_TEXTURE2D_DESC s = source2d;
            s.Usage = D3D11_USAGE_STAGING;
            s.BindFlags = 0;
            s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            s.MiscFlags = 0;
            readDevice->CreateTexture2D(&s, nullptr, &staging);
        }
        read->CopyResource(staging.Get(), image.Get());
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (SUCCEEDED(read->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            ComPtr<ID3D11Texture2D> back;
            chain->GetBuffer(0, IID_PPV_ARGS(&back));
            show->UpdateSubresource(back.Get(), 0, nullptr, mapped.pData, mapped.RowPitch, 0);
            read->Unmap(staging.Get(), 0);
            chain->Present(1, 0);
            frames++;
        }
        duplication->ReleaseFrame();
    }
    printf("presented %u frames in %d s\n", frames, seconds);
    DestroyWindow(window);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::wstring mode = argc > 1 ? argv[1] : L"--list";
    if (mode == L"--list") return Screens(true), 0;
    if (mode == L"--devices") return Devices();
    if (mode == L"--attach" && argc > 6)
        return Attach(_wtoi(argv[2]), _wtoi(argv[3]), _wtoi(argv[4]), _wtoi(argv[5]),
                      _wtoi(argv[6]));
    if (mode == L"--layout" && argc > 3) return Layout(_wtoi(argv[2]), _wtoi(argv[3]));
    if (mode == L"--primary" && argc > 2) return MakePrimary(_wtoi(argv[2]));
    if (mode == L"--move" && argc > 2) {
        Screen screen;
        if (!Find(_wtoi(argv[2]), screen)) return 1;
        EnumWindows(MoveWindowTo, reinterpret_cast<LPARAM>(&screen.desc.DesktopCoordinates));
        return 0;
    }
    if (mode == L"--run" && argc > 4) return Run(_wtoi(argv[2]), _wtoi(argv[3]), _wtoi(argv[4]));
    return 2;
}
