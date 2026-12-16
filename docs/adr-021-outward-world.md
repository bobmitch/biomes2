# ADR-021: The outward world -- a central start, rings of myth, an outer range with walled passes, and channels to the sea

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

| Home ring | Biome and mythic flavour | Look and shape | Contrast with the ring before |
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
| 5 | `glacier` | The range's snow | Placed by the RANGE, not by quota (decision 4): its share of the high ground |
| 5 | `olympus` | The range itself | Its `centre_radius` placement becomes the range term; fulgurite and aether (from rift) move here; `sky_temple` becomes FOUR summit temples, one per summit, anchored to the summits (a new anchor target) |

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
- **The range is not sealed, and that is decided** (2026-12-16). Its outer
  flank falls to the sea, so a boat can land outside it and climb; a player
  can dig a pass or build over it. None of that is closed off: the range's
  real gate is its CONTENT -- flora, fauna, cold and weather that a player
  without the right tier cannot survive -- and **fast-running past the gates
  is a niche the game deliberately allows**. So `range closed` (phase 3) is a
  reading of how hard the walk is, not a seal, and nothing is built to stop
  boats, digging or building.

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

### 7. Water is the sea: channels cut to sea level (revised 2026-12-16)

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
| 4 | Balor of the Evil Eye (Fomorian) | His gaze is a perception cone; break sight with terrain and builds; kill with a sling | Reveals the true summit | The tunnels |
| 5 | Zeus, Typhon, Boreas/Skadi, Taranis | Summoned strikes, lightning rods | -- | -- |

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
| 1b Wall | The ring deleted; walls become SEGMENTS across passes; tunnels through summits | `wall_apply`, `wall_face_carve`, talus, `claimed_distance`, `wall_near`, `solve_wall_crest` |
| NEW Range | Outer range: inner ridge, passes, high valleys, outer flank to sea, per-seed height factor; summit search; true-summit hash | new, beside layer 1b |
| 2 Cells | More cells at R 12 km (`cell_area_target` constant) | `world.cpp` |
| 3 Quotas | Ten rows retuned per the table; glacier and olympus placed by geometry | `archetypes.json`, `assign/` |
| 4 Heights | Ring 4 relief up (amplitude, ridge blend); marble strata; range term composed after biome heights | per-biome rows; `field.h` |
| 5 Rivers | Channels cut to sea level: straits along the valleys between two seas, creeks up each river's low reach, smoothed and meandering, rings 1-3 only; upstream stays a dry bed | `build_rivers`, a labelled flood, `river_carve` |
| 5b Flats | More in the meadows (ring 1 is where people build first) | `flats` per biome |
| 6 Overhang | Karst overhangs in rings 2-3; crags in ring 4. Watch the fold condition | `overhang_strength` |
| 7 Caves | Meadows down, woods and karst up, crags on; tunnels through summits reuse the capsule carve | `caves` per biome |
| 8 Trees | NEW species: apple, cypress, olive (and age ranges on oak, height on spruce/fir); each new species is mesh work in `tree_mesh.cpp`, an impostor bake and a `hardness` | `trees.species`, `engine/trees/` |
| 9 Rocks | Ores re-homed per the table; NEW kinds: sunken megalith, barrow stone; arches are a stamp, not a rock | `rocks.kinds` |
| 10 Forage | Apples and wildflowers in the meadows; fen and karst forage | `forage.species` |
| 11 Sites | Re-homed: aqueducts to karst, shrine to meadows only; NEW kinds: barrow, summit temple (x4, anchored to summits), pass wall, megalith ring; `sky_temple` retired | `sites.kinds` |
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

### Phase 5: sea-level channels (decision 7, revised)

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

**Built 2026-12-16 as v39** (v38 is deliberately skipped: the archived
river-level branch was v38 and a world saved there must not load here).
`archetypes.json` `channels`; `channel_section` in field.h, dual-compiled;
the builder at the end of `build_rivers`; `channel_apply` after the river
carve in `terrain_height_nowall` and `real_apply_channels` in the mesher; a
channel's water claims its ground through `claimed_distance` and the flat
sites test it too.

- **What the world offered decided the mix.** Phase 0's reading, extended:
  ~27 enclosed lagoons a seed (low basins already under sea level, so already
  water) against only 0.5 km of river within 8 m of sea level -- the rivers
  are steep and their low reaches short. So the channels are mostly STRAITS
  joining each lagoon to its neighbouring sea over the lowest pass (where two
  bodies' flood labels meet, along the flood's own downhill paths), with
  CREEKS up the river mouths.
- **The carve needs no soft minimum**, unlike the river levels: every
  segment's section is measured from SEA LEVEL, not from a level of its own,
  and the ground is min(ground, every section) -- a min of continuous
  functions is continuous. The bend's skew is zero on the centreline and at
  the waterline, and the bank's rise runs to infinity at the reach, so it
  ends on natural ground and never as a step.
- **Filed by reach, read from one cell** (Valheim's trick): a point asks only
  its own bin of the river grid, on the CPU and the GPU alike.
- **Measured** (200 seeds): 9.5 straits and 1.7 creeks a seed, 2.8 km; 0 of
  35,487 nodes with ground over their bed; the meander reaches danger 0.60 at
  its furthest against max_danger 0.5 + 0.1 (tight); spawn 198/200 strict and
  seed 0's start unmoved; flat sites 2.5 -> 2.1 a seed (the channels claim
  lowland); LOD agreement 0.91; throughput 464 ns/sample (454). CPU/GPU
  parity on two channel chunks 0.5 mm and 2 um. `--walk`, `--survival-test`,
  `--progress-test`, `--boss-test`, `--dive-test`, `--swim`, `--dig-water`
  pass; `--move-test` and `--nav-report` keep only their recorded failures.
- **Looked at**: from the air and along a strait 200 m from seed 0's start
  (build/ch_air.bmp, ch_along.bmp) it reads as a meandering estuary with
  bars and marshy banks, the sea's own shading, no seam. **Not yet judged in
  play**, which is what killed the last attempt.
- **Not done**: the spawn's "a waterwheel" and "clay" criteria still read the
  dry rivers (decision 7 moves them to windmills and channel banks);
  `validate --river-water` lists the channels nearest raw seed 0's start but
  its camera aim is off; channels past max_danger simply stop.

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
