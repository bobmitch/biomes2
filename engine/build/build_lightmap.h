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
// PHASE 0 IS THE PLUMBING AND NOTHING ELSE. Nothing traces anything: the
// atlas is filled with a CONSTANT, and at 1.0 the picture is unchanged
// because the sample multiplies the GI's sky-and-bounce term, which phase 1
// will replace outright. That is deliberate. Phase 1 is the decision point --
// does a surface cache LOOK right -- and the way to ruin that measurement is
// to let phase 0 drift into tracing something while the atlas is here.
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

#include "engine/build/piece_table.h"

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
    static const UINT kW = 2048, kH = 2048;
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

    // The flat value phase 0 fills with. 1.0 is the identity: the picture is
    // then bit-for-bit what it is with the cache off, which is what
    // --build-test asserts. Any other value is the MUTANT, and the same test
    // uses it to prove the sample is really in the shading path.
    void set_fill(float v);
    float fill() const { return fill_; }

    // The fill, when it is due. Costs nothing on a frame that does not need
    // it, which is every frame but the first and the ones after set_fill.
    void record(ID3D12GraphicsCommandList* cmd);

    // --- what --build-test and the shot report read ---------------------
    size_t allocated() const { return slot_.size(); }
    size_t overflow() const { return overflow_; }
    size_t bands() const { return bands_; }
    UINT rows_used() const { return next_y_; }
    // How many pieces of this type the atlas could still hold if every
    // remaining row went to it: the capacity statement, per type.
    size_t capacity_for(int type) const;
    size_t bytes() const { return size_t(kW) * size_t(kH) * 8; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Type {
        UINT tile_w = 0, tile_h = 0;
        UINT per_band = 0;
        std::vector<uint32_t> free;      // packed origins, ready to re-use
    };
    struct Slot { float origin; uint32_t stamp; uint16_t type; };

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
    bool dirty_ = true;

    ComPtr<ID3D12Resource> tex_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> clear_pso_;
    ComPtr<ID3D12Resource> cb_;
    void* cb_cpu_ = nullptr;
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT uav_slot_ = 0, inc_ = 0;

    // A fresh tile of this type, or ~0u when the atlas is full.
    uint32_t take(int type);
};

}  // namespace build
}  // namespace engine

#endif
