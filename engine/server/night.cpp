#include "engine/server/night.h"

#include "engine/build/cover.h"
#include "engine/build/structures.h"
#include "engine/player/items.h"
#include "engine/progress/world_clock.h"
#include "engine/server/simulation.h"
#include "engine/world/sun.h"

#include <cmath>
#include <cstdio>

namespace engine {
namespace server {

namespace {

// An ENEMY near the bed: a live creature whose kind can strike a player (an `attack`
// with damage) and is not a person, within the zones' clear_of_build_m of it.
bool enemy_near(const Simulation& sim, const float at[3]) {
    if (!sim.creatures_ok || !sim.creatures.table()) return false;
    const mobs::CreatureTable& t = *sim.creatures.table();
    const float r = t.zones.clear_of_build_m;
    for (const mobs::Mob& m : sim.creatures.live()) {
        if (m.kind < 0 || m.kind >= int(t.kinds.size())) continue;
        const mobs::CreatureKind& k = t.kinds[size_t(m.kind)];
        if (k.npc || k.attack.damage <= 0.0f) continue;
        const float dx = m.pos[0] - at[0], dy = m.pos[1] - at[1], dz = m.pos[2] - at[2];
        if (dx * dx + dy * dy + dz * dz < r * r) return true;
    }
    return false;
}

}  // namespace

std::string cover_wants(Simulation& sim, const build::PieceTable& pieces, const build::Placed& q) {
    const build::Cover& c = sim.cover_of(q);
    if (c.ok()) return "";
    if (!c.roofed) return c.walled ? "needs a roof over it" : "needs a roof over it and walls round it";
    char b[96];
    std::snprintf(b, sizeof b, "needs more wall round it (%d%% closed, %d%% needed)", int(c.walls * 100.0f + 0.5f),
                  int(pieces.cover().walls * 100.0f + 0.5f));
    return b;
}

std::string sleep_refusal(Simulation& sim, const build::Structures& builds, const progress::WorldClock& clock, const player::ItemTable& items, uint32_t bed) {
    const float h = clock.hour();
    const bool night = h < items.sleep_latest_hour ||            // after midnight, before 03:00
                       (h >= 12.0f && sun::down(h));             // after sundown
    if (!night) {
        if (h < items.sleep_wake_hour) return "It is too close to morning to sleep";
        return "You can only sleep after sundown";
    }
    // UNDER COVER, by the workbench's own rule, then a SOURCE OF HEAT in reach
    // of the bed, burning (pieces.json `heat_m`).
    const build::Placed* q = builds.find(bed);
    if (!q || !builds.table()) return std::string();
    const std::string wants = cover_wants(sim, *builds.table(), *q);
    if (!wants.empty()) return "The bed " + wants;
    if (!builds.warm_at(q->pos)) return "It is too cold to sleep -- the bed needs a fire burning near it";
    if (enemy_near(sim, q->pos)) return "There is an enemy nearby -- you cannot sleep";
    return std::string();
}

double wakes_at(const progress::WorldClock& clock, const player::ItemTable& items) {
    const double now = clock.seconds();
    const double wake = std::floor(now / 86400.0) * 86400.0 + double(items.sleep_wake_hour) * 3600.0;
    return wake <= now ? wake + 86400.0 : wake;
}

bool morning(const progress::WorldClock& clock, const player::ItemTable& items) {
    return clock.hour() > items.sleep_wake_hour - 0.01f && clock.hour() < 12.0f;
}

double night_goes(progress::WorldClock& clock, const player::ItemTable& items) {
    const double before = clock.seconds(), wake = wakes_at(clock, items);
    if (wake > before) clock.set(wake);
    return clock.rate() > 0.0f ? (clock.seconds() - before) / double(clock.rate()) : 0.0;
}

}  // namespace server
}  // namespace engine
