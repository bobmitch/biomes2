// ---------------------------------------------------------------------------
// The ground a SERVER collides with (docs/adr-036-multiplayer.md, phase 0),
// built on the CPU. The game's collision is read back from the meshes the GPU
// makes round the CAMERA, so a host has none under a friend who is elsewhere.
//
// One tile is 16 m square (a LOD 0 chunk's footprint) and the WHOLE column
// under it. It asks the field the questions the mesher's kernel asks, at the
// same 0.5 m lattice points: a tile whose every column has one floor and no
// ceiling is a height grid, anything else (an overhang, a cave, a dig that
// undercuts) is a surface-nets mesh that welds to its neighbours.
//
// Pure: no GPU, no engine state. The edits arrive as a copy of the bricks.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_GROUND_TILE_H
#define ENGINE_SERVER_GROUND_TILE_H

#include "engine/svdag/brick_store.h"

#include <memory>
#include <utility>
#include <vector>

namespace worldgen {
struct SeedWorld;
struct WorldParams;
struct ArchetypeTable;
}

namespace engine {
namespace server {

const float kGroundTile = 16.0f;
const int   kGroundGrid = 34;   // 33 corners and one more: Jolt wants whole blocks of two

struct GroundInput {
    int tx = 0, tz = 0;         // the tile: [tx, tx + 1) x kGroundTile
    std::vector<std::pair<BrickKey, std::shared_ptr<Brick> > > bricks;
    // How it is worked out; the ground is the same either way. `by_column` asks
    // for a column's height and biomes once, and takes the height itself where
    // nothing 3D can touch the column. Off, every sample is a terrain_density.
    bool by_column = true;
};

struct GroundTile {
    bool mesh = false;
    std::vector<float> heights;          // kGroundGrid^2, x fastest (not for a mesh)
    std::vector<float> verts;            // xyz (a mesh), world space
    std::vector<unsigned> tris;          // counter-clockwise from the air: Jolt's front
    float lo = 0.0f, hi = 0.0f;          // the surface's own range
    long long samples = 0;               // 3D samples taken
    int plain = 0;                       // columns that needed none
    double ms = 0.0;
};

void build_ground(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp,
                  const worldgen::ArchetypeTable& t, const GroundInput& in, GroundTile& out);

}  // namespace server
}  // namespace engine

#endif
