#include "engine/world/seed_ground.h"

#include "worldgen/generator_version.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace engine {

bool SeedGround::diag_no_overhang = false;
uint64_t SeedGround::world_seed = 0;

uint32_t SeedGround::field_id_for(uint64_t seed) {
    uint64_t h = 1469598103934665603ull;
    const uint64_t parts[2] = {static_cast<uint64_t>(worldgen::kGeneratorVersion), seed};
    for (int i = 0; i < 2; ++i) {
        h ^= parts[i];
        h *= 1099511628211ull;
    }
    return static_cast<uint32_t>(h ^ (h >> 32));
}

bool SeedGround::build(uint64_t seed, std::string& error) {
    // Throws on a malformed table, naming every violated invariant at once.
    try {
        table_ = worldgen::load_archetypes("worldgen/data/archetypes.json");
    } catch (const std::exception& e) {
        error = std::string("archetypes.json: ") + e.what();
        return false;
    }
    if (table_.size() == 0) {
        error = "could not read worldgen/data/archetypes.json "
                "(is the working directory the repository root?)";
        return false;
    }
    // M2 made the version a compile-time constant in worldgen's own header,
    // so there is nothing to read and nothing that can fail. Before that this
    // parsed golden.json at startup, which put a JSON parse and a file open on
    // the path between the engine and its own world.
    field_id_ = field_id_for(seed);

    // PROTOTYPE: BIOMES_L0="key=value,..." sets the layer 0 prototype's
    // WorldParams (docs/worldgen-design.md, "Layer 0, proposed") so the engine
    // can walk a prototype world and --probe-field can check its GPU parity.
    // Unset, the world is the shipped one.
    if (const char* l0env = std::getenv("BIOMES_L0")) {
        worldgen::apply_param_spec(params_, l0env);
    }

    worldgen::AssignParams ap;
    world_ = worldgen::build_world(seed, params_, table_, ap);
    caves_ = worldgen::caves_enabled(table_);
    if (diag_no_overhang) {
        for (size_t i = 0; i < table_.size(); ++i) table_.biomes[i].overhang_strength = 0.0f;
    }
    // The beach's lowest and highest top (shore.h).
    try {
        const jsonlite::Value root = jsonlite::parse_file("worldgen/data/archetypes.json");
        const jsonlite::Value& sb = root.at("seabed");
        if (sb.has("beach")) {
            const jsonlite::Array& h = sb.array("beach");
            for (size_t k = 0; k < 2 && k < h.size(); ++k) beach_[k] = float(h[k].num);
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json seabed: ") + e.what();
        return false;
    }
    return true;
}

void SeedGround::column_band(float x0, float z0, float x1, float z1,
                           float& lo, float& hi, float* core_lo, float* core_hi) const {
    // Columns tile at whole metres (chunk sizes are 16 * 2^L), so the corner
    // and the span identify one exactly.
    const unsigned long long key =
        (static_cast<unsigned long long>(static_cast<unsigned>(int(std::floor(x0))) & 0xFFFFFu)) |
        (static_cast<unsigned long long>(static_cast<unsigned>(int(std::floor(z0))) & 0xFFFFFu) << 20) |
        (static_cast<unsigned long long>(static_cast<unsigned>(int(x1 - x0)) & 0xFFFFFu) << 40);
    float mn = 1.0e9f, mx = -1.0e9f, cave = 3.4e38f;
    std::unordered_map<unsigned long long, ColumnSpan>::const_iterator hit = column_cache_.find(key);
    if (hit != column_cache_.end()) {
        mn = hit->second.mn;
        mx = hit->second.mx;
        cave = hit->second.cave;
    } else {
        // The FULL height, not layer 0 alone. Sampling only the continent and
        // then padding by the tallest biome amplitude is what made this band
        // 610 m tall over a column whose surface moves 1.6 m -- 388 times what
        // it needed, and 37 chunks of air per column at LOD 0 against a pool
        // of 768. Measured by --band-report, which is also where the margin
        // below comes from.
        // At least 5 x 5, and never further apart than 256 m: v38's broken
        // middle rings put islets of tall biomes between the 512 m samples of
        // a LOD 7 column, and --band-report found ground 13.3 m over its band
        // (8.4 km out). LOD 0-6 sample exactly as before; LOD 7 takes 9 x 9.
        int steps = int(std::ceil((x1 - x0) / 256.0f));
        if (steps < 4) steps = 4;
        const float inv_steps = 1.0f / float(steps);
        for (int j = 0; j <= steps; ++j) {
            for (int i = 0; i <= steps; ++i) {
                const float x = x0 + (x1 - x0) * float(i) * inv_steps;
                const float z = z0 + (z1 - z0) * float(j) * inv_steps;
                const float h = height(x, z);
                if (h < mn) mn = h;
                if (h > mx) mx = h;
                // v29's face needs NOTHING here, and that is worth a line
                // because the first version did. A cut in the HEIGHT lifted a
                // column anywhere up to the crest, so the band had to reach
                // it; a cut in the DENSITY only ever removes rock, so
                // terrain_height is already the upper bound -- and the cut is
                // capped at (1 - keep) of the plan room to the foot, which
                // leaves the surface at least 48% of the ring's lift above
                // the pre-wall ground, so mn is already the lower one.
            }
        }
        // Bounded: a long flight visits columns without end. 200k is ~5 MB.
        if (column_cache_.size() > 200000) column_cache_.clear();
        // Placed caves pad only the columns that hold one (2 m for the
        // feathering and the mesher's ghost cells), where the old global
        // 64 m padded every column in the world.
        cave = worldgen::cave_bottom_in_box(world_, x0, z0, x1, z1, 2.0f);
        ColumnSpan c;
        c.mn = mn; c.mx = mx; c.cave = cave;
        column_cache_[key] = c;
    }

    // What the samples can miss between themselves, which grows with the
    // column: a coarse column is sampled every 128 m and the terrain moves in
    // between. Proportional to the relief the samples DO see, because that is
    // the only local evidence of how rough this ground is, plus a floor for
    // the columns that look flat at this spacing. --band-report checks the
    // rule against a dense grid at every level and prints what it misses.
    const float margin = 4.0f + 0.75f * (mx - mn);

    // Below: enough for the overhang displacement and, when the world has
    // caves, the shallow ones an entrance reaches. The full cave band runs to
    // cave_depth_max, several hundred metres, and covering it needs a real
    // acceleration structure rather than a wider guess -- noted here because
    // it is what caves will cost when they come back. With caves off
    // (generator_version 11) the 64 m was solid rock: chunks meshed to
    // nothing, every column, at every LOD.
    lo = mn - margin - params_.overhang_scale - (caves_ ? 64.0f : 0.0f);
    if (cave < lo) lo = cave;
    hi = mx + margin + params_.overhang_scale;
    if (core_lo) *core_lo = mn - margin;
    if (core_hi) *core_hi = mx + margin;
}

float SeedGround::air_above(float x0, float z0, float x1, float z1) const {
    // column_band's sampling and margin, without its world-wide overhang
    // padding: layer 6 displaces the ground by the BLENDED overhang_strength
    // times overhang_scale (ridged noise, at most 1), and a blend is never
    // more than the largest strength among the cells it blends, so the
    // biomes round the column bound it. Over a meadow (strength 0) that
    // takes 30 m of sky off what a crater's dig has to write.
    float mn = 1.0e9f, mx = -1.0e9f, strength = 0.0f;
    for (int j = 0; j <= 4; ++j) {
        for (int i = 0; i <= 4; ++i) {
            const float x = x0 + (x1 - x0) * float(i) * 0.25f;
            const float z = z0 + (z1 - z0) * float(j) * 0.25f;
            const float h = height(x, z);
            mn = (std::min)(mn, h);
            mx = (std::max)(mx, h);
            if ((i | j) & 1) continue;   // the biomes at the corners, the edge middles and the centre
            int b[4];
            float w[4];
            const int n = worldgen::biome_mix(world_, params_, x, z, b, w);
            for (int k = 0; k < n; ++k)
                if (b[k] >= 0 && size_t(b[k]) < table_.size())
                    strength = (std::max)(strength, table_[size_t(b[k])].overhang_strength);
        }
    }
    return mx + 4.0f + 0.75f * (mx - mn) + strength * params_.overhang_scale;
}

void SeedGround::band(float& lo, float& hi) const {
    // Conservative, from the pieces that set the height: the continent mask
    // scaled, plus the tallest biome profile, plus the overhang displacement.
    // Loose on purpose -- a band that is too tight hides terrain, while one
    // that is too wide only costs empty chunks.
    float amp = 0.0f;
    for (size_t i = 0; i < table_.size(); ++i) {
        const float a = table_[i].base_elevation + table_[i].amplitude;
        if (a > amp) amp = a;
        const float b = -table_[i].base_elevation - table_[i].amplitude;
        if (b > amp) amp = b;
    }
    // layer0_height runs roughly -edge_drop .. +1 before scaling; the
    // tallest massif rides on top of it.
    float mt = 0.0f;
    for (int i = 0; i < world_.mountains.count; ++i) if (world_.mountains.h[i] > mt) mt = world_.mountains.h[i];
    const float top = params_.continent_scale * 1.2f + amp + params_.overhang_scale + mt * 1.1f;
    const float bottom = -params_.continent_scale * (params_.edge_drop + 0.6f) - amp -
                         params_.overhang_scale;
    lo = bottom;
    hi = top;
}

}  // namespace engine
