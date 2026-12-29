// ---------------------------------------------------------------------------
// Blows (ADR-007's "Later": combat). Who swings at whom, and what a blow
// does. No GPU, no window, no physics: the caller hands in the live
// creatures and where the player stands, so a headless test drives it as the
// window does (--combat-test).
//
// A CREATURE'S BLOW is in two parts, because a blow that lands the instant
// it is decided cannot be avoided. The script decides to swing (c:attack());
// `begin` starts a WINDUP of the kind's windup_s. When that runs out the
// blow LANDS: the player takes its damage only if they are still within
// reach_m, chest to chest, and still within arc_deg of the creature's
// facing -- so stepping back or round during the telegraph is a miss. Then
// recover_s before the next.
//
// THE PLAYER'S BLOW is the swing volume's (engine/player/swing_volume.h):
// main.cpp gathers every creature's HIT SHAPES (`creature_hit_shapes`) with
// the trees, saplings and pieces round it, sweeps the tool's wedge through
// them and hands each creature it reached to `hit`. `strike` is that sweep
// with the centre ray alone, for a test. A creature whose health reaches
// zero is the caller's to remove (Creatures::kill), which keeps the Lua hook
// and the message with the rest of the window's bookkeeping.
//
// Nothing here is saved. Health is (it is on the Mob), so a creature
// frozen half dead thaws half dead; a windup in flight is not -- a frozen
// creature's swing is forgotten, and it swings again when it thaws.
// ---------------------------------------------------------------------------
#ifndef ENGINE_MOBS_COMBAT_H
#define ENGINE_MOBS_COMBAT_H

#include "engine/character/quadruped.h"
#include "engine/mobs/creature_table.h"
#include "engine/mobs/creatures.h"
#include "engine/poise.h"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace engine {
namespace mobs {

// A body, for physics and a creature's reach: a vertical capsule on the
// feet, by size class (the navmesh's agents).
void body_capsule(Size s, float& radius, float& height);
// How high over its feet its blow is struck from: its middle, but a giant
// swings DOWN at what stands before it -- from its own middle (2.6 m) its
// reach would go on the height, and a wall would pass under the blow.
float strike_height(Size s);

// A creature as a SWING finds it: a quadruped's barrel, neck and head along
// its spine (posed by `pose` when it is drawn, its rest pose otherwise, at
// its drawn scale `scale`), anything else its upright body capsule. Returns
// how many of `out` it filled (at most 3).
int creature_hit_shapes(const CreatureKind& K, const Mob& m, float scale, const QuadAnimator* pose,
                        QuadHitCapsule out[3]);

class Combat {
public:
    // What a blow at a player found.
    enum class Met : uint8_t { Missed, Body, Guard, Parry, kCount };
    // What a landed blow does to the player. `from` is the creature's feet.
    struct Blow {
        uint32_t id = 0;
        int player = 1;            // whose (Target::player)
        int kind = -1;
        float damage = 0.0f;
        DamageMix types;
        float stamina = 0.0f;
        float poise = 0.0f;
        float from[3] = {0, 0, 0};
    };
    using HitFn = std::function<void(const Blow&)>;
    // Said from within a HitFn: what it met, if not the body.
    void met(Met how) { met_ = how; }

    // A player, as a blow finds them.
    struct Target {
        int  player = 1;           // player::Player::id
        bool present = false;
        float feet[3] = {0, 0, 0};
        float chest = 1.2f;        // over the feet: what a blow and a ray aim at
        // Their own machine says what a blow at them met (docs/adr-036 decision 4): it
        // comes due here all the same, and waits for that (judged, below).
        bool judges = false;
    };

    // WHETHER A BLOW THAT COMES DUE FINDS SOMEBODY standing at `feet`: in reach, chest
    // to chest, in the arc of its facing, and not got round since it began (from
    // `pos0`, facing `yaw0`). `d`, how far they are. The one rule, for whichever
    // machine asks it.
    static bool finds(const CreatureKind& K, const float pos[3], float yaw, const float pos0[3], float yaw0,
                      const float feet[3], float chest, float& d);
    // ... and what it is worth: its kind's and its stars'. Not whose it is.
    static Blow blow_of(const CreatureTable& t, const Mob& m);

    void set_table(const CreatureTable* t) { table_ = t; }

    // Begin a swing: false if the kind cannot attack, or this one is still
    // winding up or recovering. `target` is a creature's id, or 0 for `player`
    // (ADR-017 decision 4): the blow lands on THAT, by the same windup,
    // reach and arc.
    bool begin(const Mob& m, uint32_t target = 0, int player = 1);
    // The player a swing under way is for, 0 for none.
    int  swinging_at(uint32_t id) const { const Swing* s = find(id); return s && s->windup > 0.0f && s->target == 0 ? s->player : 0; }
    // A blow that landed on a creature. Collected, not applied: the caller
    // removes what it kills, and that cannot happen while `update` walks
    // the live list. Drained by take_creature_blows().
    struct CreatureBlow {
        uint32_t attacker = 0, victim = 0;
        int kind = -1;               // the attacker's
        float damage = 0.0f;
        DamageMix types;
        float poise = 0.0f;
        float from[3] = {0, 0, 0};   // the attacker's feet
    };
    std::vector<CreatureBlow> take_creature_blows();
    bool winding_up(uint32_t id) const;   // the telegraph is running
    bool busy(uint32_t id) const;         // ... or recovering from one
    // Its facing and feet are set (docs/adr-031): the last commit_s of the
    // windup, and a moment past the blow, so what stepped round it has its
    // flank and not its face.
    bool committed(uint32_t id) const;
    // What a creature that PRESSES its blow (Attack::presses, docs/adr-035) does
    // with its body this frame of the windup: the way to turn to, and how fast to
    // go along its facing. False when it is making no such blow: its script's.
    // `players` is where they ARE, a dodge's safe part or not.
    bool drive(const Mob& m, const std::vector<Mob>& live, const std::vector<Target>& players, float& yaw, float& speed) const;
    // Leaps that came down since the last call, hit or miss: where, and the way it faced.
    struct Slam { uint32_t id; float pos[3]; float yaw; };
    std::vector<Slam> take_slams();
    // The blow as a MOVE's clock has it (moves.h): -1 as the windup begins, 0 as
    // it lands, 1 `after_s` later. False when it is making none.
    // `back` seconds before the last step (what is drawn is between two).
    bool swing_u(uint32_t id, float after_s, float& u, float back = 0.0f) const;
    // The blow it is making, as another machine is told of it: seconds until it lands,
    // under 0 for kTold after it has, and the player it is for (0: a creature).
    bool blow(uint32_t id, float& lands, int& player) const;
    static constexpr float kTold = 1.0f;

    // BLOWS WAITING TO BE JUDGED by whoever they are for. No word in kWaits is a miss.
    // One that missed is offered to what is built, as any that finds nobody is.
    static constexpr float kWaits = 1.0f;
    // False: no such blow is waiting.
    bool judged(uint32_t id, uint64_t serial, int player, Met how);
    size_t waiting() const { return asked_.size(); }
    // How each blow at a player went, those since the last call: its script is told.
    struct Settled { uint32_t id = 0; uint64_t serial = 0; int player = 0; Met how = Met::Missed; bool late = false; };
    std::vector<Settled> take_settled() { std::vector<Settled> s; s.swap(settled_); return s; }
    // Seconds until the blow lands, or 0.
    float windup_left(uint32_t id) const;

    // POISE (docs/adr-033, engine/poise.h). A blow of `amount` going the way
    // (dx, dz) on a live creature. Broken, it STAGGERS: the blow it was making
    // is lost, committed or not, it begins no other, and the caller holds its
    // feet and facing (Locomotion::held). True if this one broke it.
    bool wear(const Mob& m, float amount, float dx, float dz);
    // The blow it is making comes to nothing.
    void drop_swing(uint32_t id);
    bool staggered(uint32_t id) const { const Poise* p = poise(id); return p && p->staggered(); }
    const Poise* poise(uint32_t id) const;      // null: never struck
    // What it can take, whole: its kind's by its stars. 0 never staggers.
    float poise_max(const Mob& m) const;
    // Ids that staggered, and those a blow only made flinch, since the last
    // call (the animator's cue).
    std::vector<uint32_t> take_staggered();
    std::vector<uint32_t> take_flinched();

    // A frame: windups and recoveries run on, blows that come due land.
    // Creatures that are no longer live are forgotten.
    void update(float dt, const std::vector<Mob>& live, const std::vector<Target>& players, const HitFn& hit);
    void update(float dt, const std::vector<Mob>& live, const Target& p, const HitFn& hit) {
        update(dt, live, std::vector<Target>(1, p), hit);
    }

    // WHAT THE PLAYER HAS BUILT, in the swing's way (ADR-009 decision 12:
    // "pieces become a target kind. One swing, one target, as now").
    // Combat knows nothing about `engine/build` and must not: the caller
    // is handed the blow's origin, its facing, its reach and its damage,
    // and says whether a piece took it. `player_d` is how far the player
    // is -- less than zero if they are not a target at all -- and `player`
    // which one it was for (0: a creature), so the
    // caller can give the blow to whichever is NEARER and the same rule
    // holds for a creature as for the player's own axe.
    //
    // A satyr swinging at someone behind a door therefore breaks the
    // door, with no line in any behaviour script: it already swings when
    // they are within reach, and reach does not know about walls.
    using BuildFn = std::function<bool(const float from[3], const float dir[3], float reach,
                                       float damage, float player_d, int player)>;
    void set_build_probe(BuildFn f) { build_ = f; }

    // A blow at ONE creature, by id: takes `damage` off it; `died` says its
    // health reached zero (the caller removes it). False if it is not live.
    bool hit(std::vector<Mob>& live, uint32_t id, float damage, bool& died);
    // The swing volume's centre ray alone, from `eye` along `dir` (unit),
    // against each creature's rest-pose hit shapes: the nearest it reaches,
    // 0 for none, hit for `damage`. `point` is where the ray met it.
    uint32_t strike(std::vector<Mob>& live, const float eye[3], const float dir[3], float reach,
                    float damage, bool& died, float point[3]);

    // Ids whose windup began since the last call (the animator's cue).
    std::vector<uint32_t> take_started();
    // Ids whose blow landed on the player since the last call, for a report.
    uint64_t blows_landed() const { return landed_; }
    uint64_t blows_missed() const { return missed_; }
    void clear();

private:
    struct Swing {
        float windup = 0.0f;    // > 0: in flight
        float recover = 0.0f;
        float whole = 0.0f;     // the windup it began with
        float since = 0.0f;     // seconds since the blow landed
        uint32_t target = 0;    // a creature's id; 0 a player
        int player = 1;         // ... and which
        float commit = 0.0f;    // commit_s
        float follow = 0.0f;    // of follow_s, left
        uint64_t serial = 0;    // whose (Mob::serial): an id is given out again
        float yaw0 = 0.0f, pos0[3] = {0, 0, 0};   // as it began
        // How fast whoever it is for is going: it aims where they will be once
        // it is set, so only a change of mind after that steps out of it.
        float at[3] = {0, 0, 0}, vel[2] = {0, 0};
        bool  seen = false;
    };
    struct Asked { Settled is; float from[3], dir[3], reach = 0.0f, damage = 0.0f, t = 0.0f; };
    void settle(const Asked& a, Met how, bool late);
    void note(const Settled& s) { if (settled_.size() >= 64) settled_.erase(settled_.begin()); settled_.push_back(s); }
    std::vector<Asked> asked_;
    std::vector<Settled> settled_;
    Met met_ = Met::Body;
    std::vector<CreatureBlow> creature_blows_;
    const Swing* find(uint32_t id) const;

    const CreatureTable* table_ = nullptr;
    std::unordered_map<uint32_t, Swing> swings_;
    struct Held { Poise p; uint64_t serial = 0; };
    std::unordered_map<uint32_t, Held> poise_;
    std::vector<uint32_t> staggered_, flinched_;
    std::vector<uint32_t> started_;
    std::vector<Slam> slams_;
    uint64_t landed_ = 0, missed_ = 0;
    BuildFn  build_;
};

}  // namespace mobs
}  // namespace engine

#endif
