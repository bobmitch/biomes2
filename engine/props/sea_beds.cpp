#include "engine/props/sea_beds.h"
#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <stdexcept>

namespace engine {

namespace {

uint32_t roll(int i, int j, uint32_t seed, uint32_t n) {
    uint32_t h = uint32_t(i) * 0x8DA6B343u ^ uint32_t(j) * 0xD8163841u ^ seed ^ n * 0xCB1AB31Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float unit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }

// Derived from layer 10's seed, and not a worldgen feature id of its own.
uint32_t seed_of(const worldgen::SeedWorld& w, int sea) { return w.s_forage ^ 0x5EABED01u ^ uint32_t(sea + 1) * 0x9E3779B1u; }

float height(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& t, float x, float z) {
    return worldgen::terrain_height(w, wp, t, x, z, std::sqrt(x * x + z * z) / wp.radius);
}

}  // namespace

void load_sea_species(const char* path, std::vector<SeaSpecies>& out) {
    out.clear();
    const jsonlite::Value root = jsonlite::parse_file(path);
    if (!root.has("sea_forage")) return;
    for (const jsonlite::Value& e : root.at("sea_forage").array("species")) {
        SeaSpecies s;
        s.name = e.string("name");
        const std::string at = "sea_forage " + s.name;
        auto two = [&](const char* k, float* v) {
            const jsonlite::Array& a = e.array(k);
            if (a.size() != 2) throw std::runtime_error(at + "." + k + " wants two numbers");
            v[0] = float(a[0].num); v[1] = float(a[1].num);
        };
        float n[2];
        s.cell = float(e.number("cell"));
        s.chance = float(e.number("chance"));
        two("plants", n);
        s.plants_min = int(n[0]); s.plants_max = int(n[1]);
        s.patch_radius = float(e.number("patch_radius"));
        s.spacing = float(e.number("spacing"));
        two("depth_m", s.depth);
        s.max_slope = float(e.number("max_slope"));
        // The id holds 4 plants and 13 bits of cell either way (worldgen::forage_id).
        if (!(s.cell >= 8.0f && s.chance > 0.0f && s.chance <= 1.0f && s.plants_min >= 1 && s.plants_min <= s.plants_max &&
              s.plants_max <= 4 && s.patch_radius >= 0.0f && 2.0f * s.patch_radius < 0.5f * s.cell && s.max_slope > 0.0f &&
              s.depth[0] > 0.0f && s.depth[1] > s.depth[0]))
            throw std::runtime_error(at + " needs cell >= 8, chance (0, 1], 1 <= plants <= 4, patch_radius under a quarter cell, "
                                          "max_slope > 0, depth_m [least, most]");
        for (const SeaSpecies& o : out) if (o.name == s.name) throw std::runtime_error(at + " twice");
        out.push_back(s);
    }
}

bool sea_floor(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
               float x, float z, float h, float& y) {
    auto rock = [&](float q) { return worldgen::terrain_density(w, wp, table, x, q, z) > 0.0f; };
    y = h;
    if (rock(y + 0.08f) || !rock(y - 0.08f)) {
        float a = y + 7.0f, b = a;
        if (rock(a)) return false;
        bool hit = false;
        for (int s = 0; s < 18 && !hit; ++s) { a = b; b -= 0.8f; hit = rock(b); }
        if (!hit) return false;
        for (int s = 0; s < 7; ++s) { const float m = 0.5f * (a + b); (rock(m) ? b : a) = m; }
        y = b;
    }
    return !rock(y + 1.8f);
}

bool sea_bed_at(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
                const SeaSpecies& sp, int sea, int i, int j, float& x, float& z) {
    const uint32_t sd = seed_of(w, sea);
    if (unit(roll(i, j, sd, 0)) >= sp.chance) return false;
    // Inside the middle 60% of the cell: a bed never reaches its neighbour's.
    x = (float(i) + 0.2f + 0.6f * unit(roll(i, j, sd, 1))) * sp.cell;
    z = (float(j) + 0.2f + 0.6f * unit(roll(i, j, sd, 2))) * sp.cell;
    if (x * x + z * z > wp.radius * wp.radius) return false;
    const float deep = table.sea_level - height(w, wp, table, x, z);
    if (deep < sp.depth[0] || deep > sp.depth[1]) return false;
    const float e = sp.patch_radius + 1.0f;
    const float hx = height(w, wp, table, x + e, z) - height(w, wp, table, x - e, z);
    const float hz = height(w, wp, table, x, z + e) - height(w, wp, table, x, z - e);
    if (std::sqrt(hx * hx + hz * hz) > sp.max_slope * 2.0f * e) return false;
    return !worldgen::ground_claimed(w, table, x, z, sp.patch_radius);
}

void sea_bed_plants(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp, const worldgen::ArchetypeTable& table,
                    const SeaSpecies& sp, int sea, int species, int i, int j, std::vector<worldgen::ForageInstance>& out) {
    float cx, cz;
    if (!sea_bed_at(w, wp, table, sp, sea, i, j, cx, cz)) return;
    const uint32_t sd = seed_of(w, sea);
    const int want = sp.plants_min + int(unit(roll(i, j, sd, 3)) * float(sp.plants_max - sp.plants_min + 1));
    float px[4], pz[4];
    int placed = 0;
    for (int p = 0; p < want && p < 4; ++p) {
        const uint32_t kp = 16u + uint32_t(p) * 32u;
        float x = cx, z = cz, y = 0.0f;
        bool ok = false;
        for (uint32_t t = 0; t < 8 && !ok; ++t) {
            const float dx = 2.0f * unit(roll(i, j, sd, kp + 2 * t)) - 1.0f, dz = 2.0f * unit(roll(i, j, sd, kp + 2 * t + 1)) - 1.0f;
            if (dx * dx + dz * dz > 1.0f) continue;
            x = cx + dx * sp.patch_radius;
            z = cz + dz * sp.patch_radius;
            ok = true;
            for (int q = 0; q < placed && ok; ++q) ok = (x - px[q]) * (x - px[q]) + (z - pz[q]) * (z - pz[q]) >= sp.spacing * sp.spacing;
            ok = ok && sea_floor(w, wp, table, x, z, height(w, wp, table, x, z), y);
            // The bed's middle is at a depth it keeps to, and so is each in it.
            ok = ok && table.sea_level - y >= sp.depth[0] && table.sea_level - y <= sp.depth[1];
        }
        if (!ok) continue;
        worldgen::ForageInstance f;
        f.x = x; f.y = y; f.z = z;
        f.yaw01 = unit(roll(i, j, sd, kp + 20));
        f.size01 = unit(roll(i, j, sd, kp + 21));
        f.id = worldgen::forage_id(sea_id_species(sea), p, i, j);
        f.species = uint16_t(species);
        f.plant = uint8_t(p);
        f.variant = uint8_t(roll(i, j, sd, kp + 22) & 0xFFu);
        out.push_back(f);
        px[placed] = x; pz[placed] = z;
        ++placed;
    }
}

}  // namespace engine
