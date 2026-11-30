#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/structures.h"
#include "engine/physics/physics_world.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {
namespace build {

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

void Structures::dirty_at(const float p[3]) {
    int c[3];
    cell_of(p, c);
    cells_[key_of(c[0], c[1], c[2])].dirty = true;
}

uint32_t Structures::place(int type, const float pos[3], const float rot[4], double game_s,
                           bool grounded) {
    if (!table_ || !table_->valid(type)) return 0;
    Placed q;
    q.id = next_id_++;
    q.type = uint16_t(type);
    for (int k = 0; k < 3; ++k) q.pos[k] = pos[k];
    for (int k = 0; k < 4; ++k) q.rot[k] = rot[k];
    q.health = (*table_)[type].health;
    q.placed_s = game_s;
    // Its contacts, recorded now and read by nobody: the connection graph
    // decision 11 reserves. Cheap here, a save migration later.
    touching(type, pos, rot, q.contacts);
    float lo[3], hi[3];
    box_world(q, lo, hi);
    // WHETHER IT STANDS ON THE GROUND. This was hard-coded false with a
    // comment saying the caller would set it, and no caller could: the
    // only setter was the save's loader, so every structure ever written
    // recorded `grounded = false` for every piece. Decision 11 records
    // the graph from the first commit precisely so that adding the rule
    // later is not a save migration -- and a third of the graph being a
    // constant would have defeated that quietly, since the saves would
    // all have been wrong rather than missing.
    q.grounded = grounded;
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
    ++gen_;
    return q.id;
}

const Placed* Structures::find(uint32_t id) const {
    std::unordered_map<uint32_t, size_t>::const_iterator it = at_.find(id);
    return it == at_.end() ? nullptr : &p_[it->second];
}

bool Structures::remove(uint32_t id) {
    std::unordered_map<uint32_t, size_t>::iterator it = at_.find(id);
    if (it == at_.end()) return false;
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
    std::unordered_map<uint32_t, size_t>::iterator it = at_.find(id);
    if (it == at_.end()) return false;
    Placed& q = p_[it->second];
    q.health -= hp;
    if (q.health > 0.0f) return false;
    remove(id);
    return true;
}

void Structures::clear() {
    if (physics_)
        for (std::unordered_map<uint64_t, Cell>::iterator it = cells_.begin(); it != cells_.end(); ++it)
            if (it->second.body) physics_->remove_body(it->second.body);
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

void Structures::update(const float player[3]) {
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
        const float dx = mid[0] - player[0], dy = mid[1] - player[1], dz = mid[2] - player[2];
        // Not `near`: windows.h defines it as a macro, which turns this
        // into `const bool  = ...` and the error into a riddle.
        const bool close_by = dx * dx + dy * dy + dz * dz < r2;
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

bool Structures::solid_cell(int cx, int cy, int cz) const {
    // The 1 m voxel's box, and a piece inflated to at least one cell across
    // its thinnest axis. A wall panel is 12 cm thick and may be turned off
    // axis, so testing whether the voxel's CENTRE is inside the hull misses
    // it entirely and the hut voxelises as nothing at all -- the navmesh's
    // own lesson, fixed the same way.
    const float lo[3] = {float(cx), float(cy), float(cz)};
    const float hi[3] = {float(cx) + 1.0f, float(cy) + 1.0f, float(cz) + 1.0f};
    for (const Placed& q : p_) {
        float blo[3], bhi[3];
        box_world(q, blo, bhi);
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k) {
            float a = blo[k], b = bhi[k];
            if (b - a < 1.0f) {                 // thinner than the lattice: inflate it
                const float m = 0.5f * (a + b);
                a = m - 0.5f;
                b = m + 0.5f;
            }
            if (hi[k] < a || lo[k] > b) hit = false;
        }
        if (hit) return true;
    }
    return false;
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
        if (ad < bestd || d.station.level > level) {
            bestd = ad;
            level = d.station.level;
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
                if (d.station.level > out[i].second) out[i].second = d.station.level;
            }
        if (!had) out.push_back(std::make_pair(d.station.name, d.station.level));
    }
}

bool Structures::aim(const float eye[3], const float dir[3], const float hand[3], float reach,
                     uint32_t& out, float& dist) const {
    // Slab test against each piece's world box. The reach is from the
    // HAND and the ray is not capped by it: in third person the camera is
    // metres behind the player (the drops' own lesson).
    bool found = false;
    float best = 1e30f;
    for (const Placed& q : p_) {
        float lo[3], hi[3];
        box_world(q, lo, hi);
        const float mid[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])};
        const float hx = mid[0] - hand[0], hy = mid[1] - hand[1], hz = mid[2] - hand[2];
        if (hx * hx + hy * hy + hz * hz > (reach + 1.5f) * (reach + 1.5f)) continue;
        float t0 = 0.0f, t1 = 1e30f;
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
        // The hit itself has to be within reach of the hand.
        const float h[3] = {eye[0] + dir[0] * t0 - hand[0], eye[1] + dir[1] * t0 - hand[1],
                            eye[2] + dir[2] * t0 - hand[2]};
        if (h[0] * h[0] + h[1] * h[1] + h[2] * h[2] > reach * reach) continue;
        best = t0;
        out = q.id;
        dist = t0;
        found = true;
    }
    return found;
}

bool Structures::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    const char magic[8] = {'B', 'U', 'I', 'L', 'D', '0', '0', '1'};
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
    if (std::fread(magic, 1, 8, f) != 8 || std::memcmp(magic, "BUILD001", 8) != 0) {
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
        const int type = table_->find(pid);
        if (type < 0) continue;      // a piece the table no longer has
        const uint32_t made = place(type, pos, rot, placed);
        if (!made) continue;
        std::unordered_map<uint32_t, size_t>::iterator it = at_.find(made);
        if (it != at_.end()) {
            p_[it->second].health = health;
            p_[it->second].grounded = g != 0;
        }
    }
    std::fclose(f);
    return true;
}

}  // namespace build
}  // namespace engine
