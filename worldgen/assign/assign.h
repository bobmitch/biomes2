// Layer 3 -- quota assignment. Runs once per world on the CPU and uploads a
// small buffer. This is the layer that makes "every biome, every seed, in a
// known proportion" true by construction.
//
// Portable C++, no host dependencies (CLAUDE.md invariant 1). It takes cells
// and their danger values as input and knows nothing about how either was
// produced -- no noise, no field function, no graphics.
#pragma once
#include <vector>
#include <cstdint>
#include "archetypes.h"

namespace worldgen {

struct CellRecord {
    float cx = 0.0f, cz = 0.0f;  // centroid in world metres, centred on origin
    float land_area = 0.0f;      // m^2 of LAND in this cell -- not total cell area
    float total_area = 0.0f;     // m^2 of disc covered by this cell
    float danger = 0.0f;         // D at the centroid, [0,1]
    float norm_area = 0.0f;      // (r/R)^2 at the centroid; diagnostics only
    // Given a biome by layer 3: holds more than WorldParams::land_cell_share
    // of land, which is ANY land since v22, so a coast's mostly-sea cells
    // count and every dry point has a land cell in reach.
    bool  is_land = false;
    // ADR-021 phase 3: the land in this cell that the OUTER RANGE made (the
    // range term above both the sea and the continent noise), and its mean
    // range height in mask units. A cell more than half range land is the
    // range's, placed by geometry; the height orders it for the high row.
    float range_land = 0.0f;
    float range_m = 0.0f;

    // More than half land: what `is_land` meant before v22. The tools'
    // cell-graph readings (landmasses, the spawn cell, the per-biome density
    // samples and the hash's tile sites) keep this meaning, because a cell
    // holding a sliver of beach joins islands across open water and puts its
    // site out at sea.
    bool mostly_land() const { return total_area > 0.0f && land_area > 0.5f * total_area; }
};

// Undirected neighbour graph over cells, CSR form.
struct CellGraph {
    std::vector<int> offset;  // size cells+1
    std::vector<int> list;
};

// How a biome stops accepting cells once it approaches its quota.
enum QuotaMode {
    // The original specification: a biome stays a candidate while any quota
    // remains, so it can overshoot by almost a whole cell. Retained only to
    // reproduce the measurement -- it misses the +/-10% quota requirement on
    // 200 seeds out of 200.
    QUOTA_DOC = 0,
    // The default. Stop accepting once less than half a cell of quota
    // remains, so the rounding error is symmetric rather than always
    // positive and stops accumulating onto the last biome in sort order.
    QUOTA_HALF_CELL = 1,
    // No hard gate: being ahead of schedule is a cost rather than a bar.
    // Measured at 83% mean quota error -- the hard gate is what *makes* the
    // guarantee and cannot be relaxed into a preference. Kept as a signpost.
    QUOTA_SOFT_FILL = 2
};

struct AssignParams {
    // Cost subtracted per already-assigned neighbour sharing the candidate
    // biome. Clumps cells into patches without touching quota granularity,
    // because the quota gate below is hard.
    float contiguity_bonus = 0.10f;
    // Cost added when an assigned neighbour forbids the candidate. A cost, not
    // a constraint, so the solver can never deadlock.
    float adjacency_penalty = 10.0f;

    int   quota_mode  = QUOTA_HALF_CELL;
    float fill_weight = 2.0f;   // QUOTA_SOFT_FILL only

    // --- ADR-015 decision 3: the wall ---
    // This seed's solved ring, as a NORMALISED radius; 0 means no wall and no
    // filter, which is the world before it. Set by build_world from
    // SeedWorld::r_wall -- it is per seed, not a tuning knob, and it rides
    // here because this is what layer 3 is handed.
    float r_wall = 0.0f;
    // Rows with 0 < tier <= outside_tier may only take cells whose centroid
    // lies OUTSIDE the ring. A hard filter, not a cost: the point of the wall
    // is that the start tier is on one side of it, and a cost can always be
    // outvoted. Higher tiers are not filtered either way -- the pocket
    // allowance in the ring's radius is the room they have outside it, and
    // the danger wobble is what puts them there.
    int   outside_tier = 0;
    // WallTable::inside_pull, copied in by build_world beside r_wall.
    float inside_pull = 0.0f;

    // --- patch repair (post-pass) ---
    // The contiguity bonus in the assignment cost does nothing, because cells
    // are assigned in danger order: a cell's already-assigned neighbours are
    // the ones danger_preferred would have matched anyway, so the bonus can
    // only agree with a decision already made. Patch size therefore has no
    // working control during assignment.
    //
    // This pass supplies one. It swaps biome LABELS between pairs of cells,
    // which leaves every biome's cell count exactly unchanged -- presence
    // cannot break, and only area drifts, by the difference in cell size.
    int   repair_passes = 4;          // 0 disables; converges by about 4
    float repair_danger_weight = 2.0f;  // cost per unit of danger displacement
    float repair_quota_budget = 0.5f;   // allowed area drift, in mean cells
    // Gain per adjacency violation removed. The greedy pass treats
    // adjacency_forbid as a cost so it can never deadlock, which means it can
    // leave violations behind; this makes the repair pass seek them out rather
    // than merely avoid adding more.
    float repair_adjacency_weight = 10.0f;
};

struct AssignStats {
    int   land_cells     = 0;
    int   relaxed_cells  = 0;  // no in-band candidate had quota left
    // ADR-015 decision 2: cells claimed by a geometric row before the main
    // loop, and the land area taken out of the quota denominator with them.
    int    centre_cells  = 0;
    double centre_area   = 0.0;
    int    range_cells   = 0;     // ADR-021 phase 3: placed by the outer range
    double range_area    = 0.0;
    // Cells outside the ring that an outside-tier row did NOT take: the
    // pocket reading, which is what the allowance in r_wall is spent on.
    double outside_area  = 0.0;        // land outside the ring that was assigned
    double outside_other_area = 0.0;   // ... of it, what went to a higher tier
    int   overflow_cells = 0;  // every quota exhausted; band ignored too
    // Mean size of the candidate set in pass 1. If this is ~1 the cost
    // function is inert and quota exhaustion is deciding everything.
    float mean_candidates = 0.0f;
    int   swaps = 0;         // label swaps applied by the repair pass
};

// out_biome is sized to cells.size(); ocean cells get -1.
void assign_biomes(const std::vector<CellRecord>& cells,
                   const CellGraph& graph,
                   const ArchetypeTable& table,
                   const AssignParams& params,
                   std::vector<int>& out_biome,
                   AssignStats& stats);

}  // namespace worldgen
