// ---------------------------------------------------------------------------
// M1: one seed's world, on the GPU.
//
// The field function itself is shared source (ADR-001) and compiles as HLSL
// unmodified. What does NOT cross is everything around it: which cells are
// near a point, which river segments, which entrance shafts. Those are
// spatial-index questions, the ADR puts them on the caller's side of the
// line, and this is the caller's side for the GPU -- the same job
// worldgen/world.cpp does for the CPU, against the same buffers.
//
// Everything here is static for a seed. It is built once by build_world() and
// uploaded once; nothing in the frame loop touches it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_WORLD_GPU_H
#define ENGINE_WORLD_GPU_H

#include "worldgen/world.h"
#include "engine/field/shore.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cmath>
#include <string>
#include <unordered_map>

namespace engine {

using Microsoft::WRL::ComPtr;

// Mirrors the cbuffer in the kernel. Scalars only: the buffers carry
// everything variable-length.
struct WorldConstants {
    float radius;
    float continent_freq;
    int   continent_octaves;
    float centre_floor;

    float edge_drop;
    float sea_level;
    float land_offset;
    float danger_w;

    float danger_freq;
    int   danger_octaves;
    float warp_amp;
    float warp_freq;

    float continent_scale;
    float biome_freq;
    float blend_width;
    float overhang_freq;

    float overhang_scale;
    float cave_freq;
    float cave_carve;
    float entrance_falloff;

    unsigned s_cont, s_dang, s_wx, s_wz;
    unsigned s_height, s_overhang, s_cave, s_entrance;

    // Spatial indices. The grids are uniform, so an origin and a cell size is
    // the whole index.
    int   cell_buckets;      // B, so B*B buckets
    float cell_bucket_size;
    int   river_grid;        // N, so N*N bins
    float river_bin_size;

    int   entrance_grid;
    float entrance_bin_size;
    int   cell_count;
    int   biome_count;

    // Layer 4's shared micro-relief (each biome's amplitude is in g_arch).
    float    detail_period;
    int      detail_octaves;
    float    detail_gain;
    unsigned s_detail;
    float    detail_fine_period;
    int      detail_fine_octaves;
    unsigned s_detail_fine;
    float    rough_period;   // the roughness mask's period, 0 off (was detail_spare)

    // Layer 0 prototype: SeedWorld::l0 (the seed's draws; land_offset above
    // is l0's, so the knee reaches the GPU too). Defaults evaluate nothing new.
    float    fine_freq;
    int      fine_octaves;
    float    fine_weight;
    float    fine_regime;

    float    regime_freq;
    int      regime_octaves;
    float    regime_mean;
    float    regime_amp;

    int      regime_on;
    float    shelf_depth;
    float    shelf_width;
    float    shelf_regime;

    unsigned s_fine;
    unsigned s_regime;
    float    cave_wall_amp;    // placed caves' wall noise (layer 7), metres
    float    cave_wall_freq;

    // ADR-015. The Olympus centre (decision 2) and this seed's solved ring
    // (decision 3). r_wall_m 0 is no wall and costs one compare a sample.
    float    centre_radius;
    float    dome_amp;
    float    r_wall_m;
    float    wall_half_width;

    float    wall_taper;
    float    wall_crest;   // the seed's solved crest, metres above sea level
    float    wall_wander;  // v27: plan wander amplitude, 0 = a true circle
    int      danger_invert;

    float    r_land;
    float    wall_wander_period;
    float    wall_crest_noise;
    float    wall_crest_period;

    // v29: the ring's 3D face, read by wall_face_carve in the density alone.
    uint32_t s_wall;
    float    wall_face_relief;
    float    wall_face_period;
    float    wall_face_stretch;

    float    wall_face_keep;
    int      wall_face_octaves;
    float    wall_strata_m;
    float    wall_strata_period;

    float    wall_strata_tilt;
    float    wall_talus_rise;
    float    wall_talus_run;
    float    wall_talus_curve;
    float    wall_talus_vary;
    // ADR-021 phase 2: the land's own edge and the regime's radial bias
    // (Layer0Params' fields of the same names).
    float    land_edge;
    float    inv_ring_r2;
    float    regime_bias_centre;

    float    regime_bias_outer;
    float    regime_bias_inner_t;
    float    regime_bias_outer_t;
    float    regime_bias_rim_t;

    // ADR-021 decision 4 (revised), v40: the seed's massifs. MountainParams'
    // scalars, then each massif as two rows (real_field.hlsl w_mt_a / w_mt_b).
    int      mt_count;
    int      mt_boss;
    float    mt_scale;
    float    mt_warp;

    float    mt_spur_k;
    float    mt_spur_depth;
    float    mt_crag;
    float    mt_crag_period;

    float    mt_land_margin;
    uint32_t mt_seed;
    float    strata_period;   // ADR-021 6e (were mt_pad0 / mt_pad1)
    float    strata_tilt;

    float    detail_land;     // the micro-relief's coast fade (field.h kDetailLand), 0 = the profiles' 0.12
    // v51: Layer0Params' fine_bias_centre, sea_bias and sea_bias_t0 (were
    // dl_pad0..2), the centre's islands and the seas widening outward.
    float    l0_fine_centre, l0_sea_bias, l0_sea_t0;

    float    mt_a[32][4];   // cx, cz, h, rb
    float    mt_b[32][4];   // ax, az, e, asym
};

class WorldGpu {
public:
    // DIAGNOSTIC ONLY: zero every biome's overhang_strength after the seed is
    // built, on both the GPU table and the CPU copy, so a shot can be A/B'd
    // with layer 6's overhang term removed and nothing else moved. Applied
    // after build_world so rivers, cells and shafts are the real ones.
    static bool diag_no_overhang;
    // The world seed the renderer builds (`--seed <n>`, 0 by default). The
    // world viewer launches the engine with it to stand on a seed it shows.
    static uint64_t world_seed;

    // Builds the seed on the CPU and uploads it. The CPU copy is kept: the
    // tolerance check compares against it, and physics has no other source.
    bool build(ID3D12Device* device, ID3D12GraphicsCommandList* cmd,
               uint64_t seed, std::string& error);
    // Upload buffers must outlive the command list's execution.
    void release_staging();

    const worldgen::SeedWorld&     world() const { return world_; }
    const worldgen::WorldParams&   params() const { return params_; }
    const worldgen::ArchetypeTable& table() const { return table_; }
    const WorldConstants&          constants() const { return constants_; }

    // What a save file is anchored to. Invariant 5 stores edits as ABSOLUTE
    // density, so a save only means anything against the base terrain it was
    // cut from -- which is the generator version AND the seed, because a
    // different seed is as different a world as a different generator. B7
    // wrote a literal zero here because the trivial field had no version to
    // name.
    uint32_t field_id() const { return field_id_; }
    // The field id a world of `seed` has under THIS generator version,
    // without building it: what a save is checked against, so the main menu
    // can tell an outdated world from a current one by its world.txt alone.
    static uint32_t field_id_for(uint64_t seed);

    // The same field the kernel evaluates, on this side of the line. Every
    // CPU-side check in the engine goes through these two so there is one
    // place that knows how the generator is called.
    // The beach's share of sand on ground h metres up at (x, z) (shore.h).
    float beach_sand(float x, float z, float h) const {
        return worldgen::shore_sand(x, z, h - params_.sea_level, beach_[0], beach_[1], world_.s_wx);
    }
    float height(float x, float z, float voxel = 0.0f) const {
        const float r = std::sqrt(x * x + z * z) / params_.radius;
        return worldgen::terrain_height(world_, params_, table_, x, z, r, voxel);
    }
    float density(float x, float y, float z, float voxel = 0.0f) const {
        return worldgen::terrain_density(world_, params_, table_, x, y, z, voxel);
    }

    // The band of heights any surface can occupy, for chunk residency. The
    // trivial field answered this with two literals; the real one has to be
    // derived from the continent scale and the biome amplitudes, and M1 is
    // where that requirement stops being hypothetical.
    void band(float& lo, float& hi) const;

    // The band for ONE COLUMN, which is the version that matters. A global
    // band over the real world spans about 700 m, so residency considers 44
    // chunks per column at LOD 0 and the slot pool fills with empty air
    // before it ever reaches the ground -- measured at M1 as 768 chunks
    // resident and zero triangles. Evaluating layer 0 over the column costs
    // one fBm and bounds the surface to within the biome amplitudes.
    //
    // `core_lo`/`core_hi`, when asked for, are the band WITHOUT the overhang
    // and cave padding: where the 2.5D ground itself can be. Streaming uses it
    // to mesh the visible surface before the margins, which are mostly air
    // and solid rock -- 84% of what a flight meshed came out empty.
    //
    // Cached per column. The world is static, the answer never changes, and
    // computing it is 25 full height evaluations per column for ~392 columns
    // every frame: about 2 ms of CPU, recomputing the same numbers.
    void column_band(float x0, float z0, float x1, float z1,
                     float& lo, float& hi,
                     float* core_lo = nullptr, float* core_hi = nullptr) const;

    // A height over which nothing the GENERATOR makes in the box is rock:
    // column_band's top, but padded by the overhang reach of the biomes
    // actually blended there rather than the world's largest. Not cached;
    // what a dig asks so it need not write the sky (BrickStore::edit_sphere).
    float air_above(float x0, float z0, float x1, float z1) const;

    ID3D12Resource* cells() const { return cells_.Get(); }
    ID3D12Resource* cell_offsets() const { return cell_offsets_.Get(); }
    ID3D12Resource* cell_items() const { return cell_items_.Get(); }
    ID3D12Resource* archetypes() const { return archetypes_.Get(); }
    ID3D12Resource* rivers() const { return rivers_.Get(); }
    ID3D12Resource* river_offsets() const { return river_offsets_.Get(); }
    ID3D12Resource* river_items() const { return river_items_.Get(); }
    ID3D12Resource* entrances() const { return entrances_.Get(); }
    ID3D12Resource* entrance_offsets() const { return entrance_offsets_.Get(); }
    ID3D12Resource* entrance_items() const { return entrance_items_.Get(); }
    ID3D12Resource* world_cb() const { return world_cb_.Get(); }

private:
    float beach_[2] = {0.15f, 1.0f};   // archetypes.json seabed.beach
    struct ColumnSpan { float mn, mx, cave; };   // sampled surface min/max; lowest cave (or 3.4e38)
    mutable std::unordered_map<unsigned long long, ColumnSpan> column_cache_;
    // worldgen::caves_enabled at load. Off, the band drops the 64 m it kept
    // under the surface for the shallow caves an entrance reaches.
    bool caves_ = true;

    worldgen::SeedWorld      world_;
    worldgen::WorldParams    params_;
    worldgen::ArchetypeTable table_;
    WorldConstants           constants_;
    uint32_t                 field_id_ = 0;

    ComPtr<ID3D12Resource> cells_, cell_offsets_, cell_items_, archetypes_;
    ComPtr<ID3D12Resource> rivers_, river_offsets_, river_items_;
    ComPtr<ID3D12Resource> entrances_, entrance_offsets_, entrance_items_;
    ComPtr<ID3D12Resource> world_cb_;
    std::vector<ComPtr<ID3D12Resource> > staging_;
};

}  // namespace engine

#endif  // ENGINE_WORLD_GPU_H
