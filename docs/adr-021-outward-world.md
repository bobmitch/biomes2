# ADR-021: The outward world -- a central start, rings of myth, and mountains scattered by the seed

Status: **proposed**, 2026-12-16; phases 1 (v35-v37), 2 (v38), 3 as
mountains (v40) and 6 (v41-v47) built; decision 4 REVISED to scattered
mountains (2026-12-17), so phases 4 and 5's range work is dropped;
decision 7 shelved; **phase 7 DEFERRED (2026-12-18)** while the early game is
refined on prototype feedback. Written with Mitch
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

| Home ring | Biome and mythic flavour | Look and shape | Contrast with the ring before |
| --- | --- | --- | --- |
| 1 Centre | Heartland Meadows (pan-European pastoral) | Rolling hills, wildflowers, birch and apple groves, streams, gentle limestone outcrops | Open sightlines, bright, easy building and orientation |
| 2 Inner | Hercynian / old-growth woods (Celtic, Germanic, Slavic deep forest) | Towering dark conifers and ancient oaks, dense canopy, mossy karst overhangs, sunken barrows | Darkness and enclosure; ravines and caves bring verticality and mining |
| 3 Middle | Split sideways: **Sunken Fens** (northern myth) and **Ochre Karst and Sunken Aqueducts** (Mediterranean frontier) | Peat bogs, dead grey willows, misty pools, sunken megaliths / terracotta cliffs, terraced limestone overhangs, dry riverbeds, classical ruins | Exposure and environmental friction; both at one difficulty |
| 4 Outer foothills | Titan-scarred crags (primordial, elemental) | Black basalt, fractured marble strata, deep caverns, wind-carved arches, storm-lit skies | Hostile geometry and extreme weather |
| 5 Perimeter | The Pantheon Peaks: an outer MOUNTAIN RANGE whose summits are rival seats -- Olympus, a Hyperborean ice spire, a Tartarean caldera, a Celtic sky-tor | Each summit a distinct apex | Endgame; only one summit is the true Zeus summit |

*(The draft as written. The range was built and dropped on 2026-12-17: ring
5 is now scattered MASSIFS, the three tallest out there being the final
battle's candidates, one of them chosen by the seed -- decision 4 as
revised. Olympus is reserved: no land is placed for it.)*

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

### 0. Rings are danger; biomes are content

These are two different things and the ADR keeps them apart:

- **A ring is a band of the DANGER field** (layer 1): `D = r^2 + w * fbm`,
  the radial term plus a wobble (`danger_w` 0.6, `danger_feat` ~2 km). A
  ring is where D is EXPECTED to lie, not a region anything is drawn in.
  Only the outer range, its passes, walls, tunnels and summits are placed by
  geometry; everything else follows D.
- **A biome is content.** Layer 3 sorts land cells by their D and fills
  each biome's quota, cost `|D - danger_preferred|`, and only swaps a cell
  to a biome whose `danger_band` contains its D. Trees, rocks and ores,
  forage, caves, sites, mist, ground materials and creature spawn rules are
  all keyed by BIOME (the biome-blend weights), never by ring.
- **So a meadow can appear in the middle ring**: wherever the wobble pulls D
  low, and only if D stays inside meadows' band. **How rare and how small**
  is three dials, all data: `danger_band` (how far out a biome may stray:
  meadows is [0, 0.34] today), `danger_w` (how often D dips) and
  `danger_feat` (how big a dip is). The same holds the other way: a pocket
  of a ring 3 or 4 biome near the start, which is the "bold player" case,
  gated by tool tier and wood hardness rather than by distance.
- **"Ring 1's biome" below means its HOME ring** (where its
  `danger_preferred` puts most of it), not a boundary.

**What follows from that, decided or proposed:**

- **Gating is by biome content**, so a pocket is self-consistent: a meadow
  pocket in the middle ring holds meadow trees, copper and strawberries; an
  iron seam is wherever highland is, near the start or not.
- **Creature DIFFICULTY follows danger; the creature KIND follows the
  biome** (decided 2026-12-16). A calm-looking meadow pocket deep in the
  world is dangerous, so it is not a safe haven. See decision 0b.
- **The start is chosen by biome and criteria** (ADR-015 decision 4) within
  a band near the centre: "near the centre" is geometry, "calm" is the
  biome.
- **New `validate` reading (phase 1)**: per biome, its land area by danger
  decile and the count and size of its pockets outside its home band, so
  "rarer and smaller" is a number that can be tuned, not a look.

### 0b. Creature difficulty scales with the EXCESS danger where it spawns

Today a spawn rule names a biome (`creatures.json` `spawns`, `min_weight`),
and quality stars are a flat conditional roll (`roll_stars` in
`engine/mobs/creatures.cpp`; `stars` rows at 0.10 and 0.10, so 90% none, 9%
one, 1% two), capped by a kind's `max_stars`. Nothing reads D.

- **The input is EXCESS danger, not raw danger**: `e = max(0, D(spawn point)
  - danger_preferred of the rule's biome)`. Raw D would double-count: a
  highland creature in highland is already tuned for highland's danger by
  its kind's own numbers. Excess is zero where a biome is at home and grows
  only where the biome has strayed outward -- the meadow pocket in ring 3.
  A biome stranded INWARD of home (an iron seam near the start) gets e = 0
  and its creatures exactly as tuned, which is the bold-player case working.
- **D is read once, at spawn**, on the CPU through `worldgen::layer1_danger`
  (already exposed in `world.h`) with the world's own `WorldParams`. The
  stars are already saved on the `Mob` (mobs.bin v4), so a frozen and
  thawed creature keeps what it rolled and no save format moves. No libm:
  the excess and the curve below are `+ - * /` and a clamp.
- **What it changes, all data** (a top-level `danger` block in
  `creatures.json`, read by `CreatureTable`; refused on unknown keys like the
  rest of the table):
  - `star_gain`: each star row's conditional chance becomes
    `min(max_chance, chance + star_gain * e)`. **The excess is capped by the
    band**: a biome only stands where D is inside its `danger_band`, so e
    can never exceed `band_max - danger_preferred` -- 0.28 for meadows,
    forest and wetland today. The numbers (`star_gain`, `max_chance`,
    `extra_star_from`) are tuned against that cap after phase 1, not
    guessed now (decided 2026-12-16).
  - `extra_star_from`: past this excess (proposed 0.3) a kind may roll ONE
    star above its own `max_stars`. Needs a third `stars` row (health 4x,
    damage 2.5x, scale 1.3 as a first guess) that only danger can reach.
    Bosses keep `max_stars` 0 and are never raised.
  - `group_gain` (optional): group size and spawn `chance` scaled by
    `1 + group_gain * e`, under the rule's existing caps.
- **Later, not now**: a spawn rule may carry `danger` [min, max] on its own,
  so a biome grows VARIANTS far from home (a dire wolf only where forest's
  excess is high). It is the same input and needs nothing new.
- **The player sees it**: nameplates already draw stars (`hud.lua`, the
  `icon:ui.star` images); a third star needs no UI work beyond the count.

**Guard**: `--wildlife-test` (or `--combat-test` D, where the star roll's
distribution is already measured over 200,000 spawns) gains: at e = 0 the
distribution equals today's to the same tolerance (0.0893 against 0.0900);
at e = 0.3 it matches the formula; the extra star appears only past
`extra_star_from` and never on a kind with `max_stars` 0; a creature spawned
at a point and thawed after a save keeps its stars. Mutation: with the
excess forced to 0 the e = 0.3 assertions must go red.

**It can be built FIRST**, on today's world, independent of every other
phase: it reads whatever danger field the world has. The numbers are
retuned once phase 1 turns danger outward.

### 1. Danger runs outward again

`danger_invert = false`, with `r` measured against the NEW land radius
(decision 5). `danger_preferred` is retuned into the five rings. Ring 3's two
biomes share a band so layer 3 interleaves them; adjacency and quota checks
are re-measured, not assumed.

**The rows, and what moves between them.** Today's rows do NOT map one to
one: `badlands` and `ashlands` are volcanic (meteor craters, lava fissures,
sulphur vents, obsidian, basalt columns), which is ring 4's titan-scarred
ground and not ring 3's ochre karst; and the sunken aqueducts -- with the tin
inside them -- live in `wetland` today, where the draft puts them in the
karst. **The twelve-slot material limit caps the table at ten rows**, so the
karst takes `rift`'s slot and the range absorbs rift's content. Renaming is
cosmetic (invariant 7: nothing reads a name), but the RENAMED row keeps its
index, which is what the material slots, `rock_id`s and saved worlds key on.

| Home ring | Row now | Becomes | Main changes |
| --- | --- | --- | --- |
| 1 | `meadows` | Heartland Meadows | Larger share (it is ring 1 alone now: 0.14 -> ~0.18); trees open groves -- birch and a NEW apple species, fewer oaks; more streams (decision 7); flats up; caves down (1 -> ~0.3/km2); keeps copper, the satyr shrine (-> ring 1's boss site) and the oracle tablet, all anchored near the spawn |
| 2 | `forest` | Old-growth woods | Ancient oaks (oak with an age/scale range well past today's), beech; denser canopy BROKEN by glades and ravines (the trees' cost, phase 6); karst overhangs (`overhang_strength` up); caves stay 2/km2 with longer tunnels; copper stays; NEW barrow site kind |
| 2 | `taiga` | Dark conifer woods | Towering spruce and fir (taller height ranges); loses iron and coal to ring 4; danger down from 0.80 to ring 2's band |
| 3 | `wetland` | Sunken Fens | Dead grey willows (a willow variant and more snags), peat ground, mist up (fog density ~1.5x); drowned TEMPLES stay; drowned AQUEDUCTS and tin move to the karst; NEW sunken megalith rock kind bound to a site |
| 3 | `rift` slot | Ochre Karst and Sunken Aqueducts | A NEW row in rift's slot: terracotta and limestone ground and rock scans, terraced overhangs (`terraces` stamps, overhang), dry riverbeds (decision 7's water opts OUT per biome), classical ruins; drowned aqueducts and tin move here; NEW cypress and olive species; limestone caves (~1.5/km2) |
| 4 | `badlands` | Titan-scarred basalt | Unchanged content (craters, fissures, sulphur, obsidian, garnet, basalt, meteoric iron); danger up into ring 4; wind-carved arches (phase 6's new stamp); caves on (deep caverns) |
| 4 | `ashlands` | The caldera fringe | As today; the cold forge stays; it is the approach to the Tartarean summit |
| 4 | `highland` | Marble crags | Fractured marble strata (the wall face's bedding term, reused on a biome); iron, coal and onyx move here from taiga; war temple stays (ring 4 boss site) |
| 5 | `glacier` | The mountains | Placed by the MASSIFS, not by quota (decision 4, revised): every land cell whose lift clears the snowline, anywhere on the disc |
| 5 | `olympus` | The final level | RESERVED since v40: no place in the generated world until the final boss transforms a mountain (decision 4, revised); fulgurite and aether (from rift) move here; `sky_temple` becomes FOUR summit temples, one per summit, anchored to the summits (a new anchor target) |

The danger bands are retuned in that order (proposals, to be swept):
meadows 0.06, forest 0.22, taiga 0.28, wetland 0.42, karst 0.46, badlands
0.62, ashlands 0.70, highland 0.66, with glacier and olympus outside the
quota sort.

**This re-tiers the item catalogue**: copper is ring 1-2; tin ring 3;
sulphur, obsidian, meteoric iron, iron, coal and onyx ring 4; fulgurite and
aether ring 5. `tools/progression/data.py` and the catalogue's tiers follow
the world, not the other way round.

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

### 4. Mountains, scattered by the seed (REVISED 2026-12-17)

**The first version of this decision was built and dropped.** A RING range
round ring 5, with an inner ridge, passes, walled gates and four summits on
it, was built on a branch (tag `range-ring-last`) and read in play as a wall
again -- "the range feels like too much of a ring itself". What replaced it,
decided with the user the same day:

- **Massifs, not a range.** The seed scatters about 15 (`mountains.count`),
  each a prominence of 61-610 m (200-2000 ft) over the land at its foot.
  **There is always a chance of one anywhere**, and both the chance and the
  height grow outward: kept with `density` [0.02 centre .. 1 rim] x t^3, the
  height `lo + (hi - lo) u^k` with k from `skew` [3.5 centre .. 1.4 rim], so
  most are small and the big ones are out. Near the start: none within 3 km
  of the centre and at most 3 within 5.8 km (`near`), which over 200 seeds
  puts 0-3 within 5 km of the start on 195 of them.
- **Natural, not cones** (`field.h` `mountain_one`): an elongated, lopsided
  ellipse warped by two octaves at its own scale; a rounded summit over
  concave flanks (smoothstep in the radius); SPUR ridges from noise in the
  DIRECTION from the summit, so crests run downhill and valleys sit between
  them; ridged crags on the upper slopes, faded with the voxel; SATELLITE
  peaks along a parent's long axis, so two summits make one ridge. They are
  added to layer 4's ground BEFORE the drainage, so layer 5's valleys cut
  them. Most of a massif is under 45 degrees (8% of the mountain row is over
  50, by a 4 m gradient over 200 seeds); steeper ground is left as it falls,
  to make paths.
- **Land only, and the islandness unchanged.** The lift is scaled by how far
  the continent is over the sea, and a footprint must be land at its edge
  and `land_margin` inland out to nine tenths of its radius -- so no
  coastline moves, and no flank meets a coast steeply (at seven tenths a
  330 m massif's flank lost 70 m over a few metres: a sea cliff).
- **The final battle's candidates are the outermost ring's big ones**:
  `outer.count` (3) of `outer.min_m` (305 m, 1000 ft) or more in ring 5
  (t >= 0.8), at least 60 degrees apart in bearing. **They are the one
  exception to "land only"**: ring 5's islands leave a natural 305 m massif
  no room (the third-best spot's inscribed radius is ~390 m against the
  800-1200 m one wants), so the user chose to let these three grow their
  island -- they are written into layer 0's MASK, in mask units, so they may
  raise land out of the sea and layer 3 sees it. On a 60 m grid over the
  footprint the new land must hold ONE old island, raise no new islet and
  keep 240 m clear of any other island; of up to six that fit, the one
  raising the least new land is taken. Land 30.1% against 29.5% with the
  mountains off, landmasses 39.2 against 39.8 (the cell-level reading).
- **The true summit is a hash of the seed that reads nothing visible**
  (`FEATURE_TRUE_SUMMIT`), as before: index 62 / 72 / 66 and quadrant
  55 / 49 / 54 / 42 over 200 seeds. Revealed during play, as before.
- **The mountain row is `glacier`, placed by geometry**: every land cell
  whose mean lift clears `snowline_m` (50 m over the massif's base). It
  grows conifers, ground cover and forage over all of it, and mouflon spawn
  on it (creatures.json). Snow and mountain biome near the centre are
  therefore possible, and gentle.
- **Olympus is RESERVED**: no place in the generated world. A mountain
  becomes the final level's biome only when the final boss is triggered --
  an engine-side override of a placed biome at runtime, which is its own
  phase (gaps.md). The `sky_temple` site moves to the mountain row.
- **Not sealed**, as decided 2026-12-16: the outer ring's gate is its
  content, and a boat, a dig or a build past it is allowed.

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

### 6. Walls in the passes, tunnels through the summits -- DROPPED (2026-12-17)

There is no range, so there are no passes to wall and no summit roots to
tunnel. The ring wall stays disabled (`wall.enabled` false since phase 1)
and its code stays until something replaces it or it is deleted; the outer
ring is gated by its content alone. The ring-range version of this decision
is in tag `range-ring-last`.

### 7. Water is the sea: channels cut to sea level (revised 2026-12-16)

**SHELVED 2026-12-16, after both versions were built and played.** Water is
the sea and nothing else; rivers stay what they were before ADR-021, dry
valleys carved by layer 5. Neither attempt did anything meaningful or natural
enough to be worth its complexity, and the decision is to revisit rivers
later rather than tune either further. Both are archived:

- **`river-levels-last`**: rivers ABOVE sea level (phases 5a-5c, v38) --
  levels from the priority flood, a level-referenced carve, river water for
  physics, the eye, the navmesh and the sea's shading. Read as artificial
  from the ground and worse from above.
- **`channels-last`**: channels cut BELOW sea level (v39) -- straits from
  each enclosed lagoon (about 27 a seed) to its neighbouring sea over the
  lowest pass, creeks up the river mouths, and cross-island cuts in three
  measured variants (2.8 / 4.2 / 6.1 km a seed, landmasses 53.5 / 55.1 /
  55.5, the start's walkable share 16.8 / 16.7 / 16.0%). They looked natural
  as estuaries, but stayed short and coastal: our lowest passes are necks and
  isthmuses, so nothing cut across the country.
  `validate --channel-reach` (walking through the carved terrain) and the
  lagoon and creek readings are in that tag.

What still holds from this decision when rivers come back: one water level,
the sea's, so digging keeps working for free; waterwheels give way to
WINDMILLS on the wind field; draining pools stay a later prototype. The rest
of this section is the channel design as it was written, kept as the starting
point.

**Rivers ABOVE sea level were built and dropped** (phases 5a-5c, git tag
`river-levels-last`). Every segment carried a water level from the priority
flood's filled surface, the channel was carved relative to it, physics, the
eye, the ear and the navmesh read it, and the sea's shading drew it -- and in
play it read as artificial from the ground and worse from above: straight 78 m
runs with angular bends, a designed cross-section of constant width that read
as a canal, water a flat ribbon. Making procedural rivers BELIEVABLE (fine
meanders, pools and riffles, falls, spray, wet banks) is weeks of art-tech
with no sure result, and it would have kept a second kind of water beside the
half-space the whole engine is built round. What it taught is kept in that
tag's ADR text: the level as a soft minimum over nearby segments (taken from
the nearest alone it stepped up to 9.45 m on the inside of bends), counting a
segment once however many bins it spans, and that a step check must sample
lines PARALLEL to each segment or it never crosses an inner bend's handover.

**Decided instead: there is ONE water level, the sea's, everywhere.** Digging
keeps working for free -- any air under sea level is water, nothing is
simulated -- and a channel the player digs from one fills like any other.
Rivers are CHANNELS CUT BELOW SEA LEVEL, so they hold the sea, in the first
rings only. Inspired by Valheim (its rivers are a pass that lowers the ground
between low basins under its one waterline) and fitted to what we have that it
does not: a real drainage solution.

- **Where a channel goes is where water would go.**
  - **Straits along valleys.** Run layer 5's priority flood with every
    separate body of SEA labelled (the landmass components already find
    them); where two labels meet is the lowest PASS between those two seas.
    A pass under `max_saddle_m` becomes a channel: the flood's own downhill
    path from the pass to each sea. Valheim joins two lakes by a straight
    line it rejects if any sample is too high; ours follows the valleys,
    which is the physically real version, and on an archipelago reads as a
    river joining two bays (and gives the start islands water routes).
  - **Creeks from real drainage.** Each traced river's lower reach, from the
    sea upstream while the base ground stays under `creek_max_m` of sea
    level, is cut below it and fills. Upstream the valley goes on as a
    shallow DRY bed -- a gully, the karst's dry riverbeds -- as today's carve
    already makes it.
  - **Rings 1-3 only**: no channel where danger passes `max_danger` (data).
- **What makes it organic rather than a canal**:
  - the 78 m drainage path smoothed into nodes every 8-10 m, so no straight
    runs and no angular bends;
  - a MEANDER sideways to it, wavelength about 11 channel widths (the
    natural ratio), amplitude from the width, phase from the seed -- written
    with our own hash noise along the arc length, NOT Valheim's product of
    sines, which is libm upstream of the golden hash (invariant 9);
  - width and depth varying smoothly along it (noise, not Valheim's fresh
    random width per point);
  - DEEPER on the outside of each bend and shallow on the inside, where a
    sand or gravel bar rises -- from the path's own curvature;
  - banks bent by low-frequency noise so the waterline wanders, blending
    back into the natural ground with no designed section; the bed only ever
    LOWERS the ground, never raises it (Valheim's rule, and ours).
- **Water itself needs nothing**: the sea's half-space, shading, swash and
  edge, physics, swimming, the navmesh and digging all just work.
- **Waterwheels become WINDMILLS** (a separate piece of work, not this
  phase): power from the wind field at the mill's height and exposure -- the
  gust field, the mean, storms, cover -- so the automation ladder is still
  geography (exposed coasts and hilltops beat sheltered valleys), with weather
  to plan round. The spawn's "a waterwheel" criterion goes; "clay" becomes
  near a channel's bank. Tidal mills only if a tide ever exists.
- **Pools that DRAIN (later, prototype only)**: phase 0's ~52 basins a seed
  as STATIC water at their spill level, like the sea, and a drain rule asked
  only when an edit lands near one: a bounded search of the dug space within
  that pool's footprint for a connection under its level to lower ground
  outside it, and if found the pool's level drops to the breach (saved in the
  world state; it never refills, nothing flows). This is the kind of
  connectivity search the abandoned dynamic water rested on (ADR-006), so it
  stays one pool, on edits inside its footprint, and is prototyped after the
  channels.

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
| 4 | Balor of the Evil Eye (Fomorian) | His gaze is a perception cone; break sight with terrain and builds; kill with a sling | Reveals the TRUE MOUNTAIN: which of ring 5's boss candidates the seed chose (`true_summit`) | Ring 5's heights: the climb, its cold and its lightning |
| 5 | Zeus, Typhon, Boreas/Skadi, Taranis | Summoned strikes, lightning rods | -- | -- |

*(Reworded 2026-12-18. The ring 4 row read "reveals the true summit" and
"counters the tunnels" -- both from the ring range dropped on 2026-12-17,
whose summits stood on one ring and were reached through tunnels. There is
no range and no tunnel now: the true one is a massif among the three boss
candidates, reached overland or by boat. The ring 5 row's final fight on
OLYMPUS needs the final boss to transform that massif into the reserved
`olympus` biome at runtime, which the engine does not do yet (gaps.md).)*

Ring 3: either boss is proposed to open ring 4 (two routes, two toolsets);
not decided.

## What moves, layer by layer

Every row below moves the golden hashes; each phase bumps the generator
version, and **every saved world becomes outdated** (the menu greys it and
offers Regenerate). Engine tests built at the spawn (`--build-test`,
`--leak-test`, `--nav-report`, `--fell`) will move with the ground, as they
did at v27-v28: re-baseline them, do not chase them.

| Layer | Change | Where |
| --- | --- | --- |
| 0 Continents | Radial regime bias (continental centre, broken middle, mountainous rim); maybe per-seed draws on; `edge_drop` / the taper refit to R 12 km | `Layer0Params`, `layer0_noise` in `field.h`; `WorldParams` |
| 1 Danger | Outward (`danger_invert = false`), measured against the new land radius | `layer1_danger` |
| 1b Wall | The ring disabled in the data (`wall.enabled` false); the pass walls and tunnels were DROPPED with the range | `wall_apply`, `wall_face_carve`, talus, `claimed_distance`, `wall_near`, `solve_wall_crest` |
| NEW Mountains | Was the outer range; built instead as scattered massifs (decision 4 revised, v40): `mountains` block, `mountain_one`, three boss candidates in ring 5 and the true-one hash (`FEATURE_TRUE_SUMMIT`) | `field.h`, `world.cpp` |
| 2 Cells | More cells at R 12 km (`cell_area_target` constant) | `world.cpp` |
| 3 Quotas | Ten rows retuned per the table; glacier and olympus placed by geometry | `archetypes.json`, `assign/` |
| 4 Heights | Ring 4 relief up (amplitude, ridge blend); marble strata; range term composed after biome heights | per-biome rows; `field.h` |
| 5 Rivers | Channels cut to sea level: straits along the valleys between two seas, creeks up each river's low reach, smoothed and meandering, rings 1-3 only; upstream stays a dry bed | `build_rivers`, a labelled flood, `river_carve` |
| 5b Flats | More in the meadows (ring 1 is where people build first) | `flats` per biome |
| 6 Overhang | Karst overhangs in rings 2-3; crags in ring 4. Watch the fold condition | `overhang_strength` |
| 7 Caves | Meadows down, woods and karst up, crags on (the summit tunnels went with the range) | `caves` per biome |
| 8 Trees | NEW species: apple, cypress, olive (and age ranges on oak, height on spruce/fir); each new species is mesh work in `tree_mesh.cpp`, an impostor bake and a `hardness` | `trees.species`, `engine/trees/` |
| 9 Rocks | Ores re-homed per the table; NEW kinds: sunken megalith, barrow stone; arches are a stamp, not a rock | `rocks.kinds` |
| 10 Forage | Apples and wildflowers in the meadows; fen and karst forage | `forage.species` |
| 11 Sites | Re-homed: aqueducts to karst, shrine to meadows only; NEW kinds: barrow, megalith ring, karst ruin, arch (built, 6c/6e). The summit temples and pass walls went with the range; `sky_temple` stays, on the mountain row | `sites.kinds` |
| Spawn | Outward sweep from a central band; `far_from_wall` retired | `find_spawn`, `spawn` block |

**Engine consumers that follow the data, but must be checked:**

- **Materials and scans**: the karst row needs limestone/terracotta ground
  and rock scans, the fens peat, the crags marble; new entries in
  `assets/textures/scans.json` (fetched, not committed).
- **The forest map, the fog map and the map paint** rebake per seed
  automatically; their texel sizes change with R.
- **Weather is ONE dial for the whole world today.** "Storm-lit skies" over
  the crags and mist-choked fens need weather that varies by place: a
  regional term over the storm dial (cloud coverage, rain, lightning rate)
  keyed by biome or danger. This is engine work (`weather.{h,cpp}`,
  `clouds`), not data, and has no phase yet -- it belongs beside phase 6.
- **`sites.json`, `progression.lua`, `creatures.json`**: rows keyed by site
  kind names follow the renames; boss spawn rules move rings.
- **The Gift and tool tiers** in `items.json` follow the re-tiered ores.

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

**Measured 2026-12-16** (`validate --river-water`, 200 salted seeds on v34;
`build/adr021_river_water.txt`):

- **Rivers are dry, confirmed by the code**: `RiverSeg` has no level and
  `ww_sea_at` knows only sea level. And it is not an edge case: **98.6% of
  segments stand more than 1 m above sea level**, 60.7% more than 50 m;
  median 72.5 m. A seed has ~102 segments, 34 to 203 of them above sea.
- **The carve is RELATIVE, not level-referenced**: `river_carve` is
  `h - depth * profile`, so the bed follows the base terrain down by 3-17 m
  and is monotone only on the 78 m flood grid. Between grid points the bank
  can stand below a linear level (water spills) or the bed above it. Phase
  5 has to change the carve, not only add a level -- see the pool proposal
  under decision 7.
- **The rivers are steep**: one segment (~78-110 m) drops more than 2 m on
  57.8% of segments, more than 5 m on 48.4%, more than 10 m on 36.9%. Drawn
  as one sloping ribbon, a third of every river is a torrent.
- **Basins (the lake budget)**: 208 a seed over 0.5 m of fill (3.47 km2),
  **51.6 a seed of 3+ cells and 2+ m deep (2.32 km2)**, the largest 0.70 km2,
  the deepest fill 190 m. On raw seed 0 the six highest segments run ACROSS
  a filled basin at 417 m -- inside Olympus's overhang field at the centre,
  where a river is a dry trench through 3D rock (moot once phase 1 moves
  Olympus, but rivers are traced on the 2.5D base and will cross the range
  the same way).

### Phase 0b: creature difficulty by excess danger (independent)

Decision 0b, on today's world: the `danger` block in `creatures.json`, the
excess read at spawn in `Creatures` (beside `roll_stars`), a third `stars`
row, and its guard. No generator version moves. Retune after phase 1.

### Phase 1: danger outward, tiers retuned, the start near the centre

`danger_invert = false`; `danger_preferred` per decision 1's table;
`find_spawn` sweeping outward from the band; `far_from_wall` retired; the
ring wall switched OFF for this phase (`wall` inert, as `--no-wall`) so the
start is not measured against a ring that is going away. Olympus's centre
placement (`centre_radius`) set to 0. **The breach is removed for now**
(decided 2026-12-16): with no wall there is nothing for `bore_breach` to
open, so the satyr lord's death drops its Gift and trophy and bores nothing,
and `--boss-test`'s breach checks are taken out rather than left red. The
code stays (it is proven on v34) and comes back with phase 4's pass walls or
later as its own activity.

- **validate, 200 seeds**: radial ordering in the new direction; quotas;
  adjacency (ring 3's pair must touch each other and ring 2/4); spawn strict
  rate at or above the 95% bar; the spawn's radius distribution (median and
  tails); the new tier-1-essentials reading; trees, rocks, forage, sites and
  caves passing per biome; golden blessed.
- **Engine**: `startup.txt`'s spawn and `--cam`; `--walk`, `--survival-test`,
  `--craft-test`, `--progress-test`, `--boss-test` (the satyr shrine is
  anchored to the spawn and moves with it), `--dive-test` (tin needs a
  drowned aqueduct near enough).

**Built 2026-12-16 as v35.** `danger_invert` false with the outward field
normalised to `r_land`; the rows retuned (meadows 0.06 tier 1, forest 0.22
and taiga 0.28 tier 2, wetland 0.42 and rift 0.46 tier 3, badlands 0.62,
highland 0.66 and ashlands 0.70 tier 4, glacier 0.84 and olympus 0.94 tier
5; meadows 17% of land, olympus a 7% quota row); `wall.enabled` false;
`spawn.band` 0.25; layer 0's centre floor and dome 0; iron and coal out of
taiga, fulgurite and aether out of rift; the satyr shrine's `breach` false.
Measured over 200 seeds, every check passes: spawn 198/200 strict, mean
1.33 km from the centre; radial order 0.88 outward; quota within 5.2%;
34.4 landmasses a seed, the spawn's holding 22.6% of the land (0.1% at
worst: a bare islet start is allowed); every biome on foot from the start
on 77 of 200 seeds. Engine: `--boss-test` (asserting no breach), `--progress-
test`, `--survival-test`, `--craft-test`, `--dive-test` and `--walk` pass.

What the new layout surfaced, and how each was settled (data unless said):

- **A tall biome that meets the sea fails LOD agreement**: `layer4_height`
  ramps relief in over 0.12 units of the land mask, so layer 0's coarse-LOD
  coastline error is multiplied by the biome's height -- olympus (240 m
  base, 210 m relief) read 1.44 voxels at 64 m once it sat on the coast.
  It is 140 / 150 m for now (0.91). **Phase 3's seaward flank must be
  designed against this**: a range that falls into the sea is exactly this
  case, at more height.
- Adjacency: rift (the karst-to-be, ring 3) and olympus may touch meadows --
  decision 0's pocket, not a fault. Glacier still may not.
- Forest's caves fell to 1.79/km2 against the 1.80 floor (`caves.tries`
  48 -> 64); fulgurite leaked into highland past its trace bar
  (`rocks.blend_sharpen` 2 -> 3).
- `--dive-test`'s hold check allows the settle onto the floor that "on the
  bottom" (feet within 0.15 m) leaves: the nearest tin bed is now 3.3 km
  out and 12.5 m down.
- **The v27 shore march is removed (v36)**, code and flag: it marched
  each candidate out to its own coast, which suited a rim start. Without
  it the mean start is **951 m** from the centre (1.33 km with it), every
  check still passes and 198/200 starts are strict; `--boss-test`,
  `--progress-test`, `--survival-test`, `--craft-test`, `--dive-test` and
  `--walk` pass. **Seed 0 did not move** -- (2086, 6.0, 331), 2.11 km out --
  so the march was not what put it at the band's edge, as first written
  here: the first candidate along its bearing that meets every criterion
  is simply that far out.

- **Ring 1 too big, ring 2 too far (v37, from play)**: meadows 17% -> 12%
  of land, forest 12% -> 15% with `danger_preferred` 0.22 -> 0.18, taiga
  10% -> 12%, and `rocks.blend_sharpen` 3 -> 4 (the trees' own) when
  fulgurite leaked into highland again. Over the viewer's 32-seed scan the
  nearest ring-2 ground (forest or taiga) went from a median of 833 m from
  the start to 704 m (p75 1254 -> 949 m) and is on foot from it on 25 of 32
  seeds against 23; on seed 0, forest 3.6 km on foot -> 181 m. 200 seeds
  all pass, 198/200 strict, mean start 966 m from the centre. Ring 2's
  LOOK (old-growth, glades, ravines) is still phase 6.

### Phase 2: continent structure and R = 12 km

The radial regime bias and the larger disc, separately flagged.

- **validate**: islandness readings (landmasses, the spawn's share, reach
  on foot with wading), land fraction mean and floor, LOD agreement (must
  stay under 1.00 of a voxel), blend seams, throughput (ns/sample), total
  harness time against today's.
- **Engine**: `--map-test` (the paint's time and texel), the forest map's
  bake time and `BIOMES_FOREST_CHECK=1`, `--band-report`, `--flight 15
  --settle --holes` (0 holes), cracks 0, walking frame time at 1440p.

**Built 2026-12-16 as v38.** Two parts, each with its own switch.

- **The disc and the land are two radii.** `WorldParams::radius` is 12 km
  and `land_radius` 10 km. Layer 0's taper (`smoothstep(0.8 e, e, r)`, `e =
  L / R`), `r_land`, the start's band and the land fraction are shares of
  the LAND, so the land, the five rings and the start keep their absolute
  size and the added 2 km is open sea: decision 5's room for phase 3's range
  and its flank. At `R = L` all of it is the old arithmetic bit for bit.
  The river flood's grid became a CELL (`river_cell` 78.125 m) instead of
  256 cells: left as a count the cell grew to 94 m, a river needed 1.44x
  the catchment and rivers fell from 70 a seed to 30. The forest map spans
  the land's disc, not the disc (at 24 km its texel was 23 m and the
  shell's own check fell from 0.98 grown/expected to 0.92; over the land it
  is 0.98 again).
- **The regime has a radial bias** (decision 3; `layer0_regime_bias`):
  standard deviations of the regime over `t = (r / (r_land L))^2`, the
  danger rings' own coordinate -- +1.5 at the centre fading out by t 0.12,
  -1.0 from 0.12 to 0.40, held, and faded out again over ring 5 (0.8 to 1).
  The regime already moves both halves of "continental" (the mask's offset
  and the fine noise's weight), so the bias goes on the regime and not on
  either. Its own land offset (`regime_bias_land`, +0.0162) keeps the 29.4%
  mean. **Ring 5 is left alone on purpose**: held to the edge, the bias
  breaks the rim into islets of its tallest biomes, which is phase 1's
  coastline-times-height LOD failure again (1.07 voxels at 7.7 km out).
  The rim is phase 3's range anyway. Tuned by measurement, not by eye: a
  48-seed sweep with the land re-solved each time, centre / middle -> the
  start's landmass as % of land and landmasses a seed: 0 / 0 20%, 34.6;
  1.0 / -0.5 25%, 37.7; 1.5 / -0.75 29%, 38.6; 1.5 / -1.0 30%, 39.3;
  2.0 / -1.0 32%, 39.6; 1.5 / -1.25 33%, 39.4. The centre saturates near
  +1.85, where the fine noise's weight reaches 0. The viewer's Layer 0
  window has the five sliders; **the look has not been judged in it yet**.
- **A/Bs**: `validate --radius 10000` (`BIOMES_L0="radius=10000"`) and
  `--no-regime-bias` (`regime_bias=0`); `--land-radius`, `--regime-bias c
  o`, `--regime-bias-t inner outer`, `--regime-bias-rim t`,
  `--regime-bias-land k`. New reading: islandness BY RING (land share, and
  the size of the landmass a land cell is on, per fifth of the rings'
  area).

**Measured, 200 seeds** (v37 -> v38): every check passes. Landmasses 34.4
-> 39.8 a seed; the start's landmass 22.6% -> 30.7% of land; on foot from
the start 21.4% -> 28.1%; every biome on foot on 78 -> 92 seeds. By ring,
centre outward, the landmass a land cell is on: 23 / 20 / 15 / 12 / -- ->
28 / 20 / 14 / 11 / 8 % of all land, and land share 41% -> 45% in ring 1.
Land fraction 29.5% (26.4-33.0%); spawn 197/200 strict, mean 836 m from
the centre (966); LOD agreement 0.97 (0.91); blend seams 0.008 m base,
0.021 m 3D; throughput 469 ns/sample (459); harness 3m29s (3m19s); cells
2432 -> 3492 a seed (the cell area is held, and the added ring is sea).
**Rivers 70 -> 41 a seed** -- not the disc (R 12 km without the bias keeps
69) but the bias: smaller islands in the middle rings hold fewer
catchments that reach the threshold. Rivers are layer 5's dry valleys while
decision 7 is shelved, so it is noted rather than tuned.

**Engine** (seed 0, which now starts at (243, 18.5, 1240), 1.26 km out):
`--map-test` PASS, the paint 592 ms on 16 threads at 11.7 m a texel;
`BIOMES_FOREST_CHECK` 0.98; cracks 0; `--flight 15 --settle --holes` 0
holes, median 5.63 ms at 1440p; walking at 1440p from one place 6.66 / 6.67
ms against 6.63 / 6.63 with `radius=10000` (null); world build 3.30 s
against 3.20. `--band-report` found ground **13.3 m over its band** at LOD
7, 8.4 km out -- the bias's islets of tall biomes between a 2 km column's
512 m samples -- so `column_band` samples no further apart than 256 m
(LOD 7 takes 9 x 9; LOD 0-6 are unchanged): contained everywhere again.

**What the new world surfaced, and how each was settled**:

- **Layer 6's 3D simplex noise jumps at simplex boundaries** (the classic
  kernel, radius squared 0.6): validate's blend-seam check charged a 5.4
  cm jump, 34 m under the sea, to the blend because a seam crossing fell
  within a centimetre of one. The check now takes the median of the 3D
  step over three heights; the noise is in gaps.md, because fixing it
  reshapes every overhang and wants its own version and an engine look.
- **`real_ground` could bisect onto the lower of two crossings** on an
  overhang's lip (a stone 1.5 cm under a skin of rock 5 cm over it). It
  now refuses a surface that is not air 5 cm up and rock 5 cm down, which
  is what validate asserts of every pinned tree, rock and plant.
- **The drowned temple came up short on 2 seeds** (2-3 surviving
  candidates against a count of 3): `max_slope` 0.22 -> 0.30. Lowering
  its wetland threshold did not help -- slope and depth were binding.
- **`tablet_stone` read "nowhere"** in the rocks check with every tablet
  placed: the check's 64 m windows round land cells catch a one-a-world
  anchored site only by luck. Kinds bound to an anchored site are sampled
  round their own sites too.

### Phase 3: mountains (BUILT, v40; the ring range built and dropped)

**A ring range was built first** (v39, never merged, tag `range-ring-last`:
an inner ridge, passes, high valleys, four summits on the ring) and read as
a wall in play. Decision 4 was revised the same day; v40 is the scattered
massifs it describes.

- **validate** `mountains`: massifs a seed, every seed with its three boss
  candidates and each MEASURED over 305 m (apex over the lowest ground just
  outside the footprint, never under sea level), LOD agreement on the
  massifs themselves (17 probes each, every LOD) under a voxel; readings:
  prominence range, the mountain row's share of land and its share over 50
  degrees, massifs within 5 km of the start per seed, and the true summit's
  index and quadrant. `--no-mountains` is the A/B (`BIOMES_L0="mountains=0"`
  for the engine and the viewer).
- **Measured over 200 seeds** (v40): 14.2 massifs a seed (19.1 with
  satellites), 0 seeds short of candidates, the smallest candidate 330 m
  over its foot, prominence 64-611 m, LOD 0.73 of a voxel on the massifs
  (0.79 overall), the mountain row 5.0% of land and 9% of it over 50 degrees;
  within 5 km of the start 0:16 1:43 2:84 3:52 4+:5 seeds. Land 30.1%
  (29.5% with them off), landmasses 39.2 (39.8), spawn strict 198 of 200.
  Throughput 458 ns/sample against 465 with them off (16 seeds): `MountainParams` is passed by
  reference in C++ (`WG_IN`) and its massifs are read by index on the GPU
  (`WG_MOUNTAIN_A/B` from `WorldConstants`), never as a 256-float struct.
- **Engine**: CPU/GPU parity at three massifs 0.37 mm / 1.15 mm / 8.8 mm
  worst (a boss peak), against 0.03 mm at the spawn; flight over a boss
  island 0 holes; `startup.txt` lists every massif nearest first with a
  `--cam` from its foot, the boss candidates marked and the true one starred.

### Phase 4: walls in the passes, tunnels through the summits -- DROPPED

With decision 6. The ring wall's code is disabled, not deleted.

### Phase 5: sea-level channels (decision 7, revised) -- SHELVED, see decision 7

The labelled flood and its passes, creeks from the drainage, the smoothed and
meandering paths, the carve (only lowering), the ring limit; then the spawn's
criteria follow (the waterwheel one goes, clay near a channel). A version bump.

- **validate**, new `channels` check: every channel's bed is under sea level
  and joined to the sea all along (sampled through `terrain_height`); no
  channel where danger passes `max_danger`; counts, lengths and the share of
  them that are straits; LOD agreement and blend seams over the new carve
  (sampled on lines parallel to each channel, which is where a step hides);
  the spawn's strict rate.
- **Engine**: nothing new for water. `--swim` and `--dig-water` unchanged; a
  still of a strait and a creek from the ground and from the air, judged by
  eye BEFORE anything else -- the reason the last attempt was dropped.

### Phase 6: the rings' look

Old-growth woods, fens, ochre karst, crags; wind-carved arches as a new 3D
stamp in the density (the wall face carve's precedent and its no-fold rule).
**Old-growth is the trees' worst case**: measure `--gpu-profile` in the
densest stand at 4K before and after, and keep ring 2 broken by glades and
ravines.

Built as separate steps, cheapest and most gameplay-relevant first, so a
look-only step can be reverted on its own:

- **6a (v41), the content moves.** A biome's trees block takes a per-SPECIES
  `scale` on the height band (layer 8, and the forest map's canopy height;
  the mesh is built at the species' nominal height and scaled per instance,
  so it needs nothing), blended across a border by each biome's share of the
  species picked: forest's oaks x1.45, taiga's spruce and fir x1.3.
  Meadows: oak 3 -> 1 and birch 2 -> 3, flats 0.5 -> 0.65, caves 1 -> 0.3 a
  km2. Wetland: snags planted, mist x1.5.
  The drowned AQUEDUCTS and tin move from wetland to rift (the karst), the
  temples stay. **Rift is steep**, so the aqueduct's `max_slope` had to go
  0.22 -> 0.50 (at 0.22, 5.5 candidates a seed and 6 of 8 golden seeds short
  of 6; slope was 744 of 750 rejects): a trench cut through karst rather
  than laid in a fen. **Forest's overhang was NOT raised**: placed caves
  charge `overhang_strength x overhang_scale` against their rock cover (the
  guard against daylight leaking through a thin roof), so forest's
  guaranteed 2 caves a km2 fell to 1.93 -> 1.72 at 0.15 and 0.43 at 0.30 over
  30 seeds (floor 1.8), and deeper caves made it WORSE -- the binding stretch
  is just behind the mouth, shallow whatever the tunnel's final depth. Karst
  overhangs in the woods need the cave rule or the guarantee to give.
- **6b (v42), four species APPENDED** (every older id holds). **apple**
  (meadows, weight 2 beside the birch): the broadleaf form with a new
  `shape.spread`, which ends the trunk lower and lays the limbs flatter, so
  it forks low into a broad crown; hardness 1. **cypress** (rift): a new
  `columnar` form, a spindle of steeply upswept sprays carrying clumps of
  scale foliage; hardness 3. **olive** (rift): a new `gnarled` form, a short
  trunk whose axis wanders far (`shape.twist`) splitting into two or three
  kinked, leaning stems under a low, broad, grey-green crown; hardness 2.
  **grey_willow** (wetland, the dead grey willow): the existing `snag` form
  with its own numbers -- pale bleached bark, a thick trunk, nine broken
  limbs -- because a snag is already a dead tree and costs no mesh code,
  where a sparse weeping willow would need a strand-thinning path and would
  still read as living. Rift gets its first trees block (0.22, 0.45: 24
  trees a hectare over 200 seeds, from 3). Two things found on the way:
  the willow's narrow leaf masks are cut for long STRAND cards, and on a
  broadleaf's square clusters they cut nearly everything away (an olive
  with them drew bare); and **an aqueduct's trench is buried by rift's
  overhang term** -- at the trench floor the heightfield reads -11.7 m and
  layer 6 lifts the real surface 8.6 m back up (overhang 0.70), so from the
  air it is a pocked groove with pools in it, not a flooded channel (6d).
- **6c (v43), three sites and their stones**, appended so every older
  site and rock kind keeps its index. **barrow** (forest, 4-6 a world): a
  `mound` stamp, which is the bowl's paraboloid with a negative depth -- no
  new stamp code and no change to the GPU's stamp enum -- kerbed by
  `barrow_stone`. **megalith_ring** (wetland, 4-7): no stamp, a circle of
  `sunken_megalith`, half sunk and some leaning. **karst_ruin** (rift, 4-6): a
  levelled pad inside a colonnade of `ruin_column` (stumps, broken shafts,
  fallen drums). A site-bound rock kind may keep to a RING round its site's
  middle (`site_ring_m`), which is what makes a kerb, a circle and a
  colonnade from one rule. Two new rock MESH FAMILIES, `standing` and
  `column` (engine/rocks/rock_mesh.h; a kind's family was a boulder flag).
  The barrow and the circle read as they should. **The karst ruin does not**:
  rift's overhang term (0.70) heaps 7 m of rock lumps over its levelled pad
  (the heightfield 216.9 m, the real surface 224), exactly as it buries the
  aqueduct's trench, so the columns stand among karst lumps with no floor.
- **v44: the overhang fades out over a stamped site.** Layer 6's
  `overhang_strength` is multiplied by field.h's `site_overhang_keep` (0 in
  the footprint, easing back over the shoulder) on the CPU and the GPU, so a
  stamped floor is the real floor. Site pads' 3D relief 25.00 m -> 0.25 m; the
  aqueduct is a flooded channel; the karst ruin's floor is level with its
  colonnade on it, in a hollow (its level is the heightfield's mean, the
  rock round it still lumped). It fixes what every stamp had since layer 11.
- **6d (v46), karst terraces as a height profile.** A biome row's `terrace`
  (`step_m`, `riser`, `fine`) quantises that biome's OWN height into treads
  before the blend (field.h `layer4_terrace` in `layer4_profile`): rift's are
  16 m steps whose risers are 0.3 of a step. Three things had to be found:
  **the input must be the coarse octaves only** -- rift's ridged upper
  octaves (46 and 22 m, gain 0.56) flipped a height across a riser every few
  metres, and terraces of that read as jitter, so the treads are cut from all
  but the last three octaves and `fine` (0.1) of those laid back on top;
  **the riser must NOT widen with the voxel** -- widening it (the obvious
  "fade like an octave") changes the terrace's SHAPE between LODs, which is
  what LOD agreement measures: 0.98 of a voxel at 3 voxels, 1.46 (FAIL) at 4,
  and 0.79 -- v45's own worst -- at 1, because the coarse input is the same
  at every LOD finer than ~50 m; and **the shader has a register budget** --
  three fbm loops in `layer4_profile` failed X4505, so it is one loop that
  splits the octaves into two sums, bit-identical to `fbm_shaped` for every
  biome without terraces (proved: v45's data at v45's version matches all 8
  golden seeds). **Rift's overhang 0.70 -> 0.25**: at 0.70 it heaped up to
  21 m of 3D lumps, more than a tread, and the steps did not read; at 0.25
  (7.5 m) the risers keep undercut karst ledges and the treads read. Rift's
  `detail_fine` 1.2 -> 0.6, for the same reason. 200 seeds pass.
- **6e (v47), highland strata and badlands arches, both in the 3D density.**
  **Strata**: one field (`strata`: beds `period_m` 20 apart, `tilt` 0.12)
  that a biome's `strata_m` scales, blended like `overhang_strength` -- the
  ring face's bedding term on a biome, a cut in a band at the surface and
  never a bulge, refused over period / 8 (the ring's no-fold bound). Highland
  2.5 m, its overhang 0.35 -> 0.20 so the beds read; 1.4 m on 12 m beds was
  measured first and barely showed. **Arches**: a layer 11 site kind, `arch`
  (badlands, 6-10 a world, 8.1 on average), whose stamp is 3D only -- a rib
  of rock round a vertical circle over a one-segment polyline 26 m long,
  2.4 m thick and thicker at its feet, unioned (max) into the density, so it
  can neither fold nor leave a shell; it changes no height and is kept out of
  the overhang fade. **The GPU's register budget bit twice**: a second site
  bin walk and the arch's own noise each took cs_vertices over X4505, so one
  walk now returns both the overhang fade and the arch, and the arch has no
  noise of its own. CPU/GPU parity at an arch 0.19 mm; at the highland chunk
  21 mm, the same to the digit with the strata off (it is that ground's own
  overhang). 200 seeds pass, LOD agreement 0.79, throughput 461 ns/sample.
- **6f, ground scans: BUILT (2026-12-18)**, presentation only -- the golden
  hashes do not move and there is no version bump. Four CC0 ambientCG sets
  at 1K, the size every other set is: wetland ground is PEAT (Ground051,
  colour (0.19, 0.16, 0.12)), rift ground TERRACOTTA clay (Ground025, (0.55,
  0.38, 0.28)) under bedded LIMESTONE rock (Rock052, (0.72, 0.67, 0.56), a
  6 m tile), and highland rock fractured MARBLE (Rock026, (0.74, 0.73,
  0.70)). A scan is retinted to its material's colour and brings only
  structure, so a scan is picked by its structure: ambientCG's "marble" and
  "limestone" are polished floor tiles, and the crags wear a white cliff
  scan instead. Glacier keeps Rock058, which highland used to share. The
  first colours were too strong -- terracotta read as cartoon orange and
  peat as tan dirt -- and were pulled down on the stills. Not done: the map
  paint's `map_colour` for rift and wetland still shows the old palette.

### Phase 7: progression rewired -- DEFERRED (2026-12-18)

Deferred by the user: the early game's systems are refined first, on
prototype feedback, and broader changes follow from what that shows. What
the phase would be, reworded for the world as built:

Decision 8's bosses as data and scripts; `sites.json` rows; the oracle's
reveal pointed at the TRUE MOUNTAIN -- the one of ring 5's three boss
candidates `true_summit` names (a seed hash nothing visible reads); and
`--boss-test` and `--progress-test` extended to the new rings. It assumed a
summit on a ring reached through tunnels, which no longer exists: the
reveal marks a massif, and the way there is overland or by boat. The final
level cannot be built inside this phase as things stand: **Olympus is
reserved**, and turning the chosen massif into it when the final boss is
summoned is an engine-side override of a placed biome at runtime that does
not exist yet (gaps.md).

## Open questions

- **Which way rivers run.** They descend to the NEAREST sea by construction
  (the priority flood's outlets are the sea and the rim), so on an
  archipelago they run to each landmass's own coast -- outward from a
  continental centre, not toward it. Rivers from the range toward the centre
  need the centre LOWER than the land round it (a central lake or inland
  sea, or a lowland basin that the flood fills) -- decision 3's continental
  centre pulls the other way. Decide before phase 2.
- Ring 3: does either boss open ring 4, or are both required?
- Radius of the start band, and whether the start must be on a landmass
  with a river.
- ~~What opens a summit tunnel~~ and ~~whether a pass wall is ever
  breached~~: moot since 2026-12-17 -- no range, so no tunnels and no pass
  walls. What gates ring 5 instead (its heights alone, or a boss) is open.
- The pantheon framing ("giants before gods") and the story (ADR-015's
  amnesiac war god) -- parked.
- Whether the boss candidates take a ground material of their own (the
  twelve-slot limit; `glacier` is the mountain row today).
- How lightning treats building on the mountains.
- How a massif becomes Olympus at runtime: re-meshing its chunks under a
  runtime biome override, its materials, sites and creatures, and saving it.
- Boats: ring crossings on an archipelago may need them earlier than the
  catalogue (`docs/olympus/catalogue.md`) assumes.
