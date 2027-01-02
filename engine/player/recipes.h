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
    // KNOWLEDGE (ADR-028): a capability (items.json's closed list) the player
    // must have as well as every ingredient held, "" for none. Hephaestus'
    // tongs grant `forge`, so the furnace waits for him however much ore is
    // in the bag. Derived like the rest: from what has ever been held.
    std::string needs;
    // MADE OVER FROM ANOTHER THING (`upgrade_of`, an item in the cost): the one
    // they have on or in hand is what it is made from, before any spare, and the
    // new one takes its place there, as worn as it was (Survival::upgraded). ""
    // for a recipe that is not one, which never takes the clothes off anybody.
    std::string upgrade_of;
    std::vector<Ingredient> cost;

    bool builds() const { return !piece.empty(); }
};

class RecipeTable {
public:
    // `items` is checked against: every ingredient and every item output must
    // name a real item.
    bool load(const char* path, const ItemTable& items, std::string& error);

    // CAN EVERY RECIPE EVER BE MADE? The one check validate.py has that the
    // loader above does not, and the one a table only fails by accident:
    // a cycle (the furnace needs bronze and bronze needs the furnace), or a
    // station nothing can build before the recipes that need it.
    //
    // The closure seeds with three things and then adds a recipe's output
    // once its whole cost and its station are reachable; anything never
    // reached is named. The seeds are `items.start`, every item the table
    // marks `world` (ItemDef::world: the world provides it), and every
    // PRIMARY -- an item some cost names that no recipe outputs, so it has
    // to come from the world whether or not anyone said so.
    //
    // THE PRIMARY RULE IS A GUESS AND THE FLAG IS WHY. It is right until an
    // item is both gathered and crafted: the moment a recipe makes wood,
    // wood stops being a primary and every row that costs wood reads as a
    // cycle -- which is exactly what --craft-test's own fixture does, and
    // what caught this. `world` says so in one key.
    //
    // It still does not ask whether the world really GROWS a flagged item,
    // nor whether the tool to harvest it can be reached: those are harvest
    // gates (ADR-015 decision 0's capabilities) and do not exist yet. What
    // this finds is a CYCLE.
    bool reachable(const ItemTable& items, std::string& error) const;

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
