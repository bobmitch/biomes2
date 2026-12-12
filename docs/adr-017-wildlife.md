# ADR-017: Wildlife -- quality stars, what a kill gives, and the first two animals

Status: **proposed**, 2026-12-12. **All five phases are built** (stars,
drops, the items, the nameplate -- `--combat-test` D; creatures seeing and
striking each other, both animals' scripts, their four-legged bodies, the
cooking station and the spawn rules -- `--wildlife-test`). Not yet played
in the window.

Decided with Mitch on 2026-12-12:

- The first biome gets two animals. **Amalthea**, a Greek sheep: drops wool
  (a workbench material for clothing, later) and raw mutton (eaten only
  cooked); skittish -- it avoids every other animal, running to a safe
  distance or out of sight. **The mouflon**, a dark, goat-like wild sheep
  with big curled horns: aggressive on sight.
- **What a mouflon attacks**: the player, mimics, and any creature native to
  ANOTHER biome. Not the sheep.
- **Quality stars, Valheim's**: 0, 1 or 2 stars, scaling health, damage and
  what a kill drops.
- **The bodies are procedural for now** -- a quadruped skeleton, a mesh built
  from numbers, fleece in the shader, swept spiral horns, a procedural gait --
  as the trees, rocks and the campfire are. No asset pipeline, no AI model
  service. They are a prototype's bodies and are meant to be replaced
  (memory: visual polish is deferred, gameplay is the point).
- **Cooking is a station**: Valheim's spit over a lit campfire, raw meat on
  with E, cooked on a timer, burnt if left. Raw mutton is not food.
- **Wool comes from a kill**, as in Valheim. No shearing.

## Context

- **A creature at zero health dropped nothing**, because nothing could make
  it: `drops.h` says so in as many words. ADR-009 decision 12b built the
  ground-item layer for felled wood and destroyed pieces; a kill is its third
  user and needs nothing from it but a call.
- **Every creature of a kind was the same creature.** `Mob` carried a kind
  and a health and nothing that varied within a kind, so the only way to make
  a tougher mimic was a second row.
- **Creatures perceive only the player** (ADR-007 decision 3). A sheep that
  avoids other animals and a mouflon that attacks mimics both need creatures
  to see each other, and a blow that can land on something other than the
  player. That is phase 2's, and the biggest engine change here.
- **The only body is the player's humanoid pack**, tinted and scaled. A
  four-legged animal is a new skinned model and a new animator (phase 3).

## Decision 1: stars are a property of the CREATURE, rolled at spawn

`Mob::stars` (0..2), saved (mobs.bin version 4). creatures.json's top-level
`stars` list holds one row per star above none:

```json
"stars": [
  {"chance": 0.10, "health": 2.0, "damage": 1.5, "drops": 2.0, "scale": 1.10},
  {"chance": 0.10, "health": 3.0, "damage": 2.0, "drops": 3.0, "scale": 1.20}
]
```

- **`chance` is CONDITIONAL**, Valheim's level-up roll: a spawn gets its first
  star with the first row's chance and, having it, its second with the
  second's. 0.10 and 0.10 give 90% / 9% / 1%.
- **The multipliers are ABSOLUTE, not compounded**: a two-star creature has
  3x health, not 2x times 3x.
- **A kind may cap it** (`max_stars`; the Satyr Lord is 0 -- a boss is
  tuned as one row). Default: as many as the list has.
- **Rolled from the spawn's own hash**, so a seed and a zone's history give
  the same herd. `spawn_at` (a script, a test) takes the stars it is given.
- **Max health is DERIVED** (`mob_max_health`): the kind's health times the
  level's. Nothing stores it, so retuning a row moves every live creature with
  it, and the reload clamps health to the new maximum.
- **Damage** multiplies the kind's attack, in `Combat` where a blow lands.
- **Scale** multiplies the DRAWN body only. The physics capsule and the navmesh
  agent stay the size class's: 10-20% is inside what the capsule already
  approximates, and a second agent per star would split the navmesh.
- **Star chances do not yet depend on where** (they could rise inward with the
  danger field). Flat is Valheim's and is the honest first number.

## Decision 2: a kind's `drops` is a list, resolved against items.json at load

```json
"drops": [
  {"item": "wool",       "count": [1, 2], "chance": 1.0},
  {"item": "raw_mutton", "count": [1, 2], "chance": 1.0}
]
```

- Each entry rolls its chance, then a count in [min, max], times the star
  level's `drops` multiplier, rounded.
- **An item id items.json does not have is REFUSED** at startup and on F12, by
  name. A typo would otherwise be a kind that silently drops nothing.
- **The rolls are a hash of the creature** (its id, kind and birth), so a
  test can predict them and nothing threads an RNG.
- **They land on the GROUND** through `Drops::add`, a little apart per entry
  so two items do not sit in one place where the aim cannot tell them apart.
  Merging is per item, as for wood. With no drop layer (`--no-drops`) they go
  straight into the bag, as a sapling's branches do.
- **Every death goes through one function**, `creature_died`, whatever killed
  it, so phase 2's creature-on-creature kills drop the same loot.
- **A drop's colour on the ground** is the item's own `drop_colour`
  (items.json). The bundle mesh stays one shape; a wool bundle reads as pale
  and mutton as red, which is enough until items have shapes of their own.

## Decision 3: the nameplate

The HUD shows a creature's name, its stars and a health bar over its head:
within 12 m and in view, or within 40 m for 8 s after it was struck. The
engine answers `engine.creatures()` -- each visible creature's name, stars,
health, maximum, distance, seconds since it was hurt and its head's position
on screen as a fraction of the view -- and `hud.lua` decides which to show.
The star is an icon (`icon:ui.star`): Lato has no star glyph, as it has no
arrows.

## Decision 4: creatures perceive and strike each other (phase 2, built)

- **A kind's native biome** (`home`): the row's, else the biome of its first
  spawn rule; none for a summoned boss. "From another biome" compares two
  KNOWN homes, so a creature with no home is never foreign.
- **`fears`** and **`hunts`** on a kind: kind ids plus three words, `player`,
  `foreign` and `any` (every other kind), resolved at load -- an unknown name
  is refused. Amalthea fears `player` and `any`; the mouflon hunts `player`,
  `mimic` and `foreign`. `CreatureTable::fears(a, b)` / `hunts(a, b)`.
- **Seeing creatures is coarser than seeing the player, on purpose**: only
  those it fears or hunts, within the kind's view range and cone (anything
  within 5 m whatever way it faces), with no light or posture in it, nearest
  first, ONE ray each for the nearest three. No hearing between creatures.
  Eyes are by size class (0.7 m small, 1.6 human, 2.2 large) -- a sheep had
  been looking out from a man's height, for the player too.
- **Hooks** `on_see_creature(c, ev)` (ev.id, ev.kind, ev.x/y/z, ev.dist,
  ev.fear, ev.hunt), `on_alarm(c, ev)` (ev.x/y/z the threat, ev.from), and
  `on_hurt`'s ev.attacker (a creature's id, 0 the player). **Verbs**
  `c:attack_creature(id)`, `c:creature(id)`, `c:flee_from(x, z, dist)` (a
  point on the mesh about `dist` away that ends FURTHER from the threat,
  straight away first and then fanning out to 86 degrees either side),
  `c:kin(radius)` (its herd's middle), `c:alarm(radius, x, y, z)`, and
  `c:random_point(r, x, z)` about a given centre.
- **An alarm cannot echo**: inside one, a sheep's own `c:alarm` returns 0.
- **A creature's blow** is the player's blow's arithmetic aimed at a creature
  (`Combat::begin(m, target)`): reach chest to chest PLUS the target's body
  radius, the same arc, a piece in the way taking it first. Landed blows are
  COLLECTED and applied after `Combat::update` has walked the live list,
  since a kill removes the victim from it (`apply_creature_blows`); the
  victim hears `on_hurt` with the attacker's id, and a death goes through
  `creature_died` -- loot and all -- and `on_creature_killed` with killer 0.
- **The mimic fights back** when a creature strikes it (state FIGHT); its
  behaviour toward the player is unchanged.
- **Measured** (`--wildlife-test`, seed 0 at the spawn): a sheep 12 m from a
  jogging player is 41 m off ten seconds later; a herd of three 26 m off,
  facing away from a still player, grazes on, and when one is struck all
  three are running within a second and are 56 m off eight seconds later --
  with the alarm deleted, ONE of three runs and the check goes red; a
  mouflon 15 m off butts the player after 3.9 s for exactly its 10; a
  mouflon and a mimic fight until one dies (30 s; the mouflon at 36 of 60);
  a sheep 10 m in front of a mouflon is 27 m off ten seconds later,
  unharmed, the mouflon still grazing; a mouflon's blow on a wounded sheep
  kills it and leaves its loot.

## Decision 5: the quadruped body (phase 3, built)

`engine/character/quadruped.{h,cpp}`, `quad_body.h`, the procedural branch
of `character.hlsl`. A kind with `"model": "quadruped"` and a `body` block
(lengths and radii in metres, `fleece` 0..1, `horns`, `saddle`, and colours)
is BUILT at startup and on F12 -- a new animal is a row, not a model.

- **The skeleton is 25 joints** (root, hips, spine, chest, neck, head, two
  ears, tail, four legs of four) and **every bind rotation is the identity**,
  so a joint's local rotation turns it about the model's own axes and an
  inverse bind is a translation.
- **The mesh is lofted tubes** (barrel, neck, head, eyes, ears, tail, legs,
  hooves, and a ram's horn as a spiral of about three quarters of a turn),
  each ring skinned to two joints, smooth normals from the faces. Fleece
  inflates and lumps the barrel, neck and upper legs. 2,800-4,300 triangles.
- **No textures: a PACKED MATERIAL.** Bit 31 set, a class in bits 24..30
  (coat, skin, horn, hoof, eye), the vertex's sRGB in the low 24; `uv.x` is
  the class's number (fleece amount, horn ridges), `uv.y` the saddle's field.
  The shader shades from noise in the model's BIND space (passed through, so
  wool stays on a walking sheep), with Mikkelsen's surface-gradient bump.
  So **the animals draw without the CC0 character kit** -- the renderer's
  pipelines now come up whether or not the player's pack loads, and the
  renderer draws any number of models (`CharacterRenderer::add_model`).
- **Three things the first stills taught.** A float product hash drew the
  wool as a checkerboard, so the hash is integer. Value noise's derivative
  jumps at every cell wall, so a bump from its fine octaves drew squares --
  only the smooth coarse clumps are bumped, the fine detail is colour. And a
  colour patch painted per vertex zigzags across the triangles, so the
  mouflon's saddle is a smooth FIELD per vertex, thresholded per pixel, its
  colour in the body's tint record. Every derivative is taken at the top of
  the pixel shader in uniform flow (ADR-008's NaN lesson).
- **The animator is arithmetic, not clips**: a phase advanced by DISTANCE
  over the stride; walk (a lateral sequence, duty 0.66), trot (diagonal
  pairs, 0.48) and gallop (0.38), chosen by the Froude number with
  hysteresis and cross-faded; the knee folds in the swing. **The sweep is
  sized on the leg's real PIVOT** (upper joint to hoof), with the exact
  arcsine: sized on the withers' height, planted hooves slid back at 0.84 of
  the body's speed -- skating -- and the test now holds them within 10%
  (0.97 at the walk and trot).
- **The head follows the script's hint** (`c:set_anim("graze" | "alert" |
  "idle")`, `Mob::anim`, not saved): grazing drops the neck to the grass for
  seven seconds in ten, chewing; alert lifts it. **The butt is SEEN**: a
  creature's windup triggers the head going down and back, then a lunge --
  the telegraph that tells a player which way to step.
- **A dead quadruped stays a moment**: it rolls onto its side (0.9 s), lies
  there, sinks and is gone at 12 s (`g_corpses`, nothing else knows of it).
- **Measured** (`--wildlife-test` W4, W7, W8): both bodies built, every
  vertex skinned to its own joints; walk / trot / gallop at 1.0 / 2.6 / 7.0
  m/s; planted hooves within 3% of the ground speed; the neck 0.80 rad down
  grazing and -0.22 alert; the butt played when a mouflon struck the player;
  a sheep killed by a mouflon leaving its body on its side.
  `--shot ... --creature <kind> <ahead> [stars] [side] [share] [speed] [pose]
  [turn]` poses one for a still (pose 0 idle, 1 graze, 2 alert, 3 butt, 4
  dead; it is animated for 3 s first).

## Decision 6: the cooking station (phase 4, built)

A piece, `cooking_station` (2 wood, no bench, the build menu's lights tab
beside the campfire), whose `cook` block in pieces.json says what it does:
`slots` (4), `fire_m` (1.3) and its `foods` -- `raw`, `cooked`, `burnt`,
`cook_s` and `burn_s` (25 and 25, Valheim's). Every item named is checked
against items.json at startup and on F12, and a typo refuses the table.

- **A new piece kind, `spit`**: its box is what the build layer derives
  everything from, and what is DRAWN is two forked posts and a bar in the
  rafters' round timber, and four lumps of meat (`build_spit`, `mat` 8 +
  slot).
- **It stands OVER a fire.** A spit is surface-placed like the candle, and
  pointed at the campfire that stood it on the stones; a cooking piece now
  snaps to the fire it is pointed at, or the nearest within `fire_m`
  (placement.cpp). Measured: 0.000 m off the fire's centre.
- **It cooks only over a LIT fire** (a fuelled piece within `fire_m`, not out),
  in seconds of PLAY off the game clock (`tick_cooking`, from
  `build_lights_frame`): paused nothing cooks, and run fast it cooks fast, as
  the fire under it burns down fast. A spit over a fire gone out holds its
  meat as it was.
- **Each slot's state is drawn from the instance**: a spit gives off no light,
  so the draw's `emit` carries a byte a slot (0 empty, 1-201 raw to done,
  201-255 done to burnt), two to a float. The shader drops an empty slot and
  colours the rest from wet red through a glistening roast to char. The meat
  casts no shadow: the shadow pass has no instance state to drop an empty one.
- **E** takes the first thing that is DONE (a roast left on burns), else puts
  on a raw thing from the bag, else says how it stands ("Cooking station -- 2
  on, NO FIRE under it"). With the bag full, a roast goes on the ground
  beside it. **Taken down or destroyed**, what is on it goes onto the ground
  as it now is.
- **Saved with the piece** (structures.bin `BUILD003`: per slot its raw item
  BY NAME and the seconds it has cooked; 001 and 002 still load).
- **Measured** (`--wildlife-test` W9): half way through, cooking; past
  `cook_s`, taken as cooked mutton; past both, burnt meat; four at once and no
  fifth; nothing cooks over a dead fire; 10.0 s of cooking through a save; the
  window's own E takes a joint from the bag and puts a roast in it; a spit
  destroyed with a joint on it leaves the joint on the ground.
  `--shot ... --put campfire x z --put cooking_station x z --spit-meat <n> <s>`
  is the still (n joints put on s / n apart, so one still shows the range).

## Decision 7: spawns (phase 5, built)

| kind | where | group | max active | interval | chance | hours |
| --- | --- | --- | --- | --- | --- | --- |
| amalthea | meadows, slope under 0.35, 6 m clear of trunks | 3-5 within 8 m | 10 | 1.5 h | 0.4 | 05-21 |
| mouflon | meadows and forest, slope 0.15-0.6 | 1-2 within 6 m | 3 | 2 h | 0.3 | any |
| mimic | meadows (unchanged) | 1 | 4 | 1 h | 0.35 | any |

- **A HERD SPAWNS TOGETHER** (`group_r`): the first member anywhere in the
  zone, the rest within `group_r` of it. **Only the first is held to
  `min_same_m`** -- the old spawner held every member to it, which is why a
  `group` of more than one could never be one: with `group_r` set back to 0,
  every herd in the test is ONE sheep (the mutant goes red). Members keep
  1.3 m from each other's bodies. A herd whose first cannot be placed is not
  spawned at all.
- **The ground each wants** is two more rule keys: `slope` [min, max] (rise
  over run of the generated ground, `creature_slope`) and `clear_of_trees_m`
  (no standing trunk that near, `trees_within`). Both are `SpawnEnv`
  callbacks, so the spawner stays engine-free.
- A sheep spawns 40 m off and a mouflon 35, against the mimic's 20: a sheep
  that appears in view and bolts reads as a bug, and a mouflon that appears
  close is already charging.
- **Measured** (`--wildlife-test` W10, 24 game hours at seed 0's spawn): 10
  amalthea in 3 herds (the biggest 5), every member within 6.8 m of its first;
  3 mouflon; at most 10 and 3 alive at once; none off its slope, no sheep
  within 6 m of a trunk, none nearer the player than its rule, no sheep born
  at night.

## Phases

1. **Stars, drops, the items and the nameplate**, on the existing body.
   **Built** -- `--combat-test` D is the guard, `--shot ... --creature` the
   still.
2. Creatures perceiving and striking each other; the sheep's and the mouflon's
   scripts. **Built** -- `--wildlife-test`.
3. The quadruped body and its animator. **Built** -- `--wildlife-test` W8.
4. The cooking station. **Built** -- `--wildlife-test` W9.
5. The spawn rules. **Built** -- `--wildlife-test` W10.
