#include "engine/render/far_wakes.h"
#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {

void FarWakes::update(float dt, const std::vector<Wakes::Source>& sources, float max_age_s) {
    now_ += double(dt > 0.0f ? dt : 0.0f);
    for (Track& tr : tracks_) tr.seen = false;
    for (const Wakes::Source& s : sources) {
        if (!s.hull || s.pressure_m <= 0.0f) continue;
        Track* tr = nullptr;
        for (Track& t : tracks_)
            if (t.id == s.owner) tr = &t;
        if (!tr) {
            tracks_.push_back(Track());
            tr = &tracks_.back();
            tr->id = s.owner;
            tr->head = Crumb{s.x, s.z, now_, 0.0f};
            tr->laid.push_front(tr->head);
        }
        // The speed from how far the head moved, eased over a second (a
        // frame's own step is noise).
        const float dx = s.x - tr->head.x, dz = s.z - tr->head.z;
        const float inst = dt > 1e-4f ? std::sqrt(dx * dx + dz * dz) / dt : tr->U;
        tr->U += ((std::min)(inst, 30.0f) - tr->U) * (1.0f - std::exp(-(dt > 0.0f ? dt : 0.0f) / 1.0f));
        tr->al = s.along;
        tr->ac = s.across;
        tr->p = s.pressure_m;
        tr->seen = true;
        tr->head = Crumb{s.x, s.z, now_, tr->U};
        // A track whose crumbs have all aged out while its hull stayed -- a
        // raft moored for 90 s, or a night slept, which jumps the clock ten
        // minutes in one frame -- starts again from where the hull is. (It
        // read the front of an EMPTY list here: the crash on waking.)
        if (tr->laid.empty()) {
            tr->laid.push_front(tr->head);
            continue;
        }
        const Crumb& last = tr->laid.front();
        const float lx = s.x - last.x, lz = s.z - last.z;
        if (lx * lx + lz * lz >= kSpacing * kSpacing) {
            tr->laid.push_front(tr->head);
            while (tr->laid.size() > size_t(FW_CRUMBS - 1)) tr->laid.pop_back();
        }
    }
    // Old crumbs go; a track nobody presses any more goes once all of it has.
    for (Track& tr : tracks_)
        while (!tr.laid.empty() && now_ - tr.laid.back().t > double(max_age_s)) tr.laid.pop_back();
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(),
                                 [&](const Track& t) { return !t.seen && t.laid.empty(); }),
                  tracks_.end());
}

void FarWakes::pack(std::vector<fw_float4>& out, const Params& p, float cx, float cz) const {
    out.assign(FW_FLOAT4S, fw_float4{0, 0, 0, 0});
    std::vector<const Track*> order;
    for (const Track& t : tracks_) order.push_back(&t);
    std::sort(order.begin(), order.end(), [&](const Track* a, const Track* b) {
        const float da = (a->head.x - cx) * (a->head.x - cx) + (a->head.z - cz) * (a->head.z - cz);
        const float db = (b->head.x - cx) * (b->head.x - cx) + (b->head.z - cz) * (b->head.z - cz);
        return da < db;
    });
    int nh = 0;
    for (const Track* t : order) {
        if (nh >= FW_MAX_HULLS) break;
        // The crumbs, newest first: the hull itself while it is still
        // pressing, then what it laid. Times are relative to now.
        std::vector<Crumb> cr;
        if (t->seen) cr.push_back(t->head);
        for (const Crumb& c : t->laid) {
            if (cr.size() >= size_t(FW_CRUMBS)) break;
            const Crumb& prev = cr.empty() ? c : cr.back();
            if (!cr.empty() && (c.x - prev.x) * (c.x - prev.x) + (c.z - prev.z) * (c.z - prev.z) < 0.01f) continue;
            cr.push_back(c);
        }
        if (cr.size() < 2) continue;
        const int base = FW_HEADER + nh * FW_HULL_STRIDE;
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f}, len = 0.0f;
        for (size_t i = 0; i < cr.size(); ++i) {
            out[size_t(base + 2) + i] = fw_float4{cr[i].x, cr[i].z, float(cr[i].t - now_), cr[i].U};
            lo[0] = (std::min)(lo[0], cr[i].x); lo[1] = (std::min)(lo[1], cr[i].z);
            hi[0] = (std::max)(hi[0], cr[i].x); hi[1] = (std::max)(hi[1], cr[i].z);
            if (i) len += std::sqrt((cr[i].x - cr[i - 1].x) * (cr[i].x - cr[i - 1].x) +
                                    (cr[i].z - cr[i - 1].z) * (cr[i].z - cr[i - 1].z));
        }
        // The wedge reaches tan(19.5 deg) of the track's length aside, and
        // the slick a few metres.
        const float pad = FW_CUSP * 1.15f * len + 12.0f;
        out[size_t(base)] = fw_float4{t->al, t->ac, t->p, float(cr.size())};
        out[size_t(base + 1)] = fw_float4{lo[0] - pad, lo[1] - pad, hi[0] + pad, hi[1] + pad};
        ++nh;
    }
    out[0] = fw_float4{float(nh), float(FW_CRUMBS), 0.0f, p.gain};
    out[1] = fw_float4{p.slick, p.slick_s, p.damp0, p.damp_short};
    out[2] = fw_float4{p.kmax, p.spread, 0.0f, 0.0f};
}

bool FarWakes::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, unsigned srv_slot, unsigned uav_slot,
                    std::string& error) {
    heap_ = heap;
    uav_slot_ = uav_slot;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto upload = [&](ComPtr<ID3D12Resource>& out, UINT64 bytes, void** map) -> bool {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = bytes;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&out))))
            return false;
        return SUCCEEDED(out->Map(0, nullptr, map));
    };
    for (int f = 0; f < 2; ++f)
        if (!upload(buf_[f], UINT64(FW_FLOAT4S) * 16, &buf_map_[f]) || !upload(cb_[f], 256, &cb_map_[f])) {
            error = "far wake buffers";
            return false;
        }
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kN;
        td.Height = kN;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                   nullptr, IID_PPV_ARGS(&tex_)))) {
            error = "far wake texture";
            return false;
        }
        tex_is_uav_ = true;
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(srv_slot) * inc_;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(tex_.Get(), &sd, h);
        h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(uav_slot) * inc_;
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->CreateUnorderedAccessView(tex_.Get(), nullptr, &ud, h);
    }
    {
        D3D12_DESCRIPTOR_RANGE ru = {};
        ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ru.NumDescriptors = 1;
        ru.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[3] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[1].Descriptor.ShaderRegister = 0;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable.NumDescriptorRanges = 1;
        p[2].DescriptorTable.pDescriptorRanges = &ru;
        for (int k = 0; k < 3; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 3;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
            FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
            error = "far wake root signature";
            if (err) error += std::string(": ") + static_cast<const char*>(err->GetBufferPointer());
            return false;
        }
    }
    ComPtr<ID3DBlob> cs;
    if (!compile_shader("engine/render/shaders/far_wakes.hlsl", "cs_far", "cs_5_1", cs, error)) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
    cd.pRootSignature = root_.Get();
    cd.CS.pShaderBytecode = cs->GetBufferPointer();
    cd.CS.BytecodeLength = cs->GetBufferSize();
    if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&pso_)))) {
        error = "far wake pso";
        return false;
    }
    ready_ = true;
    return true;
}

void FarWakes::prepare(const Params& p, float cx, float cz, const float cover[3], bool on) {
    active_ = false;
    if (!ready_ || !on) return;
    pack(pack_, p, cx, cz);
    if (pack_.empty() || pack_[0].x < 1.0f) return;
    const float half = 0.5f * float(kN) * kTexel;
    corner_[0] = std::floor((cx - half) / kTexel) * kTexel;
    corner_[1] = std::floor((cz - half) / kTexel) * kTexel;
    cover_[0] = cover[0];
    cover_[1] = cover[1];
    cover_[2] = cover[2];
    active_ = true;
}

void FarWakes::record(ID3D12GraphicsCommandList* cmd, unsigned frame) {
    if (!active_ || frame > 1u) return;
    std::memcpy(buf_map_[frame], pack_.data(), pack_.size() * sizeof(fw_float4));
    const float cb[8] = {corner_[0], corner_[1], kTexel, float(kN), cover_[0], cover_[1], cover_[2], 0.0f};
    std::memcpy(cb_map_[frame], cb, sizeof cb);
    auto tr = [&](D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = tex_.Get();
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        cmd->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES srv =
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (!tex_is_uav_) tr(srv, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[frame]->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(1, buf_[frame]->GetGPUVirtualAddress());
    D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(uav_slot_) * inc_;
    cmd->SetComputeRootDescriptorTable(2, h);
    cmd->SetPipelineState(pso_.Get());
    cmd->Dispatch(kN / 8, kN / 8, 1);
    tr(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, srv);
    tex_is_uav_ = false;
}

void FarWakes::window(float out[4]) const {
    out[0] = corner_[0];
    out[1] = corner_[1];
    out[2] = 1.0f / (float(kN) * kTexel);
    out[3] = active_ ? 1.0f : 0.0f;
}

}  // namespace engine
