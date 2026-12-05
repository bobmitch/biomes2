#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/build_renderer.h"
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
// height, 9 bits each. The largest value is 8 x (511 + 512 x 511) =
// 2,097,144, and 2^24 is where a float stops counting exactly -- the same
// bound the tile origin is packed against.
static float piece_look(const PieceDef& d) {
    const float k = float(int(d.kind));
    if (!d.has_opening()) return k;
    const float ow = float(int(d.opening[0] * 100.0f + 0.5f));
    const float oh = float(int(d.opening[1] * 100.0f + 0.5f));
    return k + 8.0f * (ow + 512.0f * oh);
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
        Model m;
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
        models_[size_t(i)] = m;
    }
    // THE MARK: a unit cube about the origin, scaled per instance into a
    // snap-point dot. One model, however many points are shown.
    {
        Model m;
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
    const D3D12_INPUT_ELEMENT_DESC layout[4] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        // The surface cache's uv, in its TYPE's tile (piece_table.h).
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        // What a detailed mesh's vertex is made of (piece_table.h's `mat`).
        {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 4};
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
    pd.NumRenderTargets = 3;
    pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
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
    pd.RTVFormats[0] = pd.RTVFormats[1] = pd.RTVFormats[2] = DXGI_FORMAT_UNKNOWN;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.SlopeScaledDepthBias = 2.0f;
    pd.RasterizerState.DepthBiasClamp = 0.002f;
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&shadow_pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (build shadow)", hr); return false; }
    ready_ = true;
    return true;
}

void BuildRenderer::prepare(UINT frame, const Structures& s, const float cam[3],
                            const float view_proj[16], const Ghost* ghosts, int nghosts,
                            const BuildLightmap* lm) {
    groups_[frame].clear();
    ghost_first_[frame] = -1;
    ghost_n_[frame] = 0;
    marker_group_[frame] = -1;
    const Ghost* ghost = (ghosts && nghosts > 0) ? &ghosts[0] : nullptr;
    drawn_ = 0;
    if (!ready_) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    BuildGpu* out = inst_cpu_[frame];
    UINT n = 0, cam_total = 0;
    dropped_ = 0;
    const std::vector<Placed>& placed = s.pieces();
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
        for (const Placed& q : placed) {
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
            // A scanned type says which row of the scan table it wears.
            g.mode = 0.0f;
            if (scans_on_ && m < scan_rows_.size() && scan_rows_[m] >= 0)
                g.mode = -1.0f - float(scan_rows_[m]);
            for (int k = 0; k < 3; ++k) g.emit[k] = d.emissive[k];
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
            if (in) out[n++] = g; else defer_.push_back(g);
        }
        const UINT cam_n = n - first;
        size_t left = defer_.size();
        for (const BuildGpu& g : defer_) {
            if (n >= max_drawn_) break;
            out[n++] = g;
            --left;
        }
        dropped_ += left;
        cam_total += cam_n;
        if (n > first) groups_[frame].push_back(Group{m, first, cam_n, n - first});
    }
    drawn_ = cam_total;
    instances_ = n;
    // The ghost last, after everything placed: one instance for a piece
    // and a run of them for a PREFAB, grouped by model because a draw is
    // per model. The pixel shader tells them apart by `mode`.
    if (ghosts && nghosts > 0) {
        ghost_first_[frame] = int(groups_[frame].size());
        int at = 0;
        while (at < nghosts && n < max_drawn_) {
            const int ty = ghosts[at].type;
            if (ty < 0) { ++at; continue; }
            const UINT first = n;
            // A RUN OF ONE MODEL. The prefab generator already emits its
            // decks and then its walls, so in practice this is two runs
            // and not a hundred and fifty; it is written as a run anyway,
            // because a generator that interleaved them would otherwise
            // draw every piece as its own group with nothing said.
            while (at < nghosts && ghosts[at].type == ty && n < max_drawn_) {
                const Ghost& gh = ghosts[at];
                BuildGpu g = {};
                for (int k = 0; k < 3; ++k) g.pos[k] = gh.pos[k];
                for (int k = 0; k < 4; ++k) g.rot[k] = gh.rot[k];
                // The ghost carries its grain too, faintly: which way
                // round a wall faces is a thing to decide BEFORE putting
                // it down, and a flat green slab says nothing about it.
                g.look = piece_look((*table_)[ty]);
                g.mode = gh.ok ? 1.0f : 2.0f;
                // NO CACHE, and it has to be said: a zeroed struct means
                // the tile at the atlas's own origin, which belongs to
                // some real piece.
                g.lm = -1.0f;
                out[n++] = g;
                ++at;
            }
            if (n > first) {
                groups_[frame].push_back(Group{uint32_t(ty), first, n - first, n - first});
                ++ghost_n_[frame];
            }
        }
        if (ghost_n_[frame] == 0) ghost_first_[frame] = -1;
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
            g.mode = ghost->mark_chosen[e] ? 3.0f : 4.0f;
            g.lm = -1.0f;
            out[n++] = g;
        }
        if (n > first) {
            marker_group_[frame] = int(groups_[frame].size());
            groups_[frame].push_back(Group{bar_model(), first, n - first, n - first});
        }
    }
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
        if (is_overlay_group(frame, int(i))) continue;
        const Group& g = groups_[frame][i];
        if (g.count == 0) continue;   // every piece of this type is a caster only
        const Model& m = models_[g.model];
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
        cmd->DrawIndexedInstanced(m.count, g.count, m.first, 0, 0);
    }
}

void BuildRenderer::record_overlay(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_) return;
    if (ghost_n_[frame] == 0 && marker_group_[frame] < 0) return;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    // The ghost blended, then the markers opaque ON TOP of it.
    cmd->SetPipelineState(ghost_pso_.Get());
    for (int k = 0; k < ghost_n_[frame]; ++k) {
        const Group& g = groups_[frame][size_t(ghost_first_[frame] + k)];
        const Model& m = models_[g.model];
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
        cmd->DrawIndexedInstanced(m.count, g.count, m.first, 0, 0);
    }
    if (marker_group_[frame] >= 0) {
        cmd->SetPipelineState(marker_pso_.Get());
        const Group& g = groups_[frame][size_t(marker_group_[frame])];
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
        if (is_overlay_group(frame, int(i))) continue;
        const Group& g = groups_[frame][i];
        if (g.shadow == 0) continue;
        const Model& m = models_[g.model];
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(BuildGpu));
        cmd->DrawIndexedInstanced(m.count, g.shadow, m.first, 0, 0);
    }
}

}  // namespace build
}  // namespace engine
