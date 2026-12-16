// VRAM pressure trigger: fills the NVIDIA GPU's local memory past its budget with
// high-priority resident buffers so the driver evicts other processes (dwm.exe), holds,
// then frees everything. Used to test whether dwm.exe keeps memory after an eviction.
//   pressure.exe [cycles=1] [hold_ms=3000] [percent_of_budget=110]
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
using Microsoft::WRL::ComPtr;

int main(int argc, char** argv) {
    int cycles = argc > 1 ? atoi(argv[1]) : 1;
    int holdMs = argc > 2 ? atoi(argv[2]) : 3000;
    int percent = argc > 3 ? atoi(argv[3]) : 110;

    ComPtr<IDXGIFactory6> f; CreateDXGIFactory2(0, IID_PPV_ARGS(&f));
    ComPtr<IDXGIAdapter3> ad;
    for (UINT i = 0; ; i++) {
        ComPtr<IDXGIAdapter1> a; if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
        if (d.VendorId == 0x10DE) { a.As(&ad); break; }
    }
    if (!ad) { printf("no NVIDIA adapter\n"); return 1; }
    ComPtr<ID3D12Device1> dev;
    if (FAILED(D3D12CreateDevice(ad.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) { printf("device failed\n"); return 1; }

    const UINT64 chunk = 128ull << 20;
    for (int c = 0; c < cycles; c++) {
        DXGI_QUERY_VIDEO_MEMORY_INFO mi; ad->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi);
        UINT64 target = mi.Budget * percent / 100;
        std::vector<ComPtr<ID3D12Resource>> bufs; std::vector<ID3D12Pageable*> pg;
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC rd{}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = chunk; rd.Height = 1;
        rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        UINT64 got = 0;
        while (got < target) {
            ComPtr<ID3D12Resource> r;
            if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r)))) break;
            bufs.push_back(r); pg.push_back(r.Get()); got += chunk;
        }
        std::vector<D3D12_RESIDENCY_PRIORITY> pri(pg.size(), D3D12_RESIDENCY_PRIORITY_MAXIMUM);
        dev->SetResidencyPriority((UINT)pg.size(), pg.data(), pri.data());
        HRESULT hr = dev->MakeResident((UINT)pg.size(), pg.data());
        ad->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi);
        printf("cycle %d: budget %llu MB, allocated %llu MB, MakeResident 0x%08lx, local usage %llu MB\n",
               c + 1, mi.Budget >> 20, got >> 20, hr, mi.CurrentUsage >> 20);
        Sleep(holdMs);
        bufs.clear();   // release everything
        Sleep(1500);
    }
    return 0;
}
