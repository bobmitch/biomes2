#pragma once
// A bare D3D12 compute device for the particle layer's headless tests
// (--env-probe, --particle-test): no window, no swapchain, no renderer and
// no world. Running the HLSL is the point of both, so a device is needed;
// everything else would only make the tests depend on things they are not
// testing.
//
// Header-only, shared by the two tests rather than copied into each,
// because a second copy of a thing is how the two drift apart.
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstring>
#include <string>
#include <vector>

namespace engine {
namespace testgpu {

struct Device {
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    UINT64 fence_value = 0;

    bool init(std::string& error) {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
            error = "CreateDXGIFactory2 failed";
            return false;
        }
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d = {};
            adapter->GetDesc1(&d);
            if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                            IID_PPV_ARGS(&device)))) break;
            device.Reset();
        }
        if (!device) { error = "no D3D12 device"; return false; }
        D3D12_COMMAND_QUEUE_DESC qd = {};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
            error = "CreateCommandQueue failed"; return false;
        }
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                  IID_PPV_ARGS(&alloc))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) {
            error = "command list creation failed"; return false;
        }
        cmd->Close();
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
            error = "CreateFence failed"; return false;
        }
        event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        return event != nullptr;
    }

    void wait() {
        ++fence_value;
        queue->Signal(fence.Get(), fence_value);
        if (fence->GetCompletedValue() < fence_value) {
            fence->SetEventOnCompletion(fence_value, event);
            WaitForSingleObject(event, INFINITE);
        }
    }

    void begin() { alloc->Reset(); cmd->Reset(alloc.Get(), nullptr); }
    void submit() {
        cmd->Close();
        ID3D12CommandList* lists[] = {cmd.Get()};
        queue->ExecuteCommandLists(1, lists);
        wait();
    }

    // `uav` adds ALLOW_UNORDERED_ACCESS, which a buffer bound through a
    // ROOT UAV must have: root descriptors are not bounds checked and
    // there is no debug layer here, so a missing flag comes back as
    // DEVICE_HUNG rather than an error (CLAUDE.md).
    bool buffer(ComPtr<ID3D12Resource>& out, size_t bytes, D3D12_HEAP_TYPE heap,
                bool uav, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = heap;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = bytes < 256 ? 256 : bytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                       : D3D12_RESOURCE_FLAG_NONE;
        return SUCCEEDED(device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&out)));
    }

    template <class T>
    bool upload(ComPtr<ID3D12Resource>& out, const std::vector<T>& data) {
        if (!buffer(out, data.size() * sizeof(T), D3D12_HEAP_TYPE_UPLOAD, false,
                    D3D12_RESOURCE_STATE_GENERIC_READ))
            return false;
        void* p = nullptr;
        D3D12_RANGE none = {0, 0};
        if (FAILED(out->Map(0, &none, &p))) return false;
        std::memcpy(p, data.data(), data.size() * sizeof(T));
        out->Unmap(0, nullptr);
        return true;
    }
};

}  // namespace testgpu
}  // namespace engine
