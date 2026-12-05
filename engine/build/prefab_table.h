#ifndef ENGINE_BUILD_PREFAB_TABLE_H
#define ENGINE_BUILD_PREFAB_TABLE_H
// ---------------------------------------------------------------------------
// WHOLE BUILDINGS, PLACED LIKE A PIECE -- a debug tool (2026-12-05).
//
// Every number this layer has is measured on a 24-piece hut, a 204-piece hall
// or `--build-stress`'s generated grid, and none of those is something a
// person can stand in front of while they watch a frame time. This puts the
// same subjects in the BUILD MENU: a hall, a hut and a tower, each one entry
// in its own tab, each placed by pointing at the ground and clicking.
//
// A PREFAB IS NUMBERS, NOT A LIST OF PIECES. The obvious table is a piece and
// a pose per row, and an 8 x 12 m two-storey hall is a hundred and fifty of
// them -- authored by hand, wrong the first time, and unchangeable after. So
// a prefab is `w`, `d`, `storeys` and a flag or two, and the pieces come out
// of a generator, which is the bargain decision 1b already made for the mesh
// and decision 11b for the material: a new building is one row and no code.
// A TOWER is not a kind of its own either -- it is a narrow room with ten
// storeys.
//
// IT IS FREE AND IT IS DEBUG. Nothing is taken from the bag and no station is
// wanted: a tool for standing a thousand pieces up in one click has no
// business pretending to be play, and a cost would only mean typing
// `--free-build` first. The tab says so.
//
// Presentation and tooling only: no hash, no save of its own (the pieces it
// places are ordinary pieces and go into structures.bin like any others).
// ---------------------------------------------------------------------------

#include <string>
#include <vector>

namespace engine {
namespace build {

class PieceTable;

// One row of game/data/prefabs.json.
struct PrefabDef {
    std::string id;
    std::string name;
    std::string description;
    // The build menu's tab is the last part of this, as a recipe's is
    // (game/scripts/build.lua), so "building/debug" makes a Debug tab with
    // no script change at all.
    std::string category = "building/debug";
    // THE FOOTPRINT IN METRES, snapped to the 2 m wall module when the
    // pieces are laid out: 8 x 12 is four modules by six.
    float w = 4.0f, d = 4.0f;
    int storeys = 1;          // each one two courses of wall, 4 m foot to foot
    bool floors = true;       // a deck at every storey
    bool roof = true;         // a flat deck closing the top
    // A WAY IN. One module of the ground course left out of the -z side:
    // without it a prefab is a sealed box, and the one thing a person
    // wants from a performance subject is to stand inside it. It also
    // keeps the subject honest -- a sealed room and a room with a doorway
    // are two orders of magnitude apart in the surface cache, and the
    // sealed one is not what anybody builds.
    bool door = true;
    // Which rows of the piece table it is made of. Named rather than
    // assumed, so a prefab of a different material is a row.
    std::string wall = "wood_wall_2x2";
    std::string floor = "wood_floor_2x2";
};

// One piece of a prefab, placed: a type and a world pose.
struct PrefabPiece {
    int type = -1;
    float pos[3] = {0, 0, 0};
    float rot[4] = {0, 0, 0, 1};
};

class PrefabTable {
public:
    // Reads the table. `error` says why on false; a missing FILE is not an
    // error (the prefabs are a debug tool and a checkout without them must
    // still build and play), a malformed one is.
    bool load(const char* path, const PieceTable& pieces, std::string& error);
    bool loaded() const { return loaded_; }
    int size() const { return int(defs_.size()); }
    const PrefabDef& operator[](int i) const { return defs_[size_t(i)]; }
    int find(const std::string& id) const;

    // THE PIECES OF ONE PREFAB, at a world point and a yaw. `out` is
    // cleared first. The origin is the middle of the footprint at ground
    // level, which is where the ghost sits and what the player is pointing
    // at. Returns how many.
    size_t build(int i, const PieceTable& pieces, const float at[3], float yaw,
                 std::vector<PrefabPiece>& out) const;
    // How many pieces it would place, without making them: what the menu
    // tile prints, so someone can see the cost of a click before paying it.
    size_t count(int i, const PieceTable& pieces) const;

private:
    std::vector<PrefabDef> defs_;
    bool loaded_ = false;
};

}  // namespace build
}  // namespace engine

#endif
