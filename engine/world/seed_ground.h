// ---------------------------------------------------------------------------
// One seed's generated world, on the CPU: what the ground IS before anybody
// touched it. The generator's records (worldgen::SeedWorld), its parameters
// and tables, and the two questions everything asks of them, height() and
// density(). Static for a seed and read-only once built, so any thread may
// ask -- column_band alone keeps a cache, and is the main thread's.
//
// No graphics, on purpose (ADR-036): a server links this. The GPU's copy of
// the same records is WorldGpu (engine/field/world_gpu.h).
// ---------------------------------------------------------------------------
#ifndef ENGINE_SEED_GROUND_H
#define ENGINE_SEED_GROUND_H

#include "worldgen/world.h"
#include "engine/field/shore.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace engine {

class SeedGround {
public:
    // DIAGNOSTIC ONLY: zero every biome's overhang_strength after the seed is
    // built, on both the GPU table and the CPU copy, so a shot can be A/B'd
    // with layer 6's overhang term removed and nothing else moved. Applied
    // after build_world so rivers, cells and shafts are the real ones.
    static bool diag_no_overhang;
    // The world seed the game builds (`--seed <n>`, 0 by default). The
    // world viewer launches the engine with it to stand on a seed it shows.
    static uint64_t world_seed;

    // Builds the seed: archetypes.json, then every layer of the generator.
    // False if the table will not load.
    bool build(uint64_t seed, std::string& error);

    const worldgen::SeedWorld&     world() const { return world_; }
    const worldgen::WorldParams&   params() const { return params_; }
    const worldgen::ArchetypeTable& table() const { return table_; }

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

    // archetypes.json seabed.beach: the lowest and highest top of a beach.
    const float* beach() const { return beach_; }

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
    uint32_t                 field_id_ = 0;
};

}  // namespace engine

#endif  // ENGINE_SEED_GROUND_H
