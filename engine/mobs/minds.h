// ---------------------------------------------------------------------------
// What creatures notice and decide (ADR-007, decisions 3 and 6).
//
// PERCEPTION is C++, on a think tick -- 5 a second for a creature with a
// physics body (near the player), 1 a second further out, staggered by id.
// Each tick it hears the player (their level in dB through
// perception::hears, against its range and threshold) and sees them (its
// cone, its range x their visibility x the light on them, and a clear ray
// from its eyes to their chest).
//
// BEHAVIOUR is Lua: a kind's `script` (game/scripts/<script>) returns a
// table of hooks, called with a creature handle `c` --
//   on_wake(c)            when it becomes live this session (spawned,
//                         thawed, loaded): its saved state stands
//   on_see(c, ev)         every tick it sees the player: ev.x/y/z (feet), ev.dist
//   on_lose(c, ev)        the tick it stops seeing them: ev.x/y/z last seen
//   on_hear(c, ev)        every tick it hears them and does not see them:
//                         ev.x/y/z, ev.dist, ev.db (the level reaching it)
//   on_hurt(c, ev)        the moment it is struck, whatever its tick:
//                         ev.damage, ev.health (what is left), ev.x/y/z
//                         (the blow came from there), ev.dist, ev.attacker
//                         (a creature's id, 0 the player)
//   on_see_creature(c, ev) every tick, for each of the (up to three) nearest
//                         creatures it FEARS or HUNTS that it can see
//                         (ADR-017): ev.id, ev.kind (its id string), ev.x/y/z,
//                         ev.dist, ev.fear and ev.hunt (1 or 0)
//   on_blow(c, ev)        its blow at a player has been judged, by whoever it was
//                         for (docs/adr-036 decision 4; a friend's machine takes a
//                         moment): ev.landed (1 or 0), ev.how ("missed", "body",
//                         "guard" or "parry"), ev.dist to them now
//   on_stagger(c)         a blow broke its poise (docs/adr-033)
//   on_alarm(c, ev)       one of its own kind raised the alarm (c:alarm):
//                         ev.x/y/z the threat, ev.dist to it, ev.from (the id)
//   on_think(c, dt)       every tick, after the events
// -- and c's methods: id, kind, pos, home, yaw, state, set_state (an
// integer, saved; the timer restarts on a change), state_time, mark and
// set_mark (a saved place), move_to(x, y, z, "walk"|"run"), stop, moving,
// face(x, z), player (feet; nil when there is no body), player_distance,
// random_point(radius[, x, z]) (on its mesh near home, or near x, z), random, log, and for
// fighting: health, max_health (its kind's times its stars'), stars (0..2,
// ADR-017), attack (begin a swing: false if it cannot,
// or is still winding up or recovering), attacking (its windup is running),
// attack_reach (its kind's, so a script need not repeat the number); and
// among creatures (ADR-017): attack_creature(id) (a swing at that one),
// creature(id) -> x, y, z, kind or nil, flee_from(x, z, dist[, gait])
// (a point on its mesh about `dist` away from the threat, set as its goal:
// false if none), kin(radius) -> x, y, z, n (the middle of its own kind
// within radius, itself left out; nil with none), alarm(radius, x, y, z)
// -> how many of its kind within radius were told (on_alarm), and
// fears_player / hunts_player (its row's words), and set_anim("idle" |
// "graze" | "alert") -- what its body shows (ADR-017 decision 5), and on_fire()
// (its row's word) and water(radius) -> x, y, z (the nearest to wade or swim in,
// or nil), which are on_fire.lua's. One Lua state
// for every creature; its errors go to build/creature_log.txt and leave
// the creature standing.
// ---------------------------------------------------------------------------
#ifndef ENGINE_MOBS_MINDS_H
#define ENGINE_MOBS_MINDS_H

#include "engine/mobs/combat.h"
#include "engine/mobs/creatures.h"
#include "engine/mobs/perception.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace engine {
namespace nav { class NavWorld; }
namespace mobs {

class Locomotion;

class Minds {
public:
    // A player as perceived this frame.
    struct Player {
        int   id = 1;               // player::Player::id
        bool  present = false;      // a body on the ground (not flying)
        float feet[3] = {0, 0, 0};
        float level_db = perception::kSilent;
        float visibility = 0.0f;
        float lux = 0.0f;
        // What the grass at their feet hides of them (Stealth::cover), and
        // how a creature sees through it by distance and angle.
        float cover = 0.0f;
        perception::CoverRule cover_rule;
    };
    // A ray from `a` to `b` is clear (terrain, trunks, rocks).
    using ClearFn = std::function<bool(const float a[3], const float b[3])>;

    ~Minds();
    // Loads every kind's script. False (and `error`) on the first that does
    // not load; the rest still do.
    bool init(const CreatureTable* t, Creatures* c, Locomotion* loco, nav::NavWorld* nav, Combat* combat,
              std::string& error);
    void shutdown();
    bool scripted(int kind) const { return kind >= 0 && size_t(kind) < scripted_.size() && scripted_[size_t(kind)]; }
    perception::LightCurve& light() { return light_; }

    // A frame: perception and the hooks for every creature whose tick came.
    //
    // WHICH PLAYER a creature minds (docs/adr-036): the nearest it can see, and it
    // keeps to them -- through the few seconds a trunk hides them, and while it is
    // swinging at them -- unless another comes within kSwitchShare of their
    // distance, or strikes it: whoever strikes it has it for kStruckS however far off,
    // so a thrown spear pulls one off a friend. Seeing nobody, it hears the one it was on, else the
    // loudest. Its script is told of that one player and of no other.
    static constexpr float kSwitchShare = 0.6f;
    static constexpr float kKeepS = 3.0f;
    static constexpr float kStruckS = 5.0f;
    void update(float dt, const std::vector<Player>& players, const ClearFn& clear);
    void update(float dt, const Player& p, const ClearFn& clear) { update(dt, std::vector<Player>(1, p), clear); }
    // It has just been struck from `from`: on_hurt at once, not on its tick
    // (a creature that learns it is being hit a second later is a creature
    // you can kill from behind without it ever turning round).
    void hurt(Mob& m, float damage, const float from[3], uint32_t attacker = 0, int player = 1);   // attacker 0: `player`
    // A blow has broken its poise (docs/adr-033): on_stagger(c), at once. The
    // stagger itself is the engine's; a script need not answer.
    void staggered(Mob& m) { call(m.kind, "on_stagger", m, 0, nullptr, nullptr); }
    // Its blow at `player` met this: on_blow, at once.
    void blow_met(Mob& m, int player, Combat::Met how);
    // Alight, or out (docs/adr-034), told every frame it may have changed. One
    // whose row minds it (OnFire) is run by creatures/on_fire.lua meanwhile, in
    // place of its own script, and loses the blow it was making.
    void set_alight(Mob& m, bool on);
    void set_sea(float y) { sea_ = y; }     // what c:water looks for
    // Forget every creature's runtime (a load: each wakes again).
    void clear() { minds_.clear(); }

    // Per creature, this session.
    struct Mind {
        float until = 0.0f;         // seconds to the next tick
        float since = 0.0f;         // seconds since the last
        bool  awake = false;        // on_wake called
        bool  seeing = false, hearing = false;
        float seen[3] = {0, 0, 0};  // where they were last seen
        uint32_t ticks = 0;
        uint32_t rolls = 0;         // c:random()'s counter
        uint32_t creatures_seen = 0;  // on_see_creature calls, for the tests
        uint32_t blows_met[int(Combat::Met::kCount)] = {0, 0, 0, 0};   // on_blow calls, too
        bool  alight = false;        // on_fire.lua has it
        // clock_ when it last saw, heard or was struck by each player, by id; a
        // creature alight is on its guard against them all.
        std::vector<std::pair<int, double> > noticed;
        double all_noticed = -1e9;
        int    who = 0;              // the player it minds, 0 none
        double who_seen = -1e9;      // clock_ when it last saw them
        double struck = -1e9;        // ... and when they last struck it
        uint64_t serial = 0;         // whose (Mob::serial): another creature under the same id starts afresh
    };
    const Mind* mind(uint32_t id) const;
    // How long since it last NOTICED `player` (0: any of them) -- saw, heard or
    // was struck by them -- in seconds; a creature that never has is unaware for
    // ever. What a sneak attack asks (ToolStats::sneak_mult).
    double unaware_s(const Mob& m, int player = 0) const;
    size_t errors() const { return errors_; }

private:
    void call(int kind, const char* hook, Mob& m, int nev, const float* ev, const char* const* names,
              const char* ikey = nullptr, long long ival = 0, const char* skey = nullptr, const char* sval = nullptr);
    void log(const std::string& s);

    float sea_ = 0.0f;
    const CreatureTable* table_ = nullptr;
    Creatures* creatures_ = nullptr;
    Locomotion* loco_ = nullptr;
    nav::NavWorld* nav_ = nullptr;
    Combat* combat_ = nullptr;
    lua_State* L_ = nullptr;
    std::vector<bool> scripted_;
    std::unordered_map<uint32_t, Mind> minds_;
    double clock_ = 0.0;   // seconds of update() so far
    perception::LightCurve light_;
    std::vector<Player> players_;
    // What c:player() means to it: the one it minds, else the nearest; null, none.
    const Player* player_for(const Mob& m) const;
    static void notice(Mind& d, int player, double at);
    size_t errors_ = 0;
    bool alarming_ = false;         // inside an alarm: on_alarm may not raise another
    ClearFn clear_;                 // this frame's, for creature sight

    friend struct MindsApi;
};

}  // namespace mobs
}  // namespace engine

#endif
