#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/render/build_field.h"
#include "engine/build/structures.h"
#include "engine/render/shader_compile.h"
#include "engine/render/shader_heaps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {

constexpr float BuildField::kGather;

namespace {
const D3D12_RESOURCE_STATES kRead =
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
}  // namespace

bool BuildField::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, std::string& error) {
    ready_ = false;
    dev_ = device;
    heap_ = heap;
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        td.Width = BG_FX;
        td.Height = BG_FY;
        td.DepthOrArraySize = BG_FZ;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&field_)))) {
            error = "build field volume";
            return false;
        }
    }
    for (int f = 0; f < 2; ++f) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = sizeof(Constants);
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&cb_[f])))) {
            error = "build field constants";
            return false;
        }
        cb_[f]->Map(0, nullptr, &cb_cpu_[f]);
        std::memset(cb_cpu_[f], 0, sizeof(Constants));
    }
    const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu = [&](UINT s) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(s) * inc;
        return h;
    };
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R16_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture3D.MipLevels = 1;
        device->CreateShaderResourceView(field_.Get(), &sd, cpu(kSrv));
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = BG_FZ;
        device->CreateUnorderedAccessView(field_.Get(), nullptr, &ud, cpu(kUav));
    }
    {
        D3D12_DESCRIPTOR_RANGE ur = {};
        ur.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur.NumDescriptors = 1;
        ur.BaseShaderRegister = 0;
        ur.OffsetInDescriptorsFromTableStart = kUav;
        D3D12_ROOT_PARAMETER p[2] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 1;
        p[1].DescriptorTable.pDescriptorRanges = &ur;
        for (int k = 0; k < 2; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 2;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            error = std::string("build field root: ") +
                    (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                               IID_PPV_ARGS(&root_)))) {
            error = "build field CreateRootSignature";
            return false;
        }
    }
    ComPtr<ID3DBlob> cs;
    if (!compile_shader("engine/render/shaders/build_field.hlsl", "cs_build_field", "cs_5_1", cs, error))
        return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
    cd.pRootSignature = root_.Get();
    cd.CS.pShaderBytecode = cs->GetBufferPointer();
    cd.CS.BytecodeLength = cs->GetBufferSize();
    if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&pso_)))) {
        error = "build field pso";
        return false;
    }
    ready_ = true;
    return true;
}

size_t BuildField::gather(const build::Structures* structures, const float cam[3],
                          unsigned long long frame) {
    boxes_ = 0;
    filled_ = false;
    if (!ready_ || !structures) return 0;
    build::Structures::Box bx[BG_BOXES];
    boxes_ = structures->boxes_near(cam, kGather, size_t(BG_BOXES), bx);
    if (boxes_ == 0) return 0;
    // Snapped to the cell grid, so the field does not crawl under a walking
    // camera: a sample's cell is the same cell from one frame to the next.
    for (int k = 0; k < 3; ++k) {
        const float half = 0.5f * kBgCell * float(k == 1 ? BG_FY : BG_FX);
        origin_[k] = std::floor((cam[k] - half) / kBgCell) * kBgCell;
    }
    // The ray set's turn. The rings are kBgTurn apart in azimuth, so with a
    // fixed set a room's brightness would STEP as the hut is turned and a
    // doorway would be worth one ray or two depending which way it faced.
    // Jittered per FRAME, not per cell: a per-cell turn is grain in the
    // field itself, which trilinear interpolation spreads rather than
    // removes, where TAA averages a whole-field wobble away.
    unsigned h = unsigned(frame) * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    const float t = float(h & 0xFFFFFFu) * (kBgTurn / 16777216.0f);
    turn_[0] = std::cos(t);
    turn_[1] = std::sin(t);
    for (int k = 0; k < 3; ++k) c_.origin[k] = origin_[k];
    c_.origin[3] = kBgCell;
    c_.turn[0] = turn_[0];
    c_.turn[1] = turn_[1];
    c_.turn[2] = float(boxes_);
    c_.turn[3] = 0.0f;
    std::memset(c_.box, 0, sizeof c_.box);
    for (size_t i = 0; i < boxes_; ++i) {
        float* a = c_.box[2 * i];
        float* b = c_.box[2 * i + 1];
        a[0] = bx[i].c[0]; a[1] = bx[i].c[1]; a[2] = bx[i].c[2]; a[3] = bx[i].cs;
        b[0] = bx[i].h[0]; b[1] = bx[i].h[1]; b[2] = bx[i].h[2]; b[3] = bx[i].sn;
    }
    return boxes_;
}

void BuildField::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || boxes_ == 0) return;
    const UINT f = frame & 1u;
    std::memcpy(cb_cpu_[f], &c_, sizeof c_);
    auto tr = [&](D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = field_.Get();
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &rb);
    };
    tr(kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bind_shader_heaps(cmd);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[f]->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cmd->SetPipelineState(pso_.Get());
    cmd->Dispatch(BG_FX / 4, BG_FY / 4, BG_FZ / 4);
    tr(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kRead);
    filled_ = true;
}

void BuildField::constants(float out[4]) const {
    for (int k = 0; k < 3; ++k) out[k] = origin_[k];
    out[3] = kBgCell;
}

float BuildField::enclosure_at(const float p[3], float floor_) const {
    if (boxes_ == 0) return 1.0f;
    // Out of the first piece that holds the point, as the shader does.
    float q[3] = {p[0], p[1], p[2]};
    for (size_t e = 0; e < boxes_; ++e) {
        const float* a = c_.box[2 * e];
        const float* b = c_.box[2 * e + 1];
        const float dw[3] = {q[0] - a[0], q[1] - a[1], q[2] - a[2]};
        if (dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2] > b[0] * b[0] + b[1] * b[1] + b[2] * b[2] + 0.2f)
            continue;
        const float ox = dw[0] * a[3] + dw[2] * b[3], oz = -dw[0] * b[3] + dw[2] * a[3];
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        bg_box_escape(ox, dw[1], oz, b[0], b[1], b[2], px, py, pz);
        if (px != 0.0f || py != 0.0f || pz != 0.0f) {
            q[0] += px * a[3] - pz * b[3];
            q[1] += py;
            q[2] += px * b[3] + pz * a[3];
            break;
        }
    }
    unsigned mask = 0u;
    for (size_t i = 0; i < boxes_ && mask != kBgAll; ++i) {
        const float* a = c_.box[2 * i];
        const float* b = c_.box[2 * i + 1];
        mask = bg_box_rays(mask, q[0] - a[0], q[1] - a[1], q[2] - a[2], a[3], b[3], b[0], b[1], b[2],
                           turn_[0], turn_[1]);
    }
    return bg_enclosure(bg_open(mask), floor_);
}

}  // namespace engine
