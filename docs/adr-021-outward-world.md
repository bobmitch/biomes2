# ADR-021: The outward world -- a central start, rings of myth, an outer range with walled passes, and water above sea level

Status: **proposed**, 2026-12-16. Nothing here is built. Written with Mitch
in a design session (no code was run but reads); it is meant to be picked up
by a session that CAN build and run the test suites, a phase at a time.

It reshapes ADR-015's world layout. It **supersedes ADR-015 decisions 1
(danger inward), 2 (Olympus at the centre) and 3 (the wall as one ring)**
and changes the geometry of 4 (spawn) and 7 (the breach). Everything else in
ADR-015 stands: decision 0 (data and Lua first, C++ provides verbs), 5 (ore
rides the rocks layer), 6 (the sites layer), the boss candidates and the
oracle reveal in 7, 8 (progress is world state, Gifts per player), 9 and 10
(character and world saved apart).

**Read before building any phase**: `docs/worldgen-design.md`, CLAUDE.md's
invariants (above all 9: no libm upstream of the hash -- every new radial or
angular term below must be written with `+ - * / sqrt floor`, using the
projection trick `wall_ring_radius` already uses instead of an angle), and
the v23-v30 entries in CLAUDE.md, which are the history of the code this ADR
rewires.

## Context: what the session decided, and why

Mitch's draft, refined in discussion:

| Ring | Biome and mythic flavour | Look and shape | Contrast with the ring before |
| --- | --- | --- | --- |
| 1 Centre | Heartland Meadows (pan-European pastoral) | Rolling hills, wildflowers, birch and apple groves, streams, gentle limestone outcrops | Open sightlines, bright, easy building and orientation |
| 2 Inner | Hercynian / old-growth woods (Celtic, Germanic, Slavic deep forest) | Towering dark conifers and ancient oaks, dense canopy, mossy karst overhangs, sunken barrows | Darkness and enclosure; ravines and caves bring verticality and mining |
| 3 Middle | Split sideways: **Sunken Fens** (northern myth) and **Ochre Karst and Sunken Aqueducts** (Mediterranean frontier) | Peat bogs, dead grey willows, misty pools, sunken megaliths / terracotta cliffs, terraced limestone overhangs, dry riverbeds, classical ruins | Exposure and environmental friction; both at one difficulty |
| 4 Outer foothills | Titan-scarred crags (primordial, elemental) | Black basalt, fractured marble strata, deep caverns, wind-carved arches, storm-lit skies | Hostile geometry and extreme weather |
| 5 Perimeter | The Pantheon Peaks: an outer MOUNTAIN RANGE whose summits are rival seats -- Olympus, a Hyperborean ice spire, a Tartarean caldera, a Celtic sky-tor | Each summit a distinct apex | Endgame; only one summit is the true Zeus summit |

Answers given on 2026-12-16, which this ADR treats as decisions:

1. **The meadows are islands like everywhere else**, with streams and rivers
   carved in. **Water in rivers above sea level** is wanted if it can be done
   at a reasonable cost: it is something Valheim does not have.
2. **The start is roughly central**, with the seed still free to give a large
   landmass or a tiny starter island.
3. **Archipelago-like, with continent-scale structure** overall.
4. **The summits are decoys**: the true one cannot be guessed ahead of time.
   The perimeter is a whole **mountain range**, its height driven by a
   per-seed factor, so summits are not bolted on later; then the range falls
   away to the world's edge, **widening the disc a little if needed**.
5. **The story** (ADR-015's amnesiac war god) is parked: maybe endgame, too
   early to say.
6. **The wall becomes walls across the range's PASSES**, not a ring.

The framing that ties the pantheons together (proposed, not yet agreed):
every culture drawn on has **giants before the gods** -- Titans, Jotnar,
Fomorians -- so ring 4 is the primordial giants' ground and ring 5 the gods'
seats. Walking outward is walking backward through myth.

### Facts that shape the design

- **The world is a disc of R = 10 km** (`WorldParams::radius`), land within
  about `r_land` 0.85, an archipelago of ~29% land and ~34 landmasses a seed.
- **The outward danger field still exists**: `D = saturate(r^2 + w fbm)` is
  `danger_invert = false` (`BIOMES_L0="danger_invert=0"`, `validate
  --no-invert`), bit for bit the pre-v23 field.
- **Layer 3 already interleaves two biomes of similar danger sideways**
  (badlands/ashlands, highland/taiga), so ring 3's split is native.
- **The terrain material weights hold TWELVE slots** (a `uint3` in
  `surface_nets.hlsl`; `engine/field/world_gpu.cpp` refuses more): ten
  biomes, the seabed and the wall's rock. **A biome row per summit flavour
  does not fit** without widening that packing.
- **Water is a half-space at sea level** (ADR-006 superseded, CLAUDE.md "the
  shoreline"). As read from the code, a river channel above sea level is a
  DRY channel: `SeedWorld::RiverSeg` stores `ax az bx bz width depth` and no
  water level, and nothing draws or floats on river water. **Phase 0
  confirms this before anything is built on it.**
- **Rivers are traced on a depression-filled surface** (priority flood), so
  every traced path descends monotonically to the sea by construction. The
  fill itself is information: where the filled surface stands over the base
  surface, the tracer found a basin -- a lake -- and its spill level.
- **The river grid is 256 cells over the disc** (~78 m), `river_threshold`
  70 upstream cells; seed counts are in the tens of segments.
- **The ring wall's code is reusable as segments**: `wall_apply` (2.5D
  profile), `wall_face_carve` (3D face in the density, with its no-fold and
  no-shell proofs), the talus apron, the wall rock material, the crest mist,
  `claimed_distance` (the one "this ground is claimed" predicate) and
  `bore_breach` (a passage dug through the root).

## Decisions

### 1. Danger runs outward again

`danger_invert = false`, with `r` measured against the NEW land radius
(decision 5). `danger_preferred` is retuned into the five rings. Ring 3's two
biomes share a band so layer 3 interleaves them; adjacency and quota checks
are re-measured, not assumed.

**Mapping onto today's rows** (so phase 1 is a data edit, not new biomes):

| Ring | Rows (today's name -> role) |
| --- | --- |
| 1 | `meadows` (Heartland) |
| 2 | `forest` -> old-growth woods; `taiga` -> dark conifer woods |
| 3 | `wetland` -> Sunken Fens; `badlands` -> Ochre Karst |
| 4 | `highland`, `ashlands`, `rift` -> crags (basalt, marble strata, storm) |
| 5 | `glacier`, `olympus` -> the range |

Renaming rows is cosmetic (invariant 7: the engine never reads a name); the
LOOK of each is phase 6.

### 2. The start is near the centre, and still varies

`find_spawn` keeps its bearing, criteria and relax ladder (ADR-015 decision
4), but the candidate sweep runs **outward from a central band** (proposed:
candidates within `spawn.band` of the land radius, 0.25 to start) instead of
inward from the rim. `far_from_wall` is retired (no ring); a criterion that
the start is not on the ring 1/ring 2 boundary may replace it. Small starter
islands stay legal: `home landmass` remains a reading. **New reading, not a
check at first**: whether tier 1's essentials (wood, stone, flint, copper,
clay, a river) are on the start's landmass, or within raft reach of it.

### 3. Continent-scale structure inside an archipelago

Layer 0's 7 km regime field already swings regions between continental and
archipelagic. Add a **radial bias** to it (more continental near the centre,
broken up through rings 2-4, mountainous at the rim), and consider turning
on the per-seed draws (built, off). Tuned in `view.exe` first; shipped as
`WorldParams` fields with `validate` flags and `BIOMES_L0` keys, like every
other layer 0 part.

### 4. The outer range, its summits, and the decoys

- **A range is a height term of radius** (normalised area or radius --
  decide which and say why; CLAUDE.md's first gotcha), ridged and
  noise-shaped, scaled by a **per-seed height factor** drawn from the seed.
  Its noise is sampled at the point PROJECTED onto the nominal ring, as
  `wall_ring_radius` does, so there is no angle and no libm.
- **It has an inner ridge, high interior valleys, and an outer flank that
  falls into the sea.** The inner ridge is the barrier; its low points are
  the PASSES (decision 6).
- **Summits are found after the range exists**: the N highest local maxima
  on it, at least `spread_cos` apart (layer 11's own separation test).
  N = 4 to start.
- **The true summit is chosen by a hash of the seed that reads nothing
  visible** -- not height rank, not bearing, not distance from the start --
  so it cannot be inferred from the map. Every summit gets the same
  temple-site kind and a tunnel, so all four look like the finale. The ring
  4 boss reveals the true one (ADR-015 decision 7's oracle, reused).
- **Summit flavours are SITES and STAMPS, not biome rows** (the twelve-slot
  limit above). If a flavour needs its own ground material, widening the
  weight packing is its own decision with its own cost measurement.
- **Building over the range is the bypass to plan for.** Proposed answer:
  lightning (already deterministic per cell, `Lightning`) preferentially
  strikes placed pieces on the range. Not decided.

### 5. The edge, and a slightly larger disc

The land currently tapers to sea from about r 0.8 to 1.0, which leaves no
room for a range plus its outer flank plus a fall-off. **Proposed: R = 12
km**, keeping the inner rings' absolute size and putting the range and its
flank in the added area. The edge beyond is open sea (Oceanus, with the
existing storm weather and, later, a serpent). Costs to measure, not
assume: validate's time (more cells: `cell_area_target` is held constant),
the 1024 sample grid (~23 m a sample), the map paint (2048^2 -> ~11.7 m a
texel), the forest map (~23 m), the fog map.

**"Constant expansion" is NOT a bigger disc.** The bounded disc carries the
equal-area quotas, the golden hash and residency. Expansion, if wanted, is
**sailing past Oceanus into a new world seed** -- characters and worlds are
already saved apart and any character enters any world (`--session-test`
already carries one into a new seed).

### 6. Walls in the passes, tunnels through the summits

The ring wall is replaced by **short god-built walls across each pass** in
the range's inner ridge, plus **one carved tunnel through each summit's
root** into that summit's approach.

- The wall's machinery is generalised from "distance to a ring" to
  "distance to a segment": `wall_apply`'s profile, `wall_face_carve`, the
  talus, the rock material, the crest mist and `claimed_distance` all take a
  segment set. The closure proof changes shape (below).
- **Width is data and narrower**: proposed 80-120 m against today's 300.
  Recompute the face carve's rim band (`2 x ((1 - taper) x half_width -
  kFaceRim)`) and keep it positive; that band is what keeps a wall closed.
- **Tunnels are worldgen, not edits**: capsule chains like the placed caves
  (layer 7's buffers, the cave carve), so they are base terrain, saved by
  nothing, and identical on every machine. They are SEALED at first --
  proposed: a door or seal that is a progression gate (world state), not
  geometry -- so the tunnel is one piece of generated terrain whether or not
  it is open.
- **The breach set piece moves**: `bore_breach` (Zeus' bolt, a passage dug
  through a wall's root) can open one pass wall. Which boss triggers it, if
  any, is open.

### 7. Water above sea level: the local water level

**Water is any air below the LOCAL water level**, where the level is the
highest of:

- sea level, everywhere (unchanged);
- a **river's surface**, within a band round its channel;
- a **lake's surface**, inside a basin the priority flood filled.

Everything that asks "is this water" asks one function instead of comparing
with sea level: physics (`ww_sea_at` and its callers: swimming, wading,
breath, `ear_underwater`), the camera (`camera_underwater`), the sea pass's
per-pixel edge and contact foam, the terrain's wet band, creatures' swim
areas in the navmesh (`nav_tile.h`), spawn and placement rules that test
"dry". A pit dug within a river's band fills to the river's level, which
reads as a water table; a channel dug elsewhere stays dry (no flow
simulation -- the same trade the sea already makes).

- **The level is stored per segment** (`level_a`, `level_b` on `RiverSeg`,
  monotone by construction) and per lake (a polygon or the fill grid's
  cells and their spill height). Worldgen, under the golden hash: a version
  bump.
- **Drawing is the one new piece**: the sea is a projected grid at one
  plane, rivers slope. Rivers draw as ribbons along their segments, lakes as
  flat patches, through `water.hlsl` with the deep sea's trains off and the
  FFT detail scrolled along the flow. Rapids foam from the segment's slope;
  where a segment drops steeply, a stamped step and plunge pool make a
  waterfall, with the translucent layer (ADR-013) as spray.
- **What it buys the game**: waterwheel power from a river's real slope,
  width and depth (the automation power ladder becomes geography), fishing
  water, crossings, a river bed in the audio synth (ADR-020 phase 2).
- **Streams in the meadows** need more, smaller rivers: a lower
  `river_threshold` or a finer river grid. Measured against the river
  sanity check and the throughput guard, not guessed.

### 8. Bosses and gates, one ring at a time (direction, not data yet)

The rule from the session: **the gate is the terrain; a Gift or tool is the
counter to the NEXT ring's contrast**. Tin at v34 already works this way
(depth is the gate, Naiad's Breath only extends it). Candidates, all to be
data in `sites.json` / `progression.lua` / `creatures.json`:

| Ring | Boss (pantheon) | Fight, on systems that exist | Gives | Counters |
| --- | --- | --- | --- | --- |
| 1 | Donn Cuailnge, the Brown Bull (Irish) | Herd boss on the mouflon charge and the herd alarm | Horn lantern: hands-free light that does not gutter | Ring 2's darkness |
| 2 | Leshy (Slavic) | Hides in canopy, found by sound; fells trees onto the player (`--fell-chain`'s blows) | Wayfinder stones that reveal the map round them | Ring 3 fens' mist |
| 3a | Grendel's Mother (Beowulf) | Underwater in her mere: breath, free-diving, darkness | Bog iron; breath and quench | Ring 4 metal and heat |
| 3b | Cacus (Roman) | Sealed smoky cave; dig or blast the roof so daylight and the smoke-escape system open it | Blasting powder that digs terrain | Ring 4 cliffs |
| 4 | Balor of the Evil Eye (Fomorian) | His gaze is a perception cone; break sight with terrain and builds; kill with a sling | Reveals the true summit | The tunnels |
| 5 | Zeus, Typhon, Boreas/Skadi, Taranis | Summoned strikes, lightning rods | -- | -- |

Ring 3: either boss is proposed to open ring 4 (two routes, two toolsets);
not decided.

## Phases, each with a test

Each phase is its own generator version where it moves the world, blessed
deliberately (`validate --bless` refuses moved hashes under an unchanged
version). Every A/B flag is added in both `validate` and `BIOMES_L0`, and an
A/B flag must gate BOTH the CPU and GPU sides (CLAUDE.md, layer 11's lesson).

### Phase 0: measure, no version bump

- **Confirm river water**: find a river segment well above sea level on seed
  0 (`validate --closeup 0`, the viewer's rivers overlay), stand in it
  (`--walk-from x z`, `--shot --cam ... --ground`) and record whether
  physics or the picture shows water. Count segments above sea level per
  seed over 200 seeds. If rivers DO hold water somewhere already, decision 7
  is rewritten before anything is built.
- **Count basins**: from `build_rivers`' filled surface, how many and how
  big are the depressions (filled minus base) per seed -- the lake budget.
- **Prototype in `view.exe`**: the outward danger field plus the radial
  regime bias (decision 3) and a range term (decision 4), as sliders. Shots
  of 8 seeds, and `--scan 32` rows, saved under `build/` and quoted here.

### Phase 1: danger outward, tiers retuned, the start near the centre

`danger_invert = false`; `danger_preferred` per decision 1's table;
`find_spawn` sweeping outward from the band; `far_from_wall` retired; the
ring wall switched OFF for this phase (`wall` inert, as `--no-wall`) so the
start is not measured against a ring that is going away. Olympus's centre
placement (`centre_radius`) set to 0.

- **validate, 200 seeds**: radial ordering in the new direction; quotas;
  adjacency (ring 3's pair must touch each other and ring 2/4); spawn strict
  rate at or above the 95% bar; the spawn's radius distribution (median and
  tails); the new tier-1-essentials reading; trees, rocks, forage, sites and
  caves passing per biome; golden blessed.
- **Engine**: `startup.txt`'s spawn and `--cam`; `--walk`, `--survival-test`,
  `--craft-test`, `--progress-test`, `--boss-test` (the satyr shrine is
  anchored to the spawn and moves with it), `--dive-test` (tin needs a
  drowned aqueduct near enough).

### Phase 2: continent structure and R = 12 km

The radial regime bias and the larger disc, separately flagged.

- **validate**: islandness readings (landmasses, the spawn's share, reach
  on foot with wading), land fraction mean and floor, LOD agreement (must
  stay under 1.00 of a voxel), blend seams, throughput (ns/sample), total
  harness time against today's.
- **Engine**: `--map-test` (the paint's time and texel), the forest map's
  bake time and `BIOMES_FOREST_CHECK=1`, `--band-report`, `--flight 15
  --settle --holes` (0 holes), cracks 0, walking frame time at 1440p.

### Phase 3: the outer range and its summits

Range term, inner ridge, passes, high valleys, outer flank to the sea;
summit search; true-summit hash.

- **validate**, new checks: **range closed** -- a walkable flood (the
  character's 50 degree climb, the same slope rule the viewer draws) from
  ring 4 reaches the range interior ONLY through a pass, on every seed;
  passes counted and spaced; summits N, separated, each on the range; the
  true summit's INDEX uniform over 200 seeds and uncorrelated with height
  rank and bearing (print the contingency table); the outer flank reaches
  the sea all round; LOD agreement on the range (the radial-metre probe
  from `wall face` if the faces are carved).
- **Engine**: `--probe-field --probe-at` on a summit and a pass (CPU/GPU
  parity against the usual ~50 um control); `--flight` over the range,
  holes 0; cracks 0; `--nav-from` into a pass.

### Phase 4: walls in the passes, tunnels through the summits

The ring wall's code generalised to segments; the ring itself deleted, not
left behind a flag, once this passes.

- **validate**, replacing `wall closed`: with every tunnel sealed, the
  walkable flood from ring 4 reaches NO range interior (every pass walled);
  with one tunnel open, it reaches that summit's approach and no other;
  every tunnel's capsule axis air end to end (the `cave entrances` check's
  method); wall face LOD agreement in radial metres; talus checks as `wall
  talus`.
- **Engine**: parity on a pass wall's face; `--crater-test` /
  `--boss-test`'s breach rewired to open a pass wall; `--nav-report
  --nav-from` across an opened pass.

### Phase 5: water above sea level

Decision 7. Ship rivers first and lakes after if the basin count from phase
0 says lakes are worth it.

- **validate**, new `river water` check: along every segment the carved bed
  is below the stored level and the banks above it; levels monotone; no
  level below sea level where the segment is above it.
- **Engine**, a new `--river-test`: a character walked into a river above
  sea level swims; the eye under its surface renders underwater; a pit dug
  inside the band fills to the river's level and one outside it stays dry;
  the sea and `--dig-water`'s stills unchanged; `--swim` unchanged. Stills
  of a river, rapids and a waterfall. **Cost**: walking at 1440p beside a
  river and away from one, a flight along a river, `--gpu-profile` with the
  river pass marked.

### Phase 6: the rings' look

Old-growth woods, fens, ochre karst, crags; wind-carved arches as a new 3D
stamp in the density (the wall face carve's precedent and its no-fold rule).
**Old-growth is the trees' worst case**: measure `--gpu-profile` in the
densest stand at 4K before and after, and keep ring 2 broken by glades and
ravines.

### Phase 7: progression rewired

Decision 8's bosses as data and scripts; `sites.json` rows; the oracle
reveal pointed at the true summit; `--boss-test` and `--progress-test`
extended to the new rings.

## Open questions

- Ring 3: does either boss open ring 4, or are both required?
- Radius of the start band, and whether the start must be on a landmass
  with a river.
- What opens a summit tunnel: the ring 4 boss for all four, or each its own
  trial?
- Whether a pass wall is ever breached (Zeus' bolt, sapper charges), and by
  what.
- The pantheon framing ("giants before gods") and the story (ADR-015's
  amnesiac war god) -- parked.
- Whether the range takes a per-summit ground material (the twelve-slot
  limit).
- How lightning treats building on the range.
- Boats: ring crossings on an archipelago may need them earlier than the
  catalogue (`docs/olympus/catalogue.md`) assumes.
