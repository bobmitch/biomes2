# ADR-010: Indoor light -- probe volume, piece meshes and the light cache

Status: **SUPERSEDED by `docs/adr-012-building-surface-cache.md`**,
2026-12-03. The volume this ADR is about was deleted by ADR-011 phase 4;
the probes that replaced it are deleted too, and nothing here is in the
engine. Tag `indoor-probe-last` has the code.

**WHAT IT TAUGHT, which is why it is kept.** Every one of these cost a
measurement and none of them depends on the approach:

- **Quantising the GEOMETRY and quantising the RESULT are different
  mistakes.** A 1 m occupancy lattice makes a 1 m doorway sealed and a 2 m
  doorway open sky -- a 72x step with no falloff either side, which no
  tuning reaches. A 1 m lattice sampling a SMOOTH scalar only blurs it.
  Decision 5's own measurement -- a 1 m pitch wrong by 54%, 0.5 m by 20%,
  and the normal bias only two points of the fifty-four -- is the number
  that killed the cheap fix.
- **A shadow map cannot see a wall.** The third cascade's texels are
  0.19 m with a 0.29 m normal offset; a wall is 0.12 m, so the lookup
  steps through a sealed roof and 100 klx arrives inside it. No bias
  fixes a geometry below the map's resolution.
- **Set the thing being measured to ZERO before hunting a leak.** One run
  with a piece hit's albedo at 0 separated the geometry, the gate, the
  reader and the blend from what a hit returns.
- **A2: the fill was under-occupied, not fixed-cost.** Three interleaves
  each measured "free" because the pass could not fill the machine;
  written down as a fixed charge three times before a constant-box sweep
  showed it linear at 7.2 ns a cell past ~1,300 groups.
- **`--shake` on a still overstates play by about twice**, because a
  capture takes the plain mean of its turns where play blends at a fixed
  keep. Quote the schedule with the number.
- Decision 3's measurement stands as the reason a single scalar a room is
  not enough: one number served every surface however it faced, and the
  brightest wall in the room was the one with the door in it.

**WHAT IT COULD NOT DO**, and the reason the whole line was abandoned: a
wall is 0.12 m and every lattice here was 0.5 m or coarser. ADR-012's
context table has the five attempts side by side.

The original status follows.

Status (historical): **SUPERSEDED IN PART by `docs/adr-011-one-probe-system.md`,
whose phase 4 (2026-12-03) deleted the volume this ADR is about.** What
it measured stands and most of it is now carried by the near field's
probes: decision 3's direction is the SH a probe ray lands in,
decision 5's two pitches are the 2 m probes and the 0.5 m cascade,
decision 7's emitters are hits that come back carrying radiance, and
decision 4's accumulation is the probes' own. Decisions 1 and 6 are
retired outright (ADR-011 decisions 4 and 10). The 5% floor is kept and
is still what sets how dark a sealed room is. Every flag and every
number below that names the VOLUME is a record of what it did, not of
what the engine does now.

Status: **proposed**, 2026-12-01. **PHASES 0 TO 4 AND 6 WERE BUILT**
(decisions 4, 11 and 12, then 8a and 8b, then 3's directionality, then 1's
grass half and the line the rest of it waits on, then 5's second pitch, the
same day; decision 7's emitters on 2026-12-02, phase 5 still measured and
not built); everything else is the plan, with what building it
changed marked **BUILT** in place, as ADR-008 and ADR-009 do.
**`docs/adr-011-one-probe-system.md` amends this one**, written after part
A from what those measurements said: it retires decisions 1 and 6, absorbs
2 and 5 into the near field, and leaves everything built here in place. It replaces an
earlier draft that scoped hardware ray tracing to screen tiles and screen
probes; the parts of that draft that survive are named in place, and the
parts that do not are in "Alternatives considered", because the reasons they
were rejected are the useful half.

It supersedes nothing. ADR-009 phase 3's second attempt -- the enclosure
scalar in `engine/render/build_gi.h` and `build_field.{h,cpp}` -- is what
ships today and is the thing being replaced; ADR-004's shading interface
(`gi_diffuse`, `gi_specular`, `gi_sky_visibility`) is untouched and is what
makes this tractable at all.

Nothing here is upstream of the golden hash. `worldgen/` does not learn that
buildings exist, and tuning goes in data.

## Context

A player stood in a hut they had built, in daylight, and reported it:

> at last position saved ... during daytime when we are indoors at this
> location, lighting becomes noisy -- it is dark inside during daytime, but
> there are openings in structure ... the lighting was unnatural and lacked
> any cohesion besides the ambient occlusion

Two separate complaints in one sentence, and they have different causes.
Both were measured on the snapshot the report came from
(`build/snapshots/20261201-200702`, 80 pieces, 17:18, `--shake 90` at a
fixed `--ev100 7.29`, still camera, post-TAA, 1280 x 720):

| | mean \|dLuma\| per frame | % of pixels over 20 levels | mean luma |
| --- | --- | --- | --- |
| as it ships | 5.41 4.62 4.14 5.19 **7.10 7.19** 1.11 | 0.05 0.05 0.01 0.17 **12.9 9.8** 0.01 | 105.4 |
| `--no-build-gi` | 0.086 0.080 0.086 0.099 0.071 0.074 0.097 | 0.004--0.006 | 198.8 |

For scale, in this engine's own terms: the PCSS shadow dither, the thing
CLAUDE.md calls *"the one thing in the engine a player calls noise"*,
measured **2.94** mean and 3.82% before it was fixed, 1.41 and 0.61% after,
and 1.27 with shadows off altogether. Indoors is at **7.19 and 12.9%** --
two and a half times the worst shadow noise ever recorded here, with the
exposure pinned so none of it is the meter pumping, and after TAA.

### Four things are wrong, and only one of them is the model

**1. The field is re-estimated from scratch every frame.**
`BuildField::gather` turns the whole 32-ray set by a hash of the frame index,
`cs_build_field` rebuilds all 131,072 cells from that turn, and nothing
accumulates. With the camera still, the boxes static and the volume
grid-snapped, `bf_turn` is the **only** thing that varies between the frames
in the table above. One ray is 1/32 of the sky; in a room where `open` is
about 0.15 that is a fifth of the room's entire ambient, and a 45 degree turn
moves two to four rays. A sealed room has zero variance and open sky has zero
variance -- **a room with openings is exactly where the variance is
maximal**, which is the report word for word. The player's own description,
asked for, was *"patches crawl, it's random large scale noise"*: 1 m cells,
trilinearly interpolated, each crossing its own quantum on its own frame.

**`build_gi.h` says "a whole-field wobble is what TAA averages best". That is
backwards, and CLAUDE.md already contains the proof.** The PCSS entry: error
correlated across blocks wider than the 3x3 neighbourhood makes the variance
clamp lock on to the block and throw the history away; error that is
independent per pixel lets the neighbourhood span many draws and the history
survive. The field's error is correlated over a metre of world -- hundreds of
pixels. TAA cannot touch it, and 7.19 is the number *after* it.

**2. A roof occludes thirteen times its own volume.** `boxes_near` hands the
GI the piece's model-space AABB. `wood_roof_2x2` is `roof_45` with rise 2, so
its box is 2 x 2.17 x 2 = 8.68 m3 around a plate of 2 x 2.83 x 0.12 =
0.68 m3. The collision hull was moved off the box because *a roofed room
could not be walked into*; the navmesh was moved off it because *a box
stamped as a prism fills the air under a roof*. The GI never was. So
`build_gi.h`'s claim that "the geometry is exact" is false for the one piece
kind that is not a box, and a gabled hut's GI sees two solid blocks filling
the roof space and leaning out over the eaves.

**3. The 48-box cap is binding today.** `BG_BOXES` is 48; the snapshot has 80
pieces. Boxes are gathered within `kGather` (20 m) and sorted by centre
distance, so anything past the 48th is silently absent -- light through a
wall standing in front of you. The membership also changes as the camera
moves, which is a discontinuity a still-camera test cannot see.

**4. The scalar has no direction, and that is the second complaint.** One
number scales the sky term however the surface faces, so the wall opposite
the doorway and the wall beside it get the same ambient. Four things make a
room read as a room; three are missing:

| | state today |
| --- | --- |
| a dominant light direction and falloff from the opening | **absent** -- one scalar, applied whichever way a surface faces |
| bounce: the lit floor lighting the ceiling, warm | **absent** -- an escaping ray carries generic sky, not what it would see |
| contact and corner darkening | present: GTAO and contact shadows |
| emitters making pools of light | present as local lights, budget-capped (below) |

The player could see exactly one of the four, and said so.

### What the scalar was right about, and still is

None of this makes ADR-009 phase 3's second attempt a mistake. It replaced a
1 m occupancy lattice in which a **one** metre doorway read as sealed and a
**two** metre doorway read as open sky -- a 72x step with no falloff either
side -- and its central argument stands and is worth restating, because the
volume proposed below is also on a lattice:

> The occupancy lattice quantised the GEOMETRY. Here the geometry is exact
> and only the SMOOTH RESULT is sampled on a grid and interpolated. Sampling
> a continuous function coarsely blurs it; it cannot invent a cliff.

Everything below keeps that property. What changes is the payload (a
direction, not a number), the estimator (accumulated, not redrawn), the pitch
(finer where it matters), and eventually the primitive (a mesh, not a box).

### The requirements that change the answer

Asked what indoor light is for, the answers were:

- **Windows are planned**, and not only for building pieces: *"it will need
  to accommodate furniture and smaller more complex items."*
- **Furniture is a Structures piece**, not a separate prop system: *"a mild
  extension of what we have"*, with a placement mode that does not use snap
  points but sets a piece **on** existing geometry or bounding boxes.
- **Prefabricated buildings are planned**, made from the same pieces and
  materials a player has.
- **Indoor lighting is a feature**: *"something people will use for practical
  and decorative function."*

Each of those retires something. A window is a hole in a wall and an arch is
a hole in a box; no inflation of an oriented box expresses either. Furniture
is sub-metre and not box-shaped. Decorative lighting means many small static
lights in small enclosed rooms, which is a budget problem rather than a GI
problem. And prefab interiors are the place where all three meet.

### Three things the engine already has that decide the shape

**A piece's mesh already exists and is already load-bearing.**
`Structures::hull_triangles` returns world triangles for a box region, and
two systems read it:

| | reads the piece's **mesh** | reads its **box** |
| --- | --- | --- |
| physics collision (one merged static mesh per build cell) | yes | |
| navmesh (Recast rasterises the hull) | yes | |
| the build GI field (`boxes_near`) | | yes |
| grass baring (`column_span`) | | yes |
| `solid_block` / `solid_cell` | | only `--build-test` now |

So "a piece is a mesh" is already two thirds true, the GI is the last
lighting consumer on the box, and `hull_triangles` is exactly the geometry
source a BLAS would want. Every system that has been moved off the box was
moved because the box filled a room. This would be the third time.

**Pieces left the near field on 2026-11-30.** The earlier draft's riskiest
decision -- a terrain-only bit in the occupancy volume, so a software march
for terrain would not hit a voxelised wall a cell early -- is moot. The
occupancy holds terrain and edits only. A hybrid ray (hardware against
pieces, the existing march against terrain) is now clean, and its open
question is dead.

**One interface already composes four GI contributors.** `gi_diffuse` /
`gi_sky_visibility` take the heightfield GI, the near field's probes, the
canopy map and the building's scalar. A fifth of the same shape costs nothing
conceptual. A screen-space pass is a new kind of thing.

## Decisions

### 1. A piece is a MESH, everywhere. The box retires as a lighting primitive

`piece_obb` stays as a broad-phase bound and stops being the thing rays are
cast against. Collision and the navmesh already made this move; the GI is the
last lighting consumer on it, and the grass is the only other one.

The requirement forces it rather than merely favouring it: a window, an arch,
a door frame and a chair are all holes in boxes or not boxes, and the present
model cannot say any of them. Keeping the box would mean a hut whose windows
do not admit light and furniture that is a lighting no-op.

**1a.** The grass keeps `column_span`, because baring is a column question
and not a shape question, but it must take the mesh's own footprint or a
table will bare the meadow under it. (`gaps.md` already has "grass is bared
by a piece's BOX and not its shape".)

**1b.** `solid_block` / `solid_cell` have no live consumer outside
`--build-test`. They are kept only as long as that test wants them, and are
not given a second life here.

**1c.** An arch or a door frame needs a non-convex or composite collision
hull. The per-cell merge already supports that -- it is triangles, not a
convex hull -- it is the *piece*'s own hull that is six quads today. That
changes with the mesh.

### 2. The light a building admits is a WORLD-SPACE probe volume anchored to build cells

Not a screen-space pass. Four reasons, in the order they matter:

1. **A decorated room's lighting must not change as the player turns their
   head.** Decorating is standing still and looking at a shelf. Screen probes
   are view-dependent by construction and re-converge on every disocclusion;
   the earlier draft listed "disocclusion at door frames is visible noise
   while walking through" as a known risk, and that is the exact gesture a
   player repeats most.
2. **One probe per 8--16 px smears across furniture.** Interpolating probes
   by plane distance and normal agreement is Lumen's known failure at small
   objects, and small objects are what is being added.
3. **The engine's idiom is world-anchored volumes that follow the camera** --
   the near field, the trample map, the mist froxels, this field. Four of
   them already compose through one interface.
4. **The earlier draft rejected DDGI because "the 2 m reader still
   interpolates across walls unless it gains per-probe depth moments".** That
   is an argument for adding the moments, not for leaving world space. And
   CLAUDE.md's own near-field note already reached the conclusion from the
   other end: *"What it needs is a finer probe lattice inside build cells: at
   0.5 m, any air slab thicker than the pitch provably holds a probe."*

The honest cost of choosing this: **probe placement is the hard part, and
screen probes do not have it.** A 0.25 m lattice in a furnished room puts
many probes inside solids. This engine has solved that twice already --
`nf_probe_mode` walks a buried probe to air, `bg_box_escape` does the same in
miniature for the present field -- so it is a known problem with two
precedents, not an unknown one.

### 3. The payload is an L1 spherical harmonic and a visibility term, not a scalar

Per probe: radiance as L1 RGB (the heightfield GI's own convention, so
`gi_diffuse` evaluates it with code that exists), plus the mean and mean
square of the distance to the nearest occluder along each direction -- DDGI's
depth moments, which is what stops a reader on one side of a 12 cm wall
interpolating a probe on the other.

**This is the change that answers "lacked any cohesion".** It is what makes
the wall opposite a window brighter than the wall beside it, and it costs the
same rays: the direction a ray went is already known when it is cast, and
today it is thrown away.

**3a. An escaping ray carries what it would actually see**, not generic sky:
the near field's and heightfield's radiance in that direction, times the sky
access of the air it left by -- `nf_escape`'s rule, already written. That is
where the warm bounce off the lit ground outside a door comes from, and it is
most of the difference between "a dim box" and "a room with the afternoon
outside it".

### 4. The volume is ACCUMULATED, never re-estimated

The present field's measured bug. The volume is world-anchored and already
cell-snapped, so history is a toroidal shift -- the near field's and the
trample map's own pattern, twice precedented.

- An exponential blend per probe. At alpha 0.1 the per-frame step falls by
  about 10x: **7.19 -> roughly 0.7**, under the current shadow residual of
  1.41 and an order below the complaint.
- Cells that scroll in are seeded fresh and are noisy for a few frames. Known
  and accepted; the near field does the same.
- **Invalidation is by event, not by a timer.** `Structures` bumps a
  generation on `place` / `remove` / `damage`, and `build_world_changed`
  already drains a list of changed world boxes once a frame for the navmesh,
  the near field, the flood and the grass. Probes inside a changed box drop
  their history. Nothing polls.
- The ray set's turn becomes a low-discrepancy sequence across frames rather
  than an independent hash, so the accumulator converges instead of random
  walking. (The near field learned this in the other direction: its R2
  sequence had to step *once an update*, or a probe re-traced the same
  directions sixteen frames running and blended them as new.)
- **Not every probe every frame.** A live list with an indirect dispatch, as
  the near field has, and the same gate: a probe that no piece can reach and
  no emitter can light does not trace.

### 5. Two pitches: 1 m in the open, 0.25--0.5 m inside build cells

**This, not the tracer, is what decides the picture.** A 4 m room on a 1 m
lattice is four samples across: enough for "brighter near the window", not
enough for a shaft, a crisp falloff, or a table shading the floor under it.

- The coarse level is the present volume's 1 m, 64 x 32 x 64 round the
  camera, and is what a point outside any building reads.
- The fine level is allocated **per build cell that holds air near a piece**
  -- sparse, so an unbuilt world allocates none. At 0.5 m a build cell is
  16^3 = 4096 probes; at L1 RGB plus moments, on the order of 100 KB a cell,
  so twenty cells near the player is a couple of megabytes. **Memory is not
  the constraint; rays a frame are**, which is what decision 4's live list
  and accumulation are for.
- The pitch has to be argued from the smallest air gap that must be lit. A
  module is 1 m less two 12 cm plates = 0.76 m, so 0.5 m carries a corridor.
  Furniture does not: the air under a 0.75 m table is about 0.7 m, and
  reading *that* wants 0.25 m. Start at 0.5 m, measure a furnished room, and
  make the pitch a per-level constant rather than a constant in a shader.

### 6. The tracer is pluggable. Hardware ray tracing is the end state, not the start

The volume, its accumulation, the toroidal shift, the reset on a changed box,
the SH payload, the reader, the moments and the `gi_diffuse` integration are
**all tracer-independent**. The only code a change of primitive invalidates
is the inner loop that casts rays at boxes -- about forty lines in
`bg_box_rays`. So:

- **Today**: the existing analytic oriented-box trace, fixed per decision 11
  (the roof) and uncapped per decision 12 (the 48).
- **Then**: DXR 1.1 inline `RayQuery` against a TLAS holding **only building
  pieces** within a bubble round the player (the earlier draft's decisions 2
  and 9, kept): one BLAS per piece type, built once at startup, from
  `hull_triangles`; an instance per placed piece; rebuilt on a placement, a
  removal, damage or the player crossing a build cell, never per frame for a
  still world. Gated on DXR tier 1.1 and shader model 6.5 and compiled with
  DXC (`RayQuery` cannot be compiled by FXC); `--no-rt-gi` and a Graphics
  option, falling back to the box tracer.
- **Terrain is never in the TLAS.** A ray keeps the nearer of its hardware
  hit against pieces and a march through the near field's 1 m occupancy for
  terrain, which is what the floor under a hut and the hill it is dug into
  already are. Clean now that pieces left that volume.
- Not in the TLAS either: trees, leaves, rocks, characters, particles, felled
  wood. The removed ray-tracing tier (`rt-last`) was decided by exactly that
  upkeep, and this one must not repeat it.

### 7. Emissive pieces light their room through the probes

**BUILT (phase 6, 2026-12-02).** A probe ray that hits an emissive piece
returns its emission. A lamp, a brazier, a hearth, later a window with
daylight behind it, lights its room with no entry in the light list. Small
bright emitters stay **local lights** -- a candle, a torch, a lantern --
because a few rays a probe make them noise; the probes carry their BOUNCE,
which is the half that is missing. This closes `gaps.md`'s "emitters as a
kind of light", for buildings.

What building it changed, each found by a measurement rather than by
argument:

**7a. A ray needs a DISTANCE, not a bit.** `bg_ray_hits` threw the slab
test's entry distance away, which was free while every box was an occluder
and nothing more. An emitter has to be the NEAREST box along the ray to be
seen -- a lamp behind a wall lights nothing and a lamp in front of one
lights everything -- and a mask cannot tell those apart, because both say
"this ray met two boxes". So `bg_ray_t` returns the distance it was
already computing, the emissive pass takes the nearest emitter per ray and
then clears any ray a box enters in front of it.

**7b. The direction is NOT optional, and the first version shipped without
it.** The argument against was real: decision 3 had to give the SKY a
direction because the sky is equally bright in every open direction, so
only occlusion can tell one wall from another, where an emitter breaks a
room's symmetry by POSITION and the field's own falloff carries most of
that for free. `--leak-test` measures it over 384 points on the test
room's surfaces against the cosine-weighted answer: **a mean radiance
alone is out by 59%, with the direction by 7%**. So a cell carries the
radiance-weighted mean direction as well, packed `m * 0.5 + 0.5` into a
second R11G11B10 volume, and a surface takes
`kPi (1 - |m|) + |m| * 4 pi * max(0, m-hat . n)` -- exact at both ends
(a point source in direction m, and light arriving evenly) and
energy-conserving in between.

**7c. The emitters need a ray set of their own, over the WHOLE SPHERE.**
The enclosure's spiral reaches 19 degrees below the horizon because it is
measuring the sky and the sky is never underfoot. A LAMP IS. Sharing it
painted **every ceiling in a lit room black** -- a cell under the roof
needs rays pointing steeply down to see a lamp at waist height and the cap
has none -- and a lamp on a wall lighting the floor misses by the same
arithmetic. `kBgSphere` is a 32-point Fibonacci sphere, equal solid angle
each as the cap's spiral is, so the same mean is still a mean.

**7d. It is a PASS of its own, dispatched only when something in reach
emits**, because it keeps the nearest emitter and its distance for each of
the thirty-two rays -- sixty-four values a cell where the fill keeps one
mask -- and a shader's register allocation is its worst case whatever
branch runs. Folding it into `cs_build_field` would have charged every
frame near a building for a feature almost no scene uses.

**7e. The piece is drawn glowing, with a shape inside the glow.** An
emitter whose own face is as dark as the wall beside it is light from
nowhere. At a square metre of even radiance it came out as a featureless
white slab, and the clipping is not the fault -- an emitting surface is
always hundreds of times brighter than anything it lights, and the meter
keys to the room, so a photograph does the same. What was missing was a
shape: the glow is a lattice of caps at 0.25 m, anchored at the model's
own origin as the studs are, conserving the row's own mean so the drawn
face and the traced light agree.

**7f. `mushroom_lamp` is the first emissive row**, built from wood and
three glowing mushrooms -- which until now had no use at all. It is a
`wall` so it lands on the build lattice like any panel; a lamp of its own
shape is furniture's business (phase 7). A hearth and a brazier want
flicker and are local lights by decision 7's own rule.

### 8. The light cache: invalidate by event, size the tile by importance, and never light through a wall

**This is a separate feature from GI and it will bite first.** Decorative
lighting means many small static lights in small rooms, and the present
budget cannot hold them:

- The atlas is **exactly** full. `kLightAtlas` 6144 / `kLightTile` 512 = 12,
  so 144 tiles, and `kMaxShadowLights` 24 x 6 faces = 144. The limit is the
  atlas, not the drawing cost.
- **A light past the 24th lights through rock**, and its bounce fill with it
  -- the comment in `local_lights.h` says so outright, and records that the
  budget went from 8 to 24 because *"a ninth fire lit straight through
  rock"*. Six lanterns across four rooms of one house reaches it, and the
  overflow lights the next room through the wall.

Three changes, none of which needs ray tracing:

**8a. Faces are invalidated by event, not by a 240-frame poll.** Today a
static light's faces are redrawn every four seconds *"so a dug hole or a
felled tree reaches its shadow"* -- a poll that exists only because nothing
tells it. The engine now has the three things that would: the dig's boxes,
`TreeFelling::shapes`, and `build_world_changed`'s list. With those, **a
static light in a finished room draws its six faces once and never again**,
and costs nothing per frame for as long as the room stands. That is what
makes a house full of lanterns affordable.

**8b. The tile size follows the light, in one atlas.** The sun's cascades
already do exactly this: *"each draws into a corner of its slice at its own
size, so the ATLAS is the biggest cascade"*. A lantern with a 6 m range
across a 4 m room at 256^2 is about 2.3 cm a texel at the wall -- finer than
cascade 0's 1.7 cm at the quality level that ships. So an indoor lamp takes a
quarter of the area a campfire does, and the same atlas holds four times as
many of them. The pick is already sorted by importance; the tile size falls
out of the same number.

**8c. An overflow light is ATTENUATED, not unshadowed.** A light that holds
no slot should be scaled by the receiver's own probe visibility toward it
rather than allowed to light through walls. That is a read of a volume the
room already has, and it converts the hardest failure of the budget -- light
through a wall -- into a soft, cheap, wrong-by-a-little one.

### 9. Furniture is a Structures piece with a surface placement mode

Confirmed as the requirement, and it is the right call: everything a piece
already gets, furniture gets free -- merged per-cell collision, navmesh hull
triangles, the save, the changed-box list, the GI, and the TLAS when it
exists. What it needs:

**9a. A placement mode that does not use the lattice.** The ghost sits where
the aim ray meets geometry (a piece's mesh or its bound, or the terrain),
resting ON that surface rather than pairing snap points; the wheel turns it
as it turns everything else, and the first piece keeps facing the player as
ADR-009 decision 9c has it. A furniture piece therefore declares **no snap
points**, and the solver must treat an empty skeleton as "free placement
here" and never fall through to a distant join -- ADR-009's own lesson, that
an inferred pose is what made snapping unlearnable, applies doubly to a
chair.

**9b. `support`, which ADR-009 reserved and never used.** Furniture is placed
on something, and the thing it is placed on can be removed. The connection
graph records what a piece was placed against already (`Placed::contacts`);
furniture is the first case where "the thing under it went away" has an
obvious answer, and the answer should be the smallest one that works -- it
drops, or it is refunded -- not a structural simulation.

**9c. Two things it breaks that are worth naming before play finds them**: a
build cell's merged collision mesh gains many small meshes, so the per-cell
remesh on every placement gets more expensive in exactly the cell a player is
fiddling in; and the grass baring by box (decision 1a) will clear a circle of
meadow under every stool.

### 10. Prefabs reuse all of it, and need placement design rather than lighting design

Made of the same pieces, so the BLASes, the probe volume, the navmesh, the
collision and the save diffs are already the answer. What they need is a
worldgen layer -- a pure function of (seed, cell) as trees and rocks are,
pinned by buffer because a prefab is smaller than the hash grid, its own
version bump, invariant 7 respected -- a bulk streaming path into
`Structures` that records **one** changed box per tile rather than one per
piece, and an owner flag per piece so a save holds only the differences. That
is its own ADR. **No baked lighting for untouched prefabs**: time of day,
weather, a carried torch and a knocked-out wall each invalidate a bake, and
the traced path has none of those cases.

### 11. The roof gets its plate (immediate)

Two half-space tests on the sheared plate, or a thin oriented box along the
slope. Thirteen times the volume, in the layer whose whole purpose is to say
how enclosed a room is.

### 12. The box cap is raised and reported (immediate)

48 against 80 pieces placed. Whatever the number becomes, the pass reports
when it binds, because a silent cap in this layer has now been wrong three
times out of three.

## Phases

| | What | Guard |
| --- | --- | --- |
| 0 | **BUILT.** Decisions 4, 11 and 12 on the existing box tracer: accumulate, toroidal shift, reset on a changed box, low-discrepancy turn, the roof's plate, the cap. | `--shake 90` in the report's snapshot at fixed exposure: mean \|dLuma\| at or under 1.0 against today's 7.19, and under 0.1% of pixels over 20 levels against 12.9%. `--leak-test` sealed at the floor and a doorway still raising it. Walking the unbuilt world unchanged. |
| 1 | **BUILT, except 8c.** Decision 8: event invalidation, variable tile; the overflow attenuation is deferred and why is below. | `--lights-report` with N lanterns in a hut: faces redrawn a frame goes to 0 once the room is still; a lantern in the next room contributes a measured floor here, where today it contributes in full. Slots held against lights wanted. |
| 2 | **BUILT, in part.** Decision 3's direction; the depth moments and 3a's radiance are deferred and why is below. | A still of a room with one 2 m doorway: the facing wall measurably brighter than the flanking walls, which today are equal by construction. `--leak-test` unchanged. |
| 3 | **BUILT, as far as it is wanted.** The grass moves off the box; the GI does not, and section 22 is now the line that says when it must. | The roof measurement from phase 0 repeated against the real plate. `--build-test` 18 and 21 at 0 dead-ambient pixels. Grass under a table bared by its shape, not its box. |
| 4 | **BUILT, dense rather than sparse.** Decision 5's second pitch, over a box round the camera; open question 2 is answered below. | Every air slab thicker than the pitch provably holds a probe, asserted over the test hut and a 1 m corridor. A furnished room: the floor under a table darker than the floor beside it. Cost indoors at 1440p. |
| 5 | **NOT BUILT, and measured rather than judged.** Its guard was built and run, and says the tracer would answer identically; see below for the two tests that will say when it must. | Rays from a grid of points agree with the analytic box trace over `Structures` -- two independent answers to one question, the `--particle-test` section D pattern. TLAS build ms and memory in the report. |
| 6 | **BUILT.** Decision 7: emissive pieces, with a direction, a sphere of rays and a pass of their own. | A sealed hut with one emissive piece: the interior lit, nothing outside it changed. |
| 7 | Decisions 1c and 9: windows, arches and furniture. | A window admits light measurably and is not walkable; a chair occludes the floor under it; `--build-test` for the placement mode. |
| 8 | Decision 10: prefabs, after their own ADR. | A streamed prefab interior through every test above, and one changed box per tile. |

### Phase 0, as built (2026-12-01)

Every target met, on the snapshot the report came from, and nothing else
moved:

| | before | after | the layer off |
| --- | --- | --- | --- |
| mean \|dLuma\| a frame, worst | 7.19 | **0.57** | 0.099 |
| the same, mean of seven | 4.97 | **0.35** | 0.083 |
| pixels moving over 20 levels | 12.9% | **0.016%** | 0.005% |

`--leak-test` PASS and unmoved (a sealed hut 35.3 nits against 457, 12.9x;
a doorway 58.8); `--build-test` 0 failures, its roof and tight-build
sections included; walking the unbuilt world 6.53 ms at 1440p; cracks 0.

**The one number that went the wrong way is the fill's cost, and it is
honest work.** 0.471 ms at 1440p with 80 boxes in reach, against 0.183 ms
with 24 (`--leak-test`'s own hut, told against not told) -- which is what
the pass always cost at that count, so the accumulation, the pitch and the
group filter are free and the rise is the 32 pieces the cap was dropping.
The report's own view went from mean luma 105 to 88 because those walls
occlude now.

**Two optimisations were built and measured to do almost nothing**, which
is worth more than the time they cost. A per-thread-group box mask, which
should reject 83% of groups for any one box, moved the pass 0.491 ->
0.491: a building is COMPACT, so a group either sees all eighty of its
pieces or none, and no spatial filter at this granularity can help. And
`rcp` in place of the slab test's six divisions moved it 0.491 -> 0.471,
so it is not division-bound either. The cost is simply ~100 million
ray-box tests a frame, and the levers that would move it are fewer cells
(a shorter `kBgReach`: 14 m tests every piece of a house two rooms away
where a room is 4 m, and the cell count goes as its cube), fewer cells per
frame (an interleaved update, which the accumulation now makes safe and
which decision 4's live list already anticipates), or fewer rays. Both the
mask and the `rcp` were kept: they cost nothing and the first is the right
shape once furniture makes boxes small and numerous.

### Phase 1, as built (2026-12-01)

**8a, the cache.** `Renderer::shadows_changed` takes a world box from a dig
and from `build_changed` and marks every slot whose light reaches it, so a
wall's shadow is there the frame it is built rather than within four
seconds. The 240-frame timer is still there but now also asks `world_gen_`
-- a mix of the edit store's generation, what is built, chunks meshed, the
resident count, and the tree and rock tiles -- whether anything drawn has
moved since the face was drawn. Measured, with `BIOMES_LIGHT_POLL=1` as the
A/B: 64 campfires **2.4 -> 1.2 faces a frame** (43 -> 15 chunk draws), 6.92
-> 6.81 ms and the 99th 7.88 -> 7.43; 255 campfires 2.5 -> 1.2. **The 1.2
that is left is entirely the carried torch**, which really does move: the
static fires redraw nothing at all, which is the claim this decision made.

**8b, the tile size.** 8 slots take a 512 tile, the other 64 take a 256, in
the same 144 MB atlas. The face table was already addressed by a uv rect,
so nothing in the shader knew where a tile was; what did have to learn the
tile size is the shadow BIAS, which wrote 512 twice and would have
self-shadowed a 256 tile at half the bias it needs. Measured, same binary
(`BIOMES_LIGHT_SLOTS=24`): 64 campfires **24 -> 65 shadowed for 6.30 ->
6.81 ms**, 255 campfires 24 -> 72 for 7.21 -> 8.64. About 0.012 ms a light
in a scene that dense -- and at 24 slots, 41 of those 65 fires were lighting
through the terrain.

`--leak-test` PASS and unmoved (a carried torch in a sealed chamber still
0.0967 nits); `--build-test` 0 failures; a ground-level still of a birch
wood with 16 campfires at 23:00 shows trunk shadows on the grass with no
acne on the eight lights that are on 256 tiles.

### 8c is deferred, because 8b removed the case it was written for

The guard asked for "a lantern in the next room contributes a measured
floor here, where today it contributes in full". **With 72 slots that
lantern now holds a slot and is simply shadowed**, so it contributes
nothing through the wall, correctly, and the attenuation has no subject in
any scene a player will build. What is left is a stress case -- more than
seventy-two lights in reach -- and for that the honest answer is not the
one this decision proposed:

- **The enclosure ratio is the only thing available today and it cannot
  do the job.** Scaling an unshadowed light by `min/max` of the build
  field's scalar at the light and at the receiver fixes indoor against
  outdoor exactly, and does NOTHING for two rooms of the same house,
  because both read the same 0.05. Room-to-room is the case the guard
  names, and it needs a direction, which is decision 3.
- So the attenuation waits for phase 2, where a probe's visibility
  moments answer it properly and for free.

Noted as a gap rather than silently dropped, and the cost of raising the
budget further was measured rather than assumed: a shadowed light is not
free, so the budget is a scene's worth and not the light list's.

### Phase 2, as built (2026-12-01)

**The field carries WHICH WAY the outside is.** A cell stores the share of
the outside still open, as before, and beside it the mean direction of the
rays that got out, **less what a wholly open cell would give** -- so an
unobstructed cell returns exactly zero and the world outside a building is
bit for bit what it was, and a sealed cell returns zero too, because no ray
escapes. The only cells this touches are the partly open ones, which is
what a doorway makes and what the whole decision is about. A surface then
reads `saturate(open + k * dot(m, n))`, and `build_enclosure` already took
the normal.

**It is NOT an L1 spherical harmonic, though it is the same information,
and the reason is worth keeping.** The ray set covers a CAP -- 19 degrees
below the horizon to the zenith -- and not the sphere, so a cosine-weighted
SH evaluation is undefined for a normal pointing down: it would take every
ceiling in the world to black, which is the failure this layer has already
had once (`nf_sample`'s conflated answer, 87,715 dead pixels). A modulation
of the scalar has no such end.

**Measured in `--leak-test`'s hut, with `--build-dir 0` as the A/B** -- one
point in the middle of the room, four facings, so the share that gets out
is one number and only the facing changes:

| facing | the scalar (`--build-dir 0`) | with the direction |
| --- | --- | --- |
| towards the doorway | 0.139 | **0.216** |
| across it | 0.139 | 0.143 |
| across it, the other way | 0.139 | 0.135 |
| away from it | 0.139 | **0.062** |

**1.56x what a surface facing across the opening sees, and 3.51x one facing
away**, against four identical numbers -- identical *by construction*, which
was the fault. The room metered 58.8 nits and now meters **75.2** (2.2x the
sealed room, where it was 1.7x).

**The per-wall numbers say it better than the one-point test does, and they
are why the one-point test exists.** The obvious guard -- the wall facing
the doorway against the walls flanking it -- measures something else here,
because this hut's door is in the CORNER of its -z wall, so how much of the
outside each wall sees is dominated by how far it is from the opening (the
two flanking walls read 0.160 and 0.105 for that reason alone). What the
walls do show is the correction: **the door's own wall went 0.258 -> 0.140
and the wall opposite it 0.109 -> 0.164.** Before this, the brightest wall
in the room was the one with the door in it, which is backwards -- a wall's
inner face cannot be lit by an opening in itself.

**A sealed hut went 35.3 -> 34.6 nits, and that is not noise**: the probed
points read 0.050 either way, but the inner face of a wall FACES AWAY from
the outside, and the cells at a wall-floor joint are not quite sealed. 2%
darker, in the right direction, for the right reason.

Cost: the fill 0.471 -> 0.475 ms at 1440p (the ray loop already visited
every ray; summing three floats is free), the volume 256 KB -> 1 MB.
Phase 0's noise holds -- worst |dLuma| 0.566 -> 0.630 a frame with the
share over 20 levels unchanged at 0.016%, the direction being a Monte Carlo
estimate like the scalar. `--build-test` 0 failures. The per-wall check is
part of `--leak-test`'s own verdict now, and `--build-dir 0` turns it red,
which mutation-tests it.

### What of decision 3 is NOT built

- **The depth moments.** Their job is to stop a reader on one side of a
  12 cm wall interpolating a probe on the other, and at 1 m with the
  one-cell normal bias that is not happening: `--build-test` 21 measures 0
  pixels of dead ambient on a corridor one module wide, a deck one module
  up and a post-and-beam lattice. They are the fine lattice's problem
  (phase 4), where probes sit inside furniture and a 0.25 m bias cannot
  bracket a chair.
- **3a, an escaping ray carrying what it would actually see.** Most of its
  benefit arrived anyway, because the enclosure scales the BOUNCE as well
  as the sky and both are already directional terms of the heightfield's
  at that point -- so a door-facing wall now gets the warm outdoor bounce
  in proportion. What is still missing is that the radiance is the
  heightfield's for the shaded point rather than what the ray met through
  the door, which is a difference only a window onto something unusual
  would show. It needs the heightfield's and the near field's own buffers
  bound to the fill pass, which is plumbing the fine lattice will want
  anyway.

### Phase 3, as built (2026-12-01)

**The GI did not move to the mesh, and the measurement says it should not
yet.** Every row in `pieces.json` today IS a box -- a wall, a floor, a
post, a beam and the bench -- except a roof, which is a sheared plate, and
phase 0 already gave it a pitched box that holds exactly the same wood.
Tracing triangles would therefore cost rays for an identical picture, and
when it is wanted the cheapest tracer is the TLAS of phase 5, not a
software triangle loop. So what phase 3 built instead is **the line**:

**`--build-test` section 22 asserts that a piece is still a box.** For
every row: the mesh's own volume (the divergence theorem over its
triangles, every piece's mesh being closed) against the GI box's
`8 h0 h1 h2`, and every vertex's distance outside that box. **Worst volume
0.000% off; worst vertex 0.060 m outside** (`wood_roof_2x2`, the shear
sliver). The roof's exactness is not luck and is worth keeping: **a shear
preserves volume**, so the sheared plate the mesh draws and the pitched box
the light traces enclose the same wood to the digit.

VOLUME is what catches a hole and containment cannot -- a wall with a
window has every vertex where it always was. So the day a row gains a
window, an arch or a door frame, or stops being convex (a chair), section
22 goes red and the rest of decision 1 has to be built. Nobody has to
remember.

**The grass did move, and it was over-baring twice over.** `column_span`
marked every column inside the piece's WORLD-AXIS box, inflated to
`kVoxelInflate` for a lattice it is not feeding. Measured on a 2 m wall at
45 degrees (`BIOMES_GRASS_BOX=1` is the A/B): **16 columns bared, the
furthest 1.06 m off the wall's line -- now 10, the furthest 0.35 m**,
against a geometric bound of 0.41 (the piece's half thickness plus half a
column's diagonal, which is the furthest a square that really overlaps it
can have its centre). Section 19's deck leaves 13926 blades where it left
13871. It is the right primitive for furniture, whose legs are a tenth of
their box.

**The guard lied in both directions first, which is the lesson.** 22b
wrote the wall's length axis as `(cos, sin)` where a quaternion about +y
maps the piece's x to `(cos, 0, -sin)` in this right-handed frame, so a
column at the far END of the wall read as a metre off its SIDE and the
check was red whatever the code did -- a guard that fails for its own
reason tells you nothing in either configuration. It asks `boxes_near` for
the axis now. **A guard should ask the engine for a convention, not
restate it.**

`--leak-test` PASS and phase 2's numbers unmoved; `--build-test` 0
failures.

### Phase 4, as built (2026-12-01)

**The measurement came first and it changed the design.** `--leak-test` now
compares the field's EXACT answer at a shaded point against the same answer
sampled on a lattice, over 384 points on the room's own surfaces, off one
ray set in one frame, so nothing but the lattice differs:

| | mean error | of the answer | worst |
| --- | --- | --- | --- |
| 1.00 m pitch | 0.0702 | **54.0%** | 0.3101 |
| 0.50 m pitch | 0.0262 | **20.1%** | 0.1523 |
| 1.00 m pitch, 0.50 m bias | 0.0671 | 51.6% | 0.3188 |

The enclosure averages 0.130 there, so **a 1 m lattice was wrong by half the
answer** -- far more than the "much like the 1 m one does now" this phase was
expected to be. And the third row kills the cheap fix: shrinking the NORMAL
BIAS alone, from a whole cell to half, leaves it at 51.6%. **The bias is two
points of the fifty-four and the trilinear sampling is the rest.** The pitch
is the only lever.

**Open question 2 is answered: DENSE, not sparse.** A second volume of
32 x 24 x 32 cells at 0.5 m -- 16 x 12 x 16 m round the camera -- faded into
the coarse one over its own last 2 m, both being estimates of the same
smooth function. The ADR worried that a camera-centred box "fails the moment
a player builds a long house"; it does not fail, it degrades, and what is
past 8 m is small on the screen. A sparse per-build-cell allocation would
have bought coverage nobody can see for an allocator, an invalidation rule
and a reader that walks a page table.

The two SRVs are ADJACENT in the heap, so the three lit tables that already
declared t51 reach t52 by changing a count rather than their shape -- one
line each in the terrain's, the trees' and the ground cover's root
signatures.

**Measured** (`--no-build-fine` is the A/B): a sealed hut **34.6 -> 26.8
nits**, 13.2x the untold room becoming **17.0x**, and the residual it keeps
above the floor **2.6 -> 0.9 points** of the 5.0% floor -- a 65% cut,
tracking the 54% -> 20% exactly. A doorway 75.2 -> 61.3 nits: a sharper
falloff, less of the door's light smeared across the room.

**Cost: +0.42 ms at 1440p with 80 pieces in reach** (the fill 0.475 ->
0.899), and the shape of that cost is the surprise: 3,072 cells cost
0.344 ms and 24,576 cost 0.424, so the size was chosen by what a room needs
rather than by a budget -- and the hut's numbers are identical with the box
at 24 m, so the larger one buys nothing.

**This section first read that as a FIXED per-pass charge. It is not, and
A2 below has the measurement that says so**: the pass is under-occupied at
this size. The conclusion about the box stands; the reason does not, and
the reason is what three optimisations were judged against.

**An interleaved update was built and measured to do nothing, twice**, which
is worth more than the time it cost. Spreading the cells over frames is safe
now that the volume accumulates, so it should have halved the fine level:
alternate CELLS bought 0.850 -> 0.874 ms, because a wave with any active
lane runs the ray loop anyway; alternate thread GROUPS skip properly and
bought 0.899. Both halve the groups of a pass that is already starved of
them, which is why neither moved -- see A2.

### Phase 5 is not built, and the number says so

The phase's own guard was built first, as it would have had to be anyway:
**the same thirty-two rays, from the same points, against the pieces'
oriented SHAPES and against their drawn TRIANGLES** -- two independent
answers to one question, the `--particle-test` section D pattern, and it
needs no DXR to run. `--build-test` section 23 puts one of each piece kind
down, each at its own yaw, and traces a grid of 1,121 points round them
both ways:

> the pieces' shapes and their 60 drawn triangles agree: **mean 0.0004 of
> the share open, worst 0.0625** -- where one ray in thirty-two is 0.0312

**The mean disagreement is a eightieth of a single ray.** The worst is
exactly two rays, at a handful of points, and it is the roof's sheared ends
-- the same 6 cm sliver section 22 measures. So **tracing the real geometry
would answer identically**, and the TLAS would buy nothing but its own
upkeep.

Three measurements now stand against building it today, and together they
are the whole case:

1. **Accuracy**: the mesh and the box give the same answer (section 23,
   0.0004).
2. **Cost**: the rays are not what the layer spends AT THIS SIZE. Phase 4
   measured 3,072 cells at 0.344 ms and 24,576 at 0.424, and A2 shows why
   -- the pass cannot fill the machine until about 1,300 thread groups, so
   a faster tracer attacks a cost that is currently hidden by idling.
   Note the shape of that argument: it weakens as the traced set grows,
   and A2's linear region is where phase 5's revival condition lives.
3. **Risk**: `rt-last` was removed for ~1.2 ms, 300-600 MB and per-frame
   BLAS upkeep, and nothing about that has changed.

**What flips it, now automatic rather than a judgement call.** Section 22
goes red the day a row gains a hole or stops being convex -- then the box is
no longer the shape. Section 23 goes red the day the light can tell the two
apart. And the cost argument flips on arithmetic that furniture supplies:
this measurement traced 60 triangles, where a furnished room is hundreds a
piece rather than twelve, and 32 rays against a few hundred triangles per
cell over twenty-five thousand cells is where hardware traversal earns its
place. Everything else in decision 6 -- a BLAS per piece type from
`hull_triangles`, the bubble TLAS, the hybrid with the near field's terrain
march, the DXC path and the fallback -- is written and waiting; none of it
is built, because none of it would change a pixel.

### Phase 6, as built (2026-12-02)

`--leak-test` builds the sealed hut it has always built, puts one
`mushroom_lamp` on the inside of its +z wall and takes it away again
before the doorway is opened, so nothing downstream of it moves. **The
control is the lamp itself**: `--no-build-emit` leaves the panel placed,
drawn and glowing and tells the room nothing, so the only thing that
differs between the two readings is the light it sheds.

| | |
| --- | --- |
| the sealed room at 23:00, lamp lit | **0.115 nits** |
| the same, its light not told | 0.00101 nits -- the display's own floor |
| the same by day | 29.3 nits, against 26.8 with no lamp in it |
| out along the panel's normal | 78.8 / 31.5 lux at 0.5 and 1 m |
| two metres outside the wall it hangs on | **0 lux, exactly** |

**A hundred and fourteen times**, and the outside reading is the half
that matters: not "small" but every one of the thirty-two rays blocked,
which is a statement a nit count cannot make. The daylight row is printed
because it is the right answer and should be seen to be true -- a sealed
shed is already at its floor of 5% of a daylit world, which is a dim but
usable room, and a lamp that doubled THAT would be a floodlight.

**What the direction buys, over 384 points on the room's own surfaces,
against the cosine-weighted answer (15.8 lux mean): a mean radiance alone
is out by 9.4 lux (59%), with the direction by 1.1 (7%).** Both are read
at the same point off one ray set, so the only thing that differs is the
payload. That measurement is what built 7b; the paragraph that argued for
leaving it out is kept in `build_gi.h`, because the argument is true as
far as it goes and it is not worth what it leaves out.

**Cost at 2560 x 1440, standing in the lit room**, which is the worst case
by construction: **7.76 ms a frame with the lamp, 7.68 with the pass
running and nothing reading it, 7.38 with the lamp taken away** -- so
0.30 ms is the pass and 0.08 the four extra volume fetches a pixel. With
nothing in reach that emits, the gain is 0, no pass is dispatched and the
reader returns on one compare: the unbuilt world walks in 6.57 / 6.59 ms
against 6.58 / 6.62 before, and the sealed hut's own `told` row is 7.36
against 7.38.

**An interleaved update was measured to do nothing, for the third time in
this layer.** Letting cells with no emitter on any ray out of the
occlusion loop early is real and took one lamp from +0.88 ms to +0.56;
skipping three thread groups in four on top of that bought 0.30 against
0.30. The fill learned the same twice. **The cost of this layer is not the
ray work** -- which was then written down as a fixed per-pass charge three
times over, and is really an occupancy problem. A2 below.

### Part A, as measured (2026-12-02)

Two prerequisites from the lighting work order that amends this ADR. They
are written here rather than there because both are measurements OF THIS
LAYER; what they are prerequisites FOR belongs to ADR-011.

#### A1. The escape left after the first piece, and pieces overlap on purpose

`cs_build_field` steps a cell centre out of a piece that holds it, so the
cell does not read as sealed and drag the surface above it dark through the
trilinear fetch. It stopped at the first such piece -- and ADR-009 asserts
that a wall driven THROUGH a wall is ALLOWED (a zero-thickness skeleton
makes every ordinary join interpenetrate), while players intersect pieces
decoratively besides. Where two pieces overlap, the escaped point can land
inside the second, every ray hits it, and the point reads sealed: exactly
the failure the escape exists to prevent, at every deliberate intersection.

**`--build-test` 21e is the test, and it was written first and watched go
red.** Two 2 m walls crossed at their centres on open meadow, and the
reading is the CPU's own exact answer at three heights up the crossing
column:

| | share of the outside open |
| --- | --- |
| a point inside BOTH walls, one escape pass | **0.050** -- the floor a sealed room keeps |
| the same, three passes | **0.317** |
| the same point with only one of the two walls there | 0.555 |

**The assertion the work order asked for cannot fire, and that is worth
recording rather than quietly substituting.** It asked for 0 dead-ambient
pixels, as sections 21a--c assert. The enclosure has a FLOOR -- a sealed
room keeps 5% of the open sky, deliberately -- so a point that reads sealed
is dark and is never EXACTLY zero, and the pixel counter reads 0 however
broken the escape is. 21e counts it anyway, because a worse variant would
reach zero, but the measurement is the scalar.

The fix is `BG_ESCAPE_PASSES` (3) and one shared `bg_escape_box` in
`build_gi.h`, where there had been four copies of the loop -- two in the
shader (the fill and the emissive pass) and two in the CPU mirror. The
outer loop stops the moment nothing moves, so a point inside nothing pays
one sweep as before. Two passes are enough for the crossing that prompted
it, because the two escapes are along the two walls' own normals and those
are square to each other; three clears a wall, a floor and a post meeting
at one lattice point.

**It changes nothing else**, which is the other half of the result:
`--leak-test` sealed 0.00101 nits and the hut 26.9 against 458 (17.0x), the
lamp 0.115 nits and 0 lux outside its wall, `--build-test` and
`--craft-test` 0 failures, cracks 0, the hut snapshot's `--shake` worst
frame 0.752 against 0.751 with `BG_ESCAPE_PASSES` put back to 1, and
walking the unbuilt world 6.56 / 6.60 ms against 6.57 / 6.59. The hut's own
pieces meet at joins; a lattice point inside two of them at once is what a
player makes and what no test had built.

#### A2. The fill is UNDER-OCCUPIED, not fixed-cost

Phase 4 measured 3,072 cells at 0.344 ms and 24,576 at 0.424 -- eight times
the work for 23% more time -- and concluded that the cost was fixed per
pass. Three optimisations were then judged against that reading and all
three "bought nothing": alternate cells, alternate thread groups, and the
same again in phase 6's emissive pass.

**The reading was wrong, and the experiment that says so holds the BOX
constant and shrinks the cell**, so every cell added does the same work as
the ones already there. Phase 4 varied the dimensions at a fixed 0.5 m,
which grows the box as well, and the cells it added were mostly empty --
the confound that produced the conclusion. `--gpu-profile` now times the
two levels apart (`build field (coarse)` / `build field (fine)`), and each
configuration was built as its own binary and the five run ROUND ROBIN,
four passes each, because a sequential sweep measured the shipping
configuration at 0.687 ms and then at 1.285 in the same run -- building
heats this machine enough to double a pass, and interleaved runs repeat to
within 0.01 ms.

The hut snapshot (`build/snapshots/20261201-200702`, 80 pieces) at
2560 x 1440, the fine fill alone, median of four:

| cells | thread groups | box | fine fill | frame |
| --- | --- | --- | --- | --- |
| 3,072 (1.00 m) | 48 | 16 x 12 x 16 m | **0.326 ms** | 5.84 ms |
| 24,576 (0.50 m, ships) | 384 | 16 x 12 x 16 m | **0.405** | 5.93 |
| 82,944 (0.33 m) | 1,296 | 16 x 12 x 16 m | **0.865** | 6.44 |
| 196,608 (0.25 m) | 3,072 | 16 x 12 x 16 m | **1.681** | 7.31 |
| 196,608 (0.50 m) | 3,072 | 32 x 24 x 32 m | 1.273 | 6.86 |

**The hypothesis holds, with a knee.** Eight times the cells costs 24% more
time; sixty-four times costs 5.2x. Over the top two points the pass is
linear at 7.2 ns a cell with a 0.27 ms intercept, and the step from 3,072
to 24,576 runs at half that marginal rate -- so about half the work added
there was hidden, and above roughly 1,300 thread groups none of it is.

**It is not dispatch overhead**, which is the alternative reading and is
ruled out: with nothing built there is no dispatch at all (0.001 ms), and
0.326 ms is far too much for a dispatch besides. It is 48 thread groups,
each thread walking up to 128 boxes out of a constant buffer in series,
with nothing else resident to hide the loop. The last row is the control
for "are empty cells free": the same 196,608 cells over eight times the
volume cost 1.273 rather than 1.681, so emptier cells ARE cheaper -- but
only somewhat, because `kBgReach` is 14 m and a 32 m box round an 80-piece
hut leaves few groups with nothing in range.

**What this changes.** The three interleaves were correct observations with
the wrong explanation, and none of them is evidence that the work is free:
they halved the groups of a pass that was already starved of them. What to
attack is occupancy -- fewer, fatter passes, or the occluder test folded
into a pass that already fills the machine. For the merge the work order
proposes, the ~0.9 ms the two fills cost today is largely idle time rather
than work that has to be redone somewhere else, and the near field's live
pass traces 1,340 probes a frame on this snapshot for ~0.10 ms, so it is
the pass with waves to spare.

**Not tested: the per-thread-group box mask with more pieces.** The work
order predicts it would start to pay once structural pieces are spread over
more rooms, where phase 4 measured it at 0.491 -> 0.491 ms on a building
compact enough that a group sees all 80 pieces or none. That needs a
structure several rooms across, which nothing builds yet.

#### A3. A distance transform over the occupancy: affordable, and it does not do what it was wanted for

Built as a jump flood (Rong and Tan 2006) over the near field's existing
128 x 64 x 128 occupancy, behind `BIOMES_NF_DIST=<first jump>` and not
shipped: nine dispatches, two R32_UINT seed volumes and an R32_FLOAT
answer, 10 MB, allocated only when asked. `BIOMES_NF_SPHERE` then makes
`nf_march` step by it instead of by its fixed 0.5 / 2.0 m.

**The volume is toroidal in INDEX space and not in the world** -- index i
holds world voxel i + kN, so two index-adjacent voxels at the seam are
128 m apart on the ground -- so the flood works in coordinates relative to
the origin, where the seam is the box's own face, and wraps only to touch
memory. A seed is a relative coordinate in 20 bits.

**What it costs**, the hut snapshot at 2560 x 1440, the pass timed alone:

| first jump | steps | whole volume | a 40-voxel slab | a 16-voxel slab |
| --- | --- | --- | --- | --- |
| 64 | 7 | **0.462 ms** | | |
| 16 | 5 | **0.388** | 0.140 | 0.061 |
| 4 | 3 | **0.263** | | 0.043 |

About 0.049 ms a jump step and 0.12 ms for the seeding and the resolve.
Unlike the build field's fills (A2) this pass is well occupied -- 16,384
thread groups -- so it scales with the dispatch, which is why the slabs
cost what their share says they should.

**The incremental question answers itself, and the answer is better than
the question assumed.** The occupancy only changes on a frame that FILLED
BLOCKS, and the engine already knows which frames those are, so a re-flood
belongs in the same `if` and a still camera pays nothing at all. Measured
(`--walk 20`): **106 of 2,962 frames filled blocks**, 4,736 blocks over
117 m -- **3.6%**. That is 0.462 x 0.036 = **0.017 ms a frame amortised**,
with a 0.46 ms spike on the frames that run it, 7% of a 6.5 ms frame. The
arithmetic for faster travel: the budget is 48 blocks a frame and a face of
the volume is 128 blocks, so crossing one 8 m boundary costs 2.7 fill
frames -- 3.4% at a walk (measured 3.6%), ~17% at 30 m/s, ~34% at 60 m/s,
so 0.08 and 0.16 ms amortised. **No incremental transform is needed at
those numbers**, and if one ever is, the slab row prices it: the 8-voxel
scroll plus a 16-voxel halo either side for a 16 m cap is the 40-voxel
slab, 0.140 ms.

**So D1 is affordable. But the reason A3 gave for wanting it is not
there.** The work order's premise was that `nf_march` takes up to 128
fixed 1 m steps where sphere tracing would take 10-20. Measured in a dug
ramp tunnel at the spawn, play's schedule, the live trace alone:

| | live trace | the picture |
| --- | --- | --- |
| the fixed step, as it ships | **0.086 ms** | -- |
| sphere tracing the same rays | **0.102 ms** | mean luma 4.709 -> 4.777, 0.068% of pixels over 2 levels |

**Sphere tracing is 19% SLOWER and draws the same picture.** Two reasons,
and both were already in the engine: the march does not take fixed 1 m
steps -- it strides 2.0 m through any empty 4 m cell off mip 2 and only
falls to 0.5 m near geometry -- so the saving is confined to semi-open
space; and the distance read swaps a mip-2 sample that is already hot for
a cold 4 MB volume of its own.

**A trap worth keeping.** Letting the distance field be the occupancy test
as well -- rock is a voxel at distance zero -- saves the other fetch and
LEAKS: the trilinear occupancy crosses 0.5 half a voxel before the rock
voxel's centre, so a ray grazing a wall never enters a rock voxel and
escapes where it should have hit. The tunnel came out **48% brighter**
(mean luma 4.69 -> 6.95, 37% of pixels moved) -- and it was still slower
than the fixed step, which is what says the cost is not the fetch count.

**What that leaves for part D.** D2's case was never really speed -- it is
that one ray returns a bit worth a thirty-second of the sky, and a cone
returns a soft value -- and that case is untouched. What changes is the
bill: the cone has to be PAID for rather than recovered, at roughly the
+0.016 ms the sphere step cost plus the transform's 0.017 ms amortised, so
about 0.04 ms a frame for the pair. Against a 6.5 ms frame that is still
small, and it should be argued on the noise it removes, with the figure
named rather than assumed to be free.

**The instrument had a hole in it, found on the way.** The two passes that
actually march (`cs_nf_probe_live`, `cs_nf_coarse_live`) had no profile
mark after them, so `--gpu-profile` charged their time to whatever ran
next and the near field's own cost read as 0.001 ms. `near field: live
trace` is that mark; every number above is from it.

Guards with the experiment off: `--build-test` and `--craft-test` 0
failures, both `--leak-test` verdicts PASS at 0.00101 and 26.9 nits
unmoved, walking 6.60 / 6.57 ms.

**Phase 0 is the noise, phase 1 is the feature, and neither needs a decision
about ray tracing.** Phases 2--4 are where the room starts to read as a room.
Phase 5 is the one that is most fun to argue about and the one that changes
the picture least on its own.

## Risks

- **The fine lattice is the real engineering**, and it is an allocation and
  placement problem, not a tracing one. Got wrong, phase 5 inherits a volume
  that cannot show what it traces.
- **Probes inside furniture.** Two precedents, still the nastiest part.
- **Per-cell remesh cost with furniture** (9c), in the cell the player is
  actively building in.
- **Hit shading, not traversal, is the likely cost** -- a cascade lookup and a
  cluster of local-light shadow taps per hit. It can be measured in phase 2,
  in the existing pass, with no DXR involved, and it should be.
- **Indoor cost is not bounded by the screen.** Nothing here early-outs when
  the player is inside; the budget has to hold at 100% coverage, and the live
  list is what holds it.
- **Probe GI is low frequency however exact its rays.** This is not the
  per-pixel look of a path tracer and is not meant to be. Contact detail
  stays with contact shadows and GTAO.
- **`rt-last`'s lesson**: what decided the removal of the last ray-tracing
  tier was per-frame BLAS upkeep for dynamic things. Keeping the TLAS to
  static pieces is the whole discipline; the first creature or particle added
  to it repeats the mistake.

## Alternatives considered

| Option | Verdict |
| --- | --- |
| **Screen tiles and screen-space radiance probes** (the earlier draft's decisions 1 and 5) | **Rejected.** Leak-free by construction, which is its real argument, but view-dependent where the player stands still and looks; it smears across the furniture that is being added; it brings a seam at doorways and disocclusion noise at exactly the gesture a player repeats; and it is a new kind of thing beside four world-anchored contributors that already compose. The current field does not leak either -- it interpolates a smooth scalar with a normal bias, not occupancy -- so the leak argument buys less here than it would elsewhere. |
| Keep the scalar and tune it | Rejected. Tuning cannot add a direction, and the complaint is a direction. |
| Finer near field (0.5 m everywhere) | Rejected, as before: 8x the volume, fill and probe work everywhere for a problem that exists in buildings. The sparse per-build-cell level is the same idea paid for only where it is used. |
| Thicker voxelisation of pieces | Rejected, measured twice: a whole cell of inflation takes a 12 cm floor to 0.56 m above itself and fills the room. |
| Per-pixel ray-traced GI (1 spp, ReSTIR) | Rejected. The cost is already measured as too high here and it needs a full denoiser. |
| Full-scene ray tracing (terrain and trees in the BLAS) | Rejected. That was `rt-last`, removed for ~1.2 ms and 300--600 MB. |
| Baked lighting for prefabs | Rejected. Invalidated by time of day, weather, a torch and destruction. |
| Analytic oriented-box tracing only, no hardware | **Not an alternative -- it is the incumbent**, and it is decision 6's first tracer. It is exact and cheap for boxes, and it is finished the day a piece has a hole in it. |

## Open questions

1. **Fine pitch**: 0.5 m or 0.25 m inside build cells, and does it adapt with
   the room's own size or stay a constant per level?
2. **Where the fine volume lives**: a sparse per-build-cell allocation, or one
   dense volume at the fine pitch over a much smaller box round the player?
   The second is far simpler and fails the moment a player builds a long
   house.
3. **A piece's albedo at a hit**: the grain's own mean (`build.hlsl`'s
   `grain_look`), or a per-piece material once ADR-009 decision 11b gives
   pieces materials? The second is better and does not exist. (Still open:
   phase 6 gives a ray what an EMITTER radiates and still nothing for what
   an ordinary piece bounces -- a wall in a lit room reflects none of that
   light back into it.)
4. **Does the coarse 1 m level survive at all** once the fine one exists, or
   does a point outside a build cell simply take the heightfield and the near
   field as it did before buildings?
5. **Pass order**: can the probe update run before the lit scene draws, or
   does the scene read last frame's volume? Accumulation makes a frame of lag
   almost free, which is an argument for not caring.
6. **Characters and creatures**: left out of the TLAS and out of the probe
   trace, with GTAO covering them. Revisit only if someone standing in a
   doorway visibly fails to darken a room.
7. **Windows as emitters**: is a window a hole the rays pass through, or a
   piece with an emissive face standing for the daylight behind it? The first
   is honest, the second is cheap and stable, and they disagree most at dawn
   and dusk.
