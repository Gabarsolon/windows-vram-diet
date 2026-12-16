// Window churn trigger for the dwm growth loop.
//   winchurn.exe N            open + close N plain (GDI) windows of varying size
//   winchurn.exe N resize     one window, resized N times
//   winchurn.exe N flip       open + close N windows with a D3D11 flip-model swap chain
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using Microsoft::WRL::ComPtr;

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r);
        HBRUSH b = CreateSolidBrush(RGB(rand() % 255, 120, 160)); FillRect(dc, &r, b); DeleteObject(b);
        TextOutW(dc, 20, 20, L"dwm growth test", 15); EndPaint(h, &ps); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void pump(int ms) {
    DWORD end = GetTickCount() + ms; MSG msg;
    while (GetTickCount() < end) { while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); } Sleep(10); }
}

int main(int argc, char** argv) {
    int n = argc > 1 ? atoi(argv[1]) : 10;
    const char* mode = argc > 2 ? argv[2] : "open";
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"DwmGrowthTest";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&wc);

    if (!strcmp(mode, "resize")) {
        HWND h = CreateWindowW(wc.lpszClassName, L"dwm growth test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 800, 600, nullptr, nullptr, wc.hInstance, nullptr);
        for (int i = 0; i < n; i++) { SetWindowPos(h, nullptr, 0, 0, 600 + (i * 97) % 900, 400 + (i * 61) % 500, SWP_NOMOVE | SWP_NOZORDER); InvalidateRect(h, nullptr, TRUE); pump(250); }
        DestroyWindow(h); pump(200);
        return 0;
    }
    bool flip = !strcmp(mode, "flip");
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; ComPtr<IDXGIFactory2> fac;
    if (flip) {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        CreateDXGIFactory1(IID_PPV_ARGS(&fac));
    }
    for (int i = 0; i < n; i++) {
        int w = 700 + (i * 131) % 900, hgt = 450 + (i * 71) % 500;
        HWND h = CreateWindowW(wc.lpszClassName, L"dwm growth test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 80 + i % 5 * 40, 80 + i % 5 * 30, w, hgt, nullptr, nullptr, wc.hInstance, nullptr);
        if (flip) {
            DXGI_SWAP_CHAIN_DESC1 d{}; d.Width = 0; d.Height = 0; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ComPtr<IDXGISwapChain1> sc;
            if (SUCCEEDED(fac->CreateSwapChainForHwnd(dev.Get(), h, &d, nullptr, nullptr, &sc))) {
                ComPtr<ID3D11Texture2D> bb; sc->GetBuffer(0, IID_PPV_ARGS(&bb)); ComPtr<ID3D11RenderTargetView> rtv; dev->CreateRenderTargetView(bb.Get(), nullptr, &rtv);
                for (int f = 0; f < 30; f++) { float c[4] = {f / 30.f, 0.3f, 0.5f, 1}; ctx->ClearRenderTargetView(rtv.Get(), c); sc->Present(1, 0); pump(1); }
            }
        }
        pump(700);
        DestroyWindow(h); pump(200);
    }
    return 0;
}
