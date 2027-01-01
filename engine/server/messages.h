// ---------------------------------------------------------------------------
// WHAT A PLAYER'S MACHINE AND THE HOST SAY TO EACH OTHER (docs/adr-036-multiplayer.md
// decisions 2, 5, 6 and 7; phase 3): a REQUEST is something a player does to the
// world, its ANSWER what came of it, and an EVENT something the host has to tell
// one player unasked: that something has reached them, or what has become of the
// world (feed.h). PLACES are where what moves is just now (places.h), and are the
// one kind that is never sent again.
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
#include <string>
#include <utility>
#include <vector>

namespace engine {
namespace server {

const uint8_t kProtocol = 16;           // the first byte of every message: a change here changes it
const size_t  kMaxMessage = 1200;       // bytes: fits one packet anywhere
const int     kMaxPlayer = 255;
const size_t  kMaxStacks = 48;          // a bag and everything worn, and room to spare
const size_t  kMaxStore = 40;           // slots in one chest
const float   kFarthest = 20000.0f;     // of any point, from the middle of the world, metres

// `count` of an item, so worn.
struct Stack { int item = -1; int count = 0; float wear = 0.0f; };

// WHAT A PERSON IS DRAWN FROM besides where they are and what they are at (Place): said
// when it changes, and it must arrive. Items by their place in the table, -1 none. What
// follows from it (the arrow on a string, the hand a throw has emptied) is not said.
const int kWorn = 5;                     // player::kWearSlots
const size_t kMaxName = 64;
const size_t kMaxSaid = 200;
struct PersonState {
    std::string name;                    // at most kMaxName, and nothing unprintable
    bool there = false;                  // has a body: on foot, and alive
    int  wears[kWorn] = {-1, -1, -1, -1, -1};   // what each part SHOWS (Survival::shown); the last is the shield
    int  hand = -1;                      // the tool in it; a bow is in the left one
    bool lit = false;                    // a torch burns in it
    bool on_arm = false;                 // the shield: else on the back
    bool bleeding = false, burning = false;
    bool hidden = false;                 // not to be shown on anybody's map: they would rather not
};
bool operator==(const PersonState& a, const PersonState& b);

enum class Ask : uint8_t {
    StrikeCreature,   // target, serial, point, dir, and the blow
    StrikeWood,       // target (a tree, or a log if `piece`), point, damage, tier
    StrikeSapling,    // target, point, dir
    StrikeOre,        // target (a rock), point, dir, damage, tier
    StrikePiece,      // target, point, damage
    Dig,              // point the centre, radius, fill, item the tool, dir and hit for what it throws up
    Place,            // type, point, turn; stacks: what of its cost comes out of chests by them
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
    Look,             // person, when: how they look has changed
    Wake,             // point: their own machine has put them there, in their bed (target) or at the start (0)
    Grave,            // stacks, point: they died there, with this on them
    Throw,            // item, count 1 if it burns, wear, point, vel, spin, rot: it has left their hand
    Judge,            // target, serial, by: what that creature's blow at them met (mobs::Combat::Met), as
                      // they saw it land; item what they held up in its way, -1 nothing
    Sleep,            // target the bed they lie down in, 0 they get up; point where that puts them
    Ping,             // point: look here
    // Vessels (docs/adr-023, 036 phase 5). One is launched by Place, whose type says it is one.
    Helm,             // target; count 1 they take the tiller. 0 they give it back, and by their own
                      // machine, which has moved her till now, she is at point, by turn, going vel
                      // with her sail at tier
    Shove,            // target, dir, damage: they lean on her with so many newtons, for a moment
    Ram,              // target, the one they steer; point, damage: she has struck land, at so many m/s
    Haul,             // target: taken out of the water, for what she cost
    // Felled logs (logs.h).
    Hold,             // target; count 1 they are at it, and their machine moves it. 0 they leave it, at
                      // point, by rot, going vel and spin
    Lean,             // target, point, vel: what they push one with that another machine moves, in N s
    // The story (story.h). `stacks` is what is in their bag, for the script to look into.
    Know,             // known: what their character knows of it; upto, once they are in it: kept to there
    Talk,             // target, serial: E beside somebody who talks; stacks
    Heard,            // name the conversation, target who spoke it, count 1 heard out, 0 walked off; stacks
    Visited,          // name: the eagle's visit has been heard out
    Site,             // target the site, item laid down there, -1: it is read; stacks
    Got,              // item, count: it has come into their bag
    // Out of a bag on purpose, and chests (store.h). What it was has left the bag already.
    Toss,             // stacks (one), point, vel: thrown down
    Chest,            // target; count 1 they open it, and say so again while they have it open: it is
                      // theirs alone. 0 they have shut it
    StorePut,         // target, stacks (one), slot it goes in, -1 wherever there is room
    StoreTake,        // target, slot, stacks (one): so many of what they saw in it
    StoreMove,        // target, slot, into, count (0 all): within one chest
    Draw,             // stacks: materials out of whatever chests are by them, all of it or none
    kCount
};
const char* ask_name(Ask a);

// WHAT THE STORY DOES TO ONE PERSON (story.h), one thing at a time. Done on their own
// machine, to their own character.
enum class Deed : uint8_t {
    Give,             // item, count
    Take,             // item, count: as much of it as is there
    Note,             // name, is and what it is: their player state (docs/adr-022)
    Mark,             // text its label, name its icon, at, site, own: on their map
    Journal,          // text
    Found,            // site: they have come upon it
    Talk,             // name the conversation, creature who speaks, at. This and the next are
    Visit,            // name the eagle's visit.                         of the moment, and not kept
    kCount
};
const size_t kMaxKey = 96;               // WorldState's
struct Tale {
    enum Is : uint8_t { Nothing, Number, Text, Yes, kKinds };       // a note's: Nothing takes it away
    Deed deed = Deed::kCount;
    int  item = -1, count = 0;
    std::string name;                    // at most kMaxKey, kMaxSaid of text, and nothing unprintable
    std::string text;
    uint8_t is = Nothing;
    double num = 0.0;                    // Yes: 0 or 1
    float at[3] = {0, 0, 0};
    uint32_t site = 0, creature = 0;
    bool own = false;
};
// A character, as far as the story goes: in as many parts as it takes, `last` on the last.
struct Known {
    enum : uint8_t { kFound = 1, kMarked = 2, kSeen = 4 };          // of a site: on their map, or its place explored
    uint64_t who = 0;                    // the character's own number, 0 one that is not kept
    uint32_t upto = 0;                   // the last lot of this world's they have had (Event::upto)
    bool last = false;
    std::vector<int> held;               // items ever held
    std::vector<std::pair<uint32_t, uint8_t> > sites;
    std::vector<Tale> notes;             // Deed::Note
};
const size_t kKnownItems = 200, kKnownSites = 100, kKnownNotes = 3;      // in one part, by itself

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
    int   type = -1;                     // a piece or a vessel, in the piece table
    float turn[2] = {0.0f, 1.0f};        // y and w of its rotation: every pose is a yaw
    int   slot = -1, into = -1;          // of a chest
    int   item = -1;                     // Take: the asker's own note, not sent
    int   count = 0;
    uint8_t by = 0;                      // Drops::PullBy. Judge: Combat::Met
    std::vector<Stack> stacks;
    PersonState person;
    double when = 0.0;                   // Look: since when, on the clock their places are stamped by
    float vel[3] = {0, 0, 0}, spin[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};      // Throw, Hold. Lean: `vel` its push
    float wear = 0.0f;
    std::string name;                    // Heard, Visited
    Known known;
};

// Why not.
enum class Why : uint8_t {
    None, Malformed, NoPlayer, NotThere, OutOfReach, NotYours, Full, Rain, NoFuel, NoSupport, NoStation, TooDeep,
    NotReady, Refused, TooMany, Taken, kCount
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
    bool again = false;                  // ... or tossed out of a bag: no find
    uint8_t by = 0;                      // Take: how it was picked up
    bool lit = false;                    // CookPut: there is a fire under it
    std::vector<Stack> gives;            // for the bag, and nothing that lies on the ground
    uint32_t after = 0;                  // the line's own: not to be acted on before this event has been (link.h)
};
enum FireDid { kFireFed = 0, kFireCaught = 1, kFireRelit = 2 };   // fed, fed and burning again, lit again on its own wood

// --- the world, as a player is told of it (feed.h sends, mirror.h acts on it) ------
//
// THE KINDS OF THING IT IS MADE OF, past the seed. Each goes by a number of its own
// (things.h), and is sent whole, as it is now: told of twice, it is the same thing.
enum class What : uint8_t { Brick, Piece, Tree, Log, Ore, Plant, Drop, Creature, Person, Vessel, kCount };
const char* what_name(What w);
// Those that move about: what is said of one says when it was so (Event::when).
inline bool moves(What w) { return w == What::Log || w == What::Drop || w == What::Creature || w == What::Person || w == What::Vessel; }

struct ClockState {
    double game_s = 0.0, play_s = 0.0;   // the world's clock, and the seconds of play the weather runs on
    float  rate = 0.0f;                  // game seconds a second: 0 paused
    double start = 0.0;                  // Weather::Dial
    float  storm = -1.0f, wind = -1.0f, heading = -1.0f, swell = -1.0f;
    float  rain = -1.0f;                 // GameWorld::rain_override
};
struct DigState { float at[3] = {0, 0, 0}, radius = 0.0f; bool fill = false; uint8_t material = 0; };
// A brick is up to 16 KB, so it goes in parts, one behind the other: whole words of
// its voxels, of which it holds those `mask` says. The last one puts it in place.
struct BrickPart {
    bool first = false, last = false;
    int  word = 0;                       // mask[0] is this one of its kBrickMaskWords
    std::vector<uint32_t> mask;
    std::vector<float>    density;       // of each voxel held, in order
    std::vector<uint8_t>  material;      // ... or one, if they are all alike
};
struct PieceState {
    int    type = -1;
    float  pos[3] = {0, 0, 0}, turn[2] = {0.0f, 1.0f};
    float  health = 0.0f;
    double placed_s = 0.0;
    bool   grounded = false, world = false, out = false, doused = false;
    double burns_until = 0.0, doused_at = 0.0;
    int    rule[4] = {-1, -1, -1, -1};   // what a spit has on it, and for how long it has cooked
    float  cooked[4] = {0, 0, 0, 0};
    double cooked_at = 0.0;              // ... as of this moment of the world's clock
    std::vector<Stack> store;            // a chest's slots, item -1 an empty one; none, nothing in it
    int    used = 0;                     // ... and who has it open
};
struct TreeState {
    float damage = 0.0f;
    bool  felled = false, stump = false;
    int   model = 0;
    float scale = 1.0f, base[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
};
struct LogState {
    uint32_t tree = 0;
    int   model = 0, stage = 0;
    bool  crowned = false, moving = false;
    int   held = 0;                      // the player whose machine moves it, 0 the host's
    float scale = 1.0f, lo = 0.0f, hi = 0.0f, health = 0.0f;
    float pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
};
struct OreState { float taken = 0.0f, left = 1.0f; };
struct PlantState { bool picked = false; double when = 0.0; int blows = 0; };
struct DropState {
    int    item = -1, count = 0;         // no item: a grave
    int    shape = 0;                    // Drops::Shape
    float  pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
    double spawn_s = 0.0;
    float  wear = 0.0f;
    bool   flying = false, lit = false, stuck = false, pulled = false, tossed = false;
    int    thrower = 0, puller = 0;      // players
    uint8_t by = 0;                      // Drops::PullBy
    std::string owner;                   // a grave's: at most kMaxName, and nothing unprintable
    std::vector<Stack> contents;
};
// By its serial (mobs::Mob). `moving`: it is on its way or up to something, and its
// place, facing and blows go as places; else it stands where this says.
struct CreatureState {
    uint32_t id = 0;                     // what a blow at it names (Request::target)
    int    kind = -1, stars = 0;
    float  health = 0.0f;
    int    anim = 0;                     // mobs::Mob::anim
    bool   bleeding = false, burning = false, moving = false;
    float  pos[3] = {0, 0, 0}, yaw = 0.0f;
};
// A vessel. How she rides the sea is each machine's own to work out (build/raft.h), so
// this is a point on the map. `moving`: she is steered or on her way, and it goes as places.
struct VesselState {
    int    type = -1;
    float  health = 0.0f;
    int    helm = 0;                     // who steers her: a player, 0 nobody
    bool   sinking = false, moving = false;
    bool   launching = false;            // just now: who has not seen her yet sees her fall in
    float  sink_s = 0.0f;                // ... for so long
    float  at[2] = {0, 0}, yaw = 0.0f;   // x and z
    int    ladder = 0;                   // Raft::ladder
};
const size_t kMaxMarks = 80;

enum class Tell : uint8_t {
    Arrived,    // a drop they had picked up is at their body. Theirs to say how much of
                // it goes into the bag (Ask::Take).
    Clock,
    Dig,        // done by everybody, in the order the host did it
    Thing,      // what, key, and how it is now
    Gone,       // what, key
    Marks,      // what, from key to last: the things there are, and a mark of each to tell
                // them by, 0 for one that is on its way to them
    Ready,      // everything near them has been sent; `whole`, everything there is
    Burst,      // key: the body that creature left bursts at `when`, and its loot is out
    Said,       // text: a line for them to read
    Save,       // the host has saved the world: they keep their character as it is with every
                // request up to `upto` answered, and none after it (decision 8)
    Night,      // `abed` of them are in bed, and it takes `wanted`; `passing`: the night goes now
    Ping,       // player: look at `at`
    Story,      // tale; `whole`: with it the lot is complete, and only then is any of it done. upto: the
                // lot's number, kept with the character; 0 nothing in it is worth keeping
    Strike,     // lightning the story calls down, at `at`
    Lean,       // somebody pushes the log `key`, which is theirs to move, at `at` by `push`, N s
    kCount
};
struct Event {
    Tell tell = Tell::Arrived;
    uint32_t seq = 0;                    // this player's, from 1: put on as it is delivered
    // Arrived
    uint32_t drop = 0;
    int item = -1, count = 0;
    uint8_t by = 0;
    // The world
    What what = What::Brick;
    uint64_t key = 0, last = 0;
    bool whole = false;
    double when = 0.0;                   // one that moves: the moment this is of, on the host's clock of play. Burst: when
    uint8_t cuts = 0;                    // ... and Place::cuts
    bool died = false;                   // Gone, a creature: it did not just go out of sight
    ClockState clock;
    DigState dig;
    BrickPart brick;
    PieceState piece;
    TreeState tree;
    LogState log;
    OreState ore;
    PlantState plant;
    DropState lying;
    CreatureState creature;
    PersonState person;                  // by their number (player::Player::id)
    VesselState vessel;
    std::string text;                    // at most kMaxSaid, and nothing unprintable
    uint32_t upto = 0;                   // Save: the last of their requests done by then, 0 none
    Tale tale;                           // Story
    int  abed = 0, wanted = 0;           // Night
    bool passing = false;
    int  player = 0;                     // Ping: whose
    float at[3] = {0, 0, 0};             // ... Strike and Lean
    float push[3] = {0, 0, 0};           // Lean
    std::vector<std::pair<uint64_t, uint32_t> > marks;
};

// WHAT A PERSON IS AT, one thing at a time, and its clock. Those that RUN say how many
// seconds ago they began, so one is seen begun when it was whichever word of it comes
// first, and goes on by itself; the others say how far they have got.
enum class Act : uint8_t {
    None,
    Swing,            // with: the tool, -1 the fist
    Dodge,            // with: the load whose dodge it is
    Guard,            // seconds since it last met a blow
    Aim,              // with what is to be thrown: 0 the arm down, 1 fully drawn
    Throw,            // ... on its way out of the hand: the move's u, up to 0 as it goes
    Thrown,           // ... and it has gone
    Draw,             // with the bow: 0..1
    Loosed,
    Flinch,           // a blow their poise held
    Abed,             // lying in a bed
    kCount
};
inline bool runs(Act a) {
    return a == Act::Swing || a == Act::Dodge || a == Act::Guard || a == Act::Thrown || a == Act::Loosed || a == Act::Flinch;
}
const float kActMost = 60.0f;            // seconds one is counted for

// WHERE SOMETHING IS, one moment of it. What it is, the events have said; a person is
// known by their number alone.
struct Place {
    enum class Of : uint8_t { Creature, Log, Drop, Person, Vessel, kCount };
    Of       of = Of::Creature;
    uint64_t key = 0;                    // as its events have it; a person's id
    float    ago = 0.0f;                 // seconds before Places::when that it was there
    int      pace = 0;                   // how often it is sent (places.h, kPace)
    int      cuts = 0;                   // 0..7, one more each time it was PUT somewhere: no way between
    bool     still = false;              // it has stopped, and this is where
    float    pos[3] = {0, 0, 0};         // a vessel's: x and z, and no height
    float    rot[4] = {0, 0, 0, 1};      // a log, a drop
    float    yaw = 0.0f, speed = 0.0f;   // a creature, a person, a vessel: facing, and m/s over the ground
    // A PERSON ON A VESSEL is told of as they are ON HER, by her id: `pos` is a point of
    // hers and `yaw` is from her bow. Everybody has her somewhere else, a moment sooner or
    // later and on their own waves, and her deck under their feet all the same.
    uint32_t on = 0;
    // What the body is doing.
    bool     grounded = true, swimming = false;
    int      anim = 0;                   // a creature's
    bool     blow = false;               // a creature is striking:
    float    lands = 0.0f;               // ... seconds until it lands, under 0 since it did
    int      at = 0;                     // ... at this player, 0 at none
    float    stagger = 0.0f;             // seconds of it left
    bool     fore = false;               // ... falling forward
    bool     crouched = false;           // a person's
    float    pitch = 0.0f;               // ... and where they look, up positive
    Act      act = Act::None;            // ... what they are at,
    float    act_t = 0.0f;               // ... its clock, and what with
    int      with = -1;                  // a vessel's: Raft::ladder
};
const int kCuts = 8;
struct Places {
    uint32_t tick = 0;                   // all sent at one time have one: put on by the line
    double   when = 0.0;                 // the sender's clock
    std::vector<Place> all;
};

// The hardest one push at a log can be, N s: a sprint into it, and all their weight.
const float kMostPush = 1500.0f;

// Every number in it is one it may hold.
bool valid(const Request& q);

// What travels. A request or an answer is a message; events go as many to one as fit.
enum class Kind : uint8_t { Request, Answer, Events, Ack, Amiss, Places, kCount };
const size_t kMaxEvents = 200;           // in one message
const size_t kMaxAhead = 32;             // messages of events an Ack may name
struct Message {
    Kind kind = Kind::Request;
    Request request;
    Answer answer;
    uint32_t first = 0;                  // Events: the number of the first, the rest following
    std::vector<Event> events;
    uint32_t ack = 0;                    // Ack: every event seen up to and with this one,
    std::vector<uint32_t> ahead;         // ... and the messages that came before their turn, by their first
    What what = What::Brick;             // Amiss: of these the host's mark is not theirs
    std::vector<uint64_t> keys;
    Places places;                       // up: their own body. Down: whatever moves round them
};
// False, and nothing written, for one that could not be read back.
bool encode(const Message& m, std::vector<uint8_t>& out);
// False for anything not wholly a message, and `m` is not to be used.
bool decode(const uint8_t* bytes, size_t n, Message& m);
// What one event takes up in a message, and what a message of them takes besides;
// 0 for one that could not be read back, whose bytes `out`, if given, then lacks.
size_t event_bytes(const Event& e, std::vector<uint8_t>* out = nullptr);
const size_t kEventsHead = 7;
// The same for a place; 0 for one that cannot be sent.
size_t place_bytes(const Place& p);
const size_t kPlacesHead = 15;
// Makes a place what its bytes would, so that somebody alone is told no better than
// anybody else, with what is over its range brought to it.
void as_sent(Place& p);

}  // namespace server
}  // namespace engine

#endif
