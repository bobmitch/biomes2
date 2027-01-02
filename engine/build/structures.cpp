#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/structures.h"
#include "engine/build/build_bvh.h"
#include "engine/physics/physics_world.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <utility>
#include <cstdio>
#include <cstring>

namespace engine {
namespace build {
namespace {
float lm_srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
}  // namespace

void piece_dir(const float q[4], const float v[3], float out[3]) {
    const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]);
    const float ty = 2.0f * (q[2] * v[0] - q[0] * v[2]);
    const float tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
    out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}

void piece_point(const float pos[3], const float rot[4], const float local[3], float out[3]) {
    piece_dir(rot, local, out);
    for (int k = 0; k < 3; ++k) out[k] += pos[k];
}

void Structures::cell_of(const float p[3], int c[3]) {
    for (int k = 0; k < 3; ++k) c[k] = int(std::floor(p[k] / kCell));
}

// The world box of a piece's model bounds: the eight corners turned and
// bounded. A turned box bounds wider than it is, which is what we want
// everywhere it is used (dirtying cells, voxelising, overlap tests) --
// conservative is the safe side in all three.
void Structures::box_world(const Placed& q, float lo[3], float hi[3]) const {
    const PieceDef& d = (*table_)[q.type];
    for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
    for (int c = 0; c < 8; ++c) {
        const float l[3] = {(c & 1) ? d.hi[0] : d.lo[0],
                            (c & 2) ? d.hi[1] : d.lo[1],
                            (c & 4) ? d.hi[2] : d.lo[2]};
        float w[3];
        piece_point(q.pos, q.rot, l, w);
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], w[k]);
            hi[k] = (std::max)(hi[k], w[k]);
        }
    }
}

// A piece came or went HERE: the box four other systems have to be told
// about (ADR-009 decision 8, phase 3). Padded by the voxelisation's own
// inflation so a consumer that works on the 1 m lattice gets every cell
// the piece can have touched.
void Structures::note_change(const float lo[3], const float hi[3]) {
    if (changed_.size() >= kMaxChanged * 6) {
        // Past the cap, everything since the drain becomes one box: a
        // LOAD places ten thousand pieces, and nobody wants ten thousand
        // navmesh tile rebuilds out of it.
        for (int k = 0; k < 3; ++k) {
            float a = lo[k], b = hi[k];
            for (size_t i = 0; i < changed_.size(); i += 6) {
                a = (std::min)(a, changed_[i + size_t(k)]);
                b = (std::max)(b, changed_[i + 3 + size_t(k)]);
            }
            changed_[size_t(k)] = a;
            changed_[size_t(k) + 3] = b;
        }
        changed_.resize(6);
        return;
    }
    for (int k = 0; k < 3; ++k) changed_.push_back(lo[k] - kVoxelInflate);
    for (int k = 0; k < 3; ++k) changed_.push_back(hi[k] + kVoxelInflate);
}

void Structures::take_changed(std::vector<float>& out) {
    out.swap(changed_);
    changed_.clear();
}

void Structures::dirty_at(const float p[3]) {
    int c[3];
    cell_of(p, c);
    cells_[key_of(c[0], c[1], c[2])].dirty = true;
}

uint32_t Structures::place(int type, const float pos[3], const float rot[4], double game_s,
                           bool grounded) {
    if (!table_ || !table_->valid(type)) return 0;
    std::unique_lock<std::shared_mutex> wlk(mu_);   // the flood's worker reads the map
    Placed q;
    q.id = next_id_++;
    q.type = uint16_t(type);
    for (int k = 0; k < 3; ++k) q.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) q.rot[k] = rot[k];
    q.health = (*table_)[type].health;
    q.placed_s = game_s;
    // A fire goes up lit, with the fuel its recipe paid.
    {
        const PieceDef& d = (*table_)[type];
        if (d.fuelled()) {
            q.burns_until = game_s + double(d.fuel_start) / double(d.fuel_per_day) * kFuelDay;
            q.out = d.fuel_start <= 0;
        }
    }
    // WHETHER IT STANDS ON THE GROUND. This was hard-coded false with a
    // comment saying the caller would set it, and no caller could: the
    // only setter was the save's loader, so every structure ever written
    // recorded `grounded = false` for every piece. Decision 11 records
    // the graph from the first commit precisely so that adding the rule
    // later is not a save migration -- and a third of the graph being a
    // constant would have defeated that quietly, since the saves would
    // all have been wrong rather than missing.
    q.grounded = grounded;
    insert(q);
    return q.id;
}

void Structures::put(const Placed& q) {
    if (!table_ || !table_->valid(int(q.type)) || q.id == 0) return;
    const Placed* was = find(q.id);
    if (was && (was->type != q.type || std::memcmp(was->pos, q.pos, sizeof q.pos) != 0 || std::memcmp(was->rot, q.rot, sizeof q.rot) != 0)) {
        remove(q.id);
        was = nullptr;
    }
    if (!was) {
        std::unique_lock<std::shared_mutex> wlk(mu_);
        next_id_ = (std::max)(next_id_, q.id + 1);
        insert(q);
        if (q.out) ++fuel_gen_;
        return;
    }
    Placed* p = write(q.id);
    if (p->out != q.out) ++fuel_gen_;
    std::vector<uint32_t> graph;
    graph.swap(p->contacts);
    *p = q;
    p->contacts.swap(graph);
}

Placed* Structures::write(uint32_t id) {
    const auto it = at_.find(id);
    if (it == at_.end()) return nullptr;
    touched_.note(id);
    return &p_[it->second];
}

// Into the map, and everybody told. The caller holds the lock.
void Structures::insert(Placed q) {
    // Its contacts, recorded now and read by nobody: the connection graph
    // decision 11 reserves. Cheap here, a save migration later.
    q.contacts.clear();
    touching(int(q.type), q.pos, q.rot, q.contacts);
    if (q.contacts.size() > 64) q.contacts.resize(64);      // piled into one place, every one would hold every other
    float lo[3], hi[3];
    box_world(q, lo, hi);
    touched_.note(q.id);
    at_[q.id] = p_.size();
    p_.push_back(q);
    // Every cell the box touches is dirtied, not just the one its origin
    // is in: a 2 m wall can straddle a cell border.
    int c0[3], c1[3];
    cell_of(lo, c0);
    cell_of(hi, c1);
    for (int z = c0[2]; z <= c1[2]; ++z)
        for (int y = c0[1]; y <= c1[1]; ++y)
            for (int x = c0[0]; x <= c1[0]; ++x) {
                Cell& cc = cells_[key_of(x, y, z)];
                cc.ids.push_back(q.id);
                cc.dirty = true;
            }
    note_change(lo, hi);
    ++gen_;
}

const Placed* Structures::find(uint32_t id) const {
    std::unordered_map<uint32_t, size_t>::const_iterator it = at_.find(id);
    return it == at_.end() ? nullptr : &p_[it->second];
}

bool Structures::remove(uint32_t id) {
    std::unordered_map<uint32_t, size_t>::iterator it = at_.find(id);
    if (it == at_.end()) return false;
    std::unique_lock<std::shared_mutex> wlk(mu_);
    touched_.note(id);
    const size_t at = it->second;
    float lo[3], hi[3];
    box_world(p_[at], lo, hi);
    int c0[3], c1[3];
    cell_of(lo, c0);
    cell_of(hi, c1);
    for (int z = c0[2]; z <= c1[2]; ++z)
        for (int y = c0[1]; y <= c1[1]; ++y)
            for (int x = c0[0]; x <= c1[0]; ++x) {
                std::unordered_map<uint64_t, Cell>::iterator ci = cells_.find(key_of(x, y, z));
                if (ci == cells_.end()) continue;
                std::vector<uint32_t>& v = ci->second.ids;
                v.erase(std::remove(v.begin(), v.end(), id), v.end());
                ci->second.dirty = true;
            }
    note_change(lo, hi);
    // Swap-erase, and the moved piece keeps its index.
    at_.erase(it);
    if (at != p_.size() - 1) {
        p_[at] = p_.back();
        at_[p_[at].id] = at;
    }
    p_.pop_back();
    ++gen_;
    return true;
}

bool Structures::damage(uint32_t id, float hp) {
    if (world_owned(id)) return false;   // the world's: nothing a blow can take down
    Placed* q = write(id);
    if (!q) return false;
    q->health -= hp;
    if (q->health > 0.0f) return false;
    remove(id);
    return true;
}

void Structures::clear() {
    std::unique_lock<std::shared_mutex> wlk(mu_);
    // Everything that was standing is a change: a load clears before it
    // reads, and the world has to be told the old hut has gone.
    if (!p_.empty() && table_) {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (const Placed& q : p_) {
            float a[3], b[3];
            box_world(q, a, b);
            for (int k = 0; k < 3; ++k) {
                lo[k] = (std::min)(lo[k], a[k]);
                hi[k] = (std::max)(hi[k], b[k]);
            }
        }
        note_change(lo, hi);
    }
    if (physics_)
        for (std::unordered_map<uint64_t, Cell>::iterator it = cells_.begin(); it != cells_.end(); ++it)
            if (it->second.body) physics_->remove_body(it->second.body);
    touched_.everything();
    p_.clear();
    at_.clear();
    cells_.clear();
    next_id_ = 1;
    ++gen_;
}

// One merged static mesh for the cell: every piece's hull, transformed and
// appended. A hundred pieces of twelve triangles is a couple of thousand,
// which is well under a millisecond, so it is done here and now -- a
// threaded rebuild would mean a frame in which the player walks through
// the wall they just placed.
void Structures::rebuild(uint64_t, Cell& c) {
    c.dirty = false;
    if (physics_ && c.body) {
        physics_->remove_body(c.body);
        c.body = 0;
    }
    if (!physics_ || c.ids.empty()) return;
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    for (uint32_t id : c.ids) {
        const Placed* q = find(id);
        if (!q) continue;
        const PieceDef& d = (*table_)[q->type];
        const uint32_t base = uint32_t(verts.size() / 3);
        for (size_t v = 0; v + 2 < d.hull.size(); v += 3) {
            const float l[3] = {d.hull[v], d.hull[v + 1], d.hull[v + 2]};
            float w[3];
            piece_point(q->pos, q->rot, l, w);
            for (int k = 0; k < 3; ++k) verts.push_back(w[k]);
        }
        for (uint32_t i : d.hull_idx) idx.push_back(base + i);
    }
    if (idx.empty()) return;
    c.body = physics_->add_static_mesh(verts.data(), unsigned(verts.size() / 3), idx.data(),
                                       unsigned(idx.size()));
}

void Structures::update(const std::vector<std::array<float, 3> >& round) {
    const float r2 = kPhysicsRadius * kPhysicsRadius;
    for (std::unordered_map<uint64_t, Cell>::iterator it = cells_.begin(); it != cells_.end();) {
        Cell& c = it->second;
        if (c.ids.empty() && !c.body) {
            it = cells_.erase(it);
            continue;
        }
        // The cell's middle, from its key: the same packing cell_of made.
        const int cx = int((it->first >> 42) & 0x1FFFFF), cy = int((it->first >> 21) & 0x1FFFFF),
                  cz = int(it->first & 0x1FFFFF);
        auto un = [](int v) { return v >= (1 << 20) ? v - (1 << 21) : v; };
        const float mid[3] = {(float(un(cx)) + 0.5f) * kCell, (float(un(cy)) + 0.5f) * kCell,
                              (float(un(cz)) + 0.5f) * kCell};
        // Not `near`: windows.h defines it as a macro, which turns this
        // into `const bool  = ...` and the error into a riddle.
        bool close_by = false;
        for (const std::array<float, 3>& p : round) {
            const float dx = mid[0] - p[0], dy = mid[1] - p[1], dz = mid[2] - p[2];
            close_by = close_by || dx * dx + dy * dy + dz * dz < r2;
        }
        if (!close_by) {
            if (c.body && physics_) {
                physics_->remove_body(c.body);
                c.body = 0;
                c.dirty = true;     // it will want building again when the player returns
            }
        } else if (c.dirty || !c.body) {
            rebuild(it->first, c);
        }
        ++it;
    }
}

size_t Structures::bodies() const {
    size_t n = 0;
    for (std::unordered_map<uint64_t, Cell>::const_iterator it = cells_.begin(); it != cells_.end(); ++it)
        if (it->second.body) ++n;
    return n;
}

// --- voxelisation (decision 8, phase 3) ------------------------------------
// A piece as an ORIENTED box in the world, inflated in its OWN frame so no
// axis is thinner than a lattice cell. The first version bounded the turned
// box on the WORLD axes and inflated those, which is the same thing for an
// axis-aligned piece and nothing like it for a turned one: a 2 m beam at 45
// degrees bounds 1.5 m square in plan, and two corners of that square hold
// no wood at all and are a metre from the beam. Measured, --build-test 18.
struct Obb {
    float c[3];          // centre, world
    float ax[3][3];      // the piece's own axes, unit, world
    float h[3];          // half extents, inflated
    float lo[3], hi[3];  // the world bound of all that, for ranging
};

namespace {
// Does the oriented box strictly overlap the axis-aligned one? Six axes,
// not fifteen: leaving out the nine cross products can only report an
// overlap that is not there, which is the safe side here and is half the
// arithmetic. STRICT, because a wall inflated to exactly a cell shares its
// faces with the cells either side and must not claim them -- a 4 m hut's
// walls would otherwise eat two of its three columns of interior air.
bool obb_hits_box(const Obb& o, const float lo[3], const float hi[3]) {
    const float bc[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])};
    const float bh[3] = {0.5f * (hi[0] - lo[0]), 0.5f * (hi[1] - lo[1]), 0.5f * (hi[2] - lo[2])};
    const float dc[3] = {o.c[0] - bc[0], o.c[1] - bc[1], o.c[2] - bc[2]};
    for (int k = 0; k < 3; ++k) {
        const float r = std::fabs(o.ax[0][k]) * o.h[0] + std::fabs(o.ax[1][k]) * o.h[1] +
                        std::fabs(o.ax[2][k]) * o.h[2];
        if (std::fabs(dc[k]) >= bh[k] + r) return false;
    }
    for (int k = 0; k < 3; ++k) {
        const float* a = o.ax[k];
        const float r = std::fabs(a[0]) * bh[0] + std::fabs(a[1]) * bh[1] + std::fabs(a[2]) * bh[2];
        if (std::fabs(dc[0] * a[0] + dc[1] * a[1] + dc[2] * a[2]) >= r + o.h[k]) return false;
    }
    return true;
}
}  // namespace

void Structures::piece_obb(const Placed& q, Obb& o) const {
    const PieceDef& d = (*table_)[q.type];
    float mid[3];
    for (int k = 0; k < 3; ++k) {
        mid[k] = 0.5f * (d.lo[k] + d.hi[k]);
        // HALF A CELL ACROSS THE THIN AXES, and decision 8's whole cell
        // was measured and halved. The trap it names is CONTAINMENT: a
        // 12 cm panel is thinner than the lattice and the points fall
        // either side of it. Overlap does not have that trap at all --
        // any box with a volume meets the inside of some cell -- so the
        // inflation is a belt on a test that needs none, and a whole
        // cell is half a metre of solid round every surface. A 12 cm
        // FLOOR so inflated reaches 0.56 m above itself and marks the
        // lattice point A METRE OVER THE FLOOR solid: the point the
        // player stands in, and the only place a 4 m room's interior
        // probe can be. Measured -- all nine of the test hut's inside
        // points came out rock. Half a cell keeps a thin piece worth a
        // real share of a cell for the occupancy ramp to find, and
        // leaves the room its air.
        o.h[k] = (std::max)(0.5f * (d.hi[k] - d.lo[k]), kVoxelInflate);
    }
    piece_point(q.pos, q.rot, mid, o.c);
    const float e[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int k = 0; k < 3; ++k) piece_dir(q.rot, e[k], o.ax[k]);
    for (int k = 0; k < 3; ++k) {
        const float r = std::fabs(o.ax[0][k]) * o.h[0] + std::fabs(o.ax[1][k]) * o.h[1] +
                        std::fabs(o.ax[2][k]) * o.h[2];
        o.lo[k] = o.c[k] - r;
        o.hi[k] = o.c[k] + r;
    }
}

size_t Structures::boxes_near(const float p[3], float radius, size_t max, Box* out,
                              size_t* total) const {
    if (total) *total = 0;
    if (p_.empty() || max == 0 || !table_) return 0;
    const float lo[3] = {p[0] - radius, p[1] - radius, p[2] - radius};
    const float hi[3] = {p[0] + radius, p[1] + radius, p[2] + radius};
    std::vector<uint32_t> ids;
    gather(lo, hi, ids);
    // `near` is a Windows macro, like `small` and `far`: never a name here.
    struct Near {
        float d2;
        const Placed* q;
    };
    std::vector<Near> cand;
    cand.reserve(ids.size());
    for (uint32_t id : ids) {
        const Placed* q = find(id);
        if (!q) continue;
        const PieceDef& d = (*table_)[q->type];
        // A PIECE THE LIGHTING IS TOLD TO IGNORE IS NOT IN THE LIST AT ALL
        // (ADR-011 decision 2, read at last by ADR-012 phase 4). That is
        // what a WINDOW is: the piece still collides, still draws, still
        // takes damage and still feeds the navmesh -- only the GI never
        // sees it, so a window module is a hole in the room's shell and a
        // room with one sits between a sealed room and a doorway.
        //
        // The same bit serves a railing, a lattice, a grate and an open
        // frame, and a shutter is it flipped. It is a BIT and not a
        // transmission: glass passes 0.85-0.90 of visible light, which is
        // smaller than the error already underneath it.
        // `occludes_light` ALONE, and not `gi_occluder()`. That is
        // `occludes && occludes_light`, and `occludes` is the SIZE tag --
        // a post and a beam measure 0.400 m2 and fall out of it -- so
        // filtering on the pair quietly took every post and beam out of
        // the GI as well. Section 23 caught it: the boxes stopped
        // agreeing with the drawn triangles, worst 0.97 of the share
        // open, because two of its five subjects were no longer there.
        if (!d.occludes_light) continue;
        const float mid[3] = {0.5f * (d.lo[0] + d.hi[0]), 0.5f * (d.lo[1] + d.hi[1]),
                              0.5f * (d.lo[2] + d.hi[2])};
        float c[3];
        piece_point(q->pos, q->rot, mid, c);
        const float dx = c[0] - p[0], dy = c[1] - p[1], dz = c[2] - p[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > radius * radius) continue;
        cand.push_back({d2, q});
    }
    if (total) *total = cand.size();
    const size_t n = (std::min)(max, cand.size());
    std::partial_sort(cand.begin(), cand.begin() + ptrdiff_t(n), cand.end(),
                      [](const Near& a, const Near& b) { return a.d2 < b.d2; });
    size_t o = 0;
    for (size_t i = 0; i < n && o < max; ++i) {
        const Placed& q = *cand[i].q;
        const PieceDef& d = (*table_)[q.type];
        // A WINDOW IS ITS FRAME, NOT ITS MODULE. `occludes_light` is one
        // bit over the WHOLE piece, so taking the piece out of the list
        // let the frame pass light too -- 65% of this window's face, where
        // ADR-011 decision 2 took that trade knowingly for a GLASS PANE
        // (0.85-0.90 transmission, smaller than the error underneath it)
        // and not for a stile of solid timber.
        //
        // So a piece with an opening contributes FOUR boxes: two jambs
        // full height, a sill and a lintel across the opening. That is
        // ADR-011 decision 3's `shape.parts` where it is cheapest and
        // where it is the whole of the benefit -- the GI alone. The mesh
        // stays one box (BG_FACES is 6), physics and the navmesh stay one
        // hull, and the lightmap stays one tile; only the rays see the
        // ring. They overlap at the corners, which costs nothing: a ray
        // blocked by either is blocked, and both carry the same piece's
        // albedo and the same bounce slot.
        Box parts[kMaxParts];
        const size_t np = piece_boxes(q, parts);
        if (o + np > max) break;
        for (size_t pt = 0; pt < np; ++pt) out[o++] = parts[pt];
    }
    return o;
}

// THIS PIECE'S OWN GI BOXES, and the one place that decides what they are.
// `boxes_near` and the BVH both come through here, so there is no way for
// the gather and the tree to disagree about the set.
size_t Structures::piece_boxes(const Placed& q, Box out[kMaxParts]) const {
    if (!table_ || int(q.type) >= table_->size()) return 0;
    const PieceDef& d = (*table_)[q.type];
    // A PIECE THE LIGHTING IS TOLD TO IGNORE IS NOT IN THE LIST AT ALL
    // (ADR-011 decision 2, read at last by ADR-012 phase 4). That is what
    // a WINDOW's glazing, a railing, a lattice and a grate are: the piece
    // still collides, still draws, still takes damage and still feeds the
    // navmesh -- only the GI never sees it.
    //
    // `occludes_light` ALONE, and not `gi_occluder()`. That is
    // `occludes && occludes_light`, and `occludes` is the SIZE tag -- a
    // post and a beam measure 0.400 m2 and fall out of it -- so filtering
    // on the pair quietly took every post and beam out of the GI.
    if (!d.occludes_light) return 0;
    // A SHAPE THAT IS NOT A BOX reports its own parts, each turned its own
    // way inside the piece (PieceDef::gi_parts).
    if (!d.gi_parts.empty()) {
        const size_t n = (std::min)(d.gi_parts.size(), size_t(kMaxParts));
        for (size_t pt = 0; pt < n; ++pt) {
            const GiPart& g = d.gi_parts[pt];
            fill_box(q, d, g.c, g.h, g.cy, g.sy, g.cp, g.sp, uint32_t(pt), out[pt]);
        }
        return n;
    }
    const size_t parts = d.has_opening() ? 4u : 1u;
    float lc[kMaxParts][3], lh[kMaxParts][3];
    if (parts == 1) {
        for (int k = 0; k < 3; ++k) { lc[0][k] = d.gi_c[k]; lh[0][k] = d.gi_h[k]; }
    } else {
        // A WINDOW IS ITS FRAME, NOT ITS MODULE: two jambs full height, a
        // sill and a lintel across the opening. ADR-011 decision 3's
        // `shape.parts` where it is cheapest and where it is the whole of
        // the benefit -- the GI alone. They overlap at the corners, which
        // costs nothing: a ray blocked by either is blocked, and both
        // carry the same piece's albedo and the same bounce slot.
        const float jx = 0.5f * (d.gi_h[0] - 0.5f * d.opening[0]);   // a jamb's half width
        const float ox = 0.5f * d.opening[0] + jx;                   // and its centre
        const float sy = 0.5f * (d.gi_h[1] - 0.5f * d.opening[1]);   // the sill's half height
        const float oy = 0.5f * d.opening[1] + sy;
        const float sx[4] = {-ox, ox, 0.0f, 0.0f};
        const float sy2[4] = {0.0f, 0.0f, -oy, oy};
        const float hx[4] = {jx, jx, 0.5f * d.opening[0], 0.5f * d.opening[0]};
        const float hy[4] = {d.gi_h[1], d.gi_h[1], sy, sy};
        for (int k = 0; k < 4; ++k) {
            lc[k][0] = d.gi_c[0] + sx[k];
            lc[k][1] = d.gi_c[1] + sy2[k];
            lc[k][2] = d.gi_c[2];
            lh[k][0] = hx[k];
            lh[k][1] = hy[k];
            lh[k][2] = d.gi_h[2];
        }
    }
    for (size_t pt = 0; pt < parts; ++pt)
        fill_box(q, d, lc[pt], lh[pt], 1.0f, 0.0f, d.gi_cp, d.gi_sp, 0u, out[pt]);
    return parts;
}

Structures::Structures() = default;
Structures::~Structures() = default;

const BuildBvh& Structures::gi_bvh() const {
    if (!bvh_) bvh_.reset(new BuildBvh());
    bvh_->rebuild(*this);
    return *bvh_;
}

void Structures::rebuild_gi_bvh() const { (void)gi_bvh(); }

void Structures::fill_box(const Placed& q, const PieceDef& d, const float lc[3],
                          const float lh[3], float cy, float sy, float cp, float sp,
                          uint32_t part, Box& b) const {
    {
        const size_t i = 0;
        Box* out = &b;
        // The shape the LIGHT sees, not the model's AABB: for a roof those
        // differ by thirteen times the volume (ADR-010 decision 11). The
        // broad phase above keeps the AABB's middle, which is conservative.
        piece_point(q.pos, q.rot, lc, out[i].c);
        for (int k = 0; k < 3; ++k) out[i].h[k] = lh[k];
        out[i].cp = cp;
        out[i].sn_p = sp;
        out[i].part = part;
        for (int k = 0; k < 3; ++k) out[i].em[k] = d.emissive[k];
        // THE MATERIAL'S, already linear (piece_table.cpp linearises it
        // once, where it is read). It was Rec. 709 over the piece's drawn
        // colour, which made the paint decide what the timber passes on.
        const MaterialDef& mat = table_->material(d.material);
        for (int k = 0; k < 3; ++k) out[i].albedo[k] = mat.albedo[k];
        out[i].id = q.id;
        // The BOX's own x axis -- the piece's, turned by the part's own yaw
        // -- which for a yaw is (cos, 0, sin).
        const float ex[3] = {cy, 0.0f, sy};
        float ax[3];
        piece_dir(q.rot, ex, ax);
        out[i].cs = ax[0];
        out[i].sn = ax[2];
    }
}

// Every piece whose BUILD CELL meets the world box, once each.
void Structures::gather(const float lo[3], const float hi[3], std::vector<uint32_t>& out) const {
    out.clear();
    int c0[3], c1[3];
    cell_of(lo, c0);
    cell_of(hi, c1);
    for (int z = c0[2]; z <= c1[2]; ++z)
        for (int y = c0[1]; y <= c1[1]; ++y)
            for (int x = c0[0]; x <= c1[0]; ++x) {
                std::unordered_map<uint64_t, Cell>::const_iterator it = cells_.find(key_of(x, y, z));
                if (it == cells_.end()) continue;
                for (uint32_t id : it->second.ids) out.push_back(id);
            }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

bool Structures::any_in_box(const float lo[3], const float hi[3]) const {
    if (p_.empty()) return false;
    int c0[3], c1[3];
    cell_of(lo, c0);
    cell_of(hi, c1);
    // The built cells when they are fewer than the box's. Callers ask about a
    // whole COLUMN -- a box 200 km tall -- which was 25,000 lookups a call: the
    // undergrowth asks once a plant, and a tile of them landing near a hut
    // held a frame for half a second.
    if (double(c1[0] - c0[0] + 1) * double(c1[1] - c0[1] + 1) * double(c1[2] - c0[2] + 1) > double(cells_.size())) {
        auto un = [](uint64_t v) { return int(v) >= (1 << 20) ? int(v) - (1 << 21) : int(v); };
        for (std::unordered_map<uint64_t, Cell>::const_iterator it = cells_.begin(); it != cells_.end(); ++it) {
            const int c[3] = {un((it->first >> 42) & 0x1FFFFF), un((it->first >> 21) & 0x1FFFFF), un(it->first & 0x1FFFFF)};
            bool in = !it->second.ids.empty();
            for (int k = 0; k < 3; ++k) in = in && c[k] >= c0[k] && c[k] <= c1[k];
            if (in) return true;
        }
        return false;
    }
    for (int z = c0[2]; z <= c1[2]; ++z)
        for (int y = c0[1]; y <= c1[1]; ++y)
            for (int x = c0[0]; x <= c1[0]; ++x) {
                std::unordered_map<uint64_t, Cell>::const_iterator it = cells_.find(key_of(x, y, z));
                if (it != cells_.end() && !it->second.ids.empty()) return true;
            }
    return false;
}

void Structures::solid_block(const int v0[3], const int n[3], uint8_t* out) const {
    std::memset(out, 0, size_t(n[0]) * size_t(n[1]) * size_t(n[2]));
    if (p_.empty()) return;
    const float lo[3] = {float(v0[0]) - 0.5f, float(v0[1]) - 0.5f, float(v0[2]) - 0.5f};
    const float hi[3] = {float(v0[0] + n[0]) - 0.5f, float(v0[1] + n[1]) - 0.5f,
                         float(v0[2] + n[2]) - 0.5f};
    std::vector<uint32_t> ids;
    gather(lo, hi, ids);
    for (uint32_t id : ids) {
        const Placed* q = find(id);
        if (!q) continue;
        Obb o;
        piece_obb(*q, o);
        int a[3], b[3];
        for (int k = 0; k < 3; ++k) {
            // The lattice points whose own cell can reach the piece.
            a[k] = (std::max)(v0[k], int(std::ceil(o.lo[k] - 0.5f)));
            b[k] = (std::min)(v0[k] + n[k] - 1, int(std::floor(o.hi[k] + 0.5f)));
        }
        for (int z = a[2]; z <= b[2]; ++z)
            for (int y = a[1]; y <= b[1]; ++y) {
                const size_t row = (size_t(z - v0[2]) * size_t(n[1]) + size_t(y - v0[1])) * size_t(n[0]);
                for (int x = a[0]; x <= b[0]; ++x) {
                    if (out[row + size_t(x - v0[0])]) continue;
                    const float clo[3] = {float(x) - 0.5f, float(y) - 0.5f, float(z) - 0.5f};
                    const float chi[3] = {float(x) + 0.5f, float(y) + 0.5f, float(z) + 0.5f};
                    if (obb_hits_box(o, clo, chi)) out[row + size_t(x - v0[0])] = 1;
                }
            }
    }
}

bool Structures::solid_cell(int cx, int cy, int cz) const {
    const int v0[3] = {cx, cy, cz};
    const int n[3] = {1, 1, 1};
    uint8_t m = 0;
    solid_block(v0, n, &m);
    return m != 0;
}

// Every piece over a patch of ground, AT ANY HEIGHT: a roof two build
// cells up is exactly what the flood and the grass need to hear about, so
// the y range cannot be used to narrow the search and the cells are
// walked by their x and z alone. There are a couple of hundred cells in a
// town, so walking them is nothing.
void Structures::column_span(float x0, float z0, float step, int n, float* lo, float* hi) const {
    for (int i = 0; i < n * n; ++i) { lo[i] = 1e30f; hi[i] = -1e30f; }
    if (p_.empty()) return;
    const int cx0 = int(std::floor(x0 / kCell)), cx1 = int(std::floor((x0 + step * float(n)) / kCell));
    const int cz0 = int(std::floor(z0 / kCell)), cz1 = int(std::floor((z0 + step * float(n)) / kCell));
    auto un = [](int v) { return v >= (1 << 20) ? v - (1 << 21) : v; };
    std::vector<uint32_t> seen;
    for (std::unordered_map<uint64_t, Cell>::const_iterator it = cells_.begin(); it != cells_.end(); ++it) {
        const int cx = un(int((it->first >> 42) & 0x1FFFFF)), cz = un(int(it->first & 0x1FFFFF));
        if (cx < cx0 || cx > cx1 || cz < cz0 || cz > cz1) continue;
        for (uint32_t id : it->second.ids) seen.push_back(id);
    }
    std::sort(seen.begin(), seen.end());
    seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
    // BIOMES_GRASS_BOX=1 restores the world-axis box this used to mark,
    // for the A/B: see below for what it costs a meadow.
    static const bool as_box = std::getenv("BIOMES_GRASS_BOX") != nullptr;
    for (uint32_t id : seen) {
        const Placed* q = find(id);
        if (!q) continue;
        Obb o;
        piece_obb(*q, o);
        const int a0 = (std::max)(0, int(std::floor((o.lo[0] - x0) / step)));
        const int a1 = (std::min)(n - 1, int(std::floor((o.hi[0] - x0) / step)));
        const int b0 = (std::max)(0, int(std::floor((o.lo[2] - z0) / step)));
        const int b1 = (std::min)(n - 1, int(std::floor((o.hi[2] - z0) / step)));
        // THE PIECE'S OWN FOOTPRINT, not the world box round it (ADR-010
        // decision 1). The box over-covers twice over. It is AXIS-ALIGNED,
        // so a 2 m wall at 45 degrees claims a square as wide as the wall
        // is long -- a fault the voxelisation was moved off for the same
        // reason (a turned beam bounded a square in plan and two corners of
        // it held no wood). And `piece_obb` INFLATES every half extent to
        // kVoxelInflate for the lattice's containment, which a mask of
        // columns neither needs nor wants: a 12 cm panel was baring half a
        // metre of meadow either side of itself.
        //
        // The y span is still the piece's whole range, which only
        // over-reports for a PITCHED piece whose low end is within a metre
        // of the ground -- a shed with its eave in the grass.
        const PieceDef& d = (*table_)[q->type];
        const float mid[3] = {0.5f * (d.lo[0] + d.hi[0]), 0.5f * (d.lo[1] + d.hi[1]),
                              0.5f * (d.lo[2] + d.hi[2])};
        float fc[3];
        piece_point(q->pos, q->rot, mid, fc);
        const float fh[2] = {0.5f * (d.hi[0] - d.lo[0]), 0.5f * (d.hi[2] - d.lo[2])};
        const float ex[3] = {1.0f, 0.0f, 0.0f};
        float ax[3];
        piece_dir(q->rot, ex, ax);
        const float cs = ax[0], sn = ax[2];
        const float ylo = q->pos[1] + d.lo[1], yhi = q->pos[1] + d.hi[1];
        const float hs = 0.5f * step;
        for (int z = b0; z <= b1; ++z)
            for (int x = a0; x <= a1; ++x) {
                if (!as_box) {
                    // A square against a turned rectangle: four axes, and
                    // the cross products are degenerate in the plane.
                    const float dx = x0 + (float(x) + 0.5f) * step - fc[0];
                    const float dz = z0 + (float(z) + 0.5f) * step - fc[2];
                    const float au = std::fabs(cs), av = std::fabs(sn);
                    if (std::fabs(dx) > hs + fh[0] * au + fh[1] * av) continue;
                    if (std::fabs(dz) > hs + fh[0] * av + fh[1] * au) continue;
                    if (std::fabs(dx * cs + dz * sn) > fh[0] + hs * (au + av)) continue;
                    if (std::fabs(-dx * sn + dz * cs) > fh[1] + hs * (av + au)) continue;
                }
                const size_t i = size_t(z) * size_t(n) + size_t(x);
                lo[i] = (std::min)(lo[i], as_box ? o.lo[1] : ylo);
                hi[i] = (std::max)(hi[i], as_box ? o.hi[1] : yhi);
            }
    }
}

void Structures::column_tops(int x0, int z0, int n, float* out) const {
    std::vector<float> lo(size_t(n) * size_t(n));
    // The lattice point's own cell, [c - 0.5, c + 0.5), as everywhere else
    // in this layer's voxelisation.
    column_span(float(x0) - 0.5f, float(z0) - 0.5f, 1.0f, n, lo.data(), out);
}

void Structures::hull_triangles(const float lo[3], const float hi[3], std::vector<float>& verts,
                                std::vector<int>& tris) const {
    if (p_.empty()) return;
    std::vector<uint32_t> ids;
    gather(lo, hi, ids);
    for (uint32_t id : ids) {
        const Placed* q = find(id);
        if (!q) continue;
        float blo[3], bhi[3];
        box_world(*q, blo, bhi);
        bool miss = false;
        for (int k = 0; k < 3 && !miss; ++k)
            if (bhi[k] < lo[k] || blo[k] > hi[k]) miss = true;
        if (miss) continue;
        const PieceDef& d = (*table_)[q->type];
        const int base = int(verts.size() / 3);
        for (size_t v = 0; v + 2 < d.hull.size(); v += 3) {
            const float l[3] = {d.hull[v], d.hull[v + 1], d.hull[v + 2]};
            float w[3];
            piece_point(q->pos, q->rot, l, w);
            for (int k = 0; k < 3; ++k) verts.push_back(w[k]);
        }
        for (uint32_t i : d.hull_idx) tris.push_back(base + int(i));
    }
}

bool Structures::overlaps(int type, const float pos[3], const float rot[4], float slack,
                          uint32_t ignore) const {
    if (!table_ || !table_->valid(type)) return false;
    Placed probe;
    probe.type = uint16_t(type);
    for (int k = 0; k < 3; ++k) probe.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) probe.rot[k] = rot[k];
    float alo[3], ahi[3];
    box_world(probe, alo, ahi);
    for (const Placed& q : p_) {
        if (q.id == ignore) continue;
        float blo[3], bhi[3];
        box_world(q, blo, bhi);
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k)
            if (ahi[k] - slack < blo[k] || alo[k] + slack > bhi[k]) hit = false;
        if (hit) return true;
    }
    return false;
}

void Structures::touching(int type, const float pos[3], const float rot[4],
                          std::vector<uint32_t>& out) const {
    out.clear();
    if (!table_ || !table_->valid(type)) return;
    Placed probe;
    probe.type = uint16_t(type);
    for (int k = 0; k < 3; ++k) probe.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) probe.rot[k] = rot[k];
    float alo[3], ahi[3];
    box_world(probe, alo, ahi);
    for (const Placed& q : p_) {
        float blo[3], bhi[3];
        box_world(q, blo, bhi);
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k)
            if (ahi[k] + kTouch < blo[k] || alo[k] - kTouch > bhi[k]) hit = false;
        if (hit) out.push_back(q.id);
    }
}

int Structures::station_level(uint32_t id) const {
    if (levels_gen_ != gen_) {
        levels_gen_ = gen_;
        levels_.clear();
        std::vector<const Placed*> beside;
        for (const Placed& q : p_) {
            const PieceDef& d = (*table_)[q.type];
            if (d.station.is) levels_[q.id] = d.station.level;
            if (!d.upgrades.station.empty()) beside.push_back(&q);
        }
        if (!beside.empty())
            for (const Placed& q : p_) {
                const PieceDef& d = (*table_)[q.type];
                if (!d.station.is) continue;
                std::vector<int> had;              // a second of the same adds nothing
                for (const Placed* u : beside) {
                    const UpgradeDef& up = (*table_)[u->type].upgrades;
                    const float dx = u->pos[0] - q.pos[0], dy = u->pos[1] - q.pos[1], dz = u->pos[2] - q.pos[2];
                    if (up.station != d.station.name || dx * dx + dy * dy + dz * dz > up.within_m * up.within_m ||
                        std::find(had.begin(), had.end(), int(u->type)) != had.end()) continue;
                    had.push_back(int(u->type));
                    levels_[q.id] += up.levels;
                }
            }
    }
    const auto it = levels_.find(id);
    return it == levels_.end() ? 0 : it->second;
}

uint32_t Structures::station_for(const std::string& name, const float player[3], const float at[3],
                                 int& level) const {
    level = 0;
    uint32_t best = 0;
    float bestd = 1e30f;
    for (const Placed& q : p_) {
        const PieceDef& d = (*table_)[q.type];
        if (!d.station.is || d.station.name != name) continue;
        const float r2 = d.station.radius_m * d.station.radius_m;
        const float px = q.pos[0] - player[0], py = q.pos[1] - player[1], pz = q.pos[2] - player[2];
        if (px * px + py * py + pz * pz > r2) continue;
        // The PIECE'S OWN position must be in reach too, or a player at the
        // edge of the ring builds a wall fifty metres further out.
        const float ax = q.pos[0] - at[0], ay = q.pos[1] - at[1], az = q.pos[2] - at[2];
        const float ad = ax * ax + ay * ay + az * az;
        if (ad > r2) continue;
        const int lv = station_level(q.id);
        if (ad < bestd || lv > level) {
            bestd = ad;
            level = lv;
            best = q.id;
        }
    }
    return best;
}

void Structures::stations_near(const float player[3],
                               std::vector<std::pair<std::string, int> >& out) const {
    out.clear();
    for (const Placed& q : p_) {
        const PieceDef& d = (*table_)[q.type];
        if (!d.station.is) continue;
        const float dx = q.pos[0] - player[0], dy = q.pos[1] - player[1], dz = q.pos[2] - player[2];
        if (dx * dx + dy * dy + dz * dz > d.station.radius_m * d.station.radius_m) continue;
        bool had = false;
        for (size_t i = 0; i < out.size(); ++i)
            if (out[i].first == d.station.name) {
                had = true;
                out[i].second = (std::max)(out[i].second, station_level(q.id));
            }
        if (!had) out.push_back(std::make_pair(d.station.name, station_level(q.id)));
    }
}

// The nearest point at or past `tmin` where a ray meets a piece's own
// COLLISION HULL -- the shape physics walks into, in the piece's model
// frame -- or false. Both windings count: what matters is that the ray
// met the surface, not which side it came from.
bool Structures::ray_hull(const Placed& q, const float eye[3], const float dir[3], float tmin,
                          float tmax, float& t_out) const {
    const PieceDef& d = (*table_)[q.type];
    // Into the model frame: the conjugate turns the world back.
    const float inv[4] = {-q.rot[0], -q.rot[1], -q.rot[2], q.rot[3]};
    const float rel[3] = {eye[0] - q.pos[0], eye[1] - q.pos[1], eye[2] - q.pos[2]};
    float o[3], v[3];
    piece_dir(inv, rel, o);
    piece_dir(inv, dir, v);
    bool hit = false;
    float best = tmax;
    const std::vector<float>& h = d.hull;
    for (size_t i = 0; i + 2 < d.hull_idx.size(); i += 3) {
        const float* a = &h[size_t(d.hull_idx[i]) * 3];
        const float* b = &h[size_t(d.hull_idx[i + 1]) * 3];
        const float* c = &h[size_t(d.hull_idx[i + 2]) * 3];
        // Moller-Trumbore.
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float p[3] = {v[1] * e2[2] - v[2] * e2[1], v[2] * e2[0] - v[0] * e2[2],
                            v[0] * e2[1] - v[1] * e2[0]};
        const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-12f) continue;
        const float id = 1.0f / det;
        const float s[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
        const float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * id;
        if (u < 0.0f || u > 1.0f) continue;
        const float qv[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2],
                             s[0] * e1[1] - s[1] * e1[0]};
        const float w = (v[0] * qv[0] + v[1] * qv[1] + v[2] * qv[2]) * id;
        if (w < 0.0f || u + w > 1.0f) continue;
        const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * id;
        if (t < tmin || t >= best) continue;
        best = t;
        hit = true;
    }
    if (hit) t_out = best;
    return hit;
}

bool Structures::aim(const float eye[3], const float dir[3], const float hand[3], float reach,
                     uint32_t& out, float& dist) const {
    // The reach is from the HAND and the ray is not capped by it: in third
    // person the camera is metres behind the player (the drops' own
    // lesson).
    //
    // THE RAY MEETS THE PIECE'S OWN SHAPE, NOT ITS BOX, and nothing behind
    // the player counts. Both were found by a player in third person: the
    // hammer took down a ROOF BEHIND THEM while they pointed at the floor.
    // A roof's world box is the whole wedge of air it leans over, so a
    // camera standing in a roofed room is INSIDE that box -- and the slab
    // test, clamped at t = 0, called that a hit at the eye itself, which
    // is nearer than anything and within reach of the hand. Placement asks
    // this same question for what the crosshair is on, so the ghost
    // snapped to that roof too. The box survives as the broad phase; the
    // hull (the shape physics collides with) decides.
    //
    // And the ray starts at the PLAYER, not the camera: anything nearer
    // the camera than the hand's own place along the ray (less a little,
    // for a piece the player is pressed against) is behind them and is
    // not what they are pointing at. In first person the eye is the hand
    // and this cuts nothing.
    const float vh[3] = {hand[0] - eye[0], hand[1] - eye[1], hand[2] - eye[2]};
    const float tmin = (std::max)(0.0f, vh[0] * dir[0] + vh[1] * dir[1] + vh[2] * dir[2] - kAimBehind);
    bool found = false;
    float best = 1e30f;
    for (const Placed& q : p_) {
        float lo[3], hi[3];
        box_world(q, lo, hi);
        // Nothing of it within reach of the hand: no hit can be either.
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float e = hand[k] < lo[k] ? lo[k] - hand[k] : (hand[k] > hi[k] ? hand[k] - hi[k] : 0.0f);
            d2 += e * e;
        }
        if (d2 > reach * reach) continue;
        float t0 = tmin, t1 = 1e30f;
        bool miss = false;
        for (int k = 0; k < 3 && !miss; ++k) {
            if (std::fabs(dir[k]) < 1e-6f) {
                if (eye[k] < lo[k] || eye[k] > hi[k]) miss = true;
                continue;
            }
            float a = (lo[k] - eye[k]) / dir[k], b = (hi[k] - eye[k]) / dir[k];
            if (a > b) { const float s = a; a = b; b = s; }
            t0 = (std::max)(t0, a);
            t1 = (std::min)(t1, b);
            if (t0 > t1) miss = true;
        }
        if (miss || t0 >= best) continue;
        float t = 0.0f;
        if (!ray_hull(q, eye, dir, tmin, best, t)) continue;
        // The hit itself has to be within reach of the hand.
        const float h[3] = {eye[0] + dir[0] * t - hand[0], eye[1] + dir[1] * t - hand[1],
                            eye[2] + dir[2] * t - hand[2]};
        if (h[0] * h[0] + h[1] * h[1] + h[2] * h[2] > reach * reach) continue;
        best = t;
        out = q.id;
        dist = t;
        found = true;
    }
    return found;
}

void Structures::boxes_in_reach(const float hand[3], float reach, std::vector<AimBox>& out) const {
    for (const Placed& q : p_) {
        AimBox b;
        box_world(q, b.lo, b.hi);
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float e = hand[k] < b.lo[k] ? b.lo[k] - hand[k] : (hand[k] > b.hi[k] ? hand[k] - b.hi[k] : 0.0f);
            d2 += e * e;
        }
        if (d2 > reach * reach) continue;
        b.id = q.id;
        const PieceDef& d = (*table_)[q.type];
        b.tris.reserve(d.hull_idx.size() * 3);
        for (size_t i = 0; i < d.hull_idx.size(); ++i) {
            float w[3];
            piece_point(q.pos, q.rot, &d.hull[size_t(d.hull_idx[i]) * 3], w);
            b.tris.insert(b.tris.end(), w, w + 3);
        }
        out.push_back(std::move(b));
    }
}

bool Structures::set_world_owned(uint32_t id) {
    const auto it = at_.find(id);
    if (it == at_.end()) return false;
    Placed& q = *write(id);
    q.world = true;
    q.doused = false;
    if ((*table_)[q.type].fuelled() && q.out) { q.out = false; ++fuel_gen_; }
    return true;
}

bool Structures::world_owned(uint32_t id) const {
    const auto it = at_.find(id);
    return it != at_.end() && p_[it->second].world;
}

float Structures::fuel_left(uint32_t id, double now) const {
    const auto it = at_.find(id);
    if (it == at_.end()) return 0.0f;
    const Placed& q = p_[it->second];
    const PieceDef& d = (*table_)[q.type];
    if (!d.fuelled()) return 0.0f;
    if (q.world) return float(d.fuel_max);   // the world's fire never burns down
    const double left = (q.burns_until - (q.doused ? q.doused_at : now)) / kFuelDay * double(d.fuel_per_day);
    return left > 0.0 ? float(left) : 0.0f;
}

int Structures::add_fuel(uint32_t id, double now, int n) {
    const auto it = at_.find(id);
    if (it == at_.end() || n <= 0) return 0;
    Placed& q = *write(id);
    const PieceDef& d = (*table_)[q.type];
    if (!d.fuelled()) return 0;
    // Whole units only, and never past the max: what is left counts against
    // it, fraction and all, so ten in a full fire is none.
    const float room = float(d.fuel_max) - fuel_left(id, now);
    const int take = (std::min)(n, int(std::floor(room + 1e-4f)));
    if (take <= 0) return 0;
    relight(id, now);   // feeding a doused fire lights it
    q.burns_until = (std::max)(q.burns_until, now) + double(take) / double(d.fuel_per_day) * kFuelDay;
    if (q.out) { q.out = false; ++fuel_gen_; }
    return take;
}

bool Structures::douse(uint32_t id, double now) {
    const auto it = at_.find(id);
    if (it == at_.end()) return false;
    Placed& q = *write(id);
    if (!(*table_)[q.type].fuelled() || q.world || q.doused || now >= q.burns_until) return false;
    q.doused = true;
    q.doused_at = now;
    q.soak = 0.0f;
    if (!q.out) { q.out = true; ++fuel_gen_; }
    return true;
}

bool Structures::relight(uint32_t id, double now) {
    const auto it = at_.find(id);
    if (it == at_.end()) return false;
    Placed& q = *write(id);
    if (!q.doused) return false;
    q.burns_until += now - q.doused_at;   // it burns on from where it stopped
    q.doused = false;
    q.soak = 0.0f;
    if (q.out) { q.out = false; ++fuel_gen_; }
    return true;
}

bool Structures::soak_fire(uint32_t id, float k) {
    const auto it = at_.find(id);
    if (it == at_.end()) return false;
    Placed& q = p_[it->second];
    q.soak = k > 0.0f ? q.soak + k : 0.0f;
    return q.soak >= 1.0f;
}

bool Structures::warm_at(const float p[3]) const {
    for (const Placed& q : p_) {
        const PieceDef& d = (*table_)[q.type];
        if (d.heat_m <= 0.0f || (d.fuelled() && q.out)) continue;
        const float dx = q.pos[0] - p[0], dy = q.pos[1] - p[1], dz = q.pos[2] - p[2];
        if (dx * dx + dy * dy + dz * dz <= d.heat_m * d.heat_m) return true;
    }
    return false;
}

bool Structures::tick_fuel(double now) {
    bool changed = false;
    for (Placed& q : p_) {
        if (!(*table_)[q.type].fuelled()) continue;
        const bool out = !q.world && (q.doused || now >= q.burns_until);
        if (out != q.out) { q.out = out; changed = true; }
    }
    if (changed) ++fuel_gen_;
    return changed;
}

// --- chests -------------------------------------------------------------------------

bool Structures::set_store(uint32_t id, std::vector<player::Carried> store) {
    const Placed* q = find(id);
    if (!q || !(*table_)[int(q->type)].stores() || int(store.size()) > (*table_)[int(q->type)].store_slots) return false;
    bool any = false;
    for (const player::Carried& c : store) any = any || c.count > 0;
    if (!any) store.clear();
    write(id)->store = std::move(store);
    return true;
}

bool Structures::set_used(uint32_t id, int player) {
    const Placed* q = find(id);
    if (!q || !(*table_)[int(q->type)].stores()) return false;
    if (q->used_by != player) write(id)->used_by = player;
    return true;
}

void Structures::stores_near(const float at[3], float r, std::vector<uint32_t>& out) const {
    out.clear();
    std::vector<std::pair<float, uint32_t> > got;
    for (const Placed& q : p_) {
        if (!(*table_)[int(q.type)].stores()) continue;
        const float dx = q.pos[0] - at[0], dy = q.pos[1] - at[1], dz = q.pos[2] - at[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 <= r * r) got.push_back(std::make_pair(d2, q.id));
    }
    std::sort(got.begin(), got.end());
    for (const auto& g : got) out.push_back(g.second);
}

// --- cooking (ADR-017 decision 6) ----------------------------------------------

bool Structures::cook_fire(const Placed& q) const {
    if (int(q.type) >= table_->size()) return false;
    const PieceDef& d = (*table_)[q.type];
    if (!d.cooks()) return false;
    const float r2 = d.cook_fire_m * d.cook_fire_m;
    for (const Placed& f : p_) {
        if (f.id == q.id || f.out || !(*table_)[f.type].fuelled()) continue;
        const float dx = f.pos[0] - q.pos[0], dz = f.pos[2] - q.pos[2];
        if (dx * dx + dz * dz <= r2 && std::fabs(f.pos[1] - q.pos[1]) < 1.5f) return true;
    }
    return false;
}

void Structures::tick_cooking(float dt) {
    if (dt <= 0.0f) return;
    for (Placed& q : p_) {
        const PieceDef& d = (*table_)[q.type];
        if (!d.cooks()) continue;
        bool any = false;
        for (int k = 0; k < Placed::kCookSlots; ++k) any = any || q.cook_rule[k] >= 0;
        // Only a spit with meat on it asks about fires: the rest pay nothing.
        const bool lit = any && cook_fire(q);
        if (lit != q.cook_lit) touched_.note(q.id);      // how far it has got, for whoever counts on from there
        q.cook_lit = lit;
        if (!q.cook_lit) continue;
        for (int k = 0; k < Placed::kCookSlots; ++k)
            if (q.cook_rule[k] >= 0) q.cook_t[k] += dt;
    }
}

int Structures::cook_stage(const Placed& q, int slot) const {
    if (slot < 0 || slot >= Placed::kCookSlots || q.cook_rule[slot] < 0) return -1;
    const PieceDef& d = (*table_)[q.type];
    if (size_t(q.cook_rule[slot]) >= d.cook.size()) return -1;
    const PieceDef::CookRule& r = d.cook[size_t(q.cook_rule[slot])];
    if (q.cook_t[slot] < r.cook_s) return 0;
    if (r.burnt.empty() || q.cook_t[slot] < r.cook_s + r.burn_s) return 1;
    return 2;
}

int Structures::cook_put(uint32_t id, const std::string& raw) {
    const auto it = at_.find(id);
    if (it == at_.end()) return -1;
    Placed& q = *write(id);
    const PieceDef& d = (*table_)[q.type];
    const int rule = d.cook_rule(raw);
    if (rule < 0) return -1;
    for (int k = 0; k < d.cook_slots && k < Placed::kCookSlots; ++k)
        if (q.cook_rule[k] < 0) {
            q.cook_rule[k] = int8_t(rule);
            q.cook_t[k] = 0.0f;
            return k;
        }
    return -1;
}

std::string Structures::cook_take(uint32_t id) {
    const auto it = at_.find(id);
    if (it == at_.end()) return "";
    Placed& q = *write(id);
    const PieceDef& d = (*table_)[q.type];
    for (int k = 0; k < Placed::kCookSlots; ++k) {
        const int st = cook_stage(q, k);
        if (st < 1) continue;
        const PieceDef::CookRule& r = d.cook[size_t(q.cook_rule[k])];
        q.cook_rule[k] = -1;
        q.cook_t[k] = 0.0f;
        return st == 2 ? r.burnt : r.cooked;
    }
    return "";
}

std::vector<std::string> Structures::cook_spill(uint32_t id) {
    std::vector<std::string> out;
    const auto it = at_.find(id);
    if (it == at_.end()) return out;
    Placed& q = *write(id);
    const PieceDef& d = (*table_)[q.type];
    for (int k = 0; k < Placed::kCookSlots; ++k) {
        const int st = cook_stage(q, k);
        if (st < 0) continue;
        const PieceDef::CookRule& r = d.cook[size_t(q.cook_rule[k])];
        out.push_back(st == 0 ? r.raw : (st == 1 ? r.cooked : r.burnt));
        q.cook_rule[k] = -1;
        q.cook_t[k] = 0.0f;
    }
    return out;
}

bool Structures::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // 002 added the fuel's burns_until after `grounded`; 003 what a spit
    // has on it (per slot its RAW item's id, by name, and the seconds it
    // has cooked); 004 a flags byte after it (bit 0: the world's, ADR-022);
    // 005 when rain put it out (bit 1: doused); 006 what is in a chest: how many
    // slots, and each one's item by name ('' empty), count and wear. 001 on still load.
    const char magic[8] = {'B', 'U', 'I', 'L', 'D', '0', '0', '6'};
    std::fwrite(magic, 1, 8, f);
    std::fwrite(&field_id, 8, 1, f);
    const uint32_t n = uint32_t(p_.size());
    std::fwrite(&n, 4, 1, f);
    for (const Placed& q : p_) {
        // By ID, not by index: the piece table may be reordered under a save.
        const std::string& id = (*table_)[q.type].id;
        const uint32_t len = uint32_t(id.size());
        std::fwrite(&len, 4, 1, f);
        std::fwrite(id.data(), 1, len, f);
        std::fwrite(q.pos, 4, 3, f);
        std::fwrite(q.rot, 4, 4, f);
        std::fwrite(&q.health, 4, 1, f);
        std::fwrite(&q.placed_s, 8, 1, f);
        const uint8_t g = q.grounded ? 1 : 0;
        std::fwrite(&g, 1, 1, f);
        std::fwrite(&q.burns_until, 8, 1, f);
        const PieceDef& d = (*table_)[q.type];
        for (int k = 0; k < Placed::kCookSlots; ++k) {
            const bool on = q.cook_rule[k] >= 0 && size_t(q.cook_rule[k]) < d.cook.size();
            const std::string& raw = on ? d.cook[size_t(q.cook_rule[k])].raw : std::string();
            const uint8_t rl = uint8_t(raw.size() < 255 ? raw.size() : 0);
            std::fwrite(&rl, 1, 1, f);
            if (rl) std::fwrite(raw.data(), 1, rl, f);
            std::fwrite(&q.cook_t[k], 4, 1, f);
        }
        const uint8_t flags = uint8_t((q.world ? 1 : 0) | (q.doused ? 2 : 0));
        std::fwrite(&flags, 1, 1, f);
        std::fwrite(&q.doused_at, 8, 1, f);
        const uint8_t slots = uint8_t(q.store.size());
        std::fwrite(&slots, 1, 1, f);
        for (const player::Carried& c : q.store) {
            const uint8_t il = uint8_t(c.count > 0 && c.item.size() < 255 ? c.item.size() : 0);
            std::fwrite(&il, 1, 1, f);
            if (!il) continue;
            const int32_t n_of = c.count;
            std::fwrite(c.item.data(), 1, il, f);
            std::fwrite(&n_of, 4, 1, f);
            std::fwrite(&c.wear, 4, 1, f);
        }
    }
    std::fclose(f);
    return true;
}

bool Structures::load(const char* path, uint64_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("no ") + path; return false; }
    char magic[8] = {};
    uint64_t id = 0;
    uint32_t n = 0;
    const bool v1 = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, "BUILD001", 8) == 0;
    const bool v6 = std::memcmp(magic, "BUILD006", 8) == 0;
    const bool v5 = v6 || std::memcmp(magic, "BUILD005", 8) == 0;
    const bool v4 = v5 || std::memcmp(magic, "BUILD004", 8) == 0;
    const bool v3 = v4 || std::memcmp(magic, "BUILD003", 8) == 0;
    if (!v1 && !v3 && std::memcmp(magic, "BUILD002", 8) != 0) {
        std::fclose(f);
        error = std::string(path) + " is not a structures save";
        return false;
    }
    if (std::fread(&id, 8, 1, f) != 1 || std::fread(&n, 4, 1, f) != 1) {
        std::fclose(f);
        error = std::string(path) + " is truncated";
        return false;
    }
    if (id != field_id) {
        std::fclose(f);
        mismatch = true;
        error = std::string(path) + " belongs to another world";
        return false;
    }
    clear();
    uint32_t whole = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len = 0;
        if (std::fread(&len, 4, 1, f) != 1 || len > 128) break;
        std::string pid(len, '\0');
        if (len && std::fread(&pid[0], 1, len, f) != len) break;
        float pos[3], rot[4], health = 0.0f;
        double placed = 0.0;
        uint8_t g = 0;
        if (std::fread(pos, 4, 3, f) != 3) break;
        if (std::fread(rot, 4, 4, f) != 4) break;
        if (std::fread(&health, 4, 1, f) != 1) break;
        if (std::fread(&placed, 8, 1, f) != 1) break;
        if (std::fread(&g, 1, 1, f) != 1) break;
        double burns = -1.0;
        if (!v1 && std::fread(&burns, 8, 1, f) != 1) break;
        std::string cook_raw[Placed::kCookSlots];
        float cook_t[Placed::kCookSlots] = {0, 0, 0, 0};
        bool cook_ok = true;
        for (int k = 0; v3 && k < Placed::kCookSlots && cook_ok; ++k) {
            uint8_t rl = 0;
            cook_ok = std::fread(&rl, 1, 1, f) == 1;
            if (cook_ok && rl) {
                cook_raw[k].assign(rl, '\0');
                cook_ok = std::fread(&cook_raw[k][0], 1, rl, f) == rl;
            }
            cook_ok = cook_ok && std::fread(&cook_t[k], 4, 1, f) == 1;
        }
        if (!cook_ok) break;
        uint8_t flags = 0;
        if (v4 && std::fread(&flags, 1, 1, f) != 1) break;
        double doused_at = 0.0;
        if (v5 && std::fread(&doused_at, 8, 1, f) != 1) break;
        std::vector<player::Carried> store;
        uint8_t slots = 0;
        bool store_ok = !v6 || std::fread(&slots, 1, 1, f) == 1;
        for (int k = 0; k < int(slots) && store_ok; ++k) {
            player::Carried c;
            uint8_t il = 0;
            store_ok = std::fread(&il, 1, 1, f) == 1;
            if (store_ok && il) {
                int32_t n_of = 0;
                c.item.assign(il, '\0');
                store_ok = std::fread(&c.item[0], 1, il, f) == il && std::fread(&n_of, 4, 1, f) == 1 && std::fread(&c.wear, 4, 1, f) == 1;
                c.count = n_of;
            }
            store.push_back(c);
        }
        if (!store_ok) break;
        ++whole;
        const int type = table_->find(pid);
        if (type < 0) continue;      // a piece the table no longer has
        const uint32_t made = place(type, pos, rot, placed);
        if (!made) continue;
        std::unordered_map<uint32_t, size_t>::iterator it = at_.find(made);
        if (it != at_.end()) {
            p_[it->second].health = health;
            p_[it->second].grounded = g != 0;
            // A pre-fuel save keeps the fuel `place` gave it from when it
            // was placed; tick_fuel sets `out` on the next frame.
            if (burns >= 0.0) p_[it->second].burns_until = burns;
            // What was on a spit, by its raw item: a rule the table no
            // longer has leaves the slot empty.
            const PieceDef& d = (*table_)[type];
            for (int k = 0; k < Placed::kCookSlots; ++k) {
                const int rule = cook_raw[k].empty() ? -1 : d.cook_rule(cook_raw[k]);
                p_[it->second].cook_rule[k] = int8_t(rule);
                p_[it->second].cook_t[k] = rule >= 0 ? cook_t[k] : 0.0f;
            }
            p_[it->second].world = (flags & 1) != 0;
            p_[it->second].doused = (flags & 2) != 0;
            p_[it->second].doused_at = doused_at;
            if (p_[it->second].doused) p_[it->second].out = true;
            // A row that has fewer slots now: what was past them is gone.
            if (int(store.size()) > d.store_slots) store.resize(size_t(d.store_slots));
            p_[it->second].store = std::move(store);
        }
    }
    std::fclose(f);
    // What there was of it stands; but it is not to be taken for all there was.
    if (whole < n) error = std::string(path) + " is truncated: " + std::to_string(whole) + " pieces of " + std::to_string(n);
    return whole == n;
}

}  // namespace build
}  // namespace engine
