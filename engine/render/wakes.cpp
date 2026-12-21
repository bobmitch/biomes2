#include "engine/render/wakes.h"
#include "engine/render/shader_compile.h"

#include <cmath>
#include <cstring>

namespace engine {

namespace {
// Matches cbuffer WakeConstants in shaders/wakes.hlsl.
struct WakeConstants {
    int   origin[2];
    int   prev_origin[2];
    float dt, sea_level, texel;
    unsigned reset;
    float damp0, damp1, depth_d;
    unsigned mode;
    float mutant_c;
    unsigned nsrc;
    float sponge, scale;
    float turb_k[4];
    float band[4];   // k under which and over which this window carries nothing; capillary tension / rho; depths
    float levels[4]; // phase 6: the depths the waves are evolved at, shallowest first (band[3] of them)
    float test[4];   // x: a depth everywhere instead of the world's (the test's; 0 none)
    float src_a[Wakes::kMaxSources][4];
    float src_b[Wakes::kMaxSources][4];
    float src_c[Wakes::kMaxSources][4];
};
static_assert(sizeof(WakeConstants) == 128 + 3 * 16 * Wakes::kMaxSources, "WakeConstants must match wakes.hlsl");
const UINT kCbBytes = (sizeof(WakeConstants) + 255u) & ~255u;

const char* kWakeShader = "engine/render/shaders/wakes.hlsl";

float half_to_float(uint16_t h) {
    const uint32_t s = uint32_t(h >> 15) << 31;
    const int e = (h >> 10) & 31;
    const uint32_t m = h & 1023u;
    uint32_t f;
    if (e == 0) {
        if (m == 0) f = s;
        else {   // subnormal
            int ee = -1;
            uint32_t mm = m;
            do { ++ee; mm <<= 1; } while ((mm & 1024u) == 0);
            f = s | uint32_t(127 - 15 - ee) << 23 | (mm & 1023u) << 13;
        }
    } else if (e == 31) {
        f = s | 0x7F800000u | (m << 13);
    } else {
        f = s | uint32_t(e - 15 + 127) << 23 | (m << 13);
    }
    float out;
    std::memcpy(&out, &f, 4);
    return out;
}
}  // namespace

bool Wakes::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, unsigned srv_slot, unsigned uav_slot,
                 float texel, std::string& error) {
    ready_ = false;
    heap_ = heap;
    srv_slot_ = srv_slot;
    uav_slot_ = uav_slot;
    texel_ = texel > 0.0f ? texel : kCoarseTexel;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto buffer = [&](ComPtr<ID3D12Resource>& out, D3D12_HEAP_TYPE type, UINT64 bytes, bool uav,
                      D3D12_RESOURCE_STATES st) -> bool {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = type;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = bytes;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        bd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        return SUCCEEDED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, st, nullptr, IID_PPV_ARGS(&out)));
    };
    const UINT64 nn = UINT64(kN) * kN;
    // ROOT UAVs: ALLOW_UNORDERED_ACCESS is not optional (CLAUDE.md, the M1 hang).
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (!buffer(state_, D3D12_HEAP_TYPE_DEFAULT, nn * 8, true, ua) ||
        !buffer(a_, D3D12_HEAP_TYPE_DEFAULT, nn * 8 * 2 * kMaxLevels, true, ua) ||
        !buffer(b_, D3D12_HEAP_TYPE_DEFAULT, nn * 8 * 2 * kMaxLevels, true, ua) ||
        !buffer(depth_, D3D12_HEAP_TYPE_DEFAULT, nn * 4, true, ua) ||
        !buffer(turb_[0], D3D12_HEAP_TYPE_DEFAULT, nn * 8, true, ua) ||
        !buffer(turb_[1], D3D12_HEAP_TYPE_DEFAULT, nn * 8, true, ua)) {
        error = "wake fields";
        return false;
    }
    for (int f = 0; f < 2; ++f) {
        if (!buffer(cb_[f], D3D12_HEAP_TYPE_UPLOAD, kCbBytes, false, D3D12_RESOURCE_STATE_GENERIC_READ)) {
            error = "wake constants";
            return false;
        }
        cb_[f]->Map(0, nullptr, &cb_cpu_[f]);
    }
    if (!buffer(readback_, D3D12_HEAP_TYPE_READBACK, nn * 16, false, D3D12_RESOURCE_STATE_COPY_DEST)) {
        error = "wake readback";
        return false;
    }
    for (int f = 0; f < 2; ++f) {
        if (!buffer(phys_[f], D3D12_HEAP_TYPE_READBACK, nn * 8, false, D3D12_RESOURCE_STATE_COPY_DEST)) {
            error = "wake physics readback";
            return false;
        }
        D3D12_RANGE r = {0, SIZE_T(nn * 8)};
        phys_[f]->Map(0, &r, &phys_map_[f]);   // read-back heaps may stay mapped
        phys_written_[f] = false;
    }
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kN;
        td.Height = kN;
        td.DepthOrArraySize = 2;   // [0] the waves, [1] the turbulence
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, ua, nullptr, IID_PPV_ARGS(&out_)))) {
            error = "wake texture";
            return false;
        }
        out_readable_ = false;
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(srv_slot_) * inc_;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2DArray.MipLevels = 1;
        sd.Texture2DArray.ArraySize = 2;
        device->CreateShaderResourceView(out_.Get(), &sd, h);
        h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(uav_slot_) * inc_;
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        ud.Texture2DArray.ArraySize = 2;
        device->CreateUnorderedAccessView(out_.Get(), nullptr, &ud, h);
    }
    {
        // b0 ours, b1 the world's, u11..u20 the world's (real_field.hlsl),
        // u0..u3 the fields, u4 the texture through a table.
        D3D12_DESCRIPTOR_RANGE ru = {};
        ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ru.NumDescriptors = 1;
        ru.BaseShaderRegister = 4;
        D3D12_ROOT_PARAMETER p[19] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].Descriptor.ShaderRegister = 1;
        for (UINT i = 0; i < 10; ++i) {
            p[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[2 + i].Descriptor.ShaderRegister = 11 + i;
        }
        for (UINT i = 0; i < 4; ++i) {
            p[12 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[12 + i].Descriptor.ShaderRegister = i;
        }
        p[16].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[16].DescriptorTable.NumDescriptorRanges = 1;
        p[16].DescriptorTable.pDescriptorRanges = &ru;
        p[17].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[17].Descriptor.ShaderRegister = 5;
        p[18].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[18].Descriptor.ShaderRegister = 6;
        for (int k = 0; k < 19; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 19;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            error = "wake root signature";
            if (err) error += std::string(": ") + static_cast<const char*>(err->GetBufferPointer());
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
            error = "wake CreateRootSignature";
            return false;
        }
    }
    const char* entries[7] = {"cs_prepare", "cs_fwd_rows", "cs_fwd_cols", "cs_rotate", "cs_inv_rows", "cs_inv_cols",
                              "cs_blend"};
    ComPtr<ID3D12PipelineState>* psos[7] = {&prepare_, &fwd_rows_, &fwd_cols_, &rotate_, &inv_rows_, &inv_cols_,
                                            &blend_};
    for (int k = 0; k < 7; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kWakeShader, entries[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(psos[k]->GetAddressOf())))) {
            error = std::string("wake pso ") + entries[k];
            return false;
        }
    }
    src_.reserve(size_t(kMaxSources) * 12);
    ready_ = true;
    return true;
}

void Wakes::update(float cx, float cz, float dt, float sea_level, const std::vector<Source>& sources) {
    dt_ = dt < 0.0f ? 0.0f : (dt > 0.1f ? 0.1f : dt);
    sea_level_ = sea_level;
    prev_origin_[0] = origin_[0];
    prev_origin_[1] = origin_[1];
    origin_[0] = int(std::floor(cx / texel_));
    origin_[1] = int(std::floor(cz / texel_));
    // A jump of more than the window is a fresh start, which it would be
    // anyway texel by texel; saying so skips nothing but is explicit.
    if (std::abs(origin_[0] - prev_origin_[0]) >= int(kN) || std::abs(origin_[1] - prev_origin_[1]) >= int(kN))
        reset_ = true;
    src_.clear();
    last_src_.clear();
    nsrc_ = 0;
    for (const Source& s : sources) {
        if (nsrc_ >= size_t(kMaxSources)) break;
        if (s.pressure_m <= 0.0f && s.impulse_m <= 0.0f && s.stir <= 0.0f && s.stir_now <= 0.0f) continue;
        const float hl = std::sqrt(s.heading[0] * s.heading[0] + s.heading[1] * s.heading[1]);
        const float h0 = hl > 1e-6f ? s.heading[0] / hl : 1.0f, h1 = hl > 1e-6f ? s.heading[1] / hl : 0.0f;
        // Never narrower than two texels: a source the grid cannot resolve is
        // noise at the Nyquist rate.
        const float al = s.along > 2.0f * texel_ ? s.along : 2.0f * texel_;
        const float ac = s.across > 2.0f * texel_ ? s.across : 2.0f * texel_;
        const float v[12] = {s.x, s.z, al, ac, h0, h1, s.pressure_m, s.impulse_m, s.stir, s.stir_now, 0.0f, 0.0f};
        src_.insert(src_.end(), v, v + 12);
        ++nsrc_;
        if (s.pressure_m > 0.0f) {
            // Widened to hold dent_peak's share at the middle with the volume
            // kept: 1 / (wa wc) = peak, wa = sqrt(1 + 8 s2 / al^2) (the
            // footprint's variance is al^2 / 8 along), solved for s2.
            const float peak = dent_peak(al, ac);
            float lo = 0.0f, hi = 16.0f;
            for (int it = 0; it < 32; ++it) {
                const float m = 0.5f * (lo + hi);
                const float r = 1.0f / std::sqrt((1.0f + 8.0f * m / (al * al)) * (1.0f + 8.0f * m / (ac * ac)));
                (r > peak ? lo : hi) = m;
            }
            const float wa = std::sqrt(1.0f + 8.0f * lo / (al * al)), wc = std::sqrt(1.0f + 8.0f * lo / (ac * ac));
            last_src_.push_back(PhysSrc{s.x, s.z, al, ac, h0, h1, s.pressure_m, s.owner, wa, wc});
        }
    }
    // Nothing pressed for long enough that what was there has died away:
    // stop solving (and start clean the next time something goes in).
    quiet_s_ = nsrc_ ? 0.0f : quiet_s_ + dt_;
    const bool was = live_;
    live_ = tune_.on && quiet_s_ < 3.0f * tune_.damp_s;
    if (live_ && !was) reset_ = true;
}

void Wakes::record(ID3D12GraphicsCommandList* cmd, UINT frame, D3D12_GPU_VIRTUAL_ADDRESS world_cb,
                   ID3D12Resource* const world_bufs[10]) {
    if (!ready_ || !live()) return;
    WakeConstants wc = {};
    wc.origin[0] = origin_[0];
    wc.origin[1] = origin_[1];
    wc.prev_origin[0] = prev_origin_[0];
    wc.prev_origin[1] = prev_origin_[1];
    wc.dt = dt_;
    wc.sea_level = sea_level_;
    wc.texel = texel_;
    wc.reset = reset_ ? 1u : 0u;
    wc.damp0 = tune_.damp_s > 0.0f ? 1.0f / tune_.damp_s : 0.0f;
    wc.damp1 = tune_.damp_short;
    wc.depth_d = tune_.depth_m;
    wc.mode = mutant_c_ > 0.0f ? 1u : 0u;
    wc.mutant_c = mutant_c_;
    wc.nsrc = unsigned(nsrc_);
    wc.sponge = tune_.sponge_m / texel_;
    wc.scale = 1.0f / (float(kN) * float(kN));
    wc.turb_k[0] = std::exp(-dt_ / (tune_.white_s > 0.05f ? tune_.white_s : 0.05f));
    wc.turb_k[1] = std::exp(-dt_ / (tune_.slick_s > 0.05f ? tune_.slick_s : 0.05f));
    // Explicit diffusion: stable under a quarter.
    const float dk = tune_.spread_m2_s * dt_ / (texel_ * texel_);
    wc.turb_k[2] = dk < 0.2f ? dk : 0.2f;
    // The band, as wavenumbers: none outside it (a hard split, so the two
    // windows sum to the whole spectrum and count nothing twice).
    wc.band[0] = band_hi_m_ > 0.0f ? 6.2831853f / band_hi_m_ : 0.0f;
    wc.band[1] = band_lo_m_ > 0.0f ? 6.2831853f / band_lo_m_ : 1e9f;
    wc.band[2] = 7.28e-5f;   // water's surface tension over its density, m^3/s^2
    wc.test[0] = depth_override_;
    // THE DEPTHS (phase 6): the waves evolved at each, and every texel takes
    // the two that bracket its own water (cs_blend). One level is the old
    // single depth_m everywhere.
    {
        const int n = levels_on_ && tune_.depth_levels > 1 ? (std::min)(tune_.depth_levels, int(kMaxLevels)) : 1;
        wc.band[3] = float(n);
        if (n == 1) {
            wc.levels[0] = tune_.depth_m;
        } else {
            // Log-spaced from the shallowest to depth_m.
            const float lo = (std::max)(tune_.depth_min_m, 0.05f), hi = (std::max)(tune_.depth_m, lo * 1.01f);
            for (int i = 0; i < n; ++i)
                wc.levels[i] = lo * std::pow(hi / lo, float(i) / float(n - 1));
        }
    }
    for (size_t k = 0; k < nsrc_; ++k) {
        for (int c = 0; c < 4; ++c) {
            wc.src_a[k][c] = src_[k * 12 + c];
            wc.src_b[k][c] = src_[k * 12 + 4 + c];
            wc.src_c[k][c] = src_[k * 12 + 8 + c];
        }
    }
    std::memcpy(cb_cpu_[frame & 1u], &wc, sizeof wc);
    reset_ = false;

    auto uavb = [&](ID3D12Resource* r) {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = r;
        cmd->ResourceBarrier(1, &b);
    };
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (out_readable_) tr(out_.Get(), ps, ua);

    D3D12_GPU_DESCRIPTOR_HANDLE t = heap_->GetGPUDescriptorHandleForHeapStart();
    t.ptr += UINT64(uav_slot_) * inc_;
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[frame & 1u]->GetGPUVirtualAddress());
    cmd->SetComputeRootConstantBufferView(1, world_cb);
    for (UINT i = 0; i < 10; ++i) cmd->SetComputeRootUnorderedAccessView(2 + i, world_bufs[i]->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(12, state_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(13, a_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(14, b_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(15, depth_->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(16, t);
    // The turbulence ping-pongs: last frame's in, this frame's out. A reset
    // reads the old one too, and clears it texel by texel as `fresh`.
    cmd->SetComputeRootUnorderedAccessView(17, turb_[turb_flip_]->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(18, turb_[turb_flip_ ^ 1u]->GetGPUVirtualAddress());
    turb_flip_ ^= 1u;
    cmd->SetPipelineState(prepare_.Get());
    cmd->Dispatch(kN / 8, kN / 8, 1);
    uavb(nullptr);   // the state, the scratch and the turbulence alike
    cmd->SetPipelineState(fwd_rows_.Get());
    cmd->Dispatch(kN, 1, 1);
    uavb(b_.Get());
    cmd->SetPipelineState(fwd_cols_.Get());
    cmd->Dispatch(kN, 1, 1);
    uavb(a_.Get());
    cmd->SetPipelineState(rotate_.Get());
    cmd->Dispatch(kN / 8, kN / 8, 1);
    uavb(b_.Get());
    const UINT nlev = UINT(wc.band[3]);
    cmd->SetPipelineState(inv_rows_.Get());
    cmd->Dispatch(kN, nlev, 1);
    uavb(a_.Get());
    cmd->SetPipelineState(inv_cols_.Get());
    cmd->Dispatch(kN, nlev, 1);
    if (nlev > 1u) {
        uavb(b_.Get());
        cmd->SetPipelineState(blend_.Get());
        cmd->Dispatch(kN / 8, kN / 8, 1);
    }
    uavb(state_.Get());
    const bool phys = physics_on_ && frame < 2u && phys_[frame];
    const bool rb = want_readback_;
    if (rb || phys) {
        tr(out_.Get(), ua, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    if (phys) {
        // Physics' copy: the waves' slice alone, into this frame's slot.
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.pResource = phys_[frame].Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        dst.PlacedFootprint.Footprint.Width = kN;
        dst.PlacedFootprint.Footprint.Height = kN;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = kN * 8;
        src.pResource = out_.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        phys_written_[frame] = true;
        phys_origin_[frame][0] = origin_[0];
        phys_origin_[frame][1] = origin_[1];
        phys_serial_[frame] = ++rec_serial_;
        phys_src_[frame] = last_src_;
    }
    if (rb) {
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.pResource = readback_.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        dst.PlacedFootprint.Footprint.Width = kN;
        dst.PlacedFootprint.Footprint.Height = kN;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = kN * 8;   // 4096: a multiple of 256
        src.pResource = out_.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        dst.PlacedFootprint.Offset = UINT64(kN) * kN * 8;   // the turbulence's slice after it
        src.SubresourceIndex = 1;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        want_readback_ = false;
        readback_ready_ = true;
    }
    tr(out_.Get(), rb || phys ? D3D12_RESOURCE_STATE_COPY_SOURCE : ua, ps);
    out_readable_ = true;
}

bool Wakes::read(std::vector<float>& out, std::vector<float>* turb) const {
    if (!readback_ready_ || !readback_) return false;
    const size_t n = size_t(kN) * kN * 4;
    void* p = nullptr;
    D3D12_RANGE r = {0, n * 4};
    if (FAILED(readback_->Map(0, &r, &p)) || !p) return false;
    out.resize(n);
    const uint16_t* h = static_cast<const uint16_t*>(p);
    for (size_t i = 0; i < n; ++i) out[i] = half_to_float(h[i]);
    if (turb) {
        turb->resize(n);
        for (size_t i = 0; i < n; ++i) (*turb)[i] = half_to_float(h[n + i]);
    }
    D3D12_RANGE w = {0, 0};
    readback_->Unmap(0, &w);
    return true;
}

void Wakes::latch(UINT slot) {
    if (!physics_on_ || !live()) { cpu_valid_ = false; return; }
    if (slot >= 2u || !phys_written_[slot] || !phys_map_[slot]) return;
    const size_t n = size_t(kN) * kN * 4;
    cpu_.resize(n);
    std::memcpy(cpu_.data(), phys_map_[slot], n * sizeof(uint16_t));   // 2 MB: 0.10 ms
    cpu_origin_[0] = phys_origin_[slot][0];
    cpu_origin_[1] = phys_origin_[slot][1];
    cpu_src_ = phys_src_[slot];
    cpu_valid_ = true;
    phys_written_[slot] = false;
}

void Wakes::latch_newest() {
    int best = -1;
    for (int f = 0; f < 2; ++f)
        if (phys_written_[f] && (best < 0 || phys_serial_[f] > phys_serial_[best])) best = f;
    if (best >= 0) latch(UINT(best));
    for (int f = 0; f < 2; ++f) phys_written_[f] = false;
}

bool Wakes::sample(float x, float z, float& h, float& dhdx, float& dhdz) const {
    h = dhdx = dhdz = 0.0f;
    if (!cpu_valid_ || cpu_.empty()) return false;
    // Texel centres at (i + 0.5) texel; the window is origin -/+ kN / 2, and
    // its sponge band is no use to anyone, so a margin is kept.
    const float fx = x / texel_ - 0.5f, fz = z / texel_ - 0.5f;
    const float ix0 = std::floor(fx), iz0 = std::floor(fz);
    const int edge = int(kN) / 2 - 4;
    if (std::fabs(ix0 - float(cpu_origin_[0])) > float(edge) || std::fabs(iz0 - float(cpu_origin_[1])) > float(edge))
        return false;
    const float ax = fx - ix0, az = fz - iz0;
    const int m = int(kN) - 1;   // kN is a power of two: the torus is a mask
    const int i0 = int(ix0) & m, i1 = (int(ix0) + 1) & m;
    const int j0 = int(iz0) & m, j1 = (int(iz0) + 1) & m;
    float v[3] = {0, 0, 0};
    const float w[4] = {(1 - ax) * (1 - az), ax * (1 - az), (1 - ax) * az, ax * az};
    const int ii[4] = {i0, i1, i0, i1}, jj[4] = {j0, j0, j1, j1};
    for (int k = 0; k < 4; ++k) {
        const uint16_t* p = &cpu_[(size_t(jj[k]) * kN + size_t(ii[k])) * 4];
        for (int c = 0; c < 3; ++c) v[c] += w[k] * half_to_float(p[c]);
    }
    h = v[0];
    dhdx = v[1];
    dhdz = v[2];
    return true;
}

float Wakes::dent_peak(float al, float ac) const {
    // The footprint (1 - r^2)^2 on a unit disc has the 2D transform
    // J3(kR) / (kR)^3 (up to a constant), so what a cut at kc keeps of it at
    // the middle is int_0^{kc R} J3(x) / x^2 dx over the whole integral. An
    // ellipse is taken at R = 1 / sqrt((1/al^2 + 1/ac^2) / 2) -- the narrow
    // axis rules, as the measurements say -- and the texel sampling takes a
    // few per cent more off a small one. Against the field, --wake-test.
    static float table[257];
    static bool made = false;
    if (!made) {
        // x from 0 to 16 in 256 steps, Simpson on a finer grid.
        auto f = [](double x) { return x < 1e-6 ? 0.0 : std::cyl_bessel_j(3.0, x) / (x * x); };
        double total = 0.0;
        const double big = 400.0, hstep = 0.005;
        for (double x = 0.0; x < big; x += 2.0 * hstep)
            total += hstep / 3.0 * (f(x) + 4.0 * f(x + hstep) + f(x + 2.0 * hstep));
        double acc = 0.0, x = 0.0;
        table[0] = 0.0f;
        for (int i = 1; i <= 256; ++i) {
            const double to = 16.0 * double(i) / 256.0;
            for (; x < to - 1e-9; x += 2.0 * hstep)
                acc += hstep / 3.0 * (f(x) + 4.0 * f(x + hstep) + f(x + 2.0 * hstep));
            table[i] = float(acc / total);
        }
        made = true;
    }
    const float g = (std::min)(1.0f, 0.94f + 0.04f * std::sqrt(al * ac));   // the texels' own blur
    if (band_lo_m_ <= 0.0f) return (std::min)(0.98f, g);
    const float R = 1.0f / std::sqrt(0.5f * (1.0f / (al * al) + 1.0f / (ac * ac)));
    const float xx = 6.2831853f / band_lo_m_ * R / 16.0f * 256.0f;
    float r;
    if (xx >= 256.0f) r = table[256];
    else {
        const int i = int(xx);
        r = table[i] + (table[i + 1] - table[i]) * (xx - float(i));
    }
    return (std::min)(0.98f, (std::max)(0.02f, g * r));
}

float Wakes::own_dent(float x, float z, uint64_t self, bool whole_kind, float& dhdx, float& dhdz) const {
    dhdx = dhdz = 0.0f;
    if (!cpu_valid_) return 0.0f;
    float h = 0.0f;
    for (const PhysSrc& s : cpu_src_) {
        if (!(self == ~0ull || s.owner == self || (whole_kind && (s.owner >> 32) == (self >> 32)))) continue;
        const float wa = s.wa, wc = s.wc;
        const float a = s.al * wa, c = s.ac * wc;
        const float dx = x - s.x, dz = z - s.z;
        const float u = (dx * s.hx + dz * s.hz) / a;
        const float v = (dx * -s.hz + dz * s.hx) / c;
        const float q = u * u + v * v;
        if (q >= 1.0f) continue;
        const float amp = -s.p / (wa * wc);   // the volume kept
        h += amp * (1.0f - q) * (1.0f - q);
        // d/dx of (1 - q)^2 = -2 (1 - q) dq/dx; dq/dx = 2u du/dx + 2v dv/dx.
        const float g = -2.0f * (1.0f - q) * amp;
        dhdx += g * (2.0f * u * s.hx / a + 2.0f * v * -s.hz / c);
        dhdz += g * (2.0f * u * s.hz / a + 2.0f * v * s.hx / c);
    }
    return h;
}

float Wakes::height_from(const std::vector<float>& field, float x, float z) const {
    return channel_from(field, x, z, 0);
}

float Wakes::channel_from(const std::vector<float>& field, float x, float z, int c) const {
    if (field.size() < size_t(kN) * kN * 4 || c < 0 || c > 3) return 0.0f;
    const int ix = ((int(std::floor(x / texel_)) % int(kN)) + int(kN)) % int(kN);
    const int iz = ((int(std::floor(z / texel_)) % int(kN)) + int(kN)) % int(kN);
    return field[(size_t(iz) * kN + size_t(ix)) * 4 + size_t(c)];
}

}  // namespace engine
