#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/build_lightmap.h"
#include "engine/build/structures.h"
#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace engine {
namespace build {

namespace {

const char* kShader = "engine/render/shaders/build_lightmap.hlsl";

struct LmConstants {
    UINT w, h;
    float fill;
    float pad;
};
static_assert(sizeof(LmConstants) == 16, "LmConstants must match build_lightmap.hlsl");

}  // namespace

bool BuildLightmap::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv_slot,
                         UINT uav_slot, const PieceTable* table, std::string& error) {
    ready_ = false;
    table_ = table;
    heap_ = heap;
    uav_slot_ = uav_slot;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!table_ || table_->size() == 0) { error = "build lightmap: no piece table"; return false; }

    types_.assign(size_t(table_->size()), Type());
    for (int i = 0; i < table_->size(); ++i) {
        const PieceDef& d = (*table_)[i];
        Type& t = types_[size_t(i)];
        t.tile_w = UINT((std::max)(1, d.lm_w));
        t.tile_h = UINT((std::max)(1, d.lm_h));
        // A tile WIDER THAN THE ATLAS could never be placed, and a loader
        // that let one through would leave every piece of that type
        // uncached with nothing said. The face cap makes this unreachable
        // at any sane density; it is checked because that is the kind of
        // thing that stops being unreachable when a constant moves.
        if (t.tile_w > kW || t.tile_h > kH) {
            char b[200];
            std::snprintf(b, sizeof b,
                          "build lightmap: %s wants a %u x %u tile, over the %u x %u atlas",
                          d.id.c_str(), t.tile_w, t.tile_h, kW, kH);
            error = b;
            return false;
        }
        t.per_band = kW / t.tile_w;
    }

    // THE FORMAT HAS TO SUPPORT A TYPED UAV STORE, and it is asked rather
    // than assumed: R11G11B10_FLOAT does not, and a driver that silently
    // writes nothing leaves every piece in the world multiplying its light
    // by a cleared zero -- a hut as a black cut-out, with no debug layer to
    // say why. Refused here, which is a line in engine_error.txt instead.
    {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT fs = {};
        fs.Format = kFormat;
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof fs)) ||
            (fs.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            error = "build lightmap: the atlas format has no typed UAV store on this device";
            return false;
        }
    }
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kW;
        td.Height = kH;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = kFormat;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                   nullptr, IID_PPV_ARGS(&tex_)))) {
            error = "build lightmap atlas";
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(srv_slot) * inc_;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = kFormat;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(tex_.Get(), &sd, h);
        h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(uav_slot) * inc_;
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = kFormat;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->CreateUnorderedAccessView(tex_.Get(), nullptr, &ud, h);
    }
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = 256;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&cb_))) ||
            FAILED(cb_->Map(0, nullptr, &cb_cpu_))) {
            error = "build lightmap constants";
            return false;
        }
    }
    {
        D3D12_DESCRIPTOR_RANGE ru = {};
        ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ru.NumDescriptors = 1;
        ru.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[2] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 1;
        p[1].DescriptorTable.pDescriptorRanges = &ru;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 2;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            error = std::string("build lightmap root: ") +
                    (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                               IID_PPV_ARGS(&root_)))) {
            error = "build lightmap CreateRootSignature";
            return false;
        }
    }
    {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kShader, "cs_lm_fill", "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&clear_pso_)))) {
            error = "build lightmap pso";
            return false;
        }
    }
    ready_ = true;
    dirty_ = true;
    return true;
}

uint32_t BuildLightmap::take(int type) {
    Type& t = types_[size_t(type)];
    if (!t.free.empty()) {
        const uint32_t o = t.free.back();
        t.free.pop_back();
        return o;
    }
    if (t.per_band == 0 || next_y_ + t.tile_h > kH) return ~0u;
    const UINT y = next_y_;
    next_y_ += t.tile_h;
    ++bands_;
    // The WHOLE BAND at once: the first slot is returned and the rest go on
    // the free list, which is what makes a fresh band's slots and a re-used
    // piece's slot the same thing to everything above.
    for (UINT k = t.per_band; k-- > 1;) t.free.push_back(y * kW + k * t.tile_w);
    return y * kW;
}

// A FULL PASS OVER THE PIECE LIST whenever the generation moves, which at
// 10,000 pieces is 10,000 hash lookups -- about a fifth of a millisecond,
// and only on a frame where something was placed, removed or damaged.
// Incremental would mean the three writers calling in, which is a fourth
// consumer for `build_world_changed` to keep in step; it is not worth it
// until a build is big enough to feel this, and the number above says
// where that is.
void BuildLightmap::sync(const Structures& s) {
    if (!ready_) return;
    if (&s == src_ && s.generation() == gen_) return;
    src_ = &s;
    gen_ = s.generation();
    ++stamp_;
    overflow_ = 0;
    const std::vector<Placed>& placed = s.pieces();
    for (const Placed& p : placed) {
        if (int(p.type) >= int(types_.size())) continue;
        auto it = slot_.find(p.id);
        if (it != slot_.end()) { it->second.stamp = stamp_; continue; }
        const uint32_t o = take(int(p.type));
        if (o == ~0u) { ++overflow_; continue; }
        Slot sl;
        sl.origin = float(o);
        sl.stamp = stamp_;
        sl.type = p.type;
        slot_.emplace(p.id, sl);
    }
    // SWEEP: anything not seen this pass is gone, and its tile goes back on
    // its own type's free list. A removal is a generation bump like any
    // other, so a bulk remove, a load and a single click all go one way.
    for (auto it = slot_.begin(); it != slot_.end();) {
        if (it->second.stamp == stamp_) { ++it; continue; }
        if (it->second.type < types_.size())
            types_[it->second.type].free.push_back(uint32_t(it->second.origin));
        it = slot_.erase(it);
    }
}

float BuildLightmap::origin_of(uint32_t id) const {
    if (!ready_) return -1.0f;
    const auto it = slot_.find(id);
    return it == slot_.end() ? -1.0f : it->second.origin;
}

size_t BuildLightmap::capacity_for(int type) const {
    if (!ready_ || type < 0 || type >= int(types_.size())) return 0;
    const Type& t = types_[size_t(type)];
    if (t.tile_h == 0 || t.per_band == 0) return 0;
    return size_t((kH - next_y_) / t.tile_h) * size_t(t.per_band) + t.free.size();
}

void BuildLightmap::set_fill(float v) {
    if (v == fill_) return;
    fill_ = v;
    dirty_ = true;
}

void BuildLightmap::record(ID3D12GraphicsCommandList* cmd) {
    if (!ready_ || !dirty_) return;
    dirty_ = false;
    LmConstants c = {};
    c.w = kW;
    c.h = kH;
    c.fill = fill_;
    std::memcpy(cb_cpu_, &c, sizeof c);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex_.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    cmd->ResourceBarrier(1, &b);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetPipelineState(clear_pso_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_->GetGPUVirtualAddress());
    D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(uav_slot_) * inc_;
    cmd->SetComputeRootDescriptorTable(1, h);
    cmd->Dispatch(kW / 16, kH / 16, 1);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}

}  // namespace build
}  // namespace engine
