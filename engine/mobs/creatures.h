// ---------------------------------------------------------------------------
// The creatures in the world (ADR-007, decisions 1 and 2): zones, spawning,
// freezing, saving. No GPU, no physics, no window: the caller hands in the
// player, the clock and an environment of queries (standable ground, biome
// weights, whether the player could see a point), so a headless test drives
// it as the window does.
//
// ZONES are the 64 m grid the forage and rock tiles stream on. A zone whose
// centre comes within active_m of the player is ACTIVE: it spawns, and the
// creatures in it are live. Past release_m it FREEZES: every creature
// standing in it is taken out of the live list exactly as it is -- where it
// stands, facing, health, state, home -- and kept in the zone's record,
// along with how long each spawn rule still has to wait. Coming back thaws
// them as they were. A frozen zone's clock does not run: nothing is caught
// up, so a long absence does not return to a crowd, and leaving does not
// shake a chase. A creature belongs to the zone it is IN, not where it was
// born: one that wanders across a border freezes with its new zone.
//
// SPAWNING: per active zone and rule, an attempt every interval_h game
// hours, with the rule's chance, under its caps (in the zone; over every
// active zone), its hours, its distances, and out of the player's sight.
// The rolls are a hash of the world, the zone, the rule and the zone's
// attempt count, so a test reproduces.
// ---------------------------------------------------------------------------
#ifndef ENGINE_MOBS_CREATURES_H
#define ENGINE_MOBS_CREATURES_H

#include "engine/mobs/creature_table.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
namespace mobs {

// One creature: everything a save keeps.
struct Mob {
    uint32_t id = 0;
    int kind = -1;
    float pos[3] = {0, 0, 0};     // feet
    float yaw = 0.0f;             // Camera's convention: forward (sin, 0, cos)
    float health = 0.0f;
    float home[3] = {0, 0, 0};    // where it spawned
    int   state = 0;              // the behaviour's (phase 5); 0 idle
    float state_t = 0.0f;         // seconds in that state
    double born = 0.0;            // game seconds
    // Where it is going (ADR-007 phase 4): gait 0 standing, 1 walking, 2
    // running, towards `goal`. Saved, so a frozen chase resumes.
    int   gait = 0;
    float goal[3] = {0, 0, 0};
    // A remembered place, the behaviour's (phase 5): where the player was
    // last seen or heard. Saved with the rest.
    float mark[3] = {0, 0, 0};
    // QUALITY STARS (ADR-017 decision 1), 0..2: rolled at spawn, saved.
    // What they mean is the table's (CreatureTable::level).
    int   stars = 0;
    // What the behaviour says it is doing, for the body (ADR-017 decision
    // 5: 0 idle, 1 grazing, 2 alert). Session only, NOT saved: a thawed
    // creature's script says it again.
    int   anim = 0;
    // WHICH creature this is, for this process: unique however ids are
    // reused. An id is NOT -- clear() hands them out from 1 again and a load
    // takes the save's -- and what the movement layer and the minds keep
    // per id (a physics body, a memory) belonged to whatever last held it:
    // a goat spawned after a clear() inherited a body twenty metres off.
    // They reset their state when the serial differs. Not saved; a creature
    // keeps its serial while frozen in its zone.
    uint64_t serial = 0;
    // AS ANOTHER MACHINE IS TOLD OF IT (docs/adr-036 phase 3): `moving` from when it
    // stirs or strikes until it has stood kSettles; lying still, it is where it came to
    // stand. This session's, not saved.
    bool  moving = true;
    float lay_pos[3] = {0, 0, 0}, lay_yaw = 0.0f, quiet = 0.0f;
};
const float kSettles = 0.25f;         // seconds
// Somebody bleeding or alight (conditions.h), by creature: `serial` is whose, since ids
// are handed out again.
struct Suffering { Afflictions a; uint64_t serial = 0; };
using Sufferings = std::unordered_map<uint32_t, Suffering>;
// A new serial (Mob::serial), never 0.
uint64_t next_mob_serial();

// A creature's maximum health: its kind's, times its star level's. DERIVED,
// never stored, so retuning a row moves every creature of that kind.
float mob_max_health(const CreatureTable& t, const Mob& m);
// The stars a spawn rolls from hash `h` (ADR-017 decision 1): each level a
// conditional roll on the one before, up to the kind's max_stars.
int roll_stars(const CreatureTable& t, int kind, uint64_t h);

struct ZoneKey {
    int x = 0, z = 0;
    bool operator==(const ZoneKey& o) const { return x == o.x && z == o.z; }
};
struct ZoneKeyHash {
    size_t operator()(const ZoneKey& k) const {
        return std::hash<long long>()((static_cast<long long>(k.x) << 32) ^ (k.z & 0xFFFFFFFFll));
    }
};

// What the spawner asks of the world.
struct SpawnEnv {
    // Standable ground under (x, z) for a body: its height, or false (water,
    // too steep, a channel, a trunk or rock in the way).
    std::function<bool(float x, float z, float& y)> ground;
    // The blended weight of biome b at (x, z), 0..1.
    std::function<float(float x, float z, int biome)> biome_weight;
    // Whether any player could see a body standing with these feet and head
    // (in the view and a clear line to either).
    std::function<bool(const float feet[3], const float head[3])> visible;
    // The ground's gradient (rise over run) at (x, z), and whether a tree
    // trunk stands within r (ADR-017 decision 7). Unset: 0 and false.
    std::function<float(float x, float z)> slope;
    std::function<bool(float x, float z, float r)> trees_within;
    // Whether an interactable built piece (a workbench, bed, campfire...)
    // stands within r of (x, z): nothing spawns there (zones.clear_of_build_m).
    std::function<bool(float x, float z, float r)> build_within;
};

class Creatures {
public:
    void set_table(const CreatureTable* t) { table_ = t; }
    const CreatureTable* table() const { return table_; }
    // The world's identity: seeds the rolls; a save from another is refused.
    void set_world(uint64_t field_id);
    void clear();

    // A frame: wake and freeze zones round the players, wherever each is, run
    // the spawn attempts that came due since the last call (game seconds `now`).
    using Points = std::vector<std::array<float, 3> >;
    void update(double now, const Points& players, const SpawnEnv& env);
    void update(double now, const float player[3], const SpawnEnv& env) {
        update(now, Points(1, std::array<float, 3>{{player[0], player[1], player[2]}}), env);
    }

    ZoneKey zone_of(float x, float z) const;
    void zone_centre(const ZoneKey& k, float& x, float& z) const;
    bool active(const ZoneKey& k) const;

    // A creature put down by hand (a test, a script): live at once, in
    // whatever zone it stands. Its id.
    uint32_t spawn_at(int kind, const float pos[3], float yaw, double now, int stars = 0);
    Mob* find_live(uint32_t id);
    // Take a creature out of the world for good (killed): it leaves the live
    // list and no zone keeps it. False if it was not live.
    bool kill(uint32_t id);
    // Take a creature away wherever it is, live or frozen in its zone, with
    // nothing left behind: someone who has gone somewhere else (ADR-028).
    bool remove(uint32_t id);

    // --- as another machine is told of it (server/things.h) ---
    const Mob* by_serial(uint64_t serial) const;
    // It left the live list by dying, lately, not by freezing or going away.
    bool was_killed(uint64_t serial) const;
    // One as the host has it, serial and all, and one that is gone.
    void put_live(const Mob& m);
    void take_live(uint64_t serial);

    const std::vector<Mob>& live() const { return live_; }
    std::vector<Mob>& live() { return live_; }
    // Every frozen creature, for a report.
    size_t frozen_count() const;
    size_t active_zones() const { return active_.size(); }
    size_t zones() const { return zones_.size(); }
    int live_of_kind(int kind) const;
    // ... of those the player at (x, z) has round them: what `max_active` caps, so
    // two players apart each have a full country and two together share one.
    int live_round(int kind, float x, float z) const;
    int in_zone(const ZoneKey& k, int kind) const;
    // For a test: a zone's remaining wait for rule r (game seconds), or -1.
    double zone_wait(const ZoneKey& k, int rule) const;

    // Counters since the last clear (reports).
    struct Stats {
        uint64_t attempts = 0, rolls_won = 0, spawned = 0;
        uint64_t no_point = 0, capped = 0, out_of_hours = 0;
        uint64_t frozen = 0, thawed = 0, killed = 0;
        uint64_t near_build = 0;   // spawn points refused beside an interactable piece
    };
    const Stats& stats() const { return stats_; }

    // Binary, kinds by id so the table can change under a save; under the
    // world's field id. Live creatures are written as frozen in their zones;
    // a load freezes everything and the next update thaws what is near.
    bool save(const char* path, std::string& error) const;
    bool load(const char* path, std::string& error);

    // THE TABLE CHANGED UNDER LIVE CREATURES (the F12 reload). `Mob::kind`
    // is an index, so every live and frozen creature is read back through
    // the id it used to mean; one whose kind has gone goes with it, as a
    // save's load drops it. A zone whose per-rule waits no longer match
    // the rule list forgets them and is re-staggered by record(), which is
    // what the load does when the spawn rules move.
    void remap_kinds(const CreatureTable& previous);

private:
    struct ZoneRec {
        std::vector<Mob> frozen;
        std::vector<double> wait;   // per rule: game seconds to the next attempt
        uint32_t attempts = 0;
    };
    ZoneRec& record(const ZoneKey& k);
    void freeze(const ZoneKey& k);
    void thaw(const ZoneKey& k);
    void try_spawn(const ZoneKey& k, ZoneRec& z, int rule, double now, const Points& players, const SpawnEnv& env);
    uint64_t roll(const ZoneKey& k, uint64_t a, uint64_t b) const;

    const CreatureTable* table_ = nullptr;
    uint64_t world_ = 0;
    std::unordered_map<ZoneKey, ZoneRec, ZoneKeyHash> zones_;
    std::unordered_map<ZoneKey, bool, ZoneKeyHash> active_;
    std::vector<Mob> live_;
    std::vector<uint64_t> killed_;    // the last kRemembered of them
    static const size_t kRemembered = 256;
    uint32_t next_id_ = 1;
    double last_ = -1.0;
    Stats stats_;
};

}  // namespace mobs
}  // namespace engine

#endif
