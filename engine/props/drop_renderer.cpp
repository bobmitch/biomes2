#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/props/drop_renderer.h"
#include "engine/props/drop_mesh.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kShader = "engine/render/shaders/drops.hlsl";
const float kDefaultTint[3] = {0.42f, 0.29f, 0.17f};   // wood, sRGB as typed

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

Microsoft::WRL::ComPtr<ID3D12Resource> buffer(ID3D12Device* dev, UINT64 bytes, D3D12_HEAP_TYPE type,
                                              D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = type;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> r;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

void frustum_planes(const float m[16], float p[6][4]) {
    for (int i = 0; i < 4; ++i) {
        p[0][i] = m[i * 4 + 3] + m[i * 4 + 0];
        p[1][i] = m[i * 4 + 3] - m[i * 4 + 0];
        p[2][i] = m[i * 4 + 3] + m[i * 4 + 1];
        p[3][i] = m[i * 4 + 3] - m[i * 4 + 1];
        p[4][i] = m[i * 4 + 2];
        p[5][i] = m[i * 4 + 3] - m[i * 4 + 2];
    }
    for (int k = 0; k < 6; ++k) {
        const float n = std::sqrt(p[k][0] * p[k][0] + p[k][1] * p[k][1] + p[k][2] * p[k][2]);
        if (n > 0.0f) for (int i = 0; i < 4; ++i) p[k][i] /= n;
    }
}

}  // namespace

bool DropRenderer::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                 std::string& error) {
    const std::vector<DropMesh::Vertex>& verts = drop_mesh().v;
    const std::vector<uint32_t>& idx = drop_mesh().idx;
    const UINT64 vbytes = verts.size() * sizeof(DropMesh::Vertex), ibytes = idx.size() * 4;
    vb_ = buffer(device, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ib_ = buffer(device, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> up = buffer(device, vbytes + ibytes, D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!vb_ || !ib_ || !up) { error = "drop mesh buffers"; return false; }
    {
        uint8_t* p = nullptr;
        up->Map(0, nullptr, reinterpret_cast<void**>(&p));
        std::memcpy(p, verts.data(), size_t(vbytes));
        std::memcpy(p + vbytes, idx.data(), size_t(ibytes));
        up->Unmap(0, nullptr);
        ComPtr<ID3D12CommandAllocator> alloc;
        ComPtr<ID3D12GraphicsCommandList> cmd;
        ComPtr<ID3D12Fence> fence;
        HRESULT hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
        if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(),
                                                          nullptr, IID_PPV_ARGS(&cmd));
        if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(hr)) { error = hr_text("drop upload setup", hr); return false; }
        cmd->CopyBufferRegion(vb_.Get(), 0, up.Get(), 0, vbytes);
        cmd->CopyBufferRegion(ib_.Get(), 0, up.Get(), vbytes, ibytes);
        D3D12_RESOURCE_BARRIER b[2] = {};
        for (int k = 0; k < 2; ++k) {
            b[k].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[k].Transition.pResource = k == 0 ? vb_.Get() : ib_.Get();
            b[k].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            b[k].Transition.StateAfter = k == 0 ? D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER
                                                : D3D12_RESOURCE_STATE_INDEX_BUFFER;
            b[k].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        }
        cmd->ResourceBarrier(2, b);
        cmd->Close();
        ID3D12CommandList* lists[] = {cmd.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), 1);
        if (fence->GetCompletedValue() < 1) {
            HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
            fence->SetEventOnCompletion(1, ev);
            WaitForSingleObject(ev, INFINITE);
            CloseHandle(ev);
        }
    }
    vbv_.BufferLocation = vb_->GetGPUVirtualAddress();
    vbv_.SizeInBytes = UINT(vbytes);
    vbv_.StrideInBytes = sizeof(DropMesh::Vertex);
    ibv_.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv_.SizeInBytes = UINT(ibytes);
    ibv_.Format = DXGI_FORMAT_R32_UINT;

    for (UINT f = 0; f < kFrames; ++f) {
        inst_[f] = buffer(device, UINT64(kMaxDrawn) * sizeof(DropGpu), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!inst_[f]) { error = "drop instance buffer"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kShader, "vs_drop", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_drop", "ps_5_1", ps, error)) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[5] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 5};
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    scene_targets::declare(pd);   // direct, ambient, the puddle mask, motion
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    const HRESULT hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (drops)", hr); return false; }
    ready_ = true;
    return true;
}

void DropRenderer::set_tint(const std::string& item, const float srgb[3]) {
    for (Tint& t : tints_)
        if (t.item == item) {
            for (int k = 0; k < 3; ++k) t.rgb[k] = srgb_to_linear(srgb[k]);
            return;
        }
    Tint t;
    t.item = item;
    for (int k = 0; k < 3; ++k) t.rgb[k] = srgb_to_linear(srgb[k]);
    tints_.push_back(t);
}

const float* DropRenderer::tint_of(const std::string& item) const {
    for (const Tint& t : tints_)
        if (t.item == item) return t.rgb;
    static float fallback[3] = {srgb_to_linear(kDefaultTint[0]), srgb_to_linear(kDefaultTint[1]),
                                srgb_to_linear(kDefaultTint[2])};
    return fallback;
}

void DropRenderer::prepare(UINT frame, const Drops& drops, const float cam[3], const float view_proj[16]) {
    for (int sh = 0; sh < kShapes; ++sh) counts_[frame][sh] = 0;
    drawn_ = 0;
    if (!ready_ || drops.drops().empty()) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    DropGpu* out = inst_cpu_[frame];
    UINT n = 0;
    std::unordered_map<uint32_t, std::array<float, 8>> xf_now;
    // One range per shape, one after another: a draw each.
    for (int sh = 0; sh < kShapes; ++sh) {
        const Drops::Shape want = Drops::Shape(sh);
        if (want == Drops::Shape::Held) continue;   // the character renderer's to draw
        const float bound = drops.scale_of(want) * 0.8f;
        UINT here = 0;
        for (const Drops::Drop& d : drops.drops()) {
            if (n >= kMaxDrawn) break;
            if (d.shape != want) continue;
            const float dx = d.pos[0] - cam[0], dz = d.pos[2] - cam[2];
            if (dx * dx + dz * dz > (kDrawDist + 2.0f) * (kDrawDist + 2.0f)) continue;
            bool in = true;
            for (int p = 0; p < 6 && in; ++p)
                if (planes[p][0] * d.pos[0] + planes[p][1] * d.pos[1] + planes[p][2] * d.pos[2] +
                    planes[p][3] < -bound) in = false;
            if (!in) continue;
            DropGpu g = {};
            for (int k = 0; k < 3; ++k) g.pos[k] = d.pos[k];
            // The pop: from 80% through a swell past full and back, eased.
            {
                const float t = d.pop;
                const float e = 1.0f - (1.0f - t) * (1.0f - t);
                g.scale = drops.scale_for(d) * (0.8f + 0.2f * e + 0.09f * std::sin(3.14159265f * e)) * d.shrink;
            }
            for (int k = 0; k < 4; ++k) g.rot[k] = d.rot[k];
            const float* t = d.own_tint ? d.tint : tint_of(d.item);
            for (int k = 0; k < 3; ++k) g.tint[k] = t[k];
            g.fade = d.fade;
            // The scan row rides in the fade's integer part (DropGpu has no
            // word to spare): fade + 4 x (row + 1), so 0 means none and the
            // fade, always in [0, 1], comes back exactly.
            if (scan_row_ >= 0 && d.shape == Drops::Shape::Bundle && !d.own_tint) {
                bool sc = false;
                for (const std::string& s : scanned_) if (s == d.item) { sc = true; break; }
                if (sc) g.fade += 4.0f * float(scan_row_ + 1);
            }
            // Where it was last frame (motion vectors); new in view, here.
            {
                const auto was = prev_xf_.find(d.id);
                const float* w = was != prev_xf_.end() ? was->second.data() : nullptr;
                for (int k = 0; k < 3; ++k) g.prev_pos[k] = w ? w[k] : g.pos[k];
                g.prev_scale = w ? w[3] : g.scale;
                for (int k = 0; k < 4; ++k) g.prev_rot[k] = w ? w[4 + k] : g.rot[k];
                xf_now[d.id] = {g.pos[0], g.pos[1], g.pos[2], g.scale, g.rot[0], g.rot[1], g.rot[2], g.rot[3]};
            }
            out[n++] = g;
            ++here;
        }
        counts_[frame][sh] = here;
    }
    prev_xf_.swap(xf_now);
    drawn_ = n;
}

void DropRenderer::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || drawn_ == 0) return;
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    UINT at = 0;
    for (int sh = 0; sh < kShapes; ++sh) {
        const UINT c = counts_[frame][sh];
        if (!c) continue;
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(at) * sizeof(DropGpu));
        cmd->DrawIndexedInstanced(drop_mesh().count[sh], c, drop_mesh().first[sh], 0, 0);
        at += c;
    }
}

}  // namespace engine
