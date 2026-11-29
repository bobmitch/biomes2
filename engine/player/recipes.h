// ---------------------------------------------------------------------------
// What can be made, from what, and where: the recipe table, read from
// game/data/recipes.json. Gameplay data, not world data -- nothing here
// reaches the golden hash, and worldgen never reads it.
// (docs/adr-009-materials-recipes-construction.md, decisions 1-3.)
//
// A RECIPE IS A ROW OF DATA, not a C++ type. Adding one is a line in the
// table; nothing in the engine knows what a hammer is. A recipe's output is
// an ITEM (crafting) or a PIECE (building) -- the only structural difference
// between the two, since the cost, the station and the discovery rule are
// identical and share one evaluator here.
//
// DISCOVERY IS A PROPERTY OF MATERIALS, not of recipes. The player's side is
// one set: every item id they have ever HELD (engine/player/survival.h,
// `held`). A recipe is known when every id in its cost is in that set, and
// the known list is derived, never stored -- so a recipe added to the table
// next month unlocks retroactively in a save made before it existed, which
// during development is most saves.
//
// Pieces are named by id and not checked here: the piece table is phase 2
// (ADR-009 decision 5) and does not exist yet. Stations are the same -- a
// station is a piece. Both are validated once that table is loadable.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_RECIPES_H
#define ENGINE_PLAYER_RECIPES_H

#include "engine/player/items.h"

#include <string>
#include <vector>

namespace engine {
namespace player {

struct Ingredient {
    std::string item;     // an id in items.json
    int count = 1;
};

struct RecipeDef {
    std::string id;           // stable: saves and the journal name recipes by it
    std::string name;
    std::string description;
    std::string item;         // the output item id, "" if this builds a piece
    int count = 1;
    std::string piece;        // the output piece id, "" if this makes an item
    std::string station;      // "" means the hands: craftable from the inventory
    int station_level = 0;
    std::string category;     // "tools", "building/walls", ... the UI's grouping
    // Granted rather than learned (the jackhammer): never announced, never
    // in the journal, and not shown in the craft list.
    bool hidden = false;
    std::vector<Ingredient> cost;

    bool builds() const { return !piece.empty(); }
};

class RecipeTable {
public:
    // `items` is checked against: every ingredient and every item output must
    // name a real item.
    bool load(const char* path, const ItemTable& items, std::string& error);
    int find(const std::string& id) const;   // -1 if none
    const RecipeDef& operator[](int i) const { return r_[size_t(i)]; }
    int size() const { return int(r_.size()); }
    bool valid(int i) const { return i >= 0 && i < size(); }

private:
    std::vector<RecipeDef> r_;
};

}  // namespace player
}  // namespace engine

#endif
