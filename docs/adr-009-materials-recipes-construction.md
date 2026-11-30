# ADR-009: Materials, recipes and construction

Status: **accepted**, 2026-11-29. **Phases 1 and 2 are BUILT** -- recipes,
discovery, the journal and the jackhammer, then the construction layer
itself (`engine/build/`): pieces as parameters, the build cell, merged
collision, snapping and the hammer. **Phase 3 is built too** -- the
navmesh, the near field's fill, the sky-access flood and the foliage bake
are all told a building is there, off one voxelisation (decision 8), with
the grass thrown in as the fourth consumer because it is the same gap and
the hook was already there. Phase 4 (damage, and the drop layer that is
already built) and phase 5 (the cost) are not. Everything below is the
plan, with what building it changed marked **BUILT** in place, as ADR-008
does.

Amended once, before any code, after the first four questions were
answered: the 1 m set became the full `1x1`/`1x2`/`2x1`/`2x2` matrix with
sizes as PARAMETERS rather than authored meshes (decision 1b), right mouse
became the hammer's remove so digging moved onto a tool (decision 13), and
the full refund on destruction turned out to need a thing the engine does
not have -- an item on the ground (decision 12b).

Amended a second time, after phase 2 was played: **the hammer opens a
BUILD MENU on right mouse**, removal moved to middle mouse and **the
wheel turns the ghost** (decision 13's table below), the build radius came
down from 50 m to 20 (decision 10), and a construction piece left the inventory's crafting column
altogether -- the hammer is the only way to reach one, so nothing is ever
"made" at a bench and then carried. The crafting half of the table is what
a workbench will later be USED for, interactively: tools, clothes, weapons
and ammunition (a spear to throw and retrieve, a bow, arrows) from
materials that do not exist yet -- feathers, rocks. That is item rows and
an E prompt on the piece, not engine work, which is the point of having
one table with two outputs.

Tuning goes in data, never in the golden hash: nothing here is upstream of
it. `worldgen/` does not learn that buildings exist.

## Context

The world can be taken apart and almost nothing can be put together. A tree
is felled, broken into rounds and picked up as `wood`; `docs/gaps.md` has
said for a while that *"a felled tree's pieces do not burn, build or stack
in the world -- the wood goes into the inventory and stops there"*. There is
one resource, two foods and two tools, and the only mark a player leaves on
the world is a hole dug in it.

What is wanted is Valheim's shape, deliberately, as the rest of the survival
layer already is (`engine/player/`, and the standing preference that
gameplay follows Valheim where it has an answer):

- A recipe becomes known once the player has **held** everything it needs.
- Crafting happens in the inventory for the simplest things, and at a
  **station** (workbench, forge, cooking fire) for the rest.
- A **hammer** puts up pieces -- walls, floors, roofs -- and nothing can be
  built outside a **workbench's radius** (50 m to start).
- A new recipe **announces itself** (a toast) and is **written down**
  (a journal the player can go back through).
- Pieces are **destructible individually** but must not cost a draw call
  and a rigid body each.

Three things in the tree already constrain the answer, and all three are
recorded decisions rather than accidents:

1. **`docs/gaps.md`**: *"NPCs and player constructions will NOT edit voxels;
   constructions are expected to be their own layer (not the brick store,
   maybe not the tree/rock instance streamers either)."*
2. **ADR-008 decision 11**: whatever layer they live in, buildings must be
   **voxelisable on demand** -- a cheap "is this 1 m cell solid" over a box,
   and a generation that bumps when one changes. Without it the near field's
   probes light the inside of a hut with open sky, and (later) smoke pours
   through the walls.
3. **`engine/nav/nav_tile.h`** is the precedent for how: the main thread
   GATHERS trunks, rocks, stumps and resting logs into a flat list, and the
   worker stamps them as solid spans. The navmesh needs buildings in that
   list regardless, or creatures path through walls.

So the hard part of this ADR is not the recipes. It is that a building is
the first thing in the engine that is **player-authored, persistent, solid,
and not terrain** -- and four existing systems have to be told about it.

### Settled before writing this

- A module is **1 m**, and the set is the full matrix: `1x1`, `1x2`, `2x1`
  and `2x2`, all four heavily used. **The 1 m pieces are not an afterthought
  of the 2 m ones** -- they are what lets a builder make decorative choices
  rather than boxes, and building communities lean on them. 1 m is also
  exactly the near field's occupancy cell and two edit voxels, which is what
  makes decision 8 exact instead of approximate.
- The target is **up to 10,000 pieces** resident without trouble: streamed
  in build cells round the player, merged collision per cell, culled
  instances. **Towns** -- zone streaming, impostors for distant structures,
  NPC-owned buildings -- are a wanted future goal, not this ADR (see
  "Later").
- Pieces carry **health** in the axe's currency. **Everything refunds in
  full** -- the hammer's secondary removes a piece and returns its cost, and
  a piece DESTROYED returns exactly what it takes to rebuild it. There is no
  penalty branch anywhere, which turns out to need a thing the engine does
  not have (decision 12b).
- **Right mouse is the hammer's remove.** Digging stops being a mouse button
  and becomes a TOOL -- a `jackhammer`, a testing item by default
  (decision 13).
- The log is a **general event journal**, of which recipes are the first
  category.

## Decisions

### 1. Three tables, one shape: items, recipes, pieces

`game/data/items.json` stays exactly what it is. Two files join it, read by
the same loader at startup and reloadable the way `archetypes.json` is in
the viewer:

- **`game/data/recipes.json`** -- what can be made, from what, and where.
- **`game/data/pieces.json`** -- what a construction piece IS: its geometry,
  its collision hull, its snap points, its health, its station block if it
  is one.

They are separate files because their identities are different. A recipe is
`(output, station, cost)`; a piece is geometry and snap frames; an item is a
thing in a slot with an icon. One file holding all three would make every
piece define a phantom item and every recipe carry dead geometry fields.

A **build recipe's output is a piece, not an item** (`"piece":
"wood_wall_1x1"` instead of `"item": "hammer"`), which is the only
structural difference between crafting and building: the cost, the station
and the discovery rule are identical, so they share one evaluator.

### 1b. Sizes are PARAMETERS of a piece, not twelve authored meshes

The wall set alone is `1x1`, `1x2`, `2x1` and `2x2` -- **width x height**,
so `1x2` is a metre wide and two tall and `2x1` is the other way round; for
floors and roofs the same pair reads width x depth. Four sizes times wall,
floor and roof is twelve rows before a second material exists, and twelve
hand-built meshes is how a piece table becomes unmaintainable.

So a piece's geometry is a **shape and its numbers**, built at load the way
every other mesh in this engine is built (trees, rocks, forage, the
mushrooms, even the item icons):

```json
{
  "id": "wood_panel_1x1",
  "name": "Wood panel",
  "category": "building/walls",
  "shape": {"kind": "wall", "w": 1, "h": 1, "thickness": 0.12},
  "health": 200
}
```

`kind` is a closed vocabulary -- `wall`, `floor`, `roof_45`, `beam`, `post`,
`stair`, `station` -- exactly as a particle kind composes from a closed set
of modules. The mesh, the collision hull and the **snap points are all
derived from `kind` and the numbers**, so a `3x1` wall is one more row and
no code, and a snap point can never be out of step with the geometry it
sits on because nobody typed it twice.

**EVERY KIND READS ITS NUMBERS THE SAME WAY, and two of them did not.**
`w` across, `h` up, `thickness` deep -- except a floor and a roof, whose
`h` is DEPTH because they lie down. A **post** was built square from
`thickness` alone and ignored its row's `w`; a **beam** was `thickness`
tall and ignored its `h`. Two of the three numbers in those rows were a
lie, and nobody could have found that from the data. Both read w / h /
thickness now, which also makes the difference between them legible in
the table: **a post STANDS (2 m of h) and a beam LIES (2 m of w).**

That difference had been invisible in PLAY as well, and for a sharper
reason -- *"what is the difference between post and beam? They seem
almost the same, and they both seemed vertical."* They were. A beam's
only sockets were its two `End`s, which face ALONG it, and `End` mated
with a `Deck` and with a post's `Head`. Decision 9's pose rule puts the
ghost socket's NORMAL onto the target's, so mating a beam's end to a
face pointing straight up turned the beam's own LENGTH straight up: a
beam dropped on a post stood on it like a short post. A beam has a
`Foot` and a `Deck` of its own now -- it LIES ON things and things STAND
ON it -- `End` mates with `End` and with a `Side`, and a post's ends
became a `Foot` and a `Head` like a wall's, with `Side` sockets up its
shaft so a beam can butt into it. A portal frame -- two posts and a beam
across their heads -- is three placements and no special case.

**The lesson is decision 9's own, pushed one step further.** A socket's
KIND stopped the solver satisfying a correspondence it should not; what
this adds is that **a socket's NORMAL is a claim about the piece's own
orientation, not just about which face it is on.** `End` on a beam says
"my length points this way", and anything it mates with inherits that.

**The 1 m pieces get their own name.** `1x1` and `1x2` are *panels*, `2x1`
and `2x2` are *walls* -- the same `kind`, a different label and a different
place in the build menu, because they are used for different work: one is
trim and detail, the other is a room. **They are not a cut-down version of
the big set**; a builder reaches for them to make something that is not a
box, which is most of what makes a base somebody's. Nothing in the engine
depends on the distinction: it is `name` and `category`, which is exactly
where a purely presentational split belongs, and renaming them later costs
a data edit.

### 2. A recipe is a ROW OF DATA, not a C++ type

Verbatim from ADR-008 decision 3, for the same reason: the moment a recipe
needs a C++ class, adding a recipe needs a programmer, and the table stops
being where tuning lives.

```json
{
  "id": "hammer",
  "name": "Hammer",
  "item": "hammer", "count": 1,
  "station": null, "station_level": 0,
  "cost": [{"item": "wood", "count": 3}],
  "category": "tools"
}
```

```json
{
  "id": "wood_wall_1x1",
  "piece": "wood_wall_1x1",
  "station": "workbench", "station_level": 1,
  "cost": [{"item": "wood", "count": 2}],
  "category": "building/walls"
}
```

`station: null` means the hands -- craftable from the inventory screen with
nothing else. `station_level` exists from the first commit even though every
station is level 1 today, because adding a level to a station later is a
data change and adding the FIELD later is a migration of every row.

**A recipe names items and pieces by id, never by index**, as the forage
table and saves already do, so the tables can be reordered.

**BUILT, and the one table has two READERS.** `item` rows are the
inventory's crafting column (`engine.recipes()`) and `piece` rows are the
hammer's build menu (`engine.build_recipes()`), filtered from the same
vector by `recipe_views(bool)` and disjoint by construction. They were one
list at first, and every wall sat in the inventory wearing "That is built,
not crafted" -- a list of things you cannot do, in the wrong window. The
availability question had to split with it: `can_craft` refuses every
piece with `NeedsBuilding`, correctly, so `resolve_build` is a second
evaluator beside `resolve_craft` -- the same gates on the cost and the
station, no room check, since a piece goes into the WORLD -- run on a copy
to ask and on the real inventory to take, so the menu's greying and the
hammer's click can never disagree. The announcement splits the same way:
"you can now make: ...; and build: ...".

The loader refuses, loudly, at startup: an unknown item or piece id, a cost
that names the recipe's own output, a station that is not a piece with a
`station` block, a piece with no snap points, two recipes with one id. A
table that does not load keeps the last good one and says why, as
`view.exe` does with `archetypes.json`.

### 3. Discovery is a property of MATERIALS, not of recipes

The rule the player sees is "hold everything a recipe needs and you know
it". The rule the engine keeps is one set: **every item id the player has
ever held** (`known_`), added to in exactly one place -- `Survival::give`
-- and saved.

A recipe is **known** when every id in its `cost` is in that set. Nothing
else is stored: the known-recipe list is derived, recomputed when the set
grows, which is at most once per new kind of thing picked up in a session.

Three consequences worth having, which is why it is this way round and not
a saved list of recipe ids:

- **A recipe added to the table later unlocks retroactively.** A save made
  before `wood_floor_2x2` existed knows it the moment the table does,
  because the player already held wood. During development, where the table
  changes weekly, the alternative is a save that can never see new content.
- **A recipe's cost can be retuned** without stranding anyone.
- **Holding is permanent**: spending the last of your wood does not forget
  the hammer. Valheim's rule, and the one players expect.

Discovery does **not** depend on having the station. A recipe whose station
is not built is known, announced, and shown with "Needs: Workbench" --
which is how the workbench itself gets asked for.

**Announcement fires on the transition**, once, with the material that
caused it named: *"Wood -- you can now make: Hammer, Club"*. The engine
emits one journal entry per newly-known recipe and one toast for the group,
so picking up a material that unlocks six things is one toast, not six.

### 4. The journal: one timestamped log; a toast is a flag on an entry

`engine/player/journal.h`, beside `survival.h`, no GPU and no window, so a
headless test drives it directly.

```c++
struct Entry {
    double game_seconds;    // Survival's clock: day and hour come from it
    Category cat;           // Recipe, Discovery, Build, Death, Combat, Milestone
    std::string text;       // already composed, in the player's language
    std::string subject;    // an item / recipe / creature id, for an icon
    bool toast;             // did it announce itself
};
```

- **Capped and durable**: a ring of a few thousand entries, saved as text
  beside `build/player.txt` (items by id, so the tables can change under a
  save), with the oldest dropped. Text, because the journal is the one thing
  a player might want to read outside the game.
- **`engine.messages()` keeps its job** -- the transient HUD line -- and
  does not become the journal. They are different lifetimes: a message is
  gone in three seconds, an entry is forever.
- **New in `script_api.h`**: `engine.journal(from, count)` -> entries newest
  first, `engine.toasts()` -> the ones raised since the last call (drained,
  as `messages()` is), `engine.recipes()` -> the known recipes with their
  cost, station and whether each is craftable right now.
- **C++ routes, Lua decides** (the existing rule): `journal.lua` draws the
  toast stack and the journal screen; the engine never decides how long a
  toast is on screen or what it looks like.

Recipes are the first category to fill it. Deaths, first sightings, first
kills and "raised a workbench" cost a line each at their call sites.

### 5. Construction is its own layer: `engine/build/`

Not the brick store (gaps.md), and not the tree or rock streamers -- those
place things that are a pure function of a cell, and nothing about a
building is derivable from the seed.

```
engine/player/recipes.{h,cpp}        recipes.json; the table          BUILT
engine/player/journal.{h,cpp}        the log and its toasts           BUILT
engine/build/piece_table.{h,cpp}     pieces.json; the models and hulls
engine/build/structures.{h,cpp}      the placed pieces, cells, save/load
engine/build/placement.{h,cpp}       the ghost, snapping, validity
engine/build/build_renderer.{h,cpp}  instanced draw, shadows, GI
engine/build/shaders/build.hlsl
```

**The recipes did NOT end up in `engine/build/`, and that is deliberate.**
This listing had them there; building phase 1 showed they do not belong.
A recipe depends on the ITEM table and the inventory and on nothing else --
crafting a hammer works in a game with no construction system at all, and
`--craft-test` runs with no device, no world and no build layer. Discovery
lives on the player (`Survival`), so the table lives beside it. The build
layer will be a CONSUMER of `RecipeTable`, not its owner.

**A piece record is small and flat:**

```c++
struct Piece {
    uint32_t id;        // stable, monotonic: the save identity
    uint16_t type;      // index into the piece table
    float    pos[3];    // the piece's origin, world metres
    float    rot[4];    // quaternion
    float    health;
    float    placed_s;  // game seconds, for the journal and for decay later
    uint32_t support;   // RESERVED (decision 11), 0 today
};
```

At 48 bytes, 10,000 pieces is under half a megabyte. Keeping them in one
flat vector with a free list, and an index from id, is the whole data
structure. No octree: every query is "near the player" or "in this cell",
and the cell grid answers both by construction -- the same argument
`forage.h` makes for not building a BVH.

### 6. The BUILD CELL is the unit of everything, and that is the point

An 8 m cubic cell, aligned to the world origin (so `floor(p / 8)`), holding
the ids of the pieces whose origin falls in it.

One grid, **five consumers**, which is what makes it worth defining at all:

| consumer | what the cell gives it |
| --- | --- |
| collision | one merged static mesh shape per cell (decision 7) |
| drawing | the instance range to upload and cull (decision 6b) |
| voxelisation | the box to re-answer when a piece changes (decision 8) |
| the navmesh | the obstacle list for the tiles it touches |
| saving | the record granularity, and later the streaming unit |

A cell is the right size for the same reason the mesher's chunk is: small
enough that rebuilding one on a change is cheap, big enough that a wall is
not spread over hundreds of them. At 1 m modules an 8 m cell holds on the
order of a hundred pieces.

**Every write goes through one function** -- `Structures::place`,
`::remove`, `::damage` -- which marks the cell dirty and bumps a
generation. Nothing else may touch the map. That is the discipline that
keeps the five consumers in step, and it is cheap to enforce now and
impossible to retrofit.

### 6b. Drawing: instanced and culled -- merging meshes is the WRONG answer

The ask was *"not hundreds of draw calls for a giant wall, when it is really
just one giant object"*. The arithmetic says the draw calls are already
solved and the thing to actually worry about is different, so this is worth
spelling out before anyone builds a mesh merger.

**Instancing makes draw calls independent of piece count.** The rocks
already do exactly this (`engine/rocks/rock_renderer.h`): a CPU cull into an
upload buffer, grouped by model and level, one `DrawIndexedInstanced` per
group. A wall of 400 panels is **one draw call** with 400 instances --
merging them into one mesh would also be one draw call, and would cost a
vertex-buffer rebuild on every placement, a per-piece fade and health tint
that no longer exists, and a destruction path that has to re-split the
merge. Merging buys nothing that instancing has not already bought.

So: **one draw per (piece model, LOD)**, on the TERRAIN's root signature
after the rocks -- where the mushrooms, the forage and the rocks all already
are, because the frame constants, the shadow table, the near field's probes
and the scans are bound there and a new root signature would have to
re-declare all of it.

- The cull is the rocks' CPU cull to start (10,000 pieces against a frustum
  is nothing). If it ever shows, the trees' GPU cull with `ExecuteIndirect`
  is the upgrade, and the instance layout here is deliberately the trees'
  shape so that move is mechanical.
- **Into the shadow cascades, every shadowed local light's faces, and the
  heightfield GI's top-down pass.** A hut that does not darken its own
  inside is the failure everybody sees first, and all three are needed for
  it -- the near field (decision 8) handles the rest.
- A dithered fade over the last 12% of the draw distance, as the rocks and
  trees have, so a piece does not pop.

**What DOES scale with piece count is vertices and overdraw**, not draws,
and the honest answer is the one the terrain and the trees already use: two
LODs per piece and the depth prepass. A named later optimisation, deferred:
**interior face culling** -- a wall buried between two others draws both its
faces for nobody, and a per-cell pass could drop the hidden ones at merge
time. Worth it at a town's scale, not at a hut's. Do not build it first.

### 6c. The grain is a PARAMETER too, and it has a job

*"We may need to apply textures to these pieces, even if placeholders from
a creative-commons source, so I can see inside wall vs outside wall (could
be beams/geometry not texture, doesn't matter) -- same with floor tile
direction."* The ask is **legibility**, not fidelity, and it names what it
does not care about, so the choice is open.

**Procedural, in the pixel shader, from the MODEL-space position in
metres** (`build.hlsl`'s `grain_look`). Decision 1b says a piece's size is
a parameter; its look has to be one too, or the two drift apart the first
time someone adds a `3x1` row. A function of model-space metres gives a
1 m panel and a 3 m wall the same boards at the same pitch, needs no art
for a new row, and cannot be out of step with geometry nobody authored.

Scans were the alternative and are the wrong tool here twice over: the
library (`assets/textures/scans.json`) has ground, rock and bark and no
planks, so it would mean a new ambientCG set and a change to the fetch
script -- 180 MB a fresh checkout does not have, for a pattern that has to
degrade gracefully when it is missing anyway. The cost of procedural is
real and named below.

What it draws, and why each one:

| | |
| --- | --- |
| wall, +z | clapboard: horizontal boards, each lapped over the one below |
| wall, -z | vertical sheathing with **studs** standing proud on it |
| floor, top | planks along the piece's own **x**, butt joints staggered |
| roof | shingle rows across the slope, lapped hard |
| post, beam | fine grain down its length, **rings on its sawn ends** |

The wall's two faces are the point: **+z is the OUTSIDE**, which is the
face the first piece of a structure turns towards the player who puts it
down, and a run inherits its parent's facing, so a hut's walls agree
without anyone deciding. A floor's planks say which way it is turned, which
is otherwise invisible on a square.

**The studs are half a metre apart, anchored at x = 0.** Every piece in the
table is a whole or half metre wide, so a stud lands on each EDGE at any
size and two walls butted together read as ONE stud at the seam -- the
pattern tiles for the same reason the placement lattice does, and neither
has to know the piece's own width. 60 cm is honest framing and put them
nowhere in particular.

**THE GHOST IS THE PIECE ITSELF, SEMI-TRANSPARENT.** Which way round a
wall faces is a thing to decide BEFORE putting it down, while the wheel
can still do something about it, and a flat green slab says nothing
about it -- so the ghost is drawn with the same grain, the same
lighting and the same exposure as the real thing, washed green or red
and blended at about half opacity.

**The ask that forced it was about LATENCY, not looks**: *"a
fully-textured semi transparent version instead of a stand-in that
fades in over time -- the delay is annoying for waiting to see if you
got placement correct."* Nothing faded. The ghost was a flat colour
behind a 4x4 ordered dither **fixed in screen space**, so as the aim
moved every pixel flipped between the ghost and the ground behind it;
TAA's variance clamp fought that, and the thing only looked like a
surface once the player held still. A dither is a cheap way to be
see-through in an opaque pass, and this is what it costs.

Three things follow from making it real:

- **Blended means LAST.** A translucent surface cannot be drawn before
  the things behind it, so the ghost is recorded after the ground
  cover, beside the particles' additive pass and for the same reason
  (ADR-008 names the six measurements that cost). It still WRITES
  depth -- front faces only, and every piece is convex, so that is
  exactly one layer -- which gives TAA a motion vector for it and
  correctly hides the sparks behind it.
- **It is lit as if it were IN THE OPEN**: no cascade shadow, no
  ambient occlusion, a wrapped terminator. The honest version was
  measured first and it vanished -- on the shaded side of the test hut
  the ghost was tens of nits against sunlit grass in the thousands, and
  blended to a faintly paler pane. A thing that is not there yet has no
  business standing in the shade of the thing it is about to join. This
  keeps the exposure (so it reads in a cave, and a torch lights it)
  where `scene_flat` threw it away.
- **The joint markers stopped being visible, and that is how the depth
  rule was found.** They tested LESS like any solid and were only ever
  seen through the dither's holes; the moment the ghost went solid they
  were behind it. They ignore depth now, which is right on its own
  terms -- a 3.5 cm bar saying WHICH joint the solver chose is the one
  thing the player is being asked to read.

**The guard is COVERAGE, in one still** (`--build-test` section 13):
with TAA off, two captures that differ only by the ghost, and the share
of 2x2 blocks of the changed region that are FULLY changed. A 45%
screen door keeps exactly two of any four pixels, so it can have none;
solid has nearly all. Measured **87% against the dither's 4%**, with
71,211 changed pixels against 38,945 -- no threshold to tune, and it is
the very property that makes the ghost readable on the first frame.

Two mechanics worth keeping:

- **`fwidth` is taken once, unconditionally, at the top of the pixel
  shader.** A screen-space derivative in non-uniform control flow is
  undefined, and both `mode` and `look` vary per instance. ADR-008's
  `cloud` draw mode lost a whole particle kind to exactly this -- `fwidth`
  inside the branch returned NaN and every comparison went false.
- **The kind rides in the instance's PADDING.** `BuildGpu` was
  `float3 pos; float pad0; ...`; a float of padding beside a float3 is
  exactly the room a one-value lookup needs, and the shader gets nothing
  but this struct. The same bargain `tint` already makes by being a
  marker's size.

**Not done, and known:** one wood, no per-material look; the boards of two
abutting pieces line up only because both sit on the module (a run offset
by a hand's breadth would show it); no normal map, no scan detail, so a
wall read from 30 cm is flat colour and a bent normal.

### 7. Collision: ONE static mesh shape per build cell, rebuilt on change

This is the direct answer to *"recalculated to be performant, not thousands
of individual pieces in a single planar wall"*, and it needs no new physics
code: `PhysicsWorld::add_prop_mesh` (a mesh shape from vertices and indices)
and `add_static_prop` (a scaled static body on it) are what the rocks use.

- A dirty cell's pieces are **appended into one index/vertex list** from
  each piece type's own collision hull, transformed by its pose, and handed
  to `add_prop_mesh`; the cell's old body is removed and the new one added.
  One body, one shape, per 8 m cell.
- **Only cells within the physics radius** have a body at all -- the trunks'
  and rocks' 40 m diff-by-id pattern, driven from the same per-frame sync.
- A rebuild is bounded by the cell: a hundred pieces of a few dozen
  triangles each is a few thousand triangles, well under a millisecond, so
  it can be synchronous on placement. If it measures badly, it moves to the
  worker the navmesh already has -- but **measure it before building the
  thread**, because a threaded rebuild means a frame where the player can
  walk through the wall they just placed.
- **Static mesh shapes, not convex hulls**: Jolt's mesh shapes are for
  exactly this, and a building is never a dynamic body. Decision 14 says
  what that forecloses.

A piece is still individually destroyable because the piece map is the
truth and the merged shape is a derived artefact -- the same relationship
the mesher's chunk has with the field.

### 6d. Every piece tiles on the metre, and a pair can only say one thing

*"Need 1 m 45 degree roofs to be snappable in their centre such that
they look identical to the 2 m version when snapped together... we need
all our pieces where possible to be snappable such that all buildings
share a common METRE level of building."*

A 2 x 2 roof is two metres across AND two metres up the slope, so it
takes FOUR of the 1 m pieces -- and stacking up the slope **had no mate
at all**. `Eave` joined a wall's head and a floor's rim and never a
ridge, so a second row went wherever the solver could satisfy
something. `Eave` mates `Ridge` now and four 1 m roofs cover the 2 x 2's
plate to **0 mm**, each one placed by the solver from the one before it.

Three things came out of making that true, and the third is the one to
remember.

**A SOCKET CARRIES THE HALF-LENGTH OF ITS OWN EDGE** (`SnapPoint::span`),
set in `build_geometry` where w, h, rise and the slope's length are all
in hand. It was measured from the piece's axis-aligned BOX at solve
time, which is exact for every edge that runs along a model axis -- a
wall's, a floor's, a post's, a beam's -- and wrong for a roof's sloping
side, where the box's extent along the slope is the plate's length plus
a share of the thickness: 6 cm a step, compounding down a run. The
side's TANGENT was horizontal too, so a step along it moved a smaller
roof sideways at a constant height and took it half a metre off the
plate. Both faults only show when the two sizes differ, which is why
every pair of equal pieces always looked right -- equal pieces have one
slot and land on it either way.

**A ROOF'S PITCH IS A PARAMETER** (`shape.rise`, defaulting to the
depth, which is the 45 degrees the kind is named for). The mesh, the
collision hull and every socket follow from it, including the vertical
drop that gives the plate its thickness -- written as `t x 1.4142`, a
constant only ever right at 45 degrees. `wood_roof_2x2x1` is 26.6
degrees; two of them share their edge to 0 mm.

**AND A PAIR CAN ONLY SAY ONE THING.** A pair means "bring the normals
nose to nose and let the tangents AGREE", and that fixes the whole
rotation. So **a socket's normal is a claim about which way its piece
must TURN**, not only about which face it is on. Two consequences, both
of them bugs that had been sitting in the table unreached:

- A roof resting on a wall is a **`Foot`**, under the eave. Mating the
  `Eave` -- whose normal faces along the slope -- with a head that faces
  UP tips the whole roof onto its back, 90.0 degrees, measured. Nobody
  had ever snapped a roof to a wall (the hut in `--build-test` poses its
  own by hand), so it had never been seen. At the underside rather than
  the plate's edge, or the roof sinks a thickness into the wall and
  placement refuses it.
- Two plates **cannot** be joined nose to nose at a ridge: that is the
  second one turned half round, both normals AND both tangents opposed.
  `Ridge` mating `Ridge` was in the table from the first day, was never
  reachable (the solver prefers the pose nearest the target's, and the
  continuation always won), and would have come out upside down. It is
  gone. A gable is each slope on **its own wall**, which lands exactly
  because both eaves are on the module -- measured, two 1 m roofs on the
  two walls of a 2 m room meet at the ridge to 0 mm. Candidate cycling
  is what would unlock the direct join: the turned candidate is already
  generated and already scored, it simply never wins.

This is the same lesson the beam taught one size up (decision 1b), and
it is worth stating as a rule for any new kind: **before adding a
socket, say what pose it forces on the piece that mates with it.** A
face that SITS on something is a `Foot`, whatever edge it is near.

### 7b. A piece's hull is its MESH, and the player is 1.80 m

Two numbers that had never been checked against each other, found
together by one report: *"cannot enter a room with a roof built -- which
means the roof maybe has cube collision over the extents of the entire
object and not simply the shape of the geometry -- but also when
building a floor with two poles and then two beams across, the player
cannot enter the hole made."* Two causes, and the guess about the roof
was exactly right.

**The hull was the piece's axis-aligned BOX**, on the stated grounds
that a merged cell wants as few triangles as it can get and nothing is
gained by colliding a roof's bevel exactly. The first half is true; the
second was wrong about which piece. Every other kind IS a box, so the
box cost nothing and bought nothing -- and a `roof_45` is a sheared
plate whose box is the whole 2 x 2 x 2 m of air it leans over. The hull
is the drawn mesh now, wound the other way for Jolt: six quads for every
kind in the table, roof included, so it is the same twelve triangles and
the right shape.

**And the player was 2.30 m tall.** Jolt's `CapsuleShape` takes the half
height of its CYLINDER, so the body is 2 x (half + radius); at
0.80 + 0.35 that is 2.30 m -- half a metre taller than the character
drawn inside it, and half a metre taller than the agent the NAVMESH is
built for (`nav_tile.h`: radius 0.4, height 1.8). Three numbers
describing one person disagreed, and the mesh was promising headroom the
body did not have. A doorway two metres under a beam is every doorway
anyone builds. It is 1.80 m now, which is where the walk camera's pivot
(1.55 m over the feet) always said the head was.

**`main.cpp` kept its own copy of those two numbers**, used by the view
constants and by `--overhang`'s verdict. So the fix moved physics and
left the test doing its arithmetic at 2.30: a capsule correctly stopped
three centimetres under a slab was reported as "a COLLISION FAILURE",
with the head placed half a metre too high. One source of truth now
(`PhysicsWorld::character_height`, `_half_height`, `_radius`), and
`--build-test` asserts the body and the navmesh's agent agree -- which
is the check that would have caught the original disagreement.

`--build-test` section 14 walks the character through a post-and-beam
doorway (floor, two posts 2 m apart, a beam across their heads) and in
under a roof. Mutation-tested both ways: the 2.30 m player stops 0.47 m
short of the beam, and the box hull stops them 0.37 m short of the
roof's high edge.

### 7c. A floor had no underside

*"I can't attach a floor to the top of a roof piece -- is this by
design or an oversight?"* An oversight, and a wider one than the
question: a floor's only mating kinds were `Rim` (to another rim, which
lays floors side by side on one level) and `Deck` (what stands ON it).
It had **no socket on its underside at all**, so it could rest on
nothing -- not a wall's head, not a beam, not a post, not another
floor. There was no second storey. Nobody had tried; the hut in
`--build-test` poses its own floors by hand, which is the same blind
spot the roof had (decision 6d).

It has five `Foot` sockets now, the Deck's own five points the other
way up. Five and not one because **a floor's underside is a FACE and
not a line**: the rim feet put its EDGE on what it rests on, which is
what a wall's top wants, and the middle one centres it, which is what a
single post wants. They imply different poses, so the solver picks one
and R reaches the others (decision 9b's cycling, earning its keep a
second time).

And `Rim` mates `Ridge`, so a flat deck carries on from the top of a
slope -- the join the question was actually about. Both faces are
vertical and both tangents run across the piece, so it comes out level
with no special case.

Measured (`--build-test` section 16): a floor on a wall's head, on a
beam's deck and at a roof's ridge, each level to 0.0 degrees with its
underside on the top it rests on to 0 mm. Without the feet all three
fall through -- 2.12 m below the wall's top.

**This does not change what holds a building up.** Decision 11's rule
still stands: touch the ground or touch a placed piece, nothing
propagates. A second storey is now buildable and nothing says how tall
is too tall; gaps.md has what a structural rule would need, and the
connection graph is already recorded for it.

### 8. Voxelisation: `solid(box)` and a generation, as ADR-008 asked

The build layer offers two things and nothing more:

```c++
// Is any part of a placed piece inside this 1 m cell?
bool solid_cell(int cx, int cy, int cz) const;
// ... and over a box, for a batch: fills a mask.
void solid_mask(const Box& b, uint8_t* out) const;
uint64_t generation() const;   // bumps on every place / remove / destroy
```

Three consumers, all of which already do this for something else:

- **The near field's fill** (`cs_nf_fill` and the edit scatter): a cell
  inside a building is written solid, exactly as an edit is, **without
  entering the brick store**. This is what stops probes lighting a hut's
  inside with open sky.
- **The sky-access flood** (`sky_access.h`), which already reads the edit
  store under a shared lock and already carries a generation; buildings are
  a third source, and a placement forgets the cells within reach of it the
  way a dig already does.
- **`nav_tile.h`'s obstacle list**, gathered on the main thread and stamped
  by the worker. The navmesh needs this regardless.

**The trap, named now because it will otherwise be found as a bug:** a wall
panel is 10-20 cm thick and pieces may be rotated off-axis (decision 9), so
**a cell-centre-inside-the-hull test misses walls entirely** -- the panel is
thinner than the lattice, the centres fall either side of it, and the hut
voxelises as nothing at all. The navmesh already hit the same thing and the
fix is recorded in CLAUDE.md: *"eroding by one 0.5 m cell clears a blocked
cell's sides, not its corners"*, fixed by inflating by a whole cell. So:
**voxelise a piece's oriented box inflated to at least one cell across its
thinnest axis**, and test OVERLAP, not containment. Conservative is correct
here -- a cell wrongly called solid darkens a little too much; a cell
wrongly called air leaks daylight into a sealed room and lets a creature
walk through the wall.

The 1 m module is chosen partly for this: an axis-aligned 1 m piece on the
1 m lattice fills whole cells exactly, so the inflation only ever matters
for the thin and the turned.

**BUILT, and the primitive was wrong in two ways that only a test could
see.** `solid_cell` was declared, implemented and **called by nothing** for
the whole of phase 2. In this layer that has meant wrong three times out of
three -- the roof's sockets tipped a roof onto its back, the floor had no
socket on its underside, the join cap truncated in silence -- so it was
measured before a single consumer was wired to it (`--build-test`
section 18, every subject its own and on the lattice).

- **It bounded the turned box on the WORLD axes and inflated those**, where
  this decision says the ORIENTED box. For an axis-aligned piece the two
  are the same and for a turned one they are nothing alike: a 2 m beam at
  45 degrees bounds a SQUARE in plan, so the solid cells came out reaching
  as far across the beam as along it -- **1.41 m and 1.41 m**, where the
  oriented box gives 1.41 and 0.71. Two corners of that square hold no wood
  and are a metre from the beam. Said as a shape: the marked region must be
  a BAR, and it was a square.
- **The cell it answered for was [c, c + 1), and both consumers want
  [c - 0.5, c + 0.5).** The near field's fill and the sky-access flood both
  evaluate the field AT integer metres, so a lattice point stands for the
  cell CENTRED on it. Half a metre of silent offset, which is four times
  the width of the thing being voxelised.
- **And the inflation here was too much by half, measured.** A whole cell
  across the thinnest axis takes a 12 cm FLOOR to 0.56 m above itself and
  marks the lattice point A METRE OVER THE FLOOR solid -- the point the
  player stands in, and the only place a 4 m room's interior probe can be.
  All nine of the test hut's inside points came out rock. The trap this
  decision names is CONTAINMENT, and OVERLAP does not have it at all: any
  box with a volume meets the inside of some cell, so the inflation is a
  belt on a test that needs none. It is **half a cell** now
  (`Structures::kVoxelInflate`), which still leaves a thin piece a real
  share of a cell for the occupancy ramp to find.

The test is six axes of separation, not fifteen: dropping the nine cross
products can only report an overlap that is not there, which is the safe
side and half the arithmetic. It is STRICT, or a wall inflated to exactly
a cell claims the cells either side of it and a 4 m hut loses two of its
three columns of interior air. Three mutants, each caught by the check it
is for: the world bound (the beam reads 1.41 across), containment (a 12 cm
panel voxelises as 0 cells, the hut's walls as 0 of 4), a whole cell of
inflation (0 of the hut's 9 inside points are air).

**The interface grew three things the consumers needed and one cell at a
time could not give.** `solid_block` answers a block of the lattice in one
pass off the BUILD CELL grid, because the near field's fill asks 512 points
of every 8 m block it scrolls in and the first version walked every piece
in the world per cell -- an empty 8 m block now costs **0.07 us**.
`any_in_box` is the cheap gate off the cell grid alone. `column_tops`
is what the flood's `open_above` needs: air over the terrain is open sky BY
CONSTRUCTION, and a roof is what makes that false -- the same shape as the
edit store's own `column_top`, which is already read there for the same
reason. And the navmesh takes `hull_triangles` instead of any of them: a
box stamped as a solid prism would fill the air under a roof.

**The near field and the flood, BUILT.** The fill scatters a cell inside a
piece into the density volume as SOLID, in the same list the edits use and
never through the brick store, at a metre inside rock -- which
`cs_nf_occ`'s 1 m ramp takes to full occupancy, so a probe's ray meets a
wall as it meets a cliff. It goes in AFTER the edits and the shader takes
the last entry for a point, so a wall standing in a dug pit is still a
wall. `cs_nf_top` runs after that scatter, so the real top surface lands
on the ROOF, which is what makes the reader blend a room's points to the
probes instead of to the open heightfield.

**The flood needed the shortcut corrected more than it needed the rock.**
Air over the terrain is open sky BY CONSTRUCTION (`open_above`) -- it is
the thing that keeps the flood from evaluating the whole sky -- and a roof
is exactly what makes it false. So `column_tops` raises `open_above` the
way the edit store's own `column_top` already did, `may_seal` and
`may_seal_cheap` say yes where something is built (or a hut on open ground
is never asked about at all and reads open), and a cell inside a piece is
`kRock`. The worker reads the map under `Structures::read_lock`, as it
reads the edits under theirs.

**The measurement, and it carries its own control.** `--leak-test` raises
a sealed 4 m hut of two courses and a flat ceiling on the surface at
14:00 and stands the camera in it. `--no-build-gi` leaves the hut drawn,
shadowing and collidable and takes it out of the near field and the flood
alone, so the comparison is one scene against itself: **29.4 nits told
against 469 not told**, 15.9x, and 411 with a doorway opened. The flood's
own half says the same thing in its own units: the camera is **255 m**
from the sky by path (none), **0 m** with the layer not told, and **3 m**
through the doorway. Cost at 2560 x 1440 standing in the room: 7.0 ms a
frame against 6.7 -- more probes are under cover, so more of them trace,
and the flood runs where it otherwise would not.

Two things cost a measurement each on the way. **A gabled roof does not
seal a square hut**: two 2x2 slopes leave the two GABLE ENDS open, four
square metres of sky each, and the first version of this read 29.6 nits
inside a "sealed" room that was open at both ends -- it is a flat ceiling
of floor pieces now. And **the toggle changed nothing until the volume was
refilled**: a block keeps its density until something asks for it again,
so turning the pointer off read exactly the same number to four figures.
`set_build_gi` invalidates.

### 9. Snapping: snap points are data; the nearest valid PAIR wins

> **Superseded by 9c** (2026-11-29). Kept as the record: the socket
> frames, the kinds and the pose rule described here are no longer in
> the engine, and 9c says what replaced them and why.

Each piece type carries a list of snap points in its own frame -- position,
plus a frame (normal and tangent) so that two points can be brought into
correspondence rather than merely into proximity:

```json
"snaps": [
  {"p": [0, 0, 0], "n": [0, 0, -1], "t": [1, 0, 0], "kind": "edge"},
  {"p": [1, 0, 0], "n": [0, 0, -1], "t": [1, 0, 0], "kind": "edge"},
  {"p": [0, 1, 0], "n": [0, 0, -1], "t": [1, 0, 0], "kind": "corner"}
]
```

Placement, each frame the hammer is in hand:

1. Cast from the eye to find the aim point (the existing `probe_ray`
   against terrain and props, plus the piece map).
2. Gather every snap point of every placed piece within ~2 m of it.
3. Gather the ghost's own snap points under its current rotation.
4. Choose the pair minimising distance; align the ghost so the two coincide
   and their frames oppose. **Snapping sets the orientation**: a snapped
   piece takes the rotation the joint implies, and the player's own rotation
   is then applied about the joint's axis in 22.5 degree steps (16 of them).
5. With no snap in reach, the ghost sits at the aim point, rotated in 22.5
   degree steps about world up, resting on the surface normal.
6. **A modifier (Alt held) disables snapping entirely** and gives free
   position and free rotation, at the cost of all of the above.

Edge-only and smart is what is asked for and is what this gives: the `kind`
field exists so a roof can refuse to snap to a floor's interior edge later,
without any code change.

**BUILT, and the plan above was half of a system.** Snap points are not
authored in JSON after all -- decision 1b derives them from the shape, so
a wall's eight sockets and a floor's thirteen come out of `w`, `h` and
`thickness` and cannot drift from the geometry. Three things were built on
top of the plan, each because a measurement said so.

**A socket has a KIND, and that is what makes a straight line straight.**
"Nearest valid pair, corner to corner and edge to edge" has no notion of
WHICH edge, and the solver can satisfy any correspondence you hand it. The
measurement is `--build-test`'s section 9: six walls, aimed a little
further along a line each time. Walls 0-3 came out perfect, and then wall
4 joined wall 3's TOP edge instead of its side -- a metre up, a metre
along and flipped 180 degrees -- and wall 5 inherited the mistake. A run
of walls became a staircase. So a socket now carries one of nine kinds
(`Side`, `Foot`, `Head`, `Rim`, `Deck`, `Slope`, `Eave`, `Ridge`, `End`)
and `snap_mates` is a short symmetric table: a seam joins a seam, a foot
stands on a head or a deck, a rim meets a rim or an eave. **Everything not
in the table does not join**, which is the whole point -- the rule we had
was a socket that joins everything.

It also gave the floor a **DECK**: five sockets on its upper face, one over
each rim midpoint with its tangent along that edge, and one in the middle.
That is where a wall's foot stands, so a wall placed at a floor's edge runs
along it instead of being tipped into its rim; and the middle one is the
"central point" a post or a beam wants, which is the socket kind
`End` mates with.

**The player's turn is about the WORLD VERTICAL.** It used to be about the
joint's normal, which for a wall meeting another wall's side is horizontal
-- so a notch of the wheel tipped the wall over. A wall, a floor, a post
and a beam all want yaw; only a roof's pitch will want another axis, and
it can have one when it does.

**SNAP MODES on Q**, cycling `auto` -> `edge` -> `corner` -> `free`. One
solver, one kind matrix; a mode is a predicate over which of a piece's own
sockets are offered, which is why adding one is three lines and not a
second code path. `edge` brings two pieces' MIDDLES together and `corner`
brings their ENDS flush, and for unequal pieces those differ: a 1 m panel
against a 2 m wall lands 0.50 m apart under the two modes, measured. That
half-module offset is the control a decorative builder actually asks for.
Alt stays as a momentary `free` over whatever Q has chosen -- holding a key
is right for "just this once", a mode for "from now on".

### 9b. Target-first solving: the piece, the edge, the module

> **Superseded by 9c** (2026-11-29), one day after it shipped. Every
> part of it worked and the whole was still unlearnable; 9c has the
> diagnosis. Kept because the measurements here are the baseline 9c is
> read against.

**The options below were a menu and option A was taken, generalised.** The
record of what the menu was for is kept at the end, because the reasoning
that demoted B and C is worth having.

Edge to edge is the dominant case by a long way, so it is now THE PATH
rather than one outcome of a nearest-socket search:

1. **The TARGET PIECE, from the ray.** The piece the ray hits, else the
   piece whose world BOX is nearest the aim point, within 2.5 m. A piece
   is a metre or two across and steady under camera jitter; one socket of
   thirteen is not. The BOX and not the centre: a centre sits a metre
   inside a 2 m wall, so a player standing beside a run and pointing past
   its end misses it by the width of the very piece they are extending.
2. **The EDGE, in the target's own frame.** The aim, taken into the
   target's model space and normalised by its half-extents, is a point in
   a unit box; the NEAREST mating socket to it, in that same box, is the
   edge being pointed at. The normalisation floors a half-extent at
   0.25 m, or a 12 cm thickness would dominate and a hand's breadth off a
   wall's face would read as a strong preference for its front.

   **This was a sign test -- "which outward normal does the aim agree
   with" -- and the floor is why it is not.** A sign test distinguishes
   FACES, and a wall mates with nothing on a floor but its five DECK
   sockets, every one of which points (0, 1, 0). All five scored the
   same, the first always won, and a wall could be stood on ONE edge of
   a floor and no other, from any position, in any snap mode. It was
   found by playing it; no test could have failed, because every test
   there was aimed at a WALL, whose four edges face four ways. Distance
   in the normalised box is the same idea done on POSITIONS, and it tells
   apart sockets that share a face. The lesson is narrower than "test the
   caller" and worth keeping beside it: **a discriminator has to be
   tested on the case where the things it compares are alike.**
3. **Place in the TARGET'S FRAME, one module along that edge.**

Step 3 is the point. Each piece is exactly a module from its parent, in
its parent's frame, so runs are collinear and coplanar BY CONSTRUCTION,
not by every join happening to pick well -- and **the ground is never
consulted**, which is what fixed the sixth wall climbing a module on a
slope. The player was never pointing at the ground.

**Measured** (`--build-test` section 9, six walls aimed a little further
along a line each time, over ground that rises 1.36 m across the run):

| | collinear | square | on the module | ON THE LEVEL |
| --- | --- | --- | --- | --- |
| nearest socket, no kinds | 0.000 m | 180 deg | -- | 4 of 6 |
| nearest socket + kinds | 0.000 m | 0.00 deg | 0.000 m | 5 of 6 |
| **target first** | **0.000 m** | **0.00 deg** | **0.000 m** | **6 of 6** |

And a floor's four edges, each with a wall stood on it from an aim near
that rim, plus a fifth across its middle on the central deck: five aims,
five different joints, the nearest two walls 1.41 m apart.

**EDGE VERSUS CORNER BECAME CONTINUOUS.** How far ALONG the chosen edge
the aim falls decides it, clamped to how far the ghost can slide without
hanging off the end. Q remains the override (`edge` forces the middle,
`corner` the end, `free` turns it all off), and the four corner sockets
of every piece are now unread by the solver.

**AND THE GHOST'S OWN EDGES LAND ON THE TARGET'S GRID.** The slots run
from flush at the low end, ONE WHOLE MODULE OF THE GHOST apart:

    offset_k = -(thalf - ghalf) + k x 2 ghalf,  clamped to +-(thalf - ghalf)

Two equal pieces have exactly one slot -- centred, which is a run -- and
a 1 m panel on a 2 m wall has exactly TWO, each filling one half of it.

The step was the ghost's HALF-extent and the lattice ran from the
MIDDLE, so that panel had three, and the middle one straddled both
halves of the wall. It is the slot an aim falls in most easily (it owns
the quarter-metre either side of dead centre) and it lines up with
nothing: a second panel beside it cannot tile, and a panel above it
cannot either. Found by playing it -- *"the 1x1 floor and wall tiles
want to snap centrally, and they should snap to a quadrant"*. A whole
module from the low end is what tiles, it is the same rule at every
ratio of sizes, and nothing is special-cased for halves.

`--build-test` section 11 is the guard, and it sweeps rather than
sampling: thirteen aims from one end of the target's edge to the other,
the distinct slots collected, and asserted to be TWO, a module apart,
with none within a quarter-metre of the middle. With the old lattice it
reports three at -0.500, +0.000, +0.500 and goes red.

**HYSTERESIS, two numbers of state.** Once a target and an edge are
chosen they are held until something beats them by a margin (0.5 m of
score, 0.25 of the normalised dot). It is the difference between a ghost
that feels solid and one that feels nervous, and both halves are
asserted: a nudge of the aim does not move the joint, a real look does.
`Placement::release()` forgets it when a piece is placed or taken away.

**THE FIRST PIECE FACES THE PLAYER, AND EVERY ONE AFTER IT KEEPS THE
LAST FACING.** The free branch was `quat_axis(up, turn * 22.5)` and
nothing else, so the first wall of every structure came out facing world
+x however the player had walked up to the spot -- visible in the test
for as long as it had existed, as "wall 0, free, yaw +0.00" with the
camera along -z. `Aim::dir` was already there and unused for
orientation; its heading is now snapped to the same 22.5 degrees the
wheel steps in, with the wheel as an offset.

That fixed the FIRST piece and left every later free one taking the
heading the player happened to be looking along, which is the wrong
answer for the commonest act in build mode: *"it is most common to keep
building in a straight line, and it gets annoying having to rotate
constantly to reposition back to the same orientation."* A placed piece
now sets the pose the next FREE one starts from (`keep_facing`), and
**the wheel is folded into it and reset to zero** -- the placed pose
already holds the turn, so leaving the dial where it was would apply it
twice and walk every piece in a run a notch further round. A SNAPPED
piece is untouched: it takes its target's frame, which is a better
answer than any memory.

`--build-test` section 9 puts two free walls down from two different
directions, far enough apart that neither is in the other's reach:
0.00 degrees apart, against 45 with the carry-over removed.

**THE JOINT IS DRAWN, NOT THE SOCKET CLOUD.** The chosen edge is a bright
amber bar and the target's other usable edges are faint dashed ones.
Thirteen dots per piece is clutter and would advertise a model the solver
no longer uses. The bars are worked out in the SOLVER, where the frame
and quaternion maths already live, and the renderer only instances a unit
bar scaled by them; `BuildGpu::tint` carries the size, because a marker's
colour is its `mode` and the instance struct has nowhere else to put a
scale -- the same bargain the particle layer makes with its packed bits.
`build/build_joint.bmp` is the picture. The reason it exists is in the
record: every snapping fault so far was found by a test rather than by
looking.

#### What this demoted, and what the menu was

**A per-structure FRAME (was B) is no longer needed for straightness** --
inheriting the parent's frame does it -- and is wanted now only for LOOP
CLOSURE (the fourth wall of a square meeting the first) and for joining
parts built separately. It still needs a `frame_id` on `Placed`, which is
a save migration once people have built, so the cost of delay is real but
the urgency is gone.

**Candidate CYCLING (was C) became nearly free, and is now BUILT.** The
hard part was never the stepping, it was a STABLE ORDER so the choice
does not jump as the camera moves a pixel. The list is now every
(target edge, ghost socket) pair the two pieces could make, in table
order -- as stable as the target, which already has hysteresis -- and
what was left was an index and a key. **R** takes that many places on
from the join the aim and the pose rule choose (Shift + R back); the
STEP is held rather than the join, so the aim still decides where the
cycle starts, and it resets when the target changes, because "the third
join of whatever I am pointing at" is not a thing anyone means. The HUD
says `joint 2/8`.

It earns its place on the GABLE. A ridge offers two joins -- the plate
that carries on up it, and the one turned half round nose to nose --
and **the solver will never choose the second**, because the rule that
keeps a run facing one way prefers the pose that is not turned. That is
not a bug in the rule; it is the rule being right about runs and wrong
about this one join, and a key is the honest answer. `Apex` says the
turned join in a language that can only say "normals nose to nose,
tangents agree" (decision 6d), and R reaches it: measured, joint 2 of 8
carries the slope on and joint 3 is the gable, both to 0 mm.

**A WORLD grid (Space Engineers) stays rejected.** It gives perfect
alignment and takes away the organic, terrain-following placement that
suits this world; a hut on a hillside should sit on the hillside.


### 9c. SUPERSEDES 9b: a snap MOVES the ghost and never turns it

> REFINED BY 9d (which pair of points, and why "closest" was not
> enough). The translation rule below stands; the choice does not.

**Decisions 9 and 9b are history from here.** Everything above them about
socket kinds, the edge search, the pose rule, the slot lattice, target
hysteresis and R stands as the record of what was built and why; none of
it is in the engine any more. The record is worth keeping because every
piece of that machinery was correct, each was added to fix something
real, and the thing they added up to was still wrong.

**What was reported** (2026-11-29, with a screenshot of a floor refusing
to extend): *"snapping appears to now be overly complicated and now hard
to easily and consistently place common build items contiguously --
especially floors, and where you can't see the actual edge you are
attempting to attach to (without creeping up to the edge). Our snapping
system should allow for building in 1 m increments easily and
intuitively... our R key system is making this too complex."*

**The diagnosis is one sentence: snapping was inferring the POSE.** Every
hard part followed from that. A pose inferred from two mating faces is
ambiguous -- a ridge offers both the plate that carries on up the slope
and the one turned half round against it -- so something had to break the
tie; the tie-break was a preference rule, which meant some joins could
never be chosen, which is why R had to exist. And R is unusable by
construction: it is an index into a list only the solver can see, so to
know how far to step you must already know what the solver decided.
Socket KINDS existed to keep the pose rule from satisfying a
correspondence it should not; the edge search existed to pick which pose
to infer; the slot lattice existed to slide the result along. Remove the
inference and all four fall away together.

**The rule now, which is Valheim's:**

1. the ghost goes where the player is POINTING -- the nearer of what the
   terrain ray met and what the pieces did, or arm's length in the air
   with neither in reach;
2. of every pair (one of the ghost's snap points, one belonging to a
   piece near it), take the CLOSEST, and translate the ghost so the two
   coincide;
3. which way the piece faces is the WHEEL's, and nothing else ever
   touches it.

Nearest is the right test and not merely the easy one: |P - S| IS how far
the ghost must move, so the pair that wins is the join that disturbs the
aim least. Point somewhere else and a different join wins. That is the
entire instruction set.

**THE SKELETON IS A 1 m LATTICE WITH NO THICKNESS.** A piece has
thickness to the eye and to physics and none at all to construction:
along any axis it is under a metre through, its points collapse to the
MIDDLE of that axis -- centrally in the model, which is what makes a beam
lie half sunk into the post it crosses instead of perched on it. Along
any axis of a metre or more the points run every metre, both ends
included. A roof is the one shape laid out differently: its lattice is in
PLAN and lifted onto the plate, because a 45 degree slope is 2.83 m long
and will never be a whole number of metres while its plan depth always
is.

So a 2 x 2 floor has NINE points, a 2 m beam three along its line, and a
1 m panel just its two ends -- `n = round(extent)` spans, so a 1 m edge
is ONE span and grows no midpoint. That is not an accident of the
arithmetic: a midpoint on a 1 m piece is exactly the third slot that
straddled both halves of a 2 m wall, which decision 9b had to special-
case a lattice to avoid and which now cannot arise.

Everything lands on a whole metre by construction, so a run is collinear
because both pieces' points are. A storey is exactly 2.00 m foot to foot
rather than 2.12, because a floor slab contributes nothing to it.

**THERE IS NO OVERLAP REFUSAL.** The price of a zero-thickness skeleton
is that every ordinary join interpenetrates by half a piece thickness --
a wall standing on a floor is set 6 cm into the slab. A rule forbidding
that would forbid the joins this exists to make, so placement does not
test for overlap at all; support (touch the ground, or touch something
built) is the only geometric gate left. Pieces will overlap here and
there, and the answer is to shape them so it does not show.

**WHAT IT COSTS, said plainly.** You must turn a piece yourself before it
will land the way you want: a wall across the end of a run is a 90 degree
turn of the wheel, and the second slope of a gable is 180. Snapping used
to do that for you, when it guessed right. That is the trade and it is
the right way round -- turning is one visible key with one visible
effect, where R was an invisible index.

**The ghost draws the LATTICE, not the chosen edge.** Every snap point
within 2 m is a small cube with the one taken lit amber. The old ghost
drew the chosen edge as a bar, which said where the solver had landed and
nothing about where else it could have, so the only way to find the next
join was to walk up to it -- which is the other half of "I cannot see the
edge I am attaching to", and no amount of solver work was going to fix
it.

**Measured** (`--build-test`, all of section 6 and sections 9 to 17 rewritten
around the new rule):

| | before | after |
| --- | --- | --- |
| `placement.cpp` | 561 lines | 211 |
| socket kinds | 10, with a mating table | none |
| keys in build mode | wheel, Q (4 modes), R, Alt | wheel, Q (on/off), Alt |
| a run of six walls | collinear 0.000 m, square 0.00 deg | the same |
| a 1 m panel on a 2 m wall | 2 slots, a module apart | the same |
| a gable | R, joint 3 of 8 | 8 notches of the wheel |

**A run on a slope now CLIMBS, in whole metres, and that is the change
rather than a concession to it.** The old solver placed in the target's
frame and never consulted the ground, so six walls up a 1.36 m rise came
out dead level. A translation puts the ghost where the player points, and
pointing at rising ground steps the run up a module once the ground is
more than half a module ahead. For someone walking a wall up a hill that
is the answer they want, and the lattice still guarantees the thing worth
guaranteeing: a wall can never land between two modules. A staircase of
arbitrary heights is the failure; a staircase of whole metres is a
staircase.

### 9d. REFINES 9c: which pair, and why "closest" was not enough

9c made snapping a translation and that stands. What it got wrong is
WHICH PAIR, and the fault is not a tuning miss: it is a property of the
lattice, so it was certain to show up on every piece 2 m or more across.

**The arithmetic.** Point anywhere on a 2 x 2 floor's own deck with a
2 x 2 floor in hand. The ghost sits at the hit point, so its lattice is
the target's shifted by the aim's offset from the target's centre, which
is at most 1 m. Every pair that can be taken moves the ghost's centre
onto a WHOLE METRE of the target's -- 0, +-1 or +-2 m -- so the nearest
such metre is whichever is nearest the aim offset, and that is 0 or +-1:
a whole or a half burial, from anywhere on the piece. The tile beside it,
at +-2, only becomes the closest pair once the aim is 1.5 m from the
target's centre, which is half a metre PAST its edge -- off the piece,
onto whatever happens to be there, and over nothing at all when the deck
is in the air. A 1 m panel hides this completely, because for a 1 m piece
"+-1" IS the tile beside it, which is why 9c's own tests passed.

The player's report was exact: "very difficult to intuitively place/snap
2 x 2 pieces together... it should favour pairs of snap points but should
also consider if the points form a continuous edge, and if the object
being built has at its current orientation a same length edge being
snapped to, favour the whole edge being snapped together -- or maybe our
current system, but prevent snapping where there is intersection with the
object being snapped against." Both halves of that are right, and they
are the second and third rules below. The first is what makes them
reachable.

**1. A join is measured from the CROSSHAIR as well as from the ghost.** A
candidate's cost is the smaller of |S - aim| and |S - G|. The second is
9c's rule and keeps its gesture: point where the piece goes and the
nearest join pulls it in. The first adds the gesture that was missing --
point AT a join -- and it is shaped this way for what it does to the
CHOICE as much as for the reach: the crosshair's distance does not depend
on which of the ghost's own points mates there, so all of them tie and
the rules below decide. **The aim picks the JOIN; the alignment picks the
MATE.**

**2. A join may not BURY the ghost in what is already built.** This is
the player's own suggestion and it is what removes the half-overlaps: the
overlapping placements are not merely worse than the tiling one, they are
not placements at all. One deviation from the report, and it is forced by
rule 3: it is every nearby piece and not only the one being joined to,
because a ghost laid exactly over some third piece is arithmetically a
perfect alignment and would win. Nothing is REFUSED for overlapping --
9c settled that and it still stands -- this is only what snapping will
CHOOSE, and free placement puts a piece anywhere.

**3. The BIGGEST JOIN wins.** Of what is left, the placement that lands
the most of the ghost's own points on points already there. A 2 x 2
meeting a 2 x 2 along a whole edge shares three points, the same tile
slid a module sideways shares two, corner to corner one. So like meets
like, and it needs no rule about edges at all: an edge is where several
points agree at once. It settles things no single pair can see -- a 2 m
beam laid across two posts 2 m apart meets BOTH their heads, where the
same beam centred on one post meets one, so a portal frame falls out of
the count. Ties go to the shortest move.

**BURIAL IS A SHARE, NOT A DISTANCE, and the obvious measure is wrong.**
Penetration depth -- the shortest translation that separates two boxes --
says a wall standing on a floor is 6 cm in, which is true, and that two
floor slabs lying HALF OVER EACH OTHER are 12 cm in, because the cheapest
way to separate two coplanar slabs is to lift one by its thickness. The
shortest way out of a real burial is shorter than the thickness an honest
join buries, so no distance can separate the two cases. What does is the
overlap measured against the pieces: along each of the six face axes, the
overlap over the LARGER of the two extents on that axis, and the LEAST of
the six. A wall on a floor is 3% of the wall, a beam crossing a post 10%
of the beam, a roof climbing from another roof 15% of its box; two pieces
laid over each other share half of both on some axis, because the lattice
can only offset them by whole metres along any axis they are whole metres
through. The threshold is a quarter, in a gap between 15% and 50%.

**The snap radius is ONE MODULE** (1.0 m, was 0.75), and it is reasoned
rather than tasted: the lattice is 1 m, so a point anywhere on a piece's
surface is within half a module's diagonal (0.71 m) of one of that
piece's own joins, and a radius of a module means every surface you can
point at offers you its lattice. It is live in the tuning panel's Build
group, because how grabby a snap should feel is found by building.

**What this costs.** A wall put on a floor's +-x rim has to be TURNED
along that rim first, as it always did; aimed at those rims unturned it
now lands across the floor's middle rather than hanging half off, which
is rule 3 arriving and is the better answer. And pointing at the dead
centre of a tile is ambiguous by construction -- four adjacent tiles are
equally far -- so the ghost picks the quadrant the crosshair leans into
and jumps as it crosses the middle. The dots show all four.

### 10. Stations and the build radius

A **station is a piece** with a `station` block, not a separate concept:

```json
"station": {"name": "workbench", "level": 1, "radius_m": 20, "needs_roof": false}
```

- A recipe with `station: "workbench"` can be made only with a built
  workbench of at least `station_level` within its radius of the player.
- A BUILD recipe additionally requires the **piece's own position** to be
  inside the radius, not just the player's -- or a player standing at the
  edge builds a wall 20 m further out.
- **The radius is 20 m** (it was 50 in the first draft). A base is meant
  to grow by planting more benches, not by one bench owning a field.
- **BUILT: and the two halves of the question were wired separately,
  which is how one of them came to be missing for a day.** Placement asks
  `Structures::station_for(name, player, where_the_piece_goes)` -- both
  points, as this decision says. The cost is taken by
  `Survival::take_for_build`, which asks `station_level(name)` off a list
  `set_stations` fills, and **nothing called `set_stations`**: the ghost
  went green and the click said "You need a workbench for that", for
  every piece in the game, and the torch -- the one crafted recipe with
  a station -- could never be made either. `build_frame` now hands
  `Structures::stations_near(player)` to the survival layer every frame.
  The crafting half genuinely asks a smaller question (where the PLAYER
  is, nothing about a piece), so the two calls are both right; what was
  missing was anyone making the second one.
- The radius is drawn in build mode as a ground ring, and the station a
  piece belongs to is remembered on placement (the `support` word is spare
  for it) so that later rules -- destroying the workbench, overlapping
  radii -- have something to reason about.
- `needs_roof` is in the data and unenforced today; see decision 14.

### 11b. What a structural rule will need, and why it is not decided

Deferred on purpose, by the player: *"not sure we're in a position to
decide on integrity yet. It may have rules depending on new materials
we have not yet included (stone, iron) such that you can't place stone
on top of regular wood frames -- maybe this could be possible depending
on the integrity of layers underneath. Valheim's horizontal span limit
without direct attachment to ground / permanent fixture could be a good
starting point. Depends on how much realism we shoot for."*

That is the right call and the reason is worth keeping: **the rule's
shape depends on a material axis that does not exist yet.** "Stone on a
wood frame" is a different question from "stone on stone", and a design
settled before the second material arrives would be settled against one
case. What follows is only what is SOLID today, so the decision can be
taken later without archaeology. `docs/gaps.md` carries the same list
where a reader will trip over it.

**Already in place.** The connection graph is recorded from the first
commit (decision 11): `Placed::contacts` is every piece a piece was
placed against, `Placed::grounded` whether it touches the real, EDITED
ground, and `support` is reserved and unused. Contacts are rebuilt
geometrically on load, so they are not in the file; `grounded` is,
because only `Placement` can work it out. And there is exactly ONE
place to hook a recompute: `place`, `remove` and `damage` are the only
writers and each already dirties its cells and bumps a generation.

**`grounded` was a hard-coded false until 2026-11-30**, with a comment
saying the caller would set it and no caller that could -- the only
setter was the save's own loader. Every structure ever written recorded
every piece as ungrounded, which is worse than not recording it at all:
the whole point of reserving the field was that saves made before the
rule would carry the truth, and instead they would have carried a lie.
`--build-test` section 16 now asserts it, through a save.

**Not in place, and each a prerequisite rather than a design choice.**

| | |
| --- | --- |
| a piece has no MATERIAL | this decision's own example JSON showed `"material": "wood"` and the loader never read it; one line in `PieceDef`, one in the loader |
| the graph has no EDGE LENGTH | Valheim's value falls with distance ALONG the graph, far faster horizontally than vertically, which is exactly what caps an unsupported span; `contacts` is a bare id list, so a length is derived from the two poses or recorded |
| ground contact GOES STALE | the terrain is editable and a structure is never told about a dig (phase 3), so digging out from under a wall leaves it `grounded`; the trees and rocks already solve this shape (`settle_trees`, `settle_rocks`, off the edit store's generation) |

**And one genuine design question, not an implementation one:** a save
written before the rule. An existing tower either stands grandfathered
or falls down on load, and no amount of groundwork decides that.

### 11. Support for now: ground, or touching something supported

As agreed, limits are a later conversation. The rule to start:

- The **first piece of a structure must be in contact with the ground** --
  the real, edited terrain surface, not the generated one (`ground_below`
  with edits, which the tree settling already uses), so a foundation laid in
  a pit is on the pit's floor.
- Every later piece must **touch at least one placed piece** (or the ground
  itself). Contact is a snap connection, or hull overlap within a tolerance.
- Nothing propagates. A piece 40 m out on an unsupported cantilever stands.

**`Piece::support` is reserved now and written as zero.** Valheim's
integrity is a value that falls with distance from the ground along the
connection graph, and pieces below zero break. Adding that later is a data
and an algorithm change; adding the FIELD later is a save migration, and
retrofitting the **connection graph** later is worse -- so `place` records
its contacts from the first commit even though nothing reads them.

### 12. Damage: one currency, the axe's, and the paths already exist

A piece's health is in the same currency as a tree's and a creature's --
the reference axe's `chop_damage` is one chop -- which is the trick
`items.json`'s `logs` block already uses and the reason no second scale of
damage is needed anywhere.

- **A creature's blow and the player's swing** already resolve as a ray
  against a target (`engine/mobs/combat.h`, `engine/player/swing.h`);
  pieces become a target kind. One swing, one target, as now.
- **A falling tree already hurts what it lands on.** `felling.h`'s
  `impacts_frame` tests a moving log against standing trees, resting logs
  and the player, with the energy rule (the reduced mass at the contact
  times the closing speed) and the peak-load rule. **Buildings are a fourth
  target** in that same loop, and get the mechanic for nearly free: a tree
  dropped on your roof goes through it.
- **The hammer's secondary (right mouse) removes a piece and refunds it in
  full**, into the inventory. Only pieces -- never terrain -- and only
  within reach.
- **A piece destroyed by damage returns its full cost too.** There is no
  penalty branch anywhere: whatever took the piece down, exactly what it
  takes to rebuild comes back. That is a simpler rule than Valheim's and a
  kinder one, and it removes a whole class of tuning (what share, by what
  cause) that nobody would enjoy.

**But a full refund on destruction needs somewhere for it to GO**, and a
tree can flatten a roof with the player two hundred metres away. That is
decision 12b, and it is the one genuinely new subsystem this ADR asks for.

### 12b. Drops: the engine has no item on the ground, and this is where it starts

**BUILT** (2026-11-29), ahead of the rest of phase 4 and for a reason that
was not the refund at all: a felled log's rounds were four different
objects -- bands of the species' trunk at whatever radius they had up the
tree -- and wood should look like wood whatever it came out of. So
billeting now leaves BUNDLES and the rounds fade away under a burst of
chips, which is the same layer the refund needs, arriving early because
something else wanted it first. `engine/props/drops.{h,cpp}`.
What building it settled, beyond the plan:
- **`merge_m` is a compromise and not a solved problem.** It has to be
  under a round's spacing along a log (`billet_max_m`, 1.2 m) or a whole
  log's wood collapses into one pickup -- and 0.8 m is then far too small
  to merge a 1 m-module wall coming down, which is what the merge was for.
  Buildings will want **one drop per destroyed CELL**, not per piece.
- **A bundle cannot be shoved**, because its body goes once it has come to
  rest. That is the right trade against a permanent dynamic body each, and
  it costs the bump mechanic its best subject: a 111 kg round was the
  thing a sprint sent metres, and there are no rounds now.
- The draw reuses nothing: a prop renderer of its own, on the terrain's
  root signature after the mushrooms. Drawing it as a band of the tree
  mesh (the pieces' own trick) was considered and rejected -- it would tie
  a generic drop to a species' trunk, which a destroyed stone wall cannot
  have.
- **A drop is STATIC and is SET DOWN, not dropped.** The first version
  gave it a dynamic sphere to fall and settle on, and a sphere gets two
  things wrong: it rests with its CENTRE a radius off the ground, so a
  model whose base is at y 0 floats by exactly that; and it has no idea
  which way up its contents are, so a bundle of firewood comes to rest
  standing on its ends. Both were corrected in the draw, and then the
  whole phase was deleted: a drop is now placed on the edited ground
  under it with a yaw of its own and one static capsule. A pile of
  firewood is scenery, and a drop that can be shoved is a drop that
  drifts and needs a body for ever.
- **The pick was tested against the LAYER and not the CALLER, and the
  caller was broken.** `Drops::aim` worked from the first run; `pick_up`
  measures reach from the player's HEAD (`chop_origin`), which in third
  person is four metres in front of the camera, so a test that moved only
  the camera would have shipped a bundle nobody could pick up. The test
  now drives `pick_up` and `update_prompt` and asserts the crosshair's
  words. This is the third time that lesson has been paid for here
  (CLAUDE.md records it for the axe's particles and for `--walk`'s grit):
  **a test that stands in for the caller tests everything except the
  caller.**
- **... and then the rewritten test was still first person, and still
  wrong.** Driving `pick_up` is not enough if the camera is at the
  player's head: `aim` capped the ray at the pick REACH, and in third
  person the eye is 4.5 m behind, so a bundle a metre from the hand is
  five metres along the ray and was rejected. The game was unpickable in
  the only view it opens in, and the check was green. The reach belongs to
  the HAND and the ray belongs to the camera -- `Forage::aim` had it right
  -- and the test now asserts the eye really was behind the player.
  **Two lessons, not one: test the caller, and test it in the view the
  game actually runs in.**

Nothing in this engine has ever put an item in the world. Everything the
player picks up is picked from **its own system**, by a bespoke path: a
forage plant (`aim_forage`), a cave mushroom, a round of firewood (a
`TreeFelling` piece). A creature at zero health simply leaves the live list
-- **nothing drops**, and there is no code that could make it.

A refund that must survive the player not being there is the first thing
that cannot be done that way. So: a small, shared layer.

```c++
struct Drop {
    uint32_t id;
    uint16_t item;        // the item table
    uint16_t count;
    float pos[3], rot[4];
    double spawn_s;       // game seconds: for despawn, and for the journal
};
```

- **Drawn and collided on the precedents that exist.** A drop is a light
  dynamic body on the firewood round's own shape (a short prism, which stops
  on a slope where a sphere rolls for ever -- the icosahedron lesson),
  drawn instanced on the terrain's root signature beside the forage, and
  picked with **E** through the same prompt path.
- **Merged on spawn, hard.** A destroyed 40-panel wall must not become 40
  bodies: a new drop of the same item within `merge_m` of an existing one
  joins its count instead. This is not an optimisation, it is the feature --
  gaps.md already records that *"every piece of every felled tree keeps a
  body for ever"*, and a drop layer that repeats that mistake is worse,
  because buildings come down all at once.
- **Despawn is by the clock, not a timer**: a drop is gone `despawn_days`
  game days after `spawn_s`, compared on access, which is the forage
  regrowth trick and the weather's -- nothing ticks.
- **A body only within the physics radius**, asleep otherwise; past the
  draw distance a drop is a record and nothing else.
- **Into the inventory instead, where that is honest**: a hammer removal
  and a pick-up go straight to the inventory, and only the overflow lands
  on the ground. A destruction with nobody near always drops.
- Saved beside the pieces, anchored to the same field id.

**This is shared machinery, and that is the argument for building it
properly here rather than as a construction detail.** Creature loot wants
it (ADR-007 left `kill` dropping nothing). A death tombstone wants it. A
felled tree's rounds could eventually be it, which would delete a special
case rather than add one. It is listed in the phases as its own piece of
work for that reason.

### 13. Build mode, and digging becomes a TOOL

Right mouse currently **digs** (`Renderer::dig_aimed`), held repeats, and
`,` / `.` size the dig. The hammer wants that button, and it gets it.

**BUILT, and then amended once it was played**: right mouse is the
hammer's **build menu**, and removing a piece moved to **middle mouse**.
Opening the menu is the commoner action by far, and a wheel CLICK is where
a builder reaches for "take that down" anyway, since the wheel's turn
already picks the piece.

**Digging moves onto an equippable `jackhammer`** -- a testing item, in
`items.json`'s `start` block by default while the game is being built, and
nothing a player is meant to find. That is not a workaround, it is the rule
the rest of the game already follows: *what the hands do is the equipped
tool's business* (the axe chops and fights, the torch lights), and digging
was the one verb bolted to a mouse button instead. A new `ToolUse::Dig`,
one row in the item table, and the window loop stops special-casing RMB.

| hammer | jackhammer | axe / torch / empty hands |
| --- | --- | --- |
| LMB place the ghost | LMB dig | LMB swing the tool |
| RMB the build menu | RMB fill | RMB -- |
| MMB remove a piece (refund) | -- | -- |
| wheel turn 22.5 degrees | `,` `.` dig radius | wheel camera distance |
| Shift + wheel change the piece | -- | -- |
| Alt free placement | -- | -- |

The wheel ended up on the TURN rather than on the piece, and R went
away: with a menu to choose from, choosing happens once and turning
happens between every placement, so the commoner verb took the bare
wheel.

Three things fall out of it, all of them improvements:

- **RMB fill costs almost nothing.** `edit_sphere` already writes a signed
  distance and the fill is *"the reverse for a dig"* -- it is implemented
  and unreachable today because no input calls it. The jackhammer gets both
  halves of the verb.
- **The dig can go through the swing clock.** `swing.h` already lands the
  axe's blow at the animation's `impact_s` rather than on the button; a
  jackhammer with its own `tool` block gets the same, so the hole appears
  when the tool bites. Today's dig is instant, which is the only action in
  the game that still is.
- **No headless mode changes.** `--dig-row`, `--dig-tunnel`,
  `--dig-burst`, `--dig-settle`, `--dig-water`, `--dig-play` and the rest
  call `Renderer::dig_aimed` directly and never touch the mouse, so moving
  the binding cannot break a report. The one thing to watch is that
  `--walk`'s stamina accounting reads `dig_cost`, which is unchanged.

The ghost is drawn by the build renderer with a translucent cutout -- the
particles' `cloud` mode is the precedent for getting translucency out of an
alpha-tested pipeline, and ADR-008 is explicit that genuine soft alpha is
foreclosed.

### 14. What this design does NOT support, said plainly

In ADR-008's spirit, because the honest list is more useful than the
optimistic one:

- **Nothing moves.** Structures are static bodies and a static
  voxelisation. A drawbridge, a cart, a raft or a ship is not a
  construction under this design. ADR-008 says why it is the case to settle
  first: a moving structure re-floods the sky-access grid every frame.
- **No structural integrity, no collapse, no decay** (decision 11 reserves
  the field and the graph, and nothing else).
- **No interiors.** "Am I indoors" -- which a fireplace, a bed, shelter from
  rain and a comfort bonus all eventually want -- is not answered. The near
  field's sky access is the obvious candidate once buildings are voxelised
  into it (a point with no path to the sky is inside), and that is a
  pleasing reuse, but it is not designed here.
- **No doors, containers, beds or furniture with state.** A piece has a
  pose and a health; it has no open/closed, no contents, no owner.
- **No repair.** Health only falls.
- **No fire, no burning, no material-specific resistances.**
- **No snapping to terrain features**, only to pieces and the ground plane.
- **No multiplayer, no ownership, no NPC-built structures.**
- **Terrain under a building is not watched**: dig out a foundation and the
  structure hangs in the air. Trees and rocks settle into a dig
  (`settle_trees`, `settle_rocks`); buildings deliberately will not, because
  a building that falls needs decision 11's graph first.

## Phases, each with a headless test

Nothing here is finished without a mode that fails loudly, as every other
system in this engine has.

**Phase 1 -- items, recipes, the journal. BUILT** (2026-11-29). What it
changed on the way, beyond the plan: the recipe table moved to
`engine/player/` (decision 5); `Inventory::remove` had to exist at all;
`can_craft` and `craft` became ONE function run on a copy or on the real
inventory, because "is there room?" is only exact if the cost has already
come out -- a bag full of wood has room for a hammer the moment three of
them leave; `Journal::restore` is separate from `add` so reading a save
does not replay last session's announcements across the screen; and the
toast's icon and the journal's are guarded on the item table, since a
recipe's subject can be a PIECE and RmlUi draws an image it cannot load as
a white box. 60 checks, 0 failures.
`recipes.json`, the discovery
set, `can_craft`, the journal and the toasts; crafting from the inventory
screen for station-less recipes. The hammer and the club as the first two
recipes. **Digging moves onto the jackhammer here** (decision 13), not
later: it frees right mouse before phase 2 needs it, and it is a
self-contained change that every `--dig-*` report can be re-run against.
`--craft-test`: a table it writes itself (so retuning
`recipes.json` moves nothing in the test), then discovery on pick-up,
retroactive unlock when a row is added, a craft that spends exactly its
cost, a craft refused for a missing station, the journal's round trip
through a save.

**Phase 2 -- the build layer. BUILT** (2026-11-29). What it changed on the
way: `PhysicsWorld::add_static_mesh` had to exist, because `add_prop_mesh`'s
shape table only ever grows and a cell remeshed on every placement would
leak a shape each time -- this body owns its mesh instead. A station turned
out to need the recipe's name passed IN (placement does not know what a
recipe asks for), which is the same separation decision 1 drew between the
two tables. And the boxes were wound inside out: D3D's front face here is
CLOCKWISE SEEN FROM OUTSIDE, as the rocks' meshes are, and wound the other
way a thin wall still passes -- its two sides look alike and the pixel
shader turns the normal to the eye -- while a chunky piece draws its own
dark interior, which is how the workbench came out as a black hole in the
grass. 22 checks, 0 failures.

**Phase 2e -- which pair** (2026-11-30, the day after 2d, on the same
player's second report: "very difficult to intuitively place/snap 2 x 2
pieces together"). Decision 9d. 2d's closest-pair rule could not place
two 2 x 2 pieces side by side from anywhere ON one of them -- a property
of the lattice, not a tuning miss, and invisible to every 1 m piece,
which is why 2d's own tests passed it. Three rules now: a join is
measured from the CROSSHAIR as well as from the ghost, so the aim picks
the join and the alignment picks the mate; a join may not BURY the ghost
in what is built; and of what is left the BIGGEST join wins. Burial is a
SHARE of the pieces and not a distance -- the shortest way out of a real
burial is shorter than the thickness an honest join buries. The snap
radius went to one module and is live in the tuning panel. `--build-test`
grew section 6b, the reported case: four aims onto a 2 x 2 deck, each
giving the tile beside it to 0.000 m sharing a whole edge, the old
gesture still exact, and a deck laid tile by tile.

The same play session found the other half, and it is not the solver
at all: "I had to go into 1st person view, the model was interfering
with raycasting to objects for snapping". `reach` is a distance from
the HAND, which `Structures::aim` has always read correctly, but the
solver compared the hit's distance ALONG THE RAY against it -- and the
camera is 4.5 m behind the player, so every piece more than half a
metre in front of them was thrown away and the ghost fell back to
arm's length from the CAMERA, its own feet. First person has eye ==
hand and none of it happens. The terrain ray was the same mistake in
the caller (a flat reach + 4 m from the camera, where the wheel takes
the camera to 18 m). Section 6c asserts the INVARIANT -- the same aim
from both eyes puts the piece in the same place -- through build_frame,
because a check calling `solve` itself would not see the ray's length.
With the old lines back: 3.46 m apart, third person joined nothing, and
a ghost 7.95 m from where it was pointed with the camera 10 m out.
68 checks, 0 failures.

**Phase 2d -- snapping becomes a TRANSLATION** (2026-11-29, the day after
2c, on a player's report). Decision 9c: the closest pair of snap points
wins and the ghost MOVES to meet it, never turns. A piece's skeleton is a
1 m lattice with no build thickness; socket kinds, the pose rule, the
edge search, the slot lattice, target hysteresis and R are all gone, and
`placement.cpp` went from 561 lines to 211. Q became snap on/off, the
ghost draws every snap point in reach, and a gable is eight notches of
the wheel. `--build-test` section 6 and sections 9 to 17 were rewritten
around the new rule: 62 checks, 0 failures.

**Phase 2c -- target-first snapping** (2026-11-29). Decision 9b, option A
generalised: the piece, then the edge, then the module along it. With it,
the first piece's facing, continuous edge-versus-corner, hysteresis on the
joint, and the joint drawn. 38 checks, 0 failures, and a run of six walls
that does not climb a 1.36 m slope.

**Phase 2b -- the build menu, and the station bug it found** (2026-11-29,
after the first play). The menu itself is a document and a script
(`game/ui/build.rml`, `game/scripts/build.lua`) plus two calls,
`engine.build_recipes()` and `engine.build_select(id)`; right mouse opens
it and the pieces left the crafting column (decision 2's BUILT note).
Two things came out of writing it, and the second is the lesson:

- **Right and middle mouse now reach `game.on_key` as `"rmb"` and
  `"mmb"`**, the way Tab and J do, before the capture check -- a captured
  player right-clicking with the hammer out is the whole case -- and the
  window's own bindings are the fallback when the script does not consume
  them. There is no new hook and no C++-calls-Lua path.
- **No station recipe had ever been built or crafted, and the ghost said
  it was fine.** Placement asks `Structures::station_for`; the COST is
  taken by `Survival::take_for_build`, which asks a list nobody filled.
  Decision 10's BUILT note has it. It survived a full green `--build-test`
  because that test placed the hut with `Structures::place` and the bench
  -- *the one piece that needs no station* -- through `build_place`. The
  rule this engine keeps relearning is sharper than "test the caller":
  **test the caller on an input that can fail.** The test now puts a
  station-gated wall up and takes it back through the window's own path.

27 checks, 0 failures.
`pieces.json`, the piece models, the
structures map, cells, placement with snapping, the merged collision per
cell, save/load anchored to the field id. `--build-test`: raise a workbench
and a 3x3x2 hut at the spawn, assert the piece count and the ONE body per
cell, walk the character into a wall and not through it, save, reload in a
second process and find every piece where it was; stills of the hut inside
and out.

**Phase 3 -- the world is told.** `solid_mask` and the generation; the near
field, the sky-access flood and the navmesh stamp. `--build-test` extended:
the hut's inside is dark at noon with the doorway blocked (the leak test's
instrument -- *measure the nits*, do not judge the still), a creature paths
round the hut rather than through it, a path exists through the doorway.
**This is the phase that will find the thin-wall voxelisation trap**, so the
test asserts the cell mask of a single rotated wall panel directly.

**Phase 4 -- taking it down, and the drop layer.** Health, the hammer's
removal and refund into the inventory, the felling impact path against
pieces, creature blows -- and `engine/props/drops.{h,cpp}` (decision 12b),
which is a piece of work in its own right and is the gate on the rest of
this phase, since a destroyed piece has nowhere to put its refund without
it. `--build-test`: fell a tree onto a roof and assert the pieces it
destroyed and the energy it delivered, as `--fell-chain` already does for
trees, **and that the drops it left are the exact cost of rebuilding them**
-- merged into few bodies rather than one per piece, picked up with E, gone
after `despawn_days`, and back where they were through a save. The merge is
the assertion that matters: flatten a 40-panel wall and count the bodies.

**Phase 5 -- the cost.** LODs, the fade, the shadow and GI passes, a
`--gpu-profile` reading of a 2,000-piece base, and only then any thought of
interior face culling.

## Later -- towns

Wanted, and out of scope here. What this ADR does to make it reachable:

- The **build cell** is already the streaming unit; zone streaming is a map
  of cells on disk instead of a map in memory, and `forage.h`'s
  worker-streamed tiles are the pattern.
- The **instance layout** is the trees', so a GPU cull with
  `ExecuteIndirect` and **impostors** for distant structures is the same
  move the trees already made (`tree_renderer.h`, octahedral impostors baked
  at startup) -- for a town the bake is per-structure and at runtime, which
  is the new part.
- **gaps.md's NPC note** expects constructions to ride the same zones as
  NPCs, with a zone's catch-up advancing construction. Nothing here
  contradicts it: a piece's `placed_s` is a game time, so "this wall was
  half built when you left" is a value, not a simulation.
- The **far forest shell** is the precedent for what a town looks like past
  the draw distance: not the pieces, but their expectation.

## Alternatives considered

- **Pieces as voxel edits in the brick store.** Rejected by gaps.md before
  this ADR, and rightly: a wall would be destroyed a voxel at a time with no
  notion of the piece, the edit store would grow without bound, a 10 cm
  panel is under the 0.5 m lattice, and every structure would be remeshed by
  the terrain mesher. What survives of the idea is that buildings must be
  *voxelisable* (decision 8), which is a different claim.
- **One merged mesh per structure, rebuilt on change.** Rejected in decision
  6b: it does not beat instancing on draw calls, which was the actual worry,
  and it costs a rebuild, the per-piece tint and fade, and a harder
  destruction path.
- **A saved list of known recipe ids.** Rejected in decision 3: new content
  would never reach an existing save, which during development is most
  saves.
- **A grid-locked building system** (pieces snap only to a global lattice).
  Simpler snapping, exact voxelisation, and no 22.5 degree rotation at all
  -- which is the thing explicitly asked for, so no.
- **Convex decomposition for collision.** Unnecessary: these bodies are
  static, and Jolt's mesh shapes are the right tool for static geometry.

## Open questions

Carried into the build, not blocking it. Sizes, the hammer's right mouse,
digging as a tool and the full refund on destruction were settled on
2026-11-29 and are decisions above, not questions.

1. **Roof pitch**: 45 degrees to start -- one piece, or a pair (slope and
   the ridge cap)? And does a 45 degree roof snap to a wall's top edge
   directly, or need an eave?
2. **Is the jackhammer in the recipe table at all?** It is a testing item,
   so it probably wants to be *given* by the `start` block and NOT be a
   recipe -- otherwise it announces itself in the journal and reads as
   content. A `"hidden": true` flag on a recipe row would cover it, and
   would also cover anything else granted rather than learned.
3. ~~**Do panels and walls share a build-menu category**?~~ **Settled by
   building it**: one, `building/walls`. The menu's tabs are the last part
   of each recipe's category path, derived in Lua, so splitting them later
   is one word per row in `recipes.json` and no code.
4. **What are `despawn_days` and `merge_m` for drops?** A day and two
   metres are the opening guesses. Too short and a base flattened while you
   are away leaves nothing; too long and the world fills with bodies.
5. **Can a station be destroyed while its structures stand?** Today's answer
   is yes and nothing happens; Valheim's is the same.
6. **What else is a material?** Stone, resin, leather, flint. The recipe
   table does not care, but the first ten items decide whether the
   discovery rule feels generous or stingy.
7. **Does crafting take time** (a progress bar), or is it instant?
   Instant is assumed.
