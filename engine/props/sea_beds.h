// ---------------------------------------------------------------------------
// BEDS ON THE SEA FLOOR: what a diver can pick (archetypes.json `sea_forage`;
// the sponge is the first). Layer 10's shape -- a grid of candidate cells, each
// holding at most one patch, every plant a pure function of its cell -- but the
// ENGINE'S and not worldgen's, so it is outside the golden hash: a species can
// be added or retuned without making anyone's world another world. What is
// placed goes into the forage layer (forage.h), which streams, draws, picks,
// regrows and saves it, and tells other players, as it does a strawberry.
//
// Where it grows is the DEPTH of the sea floor and nothing else: a cell of
// open sea has no biome to ask.
//
// The undergrowth asks it too (a kind with `beds_m`): the tall weed stands
// round the beds, which is how one is found.
//
// No GPU and no Windows: the server places the same beds.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SEA_BEDS_H
#define ENGINE_SEA_BEDS_H

#include "worldgen/world.h"

#include <string>
#include <vector>

namespace engine {

struct SeaSpecies {
    std::string name;
    float cell = 44.0f;                 // one bed at most to each, metres
    float chance = 0.4f;                // that one on the right floor holds a bed
    int   plants_min = 2, plants_max = 4;
    float patch_radius = 4.0f, spacing = 0.9f;
    float depth[2] = {18.0f, 28.0f};    // metres of water over its foot, [least, most]
    float max_slope = 0.5f;
};

// A sea species' place in a plant's id (the top four bits): counted down from
// the top, where layer 10's are counted up from 0, so neither moves the other's.
inline int sea_id_species(int sea) { return 15 - sea; }

// The `sea_forage` block's species, in its order; none without the block.
// Throws std::runtime_error.
void load_sea_species(const char* archetypes_path, std::vector<SeaSpecies>& out);

// Whether cell (i, j) holds a bed of species `sea`, and its middle. Cheap: a
// few rolls, and the floor's depth and slope only where they pass.
bool sea_bed_at(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
                const SeaSpecies& sp, int sea, int i, int j, float& x, float& z);

// Its plants, appended to `out` with `species` as their index in the forage layer.
void sea_bed_plants(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
                    const SeaSpecies& sp, int sea, int species, int i, int j, std::vector<worldgen::ForageInstance>& out);

// The real sea floor under (x, z), where layer 6 has moved it off the
// heightfield's `h`. False under a roof, or with no floor near.
bool sea_floor(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
               float x, float z, float h, float& y);

}  // namespace engine

#endif
