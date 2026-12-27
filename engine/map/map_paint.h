#pragma once
// ---------------------------------------------------------------------------
// The map's picture, painted from the seed (ADR-016 decision 1).
//
// 2048^2 RGBA8, display-encoded sRGB, over the square the disc sits in:
// texel (i, j) covers world x = -extent/2 + (i + 0.5) * extent / N, and z
// the same with j -- WORLD-aligned, exactly as ForestMap is, which is also
// how the map is read: +x right, -z up (map_view.h). Only the hillshade's
// light knows that, so it comes from the reader's upper left.
//
// PLAIN ON PURPOSE (decided 2026-12-10): a flat colour per biome (each
// biome's `map_colour` in archetypes.json, else its material's ground
// colour), blended across borders by worldgen::biome_mix's own weights, a
// hillshade from the upper left, water by depth, rivers at their width. The
// biomes and the disc's size are still moving and a plain painter follows
// them for free. Every colour decision is in map_paint.cpp and nowhere
// else, so a later look is a change there.
//
// BASE TERRAIN ONLY: the player's edits, felled trees and buildings are not
// painted, so the image is a pure function of the seed and is never
// invalidated or saved. Presentation: nothing here reaches the golden hash.
// ---------------------------------------------------------------------------
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace worldgen {
struct SeedWorld;
struct WorldParams;
struct ArchetypeTable;
}

namespace engine {
namespace map {

struct MapImage {
    int size = 0;                    // texels a side
    float extent = 0.0f;             // metres the square spans
    std::vector<uint8_t> rgba;       // size * size * 4
    double ms = 0.0;                 // wall time of the paint
    int threads = 0;
};

// Each biome's map colour, sRGB 0..1, in the table's order: the biome row's
// `map_colour` if it has one, else its material's `ground`. False (with a
// reason) if archetypes.json does not read.
bool load_map_colours(const worldgen::ArchetypeTable& table, const char* archetypes_path,
                      std::vector<float>& rgb, std::string& error);

// Each biome's name as the player reads it, in the table's order: the row's
// `title` (which worldgen never reads), else its `name`.
std::vector<std::string> load_biome_titles(const worldgen::ArchetypeTable& table, const char* archetypes_path);

// Paints the whole image. `threads` 0 means every core. `cancel` (optional)
// stops it early and returns false.
bool paint_map(const worldgen::SeedWorld& w, const worldgen::WorldParams& wp,
               const worldgen::ArchetypeTable& table, const std::vector<float>& biome_rgb, int size,
               int threads, MapImage& out, const std::atomic<bool>* cancel = nullptr);

}  // namespace map
}  // namespace engine
