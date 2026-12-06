#ifndef ENGINE_BUILD_BUILD_LIGHTMAP_H
#define ENGINE_BUILD_BUILD_LIGHTMAP_H
// ---------------------------------------------------------------------------
// THE LIGHT ON A BUILDING LIVES ON THE BUILDING (docs/adr-012, PHASE 0).
//
// Three attempts at indoor light put the answer in a VOLUME round the pieces
// -- a 1 m occupancy lattice, then a 1 m scalar field, then 2 m probes with a
// 0.5 m cascade under them -- and all three failed the same way, because a
// wall is 0.12 m and every lattice tried was four to sixteen times coarser
// than the thing it was meant to be occluded by. ADR-012's decision is to
// stop sampling the building on a grid and store its light ON ITS OWN
// SURFACES: a small texel grid per piece face, in the piece's own UV space.
// There is then no interpolation across a wall, nothing centred on the
// camera, and no volumetric lattice to alias.
//
// PHASE 1 FILLS IT. A texel holds THE COSINE-WEIGHTED SHARE OF THE OUTSIDE
// ITS OWN FACE CAN SEE: BG_RAYS rays over a hemisphere about that face's
// normal, against the pieces' own oriented boxes (build_gi.h, the same slab
// test ADR-011 phase 4 left behind). One scalar, and the pixel shader is
// phase 0's line unchanged -- `ambient_light(...) * lm` was already the
// right multiply.
//
// A SCALAR IS ENOUGH HERE AND WAS NOT IN THE VOLUME, which is the whole
// structural win. ADR-010 decision 3 had to give a cell a mean DIRECTION
// because a cell of air faces no way at all, and a mean radiance alone was
// out by 59%; a TEXEL belongs to one face with one normal, so the cosine
// weight is applied where the rays are cast and the answer that comes back
// is already the directional one. No payload, no reconstruction, no lobe
// that takes a ceiling to black.
//
// AND IT IS PURELY GEOMETRIC, which is what makes the schedule simple. The
// sky's colour, the sun and the hour stay in the shader; this scalar moves
// only when the GEOMETRY does. So a texel is traced ONCE and re-traced when
// a piece near it is placed or taken away -- there is no per-frame refresh,
// no accumulation, no temporal blend and so no noise for `--shake` to find.
// "The update schedule is the real unknown" (ADR-012's own first risk)
// comes out as a dirty queue and a budget.
//
// WHAT IS ALLOCATED, AND HOW. A piece TYPE has a tile (piece_table.h: six
// rects, one per quad of its mesh, shelf-packed, with the uv baked into the
// vertex), so every instance of a type has the same internal layout and this
// allocator only ever hands out a tile ORIGIN. Tiles of one type are cut from
// BANDS: a strip the full width of the atlas and exactly that type's tile
// tall, holding floor(kW / tile_w) slots. A band is claimed when a type runs
// out of room and never given back; a removed piece's slot goes on its type's
// free list and the next piece of that type takes it. So there is no
// fragmentation within a type, the waste is bounded by one part-used band per
// type (thirteen of them, a few hundred rows at most), and allocation and
// release are O(1).
//
// NOTHING TRUNCATES IN SILENCE. A piece that finds no room gets no slot and
// draws at the fallback instead of reading a stranger's texels, and
// `overflow()` counts them for the shot report and for --build-test. The
// per-face and per-mesh caps are the loader's and REFUSE rather than clamp
// (piece_table.cpp). A silent cap in this layer has been wrong three times
// out of three -- ADR-010 decision 12.
//
// Presentation only: no hash, no save. The allocation is rebuilt from the
// piece list, so a load needs no migration.
// ---------------------------------------------------------------------------

#include <functional>
#include "engine/build/build_bvh.h"
#include "engine/build/piece_table.h"
#include "engine/render/build_gi.h"   // BG_FACES, kBgReach, kBgEmit

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
namespace build {

class Structures;

class BuildLightmap {
public:
    // 2048 x 2048 holds about 12,000 of the costliest tile in the shipping
    // table (a 2 x 2 roof, 18 x 19 texels at a 25 cm texel) and 17,000 of a
    // 2 x 2 wall -- past the 10,000 pieces the whole design is shaped by.
    //
    // R16G16B16A16_FLOAT, 32 MB, AND THE FOURTH CHANNEL IS WASTE. What
    // phase 1 stores is an irradiance: positive, smooth, three channels,
    // and perfectly happy at R11G11B10's ~0.5% -- which is 16 MB and was
    // the first choice. **A TYPED UAV STORE TO R11G11B10_FLOAT IS NOT
    // GUARANTEED**, and on this machine it silently writes nothing: the
    // atlas stayed at its cleared zero, every piece in the world multiplied
    // its sky and bounce by 0, and a hut rendered as a black cut-out. With
    // no debug layer here that looked exactly like a shading bug, and what
    // found it was the test asserting that the picture MOVES when the fill
    // does -- a quarter of nothing is nothing. The format is now checked at
    // init and REFUSED rather than drawn black, and the required-support
    // list is what it is checked against.
    static const UINT kW = 4096, kH = 4096;
    static const DXGI_FORMAT kFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

    // `srv_slot` and `uav_slot` are the renderer's heap; see its slot map.
    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv_slot, UINT uav_slot,
              const PieceTable* table, std::string& error);
    bool ready() const { return ready_; }

    // The allocation, against the piece map. Cheap when nothing has
    // changed: it watches Structures' own generation, which every writer
    // bumps. Mark and sweep, so a load, a bulk remove and a single
    // placement all go the same way.
    //
    // The generation belongs to ONE Structures, so the source is watched
    // too: the save round trip and --build-test both make a second map,
    // and a generation that happened to match would have left the
    // allocation describing the wrong one in silence.
    void sync(const Structures& s);

    // The tile origin for a piece, PACKED FOR BuildGpu: oy * kW + ox, which
    // is exact in a float to 2^24 and kW * kH is exactly 2^24. Negative
    // means no cache -- the ghost, the markers, and a piece the atlas had no
    // room for. The precedent is the grain in this struct's padding and the
    // particle layer's cut in its kind word: one root SRV, one struct, and
    // nowhere else to put a value.
    float origin_of(uint32_t id) const;

    // What an UNTRACED texel holds, and what `--build-lightmap <k>` sets.
    // 1.0 is the identity -- a piece the trace has not reached yet is lit
    // as open ground, which is exactly what the engine did before this
    // layer existed, so the cache degrades to today's look rather than to
    // black. Any other value is the MUTANT --build-test 25f uses to prove
    // the sample is really in the shading path.
    void set_fill(float v);
    float fill() const { return fill_; }
    // What a lamp is worth in the room it stands in (ADR-012 phase 3); 0 is
    // --no-build-emit, which leaves the panel glowing and tells the room
    // nothing. Baked into the texel, so a change re-traces what is standing.
    void set_emit(float v);
    // THE DIAL on what a static light's bounce is worth here, and the
    // A/B: 0 leaves the lights lit and shadowing and tells the cache
    // nothing, which is what a DECORATIVE light does by its own flag.
    void set_light_bounce(float v);
    float light_bounce() const { return light_bounce_; }
    size_t bounce_lights() const { return size_t(last_lights_); }
    // The static lights whose bounce this cache carries, every frame,
    // from whoever owns the light list.
    void set_lights(const float* pos_range_intensity, UINT n);
    float emit() const { return emit_; }
    // HOW MANY TIMES A PIECE IS TRACED after it is dirtied (ADR-012 phase
    // 5). One pass is the sky a face can see directly, which is what a
    // floor under a ceiling gets none of; each pass after it adds a bounce
    // off what the rays hit. The series is geometric in the wood's own
    // albedo, so four passes are inside a per cent of the limit.
    static constexpr int kBouncePasses = 4;
    // The most pieces the bounce buffer holds one scalar for. Past it a
    // piece bounces nothing and is COUNTED, never clamped in silence.
    static constexpr uint32_t kMaxMeans = 1u << 15;
    // The most texels one tile may hold. The trace DENOISES a tile in
    // groupshared, so the whole of it has to fit there; a piece past this
    // is REFUSED by init rather than quietly keeping its raw shares, which
    // is the rule this layer has broken three times out of three when it
    // let a cap clamp instead. The biggest in the table is 1,122.
    static constexpr int kTileTexels = 1536;

    // PHASE 1 OFF: every texel keeps `fill`, so the atlas is still read and
    // still sampled and holds the open-ground answer. The A/B for what the
    // TRACE is worth, against `--no-build-lightmap`'s A/B for what the
    // whole layer is worth.
    void set_trace(bool on);
    bool tracing() const { return trace_; }

    // Everything whose texels this box could have changed is traced again:
    // a piece placed or taken away, or a load. Called from
    // `build_world_changed`, beside the navmesh's and the near field's own.
    void invalidate_box(const Structures& s, const float lo[3], const float hi[3]);

    // The fill when it is due, then this frame's share of the dirty queue.
    void record(ID3D12GraphicsCommandList* cmd, const Structures& s);

    // --- what --build-test and the shot report read ---------------------
    size_t allocated() const { return slot_.size(); }
    size_t overflow() const { return overflow_; }
    size_t bands() const { return bands_; }
    UINT rows_used() const { return next_y_; }
    // How many pieces of this type the atlas could still hold if every
    // remaining row went to it: the capacity statement, per type.
    size_t capacity_for(int type) const;
    size_t bytes() const { return size_t(kW) * size_t(kH) * 8; }
    // How many pieces are waiting to be traced, and how many have been
    // since the last load: the shot report's progress line, and what
    // --build-test waits on.
    size_t dirty() const { return queue_.size() + next_.size(); }
    size_t traced() const { return traced_; }
    // THE BOXES THE TRACE CAN SEE, which since the BVH is every one in the
    // world rather than the 512 nearest the piece: `last_boxes` is the
    // tree's own count and `box_capped` how many it had no room for. A
    // silent cap in this layer has been wrong three times out of three,
    // and a wall dropped from a trace is a room that will not go dark.
    size_t last_boxes() const { return last_boxes_; }
    size_t box_capped() const { return box_capped_; }
    // The tree's nodes, and how many frames have had to rebuild its GPU
    // copy: the shot report's line, and what --build-stress measures.
    size_t last_nodes() const { return last_nodes_; }
    size_t uploads() const { return uploads_; }

    // THE WORLD HEIGHT UNDER A POINT. The trace tests boxes and terrain is
    // not one, so without this a ray pointing DOWN escapes and counts as
    // open sky -- which is harmless under a deck (the deck blocks it) and
    // ruinous without one. The renderer hands it the field so this layer
    // keeps knowing nothing about worldgen, the way the foliage bake takes
    // its bare-ground mask.
    void set_ground_fn(std::function<float(float, float)> f) { ground_fn_ = f; }

    // HOW MANY PIECES A FRAME. The queue is only ever long after a load or
    // a big paste, and a trace is a one-off per piece, so this is about how
    // long a fresh build takes to settle rather than about a steady cost: at
    // 64 a 10,000-piece base is traced in 157 frames, under three seconds,
    // and a wall the player has just put up is traced on the next frame.
    static const UINT kJobsPerFrame = 64;
    // AND THE REAL BUDGET IS TEXELS, not pieces. What a batch costs is the
    // texels it traces -- a 1 m panel is a few dozen and a 2 x 2 roof is a
    // thousand -- so a piece count makes the frame cost depend on the
    // DENSITY, and halving the texel quadrupled a batch from 1.5 ms to
    // 5.6. Counted in texels, a frame costs what it costs whatever
    // `kLightmapTexel` is, and the density becomes a memory decision
    // alone. One job always goes through, so a single huge piece still
    // makes progress rather than deadlocking the queue.
    static const UINT kTexelsPerFrame = 20000;
    // THE STATIC LIGHTS WHOSE BOUNCE THE CACHE CARRIES. A room has a
    // handful; the cap is what one batch's filter will walk per texel,
    // and a light past it simply keeps the fill's own bounce.
    static const UINT kMaxLights = 32;
    // WHAT THE GATHER USED TO CAP A TRACE AT, and what the BVH retired.
    // Kept because --build-test and the shot report still name it, and
    // because the BVH's own A/B (BIOMES_LM_NOBVH=1) walks the whole box
    // list the way the gather's slice was walked.
    static const size_t kMaxBoxes = 512;
    // THE TREE'S OWN NODES, and the bound is 2n - 1 AND NOT 2n / kBvhLeaf.
    // A leaf holds at MOST kBvhLeaf boxes and at least one, so a tree of
    // one-box leaves has 2n - 1 nodes -- in practice the SAH gives about
    // 3.3 boxes a leaf and 0.6 nodes a box (measured at 4,000 and 10,240),
    // but a buffer sized on the average would be a silent truncation at
    // the worst case, and a truncated tree is a wall a ray goes through.
    // It never grows: growing an upload heap the GPU may still be reading
    // is the trap this layer already paid for once.
    static const size_t kMaxNodes = 2 * BuildBvh::kMaxBoxes;

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Type {
        UINT tile_w = 0, tile_h = 0;
        UINT per_band = 0;
        std::vector<uint32_t> free;      // packed origins, ready to re-use
        // WHICH MESH FACE EACH FACE OF THE GI BOX IS (ADR-012 phase 5),
        // indexed axis * 2 + (positive ? 1 : 0) in the box's own frame.
        // A ray that enters a piece knows which SLAB it came through, and
        // a bounce has to read THAT face's own mean: a wall's outside is
        // in daylight and its inside is not, and one number for the two
        // is the very failure this ADR exists to end. Matched NUMERICALLY
        // at init, normal against normal, so nothing here assumes the
        // order add_box emits quads in -- a roof's mesh does not use it.
        int box_face[6] = {-1, -1, -1, -1, -1, -1};
        uint32_t packed = 0;   // the six of them, three bits each
        // ...and one such map PER GI PART where the type has parts
        // (PieceDef::gi_parts): each part is turned its own way, so its
        // slabs face their own directions. Empty for a type of one box.
        std::vector<uint32_t> packed_parts;
        uint32_t packed_for(uint32_t part) const {
            return part < packed_parts.size() ? packed_parts[part] : packed;
        }
    };
    // `mean` is this piece's slot in the BOUNCE buffer (below) and `pass`
    // how many times it has been traced since it was last dirtied: the
    // bounce is an iteration, so a piece goes round kBouncePasses times
    // before it is left alone.
    // `seen` is whether this piece has EVER been traced. The bounce slot
    // is dense and RE-USED, so a fresh piece can inherit the one a removed
    // piece had -- and until its own first filter pass that entry still
    // holds the other piece's means, radiance and all. A piece that has
    // not been traced bounces NOTHING, which is the open-ground answer and
    // the side that cannot invent light. `restart` does not clear it: a
    // re-traced piece's old means are its own and approximately right.
    struct Slot { float origin; uint32_t stamp; uint16_t type; uint32_t mean; uint8_t pass;
                  bool seen; };

    bool ready_ = false;
    const PieceTable* table_ = nullptr;
    std::vector<Type> types_;
    std::unordered_map<uint32_t, Slot> slot_;
    uint32_t stamp_ = 0;
    uint64_t gen_ = ~0ull;
    const Structures* src_ = nullptr;
    UINT next_y_ = 0;
    size_t bands_ = 0, overflow_ = 0;
    float fill_ = 1.0f;
    float emit_ = kBgEmit;
    bool fill_due_ = true;       // the whole atlas wants the flat fill again
    bool trace_ = true;
    // The pieces waiting to be traced, and the set of them, so a piece
    // dirtied twice before its turn comes is queued once.
    // TWO QUEUES, AND THE SECOND IS WHAT MAKES THE BOUNCE CONVERGE. The
    // queue is a stack, so a piece re-marked for its next bounce pass used
    // to be popped IMMEDIATELY -- it did all four of its passes in a row,
    // reading neighbours whose means were still zero, and the answer
    // depended on the order pieces happened to be in. A pass goes on
    // `next_` instead and the two swap when the queue empties, so every
    // piece gets pass 0 before any gets pass 1: breadth first, which is
    // what an iteration means. It also makes a LOAD look right sooner --
    // one sweep and every piece has the sky it sees directly.
    std::vector<uint32_t> queue_, next_;
    std::unordered_map<uint32_t, char> queued_;
    size_t traced_ = 0, last_boxes_ = 0, box_capped_ = 0;
    std::function<float(float, float)> ground_fn_;
    bool requeue_all_ = true;

    // THE BOUNCE: one scalar per piece, the mean of its own texels' share,
    // read by every OTHER piece's rays. It lives on the GPU and never comes
    // back -- the trace writes it and the trace reads it, so there is no
    // readback and no frame of latency in the loop.
    std::vector<uint32_t> mean_free_;
    uint32_t mean_next_ = 0;
    bool mean_clear_ = true;
    ComPtr<ID3D12Resource> mean_;
    ComPtr<ID3D12Resource> jobs_[2], faces_[2], boxes_[2], lights_[2], nodes_[2];
    void* jobs_cpu_[2] = {};
    void* faces_cpu_[2] = {};
    void* boxes_cpu_[2] = {};
    void* lights_cpu_[2] = {};
    void* nodes_cpu_[2] = {};
    // THE TREE'S OWN RING. The boxes and the nodes are not rewritten every
    // frame -- only when the tree moves, or when a piece's own fields in
    // them do -- so they keep a ring index of their own, advanced on each
    // write. An upload heap the GPU reads while a frame runs needs one per
    // frame in flight (CLAUDE.md: the mesher's brick staging paid for this
    // one already), and two consecutive writes land in different copies.
    UINT bvh_ring_ = 0;
    bool bvh_dirty_ = true;
    uint64_t bvh_gen_ = ~0ull;
    size_t last_nodes_ = 0, uploads_ = 0;
    // Written on the frames the tree's copy is: the box list the shader
    // traverses, which is the BVH's own boxes plus this layer's per-piece
    // fields (the bounce slot, the face map, the albedo and the emission).
    void upload_bvh(const Structures& s);
    UINT  last_lights_ = 0;
    float light_bounce_ = 1.0f;
    std::vector<float> lights_seen_;
    UINT ring_ = 0;
    ComPtr<ID3D12RootSignature> trace_root_;
    ComPtr<ID3D12PipelineState> trace_pso_;
    ComPtr<ID3D12PipelineState> filter_pso_;
    UINT last_texels_ = 0;   // the texels this frame's batch traces, one group each

    ComPtr<ID3D12Resource> tex_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> clear_pso_;
    ComPtr<ID3D12Resource> cb_;
    void* cb_cpu_ = nullptr;
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT uav_slot_ = 0, inc_ = 0;

    // A fresh tile of this type, or ~0u when the atlas is full.
    uint32_t take(int type);
    // Queue a piece for tracing, once however often it is asked.
    void mark(uint32_t id);
    void restart(uint32_t id);   // mark it AND start its bounce iteration over
    // This frame's batch: fills the three upload buffers from the dirty
    // queue and returns how many jobs it made.
    UINT build_batch(const Structures& s);
};

}  // namespace build
}  // namespace engine

#endif
