# Voxel World Generation — Design Doc

Draft · last updated 2026-11-23 · this file is canonical

## Summary and key decisions

A single-seed, radially-structured voxel world of 10–20 km radius, generated as a pure function and stored only where the player has changed it. Biome placement is a constrained assignment over Voronoi regions rather than noise thresholding, which is what makes "every biome, every seed, in a known proportion" a guarantee instead of a hope.

| Decision | Choice | Rationale |
| --- | --- | --- |
| Biome placement | Quota-assigned Voronoi regions, ordered by a radial danger field | Presence and area are guaranteed by construction; noise thresholds can't promise either |
| Radial banding | Equal-**area** rings, `r_k = R·√(k/N)` | Disk area grows as r²; linear rings give the inner band a few percent of the world |
| Base terrain storage | None — regenerated on demand from the field function | A 20 km world at 0.5 m is 6.4×10⁹ columns; even the heightmap can't be precomputed |
| SVDAG contents | Player edits only, as a sparse delta over the function | Edits dedup extremely well; noise terrain does not |
| Field function language | Ordinary C++ that also compiles as HLSL behind a vector header ([ADR-001](adr-001-field-function-authority.md), [ADR-002](adr-002-drop-wgsl-native-viewer.md)) | WGSL permits reassociation and FMA fusion with no opt-out (§15.7.5), so it cannot be the determinism authority. C++ can, and HLSL is the same text. WGSL went with the browser prototype that was its only consumer |
| Prototype environment | Native C++ throughout ([ADR-002](adr-002-drop-wgsl-native-viewer.md)) | A browser prototype tunes against a translation of the generator on a backend that may reassociate; a native viewer runs the shipping code |
| Repository | One repo, several build systems | The shader source is shared verbatim by both tracks; a repo boundary through it guarantees drift |
| Physics shapes | `HeightFieldShape` by default, `MeshShape` only for overhangs and edited chunks | Cooking and query cost differ by an order of magnitude, and most chunks are 2.5D |

The two prototype tracks are independent and can run in parallel. Track B (C++ pipeline) should be built against a trivial analytic world — a sine heightfield and a sphere — so that pipeline bugs are never confused with worldgen bugs.

## Goals, constraints and non-goals

The generator must satisfy six hard requirements; everything else in this document is in service of them.

1. **Bounded disc world.** Radius `R` is a parameter, 10 km or 20 km. 10 km is Valheim scale (314 km²); 20 km is 1,257 km², four times that.
2. **The edge tapers.** Land falls away to deep ocean before `r = 1`, and there is a hard terminator past it. No invisible wall.
3. **Every biome appears in every seed.** Not probabilistically — by construction, verified by an automated test over N seeds.
4. **Roughly equal measure per biome.** Each biome's share of land area falls within a stated tolerance of its quota, every seed.
5. **Calm near the centre, hostile at the rim.** Biome placement is ordered by distance from world centre, with enough noise that it never reads as concentric rings.
6. **Volumetric and destructible.** Caves and overhangs exist; the player can dig. This rules out a pure heightmap representation, though most of the world is locally 2.5D and that fact is exploitable.

**Soft goals.** Deterministic from a 64-bit seed on any machine. World generation parameters tunable without a recompile during prototyping. Generation cheap enough to run per-chunk on demand rather than precomputed.

**Non-goals for this document.** The gameplay loop, progression and the concrete biome list — all of which are expected to churn. The generator is therefore written against an abstract biome *contract* (see below) and knows nothing about what a biome means. Networking, persistence format and art direction are also out of scope here.

**Known tension.** Requirements 4 and 5 fight each other if handled naively, because disc area grows as r². This is addressed in the area budget section and is the single most likely thing to be got wrong.

## Generation pipeline overview

The expensive, global reasoning happens once per seed on the CPU and produces a small buffer. Everything after that is a pure function of position, evaluated per sample on the GPU, with the edit overlay as the only state in the system.

```mermaid
%%{init: {'flowchart': {'wrappingWidth': 340}}}%%
flowchart TB
  subgraph INIT["World init · CPU"]
    direction LR
    C["<b>Region cells</b><br/>blue-noise scatter<br/>warped Voronoi"]
    Q["<b>Quota assignment</b><br/>sort cells by danger<br/>fill per-biome quotas"]
    RV["<b>River tracing</b><br/>steepest descent to ocean<br/>coarse grid"]
    C --> Q --> RV
  end
  subgraph FIELD["Per sample · GPU"]
    direction LR
    L0["<b>Continent mask</b><br/>fBm, centre bias<br/>edge taper"]
    L1["<b>Danger field</b><br/>normalised area<br/>plus noise wobble"]
    L4["<b>Height blend</b><br/>per-biome profiles<br/>over a shared base"]
    L6["<b>3D density</b><br/>overhangs and<br/>the cave field"]
    L0 --> L1 --> L4 --> L6
  end
  E["<b>Edit overlay</b><br/>player edits only, absolute density"]
  M["<b>Edits override the field function</b>"]
  SN["<b>GPU surface nets</b><br/>one dispatch per dirty chunk<br/>emits a 2.5D classification bit"]
  R["<b>High-resolution mesh</b><br/>to the graphics pipeline<br/>chunk-local 16-bit vertices"]
  P["<b>Low-resolution mesh</b><br/>async readback, then Jolt<br/>HeightField, or Mesh if edited"]
  INIT -- "cell, biome and river buffer" --> FIELD
  FIELD -- "field(p)" --> M
  E --> M
  M --> SN
  SN --> R
  SN --> P
```

The layers are specified individually below. Note where the two phases meet: the CPU half decides *which biome goes where*, the GPU half decides *what the ground looks like there*, and they communicate through one read-only buffer of a few thousand records. That boundary is what keeps the per-sample cost low enough for a world that is never stored.

## Layer specification

Seven layers, each independently tunable and independently testable. Layers 0–2 are evaluated per-sample in the shader; layer 3 is a CPU preprocess at world init; layers 4–6 are per-sample again.

### Layer 0 — continent mask and edge taper

Normalise `r = length(p.xz) / R`, then:

```
base   = fbm(p.xz * f_c) + o
t      = smoothstep(0, 0.40, r)
h_base = lerp(smax(base, F, k), base, t) - B * smoothstep(0.80, 1.0, r)

smax(a, b, k) = 0.5*(a + b + sqrt((a-b)^2 + k)) - 0.5*sqrt(k)
```

The fBm term is 4–6 octaves with a base feature size of 2–8 km. The `smax` term guarantees a home landmass at the centre regardless of seed. The last is the taper. Past `r = 1.0`, subtract a large constant so terrain drops away into void — the Valheim world-edge waterfall, which is the cheapest honest terminator.

**The home-landmass guarantee is a floor, not a lift, and that distinction is the whole of it.** An earlier draft used an additive dome, `A·(1 - smoothstep(0, 0.25, r))` with `A = 0.70`. Against a continent fBm with a standard deviation of 0.224 that is a +3.1σ bias at the origin, so the world's highest point landed within 640 m of the centre on **59 of 64 seeds**, and within `r < 0.25` on all 64. Every seed grew the same mountain in the same place. A floor only raises ground that was already below it, so the peaks stay where the noise put them: peaks inside `r < 0.25` fall to 2/64, and the central disc becomes *more* reliably land (90.6% → 95.6%), because a floor is a more direct statement of the thing actually wanted.

Blend the floor out across `r` rather than letting `F` fall to zero. `smax(base, 0, k)` is a soft ReLU, and using it world-wide clamps every ocean to a uniform shelf — measured interior ocean depth collapses sevenfold.

Relief is therefore layer 4's job, via the per-biome profiles, which is where it is controllable per biome. A mountain *near* spawn belongs in layer 3's adjacency cost, where it lands somewhere different each seed; a layer-0 dome puts it in the same place forever.

Use OpenSimplex2 or simplex-family noise, not classic Perlin. Perlin's axis-aligned gradient artifacts are invisible at 10 m and glaring at 5 km, which is exactly the scale this layer works at.

**The land has a radius of its own since v38** (ADR-021 phase 2). The disc is `R` = 12 km and the land `L` = 10 km (`WorldParams::land_radius`); the taper is `smoothstep(0.80 e, e, r)` with `e = L / R`, and the danger field's `r_land`, the start's band and the land fraction are shares of the land, not of the disc. At `L = R` every one of those is the old arithmetic bit for bit: `validate --radius 10000 --no-regime-bias` reproduced v37's golden hashes until v38's two placement fixes (a single surface under anything stood on the ground; the drowned temple's slope), which move 5 of the 8 by themselves. The 2 km between the land and the rim is sea, the room ADR-021's outer range is built in. The river flood's grid is a CELL (`river_cell`, 78.125 m) rather than a count, so a river's catchment does not grow with the disc.

**The regime has a radial bias** (ADR-021 decision 3, `layer0_regime_bias`): standard deviations added to the regime as a function of `t = (r / (r_land L))^2`, the danger rings' own coordinate -- `+1.5` at the centre fading out by `t = 0.12`, `-1.0` from `0.12` to `0.40`, held, and gone again over the rim's ring (`0.8` to `1`). Added to the regime rather than to the mask, because the regime already moves both halves of "continental": the mask's offset and the fine noise's weight. The rim is left alone because it is the outer range's, and islets there are a tall biome meeting the sea, which LOD agreement cannot pass (1.07 voxels with the bias held to the edge). The bias's own land offset (`regime_bias_land`) keeps the 29.4% mean.

### Layer 0, proposed: land as a lottery with fences

> **Shipped in part in v18.** No centre floor (item 3), and the regime field and the fine continent noise (item 2) at fixed values chosen by eye in the viewer: regime 7 km at 0.028 mask per std, mean 0; fine noise 1564 m, weight 0.63 at an average regime and 0.34 less per std; land_offset -0.05442. Over 200 seeds: 34.4 landmasses, the spawn's holding 21.6% of the land, 29.4% land (seeds 25.5-33.3%), 22.6% of land on foot from spawn, every biome on foot on 82 seeds and only one on 28; 2.8 flat sites a seed and 66 river segments, both expected and the flat sites welcome (building sites are meant to be dug). Validation as shipped: land fraction's mean target moved to 29.4% and its per-seed floor to 25% (not the "no seed over 40%" below, since the knee is off); home landmass became a reading, as the table below proposes; throughput's guard 400 -> 1600 ns (layer 0 is ~440 ns on the dev machine, 787 on CI's Windows runner, 418 on Linux). Still prototype, off by default: the per-seed draws (1), the shelf (4; not wanted -- separated islands are the point), the knee (5), and re-solving the offset after the knee (6). Agreed in discussion on 2026-11-23 as the direction for layer 0; every part is a `WorldParams` field. Explore it in `view.exe` (the right-hand column, plus centre floor and the regime in the left), sweep it with `validate` (`--centre-floor`, `--regime-feat/-mean/-amp`, `--regime-draw` with `--regime-{feat,mean,amp}-range lo hi`, `--fine-feat/-weight/-regime`, `--shelf-width/-depth/-regime`, `--knee`, `--knee-k/-c`), and walk it in the engine with `BIOMES_L0="key=value,..."` (same names, snake_case). The GPU evaluates it too: `--probe-field` agreed to 15 µm at a shelf point with the knee biting. The field is `Layer0Params` / `layer0_noise` / `shelf_depth_at` in `worldgen/shaders/field.h`; the knee is `apply_land_knee` in `world.cpp`; the readings are `tools/shared/reach.h`. The numbers below are still starting points for a sweep.
>
> As built: the regime is normalised to standard deviations (a 3-octave fbm's std is 0.248), so `regime_amp` is mask offset per std and `fine_regime` is fine weight per std, lower regime giving more fine noise. The coarse/fine blend divides by `sqrt((1-w)^2 + w^2)` so mixing the two noises does not change how much land a region holds. The shelf is `depth·t/(t+0.1) + scale·u·t^4/(1+t^4)`, `t = u / width`, `u` the mask below sea level. The knee measures on a 256² grid, bisects 16 times, and takes ~25-35 ms a seed. The global offset is NOT re-solved after the knee yet (item 6).
>
> First readings, 200 seeds (`validate`, the `islandness` lines). A: centre floor 0, regime amp 0.1, fine weight 0.3 from the regime at 0.25/std, shelf width 0.06 at 0.3/std, knee. B: as A but the regime drawn per seed (size 2.5-8 km, mean ±0.05, amp 0-0.15) and offset -0.02.
>
> | | today | A | B |
> | --- | --- | --- | --- |
> | land, mean (range) | 32.1% (27.6-38.1) | 29.6% (24.4-34.4) | 32.9% (25.9-37.9) |
> | before knee, max | -- | 34.3% (never bit) | 41.8% |
> | landmasses / seed | 8.1 | 22.2 | 19.1 |
> | spawn landmass, share of land | 66.9% (min 12.8) | 33.9% (min 0.1) | 43.3% (min 0.1) |
> | on foot from spawn, share of land | 68.6% (12.3-97.7) | 48.9% (0.6-94.4) | 62.5% (3.4-98.4) |
> | every biome on foot | 187 / 200 | 162 / 200 | 177 / 200 |
> | shelf (water < 0.85 m), km² / seed | 2.2 | 12.0 | 12.5 |
> | layer 0 cost (validate throughput) | 189 ns | 448 ns | 434 ns |
>
> What fails, as expected: `land fraction` (A's mean is 29.6% with the floor gone and the offset not re-solved; B has one seed under 26%), `home landmass` (a 1-cell start is now possible) and the golden hashes. Also `throughput`, over its 400 ns guard: the regime and the fine noise are two more fbm stacks per sample. A also failed `blend seams` on one seed, 0.066 m on the 3D term against the 0.05 m limit (B passed, worst 0.016 m); not looked into.

**The problem.** Water exploration is meant to be central to the game, and most seeds still give the player a central continent: at v16, 8.1 landmasses a seed, but the spawn landmass holds 67% of all land. Land fraction is not what causes this any more. At a 32% mean the world is already below the percolation threshold ([`tools/validate/README.md`](../tools/validate/README.md) §8). Two things in this layer are:

- **The home-landmass floor is a continent.** `centre_floor` 0.20, blended out over `smoothstep(0, 0.40, r)`, against noise with a standard deviation of about 0.22, makes a disc about 3 km in radius almost certainly land: roughly 30 km² of the ~100 km² a 32% world has. Nearby blobs attach to it.
- **There are only about a dozen continent blobs in the world.** A 5.2 km feature on a 20 km disc. Below percolation the landmass count goes roughly as area / feature², so few blobs means few landmasses, each large. §8's "finer continent noise does not help" was measured at 55% land, above the threshold, and does not carry over.

**The principle: random inputs, fenced outputs.** Every seed draws its own land character, and the generator fences only the outcomes that are bad for the game. How lucky a start is gets left to chance and is **never tuned to a rate**. A start can be a bare islet or a mainland you can walk across several biomes on, and finding the second is luck, not something the generator hands out on a schedule.

What does not change: water is spacing, not structure. Biomes and danger stay the patchwork layer 3 lays over whatever land exists, still radial, still quota-matched to land area. Islands made here are land, so layer 3 assigns them like any other land. The unbuilt island-clusters work below (biomes placed on ocean cells) is a separate gap and this does not touch it.

**1. Per-seed draws.** Three values, each from its own feature seed (`hash64(world_seed ^ FEATURE_ID)`, invariant 4), fixed for the whole seed:

| Draw | What it sets | Range to sweep |
| --- | --- | --- |
| Regime scale | The size of the regime field's features | Large: 6–10 regimes over the disc, ~6–8 km across. Small: many, ~2–3 km across |
| Regime mean | Whether the seed leans archipelago or continental | Centred so the mean land fraction comes out at its target |
| Regime amplitude | How much one part of the world differs from another | From near-uniform to strongly mixed |

A noise frequency that is constant for a whole seed is not the "never blend noise parameters" mistake: that is about varying them across space inside one world.

**2. The regime field.** A low-frequency fBm at the seed's regime scale. It sets, locally:

- **The land offset.** Where the regime is high, local land is above the percolation threshold and joins into continental areas. Where it is low, land falls below the threshold and breaks into islets and open sea.
- **The mix of two continent noises.** A coarse one (~5 km, continental shapes) and a fine one (~1.5 km, islets), weighted by the regime. Their *outputs* are blended, which is allowed; their frequencies stay fixed.

So "dozens of small islands" against "several large ones" is decided per seed by the draws, and within one seed per region by the field.

**3. No centre floor and no centre bias.** `centre_floor` goes. Nothing nudges the odds near the centre either: an additive bias would be a dial on how often a start is good, which is exactly what is being left alone. The spawn rule (`find_spawn`) is unchanged, and it has its own practical minimum. It wants a point that is mostly the calmest biome, 1.5 m dry, with a 60 m ring of dry, gentle, calm ground round it, and takes the passing point nearest the centre. So the smallest start that passes strictly is about 150 m across, and an islet at the centre too small to pass is skipped for the nearest one that does. That is the spawn rule, not a guarantee of size, and it stays. When nothing passes, `find_spawn` already falls back to the driest, calmest point it found.

**4. A shelf, for wading.** Today the seabed is the continent mask times `continent_scale` (140 m) with nothing in between, so it drops steeply from every coast. The mapping from mask to depth gets a shelf: nearly flat just under sea level, then falling to deep water further out. Two islands close together, with the mask sagging only slightly between them, are then joined by a bar or a flat you can wade, while open water stays deep. This is a curve in the mapping, not a clamp: a world-wide `smax(base, 0)` is the soft-ReLU trap above, which collapsed interior ocean depth sevenfold. The regime can scale the shelf's width, so archipelago regions read as shallow seas and continental coasts drop off faster. The curve must be rational (invariant 9).

Wading is the only crossing that counts as "on foot". The threshold is the physics' own: `PhysicsWorld::kSwimLeave` (0.85 m), the depth under which a swimmer stands up again. Readings use still-water depth. Weather cannot make a flat deeper, only rougher, and `ww_depth_factor` caps the waves over it at 0.55 × depth.

**5. A ceiling on land, approached softly.** Total land is part of the lottery, but a world over about 40% land feels too land-heavy. Each seed's raw land fraction `L` goes through a knee:

```
L' = L                                     if L <= k
L' = k + (c - k)·(L - k) / ((L - k) + (c - k))   if L > k

k = 0.35 (the knee), c = 0.40 (the ceiling, approached, never reached)
```

The curve keeps its slope at the knee, so a seed just over 35% is barely touched. At the top, a raw 40% comes out at 37.5% and a raw 50% at 38.75%. A hard clamp would stack every land-heavy seed at exactly 40%; the knee spreads them over 35–40%. World build then lowers that seed's offset until its land is `L'`. This is a bisection on a coarse grid, about a dozen layer-0 passes, comparing land counts only, so it is invariant 9-safe. The offset is already a parameter of `layer0_height`, so the GPU receives it the way it does now. The cost is a guess until measured.

A useful side effect: trimming a land-heavy seed pushes it back below percolation, so what it breaks up first is the continent.

**No floor, for now.** A very low-land seed still places every biome, since quotas are shares of land, just as smaller patches. Whether a seed can feel empty rather than unlucky gets judged on the sweep's low tail before anyone adds a floor.

**6. One global offset.** The base offset is still solved once across all seeds, after the knee, so the *mean* land fraction stays a stated target (32% today). It is not solved per seed, because the per-seed spread is part of the lottery.

**Validation changes**, when built:

| Check | Today | Proposed |
| --- | --- | --- |
| Land fraction | Each seed within ±5% of the target | **Asserted:** no seed over 40%. The mean within a narrow band of the target, as a drift guard. The distribution is printed |
| Home landmass | Spawn landmass ≥ 16 cells | **A reading.** A bare islet is an allowed start |
| Spawn | Flat, coastal, calmest biome | **Still asserted** that a spawn exists. The strict count (24 of 24 today) will fall, and that is a reading |
| Islandness | Landmass count, spawn's share of land | Adds the seed's three draws; land and biome count reachable from spawn on foot (land plus water under 0.85 m); shelf area |
| Quota | ±10% per biome | Unchanged, and the one to watch: a low-land seed has fewer cells, so presence holds but accuracy may slip. The fixes, if it does: smaller cells, or a tolerance that widens with less land |

**Luck still has a rate.** How often a start is good follows from land %, the regime's size and strength, and the shelf's width. Each of those gets tuned for its own reasons, and each moves the odds as a side effect. So the reach reading is printed and **never aimed**. It is there to catch the extremes: good starts on 1 seed in 200, or on 9 in 10. At either end it stops feeling like luck.

**Expect downstream:** small islands carry few rivers (a river needs a catchment) and few flat sites. Both are correct, but they will show in the per-biome counts.

**For the sweep to settle:** the regime scale range; the coarse and fine feature sizes; the regime amplitude range; the shelf's depth and width; the mean land target under the knee. Judge them on the contact sheet, with the readings beside it.

### Layer 1 — danger field
> **Inverted since v23** (ADR-015 decision 1): `D = saturate(1 - (r / r_land)^2 + w*fbm)`, `r_land` 0.85. `1 - r^2` is the area OUTSIDE radius r, so the equal-area argument below holds unchanged and only the sign of the ordering moves: the calm start is the outer land ring and Olympus is the centre. `w` and its 2 km feature are untouched -- the wobble is still what puts a hostile pocket within sight of spawn. `WorldParams::danger_invert` off is the old world bit for bit (`validate --no-invert`, `BIOMES_L0="danger_invert=0"`).
>
> Measured over land, 16 seeds: the inverted field reads 1.0 on **6.2%** of land where the old one reads 0.0 on **12.8%**. The pile-up changes ends and gets smaller, and the old flat band is where meadows and forest live without trouble -- so the inner biomes meeting a flat band is the same situation mirrored, not a new problem. The worst Spearman is -0.83 against +0.95, past the 0.80 bar either way.
>
> **`danger_preferred` runs in TIER order since v23**, because layer 3 orders by danger and nothing else: wetland 0.28 -> 0.40, badlands 0.48 -> 0.52, ashlands 0.68 -> 0.62, highland 0.38 -> 0.72, taiga 0.58 -> 0.80, glacier 0.79 -> 0.88, rift 0.90 -> 0.94, with the bands widened to match. Left as they were, wetland and highland sat in the band OUTSIDE the wall and took the start tiers' land before they reached it: quota missed by 80%.


`D(p) = saturate(r² + w · fbm_low(p.xz))`, where `r²` is normalised **area**, not normalised radius — see the area budget section below, which is the authority on this. **Measured settings: `w = 0.60` with a 2 km feature size**, not the 0.15–0.25 at 3–6 km first guessed here. At `w = 0.20` every seed reads as a dartboard — same silhouette, glacier always on the coast — and no assertion catches it, because Spearman sits at 1.00 throughout. Only the contact sheet shows it. A 2 km feature on its own fragments the assignment into speckle; it reads as zones because the layer-3 repair pass restores patch size independently.

This is the "distance from centre" axis, softened. The wobble buys an occasional hostile pocket within sight of spawn and a calm valley at the rim — the thing that stops a radially-ordered world from reading as a dartboard. `w` is the single most important feel parameter in the generator; expose it prominently in the prototype.

### Layer 1b -- Olympus and the wall (v23, ADR-015 decisions 2 and 3)

Two features that exist because the danger field now runs inward, both solved per seed and both upstream of the golden hash. [ADR-015](adr-015-world-layout-and-progression.md) is the authority on what they are FOR.

**The Olympus centre.** `centre_floor` 0.20 comes back, with an additive **dome** of 0.70, both blending out by `centre_radius` 0.20. This is the dome layer 0's own section rejects, and the objection stands: an additive bias at the centre puts the world's highest point in the same place on every seed, measured here at 24 of 24. For Olympus that is the specification rather than the fault.

The blend-out radius (0.20) is **not** the radius the biome claims (0.12), and that distinction was measured the hard way: the lift fades to nothing AT the blend radius, so blending out at the claim leaves the claimed disc's own rim unlifted -- 73% land inside r 0.12, minimum 55%. Blending out at 0.20 gives **99.7%**, minimum 98.2%. Further out buys the last 0.3% and costs land fraction (0.24 reads 31.3%, past the check's band). The dome adds about 1.2 points of land: 29.4% -> 30.6%.

**`olympus` is a tenth biome row placed by GEOMETRY, not by quota** (`centre_radius` on the row). It takes every land cell whose centroid is inside r 0.12 and no other cell, and its land leaves the denominator before the nine quotas are computed. Not a quota, because its disc is a FIXED 4.5 km2 while a seed's land runs 84-107 km2: its share swings +-13% around any fixed `area_fraction`, against a +-10% quota tolerance, so a fixed fraction fails on both tails. Measured, it takes 4.7% of land (min 3.8%).

**The wall** is one closed ring over land and sea alike, at a radius solved per seed so the land outside it is the start tiers' quota plus a pocket allowance. `archetypes.json`'s `wall` block: `outside_tier` (rows at or under this tier may only take cells outside the ring -- a hard filter in layer 3's candidate list, kept in all three passes), `pocket`, `width_m`, `taper`, `rise_m`, `abs_m`, `inside_pull`.

- **The radius** is a bisection against a **radial land histogram** the world-build raster fills as it goes, so the solve costs no field evaluation at all. Not over land CELLS, which is where the ADR put it: a cell is ~360 m across and the per-seed spread of the answer is ~600 m, so a cell solve would quantise away most of what solving per seed buys. Measured: r_wall **0.691** (0.663-0.721), 30.7% of land outside, exactly what was asked for.
- **The crest is ONE height per seed**, solved by walking the ring on the world without the wall and clearing the highest ground in its band by `rise_m`. "The local ground plus a rise" is NOT closed and the acceptance check caught it: `wall_apply` lifts terrain where its shape is 1 and leaves it alone at the skirt's foot, so a relative crest climbs with any hillside the ring crosses and a player walks in over the top and DOWN onto ground that was already higher -- the crest 108.5 m below the ground beside it, 2,759 places over 200 seeds. One height closes it by construction and costs one float in the GPU constants rather than a profile buffer and a way to index it by angle (which would need `atan`, forbidden upstream of the hash). It also reads better: a ring that follows the hills is a mountain range; a ring at one height is a wall somebody built.
- **The profile** is a trapezoid -- flat across the top, sheer down the last `taper` of its half width. A parabola was the obvious shape and is not sheer enough: its slope at the foot is 2*height/half_width, which at any width that reads as a wall is a hillside.
- **It is applied after the river carve and the flat sites**, where layer 5b is applied and for the same kind of reason: layer 5 traces drainage on the finished heightfield, and a wall inside that heightfield turns the whole interior into one filled basin at crest height. Traced first and walled after, the ring dams what it crosses.
- **Every placement layer keeps off it** (`wall_near`) -- trees, rocks, forage, cave mouths and flat sites -- and the TOP matters as much as the face, since 255 m of the 300 m width is dead level and a slope test alone would grow a forest along the top of the wall. `ForestMap` needs the same exclusion separately, because it re-derives layer 8's terms rather than calling `tree_at_cell`; it was carrying a canopy along the whole ring until a shot down it showed so. The cave layer's own guarantee counts candidate cells the same way: a cell whose centre lands on the ring counted towards its biome's density and could never meet it, which alone took forest from 1.80 to 1.57 caves per km2.
- **TALUS AT THE FOOT (v30), and it IS a heightfield, which is the point.** A pile of debris is single-valued, so `wall_apply` adds it to the height rather than carving it out of the density: physics, the navmesh, `real_ground`, the terrain's slope rule and the residency band (`column_band` samples `terrain_height`) all get it for nothing, and it is the only part of the talus that survives past the rocks' ~700 m streaming reach. The join is `max(wall_lift, ground + apron)` -- continuous, cannot lower the ground, cannot notch the ring -- and since the skirt climbs at ~12.6 m/m it overtakes an 18 m apron within 1.4 m of `half_width`, so the break of slope where they cross IS the junction. The profile is concave, `H(s) = rise * (curve*s^2 + (1-curve)*s)` with s = 1 at the foot, so its gradients are DERIVED (0.71 at the foot, 0.15 at the toe at 18 m over 42 m) and the loader refuses a foot gradient over `kTalusMaxSlope`: the apron is the RAMP to the cliff foot, and one the character cannot climb is a second wall in front of the first. Each cone is sized by the FACE's own noise at the column's ground height -- thick under a gully, thin under a buttress -- but **every octave of a gain-0.5 fbm adds the same gradient**, and the modulation scales the cone's RUN, which moves the toe and swings the whole profile: the added gradient measured a clean `0.71 + 1.42*vary` at the face's five octaves, so the apron takes TWO octaves at twice the period (`0.71 + 0.71*vary`, outward climb 0.458 m -> 0.000) and `vary` 0.35 lands at 0.96 against the 1.00 limit. The face's own cut fades out at the apron's reach (`kFaceFoot`) or it undercuts it -- a row of shadowed alcoves along the junction, 28,129 dark pixels against 8,178 with the face off, now 11,418. **The ring's claim grows by the apron's LARGEST reach**, which is correctness rather than taste: `wall_apply` runs after the site stamps, so anything stamped under the apron is un-levelled by it (2.938 m of pad error at half that width). That forced `claimed_distance` onto the WANDERED radius at last, closing a gap open since v27. The blocks are a layer 9 kind bound to the RING the way `shrine_stone` is bound to its site -- row density, exempt from the ring's claim, no patch noise, size graded from the foot to the toe because big blocks roll further. Measured: 86 static bodies within the 40 m prop radius against the terrain's 133, the navmesh covering 96.8% of the apron over 55 tiles, flight 3.75 ms against 3.76, cracks 0, holes 0.
- **The FACE IS 3D (v29), because a heightfield cannot have one.** `wall_apply` gives the ring one sample per column while the cliff IS a column up to 284 m tall, so the 2.5D ring can put nothing on its own face that varies with ALTITUDE -- no bedding, no ledges, no overhangs -- and nothing that does not run down the fall line; and a 22.5 m run under 284 m of rise is a CONE, developable, one normal, the same light everywhere on it. More of the noise already there cannot reach it either: a vertical lift of H moves a surface at angle t perpendicular to itself by H*cos(t), here H/12.6, so v27's 22 m of crest noise is 1.8 m at the rim and nothing below -- a crenellated top over a flat wall, which is exactly what it drew. So `terrain_density` CARVES the face out of the density: `terrain_height` is split into `terrain_height_nowall` plus the ring, and `wall_face_carve` subtracts ridged 3D noise with y sampled `stretch` times slower (vertical fluting) plus a bedding term whose sheets lie nearly normal to y, from layer 6's output. `terrain_height` is untouched, so placement, the rivers, the navmesh and the spawn see the v28 ring; what moves is what is MESHED. **The first version displaced THE DISTANCE AT WHICH THE PROFILE IS READ instead, and that folded the field**: the density is `d = h(x,y,z) - y`, so `dd/dy = slope*dcut/dy - 1` with `slope` 12.6 on this skirt, and 6 m of bedding over a 55 m vertical period makes `|dh/dy|` about 9 -- rock over air over rock, whose undersides are lit by nothing. The VALUE was proved to stay between the local ground and the crest and the DERIVATIVE was never checked. Carving the density is the same noise with a factor of 12.6 of headroom (`|grad cut| < 1` rather than `slope*|dcut/dy| < 1`) and the field's sign is never in doubt, so where the carve wins it is an honest overhang; the loader refuses an amplitude over an eighth of its period. **It cannot leave detached shells**, by arithmetic: with `q = grad*cut` the perturbation `q(1 - |d|/2q)` is under `|d|` once `|d| > 2q/3`, so every zero lies within `2q/3` of a zero of the old field. It is a CUT, never a bulge -- a ridged field's mean is positive, and a two-sided relief stood shelves of PLATEAU out over the cliff wherever it reached the rim -- capped at `(1 - keep)` of the distance to the foot, because the relief's natural scale is the taper's RUN (22.5 m, not the 284 m it carries) and 15 m of it cut slots clean through to the meadow. **The plateau is protected by a rim band and that is the closure proof**: the carve is weighted by a smoothstep `kFaceRim` (4 m) either side of the rim, so a band `2*((1 - taper)*half_width - kFaceRim)` = 247 m wide keeps the full crest at every height -- arithmetic, because the closure check samples `terrain_height` ON THE CENTRE LINE and cannot see this surface. `keep` is 0.45, swept: at 0.22 the gullies left small shadowed hollows round the base (4089 dark pixels in one view against 1331 at 0.45 and 342 at 0.65) while the face's own relief is indistinguishable from 0.45 and visibly flatter at 0.65. Measured in RADIAL metres, the honest unit on a near-vertical face: LOD agreement 0.17 of a voxel against 1.00 (0.11 with the face off), CPU/GPU parity 6.9 mm of density against a 7.1 mm control, cracks 0, flight holes 0, cost null walking and within noise flying over the ring.

- **`inside_pull` is a COST, never a bar**, on a row above `outside_tier` taking a cell outside the ring. The higher tiers are meant to reach outside -- those reaches are the danger pockets -- but not to take outside land by SORT ORDER, which is what they did: forest came out 20% under quota and glacier and rift absorbed it. Raising `pocket` does not fix it, and the sweep says why: a wider outside band hands the same rows more to take, so the pocket reading climbed with it (17.3% at pocket 0.15, 26.2% at 0.35) while the quota error barely moved. **The room has to be protected, not merely provided.** Swept: `inside_pull` 0.0 -> quota 49.9% / pocket 17.3%; 0.15 -> 11.3% / 13.3%; **0.30 -> 5.3% / 13.1%**; 0.50 -> 5.0% / 13.1%, where it saturates.

Validation (200 seeds, all green): quota max **5.3%** (the old world's 5.7%), **0** start-tier cells inside the ring and **0** gaps in it on every seed, the pocket **13.0%** (9.4-16.5) against its 10-20% target, the crest clearing the ground by 86.1 m at worst. `validate --no-invert`, `--no-wall`, `--dome <k>`, `--centre-radius <k>`, `--r-land <k>` are the A/Bs.

### Layer 2 — region cells

Poisson-disc or blue-noise scatter of `N` points across the disc, giving a Voronoi partition. Boundaries are then domain-warped by 1–2 km of low-frequency noise, so cells read as organic coastlines and treelines rather than straight bisectors.

At runtime this is a buffer of `N` cell records plus a coarse uniform bucket grid (say 64×64 over the world bounds) so a lookup touches a handful of candidates. Cheap enough to evaluate per voxel.

### Layer 3 — quota assignment (CPU, world init)

This is the layer that makes the hard requirements true. It runs once per world, in well under a millisecond, and uploads its result as a small buffer.

```
land_cells  = cells where layer-0 height > sea level
for each biome b:  quota[b] = b.area_fraction * total_land_area

sort land_cells ascending by D(centroid)

for cell in land_cells:
    candidates = biomes where D(cell) within b.danger_band
                        and quota[b] > cell.area / 2
    if candidates empty: candidates = biomes where quota[b] > cell.area / 2  # relax
    pick b minimising  |D(cell) - b.danger_preferred|
                     + adjacency_penalty(b, already-assigned neighbours)
    assign cell -> b;  quota[b] -= cell.area
```

**As built, a land cell is one with ANY land in it (v22).** It was one more than half land, and on the archipelago that left 3.4% of all dry land -- coastal strips in mostly-sea cells -- with no land cell among the four the height blend reads: no profile, no micro-relief, the seabed's material, nothing grown. Quotas were already counted in land area, so a sliver costs its biome only what it holds, and quota error fell (max 8.3% to 5.7%). `WorldParams::land_cell_share` is the threshold, and validate's `land coverage` asserts every dry sample has a land cell in reach. The tools' cell-graph readings (landmass counts, the per-biome density samples) keep the old meaning through `CellRecord::mostly_land()`, because a cell holding a sliver of beach would join islands across open water.

Sorting by danger before assigning is what produces the radial ordering; the quota decrement is what produces equal measure; the relaxation branch is what guarantees presence even on a pathological seed. The adjacency penalty is where rules like "never place the hardest biome adjacent to the spawn cell" live, as a cost rather than a hard constraint, so the solver can never deadlock.

**The half-cell floor on the quota gate is load-bearing.** An earlier draft of this pseudocode gated on `quota[b] > 0`, which lets a biome holding a sliver of quota swallow a whole cell. Every biome then overshoots by up to one cell, and whichever sorts last by danger absorbs the sum of everyone else's overshoot — measured at 200 seeds out of 200 missing the ±10% requirement, with the last biome landing 53% under target on a typical seed. Holding back half a cell makes the rounding symmetric instead of always positive. See [`tools/validate/README.md`](../tools/validate/README.md) for the measurement.

Cells left over in ocean become island clusters, drawn from the same quota pool. A biome occasionally landing island-only is free seed variety at no cost.

> **Not implemented.** `assign.cpp` skips every ocean cell outright (`if (!cells[i].is_land) continue;`, both passes), so no cell is ever placed in water and no biome can land island-only. The per-biome `allow_island` flag below is parsed out of `archetypes.json` and authored on all nine biomes, but nothing reads it. This is the single largest gap between this document and the generator, and it is why the world currently has no island gameplay to speak of: not a design decision, just a layer that only ever learned to paint land.

### Layer 4 — height composition

Each biome supplies a height profile: base elevation, amplitude, octave count, and a warp between ridged and billowy. Final height is a weighted blend of the neighbouring cells' profiles, weighted by smoothed distance to the cell boundary.

**Blend the resulting heights over a shared continental base — do not blend the noise parameters.** Interpolating octave counts and lacunarity produces mush at every boundary, and the boundary is exactly where the player is looking.

**As built.** The four nearest cells are evaluated in full and only their metres are mixed, weighted by `(1 - Δd/blend_width)²` where `Δd` is the gap to the nearest cell — a proxy for distance to the bisector. The continental mask is scaled to metres and the biome relief is faded in across the shoreline so the coast does not step. `ridge_blend` warps plain fBm towards ridged, rather than mixing billowy against ridged: those two are mirror images and cancel to a flat field at the midpoint.

Which cells are near a point is an index question, not a field one, so the lookup and the weights sit in the caller while every metre comes out of the dialect. That split is what lets the harness and the GPU share the arithmetic without sharing a spatial index.

### Layer 4b — mountains (ADR-021 decision 4, v40)

About fifteen massifs a seed, scattered by `make_mountains` (world.cpp) from
archetypes.json's `mountains` block, are added to layer 4's height before
layer 5 traces the drainage. Each is a pure function of its record
(`field.h` `mountain_one`): a warped, elongated, lopsided ellipse; a rounded
summit over concave flanks; spurs from noise in the direction from the
summit; crags faded with the voxel; satellites along a parent's long axis.
Several combine by max(). Placement is by rejection on the land, more and
taller outward (`density`, `skew`), none near the start (`near`), each
footprint land at its edge and inland out to nine tenths of its radius, so
the lift is LAND ONLY and no coastline moves. The three boss candidates in
the outermost ring (`outer`) are the exception: they are added to layer 0's
MASK (`layer0_with_mountains`), may grow their island, and are placed only
where that grows ONE island and raises no new one. Layer 3 then gives every
cell whose mean lift clears `snowline_m` to the mountain row (`glacier`),
by geometry, outside the quotas. A seed's records are uploaded to the GPU in
`WorldConstants` and read by index.

### Layer 5 — rivers

After the heightfield is defined, trace steepest-descent paths from high cells to the ocean on a coarse grid (256² over the world is ample), then carve the result with a distance-to-polyline SDF subtracted from the height.

Noise-faked rivers are cheaper and always read as fake once the player has seen real drainage. The polyline set is small, computed once at world init, and lives in the same buffer as the cells.

**As built.** Steepest descent on a raw heightfield stalls in every local minimum, so the surface is depression-filled with a priority flood first. That buys more than convenience: the flood pops cells in order of spill height, so the cell that relaxes a neighbour is always downstream of it. Taking that as the flow direction makes "descends monotonically and terminates in ocean" true *by construction* rather than a property to test for and patch up — which is why the river sanity check passes on every seed rather than most of them. Upstream area then comes from walking the flood order backwards, and any cell above the accumulation threshold emits one segment.

**Use eight-connected flow, not four.** Four-connected flow can only run along the grid axes, so every river comes out as a right-angled staircase. At 87 m per pixel on a contact sheet that is completely invisible; on a single seed rendered close up it looks like a circuit board. One corner-cutting pass — segments between edge midpoints rather than cell centres — takes the remaining 45° kinks off for free.

The lesson generalises past rivers: **the contact sheet is the wrong instrument for anything thinner than a few hundred metres.** It catches global structure, and it cannot see a channel.

### Layer 6 — 3D density

```c
density(p) = height(p.xz) - p.y
           + biome.overhang_strength * ridged3d(p * f_o)
           - cave_field(p)
```

`cave_field` is a gyroid or worley-based tunnel network, masked by biome and by depth so caves do not open onto cliff faces at random. Surface nets consumes `density` directly; the sign change is the surface.

The critical property for LOD: this function must be *filterable*. Octave count has to fall with voxel size, or distant chunks will disagree with near chunks and pop on LOD transition. See the meshing section.

`cave_field` is the intersection of two ridged 3D fields rather than the gyroid written above: a gyroid is sin and cos, and invariant 9 forbids libm upstream of the golden hash. Two ridged sheets meet in a line, and a line is a tunnel.

### Layer 7 — cave entrances

The depth mask in layer 6 is load-bearing in both directions. It stops caves opening onto cliff faces at random, and in doing so it seals the entire cave system. Measured over 12 seeds: 43% of land columns had air beneath them, 83% of those under 25 m or more of rock, and the shallowest rind anywhere was 1 m — never zero. The handful of near-breaches were not cave mouths either, only places where the layer-6 overhang term happened to drop real rock below the heightfield the mask is measured against.

Loosening the mask is the wrong lever: it opens holes wherever the noise crests near grade, which is swiss cheese rather than entrances. Minecraft hit the same wall and answered it the same way — it *raises* density near the surface to suppress cheese caves and then adds a separate density term whose only job is cave entrances, plus carvers that are explicitly allowed to break through. Access is its own system.

So shafts are traced on the CPU at world init, from a point on the surface downwards, asking layer 6 at every step whether it has broken into air yet:

```
pick a mouth on land, uniform in AREA
walk down, wandering, 4 m per step, tilt 0.3..1.8 lateral metres per metre of drop
  air shallower than entrance_min_depth is an overhang, not a cave — keep going
  first sample with density <= 0 → keep the polyline
  out of steps → discard the candidate
```

Nothing is stored that did not reach a cave, so surface-to-cave connectivity holds **by construction** — the same shape of argument as priority flood making rivers reach the sea, rather than tracing something plausible and asserting afterwards that it worked.

The polyline is stored with a radius at each vertex: a wide bowl at the mouth, a narrow throat below it, chambers at intervals, and a taper into the cave. Evaluation follows layer 5's split — which segments are near a sample is a spatial index question and stays in the caller, the capsule SDF and the carve are in the dialect. The carve deliberately ignores `cave_depth_mask`, because breaching the surface is the whole point of the layer.

Branches are dead ends on purpose. One side passage per trunk, sometimes, kept whether or not it reaches anything: the connectivity guarantee is carried by the trunk, and a passage that goes nowhere is a feature.

### Layer 7 — placed caves (v19, replacing the shafts)

The ridged tunnels and their shafts above were never reachable in play: the shafts met cave air ~86 m down, residency stopped at 64 m, and a 64 m padding under every column in the world cost 393 chunks of empty rock to keep them. Since v11 every `cave_density` is 0 and both are off. Their code stays, unused.

Caves come back as **placed features**, one at a time, the way trees and rocks are placed rather than the way a noise is thresholded. They exist for shelter, resources found only in them, danger and exploration, so they are somewhat rare and each one is a place.

**Placement: a guaranteed density.** Each biome's `caves.per_km2` in `archetypes.json` (0 or no block = none) sets its own jittered candidate grid of `1 km / sqrt(per_km2)` cells, with its own seed (`FEATURE_CAVES` xor the biome). A cell holds at most one cave, a pure function of (biome, i, j); its identity is `cave_id(biome, i, j)`, as `tree_id` and `rock_id` are. A spot is tried inside the middle 80% of the cell and kept if:

- the biome dominates there (blend weight >= 0.5),
- the ground is dry (`shore` m over sea level) and gentle (`max_slope` over 6 m each way),
- it is clear of rivers (`river_clear` m past the channel and the mouth) and flat sites,
- the shape built from it has `cover` metres of rock over everything past the mouth.

The cell's FIRST spot decides whether it owes the biome a cave at all: a uniform point of the cell lands on the biome's dry land with the chance that is the biome's share of the cell, so the density comes out at `per_km2` over the biome's land. (Letting any retry qualify a cell gave patchy meadows 2.5 caves a km² for 1.) A cell that owes one retries at up to `tries` spots, every other one within 0.15 cell of the first so a thin coastal or border strip is not abandoned for the sea. validate asserts the realised density per biome, caves over (candidate cells x cell area), at 90% of `per_km2` or more: 0.98 and 1.83 for meadows' 1 and forest's 2 over 24 seeds.

**Cover is the carve's real reach.** Every 2 m of tunnel (not only its 8 m vertices) and a 5 x 5 grid over each room must have `cover` metres of ground over the capsule's radius plus the carve's feathering, the wall noise and layer 6's overhang drop where the point is (3 m in forest): measured from the radius alone a 3 m cover left 0.7 m of real rock, which lit a stretch behind a mouth through the near field's 1 m grid, and a tunnel heading for a coast ran out under the seabed between two vertices. A segment short of cover retries six headings, the last three at the walkable grade; a room short of it goes one segment deeper, up to five, never more than 10 m past the biome's deepest. validate walks every capsule past the mouth for breaches.

**Shape: capsules.** Everything is a list of capsules (a segment with a radius at each end; a sphere is a capsule of length 0), which is exactly what layer 7's shaft buffers already held, so the CPU carve (`nearest_entrance`), the GPU's `real_nearest_entrance`, the binning and the golden hash's buffer pin carry over unchanged -- no new GPU binding (the mesher's root signature is at 60 of 64 DWORDs). In order:

1. **The mouth**: a bowl of radius `mouth` centred a quarter radius above the ground and sloping into it along the cave's heading, then a throat down to tunnel size. A ramp, not a pit, and wide enough to be seen from a distance.
2. **The tunnel**: `tunnel` metres of `segment`-metre capsules of `radius` (each vertex 85-115%), the heading wandered by `turn` per segment (nudge and renormalise with sqrt, as the shafts did -- invariant 9), descending evenly to a radius over the chamber floor, never steeper than `max_grade`: a steeper drop lengthens the tunnel instead.
3. **The chambers** (`chambers` of them): a horizontal capsule of radius `chamber_height / 2` along the heading spanning `chamber` metres, a second across it off centre, and a dome over the middle 1.2x as wide, raised. A wide, low room rather than a ball. A further chamber hangs off the last by a short passage.

`depth` is the chamber floor below the mouth's ground. Meadows: mouth 5-7 m, tunnel 12-24 m, floor 8-13 m down, a chamber 10-15 m across and 4-6 m high. Forest: mouth 3-4.5 m, tunnel 60-150 m winding (`turn` 0.45), floor 15-35 m down, a cavern 25-40 m across and 9-14 m high.

**Walls** are roughened by one octave of 3D simplex (`wall_noise` metres at `wall_period`, `cave_wall_sd` in `field.h`), evaluated only within `wall_noise` of a wall and faded by voxel like any octave. The carve is the shafts' `entrance_carve`: a blend towards air, never a subtraction.

**Hidden pockets.** `sealed` is the chance a cave has no mouth or tunnel, only its chambers: a pocket digging can find. The primitive is built and 0 everywhere; a pocket is not a game mechanic until something (a locator item) can find one.

**Streaming.** No global padding. `cave_bottom_in_box` returns the lowest capsule under a footprint, and `column_band` (cached per column) and the sky-access flood pad only the columns that hold a cave.

**Not done.** Two caves from different biomes' grids can overlap (rare: cells are 700-1000 m apart); a floor is the capsules' rounded bottom, not levelled; nothing places resources or danger in them yet.

### Layer 10 — forage (v20)

Plants to pick, under the golden hash in the shape of layers 8 and 9 (trees
and rocks, which CLAUDE.md documents): per species a grid of candidate
cells, at most one patch of a few plants per cell, each plant a pure
function of its cell and identified by `forage_id(species, plant, i, j)`.
A biome gives each species the chance a cell holds a patch; a slope lowers
it linearly to nothing at the species' `max_slope`. Plants stand on the real
surface and give way to trunks, rocks, rivers, flat sites and cave mouths.
What a plant yields and when it bears again are the engine's, outside the
hash: a save records only which plants were picked and when, so the world
the plants stand in is never stored.

### Layer 11 -- sites (v26, ADR-015 decision 6)

The places the world is ABOUT: shrines, ruins, drowned aqueducts and temples,
meteor craters, lava fissures, cold forges, war temples and the sky-temple.
Layer 5b's shape, widened to a LIST of kinds the way layer 9 was widened to a
list of rock kinds -- records built once per seed on the CPU, binned on the
river grid's geometry, applied by `terrain_height` as stamps after the flat
sites and before the ring. What a site MEANS is `game/data/sites.json` and is
outside the hash; nothing of it exists yet.

A kind is a row in `archetypes.json`'s `sites` block: `radius_m` and its
shoulder, `count [min, max]` a world or `per_km2`, `biomes` (name to the
minimum blended weight it needs there), `where` (outside / inside / either the
ring), `order` (`hash`, a deterministic random subset, or `highest`), a
`needs` block from a closed set, a `stamp` block, and optionally an `anchor`.

- **Three of the five stamp kinds are ONE verb.** `flat_apply` pulls the
  ground to a level over a footprint and eases back across a shoulder, and
  nothing in it requires the level to be the footprint's own mean or the
  footprint to be a disc: a `pad` is that function with the mean, a
  `sunken_floor` with `mean - depth` or `min - depth`, and a `trench` with the
  distance measured to a wandering POLYLINE instead of to a point. Only
  `bowl` (a paraboloid floor under a raised rim, one expression so the profile
  is continuous at the lip by construction) and `terraces` (`floor()` on the
  normalised radius) are new geometry.
- **A SITE IS NOT A FLAT SITE.** Layer 5b hunts ground that is ALREADY level,
  because rare natural level ground is its whole point; a site STAMPS the
  ground, so what it needs is somewhere that is not a cliff. The first table
  authored `max_slope` at layer 5b's 0.08-0.14 out of habit and it was the
  binding test on every kind that came up short -- `validate --site-reasons`
  put the drowned aqueduct at 183 candidates after land and biome with
  max_slope taking 154 of them. At 0.22-0.70 every kind meets its count.
- **A RUIN CHANGES NO GROUND.** Decision 6 gives ruins a pad at ~1 per 2 km2
  of land, which is 48 levelled discs a world against layer 5b's 1.7 flat
  sites -- 28x the count and, at a 6 m radius, 2.3x the level ground. Rare
  level ground is what makes a flat site worth finding and terraforming a
  building site is the encouraged mechanic, so a ruin is a record with no
  stamp: it claims its ground, keeps trees off it and carries its rubble, and
  leaves the terrain as it found it. `stamp` is optional for exactly this, and
  `radius_m` is on the ROW rather than inside the stamp because a kind needs a
  footprint even when it changes nothing.
- **A COUNT is met by ranking candidates, not by searching.** A kind's
  candidates are collected over its own grid, sorted by a key drawn from each
  candidate's own hash -- a deterministic random subset with no positional
  bias, where cell order would put every site of a kind in one corner -- and
  taken greedily while `spacing_m` and `spread_cos` allow. The grid is sized
  from the kind's OWN biomes' share of land: sized against the whole disc
  first, a kind living in one biome got an effective oversample of two rather
  than twenty-four, and the war temple came out 0.0 of 3 on every seed.
- **`spread_cos`, not degrees.** The test is `dot(a, b) < spread_cos` on unit
  directions; turning degrees into a cosine at load would be libm feeding an
  ORDERED search, which is the precise shape of failure invariant 9 exists
  for. 0.342 is 70 degrees.
- **The relax ladder ends at the rarest NEED, not at another spacing.** Rung 1
  drops `spread`, rung 2 the spacing between footprints (never the overlap),
  rung 3 the `on_saddle` / `on_high_ground` test. A ladder that cannot reach
  the test that binds is not a ladder: the war temple had 7.9 candidates a
  seed against a count of 3-4 with `on_saddle` taking 48 of the 51 that got
  that far. **`validate` measures `spread` only on the seeds that used no
  rung**, because a count met by dropping spread is a count check passing
  while it defeats the spread check standing beside it.
- **`on_ridge` is two shapes and they are different places.** A summit is a
  local maximum (`on_high_ground`: most of eight directions descend); a pass
  is a saddle (`on_saddle`: one axis falls at BOTH ends while the axis square
  to it rises at both). Written first with the opposite direction as `a + 2`,
  which is ninety degrees round, so the test asked for a corner and the war
  temple read 0.0 of 3 on every seed of 40.
- **The two sea tests are measured on the FLOOR the stamp cuts**, which is
  what both "drowned" and "does not fill with seawater" mean. Water is a
  half-space (ADR-006): any air below sea level is water, by the depth test.
  A lava fissure 4 m deep or a crater 7 m deep whose floor dipped under the
  waterline would fill, with nothing in the pipeline wrong.
- **NO TWO STAMPS ON ONE PIECE OF GROUND, exactly.** `terrain_height` applies
  `site_at`, which returns the FIRST site in a bin whose footprint holds the
  point, so an overlap is ground nobody designed with one of its two stamps
  silently ignored. The predicate is the EXACT gap between two shapes -- point
  to point, point to polyline, polyline to polyline -- shared by the take
  loop, a sweep over the finished list, and validate. Sampling endpoints
  instead let a disc sitting against the MIDDLE of a trench through, one pair
  in sixty seeds, and worse made the guard agree with the rule by sharing its
  mistake.

**The shrine is ANCHORED to the spawn, and the guarantee is made from the
placement end.** Decision 6 wants one satyr shrine within 1.5 km of spawn and
`find_spawn` runs after the world is built, so one of the two has to move.
Tried first as a spawn CRITERION -- `near_site_kind`, un-faked -- and measured
**105 of 200 seeds strict against a 95% bar**, with the shrine binding on 125
and dropped outright by 57. The archipelago is why: four shrines scattered
over 32 landmasses a seed are almost never on the spawn's own, and `spread`
pushes them further apart. So `build_world` calls `find_spawn` itself, caches
it (an anchored stamp moves the ground, so asking again later would search a
different world: one world, one spawn), and places the anchored kinds from it.
The pick is the NEAREST candidate inside `[min_m, max_m]` on the spawn's own
landmass, widening past `max_m` and then off the landmass in recorded rungs.
`min_m` is not decoration: a pad laid over the spawn would move the ground the
spawn was chosen on. `near_site_kind` stays live and un-faked, and the loader
REFUSES it naming an anchored kind, because that circle would read as "no
site" on every candidate in silence rather than failing.

**Tin beds and meteoric iron ride the rocks layer**, which is decision 5's own
two exceptions arriving: a `site` test on a `RockKind`, resolved from a name
to an index at load, beside `max_slope` and `slope_lo/hi`. A rule, not a
second placement mechanism -- a rock stays a pure function of `(kind, i, j)`
on its own candidate grid, so `rock_id`, the tile streamer, the colliders and
`rocks_in_cells` are untouched. Tin also carries `below_sea_m`, measured where
the node SITS rather than on the 2.5D height: the two differ wherever layer
6's overhang term lifts the real surface, and 72 nodes over 200 seeds were
above the waterline while the heightfield said otherwise. **A site-bound kind
is exempt from its own site's claim** -- it is that site's furniture -- and
skips the rock patch noise, which exists to clump loose rock into fields and
would have left three shrines in four with no stone at all.

**ONE "this ground is claimed" predicate** (`claimed_distance`), because the
wall needed telling in seven places and `ForestMap` was the one that was
missed. A DISTANCE and not a bool: `ForestMap` re-derives layer 8 rather than
calling `tree_at_cell` and takes the SHARE of a texel inside an exclusion, so
a boolean would have made it re-derive the geometry a third time. Nine
callers: trees, rocks, forage, the cave mouth test, **the cave layer's density
guarantee** (which counted ring cells that could never hold a cave), the flat
sites, `build_sites` itself, **`ForestMap`**, and `find_spawn`'s own ground
test.

**On the GPU, the sites ride in the RIVER buffers** after layer 5b's flat
sites and for the same reason -- the mesher's root signature is at 60 of 64
DWORDs, so three more root UAVs would not fit -- with a marker in the second
float4 saying what an entry is: >= 0 a channel, -1 a flat site, -2 a site's
header, -3 a site's continuation. A site spans a header, a parameter entry and
one entry per polyline segment, and only the header is binned.
`real_apply_sites` calls the SAME three stamp functions `terrain_height` does,
because they are in `field.h` and so already compile as HLSL: the index
question stays in the caller and every metre comes out of the dialect, which
is ADR-001's line. `--probe-field --probe-at x z` is the check, and over all
five stamp kinds the two sides agree to 0.000015-0.000353 m against a control
of 0.000053.

**Validation over 200 seeds**: every kind meets its count on every seed; no
overlap, no site over a channel or a flat site; `spread` met wherever no rung
was used; a pad or a sunken floor level to **0.000 m** (the same 2 cm layer
5b's pads are held to); the two sea tests 0; tin and meteoric iron never
outside their site; a shrine within 1.5 km of spawn on **198 of 200** seeds
and on the spawn's own landmass on 198, worst 2040 m against a 3000 m bound.
93 sites a seed.

**And the one thing decision 6 called unmeasured: a stamped pad is NOT level
in 3D.** `terrain_density` adds layer 6's overhang term on top of the stamped
height, so a pad level to 0.000 m in `terrain_height` carries **24.25 m** of
relief when the real surface is marched in 3D. The control is what makes that
a measurement rather than a number: layer 5b's own pads, shipping for eight
versions and level to 0.000 m in the heightfield, read **4.50 m** by the same
march. Layer 11's figure is larger because its kinds sit in ashlands, olympus
and badlands, whose overhang terms dwarf the meadow, forest and wetland the
flat sites grow in. Neither is suppressed, and a site whose point is somewhere
to build will want it to be (gaps.md).

## Area budget and the equal-measure problem

Disc area grows as r², so radial bands of equal *width* have wildly unequal *area*. With five linear bands the innermost gets 4% of the world and the outermost 36% — a ninefold difference, and the calm starting biomes are the ones that lose.

The fix is equal-area rings: `r_k = R · √(k / N)`.

| Ring, inner → outer | Linear `r_k/R` | Linear area share | Equal-area `r_k/R` | Equal-area share |
| --- | --- | --- | --- | --- |
| 1 | 0.20 | 4% | 0.447 | 20% |
| 2 | 0.40 | 12% | 0.632 | 20% |
| 3 | 0.60 | 20% | 0.775 | 20% |
| 4 | 0.80 | 28% | 0.894 | 20% |
| 5 | 1.00 | 36% | 1.000 | 20% |

The same applies to the danger field: `D` should be defined on normalised area, not normalised radius, or every quota the assignment layer computes will be fighting the geometry. In practice that means `D ∝ r²` before the noise is added.

**Ocean is a separate budget line.** Quotas are fractions of *land* area, not world area. Mixing them means a seed with more coastline silently shrinks every biome.

That separation is what makes the land fraction a free parameter. It now sits at a **32% mean** (35% until v16), so ocean takes about 68% of the disc rather than the 40–50% first guessed here — and every biome still receives its stated share of whatever land exists, because the quota is a fraction of land. Measured over 200 seeds at 35%: presence passes on every seed and boat connectivity reaches every biome. What degrades at low land fraction is the *accuracy* of the share, not the share itself: fewer land cells means coarser granularity, which is paid for with smaller cells.

### Scale and cell count

Quota accuracy is limited by cell granularity: you cannot assign half a cell. Size the cell count so each biome receives enough cells for the tolerance you want, then recover large contiguous patches with a **contiguity bonus** in the assignment cost — a negative penalty for matching an already-assigned neighbour.

**Measured correction — the contiguity bonus does not work.** Because cells are assigned in global danger order, a cell's already-assigned neighbours are the ones at slightly lower `D` — exactly the ones the `danger_preferred` term would have given the same biome anyway, so the bonus only reinforces a decision already made. Sweeping it from 0.00 to 0.80 changes the output not at all, to four significant figures, with narrow bands or wide. Do not reach for it.

**Patch size is a knob again, through a repair pass.** After assignment, swap biome *labels* between pairs of cells: move a boundary cell into a neighbouring biome, and pay for it by moving some cell of that biome back. Every biome's cell count is unchanged by construction, so presence cannot break, and only the area difference between the two cells drifts — held inside a budget. Reject a swap that leaves a cell outside its new danger band, creates a forbidden border, or exceeds the drift budget; accept when contiguity gained outweighs danger displacement.

Measured over 96 seeds, it roughly triples mean patch area wherever it is applied, and quota accuracy does not move:

| config | no repair | 4 passes | quota err |
| --- | --- | --- | --- |
| `w` 0.20, 4.5 km feature | 4.5 cells / 1.45 km² | 11.5 cells / 3.72 km² | 3.5% |
| `w` 0.60, 2 km feature | 1.9 cells / 0.62 km² | 7.4 cells / 2.40 km² | 3.9% |
| `w` 0.60, 9 km feature | 3.8 cells / 1.24 km² | 11.4 cells / 3.67 km² | 3.6% |

It converges by about four passes and costs well under a second over 200 seeds. The price is paid in radial ordering: Spearman falls from 1.00 to 0.92–0.99, still far above the 0.8 the harness asserts. So patch size and quota granularity are independent knobs after all, as this section originally claimed — just not through the mechanism it named, and `w` remains the control for how strongly the world reads as radial.

**The pass also repairs adjacency.** Because the greedy assignment treats `adjacency_mask` as a cost rather than a veto — deliberately, so it can never deadlock — it can leave forbidden borders behind, and a fast-varying danger field makes that far more likely: at `w = 0.60` with a 2 km feature, 70 seeds in 200 had one. Scoring the removal of a violation as a gain, and refusing any swap that increases the count, takes that to **0 in 200** while the quota, presence and land-fraction checks stay green. Without the repair pass those settings would not be usable.

Rule of thumb: `cells ≈ 15 × biome_count / land_fraction`, then check the implied cell diameter lands between 1 km and 2.5 km. **This undersizes R = 10 km by about 4×.** The estimate assumes the quota error is centred; it is not, so ~245 cells misses the ±10% requirement on every seed even with the half-cell gate. Budget ~920 cells (0.32 km² each) at R = 10 km. R = 20 km passes at the figure below.

| Metric | R = 10 km | R = 20 km |
| --- | --- | --- |
| Disc area | 314 km² | 1,257 km² |
| Land at 55% | 173 km² | 691 km² |
| Per biome at 9 biomes | 19 km² | 77 km² |
| Region cells, total | \~245 | \~960 |
| Mean cell area / width | 1.3 km² / 1.3 km | 1.3 km² / 1.3 km |
| Land cells per biome | \~15 | \~59 |
| Quota granularity | ±7% | ±2% |
| Typical patch, 3–6 cells | 4–8 km² | 4–8 km² |

Holding cell size constant across both radii keeps biome patches the same size on the ground, which is what the player actually experiences; only the count changes. A thousand cells in a bucket-grid lookup is nothing on the GPU.

**On choosing R.** 1,257 km² is a great deal of ground to fill. Unless content density is high or there is fast travel, 20 km will read as empty where 10 km reads as dense. Build at 10, keep `R` a parameter, and decide once there is something to do in the world.

## Biome archetype contract

The generator knows nothing about what a biome *is*. It consumes a table of archetype records, and the biome list is data — adding, removing or reordering biomes is a data edit, never a code change. Since the biome set is expected to churn as gameplay develops, this boundary is the most valuable structural decision in the document after "edits only in the DAG".

```c
struct BiomeArchetype {
    // --- placement ---
    float  area_fraction;      // share of LAND area; all entries sum to 1
    float2 danger_band;        // [min, max] of D this biome may occupy
    float  danger_preferred;   // target D; drives the assignment cost
    uint   adjacency_mask;     // bitmask of biomes this one must not border
    bool   allow_island;       // may be placed on an ocean cell cluster
                               // PARSED BUT DORMANT -- nothing reads it yet

    // --- height profile (layer 4) ---
    float  base_elevation;     // metres above sea level at the cell centre
    float  amplitude;          // metres of relief
    uint   octaves;
    float  lacunarity, gain;
    float  ridge_blend;        // 0 = billowy, 1 = ridged
    float  flatness;           // post-shaping power curve; plains vs peaks

    // --- volumetric (layer 6) ---
    float  overhang_strength;
    float  cave_density;
    float2 cave_depth_band;    // metres below surface

    // --- surface ---
    uint   material_id;        // index into the material/texture array
    float  water_level_offset; // swamps sit at +0, lakes carve below
};
```

**Invariants the loader must assert at startup**, not at runtime:

- `area_fraction` sums to 1.0 within 1e-4.
- Every biome's `danger_band` is non-empty and `danger_preferred` lies inside it.
- The union of all `danger_band` intervals covers \[0, 1\] with no gap — otherwise some cells have no legal candidate and fall through to the relaxation branch, which silently degrades the radial ordering.
- `adjacency_mask` is symmetric, and the graph it forbids is not so dense that assignment is over-constrained. A cheap check: no biome forbids more than half the others.

**Deliberately absent from the contract:** spawn tables, loot, mob lists, ambient audio, weather, fog colour. Those hang off `material_id` or a parallel presentation table, keyed by biome id but owned by gameplay code. The generator must not grow a dependency on them, or the gameplay churn you are expecting will reach into terrain generation.

**Author it as data on disk** — JSON or TOML, hot-reloaded in the browser prototype, baked into a buffer at build time for the engine. The prototype's whole value is iterating on these numbers without a rebuild.

## Determinism, seeding and generator versioning

When the base terrain is a pure function and the save file holds only deltas against it, the function *is* the save file. Any change to it silently corrupts every existing world. This section is cheap to implement now and very expensive to retrofit.

### Per-feature seed derivation

Never thread one RNG through the layers in order. Derive an independent seed per feature:

```c
seed_feature = hash64(world_seed ^ FEATURE_ID)
```

with `FEATURE_ID` a compile-time constant per layer (`CONTINENT`, `DANGER`, `CELLS`, `RIVERS`, `CAVES`, …). Retuning river carving then leaves the continent and biome layout byte-identical, which turns parameter iteration from "every change reshuffles the world" into "every change is a controlled experiment". This matters enormously during prototyping and is nearly free.

### Hash noise, not texture noise

Use an analytic integer hash — PCG or a small xxhash variant — rather than a permutation texture. Texture lookups differ in filtering and precision between the browser prototype, the compute shader and any CPU-side evaluation; integer hashes are bit-exact everywhere, and they cost less than a dependent texture fetch.

### CPU/GPU parity

**The CPU build is the authority** ([ADR-001](adr-001-field-function-authority.md)). This reverses the obvious arrangement, and the reason is that the GPU cannot hold still: WGSL §15.7.5 lets an implementation reassociate and fuse at will, with no opt-out, so a GPU result is not reproducible across backends and cannot anchor a golden hash. A CPU build with `-ffp-contract=off` and no `/fp:fast` can.

There is still only one *source* — the dialect — so this is not two implementations. In order of preference:

1. Compile the one source for both. HLSL is the same text; WGSL is generated.
2. Pin golden hashes to the CPU build, and compare CPU to GPU within a tolerance. Never by hash: that comparison cannot be made exact, by specification.
3. Where a GPU result must feed a decision, keep the decision tolerant of a few centimetres.

**No libm anywhere upstream of the hash.** `pow`, `exp`, `log`, `sin` and `cos` are not exactly specified, and glibc disagrees with the MSVC CRT by an ULP. That is enough: `cos`/`sin` in the cell scatter moved cell positions by an ULP, too little to change which cell is nearest but enough to perturb a blend weight, move a height across a quantisation boundary, and relocate a river. It cost three golden seeds in eight. Use rejection sampling normalised with `sqrt` for directions, and rational curves for shaping.

The dangerous part is that `generator_version` 1 and 2 passed CI **by luck** — the jitter was already there, and the heights simply happened not to straddle a quantum on those eight seeds. A determinism property that holds by luck is indistinguishable from one that holds, until it isn't. Bisect a divergence with per-layer component hashes rather than reasoning about it: the first layer whose hash differs is the answer, and in this case every plausible suspect upstream was innocent.

**Measured: the CPU path is bit-identical across compilers and platforms.** The golden hashes are blessed by MSVC on Windows and verified by GCC on Linux in CI, and they match exactly — as do every other figure the harness reports, to the digit. So "stable across runs and platforms" is a demonstrated property of the C++ build rather than an aspiration, and the golden-seed gate means something. It is checked on every commit touching `worldgen/`, which is the only way it stays true.

This says nothing about the GPU path, which §15.7.5 puts permanently out of reach of an exact comparison.

### Generator versioning

Store `generator_version` in the world save. Pin it per world and never migrate silently.

The failure mode is specific: a player digs a tunnel, you retune cave density, they load the save and their tunnel now opens into solid rock or empty air, because the edits are voxel deltas anchored to a base that moved. There is no good automatic fix — remeshing deltas against new terrain is ill-posed.

Practical policy:

- Keep old generator versions compiled in behind a switch. They are a few kilobytes of shader each.
- Bump the version on *any* change to layer parameters or noise, not just structural changes.
- A hash of the full parameter block plus shader source, computed at build time, makes the bump automatic and un-forgettable.
- During prototyping, before there are saves worth keeping, this is a no-op. Build it anyway while it costs nothing.

## Runtime storage: the SVDAG holds edits, not terrain

The base terrain must never be stored. Not in the DAG, not as a heightmap, not on disk. The numbers settle it:

| Quantity, 0.5 m voxels | R = 10 km | R = 20 km |
| --- | --- | --- |
| World bounds | 20 × 20 km | 40 × 40 km |
| Surface columns | 1.6 × 10⁹ | 6.4 × 10⁹ |
| Heightmap alone, 2 bytes/sample | 3.2 GB | 12.8 GB |
| Surface voxels, \~1.5× columns | 2.4 × 10⁹ | \~10¹⁰ |
| Surface voxels at 1 bit — a hard floor | 300 MB | 1.25 GB |

That last row is a floor no compression beats, and real SVDAG nodes cost far more than a bit. Worse, SVDAG's compression comes from *repeated structure*: it is excellent on architectural and voxelised-CAD scenes and poor on noise-driven terrain, where leaf-level subtrees are nearly all unique. The dedup you would get is mostly from fully-empty and fully-solid subtrees, which is real but nowhere near enough.

**So: base terrain is regenerated on demand in the fill compute shader, and the SVDAG stores only player edits as a sparse overlay.**

This inverts the economics completely. An unedited world is an empty DAG. A dug tunnel is perhaps 10⁴–10⁵ voxels; even a heavily-played world is maybe 10⁷ edited voxels scattered through 10¹³ of volume, and every unedited subtree collapses to one shared node. Save files go from "impossible" to kilobytes.

### Overlay semantics

Each edited leaf stores an **absolute** density and material, not a delta against the base function.

The reason is the versioning problem from the previous section. With deltas, any change to the generator moves every edited voxel. With absolute values, the excavation itself survives a generator change intact and only the seam where it meets regenerated terrain is wrong. That is the difference between a cosmetic artefact and an unloadable save.

Sampling is then: `density = edit_overlay.contains(p) ? edit_overlay.read(p) : field(p)`, with the containment test being the DAG descent, which bails out at the first empty node — usually immediately.

### Residency and streaming

The DAG lives in a virtualised structured buffer with a page table: fixed-size pages, resident set driven by player position, cold pages evicted to disk. Because the overlay is sparse, the resident working set is small and the page table rarely moves — most of the world has no pages at all.

The base-terrain side of streaming is simpler still: there is nothing to stream. A chunk entering range is dispatched to the fill shader, meshed, and that is the whole pipeline. No I/O, no decompression, no cache coherence between players.

### What this buys and what it costs

- **Buys:** no disk footprint for terrain, trivially parallel generation, instant world creation, tiny saves, no cache invalidation, and a world size limited by float precision rather than by storage.
- **Costs:** every chunk load pays full generation cost, so the field function's per-sample budget is a hard constraint rather than a soft one. Budget it explicitly — see the parameter table — and profile the field function as a first-class concern from the first week.

## Meshing, LOD and the physics handoff

### The per-chunk compute pass

One dispatch per dirty chunk, producing three outputs: a high-resolution vertex/index buffer for rendering, a low-resolution buffer for physics, and a one-word **classification flag** read back with the geometry.

The classification is the important addition. During meshing, test whether the chunk is locally 2.5D — exactly one sign change per column, no edit overlay present. That single bit decides which physics shape gets built, and on a typical world the large majority of chunks pass.

### Noise filtering and LOD

**Octave count must fall with voxel size.** A chunk meshed at 2 m voxels must not evaluate octaves whose period is below 4 m, or it samples detail it cannot represent, and the result disagrees with the same ground meshed at 0.5 m. The symptom is terrain that visibly changes shape as you approach it.

Drop octaves at the Nyquist limit for the LOD's voxel size, and **fade the last surviving octave's amplitude to zero across the transition** rather than cutting it. A hard cut pops; a fade is invisible and costs one multiply.

This makes the field function's LOD behaviour a correctness property, not a performance tweak. Test it: mesh the same region at every LOD and assert the heightfields agree within the coarser LOD's voxel size.

### Seams

Surface nets across an LOD boundary leaves cracks. In order of effort:

1. **Skirts** — extrude a downward collar at chunk borders. Ugly under grazing light, invisible most of the time, twenty minutes of work. Correct choice for the prototype.
2. **Boundary cells at the finer resolution** — the coarse chunk generates its border row at its neighbour's resolution. Clean, moderate complexity, the usual production answer for dual methods.
3. **Transvoxel-style transition cells** — designed for marching cubes; adaptable but it is real work.

Decide this after the pipeline runs end to end, not before.

### Async readback

Triple-buffered staging. Expect two to three frames of latency, so physics trails rendering by 35–50 ms at 60 Hz.

For static terrain that is harmless. The one case where it bites is **active digging**, where the player expects the hole to be walkable the instant it appears. Mitigation: on an edit, immediately disable collision within the edited volume's AABB and restore it when the new shape lands. The player falls into the hole slightly early rather than bouncing off geometry that no longer exists, which is the right failure direction.

### Jolt shape construction

| Chunk class | Shape | Notes |
| --- | --- | --- |
| 2.5D, unedited — most of the world | `HeightFieldShape` | Readback is a column of heights, not a vertex buffer. Build cost and query cost both far below a mesh. Needs a power-of-two sample grid, which a chunk already is. |
| Overhangs, caves, or any edit | `MeshShape` via `MeshShapeSettings` | Cook on the background pool. Tune `mMaxTrianglesPerLeaf`. |

Cook off the main thread, then swap on it:

- Build shapes on a worker pool, never on the main thread.
- Queue completed shapes and apply them in a batch at a fixed point in the frame, with a hard cap on swaps per frame — each `SetShape` touches the broadphase.
- Static terrain bodies take `EActivation::DontActivate`, and mass properties need no update.

### A caution on physics resolution

A lower-resolution physics mesh means the player visually stands above or below the ground they are colliding with. At half resolution over 0.5 m voxels the error is small; at quarter resolution it is not.

Use full-resolution physics for the chunks the player can actually touch — a small radius — and the low-resolution mesh only beyond it, where it serves projectiles and distant AI. This costs a little more readback near the player and removes a whole class of "I'm floating" bug reports.

## Numerical precision and world coordinates

A 20 km radius world is right at the edge of what float32 handles gracefully, and the symptoms (shimmer, z-fighting, jittering physics) are easy to misdiagnose as bugs elsewhere.

float32 has a 24-bit significand, so the spacing between representable values grows with magnitude:

| Coordinate magnitude | float32 ULP |
| --- | --- |
| 1,000 m | 0.06 mm |
| 10,000 m | 1.0 mm |
| 20,000 m | 2.0 mm |
| 40,000 m | 3.9 mm |

**Centre world coordinates on the origin** — ±R, not 0…2R. That alone halves the worst-case error for free.

### Rendering

Use camera-relative transforms: subtract the camera position on the CPU in double, upload the camera-relative model matrix, and let the shader work in small numbers. Without this, 2 mm of vertex jitter is amplified by the projection and shows as shimmer on distant geometry and as shadow acne.

### Mesh vertices

Store vertices **chunk-local**, quantised to 16-bit normalised over the chunk's extent. A 32-voxel chunk at 0.5 m spans 16 m, so 16-bit gives 0.24 mm of resolution — better than float32 at world scale, at half the bandwidth. The chunk origin goes in the draw constants as a double-derived offset. This sidesteps the precision problem and shrinks the vertex buffer in one move.

### Physics

Jolt supports a double-precision body-position mode (`JPH_DOUBLE_PRECISION`, `RVec3`). At 10 km float is adequate; at 20 km it is marginal, and the failure shows up as slow drift and jitter in resting contacts far from the origin.

Two options, pick one deliberately:

1. **Enable double precision in Jolt.** Simple, costs some memory and a little throughput, and removes the whole class of problem. Preferred unless profiling says otherwise.
2. **Origin rebasing.** Shift the world origin when the player crosses a threshold. Cheaper at runtime, but every system holding a world position must be notified, and the ones that are missed fail subtly and late.

### Field function

The generator itself is fine in float32 even at 20 km: with a 1 m finest octave there are still \~500 representable positions per lattice cell. No special handling needed — just do not compile it with fast-math, for the parity reasons in the determinism section.

## Validation harness and acceptance criteria

Requirements 3 and 4 say "every seed". That is a testable claim, and it should be tested automatically from the first week rather than checked by eye on whichever seed happened to be open.

The harness runs the generator headless over N seeds at coarse resolution — a 1024² sample grid over the disc is plenty — and asserts the following. Fast enough to run 200 seeds in CI on every commit touching the generator.

| Check | Assertion | Catches |
| --- | --- | --- |
| Presence | Every biome has ≥ 1 cell, all N seeds | Assignment deadlock; over-tight danger bands |
| Quota | Per-biome land share within ±10% of target | Granularity too coarse; bands not covering \[0,1\] |
| Radial order | Spearman correlation between a biome's `danger_preferred` and its cells' mean normalised area ≥ 0.8 | Danger field defined on radius instead of area; `w` too high |
| Adjacency | No cell borders a biome its `adjacency_mask` forbids | Rules silently ignored; a danger field fast-varying enough that the ordering can no longer keep forbidden pairs apart |
| Land fraction | Within ±5% of target, all seeds | Continent mask drifting with parameter edits |
| Edge taper | No land above sea level past `r = 0.95`; terrain below void threshold at `r = 1.0` | Taper too weak for an unusual seed |
| Home landmass | The spawn landmass holds ≥ 16 cells, about two mean biome patches | A world that spawns the player on a bare rock |
| Boat connectivity | Flood fill over land + navigable water reaches 100% of biomes | Unreachable islands |
| Islandness | Landmass count and the spawn landmass's share of land, **measured and printed, never asserted** | Nothing — it is a reading, not a gate |
| Slope budget | ≥ 60% of land under 30° | Amplitude or octave settings making a biome unwalkable |
| Spawn quality | Spawn point is flat, coastal, in the calmest biome, deterministic | Spawn logic regressions |
| River sanity | Every traced river is monotonically descending and terminates in ocean | Carving order bugs; endorheic basins |
| LOD agreement | Height at every LOD matches LOD 0 within that LOD's voxel size. Worst case 0.41 of a voxel across 0.5–64 m | Octaves not dropped at Nyquist. Catches dropping too much; blind to a normalisation error smaller than the existing worst case |
| Determinism | Hash of the sample grid is stable across runs and platforms, **for the C++ build**; GPU paths are compared within a tolerance instead | Non-deterministic iteration order; fast-math |
| Throughput | Nanoseconds per field sample, tracked over time | Silent cost creep in the field function |

**Foot connectivity was removed from this table, and that is a correction rather than a relaxation.** It read *"flood fill from spawn over walkable land reaches ≥ X% of land cells"*, catching *"biomes stranded behind cliffs"* — with `X` left as a literal placeholder. The implementation filled it in at 75%, picked to sit just under what the world happened to produce, and flood-filled on `is_land` without consulting slope at all. So it never tested cliffs; it tested whether the world was one continent, and quietly made Pangaea a pass condition. Cliffs are already covered by the slope budget, and "every biome reachable" by boat connectivity. What remains is a floor on the spawn landmass being big enough to play on, plus islandness as a *reading*. See [`tools/validate/README.md`](../tools/validate/README.md) §8 for the measurement that found this.

### Golden seeds

Pin a handful of seeds and store the hash of their sample grid as a checked-in golden file. Any change to the generator breaks them — deliberately.

This doubles as the generator-version mechanism from earlier: the gate is "golden hashes changed, so either revert or bump `generator_version`". It makes the version bump impossible to forget, which is the only way that discipline survives contact with a year of tuning.

**Built at M2, and the shape it had to take is worth recording.** "Impossible to forget" needs two things that the first version of this had neither of. First, the check has to be part of `cmake --build`, because a check you run by hand is one you skip on exactly the commit that needed it. Second — and this is the part the design did not anticipate — the version and the hashes have to live in *different* files. With both in `golden.json` there is no way to distinguish "the author bumped the version deliberately" from "the author re-pinned a world that drifted", because re-pinning rewrites both at once. So `kGeneratorVersion` moved into `worldgen/generator_version.h`, `golden.json` records the version its hashes were measured at, and `--bless` refuses to write moved hashes back under an unchanged version. Without that refusal the gate is a speed bump: the whole mechanism rests on there being no one-command way to make it green.

### The contact sheet

Automated checks cannot tell you whether a world is *interesting*. Have CI emit a single PNG contact sheet of 64 seeds rendered as biome maps, attached as a build artifact.

Thirty seconds of looking at that image catches things no assertion will: every seed having the same silhouette, one biome always hugging the coast, rivers all running the same direction, the radial structure becoming visible. It is the cheapest quality tool in the project.

## Prototype plan

Two tracks, independent until a single small merge point. Track B is built against a **trivial analytic world** — a sine heightfield plus a sphere for overhangs — so that pipeline bugs are never confused with worldgen bugs, and so neither track waits on the other.

No dates here; velocity is unknown. The ordering and the exit criteria are the content.

### Track A — worldgen, browser / WebGPU

| # | Milestone | Exit criterion |
| --- | --- | --- |
| A1 | WebGPU scaffold, field harness, seed scrubber | Layer-0 height and the danger field render as a 2048² map; seeds scrub interactively |
| A2 | Region cells and quota assignment | Biome map renders; the area histogram sits on the quota targets |
| A3 | Headless validation harness | 200 seeds green on every check; contact sheet emitted |
| A4 | Height composition and rivers | Shaded relief reads as a world, not as noise |
| A5 | 3D density, caves, cross-section view | A vertical slice shows caves and overhangs where intended |
| A6 | Archetype hot-reload and tuning UI | Someone who is not the author can retune a biome |

### Track B — voxel pipeline, C++

| # | Milestone | Exit criterion |
| --- | --- | --- |
| B1 | App, swapchain, trivial analytic field | Something on screen |
| B2 | GPU surface nets, one chunk | Meshed sine terrain rendering |
| B3 | Chunk streaming, LOD, skirts | Flight over the trivial world holds target frame rate |
| B4 | Async readback, `HeightFieldShape`, character | A capsule walks on trivial terrain |
| B5 | `MeshShape` path, chunk classification | A capsule walks over an analytic overhang |
| B6 | SVDAG edit overlay, digging | Dig a hole; it persists and physics follows within a frame or two |
| B7 | Virtualised buffer, paging, save/load | Edits survive a restart |

### Merge

| # | Milestone | Exit criterion |
| --- | --- | --- |
| M1 | Compile the dialect field function as HLSL; swap out the trivial field | Walking the real generated world in the engine — **done**: 120 m walked, feet 3.4 mm from the field on average, CPU and GPU density agreeing to 6 µm |
| M2 | Golden seeds and version pinning wired into the C++ build | Changing a generator parameter fails the build until the version is bumped — **done**: `blend_width` 500 → 505 turns `cmake --build` red, `--bless` refuses while the version is unchanged, and only a bump in `worldgen/generator_version.h` clears it |

### Keeping the merge small

M1 is the only coupling between the tracks, and its cost is decided months earlier by how the field function is written. Keep it cheap:

- Write the field function in the **restricted C-like dialect** of [ADR-001](adr-001-field-function-authority.md): it compiles unmodified as C++ and as HLSL, and `tools/wgslgen` emits the WGSL. No pointers, no structs, plain functions over `float`/`float2` and a small builtin set.
- Keep it in its own directory with no dependency on either host.
- All tuning lives in the archetype data file, not in the shader.
- Verify the engine port by hash — but **only CPU against CPU**. The C++ build with `-ffp-contract=off` is the determinism authority, and a CPU-to-GPU comparison can only ever be a tolerance check: WGSL §15.7.5 permits reassociation and FMA fusion at the implementation's discretion, with no way to switch them off.

Done that way there is no port at all for HLSL — it is the same text — and the WGSL is a build product that cannot drift. Done badly it is a rewrite, and the browser prototype stops paying for itself.

**Kernel code is excluded.** `surface_nets.wgsl` and anything else using workgroup memory, atomics, storage buffers or barriers stays hand-written per backend. It never needs CPU evaluation, so the dialect would cost without buying anything — and those are precisely the constructs that would make a small generator impossible.

## Repository structure: one project, not two

**One repository.** The deciding argument is that `worldgen/` is consumed verbatim by both tracks. A repository boundary through it is a *version* boundary, and a version boundary through the one artefact that must never drift is exactly the wrong place to put one. You would spend the project answering "which commit of worldgen is the engine pinned to, and does the validator agree?"

```
/
├─ worldgen/                 # the shared source of truth
│  ├─ shaders/               # dialect: compiles as C++ and HLSL, generates WGSL
│  │  ├─ field_types.h       # the C++ half of the dialect
│  │  ├─ noise.h             # hash noise, fbm, ridged
│  │  ├─ field.h             # layers 0,1,4,5,6
│  │  ├─ cells.h             # layer 2 lookup
│  │  └─ surface_nets.wgsl   # meshing kernel -- hand-written per backend,
│  │                         # outside the dialect (ADR-001 scope)
│  ├─ assign/                # layer 3, portable C++, no host deps
│  ├─ data/archetypes.json   # the biome table
│  └─ golden/                # pinned seed hashes
├─ tools/
│  ├─ mapview/               # Track A: TS + WebGPU prototype
│  └─ validate/              # headless harness, CI entry point
├─ engine/                   # Track B: C++
│  ├─ svdag/                 # edit overlay, virtualised buffer, paging
│  ├─ meshing/               # dispatch, readback, classification
│  ├─ streaming/             # chunk residency, LOD
│  ├─ physics/               # Jolt integration, cook pool, shape swap
│  └─ render/
├─ third_party/              # Jolt and friends, as submodules
├─ docs/
├─ CLAUDE.md
└─ README.md
```

### Why one wins

- The shader source, the archetype data and the golden hashes are shared. One copy, one commit, atomically changed.
- One CI pipeline gates both. A shader edit can run the 200-seed validator *and* a C++ build in the same check.
- The WGSL → HLSL port lands as a single reviewable diff with both sides visible.
- Repo count is cheap to increase later and expensive to decrease. Starting merged keeps the option open.

### The honest costs

- Two toolchains in one tree — CMake and npm. Handled with path-filtered CI workflows so a renderer change doesn't run the web build.
- Everyone clones everything. Immaterial at this size; sparse checkout if it ever isn't.
- If `tools/mapview` ever ships publicly while the engine stays closed, you would have to split. Treat `worldgen/` as an internal library with a deliberate API surface and that split stays a `git filter-repo` away rather than a rewrite.

### Conventions worth setting on day one

- Path-filtered CI: `worldgen/**` runs the validator; `engine/**` runs the C++ build and tests; a change to either runs both.
- `worldgen/` depends on nothing in `engine/` or `tools/`. Enforce it with a lint rule, not with discipline.
- Golden hashes are checked in and reviewed like code. A diff to them must be deliberate.
- Submodules pinned by commit, updated in their own PRs.

## Risks and open questions

### Does the SVDAG earn its complexity?

This is the one place the stated architecture deserves a challenge. Once the DAG holds only edits, the thing it is storing is sparse, small, and mostly append-only — and a DAG's whole advantage is deduplicating *repeated structure* across a large volume.

A hash map of 16³ edited bricks would hold a heavily-played world in a few tens of megabytes, is perhaps a tenth the code, has no pointer-chasing descent in the sampling path, and serialises trivially. The DAG wins if edits become extremely numerous or highly repetitive — large regular excavations, player-built structures voxelised into the same field.

Recommendation: **build the brick hash map at B6, instrument it, and promote to a DAG only when measurements demand it.** The sampling interface is identical either way, so this is a contained swap rather than a rewrite. Deciding now, before there is a single edit to measure, is the expensive version of this choice.

### Ranked risks

| Risk | Impact | Mitigation |
| --- | --- | --- |
| Field function too slow per sample | High — the whole no-storage bet depends on it | Budget ns/sample from week one; track it in CI. Fallback is a bounded LRU disk cache of generated chunks |
| Radial structure visible as rings | High — breaks the feel, hard to spot from one seed | Contact sheet every build; `w` and warp amplitude tuned against it |
| Readback latency during digging | Medium — feels bad, very visible | Disable collision in the edited AABB until the new shape lands |
| LOD octave fading insufficient | Medium — terrain morphs on approach | LOD-agreement assertion in the harness; analytic filtering if fading is not enough |
| Heightfield → mesh transition on first edit | Medium — a pop or a one-frame hole | Classify and cook the mesh before retiring the heightfield; swap in one step |
| Warp amplitude mismatched to cell size | Low — boundaries read as geometric | Keep warp amplitude near cell radius; visible immediately in the map view |
| GPU/CPU numerical divergence | Low, but silent, and cannot be eliminated | Integer hash noise; one dialect source so there is nothing to drift; CPU-to-GPU compared within a tolerance in CI, since §15.7.5 rules out an exact check |
| 20 km world reads as empty | Low now, high later | Build at 10 km; keep R a parameter; revisit with real content density |

### Open questions

- **R = 10 km or 20 km?** Affects nothing structural, everything about feel. Deferred until there is content.
- **Voxel size — 0.5 m or 0.25 m?** Costs scale cubically in generation and quadratically in surface count. 0.5 m is the recommended default; 0.25 m should be justified by a specific gameplay need.
- **Vertical extent?** Chunk indexing and the DAG root both want a bounded Y. ±512 m is a reasonable starting guess but should be set deliberately.
- **Multiplayer?** If yes, determinism moves from convenience to correctness, and "GPU is the sole authority" stops working — a headless server has to generate terrain too. This is the single question whose answer most changes the architecture, and it is worth answering early even though gameplay is undecided.
- **Is open water traversable content or just a boundary?** Partly answered (2026-11-23): water is spacing between land, traversable by boat or, over shallows, on foot. Biomes do not follow it. See *Layer 0, proposed* for the shelf and the per-seed land lottery. Currents and navigable channels are still undecided.
- **Do caves need to be biome-aware?** Currently they are a per-biome parameter. If caves become a destination rather than a feature, they need their own placement layer.

## Appendix A — starter prompt

See [`docs/starter-prompt.md`](starter-prompt.md). Paste it into a fresh session in an empty repository; it bootstraps the tree and takes Track A to milestone A1.

## Appendix B — CLAUDE.md

See [`CLAUDE.md`](../CLAUDE.md) at the repository root. It holds the invariants and gotchas only; this document is the reference it points at.

## Appendix C — parameters and budgets

Starting points, not measurements. Every budget row is a number to instrument and then argue with; the point is to have one from day one so cost creep is visible.

### Spatial

| Parameter | Value | Note |
| --- | --- | --- |
| Voxel size at LOD 0 | 0.5 m | 0.25 m costs 8× in generation, 4× in surface count |
| Chunk | 32³ voxels = 16 m cube | Also the `HeightFieldShape` sample grid |
| Vertical extent | ±512 m | 64 chunks tall; bounds the chunk index and the DAG root |
| LOD levels | 8 | 0.5 m through 64 m, doubling |
| LOD 0 radius | 128 m | Each level doubles; level 7 reaches \~16 km |
| Field samples per chunk | 35,937 (33³) | One-voxel apron for normals and seams |

### Generation

| Parameter | Value | Note |
| --- | --- | --- |
| Field budget | ≤ 20 ns/sample | 0.7 ms per chunk serial-equivalent; the hard constraint of the no-storage design |
| Region cells, R = 10 km | \~2,430 | 0.12 km² each. The rule of thumb below undersizes badly, and less land needs more cells, not fewer |
| Region cells, R = 20 km | \~960 | Same cell size, more of them |
| Cell lookup grid | 64 × 64 buckets | A handful of candidates per sample |
| Boundary warp amplitude | \~1.3 km | Roughly one cell radius; the parameter that makes cells read as coastlines |
| Danger noise weight `w` | 0.60 | The most important feel parameter in the generator. 0.15–0.25 was the first guess and reads as a dartboard; see `tools/validate/README.md` §5 |
| Danger feature size | 2 km | Smaller than the original 3–6 km. Fragments the assignment on its own; the layer-3 repair pass is what makes it read as zones rather than noise |
| Centre boost, bands (v52) | 0.30, 0.30 | Extra danger over the centre alone, gone by (r / r_land)^2 = 0.35: `layer1_centre`. The boost deepens `w`'s own pockets; the bands follow a 2.5 km noise's zero lines |
| Start to dark forest (v54) | 200-700 m | The spawn check `near_biome`: forest at the end of a straight walk over land, none nearer than 200 m. Relaxes to 1200 m, then is dropped |
| Patch repair passes | 4 | Converges by 4. Without it, `w` and patch size are the same knob |
| Continent fBm | 4–6 octaves, 2–8 km base | Simplex family, never classic Perlin |
| Land fraction | 32% mean | A distribution, not a target: seeds run 28–38%. The harness asserts the mean within ±2 and each seed inside 26–45%. The spread is the point — the archipelagos are its low tail |
| Quota tolerance | ±10% relative | Granularity-limited; tighten by adding cells |

### Runtime

| Parameter | Value | Note |
| --- | --- | --- |
| Mesh dispatch budget | ≤ 0.25 ms GPU per chunk |  |
| Chunks remeshed per frame | ≤ 8 | Hard cap; queue the rest |
| Readback latency | 2–3 frames | 35–50 ms at 60 Hz |
| Staging ring | 3 buffers | Triple-buffered |
| Jolt cook budget | ≤ 1 ms per chunk, on a worker | Never on the main thread |
| `SetShape` swaps per frame | ≤ 4 | Each one touches the broadphase |
| Full-resolution physics radius | 64 m | Beyond it, the low-resolution mesh |
| Vertex format | 16-bit chunk-local position | 0.24 mm over a 16 m chunk; half the bandwidth of float32 |
| Resident chunk mesh memory | \~200 MB | \~4,000 chunks at \~48 KB; measure and revisit |

### Validation

| Parameter | Value |
| --- | --- |
| Seeds per CI run | 200 |
| Sample grid per seed | 1024² over the disc |
| Contact sheet | 64 seeds, one PNG, every build |
| Golden seeds | 8, hashes checked in |
