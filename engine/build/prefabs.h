// ---------------------------------------------------------------------------
// PREFABS (docs/adr-022-guide-and-hermit.md decision 7): a building the
// WORLD puts up, as a list of ordinary pieces from pieces.json in a frame of
// its own -- x across, z forward, y up from its DECK -- and named marks (where
// someone stands, where a light goes). game/data/prefabs.json.
//
// What it is FOR is progression.lua's (build.prefab); this is only the
// layout. The pieces it places are the world's (Placed::world): no damage,
// no hammer, no refund. A piece with `ground` stands on the ground under its
// own (x, z) instead of on the deck -- a campfire out front.
//
// Refused: a piece id pieces.json has not got, a prefab with no pieces, a
// mark that is not [x, y, z].
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_PREFABS_H
#define ENGINE_BUILD_PREFABS_H

#include <map>
#include <string>
#include <vector>

namespace engine {
namespace build {

class PieceTable;

struct PrefabPiece {
    std::string piece;
    int type = -1;              // into the PieceTable
    float at[3] = {0, 0, 0};    // in the prefab's frame, y from the deck
    float yaw_deg = 0.0f;
    bool ground = false;        // on the ground under it, not on the deck
};

struct Prefab {
    std::string id;
    std::vector<PrefabPiece> pieces;
    std::map<std::string, std::vector<float> > marks;   // name -> {x, y, z}
};

class PrefabTable {
public:
    void clear() { rows_.clear(); }
    bool load(const char* path, const PieceTable& pieces, std::string& error);
    const Prefab* find(const std::string& id) const;
    size_t size() const { return rows_.size(); }

private:
    std::vector<Prefab> rows_;
};

}  // namespace build
}  // namespace engine

#endif
