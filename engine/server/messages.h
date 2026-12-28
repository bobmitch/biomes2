// ---------------------------------------------------------------------------
// WHAT A PLAYER'S MACHINE AND THE HOST SAY TO EACH OTHER (docs/adr-036-multiplayer.md
// decisions 2, 6 and 7; phase 3): a REQUEST is something a player does to the
// world, its ANSWER what came of it, and an EVENT something the host has to tell
// one player unasked.
//
// Alone, these move through memory as they are (link.h). Between machines they are
// bytes, and bytes are HOSTILE: `decode` refuses anything cut short, too long, with
// a kind, an id or a number out of its range, a number that is none, or anything
// left over. One list of fields and their ranges (messages.cpp) writes, reads and
// checks, so a message that cannot be read cannot be sent either, and one that
// never was bytes is held to the same ranges (`valid`).
//
// Items, pieces and recipes go by their place in the tables, which are the same on
// both sides: a machine with other tables is refused before it can join (decision 5).
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_MESSAGES_H
#define ENGINE_SERVER_MESSAGES_H

#include "engine/conditions.h"
#include "engine/damage.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine {
namespace server {

const uint8_t kProtocol = 1;            // the first byte of every message: a change here changes it
const size_t  kMaxMessage = 1200;       // bytes: fits one packet anywhere
const int     kMaxPlayer = 255;
const size_t  kMaxStacks = 48;          // a bag and everything worn, and room to spare
const float   kFarthest = 20000.0f;     // of any point, from the middle of the world, metres

// `count` of an item, so worn.
struct Stack { int item = -1; int count = 0; float wear = 0.0f; };

enum class Ask : uint8_t {
    StrikeCreature,   // target, serial, point, dir, and the blow
    StrikeWood,       // target (a tree, or a log if `piece`), point, damage, tier
    StrikeSapling,    // target, point, dir
    StrikeOre,        // target (a rock), point, dir, damage, tier
    StrikePiece,      // target, point, damage
    Dig,              // point the centre, radius, fill, item the tool, dir and hit for what it throws up
    Place,            // type, point, turn
    TakeDown,         // target
    PickUp,           // target (a drop), count (0 all), by, point the middle of the body: it flies to them
    Take,             // target (a drop that has arrived), count of it that fits the bag
    PickPlant,        // target
    TakeRound,        // target (a round of a log)
    TakeGrave,        // target, stacks: what they have room for
    SetDown,          // stacks, point
    Fire,             // target, count 1 with a piece of its fuel in hand, 0 with none
    CookTake,         // target
    CookPut,          // target, item
    kCount
};
const char* ask_name(Ask a);

struct Request {
    Ask ask = Ask::kCount;
    int player = 0;                      // player::Player::id
    uint32_t id = 0;                     // this player's own count, from 1
    float from[3] = {0, 0, 0};           // the hand it is done with: reach is from here

    uint64_t target = 0;                 // a creature, tree, log, plant, rock, piece or drop
    uint64_t serial = 0;                 // a creature's: ids are handed out again (0 not said)
    bool piece = false;                  // StrikeWood: a felled log
    bool thrown = false;                 // StrikeCreature: by what they threw or loosed
    float point[3] = {0, 0, 0};          // where
    float dir[3] = {0, 0, 1};            // which way the blow goes
    float hit[3] = {0, 0, 0};            // Dig: where the ground was met
    // The blow.
    float damage = 0.0f;
    DamageMix types;
    float builds[kConditions] = {0, 0};
    float poise = 0.0f, sneak_mult = 1.0f;
    int   tier = 0;
    // The rest.
    float radius = 0.0f;
    bool  fill = false;
    int   type = -1;                     // a piece, in the piece table
    float turn[2] = {0.0f, 1.0f};        // y and w of its rotation: every pose is a yaw
    int   item = -1;                     // Take: the asker's own note, not sent
    int   count = 0;
    uint8_t by = 0;                      // Drops::PullBy
    std::vector<Stack> stacks;
};

// Why not.
enum class Why : uint8_t {
    None, Malformed, NoPlayer, NotThere, OutOfReach, NotYours, Full, Rain, NoFuel, NoSupport, NoStation, TooDeep,
    NotReady, Refused, TooMany, kCount
};
const char* why_text(Why w);

struct Answer {
    Ask ask = Ask::kCount;               // of what
    uint32_t id = 0;                     // ... the request's
    bool ok = false;                     // it was done
    Why why = Why::None;                 // ... or not
    // What came of it; which of these mean anything goes by `ask`.
    uint64_t target = 0;                 // the piece placed, the drop on its way
    bool died = false, sneak = false, npc = false;                       // StrikeCreature
    float through = 1.0f;
    int  result = 0;                     // StrikeWood: TreeFelling::ChopResult. Fire: FireDid
    bool piece = false;
    int  hits = 0, need = 0, wood = 0, need_tier = 0, stage = 0;
    uint32_t tree = 0;
    bool gone = false;                   // a sapling stripped, a node worked out, a piece come down
    float left = 0.0f, whole = 0.0f;     // health left, and of how much
    int  broken = 0;                     // StrikeOre: chunks off with this blow. Dig: stones thrown out of it
    int  voxels = 0;                     // Dig
    bool held = false;                   // Take: it was thrown from a hand
    uint8_t by = 0;                      // Take: how it was picked up
    bool lit = false;                    // CookPut: there is a fire under it
    std::vector<Stack> gives;            // for the bag, and nothing that lies on the ground
};
enum FireDid { kFireFed = 0, kFireCaught = 1, kFireRelit = 2 };   // fed, fed and burning again, lit again on its own wood

enum class Tell : uint8_t { Arrived, kCount };
// Arrived: a drop they had picked up is at their body. Theirs to say how much of
// it goes into the bag (Ask::Take).
struct Event {
    Tell tell = Tell::Arrived;
    uint32_t seq = 0;                    // this player's, from 1
    uint32_t drop = 0;
    int item = -1, count = 0;
    uint8_t by = 0;
};

// Every number in it is one it may hold.
bool valid(const Request& q);

// What travels, one to a message.
enum class Kind : uint8_t { Request, Answer, Event, Ack, kCount };
struct Message {
    Kind kind = Kind::Request;
    Request request;
    Answer answer;
    Event event;
    uint32_t ack = 0;                    // events seen, up to and with this one
};
// False, and nothing written, for one that could not be read back.
bool encode(const Message& m, std::vector<uint8_t>& out);
// False for anything not wholly a message, and `m` is not to be used.
bool decode(const uint8_t* bytes, size_t n, Message& m);

}  // namespace server
}  // namespace engine

#endif
