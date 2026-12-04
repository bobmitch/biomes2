# ADR-011: One probe system, and what it is allowed to trace

Status: **SUPERSEDED by `docs/adr-012-building-surface-cache.md`**,
2026-12-03. Phases 1 to 4 were built, shipped, measured for a day and
then deleted; tag `indoor-probe-last` has them at their best. Nothing
below is in the engine except what the near field does for TERRAIN, which
was never part of this ADR's change and is untouched.

**WHAT IT TAUGHT.** The sections dated 2026-12-03 below are the record and
are worth reading in full; the short version:

- **A probe lattice coarser than its occluders cannot be rescued by better
  estimators, only masked.** Four rounds of textbook DDGI mitigation in one
  day -- a visibility term, conservative depth moments, filtered depth maps
  -- each bought a factor and surfaced the next artefact. The hut went
  52.6x to 145.5x and the picture stayed wrong.
- **The guard is a SUBJECT, not a case.** `--leak-test`'s only building was
  a 4 m hut metered from its own middle, so every surface this ADR ever
  measured sat inside the fine cascade's box. Decision 9's "already-dim
  term" was wrong because of that and nothing else.
- **A camera-centred structure makes a world-space artefact look like a
  screen-space one.** A player found the cascade's box by walking at a
  wall and watching it darken; three headless instruments had ruled out
  everything except it, and could not see it, because the test room was
  smaller than the box.
- **Ratios are not the picture.** 145x darker than untold, and still
  "far far far from what we need". The complaint was a seam, a pattern and
  a moving boundary -- artefacts of a lattice, not errors of energy.
- **Two changes that measured as no-ops were not** (the cascade's "true
  with zeros", and `built = 1` wherever it answered): identical to the
  digit on a room, 2,340 pixels of exactly-zero ambient in an open
  lattice of posts and beams. A room is the kindest shape this layer can
  be given.
- **A bin lying about its mean**, and the general lesson under it: any
  filtered depth statistic over a discontinuity reports the middle of two
  truths. The conservative mean that fixed it is reusable anywhere a
  variance-based visibility test is used.
- Decision 10's threshold for reviving hardware RT WAS met -- the analytic
  loop became throughput-bound -- and ADR-012 takes it up, for the ray
  budget and not for the picture.

**WHAT IT COULD NOT DO:** express a 0.12 m wall in a 0.5 m cascade or a
2 m probe lattice, and the box that carried the 0.5 m level walked with
the camera.

The original status follows.

Status (historical): **phases 1 to 4 BUILT and shipping**, 2026-12-03 (written
2026-12-02). Written after ADR-010's part A, from what
those measurements said rather than from the plan that asked for them. It
amends ADR-010 -- retiring three of its decisions and absorbing two -- and
it does not revert anything ADR-010 built.

Read `docs/adr-010-indoor-light.md` first, including its "Part A, as
measured" section, which is where every number below that is not re-derived
here comes from.

## Context

### Five systems answer one question, and one of them is the odd one out

A shaded point asks how much of the world's light reaches it, and today
five things answer:

| | what it knows | how it answers |
| --- | --- | --- |
| heightfield GI | the terrain round a point, 2.5D, 256 m | an L1 harmonic and a visibility harmonic |
| canopy map | crowns as optical depth | attenuates the sky term |
| sky access | how far air is from the open sky | gates and scales an escaping ray |
| near field | the terrain's own geometry, 1 m, 128 m | probes that MARCH and whose hits return RADIANCE |
| build field | the player's pieces as oriented boxes | cells whose rays return ONE BIT, and a mean direction |

The first four were designed together and hand off to each other: a near
field ray that leaves the volume takes the heightfield's radiance in its
own direction, thinned by the canopy and scaled by the sky access. The
build field is the one that was bolted on, and it shows in three ways. It
has a volume of its own, an accumulation of its own and a reader of its
own. Its hits carry no light, so a sunlit floor warms nothing and a wall
opposite a doorway takes no colour from what is outside. And it duplicates
the question the near field already answers, at a different pitch, with a
different payload, for a different kind of geometry.

### What part A measured, and what each measurement changed

**A1** fixed a real bug -- the escape left after the first piece and pieces
overlap on purpose -- and is already in. It matters here only because it
shows the shape of the risk: the build field's cells live in a lattice and
the pieces do not, and every place those two meet has needed a rule.

**A2 overturned the cost story this layer had told three times.** The fills
are not fixed-cost; they are under-occupied. Holding the box constant and
shrinking the cell, the fine fill goes 0.326 / 0.405 / 0.865 / 1.681 ms
over 3,072 / 24,576 / 82,944 / 196,608 cells -- nearly flat to the shipping
size and then linear at 7.2 ns a cell, with the knee around 1,300 thread
groups. **That headroom belongs to the pass being deleted, not to the pass
that would inherit its work**, and the plan that asked for A2 read it the
other way round. The near field's live trace runs 1,340 thread groups on
the hut snapshot, which is AT the knee, so box tests moved into it are
paid for rather than hidden.

**A3 removed part D's speed argument.** A distance transform over the
occupancy is affordable -- 0.462 ms for the whole volume, on the 3.6% of
frames that fill blocks, so 0.017 ms amortised -- but sphere tracing the
march with it is 19% slower for the same picture, because the march
already strides 2 m through empty 4 m cells. Cones are a quality purchase
at a named price, not a free consequence of a faster tracer.

### The two systems, side by side, on a built scene

The hut snapshot (80 pieces) at 2560 x 1440, play's schedule, each pass
timed alone:

| | cost | rays | per ray |
| --- | --- | --- | --- |
| build field, coarse (131,072 cells of 1 m, group-filtered) | **0.502 ms** | 32 a cell | -- |
| build field, fine (24,576 cells of 0.5 m) | **0.403 ms** | 786,432 | 0.51 ns |
| near field, live trace (1,340 probes under cover) | **0.103 ms** | 85,760 | 1.2 ns |
| near field, the rest (coarse, classify, lists) | 0.026 ms | | |

**The building's half is 88% of what the two cost together**, and a
marching ray costs about 2.4x a box-testing one. Both halves of that
matter below.

### What the owner's requirements rule out

Stated as corrections to ADR-010 and treated here as given:

1. **A window is never a hole cut in a wall.** It is the absence of a wall
   piece, or a piece of its own with transparency. Pieces are never
   subtracted from one another, so no CSG framing.
2. **Glass is EMPTY SPACE to the lighting.** Tint is presentation.
3. **Pieces intersect on purpose** (ADR-009 asserts a wall through a wall
   is allowed, and players decorate with it).
4. **Furniture and props arrive as AUTHORED TEXTURED MESHES**, not as
   declared shapes.
5. **A structural piece with a hole is declared with PARTS**, because it is
   a declared shape rather than authored art.

Requirement 4 is the one that decides the architecture. Any plan that
needs every placed object in an acceleration structure has to process
authored art, and the three ways to do that -- convex decomposition, baked
SDFs, occlusion fields -- are each a pipeline with its own failure modes.
The alternative is not to put authored art in at all.

## The shape

Three tiers, and only the middle one approximates anything.

| term | source | geometry it sees |
| --- | --- | --- |
| direct light | shadow maps: the cascades, the 72-slot light atlas | everything, always exact |
| indirect / bounce | **one probe system** | **declared occluders only** |
| contact detail | GTAO, contact shadows, and the blade's own root shade | everything, at pixel scale |

## Decisions

### 1. A piece declares whether it occludes the GI, and the tag is DERIVED

`occludes` per row in `pieces.json`, computed from the piece's largest
blocking cross-section against the fine cascade's pitch, with a per-row
override.

**It is not an approximation to leave a vase out.** A prop smaller than the
cascade pitch is unrepresentable in the field: a 0.3 m vase in a 0.5 m
lattice contributes less than one probe of information, and no trilinear
fetch can carry its shadow however exactly the ray was traced. Tracing it
would be computing something the consumer cannot receive. ADR-010 already
says this as a disclaimer; this makes it data.

**Derived, not hand-set**, because a silent cap or a missing flag has been
wrong in this layer three times out of three -- `BG_BOXES` 48 against 80
pieces placed, `kMaxPerBurst` 64 clamping a row without saying so, and the
join cap. Forty hand-written bools is forty chances at the same thing.
Derived, it also self-corrects if the pitch ever changes, and a wardrobe
cannot be mis-tagged by omission.

**Calibrated below a table**, which is where the real gap is: a table top
0.75 m up shading a square metre of floor is past the contact shadow's
0.5 m march and marginal for a half-resolution GTAO radius, so below a
table only the probes can do it. About 1 m^2 of blocking cross-section
occludes; a chair's 0.25 m^2 does not, its seat being 0.45 m up and inside
contact-shadow range; a vase's 0.02 m^2 obviously does not.

**The override is for light paths, not for size.** A small object standing
in a doorway or a window blocks far more light than its size implies and no
size rule catches it. Rare, and the override covers it.

**Two things to measure once rather than discover**: the discontinuity at
the threshold (two similar tables either side of the line will light
differently -- a softer cliff than the 1 m / 2 m doorway one, because GTAO
and contact shadows pick up what drops below it, but this layer has
produced three cliffs), and whether the derivation ever disagrees with what
a person would have tagged.

### 2. `occludes_light: false` is a separate bit, and it is what a window is

Glass transmits 0.85--0.90 of visible light, so treating a pane as a hole
is a 10--15% error where phase 4 measured the 0.5 m lattice itself at 20%
and the 1 m lattice at 54%. It is smaller than the error already
underneath it, and it costs one bit.

**One bit, not a glass special case**: the same bit serves a railing, a
lattice, a grate, an open frame and a balustrade, and a shutter is the bit
flipped at run time. With decision 1 it collapses both kinds of window --
an absent module, and a glazed piece -- into one case for the lighting, and
settles ADR-010's open question 7: a window is a hole, not an emissive
stand-in.

A piece with `occludes_light: false` still collides, still takes damage,
still draws, and still feeds the navmesh. Only the GI is told to ignore it.

### 3. A structural piece with a hole is declared with PARTS

`shape.parts`: an arch is two jambs and a spandrel, a door frame two jambs
and a lintel, a window frame four. The analytic loop tests the parts.

This is the one place the convex-parts idea survives, and it is the place
where declaring parts is natural -- the piece is already a shape and its
numbers (ADR-009 decision 1b), so parts are more numbers and not a
pipeline. It also keeps `--build-test` 22 meaningful **per part**: the
assertion becomes "every part is the box it reports", which stays true of
an arch where it would have gone red.

### 4. Authored art never enters the GI

Furniture and props get tiers 1 and 3: shadow maps, GTAO, contact shadows,
and whatever ADR-011 part C buys. They get no probe ray.

**So: no convex decomposition, no V-HACD, no baked SDFs, no occlusion
fields, no TLAS.** All four were answers to "how do we get furniture into
the GI", and the answer is that furniture does not go into the GI. Authored
meshes still reach physics and the navmesh through `hull_triangles`, as
they already would.

**This retires ADR-010 decision 1** ("A piece is a MESH, everywhere. The
box retires as a lighting primitive"), which phase 3 did not implement and
section 23 then measured as unnecessary: the shapes and the drawn triangles
agree to a mean of 0.0004 of the share open, where one ray in thirty-two is
0.0312. The box did not retire; the decision does.

### 5. A probe ray that meets a piece returns RADIANCE, not a bit

The box test gives an exact point and an exact normal, which is better
behaved than a terrain hit -- that gets a bisection and an occupancy
gradient. So a piece hit is lit exactly as `nf_hit` lights a terrain hit:
the sun through one cascade tap, the frame's local lights with their own
shadow taps, and the neighbouring probes, times albedo over pi, one further
bounce per frame through the accumulation.

Albedo is `build.hlsl`'s `grain_look` mean until ADR-009 decision 11b gives
pieces materials. That is ADR-010's open question 3 and it stays open; what
closes is the worse half of it, which is that a lit wall currently reflects
*nothing* back into its own room.

This is what makes the merge worth doing rather than tidy: a sunlit floor
warms the ceiling, a wall opposite a doorway takes the colour of what is
outside, and a lamp's light pools and spreads instead of stopping at the
first surface.

### 6. The occluders move into `nf_march`, and the build field is deleted

Not "unify four systems" -- the framing matters because it is much smaller
than that. `near_field.hlsl` already has the cascades, the live list,
classify / compact / indirect dispatch, the gate, the accumulation,
per-ray radiance, hit lighting and the escape rule. `build_field.hlsl` is
one kernel with no gating and has the pieces. **The change is a piece test
inside a ray loop that already knows how to be cheap.**

It is not per step: a ray is intersected with each occluder once, giving
the nearest entry distance, and whichever comes first -- that or the
terrain hit the march finds -- wins. That is exactly what the build field
does today, moved.

**This does not reintroduce what drove pieces out of the near field on
2026-11-30.** That was voxelising pieces into the 1 m occupancy lattice,
where a 1 m doorway read sealed and a 2 m doorway read open sky -- a 72x
step for one metre of door width. Testing pieces analytically per ray has
none of that. **Pieces must not go back into the occupancy volume**, and
nothing in this ADR puts them there.

Deleted with it: `build_field.{h,cpp}`, `shaders/build_field.hlsl`, the
field path in `build_gi.h`, and the fifth contributor in `gi_diffuse` /
`gi_sky_visibility`. `build_gi.h`'s arithmetic -- the slab test, the ray
sets, the direction payload and its reconstruction, the escape -- moves
rather than goes, and stays dual-compiled, because the CPU still evaluates
the enclosure at the camera for the air (ADR-010's `cam_sky` finding).

### 7. The fine cascade is ANALYTIC ONLY, and defers the terrain to the level above

**This is the decision the measurements force and the plan did not make.**

A near-field probe marches -- up to 128 steps of occupancy sampling -- and
a build-field cell does not. The fine cascade is 24,576 probes over
16 x 12 x 16 m. Giving each of them a terrain march at 64 rays would be
1.57M marching rays where the build field does 786k analytic ones, and at
the 2.4x per-ray ratio measured above that is roughly **six times** the
cost of the thing being replaced.

So the 0.5 m cascade tests **boxes only** and takes the terrain's answer
from the 2 m level it sits inside. That is honest rather than a dodge: the
building's geometry is sub-metre and the terrain at 0.5 m is smooth, which
is the same argument the hardware-tessellation removal made about detail
below the scan's own scale. **It keeps 32 rays**, the enclosure's own
count, not the near field's 64, so its ray budget is exactly today's.

What it gains over today's build field, with no new rays: radiance at
hits, one accumulation instead of two, the sky access and the heightfield
escape on its rays, and the live list and gate deciding which of its cells
are worth touching at all -- which today's fill does not have.

### 8. The cover gate must learn about pieces, and that is where the cost will come from

Today the near field does not trace inside a building AT ALL, and nobody
has had to notice. A probe is live only if it is under cover, and cover is
the terrain's own top map -- so a probe standing inside a hut on open
meadow is above the top surface, is not under cover, and copies the
heightfield. On the hut snapshot, 1,340 probes are live and **none of them
is in the building**.

The moment pieces are traced, that gate is wrong: those probes are the
ones the whole change exists for. A probe must become live when its own
analytic enclosure is below 1, which the gathered boxes already answer
cheaply.

**So the merge's cost is not the box tests; it is the probes that start
tracing.** That is the number to measure before anything else is built,
and it is the one this ADR cannot predict from what is already known,
because it depends on how much of a volume a player's buildings occupy.

**The projection, stated so it can be wrong.** Today: 0.905 ms of fills
plus 0.103 of marching. After: the fine cascade carries its 786k analytic
rays over at about the same 0.40 ms; the coarse fill's 0.50 ms goes, its
job absorbed by the 2 m probes, which gain box tests at about 0.04 ms for
their 86k rays; and the newly-live probes inside buildings cost whatever
they cost. **A saving of about 0.45 ms if those probes are cheap, and a
loss if they are not.** Phase 1 below exists to find out before the
deletion is written.

### 9. The 2 m level inherits the building's far field, at half the pitch

The build field's coarse level is 1 m over 64 x 32 x 64 m; the near field's
fine probes are 2 m over 128 x 64 x 128 m. Absorbing one into the other
halves the pitch of the building's far field, and phase 4 measured 1 m at
54% error against the exact answer, so 2 m is worse again.

Taken deliberately: past the fine cascade's 16 m box, what is being
described is the next rooms over and the ground outside a building, where
the error is a slowly varying scale on an already-dim term, and where the
0.5 m cascade takes over as soon as the player walks in. **The guard is
that `--leak-test`'s doorway case is measured from both inside and
outside**, since the outside of a doorway is exactly where the far field
is asked a question with a sharp answer.

**AND THAT PARAGRAPH IS WRONG, measured 2026-12-03.** It assumes the 16 m
box always holds the room the player is in. A 12 x 12 m hall does not fit
in it, and the far wall of the room you are standing in is not "the next
rooms over": it is the thing you are looking at. Nor was the error "a
slowly varying scale" -- with the cascade off, a sealed hut kept **77% of
the untold room**, which is not a scale on a dim term but no occlusion at
all. Three separate faults were behind that number and all three are
fixed; "A sealed room at a ROOM's scale" below has them. What survives of
the decision is its shape -- the 2 m level does carry the far field -- and
what replaces its guard is a SUBJECT rather than a case: the hut was 4 m
across and metered from its own middle, so every surface it had ever
measured was inside the cascade. `--leak-test` builds a hall now, and
measures it from one end.

### 10. Hardware ray tracing stays cancelled, and now has a number against it

Everything the GI traces is a declared box or plate, so there is nothing
for hardware traversal to accelerate; section 23 measured shapes against
triangles at a mean of 0.0004 of the share open; and authored art is out by
construction (decision 4). `rt-last` was removed for ~1.2 ms and
300--600 MB of BLAS upkeep, and nothing about that has changed.

**What revives it, now with a threshold rather than a feeling**: section 22
or 23 going red (a structural piece gains a hole that parts cannot express,
or stops being convex), or the analytic loop becoming throughput-bound --
and A2 says where that is, at roughly 1,300 thread groups and 7.2 ns a cell
beyond it. Below the knee more occluders are nearly free; above it they are
linear, and that is the regime a hardware tracer would be arguing about.

**This retires ADR-010 decision 6** (a pluggable tracer with hardware ray
tracing as the end state). The tracer is the analytic loop, and the
pluggability bought nothing.

## What this changes in ADR-010

| ADR-010 | here |
| --- | --- |
| 1, a piece is a mesh everywhere | **retired** -- declared shapes only (decision 4) |
| 2, a world-space probe volume of its own | **absorbed** into the near field (6) |
| 3, the direction payload | kept, and required -- more so with radiance |
| 4, accumulated not re-estimated | kept; the hardest-won part of the layer |
| 5, two pitches | kept, and the fine one becomes decision 7 |
| 6, a pluggable tracer, HWRT the end state | **retired** (10) |
| 7, emissive pieces | kept, built, and natural once hits return radiance |
| 8, the light cache | untouched and orthogonal |
| 9, furniture as a placement mode | kept; its lighting work is now *none* (4) |
| 11, the roof's plate; 12, the box cap | built |

Nothing ADR-010 built is reverted. What changes is **what gets traced**
(occluders only) and **what a hit returns** (radiance, not a bit) -- both
changes to the trace, none to the volume, the accumulation, the pitch or
the light cache.

### Phase 4, as measured (2026-12-03)

Deleted: `shaders/build_field.hlsl`, `shaders/build_gi.hlsli`, both volume
levels and all six payload volumes with their histories and eighteen heap
slots, the fill and emissive passes, `gi_build` and `gi_build_emit`, and
the t51..t56 range from every lit table. `build_field.{h,cpp}` is no
longer a field: it keeps the GATHER -- which pieces are near, their
oriented boxes, their emission, whether the BG_BOXES cap bound -- and the
CPU's own evaluation of build_gi.h's arithmetic at a point, which the air
at the camera needs (`cam_sky`) and which `--build-test` and `--leak-test`
assert. That is the one amendment to decision 6: the file survives, gutted,
rather than going.

**Three things had to be built before anything could be deleted.**

**A lamp is a HIT now, not a field.** The piece list grew a fourth float4
-- what the box gives off -- and a probe ray that ends on an emitter brings
that radiance back with what it reflects. The emissive volume, its
direction payload and its separate pass are gone with it, and the
direction they stored is carried by the SH the ray lands in. Measured:
the lamp still puts 78.75 / 31.5 / 0 / 0 lux out along its normal at
0.5 / 1 / 2 / 3 m and **0 lux two metres outside its wall**, and its room
at 23:00 reads 0.115 nits against 0.00168 with its light not told.

**The reader's gate is the probes themselves.** Phase 1 found that
`hfgi_sample` asks how far under the TERRAIN a point is, so a wall inside
a hut is under nothing and the near field is never consulted; phase 2
used ADR-010's scalar as the second gate, and phase 4 has deleted it. What
replaces it costs nothing: a probe's meta word says 1 for valid and **2
for valid and piece-aware**, `nf_sample` returns the weighted share, and
the reader takes that as its gate. The gate cannot now disagree with the
answer it gates, which the two-scalar version could and did.

**And a bounding sphere, because asking the probes is not free.** The gate
above means every terrain pixel in a scene with anything built would pay
eight structured reads. One sphere round the gathered boxes, widened by
the 2 m level's own gate radius, rides in `l_build` (whose old meaning
went with the volume) and is tested in three operations first. Worth
**0.17 ms** of the terrain pass on the hut snapshot, all of it landscape
that is nowhere near the hut.

#### What it costs, round robin, every pass serialised

The hut snapshot at 2560 x 1440 on play's schedule, the whole frame with
the building lit against the same frame with `--no-build-gi`:

| | before (the build field) | after (the near field) |
| --- | --- | --- |
| the building's own passes | coarse fill 0.508, fine fill 0.413 | cascade 0.561, live trace +0.09, classify +0.04 |
| the terrain pass pays | ~0.10 (six trilinear fetches) | ~0.13 (the probes, inside the sphere) |
| **the frame, serialised** | **6.084 ms** | **6.155 ms** |

**Parity, and that is the honest answer** -- not phase 1's projected
0.43 ms saving, and not phase 3's 0.25. Two things the ledger left out
ate it: a probe READ is eight structured fetches where a volume read is
one trilinear fetch, and the cascade's hits are LIT where a build-field
cell returns a bit. What the merge buys is one system instead of two, a
room that seals on its own geometry, and a doorway worth 6.4x rather than
2.3x -- not frame time.

Two cuts were taken along the way and both are measured: the 2 m level's
gate came down from phase 1's 14 m to **6 m** (5,138 live probes to 2,306,
and the picture does not move -- the cascade carries the sixteen metres
round the camera now, so all that gate has to reach is the far field), and
the reader tries the FINER level first and skips the 2 m gather entirely
where the cascade answers in full, which inside a room is most pixels.
Together, 6.52 -> 6.155 ms.

#### The picture: unchanged, and the dial that decides it

| | before | after |
| --- | --- | --- |
| a sealed hut | 26.8 nits against 457 (17.0x) | **29.2 (15.6x)** |
| with a 2 x 4 m doorway | 61.2 (2.3x the sealed room) | **63 (2.2x)** |
| the natural sealed chamber | 0.00101 | 0.00101 |

**ADR-010's 5% FLOOR is why, and it was the dominant term rather than a
backstop.** Phase 3 measured the near field's own geometry at **2.3%** of
the untold room where the build field's lattice could only say "sealed"
and the floor supplied the rest. So a deletion that changes nothing
visible is what shipped -- which is what a deletion should do -- and the
whole of phase 3's gain was one flag away: `--build-enclosure 0` gives the
sealed hut **10.4 nits and a doorway worth 6.4x**. How dark a windowless
shed should be at noon was a design call in ADR-010 and still is; what has
changed is that the geometry can now answer it. **It was taken the next
day: the floor is 0** (below), and the floor is a floor again.

#### `--shake` went the wrong way, and the reason is not a bug

The hut snapshot, mean |dLuma| a frame over eight raw frames:

| | mean | worst | pixels over 20 levels |
| --- | --- | --- | --- |
| before (the build field) | 0.477 | 0.752 | 0.0142% |
| after (the near field) | **2.499** | **3.553** | **0.0078%** |
| the building not lit at all (`--no-build-gi`) | 0.085 | 0.099 | 0.0051% |

**The fine grain is five times worse and the visible steps are nearly
half.** The cause is structural rather than a fault: the probes' Monte
Carlo noise now reaches the picture at full strength, where ADR-010's
scalar multiplied it by 0.05 on its way in. Ruled out by measurement, so
nobody looks again: the floor (0 gives 2.82, worse), the emission
(`--no-build-emit`, 2.499), AO and contact shadows (2.526), and both gate
radii (phase 3's 14 m and 3 m give 2.500 -- identical).

What is left is the two levels' own estimators, and `--shake` measures a
STILL's convergence rather than play's: a capture takes the plain mean of
its own turns and `--shake` restarts that count, where play blends at
0.988. Phase 3 measured the same thing and bounded it -- forcing the
still's keep to 0.99 took the cascade alone from 0.592 to 0.260. The two
levers, in order: the 2 m probes still jitter their rays by a FRESH HASH
each update, which was right when a round robin returned to them every
~32 frames and is the coarse level's case now that the live pass traces
them every frame (the cascade's own +0.1023% -> +0.0067% was exactly this
lesson); and a probe that already holds a converged answer should not
restart the still's ramp. Neither is a change to make at the end of a
phase this size, and both are in gaps.md.

### The sealed room's floor is 0 (2026-12-03)

`build_floor_` (the Build group's "Sealed room keeps",
`--build-enclosure <k>`) was 0.05 and is **0**. ADR-010 chose 5% as a
design call on a real argument -- a timber shell is boards with gaps
between them, and a room metering at the display's black is a hole in the
picture rather than a dark room -- and nothing about that argument turned
out to be wrong. What changed is that the geometry can answer the question
now, and that the constant was no longer a guard over the answer but the
answer itself.

**IT TOUCHES EXACTLY ONE CASE, and that is the whole finding.** The floor
reaches the picture at one line, `gi_diffuse`'s
`lerp(fb, max(fb, fb_hemis * l_nf2.z), built)`. `max` picks the floor only
where the probes' own answer is under it, so the two settings were
compared as PICTURES -- `leak_hut_door.bmp` and `leak_hut.bmp` captured at
each and differenced:

| | mean \|dLuma\| | worst | pixels over 2 levels |
| --- | --- | --- | --- |
| the hut with a 2 x 4 m doorway | **0.072** | 5 | **0.01%** |
| the hut sealed | 24.262 | 76 | 94.52% |

**With an opening the two renders are the same image.** At 13.7% of the
open hemispheres nothing in that frame is pinned -- not the wall facing
away from the door, which was the surface the question was asked about. So
every ratio either setting produces is the sealed DENOMINATOR moving: a
doorway reads 62.95 nits at 0.05 and 62.8 at 0, and "worth 7.2x the sealed
room against 2.2x" is a consequence to record rather than a reason to
quote, or it reads later as an opening getting brighter. The floor decides
one number: **how dark a sealed, unlit, windowless room is.**

**MEASURE THE PICTURE, NOT THE SCALAR THE REPORT PRINTS.** This was nearly
decided on `--leak-test`'s `facing` and `per wall` lines, which read 3.5x
between a surface towards the doorway and one away at 0.05 against 13.5x
at 0 -- a clean argument that the floor was flattening ADR-010 decision
3's directionality. Those lines are `Renderer::build_enclosure_at`, the
CPU's own evaluation of `build_gi.h`, and **phase 4 disconnected that
scalar from every surface in the engine**: it reaches `cam_sky` and the
test's own assertions and nothing else. The numbers were real and the
argument was void, and the report had kept printing them in the same place
as before. Same shape as the stale `flight.txt` trap: a number that is
still in the report is not thereby still the number.

So the case for 0 is two reasons, not four:

1. **In the one case it touches it is the deciding term, not a guard.**
   The near field answers **1.9%** of the untold room unaided, and dark
   unless lit is the stated goal for enclosed space. A sealed hut is
   **8.68 nits against 457 (52.6x)** where the constant gave 29.2 (15.6x).
2. **A lamp in a sealed shed by day goes from +9% to +22%** (26.8 -> 29.3
   against 8.68 -> 10.6). That is inside the same one case, which makes it
   the only gameplay gain on offer -- and emitters are where this layer is
   going.

**AND THE HONEST COST, recorded beside the decision rather than argued
away: a sealed TIMBER shed is now darker than it physically should be.**
Boards do have gaps. That belongs in the piece's own transmission --
decision 2's `occludes_light` machinery, a per-row number -- where a
stone cellar does not pay for a plank wall's leak, which is exactly what
one global constant made it do. Until that bit exists the error is on the
dark side for timber and correct for masonry, where before it was correct
for timber and far too bright for stone.

**The guard had to be re-based, and it is the one thing here that is not
free.** `--leak-test`'s `enclosed` verdict was `keeps < 2 * floor + 0.02`,
where the slack was the small part of the bound and never decided
anything. At floor 0 the slack IS the bound, and the geometry's residual
is **0.0190** -- a thousandth under, a coin toss rather than a check. What
the assertion means is "not one ray got out", and the probes cast 32, so
one ray is 1/32 of the hemisphere: **0.031**. The bound is **0.025**,
between the residual and one ray -- a third of headroom over a correctly
sealed room, and a single escaping ray still fails it. `opened` needed an
absolute term for the same reason (at floor 0 a sealed room's scalar is
exactly 0, so "1.5x the sealed room" degenerates to "greater than
nothing"): `door_enc > 1.5 * sealed_enc + 0.02`, against a measured 0.094.
Mutation-tested with `BIOMES_NF_NOCAS=1`, where the 2 m level carries the
room alone: 77.5% kept, **FAIL**.

**And `--shake` gets 13% worse, in the same one case.** 2.828 mean |dLuma|
a frame on the hut snapshot against 2.499, because at 8.68 nits the meter
opens about 1.7 stops in a sealed room and multiplies the probes' noise.
The pixels moving more than 20 levels do not move: **0.0081% against
0.0078%**, still half the pre-merge picture's 0.0142%. It is finer grain
on a darker room, not a new crawl, and it lands in the one room the floor
touches -- so the 2 m probes' R2 fix (gaps.md) is worth doing next, and
was not a prerequisite for this.

Guards: `--build-test` and `--craft-test` 0 failures, every `--leak-test`
verdict PASS, cracks 0.

### The 2 m probes' rays are an R2 sequence (2026-12-03), and it is not the lever

gaps.md named two levers for the built scene's noise and this was the
first of them: the fine probes still jittered their rays by a **fresh hash
each update**, which was right while the CPU's round robin was the only
thing that traced one -- it came back every ~32 frames, a stride that
walks a low-discrepancy sequence slowly across a bin, so updates in a row
all missed a sunlit patch and then all caught it (the stairwell's mouth
jumped on 8,467 pixels). The live pass traces every covered probe every
other frame, so that is the coarse level's case and not the round robin's,
and the jitter never followed. It is an R2 sequence over updates now, from
a hashed start per ray, exactly as the coarse level and the cascade do.
`BIOMES_NF_FINE_HASH` restores the hash.

**It is correct, it is free, it is never worse -- and it buys almost
nothing.** Three subjects, three runs of each, round robin, mean |dLuma| a
frame over eight raw frames:

| | R2 | the hash |
| --- | --- | --- |
| the hut snapshot (a built scene) | 2.810 | 2.826 |
| a torch-lit dug tunnel 20 m in | **0.830** | **0.846** |
| a sunlit shaft seen from the tunnel under it | 0.245 | 0.246 |
| walking the shipping world | 6.53 / 6.54 ms | 6.54 / 6.54 ms |

Only the torch-lit tunnel moves, by 1.9%, and there the three runs of each
do not overlap (R2's worst 0.835 against the hash's best 0.845), so it is
real and it is small. **The case the hash was chosen for does not
regress**: the sunlit shaft -- a dark interior with a bright opening,
which is where a ray's share of a bright patch was a lottery -- is
identical on the mean and slightly better on the worst frame (0.454
against 0.466). It is kept on those grounds plus the one that matters
more: the reasoning in the comment was obsolete, and a stale justification
in the code is how the next person re-derives the wrong rule.

**MEASURE ROUND ROBIN, AND THIS IS WHY.** A single pair of runs read 2.826
against 2.679 and said R2 was 5% WORSE. Three of each put the hash at
2.826 / 2.827 / 2.826 and R2 at 2.825 / 2.780 / 2.824: the 2.679 was one
outlier in six, bigger than the effect being looked for, and a sequential
A/B would have shipped the opposite conclusion.

#### `--shake` ON A STILL OVERSTATES PLAY BY ABOUT TWO TIMES

The useful finding came out of asking why the first lever did nothing.
`--shake` renders a still, and a still takes the plain mean of its own
turns where play blends at a fixed keep -- phase 3 bounded that and nobody
carried it over to phase 4's headline. `BIOMES_NF_PLAY=60` runs the same
camera on **play's** schedule after settling, and the hut snapshot reads:

| | still (`--shake 90`) | play (`BIOMES_NF_PLAY=60 --shake 300`) |
| --- | --- | --- |
| the building lit | 2.826 | **1.356** |
| `--no-build-gi` (the control) | 0.085 | 0.085 |

**So phase 4's recorded 2.499 -> 2.828 are still-convergence numbers and
the regression a player meets is about half of them.** It is still 16x the
control, so there is a real thing to fix; it is not 33x. R2 and the hash
are 1.356 and 1.358 under play too, which closes the question for good:
the fine probes are not what a BUILT scene's noise is made of.

What is left is the cascade's own estimate -- 32 rays at 0.5 m, already on
a sequence -- and the still's ramp. Both are in gaps.md, and the second
one is now a measurement problem as much as a rendering one: a number that
doubles depending on which schedule the capture used wants saying in both.

Guards: `--leak-test` every verdict PASS and unmoved (sealed hut 8.68 nits
against 457, the natural chamber 0.00101), cracks 0, walking 6.53 ms
against 6.54.

### Chasing the cascade's estimate (2026-12-03): it is not an estimate problem

gaps.md's second lever was the cascade's own 32-ray estimate. It is not
that either, and the measurements are worth keeping because every one of
them rules something out.

**Attribution first, under play's schedule** (`BIOMES_NF_PLAY=60 --shake
300`, the hut snapshot, repeatable to the thousandth over two runs):

| | mean \|dLuma\| a frame |
| --- | --- |
| the building lit | 1.357 |
| the cascade off (`BIOMES_NF_NOCAS`), the 2 m level carrying the room | 0.519 |
| the building not lit (`--no-build-gi`) | 0.085 |

So the cascade is two thirds of it and the 2 m level most of the rest.
That is the only part of this that went as expected.

**IT IS NOT ACCUMULATOR VARIANCE.** The cascade's memory is four times the
2 m level's; it is a dial now (`BIOMES_NF_CAS_MEM`, the exponent its keep
is raised to, `kCasMemory` 4 unchanged). Swept at x4 / x8 / x16 / x32 /
x64: **1.356 / 1.342 / 1.323 / 1.317 / 1.316.** Sixteen times the memory
is a 4x cut in a Monte Carlo accumulator's step and it bought 2%, with a
hard asymptote at 1.316. Whatever moves frame to frame is not the blend
chasing a noisy sample.

Ruled out on the way, each by its own A/B: the fine rays' jitter (R2 and
the hash, 1.356 against 1.358), the drifting cloud shadow (`--no-clouds`,
1.359), the wind (`--wind 0`, 1.441 -- slightly WORSE), and the bounce
feedback through the pieces themselves (`BIOMES_NF_PIECES_GAIN` 1 / 0.5 /
0 gives 1.747 / 2.246 / 2.891, so the bounce DAMPS it).

**WHAT IT LOOKS LIKE, which is what the diff image was for.** Amplified
10x, two consecutive frames differ over the *whole face* of every piece,
tracing the planks, the studs and the deck boards -- a smooth
multiplicative breathing of each surface, not speckle at the 0.5 m probe
pitch, which is what a ray-count problem would draw. The per-frame mean
luma oscillates rather than drifts (106.2, 103.9, 104.8, 103.8, 104.7,
104.9, 102.2, 106.0 over eight frames; first to last -0.19, worst step
3.8), and **the waveform keeps its exact shape at every piece albedo and
only scales** -- so it is deterministic, not random.

**And TAA is halving it, not causing it**: `--no-taa` reads 3.422 told
against 0.245 for the control, where with TAA it is 1.778 against 0.085.

**It also grows with the run**: 1.357 at 300 warm-up frames, 1.779 at
1200, 2.198 at 3000, with the memory dial making no difference at any of
them. A settling transient would fall.

So the next suspect is not the estimator but **the per-frame CADENCES** --
the live list's stride, the heightfield GI's 60-frame rebuild, the round
robin -- a deterministic cycle in what the built surfaces are told, which
is a different kind of bug from noise and wants its own look. Nothing
about the cascade's rays or memory was changed on this evidence; the dial
ships at its old value as an instrument.

Guards: `--build-test` 0 failures, every `--leak-test` verdict PASS and
unmoved, cracks 0.

### The cadence was THE AIR, and the regression is gone (2026-12-03)

The built scene's per-frame change was never the probes. It is
`BuildField::camera_enclosure` -- **32 rays at ONE point**, evaluated once
a frame on the CPU, whose answer multiplies the haze and the mist over the
whole frame. Every surface in a room takes its light from a lattice of
probes and averages over them; the air takes this, so the single point's
quantisation to 1/32 lands on every pixel at once.

**How it was named, since no amount of staring at the probes would have
done it.** `--shake` could only save eight frames, which cannot show a
period, so it takes a second number now (`--shake <warmup> [raw]`, up to
256). Sixty frames with TAA off gave a series that sits on **four discrete
levels 1.9 luma apart** with autocorrelation peaks at lags 5, 8, 13, 21
and 34. A staircase is not Monte Carlo noise, and those are Fibonacci
lags -- the fingerprint of a quantity re-rolled by a golden-angle turn.
Then `--no-fog --no-height-fog` on the same run took the series' range
from **5.7 luma to 0.35**: sixteen times less, and all of it the air.

Everything else had already been eliminated, each by its own A/B, and it
is worth listing because every one of them looked right: the cascade's
memory (x4 to x64, asymptotic at 1.316), the cascade's blend FROZEN (the
waveform survives identically), the fine rays' jitter in both schemes, the
clouds, the wind, the bounce through the pieces, and TAA (which halves it:
3.422 against 1.778).

**The cure is to average the one point over several ROTATIONS of its ray
set** -- eight box sweeps at one point on the CPU once a frame -- rather
than to lengthen its running mean, which would buy the same smoothing and
charge lag for it every time someone walks through a doorway.

| turns at the camera | mean \|dLuma\| a frame |
| --- | --- |
| 1 (before) | 1.357 |
| 4 | 0.961 |
| 8 | 1.053 |
| 12 | 0.204 |
| 16 | 0.285 |
| **24 (shipping)** | **0.198** |
| 32 | 0.173 |

**It is not monotonic, so the count is swept and not reasoned.** The
obvious explanation -- the 32 rays being a spiral whose own azimuths step
by the golden angle, resonating with an evenly spaced rotation -- was
tested by stepping the turn by the golden angle instead, and **it is
worse**: 0.883 / 1.070 / 0.527 / 0.253 at 4 / 8 / 12 / 16 against even
spacing's 0.961 / 1.053 / 0.204 / 0.285. The resonance is real and that is
not its cause. 24 is taken because it is measured twice (0.198 at 300
warm-up frames, 0.193 at 1200) and, unlike 12, is not next to a bad count
on both sides.

**Phase 4's regression is gone, and then some:**

| the hut snapshot, play's schedule | mean \|dLuma\| a frame |
| --- | --- |
| the build field, before the merge | 0.477 |
| the near field, as phase 4 shipped | 1.357 |
| **now** | **0.198** |
| the building not lit (`--no-build-gi`) | 0.085 |

So a built scene is now **quieter than it ever was under the build
field**, and within a factor of two of a scene with no building lighting
at all -- where the entry in gaps.md said the probes' noise reached the
picture undiluted and was structural. It was one CPU point scaling the
mist. Cost: +0.12 ms at 1280 x 720 standing in the room, nothing at all
where nothing is built (`boxes_ == 0` returns at once); walking the
shipping world 6.51 / 6.54 ms.

Guards: `--build-test` and `--craft-test` 0 failures, every `--leak-test`
verdict PASS and the numbers unmoved (sealed hut 8.68 nits against 457,
the natural chamber 0.00101), cracks 0.

### Phase 0, as measured (2026-12-03): the tag, and the two rows it drops

`occludes` is derived in `build_geometry` from the largest of the piece's
three GI box faces -- the widest shadow it can cast whichever way it is
turned -- against **two cells of the fine cascade's pitch**, which is
0.50 m2. Two cells rather than one because one cell is a single probe's
worth of information: the trilinear fetch blends a blocked probe with
seven unblocked ones and washes it out to an eighth. Saying it in CELLS is
what makes the rule follow the pitch, which decision 1 asks for; the pitch
is written twice (`build::kGiPitch` and `NearField::kCasCell`) and
`renderer.cpp` static_asserts them equal, because the build layer cannot
see the renderer and a number copied without a check is this file's own
history.

`occludes_light` is read from the row and defaults true. `gi_occluder()`
is the single question a consumer will ask. **Nothing asks it yet**, which
is the point: the disagreements are found while the picture cannot move.

**And there is one.** The shipping table, from `--build-test` 24:

| | cross-section | |
| --- | --- | --- |
| `wood_wall_2x2`, `wood_floor_2x2` | 4.000 m2 | occludes |
| `wood_roof_2x2` | 5.657 m2 | occludes |
| `wood_roof_2x2x1` | 4.472 m2 | occludes |
| `wood_panel_1x2`, `wood_wall_2x1` | 2.000 m2 | occludes |
| `workbench` | 1.440 m2 | occludes |
| `wood_roof_1x1` | 1.414 m2 | occludes |
| `wood_panel_1x1`, `wood_floor_1x1`, `mushroom_lamp` | 1.000 m2 | occludes |
| **`wood_beam_2`, `wood_post_2`** | **0.400 m2** | **NOT an occluder** |

Every piece that makes a room is in, which is what section 24d asserts --
if the rule ever stopped tagging a wall, a floor or a roof, a sealed hut
would quietly open. The post and the beam are out, at 80% of the line.

**That is a real disagreement and it is not resolved here.** Today every
piece is traced, so a portal frame of two posts and a beam casts indirect
shadow and would stop the day a consumer reads the tag. The rule's own
argument is on its side -- a 0.2 m post is smaller than the pitch in two
of its three dimensions, so the field cannot carry its shadow however
exactly the ray was traced, and the cascades, GTAO and the contact shadow
all still see it. But 0.400 against 0.500 is exactly the discontinuity
decision 1 said to measure once rather than discover, and the measurement
owed is a room with a post-and-beam frame in it, lit both ways. gaps.md
carries it.

**The calibration cases are a table the test writes itself**, as
`--craft-test` does, because a chair is authored art (decision 4) and has
no business in `pieces.json`: a 1 m2 table top occludes, a 0.25 m2 chair
does not, a 0.045 m2 vase does not, a glazed 1 m2 window occludes and is
declared not to, and the override is honoured both ways and marked as
having been used. Retuning the shipping rows cannot move any of that.

### Part C, as measured (2026-12-03): screen-space bounce indoors

`--leak-test` with and without `--ssgi`, three pairs round robin, fixed
exposure. The nits are scene-referred, so the exposure cannot confound
them; the runs do not overlap.

| | off | on | |
| --- | --- | --- | --- |
| sealed hut, by day | 8.682 | 8.694 | +0.14% |
| a 2 x 4 m doorway | 62.36 | 62.42 | +0.09% |
| sealed, one lamp, by day | 10.55 | 10.86 | +2.9% |
| sealed, one lamp, 23:00 | 0.112 | 0.195 | **+74%** |
| the same, its light not told | 0.00159 | 0.00897 | **5.6x** |
| cost, 1280 x 720, in the room | 4.216 ms | 4.433 ms | +0.22 ms |

**Where nothing emits it buys nothing**, which is the answer for the room
anyone will actually build.

**Beside an emitter it looks right**, and that is worth recording because
the still is persuasive: a cool bleed on the wood either side of the lamp
panel, +17 luma and 3 units less warm 5 px out, half of it by 30 px, gone
by about 160 -- a smooth falloff, not a screen-space square.

**And it is the same path twice.** The probes already model a lamp
exactly (decision 5: a ray that ends on an emissive piece returns its
radiance, and a wall between them blocks it by the same trace). At 23:00
SSGI adds +0.083 nits on top of the 0.112 the probes deliver. The tell is
the last row: with the lamp's light NOT told to the GI, SSGI lights the
room anyway, off the drawn panel's pixels, 5.6x -- so `--leak-test`'s own
control stops being a control. It is a feedback on the lit image, not an
independent estimate of a bounce the probes are missing.

**Not adopted.** ADR-010 decision 2's rejection stands. The "small
additive colour-bleed term under a world-space field" this ADR's
alternatives keep alive is still a different proposal from turning SSGI
on, and it would need an energy split -- what the probes already carry,
subtracted -- that nothing here proposes.

### A sealed room at a ROOM's scale (2026-12-03)

Reported from play, twice, with a screenshot each time: *"fully sealed room
at midday - this seems wrong?"* It was, and the reason every phase above
had passed is one sentence. **`--leak-test`'s only building was a 4 m hut
metered from its own middle**, so every surface this ADR has ever measured
sat inside the 0.5 m cascade's 16 x 12 x 16 m box with the blend at full
weight. The cascade was carrying all of it, alone, and nothing asked what
happened past about six metres.

`--leak-test` now builds a **12 x 12 x 4 m hall** (120 pieces, under
BG_BOXES on purpose, so it isolates the cascade from the cap) and meters it
from its middle AND from one end, each against the same frame with
`--no-build-gi`; then it **builds a second storey on top** and meters the
identical ground floor again.

**Three faults, each its own.**

1. **The 2 m level's piece occlusion was dead above ground.** In
   `nf_march` a ray more than a metre above the TERRAIN's top surface
   counts as having got out and takes the heightfield's daylight. Inside a
   building standing on open meadow that is true of nearly every probe, at
   `t = 0.3`, before the march goes anywhere near the wall three metres
   off. The nearest box was already worked out once a ray and thrown away;
   it is taken now. Hut 52.6x -> 70.0x.
2. **Both line-of-sight tests march the occupancy, which by decision 6
   holds no pieces.** `nf_hit_irradiance`'s gather and `cs_nf_vis`'s mask
   therefore saw every probe outside a room as clear of every point inside
   it. The facing weight cannot stand in: a probe outside the wall is
   BEHIND a wall's plane and BESIDE a floor's or a ceiling's, so it
   arrives at a third of full weight on exactly the surfaces a room is
   mostly made of. `cs_nf_vis` also handed all 27 probes unmarched to any
   voxel 3 m over the terrain -- a room's ceiling, and the upper half of
   every wall.
   **The reject is the cost, not the test**: written with `nf_piece_t`,
   whose sphere is kBgReach (14 m), it rejected almost nothing on a 3 m
   segment and cost +1.4 ms in the two-storey hall; written against the
   segment's own midpoint (`nf_piece_blocks`) it is +0.64.
3. **BG_BOXES 128 is one room, and a second storey falls off it.** The
   gather is the nearest 128 within 20 m OF THE CAMERA, so a room's own
   far walls are the first thing dropped when anything else is built near
   it. The identical ground floor, from the identical camera, went
   **18.2x -> 3.8x** at `128 of 204 boxes CAPPED`. 512 now; see build_gi.h
   for what it costs.

**And then the visibility term, which is the thing a probe lattice cannot
do without** (Majercik et al. 2019 §4). What was left after the three
fixes was a bright seam along every concave junction -- 6.96% of the frame
at daylight exposure -- because at a wall/floor join part of the bracket is
simply on the other side of the wall. A cascade probe now stores, per ray
bin, the mean distance it saw and the mean of its square: **no new rays**,
since the box test returns that distance already. The readers weight each
probe by a cubed Chebyshev test of that against how far away it actually
is. `kNfCasFloat4s` 5 -> 21, 2.0 -> 8.3 MB.

**The nearest bin alone is not enough and the picture says so.** A bin is
45 degrees across, so along a junction the direction to a probe crosses a
bin boundary every half metre, one side saying "a wall at 0.1 m" and the
other "open, 4 m" -- and the seam came back as a SAWTOOTH at the probe
pitch. DDGI stores its depth map with a border and samples it bilinearly
for this reason; four loads and a lerp is the same thing on a structured
buffer. It needed `nf_oct_enc`, the inverse of `nf_oct_dec`, which nothing
had ever wanted.

| | before | after |
| --- | --- | --- |
| 4 m hut | 52.6x | **87.8x** |
| 12 m hall, from its middle | 6.2x | **9.3x** |
| 12 m hall, from one end | **2.3x** | **20.8x** |
| the same hall, a storey on top | 4.1x | **70.1x** |
| the seam, at daylight exposure | 6.96% of the frame over luma 20 | **4.12%**, and over 60: 1.51% -> **0.60%** |

Cost, 720p: the hut 4.265 -> 4.396 ms told (the visibility term is +0.12 of
that); the two-storey hall 4.036 -> 5.915, of which ~1.1 ms is simply
testing 204 boxes where it used to test 128. **The piece loop is O(n) PER
RAY**, so this grows with what is built nearby and a thousand-piece house
wants a per-build-cell list rather than a bigger cap. Unbuilt: walking
6.58 ms at 1440p, cracks 0, `--build-test` / `--craft-test` /
`--survival-test` 0 failures, the natural sealed chamber 0.00101 nits, the
mushroom lamp 66.9x.

**What the split says about doing the same for the 2 m level.** Its seam
is narrower and three times hotter (1.85% of the frame over luma 60
against the cascade's 0.60%), and the clean statement is the hut's 87.8x
against the hall end's 20.8x -- about 4x, and only on surfaces past the
cascade's box. 131k probes of moments is 33 MB at 32 bins, ~8 at a coarser
map. Worth it when big interiors matter; it would do nothing for the seam
a player standing in a room is looking at.

### The seam was a BIN LYING ABOUT ITS MEAN (2026-12-03)

With the room dark the seam was the only thing in it, so it got its own
hunt. **Diagnosed before anything was changed**, which is what kept it
short:

| instrument | reading | what it rules out |
| --- | --- | --- |
| `--post-debug 6` (direct alone) | max 15, mean 0.00 | the sun, the shadow bias, the cascades |
| `--post-debug 7` (ambient alone) | max 255, mean 21.16 | it is all ambient |
| `--time 23` | max 3 | it scales with the sky |
| `BIOMES_NF_PIECES_GAIN=0` | over-20 4.04% -> 2.60% | half of it is not bounce |
| the visibility term forced to 0 | over-20 4.04% -> **0.60%**, max 116 -> 113 | the broad seam is the cascade reader passing probes; one hot corner is not |

So the cascade was keeping probes it should have rejected, and **a
45-degree bin straddling a depth discontinuity is why**. At a junction half
a bin's rays hit the wall at 0.1 m and half carry on to 4, so the MEAN
reads about 2, the shaded point is 0.4 m away, `dist <= mean` passes it in
full, and a daylight probe on the far side of the wall arrives at full
weight. The spread is the tell -- such a bin has an enormous variance --
so the comparison is now against a mean pulled `kCasDepthSigma` standard
deviations DOWN. A bin that agrees with itself is untouched; one that does
not is treated as the near thing it partly saw.

Swept: sigma 1 takes the seam to 1.40% of the frame and sigma 2 to
**1.27%**, against a floor of 0.60% with every cascade probe rejected
outright. **The doorway is the control and it goes the right way** -- 4.9x
-> 6.7x -> **7.4x** the sealed room -- which is what says this is
occluding rather than merely darkening. 2 is kept.

| | before | after |
| --- | --- | --- |
| 4 m hut | 87.8x | **145.2x** |
| hall, from one end | 20.8x | **25.1x** |
| hall + a storey | 70.2x | **88.4x** |
| the doorway, against the sealed room | 4.9x | **7.4x** |
| the seam (over luma 20 at EV100 11) | 4.04% | **1.27%** (floor 0.60%) |

+0.04 ms (the hut 4.396 -> 4.434 ms at 720p, the two-storey hall 5.915 ->
5.965). The lamp at 23:00 is 46.4x where it was 66.9x, which is the
denominator moving: the room it lights is darker.

**TWO CHANGES THAT MEASURED AS NO-OPS WERE NOT, and section 21 is why
anyone found out.** Both looked obviously right and both were reverted:

- **`nf_cas_read` returning "true with zeros" when every probe is
  rejected.** That is kNfVisPlaced's lesson -- "no probe to ask" is not
  "no light here" -- applied one level too high. What sits under the 2 m
  level is the heightfield's open sky, so there the distinction matters;
  what sits under the CASCADE is the 2 m level, a real answer with
  occlusion of its own, so falling through is right and asserting
  darkness paints black.
- **`built = 1` wherever the cascade answered**, on the argument that a
  cascade probe exists only near a piece. At the box's EDGE kc is 0, the
  answer returned is entirely the 2 m level's, and a confidence of 1 over
  that level's "walled off, dark" asserts exact-zero ambient where the
  heightfield should be lighting open air.

Each was identical to the digit on the player's room, and together they
put **2,340 pixels of exactly-zero ambient** into `--build-test` 21c's
open lattice of posts and beams. A room really is the kindest shape this
layer can be given, and section 21's four subjects are the standing
answer to that.

**What is left is the 2 m level.** The hot corner the diagnosis found
(max 116, one vertical wall/wall junction) does not move with any of this:
the 2 m probes have no visibility term and their bracket is two metres,
and `cs_nf_vis`'s mask is computed per 1 m VOXEL, so at a wall the voxel a
reader rounds into can be centred on the other side of it. gaps.md has it.

### The 2 m level gets the visibility term, because the box WALKS (2026-12-03)

**Found by walking, which is the one instrument nothing here has.** A
player reported a large bright area that moved with the camera and asked
whether it was screen-space. It was not, and the test that settled it cost
nothing: walk towards it. It darkened on approach and brightened on
retreat, which is the signature of the fine cascade's box -- 16 x 12 x 16 m
**centred on the camera**. Inside it a surface got the visibility-tested
cascade; outside it fell to the 2 m level, which had no such term at all.
Decision 9's "already-dim term" again, now with a moving edge through the
middle of the player's room.

Three things were ruled out by measurement first, on the snapshot: the
specular (forced to zero: 3.72 -> 3.53 mean luma), the sun (the direct
target alone reads max 15 of 255), and the box itself IN THAT ROOM -- two
interior cameras 3 m apart read 10.63 and 9.97. That last is why the
snapshot could not show it: 41 pieces is smaller than the box.

So the 2 m probes carry moments too: **64 bins, one per ray**, as an f16
pair in a uint, four to a float4 -- sixteen float4, the same payload the
cascade spends on 32 bins at full float. `kNfProbeFloat4s` 5 -> 21, 10.5
-> 44 MB. `nf_march` reports how far each ray got (it had the number and
threw it away); a ray that got out, ran out, or handed over to the coarse
level reports FAR. **Every mode writes them, including the ones that cast
no rays**: a slot that scrolls in from a probe which stood inside a wall
would otherwise leave its near distances behind, and the next probe to
hold it -- open air, a heightfield copy -- would be rejected by every
reader round it.

| | before | after |
| --- | --- | --- |
| hall, from one end | 25.2x | **72.5x** |
| hall + a storey | 88.4x | **158.0x** |
| 4 m hut (cascade only) | 145.4x | 145.5x |
| the doorway, against the sealed room | 7.4x | 7.4x |

+0.12 ms (the hut 4.434 -> 4.567 ms at 720p, the two-storey hall 5.965 ->
6.065). Walking the unbuilt world 6.65 ms at 1440p and a dug tunnel 20 m
in at EV100 7.01, both unchanged -- the term encodes the TERRAIN's
occlusion as well, and caves do not move.

**The nearest bin was tried first and the ceiling said no.** The argument
was that a 2 m bracket is too coarse for a 28-degree bin boundary to be
the dominant frequency; a sealed hall's ceiling came out patterned with
STARS AND DIAMONDS, which is the cascade's sawtooth in two dimensions -- a
ceiling is where the direction from a point to the eight probes round it
sweeps most of the map. Filtered over four bins it is gone, and the filter
is free (6.089 -> 6.065 ms, noise). It costs some of the darkening, which
is the honest trade: 84.9x unfiltered against 72.5x, and a finer map
rather than a blurrier lookup is what would get it back.

### Indoors the eye does not adapt all the way (2026-12-03)

With the light right, the picture still read as a comfortably lit room,
and **none of what was left was the GI**. The player's own room metered
**1.0 nits against 315 with `--no-build-gi`** -- 157x, better than the hut
-- and at a fixed daylight exposure it is black but for the seam. The
meter was opening eight stops and keying it to middle grey.

The terrain's floors could not catch it, and the reason is worth keeping:
they are ABSOLUTE because what they describe is absolute. A sealed cave
reads 0.001 nits, so `floor_under` at EV100 +1.5 makes it black and
nothing more needs saying. **A sealed timber room is a thousand times
brighter than a cave**, so +1.5 never comes near binding.

`DarkVision::indoor_stops` (8; `--indoor-stops`, the Exposure group) is
the floor for a building, and it is RELATIVE: the open sky's own grey-card
exposure less that many stops, applied by `BuildField::camera_enclosure`
and **raised only**. Relative because that is the thing being modelled --
you walk in from a field and keep most of your daylight adaptation -- and
because it then costs nothing at night, where the sky's own exposure is
below `floor_under` and the max keeps the terrain's answer. A carried
torch still overrides it entirely, since light presence takes the floor to
`floor_lit` after this is applied.

**Calibrate it, do not reason about it.** The grey-card reference
(`Renderer::outdoor_ev100`, from the atmosphere rather than the picture,
so it is the same number inside a room) reads EV100 **15.44** where the
spawn wood's own meter reads **9.58** -- 5.9 stops apart, because one is a
card in an open field and the other is a closed birch wood at ground
level. It is a reference, not a prediction. Swept on the player's room at
15:47, reference EV100 14.90: 0 stops gives EV100 2.74 (the old
behaviour), 5 gives 9.90, 6 gives 8.90, **7 gives 7.90** (5.2 stops under
middle grey), 8 gives 6.90, 10 gives 4.90, and 12 is a no-op. 8 shipped
first and a player called it still too light, so it is **7**. Below that
the curve flattens in a SMALL room -- 6 and 7 are hard to tell apart
there, because a room metering 1 nit is already near black and the only
thing left to see is the seam.

**Nothing else moves, checked rather than assumed**: outdoors EV100 9.58
with the hold on and off to the digit; a dug tunnel 20 m in 7.01 both ways
(a cave is not a building and reads enclosure 1); the lamp at 23:00 still
66.9x; and every nits figure in this file is unchanged, so the exposure
meter's histogram is absolute and no ratio here was measured through it.

## Phases

| # | what | the guard |
| --- | --- | --- |
| 0 | **BUILT, and the derivation disagrees with today's behaviour on two rows.** `occludes` derived from the largest GI box face against two cells of the cascade's pitch (0.50 m2), `occludes_light` read from the row, both read by NOTHING. A post and a beam measure 0.400 m2 and fall out. | Done; see below. `--build-test` 24: every shipping row's tag printed, a table occludes and a chair does not, the override honoured both ways, every wall, floor and roof still in. Picture bit-identical, because nothing reads it. |
| 1 | **BUILT, and the answer is GO.** The boxes in `nf_march` behind `BIOMES_NF_PIECES`, the gate widened, the cost counted with the build field still shipping. +0.072 ms at the widest gate against ~0.9 ms of fills to delete. | Done; see below. It also found a SECOND gate -- the reader's -- that decision 8 did not name. |
| 2 | **BUILT, and its own guard has to wait for phase 3.** Piece hits return radiance off an exact face normal; the reader's second gate built behind the same flag. The bounce is worth +8% of a room -- and the 2 m lattice reaches 1.4x of the enclosure where the build field's 0.5 m reaches 17x. | Done; see below. **It reorders the phases**: the fine cascade is a prerequisite for measuring phase 2, not a follow-on. |
| 3 | **BUILT, and the near field now seals a room BETTER than the build field does.** The 0.5 m analytic cascade -- 32 x 24 x 32 probes, 32 rays, boxes only, the 2 m level's answer for a ray that meets none -- on a live list and a gate of its own. Carrying the building alone it takes the sealed hut to 43.9x where the build field gives 17.0x, and a doorway to 6.4x the sealed room where the build field gives 2.3x. | Done; see below. `--build-test` and `--craft-test` 0 failures with the flag on and off, `--leak-test` every verdict PASS, cracks 0, walking the unbuilt world unchanged. `--shake` is the one guard not met in the letter, and the entry says exactly what is left. |
| 4 | **DONE. The building's volumes, its shader and its per-pixel reader are deleted and the near field is what lights a building.** One system where there were two; the picture within a nose of what it was ON THE DAY, because ADR-010's 5% floor was kept -- and it went to 0 the day after, which is the decision recorded below. | Done; see below. `--build-test` and `--craft-test` 0 failures, every `--leak-test` verdict PASS, cracks 0, walking the unbuilt world unchanged, the frame at parity. `--shake` in a BUILT scene is the one that went the wrong way and the entry says why. |
| 5 | `shape.parts`, and section 22 narrowed to occluders and widened to parts. | An arch admits light through its opening; section 22 green per part. |
| C | **MEASURED, NOT ADOPTED.** Nothing where nothing emits (+0.1%); beside a lamp a bleed that looks right and is the same path twice (+74% on a bounce the probes already carry), for +0.22 ms at 720p. | Done; see below. Three pairs round robin at fixed exposure, the runs not overlapping. |
| D | Cones per bin, on A3's transform. | `--leak-test`'s sealed chamber at 0.00101 nits; the noise it removes, measured; its ~0.04 ms named. |

### Phase 1, as measured (2026-12-02)

The occluder boxes go into `nf_march` as an analytic term and the cover
gate is widened to them, behind `BIOMES_NF_PIECES=<the gate's radius in
metres>` and off by default. The near field is handed **BuildField's own
gathered list**, so the two systems cannot be compared over different
pieces, and the build field is still shipping and still the thing every
lit shader reads. A negative radius tests the boxes and leaves the gate
alone, which is what takes the two halves of the cost apart.

The subject is the hut snapshot (`build/snapshots/20261201-200702`, 80
pieces) at 2560 x 1440 on play's schedule, and the camera is **inside**:
the shot report puts its enclosure at 0.095 of the open sky.

| the gate's radius | live fine probes | live trace | frame |
| --- | --- | --- | --- |
| off (today) | 1,340 | **0.103 ms** | 5.95 ms |
| boxes, gate unchanged | 1,340 | **0.108** | -- |
| 2 m | 1,644 | 0.108 | 5.96 |
| 4 m | 1,921 | 0.110 | 5.97 |
| 8 m | 2,813 | 0.135 | 5.97 |
| 14 m (`kBgReach`) | **5,138** | **0.175** | 6.08 |

**The verdict is GO, and decision 8 was right about which term dominates
and wrong about the size of it.** At the widest gate the live trace goes
0.103 to 0.175 ms, and of that +0.072 the box tests are **+0.005** and the
probes that start tracing are **+0.067** -- thirteen to one, as decision 8
said, but both small.

**The ledger**, against decision 8's projection of 0.45 ms:

| | today | after |
| --- | --- | --- |
| build field, coarse fill | 0.502 ms | deleted |
| build field, fine fill | 0.403 | ~0.40, carried over as the analytic cascade |
| near field, live trace | 0.103 | 0.175 |
| | **1.008 ms** | **~0.58 ms** |

**A saving of about 0.43 ms**, which is the projection to within the noise.
It is also the first thing in this layer whose cost came in where it was
said it would, which is worth noting precisely because the three
statements before it did not.

**One caveat on the 0.067, stated rather than buried.** Those probes are
cheap per ray -- 0.28 ns against the 1.2 ns the average live probe pays --
because a building in the open has air above it, so their rays escape the
volume after a few steps. A building cut into a hillside or standing in a
cave would march like any other probe. The worst case is bounded by the
existing per-ray cost: 3,798 probes x 64 rays x 1.2 ns is **0.29 ms**, and
even that leaves the merge roughly even rather than losing.

#### THERE ARE TWO GATES, AND DECISION 8 NAMED ONLY ONE

The picture came out **bit-identical** with the pieces in -- mean luma
90.112 both ways, 0 pixels of 3.7 M differing by even one level -- and
that is not because the probes did nothing. They traced; their answers
were thrown away.

`nf_probe_mode` decides which probes TRACE. A second test decides where
the near field's answer is USED: `hfgi_sample` blends to the probes only
where a point is under the real top surface by 0.5--1.5 m, or more than
1.5 m under the heightfield's map. A wall inside a hut on open meadow is
under neither, so the reader never consults the near field there and takes
the heightfield plus the build field's scalar, exactly as before.

**That is correct for phase 1** -- it is what "the build field is still the
one being read" means, and it is why the measurement above is clean. But
it is a second piece of design that phases 3 and 4 have to do, and it is
where a regression would live, because **a building has no analogue of
`nf_depth`**: there is no "how far under the surface" for a point in a
room. The likely answer is the enclosure itself -- read the probes in
proportion to how far below 1 the analytic enclosure at that point is,
which is a number the fine cascade already has -- but it is a blend rule
that has to be got right once and measured, not assumed. It is added to
the risks below.

#### What was not separately profiled, and why

The phase table asked for a room with a doorway as a third subject. It was
not profiled on its own: the probe count is driven by the piece set and
the gate's radius, which the sweep above measures directly, and not by
whether the room has an opening -- an opening changes what the probes
SEE, which is phase 2's business, not how many of them trace. The enclosed
camera (0.095) and the unbuilt world cover the two ends that matter for
cost.

Guards with the flag off: `--build-test` and `--craft-test` 0 failures,
both `--leak-test` verdicts PASS with the hut at 26.9 nits against 458 and
the sealed chamber at 0.00101, cracks 0, walking the unbuilt world 6.55 /
6.57 ms against the recorded 6.57 / 6.59.

### Phase 2, as measured (2026-12-02)

A probe ray that meets a piece now comes back carrying radiance. The face
normal is **exact** -- the entry point lies on a face, so one of the three
`|coord| / extent` is 1 and the others are under it, which is the decision
5 claim made good: no bisection and no gradient, where a terrain hit gets
both. Without it the gradient is ZERO, because pieces are deliberately not
in the occupancy volume, and `nf_hit`'s fallback makes every piece a disc
facing the ray. The shadow bias comes down with it, 0.5 m to 0.1: half a
metre is there because the occupancy is a metre-resolution guess at the
mesh, and a piece is not a guess -- half a metre would take the lookup
clean past an eave. The albedo is `build.hlsl`'s grain mean
(`kNfPieceAlbedo`), which is open question 1 and unchanged.

**The reader's second gate is built too, behind the same flag**, because
phase 1 found that without it the probes trace and their answers are
thrown away. It is the enclosure, as predicted: `knf` takes the larger of
the terrain's own depth test and `smoothstep(0.95, 0.5, enclosure)`, so a
materially enclosed point reads the probes and the open world is untouched.

`--leak-test`, the near field carrying the building's light ALONE
(`BIOMES_NF_PIECES_SOLO`: the volume is still filled and still the gate,
but its scalar is not applied to the sky), repeatable to the digit:

| | sealed hut | with a doorway |
| --- | --- | --- |
| the lighting not told a building is there | 458 nits | -- |
| the near field alone, hits sending NOTHING | **337** | 342 |
| the near field alone, hits returning RADIANCE | **364** | 369 |
| the build field, as it ships | 26.9 | 61.4 |

**Two readings, and the second is the one that matters.**

**The bounce off piece faces is worth +8% of the room** (337 -> 364), which
is the phase working: the same rays, the same shadowing, only what a hit
RETURNS different.

**And the 2 m probe lattice cannot light a 4 m room.** The near field
alone gets the sealed hut to 73.6% of the untold room where the build
field's 0.5 m lattice gets to 5.9% -- 1.4x against 17x. This is ADR-010
phase 4's own measurement arriving in a new place: 1 m was 54% wrong
against the exact answer and 0.5 m was 20%, so 2 m was never going to hold
a room. `nf_sample` brackets eight probes 2 m apart, and across a 4 m room
that bracket straddles the wall, so every point inside is part-lit by a
probe standing outside.

**That reorders the phases.** Decision 7's fine cascade is not an
optimisation on top of a working merge; it is the mechanism, and phase 2's
own guard -- the sealed hut at its floor -- cannot pass until it exists.
Phase 3 is therefore a prerequisite for validating phase 2 rather than a
step after it, and the phase table says so. Nothing about phase 2 is
suspected to be wrong; it is unmeasurable at this pitch, which is a
different statement and is why the +8% was worth getting.

#### Three faults on the way, all the same shape

Each was a value FETCHED where it should have been PASSED IN, and each was
found by a measurement rather than by reading the code.

**A reference from the wrong call graph.** The gate first called
`build_enclosure` inside `hfgi_sample`. That function is on
`height_gi.hlsl`'s call graph as well, and that pass's root signature does
not have the building's volumes -- the shader compiled and the PSO was
refused ("heightfield gi pso"). FXC strips what a kernel cannot reach, so
`gi_build`'s existing call had never pulled t51 in; mine did. The
enclosure is an argument now.

**A gate that switched itself off in the configuration it was built to
test.** It then read `gi_build`, which solo mode forces to 1 on purpose --
so with the near field carrying the light alone, the gate never fired and
the sealed hut read **429 nits against 458** instead of going dark. The
raw `build_enclosure` and the applied `gi_build` are two different numbers
and the gate wants the first.

**And the probe that separated "small" from "absent".** With the gate
working, the hut snapshot read **identically at albedo gain 0, 1 and 20**
-- 186.246 to three decimals every time -- which reads exactly like
radiance that never arrives. It arrives: a marked flat-red return above
gain 100 painted **95.7% of the frame**, so rays were hitting pieces and
being lit, and the answer really was nothing. That snapshot's hut is
sealed, nothing lights its inner faces, and the bounce off them is
correctly zero. **A bounce measurement needs a room the sun reaches**,
which is why the reading above is `--leak-test`'s doorway hut and not the
snapshot. The gain dial stays, debug branch and all: no small number can
tell those two cases apart.

Guards with the flag off: `--build-test` and `--craft-test` 0 failures,
both `--leak-test` verdicts PASS with the hut at 26.9 nits against 458 and
the sealed chamber at 0.00101, walking the unbuilt world 6.63 / 6.63 ms.

### Phase 3, as measured (2026-12-03)

The 0.5 m cascade is built: **32 x 24 x 32 probes over 16 x 12 x 16 m**
round the camera, toroidal in index space like everything else here, a
group a probe and a thread a ray, **32 rays** into an 8 x 4 equal-area
octahedral map. It tests the player's pieces and NOTHING else; a ray that
meets none takes the 2 m level's answer in its own direction, which is the
same cascade merge the fine and coarse levels already do one rung up, so
the terrain, the sky, the escape and the sky access all arrive through a
pass that is already paid for. It has a gate of its own (`BIOMES_NF_CAS`,
3 m by default) and a live list of its own, so a world with nothing built
dispatches nothing.

`--leak-test`, the near field carrying the building's light ALONE
(`BIOMES_NF_PIECES=14 BIOMES_NF_PIECES_SOLO=1`), repeatable to the digit:

| | sealed hut | with a doorway |
| --- | --- | --- |
| the lighting not told a building is there | 457 nits | -- |
| the 2 m level alone (phase 2) | 363 (79.4%) | 368 (1.0x the sealed room) |
| **with the 0.5 m cascade** | **10.4 (2.3%)** | **66.5 (6.4x)** |
| the build field, as it ships | 26.8 (5.9%) | 61.2 (2.3x) |

**It is not merely as good as the thing it replaces; it is better at both
ends.** A sealed room is 43.9x darker than the untold one where the build
field gives 17.0x, and a doorway is worth 6.4x the sealed room where the
build field gives 2.3x -- which is the whole point of an opening and the
number a lattice could never give. Phase 2's finding is answered: the
2 m lattice reached 1.3x, this reaches 43.9x, and the difference is the
pitch.

**One number wants a decision rather than a measurement** (phase 4): the
room keeps **2.3%** of the untold one where ADR-010 set the floor at 5%
deliberately -- a timber shell is boards with gaps between them, and a room
metering at the display's black is a hole in the picture. The build field
applies that floor; the near field has none, and simply goes darker.

#### THE WHOLE OF THE LEAK WAS WHAT A PIECE HIT RETURNS

The first working version read **273 nits**, and the measurement that
turned that from a mystery into two bugs took one run: with a piece hit's
albedo set to 0 (`BIOMES_NF_PIECES_GAIN=0`) the sealed room read **6.19
nits and the doorway 50.1**, which says the geometry, the gate, the escape,
the reader and the two-level blend were all right and every bit of the leak
came in through `nf_hit`. **Set the thing being measured to zero before
hunting for where it leaks.** Two causes, and the larger was the surprise:

**The sun, through a shadow map that cannot see a wall.** A hit's key-light
visibility is one tap of the THIRD cascade -- the only one fitted round the
camera rather than a slice of the view -- whose texels are 0.19 m and whose
normal offset is one and a half of them, 0.29 m. A wall is 0.12 m thick. So
the lookup steps straight through a sealed room's roof and 100 klx arrives
on the inside of it. **223 -> 10.4 nits** with one analytic box sweep from
the hit towards the sun, which is the same tier the rest of this works in:
declared occluders, traced, not sampled. Nothing in the cascades' own bias
could have fixed it -- the geometry is below their resolution.

**The bounce, gathered through the walls.** `nf_hit_irradiance` lights a
hit from the 2 m probes round it, and in a 4 m room half of that bracket
stands OUTSIDE the wall in daylight. The finer level feeds itself now: a
hit inside the cascade's box is lit by the cascade, whose probes are half a
metre apart and all in the room, and only a hit beyond the box falls back
to the 2 m probes. **273 -> 223 nits.** This is also what makes "one
further bounce a frame through the accumulation" true of a building.

#### AND THE RAY JITTER HAD TO BE A SEQUENCE, WHICH THIS LAYER ALREADY KNEW

The cascade first jittered its rays by a fresh hash each update, which is
the 2 m probes' rule. On the hut snapshot with the near field carrying the
building alone, `--shake` read **1.968 mean |dLuma| a frame and 0.1023% of
pixels moving more than 20 levels**, against the shipping picture's 0.477
and 0.0142%.

An **R2 sequence over the probe's updates**, from a hashed start per ray --
the coarse level's own rule -- gives **0.592 and 0.0068%**. ADR-010 wrote
this down in the opposite direction ("an accumulator wants its samples
SPREAD, not independent") and the near field's fine probes are the
exception that proves it: they are random precisely because their round
robin returns every ~32 frames, which walks a sequence slowly across a bin.
This level is traced EVERY frame, so it is the coarse level's case, not
theirs.

Two more things were tried and MEASURED NOT TO WORK, which is worth keeping
because both look obviously right:

- **A longer memory alone.** Half the rays is twice the variance, so twice
  the memory (`sqrt`) ought to cover it; four times (`pow 0.25`, which
  ships) moves the still's number by 0.016. The sequence was the lever.
- **Two turns a frame.** The same loop runs in PLAY, where two turns at one
  blend is keep SQUARED -- it halves the memory the level needs lengthened:
  0.854 against 0.592. In a still it also mis-weights the running mean
  unless the still's own count strides with the turns, and before that was
  fixed it read 1.253.

#### THE ONE GUARD NOT MET, AND WHAT BOUNDS IT

`--shake` on the hut snapshot, the near field carrying the building alone:
**0.592 mean |dLuma| a frame and 1.275 worst, against the shipping
picture's 0.477 and 0.752.** The guard asked for at or under, and this is
over by about a quarter of a luma level.

What is left is FINE GRAIN and not crawling: the pixels that move more than
20 levels are **0.0068% against the shipping picture's 0.0142%**, half as
many. And the measurement is bounded by a still's convergence rather than
by play's: a capture takes the plain mean of its own turns (the settle
path's `n / (n + 1)`), and `--shake` restarts that count, so each raw frame
is an average of a handful of 32-ray turns where play blends at 0.988.
Forcing the still's keep to 0.99 gives **0.260 and 0.0064%** -- better than
the shipping picture on both -- which says the estimator is sound and the
still's ramp is what the number measures. Letting a probe that already
holds a converged answer skip that ramp is a change to behaviour the 2 m
level shares, so it is listed in gaps.md rather than made here.

#### Cost, on the hut snapshot at 2560 x 1440, play's schedule

| | today | after the merge |
| --- | --- | --- |
| build field, coarse fill | 0.508 ms | deleted |
| build field, fine fill | 0.413 | deleted |
| near field, live trace | 0.103 | 0.187 |
| near field, the 0.5 m cascade | -- | 0.555 |
| classify and the lists | 0.018 | 0.048 |
| | **1.042 ms** | **0.790 ms** |

**A saving of 0.25 ms, where phase 1 projected 0.43.** The difference is
honest and was predictable from phase 1's own ratio: the cascade costs
0.555 ms where the fine fill it replaces costs 0.413, because its hits are
LIT -- a sun box sweep, a shadow tap, the frame's local lights and an
eight-probe bounce gather -- where a build-field cell returns a bit. It is
0.97 ns a ray against the build field's 0.51.

The gate is a dial and its cost is linear in what it wakes: 1.0 m is 9,976
probes and 0.340 ms, 1.5 m 11,884 and 0.388, 2.0 m 13,937 and 0.445, 3.0 m
(the default) 18,112 and 0.555. **The leak test cannot choose between
them** -- every surface it meters is within a metre of a piece, so all four
read 10.4 nits -- and what the gate really decides is the middle of a room
wider than twice its radius, which nothing measures yet (gaps.md).

**Walking the unbuilt world is free**: 6.69 / 6.69 ms with the flag on
against 6.64 / 6.68 off. Nothing is near, nothing is listed, and the
indirect dispatch is empty.

Guards with the flag off: `--build-test` and `--craft-test` 0 failures
(and `--build-test` 0 with it ON as well), every `--leak-test` verdict
PASS with the hut at 26.8 nits against 457, the sealed chamber at 0.00101,
cracks 0.

**Phase 1 is the whole risk and it is deliberately not a build step.** The
work order that asked for part A assumed the merge was close to free
because A2 found headroom; A2 found that headroom in the pass being
deleted. Decision 8 says where the cost actually lands, and phase 1 is
there to measure it with the old system still working, so that a no-go
costs a flag and not a deletion.

## Risks

- **The newly-live probes are the cost and nobody has counted them.**
  Decision 8. Phase 1 exists for exactly this.
- **The reader's gate has no `nf_depth` for a building** (phase 1, below).
  Deciding WHERE the near field's answer is used indoors is a second blend
  rule, it has to be got right once, and it is the place a regression
  would show. The likely answer is the enclosure itself.
- **Lighting a hit is O(rays x lights).** The near field already does "the
  frame's first 32 with a shadow, each through one tap". With dozens of
  lanterns in one room that is the term that does not scale, and the
  standard fix is a surface cache -- light surfaces once, read cached
  radiance at hits. Measure it before building it; it is the likely next
  piece of work after phase 2.
- **The 2 m far field is coarser than what it replaces** (decision 9), and
  the place it will show is outside a doorway.
- **A cliff at the occluder threshold.** Decision 1. Measured once rather
  than discovered.
- **The fine cascade not marching means a piece and the terrain are lit by
  different levels**, so a piece standing in a cave or against a cliff gets
  its terrain occlusion at 2 m. Expected to be invisible; the cave-mouth
  still is the check.

## Alternatives considered

- **Keep both systems and only add radiance to the build field's hits.**
  Cheaper to build and it leaves the duplication, two accumulations, two
  readers and two pitches in place, and it does not give a piece hit the
  sky access or the heightfield escape. Rejected on the grounds that the
  second system is what makes every new rule have to be written twice --
  A1's escape existed in four copies.
- **Voxelise pieces into the occupancy after all, at 0.25 m.** This is the
  2026-11-30 failure with a finer lattice, and the lattice was never the
  proximate problem -- quantising the GEOMETRY was. Rejected.
- **One pitch, 0.5 m everywhere.** 196,608 cells at 1.68 ms measured (A2),
  for a field that is uniform over most of its volume. Rejected on that
  number.
- **Screen-space as the indoor GI.** ADR-010 decision 2's reasons stand:
  view dependence while decorating, smearing across furniture, disocclusion
  at doorways. Part C keeps it as a small additive colour-bleed term under
  a world-space field, which is a different proposal.

## Open questions

1. **A piece's albedo at a hit.** `grain_look`'s mean until ADR-009
   decision 11b gives pieces materials. Inherited from ADR-010 open
   question 3 and unchanged.
2. **Does the occluder tag want a third state** -- traced for occlusion but
   never returning radiance -- for something thin and dark? No case yet.
3. **Where a surface cache would live** if decision 5's hit lighting
   becomes the bottleneck: per piece face, or a screen-space cache, or the
   probes themselves at one bounce's delay.
4. **Whether the 0.5 m cascade should follow the player or the BUILDING.**
   It follows the camera today. Anchored to build cells it would be stable
   while the player walks about a room, which is what the accumulation
   wants, at the cost of an allocation problem ADR-010's risks already
   name.
