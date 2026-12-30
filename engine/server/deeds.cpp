#include "engine/server/deeds.h"

#include "engine/build/prefabs.h"
#include "engine/build/structures.h"
#include "engine/player/items.h"
#include "engine/progress/world_clock.h"
#include "engine/rocks/mining.h"
#include "engine/server/simulation.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace engine {
namespace server {

namespace {
double ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// The dig sphere whose cap is a bowl so wide and so deep.
float bowl(float diam, float depth) { const float R = 0.5f * diam; return (R * R + depth * depth) / (2.0f * depth); }
}  // namespace

double Deeds::now() const { return w_.clock ? w_.clock->seconds() : w_.world->game_time(); }

// --- craters ---------------------------------------------------------------------------------

Deeds::Breach Deeds::strike(float x, float z, float diam, float depth, bool sync, bool with_bolt, bool trees) {
    Breach b;
    GameWorld& W = *w_.world;
    if (W.dig_in_flight()) return b;
    const float Rc = 0.5f * diam, r = bowl(diam, depth), ground = W.ground().height(x, z);
    const double t0 = ms();
    if (with_bolt && bolt) bolt(x, z);
    const float centre[3] = {x, ground, z};
    if (trees) b.blast = w_.sim->felling.blast(centre, Rc, 1.6f * Rc, 18.0f);
    const double t1 = ms();
    if (sync) {
        b.started = W.dig(x, ground - depth + r, z, r, -4.0f, 1);
        if (b.started && w_.sim->nav_ok) {
            float lo[3], hi[3];
            W.last_dig_box(lo, hi);
            w_.sim->nav.invalidate_box(lo, hi);
        }
    } else {
        b.started = W.dig_async(x, ground - depth + r, z, r, -4.0f, 1);
    }
    b.blast_ms = t1 - t0;
    b.dig_ms = ms() - t1;
    return b;
}

bool Deeds::prepare(float x, float z, float diam, float depth) {
    GameWorld& W = *w_.world;
    if (W.dig_in_flight()) return false;
    const float r = bowl(diam, depth);
    if (!W.prepare_dig(x, W.ground().height(x, z) - depth + r, z, r, -4.0f, 1)) return false;
    prepared_.have = true;
    prepared_.x = x; prepared_.z = z; prepared_.diam = diam; prepared_.depth = depth;
    return true;
}

bool Deeds::commit(bool with_bolt, bool blast) {
    if (!prepared_.have) return false;
    prepared_.have = false;
    if (w_.world->commit_prepared_dig()) {
        // The plan lands on the next run_digs; the bolt and the blast are now, as strike() has them.
        const float Rc = 0.5f * prepared_.diam;
        if (with_bolt && bolt) bolt(prepared_.x, prepared_.z);
        const float centre[3] = {prepared_.x, w_.world->ground().height(prepared_.x, prepared_.z), prepared_.z};
        if (blast) w_.sim->felling.blast(centre, Rc, 1.6f * Rc, 18.0f);
        return true;
    }
    // Stale: a write since threw the plan away. Dig it now, the slow way.
    return strike(prepared_.x, prepared_.z, prepared_.diam, prepared_.depth, false, with_bolt, blast).started;
}

void Deeds::run_digs() {
    GameWorld& W = *w_.world;
    if (W.finish_async_dig(false) && w_.sim->nav_ok) {
        float lo[3], hi[3];
        W.last_dig_box(lo, hi);
        w_.sim->nav.invalidate_box(lo, hi);
    }
    // The bore's next dig, the moment the last one has landed.
    if (bore.active() && !W.dig_in_flight()) {
        const BoreDig& d = bore.queue[bore.next];
        if (W.dig_async(d.x, d.y, d.z, d.r, -4.0f, 1)) ++bore.next;
    }
}

namespace {
// The ring at the point nearest (x, z): its two feet along the radial, past
// the apron, where the passage starts and ends. False with no ring.
bool ring_feet_near(const SeedGround& wg, float x, float z, float outer[3], float inner[3]) {
    const worldgen::SeedWorld& w = wg.world();
    if (w.r_wall_m <= 0.0f) return false;
    const float r = std::sqrt(x * x + z * z);
    if (r < 1.0f) return false;
    const float ux = x / r, uz = z / r;
    const WallParams wp = worldgen::wall_params(w, wg.table());   // field.h: global namespace
    const float rr = wall_ring_radius(ux * w.r_wall_m, uz * w.r_wall_m, w.r_wall_m, wp);
    const float out = rr + worldgen::wall_clearance(w, wg.table()) + 8.0f;
    const float in = rr - worldgen::wall_clearance(w, wg.table()) - 8.0f;
    const float sea = wg.table().sea_level;
    outer[0] = ux * out; outer[2] = uz * out;
    inner[0] = ux * in;  inner[2] = uz * in;
    // A floor that stays DRY where it can: never under sea level by more
    // than a little where the ground the feet stand on is.
    outer[1] = (std::max)(wg.height(outer[0], outer[2]), sea + 0.5f);
    inner[1] = (std::max)(wg.height(inner[0], inner[2]), sea + 0.5f);
    return true;
}
}  // namespace

// Queue the whole breach. The first dig (the outer crater) starts now, with
// the bolt and the blast; run_digs starts the rest as each lands.
bool Deeds::bore_breach(float x, float z, bool with_bolt, bool blast) {
    GameWorld& W = *w_.world;
    if (bore.active() || W.dig_in_flight()) return false;
    float o[3], in[3];
    if (!ring_feet_near(W.ground(), x, z, o, in)) return false;
    bore = Bore();
    ++bores;
    for (int k = 0; k < 3; ++k) { bore.outer[k] = o[k]; bore.inner[k] = in[k]; }
    auto crater = [&](const float at[3], float diam, float depth) {
        const float r = bowl(diam, depth);
        bore.queue.push_back({at[0], at[1] - depth + r, at[2], r});
    };
    crater(o, kBoreOuterDiam, kBoreOuterDepth);
    // The passage: its FLOOR runs straight from one foot to the other, a
    // sphere's bottom a metre under it so the floor is cut flat enough to
    // walk, through the apron, the skirt and the wall's root.
    const float dx = in[0] - o[0], dz = in[2] - o[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    const int n = (std::max)(1, int(len / kBoreStep));
    for (int k = 0; k <= n; ++k) {
        const float t = float(k) / float(n);
        const float floor_y = o[1] + (in[1] - o[1]) * t;
        bore.queue.push_back({o[0] + dx * t, floor_y + kBoreRadius - 1.0f, o[2] + dz * t, float(kBoreRadius)});
    }
    crater(in, kBoreInnerDiam, kBoreInnerDepth);
    // The first, with the strike: strike()'s own bolt and blast.
    if (with_bolt && bolt) bolt(o[0], o[2]);
    if (blast) {
        const float Rc = 0.5f * kBoreOuterDiam;
        const float centre[3] = {o[0], o[1], o[2]};
        w_.sim->felling.blast(centre, Rc, 1.6f * Rc, 18.0f);
    }
    const BoreDig& d = bore.queue[0];
    if (!W.dig_async(d.x, d.y, d.z, d.r, -4.0f, 1)) {
        bore = Bore();
        return false;
    }
    bore.next = 1;
    return true;
}

// --- buildings ------------------------------------------------------------------------------

// The deck is laid at the highest ground under every piece that does not stand on the ground
// itself, so no terrain comes through the floor; a `ground` piece stands on the ground under
// its own (x, z). Marks come back on the ground.
bool Deeds::prefab(const std::string& id, const float pos[3], float yaw_deg, progress::Verbs::PrefabBuilt& out, std::string& why) {
    out = progress::Verbs::PrefabBuilt();
    build::Structures& S = *w_.builds;
    if (!S.table()) { why = "pieces.json did not load"; return false; }
    const build::Prefab* pf = w_.prefabs ? w_.prefabs->find(id) : nullptr;
    if (!pf) { why = "prefabs.json has no prefab '" + id + "'"; return false; }
    const build::PieceTable& pieces = *S.table();
    GameWorld& W = *w_.world;
    const float r = yaw_deg * 3.14159265f / 180.0f, c = std::cos(r), s = std::sin(r);
    // The prefab's frame to the world's: x' = x c + z s, z' = -x s + z c,
    // which is what the quaternion (0, sin r/2, 0, cos r/2) does.
    auto to_world = [&](float x, float z, float& wx, float& wz) {
        wx = pos[0] + x * c + z * s;
        wz = pos[2] - x * s + z * c;
    };
    const float probe = pos[1] + 30.0f;
    float deck = -1e30f;
    for (const build::PrefabPiece& pp : pf->pieces) {
        if (pp.ground) continue;
        const build::PieceDef& d = pieces[pp.type];
        const float pr = pp.yaw_deg * 3.14159265f / 180.0f, pc = std::cos(pr), ps = std::sin(pr);
        for (int k = 0; k < 5; ++k) {
            // Its middle and the four corners of its footprint, in its frame.
            const float lx = k == 0 ? 0.0f : ((k & 1) ? d.lo[0] : d.hi[0]);
            const float lz = k == 0 ? 0.0f : ((k & 2) ? d.lo[2] : d.hi[2]);
            const float fx = pp.at[0] + lx * pc + lz * ps, fz = pp.at[2] - lx * ps + lz * pc;
            float wx, wz;
            to_world(fx, fz, wx, wz);
            deck = (std::max)(deck, W.ground_below(wx, wz, probe));
        }
    }
    if (deck < -1e29f) deck = W.ground_below(pos[0], pos[2], probe);
    std::vector<uint32_t> made;
    for (const build::PrefabPiece& pp : pf->pieces) {
        float p[3];
        to_world(pp.at[0], pp.at[2], p[0], p[2]);
        p[1] = pp.ground ? W.ground_below(p[0], p[2], probe) + pp.at[1] : deck + pp.at[1];
        const float h = (yaw_deg + pp.yaw_deg) * 3.14159265f / 360.0f;
        const float q[4] = {0.0f, std::sin(h), 0.0f, std::cos(h)};
        const uint32_t pid = S.place(pp.type, p, q, now(), pp.ground || std::fabs(pp.at[1]) < 0.01f);
        if (!pid) {
            for (uint32_t m : made) S.remove(m);
            why = id + ": the world refused its " + pp.piece;
            if (built) built();
            return false;
        }
        S.set_world_owned(pid);
        made.push_back(pid);
    }
    if (built) built();
    prefab_pieces += made.size();
    out.placed = int(made.size());
    out.deck = deck;
    for (const auto& m : pf->marks) {
        float wx, wz;
        to_world(m.second[0], m.second[2], wx, wz);
        out.marks.push_back(std::make_pair(m.first, std::vector<float>{wx, W.ground_below(wx, wz, probe), wz}));
    }
    return true;
}

// --- what is where --------------------------------------------------------------------------

bool Deeds::rocks_nearest(const std::string& kind, const float from[3], int n, float max_m, std::vector<progress::Verbs::RockSpot>& out, std::string& why) const {
    out.clear();
    const SeedGround& W = w_.world->ground();
    const auto& kinds = W.table().rocks.kinds;
    int k = -1;
    for (size_t i = 0; i < kinds.size(); ++i)
        if (kinds[i].name == kind) k = int(i);
    if (k < 0) { why = "archetypes.json has no rock kind '" + kind + "'"; return false; }
    const float cell = kinds[size_t(k)].cell;
    const int ci = int(std::floor(from[0] / cell)), cj = int(std::floor(from[2] / cell));
    const int rings = int(max_m / cell) + 2;
    struct Hit { float d2; worldgen::RockInstance r; };
    std::vector<Hit> hits;
    std::vector<worldgen::RockInstance> got;
    for (int ring = 0; ring <= rings; ++ring) {
        // Every rock in ring r is at least (r - 1) cells away: once n are in
        // hand nearer than that, nothing further out can displace them.
        if (int(hits.size()) >= n) {
            std::nth_element(hits.begin(), hits.begin() + (n - 1), hits.end(), [](const Hit& a, const Hit& b) { return a.d2 < b.d2; });
            const float edge = float(ring - 1) * cell;
            if (edge > 0.0f && hits[size_t(n - 1)].d2 <= edge * edge) break;
        }
        got.clear();
        for (int j = cj - ring; j <= cj + ring; ++j)
            for (int i = ci - ring; i <= ci + ring; ++i) {
                if (std::abs(i - ci) != ring && std::abs(j - cj) != ring) continue;
                worldgen::rocks_in_cells(W.world(), W.params(), W.table(), k, i, j, i + 1, j + 1, got);
            }
        for (const worldgen::RockInstance& r : got) {
            if (w_.mining->left(r.id) <= 0.0f) continue;   // mined out
            const float dx = r.x - from[0], dz = r.z - from[2], d2 = dx * dx + dz * dz;
            if (d2 <= max_m * max_m) hits.push_back({d2, r});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d2 < b.d2; });
    for (size_t i = 0; i < hits.size() && int(i) < n; ++i) {
        progress::Verbs::RockSpot sp;
        sp.x = hits[i].r.x;
        sp.y = hits[i].r.ground;
        sp.z = hits[i].r.z;
        sp.size = hits[i].r.size;
        sp.id = hits[i].r.id;
        out.push_back(sp);
    }
    return true;
}

std::vector<progress::SiteInfo> sites_of(const GameWorld& w, float x, float z) {
    const SeedGround& wg = w.ground();
    const worldgen::SiteTable& st = wg.table().sites;
    std::vector<progress::SiteInfo> out;
    std::vector<int> comp;
    int comp_n = 0;
    worldgen::land_components(wg.world(), comp, comp_n);
    const int home = worldgen::landmass_at(wg.world(), comp, x, z);
    for (const worldgen::SeedWorld::Site& s : wg.world().sites) {
        progress::SiteInfo si;
        si.id = s.id;
        si.kind = s.kind;
        si.kind_name = st.kinds[size_t(s.kind)].name;
        si.x = s.x;
        si.z = s.z;
        si.y = s.floor_y;
        si.radius = st.kinds[size_t(s.kind)].radius_m;
        si.home = home >= 0 && worldgen::landmass_at(wg.world(), comp, s.x, s.z) == home;
        out.push_back(si);
    }
    return out;
}

// --- people -----------------------------------------------------------------------------------

void Deeds::run_arrivals() {
    if (arrivals.empty() || !w_.sim->creatures_ok) return;
    const GameWorld& W = *w_.world;
    for (size_t i = 0; i < arrivals.size(); ++i) {
        const Arrival a = arrivals[i];
        const int k = w_.sim->table.find(a.kind);
        if (k < 0) { arrivals.erase(arrivals.begin() + std::ptrdiff_t(i)); return; }
        const float top[3] = {a.at[0], a.at[1] + 1.6f, a.at[2]};
        for (int d = 0; d < 16; ++d) {
            const float ang = float(d) * 0.39269908f, r = 2.4f;
            const float feet[3] = {a.at[0] + r * std::cos(ang), a.at[1] + 0.05f, a.at[2] + r * std::sin(ang)};
            const float head[3] = {feet[0], feet[1] + 1.7f, feet[2]};
            const float g = W.ground_below(feet[0], feet[2], a.at[1] + 6.0f);
            // On the place's own level: not in a bank, not off an edge, not
            // through a wall, and not under the sea.
            if (g > feet[1] + 0.3f || g < feet[1] - 0.8f || g < W.ground().table().sea_level) continue;
            const float chest[3] = {feet[0], feet[1] + 1.6f, feet[2]};
            if (!w_.sim->clear(top, chest) || (seen && seen(feet, head))) continue;
            const float face = std::atan2(a.at[0] - feet[0], a.at[2] - feet[2]);
            const uint32_t id = w_.sim->creatures.spawn_at(k, feet, face, now());
            arrivals.erase(arrivals.begin() + std::ptrdiff_t(i));
            if (id && arrived) arrived(a.kind, id, feet);
            return;
        }
    }
}

void Deeds::verbs(progress::Verbs& v) {
    v.spawn_creature = [this](const std::string& kind, const float pos[3]) -> uint32_t {
        const int k = w_.sim->creatures_ok ? w_.sim->table.find(kind) : -1;
        return k < 0 ? 0 : w_.sim->creatures.spawn_at(k, pos, 0.0f, now());
    };
    v.remove_creature = [this](uint32_t id) { return w_.sim->creatures_ok && w_.sim->creatures.remove(id); };
    v.crater = [this](const float pos[3], float radius, float depth, bool with_bolt, bool blast) {
        return strike(pos[0], pos[2], 2.0f * radius, depth, false, with_bolt, blast).started;
    };
    v.prepare_crater = [this](const float pos[3], float radius, float depth) { return prepare(pos[0], pos[2], 2.0f * radius, depth); };
    v.commit_crater = [this](bool with_bolt, bool blast) { return commit(with_bolt, blast); };
    v.breach = [this](const float pos[3], bool with_bolt, bool blast, float out[3]) {
        if (!bore_breach(pos[0], pos[2], with_bolt, blast)) return false;
        for (int k = 0; k < 3; ++k) out[k] = bore.outer[k];
        return true;
    };
    v.field_id = [this] { return w_.world->ground().field_id(); };
    v.item_clue = [this](const std::string& item, std::string& kind, std::string& pick) {
        const int i = w_.items ? w_.items->find(item) : -1;
        if (i < 0 || (*w_.items)[i].clue_kind.empty()) return false;
        kind = (*w_.items)[i].clue_kind;
        pick = (*w_.items)[i].clue_pick;
        return true;
    };
    v.clock = [this] { return now(); };
    v.rocks_nearest = [this](const std::string& kind, const float from[3], int n, float max_m, std::vector<progress::Verbs::RockSpot>& out, std::string& why) {
        return rocks_nearest(kind, from, n, max_m, out, why);
    };
    v.arrive = [this](const std::string& kind, const float pos[3]) {
        if (!w_.sim->creatures_ok || w_.sim->table.find(kind) < 0) return false;
        for (const Arrival& a : arrivals) if (a.kind == kind) return true;   // already on his way
        arrivals.push_back({kind, {pos[0], pos[1], pos[2]}});
        return true;
    };
    v.remove_pieces = [this](const std::string& piece, const float pos[3], float r) {
        build::Structures& S = *w_.builds;
        if (!S.table()) return 0;
        std::vector<uint32_t> ids;
        for (const build::Placed& q : S.pieces()) {
            const float dx = q.pos[0] - pos[0], dy = q.pos[1] - pos[1], dz = q.pos[2] - pos[2];
            if (q.world && (*S.table())[q.type].id == piece && dx * dx + dy * dy + dz * dz <= r * r) ids.push_back(q.id);
        }
        for (uint32_t id : ids) S.remove(id);
        if (!ids.empty() && built) built();
        return int(ids.size());
    };
    v.find_pieces = [this](const std::string& piece) {
        std::vector<std::vector<float> > out;
        const build::Structures& S = *w_.builds;
        if (S.table())
            for (const build::Placed& q : S.pieces())
                if (!q.world && (*S.table())[q.type].id == piece) out.push_back({q.pos[0], q.pos[1], q.pos[2]});
        return out;
    };
    v.prefab = [this](const std::string& id, const float pos[3], float yaw_deg, progress::Verbs::PrefabBuilt& out, std::string& why) {
        return prefab(id, pos, yaw_deg, out, why);
    };
}

}  // namespace server
}  // namespace engine
