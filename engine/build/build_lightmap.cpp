#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/build_lightmap.h"
#include "engine/build/structures.h"
#include "engine/render/build_gi.h"
#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {
namespace build {

namespace {

const char* kShader = "engine/render/shaders/build_lightmap.hlsl";

struct LmConstants {
    UINT w, h;
    float fill;
    float jobs;
    float lights;
    float light_gain;
    // HOW MANY NODES THE TREE HAS. Load-bearing: the shader's traversal
    // starts at node 0 unconditionally, and an EMPTY tree reads node 0 as
    // zeros whose `next` is 0, so the ray never leaves it and the dispatch
    // never ends -- a device hang, reachable from the shipping table by
    // placing one `campfire`.
    UINT  nodes;
    float pad[1];
};
static_assert(sizeof(LmConstants) == 32, "LmConstants must match build_lightmap.hlsl");

// What one piece's trace needs, and all of it derived: see the structs of
// the same names in build_lightmap.hlsl.
struct LmJob {
    float tile[4];
    UINT  range[4];
    // THE GROUND UNDER THIS PIECE. The trace knows about boxes and about
    // nothing else, so a ray pointing DOWN met no occluder and was counted
    // as open sky -- the terrain is not a box. Harmless under a deck, which
    // blocks those rays itself; ruinous without one, and that is what most
    // people build first: a sealed hut with a plank floor read 0.0029 nits
    // and the SAME ROOM with none read 108, which is 78% of the daylight
    // outside it, because every interior wall saw a hemisphere of sky below
    // it. One plane, from the world height under the piece.
    float ground[4];
};
struct LmFace {
    float rect[4];
    float o[4];
    float du[4];
    float dv[4];
    float n[4];
};
struct LmBox {
    float c_cs[4];
    float h_sn[4];
    float pitch[4];
    float em[4];     // phase 3: linear nits x the gain, 0 for a piece that does not emit
};
// A STATIC LIGHT WHOSE BOUNCE THE CACHE CARRIES (local_lights.h's
// `bounce`). Its DIRECT light is the shadow cube's and stays there: this
// is only what the walls round it pass on, which the fill's wrapped 20%
// cannot put round a corner.
struct LmLight {
    float pos[3];
    float range;
    float intensity[3];   // candela per channel, as the light list carries it
    float pad;
};
static_assert(sizeof(LmLight) == 32, "LmLight is mirrored in build_lightmap.hlsl");
// THE BVH'S NODE, as the shader reads it: two float4, `first` and `meta`
// bit-copied into the w components. BvhNode is already that layout, so this
// is a memcpy and the static_assert is what keeps it one.
static_assert(sizeof(BvhNode) == 32, "the BVH node is two float4 in build_lightmap.hlsl");
static_assert(sizeof(LmJob) == 48 && sizeof(LmFace) == 80 && sizeof(LmBox) == 64,
              "the trace's buffers must match build_lightmap.hlsl");
static_assert(BuildLightmap::kMaxMeans == 32768,
              "kLmMeans in build_lightmap.hlsl is this");
static_assert(kMaxFaces == 6, "the bounce packs one mesh face per slab of the box, three bits each");
static_assert(BG_FACES == kMaxFaces, "BG_FACES is kMaxFaces where the shader can see it");

}  // namespace

bool BuildLightmap::init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv_slot,
                         UINT uav_slot, const PieceTable* table, std::string& error) {
    ready_ = false;
    table_ = table;
    heap_ = heap;
    uav_slot_ = uav_slot;
    // CALLED AGAIN WHEN THE PIECE TABLE RELOADS (F12), so every piece of
    // allocator state goes back to where a first call found it: the bands,
    // the per-piece slots and the trace's queues all describe a table that
    // no longer exists. `types_` below is reassigned whole, which hands
    // back each type's free list with it.
    slot_.clear();
    queue_.clear();
    next_.clear();
    queued_.clear();
    next_y_ = 0;
    bands_ = 0;
    overflow_ = 0;
    traced_ = 0;
    stamp_ = 0;
    gen_ = ~0ull;
    fill_due_ = true;
    requeue_all_ = true;
    inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!table_ || table_->size() == 0) { error = "build lightmap: no piece table"; return false; }

    types_.assign(size_t(table_->size()), Type());
    for (int i = 0; i < table_->size(); ++i) {
        const PieceDef& d = (*table_)[i];
        Type& t = types_[size_t(i)];
        t.tile_w = UINT((std::max)(1, d.lm_w));
        t.tile_h = UINT((std::max)(1, d.lm_h));
        // THE BOX'S SIX FACES AGAINST THE MESH'S (phase 5). The gi box's
        // own axes in the piece's frame are x, then y and z turned by the
        // pitch a roof has (bg_pitch_out; 1, 0 for every other kind), so
        // each face's outward normal is one of those with a sign. The
        // mesh face whose normal matches is the one whose texels a ray
        // entering that slab actually lands on. No match (nothing is
        // within 25 degrees) leaves -1, which bounces nothing.
        for (int bf = 0; bf < 6; ++bf) {
            const int ax = bf >> 1;
            const float sg = (bf & 1) ? 1.0f : -1.0f;
            float n[3] = {0.0f, 0.0f, 0.0f};
            if (ax == 0) n[0] = sg;
            else if (ax == 1) { n[1] = sg * d.gi_cp; n[2] = -sg * d.gi_sp; }
            else { n[1] = sg * d.gi_sp; n[2] = sg * d.gi_cp; }
            float best = 0.9f;
            for (size_t f = 0; f < d.faces.size() && f * 4 < d.verts.size(); ++f) {
                const float* m = d.verts[f * 4].nrm;
                const float dp = n[0] * m[0] + n[1] * m[1] + n[2] * m[2];
                if (dp > best) { best = dp; t.box_face[bf] = int(f); }
            }
        }
        for (int bf = 0; bf < 6; ++bf)
            t.packed |= uint32_t(t.box_face[bf] < 0 ? 7 : t.box_face[bf]) << (bf * 3);
        // A PIECE OF PARTS (a gable, a cap, a hip, a valley) gets a map per
        // part, from that part's own frame: its x axis (cy, 0, sy) in the
        // piece, then y and z turned by its pitch about that axis -- local y
        // is cp up less sp along the yawed z, as bg_pitch_in has it.
        for (const GiPart& g : d.gi_parts) {
            const float zx = -g.sy, zz = g.cy;      // the part's yawed z
            uint32_t pk = 0;
            for (int bf = 0; bf < 6; ++bf) {
                const int ax = bf >> 1;
                const float sg = (bf & 1) ? 1.0f : -1.0f;
                float n[3];
                if (ax == 0) { n[0] = sg * g.cy; n[1] = 0.0f; n[2] = sg * g.sy; }
                else if (ax == 1) { n[0] = -sg * g.sp * zx; n[1] = sg * g.cp; n[2] = -sg * g.sp * zz; }
                else { n[0] = sg * g.cp * zx; n[1] = sg * g.sp; n[2] = sg * g.cp * zz; }
                float best = 0.9f;
                int face = -1;
                for (size_t f = 0; f < d.faces.size() && f * 4 < d.verts.size(); ++f) {
                    const float* m = d.verts[f * 4].nrm;
                    const float dp = n[0] * m[0] + n[1] * m[1] + n[2] * m[2];
                    if (dp > best) { best = dp; face = int(f); }
                }
                pk |= uint32_t(face < 0 ? 7 : face) << (bf * 3);
            }
            t.packed_parts.push_back(pk);
        }
        // A tile WIDER THAN THE ATLAS could never be placed, and a loader
        // that let one through would leave every piece of that type
        // uncached with nothing said. The face cap makes this unreachable
        // at any sane density; it is checked because that is the kind of
        // thing that stops being unreachable when a constant moves.
        if (d.lm_texels > kTileTexels) {
            char b[200];
            std::snprintf(b, sizeof b,
                          "build lightmap: %s wants %d texels, over the %d one tile may "
                          "hold (the trace denoises a tile in groupshared)",
                          d.id.c_str(), d.lm_texels, kTileTexels);
            error = b;
            return false;
        }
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
    // THE BOUNCE BUFFER (ADR-012 phase 5): one float per piece, the mean of
    // its own texels' share, read by every OTHER piece's rays. It is written
    // by the trace and read by the trace, so it never comes back to the CPU
    // and the loop has no frame of latency in it. Its UAV sits NEXT to the
    // atlas's, so the one descriptor table the pass already binds covers
    // both and no root parameter is spent.
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        // SIX per piece, one a face, and each a float4: rgb the mean RADIANCE
        // a lamp puts on that face, a the mean share of the sky it sees.
        bd.Width = UINT64(kMaxMeans) * 6ull * 4ull * sizeof(float);
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                   nullptr, IID_PPV_ARGS(&mean_)))) {
            error = "build lightmap bounce buffer";
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE hb = heap->GetCPUDescriptorHandleForHeapStart();
        hb.ptr += SIZE_T(uav_slot + 1) * inc_;
        D3D12_UNORDERED_ACCESS_VIEW_DESC ub = {};
        ub.Format = DXGI_FORMAT_UNKNOWN;
        ub.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        ub.Buffer.NumElements = kMaxMeans * 6;
        ub.Buffer.StructureByteStride = 4 * sizeof(float);
        device->CreateUnorderedAccessView(mean_.Get(), nullptr, &ub, hb);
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
    // THE TRACE'S THREE LISTS, double-buffered: the GPU reads them while
    // the frame runs, so one copy with two frames in flight is the upload
    // heap trap the mesher's brick staging already paid for.
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        // THE BOXES ARE THE WHOLE WORLD'S NOW, not a slice per job: the
        // trace traverses a BVH over every one of them (build_bvh.h), so
        // the list is the tree's and the nodes ride beside it.
        const UINT64 want[5] = {UINT64(kJobsPerFrame) * sizeof(LmJob),
                                UINT64(kJobsPerFrame) * BG_FACES * sizeof(LmFace),
                                UINT64(BuildBvh::kMaxBoxes) * sizeof(LmBox),
                                UINT64(kMaxLights) * sizeof(LmLight),
                                UINT64(kMaxNodes) * sizeof(BvhNode)};
        ComPtr<ID3D12Resource>* res[5][2] = {{&jobs_[0], &jobs_[1]},
                                             {&faces_[0], &faces_[1]},
                                             {&boxes_[0], &boxes_[1]},
                                             {&lights_[0], &lights_[1]},
                                             {&nodes_[0], &nodes_[1]}};
        void** cpu[5][2] = {{&jobs_cpu_[0], &jobs_cpu_[1]},
                            {&faces_cpu_[0], &faces_cpu_[1]},
                            {&boxes_cpu_[0], &boxes_cpu_[1]},
                            {&lights_cpu_[0], &lights_cpu_[1]},
                            {&nodes_cpu_[0], &nodes_cpu_[1]}};
        for (int k = 0; k < 5; ++k)
            for (int r = 0; r < 2; ++r) {
                bd.Width = want[k];
                ComPtr<ID3D12Resource>& out = *res[k][r];
                if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                           D3D12_RESOURCE_STATE_GENERIC_READ,
                                                           nullptr, IID_PPV_ARGS(&out))) ||
                    FAILED(out->Map(0, nullptr, cpu[k][r]))) {
                    error = "build lightmap trace buffers";
                    return false;
                }
            }
    }
    {
        D3D12_DESCRIPTOR_RANGE ru = {};
        ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ru.NumDescriptors = 2;   // the atlas, then the bounce buffer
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
    // The trace's own root: the same constants and the same UAV, plus the
    // three lists as ROOT SRVs -- they change every frame and a descriptor
    // table would mean a heap slot and a rewrite per frame for nothing.
    {
        D3D12_DESCRIPTOR_RANGE ru = {};
        ru.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ru.NumDescriptors = 2;   // the atlas, then the bounce buffer
        ru.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[7] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 5; ++k) {
            p[1 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[1 + k].Descriptor.ShaderRegister = UINT(k);
        }
        p[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[6].DescriptorTable.NumDescriptorRanges = 1;
        p[6].DescriptorTable.pDescriptorRanges = &ru;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 7;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            error = std::string("build lightmap trace root: ") +
                    (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                               IID_PPV_ARGS(&trace_root_)))) {
            error = "build lightmap trace CreateRootSignature";
            return false;
        }
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kShader, "cs_lm_trace", "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = trace_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&trace_pso_)))) {
            error = "build lightmap trace pso";
            return false;
        }
        // The denoise and the per-face means: a group per PIECE, on the
        // same root, after the trace.
        ComPtr<ID3DBlob> fs;
        if (!compile_shader(kShader, "cs_lm_filter", "cs_5_1", fs, error)) return false;
        cd.CS.pShaderBytecode = fs->GetBufferPointer();
        cd.CS.BytecodeLength = fs->GetBufferSize();
        if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&filter_pso_)))) {
            error = "build lightmap filter pso";
            return false;
        }
    }
    ready_ = true;
    fill_due_ = true;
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
    // A PIECE'S BOUNCE SLOT RIDES IN THE BOX LIST, so an allocation that
    // moves has to be written to the GPU again.
    bvh_dirty_ = true;
    const std::vector<Placed>& placed = s.pieces();
    for (const Placed& p : placed) {
        if (int(p.type) >= int(types_.size())) continue;
        auto it = slot_.find(p.id);
        if (it != slot_.end()) {
            // AN ID IS NOT ENOUGH TO IDENTIFY A PIECE ACROSS A LOAD.
            // `Structures::clear` resets its id counter, so a load hands
            // 1..n out again and a piece can inherit the slot of a
            // DIFFERENT piece that stood here before it. Same type, that
            // is only a stale tile and the invalidation puts it right;
            // a different type, and the tile is the wrong SIZE -- the
            // trace writes past its rect into whatever tile is packed
            // next to it, so one piece's light appears on another's
            // surface and nothing in the atlas is trustworthy again.
            if (it->second.type == p.type) { it->second.stamp = stamp_; continue; }
            if (it->second.type < types_.size())
                types_[it->second.type].free.push_back(uint32_t(it->second.origin));
            if (it->second.mean != ~0u) mean_free_.push_back(it->second.mean);
            slot_.erase(it);
        }
        const uint32_t o = take(int(p.type));
        if (o == ~0u) { ++overflow_; continue; }
        Slot sl;
        sl.origin = float(o);
        sl.stamp = stamp_;
        sl.type = p.type;
        // ITS SLOT IN THE BOUNCE BUFFER, dense and re-used, so the shader
        // indexes an array rather than hunting for a piece id. Past the cap
        // a piece bounces nothing, which is the open-ground answer and the
        // safe side; `overflow()` already counts a piece with no tile.
        if (!mean_free_.empty()) {
            sl.mean = mean_free_.back();
            mean_free_.pop_back();
        } else {
            sl.mean = mean_next_ < kMaxMeans ? mean_next_++ : ~0u;
        }
        sl.pass = 0;
        sl.seen = false;
        slot_.emplace(p.id, sl);
        // A fresh tile holds the flat fill, which is the open-ground
        // answer; it is queued here so that it gets its own.
        mark(p.id);
    }
    // SWEEP: anything not seen this pass is gone, and its tile goes back on
    // its own type's free list. A removal is a generation bump like any
    // other, so a bulk remove, a load and a single click all go one way.
    for (auto it = slot_.begin(); it != slot_.end();) {
        if (it->second.stamp == stamp_) { ++it; continue; }
        if (it->second.type < types_.size())
            types_[it->second.type].free.push_back(uint32_t(it->second.origin));
        if (it->second.mean != ~0u) mean_free_.push_back(it->second.mean);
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

void BuildLightmap::mark(uint32_t id) {
    if (queued_.find(id) != queued_.end()) return;
    queued_.emplace(id, char(1));
    queue_.push_back(id);
}

// EVERY PIECE THE BOX COULD HAVE CHANGED, which is every piece within a
// ray's reach of it: a wall going up darkens the room it closes, not just
// its own texels.
//
// It walks the whole piece list rather than asking the cell grid, and that
// is a deliberate trade: a placement is rare (a click, or a load), ten
// thousand distance tests are a fifth of a millisecond, and the grid query
// that would avoid them hands back boxes rather than ids. If a paste ever
// places thousands of pieces in one frame this is the first thing to
// change, and nothing else has to move with it.
// A PIECE THAT IS DIRTIED STARTS ITS ITERATION OVER, because what it
// bounced off may have moved. Marking alone would leave its pass count
// where it was and it would converge against stale neighbours.
void BuildLightmap::restart(uint32_t id) {
    const auto it = slot_.find(id);
    if (it != slot_.end()) it->second.pass = 0;
    mark(id);
}

void BuildLightmap::invalidate_box(const Structures& s, const float lo[3], const float hi[3]) {
    if (!ready_ || !table_) return;
    // THE REACH IS THE BOUNCE'S CONE, NOT ONE RAY'S. A texel's own rays go
    // kBgReach, so for phases 0-3 that was the whole dependency and this
    // was `kBgReach`. Since phase 5 a texel also carries what its
    // neighbours bounce, and THEIR value came from THEIR neighbours: after
    // kBouncePasses passes a texel depends on every piece within that many
    // rings. A piece outside the ring is never re-traced, and what it holds
    // DOES NOT DECAY -- it keeps the removed lamp's light for ever.
    //
    // It was reported as "I removed the test emitter and the light is still
    // there", and it hid for a day behind three things at once: a cold
    // start traces everything, so a save renders clean; by DAY the stale
    // bounce is a rounding error against the sky; and the test subjects
    // were a 4 m hut and a 12 m hall, both inside one ring. On a 19.5 m
    // build at night, with a lamp at one end, 99.4% of the light it put on
    // the far end survived its removal.
    const float r = kBgReach * float(kBouncePasses);
    const float blo[3] = {lo[0] - r, lo[1] - r, lo[2] - r};
    const float bhi[3] = {hi[0] + r, hi[1] + r, hi[2] + r};
    for (const Placed& q : s.pieces()) {
        if (int(q.type) >= int(types_.size())) continue;
        const float pr = (*table_)[q.type].radius;
        if (q.pos[0] + pr < blo[0] || q.pos[0] - pr > bhi[0]) continue;
        if (q.pos[1] + pr < blo[1] || q.pos[1] - pr > bhi[1]) continue;
        if (q.pos[2] + pr < blo[2] || q.pos[2] - pr > bhi[2]) continue;
        restart(q.id);
    }
}

void BuildLightmap::set_trace(bool on) {
    if (on == trace_) return;
    trace_ = on;
    // Off, every texel goes back to the flat fill; on, everything standing
    // is traced again. Either way the atlas is rewritten whole, so the A/B
    // is a switch and not a reload.
    fill_due_ = true;
    requeue_all_ = true;
}

// THE GAIN ON WHAT A LAMP PUTS INTO ITS ROOM (ADR-012 phase 3), which is a
// look decision and so a dial. It is baked into the texel, so moving it
// rewrites nothing but has to re-trace everything standing -- the same rule
// the fill follows, for the same reason.
// THE STATIC LIGHTS, every frame. Cheap to hand over and cheap to
// compare: a change requeues everything standing, because a light is a
// term in every texel's mean and there is no cell to dirty.
void BuildLightmap::set_lights(const float* v, UINT n) {
    if (n > kMaxLights) n = kMaxLights;
    if (n == last_lights_ && (n == 0 || std::memcmp(lights_seen_.data(), v,
                                                    size_t(n) * 8 * sizeof(float)) == 0))
        return;
    lights_seen_.assign(v, v + size_t(n) * 8);
    last_lights_ = n;
    requeue_all_ = true;
}

void BuildLightmap::set_light_bounce(float v) {
    if (v == light_bounce_) return;
    light_bounce_ = v;
    requeue_all_ = true;
}

void BuildLightmap::set_emit(float v) {
    if (v == emit_) return;
    emit_ = v;
    requeue_all_ = true;
    bvh_dirty_ = true;   // the emission is scaled into the box list
}

void BuildLightmap::set_fill(float v) {
    if (v == fill_) return;
    fill_ = v;
    // The fill is what an UNTRACED texel holds, so changing it rewrites the
    // atlas and everything standing is traced over it again.
    fill_due_ = true;
    requeue_all_ = true;
}

// THE GPU'S COPY OF THE TREE: every GI box in the world with this layer's
// own per-piece fields written into it, and the nodes beside them.
//
// IT IS THE WHOLE LIST AND NOT A SLICE PER JOB. Until the BVH a job carried
// the 512 nearest boxes, gathered round the piece being traced and walked in
// full by every ray -- which on 4,000 pieces capped 15,984 traces out of
// 16,000, so most of a real build was lit against a truncated room.
//
// WRITTEN ONLY WHEN IT MOVES: the tree's own generation, this layer's
// allocation (a piece's bounce slot is in the box), the emit dial, and the
// first trace of each piece (`seen`). On a settled build that is never.
void BuildLightmap::upload_bvh(const Structures& s) {
    const BuildBvh& bvh = s.gi_bvh();
    bvh_gen_ = bvh.generation();
    bvh_dirty_ = false;
    bvh_ring_ ^= 1;
    ++uploads_;
    const std::vector<Structures::Box>& bx = bvh.boxes();
    const std::vector<BvhNode>& nd = bvh.nodes();
    last_boxes_ = bx.size();
    last_nodes_ = nd.size();
    box_capped_ = bvh.overflow();
    LmBox* boxes = static_cast<LmBox*>(boxes_cpu_[bvh_ring_]);
    for (size_t b = 0; b < bx.size() && b < BuildBvh::kMaxBoxes; ++b) {
        LmBox& bo = boxes[b];
        for (int k = 0; k < 3; ++k) bo.c_cs[k] = bx[b].c[k];
        bo.c_cs[3] = bx[b].cs;
        for (int k = 0; k < 3; ++k) bo.h_sn[k] = bx[b].h[k];
        bo.h_sn[3] = bx[b].sn;
        bo.pitch[0] = bx[b].cp;
        bo.pitch[1] = bx[b].sn_p;
        // THE BOUNCE, from the sender's side: which slot holds this
        // piece's own mean share, and the ALBEDO it would send on. The
        // albedo is the SENDER's -- the pixel shader already applies the
        // receiver's -- and it is the MATERIAL's (ADR-009 decision 11b).
        // -1 where the sender has no slot of its own (the atlas had no
        // room, or it has never been traced), which bounces nothing: the
        // open-ground answer and the safe side.
        const auto ms = slot_.find(bx[b].id);
        const bool has = ms != slot_.end() && ms->second.mean != ~0u &&
                         ms->second.seen && ms->second.type < types_.size();
        bo.pitch[2] = has ? float(ms->second.mean * 6u) : -1.0f;
        // THE ALBEDO, RGB, PACKED INTO ONE FLOAT. There is nowhere else
        // for it -- the box is four float4 and every word is spoken for
        // -- and 8 bits a channel is plenty for a reflectance that
        // multiplies an estimate made from a few hundred rays. Exact in a
        // float either way: the largest value is 16,777,215 and 2^24 is
        // where exactness ends, the same bound the tile origin is packed
        // against.
        {
            const float r = (std::min)(255.0f, bx[b].albedo[0] * 255.0f + 0.5f);
            const float g = (std::min)(255.0f, bx[b].albedo[1] * 255.0f + 0.5f);
            const float bl = (std::min)(255.0f, bx[b].albedo[2] * 255.0f + 0.5f);
            bo.pitch[3] = float(int(r)) + float(int(g)) * 256.0f + float(int(bl)) * 65536.0f;
        }
        // WHICH MESH FACE EACH SLAB OF THIS BOX IS, three bits each: the
        // ray knows which slab it entered through and has to read THAT
        // face's mean, not the piece's average of a daylit outside and a
        // dark inside.
        for (int k = 0; k < 3; ++k) bo.em[k] = bx[b].em[k] * emit_;
        bo.em[3] = has ? float(types_[ms->second.type].packed_for(bx[b].part)) : 0.0f;
    }
    // The node count is bounded by 2n - 1 and the buffer by 2 * kMaxBoxes,
    // so this cannot bind; it is clamped because a truncated tree is a wall
    // a ray goes through and a silent cap in this layer has been wrong
    // three times out of three.
    if (nd.size() > size_t(kMaxNodes)) box_capped_ += nd.size() - size_t(kMaxNodes);
    std::memcpy(nodes_cpu_[bvh_ring_], nd.data(),
                (std::min)(nd.size(), size_t(kMaxNodes)) * sizeof(BvhNode));
}

// THIS FRAME'S BATCH: its tile, its six faces IN THE WORLD, and which pass
// of the bounce it is on. The boxes are no longer here at all -- the trace
// traverses one tree over every box in the world (upload_bvh above).
UINT BuildLightmap::build_batch(const Structures& s) {
    LmJob* jobs = static_cast<LmJob*>(jobs_cpu_[ring_]);
    LmFace* faces = static_cast<LmFace*>(faces_cpu_[ring_]);
    UINT n = 0;
    UINT texels = 0;
    UINT texel_first = 0;
    while (n < kJobsPerFrame && (n == 0 || texels < kTexelsPerFrame)) {
        // This sweep is drained: the pieces waiting on their next bounce
        // pass become the sweep after it -- AND NOT BEFORE THIS FRAME IS
        // OVER. A pass reads the per-face means the FILTER wrote, and the
        // filter runs once, after every trace in the batch; swapping the
        // next sweep in mid-batch would trace pass n + 1 against means
        // from pass n - 1, so how much light a room ends up with would
        // depend on where the texel budget happened to fall. A sweep
        // boundary is a frame boundary and the iteration is exact.
        if (queue_.empty()) {
            if (n > 0) break;
            if (next_.empty()) break;
            queue_.swap(next_);
        }
        const uint32_t id = queue_.back();
        queue_.pop_back();
        queued_.erase(id);
        const auto sl = slot_.find(id);
        const Placed* q = s.find(id);
        if (sl == slot_.end() || !q || int(q->type) >= int(types_.size())) continue;
        const PieceDef& d = (*table_)[q->type];
        if (d.faces.empty()) continue;
        // Its own middle, which is what the gather measures from.
        float mid[3];
        {
            const float lmid[3] = {0.5f * (d.lo[0] + d.hi[0]), 0.5f * (d.lo[1] + d.hi[1]),
                                   0.5f * (d.lo[2] + d.hi[2])};
            piece_point(q->pos, q->rot, lmid, mid);
        }
        LmJob& j = jobs[n];
        const uint32_t o = uint32_t(sl->second.origin);
        j.tile[0] = float(o % kW);
        j.tile[1] = float(o / kW);
        j.tile[2] = float(d.faces.size());
        j.tile[3] = float(texel_first);   // where this job's texels start in the dispatch
        // THE BOX RANGE IS GONE. Until the BVH a job carried the slice of
        // the box list its rays were tested against -- the 512 nearest
        // pieces, gathered per piece, and every ray walked all of them.
        // The trace traverses one tree over every box in the world now,
        // so there is no slice and nothing to cap.
        j.range[0] = 0;
        j.range[1] = 0;
        // bit 1: this is a BOUNCE pass and not the first one. bits 8 and
        // up: how many texels this tile holds, which the TRACE needs
        // because a group is a texel rather than a piece.
        //
        // PASS 0 MUST NOT READ THE MEANS, and for phases 5 to 5f it did.
        // The design says pass 0 is the sky a face sees directly and each
        // pass after it adds one bounce -- but the shader was never told
        // which pass it was on, so it always added whatever was in the
        // mean buffer. A restart therefore CONTINUED the old iteration
        // instead of starting a new one: the light a removed lamp had
        // baked into every mean was multiplied by the albedo four times
        // and then kept for ever. A piece's own colour is most of the way
        // to 1, so a quarter of the lamp survived its removal -- which is
        // the "I took the emitter down and the light is still there" a
        // player reported, and why it showed at NIGHT (the sky hides it by
        // day) and in a room big enough to be lit by that alone.
        j.range[2] = uint32_t(d.lm_texels) << 8;
        if (sl->second.pass > 0) j.range[2] |= 2u;
        // WHERE THIS PIECE WRITES ITS OWN MEAN, for everyone else's rays.
        j.range[3] = sl->second.mean == ~0u ? 0xFFFFFFFFu : sl->second.mean * 6u;
        j.ground[0] = ground_fn_ ? ground_fn_(mid[0], mid[2]) : -1e9f;
        j.ground[1] = j.ground[2] = j.ground[3] = 0.0f;
        for (size_t f = 0; f < size_t(BG_FACES); ++f) {
            LmFace& fo = faces[size_t(n) * BG_FACES + f];
            std::memset(&fo, 0, sizeof fo);
            if (f >= d.faces.size()) continue;
            const Face& fa = d.faces[f];
            fo.rect[0] = fa.o[0];
            fo.rect[1] = fa.o[1];
            fo.rect[2] = float(fa.n[0]);
            fo.rect[3] = float(fa.n[1]);
            // THE QUAD'S OWN FRAME, from the mesh: v0 is the corner the uv
            // runs from, v0 -> v1 the u axis and v0 -> v3 the v axis, both
            // in metres (piece_table.h). The normal is the face's, flat.
            const PieceDef::Vertex* v = &d.verts[f * 4];
            float du[3], dv[3];
            for (int k = 0; k < 3; ++k) {
                du[k] = v[1].pos[k] - v[0].pos[k];
                dv[k] = v[3].pos[k] - v[0].pos[k];
            }
            piece_point(q->pos, q->rot, v[0].pos, fo.o);
            piece_dir(q->rot, du, fo.du);
            piece_dir(q->rot, dv, fo.dv);
            piece_dir(q->rot, v[0].nrm, fo.n);
        }
        // A PIECE'S OWN FIELDS IN THE BOX LIST -- its bounce slot, its
        // face map -- change the first time it is traced, so the GPU's
        // copy of the tree's boxes has to be written again. It is one
        // flip per piece over a settle and nothing at all after.
        if (!sl->second.seen) { sl->second.seen = true; bvh_dirty_ = true; }
        texels += UINT((std::max)(0, d.lm_texels));
        texel_first += UINT((std::max)(0, d.lm_texels));
        ++n;
        ++traced_;
        // THE BOUNCE IS AN ITERATION, so the piece goes back on the queue
        // until it has been round kBouncePasses times. Pass 0 is the sky a
        // face sees directly -- which a floor under a ceiling gets none of,
        // the whole reason this phase exists -- and each pass after it adds
        // one bounce off whatever the rays hit. The series is geometric in
        // the wood's albedo, so four is inside a per cent of the limit, and
        // every pass is amortised at kJobsPerFrame like the first.
        if (sl->second.pass + 1 < kBouncePasses) {
            ++sl->second.pass;
            queued_.emplace(id, char(1));
            next_.push_back(id);
        }
    }
    last_texels_ = texel_first;
    return n;
}

void BuildLightmap::record(ID3D12GraphicsCommandList* cmd, const Structures& s) {
    if (!ready_) return;
    if (requeue_all_) {
        requeue_all_ = false;
        traced_ = 0;
        // RESTART, not mark: a requeue-all is "start over", so the bounce's
        // iteration starts over with it.
        for (const Placed& q : s.pieces()) restart(q.id);
    }
    // THE TREE, FIRST: its own generation is what says the geometry moved,
    // and the batch below only reads the queue.
    if (s.gi_bvh().generation() != bvh_gen_) bvh_dirty_ = true;
    const UINT jobs = (trace_ && (!queue_.empty() || !next_.empty())) ? build_batch(s) : 0;
    if (!fill_due_ && jobs == 0) return;
    // WRITTEN TO THE RING THE DISPATCH WILL BIND, and only when something
    // in it moved. Two consecutive writes land in different copies, which
    // is what an upload heap the GPU reads while a frame runs needs.
    if (jobs > 0 && bvh_dirty_) upload_bvh(s);

    LmConstants c = {};
    c.w = kW;
    c.h = kH;
    c.fill = fill_;
    c.jobs = float(jobs);
    // The lights ride in their own buffer, refreshed with the batch.
    if (last_lights_ && lights_cpu_[ring_])
        std::memcpy(lights_cpu_[ring_], lights_seen_.data(),
                    size_t(last_lights_) * 8 * sizeof(float));
    c.lights = float(last_lights_);
    c.light_gain = light_bounce_;
    c.nodes = UINT(last_nodes_);
    std::memcpy(cb_cpu_, &c, sizeof c);
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex_.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    cmd->ResourceBarrier(1, &b);
    D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(uav_slot_) * inc_;
    if (fill_due_) {
        fill_due_ = false;
        cmd->SetComputeRootSignature(root_.Get());
        cmd->SetPipelineState(clear_pso_.Get());
        cmd->SetComputeRootConstantBufferView(0, cb_->GetGPUVirtualAddress());
        cmd->SetComputeRootDescriptorTable(1, h);
        cmd->Dispatch(kW / 16, kH / 16, 1);
        // The trace writes texels the fill has just written, so it waits.
        D3D12_RESOURCE_BARRIER uav = {};
        uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav.UAV.pResource = tex_.Get();
        cmd->ResourceBarrier(1, &uav);
    }
    if (jobs > 0) {
        cmd->SetComputeRootSignature(trace_root_.Get());
        cmd->SetPipelineState(trace_pso_.Get());
        cmd->SetComputeRootConstantBufferView(0, cb_->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(1, jobs_[ring_]->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(2, faces_[ring_]->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(3, boxes_[bvh_ring_]->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(4, lights_[ring_]->GetGPUVirtualAddress());
        cmd->SetComputeRootShaderResourceView(5, nodes_[bvh_ring_]->GetGPUVirtualAddress());
        cmd->SetComputeRootDescriptorTable(6, h);
        // A GROUP PER TEXEL. One per PIECE left the card idle: sixty-four
        // lanes grinding a million ray-box tests end to end, 28 ms for a
        // batch of one, and eighteen pieces at once cost 1.4x what one did.
        cmd->Dispatch(last_texels_, 1, 1);
        // The filter reads what the trace wrote, over the whole tile.
        D3D12_RESOURCE_BARRIER uav2 = {};
        uav2.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav2.UAV.pResource = tex_.Get();
        cmd->ResourceBarrier(1, &uav2);
        cmd->SetPipelineState(filter_pso_.Get());
        cmd->Dispatch(jobs, 1, 1);
        ring_ ^= 1;
    }
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}

}  // namespace build
}  // namespace engine
