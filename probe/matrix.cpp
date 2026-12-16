// Which combinations of system-memory placement, sharing and resource flags the
// discrete GPU's D3D12 driver accepts for a render target, and can D3D11 open them.
#include <windows.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>

using Microsoft::WRL::ComPtr;

int main() {
    ComPtr<IDXGIFactory1> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 ad = {};
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
        adapter->GetDesc1(&ad);
        if (ad.VendorId == 0x10DE) break;
    }
    ComPtr<ID3D12Device> d12;
    ComPtr<ID3D11Device> base;
    ComPtr<ID3D11Device1> d11;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12))) ||
        FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, &base, nullptr, nullptr)) ||
        FAILED(base.As(&d11)))
        return puts("no device"), 1;

    const D3D12_RESOURCE_FLAGS flags[] = {
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS};
    for (int ram = 0; ram < 2; ram++)
        for (int shared = 0; shared < 2; shared++)
            for (int f = 0; f < 2; f++) {
                D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT};
                if (ram) {
                    heap.Type = D3D12_HEAP_TYPE_CUSTOM;
                    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_NOT_AVAILABLE;
                    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
                }
                D3D12_RESOURCE_DESC desc = {D3D12_RESOURCE_DIMENSION_TEXTURE2D};
                desc.Width = 2560;
                desc.Height = 1440;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.SampleDesc.Count = 1;
                desc.Flags = flags[f];
                ComPtr<ID3D12Resource> resource;
                HRESULT create = d12->CreateCommittedResource(
                    &heap, shared ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource));
                printf("ram=%d shared=%d simultaneous=%d create=0x%08lx", ram, shared, f, create);
                if (SUCCEEDED(create) && shared) {
                    HANDLE handle = nullptr;
                    HRESULT share = d12->CreateSharedHandle(resource.Get(), nullptr, GENERIC_ALL,
                                                            nullptr, &handle);
                    ComPtr<ID3D11Texture2D> texture;
                    HRESULT open = SUCCEEDED(share)
                                       ? d11->OpenSharedResource1(handle, IID_PPV_ARGS(&texture))
                                       : share;
                    printf(" d3d11open=0x%08lx", open);
                    if (handle) CloseHandle(handle);
                }
                puts("");
            }
    return 0;
}
