// Audit of the "render targets in system memory" no-go. Runs in its own process.
//
//   audit targets      every route to a D3D11-usable render target in system memory
//   audit pressure S   fill the discrete GPU's VRAM for S seconds (to see whether
//                      Windows evicts other processes, e.g. dwm, into system memory)
#define NOMINMAX
#include <windows.h>
#include <d3d11_4.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

static const UINT Width = 2560, Height = 1440, Count = 16, Passes = 20;
static ComPtr<IDXGIAdapter3> g_adapter;

struct Usage {
    UINT64 vram, ram;
};
static Usage Now() {
    DXGI_QUERY_VIDEO_MEMORY_INFO local = {}, shared = {};
    g_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    g_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
    return {local.CurrentUsage >> 20, shared.CurrentUsage >> 20};
}

// Clears every target, copies them into each other, reads one pixel back.
// Prints where the memory sits and the cost of one full-screen copy.
static void Exercise(ID3D11Device* device, ID3D11DeviceContext* context,
                     std::vector<ComPtr<ID3D11Texture2D>>& textures, Usage before,
                     const std::function<void()>& flush) {
    std::vector<ComPtr<ID3D11RenderTargetView>> views(textures.size());
    for (size_t i = 0; i < textures.size(); i++) {
        if (FAILED(device->CreateRenderTargetView(textures[i].Get(), nullptr, &views[i]))) {
            puts("  render target view refused");
            return;
        }
    }
    const float colour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    for (auto& view : views) context->ClearRenderTargetView(view.Get(), colour);
    ComPtr<ID3D11Query> done;
    D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
    device->CreateQuery(&q, &done);
    auto wait = [&] {
        flush();
        context->End(done.Get());
        context->Flush();
        while (context->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
    };
    wait();
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (UINT p = 0; p < Passes; p++)
        for (size_t i = 1; i < textures.size(); i++)
            context->CopyResource(textures[i].Get(), textures[i - 1].Get());
    wait();
    QueryPerformanceCounter(&b);
    Usage after = Now();
    printf("  +%llu MB VRAM, +%llu MB RAM; %.2f ms per full-screen copy\n", after.vram - before.vram,
           after.ram - before.ram,
           (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart / (Passes * (textures.size() - 1)));

    D3D11_TEXTURE2D_DESC d;
    textures.back()->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    device->CreateTexture2D(&d, nullptr, &staging);
    context->CopyResource(staging.Get(), textures.back().Get());
    wait();
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
        auto px = static_cast<const unsigned short*>(m.pData);
        printf("  pixel %04x %04x %04x %04x (%s)\n", px[0], px[1], px[2], px[3],
               px[0] == 0x3400 && px[3] == 0x3c00 ? "correct" : "WRONG");
        context->Unmap(staging.Get(), 0);
    }
}

static D3D12_RESOURCE_DESC TargetDesc(D3D12_RESOURCE_FLAGS extra, D3D12_TEXTURE_LAYOUT layout) {
    D3D12_RESOURCE_DESC desc = {D3D12_RESOURCE_DIMENSION_TEXTURE2D};
    desc.Width = Width;
    desc.Height = Height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Layout = layout;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | extra;
    return desc;
}

static D3D12_HEAP_PROPERTIES SystemMemoryHeap() {
    D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_CUSTOM};
    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
    return heap;
}

// D3D12 resources opened in a plain D3D11 device through a shared handle.
static void SharedRoute(const char* label, D3D12_HEAP_FLAGS heapFlags, D3D12_RESOURCE_DESC desc,
                        D3D12_HEAP_PROPERTIES heap) {
    printf("%s\n", label);
    ComPtr<ID3D12Device> d12;
    ComPtr<ID3D11Device> base;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Device1> d11;
    D3D12CreateDevice(g_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12));
    D3D11CreateDevice(g_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                      D3D11_SDK_VERSION, &base, nullptr, &context);
    base.As(&d11);
    Usage before = Now();
    std::vector<ComPtr<ID3D12Resource>> owners(Count);
    std::vector<ComPtr<ID3D11Texture2D>> textures(Count);
    for (UINT i = 0; i < Count; i++) {
        HRESULT hr = d12->CreateCommittedResource(&heap, heapFlags, &desc,
                                                  D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                  IID_PPV_ARGS(&owners[i]));
        if (FAILED(hr)) return (void)printf("  D3D12 create 0x%08lx\n", hr);
        HANDLE handle = nullptr;
        hr = d12->CreateSharedHandle(owners[i].Get(), nullptr, GENERIC_ALL, nullptr, &handle);
        if (FAILED(hr)) return (void)printf("  share 0x%08lx\n", hr);
        hr = d11->OpenSharedResource1(handle, IID_PPV_ARGS(&textures[i]));
        CloseHandle(handle);
        if (FAILED(hr)) {
            Usage held = Now();
            return (void)printf("  D3D11 open 0x%08lx (D3D12 side alone: +%llu MB VRAM, +%llu MB RAM"
                                " for %u)\n", hr, held.vram - before.vram, held.ram - before.ram,
                                i + 1);
        }
    }
    Exercise(base.Get(), context.Get(), textures, before, [] {});
}

// D3D11 running on top of D3D12 (D3D11On12): D3D12 resources wrapped as D3D11 textures.
static void On12Route() {
    puts("D3D11On12, D3D12 targets in system memory, wrapped");
    ComPtr<ID3D12Device> d12;
    D3D12CreateDevice(g_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12));
    D3D12_COMMAND_QUEUE_DESC qd = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    ComPtr<ID3D12CommandQueue> queue;
    d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    IUnknown* queues[] = {queue.Get()};
    ComPtr<ID3D11Device> base;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11On12CreateDevice(d12.Get(), 0, nullptr, 0, queues, 1, 0, &base, &context,
                                       nullptr);
    if (FAILED(hr)) return (void)printf("  D3D11On12CreateDevice 0x%08lx\n", hr);
    ComPtr<ID3D11On12Device> on12;
    base.As(&on12);
    Usage before = Now();
    auto heap = SystemMemoryHeap();
    auto desc = TargetDesc(D3D12_RESOURCE_FLAG_NONE, D3D12_TEXTURE_LAYOUT_UNKNOWN);
    std::vector<ComPtr<ID3D12Resource>> owners(Count);
    std::vector<ComPtr<ID3D11Texture2D>> textures(Count);
    std::vector<ID3D11Resource*> raw(Count);
    for (UINT i = 0; i < Count; i++) {
        hr = d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                          D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                          IID_PPV_ARGS(&owners[i]));
        if (FAILED(hr)) return (void)printf("  D3D12 create 0x%08lx\n", hr);
        D3D11_RESOURCE_FLAGS flags = {D3D11_BIND_RENDER_TARGET};
        hr = on12->CreateWrappedResource(owners[i].Get(), &flags,
                                         D3D12_RESOURCE_STATE_RENDER_TARGET,
                                         D3D12_RESOURCE_STATE_RENDER_TARGET,
                                         IID_PPV_ARGS(&textures[i]));
        if (FAILED(hr)) return (void)printf("  wrap 0x%08lx\n", hr);
        raw[i] = textures[i].Get();
    }
    on12->AcquireWrappedResources(raw.data(), Count);
    Exercise(base.Get(), context.Get(), textures, before, [&] {
        on12->ReleaseWrappedResources(raw.data(), Count);
        context->Flush();
        on12->AcquireWrappedResources(raw.data(), Count);
    });
    on12->ReleaseWrappedResources(raw.data(), Count);
}

static void Targets() {
    {
        puts("baseline: plain D3D11 render targets");
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D11CreateDevice(g_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                          D3D11_SDK_VERSION, &device, nullptr, &context);
        Usage before = Now();
        D3D11_TEXTURE2D_DESC d = {Width, Height, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0},
                                  D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
        std::vector<ComPtr<ID3D11Texture2D>> textures(Count);
        for (auto& t : textures) device->CreateTexture2D(&d, nullptr, &t);
        Exercise(device.Get(), context.Get(), textures, before, [] {});
    }
    D3D12_HEAP_PROPERTIES vram = {D3D12_HEAP_TYPE_DEFAULT};
    SharedRoute("D3D12 shared, VRAM", D3D12_HEAP_FLAG_SHARED,
                TargetDesc(D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
                           D3D12_TEXTURE_LAYOUT_UNKNOWN), vram);
    SharedRoute("D3D12 shared, system memory (L0)", D3D12_HEAP_FLAG_SHARED,
                TargetDesc(D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
                           D3D12_TEXTURE_LAYOUT_UNKNOWN), SystemMemoryHeap());

    ComPtr<ID3D12Device> d12;
    D3D12CreateDevice(g_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12));
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
    d12->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options);
    printf("driver: CrossAdapterRowMajorTextureSupported=%d\n",
           options.CrossAdapterRowMajorTextureSupported);
    SharedRoute("D3D12 cross-adapter row-major (lives in system memory)",
                D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER,
                TargetDesc(D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER, D3D12_TEXTURE_LAYOUT_ROW_MAJOR),
                vram);
    On12Route();
}

static void Pressure(int seconds) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D11CreateDevice(g_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                      D3D11_SDK_VERSION, &device, nullptr, &context);
    DXGI_ADAPTER_DESC desc;
    g_adapter->GetDesc(&desc);
    const UINT64 target = desc.DedicatedVideoMemory - (256ull << 20);
    D3D11_TEXTURE2D_DESC d = {4096, 4096, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                              D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};  // 64 MB each
    std::vector<ComPtr<ID3D11RenderTargetView>> views;
    const float colour[4] = {1, 0, 0, 1};
    UINT64 mine = 0;
    while (mine < target) {
        ComPtr<ID3D11Texture2D> t;
        ComPtr<ID3D11RenderTargetView> v;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &t)) ||
            FAILED(device->CreateRenderTargetView(t.Get(), nullptr, &v)))
            break;
        context->ClearRenderTargetView(v.Get(), colour);
        views.push_back(v);
        mine += 64ull << 20;
    }
    printf("allocated %llu MB\n", mine >> 20);
    for (int s = 0; s < seconds; s++) {
        for (auto& v : views) context->ClearRenderTargetView(v.Get(), colour);  // keep it in use
        context->Flush();
        DXGI_QUERY_VIDEO_MEMORY_INFO local = {};
        g_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
        printf("t=%2ds  mine resident %5llu MB  budget %5llu MB\n", s, local.CurrentUsage >> 20,
               local.Budget >> 20);
        Sleep(1000);
    }
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    ComPtr<IDXGIFactory1> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        adapter->GetDesc1(&d);
        if (d.VendorId == 0x10DE) {
            adapter.As(&g_adapter);
            break;
        }
    }
    if (!g_adapter) return puts("no NVIDIA adapter"), 1;
    std::string mode = argc > 1 ? argv[1] : "targets";
    if (mode == "targets") Targets();
    else if (mode == "pressure") Pressure(argc > 2 ? atoi(argv[2]) : 30);
    return 0;
}
