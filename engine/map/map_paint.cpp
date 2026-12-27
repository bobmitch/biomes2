// d3d12-free, but worldgen's headers meet windows.h elsewhere in the engine.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/map/map_paint.h"

#include "worldgen/assign/json_lite.h"
#include "worldgen/world.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <thread>

namespace engine {
namespace map {

namespace {

float lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float enc(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// THE LOOK. Every colour the map draws is here, linear rgb.
const float kDeep[3] = {0.012f, 0.040f, 0.095f};      // open ocean
const float kShelf[3] = {0.035f, 0.120f, 0.210f};     // a few metres down
const float kShallow[3] = {0.140f, 0.360f, 0.380f};   // wadeable (under 0.85 m)
const float kShallowDepth = 0.85f;                    // PhysicsWorld::kSwimLeave
const float kShelfDepth = 12.0f;                      // the shelf's colour runs to here
const float kDeepDepth = 120.0f;                      // and the deep's from here
const float kCoastDark = 0.62f;                       // a land texel touching water

void mix3(float* o, const float* a, const float* b, float t) {
    for (int k = 0; k < 3; ++k) o[k] = a[k] + (b[k] - a[k]) * t;
}

}  // namespace

bool load_map_colours(const worldgen::ArchetypeTable& table, const char* path, std::vector<float>& rgb,
                      std::string& error) {
    rgb.assign(table.biomes.size() * 3, 0.5f);
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Array& mats = root.array("materials");
        const jsonlite::Array& rows = root.array("biomes");
        for (size_t i = 0; i < table.biomes.size(); ++i) {
            const worldgen::BiomeArchetype& b = table.biomes[i];
            const jsonlite::Value* row = nullptr;
            for (size_t r = 0; r < rows.size(); ++r)
                if (rows[r].has("name") && rows[r].at("name").str == b.name) row = &rows[r];
            bool done = false;
            if (row && row->has("map_colour")) {
                const jsonlite::Array& c = row->array("map_colour");
                if (c.size() < 3) {
                    error = "archetypes.json: biome " + b.name + "'s map_colour needs three numbers";
                    return false;
                }
                for (int k = 0; k < 3; ++k) rgb[i * 3 + k] = float(c[k].num);
                done = true;
            }
            for (size_t m = 0; !done && m < mats.size(); ++m)
                if (uint32_t(mats[m].number("id")) == b.material_id) {
                    const jsonlite::Array& g = mats[m].array("ground");
                    for (int k = 0; k < 3; ++k) rgb[i * 3 + k] = float(g[k].num);
                    done = true;
                }
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json (map colours): ") + e.what();
        return false;
    }
    return true;
}

std::vector<std::string> load_biome_titles(const worldgen::ArchetypeTable& table, const char* path) {
    std::vector<std::string> out;
    for (const worldgen::BiomeArchetype& b : table.biomes) out.push_back(b.name);
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Array& rows = root.array("biomes");
        for (size_t i = 0; i < out.size(); ++i)
            for (size_t r = 0; r < rows.size(); ++r)
                if (rows[r].has("name") && rows[r].at("name").str == table.biomes[i].name && rows[r].has("title"))
                    out[i] = rows[r].string("title");
    } catch (const std::exception&) {
        // The names stand: the table itself already loaded from this file.
    }
    return out;
}

bool paint_map(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp,
               const worldgen::ArchetypeTable& table, const std::vector<float>& biome_rgb, int N, int threads,
               MapImage& out, const std::atomic<bool>* cancel) {
    const auto t0 = std::chrono::steady_clock::now();
    const float extent = 2.0f * wp.radius;
    const float texel = extent / float(N);
    const float R = wp.radius;
    if (threads <= 0) threads = int(std::max(1u, std::thread::hardware_concurrency()));
    out.size = N;
    out.extent = extent;
    out.threads = threads;
    out.rgba.assign(size_t(N) * N * 4, 255);

    auto wx = [&](int i) { return -0.5f * extent + (float(i) + 0.5f) * texel; };
    auto cancelled = [&]() { return cancel && cancel->load(std::memory_order_relaxed); };

    // Pass 1: the height of every texel, so the hillshade and the coastline
    // read neighbours rather than paying three heights a texel. Outside the
    // disc is the open sea (layer 0 tapers land out from r 0.8).
    std::vector<float> hgt(size_t(N) * N, -1000.0f);
    auto run_rows = [&](auto&& row_fn) {
        std::atomic<int> next(0);
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t)
            pool.emplace_back([&]() {
                for (;;) {
                    if (cancelled()) return;
                    const int j = next.fetch_add(1);
                    if (j >= N) return;
                    row_fn(j);
                }
            });
        for (std::thread& th : pool) th.join();
    };
    run_rows([&](int j) {
        const float z = wx(j);
        for (int i = 0; i < N; ++i) {
            const float x = wx(i);
            const float r = std::sqrt(x * x + z * z) / R;
            if (r > 1.0f) continue;
            hgt[size_t(j) * N + i] = worldgen::terrain_height(w, wp, table, x, z, r) - table.sea_level;
        }
    });
    if (cancelled()) return false;

    // Pass 2: colour.
    const size_t nb_tab = table.biomes.size();
    std::vector<float> blin(nb_tab * 3);
    for (size_t k = 0; k < blin.size(); ++k) blin[k] = lin(k < biome_rgb.size() ? biome_rgb[k] : 0.5f);
    run_rows([&](int j) {
        const float z = wx(j);
        for (int i = 0; i < N; ++i) {
            const float x = wx(i);
            const float h = hgt[size_t(j) * N + i];
            float c[3];
            if (h <= 0.0f) {
                const float d = -h;
                if (d < kShallowDepth) mix3(c, kShallow, kShelf, d / kShallowDepth);
                else if (d < kShelfDepth) mix3(c, kShelf, kShelf, 0.0f);
                else mix3(c, kShelf, kDeep, std::min(1.0f, (d - kShelfDepth) / (kDeepDepth - kShelfDepth)));
            } else {
                int bio[4];
                float bw[4];
                const int nb = worldgen::biome_mix(w, wp, x, z, bio, bw);
                float sum = 0.0f;
                c[0] = c[1] = c[2] = 0.0f;
                for (int k = 0; k < nb; ++k) {
                    if (bio[k] < 0 || size_t(bio[k]) >= nb_tab) continue;
                    for (int q = 0; q < 3; ++q) c[q] += bw[k] * blin[size_t(bio[k]) * 3 + q];
                    sum += bw[k];
                }
                if (sum > 0.0f) for (int q = 0; q < 3; ++q) c[q] /= sum;
                else c[0] = c[1] = c[2] = lin(0.45f);
                // Hillshade, lit from the map's UPPER LEFT as maps are: up
                // is -z and left is -x (the map follows the view, map_view.h).
                // Central differences over two texels.
                auto at = [&](int ii, int jj) {
                    ii = std::clamp(ii, 0, N - 1);
                    jj = std::clamp(jj, 0, N - 1);
                    return std::max(0.0f, hgt[size_t(jj) * N + ii]);
                };
                const float gx = (at(i + 1, j) - at(i - 1, j)) / (2.0f * texel);
                const float gz = (at(i, j + 1) - at(i, j - 1)) / (2.0f * texel);
                const float lx = -0.55f, lz = -0.55f, ly = 0.63f;   // towards the light
                const float inv = 1.0f / std::sqrt(gx * gx + gz * gz + 1.0f);
                const float shade = std::clamp((-gx * lx - gz * lz + ly) * inv / ly, 0.0f, 1.6f);
                const float lift = 1.0f + 0.35f * std::clamp(h / 300.0f, 0.0f, 1.0f);   // high ground paler
                for (int q = 0; q < 3; ++q) c[q] *= (0.35f + 0.65f * shade) * lift;
                // The coast: a land texel beside water is darkened, so the
                // shoreline reads as a line at any zoom.
                if (at(i + 1, j) <= 0.0f || at(i - 1, j) <= 0.0f || at(i, j + 1) <= 0.0f || at(i, j - 1) <= 0.0f)
                    for (int q = 0; q < 3; ++q) c[q] *= kCoastDark;
                // No river lines since v48: layer 5's channels are DRY
                // valleys (rivers shelved, ADR-021 decision 7), and painting
                // them as water drew blue lines inland where there is none.
                // A valley cut below sea level holds the sea, and the height
                // test above already draws that as water.
            }
            uint8_t* p = &out.rgba[(size_t(j) * N + i) * 4];
            for (int q = 0; q < 3; ++q) p[q] = uint8_t(enc(c[q]) * 255.0f + 0.5f);
            p[3] = 255;
        }
    });
    if (cancelled()) return false;
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

}  // namespace map
}  // namespace engine
