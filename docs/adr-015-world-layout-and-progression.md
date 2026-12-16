# ADR-015: The Olympus world -- inverted danger, the wall, spawn, sites and boss progress

**Decisions 1 (danger inward), 2 (Olympus at the centre) and 3 (the wall as
one ring) are superseded by [ADR-021](adr-021-outward-world.md)**, proposed
2026-12-16; decisions 4 and 7 change geometry there.

Status: **proposed**, 2026-12-08. Nothing here is built. It turns the
Olympus design (rim start, Zeus at the centre, Valheim-style boss tiers)
into decisions the generator and the game can be built against. The item
and recipe catalogue that goes with it is `game/data/drafts/items.draft.json` and
`recipes.draft.json`, generated from `tools/progression/data.py` and checked by
`tools/progression/validate.py` (design notes: `docs/olympus/`); this ADR
says where the world puts the things those tables name.

Decided with Mitch on 2026-12-08: the wall is the hard gate; the seed
dictates one spawn point by fixed criteria; each boss has 3-4 candidate
sites a world, revealed in play; every player near a boss when it dies
gets its Gift; the design and data live in the repo.

## Context

Facts that shape the design (see `docs/worldgen-design.md`):

- **Layer 1** is `D = saturate(r^2 + w * fbm)`, `w = 0.6`, 2 km feature,
  `r` normalised. Layer 3 sorts land cells by `D` and fills per-biome
  quotas; the danger bands and `danger_preferred` live in
  `archetypes.json`.
- **Spawn** is `worldgen::find_spawn`: the nearest point to the origin in
  the calmest biome that passes calm, dry, grade, river and trunk tests.
- **Land** is an archipelago, about 30% of the disc, tapering to ocean from
  r 0.8 to 1.0. The spawn landmass holds about 22% of the land on v18
  settings (`tools/shared/reach.h` measures it).
- **Layer 5b, flat sites**, is the precedent for anything placed: records
  built once per seed on the CPU, binned on a grid, applied by
  `terrain_height` after the river carve.
- **Water** is a half-space at sea level (ADR-006).
- **Edits** are a sparse overlay; digging persists and is saved.
- **Discovery** (ADR-009): a recipe is known once every item in its cost
  has been held.
- **Tier 1** is meadows (0.14 of land) and forest (0.14): 28%.

## Decisions

### 0. Data and scripts first; C++ provides verbs

Everything in this ADR that might change is data or Lua. C++ provides the
mechanisms ("place a site kind", "test a spawn criterion", "give an item
to the players within r", "write a crater into the edit overlay") and never
names a biome, boss, item or number of its own. That is the rule the
generator already keeps (invariant 7: no biome named in engine code), and
the forage layer already shows the split: placement under the golden
hash, and the item, yield and regrow time outside it.

| Layer | What lives there | Format | Golden hash |
| --- | --- | --- | --- |
| World shape | Danger inversion, `r_land`, the Olympus centre, the wall's `pocket` and profile, spawn criteria and their relax order, site kinds' placement, rock kinds' placement | `worldgen/data/archetypes.json` (new `world`, `spawn`, `sites` blocks; ore kinds in `rocks`) | Yes: a change moves the world, so it needs a generator version bump, as today |
| World meaning | What a site kind is FOR (which boss an offering there summons, what a ruin holds, which tablet stands there); what an ore kind yields, its tool tier and capability | `game/data/sites.json` (new); a `harvest` block on ore kinds, read by the engine as forage's `item` and `yield` are | No |
| Items, recipes, stations, food, armour sets, boss stats | Everything in the catalogue | `game/data/items.json`, `recipes.json`, `creatures.json` | No |
| Rules and events | Summoning, the reveal, the breach, who gets a Gift, set bonuses and food effects beyond plain numbers | `game/scripts/progression.lua` (new), and one mind per boss in `game/scripts/creatures/` | No |
| Mechanisms | The field, layer 3's filter, the sites layer, the spawn search, the edit overlay, world state, the Lua API | C++ | Code |

**Why the world shape cannot be Lua.** The field function is ordinary C++
that also compiles as HLSL, and everything under the golden hash must give
the same bits on every machine and on the GPU (ADR-001). Lua runs on the
CPU only and promises none of that. So the generator stays C++, but every
number and every list it uses comes from `archetypes.json` (hot reload is
roadmap row A6).

**Closed vocabularies, open lists.** Where data has to describe behaviour,
the engine offers a small fixed set of named checks or effects and the
data composes them, as `particles.json` does with emit shapes and forces.
Spawn criteria, site `needs` and stamps, item `grants` and effect names
all work this way. A new kind of thing is a new row; only a new VERB is
new code.

**Gifts are capabilities, not item ids.** An item carries
`"grants": ["dive"]`; an ore kind's harvest block asks for
`"needs": "dive"`, never for `naiads_breath`. Moving a capability to a
different boss, or also giving it to a potion, is a data edit. To start:
`dive`, `carry_hot`, `grapple`, `ground_lightning`, `work_steel`.

**Existing shapes are kept.** Items already carry `food`
(`health`, `stamina`, `regen`, `duration_s`) and `tool` (`damage`,
`reach_m`, ...) blocks; the catalogue's drafts are converted to those
before merging (its food minutes become `duration_s`).

### 1. Danger runs inward

```
D(p) = saturate(1 - (r / r_land)^2 + w * fbm(p))
```

`1 - r^2` is area outside radius `r`, so the equal-area argument in the
worldgen design holds unchanged. `r_land` (start at 0.85) normalises to
where land actually ends, so the calm band is the outer land ring and not
the tapered sea. `w` and its feature size stay as they are: the wobble is
what puts a tier-3 pocket near some spawns, which is what makes seeds
worth comparing.

A `danger_invert` flag in `WorldParams` keeps the old world reachable for
comparison. Bumps `kGeneratorVersion`; the golden seeds are re-blessed.

### 2. Olympus is a fixed centre

`centre_floor` comes back inside r 0.12, plus a dome term, so every seed
has a central massif. A tenth row, `olympus`, takes danger band
[0.95, 1.0] and every cell whose centroid is inside r 0.12. The
worldgen design rejected the dome because every seed grew the same
mountain in the same place. For Olympus that is the point.

### 3. The wall sits where tier 1's land runs out

The wall's radius is **solved per seed**, not fixed: `r_wall` is the
radius where the land area outside it equals the tier-1 share plus a
pocket allowance:

```
land_outside(r_wall) = (sum of tier-1 area_fraction) * (1 + pocket) * total_land
```

With tier 1 at 28% and `pocket = 0.15`, that is about 32% of the land,
which is roughly 0.82 of `r_land` on a uniform disc; a bisection over
land cells, run after layer 0 and before layer 3, gets each seed's exact
value. A fixed 0.7 would leave 51% of the land outside, nearly twice
tier 1's quota.

Assignment rules that follow:

- **Tier-1 biomes may only take cells outside the wall.** A hard filter
  in layer 3's candidate list, not a cost.
- **Higher tiers may take cells outside the wall**: the danger pockets.
  The `pocket` allowance is the room they have. A validate reading
  reports the share of outside land that is not tier 1 (target 10-20%).
- **The wall is one closed ring**, applied to land and sea alike: a ridge
  term in layer 4 at `r_wall`, rising from the seabed where the ring
  crosses water, sheer-faced, capped well above what a player can climb
  or build to. A raft cannot sail round it.
- **The breach** (decision 7) is the only opening.

The ring's exact profile (width, height, a few gates carved into it as
ruins for the story) is tuning; leave it to the sweep.

### 4. Spawn: one point per seed, from criteria

`find_spawn` becomes a scored search, deterministic in the seed.

1. **Bearing.** `theta = hash(seed, "spawn") * 2 pi`. Candidates are
   sorted by angular distance from `theta`, so the seed decides which side
   of the world you start on.
2. **Candidates.** Points on the existing 16 m grid, outside the wall,
   in a tier-1 biome, passing today's tests (calm weight, dry ring,
   grade, river clearance, trunk clearance).
3. **Criteria** come from `archetypes.json`'s `spawn` block: a list of
   checks from a closed vocabulary (`near_shore_or_river`, `near_river`,
   `near_ore_kind`, `near_site_kind`, `same_landmass`), each with its
   distance, plus the order to relax them in. The starting list:

   ```json
   "spawn": {
     "reach_m": 400,
     "require": [
       {"check": "near_shore_or_river", "what": "flint"},
       {"check": "near_ore_kind", "kind": "copper_outcrop"},
       {"check": "near_river", "bank": true, "what": "clay"},
       {"check": "near_river", "min_depth_m": 1.0, "what": "waterwheel"},
       {"check": "near_site_kind", "kind": "satyr_shrine", "within_m": 1500}
     ],
     "relax": [
       {"set": "require[4].within_m", "to": 3000},
       {"set": "reach_m", "to": 800},
       {"drop": "require[3]"}
     ]
   }
   ```

   All checks are on foot on the same landmass.
4. **Pick** the first candidate in bearing order that meets all of them.
   If none does, apply the relax steps in order and record which were
   used. Past the last step, today's rule picks the point.
5. **Every player** in a world starts here. Death returns you to your bed,
   or here if you have none.

Validation: over 200 seeds, at least 95% meet every criterion strictly,
and no seed reaches the last fallback.

### 5. Ore and nodes ride the rocks layer

Copper outcrops, tin beds, sulphur vents, obsidian flows, iron and coal
seams, onyx and garnet faces, fulgurite and aether seams are **rock
kinds**, placed per biome by layer 9 the way boulders and outcrops are
now. Placement is under the hash in `archetypes.json`; the harvest block
(item, yield, tool kind, tool tier, needed capability) is outside it, as
forage's item and yield are. That reuses the rock streamer, colliders and
pick-up paths; nothing new in the field.

Two need placement rules the rock layer does not have, and they are
phase 4's, not phase 3's -- the table ships without them rather than
approximating them:

- **Tin beds** only below sea level, in wetland, near drowned-aqueduct
  sites.
- **Meteoric iron** only inside crater sites.

**Built at phase 4 as a RULE and not a carrier**: a `site` field on the
`RockKind` row, a kind name resolved to an index at load, beside
`max_slope` and `slope_lo/hi`. Sites carry no ore list, because that would
be a second placement mechanism for rocks -- a stored list the streamer
must merge with its grid, identities that are not `rock_id(kind, i, j)` --
where this is one more test on the one mechanism there is. Decision 5's own
wording is the argument: these are *placement rules the rock layer does not
have*, and a rule is a test.

### 6. A sites layer (layer 11)

Shrines, temples, ruins, craters and fissures change the ground and must
appear on every machine identically, so the generator places them; what
they MEAN (who is summoned there, what loot, which tablet) is
`game/data/sites.json`, keyed by kind name. Same
pattern as layer 5b: CPU at world init, records binned on a grid,
applied by `terrain_height` as stamps after flat sites.

A site kind is a row in `archetypes.json`'s new `sites` block:

| field | meaning |
| --- | --- |
| `biomes` | biome names it may sit in, with a minimum blended weight |
| `count` | `[min, max]` a world, or `per_km2` for scatter kinds |
| `spread` | minimum angular separation round the centre, for boss sites |
| `spacing_m` | minimum distance to another site |
| `needs` | terrain tests from a closed vocabulary: `max_slope`, `below_sea_m`, `above_sea_m`, `near_river_m`, `on_ridge` |
| `stamp` | a BLOCK: a `kind` from a closed set -- `pad`, `bowl`, `sunken_floor`, `trench`, `terraces` -- and its numbers. See below |
| `outside_wall` | true, false, or either |

Kinds for tiers 1 to 5:

| Kind | Tier | Count a world | Where | Stamp |
| --- | --- | --- | --- | --- |
| Satyr shrine | 1 | 4 | Meadow or forest, outside the wall; one within 1.5 km of spawn | Stone ring on a levelled pad |
| Ruin (small) | 1-4 | ~1 per 2 km^2 of land | Any biome | Pad, scattered rubble (cut stone, rough marble) |
| Drowned aqueduct | 2 | 6-10 | Wetland, floor below sea level | Sunken channel; tin beds along it |
| Drowned temple | 2 | 3-4 | Wetland, floor below sea level | Sunken pad |
| Meteor crater | 3 | 8-12 | Badlands, ashlands; plus the breach crater | Bowl; meteoric iron in the glass |
| Lava fissure | 3 | 10-15 | Badlands, ashlands | Trench; a crater furnace site |
| Cold forge | 3 | 3-4 | Ashlands | Pad and walls |
| War temple | 4 | 3-4 | Highland, on a pass or ridge | Terraced pad |
| Sky-temple | 5 | 1 | Olympus summit | Pad |

**The stamp is per KIND, not a flag, and two of the five are already
built.** Asked on 2026-12-08 whether a preset structure could dig itself
a flat area and whether that should be a flag: it should not, because a
boolean can only say "level or don't" and the kinds want genuinely
different ground changes -- a crater wants a bowl, a drowned aqueduct a
trench, a war temple terraces. That is decision 0's rule, that a new
kind of CHANGE is a new verb in C++ while a new SITE is a new row in
data.

It is a BLOCK rather than a bare enum because the interesting cases
carry numbers, the way `shape` does in `pieces.json`:

```json
"stamp": {"kind": "sunken_floor", "depth_m": 2.5, "radius_m": 9, "shoulder": 0.4}
```

**`pad` and `sunken_floor` are ONE verb with a different number.** Layer
5b's `flat_apply(h, x, z, cx, cz, radius, shoulder, level)` pulls the
ground to `level` with an eased shoulder, and nothing in it requires
`level` to be the pad's own mean -- `build_flats` passes that so cut and
fill balance, which is a caller's choice. Pass `mean - depth` and the
same function sinks the site. Only `bowl`, `trench` and `terraces` want
new geometry: a curved floor, a polyline rather than a disc, and steps.

**Open, and a look call for the sweep**: whether a sunken site levels to
`mean - depth` or to `min - depth`. The first keeps cut and fill
balanced and can leave a lip on sloping ground; the second guarantees
the floor is below everything around it, which is what something you are
meant to find and walk into probably wants.

**Settled at phase 4: `min`, SWEPT rather than argued, and it is DATA**
(`stamp.from`), so the other stays one edit away. The thing to measure is
the LIP the open question names, so validate counts it: over every sunken
kind, how many points on the rim just outside the footprint sit BELOW the
floor, and by how much. Over 60 seeds, **`min` leaves 13 of 23,104 rim
points below the floor, worst 2.10 m; `mean` leaves 634 of 22,848, worst
3.54 m** -- 49 times the lip. That is the difference between a pit you walk
down into and a terrace you step off, and on a drowned kind it is also the
difference between a stamp that is wet and one whose downhill half is dry
while the mean says otherwise. The cost of `min` is unbalanced cut and
fill, which nothing in this generator charges for. The craters keep
`mean`, because a bowl's own raised rim IS its lip.

**Four things phase 1's wall learnt that this layer inherits**, since it
is the same kind of thing -- a per-seed terrain modifier applied by
`terrain_height`:

- **After the river carve**, where layer 5b is applied. Inside
  `terrain_base` a terrain modifier dams the priority flood and the
  interior fills to its own height. Measured on the ring.
- **Every placement layer has to be told, separately, and one of them
  does not call the others.** The ring needed `wall_near` in trees,
  rocks, forage, cave mouths and flat sites -- and then `ForestMap` had
  grown a canopy along the whole top of it, because it RE-DERIVES layer
  8's terms rather than calling `tree_at_cell`; and then the cave
  layer's density guarantee was counting candidate cells on the ring
  that could never hold a cave. Seven call sites for one obstacle. Nine
  site kinds want ONE shared "this ground is claimed" predicate built
  once, not seven more calls apiece.
- **A sunken rim trips the flat-sites check on purpose.** `build_flats`
  tests its shoulder END TO END while validate measures the gradient
  ALONG it; that is how the ring's skirt slipped through and read 26.4
  rise/run. A `sunken_floor` is near-vertical at the rim by definition,
  so that check will fire and should be told about sites deliberately
  rather than quietly relaxed.
- **A height stamp does not suppress layer 6.** `terrain_density` adds
  the overhang term ON TOP of the stamped height, so a pad level to 2 cm
  in `terrain_height` can still be lumpy in 3D. Among the biomes that
  grow flat sites that is meadows 0.00, wetland 0.00 and forest 0.10,
  which at `overhang_scale` 30 m permits about 3 m of relief on a
  nominally flat forest pad. Unmeasured -- it is what the arithmetic
  allows, not a finding -- but a site whose whole point is somewhere to
  build should check it.

Validation: every kind meets its count on every seed of 200; boss-site
kinds meet `spread`; none overlaps a river channel or flat site; and a
`pad` or `sunken_floor` site is level to the same 2 cm layer 5b's pads
are asserted to.

### 7. Boss candidates and the reveal

Each boss has **3-4 candidate sites a world** (the shrine, temple and
forge kinds above), placed with `spread` 70-90 degrees so they lie round
the ring rather than in a cluster. **Every candidate is real**: an
offering placed at any of them summons the boss. They are found two ways:

- **By exploring.** Sites are visible landmarks.
- **By an oracle tablet**, the reveal mechanism (Valheim's Vegvisir by
  another name). Tablets stand in ruins of the PREVIOUS tier. Reading one
  marks the nearest candidate of the next boss on the map. Tier 1 has no previous tier,
  so its first tablet stands at the spawn point and marks the shrine that
  decision 4 guaranteed within 1.5 km. The opening loop never stalls.

**The breach**: the first Satyr Lord kill in a world triggers Zeus' strike.
It lands on the wall at the point nearest the killing shrine and writes a
crater-and-gap into the edit overlay. Later kills do not strike again.
The breach is the size test of the edit overlay (an 80-100 m crater at
0.5 m voxels); spike it before phase 4.

**Spiked 2026-12-08** (`engine.exe --crater-test [diameter] [depth]`,
`build/crater_test.txt`): one dig sphere whose cap is the bowl, at the
spawn, timed through every stage the window's own dig goes through. **As
the overlay stood, it did not fit.** A crater's sphere is ~95% sky, and a
dig wrote its whole inside, so a 90 m crater was 4,147 bricks -- 89% of
them nothing but air -- against a GPU pool of 1,024: 40,899 evictions, the
remesh never finishing, physics and the navmesh never seeing the new
ground. A dig now skips what it does not own over `WorldGpu::air_above`
(the sampled height, its margin, and the overhang reach of the biomes
actually there), which makes it this:

| crater | edit (CPU) | bricks | pool peak | drawn after | navmesh | save |
| --- | --- | --- | --- | --- | --- | --- |
| 30 m x 6 m | 16 ms | 71 | 71 | 4 frames | 1 tile, 0.7 s | 0.4 MB |
| 60 m x 10 m | 79 ms | 217 | 217 | 14 frames | 9 tiles, 2.0 s | 1.9 MB |
| 90 m x 15 m | 217 ms | 446 | 446 | 31 frames | 9 tiles, 2.0 s | 4.7 MB |
| 100 m x 20 m | 231 ms | 561 | 561 | 35 frames | 9 tiles, 1.9 s | 6.4 MB |

No evictions, physics' ground at the middle on the bowl's design to the
centimetre, the worst frame after it 28-36 ms. Before the skip the 90 m
row read 1,302 ms, 4,147 bricks, never drawn and 67 MB.

**And then the strike itself was built on it** (`breach_strike` in
`engine/main.cpp`, F11 in the window as a debug key): on ONE frame,

- **the bolt** -- `Renderer::summon_strike`, a strike at a world point on
  the frame clock, three times a natural stroke, needing no storm or
  clouds; the light, the bolt, the exposure hold and the mist's flash are
  the weather's own;
- **the blast** -- `TreeFelling::blast`: every tree inside the rim torn
  out WHOLE (no stump, since its ground is about to go) and thrown up and
  out at up to 18 m/s, hardest at the middle, tumbling away from it; every
  one out to 1.6 x the rim knocked over outward as a tree struck by
  another is. After that it is the ordinary felling: crowns come off where
  they land, the logs hurt what they hit, the player included, and lie
  there to be chopped. From above it reads as Tunguska: the bowl bare,
  ringed by trunks all pointing away from it;
- **the crater** -- worked out on a WORKER (`Renderer::dig_async`:
  `BrickStore::plan_sphere` reads, on a quarter of the cores) and written
  on the main thread the frame it is ready (`apply`, then the navmesh).

| crater | felled | plan (worker) | lands | write (main) | worst frame | wood thrown |
| --- | --- | --- | --- | --- | --- | --- |
| 60 m x 10 m | 50 + 90 | 68 ms | 0.22 s | 3.4 ms | 10.5 ms | to 93 m |
| 90 m x 15 m | 121 + 159 | 131 ms | 0.18 s | 9.3 ms | 24-33 ms | to 96 m |
| 100 m x 20 m | 148 + 184 | 169 ms | 0.18 s | 11.9 ms | 25-58 ms | to 113 m |

**Next: plan the breach before the kill.** The breach is not random --
the ring is solved per seed and the shrines are placed per seed, so a
world has three or four possible breaches -- and `plan_sphere` only reads,
so the plan can be made long before it is needed. Decision 8's API gets
`prepare_crater(site)` and `commit_crater()`: `progression.lua` calls
prepare when the Satyr Lord is SUMMONED, which runs the plan on its worker
(130-170 ms, ~15 MB at 90 m: 937k points at 16 bytes) and picks the trees
to blast; the kill then only commits -- `apply` (~10 ms) under the flash.
If the store has changed since, commit falls back to `dig_async`. The
brick store's `generation` is global, so "has anything changed since"
needs one more question to be precise: whether any brick in the plan's box
was written since (a per-brick stamp, or `bricks_in_box` against a list
taken at prepare). Optionally the NAVMESH, whose ~9 tiles take ~2 s on
workers after the crater: building them from the planned bricks during
the fight would need the tile builder to take a hypothetical edit set, and
holding creatures near the breach for two seconds is the cheaper answer.
Not worth planning ahead: the remesh (31 frames under the flash), the
sky-access flood (~50 ms on its own thread), and baking the breach into
worldgen behind a flag, since the field may not read world state (ADR-001,
invariant 5). Built with phase 5's API, not before.

Every crater lands inside the first fifth of the bolt's 1.2 s flash, which
covers the frame it lands in. Without the worker the same 90 m crater
cost 145 ms in one frame; with it on every core the frame beside it took
50-63 ms, and on half of them it still did one run in two -- hence a
quarter. The pool is 2,048 bricks now (32 MB), so a 100 m crater takes a
quarter of it. What is left, none of it blocking:

- **The first frame after a big strike can reach 58 ms**, one run in three
  at 100 m: 332 trees felled at once (15-17 ms of the blast itself, before
  the frame). Under the flash; spreading the blast over a few frames is
  the lever if it shows.
- **A crater is not yet a breach.** The gap through the ring is its own
  cut -- a trench or capsules through a ridge tens of metres tall -- and
  costs bricks in proportion to the rock it removes (a 40 x 40 x 30 m
  gap is ~100 more), so the measurement above stands for it; its shape is
  phase 1's wall profile and is not designed.
- **Rocks are untouched.** A boulder inside the rim drops to the new floor
  (`settle_rocks`); the blast does not throw them.
- **It looks like a dig.** A lightning crater wants scorched, glassy
  ground, which is presentation (a material written with the edit).
- **Thousands of bricks in one place still break the overlay** (gaps.md):
  the old sky-writing crater (`BIOMES_DIG_SKY=1 --crater-test 100 20
  --crater-sync`, 3,773 bricks) never finishes meshing and Present fails,
  with the pool far from full. A crater no longer gets near it; a player
  digging for long enough in one region could.

### 8. Progress is world state; Gifts are per player

The rules below are `game/scripts/progression.lua`, not C++. The engine
raises events (`on_offering_placed(site, item)`, `on_creature_killed(kind,
pos)`, `on_tablet_read(site)`) and offers verbs (`world_state.get/set`,
`players_within(pos, r)`, `give(player, item)`, `spawn_creature(kind,
pos)`, `edit.crater(pos, radius, depth)`, `map.mark(pos, label)`). Which
boss a site summons, what drops, how big the radius is and whether the
breach fires are all in the script and its data.

- **The world records** each boss defeated, the breach point and which
  tablets have been read. One small saved record beside the creature
  records (`build/world_state.bin`, under the field id). The field
  function never reads it: the breach reaches the ground through the edit
  overlay, as digging does.
- **Each player within the Gift radius (data; start at 40 m) when the boss dies**
  receives its Gift and trophy into their inventory. Holding is
  permanent (ADR-009), so it survives dropping or death.
- **A player who missed it** summons the boss again at any candidate. A
  boss can be summoned any number of times.
- **Gifts gate by holding.** A Gift in a recipe cost is `requires_held`:
  carried, not used up. Harvest gates ask for a capability (decision 0),
  which the harvesting player has if any item they hold grants it.

### 9. Where it lives

| What | Where |
| --- | --- |
| This ADR | `docs/adr-015-world-layout-and-progression.md` |
| Item and recipe tables | `game/data/items.json`, `recipes.json`, merged a tier at a time from `game/data/drafts/` |
| The catalogue checker | `tools/progression/validate.py`, run in CI beside `validate`; it reads the Python source, and moves to reading the JSON once the JSON is the source. Its REACHABILITY rule is also `RecipeTable::reachable` in C++ since phase 0, run from `load` on the shipping tables and on every reload |
| World shape: danger, wall, spawn criteria, site and ore placement | `worldgen/data/archetypes.json` |
| What sites and ores mean | `game/data/sites.json`; harvest blocks on ore kinds |
| Progression rules and boss behaviour | `game/scripts/progression.lua`, `game/scripts/creatures/*.lua` |
| World state | `world_state.txt` inside the world's folder (`build/saves/worlds/<name>/`, decision 10; built in phase 5) -- the engine keeps it, the script writes it |

### 10. A character and a world are saved apart (Valheim's convention)

Decided with Mitch, 2026-12-08. A save today is about eight files loose in
`build/`, written on F6 only. They split along Valheim's line: a CHARACTER
file that belongs to a person and goes with them into any world, and a
WORLD folder that belongs to a seed and holds everything that happened in
it. Any player can join any world with any character, which is the
convention players already know and the one networking will want: the host
owns the world, each client brings its character.

| Saved with the CHARACTER | Saved with the WORLD |
| --- | --- |
| Inventory, equipped slot, health, stamina, foods and their time left | Seed, generator version, field id (the world's identity; a world from another version is refused, as edits are now) |
| The held set (ADR-009: what recipes are known), and so every Gift held | The edit overlay (`edits.bin`), felled trees (`trees.bin`), structures, items on the ground, creatures, forage picks |
| The journal | The game clock (it is in `player.txt` today, and moves out: two characters in one world share one day) |
| Per-world records, keyed by field id: the bed (spawn point), map marks and explored area | World state (decision 8): bosses killed, the breach, tablets read |

Layout: `build/saves/characters/<name>.txt` and
`build/saves/worlds/<name>/`, with a `world.txt` naming its seed,
generator version and field id. A world is saved on quit and on an
autosave timer as well as on F6; a character is saved with the world it is
in. Snapshots (F8) stay a copy of a WORLD plus the camera, and gain an
optional copy of the character.

**What this costs, said plainly**: items cross worlds. A character who has
killed the Satyr Lord in one world carries Naiad's Breath into a fresh
world and can dive for tin before that world's wall is breached, exactly as
a Valheim player can carry iron into a new seed. The wall itself still
holds, because the breach is world state and the Gift is not a key to it.
If cross-world Gifts turn out to matter, the lever is an item flag
(`world_bound`: the item carries the field id it was earned in and grants
nothing elsewhere), which is a data change and a check in the capability
test, not a change to this split.

Design notes are `docs/olympus/design.md`, and `docs/olympus/catalogue.md`
is generated from the catalogue data. The Claude Docs they came from are
read-only copies now; the repo is the source.

## Phases, each with a test

0. **Reload what is data.** A key that reloads `game/data/*.json` and
   `game/scripts/*.lua` in a running game, and the catalogue checker run
   on load (refuse a table that fails, keep the old one). Archetype hot
   reload (roadmap A6) follows for the world shape, regenerating the
   world. This is what makes the data-first rule pay off day to day.

   **Built 2026-12-07** (F12; `engine/reload.h`, `reload_data` in
   `engine/main.cpp`, `--reload-test`; CLAUDE.md's "Reloading what is
   data" has the detail). Six keys -- items+recipes, pieces, creatures,
   particles, the UI's scripts and documents, the creature minds -- each
   reloaded only when its own files have MOVED, all six in **107 ms**
   from cold. What the phase turned out to be about is not the loading:

   - **Live state holds INDICES into four of the five tables** (a slot's
     item, a `Mob`'s kind, a `Placed`'s type, a particle's packed kind),
     and every one of those systems' SAVES already remaps by string id,
     because a save under an edited table is the same problem. So the
     reload reuses those paths -- the placed pieces literally go round
     through `Structures::save`/`load` -- rather than inventing a second
     remap.
   - **Every loader clears its table before it can fail**, so "keep the
     old one" meant loading into a temporary and copying INTO the global
     rather than replacing it: the address does not move, so every
     `&g_items` the engine handed out survives. The two GPU rebuilds
     (particles, pieces) put the old table back on failure.
   - **The catalogue checker is `RecipeTable::reachable`, in C++**, not
     `validate.py`: that script reads `data.py` (decision 9 says so), the
     engine never loads it, and `python3` is not on every machine. The
     check is the one thing the loader did not have -- a cycle, or a
     station nothing can build in time -- and it runs from `load`, so
     startup refuses an unreachable table too.
   - **It needed `ItemDef::world` and `--craft-test` is what found it.**
     Seeding the closure with "every item no recipe outputs" is right
     until an item is both gathered and crafted, which craft-test's own
     fixture does (a `planks` recipe that outputs wood): wood stopped
     being a primary and the bench that costs wood read as a cycle. One
     key, `"world": true`, says the world provides it. The harvest GATES
     -- whether the tool to get it can be reached -- are decision 0's
     capabilities and still do not exist.

   **Archetype hot reload did NOT fall out cheaply and is not done.**
   Fourteen engine files read `archetypes.json`, it feeds the field
   function itself, and reloading it is regenerating the world: `g_arch`
   re-uploaded, every chunk re-meshed, the forest (~380 ms) and fog maps
   re-baked, the scan library's texture arrays (built once in
   `Renderer::init`) rebuilt, flat sites, caves, trees, rocks and forage
   re-placed, the navmesh thrown away, the golden hash moved. It is A6
   and a phase of its own -- which also means a reloaded `pieces.json`
   cannot introduce a NEW scan pack: the arrays are built once, so the
   reload names the pack and the piece keeps its procedural grain.
1. **Inverted world** (decisions 1-3): `danger_invert`, `r_land`, the
   Olympus centre, the solved wall radius and the tier-1 filter, the
   ring. Validate: quotas, the tier-1-outside rule on every seed, the
   pocket reading, the ring closed on every seed. Re-bless.

   **Built 2026-12-08, generator_version 23.** ALL CHECKS PASSED over
   200 seeds, and the four acceptance criteria above read: quota max
   **5.3%** off (the old world's 5.7%), **0** start-tier cells inside
   the ring on 200 of 200 seeds, the pocket **13.0%** (9.4-16.5) against
   its 10-20% target, **0** gaps in the ring on 200 of 200. Beside them:
   r_wall **0.691** (0.663-0.721, which is 0.81 of r_land -- this ADR's
   own estimate), olympus 4.7% of land (min 3.8%), Spearman -0.98, land
   30.6%, slope 63.9%. docs/worldgen-design.md's layer 1 note and its
   new layer 1b have the arithmetic; what follows is what this ADR got
   WRONG, since that is what the next phase should not inherit.

   - **"A fixed 0.7 would leave 51% of the land outside" is of AREA, not
     of land.** Measured, r 0.7 leaves **29.8%** of land outside, and
     land is not uniform over the disc -- it ends at r 0.86, with 99.5%
     of it inside r 0.85. The conclusion survives (solve per seed; the
     spread is ~600 m of radius) but the number did not.
   - **The bisection is over a radial land HISTOGRAM, not over land
     cells.** A cell is ~360 m across, which is coarser than the spread
     the solve exists to capture. The world-build raster already
     computes every sample's radius and whether it is land, so the
     histogram costs one add a sample and the solve costs no field
     evaluation at all.
   - **"A ridge term in layer 4 at r_wall" cannot be closed.** Over deep
     water the seabed is 140 m down, so 120 m of ridge leaves it 20 m
     UNDER the sea, and where the ring crosses ground above the crest it
     does nothing. The ring is a lift of the EXCESS instead. And the
     first version of that -- the local ground plus a rise -- is not
     closed either, which the acceptance check caught: 2,759 places over
     200 seeds where the crest sat below the ground beside it, 108.5 m
     at worst. One height per seed is what closes it.
   - **The ring is applied after the river carve**, where layer 5b is
     applied. Inside `terrain_base` it dams the priority flood and the
     whole interior fills to crest height.
   - **Olympus cannot be a quota row.** Its disc is a fixed 4.5 km2
     while a seed's land runs 84-107 km2, so its share swings +-13%
     against a +-10% quota tolerance and fails on both tails. It is
     placed by geometry and its land leaves the quota denominator.
   - **THE TIER RETUNE WAS NOT OPTIONAL and this ADR does not mention
     it.** Layer 3 orders by danger and nothing else, so tiers that
     disagree with `danger_preferred` are not enforced at all: with
     wetland at 0.28 and highland at 0.38 sitting in the band outside
     the ring, they won the outer cells before the start tiers reached
     them and quota missed by 80%. docs/olympus/design.md asked for
     this; it belongs in phase 1, not after it.
   - **The `pocket` allowance does not do what decision 3 says.** "The
     room they have" has to be PROTECTED, not merely provided: a wider
     outside band hands the higher tiers more to take, so raising
     `pocket` moved the pocket reading (17.3% -> 26.2%) and barely moved
     the quota error. `WallTable::inside_pull`, a cost and never a bar,
     is what reserves it -- the pockets still happen where the wobble
     earns them, which is what decision 1 says they are for.

   Phase 2 inherits one placeholder: `find_spawn` runs its rings INWARD
   from the rim, which is the same rule with the radius reversed.
   Decision 4 deletes "nearest to anything" and replaces it with the
   bearing and the criteria.
2. **Spawn** (decision 4), first against today's rocks and rivers with
   copper and the shrine faked as "any outcrop" and "any flat site", then
   against the real kinds once 3 and 5 land. Validate: the 95% rule.

   **Built 2026-12-08.** `validate` ALL CHECKS PASSED with this
   decision's own bar met: **194 of 200 meet every criterion strictly
   (97.0%, bar 95%) and 0 reach the last fallback (bar 0)**; the six
   that relax use rung 1. The search costs 151 ms a seed. What the
   measurements changed:

   - **The bearing is a DIRECTION, not an angle.** `theta = hash * 2 pi`
     and "sorted by angular distance" would need libm, and while
     find_spawn is downstream of the golden hash so sin and atan2 are
     formally allowed, the REASON for invariant 9 reaches here: this is
     an ordered search, glibc and the MSVC CRT differ by an ULP, and one
     ULP swapping two candidates moves the spawn -- two machines in one
     world at different places, and a bed that is not where it was. So
     the bearing is drawn by rejection sampling, normalised with sqrt,
     and the sweep rotates it by its own tangent step.
   - **The relax ladder is three verbs, not path expressions.**
     `set_within`, `set_reach`, `drop`, so a rung is data. The example's
     `"set": "require[4].within_m"` would have needed a little language.
   - **`reach_m` 400 is a continental figure and this world is not one.**
     A rim start is river-poor and docs/worldgen-design.md predicted it
     ("small islands carry few rivers -- a river needs a catchment").
     Measured over 200 seeds: 3000 m gives 93.0% strict, **4000 gives
     97.0%**, 5000 gives 98.0%. This ADR calls the reach a first guess;
     it is 4000.
   - **THE SHRINE CRITERION INVERTS ITS OWN DEPENDENCY and is removed
     from `require`.** Decision 6 PLACES a satyr shrine within 1.5 km of
     spawn, so a spawn criterion that searches for one makes the two
     circular -- the spawn needs a shrine, the shrine is placed near the
     spawn. Faked as "any flat site" it was unmeetable besides: 1.7
     sites a seed over 314 km2, binding on about 3,400 of 4,096
     candidates. The other two fakes work and neither failed once:
     copper as any layer-9 outcrop, and flint as shore-or-river.
   - **`nearest_river` cannot answer "is there a river within 400 m".**
     It searches the 3 x 3 bins round the point -- about 234 m at a
     256-wide grid over 20 km -- and returns 3e38 beyond that, because
     it is built for the per-sample CARVE. The criterion failed
     identically at reach 400, 800, 1500 and 3000, four sweeps reading
     the same to the digit, which is what said the distance was not what
     was being tested.

   The report names the criterion that BOUND most often over every
   candidate: without it a seed that meets nothing prints a row of
   unevaluated distances and says nothing about why.

   Not done, and inherited by later phases: the two faked kinds point at
   their real ones when decisions 5 and 6 land, and the shrine comes
   back as decision 6's PLACEMENT guarantee rather than as a criterion
   here.
3. **Rock kinds for ores** (decision 5). **BUILT**, v24. Layer 9's two
   fixed classes became an open LIST of kinds in `archetypes.json`, which
   is layer 10's shape and not a new one: a kind is a row with a `cell`,
   a size range, a sink, slope limits and a `priority`, each on a
   candidate grid of its own and hashed from its own key base
   (`kind * 16`). A biome's `rocks` block is `cover` and a `kinds` map,
   and a name no kind has is REFUSED -- a typo would otherwise drop a
   density in silence, which is a kind that never grows anywhere. Nine
   ore kinds ship beside the plain boulder and outcrop: copper outcrops,
   sulphur vents, obsidian flows, garnet and onyx faces, iron and coal
   seams, fulgurite and aether seams. **Tin beds and meteoric iron are
   deliberately out**: they want this decision's own two exceptions, the
   drowned-aqueduct and crater SITES of decision 6, so they belong to
   phase 4 and the table does not pretend otherwise.

   **No placement rule may name a kind, which is invariant 7's rule one
   level down.** `form` says which mesh family draws a kind and worldgen
   ignores it, exactly as `TreeSpecies::form` does; `look` and `harvest`
   are the engine's own and never reach the hash, exactly as forage's
   `item` and `yield` are. `kind` is an INDEX everywhere it is compared.
   `find_spawn`'s `near_ore_kind` was the one place a name survived, and
   the loader resolves it to an index so the search never compares one.

   **A kind keeps clear of every kind of strictly HIGHER priority**, which
   is what "a boulder keeps clear of every outcrop" becomes once rocks are
   a list: boulder 0, outcrop 1, every ore 2, so the small loose thing
   gives way to the big fixed one and the rare thing wins. A number rather
   than the list's ORDER, because the order of rows in a file is
   presentation and a world-shaping rule may not move when someone groups
   the ores by tier; and not a per-kind `clear_of` list, which is N^2
   entries to maintain for what is one axis. Two kinds of equal priority
   never scan each other, so the recursion stays one level deep.

   **`rock_id` is 64 bits now** (kind 16, i and j 24 signed each) where it
   was 32 with ONE bit of kind. The reason is not the kind count: a kind's
   CELL is data, so a legal table with a small cell would have overflowed
   a tight i/j field and two rocks would have shared an identity in
   silence -- the loader refuses a cell under `kRockCellMin` for the same
   reason. Nothing persists a rock, so it costs nothing now and is the
   save migration not taken later; no GPU struct, shader or root signature
   moved, since the instance never carried an id.

   **Measured over 200 seeds.** Every kind grows in every biome configured
   for it and no unconfigured biome gets more than a trace; 0 unseated;
   ALL CHECKS PASSED. The harness is 50.8 s against v23's 49.6 s, +2.4%,
   and layer 9's own share is **6.9 s of 52.0 (13.3%) against v23's 4.3 s
   of 49.0 (8.8%)** -- 5.5x the candidate grids for 1.6x the cost, because
   an ore kind's grid is 120-240 m where a boulder's is 8 and a cell in a
   biome that does not grow that kind rejects before it touches the field.
   Both figures are from the pair with the copper criterion removed from
   BOTH arms: with it in and no rocks, `build_ores` returns nothing, every
   seed walks the whole relax ladder, and the layer measures SLOWER than
   it costs.

   **THE PREDICTED REGRESSION DID NOT HAPPEN.** Un-faking `near_ore_kind`
   was expected to shrink the candidate set and cost strict seeds: copper
   is tier 1, so meadows and forest only, where outcrops run 0.01/ha
   against highland's 0.57. Measured, the strict rate went **194 of 200
   (97.0%) UP to 195 of 200 (97.5%)**, copper still binds on 22 seeds, and
   the search got faster (91.5 ms a seed against 129.2, since copper's own
   grid is 120 m where the outcrop grid walked was 48). The spawn itself
   moved on **38 of 200 seeds**, not on most of them, and seed 0 is not
   one of the 38.

   **A reading that does not move when the code does is usually a check
   that is not being exercised**, so it was mutated: with copper's density
   set to 0 in both its biomes the rate is **0 of 200, all 200 past the
   last rung**, and copper binds on 151. The criterion is live. The real
   kind is simply about as findable as the fake was -- copper is seeded to
   make it so, and the spawn is in a tier-1 biome by construction, so the
   two sets largely coincide. On seed 0 the fake measured 939 m and the
   real kind measures 52.

   **The spawn comparison itself cost a mistake worth recording**: the
   first attempt captured v23's listing through a `head -4` and compared
   three rows, all unchanged, and concluded the spawn had not moved at
   all. Three rows is not 200.

   **The trace half of the rocks check is an ESTIMATE and is judged as
   one.** It failed at 8 seeds and passed at 200 with nothing between them
   but seeds: an ore node is a hundredth of a boulder's density, so on a
   short run a biome's leak is a handful of instances and the 5%
   comparison reads noise -- garnet in highland is 3.1% of badlands' at
   200 seeds and 6.9% at 8. A trace now fails only when it clears the bar
   by more than two of its own standard errors, which has NO POWER on a
   short run rather than a wrong answer, and the report says how many
   readings it withheld judgement on. Mutation-tested from the other side:
   at a 3% bar the shipping table FAILS, so the rule discriminates. The
   biggest real leak is fulgurite into taiga at 4.0% against the 5% bar,
   which is not much headroom and is worth knowing.

   `validate --rock-sites <seed>` lists the nearest node of every kind to
   a seed's spawn with a `--cam` for each, because an ore node is a thing
   a player walks to and has to be findable from outside the engine -- the
   trees and the caves have the same. Like them it takes the RAW seed,
   which `--spawns` salts, so the two mean different worlds. On the raw
   seed 0 the ladder is in the geography: copper 939 m, garnet 1.1 km, obsidian 1.6 km, sulphur 1.8
   km, iron 3.0 km, coal 3.4 km, onyx 3.5 km, fulgurite 3.9 km, aether
   5.7 km.

   Not done: nothing HARVESTS a node. There is no pick, no tool tier and
   no capability system, so each row's `harvest` block is parsed (so a
   typo is a load failure) and read by nobody. See docs/gaps.md.
4. **Sites layer** (decision 6). Validate: counts, spread, spacing.

   **Built 2026-12-08, generator_version 26.** `validate` ALL CHECKS PASSED
   over 200 seeds with this decision's own acceptance list met: every kind
   meets its count on every seed, boss kinds meet `spread` wherever no rung
   was used, **0** overlaps and **0** sites over a channel or a flat site, and
   a `pad` or `sunken_floor` level to **0.000 m** -- the same 2 cm layer 5b's
   pads are held to. 93 sites a seed. docs/worldgen-design.md's new layer 11
   has the mechanism; what follows is what this ADR got wrong or left open.

   - **THE SHRINE GUARANTEE HAD TO BE MADE FROM THE PLACEMENT END, and phase
     2's retrospective was right where phase 4's plan was not.** The plan
     argued for the opposite -- place shrines by their own scatter and make
     `near_site_kind` a spawn CRITERION -- on the grounds that the
     circularity dissolves once the shrine is placed independently, and that
     it avoids running find_spawn inside build_world. Both true, and the
     measurement killed it: **105 of 200 seeds strict against a 95% bar**,
     the shrine binding on 125 and dropped outright by 57. The archipelago is
     why, and it is the reading this ADR has carried since phase 1 without
     connecting it to site placement: on foot from spawn is **12.6%** of a
     seed's land, the spawn landmass holds 14.6%, and there are 32 landmasses
     a seed. Four shrines scattered over that are almost never on the
     player's own island, and `spread` -- which exists to push boss sites
     apart -- makes it worse. A shrine placed FROM the spawn is on its
     landmass by construction. `build_world` calls `find_spawn` and caches
     it; `near_site_kind` is live and un-faked, and the loader refuses it
     naming an anchored kind.
   - **A SITE IS NOT A FLAT SITE, and that is the tuning lesson.** The first
     table authored `max_slope` at layer 5b's 0.08-0.14 out of habit, and it
     was the binding test on every kind that came up short. A flat site hunts
     ground that is ALREADY level because rare natural level ground is its
     point; a site STAMPS the ground, so what it needs is somewhere that is
     not a cliff. Found with a reject histogram (`validate --site-reasons`,
     the caves' and trees' own instrument) rather than by sweeping numbers:
     the drowned aqueduct had 183 candidates left after land and biome and
     max_slope took 154 of them. **The histogram's PERCENTAGES hid it** --
     rounded to integers they summed to 99% and said nothing -- so it prints
     counts.
   - **DECISION 6'S RUIN PAD CONTRADICTS A STANDING DESIGN VALUE and the ruin
     ships without one.** "~1 per 2 km2 of land" over 96 km2 is 48 levelled
     discs a world, against the 1.7 flat sites layer 5b hands out: 28x the
     count and, even at a 6 m radius, 2.3x the level ground. Rare level
     ground is what makes a flat site worth finding, and terraforming a
     building site is the encouraged mechanic. A ruin is a record with no
     stamp -- `stamp` is optional, and `radius_m` moved onto the ROW, because
     a kind needs a footprint even when it changes no ground.
   - **`pad` and `sunken_floor` being one verb extends to `trench`**, which
     this decision did not notice: the new thing about a channel is the
     POLYLINE it is measured to, not the profile across it. Three of the five
     stamp kinds are `flat_apply` with a different level and a different
     distance.
   - **`on_ridge` is two shapes.** "On a pass or ridge" names two different
     places -- a summit is a local maximum, a pass is a saddle -- and
     gate-shaped content belongs on a route. Split into `on_high_ground` and
     `on_saddle`; the war temple takes the saddle.
   - **A relax ladder has to reach the test that BINDS.** Rungs that drop
     `spread` and then the spacing cannot help a kind whose limit is
     candidates: the war temple had 7.9 a seed against a count of 3-4 with
     `on_saddle` taking 48 of the 51 that got that far. Rung 3 drops the
     rarest NEED. And **`spread` is measured only on the seeds that used no
     rung**, or a count met by dropping spread is a count check passing while
     it defeats the spread check beside it.
   - **A LAVA FISSURE OR A CRATER WHOSE FLOOR DIPS BELOW SEA LEVEL FILLS WITH
     SEAWATER.** Water is a half-space (ADR-006) and nothing in the pipeline
     would be wrong. The two sea tests are measured on the FLOOR the stamp
     cuts, which is what both "drowned" and "does not flood" mean, and
     coastal ashlands certainly sits under a 7 m bowl.
   - **`outside_wall` ships as a `where` ENUM** (outside / inside / either) so
     that decision 3's open question -- whether the ring carries story gates
     -- is one more value and one more row later rather than a schema change.
   - **The counts, and what is reported rather than asserted.** Decision 6
     places by BIOME and never by landmass, so the report prints, per kind,
     how many a seed, how many are on the SPAWN'S OWN landmass, and the
     nearest on foot: satyr_shrine 4.0 (1.9 home, nearest 0.5 km on 198 of
     200 seeds), ruin 47.3 (14.1), drowned_aqueduct 8.1 (3.1), drowned_temple
     3.5 (1.5), meteor_crater 10.0 (2.5), lava_fissure 12.4 (3.3), cold_forge
     3.5 (1.1), war_temple 3.5 (0.9), sky_temple 1.0 (0.1, on foot on 11 of
     200). **Tiers 2 to 5 are mostly across water**, which is a progression
     question for phases 5 and 6 and is visible now rather than discovered
     then.
   - **A shrine within 1.5 km on 198 of 200 seeds**, on the spawn's own
     landmass on 198, worst 2040 m against a 3000 m bound. The two that miss
     start on a landmass too small to hold one -- 47 seeds in 200 start on
     fewer than sixteen cells -- and the pick widens past `max_m` and then
     off the landmass in recorded rungs rather than failing silently. What is
     ASSERTED is the bound; the 1.5 km is reported.
   - **THE 3D RELIEF DECISION 6 CALLS UNMEASURED IS 24.25 m, AND THE CONTROL
     IS THE MEASUREMENT.** `terrain_density` adds layer 6's overhang term on
     top of a stamped height, so a pad level to 0.000 m in `terrain_height`
     is not level where a player stands. A bare number says nothing, so the
     same march runs over layer 5b's own pads -- shipping for eight versions,
     level to 0.000 m -- and reads **4.50 m**. Layer 11's is larger because
     its kinds sit in ashlands, olympus and badlands, whose overhang terms
     dwarf the meadow and wetland flat sites grow in. Neither is suppressed
     (gaps.md).
   - **THE TWO ORE KINDS ARRIVE AS A RULE, NOT A CARRIER.** `site` on a
     `RockKind`, resolved to an index at load, beside `max_slope` and
     `slope_lo/hi` -- which keeps ONE placement mechanism for rocks, so
     `rock_id`, the streamer, the colliders and `rocks_in_cells` are
     untouched. Sites carry no ore list. Tin's `below_sea_m` is measured
     where the node SITS and not on the 2.5D height: 72 nodes over 200 seeds
     were above the waterline while `terrain_height` said otherwise, because
     layer 6 lifts the real surface.
   - **AND THE LAYER SHIPS VISIBLE.** Every stamp is a ground modification,
     so without stone a shrine is a lawn and a fissure is a ditch -- while
     decision 7 asks the player to find sites by exploring. The `site` field
     built for tin and meteoric iron costs nothing more to point at a shrine,
     so `shrine_stone`, `ruin_block` and `basalt_column` are three data rows
     and no engine code, reusing layer 9's mesh families, tints, streaming,
     colliders and draw. **It is rubble, not architecture**: a deliberate
     stone ring wants either worldgen placing ADR-009 pieces (which it may
     not -- structures are engine-side and saved) or a mesh family of its
     own, and both wait until a site means something. Two rules were needed
     and both would have failed silently: a site-bound kind is exempt from
     its OWN site's claim, or the claim predicate excludes the furniture from
     the site it furnishes; and it skips the rock patch noise, which exists
     to clump loose rock into fields and would have left three shrines in
     four bare.
   - **The hash pin, and the estimate it corrected.** Layer 11 is pinned by
     its BUFFER, for layer 5b's reason. The guess was that the samples would
     mostly miss it; they do not -- `--no-site-stamp` moves the sampled half
     on 8 of 8 seeds, because the trench kinds are 180 m long. The pin is
     still load-bearing and this is what says so: with the stamp off, the
     sampled half is IDENTICAL whether the records exist or not, and only the
     buffer tells the two worlds apart.
   - **Cost.** The harness is **80.2 s against v24's 51.3**, of which layer
     11's own placement and stamps are **14.5 s** (`--no-sites`); the rest is
     the five new rock kinds' candidate grids and the new checks. Per sample,
     `terrain_height` carries one more bin lookup: **456 ns/sample against
     447**. **0 of 200 spawns moved**, and that was mutated before it was
     believed -- at a 500 m claim margin 130 of 200 move, so the test is live
     and simply never binds at its shipping 2 m.
   - `validate --site-reasons` is the reject histogram and `--no-sites` /
     `--no-site-stamp` are the two A/Bs, deliberately separate: one places no
     records (what the buffer pin must notice), the other keeps every record
     and leaves the ground alone (what the sampled half must notice).

   **The breach crater is NOT a site and the two share no mechanism.**
   Decision 6's "plus the breach crater" is prose about what a world ends up
   holding. A meteor crater is a `bowl` stamp inside `terrain_height` -- base
   terrain, never stored -- while the breach is a runtime `dig_async` into the
   EDIT OVERLAY, saved and anchored to the field id, driven by a boss kill.
   Invariant 5 forbids the field reading world state, so the breach can never
   be a site. The one consequence worth writing down: **meteoric iron is in
   crater SITES only, so the breach crater holds none.**

   **AND THE SITES ARE ON THE GPU, so the drawn and collided ground carries
   them.** This was the one thing that stopped phase 4 being finished for a
   player: `terrain_height` stamped on the CPU while the mesher evaluated its
   own copy of the field, so every site was invisible in the game -- measured
   at **2.27 m at a shrine, 7.98 m at a crater and 6.37 m at an aqueduct**
   against the 0.000062 m the two sides normally agree to.

   The records ride in the RIVER buffers after layer 5b's flat sites, since
   the mesher's root signature is at 60 of 64 DWORDs. A site is not two
   float4s like a flat site: a header entry, a parameter entry and one entry
   per polyline segment, with only the header binned and a marker in the
   second float4 saying which an entry is. **The hard half was already done**
   -- `site_level`, `site_bowl`, `site_terraces` and `site_seg_distance` are
   in `field.h` and so already compile as HLSL, which is ADR-001's line
   paying off: only the RECORDS had to move. After, all five stamp kinds and
   two controls agree to **0.000015-0.000353 m**, and the cost is not
   measurable (walking 6.53 / 6.69 ms against 6.53 / 6.71 with the sites off;
   a flight over the crater field 5.29 / 4.84 against 5.34 / 4.90).

   **An A/B flag has to take BOTH sides.** `site_stamp=0` gates the CPU's
   `terrain_height`, and until the upload was gated with it the flag made the
   mesher stamp ground the CPU had left alone: 1.88 m of disagreement at the
   cold forge, which is exactly the fault the flag exists to measure.

   **And the residue that looks out of family is the terrain, not the
   stamp.** The ashlands chunk reads 0.0014 m where the control reads
   0.00005; with the stamps off on both sides the same chunk reads 0.0020,
   so it is float error at a 35 m base and an 85 m amplitude.

   Not done, and inherited: see docs/gaps.md.
5. **The Lua API for progression** (decision 8's events and verbs) and
   `sites.json`, before any boss, so phase 6 is scripting. With it, the
   save split (decision 10): world state has to survive a quit before a
   boss kill can be recorded in it. Test: a character saved in one world
   loads into a second with its inventory and held set, and the second
   world's clock, edits and world state are its own.

   **Built 2026-12-10.** `--progress-test` PASSES, 86 checks: 76 in the
   first process (seed 0) and 10 in a second it starts itself on seed 1
   (`--progress-carry`), so the acceptance test is run ACROSS SEEDS and not
   only across two folders of one world. CLAUDE.md's "Saves and
   progression" has the mechanism; what follows is what this ADR got wrong
   or left open.

   - **The save split, as decision 10 laid it out, held without a change.**
     `build/saves/characters/<name>.txt` and `build/saves/worlds/<name>/`
     with a `world.txt` naming seed, generator version and field id -- and
     the clock, which moved out of the character file exactly as the table
     said. F6/F9 and the snapshot path go through one pair of functions per
     side, so the two cannot drift; a snapshot is a world plus a character,
     as the decision says.
   - **The default world is one folder PER SEED.** Decision 10 names worlds
     but nothing picks one yet, and a seed is the only identity a run has.
     That choice is also what makes "one character, two worlds" the
     ordinary case: `--seed 1` and F9.
   - **A world folder naming another field id is refused WHOLE**, where every
     file already refused itself: the per-file refusals would have left a
     half-loaded world with a clock from nowhere.
   - **Decision 8's verbs needed three more to be scriptable**:
     `player_pos`, `sites.list/nearest/get/meaning` (a script cannot find
     "the nearest candidate of the next boss" without a site query), and
     `say` / `journal` / `clock` / `log`. And `map.mark` goes on the
     CHARACTER, keyed by the field id -- decision 10's fourth row -- which
     decision 8's signature (`map.mark(pos, label)`) does not say; it takes
     an optional player and marks every player present otherwise.
   - **"Placing an offering" needed a mechanism, and it is a VERB in the
     data.** Nothing in the engine could place an item at a site, so
     `sites.json`'s `interact` block is a closed vocabulary (`offer` with
     its `accepts`, or `read`) and E at a site you stand in raises the
     event. A site is tens of metres of ground with nothing to aim at, so
     standing within its reach is the aim.
   - **`prepare_crater` / `commit_crater` are built** (decision 7 said "with
     phase 5's API"), as a HELD `dig_async` plan that any write to the store
     discards and commit then digs afresh. Staleness is "anything wrote",
     coarser than the per-brick test decision 7 suggested; it costs only
     speed (gaps.md).
   - **Mutation-tested both ways**: the clock carried by the character turns
     4 checks red here and 1 in the second process; `load_world` not reading
     `world_state.txt` turns 5 red -- and "B's state" passed that mutant
     until the test changed the live state before loading B, because it
     already WAS B's. A check that can pass by standing still is not one.

   Not done, and inherited: no save on quit or on a timer (it needs a world
   picker at start, or it overwrites the last F6 with a fresh world), no bed,
   no map UI, one player -- see docs/gaps.md.
6. **Tier 0-1 gameplay**: items, recipes, the Satyr Lord, the tablet, the
   breach, world state, Gifts (decisions 7-8), written in Lua and data. Headless test: a scripted
   kill grants the Gift to players in radius and not outside it, and
   writes the breach once.

   **Decided with Mitch, 2026-12-10, before it was built:**
   - **The breach is a BORED PASSAGE**, not a full-height gap: a crater
     where the bolt lands at the ring's outer foot, a blasted tunnel about
     10 m across through the wall's root, walkable, and a smaller crater
     where it comes out inside. The wall is 300 m wide with a 314 m crest
     and the edit overlay holds about 2,000 bricks of 8 m: a cleft of the
     whole height is about 6,000 bricks of solid rock and would need the
     overlay reworked first, where the passage is about 1,100 and fits it
     today. Still decision 7's "on the wall at the point nearest the
     killing shrine", and still once a world.
   - **The Satyr Lord is the player's mesh, tinted and scaled about 1.6x
     on the `large` capsule**: "the big one" with no new art.
   - **The offering has a TEMPORARY recipe** from materials that exist
     today, marked so in recipes.json, because its real cost -- horn,
     satyr hoof, honey -- names three things nothing yet provides. It goes
     the day hunting arrives.
   - **The tier-1 oracle tablet is a LAYER 11 SITE** anchored to the spawn,
     as the shrine is, with a stone rock kind bound to it to make it
     visible: consistent with every other site, at the cost of a generator
     version. Read, it marks the nearest satyr shrine.

   **BUILT 2026-12-10** (v31). The loop, all of it script and data:
   - The TABLET: `oracle_tablet`, anchored 12-80 m from the spawn with its
     own `spacing_m` (12, not the table's 160, which let a nearby ruin
     block it on twelve seeds), and `tablet_stone`; one a seed on all 200.
     E reads it; `sites.json`'s `reveals` names the kind it marks.
   - The SUMMON: an offering at a shrine whose row names a `boss` spawns it
     there, records which shrine called it (`summoned.<id>`, `boss_at.<site>`)
     and refuses a second while it stands.
   - The DEATH: the shrine's `gift` and `trophy` to every player within its
     `gift_radius_m` (40), and -- `breach` true, first in a world -- the
     bored passage, `edit.breach`, at the radial through the shrine. 146
     digs, one landing a frame in play (2.5 s headless); the passage is open
     through every point of the wall the generator made solid.
   - The Satyr Lord: `creatures.json`, the player's mesh tinted, a new
     `scale` (1.4, the large capsule's 2.4 m) and `creatures/satyr_lord.lua`,
     the mimic's state machine with a boss's numbers. 600 health.
   - The offering's TEMPORARY recipe: wood x4, strawberry x6 at the bench.
   `--boss-test` is the guard (17 checks), the phase's own bar among them,
   and mutation-tested: at a 80 m Gift radius the "killed from 60 m, nothing
   given" check goes red. **Not done**: the Gift DOES nothing yet -- `dive`
   needs a breath limit to lift, and tin to dive for -- and the boss's
   PHYSICS body is still the player's capsule (only its blows and the
   navmesh see `large`); where the ring meets the ground near sea level the
   outer crater floods into a pool before the passage mouth. **ADR-016 is built** (2026-12-10): a tablet's
   reveal is `sites.reveal` plus `map.mark`, and a clue item reveals the
   same way through `on_item_received`, so the tier 1 tablet needs only its
   script.

7. **Mining, capabilities and breath** (decisions 0 and 5). **BUILT**
   2026-12-15. What the breach opens onto needed something to do with
   it: ore nodes were placed since v24 and nothing could take anything
   out of them, and the Gift the Satyr Lord hands over did nothing.
   - **A node is a BREAKABLE MESH, not a voxel seam** -- Valheim's copper.
     It has health (the kind's `harvest.health` at its mean size, scaled
     by its own area) and breaks into `chunks`; every health / chunks of
     damage throws a chunk's `yield` of ore out through the drop layer's
     thrown loot (ADR-018 decision 1), and the node is drawn and collided
     smaller (`RockField::set_mined`), its base kept as deep in the ground
     as it was. The last chunk takes it for good. Nothing upstream of the
     hash moved: the harvest block is the engine's half of the row, and
     the generator never reads it. A voxel seam was weighed and left for a
     deep-tier ore a player tunnels after: ore as a terrain material is a
     field-function change, CPU and GPU, and a generator bump.
   - **What is SAVED is what changed**: damage taken and the share left,
     by rock id, in the world's `mined.bin` (`engine/rocks/mining.h`) --
     the forage picks' shape, since a node is a pure function of the seed.
   - **The PICK is a tool use** (`"use": "pick"`), tier-checked against
     the node's `tool_tier` as an axe is against a species' hardness, and
     it fights and fells nothing. Anything else rings off a node and says
     what it wants; a pick under the tier names the one that would bite.
     The first is the **horn pick**, from the Satyr Lord's trophy: the
     first boss pays for the first pick, as Eikthyr's antler does.
   - **CAPABILITIES are what decision 0 said**: an item's `grants`, given
     by having HELD it (the held set, so it survives dropping and death),
     from a CLOSED list in items.json's `capabilities` -- a `grants` or a
     `needs` naming anything else is refused. `Survival::has_capability`
     derives them from the held set; nothing new is saved. Naiad's Breath
     grants `dive`.
   - **BREATH, AND TIN GATED BY DEPTH -- not by a flag.** The first cut
     gave tin `needs: dive` over channels 3-4 m deep, which a 25 s breath
     reached anyway, and diving took a body down at ~4 m/s: the Gift was a
     rule by decree. Now the head under water spends breath (20 s, 60 with
     `dive`) and a DIVER moves like one: once the head is under by choice,
     1 m/s down (Ctrl) or up (Space), holding its depth with neither
     (`PhysicsWorld::kDiveSpeed`; the surface swimmer is unchanged). The
     drowned aqueducts are cut 11 m deep (v34) and tin keeps to their floor
     -- so the floor is ~16 s of a 20 s breath there and back. Without the
     Gift a breath leaves ~4 s of work on the bottom; with it, half a minute
     on the bottom leaves 22 s to spare (`--dive-test`). Out of breath, the
     diver drowns at the rate an exhausted swimmer does.
   - **AND NEVER A LONG SWIM.** Stamina is spent only by swimming UNDER WAY,
     never by diving down or up or by holding still, and it does not come
     back in the water -- so how far anyone can go from land is unchanged,
     Gift or none. A drowned aqueduct can lie well out in a shallow lagoon,
     so tin carries a rule of its own (`shore_within_m` 12, v34): standable
     ground -- no more than 1 m of water -- within 12 m on one of sixteen
     bearings, or no tin. The nearest to seed 0's spawn is 5.5 m from it.
   - **Building it found a placement bug**: a trench's FIRST vertex was
     never tested against claimed ground, so a channel could begin inside
     a flat site's shoulder. At 3 m deep it hid under validate's 0.6
     rise-over-run bound; at 11 m it read 2.53. Fixed in the same bump.
   - **The copper loop closes**: copper ore teaches the FURNACE (a stone
     station with a fire at its mouth), copper is smelted there, and a
     copper pick (tier 2) and a copper AXE (tier 3, the conifers) are made
     from it.
   - `--survival-test` A1c (breath and capabilities, on its own table), B6
     (the copper node nearest the spawn mined through `land_swing`: an axe
     refused, a pick under its tier refused, a `needs` refused, the horn
     pick breaking it in health / damage swings with every chunk's ore on
     the ground, the node drawn smaller and then gone, the record through a
     save) and `--dive-test` (the tin bed nearest the spawn: its depth, its
     bank, the dive's pace, the breath it leaves with and without the Gift,
     and no stamina spent) are the guards.
   **Not done**: smelting is instant (no charcoal, no time, no fuel);
   ore is a tinted outcrop rather than a mineral; meteoric iron is
   unvisited by any test; and `RecipeTable::reachable` still cannot
   ask whether the TOOL to gather a material can be reached
   (docs/gaps.md).

## Open questions

- The ring's profile, and whether it carries story gates (sealed, opened
  one per boss) or only the breach.
- Whether a second breach is ever allowed (sapper charges in tier 4 are
  proposed as the way to blast your own).
- The spawn reach, the Gift radius and `pocket` are first guesses (all data).
- How a tablet marks the map before there is a map UI. **Answered by
  ADR-016**: build the map first.
- Whether Gifts should be world-bound (decision 10).
- When networking arrives, which side runs `progression.lua`. The events
  and verbs are written so a host can own them, but nothing here builds
  networking.
