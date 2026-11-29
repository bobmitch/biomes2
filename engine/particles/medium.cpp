#include "engine/particles/medium.h"

#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace engine {

namespace {

// Must match cbuffer MediumConstants in shaders/medium.hlsl.
struct MediumConstants {
    int origin[4];
    int prev_origin[4];
    int dims[4];
    float step[4];
    float wind[4];
    float decay[4];
    float extra[4];
    float emit[MediumField::kMaxEmitters][4];
    float emit2[MediumField::kMaxEmitters][4];
};
static_assert(sizeof(MediumConstants) == 368, "MediumConstants must match medium.hlsl");

bool make_buffer(ID3D12Device* d, Microsoft::WRL::ComPtr<ID3D12Resource>& out, size_t bytes,
                 D3D12_HEAP_TYPE heap, bool uav, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes < 256 ? 256 : bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    // A buffer bound through a ROOT UAV must carry this flag (CLAUDE.md:
    // without it the whole thing shows up as DEVICE_HUNG, and there is no
    // debug layer here to say otherwise).
    rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    return SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr,
                                                IID_PPV_ARGS(&out)));
}

}  // namespace

bool MediumField::init(ID3D12Device* device, const particles::ParticleTable& table,
                  ID3D12DescriptorHeap* heap, UINT first_slot, std::string& error) {
    device_ = device;
    heap_ = heap;
    first_ = first_slot;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    kind_ = -1;
    for (size_t i = 0; i < table.kinds.size(); ++i)
        if (table.kinds[i].layer == particles::Layer::Medium) { kind_ = int(i); break; }
    if (kind_ < 0) { ready_ = true; return true; }   // no medium row: nothing to build
    row_ = table.kinds[size_t(kind_)].medium;

    // Two volumes of density and temperature, ping-ponged. 4 MB each, which
    // is less than one of the scans and far less than an allocator for a
    // sparse store would cost to write, let alone to debug.
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    td.Width = kNx;
    td.Height = kNy;
    td.DepthOrArraySize = kNz;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R16G16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    for (int i = 0; i < 2; ++i) {
        // A: writable from the first frame; B: readable, as the frame after
        // one of these passes leaves them (record() keeps that invariant).
        const D3D12_RESOURCE_STATES st = i == 0 ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                                                : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, st, nullptr,
                                                    IID_PPV_ARGS(&vol_[i])))) {
            error = "medium: volume creation failed";
            return false;
        }
    }
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < 2; ++i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R16G16_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture3D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE s = h;
        s.ptr += SIZE_T(first_ + UINT(i)) * inc_;
        device_->CreateShaderResourceView(vol_[i].Get(), &sd, s);
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16G16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = kNz;
        D3D12_CPU_DESCRIPTOR_HANDLE u = h;
        u.ptr += SIZE_T(first_ + 2u + UINT(i)) * inc_;
        device_->CreateUnorderedAccessView(vol_[i].Get(), nullptr, &ud, u);
    }

    // The block flags, and the active list with the indirect dispatch's
    // arguments living in the three slots past it.
    if (!make_buffer(device_.Get(), blocks_, size_t(kBlocks) * sizeof(UINT), D3D12_HEAP_TYPE_DEFAULT,
                     true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !make_buffer(device_.Get(), list_, size_t(kBlocks + 3) * sizeof(UINT), D3D12_HEAP_TYPE_DEFAULT,
                     true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) {
        error = "medium: buffer creation failed";
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        if (!make_buffer(device_.Get(), count_rb_[i], 256, D3D12_HEAP_TYPE_READBACK, false,
                         D3D12_RESOURCE_STATE_COPY_DEST)) {
            error = "medium: block-count readback creation failed";
            return false;
        }
        if (!make_buffer(device_.Get(), cb_[i], 512, D3D12_HEAP_TYPE_UPLOAD, false,
                         D3D12_RESOURCE_STATE_GENERIC_READ)) {
            error = "medium: constant buffer creation failed";
            return false;
        }
        D3D12_RANGE none = {0, 0};
        if (FAILED(cb_[i]->Map(0, &none, &cb_cpu_[i]))) {
            error = "medium: constant Map failed";
            return false;
        }
        std::memset(cb_cpu_[i], 0, 512);
    }

    // b0, a one-SRV table (the previous volume), a one-UAV table (this
    // frame's), and two root UAVs for the flags and the list.
    D3D12_DESCRIPTOR_RANGE r_srv = {};
    r_srv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    r_srv.NumDescriptors = 1;
    r_srv.BaseShaderRegister = 0;
    D3D12_DESCRIPTOR_RANGE r_uav = {};
    r_uav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    r_uav.NumDescriptors = 1;
    r_uav.BaseShaderRegister = 0;
    // The world's two SRVs (the occupancy and the top surface, adjacent in
    // the heap) and the sky-access UAV, which stays in UAV state and is
    // read through it rather than transitioned for one fetch.
    D3D12_DESCRIPTOR_RANGE r_world = {};
    r_world.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    r_world.NumDescriptors = 2;
    r_world.BaseShaderRegister = 1;
    D3D12_DESCRIPTOR_RANGE r_sky = {};
    r_sky.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    r_sky.NumDescriptors = 1;
    r_sky.BaseShaderRegister = 3;
    D3D12_ROOT_PARAMETER rp[9] = {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[1].DescriptorTable.NumDescriptorRanges = 1;
    rp[1].DescriptorTable.pDescriptorRanges = &r_srv;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[2].DescriptorTable.NumDescriptorRanges = 1;
    rp[2].DescriptorTable.pDescriptorRanges = &r_uav;
    rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[3].Descriptor.ShaderRegister = 1;
    rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[4].Descriptor.ShaderRegister = 2;
    rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[5].DescriptorTable.NumDescriptorRanges = 1;
    rp[5].DescriptorTable.pDescriptorRanges = &r_world;
    rp[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[6].DescriptorTable.NumDescriptorRanges = 1;
    rp[6].DescriptorTable.pDescriptorRanges = &r_sky;
    rp[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;      // the probe's points
    rp[7].Descriptor.ShaderRegister = 3;
    rp[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;      // ...and its answers
    rp[8].Descriptor.ShaderRegister = 4;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 9;
    rsd.pParameters = rp;
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                            IID_PPV_ARGS(&root_)))) {
        error = std::string("medium root signature: ") +
                (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
        return false;
    }

    const char* entries[6] = {"cs_medium_begin", "cs_medium_list", "cs_medium_clear",
                              "cs_medium_advect", "cs_medium_emit", "cs_medium_probe"};
    ComPtr<ID3D12PipelineState>* outs[6] = {&begin_pso_, &list_pso_, &clear_pso_, &advect_pso_,
                                            &emit_pso_, &probe_pso_};
    for (int i = 0; i < 6; ++i) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader("engine/particles/shaders/medium.hlsl", entries[i], "cs_5_1", cs, error))
            return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = root_.Get();
        pd.CS.pShaderBytecode = cs->GetBufferPointer();
        pd.CS.BytecodeLength = cs->GetBufferSize();
        ComPtr<ID3D12PipelineState> pso;
        if (FAILED(device_->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)))) {
            error = std::string("medium: pipeline ") + entries[i] + " failed";
            return false;
        }
        *outs[i] = pso;
    }
    // The probe: the points in, the answers out, and a readback a frame.
    if (!make_buffer(device_.Get(), probe_in_, size_t(kMaxProbes) * 16, D3D12_HEAP_TYPE_UPLOAD, false,
                     D3D12_RESOURCE_STATE_GENERIC_READ) ||
        !make_buffer(device_.Get(), probe_out_, size_t(kMaxProbes) * 16, D3D12_HEAP_TYPE_DEFAULT, true,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) {
        error = "medium: probe buffer creation failed";
        return false;
    }
    {
        D3D12_RANGE none = {0, 0};
        if (FAILED(probe_in_->Map(0, &none, &probe_in_cpu_))) {
            error = "medium: probe Map failed";
            return false;
        }
        std::memset(probe_in_cpu_, 0, size_t(kMaxProbes) * 16);
    }
    for (int i = 0; i < 2; ++i)
        if (!make_buffer(device_.Get(), probe_rb_[i], size_t(kMaxProbes) * 16,
                         D3D12_HEAP_TYPE_READBACK, false, D3D12_RESOURCE_STATE_COPY_DEST)) {
            error = "medium: probe readback creation failed";
            return false;
        }

    D3D12_INDIRECT_ARGUMENT_DESC arg = {};
    arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
    D3D12_COMMAND_SIGNATURE_DESC csd = {};
    csd.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
    csd.NumArgumentDescs = 1;
    csd.pArgumentDescs = &arg;
    if (FAILED(device_->CreateCommandSignature(&csd, nullptr, IID_PPV_ARGS(&dispatch_sig_)))) {
        error = "medium: CreateCommandSignature failed";
        return false;
    }
    ready_ = true;
    return true;
}

D3D12_GPU_DESCRIPTOR_HANDLE MediumField::srv() const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(first_ + cur_) * inc_;
    return h;
}

void MediumField::ask(const std::vector<float>& points_xyz) {
    probe_n_ = UINT((std::min)(points_xyz.size() / 3, size_t(kMaxProbes)));
    if (!probe_in_cpu_) return;
    float* out = static_cast<float*>(probe_in_cpu_);
    std::memset(out, 0, size_t(kMaxProbes) * 16);
    for (UINT i = 0; i < probe_n_; ++i)
        for (int k = 0; k < 3; ++k) out[i * 4 + k] = points_xyz[size_t(i) * 3 + size_t(k)];
}

// After record(), with the SRV pointed at the volume it just wrote: the
// probe's `g_prev` is then this frame's field, which is what a caller
// asking "is there smoke here" means.
void MediumField::record_probe(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || kind_ < 0 || !probe_n_) return;
    D3D12_GPU_DESCRIPTOR_HANDLE gh = heap_->GetGPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE srv_cur = gh;
    srv_cur.ptr += UINT64(first_ + cur_) * inc_;
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[cur_]->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(1, srv_cur);
    if (world_.ptr) cmd->SetComputeRootDescriptorTable(5, world_);
    if (sky_.ptr) cmd->SetComputeRootDescriptorTable(6, sky_);
    cmd->SetComputeRootShaderResourceView(7, probe_in_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(8, probe_out_->GetGPUVirtualAddress());
    cmd->SetPipelineState(probe_pso_.Get());
    cmd->Dispatch(1, 1, 1);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = probe_out_.Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &b);
    cmd->CopyResource(probe_rb_[frame & 1u].Get(), probe_out_.Get());
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
    probe_pending_[frame & 1u] = true;
}

void MediumField::read_probe(UINT frame) {
    const UINT slot = frame & 1u;
    if (!ready_ || kind_ < 0 || !probe_pending_[slot]) return;
    void* p = nullptr;
    const D3D12_RANGE whole = {0, size_t(kMaxProbes) * 16};
    if (FAILED(probe_rb_[slot]->Map(0, &whole, &p))) return;
    const float* v = static_cast<const float*>(p);
    for (UINT i = 0; i < kMaxProbes; ++i) {
        probes_[i].density = v[i * 4 + 0];
        probes_[i].temperature = v[i * 4 + 1];
        probes_[i].rock = v[i * 4 + 2] > 0.5f;
        probes_[i].sky_m = v[i * 4 + 3];
    }
    const D3D12_RANGE none = {0, 0};
    probe_rb_[slot]->Unmap(0, &none);
}

void MediumField::read_active(UINT frame) {
    const UINT slot = frame & 1u;
    if (!ready_ || kind_ < 0 || !count_pending_[slot]) return;
    void* p = nullptr;
    const D3D12_RANGE whole = {0, sizeof(UINT)};
    if (FAILED(count_rb_[slot]->Map(0, &whole, &p))) return;
    active_ = *static_cast<const UINT*>(p);
    const D3D12_RANGE none = {0, 0};
    count_rb_[slot]->Unmap(0, &none);
}

void MediumField::record(ID3D12GraphicsCommandList* cmd, const Frame& f) {
    if (!ready_ || kind_ < 0) return;
    cur_ ^= 1u;
    const UINT cur = cur_, prev = cur ^ 1u;

    MediumConstants c = {};
    for (int i = 0; i < 3; ++i) {
        c.origin[i] = f.origin[i];
        c.dims[i] = i == 0 ? kNx : (i == 1 ? kNy : kNz);
        // THE FIRST TWO FRAMES write every cell of both volumes. Nothing
        // else ever touches a cell no block has claimed, so they have to
        // start empty -- and an origin far enough away that every fetch of
        // the previous frame falls outside the window does it without a
        // wipe pass or an init command list.
        c.prev_origin[i] = wipe_ > 0 ? f.origin[i] + 1000000 : prev_origin_[i];
    }
    c.origin[3] = int(emitters_.size());
    c.step[0] = f.dt;
    c.step[1] = f.time;
    c.step[2] = f.wind_dir[0];
    c.step[3] = f.wind_dir[1];
    c.wind[0] = f.wind_speed;
    c.wind[1] = f.gust;
    c.wind[2] = f.drift[0];
    c.wind[3] = f.drift[1];
    c.decay[0] = row_.fade_s;
    c.decay[1] = row_.cool_s;
    c.decay[2] = row_.buoyancy;
    c.decay[3] = row_.swirl;
    c.extra[0] = row_.drain;
    c.extra[1] = row_.column_m;
    c.extra[2] = float(kMaxActiveBlocks);
    // The reach closes in when the last tick was near the cap and opens
    // out when it was not, so the budget is spent on what is nearest
    // rather than on whichever blocks the list happened to reach first.
    const float want = float(kMaxActiveBlocks);
    reach_ = active_ > UINT(want * 0.85f) ? reach_ * 0.88f : reach_ * 1.06f;
    reach_ = (std::min)(192.0f, (std::max)(24.0f, reach_));
    c.extra[3] = reach_;
    for (size_t i = 0; i < emitters_.size(); ++i) {
        for (int k = 0; k < 3; ++k) c.emit[i][k] = emitters_[i].pos[k];
        c.emit[i][3] = emitters_[i].radius;
        c.emit2[i][0] = emitters_[i].rate;
        c.emit2[i][1] = emitters_[i].temperature;
    }
    std::memcpy(cb_cpu_[cur], &c, sizeof c);

    D3D12_GPU_DESCRIPTOR_HANDLE gh = heap_->GetGPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE srv_prev = gh, uav_cur = gh;
    srv_prev.ptr += UINT64(first_ + prev) * inc_;
    uav_cur.ptr += UINT64(first_ + 2u + cur) * inc_;

    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[cur]->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(1, srv_prev);
    cmd->SetComputeRootDescriptorTable(2, uav_cur);
    cmd->SetComputeRootUnorderedAccessView(3, blocks_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(4, list_->GetGPUVirtualAddress());
    // The walls and the way out (decision 8). With no world handed over --
    // the near field not ready -- the medium still rises and blows, which
    // is the open-air rule and the honest fallback.
    if (world_.ptr) cmd->SetComputeRootDescriptorTable(5, world_);
    if (sky_.ptr) cmd->SetComputeRootDescriptorTable(6, sky_);
    cmd->SetComputeRootShaderResourceView(7, probe_in_->GetGPUVirtualAddress());

    D3D12_RESOURCE_BARRIER u_list = {};
    u_list.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    u_list.UAV.pResource = list_.Get();
    D3D12_RESOURCE_BARRIER u_blocks = u_list;
    u_blocks.UAV.pResource = blocks_.Get();
    D3D12_RESOURCE_BARRIER u_vol = u_list;
    u_vol.UAV.pResource = vol_[cur].Get();

    cmd->SetPipelineState(begin_pso_.Get());
    cmd->Dispatch(1, 1, 1);
    cmd->ResourceBarrier(1, &u_list);
    cmd->SetPipelineState(list_pso_.Get());
    cmd->Dispatch((kBlocks + 63) / 64, 1, 1);
    cmd->ResourceBarrier(1, &u_list);
    // The flags go only AFTER the list has been built out of them.
    cmd->SetPipelineState(clear_pso_.Get());
    cmd->Dispatch((kBlocks + 63) / 64, 1, 1);
    cmd->ResourceBarrier(1, &u_blocks);

    // The list's count IS the indirect dispatch's ThreadGroupCountX, so the
    // args need no pass of their own: the three words sit past the list.
    D3D12_RESOURCE_BARRIER to_arg = {};
    to_arg.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    to_arg.Transition.pResource = list_.Get();
    to_arg.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    to_arg.Transition.StateAfter = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT |
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    to_arg.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &to_arg);
    cmd->SetPipelineState(advect_pso_.Get());
    cmd->ExecuteIndirect(dispatch_sig_.Get(), 1, list_.Get(), UINT64(kBlocks) * sizeof(UINT),
                         nullptr, 0);
    std::swap(to_arg.Transition.StateBefore, to_arg.Transition.StateAfter);
    cmd->ResourceBarrier(1, &to_arg);
    cmd->ResourceBarrier(1, &u_vol);
    cmd->ResourceBarrier(1, &u_blocks);

    // How many blocks that was, for the report: the one number that says
    // whether anything is being simulated at all, which is otherwise
    // invisible in a layer with no draw call of its own.
    {
        D3D12_RESOURCE_BARRIER cp = {};
        cp.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cp.Transition.pResource = list_.Get();
        cp.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        cp.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cp.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &cp);
        cmd->CopyBufferRegion(count_rb_[f.index & 1u].Get(), 0, list_.Get(),
                              UINT64(kBlocks) * sizeof(UINT), sizeof(UINT));
        std::swap(cp.Transition.StateBefore, cp.Transition.StateAfter);
        cmd->ResourceBarrier(1, &cp);
        count_pending_[f.index & 1u] = true;
    }

    if (!emitters_.empty()) {
        cmd->SetPipelineState(emit_pso_.Get());
        cmd->Dispatch(4, 4, 4 * UINT(emitters_.size()));
        cmd->ResourceBarrier(1, &u_vol);
    }

    // The frame's volume becomes the mist's to read, and the other one
    // becomes next frame's target -- which is the state the next frame
    // expects to find them in, so this is the only pair of transitions.
    D3D12_RESOURCE_BARRIER sw[2] = {};
    for (int i = 0; i < 2; ++i) {
        sw[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        sw[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    sw[0].Transition.pResource = vol_[cur].Get();
    sw[0].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    sw[0].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    sw[1].Transition.pResource = vol_[prev].Get();
    sw[1].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    sw[1].Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    cmd->ResourceBarrier(2, sw);

    for (int i = 0; i < 3; ++i) prev_origin_[i] = f.origin[i];
    if (wipe_ > 0) --wipe_;
}

}  // namespace engine
