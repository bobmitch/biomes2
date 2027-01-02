#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/build_renderer.h"
#include "engine/build/thatch.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {
namespace build {

namespace {

const char* kShader = "engine/render/shaders/build.hlsl";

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

// WHAT THE DRAW IS TOLD ABOUT A PIECE'S SHAPE, in one float. `look` has
// always been the KIND -- which grain to lay on it -- and a window needs
// its OPENING there too: the instance struct is four float4 with every
// word spoken for, and this file's own precedent is a value packed into
// one (the grain in a float of padding, a marker's half extents in
// `tint`, the cache's tile origin in `lm`).
//
// kind in the low three bits, then the opening in CENTIMETRES, width and
// height, 9 bits each, and WHERE UP THE PIECE its middle sits in QUARTER
// METRES, 3 bits. The largest value is 8 x (511 + 512 x (511 + 512 x 7)) =
// 16,777,208, and 2^24 is where a float stops counting exactly -- the same
// bound the tile origin is packed against, and the reason the last field
// is three bits and not nine.
//
// THE THIRD FIELD IS A FIX, NOT A FEATURE. A wall's model origin is at its
// FOOT, so the shader's `local.y` runs 0 to h and `abs(local.y)` centres
// the hole on the FLOOR: the window was drawn as a letterbox slot at the
// bottom of the wall, half of it below the ground, while the GI took its
// jambs, sill and lintel from `gi_c` and had the hole correctly a metre
// up. Nothing in the layer compares the two, so it survived phase 4.
// A STAIR USES THE SAME THREE FIELDS FOR ITS PITCH -- its plan run and its
// climb, in centimetres -- because what they really hold is WHAT THE SHADER
// NEEDS TO KNOW ABOUT THE SHAPE beyond its kind, and no piece needs both.
// A stair's stringers are sticks running up the slope and their grain has
// to follow it, which is a direction only these two numbers give.
// THE LOOK IS NOT THE KIND, and there are three bits for it. A ridge cap, a
// hip and a valley are ROOFS to the eye -- plates with boards under them,
// thatch over, rafters below -- and the shader's roof branch finds each
// face's own way up the slope from its normal; a GABLE is the eighth look,
// a wall's faces with a timber along its top, and its pitch goes in the
// same two fields a stair's does, so the timber's grain can follow it.
static float look_kind(PieceKind k) {
    switch (k) {
        case PieceKind::RoofCap:
        case PieceKind::RoofHip:
        case PieceKind::RoofValley: return float(int(PieceKind::Roof45));
        case PieceKind::Gable: return 7.0f;
        case PieceKind::Chest:
        case PieceKind::Bench:
        case PieceKind::Bed:
        case PieceKind::Press:
        case PieceKind::Block:
        case PieceKind::Raft: return float(int(PieceKind::Campfire));   // drawn detail only
        default: return float(int(k));
    }
}
static_assert(int(PieceKind::Stair) == 6, "the shader reads look 6 as a stair and 7 as a gable");

static float piece_look(const PieceDef& d) {
    const float k = look_kind(d.kind);
    float a = 0.0f, b = 0.0f, c = 0.0f;
    if (d.kind == PieceKind::Stair) {
        a = float(int(d.h * 100.0f + 0.5f));
        b = float(int((d.rise > 0.0f ? d.rise : d.h) * 100.0f + 0.5f));
    } else if (d.kind == PieceKind::Chest) {               // where its lid turns, half centimetres
        a = float(int(chest_rim(d) * 200.0f + 0.5f));
        b = float(int(chest_hinge(d) * 200.0f + 0.5f));
    } else if (d.kind == PieceKind::Gable) {
        a = float(int(d.w * 100.0f + 0.5f));
        b = float(int(d.h * 100.0f + 0.5f));
    } else if (d.has_opening()) {
        a = float(int(d.opening[0] * 100.0f + 0.5f));
        b = float(int(d.opening[1] * 100.0f + 0.5f));
        // Centred on the face: the loader refuses a wall whose middle is
        // not a whole number of quarter metres up (piece_table.cpp).
        c = float(int(0.5f * d.h / 0.25f + 0.5f));
    } else {
        return k;
    }
    return k + 8.0f * (a + 512.0f * (b + 512.0f * c));
}

bool BuildRenderer::init(ID3D12Device* device, ID3D12CommandQueue* queue,
                         ID3D12RootSignature* mesh_root, const PieceTable* table,
                         std::string& error) {
    table_ = table;
    if (!table_ || table_->size() == 0) { error = "no piece table"; return false; }
    // One vertex and index buffer for every piece type, with its range.
    std::vector<PieceDef::Vertex> verts;
    std::vector<uint32_t> idx;
    models_.resize(size_t(table_->size()) + 1);     // the piece types, then the bar
    for (int i = 0; i < table_->size(); ++i) {
        const PieceDef& d = (*table_)[i];
        Model m = {};
        m.base = uint32_t(verts.size());
        m.first = uint32_t(idx.size());
        // What is DRAWN: the detailed mesh where a kind has one (a
        // campfire), the box everywhere else.
        const bool detail = !d.draw_verts.empty();
        const std::vector<PieceDef::Vertex>& dv = detail ? d.draw_verts : d.verts;
        const std::vector<uint32_t>& di = detail ? d.draw_idx : d.idx;
        m.count = uint32_t(di.size());
        // ABSOLUTE indices and base vertex 0: SV_VertexID does not include
        // BaseVertexLocation on this driver, and every tree model read
        // model 0's vertices for a whole release because of it.
        for (uint32_t k : di) idx.push_back(m.base + k);
        verts.insert(verts.end(), dv.begin(), dv.end());
        m.far_first = m.cast_first = m.first;
        m.far_count = m.cast_count = m.count;
        if (!d.lod_idx.empty()) {
            auto add = [&](const std::vector<PieceDef::Vertex>& av, const std::vector<uint32_t>& ai,
                           uint32_t& first, uint32_t& count) {
                const uint32_t base = uint32_t(verts.size());
                first = uint32_t(idx.size());
                count = uint32_t(ai.size());
                for (uint32_t k : ai) idx.push_back(base + k);
                verts.insert(verts.end(), av.begin(), av.end());
            };
            add(d.lod_verts, d.lod_idx, m.far_first, m.far_count);
            add(d.verts, d.idx, m.cast_first, m.cast_count);
        }
        models_[size_t(i)] = m;
    }
    // THE MARK: a unit cube about the origin, scaled per instance into a
    // snap-point dot. One model, however many points are shown.
    {
        Model m = {};
        m.base = uint32_t(verts.size());
        m.first = uint32_t(idx.size());
        static const int kFace[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1},
                                        {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        static const float kNrm[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0},
                                         {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        for (int f = 0; f < 6; ++f) {
            const uint32_t base = uint32_t(verts.size());
            for (int c = 0; c < 4; ++c) {
                const int b = kFace[f][c];
                PieceDef::Vertex v = {};
                v.pos[0] = (b & 1) ? 1.0f : -1.0f;
                v.pos[1] = (b & 2) ? 1.0f : -1.0f;
                v.pos[2] = (b & 4) ? 1.0f : -1.0f;
                for (int k = 0; k < 3; ++k) v.nrm[k] = kNrm[f][k];
                verts.push_back(v);
            }
            idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
            idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 3);
        }
        m.count = uint32_t(idx.size()) - m.first;
        m.far_first = m.cast_first = m.first;
        m.far_count = m.cast_count = m.count;
        models_.back() = m;
    }

    const UINT64 vbytes = verts.size() * sizeof(PieceDef::Vertex), ibytes = idx.size() * 4;
    vb_ = buffer(device, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ib_ = buffer(device, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> up = buffer(device, vbytes + ibytes, D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!vb_ || !ib_ || !up) { error = "build mesh buffers"; return false; }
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
        if (FAILED(hr)) { error = hr_text("build upload setup", hr); return false; }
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
    vbv_.StrideInBytes = sizeof(PieceDef::Vertex);
    ibv_.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv_.SizeInBytes = UINT(ibytes);
    ibv_.Format = DXGI_FORMAT_R32_UINT;

    for (UINT f = 0; f < kFrames; ++f) {
        inst_[f] = buffer(device, UINT64(kMaxDrawn) * sizeof(BuildGpu), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!inst_[f]) { error = "build instance buffer"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
    }

    ComPtr<ID3DBlob> vs, ps, vss;
    if (!compile_shader(kShader, "vs_build", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_build", "ps_5_1", ps, error)) return false;
    if (!compile_shader(kShader, "vs_build_shadow", "vs_5_1", vss, error)) return false;
    // A WINDOW'S HOLE HAS TO BE IN THE SHADOW MAP TOO, or the eye sees
    // through it and a solid wall's shadow falls on the floor behind.
    // That is the one reason the caster pass has a pixel shader at all.
    ComPtr<ID3DBlob> pss;
    if (!compile_shader(kShader, "ps_build_shadow", "ps_5_1", pss, error)) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[6] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        // The surface cache's uv, in its TYPE's tile (piece_table.h).
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        // What a detailed mesh's vertex is made of (piece_table.h's `mat`).
        {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        // A round stick's axis (piece_table.h's `tan`), for a rafter's scan.
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    static_assert(sizeof(PieceDef::Vertex) == 56, "the input layout above is the vertex's");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 6};
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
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
    HRESULT hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (build)", hr); return false; }
    // THE GHOST: the same shaders, ALPHA BLENDED. It was a flat colour
    // behind a 4x4 screen door, and the screen door is what made it slow
    // to read -- the pattern is fixed in SCREEN space, so as the aim
    // moves each pixel flips between the ghost and what is behind it,
    // TAA's clamp fights that, and the thing only settles once the
    // player holds still. Blended, it is right on the first frame.
    //
    // Depth still WRITES, and the cull is still back faces, so a convex
    // piece draws exactly one layer; that one layer is enough to give TAA
    // a motion vector and to hide the sparks behind it. The puddle mask
    // (target 2) is masked OFF instead of being blended: a ghost is not a
    // surface, and the opaque pipeline's zero there was quietly taking
    // the reflection out of any puddle it stood over.
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC gd = pd;
        gd.BlendState.IndependentBlendEnable = TRUE;
        for (int t = 0; t < 2; ++t) {
            D3D12_RENDER_TARGET_BLEND_DESC& b = gd.BlendState.RenderTarget[t];
            b.BlendEnable = TRUE;
            b.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.BlendOp = D3D12_BLEND_OP_ADD;
            b.SrcBlendAlpha = D3D12_BLEND_SRC_ALPHA;
            b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        gd.BlendState.RenderTarget[2].RenderTargetWriteMask = 0;
        hr = device->CreateGraphicsPipelineState(&gd, IID_PPV_ARGS(&ghost_pso_));
        if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (build ghost)", hr); return false; }
        // THE JOINT MARKERS IGNORE DEPTH ALTOGETHER. They used to test
        // LESS like any solid, and they were visible only because the
        // ghost in front of them was a screen door and they showed
        // through its holes; the moment the ghost became solid they
        // disappeared, which is what finding this looked like. A bar is
        // a 3.5 cm affordance saying WHICH joint the solver chose -- the
        // one thing the player is being asked to read -- so being hidden
        // by the very piece it is about to attach is backwards, and
        // seeing the target's far edges through it is useful rather than
        // wrong. It still WRITES depth, so TAA reprojects it like a
        // surface instead of smearing it off the background.
        D3D12_GRAPHICS_PIPELINE_STATE_DESC md = pd;
        md.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        hr = device->CreateGraphicsPipelineState(&md, IID_PPV_ARGS(&marker_pso_));
        if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (build marker)", hr); return false; }
    }
    // Under the sun: depth only, both faces, the terrain caster's bias --
    // a hut has to shade its own floor.
    pd.VS = {vss->GetBufferPointer(), vss->GetBufferSize()};
    pd.PS = {pss->GetBufferPointer(), pss->GetBufferSize()};
    pd.NumRenderTargets = 0;
    pd.RTVFormats[0] = pd.RTVFormats[1] = pd.RTVFormats[2] = pd.RTVFormats[3] = pd.RTVFormats[4] = DXGI_FORMAT_UNKNOWN;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.SlopeScaledDepthBias = 2.0f;
    pd.RasterizerState.DepthBiasClamp = 0.002f;
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&shadow_pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (build shadow)", hr); return false; }
    ready_ = true;
    return true;
}

// How far its lid is up, and was last frame, ten bits each, and how full it is, 0 to 3.
float BuildRenderer::lid_of(const PieceDef& d, const Placed& q) const {
    int full = 0;
    for (const player::Carried& c : q.store) full += c.count > 0 ? 1 : 0;
    const int level = full == 0 ? 0 : 1 + (std::min)(2, 3 * full / (std::max)(1, d.store_slots + 1));
    Lid l;
    if (lids_) { const auto it = lids_->find(q.id); if (it != lids_->end()) l = it->second; }
    const auto code = [](float a) { return float(int((std::max)(0.0f, (std::min)(1.0f, a * 0.5f)) * 1023.0f + 0.5f)); };
    return code(l.now) + 1024.0f * (code(l.was) + 1024.0f * float(level));
}

void BuildRenderer::prepare(UINT frame, const Structures& s, const float cam[3],
                            const float view_proj[16], const Ghost* ghost,
                            const BuildLightmap* lm) {
    groups_[frame].clear();
    ghost_group_[frame] = -1;
    marker_group_[frame] = -1;
    drawn_ = 0;
    if (!ready_) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    BuildGpu* out = inst_cpu_[frame];
    UINT n = 0, cam_total = 0;
    dropped_ = 0;
    const std::vector<Placed>& placed = s.pieces();
    if (straw_gen_ != s.generation() || straw_.size() != placed.size()) {
        find_straw_masks(*table_, placed, straw_);
        straw_gen_ = s.generation();
    }
    // Grouped by model, so each type is one draw. The LAST model is the
    // marker bar, which belongs to no piece type and is filled below.
    for (uint32_t m = 0; m < uint32_t(table_->size()); ++m) {
        const UINT first = n;
        const PieceDef& d = (*table_)[int(m)];
        float radius = 0.0f;
        for (int k = 0; k < 3; ++k) radius = (std::max)(radius, (std::max)(std::fabs(d.lo[k]),
                                                                           std::fabs(d.hi[k])));
        radius *= 1.74f;
        defer_.clear();
        mid_.clear();
        const bool two = !d.lod_idx.empty();
        for (size_t pi = 0; pi < placed.size(); ++pi) {
            const Placed& q = placed[pi];
            if (q.type != m) continue;
            const float dx = q.pos[0] - cam[0], dz = q.pos[2] - cam[2];
            if (dx * dx + dz * dz > (kDrawDist + radius) * (kDrawDist + radius)) continue;
            // IN RANGE AND NO ROOM. Counted, never silent: what falls off
            // the end of this list is an occluder, and the frame says so.
            if (n >= max_drawn_) { ++dropped_; continue; }
            bool in = true;
            for (int p = 0; p < 6 && in; ++p)
                if (planes[p][0] * q.pos[0] + planes[p][1] * q.pos[1] + planes[p][2] * q.pos[2] +
                    planes[p][3] < -radius) in = false;
            BuildGpu g = {};
            for (int k = 0; k < 3; ++k) g.pos[k] = q.pos[k];
            for (int k = 0; k < 4; ++k) g.rot[k] = q.rot[k];
            for (int k = 0; k < 3; ++k) g.tint[k] = srgb_to_linear(d.colour[k]);
            g.look = piece_look(d);
            g.straw = float(straw_[pi]);
            if (d.stores()) g.straw = lid_of(d, q);
            // A scanned type says which row of the scan table it wears.
            g.mode = 0.0f;
            if (scans_on_ && m < scan_rows_.size() && scan_rows_[m] >= 0)
                g.mode = -1.0f - float(scan_rows_[m]);
            // A piece whose light FLICKERS burns, and its glow follows the
            // eye into daylight (build.hlsl's piece_glow): the sign says so.
            const bool burns = d.light_lumens > 0.0f && d.light_flicker > 0.0f && d.emits();
            for (int k = 0; k < 3; ++k) g.emit[k] = burns ? -(std::max)(d.emissive[k], 1e-6f) : d.emissive[k];
            // A FIRE THAT HAS GONE OUT (pieces.json `fuel`): its embers go
            // cold. A campfire has no `emissive` and draws through its own
            // branch, which never reads emit, so emit.x is free to say so.
            if (d.fuelled()) { g.emit[0] = q.out ? 1.0f : 0.0f; g.emit[1] = g.emit[2] = 0.0f; }
            // WHAT IS ON A SPIT (ADR-017 decision 6): a spit gives off no
            // light, so its emit carries each slot's state, a byte a slot
            // -- 0 empty; 1..201 raw to done; 201..255 done to burnt --
            // two to a float (exact: 65535 < 2^24).
            if (d.cooks()) {
                int code[Placed::kCookSlots] = {0, 0, 0, 0};
                for (int k = 0; k < Placed::kCookSlots; ++k) {
                    if (q.cook_rule[k] < 0 || size_t(q.cook_rule[k]) >= d.cook.size()) continue;
                    const PieceDef::CookRule& r = d.cook[size_t(q.cook_rule[k])];
                    const float t = q.cook_t[k];
                    if (t < r.cook_s) code[k] = 1 + int(200.0f * t / r.cook_s);
                    else code[k] = 201 + int(54.0f * (std::min)(1.0f, (t - r.cook_s) / r.burn_s));
                }
                g.emit[0] = float(code[0] + 256 * code[1]);
                g.emit[1] = float(code[2] + 256 * code[3]);
                g.emit[2] = 0.0f;
            }
            // Its own tile in the surface cache, or -1 if the atlas had no
            // room: the draw then falls back to the open-ground answer
            // rather than reading a stranger's texels.
            g.lm = lm ? lm->origin_of(q.id) : -1.0f;
            // A PIECE OUT OF THE FRUSTUM IS A CASTER AND NOT A DRAW. One
            // list used to serve both, culled against the CAMERA -- so
            // standing in a sealed hut, the roof over the eye and the wall
            // behind it were in no cascade at all and the sun shone
            // straight through them: the room's mist was lit as open
            // daylight: --leak-test's sealed hut read 1.89 nits and
            // 0.00291 now, 17.5x darker than the untold scene against
            // 10,480x. No shadow bias could reach it -- a metre of bias
            // towards shadow changed nothing -- because the occluder was
            // never drawn, and no guard that reads a SURFACE could see it
            // either: every interior surface of a sealed room faces away
            // from the sun, so its direct target is zero regardless. The
            // trees and the rocks have always had a list of their own for
            // the sun. Here the partition is enough: in frustum first.
            for (int k = 0; k < 3; ++k) g.prev_pos[k] = g.pos[k];
            for (int k = 0; k < 4; ++k) g.prev_rot[k] = g.rot[k];
            if (!in) { defer_.push_back(g); continue; }
            if (two) {
                const float dy = q.pos[1] + 0.5f * (d.lo[1] + d.hi[1]) - cam[1];
                if (dx * dx + dy * dy + dz * dz > stone_near_ * stone_near_) { mid_.push_back(g); continue; }
            }
            out[n++] = g;
        }
        const UINT fine = n - first;
        size_t left = 0;
        for (const BuildGpu& g : mid_) {
            if (n >= max_drawn_) { ++left; continue; }
            out[n++] = g;
        }
        // THE EXTRAS OF THIS TYPE (a raft): its own pose, no cache, no
        // scan row (it wears none), culled as a piece is.
        for (size_t xi = 0; xi < extras_.size(); ++xi) {
            const BuildExtra& x = extras_[xi];
            if (x.type != int(m)) continue;
            const float dx = x.pos[0] - cam[0], dz = x.pos[2] - cam[2];
            if (dx * dx + dz * dz > (kDrawDist + radius) * (kDrawDist + radius)) continue;
            if (n >= max_drawn_) { ++dropped_; continue; }
            bool in = true;
            for (int p = 0; p < 6 && in; ++p)
                if (planes[p][0] * x.pos[0] + planes[p][1] * x.pos[1] + planes[p][2] * x.pos[2] +
                    planes[p][3] < -radius) in = false;
            BuildGpu g = {};
            for (int k = 0; k < 3; ++k) g.pos[k] = x.pos[k];
            for (int k = 0; k < 4; ++k) g.rot[k] = x.rot[k];
            for (int k = 0; k < 3; ++k) g.tint[k] = srgb_to_linear(d.colour[k]);
            g.look = piece_look(d);
            // Its scan row, as a built piece's (a raft's timber, sail, bark
            // and rope).
            g.mode = 0.0f;
            if (scans_on_ && m < scan_rows_.size() && scan_rows_[m] >= 0) g.mode = -1.0f - float(scan_rows_[m]);
            g.lm = -1.0f;
            // Where this part was last frame: the same place in last frame's
            // list, if it held the same type; otherwise here.
            const bool had = xi < prev_extras_.size() && prev_extras_[xi].type == x.type;
            for (int k = 0; k < 3; ++k) g.prev_pos[k] = had ? prev_extras_[xi].pos[k] : g.pos[k];
            for (int k = 0; k < 4; ++k) g.prev_rot[k] = had ? prev_extras_[xi].rot[k] : g.rot[k];
            if (in) out[n++] = g; else defer_.push_back(g);
        }
        const UINT cam_n = n - first;
        left += defer_.size();
        for (const BuildGpu& g : defer_) {
            if (n >= max_drawn_) break;
            out[n++] = g;
            --left;
        }
        dropped_ += left;
        cam_total += cam_n;
        if (n > first) groups_[frame].push_back(Group{m, first, cam_n, n - first, two ? fine : cam_n});
    }
    drawn_ = cam_total;
    instances_ = n;
    // The ghost last, as its own group: it is one instance of one model
    // and the pixel shader tells it apart by `mode`.
    if (ghost && ghost->type >= 0 && n < max_drawn_) {
        BuildGpu g = {};
        for (int k = 0; k < 3; ++k) g.pos[k] = ghost->pos[k];
        for (int k = 0; k < 4; ++k) g.rot[k] = ghost->rot[k];
        // The ghost carries its grain too, faintly: which way round a
        // wall faces is a thing to decide BEFORE putting it down, and a
        // flat green slab says nothing about it.
        g.look = piece_look((*table_)[ghost->type]);
        g.straw = float(straw_groups((*table_)[ghost->type], ~0u));   // alone, until it is placed
        g.mode = ghost->ok ? 1.0f : 2.0f;
        // NO CACHE, and it has to be said: a zeroed struct means the tile
        // at the atlas's own origin, which belongs to some real piece.
        g.lm = -1.0f;
        for (int k = 0; k < 3; ++k) g.prev_pos[k] = g.pos[k];
        for (int k = 0; k < 4; ++k) g.prev_rot[k] = g.rot[k];
        const UINT first = n;
        out[n++] = g;
        ghost_group_[frame] = int(groups_[frame].size());
        groups_[frame].push_back(Group{uint32_t(ghost->type), first, 1, 1, 1});
    }
    // THE SNAP POINTS IN REACH, after the ghost: every one near enough to
    // be joined to, as a small cube, with the one actually taken lit and
    // larger. It was the chosen EDGE as a bright bar and the target's
    // other edges as faint ones -- which told the player where the solver
    // had landed and nothing about where else it could land, so finding
    // the next join still meant walking up to it. Dots show the whole
    // lattice at once, which is the half of "I cannot see the edge I am
    // attaching to" that no amount of solver work was going to fix.
    if (ghost && ghost->marks > 0) {
        const UINT first = n;
        for (int e = 0; e < ghost->marks && n < max_drawn_; ++e) {
            BuildGpu g = {};
            for (int k = 0; k < 3; ++k) g.pos[k] = ghost->mark_p[e][k];
            g.rot[3] = 1.0f;
            const float r = ghost->mark_chosen[e] ? 0.055f : 0.028f;
            g.tint[0] = r;
            g.tint[1] = r;
            g.tint[2] = r;
            g.mode = ghost->arc ? 5.0f : (ghost->mark_chosen[e] ? 3.0f : 4.0f);
            g.lm = -1.0f;
            for (int k = 0; k < 3; ++k) g.prev_pos[k] = g.pos[k];
            g.prev_rot[3] = 1.0f;
            out[n++] = g;
        }
        if (n > first) {
            marker_group_[frame] = int(groups_[frame].size());
            groups_[frame].push_back(Group{bar_model(), first, n - first, n - first, n - first});
        }
    }
    prev_extras_ = extras_;
}

void BuildRenderer::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || groups_[frame].empty()) return;
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    for (size_t i = 0; i < groups_[frame].size(); ++i) {
        // The ghost and the markers are drawn later, over the finished
        // scene: see record_overlay.
        if (int(i) == ghost_group_[frame] || int(i) == marker_group_[frame]) continue;
        const Group& g = groups_[frame][i];
        if (g.count == 0) continue;   // every piece of this type is a caster only
        const Model& m = models_[g.model];
        // SV_InstanceID counts from 0 whatever the start instance, so the
        // second range moves the view, as every group's does.
        if (g.fine > 0) {
            cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
            cmd->DrawIndexedInstanced(m.count, g.fine, m.first, 0, 0);
        }
        if (g.count > g.fine) {
            cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first + g.fine) * sizeof(BuildGpu));
            cmd->DrawIndexedInstanced(m.far_count, g.count - g.fine, m.far_first, 0, 0);
        }
    }
}

void BuildRenderer::record_overlay(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_) return;
    if (ghost_group_[frame] < 0 && marker_group_[frame] < 0) return;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    // The ghost blended, then the markers opaque ON TOP of it.
    const int order[2] = {ghost_group_[frame], marker_group_[frame]};
    for (int k = 0; k < 2; ++k) {
        if (order[k] < 0) continue;
        cmd->SetPipelineState(k == 0 ? ghost_pso_.Get() : marker_pso_.Get());
        const Group& g = groups_[frame][size_t(order[k])];
        const Model& m = models_[g.model];
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
        cmd->DrawIndexedInstanced(m.count, g.count, m.first, 0, 0);
    }
}

void BuildRenderer::record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || groups_[frame].empty()) return;
    cmd->SetPipelineState(shadow_pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    for (size_t i = 0; i < groups_[frame].size(); ++i) {
        // The ghost casts nothing: it is not there yet. Nor do the
        // markers, which are not in the world at all.
        if (int(i) == ghost_group_[frame] || int(i) == marker_group_[frame]) continue;
        const Group& g = groups_[frame][i];
        if (g.shadow == 0) continue;
        const Model& m = models_[g.model];
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
        cmd->DrawIndexedInstanced(m.cast_count, g.shadow, m.cast_first, 0, 0);
    }
}

}  // namespace build
}  // namespace engine
