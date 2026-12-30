// ---------------------------------------------------------------------------
// WHAT A WORLD IS MADE OF past its seed, as messages carry it (docs/adr-036-
// multiplayer.md phase 3): every kind of thing (messages.h, What) by its number,
// read out of the stores, put into them, taken away again, and a MARK of each that
// is the same on two machines when the thing is. One place, for both ends: the feed
// reads what the mirror puts.
//
// A thing's number: a brick's is its place, a tree's, a rock's and a plant's the
// generator's own, and a piece's, a log's and a drop's the host's.
//
// A NEW KIND OF THING adds a What, a state in messages.h with its fields, and a case
// to each of these. `differences` is apart from all that on purpose: it compares two
// worlds by what the stores hold, so a field nobody sends shows up in it.
//
// Of a creature the host alone has where it is going, what it remembers and what it is
// minded to do: nobody else runs it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_THINGS_H
#define ENGINE_SERVER_THINGS_H

#include "engine/mobs/creatures.h"
#include "engine/props/drops.h"
#include "engine/server/messages.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace engine {
class GameWorld;
class Mining;
class TreeFelling;
struct Brick;
struct BrickKey;
namespace build { class Structures; class Rafts; }
namespace player { class ItemTable; }
namespace server {
class Simulation;

// HOW EVERYBODY LOOKS, by player id, and since when on the host's clock of play. The host's
// is filled by whoever knows (its own players' from what they are, the others' from what
// they say); a mirror's from what it is told.
struct Looks {
    struct One { PersonState is; double when = 0.0; };
    std::map<int, One> all;
    void set(int id, const PersonState& s, double when) {
        const auto it = all.find(id);
        if (it == all.end() || !(it->second.is == s)) all[id] = {s, when};
    }
};
// A name as it can be sent.
std::string sendable(const std::string& name, size_t most = kMaxName);

struct Stores {
    GameWorld* world = nullptr;
    build::Structures* builds = nullptr;      // its table may not have loaded: then nothing is built
    Mining* mining = nullptr;
    TreeFelling* felling = nullptr;
    const player::ItemTable* items = nullptr;
    mobs::Creatures* creatures = nullptr;     // none, and there are none
    mobs::Sufferings* suffering = nullptr;    // ... and which bleed or burn
    Simulation* sim = nullptr;                // the host's alone: what moves them
    Looks* looks = nullptr;                   // none, and there is nobody to see
    build::Rafts* vessels = nullptr;          // none, and there are none
};

uint64_t brick_number(const BrickKey& k);
BrickKey brick_at(uint64_t n);

// Every one there is, in no order.
void things(const Stores& s, What w, std::vector<uint64_t>& out);
// One as it is now, a Tell::Thing. False if there is none. Not a brick, whose parts
// are for `brick_parts`.
bool read(const Stores& s, What w, uint64_t key, Event& out);
bool read(const Stores& s, const Drops::Drop& d, Event& out);
bool read(const Stores& s, const mobs::Mob& m, Event& out);
void brick_parts(uint64_t key, const Brick& b, std::vector<Event>& out);
// ... and as a message has it, and away with it. False if the stores have no place
// for it: a kind of piece or item that is in no table here.
bool put(const Stores& s, const Event& e);
void take(const Stores& s, What w, uint64_t key);
// Everything a person is said to wear is worn there, and what they hold is held.
bool wearable(const PersonState& p, const player::ItemTable& items);
// The same for the same thing, never 0; 0 if there is none. What runs on by itself
// between messages is left out: how long meat has cooked, and where a thing is
// that is still moving.
uint32_t mark(const Stores& s, What w, uint64_t key);
uint32_t mark(Event thing);              // ... of one that has been read
// Where it is, x and z, by its number and what it is like. False if nothing says.
bool place_of(const Stores& s, What w, uint64_t key, float at[2]);

// WHERE ONE THAT MOVES IS just now and what it is doing (places.h): of the host's, out
// of the simulation, and of what an event said. False if it is not one, or is gone.
// `moving`: on its way.
bool place_now(const Stores& s, What w, uint64_t key, Place& p, bool& moving);
bool place_told(const Event& e, Place& p, bool& moving);
Place::Of place_of_kind(What w);

// Two worlds, thing by thing and field by field: what is not the same, in words, at
// most `most` of them, and how many in all. Drops and creatures further than `reach`
// from `near_to` are not asked after, nor anything in the air or on its way to somebody.
size_t differences(const Stores& a, const Stores& b, const float near_to[2], float reach, size_t most, std::vector<std::string>& out);
// The same between two PROGRAMS, neither of which has the other's: everything `differences`
// asks after in the one, a line to a thing, and two such lists against each other.
void facts(const Stores& s, const float near_to[2], float reach, std::vector<std::string>& out);
size_t differences(const std::vector<std::string>& a, const std::vector<std::string>& b, size_t most, std::vector<std::string>& out);

}  // namespace server
}  // namespace engine

#endif
