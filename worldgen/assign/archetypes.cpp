#include "archetypes.h"
#include "json_lite.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace worldgen {

void validate_archetypes(const ArchetypeTable& t) {
    std::vector<std::string> errs;
    const size_t n = t.size();

    if (n == 0) throw std::runtime_error("archetypes: table is empty");
    if (n > 32) errs.push_back("more than 32 biomes; adjacency_mask is a uint32");

    // 1. area_fraction sums to 1.0 within 1e-4, over the rows that HAVE a
    //    quota. A row placed by geometry (centre_radius > 0, ADR-015
    //    decision 2) is not one of them: its area is fixed by its radius, its
    //    land comes out of the denominator before the quotas are computed,
    //    and the nine that remain still share exactly 1.
    double sum = 0.0;
    for (const auto& b : t.biomes) if (b.has_quota()) sum += b.area_fraction;
    if (std::fabs(sum - 1.0) > 1e-4) {
        std::ostringstream o;
        o << "area_fraction over the quota rows sums to " << sum << ", expected 1.0 +/- 1e-4";
        errs.push_back(o.str());
    }

    // 2. Every danger_band is non-empty and danger_preferred lies inside it.
    for (const auto& b : t.biomes) {
        if (!(b.danger_band_min < b.danger_band_max)) {
            errs.push_back(b.name + ": danger_band is empty or inverted");
        }
        if (b.danger_preferred < b.danger_band_min || b.danger_preferred > b.danger_band_max) {
            errs.push_back(b.name + ": danger_preferred lies outside its danger_band");
        }
        if (b.centre_radius > 0.0f) {
            // Geometric placement: a quota as well would be two rules for one
            // row, and whichever ran second would silently win.
            if (b.area_fraction != 0.0f) {
                errs.push_back(b.name + ": centre_radius and area_fraction are alternatives, not both");
            }
            if (b.centre_radius >= 1.0f) {
                errs.push_back(b.name + ": centre_radius is a normalised radius and must be under 1");
            }
        } else if (b.on_mountain || b.reserved) {
            if (b.area_fraction != 0.0f)
                errs.push_back(b.name + ": placed by the mountains or reserved, so area_fraction must be 0");
        } else if (b.area_fraction <= 0.0f) {
            errs.push_back(b.name + ": area_fraction must be positive");
        }
        if (b.tier < 0 || b.tier > 9) {
            errs.push_back(b.name + ": tier must be 0 (untiered) to 9");
        }
    }

    // 2b. The wall's own arithmetic has to be solvable. The outside tiers'
    //     quota plus its pocket allowance must leave land for everything
    //     else, or solve_wall_radius has nothing to bisect towards.
    if (t.wall.present) {
        double outside = 0.0;
        int    rows = 0;
        for (const auto& b : t.biomes) {
            if (!b.has_quota() || b.tier <= 0 || b.tier > t.wall.outside_tier) continue;
            outside += b.area_fraction;
            ++rows;
        }
        if (rows == 0) {
            errs.push_back("wall: no biome has a tier at or under outside_tier, so the ring has nothing to size to");
        }
        const double want = outside * (1.0 + t.wall.pocket);
        if (want >= 1.0) {
            std::ostringstream o;
            o << "wall: the outside tiers want " << 100.0 * want
              << "% of land outside the ring, which is all of it";
            errs.push_back(o.str());
        }
        if (!(t.wall.width_m > 0.0f && t.wall.taper > 0.0f && t.wall.taper <= 1.0f &&
              t.wall.rise_m > 0.0f && t.wall.pocket >= 0.0f)) {
            errs.push_back("wall: needs width_m > 0, taper in (0, 1], rise_m > 0 and pocket >= 0");
        }
    }

    // 3. The union of all danger_bands covers [0,1] with no gap. A gap means
    //    some cells have no legal candidate and fall through to the relaxation
    //    branch, which silently degrades the radial ordering.
    {
        std::vector<std::pair<float, float> > bands;
        bands.reserve(n);
        for (const auto& b : t.biomes) bands.push_back(std::make_pair(b.danger_band_min, b.danger_band_max));
        std::sort(bands.begin(), bands.end());
        if (bands.front().first > 0.0f) {
            errs.push_back("danger_band union does not reach D = 0");
        }
        float reach = bands.front().second;
        for (size_t i = 1; i < bands.size(); ++i) {
            if (bands[i].first > reach) {
                std::ostringstream o;
                o << "danger_band union has a gap at D in [" << reach << ", " << bands[i].first << "]";
                errs.push_back(o.str());
            }
            reach = std::max(reach, bands[i].second);
        }
        if (reach < 1.0f) errs.push_back("danger_band union does not reach D = 1");
    }

    // 4. adjacency_mask is symmetric, and no biome forbids more than half the others.
    for (size_t i = 0; i < n; ++i) {
        int forbids = 0;
        for (size_t j = 0; j < n; ++j) {
            const bool ij = ((t.biomes[i].adjacency_mask >> j) & 1u) != 0u;
            const bool ji = ((t.biomes[j].adjacency_mask >> i) & 1u) != 0u;
            if (ij) ++forbids;
            if (ij != ji) {
                errs.push_back("adjacency_mask is not symmetric between " + t.biomes[i].name +
                               " and " + t.biomes[j].name);
            }
            if (i == j && ij) {
                errs.push_back(t.biomes[i].name + " forbids bordering itself");
            }
        }
        if (forbids * 2 > static_cast<int>(n)) {
            errs.push_back(t.biomes[i].name + " forbids more than half the other biomes; "
                           "assignment is over-constrained");
        }
    }

    if (!errs.empty()) {
        std::ostringstream o;
        o << "archetypes.json failed " << errs.size() << " invariant check(s):";
        for (size_t i = 0; i < errs.size(); ++i) o << "\n  - " << errs[i];
        throw std::runtime_error(o.str());
    }
}

ArchetypeTable load_archetypes(const std::string& path) {
    const jsonlite::Value root = jsonlite::parse_file(path);
    ArchetypeTable t;
    t.sea_level = root.has("sea_level") ? static_cast<float>(root.number("sea_level")) : 0.0f;

    // Layer 8's species table, before the biomes: a biome refers to species by
    // name, and an unknown name is a typo that would silently plant nothing.
    if (root.has("trees")) {
        const jsonlite::Value& tr = root.obj.at("trees");
        TreeTable& tt = t.trees;
        tt.cell          = static_cast<float>(tr.number("cell"));
        tt.patch_freq    = static_cast<float>(tr.number("patch_freq"));
        tt.patch_edge    = static_cast<float>(tr.number("patch_edge"));
        tt.max_slope     = static_cast<float>(tr.number("max_slope"));
        tt.shore         = static_cast<float>(tr.number("shore"));
        tt.altitude_ramp = static_cast<float>(tr.number("altitude_ramp"));
        tt.blend_sharpen = static_cast<int>(tr.number("blend_sharpen"));
        if (tt.blend_sharpen < 1 || tt.blend_sharpen > 16)
            throw std::runtime_error("archetypes: trees.blend_sharpen must be 1..16");
        const jsonlite::Array& sp = tr.array("species");
        for (size_t i = 0; i < sp.size(); ++i) {
            TreeSpecies s;
            s.name = sp[i].string("name");
            s.form = sp[i].string("form");
            const jsonlite::Array& hh = sp[i].array("height");
            const jsonlite::Array& aa = sp[i].array("altitude");
            if (hh.size() != 2 || aa.size() != 2)
                throw std::runtime_error("archetypes: tree " + s.name + " needs 2-entry height and altitude");
            s.height_min = static_cast<float>(hh[0].num);
            s.height_max = static_cast<float>(hh[1].num);
            s.alt_lo = static_cast<float>(aa[0].num);
            s.alt_hi = static_cast<float>(aa[1].num);
            if (!(s.height_min > 0.0f && s.height_min <= s.height_max && s.alt_lo < s.alt_hi))
                throw std::runtime_error("archetypes: tree " + s.name + " has an empty height or altitude range");
            tt.species.push_back(s);
        }
        if (!(tt.cell > 0.0f && tt.altitude_ramp > 0.0f))
            throw std::runtime_error("archetypes: trees.cell and trees.altitude_ramp must be positive");
    }

    // Layer 9's classes. Optional: a table without them places no rocks.
    if (root.has("rocks")) {
        const jsonlite::Value& rr = root.obj.at("rocks");
        RockTable& rt = t.rocks;
        rt.present       = true;
        rt.patch_freq    = static_cast<float>(rr.number("patch_freq"));
        rt.patch_edge    = static_cast<float>(rr.number("patch_edge"));
        rt.shore         = static_cast<float>(rr.number("shore"));
        rt.blend_sharpen = static_cast<int>(rr.number("blend_sharpen"));
        if (rt.blend_sharpen < 1 || rt.blend_sharpen > 16)
            throw std::runtime_error("archetypes: rocks.blend_sharpen must be 1..16");
        const jsonlite::Array& ks = rr.array("kinds");
        if (ks.size() == 0) throw std::runtime_error("archetypes: rocks.kinds is empty");
        if (ks.size() > static_cast<size_t>(kRockKindMax))
            throw std::runtime_error("archetypes: rocks holds at most 1024 kinds");
        for (size_t m = 0; m < ks.size(); ++m) {
            const jsonlite::Value& c = ks[m];
            // A COMMENT ROW: `_note` and nothing else, so a list this long can
            // say why a group of kinds is there. It must SAY it is a note --
            // an entry that merely forgot its name is a kind that would be
            // dropped in silence, which is the one thing this loader does not
            // do anywhere else.
            if (!c.has("name")) {
                if (c.has("_note")) continue;
                throw std::runtime_error("archetypes: a rocks.kinds entry has no name");
            }
            RockKind k;
            k.name = c.string("name");
            k.form = c.has("form") ? c.string("form") : k.name;
            const jsonlite::Array& sz = c.array("size");
            if (sz.size() != 2) throw std::runtime_error("archetypes: rocks " + k.name + ".size needs 2 entries");
            k.cell      = static_cast<float>(c.number("cell"));
            k.size_min  = static_cast<float>(sz[0].num);
            k.size_max  = static_cast<float>(sz[1].num);
            k.sink      = static_cast<float>(c.number("sink"));
            k.max_slope = static_cast<float>(c.number("max_slope"));
            k.slope_lo  = c.has("slope_lo") ? static_cast<float>(c.number("slope_lo")) : 0.0f;
            k.slope_hi  = c.has("slope_hi") ? static_cast<float>(c.number("slope_hi")) : 0.0f;
            k.priority  = c.has("priority") ? static_cast<int>(c.number("priority")) : 0;
            // ADR-015 decision 5's two exceptions and, since phase 4, the
            // stone that makes a site visible. `site` is resolved to an index
            // once the sites block is read, below.
            if (c.has("site")) {
                k.site_name = c.string("site");
                if (c.has("site_margin_m")) k.site_margin_m = static_cast<float>(c.number("site_margin_m"));
                if (k.site_margin_m < 0.0f)
                    throw std::runtime_error("archetypes: rocks " + k.name + ".site_margin_m must be >= 0");
                // ADR-021 phase 6c: a RING round the site's middle (its
                // centre, or its polyline), [lo, hi] metres: a barrow's kerb, a
                // stone circle, a colonnade. Absent, anywhere in the stamp.
                if (c.has("site_ring_m")) {
                    const jsonlite::Array& rr = c.array("site_ring_m");
                    if (rr.size() != 2 || !(rr[0].num >= 0.0 && rr[1].num > rr[0].num))
                        throw std::runtime_error("archetypes: rocks " + k.name + ".site_ring_m must be [lo, hi], 0 <= lo < hi");
                    k.site_ring_lo = static_cast<float>(rr[0].num);
                    k.site_ring_hi = static_cast<float>(rr[1].num);
                }
            }
            if (c.has("below_sea_m")) {
                k.below_sea_m = static_cast<float>(c.number("below_sea_m"));
                if (k.below_sea_m < 0.0f)
                    throw std::runtime_error("archetypes: rocks " + k.name + ".below_sea_m must be >= 0");
            }
            if (c.has("shore_within_m")) k.shore_within_m = static_cast<float>(c.number("shore_within_m"));
            if (c.has("shore_depth_m")) k.shore_depth_m = static_cast<float>(c.number("shore_depth_m"));
            if (k.shore_within_m < 0.0f || k.shore_within_m > 64.0f || k.shore_depth_m < 0.0f)
                throw std::runtime_error("archetypes: rocks " + k.name +
                                         ": 0 <= shore_within_m <= 64 and shore_depth_m >= 0");
            // v30: bound to the RING instead of to a site.
            if (c.has("on_wall")) k.on_wall = c.number("on_wall") > 0.5;
            if (c.has("wall_density")) k.wall_density = static_cast<float>(c.number("wall_density"));
            if (c.has("wall_grade"))   k.wall_grade   = static_cast<float>(c.number("wall_grade"));
            if (k.on_wall) {
                if (!(k.wall_density > 0.0f && k.wall_density <= 1.0f))
                    throw std::runtime_error("archetypes: rocks " + k.name + " is on_wall and so takes its "
                                             "density from the ROW rather than from the biomes: "
                                             "wall_density must be in (0, 1]");
                if (!(k.wall_grade > 0.0f && k.wall_grade <= 1.0f))
                    throw std::runtime_error("archetypes: rocks " + k.name + ".wall_grade must be in (0, 1]: "
                                             "it is the size multiplier at the apron's foot");
                if (!k.site_name.empty())
                    throw std::runtime_error("archetypes: rocks " + k.name + " cannot be bound to a site AND "
                                             "to the ring");
            }
            if (!(k.cell > 0.0f && k.size_min > 0.0f && k.size_min <= k.size_max &&
                  k.size_max * 0.5f < k.cell && k.sink >= 0.0f && k.sink < 1.0f && k.slope_lo <= k.slope_hi))
                throw std::runtime_error("archetypes: rocks " + k.name +
                                         " needs cell > 0, 0 < size_min <= size_max < 2 cell, 0 <= sink < 1");
            if (k.priority < 0 || k.priority > 15)
                throw std::runtime_error("archetypes: rocks " + k.name + ".priority must be 0..15");
            // No cap may truncate in silence: see kRockCellMin.
            if (k.cell < kRockCellMin)
                throw std::runtime_error("archetypes: rocks " + k.name + ".cell is too small to index");
            for (size_t q = 0; q < rt.kinds.size(); ++q)
                if (rt.kinds[q].name == k.name) throw std::runtime_error("archetypes: rocks " + k.name + " twice");
            rt.kinds.push_back(k);
        }
    }

    // Layer 4's micro-relief and layer 5b's flat sites. Both optional: a table
    // without them has neither.
    if (root.has("detail")) {
        const jsonlite::Value& d = root.obj.at("detail");
        t.detail.period  = static_cast<float>(d.number("period"));
        t.detail.octaves = static_cast<int>(d.number("octaves"));
        t.detail.gain    = static_cast<float>(d.number("gain"));
        if (d.has("fine_period")) t.detail.fine_period = static_cast<float>(d.number("fine_period"));
        if (d.has("fine_octaves")) t.detail.fine_octaves = static_cast<int>(d.number("fine_octaves"));
        if (d.has("rough_period")) t.detail.rough_period = static_cast<float>(d.number("rough_period"));
        if (t.detail.rough_period < 0.0f)
            throw std::runtime_error("archetypes: detail.rough_period must be >= 0");
        if (!(t.detail.period > 0.0f && t.detail.octaves >= 1 && t.detail.octaves <= 8 &&
              t.detail.gain > 0.0f && t.detail.gain < 1.0f))
            throw std::runtime_error("archetypes: detail needs period > 0, octaves 1..8, 0 < gain < 1");
        if (!(t.detail.fine_period > 0.0f && t.detail.fine_period < t.detail.period &&
              t.detail.fine_octaves >= 1 && t.detail.fine_octaves <= 8))
            throw std::runtime_error("archetypes: detail needs 0 < fine_period < period and fine_octaves 1..8");
    }
    // Layer 10's species, before the biomes, which refer to them by name.
    // Optional: a table without a forage block grows nothing to pick.
    if (root.has("forage")) {
        const jsonlite::Value& fr = root.obj.at("forage");
        ForageTable& ft = t.forage;
        ft.present = true;
        if (fr.has("blend_sharpen")) ft.blend_sharpen = static_cast<int>(fr.number("blend_sharpen"));
        if (ft.blend_sharpen < 1 || ft.blend_sharpen > 16)
            throw std::runtime_error("archetypes: forage.blend_sharpen must be 1..16");
        const jsonlite::Array& sp = fr.array("species");
        if (sp.size() > 15) throw std::runtime_error("archetypes: forage holds at most 15 species");
        for (size_t k = 0; k < sp.size(); ++k) {
            const jsonlite::Value& e = sp[k];
            ForageSpecies s;
            s.name = e.string("name");
            s.cell = static_cast<float>(e.number("cell"));
            const jsonlite::Array& pl = e.array("plants");
            if (pl.size() != 2) throw std::runtime_error("archetypes: forage " + s.name + ".plants needs 2 entries");
            s.plants_min   = static_cast<int>(pl[0].num);
            s.plants_max   = static_cast<int>(pl[1].num);
            s.patch_radius = static_cast<float>(e.number("patch_radius"));
            s.spacing      = static_cast<float>(e.number("spacing"));
            s.max_slope    = static_cast<float>(e.number("max_slope"));
            s.shore        = static_cast<float>(e.number("shore"));
            if (e.has("near_trees_m")) {
                s.near_trees_m = static_cast<float>(e.number("near_trees_m"));
                if (!(s.near_trees_m >= 2.0f && s.near_trees_m <= 30.0f))
                    throw std::runtime_error("archetypes: forage " + s.name +
                                             ".near_trees_m must be 2..30 (a trunk keeps 1.4 m clear)");
            }
            if (!(s.cell > 0.0f && s.plants_min >= 1 && s.plants_min <= s.plants_max && s.plants_max <= 4 &&
                  s.patch_radius >= 0.0f && 2.0f * s.patch_radius < 0.5f * s.cell && s.spacing >= 0.0f &&
                  s.max_slope > 0.0f))
                throw std::runtime_error("archetypes: forage " + s.name +
                                         " needs cell > 0, 1 <= plants <= 4, patch_radius under a quarter cell, max_slope > 0");
            for (size_t m = 0; m < ft.species.size(); ++m)
                if (ft.species[m].name == s.name) throw std::runtime_error("archetypes: forage " + s.name + " twice");
            ft.species.push_back(s);
        }
    }

    if (root.has("caves")) {
        const jsonlite::Value& c = root.obj.at("caves");
        CaveTable& ct = t.caves;
        ct.present     = true;
        ct.tries       = static_cast<int>(c.number("tries"));
        ct.cover       = static_cast<float>(c.number("cover"));
        ct.max_slope   = static_cast<float>(c.number("max_slope"));
        ct.shore       = static_cast<float>(c.number("shore"));
        ct.segment     = static_cast<float>(c.number("segment"));
        ct.wall_noise  = static_cast<float>(c.number("wall_noise"));
        ct.wall_period = static_cast<float>(c.number("wall_period"));
        ct.max_grade   = static_cast<float>(c.number("max_grade"));
        if (ct.tries < 1 || ct.segment <= 0.0f || ct.wall_period <= 0.0f || ct.wall_noise <= 0.0f ||
            ct.max_grade <= 0.0f)
            throw std::runtime_error("archetypes: caves needs tries >= 1, segment, wall_period, max_grade and wall_noise > 0");
    }
    if (root.has("flats")) {
        const jsonlite::Value& f = root.obj.at("flats");
        FlatTable& ft = t.flats;
        ft.present = true;
        const jsonlite::Array& rr = f.array("radius");
        if (rr.size() != 2) throw std::runtime_error("archetypes: flats.radius needs 2 entries");
        ft.cell         = static_cast<float>(f.number("cell"));
        ft.radius_min   = static_cast<float>(rr[0].num);
        ft.radius_max   = static_cast<float>(rr[1].num);
        ft.shoulder     = static_cast<float>(f.number("shoulder"));
        ft.shoulder_min = static_cast<float>(f.number("shoulder_min"));
        ft.max_grade    = static_cast<float>(f.number("max_grade"));
        ft.river_clear  = static_cast<float>(f.number("river_clear"));
        ft.shore        = static_cast<float>(f.number("shore"));
        ft.tree_clear   = static_cast<float>(f.number("tree_clear"));
        // A site sits in the middle 56% of its cell (world.cpp), so two can
        // never touch while the outer edge stays under 0.22 cell.
        const float outer = ft.radius_max + (ft.radius_max * ft.shoulder > ft.shoulder_min
                                             ? ft.radius_max * ft.shoulder : ft.shoulder_min);
        if (!(ft.radius_min > 0.0f && ft.radius_min <= ft.radius_max && ft.shoulder >= 0.0f &&
              ft.cell > 0.0f && outer + ft.tree_clear < 0.22f * ft.cell && ft.max_grade > 0.0f))
            throw std::runtime_error("archetypes: flats needs 0 < radius_min <= radius_max and "
                                     "radius + shoulder + tree_clear under 0.22 cell");
    }

    if (root.has("wall")) {
        const jsonlite::Value& wv = root.obj.at("wall");
        WallTable& wt = t.wall;
        // ADR-021 phase 1: the ring is switched OFF while its numbers stay in
        // the table (phase 4 reuses them for the pass walls; the engine reads
        // `material` and the crest mist out of the same block). Disabled, it
        // is exactly --no-wall: no radius, no crest, nothing claimed.
        wt.present      = !wv.has("enabled") || wv.boolean("enabled");
        wt.outside_tier = static_cast<int>(wv.number("outside_tier"));
        wt.pocket       = static_cast<float>(wv.number("pocket"));
        wt.width_m      = static_cast<float>(wv.number("width_m"));
        wt.taper        = static_cast<float>(wv.number("taper"));
        wt.rise_m       = static_cast<float>(wv.number("rise_m"));
        wt.abs_m        = static_cast<float>(wv.number("abs_m"));
        wt.inside_pull  = wv.has("inside_pull") ? static_cast<float>(wv.number("inside_pull")) : 0.0f;
        // Optional, and 0 is off: a table written before v27 means exactly
        // what it meant, which is the rule every other added key here follows.
        if (wv.has("wander_m"))        wt.wander_m        = static_cast<float>(wv.number("wander_m"));
        if (wv.has("wander_period_m")) wt.wander_period_m = static_cast<float>(wv.number("wander_period_m"));
        if (wv.has("crest_noise_m"))   wt.crest_noise_m   = static_cast<float>(wv.number("crest_noise_m"));
        if (wv.has("crest_period_m"))  wt.crest_period_m  = static_cast<float>(wv.number("crest_period_m"));
        if (wt.wander_m < 0.0f || wt.crest_noise_m < 0.0f ||
            wt.wander_period_m <= 0.0f || wt.crest_period_m <= 0.0f) {
            throw std::runtime_error("archetypes: wall wander_m and crest_noise_m need >= 0, both periods > 0");
        }
        // The bound the LOD agreement check would otherwise find for us, as a
        // refusal rather than a silent red: see WallTable's comment.
        if (wt.crest_noise_m > 0.5f * wt.crest_period_m) {
            throw std::runtime_error("archetypes: wall crest_noise_m must stay under half crest_period_m, "
                                     "or a mid LOD disagrees with LOD 0 by more than its own voxel");
        }
        // v29's face, all optional and all 0-is-off, so a table written
        // before it means exactly what it meant.
        if (wv.has("face")) {
            const jsonlite::Value& fv = wv.obj.at("face");
            if (fv.has("relief_m"))   wt.face_relief_m   = static_cast<float>(fv.number("relief_m"));
            if (fv.has("period_m"))   wt.face_period_m   = static_cast<float>(fv.number("period_m"));
            if (fv.has("stretch"))    wt.face_stretch    = static_cast<float>(fv.number("stretch"));
            if (fv.has("keep"))       wt.face_keep       = static_cast<float>(fv.number("keep"));
            if (fv.has("octaves"))    wt.face_octaves    = static_cast<int>(fv.number("octaves"));
            if (fv.has("strata_m"))   wt.strata_m        = static_cast<float>(fv.number("strata_m"));
            if (fv.has("strata_period_m")) wt.strata_period_m = static_cast<float>(fv.number("strata_period_m"));
            if (fv.has("strata_tilt")) wt.strata_tilt    = static_cast<float>(fv.number("strata_tilt"));
        }
        if (wt.face_relief_m < 0.0f || wt.strata_m < 0.0f ||
            wt.face_period_m <= 0.0f || wt.strata_period_m <= 0.0f ||
            wt.face_stretch <= 0.0f || wt.strata_tilt < 0.0f ||
            wt.face_octaves < 1 || wt.face_octaves > 8) {
            throw std::runtime_error("archetypes: wall face relief_m and strata_m need >= 0, "
                                     "both periods and stretch > 0, octaves 1..8");
        }
        // face_keep is the share of its own lift a gully must leave
        // standing, and 0 lets one cut clean through to the plain -- a notch
        // through the ring, which is the one thing the ring must never have.
        // 1 leaves no relief at all.
        if (wt.face_keep <= 0.0f || wt.face_keep >= 1.0f) {
            throw std::runtime_error("archetypes: wall face keep must be in (0, 1): it is the share of its "
                                     "lift a gully leaves standing, and 0 cuts a notch through the ring");
        }
        // THE DISPLACEMENT-MAPPING BOUND, which is the one that keeps the
        // carved surface a SURFACE. wall_face_carve subtracts grad * cut from
        // the density, so the perturbation's gradient is grad * |grad cut|
        // against the field's own grad: past |grad cut| = 1 the surface folds
        // back on itself, and far past it the folds break into detached
        // pieces. An fbm of n octaves at gain 0.5 and lacunarity 2 has the
        // SAME gradient in every octave, A * pi / period, so the rms over the
        // octaves is about sqrt(n) * A * pi / period -- under 1 for five
        // octaves at A = period / 8, which is the bound taken here for both
        // terms. It is also the LOD bound: a radial displacement moves the
        // face by its own octave's amplitude when that octave fades, where
        // the same relief written as a HEIGHT moved it 12.6 times as far.
        if (wt.face_relief_m > 0.125f * wt.face_period_m) {
            throw std::runtime_error("archetypes: wall face relief_m must stay under an eighth of period_m, "
                                     "or the carved face folds into detached pieces");
        }
        if (wt.strata_m > 0.125f * wt.strata_period_m) {
            throw std::runtime_error("archetypes: wall face strata_m must stay under an eighth of "
                                     "strata_period_m");
        }
        // THE RING STAYS CLOSED BY ARITHMETIC, and this is where it is paid
        // for. The cut leaves at least keep of the distance to the foot, so
        // the shape is still 1 -- full crest -- wherever
        //
        //     keep * (half_width - d) >= taper * half_width,
        //
        // that is, for every column within half_width * (1 - taper / keep) of
        // the ring's centre line. That band is non-empty exactly when
        // keep > taper, and it is what guarantees an unbroken full-height
        // ring at EVERY y, on every seed, without measuring anything: at the
        // shipping 0.22 against a taper of 0.15 it is 96 m wide.
        //
        // The gate needs saying because validate's own wall check samples
        // terrain_height ON THE CENTRE LINE and so is blind to the 3D face --
        // it could not catch a notch the face cut, and a notch through the
        // ring is the one thing the ring must never have.
        if ((wt.face_relief_m > 0.0f || wt.strata_m > 0.0f) && wt.face_keep <= wt.taper) {
            throw std::runtime_error("archetypes: wall face keep must EXCEED taper, or the face's cut can reach "
                                     "the ring's centre line and notch it through: keep > taper is what leaves "
                                     "a band of full crest half_width * (1 - taper / keep) wide");
        }

        // v30's talus apron, optional and 0-is-off like the face above it.
        if (wv.has("talus")) {
            const jsonlite::Value& tv = wv.obj.at("talus");
            if (tv.has("rise_m")) wt.talus_rise_m = static_cast<float>(tv.number("rise_m"));
            if (tv.has("run_m"))  wt.talus_run_m  = static_cast<float>(tv.number("run_m"));
            if (tv.has("curve"))  wt.talus_curve  = static_cast<float>(tv.number("curve"));
            if (tv.has("vary"))   wt.talus_vary   = static_cast<float>(tv.number("vary"));
        }
        if (wt.talus_rise_m < 0.0f || wt.talus_curve < 0.0f || wt.talus_curve > 1.0f ||
            wt.talus_vary < 0.0f || wt.talus_vary >= 1.0f) {
            throw std::runtime_error("archetypes: wall talus wants rise_m >= 0, curve in [0, 1] and "
                                     "vary in [0, 1)");
        }
        if (wt.talus_rise_m > 0.0f) {
            if (wt.talus_run_m <= 0.0f) {
                throw std::runtime_error("archetypes: wall talus rise_m without a run_m is a cliff, not an "
                                         "apron");
            }
            // THE GRADIENT IS DERIVED AND IS THE THING THAT MATTERS. An apron
            // steeper than the character can climb is a second wall in front
            // of the first, which is the one thing it must not be -- and the
            // modulation scales rise and run TOGETHER, so this bound holds at
            // every size the noise can make the cone.
            const float foot = wt.talus_rise_m * (1.0f + wt.talus_curve) / wt.talus_run_m;
            if (foot > kTalusMaxSlope) {
                throw std::runtime_error("archetypes: wall talus foot gradient rise_m * (1 + curve) / run_m "
                                         "is over 1.0, which is steeper than the character climbs: the apron "
                                         "is meant to be the ramp to the cliff foot, not a second wall");
            }
        }
    }

    // --- ADR-015 decision 6: the sites layer (layer 11) ---------------------
    // Before the spawn block, which resolves near_site_kind against it, and
    // before the biomes, whose names the kinds' biome lists are resolved
    // against once those are read.
    if (root.has("strata")) {
        const jsonlite::Value& sv = root.obj.at("strata");
        t.strata_period = static_cast<float>(sv.number("period_m"));
        t.strata_tilt   = static_cast<float>(sv.number("tilt"));
        if (!(t.strata_period > 0.0f && t.strata_tilt > 0.0f && t.strata_tilt <= 1.0f))
            throw std::runtime_error("archetypes: strata needs period_m > 0 and 0 < tilt <= 1");
    }
    if (root.has("sites")) {
        const jsonlite::Value& sv = root.obj.at("sites");
        SiteTable& st = t.sites;
        st.present = true;
        if (sv.has("spacing_m"))   st.spacing_m   = static_cast<float>(sv.number("spacing_m"));
        if (sv.has("clear"))       st.clear       = static_cast<float>(sv.number("clear"));
        if (sv.has("shore"))       st.shore       = static_cast<float>(sv.number("shore"));
        if (sv.has("blend_sharpen")) st.blend_sharpen = static_cast<int>(sv.number("blend_sharpen"));
        if (st.blend_sharpen < 1 || st.blend_sharpen > 16)
            throw std::runtime_error("archetypes: sites.blend_sharpen must be 1..16");
        const jsonlite::Array& ks = sv.array("kinds");
        if (ks.size() == 0) throw std::runtime_error("archetypes: sites.kinds is empty");
        if (ks.size() > static_cast<size_t>(kSiteKindMax))
            throw std::runtime_error("archetypes: sites holds at most 64 kinds");
        for (size_t m = 0; m < ks.size(); ++m) {
            const jsonlite::Value& c = ks[m];
            if (!c.has("name")) {
                if (c.has("_note")) continue;
                throw std::runtime_error("archetypes: a sites.kinds entry has no name");
            }
            SiteKind k;
            k.name = c.string("name");
            for (size_t q = 0; q < st.kinds.size(); ++q)
                if (st.kinds[q].name == k.name)
                    throw std::runtime_error("archetypes: sites " + k.name + " twice");
            k.radius_m = static_cast<float>(c.number("radius_m"));
            if (c.has("shoulder"))       k.shoulder       = static_cast<float>(c.number("shoulder"));
            if (c.has("shoulder_min_m")) k.shoulder_min_m = static_cast<float>(c.number("shoulder_min_m"));
            if (c.has("spacing_m"))      k.spacing_m      = static_cast<float>(c.number("spacing_m"));
            if (c.has("spread_cos"))     k.spread_cos     = static_cast<float>(c.number("spread_cos"));

            // How many a world: an absolute count drawn per seed, or a
            // density over the land of the biomes it may sit in.
            if (c.has("count")) {
                const jsonlite::Array& cc = c.array("count");
                if (cc.size() != 2) throw std::runtime_error("archetypes: sites " + k.name + ".count needs 2 entries");
                k.count_min = static_cast<int>(cc[0].num);
                k.count_max = static_cast<int>(cc[1].num);
                if (!(k.count_min >= 1 && k.count_min <= k.count_max && k.count_max <= kSiteCountMax))
                    throw std::runtime_error("archetypes: sites " + k.name + ".count needs 1 <= min <= max <= 64");
            } else if (c.has("per_km2")) {
                k.per_km2 = static_cast<float>(c.number("per_km2"));
                if (!(k.per_km2 > 0.0f))
                    throw std::runtime_error("archetypes: sites " + k.name + ".per_km2 must be > 0");
            } else {
                throw std::runtime_error("archetypes: sites " + k.name + " needs count or per_km2");
            }

            if (c.has("where")) {
                const std::string wn = c.string("where");
                if      (wn == "outside") k.where = SITE_OUTSIDE;
                else if (wn == "inside")  k.where = SITE_INSIDE;
                else if (wn == "either")  k.where = SITE_EITHER;
                else throw std::runtime_error("archetypes: sites " + k.name + ".where is not outside, inside or either");
            }
            if (c.has("anchor")) {
                const jsonlite::Value& av = c.obj.at("anchor");
                const std::string to = av.string("to");
                if (to != "spawn")
                    throw std::runtime_error("archetypes: sites " + k.name + ".anchor.to is not spawn");
                k.anchor_spawn = true;
                k.anchor_min_m = static_cast<float>(av.number("min_m"));
                k.anchor_max_m = static_cast<float>(av.number("max_m"));
                if (!(k.anchor_min_m >= 0.0f && k.anchor_max_m > k.anchor_min_m))
                    throw std::runtime_error("archetypes: sites " + k.name +
                                             ".anchor needs 0 <= min_m < max_m");
                if (av.has("landmass")) {
                    const std::string lm = av.string("landmass");
                    if (lm == "any") k.anchor_any_landmass = true;
                    else if (lm == "prefer") k.anchor_prefer_home = true;
                    else if (lm != "home")
                        throw std::runtime_error("archetypes: sites " + k.name +
                                                 ".anchor.landmass is home, prefer or any");
                }
                if (av.has("all")) k.anchor_all = av.boolean("all");
                if (av.has("apart_m")) k.anchor_apart_m = static_cast<float>(av.number("apart_m"));
                if (k.anchor_all && k.per_km2 > 0.0f)
                    throw std::runtime_error("archetypes: sites " + k.name + ".anchor.all needs a count, not a density");
                if (k.anchor_apart_m < 0.0f || (k.anchor_apart_m > 0.0f && !k.anchor_all))
                    throw std::runtime_error("archetypes: sites " + k.name + ".anchor.apart_m wants all, and >= 0");
            }
            if (c.has("order")) {
                const std::string on = c.string("order");
                if      (on == "hash")    k.order = SITE_ORDER_HASH;
                else if (on == "highest") k.order = SITE_ORDER_HIGHEST;
                else throw std::runtime_error("archetypes: sites " + k.name + ".order is not hash or highest");
            }

            if (c.has("needs")) {
                const jsonlite::Value& nv = c.obj.at("needs");
                if (nv.has("max_slope"))      k.needs.max_slope      = static_cast<float>(nv.number("max_slope"));
                if (nv.has("above_sea_m"))    k.needs.above_sea_m    = static_cast<float>(nv.number("above_sea_m"));
                if (nv.has("below_sea_m"))    k.needs.below_sea_m    = static_cast<float>(nv.number("below_sea_m"));
                if (nv.has("near_river_m"))
                    throw std::runtime_error("archetypes: a site's needs.near_river_m was retired at v48 -- "
                                             "layer 5's channels are dry valleys");
                if (nv.has("on_high_ground")) k.needs.on_high_ground = nv.boolean("on_high_ground");
                if (nv.has("on_saddle"))      k.needs.on_saddle      = nv.boolean("on_saddle");
                if (nv.has("beside")) {
                    const jsonlite::Value& bv = nv.obj.at("beside");
                    k.beside_name = bv.string("biome");
                    k.needs.beside_m = static_cast<float>(bv.number("within_m"));
                    if (!(k.needs.beside_m > 0.0f))
                        throw std::runtime_error("archetypes: sites " + k.name + ".needs.beside.within_m must be > 0");
                }
                if (k.needs.above_sea_m > -1.0e8f && k.needs.below_sea_m > -1.0e8f)
                    throw std::runtime_error("archetypes: sites " + k.name +
                                             " asks for above_sea_m and below_sea_m at once");
                if (k.needs.on_high_ground && k.needs.on_saddle)
                    throw std::runtime_error("archetypes: sites " + k.name +
                                             " asks for on_high_ground and on_saddle at once");
            }

            // The stamp: a BLOCK rather than a bare enum, because the
            // interesting cases carry numbers. A row without one places a
            // record and leaves the ground exactly as it found it.
            if (c.has("stamp")) {
                const jsonlite::Value& pv = c.obj.at("stamp");
                const std::string sn = pv.string("kind");
                if      (sn == "none")         k.stamp = SITE_STAMP_NONE;
                else if (sn == "pad")          k.stamp = SITE_STAMP_PAD;
                else if (sn == "sunken_floor") k.stamp = SITE_STAMP_SUNKEN;
                else if (sn == "trench")       k.stamp = SITE_STAMP_TRENCH;
                else if (sn == "bowl")         k.stamp = SITE_STAMP_BOWL;
                else if (sn == "terraces")     k.stamp = SITE_STAMP_TERRACES;
                // ADR-021 phase 6c: a MOUND (a barrow) is the bowl's own
                // paraboloid turned over -- level + height x (1 - u^2) inside
                // the radius, eased back over the shoulder -- so it is the
                // bowl with a NEGATIVE depth and costs no new stamp: the GPU's
                // stamp enum, site_bowl and its dual compile are untouched.
                // Its own name so a sign is never the thing a row says.
                else if (sn == "mound")        k.stamp = SITE_STAMP_BOWL;
                else if (sn == "arch")         k.stamp = SITE_STAMP_ARCH;
                else throw std::runtime_error("archetypes: sites " + k.name + " has an unknown stamp");
                if (pv.has("depth_m")) k.depth_m = static_cast<float>(pv.number("depth_m"));
                const bool mound = sn == "mound";
                if (mound) {
                    if (pv.has("depth_m") || pv.has("rim_m") || !pv.has("height_m") || !(pv.number("height_m") > 0.0))
                        throw std::runtime_error("archetypes: sites " + k.name + " mound needs height_m > 0 and no depth_m or rim_m");
                    k.depth_m = -static_cast<float>(pv.number("height_m"));
                }
                if (pv.has("rim_m"))   k.rim_m   = static_cast<float>(pv.number("rim_m"));
                if (pv.has("steps"))   k.steps   = static_cast<int>(pv.number("steps"));
                if (pv.has("rise_m"))  k.rise_m  = static_cast<float>(pv.number("rise_m"));
                if (pv.has("length_m"))     k.length_m     = static_cast<float>(pv.number("length_m"));
                if (pv.has("half_width_m")) k.half_width_m = static_cast<float>(pv.number("half_width_m"));
                if (pv.has("turn"))         k.turn         = static_cast<float>(pv.number("turn"));
                if (pv.has("segments"))     k.segments     = static_cast<int>(pv.number("segments"));
                if (pv.has("from")) {
                    const std::string fn = pv.string("from");
                    if      (fn == "mean") k.level_from = SITE_LEVEL_MEAN;
                    else if (fn == "min")  k.level_from = SITE_LEVEL_MIN;
                    else throw std::runtime_error("archetypes: sites " + k.name + " stamp.from is not mean or min");
                }
                if (k.stamp == SITE_STAMP_ARCH) {
                    // A span is one straight segment; the rib is half_width_m.
                    if (!(k.length_m > 0.0f && k.half_width_m > 0.0f && k.segments == 1 && k.radius_m >= k.half_width_m))
                        throw std::runtime_error("archetypes: sites " + k.name +
                                                 " arch needs length_m > 0, half_width_m > 0 within radius_m, and segments 1");
                }
                if (k.stamp == SITE_STAMP_TRENCH) {
                    if (!(k.length_m > 0.0f && k.half_width_m > 0.0f &&
                          k.segments >= 1 && k.segments <= kSiteSegMax))
                        throw std::runtime_error("archetypes: sites " + k.name +
                                                 " trench needs length_m > 0, half_width_m > 0 and 1..32 segments");
                    // The claim round a vertex has to cover the channel, or a
                    // tree could stand in the water.
                    if (k.radius_m < k.half_width_m)
                        throw std::runtime_error("archetypes: sites " + k.name +
                                                 " trench radius_m must cover half_width_m");
                }
                if (k.stamp == SITE_STAMP_TERRACES && !(k.steps >= 1 && k.steps <= 8))
                    throw std::runtime_error("archetypes: sites " + k.name + " terraces needs 1..8 steps");
                if ((k.stamp == SITE_STAMP_SUNKEN || k.stamp == SITE_STAMP_TRENCH ||
                     k.stamp == SITE_STAMP_BOWL) && !mound && !(k.depth_m > 0.0f))
                    throw std::runtime_error("archetypes: sites " + k.name + " needs stamp.depth_m > 0");
            }
            if (!(k.radius_m > 0.0f && k.shoulder >= 0.0f && k.shoulder_min_m >= 0.0f))
                throw std::runtime_error("archetypes: sites " + k.name + " needs radius_m > 0");

            const jsonlite::Value& bv = c.obj.at("biomes");
            if (bv.obj.empty())
                throw std::runtime_error("archetypes: sites " + k.name + " needs at least one biome");
            for (jsonlite::Object::const_iterator it = bv.obj.begin();
                 it != bv.obj.end(); ++it) {
                k.biome_names.push_back(std::make_pair(it->first, static_cast<float>(it->second.num)));
            }
            st.kinds.push_back(k);
        }

        // A rock kind BOUND to a site: the name resolved to an index here, as
        // near_ore_kind's is, so no placement rule ever compares a name.
        for (size_t q = 0; q < t.rocks.kinds.size(); ++q) {
            RockKind& rk = t.rocks.kinds[q];
            if (rk.site_name.empty()) continue;
            size_t m = 0;
            for (; m < st.kinds.size(); ++m) if (st.kinds[m].name == rk.site_name) break;
            if (m == st.kinds.size())
                throw std::runtime_error("archetypes: rocks " + rk.name + " wants unknown site kind " + rk.site_name);
            rk.site = static_cast<int>(m);
        }
    }
    // A kind bound to a site in a table that has no sites block would grow
    // nowhere, in silence. Refuse it, as an unknown name is refused.
    for (size_t q = 0; q < t.rocks.kinds.size(); ++q) {
        // v30: a ring-bound kind needs a ring with an apron on it, and the
        // wall block is read after the rocks are, so the check lives here
        // with the site names' resolution rather than in the row's loader.
        // A disabled wall leaves the kind growing nothing, which is the
        // honest reading of "bound to a ring that is not built".
        if (t.rocks.kinds[q].on_wall && t.wall.present && t.wall.talus_rise_m <= 0.0f)
            throw std::runtime_error("archetypes: rocks " + t.rocks.kinds[q].name + " is on_wall, but there "
                                     "is no wall with a talus apron for it to stand on");
        if (!t.rocks.kinds[q].site_name.empty() && t.rocks.kinds[q].site < 0)
            throw std::runtime_error("archetypes: rocks " + t.rocks.kinds[q].name +
                                     " names a site but the table has no sites block");
    }

    if (root.has("spawn")) {
        const jsonlite::Value& sv = root.obj.at("spawn");
        SpawnTable& st = t.spawn;
        st.present = true;
        st.reach_m = static_cast<float>(sv.number("reach_m"));
        if (sv.has("band")) {
            st.band = static_cast<float>(sv.number("band"));
            if (!(st.band > 0.0f && st.band <= 1.0f))
                throw std::runtime_error("archetypes: spawn.band is a share of the land radius, in (0, 1]");
        }
        const jsonlite::Array& req = sv.array("require");
        for (size_t k = 0; k < req.size(); ++k) {
            const jsonlite::Value& c = req[k];
            SpawnCriterion sc;
            const std::string nm = c.string("check");
            if (nm == "near_shore_or_river" || nm == "near_river")
                throw std::runtime_error("archetypes: spawn check '" + nm + "' was retired at v48 -- rivers hold no "
                                         "water (layer 5's channels are dry valleys); near_shore is the sea's edge");
            if      (nm == "near_shore")          sc.check = SPAWN_NEAR_SHORE;
            else if (nm == "near_ore_kind")       sc.check = SPAWN_NEAR_ORE_KIND;
            else if (nm == "near_site_kind")      sc.check = SPAWN_NEAR_SITE_KIND;
            else if (nm == "same_landmass")       sc.check = SPAWN_SAME_LANDMASS;
            else if (nm == "far_from_wall")       sc.check = SPAWN_FAR_FROM_WALL;
            else if (nm == "near_biome")          sc.check = SPAWN_NEAR_BIOME;
            else throw std::runtime_error("archetypes: spawn.require has an unknown check '" + nm + "'");
            sc.what        = c.has("what") ? c.string("what") : std::string();
            sc.kind        = c.has("kind") ? c.string("kind") : std::string();
            sc.within_m    = c.has("within_m") ? static_cast<float>(c.number("within_m")) : 0.0f;
            // far_from_wall reads `min_m` into the same field the near
            // checks read `within_m` into, so the relax ladder's set_within
            // loosens every check with one verb. It is REFUSED without one:
            // the near checks fall back to reach_m when it is 0, and a
            // minimum of "the reach" would be a criterion nothing meets.
            if (sc.check == SPAWN_FAR_FROM_WALL) {
                if (!c.has("min_m"))
                    throw std::runtime_error("archetypes: a spawn far_from_wall needs min_m");
                sc.within_m = static_cast<float>(c.number("min_m"));
                if (!(sc.within_m > 0.0f))
                    throw std::runtime_error("archetypes: a spawn far_from_wall needs min_m > 0");
            }
            if (sc.check == SPAWN_NEAR_BIOME) {
                if (c.has("min_m")) sc.min_m = static_cast<float>(c.number("min_m"));
                if (sc.kind.empty() || !(sc.min_m >= 0.0f) || !(sc.within_m > sc.min_m))
                    throw std::runtime_error("archetypes: a spawn near_biome needs a kind (the biome) and "
                                             "within_m > min_m >= 0");
            }
            st.require.push_back(sc);
        }
        if (sv.has("relax")) {
            const jsonlite::Array& rx = sv.array("relax");
            for (size_t k = 0; k < rx.size(); ++k) {
                const jsonlite::Value& c = rx[k];
                SpawnRelaxStep rs;
                if (c.has("drop")) {
                    rs.verb = RELAX_DROP;
                    rs.index = static_cast<int>(c.number("drop"));
                } else if (c.has("set_reach")) {
                    rs.verb = RELAX_SET_REACH;
                    rs.to = static_cast<float>(c.number("set_reach"));
                } else if (c.has("set_within")) {
                    rs.verb = RELAX_SET_WITHIN;
                    rs.index = static_cast<int>(c.number("set_within"));
                    rs.to = static_cast<float>(c.number("to"));
                } else {
                    throw std::runtime_error("archetypes: a spawn.relax step needs drop, set_reach or set_within");
                }
                if (rs.verb != RELAX_SET_REACH &&
                    (rs.index < 0 || rs.index >= static_cast<int>(st.require.size())))
                    throw std::runtime_error("archetypes: a spawn.relax step names a criterion that is not there");
                st.relax.push_back(rs);
            }
        }
        if (!(st.reach_m > 0.0f) || st.require.empty())
            throw std::runtime_error("archetypes: spawn needs reach_m > 0 and at least one require");
        for (size_t k = 0; k < st.require.size(); ++k) {
            const SpawnCriterion& sc = st.require[k];
            if ((sc.check == SPAWN_NEAR_ORE_KIND || sc.check == SPAWN_NEAR_SITE_KIND) && sc.kind.empty())
                throw std::runtime_error("archetypes: a spawn near_ore_kind / near_site_kind needs a kind");
            if (sc.check == SPAWN_NEAR_ORE_KIND) {
                size_t m = 0;
                for (; m < t.rocks.kinds.size(); ++m)
                    if (t.rocks.kinds[m].name == sc.kind) break;
                if (m == t.rocks.kinds.size())
                    throw std::runtime_error("archetypes: spawn wants unknown rock kind " + sc.kind);
                st.require[k].kind_index = static_cast<int>(m);
            }
            // UN-FAKED at v25. Phase 2 had no sites to look for, so this
            // criterion matched any layer-5b flat site -- 1.7 a seed over the
            // whole disc, which was unmeetable, and it was dropped from
            // `require` rather than tuned. It names a real site kind now.
            if (sc.check == SPAWN_NEAR_SITE_KIND) {
                size_t m = 0;
                for (; m < t.sites.kinds.size(); ++m)
                    if (t.sites.kinds[m].name == sc.kind) break;
                if (m == t.sites.kinds.size())
                    throw std::runtime_error("archetypes: spawn wants unknown site kind " + sc.kind);
                // AN ANCHORED KIND IS CIRCULAR HERE and the loader says so.
                // That kind is placed FROM the spawn, so a spawn criterion
                // searching for one would be asking the world for something
                // that does not exist until the search has finished -- and it
                // would not fail loudly, it would read "no site" on every
                // candidate and walk the whole relax ladder in silence.
                if (t.sites.kinds[m].anchor_spawn)
                    throw std::runtime_error("archetypes: spawn near_site_kind names " + sc.kind +
                                             ", which is anchored to the spawn: the two are circular");
                st.require[k].kind_index = static_cast<int>(m);
            }
        }
    }

    const jsonlite::Array& list = root.array("biomes");
    t.biomes.reserve(list.size());

    for (size_t idx = 0; idx < list.size(); ++idx) {
        const jsonlite::Value& e = list[idx];
        BiomeArchetype b;
        b.name = e.string("name");

        b.area_fraction = e.has("area_fraction") ? static_cast<float>(e.number("area_fraction")) : 0.0f;

        const jsonlite::Array& band = e.array("danger_band");
        if (band.size() != 2)
            throw std::runtime_error("archetypes: " + b.name + " danger_band needs exactly 2 entries");
        b.danger_band_min  = static_cast<float>(band[0].num);
        b.danger_band_max  = static_cast<float>(band[1].num);
        b.danger_preferred = static_cast<float>(e.number("danger_preferred"));
        b.allow_island     = e.boolean("allow_island");
        b.tier             = e.has("tier") ? static_cast<int>(e.number("tier")) : 0;
        b.centre_radius    = e.has("centre_radius") ? static_cast<float>(e.number("centre_radius")) : 0.0f;
        b.reserved         = e.has("reserved") && e.boolean("reserved");

        b.base_elevation = static_cast<float>(e.number("base_elevation"));
        b.amplitude      = static_cast<float>(e.number("amplitude"));
        b.octaves        = static_cast<uint32_t>(e.number("octaves"));
        b.lacunarity     = static_cast<float>(e.number("lacunarity"));
        b.gain           = static_cast<float>(e.number("gain"));
        b.ridge_blend    = static_cast<float>(e.number("ridge_blend"));
        b.flatness       = static_cast<float>(e.number("flatness"));
        b.detail_amp     = e.has("detail") ? static_cast<float>(e.number("detail")) : 0.0f;
        b.detail_fine_amp = e.has("detail_fine") ? static_cast<float>(e.number("detail_fine")) : 0.0f;
        if (e.has("rough")) {
            const jsonlite::Array& r = e.array("rough");
            if (r.size() != 2) throw std::runtime_error("archetypes: " + b.name + " rough needs [lo, hi]");
            b.rough_lo = static_cast<float>(r[0].num);
            b.rough_hi = static_cast<float>(r[1].num);
            if (!(b.rough_lo >= 0.0f && b.rough_hi >= b.rough_lo))
                throw std::runtime_error("archetypes: " + b.name + " rough needs 0 <= lo <= hi");
        }
        if (e.has("strata_m")) {
            b.strata_m = static_cast<float>(e.number("strata_m"));
            // The ring's own no-fold bound: a cut over an eighth of its
            // period makes |d cut / dy| reach 1 and the field folds.
            if (!(b.strata_m >= 0.0f && b.strata_m <= 0.125f * t.strata_period))
                throw std::runtime_error("archetypes: " + b.name + " strata_m must be 0 .. strata.period_m / 8");
        }
        if (e.has("terrace")) {
            const jsonlite::Value& tv = e.obj.at("terrace");
            b.terrace_step  = static_cast<float>(tv.number("step_m"));
            b.terrace_riser = static_cast<float>(tv.number("riser"));
            b.terrace_fine  = static_cast<float>(tv.number("fine"));
            if (!(b.terrace_step > 0.0f && b.terrace_riser > 0.0f && b.terrace_riser < 1.0f &&
                  b.terrace_fine >= 0.0f && b.terrace_fine <= 1.0f))
                throw std::runtime_error("archetypes: " + b.name + " terrace needs step_m > 0, 0 < riser < 1 and 0 <= fine <= 1");
        }
        b.flat_chance    = e.has("flats") ? static_cast<float>(e.number("flats")) : 0.0f;
        if (b.detail_amp < 0.0f || b.detail_fine_amp < 0.0f || b.flat_chance < 0.0f || b.flat_chance > 1.0f)
            throw std::runtime_error("archetypes: " + b.name +
                                     " needs detail >= 0, detail_fine >= 0 and flats in [0, 1]");

        b.overhang_strength = static_cast<float>(e.number("overhang_strength"));
        b.cave_density      = static_cast<float>(e.number("cave_density"));

        const jsonlite::Array& depth = e.array("cave_depth_band");
        if (depth.size() != 2)
            throw std::runtime_error("archetypes: " + b.name + " cave_depth_band needs exactly 2 entries");
        b.cave_depth_min = static_cast<float>(depth[0].num);
        b.cave_depth_max = static_cast<float>(depth[1].num);

        if (e.has("caves")) {
            const jsonlite::Value& cb = e.obj.at("caves");
            auto pair = [&](const char* k, float* out) {
                const jsonlite::Array& a = cb.array(k);
                if (a.size() != 2 || a[0].num < 0.0 || a[1].num < a[0].num)
                    throw std::runtime_error("archetypes: " + b.name + " caves." + k + " needs [lo, hi], 0 <= lo <= hi");
                out[0] = static_cast<float>(a[0].num);
                out[1] = static_cast<float>(a[1].num);
            };
            b.cave_per_km2 = static_cast<float>(cb.number("per_km2"));
            if (b.cave_per_km2 < 0.0f)
                throw std::runtime_error("archetypes: " + b.name + " caves.per_km2 must be >= 0");
            if (b.cave_per_km2 > 0.0f) {
                pair("mouth", b.cave_mouth);
                pair("tunnel", b.cave_tunnel);
                pair("radius", b.cave_radius);
                pair("depth", b.cave_depth);
                pair("chamber", b.cave_chamber);
                pair("chamber_height", b.cave_chamber_h);
                b.cave_turn = static_cast<float>(cb.number("turn"));
                b.cave_chambers = static_cast<int>(cb.number("chambers"));
                b.cave_sealed = cb.has("sealed") ? static_cast<float>(cb.number("sealed")) : 0.0f;
                if (b.cave_chambers < 1 || b.cave_chambers > 4 || b.cave_radius[0] <= 0.0f ||
                    b.cave_chamber_h[0] <= 0.0f || b.cave_sealed < 0.0f || b.cave_sealed > 1.0f)
                    throw std::runtime_error("archetypes: " + b.name + " caves needs 1-4 chambers, radius and chamber_height > 0, sealed in [0, 1]");
            }
        }

        b.material_id        = static_cast<uint32_t>(e.number("material_id"));
        b.water_level_offset = static_cast<float>(e.number("water_level_offset"));

        b.tree_species.assign(t.trees.species.size(), 0.0f);
        b.tree_scale.assign(t.trees.species.size(), 1.0f);
        b.forage.assign(t.forage.species.size(), 0.0f);
        b.rock_density.assign(t.rocks.kinds.size(), 0.0f);
        if (e.has("forage")) {
            const jsonlite::Value& fb = e.obj.at("forage");
            for (jsonlite::Object::const_iterator it = fb.obj.begin(); it != fb.obj.end(); ++it) {
                if (it->first.size() > 0 && it->first[0] == '_') continue;
                size_t k = t.forage.species.size();
                for (size_t m = 0; m < t.forage.species.size(); ++m)
                    if (t.forage.species[m].name == it->first) { k = m; break; }
                if (k == t.forage.species.size())
                    throw std::runtime_error("archetypes: " + b.name + " grows unknown forage " + it->first);
                if (it->second.num < 0.0 || it->second.num > 1.0)
                    throw std::runtime_error("archetypes: " + b.name + " forage " + it->first + " must be in [0, 1]");
                b.forage[k] = static_cast<float>(it->second.num);
            }
        }
        if (e.has("trees")) {
            const jsonlite::Value& tb = e.obj.at("trees");
            b.tree_density = static_cast<float>(tb.number("density"));
            b.tree_cover   = static_cast<float>(tb.number("cover"));
            if (b.tree_density < 0.0f || b.tree_density > 1.0f || b.tree_cover < 0.0f || b.tree_cover > 1.0f)
                throw std::runtime_error("archetypes: " + b.name + " trees density and cover must be in [0, 1]");
            const jsonlite::Value& ws = tb.obj.at("species");
            for (jsonlite::Object::const_iterator it = ws.obj.begin(); it != ws.obj.end(); ++it) {
                size_t k = t.trees.species.size();
                for (size_t m = 0; m < t.trees.species.size(); ++m) {
                    if (t.trees.species[m].name == it->first) { k = m; break; }
                }
                if (k == t.trees.species.size())
                    throw std::runtime_error("archetypes: " + b.name + " plants unknown tree " + it->first);
                if (it->second.num < 0.0)
                    throw std::runtime_error("archetypes: " + b.name + " has a negative weight for " + it->first);
                b.tree_species[k] = static_cast<float>(it->second.num);
            }
            if (tb.has("scale")) {
                const jsonlite::Value& sc = tb.obj.at("scale");
                for (jsonlite::Object::const_iterator it = sc.obj.begin(); it != sc.obj.end(); ++it) {
                    if (it->first.size() > 0 && it->first[0] == '_') continue;
                    size_t k = t.trees.species.size();
                    for (size_t m = 0; m < t.trees.species.size(); ++m) {
                        if (t.trees.species[m].name == it->first) { k = m; break; }
                    }
                    if (k == t.trees.species.size())
                        throw std::runtime_error("archetypes: " + b.name + " scales unknown tree " + it->first);
                    // A scale on a species the biome does not plant does
                    // nothing, which is a typo that would never be noticed.
                    if (!(b.tree_species[k] > 0.0f))
                        throw std::runtime_error("archetypes: " + b.name + " scales " + it->first + ", which it does not plant");
                    if (!(it->second.num >= 0.5 && it->second.num <= 3.0))
                        throw std::runtime_error("archetypes: " + b.name + " tree scale for " + it->first + " must be in [0.5, 3]");
                    b.tree_scale[k] = static_cast<float>(it->second.num);
                }
            }
        }
        if (e.has("rocks")) {
            const jsonlite::Value& rb = e.obj.at("rocks");
            b.rock_cover = static_cast<float>(rb.number("cover"));
            if (b.rock_cover < 0.0f || b.rock_cover > 1.0f)
                throw std::runtime_error("archetypes: " + b.name + " rocks cover must be in [0, 1]");
            const jsonlite::Value& kb = rb.obj.at("kinds");
            for (jsonlite::Object::const_iterator it = kb.obj.begin(); it != kb.obj.end(); ++it) {
                if (it->first.size() > 0 && it->first[0] == '_') continue;
                size_t k = t.rocks.kinds.size();
                for (size_t m = 0; m < t.rocks.kinds.size(); ++m)
                    if (t.rocks.kinds[m].name == it->first) { k = m; break; }
                // A typo would otherwise drop a density in silence, which is
                // a kind that simply never grows anywhere.
                if (k == t.rocks.kinds.size())
                    throw std::runtime_error("archetypes: " + b.name + " grows unknown rock " + it->first);
                if (it->second.num < 0.0 || it->second.num > 1.0)
                    throw std::runtime_error("archetypes: " + b.name + " rocks " + it->first + " must be in [0, 1]");
                b.rock_density[k] = static_cast<float>(it->second.num);
            }
        }

        t.biomes.push_back(b);
    }

    // spawn's near_biome, by index: the spawn block is read before the biomes.
    for (size_t k = 0; k < t.spawn.require.size(); ++k) {
        SpawnCriterion& sc = t.spawn.require[k];
        if (sc.check != SPAWN_NEAR_BIOME) continue;
        for (size_t m = 0; m < t.size(); ++m)
            if (t.biomes[m].name == sc.kind) sc.kind_index = static_cast<int>(m);
        if (sc.kind_index < 0)
            throw std::runtime_error("archetypes: spawn near_biome names unknown biome " + sc.kind);
    }

    // Resolve adjacency_forbid names to a bitmask, applying both directions so
    // the table states the rule once rather than twice. An unknown name is a
    // typo that would otherwise silently drop a constraint, so it is fatal.
    for (size_t i = 0; i < list.size(); ++i) {
        const jsonlite::Array& forbid = list[i].array("adjacency_forbid");
        for (size_t k = 0; k < forbid.size(); ++k) {
            if (forbid[k].type != jsonlite::Value::String)
                throw std::runtime_error("archetypes: adjacency_forbid entries must be names");
            size_t j = t.size();
            for (size_t m = 0; m < t.size(); ++m) {
                if (t.biomes[m].name == forbid[k].str) { j = m; break; }
            }
            if (j == t.size())
                throw std::runtime_error("archetypes: " + t.biomes[i].name +
                                         " forbids unknown biome " + forbid[k].str);
            t.biomes[i].adjacency_mask |= (1u << j);
            t.biomes[j].adjacency_mask |= (1u << i);
        }
    }

    // ADR-021 decision 4 (revised): the mountains, read after the biomes so
    // the mountain row resolves by name.
    if (root.has("mountains")) {
        const jsonlite::Value& mv = root.obj.at("mountains");
        MountainTable& mt = t.mountains;
        mt.present = !mv.has("enabled") || mv.boolean("enabled");
        auto num = [&](const char* k, float& v) { if (mv.has(k)) v = static_cast<float>(mv.number(k)); };
        auto pair = [&](const char* k, float& lo, float& hi) {
            if (!mv.has(k)) return;
            const jsonlite::Array& a = mv.array(k);
            if (a.size() != 2) throw std::runtime_error(std::string("archetypes: mountains ") + k + " needs [lo, hi]");
            lo = static_cast<float>(a[0].num);
            hi = static_cast<float>(a[1].num);
        };
        if (mv.has("count")) mt.count = static_cast<int>(mv.number("count"));
        pair("height_m", mt.height_lo_m, mt.height_hi_m);
        pair("skew", mt.skew_centre, mt.skew_rim);
        pair("density", mt.density_centre, mt.density_rim);
        pair("radius", mt.radius_lo, mt.radius_hi);
        pair("elongation", mt.elong_lo, mt.elong_hi);
        num("radius_min_m", mt.radius_min_m);
        num("asym", mt.asym_hi);
        num("warp", mt.warp);
        num("spur_k", mt.spur_k);
        num("spur_depth", mt.spur_depth);
        num("crag", mt.crag);
        num("crag_period_m", mt.crag_period_m);
        num("land_margin", mt.land_margin);
        num("satellite_chance", mt.satellite_chance);
        num("snowline_m", mt.snowline_m);
        if (mv.has("outer")) {
            const jsonlite::Value& ov = mv.obj.at("outer");
            if (ov.has("count")) mt.outer_count = static_cast<int>(ov.number("count"));
            if (ov.has("min_m")) mt.outer_min_m = static_cast<float>(ov.number("min_m"));
            if (ov.has("t")) mt.outer_t = static_cast<float>(ov.number("t"));
            if (ov.has("spread_cos")) mt.outer_spread_cos = static_cast<float>(ov.number("spread_cos"));
        }
        if (mv.has("near")) {
            const jsonlite::Value& nv = mv.obj.at("near");
            if (nv.has("clear_m")) mt.near_clear_m = static_cast<float>(nv.number("clear_m"));
            if (nv.has("within_m")) mt.near_within_m = static_cast<float>(nv.number("within_m"));
            if (nv.has("max")) mt.near_max = static_cast<int>(nv.number("max"));
            if (!(mt.near_clear_m >= 0.0f && mt.near_within_m >= mt.near_clear_m && mt.near_max >= 0))
                throw std::runtime_error("archetypes: mountains.near wants 0 <= clear_m <= within_m and max >= 0");
        }
        const std::string nm = mv.string("biome");
        for (size_t e = 0; e < t.size(); ++e) if (t.biomes[e].name == nm) mt.row = static_cast<int>(e);
        if (mt.row < 0) throw std::runtime_error("archetypes: mountains biome names unknown biome " + nm);
        if (mt.present) t.biomes[size_t(mt.row)].on_mountain = true;
        // The field's arrays hold 32 massifs, satellites included (field.h
        // kMountainMax; static_assert in world.cpp): a parent may bring up to
        // two, so the count is bounded at a third of that and refused past.
        // count is every massif but the satellites, the outer ones among it;
        // a parent brings at most one satellite.
        if (mt.count < 0 || mt.outer_count < 0 || mt.outer_count > mt.count || mt.count * 2 > 32)
            throw std::runtime_error("archetypes: mountains count (outer included) must be at most 16, with "
                                     "outer count at most count, so it fits the field's 32 with satellites");
        if (!(mt.height_lo_m > 0.0f && mt.height_lo_m <= mt.height_hi_m && mt.radius_lo > 0.0f &&
              mt.radius_lo <= mt.radius_hi && mt.elong_lo >= 1.0f && mt.elong_lo <= mt.elong_hi &&
              mt.asym_hi >= 0.0f && mt.asym_hi < 0.6f && mt.warp >= 0.0f && mt.warp < 0.5f &&
              mt.spur_depth >= 0.0f && mt.spur_depth < 1.0f && mt.crag >= 0.0f && mt.crag_period_m > 0.0f &&
              mt.land_margin > 0.0f && mt.density_centre >= 0.0f && mt.density_rim > 0.0f &&
              mt.outer_min_m <= mt.height_hi_m && mt.snowline_m >= 0.0f))
            throw std::runtime_error("archetypes: mountains needs 0 < height lo <= hi, radius lo <= hi, elongation "
                                     ">= 1, asym under 0.6, warp under 0.5, spur_depth under 1, outer min_m within "
                                     "the heights, and positive periods and margins");
        // The crags are a HEIGHT that fades with the voxel; a crag period
        // under four voxels of LOD 0 is noise nothing can resolve.
        if (mt.crag_period_m < 2.0f)
            throw std::runtime_error("archetypes: mountains crag_period_m must be at least 2 m");
    }

    // ADR-015 decision 6: a site kind's biome list, resolved now that the
    // biomes exist. The list is on the KIND rather than a `sites` map on each
    // biome -- which is how trees, rocks and forage do it -- because a site
    // kind names one or two biomes where a tree species is named by most of
    // them, and ten rows edited to add one kind is how a table drifts. An
    // unknown name is fatal for the rocks' reason: a typo is otherwise a kind
    // that never grows anywhere, in silence.
    for (size_t m = 0; m < t.sites.kinds.size(); ++m) {
        SiteKind& k = t.sites.kinds[m];
        k.biome_min.assign(t.size(), 0.0f);
        for (size_t q = 0; q < k.biome_names.size(); ++q) {
            size_t b = t.size();
            for (size_t e = 0; e < t.size(); ++e)
                if (t.biomes[e].name == k.biome_names[q].first) { b = e; break; }
            if (b == t.size())
                throw std::runtime_error("archetypes: sites " + k.name + " wants unknown biome " +
                                         k.biome_names[q].first);
            const float w = k.biome_names[q].second;
            if (!(w > 0.0f && w <= 1.0f))
                throw std::runtime_error("archetypes: sites " + k.name + " biome " +
                                         k.biome_names[q].first + " needs a weight in (0, 1]");
            k.biome_min[b] = w;
        }
        k.biome_names.clear();
        if (!k.beside_name.empty()) {
            for (size_t e = 0; e < t.biomes.size(); ++e)
                if (t.biomes[e].name == k.beside_name) k.needs.beside = static_cast<int>(e);
            if (k.needs.beside < 0)
                throw std::runtime_error("archetypes: sites " + k.name + ".needs.beside names no biome " +
                                         k.beside_name);
        }
    }

    validate_archetypes(t);
    return t;
}

}  // namespace worldgen
