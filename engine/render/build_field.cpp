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

bool BuildField::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv, UINT uav,
                      UINT hist, int nx, int ny, int nz, float cell, int stride,
                      std::string& error) {
    ready_ = false;
    srv_ = srv; uav_ = uav; hist_slot_ = hist;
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
        device->CreateShaderResourceView(field_.Get(), &sd, cpu(srv_));
        device->CreateShaderResourceView(hist_.Get(), &sd, cpu(hist_slot_));
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = UINT(nz_);
        device->CreateUnorderedAccessView(field_.Get(), nullptr, &ud, cpu(uav_));
    }
    {
        D3D12_DESCRIPTOR_RANGE ur[2] = {};
        ur[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[0].NumDescriptors = 1;
        ur[0].BaseShaderRegister = 0;
        ur[0].OffsetInDescriptorsFromTableStart = uav_;
        ur[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ur[1].NumDescriptors = 1;
        ur[1].BaseShaderRegister = 0;
        ur[1].OffsetInDescriptorsFromTableStart = hist_slot_;
        D3D12_ROOT_PARAMETER p[2] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 2;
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
    ready_ = true;
    return true;
}

size_t BuildField::gather(const build::Structures* structures, const float cam[3],
                          unsigned long long frame) {
    const size_t was = boxes_;
    boxes_ = 0;
    boxes_total_ = 0;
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
    c_.step[0] = float(frame % (unsigned long long)(stride_));
    c_.step[1] = float(stride_);
    c_.step[2] = c_.step[3] = 0.0f;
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
    tr(field_.Get(), kRead, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bind_shader_heaps(cmd);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb_[f]->GetGPUVirtualAddress());
    cmd->SetComputeRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cmd->SetPipelineState(pso_.Get());
    cmd->Dispatch(UINT(nx_) / 4, UINT(ny_) / 4, UINT(nz_) / 4);
    // Keep it as next frame's history. The readers' SRV is at a fixed heap
    // slot, so the two volumes cannot simply swap roles.
    tr(field_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    tr(hist_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
    cmd->CopyResource(hist_.Get(), field_.Get());
    tr(hist_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    tr(field_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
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
    // Out of the first piece that holds the point, as the shader does.
    float q[3] = {p[0], p[1], p[2]};
    for (size_t e = 0; e < boxes_; ++e) {
        const float* a = c_.box[3 * e];
        const float* b = c_.box[3 * e + 1];
        const float* c = c_.box[3 * e + 2];
        const float dw[3] = {q[0] - a[0], q[1] - a[1], q[2] - a[2]};
        if (dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2] > b[0] * b[0] + b[1] * b[1] + b[2] * b[2] + 0.2f)
            continue;
        const float yx = dw[0] * a[3] + dw[2] * b[3], yz = -dw[0] * b[3] + dw[2] * a[3];
        float oy = 0.0f, oz = 0.0f;
        bg_pitch_in(dw[1], yz, c[0], c[1], oy, oz);
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        bg_box_escape(yx, oy, oz, b[0], b[1], b[2], px, py, pz);
        if (px != 0.0f || py != 0.0f || pz != 0.0f) {
            float qy = 0.0f, qz = 0.0f;
            bg_pitch_out(py, pz, c[0], c[1], qy, qz);
            q[0] += px * a[3] - qz * b[3];
            q[1] += qy;
            q[2] += px * b[3] + qz * a[3];
            break;
        }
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
