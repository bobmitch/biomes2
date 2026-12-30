// ---------------------------------------------------------------------------
// WHAT THE STORY DOES TO THE WORLD (docs/adr-036-multiplayer.md phase 6): Zeus' craters
// and the breach through the ring, the buildings it puts up (prefabs) and takes away, and
// people who come to live somewhere. progression.lua asks for it (progression.h, Verbs)
// wherever it runs: in the game of whoever plays or hosts, and in the server with nobody
// at it. What it does to a PERSON is story.h's.
//
// It has no eyes: the bolt, and whether somebody would see a man appear out of nothing,
// are asked of whoever has.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_DEEDS_H
#define ENGINE_SERVER_DEEDS_H

#include "engine/progress/progression.h"
#include "engine/trees/felling.h"

#include <functional>
#include <string>
#include <vector>

namespace engine {
class GameWorld;
class Mining;
namespace build { class PrefabTable; class Structures; }
namespace player { class ItemTable; }
namespace progress { class WorldClock; }
namespace server {
class Simulation;

class Deeds {
public:
    // All of it outlives this.
    struct World {
        GameWorld* world = nullptr;
        Simulation* sim = nullptr;
        build::Structures* builds = nullptr;
        const build::PrefabTable* prefabs = nullptr;
        const Mining* mining = nullptr;
        const player::ItemTable* items = nullptr;
        const progress::WorldClock* clock = nullptr;
    };
    void init(const World& w) { w_ = w; }

    std::function<void(float x, float z)> bolt;                                  // lightning falls there
    std::function<void()> built;                                                 // pieces came or went
    std::function<bool(const float feet[3], const float head[3])> seen;          // somebody there would be noticed appearing
    std::function<void(const std::string& kind, uint32_t id, const float at[3])> arrived;

    // Every verb that is about the world alone (progression.h says what each is).
    void verbs(progress::Verbs& v);
    // Sixty times a second or every frame: a dig worked out on a worker lands, and the next of
    // the breach's begins.
    void run_digs();
    // Whoever is on his way is put down, if there is somewhere he can be.
    void run_arrivals();
    // The world has gone back to a save: nobody is on his way in it.
    void clear() { arrivals.clear(); }

    // ZEUS' BOLT (ADR-015 decision 7): on one frame the strike, the BLAST -- every tree
    // within the rim torn out whole and thrown up and out, every one out to 1.6 x the rim
    // knocked over outward -- and a crater `diam` across and `depth` deep, worked out on a
    // worker and written when it lands. `sync` digs at once instead. The crater is one dig
    // sphere whose cap is the bowl: radius (R^2 + D^2) / 2D, centred D under its own radius
    // above the ground. Not started if a crater is already in flight.
    struct Breach {
        bool started = false;
        TreeFelling::BlastResult blast;
        double blast_ms = 0.0, dig_ms = 0.0;
    };
    Breach strike(float x, float z, float diam, float depth, bool sync, bool with_bolt = true, bool trees = true);
    // DECISION 7'S PREPARED BREACH: the crater planned when the boss is SUMMONED (its
    // 130-170 ms on the worker while the fight is on) and landed at the kill, which then
    // pays only the write under the flash. The plan is a cache (GameWorld::prepare_dig):
    // anything that writes the store meanwhile discards it and commit digs afresh, so the
    // crater always lands and is only sometimes slow. One prepared at a time.
    bool prepare(float x, float z, float diam, float depth);
    bool commit(bool with_bolt, bool blast);

    // THE BREACH, a passage BORED through the ring (ADR-015 phase 6): a crater where the
    // bolt lands at the ring's outer foot, a tunnel about 10 m across along the radial, and
    // a smaller crater where it comes out inside. A QUEUE OF DIGS, one in flight at a time.
    struct BoreDig { float x, y, z, r; };
    struct Bore {
        std::vector<BoreDig> queue;
        size_t next = 0;
        float outer[3] = {0, 0, 0}, inner[3] = {0, 0, 0};
        bool active() const { return next < queue.size(); }
    } bore;
    int bores = 0;                                 // begun; for the tests: a breach is once a world
    static constexpr float kBoreRadius = 5.0f;     // the passage, metres
    static constexpr float kBoreStep = 3.0f;       // between its digs
    static constexpr float kBoreOuterDiam = 60.0f, kBoreOuterDepth = 10.0f;
    static constexpr float kBoreInnerDiam = 30.0f, kBoreInnerDepth = 6.0f;
    bool bore_breach(float x, float z, bool with_bolt, bool blast);

    // PREFABS (ADR-022 decision 7): `id` with its frame at `pos` turned `yaw_deg` about y,
    // every piece the world's. False and `why` on anything that would leave it half built.
    bool prefab(const std::string& id, const float pos[3], float yaw_deg, progress::Verbs::PrefabBuilt& out, std::string& why);
    uint64_t prefab_pieces = 0;

    // rocks.nearest (ADR-022): asked of the placement itself, so it answers far beyond what
    // is streamed. A node mined out is skipped. Nearest first.
    bool rocks_nearest(const std::string& kind, const float from[3], int n, float max_m, std::vector<progress::Verbs::RockSpot>& out, std::string& why) const;

    // SOMEONE COMING TO LIVE SOMEWHERE (ADR-028): put down beside a place the first moment
    // nobody could see him appear there. Not saved: the script asks again.
    struct Arrival { std::string kind; float at[3]; };
    std::vector<Arrival> arrivals;

private:
    double now() const;
    World w_;
    struct { bool have = false; float x = 0, z = 0, diam = 0, depth = 0; } prepared_;
};

// The world's sites as the script knows them, `home` those on the landmass of (x, z).
std::vector<progress::SiteInfo> sites_of(const GameWorld& w, float x, float z);

}  // namespace server
}  // namespace engine

#endif
