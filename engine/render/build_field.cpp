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

bool BuildField::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, const Slots& slots,
                      int nx, int ny, int nz, float cell, int stride, std::string& error) {
    ready_ = false;
    slot_ = slots;
    nx_ = nx; ny_ = ny; nz_ = nz; cell_ = cell;
    stride_ = stride < 1 ? 1 : stride;
    dev_ = device;
    heap_ = heap;
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        td.Width = UINT64(nx_);
        td.Height = UINT(ny_);
        td.DepthOrArraySize = UINT16(nz_);
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&field_)))) {
            error = "build field volume";
            return false;
        }
        // The history. A COPY of the field rather than a ping-pong, because
        // the readers' SRV is at a fixed heap slot that every lit table has
        // baked into its ranges, and rewriting a descriptor an in-flight
        // frame may still reference is a race. 256 KB a frame on a copy
        // queue's worth of bandwidth is nothing; a descriptor race is not.
        td.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&hist_)))) {
            error = "build field history";
            return false;
        }
        // WHAT THE EMITTERS PUT IN (ADR-010 phase 6), and its own history.
        // R11G11B10 because it is a radiance and radiances are positive:
        // half the bytes of the open-sky volume for a payload that needs
        // no alpha, and a format every typed UAV store supports.
        td.Format = DXGI_FORMAT_R11G11B10_FLOAT;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&emit_)))) {
            error = "build emissive volume";
            return false;
        }
        td.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&emit_hist_)))) {
            error = "build emissive history";
            return false;
        }
        // AND WHICH WAY IT CAME FROM, packed m * 0.5 + 0.5 so an unsigned
        // radiance format holds a signed vector (build_gi.h). The map is
        // affine, so a trilinear fetch still interpolates m itself.
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&dir_)))) {
            error = "build emissive direction";
            return false;
        }
        td.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr,
                                                   IID_PPV_ARGS(&dir_hist_)))) {
            error = "build emissive direction history";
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
        sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture3D.MipLevels = 1;
        device->CreateShaderResourceView(field_.Get(), &sd, cpu(slot_.srv));
        device->CreateShaderResourceView(hist_.Get(), &sd, cpu(slot_.hist));
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = UINT(nz_);
        device->CreateUnorderedAccessView(field_.Get(), nullptr, &ud, cpu(slot_.uav));
        sd.Format = DXGI_FORMAT_R11G11B10_FLOAT;
        device->CreateShaderResourceView(emit_.Get(), &sd, cpu(slot_.srv_emit));
        device->CreateShaderResourceView(emit_hist_.Get(), &sd, cpu(slot_.hist_emit));
        ud.Format = DXGI_FORMAT_R11G11B10_FLOAT;
        device->CreateUnorderedAccessView(emit_.Get(), nullptr, &ud, cpu(slot_.uav_emit));
        device->CreateShaderResourceView(dir_.Get(), &sd, cpu(slot_.srv_dir));
        device->CreateShaderResourceView(dir_hist_.Get(), &sd, cpu(slot_.hist_dir));
        device->CreateUnorderedAccessView(dir_.Get(), nullptr, &ud, cpu(slot_.uav_dir));
    }
    {
        // u0 the open-sky volume, u1 the emissive one; t0 and t1 their
        // histories. One table serves both passes, which keeps the two
        // pipelines on one root signature and one binding.
        D3D12_DESCRIPTOR_RANGE ur[6] = {};
        ur[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[0].NumDescriptors = 1;
        ur[0].BaseShaderRegister = 0;
        ur[0].OffsetInDescriptorsFromTableStart = slot_.uav;
        ur[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[1].NumDescriptors = 1;
        ur[1].BaseShaderRegister = 1;
        ur[1].OffsetInDescriptorsFromTableStart = slot_.uav_emit;
        ur[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ur[2].NumDescriptors = 1;
        ur[2].BaseShaderRegister = 0;
        ur[2].OffsetInDescriptorsFromTableStart = slot_.hist;
        ur[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ur[3].NumDescriptors = 1;
        ur[3].BaseShaderRegister = 1;
        ur[3].OffsetInDescriptorsFromTableStart = slot_.hist_emit;
        ur[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[4].NumDescriptors = 1;
        ur[4].BaseShaderRegister = 2;
        ur[4].OffsetInDescriptorsFromTableStart = slot_.uav_dir;
        ur[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ur[5].NumDescriptors = 1;
        ur[5].BaseShaderRegister = 2;
        ur[5].OffsetInDescriptorsFromTableStart = slot_.hist_dir;
        D3D12_ROOT_PARAMETER p[2] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 6;
        p[1].DescriptorTable.pDescriptorRanges = ur;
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
    ComPtr<ID3DBlob> cse;
    if (!compile_shader("engine/render/shaders/build_field.hlsl", "cs_build_emit", "cs_5_1", cse,
                        error))
        return false;
    cd.CS.pShaderBytecode = cse->GetBufferPointer();
    cd.CS.BytecodeLength = cse->GetBufferSize();
    if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&emit_pso_)))) {
        error = "build emissive pso";
        return false;
    }
    ready_ = true;
    return true;
}

size_t BuildField::gather(const build::Structures* structures, const float cam[3],
                          unsigned long long frame) {
    const size_t was = boxes_;
    boxes_ = 0;
    boxes_total_ = 0;
    emits_ = 0;
    filled_ = false;
    if (!ready_ || !structures) {
        // Nothing near: the volume is not read at all (l_build.z is off), and
        // whatever it still holds is another place's. Do not blend into it.
        prev_valid_ = false;
        settle_ = 0;
        cam_valid_ = false;
        return 0;
    }
    build::Structures::Box bx[BG_BOXES];
    boxes_ = structures->boxes_near(cam, kGather, size_t(BG_BOXES), bx, &boxes_total_);
    if (boxes_ == 0) {
        prev_valid_ = false;
        settle_ = 0;
        cam_valid_ = false;
        return 0;
    }
    if (was == 0) invalidate();   // the first frame near a building
    // Snapped to the cell grid, so the field does not crawl under a walking
    // camera: a sample's cell is the same cell from one frame to the next,
    // and the history is an exact index shift rather than a resampling.
    for (int k = 0; k < 3; ++k) {
        prev_origin_[k] = origin_[k];
        const float half = 0.5f * cell_ * float(k == 1 ? ny_ : (k == 0 ? nx_ : nz_));
        origin_[k] = std::floor((cam[k] - half) / cell_) * cell_;
    }
    // The ray set's turn, a low-discrepancy sequence across frames: with a
    // FIXED set a room's brightness would step as the hut is turned and a
    // doorway would be worth one ray or two depending which way it faced,
    // and with a fresh RANDOM one the volume crawls (build_gi.h has the
    // measurement). R1 spreads successive turns as far apart as a sequence
    // can, which is what an accumulator wants.
    const float t = bg_turn_at(unsigned(frame));
    turn_[0] = std::cos(t);
    turn_[1] = std::sin(t);
    for (int k = 0; k < 3; ++k) c_.origin[k] = origin_[k];
    c_.origin[3] = cell_;
    for (int k = 0; k < 3; ++k) c_.prev[k] = prev_origin_[k];
    c_.prev[3] = prev_valid_ ? 1.0f : 0.0f;
    c_.turn[0] = turn_[0];
    c_.turn[1] = turn_[1];
    c_.turn[2] = float(boxes_);
    // A true running mean while the volume is young -- so a still's sixteen
    // warm-up frames average sixteen turns -- and an exponential one after.
    c_.turn[3] = (std::max)(kBgBlend, 1.0f / float(settle_ + 1));
    std::memset(c_.box, 0, sizeof c_.box);
    float maxh = 0.0f;
    for (size_t i = 0; i < boxes_; ++i) {
        float* a = c_.box[3 * i];
        float* b = c_.box[3 * i + 1];
        float* c = c_.box[3 * i + 2];
        a[0] = bx[i].c[0]; a[1] = bx[i].c[1]; a[2] = bx[i].c[2]; a[3] = bx[i].cs;
        b[0] = bx[i].h[0]; b[1] = bx[i].h[1]; b[2] = bx[i].h[2]; b[3] = bx[i].sn;
        c[0] = bx[i].cp;   c[1] = bx[i].sn_p; c[2] = 0.0f;       c[3] = 0.0f;
        for (int k = 0; k < 3; ++k) maxh = (std::max)(maxh, bx[i].h[k]);
    }
    // How far the fill's escape can push a cell's sample point out of its
    // own thread group, which is what the group's box filter must allow for.
    c_.misc[0] = maxh;
    // The volume's own shape, so one shader serves both levels.
    c_.misc[1] = float(nx_);
    c_.misc[2] = float(ny_);
    c_.misc[3] = float(nz_);
    // WHICH OF THEM GIVE LIGHT OFF (ADR-010 decision 7). Colour and the
    // box's own index, so its geometry is carried once: an emitter is an
    // ordinary occluder in the list above and the emissive pass has to
    // know it is the NEAREST box along a ray before it counts. Past
    // BG_EMITS the rest are left out, as pieces past BG_BOXES are, and
    // `capped()` already says when a list binds.
    std::memset(c_.em, 0, sizeof c_.em);
    for (size_t i = 0; i < boxes_ && emits_ < size_t(BG_EMITS); ++i) {
        if (bx[i].em[0] <= 0.0f && bx[i].em[1] <= 0.0f && bx[i].em[2] <= 0.0f) continue;
        float* e = c_.em[emits_];
        for (int k = 0; k < 3; ++k) e[k] = bx[i].em[k];
        e[3] = float(i);
        ++emits_;
    }
    // The raw frame, which both passes take modulo their own stride.
    c_.step[0] = float(frame & 1023ull);
    c_.step[1] = float(stride_);
    c_.step[2] = float(emits_);
    c_.step[3] = 0.0f;
    return boxes_;
}

void BuildField::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || boxes_ == 0) return;
    const UINT f = frame & 1u;
    std::memcpy(cb_cpu_[f], &c_, sizeof c_);
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &rb);
    };
    const bool emit = emits_ > 0 || emit_live_;
    tr(field_.Get(), kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (emit) {
        tr(emit_.Get(), kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        tr(dir_.Get(), kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    bind_shader_heaps(cmd);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[f]->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cmd->SetPipelineState(pso_.Get());
    cmd->Dispatch(UINT(nx_) / 4, UINT(ny_) / 4, UINT(nz_) / 4);
    // THE EMISSIVE PASS, only when something in reach emits -- or when
    // something did LAST frame, which is the one frame that has to write
    // the zeros. Without it a lamp taken down leaves its light behind in
    // a volume nobody clears. The two write different UAVs and read
    // different histories, so they need no barrier between them.
    if (emit) {
        cmd->SetPipelineState(emit_pso_.Get());
        cmd->Dispatch(UINT(nx_) / 4, UINT(ny_) / 4, UINT(nz_) / 4);
    }
    emit_live_ = emits_ > 0;
    // Keep it as next frame's history. The readers' SRV is at a fixed heap
    // slot, so the two volumes cannot simply swap roles.
    tr(field_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    tr(hist_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyResource(hist_.Get(), field_.Get());
    tr(hist_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    tr(field_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
    if (emit) {
        tr(emit_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        tr(dir_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        tr(emit_hist_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
        tr(dir_hist_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyResource(emit_hist_.Get(), emit_.Get());
        cmd->CopyResource(dir_hist_.Get(), dir_.Get());
        tr(emit_hist_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
        tr(dir_hist_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
        tr(emit_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
        tr(dir_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
    }
    filled_ = true;
    prev_valid_ = true;
    if (settle_ < 1u << 20) ++settle_;
}

void BuildField::constants(float out[4]) const {
    for (int k = 0; k < 3; ++k) out[k] = origin_[k];
    out[3] = cell_;
}

void BuildField::raw_at(const float p[3], float out[4]) const {
    out[0] = 1.0f;
    out[1] = out[2] = out[3] = 0.0f;
    if (boxes_ == 0) return;
    // Out of any piece that holds the point, as the shader does: the first\n    // one and then again, since pieces overlap on purpose and the escaped\n    // point can land inside the next (BG_ESCAPE_PASSES, build_gi.h).
    float q[3] = {p[0], p[1], p[2]};
    for (int pass = 0; pass < BG_ESCAPE_PASSES; ++pass) {
        bool moved = false;
        for (size_t e = 0; e < boxes_ && !moved; ++e) {
            const float* a = c_.box[3 * e];
            const float* b = c_.box[3 * e + 1];
            const float* c = c_.box[3 * e + 2];
            float ex = 0.0f, ey = 0.0f, ez = 0.0f;
            if (bg_escape_box(q[0] - a[0], q[1] - a[1], q[2] - a[2], a[3], b[3], c[0], c[1],
                              b[0], b[1], b[2], ex, ey, ez)) {
                q[0] += ex;
                q[1] += ey;
                q[2] += ez;
                moved = true;
            }
        }
        if (!moved) break;
    }
    unsigned mask = 0u;
    for (size_t i = 0; i < boxes_ && mask != kBgAll; ++i) {
        const float* a = c_.box[3 * i];
        const float* b = c_.box[3 * i + 1];
        const float* c = c_.box[3 * i + 2];
        mask = bg_box_rays(mask, q[0] - a[0], q[1] - a[1], q[2] - a[2], a[3], b[3], c[0], c[1],
                           b[0], b[1], b[2], turn_[0], turn_[1]);
    }
    out[0] = bg_open(mask);
    bg_escape_dir(mask, turn_[0], turn_[1], out[1], out[2], out[3]);
}

// THE EMISSIVE ANSWER AT AN EXACT POINT (ADR-010 decision 7), in lux.
// The shader's cs_build_emit is this over a lattice; the MEANING is here
// and in build_gi.h, and the loop is written per language as the fill's
// is. With `n` it is the cosine-weighted answer -- the irradiance a
// surface facing that way really takes -- which is what a directional
// payload would store and what the volume deliberately does not; without
// it, the mean radiance times kPi, which is what the volume does store.
void BuildField::emit_at(const float p[3], float out[3], const float n[3], bool exact) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (boxes_ == 0 || emits_ == 0) return;
    // Out of any piece that holds the point, as the fill does.
    float q[3] = {p[0], p[1], p[2]};
    for (int pass = 0; pass < BG_ESCAPE_PASSES; ++pass) {
        bool moved = false;
        for (size_t e = 0; e < boxes_ && !moved; ++e) {
            const float* a = c_.box[3 * e];
            const float* b = c_.box[3 * e + 1];
            const float* c = c_.box[3 * e + 2];
            float ex = 0.0f, ey = 0.0f, ez = 0.0f;
            if (bg_escape_box(q[0] - a[0], q[1] - a[1], q[2] - a[2], a[3], b[3], c[0], c[1],
                              b[0], b[1], b[2], ex, ey, ez)) {
                q[0] += ex;
                q[1] += ey;
                q[2] += ez;
                moved = true;
            }
        }
        if (!moved) break;
    }
    // The NEAREST emitter along each ray, then everything else in front
    // of it. A lamp behind a wall lights nothing and a lamp in front of
    // one lights everything, and only the distance tells the two apart.
    float te[BG_RAYS];
    int ei[BG_RAYS];
    for (int j = 0; j < BG_RAYS; ++j) { te[j] = kBgFar; ei[j] = -1; }
    for (size_t k = 0; k < emits_; ++k) {
        const size_t i = size_t(c_.em[k][3]);
        const float* a = c_.box[3 * i];
        const float* b = c_.box[3 * i + 1];
        const float* c = c_.box[3 * i + 2];
        const float dw[3] = {q[0] - a[0], q[1] - a[1], q[2] - a[2]};
        if (!bg_box_in_reach(dw[0], dw[1], dw[2], b[0], b[1], b[2])) continue;
        float ox, oy, oz;
        bg_box_point(dw[0], dw[1], dw[2], a[3], b[3], c[0], c[1], ox, oy, oz);
        for (int j = 0; j < BG_RAYS; ++j) {
            float dx, dy, dz;
            bg_box_sray(j, turn_[0], turn_[1], a[3], b[3], c[0], c[1], dx, dy, dz);
            const float t = bg_ray_t(ox, oy, oz, dx, dy, dz, b[0], b[1], b[2]);
            if (t < te[j]) { te[j] = t; ei[j] = int(k); }
        }
    }
    for (size_t i = 0; i < boxes_; ++i) {
        const float* a = c_.box[3 * i];
        const float* b = c_.box[3 * i + 1];
        const float* c = c_.box[3 * i + 2];
        const float dw[3] = {q[0] - a[0], q[1] - a[1], q[2] - a[2]};
        if (!bg_box_in_reach(dw[0], dw[1], dw[2], b[0], b[1], b[2])) continue;
        float ox, oy, oz;
        bg_box_point(dw[0], dw[1], dw[2], a[3], b[3], c[0], c[1], ox, oy, oz);
        for (int j = 0; j < BG_RAYS; ++j) {
            if (ei[j] < 0) continue;
            float dx, dy, dz;
            bg_box_sray(j, turn_[0], turn_[1], a[3], b[3], c[0], c[1], dx, dy, dz);
            if (bg_ray_t(ox, oy, oz, dx, dy, dz, b[0], b[1], b[2]) < te[j] - kBgAhead) ei[j] = -1;
        }
    }
    // What the cell would hold: the mean radiance, and the mean
    // direction the light came from, weighted by its luminance.
    float mean[3] = {0.0f, 0.0f, 0.0f}, dir[3] = {0.0f, 0.0f, 0.0f}, lum = 0.0f;
    for (int j = 0; j < BG_RAYS; ++j) {
        if (ei[j] < 0) continue;
        const float* e = c_.em[size_t(ei[j])];
        // The ray in the WORLD, which is the set's own turn and nothing
        // else: the frames above are each box's own.
        float wx, wy, wz;
        bg_sphere_world(j, turn_[0], turn_[1], wx, wy, wz);
        if (exact) {
            const float c0 = n ? n[0] * wx + n[1] * wy + n[2] * wz : 1.0f;
            if (c0 > 0.0f)
                for (int k = 0; k < 3; ++k) out[k] += c0 * kBgRaySr * e[k];
            continue;
        }
        const float l = 0.2126f * e[0] + 0.7152f * e[1] + 0.0722f * e[2];
        lum += l;
        dir[0] += l * wx; dir[1] += l * wy; dir[2] += l * wz;
        for (int k = 0; k < 3; ++k) mean[k] += kBgEmitMean * e[k];
    }
    if (exact) return;
    if (lum > 0.0f)
        for (int k = 0; k < 3; ++k) dir[k] /= lum;
    const float w = n ? bg_emit_weight(dir[0], dir[1], dir[2], n[0], n[1], n[2])
                      : bg_emit_scale(1.0f);
    for (int k = 0; k < 3; ++k) out[k] = mean[k] * w;
}

float BuildField::enclosure_at(const float p[3], float floor_, const float n[3], float dir) const {
    float f[4];
    raw_at(p, f);
    // With no normal this is the DIRECTIONLESS answer, which is what the
    // air at the camera wants: a point in the middle of a room faces no way
    // at all, so the scalar is the whole of it and `cam_sky` is unchanged.
    return bg_enclosure_at(f[0], f[1], f[2], f[3], n ? n[0] : 0.0f, n ? n[1] : 0.0f,
                           n ? n[2] : 0.0f, n ? dir : 0.0f, floor_);
}

float BuildField::camera_enclosure(const float p[3], float floor_) {
    const float now = enclosure_at(p, floor_);
    if (!cam_valid_) {
        cam_enc_ = now;
        cam_valid_ = true;
        return cam_enc_;
    }
    // The volume's own rule, for the one point the volume cannot answer: a
    // running mean while it is young, an exponential one after. Thirty-two
    // rays at ONE point has exactly the variance the field had, and it
    // scales the haze and the mist in the room, so unaccumulated the air
    // pulses while every surface holds still.
    const float a = (std::max)(kBgBlend, 1.0f / float(settle_ + 1));
    cam_enc_ += (now - cam_enc_) * a;
    return cam_enc_;
}

}  // namespace engine
