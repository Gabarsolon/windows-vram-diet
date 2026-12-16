// Feasibility probe, run in its own process. Can the discrete GPU use render targets
// that live in system memory, and can a D3D11 device open and draw with them?
// Creates N 2560x1440 FP16 targets both ways and prints where the memory went and
// how long GPU copies between them take.
#define NOMINMAX
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>

using Microsoft::WRL::ComPtr;

static const UINT Width = 2560, Height = 1440, Count = 16, Passes = 20;

#define CHECK(call)                                                        \
    do {                                                                   \
        HRESULT hr_ = (call);                                              \
        if (FAILED(hr_)) {                                                 \
            printf("  FAILED 0x%08lx: line %d\n", hr_, __LINE__);          \
            return false;                                                  \
        }                                                                  \
    } while (0)

static void Usage(IDXGIAdapter3* adapter, const char* label) {
    DXGI_QUERY_VIDEO_MEMORY_INFO local = {}, shared = {};
    adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
    printf("  %-22s VRAM %5llu MB   RAM %5llu MB\n", label, local.CurrentUsage >> 20,
           shared.CurrentUsage >> 20);
}

static bool Test(IDXGIAdapter3* adapter, bool inRam) {
    printf("%s\n", inRam ? "targets in system memory (D3D12 L0 heap)" : "targets in VRAM");
    ComPtr<ID3D12Device> d12;
    CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12)));
    ComPtr<ID3D11Device> base;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &base, nullptr, &context));
    ComPtr<ID3D11Device1> d11;
    CHECK(base.As(&d11));
    Usage(adapter, "devices only");

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    if (inRam) {
        heap.Type = D3D12_HEAP_TYPE_CUSTOM;
        heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
        heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
    }
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = Width;
    desc.Height = Height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                 D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;

    std::vector<ComPtr<ID3D12Resource>> owners(Count);
    std::vector<ComPtr<ID3D11Texture2D>> textures(Count);
    std::vector<ComPtr<ID3D11RenderTargetView>> views(Count);
    for (UINT i = 0; i < Count; i++) {
        CHECK(d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc,
                                           D3D12_RESOURCE_STATE_COMMON, nullptr,
                                           IID_PPV_ARGS(&owners[i])));
        HANDLE handle = nullptr;
        CHECK(d12->CreateSharedHandle(owners[i].Get(), nullptr, GENERIC_ALL, nullptr, &handle));
        HRESULT opened = d11->OpenSharedResource1(handle, IID_PPV_ARGS(&textures[i]));
        CloseHandle(handle);
        CHECK(opened);
        CHECK(d11->CreateRenderTargetView(textures[i].Get(), nullptr, &views[i]));
    }
    const float colour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    for (auto& view : views) context->ClearRenderTargetView(view.Get(), colour);

    ComPtr<ID3D11Query> done;
    D3D11_QUERY_DESC query = {D3D11_QUERY_EVENT, 0};
    CHECK(base->CreateQuery(&query, &done));
    auto wait = [&] {
        context->End(done.Get());
        context->Flush();
        while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
    };
    wait();

    LARGE_INTEGER frequency, start, end;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    for (UINT pass = 0; pass < Passes; pass++)
        for (UINT i = 1; i < Count; i++)
            context->CopyResource(textures[i].Get(), textures[i - 1].Get());
    wait();
    QueryPerformanceCounter(&end);
    double ms = (end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
    Usage(adapter, "with 16 targets");
    printf("  %.2f ms per full-screen copy\n", ms / (Passes * (Count - 1)));

    // Read one pixel back to prove the copies really happened.
    D3D11_TEXTURE2D_DESC read = {};
    textures.back()->GetDesc(&read);
    read.Usage = D3D11_USAGE_STAGING;
    read.BindFlags = 0;
    read.MiscFlags = 0;
    read.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    CHECK(base->CreateTexture2D(&read, nullptr, &staging));
    context->CopyResource(staging.Get(), textures.back().Get());
    D3D11_MAPPED_SUBRESOURCE mapped;
    CHECK(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    const unsigned short* pixel = static_cast<const unsigned short*>(mapped.pData);
    printf("  pixel %04x %04x %04x %04x (expect 3400 3800 3a00 3c00)\n", pixel[0], pixel[1],
           pixel[2], pixel[3]);
    context->Unmap(staging.Get(), 0);
    return true;
}

int main() {
    ComPtr<IDXGIFactory6> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (desc.VendorId != 0x10DE) continue;
        wprintf(L"%ls\n", desc.Description);
        ComPtr<IDXGIAdapter3> nvidia;
        adapter.As(&nvidia);
        setvbuf(stdout, nullptr, _IONBF, 0);
        bool vram = Test(nvidia.Get(), false);
        bool ram = Test(nvidia.Get(), true);
        return vram && ram ? 0 : 1;
    }
    puts("no NVIDIA adapter");
    return 1;
}
