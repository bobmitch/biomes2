// ---------------------------------------------------------------------------
// What a rock KIND looks like and what it gives -- the half of a layer 9 row
// that worldgen never reads.
//
// archetypes.json's `rocks.kinds` carries placement (the hash reads it) and,
// per row, `look` and `harvest` (only this does). The forage layer's own
// precedent exactly: the placement fields live in worldgen::ForageSpecies and
// the engine parses the same file again for the item, the yield and the
// colours. Keeping them out of worldgen keeps the hash's inputs to the things
// that place a rock.
//
// `form` is the exception and lives in worldgen::RockKind, as
// TreeSpecies::form does: a name the engine maps to a MESH FAMILY, never a
// placement rule. Nothing here tests for "copper".
//
// The harvest block is what a PICK reads (engine/rocks/mining.h): the item a
// node breaks into, how much a chunk of it gives, the pick tier that bites,
// the capability (items.json `capabilities`) the miner must hold, and how
// hard and how many chunks a node of the kind's MEAN size is -- a bigger
// one scales both by its area.
// ---------------------------------------------------------------------------
#ifndef ENGINE_ROCK_LOOK_H
#define ENGINE_ROCK_LOOK_H

#include "worldgen/assign/archetypes.h"

#include <string>
#include <vector>

namespace engine {

struct RockKindLook {
    bool        boulder = false;        // which mesh family (from the row's `form`)
    int         family = 1;             // RockFamily (rock_mesh.h): boulder 0, outcrop 1, standing 2, column 3
    float       tint[3] = {1.0f, 1.0f, 1.0f};
    // harvest (a kind with no `item` is not an ore and a pick ignores it)
    std::string item, tool, needs;
    int         yield_min = 1, yield_max = 1, tool_tier = 1;
    float       health = 160.0f;      // a node of mean_size
    int         chunks = 4;           // ... breaks into this many
    float       mean_size = 1.0f;     // the middle of the row's size range
};

// One entry per row of `rt.kinds`, in the same order. A row with no look
// block is untinted; a row with no harvest block gives nothing.
bool load_rock_looks(const char* path, const worldgen::RockTable& rt,
                     std::vector<RockKindLook>& out, std::string& error);

}  // namespace engine

#endif  // ENGINE_ROCK_LOOK_H
