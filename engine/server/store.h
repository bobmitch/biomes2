// ---------------------------------------------------------------------------
// WHAT IS IN A CHEST (build/structures.h's Placed::store): what goes into which slot,
// what comes back out, and the materials a player makes things of taken from every chest
// by them. Lists in, lists out: who may reach it is the host's to ask (host.cpp), and
// Structures::set_store the one way a chest is written.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_STORE_H
#define ENGINE_SERVER_STORE_H

#include "engine/player/items.h"
#include "engine/server/messages.h"

#include <vector>

namespace engine {
namespace build { class Structures; }
namespace server {

typedef std::vector<player::Carried> Store;

// As it is sent and shown: items by their place in the table, -1 an empty slot.
void stored(const Store& s, const player::ItemTable& items, std::vector<Stack>& out);

// `in` into `slot` of a chest of so many, -1: with its own kind first, then the first
// empty. What there was no room for, or what was there and changed places with it, is in
// `back`. False, and nothing done, if none of it went in.
bool store_put(Store& s, int slots, const player::ItemTable& items, int slot, const Stack& in, std::vector<Stack>& back);
// So many out of a slot, if that is still what is in it.
bool store_take(Store& s, const player::ItemTable& items, int slot, const Stack& want);
// From one slot to another: together, or changing places. `count` 0: all of it; some
// goes only to an empty slot or its own kind.
bool store_move(Store& s, int slots, const player::ItemTable& items, int from, int to, int count);

// --- the chests within `r` of `at`, for player `who`: one somebody else has open is no use
// How many of each item there are in them, by the item's place in the table.
void stores_hold(const build::Structures& b, const player::ItemTable& items, const float at[3], float r, int who, std::vector<int>& out);
// Everything in `want` out of them, nearest first: all of it, or nothing and false.
// `look`: only whether it is there.
bool stores_draw(build::Structures& b, const player::ItemTable& items, const float at[3], float r, int who, const std::vector<Stack>& want, bool look = false);

}  // namespace server
}  // namespace engine

#endif
