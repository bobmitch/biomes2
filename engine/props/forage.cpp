#include "engine/props/forage.h"
#include "engine/world/background.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace engine {

namespace {

const double kDay = 86400.0;

uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

}  // namespace

Forage::Forage() {}
Forage::~Forage() { shutdown(); }

bool Forage::load_config(const char* path, std::string& error) {
    species_.clear();
    sea_.clear();
    land_ = 0;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        // What one is to the player, for layer 10's and the sea floor's alike.
        auto read = [&](const jsonlite::Value& e, bool wet) {
            Species s;
            s.name = e.string("name");
            s.item = e.has("item") ? e.string("item") : s.name;
            if (e.has("yield")) {
                const jsonlite::Array& y = e.array("yield");
                if (y.size() != 2) throw std::runtime_error(s.name + ".yield wants [min, max]");
                s.yield_min = std::max(1, int(y[0].num));
                s.yield_max = std::max(s.yield_min, int(y[1].num));
            }
            if (e.has("regrow_days")) s.regrow_days = float(e.number("regrow_days"));
            if (e.has("form")) {
                const std::string f = e.string("form");
                if (f == "plant") s.form = Form::Plant;
                else if (f == "sapling") s.form = Form::Sapling;
                else if (f == "branch") s.form = Form::Branch;
                else if (f == "stone") s.form = Form::Stone;
                else if (f == "sponge") s.form = Form::Sponge;
                else throw std::runtime_error(s.name + ".form is plant, sapling, branch, stone or sponge, not " + f);
            }
            if (wet != (s.form == Form::Sponge))
                throw std::runtime_error(s.name + (wet ? ": what grows on the sea floor is a sponge" : ": a sponge belongs in sea_forage"));
            if (e.has("strikes")) s.strikes = int(e.number("strikes"));
            // A sapling is struck and nothing else is: a struck plant picked
            // with E would be two ways to empty one thing.
            if ((s.form == Form::Sapling) != (s.strikes > 0))
                throw std::runtime_error(s.name + ": a sapling needs strikes >= 1, and only a sapling may have them");
            if (s.strikes > 32) throw std::runtime_error(s.name + ".strikes is at most 32");
            if (e.has("look")) {
                const jsonlite::Value& l = e.at("look");
                if (l.has("size")) s.size = float(l.number("size"));
                auto col = [&](const char* k, float* out) {
                    if (!l.has(k)) return;
                    const jsonlite::Array& c = l.array(k);
                    if (c.size() != 3) throw std::runtime_error(s.name + ".look." + k + " wants three numbers");
                    for (int q = 0; q < 3; ++q) out[q] = float(c[size_t(q)].num);
                };
                col("leaf", s.leaf);
                col("berry", s.berry);
                col("flower", s.flower);
                col("bark", s.bark);
                col("stone", s.stone);
                col("sponge", s.sponge);
            }
            species_.push_back(s);
        };
        if (root.has("forage"))
            for (const jsonlite::Value& e : root.at("forage").array("species")) read(e, false);
        land_ = int(species_.size());
        load_sea_species(path, sea_);
        if (!sea_.empty())
            for (const jsonlite::Value& e : root.at("sea_forage").array("species")) read(e, true);
        // Sixteen kinds to an id's four bits, one lot counted from each end.
        if (species_.size() > 16) throw std::runtime_error("more than 16 species, land and sea together");
    } catch (const std::exception& e) {
        error = std::string("archetypes.json forage: ") + e.what();
        return false;
    }
    return true;
}

// A strawberry-like plant, about 0.6 m across at scale 1, its foot at the
// origin: a rosette of trifoliate leaves on arching stalks (kLeaves), berries
// hanging at the rim with their green calyx (kBerries), and white flowers on
// stalks in their place while the plant grows back (kFlowers). Every index
// absolute (CLAUDE.md: SV_VertexID and the base vertex). Normals of flat
// pieces point up; the pixel shader turns them to the eye.
bool Forage::init(const char* archetypes_path, std::string& error) {
    if (!load_config(archetypes_path, error)) return false;
    ready_ = !species_.empty();   // nothing to forage: not ready, nothing drawn
    return true;
}

void Forage::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (std::thread& t : threads_) t.join();
    threads_.clear();
}

void Forage::set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp,
                       const worldgen::ArchetypeTable* table) {
    shutdown();
    world_ = w;
    wp_ = wp;
    table_ = table;
    tiles_.clear();
    plants_.clear();
    forget_picks();
    queue_.clear();
    done_.clear();
    in_flight_.clear();
    round_ = StreamSet();
    stop_ = false;
    if (world_ && table_ && !species_.empty())
        threads_.push_back(std::thread(&Forage::worker, this));
}

void Forage::worker() {
    background::begin();
    for (;;) {
        TileKey k;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            k = queue_.front();
            queue_.pop_front();
            in_flight_.insert(k);
        }
        std::vector<worldgen::ForageInstance> out;
        // Each species' cells whose ORIGIN lies in the tile: one tile owns each.
        const float x0 = k.x * kTileM, x1 = x0 + kTileM, z0 = k.z * kTileM, z1 = z0 + kTileM;
        for (size_t s = 0; table_->forage.present && s < table_->forage.species.size(); ++s) {
            const float c = table_->forage.species[s].cell;
            const int i0 = int(std::ceil(x0 / c)), i1 = int(std::ceil(x1 / c));
            const int j0 = int(std::ceil(z0 / c)), j1 = int(std::ceil(z1 / c));
            if (i1 > i0 && j1 > j0) worldgen::forage_in_cells(*world_, *wp_, *table_, int(s), i0, j0, i1, j1, out);
        }
        for (size_t s = 0; s < sea_.size(); ++s) {
            const float c = sea_[s].cell;
            for (int j = int(std::ceil(z0 / c)); j < int(std::ceil(z1 / c)); ++j)
                for (int i = int(std::ceil(x0 / c)); i < int(std::ceil(x1 / c)); ++i)
                    sea_bed_plants(*world_, *wp_, *table_, sea_[s], int(s), sea_species(int(s)), i, j, out);
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_.erase(k);
            done_.push_back(std::make_pair(k, std::move(out)));
        }
    }
}

bool Forage::update(const std::vector<StreamAt>& at, bool settle, const BoxFn& on_new) {
    if (threads_.empty()) return false;
    bool changed = false;
    for (int pass = 0; pass < 4000; ++pass) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& d : done_) {
                if (on_new) {
                    for (const worldgen::ForageInstance& f : d.second) {
                        const float lo[3] = {f.x - 1.0f, f.y - 2.0f, f.z - 1.0f};
                        const float hi[3] = {f.x + 1.0f, f.y + 2.0f, f.z + 1.0f};
                        on_new(lo, hi);
                    }
                }
                tiles_[d.first] = std::move(d.second);
                changed = true;
            }
            done_.clear();
        }
        if (round_.moved(at, kTileM)) {
            const std::vector<std::pair<int, int> > want =
                StreamSet::wanted(at, kTileM, [this](int i, int j) { return tiles_.count(TileKey{i, j}) != 0; });
            {
                std::lock_guard<std::mutex> lk(mu_);
                queue_.clear();
                for (const std::pair<int, int>& w : want) {
                    const TileKey k = {w.first, w.second};
                    if (!in_flight_.count(k)) queue_.push_back(k);
                }
            }
            cv_.notify_all();
            for (auto it = tiles_.begin(); it != tiles_.end();) {
                if (StreamSet::left_behind(at, kTileM, it->first.x, it->first.z)) {
                    it = tiles_.erase(it);
                    changed = true;
                } else {
                    ++it;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            settled_ = queue_.empty() && in_flight_.empty() && done_.empty();
        }
        if (!settle || settled_) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (changed) rebuild();
    return changed;
}

void Forage::rebuild() {
    plants_.clear();
    for (const auto& t : tiles_) plants_.insert(plants_.end(), t.second.begin(), t.second.end());
}

float Forage::scale_of(const worldgen::ForageInstance& f) const {
    const float s = f.species < species_.size() ? species_[f.species].size : 0.6f;
    return (0.85f + 0.35f * f.size01) * s / 0.6f;
}

// Where E aims on a plant: a strawberry's leaves, a branch lying on the
// ground, a sapling's stem at about its middle.
float Forage::pick_height(const worldgen::ForageInstance& f) const {
    switch (form_of(f)) {
    case Form::Branch: return 0.012f * scale_of(f);
    case Form::Stone: return 0.08f * scale_of(f);
    case Form::Sapling: return 0.3f * scale_of(f);
    case Form::Sponge: return 0.18f * scale_of(f);
    default: return 0.12f * scale_of(f);
    }
}

int Forage::species_of(uint32_t id) const {
    const int k = int(id >> 28);
    if (k < land_) return k;
    const int sea = sea_id_species(k);          // its own inverse
    return sea >= 0 && sea < int(sea_.size()) ? land_ + sea : -1;
}

bool Forage::cell_of(uint32_t id, float at[2]) const {
    const int s = species_of(id);
    if (s < 0 || !table_ || (s < land_ && size_t(s) >= table_->forage.species.size())) return false;
    const float c = s < land_ ? table_->forage.species[size_t(s)].cell : sea_[size_t(s - land_)].cell;
    at[0] = (float(int((id >> 13) & 0x1FFF) - 4096) + 0.5f) * c;
    at[1] = (float(int(id & 0x1FFF) - 4096) + 0.5f) * c;
    return true;
}

bool Forage::ripe(uint32_t id, double now) const {
    const auto it = picked_.find(id);
    if (it == picked_.end()) return true;
    const int s = species_of(id);
    const float days = s >= 0 ? species_[size_t(s)].regrow_days : 3.0f;
    if (days <= 0.0f) return false;   // used up for good
    return now - it->second >= double(days) * kDay;
}

double Forage::ripe_at(uint32_t id) const {
    const auto it = picked_.find(id);
    if (it == picked_.end()) return 0.0;
    const int s = species_of(id);
    const float days = s >= 0 ? species_[size_t(s)].regrow_days : 3.0f;
    if (days <= 0.0f) return 1.0e300;
    return it->second + double(days) * kDay;
}

bool Forage::aim(const float eye[3], const float dir[3], const float hand[3], float reach, float occluder,
                 double now, Hit& out) const {
    float best = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        const float c[3] = {f.x, f.y + pick_height(f), f.z};
        float hand2 = 0.0f;
        for (int k = 0; k < 3; ++k) hand2 += (c[k] - hand[k]) * (c[k] - hand[k]);
        if (hand2 > reach * reach) continue;
        const float t = (c[0] - eye[0]) * dir[0] + (c[1] - eye[1]) * dir[1] + (c[2] - eye[2]) * dir[2];
        // The plant sits on the ground the ray meets: allow a little past it.
        if (t <= 0.0f || t > occluder + 0.5f) continue;
        float perp2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float q = c[k] - (eye[k] + dir[k] * t);
            perp2 += q * q;
        }
        // A sapling is struck, never picked (aim_strike).
        if (form_of(f) == Form::Sapling) continue;
        const float tol = (form_of(f) == Form::Branch ? 0.22f : form_of(f) == Form::Stone || form_of(f) == Form::Sponge ? 0.36f : 0.32f) * scale_of(f);
        if (perp2 > tol * tol) continue;
        if (!ripe(f.id, now)) continue;
        const float score = t + 3.0f * std::sqrt(perp2);
        if (score < best) {
            best = score;
            out.id = f.id;
            out.species = f.species;
            out.pos[0] = c[0]; out.pos[1] = c[1]; out.pos[2] = c[2];
            out.dist = t;
        }
    }
    return best < 1e29f;
}

int Forage::pick(uint32_t id, double now) {
    if (!ripe(id, now)) return 0;
    for (const worldgen::ForageInstance& f : plants_) {
        if (f.id != id) continue;
        if (f.species >= species_.size()) return 0;
        const Species& s = species_[f.species];
        if (s.strikes > 0) return 0;
        picked_[id] = now;
        touched_.note(id);
        const int span = s.yield_max - s.yield_min + 1;
        return s.yield_min + int(mix64(uint64_t(id) * 0x9E37ull) % uint64_t(span));
    }
    return 0;
}

bool Forage::aim_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                        float occluder, double now, Hit& out) const {
    float best = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        if (form_of(f) != Form::Sapling || !ripe(f.id, now)) continue;
        const float sc = scale_of(f);
        const float h = 0.6f * sc;
        // Quick reject: the stem's foot is further than the reach plus its height.
        const float fx = f.x - hand[0], fz = f.z - hand[2];
        if (fx * fx + fz * fz > (reach + 0.5f) * (reach + 0.5f)) continue;
        // The ray against the stem, a vertical segment from the foot to the
        // crown: the closest approach between the two lines, the ray's
        // parameter clamped to [0, occluder + 0.5] and the stem's to [0, h].
        const float w0[3] = {eye[0] - f.x, eye[1] - f.y, eye[2] - f.z};
        const float b = dir[1];                     // dir . up
        const float d = w0[0] * dir[0] + w0[1] * dir[1] + w0[2] * dir[2];
        const float e = w0[1];                      // w0 . up
        const float den = 1.0f - b * b;
        // Unclamped, the stem's height nearest the ray; clamped to the stem,
        // the ray's point nearest that height, clamped to the ray; and the
        // stem's height nearest THAT, which settles it for a segment and a ray.
        float y = den > 1e-6f ? (e - b * d) / den : 0.5f * h;
        y = std::max(0.0f, std::min(h, y));
        float t = std::max(0.0f, std::min(occluder + 0.5f, y * b - d));
        y = std::max(0.0f, std::min(h, e + b * t));
        const float px = eye[0] + dir[0] * t - f.x, py = eye[1] + dir[1] * t - (f.y + y), pz = eye[2] + dir[2] * t - f.z;
        const float perp = std::sqrt(px * px + py * py + pz * pz);
        // The crown is wide and the stem thin: more forgiving up in the leaves.
        const float tol = (0.06f + 0.2f * (y / h)) * sc;
        if (perp > tol) continue;
        const float hx = f.x - hand[0], hy = f.y + y - hand[1], hz = f.z - hand[2];
        if (hx * hx + hy * hy + hz * hz > reach * reach) continue;
        const float score = t + 3.0f * perp;
        if (score < best) {
            best = score;
            out.id = f.id;
            out.species = f.species;
            out.pos[0] = f.x; out.pos[1] = f.y + y; out.pos[2] = f.z;
            out.dist = t;
        }
    }
    return best < 1e29f;
}

void Forage::strike_shapes(const float p[3], float radius, double now, std::vector<StrikeShape>& out) const {
    for (const worldgen::ForageInstance& f : plants_) {
        if (form_of(f) != Form::Sapling || !ripe(f.id, now)) continue;
        const float fx = f.x - p[0], fz = f.z - p[2];
        if (fx * fx + fz * fz > (radius + 0.5f) * (radius + 0.5f)) continue;
        const float sc = scale_of(f);
        StrikeShape s;
        s.id = f.id;
        s.species = f.species;
        s.foot[0] = f.x; s.foot[1] = f.y; s.foot[2] = f.z;
        s.height = 0.6f * sc;          // aim_strike's stem
        s.stem_r = 0.06f * sc;         // ... and its tolerance, thin at the foot
        s.crown_r = 0.2f * sc;         // ... and wide up in the leaves
        out.push_back(s);
    }
}

void Forage::knock(uint32_t id, float push_x, float push_z) {
    const float l = std::sqrt(push_x * push_x + push_z * push_z);
    if (knocks_.size() >= kMaxKnocks) knocks_.erase(knocks_.begin());   // nobody is drawing them
    knocks_.push_back(Knock{id, l > 1e-4f ? push_x / l : 1.0f, l > 1e-4f ? push_z / l : 0.0f});
}
Forage::Strike Forage::strike(uint32_t id, double now, float push_x, float push_z) {
    Strike r;
    if (!ripe(id, now)) return r;
    knock(id, push_x, push_z);
    for (const worldgen::ForageInstance& f : plants_) {
        if (f.id != id) continue;
        if (f.species >= species_.size()) return r;
        const Species& s = species_[f.species];
        if (s.strikes <= 0) return r;
        int& n = struck_[id];
        ++n;
        touched_.note(id);
        r.blows = n;
        r.strikes = s.strikes;
        const int span = s.yield_max - s.yield_min + 1;
        r.gives = s.yield_min + int(mix64(uint64_t(id) * 0x9E37ull + uint64_t(n)) % uint64_t(span));
        r.pos[0] = f.x; r.pos[1] = f.y; r.pos[2] = f.z;
        r.height = 0.6f * scale_of(f);
        if (n >= s.strikes) {
            struck_.erase(id);
            picked_[id] = now;
            r.gone = true;
        }
        return r;
    }
    return r;
}

bool Forage::done(uint32_t id, Done& d) const {
    d = Done();
    const auto p = picked_.find(id);
    if (p != picked_.end()) { d.picked = true; d.when = p->second; }
    d.blows = blows_taken(id);
    return d.picked || d.blows > 0;
}
void Forage::put(uint32_t id, const Done& d) {
    if (d.picked) picked_[id] = d.when; else picked_.erase(id);
    if (d.blows > 0) struck_[id] = d.blows; else struck_.erase(id);
    touched_.note(id);
}
void Forage::all_done(std::vector<uint64_t>& ids) const {
    for (const auto& p : picked_) ids.push_back(p.first);
    for (const auto& s : struck_) if (!picked_.count(s.first)) ids.push_back(s.first);
}

int Forage::blows_taken(uint32_t id) const {
    const auto it = struck_.find(id);
    return it == struck_.end() ? 0 : it->second;
}

void Forage::clear_tops(int sx0, int sz0, float* tops) const {
    const float x0 = float(sx0) * 0.5f, z0 = float(sz0) * 0.5f;
    const float r = kClearRadius + 0.25f;
    for (const worldgen::ForageInstance& f : plants_) {
        // The grass kept off a plant's foot goes with its size; a sapling
        // only at its stem, a branch along its length.
        const Form fm = form_of(f);
        const float k = fm == Form::Sapling ? 0.12f : fm == Form::Branch ? 0.34f : fm == Form::Stone ? 1.3f : r;
        const float rr = k * scale_of(f);
        if (f.x < x0 - rr || f.x > x0 + 16.0f + rr || f.z < z0 - rr || f.z > z0 + 16.0f + rr) continue;
        const int hx0 = std::max(0, int(std::floor((f.x - rr - x0) * 2.0f)));
        const int hx1 = std::min(31, int(std::floor((f.x + rr - x0) * 2.0f)));
        const int hz0 = std::max(0, int(std::floor((f.z - rr - z0) * 2.0f)));
        const int hz1 = std::min(31, int(std::floor((f.z + rr - z0) * 2.0f)));
        for (int hz = hz0; hz <= hz1; ++hz)
            for (int hx = hx0; hx <= hx1; ++hx) {
                const float cx = x0 + (float(hx) + 0.5f) * 0.5f - f.x, cz = z0 + (float(hz) + 0.5f) * 0.5f - f.z;
                if (cx * cx + cz * cz <= rr * rr) tops[hz * 32 + hx] = 1.0e30f;
            }
    }
}

bool Forage::nearest(const float p[3], bool ripe_only, double now, worldgen::ForageInstance& out) const {
    float bd = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        if (ripe_only && !ripe(f.id, now)) continue;
        const float dx = f.x - p[0], dz = f.z - p[2];
        const float d = dx * dx + dz * dz;
        if (d < bd) { bd = d; out = f; }
    }
    return bd < 1e29f;
}

bool Forage::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // FRG2: the picks, then the saplings struck but not yet stripped.
    const char magic[4] = {'F', 'R', 'G', '2'};
    const uint32_t n = uint32_t(picked_.size());
    std::fwrite(magic, 1, 4, f);
    std::fwrite(&field_id, 8, 1, f);
    std::fwrite(&n, 4, 1, f);
    for (const auto& p : picked_) {
        std::fwrite(&p.first, 4, 1, f);
        std::fwrite(&p.second, 8, 1, f);
    }
    const uint32_t ns = uint32_t(struck_.size());
    std::fwrite(&ns, 4, 1, f);
    for (const auto& p : struck_) {
        const int32_t blows = p.second;
        std::fwrite(&p.first, 4, 1, f);
        std::fwrite(&blows, 4, 1, f);
    }
    std::fclose(f);
    return true;
}

bool Forage::load(const char* path, uint64_t field_id, std::string& error) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("no ") + path; return false; }
    char magic[4] = {};
    uint64_t fid = 0;
    uint32_t n = 0;
    bool ok = std::fread(magic, 1, 4, f) == 4 &&
              (std::memcmp(magic, "FRG1", 4) == 0 || std::memcmp(magic, "FRG2", 4) == 0) &&
              std::fread(&fid, 8, 1, f) == 1 && std::fread(&n, 4, 1, f) == 1;
    const bool v2 = ok && magic[3] == '2';
    if (ok && fid != field_id) {
        error = std::string(path) + " is another world's";
        ok = false;
    }
    if (ok) {
        touched_.everything();
        picked_.clear();
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t id = 0;
            double t = 0.0;
            if (std::fread(&id, 4, 1, f) != 1 || std::fread(&t, 8, 1, f) != 1) { ok = false; break; }
            picked_[id] = t;
        }
        struck_.clear();
        uint32_t ns = 0;
        if (v2 && std::fread(&ns, 4, 1, f) != 1) ok = false;
        if (v2 && ok) {
            for (uint32_t i = 0; i < ns; ++i) {
                uint32_t id = 0;
                int32_t blows = 0;
                if (std::fread(&id, 4, 1, f) != 1 || std::fread(&blows, 4, 1, f) != 1) { ok = false; break; }
                struck_[id] = blows;
            }
        }
        if (!ok) error = std::string(path) + " is truncated";
    } else if (error.empty()) {
        error = std::string(path) + " is not a forage save";
    }
    std::fclose(f);
    return ok;
}

}  // namespace engine
