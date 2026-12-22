#include "engine/render/whitecaps.h"
#include "engine/render/shader_compile.h"

#include <cmath>
#include <cstring>

namespace engine {

namespace {
// Matches cbuffer WhitecapConstants in whitecaps.hlsl.
struct WhitecapConstants {
    float amp[WW_WAVES];
    float steep_q, time, dt, tau;
    int   lo[2], lo_prev[2];
    float wind_v[4];
    float drift[2]; float roughness; unsigned prime;
    unsigned row0; float texel; float pad[2];
};
static_assert(sizeof(WhitecapConstants) == 128 + 80, "WhitecapConstants must match whitecaps.hlsl");
const UINT kStrips = 4;
const UINT kCbStride = 256;
}  // namespace

bool Whitecaps::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv_slot, UINT uav_slot, std::string& error) {
    ready_ = false;
    heap_ = heap;
    uav_ = uav_slot;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = kSize;
    td.Height = kSize;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R32_FLOAT;   // read and written in place: the one float format every card loads from a UAV
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                               nullptr, IID_PPV_ARGS(&tex_)))) {
        error = "whitecap map";
        return false;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(srv_slot) * inc_;
    device->CreateShaderResourceView(tex_.Get(), nullptr, h);
    h = heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(uav_slot) * inc_;
    device->CreateUnorderedAccessView(tex_.Get(), nullptr, nullptr, h);
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd = {};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = kCbStride * kStrips;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (int f = 0; f < 2; ++f) {
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&cb_[f])))) {
            error = "whitecap constants";
            return false;
        }
        cb_[f]->Map(0, nullptr, &cb_cpu_[f]);
    }
    D3D12_DESCRIPTOR_RANGE ru = {};
    ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ru.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER p[2] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[1].DescriptorTable.NumDescriptorRanges = 1;
    p[1].DescriptorTable.pDescriptorRanges = &ru;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 2;
    rsd.pParameters = p;
    ComPtr<ID3DBlob> sig, err, cs;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
        error = "whitecap root signature";
        return false;
    }
    if (!compile_shader("engine/render/shaders/whitecaps.hlsl", "cs_main", "cs_5_1", cs, error)) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
    cd.pRootSignature = root_.Get();
    cd.CS.pShaderBytecode = cs->GetBufferPointer();
    cd.CS.BytecodeLength = cs->GetBufferSize();
    if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&pso_)))) {
        error = "whitecap pso";
        return false;
    }
    fresh_ = true;
    readable_ = false;
    ready_ = true;
    return true;
}

void Whitecaps::update(float cam_x, float cam_z, float time, const WwSea& sea, float roughness,
                       const float wind_v[4], const float drift[2]) {
    // The clock turned back or jumped (a night slept through): start over.
    if (time < time_ || time > time_ + 2.0f) fresh_ = true;
    time_ = time;
    sea_ = sea;
    rough_ = roughness;
    for (int k = 0; k < 4; ++k) wind_v_[k] = wind_v[k];
    drift_[0] = drift[0];
    drift_[1] = drift[1];
    lo_[0] = int(std::floor(cam_x / kTexel)) - kSize / 2;
    lo_[1] = int(std::floor(cam_z / kTexel)) - kSize / 2;
    q_ = ww_local(sea, 1.0e4f, 1.0f, 0.0f).y;
}

void Whitecaps::window(float out[4]) const {
    out[0] = (float(lo_[0]) + 0.5f * kSize) * kTexel;
    out[1] = (float(lo_[1]) + 0.5f * kSize) * kTexel;
    out[2] = 1.0f / (kSize * kTexel);
    out[3] = ready_ ? 1.0f : 0.0f;
}

void Whitecaps::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_) return;
    auto tr = [&](D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = tex_.Get();
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &rb);
    };
    if (readable_) tr(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    D3D12_GPU_DESCRIPTOR_HANDLE t = heap_->GetGPUDescriptorHandleForHeapStart();
    t.ptr += UINT64(uav_) * inc_;
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootDescriptorTable(1, t);
    cmd->SetPipelineState(pso_.Get());
    // Starting over, every strip at once; else the next of the four.
    const UINT n = fresh_ ? kStrips : 1u;
    for (UINT i = 0; i < n; ++i) {
        const UINT s = fresh_ ? i : strip_;
        WhitecapConstants c = {};
        for (int k = 0; k < WW_WAVES; ++k) c.amp[k] = sea_.amp[k];
        c.steep_q = q_;
        c.time = time_;
        c.dt = time_ - strip_t_[s];
        c.tau = 2.6f + 2.0f * rough_;
        for (int k = 0; k < 2; ++k) {
            c.lo[k] = lo_[k];
            c.lo_prev[k] = strip_lo_[s][k];
            c.drift[k] = drift_[k];
            strip_lo_[s][k] = lo_[k];
        }
        for (int k = 0; k < 4; ++k) c.wind_v[k] = wind_v_[k];
        c.roughness = rough_;
        c.prime = fresh_ ? 1u : 0u;
        c.row0 = s * (kSize / kStrips);
        c.texel = kTexel;
        strip_t_[s] = time_;
        std::memcpy(static_cast<char*>(cb_cpu_[frame & 1u]) + kCbStride * i, &c, sizeof c);
        cmd->SetComputeRootConstantBufferView(0, cb_[frame & 1u]->GetGPUVirtualAddress() + kCbStride * i);
        cmd->Dispatch(kSize / 8, kSize / kStrips / 8, 1);
    }
    strip_ = (strip_ + 1u) % kStrips;
    fresh_ = false;
    tr(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    readable_ = true;
}

}  // namespace engine
