# ADR-014: Smoke is few, large, and knows the way out

Status: **BUILT, ALL FOUR PHASES**, 2026-12-06. Smoke rises and drifts in
the open, finds its way out of a cave, and stays in a sealed hut until a
doorway is opened -- then leaves by it.
**Depends on ADR-013**
for how a translucent element is drawn and lit; this document is about what
smoke DOES and says as little as it can about pixels. It replaces ADR-008's
Layer D (phases 6 and 7), which was built and removed the same day -- git
tag `smoke-last`.

Tuning goes in data (ADR-008 decision 3), never in the golden hash: nothing
here is upstream of it.

## Context

### Layer D's verdict was about the PICTURE, and the mechanics are not what failed

ADR-008's own words on the removal:

> **Why it went: it was not worth looking at.** A campfire's plume read as a
> soft grey drift rather than as smoke, and the machinery under it is a lot
> of surface for that -- a 4 MB toroidal grid in the near field's window,
> five compute passes, a block list with an indirect dispatch, a probe with
> its own readback, and a fourth root parameter on the mist. The mechanics
> worked and are measured below; the picture did not earn them.

So the question this ADR answers is narrow and answerable: **can the
behaviour be had without the machinery?** The behaviour is wanted -- a fire
indoors should fill the room and leave by the door -- and the machinery is
what made it not worth having.

### What already exists, and it is more than anyone remembered

The substrate for this was built in 2026-11-28 and most of it has been
sitting unused since.

- **`pt_escape_dir` (`engine/particles/environment.h`) is literally this
  algorithm**, written when ADR-008 was drafted and called by nothing:
  > The escape direction: down the gradient of distance-to-sky, which is the
  > route smoke takes once it cannot rise (ADR-008 decision 8).
  It already handles the case that matters: a neighbour at `PT_NO_SKY` does
  not pull, because that is "no way out this way" and not "a long way to the
  sky", and treating 255 as a distance would aim smoke at the nearest wall.
  With every neighbour dropped there is no gradient and the caller is TOLD
  so -- which is the sealed chamber, where filling is correct.
- **`SkyAccess` (`engine/render/sky_access.h`) is "is there a way out, and
  how far"**: a CPU flood giving every 1 m air cell under the top surface
  the length of the shortest path through air to the open sky, exact within
  96 m (`underground.sky_reach_m`), `kNoSky` past it or sealed. Own thread,
  8 m blocks of 512 cells, request-and-result, and an edit forgets only the
  cells it can have changed.
- **`pt_env_resolve`** answers wind, cover, occupancy, sky access and depth
  under the top surface from one fetch, compiled as C++ AND HLSL, with
  `--env-probe` as the guard that the two languages agree.
- **`BuildBvh` (`engine/build/build_bvh.h`)**: every GI box the building
  layer has, in one binned-SAH tree -- `occluded`, `nearest`, `at_point`,
  `in_sphere`, about 20 box tests a ray against 4,000 pieces, traversing
  identically on CPU and GPU, rebuilt whole at most once a frame.
- **The fires are already enumerated.** `spark_frame` and `flame_frame` walk
  every flickering local light each frame, and since 2026-12-05 a campfire
  is a placed piece with a `light` block of its own.

### The gap, and it is the one thing genuinely missing

**Neither the flood nor the near field knows what the player has built.**
ADR-012 took the pieces out of both, and `sky_access.h` says so in as many
words:

> WHAT THE PLAYER HAS BUILT IS NOT IN THIS FLOOD, deliberately: a 1 m
> lattice makes a doorway either sealed or open ground with nothing in
> between, and the building's sky visibility is cast against its own boxes
> instead.

That decision was right and is not reopened here. Its consequence is that
smoke asking only `environment.h` would rise straight through a hut roof.
(`sky_access.cpp` still carries a dead `#include "engine/build/structures.h"`
from when it did know, using nothing from it.)

## Decisions

### 1. A SMOKE ELEMENT IS LARGE AND FEW, and that one choice decides everything else

Tens of elements per fire, not thousands. Metres across, not centimetres.
A plume is perhaps twenty to sixty live elements.

Three consequences follow, and between them they ARE this design:

- **Behaviour runs on the CPU**, where the BVH, the sky-access labels and
  the piece map already live. No readback, no GPU behaviour pass, no
  simulation grid, nothing to keep in step between two copies of one truth.
- **Sorting is a non-problem** (ADR-013 decision 2), so soft alpha becomes
  available at all.
- **Per-element volumetric shading is affordable** (ADR-013 decisions 3 and
  4), which is what lets a few elements look like many. A large element is
  only acceptable BECAUSE it is shaded as a volume; large flat cards are
  what everyone's bad smoke is made of.

**It is the exact inverse of the ballistic layer's trade.** Layer B is
thousands of elements too cheap to think, each a pure function of its own
seed, integrated on the GPU with the CPU owning only ring cursors. Smoke is
tens of elements that each think, on the CPU, every tick. Neither is a
better design; they are different points on one curve, and ADR-008 decision
1 split the system by physics precisely so that both could exist.

### 2. THE BEHAVIOUR IS THREE RULES AND A CLOCK

- **RISE** while it can, with buoyancy falling as the element ages, because
  smoke cools. Carried sideways by `pt_wind` -- the shared gust field,
  sheltered by what is over it -- so a gust crossing a meadow reaches the
  fire, the sward and the plume together, which is the property ADR-008's
  context insisted on and the reason anything blown reads the same field.
- **BLOCKED**: follow `pt_escape_dir`, the gradient of distance-to-sky. This
  is the "flood out and back down" behaviour: under a roof the gradient runs
  along the ceiling towards the opening, and out of a doorway it runs down
  and out, because that genuinely is the shortest path through air to the
  sky.
- **NO GRADIENT**: sealed. Fill (decision 4 says what filling means).
- **A CLOCK**: an element expires on its lifespan wherever it is.

That is the whole simulation. There is no pressure, no inter-element force,
no divergence and no projection, because "rise, then fill, then find the way
out" is the behaviour wanted and the flood already answers the third part
exactly -- which is ADR-008's own argument against a real fluid solver,
unchanged and now applied one level further down.

### 3. ENCLOSURE IS TWO SOURCES, AND THE BUILDING'S HALF IS THE BVH

- **Terrain and the player's digs: the flood.** Exact, already built,
  incremental, on its own thread. A fire does not move, so the blocks around
  it are requested once and kept, invalidated by a dig like everything else.
- **What the player has built: `BuildBvh::occluded`.** One ray asks "is
  there a piece between me and the ceiling"; a handful ask "which way out of
  this room". Exact at any wall thickness and any angle.

**Pieces are NOT put back in the flood**, and the reason is ADR-011 phase
4's, measured rather than argued: a 1 m lattice cannot represent a doorway.
A closed room with a ONE metre doorway floods as sealed; the same room with
a TWO metre doorway floods open and keeps 95% of what it gets with the layer
not told at all. A 72x step for one metre of door width, with no falloff on
either side of it, and no tuning reaches that because the lattice is the
quantum. Rays against the boxes have no such cliff.

**The arithmetic, which is why this is affordable:** forty elements casting
seven rays each, at about twenty box tests a ray against four thousand
pieces, is some five thousand box tests a frame, on the CPU, where the tree
is already built and already rebuilt at most once a frame. That is less than
one piece placement costs.

This also gives the BVH a second consumer, which ADR-012 phase 2 built it
hoping for: the surface cache's rays and this are the same traversal.

### 4. THE SEALED-ROOM FORK: ELEMENTS EXPIRE, DENSITY IS NOT STORED

The fork, stated so the choice is visible:

- **(a)** Elements expire on their lifespan. A sealed room gets thick while
  the fire burns, because elements are being made faster than they go, and
  clears some time after the fire goes out, because they stop being made.
  Nothing is stored anywhere.
- **(b)** Density accumulates in the world and persists independently of the
  elements that deposited it.

**Decided: (a).** Three reasons. (b) needs a density field, which is Layer D
again, which is the machinery this ADR exists to avoid -- and it would be
Layer D with a worse excuse, since the behaviour would then live in two
places. (a) produces the observable a player would describe ("the room
filled with smoke, and it was still hazy when I came back in") at no storage
cost and no invalidation rule. And if smoke is ever to be a hazard, the
query is "how many elements are near the player", which (a) answers directly
and (b) answers only after a lookup.

**What (a) cannot do, named so it is a known cost**: smoke that outlives its
source by minutes, smoke that pools under a roof and stays after the fire is
out, and smoke whose total quantity is conserved. If any of those becomes a
mechanic rather than a nicety, that is the trigger to revisit this decision
-- and revisiting it means a density field, so it should be revisited
deliberately and not drifted into.

### 5. THE FIRE IS THE SOURCE, AND ITS RATE COMES FROM ITS OWN LUMENS

The precedent is twice-established and worth following exactly: `spark_frame`
takes its rate AND its emitter radius from the light's own lumens, and
`flame_frame` takes its rate and blob size the same way, so there is one rule
and nothing to keep in step by hand. A campfire's 1500 lm gives a plume; a
torch's 200 gives a wisp.

**The gate is `flicker > 0`**, the engine's own word for a flame, so the cave
mushrooms (steady blue, 4 lumens, local lights like any other) do not smoke.
And it is `> 0` and not a threshold, because of the recorded trap: the spark
gate was `flicker < 0.5`, which was slack rather than a rule, and it silently
put out a candle authored at 0.45 -- **a number that decides a yes/no should
be read as the yes/no it is**, or the next author to pick a reasonable middle
value loses a feature and is never told.

A smoke emitter is not restricted to fires by anything here; a fire is simply
the only thing that has one at first.

### 6. A KIND IS STILL A ROW (ADR-008 decision 3 holds, and this is its test)

Smoke is a row in `particles.json` with `draw: "translucent"` and a closed
vocabulary of behaviour modules -- `buoyancy`, `escape`, `expire` -- composed
as the existing emit shapes, forces and collision responses are composed.

This is not ceremony. ADR-008 rejected kinds-as-C++-types on the grounds that
a system charging a rebuild per idea stops collecting ideas, and smoke is the
first kind complicated enough to tempt a type. If `escape` is a module rather
than a smoke feature, then steam off a hot spring reuses `buoyancy` without
it, and a gas that pools reuses `escape` with buoyancy inverted, and neither
costs a line of C++.

### 7. WHAT THIS DOES NOT DO

- **Smoke does not affect gameplay.** It does not sting, blind, suffocate,
  or get smelled or seen by creatures. ADR-008's "Later" already names these
  and this does not advance them.
- **Smoke past the near field's 128 m volume has no walls and no way out**,
  which gaps.md already records for the layer generally. A fire outside the
  volume behaves as though it were in the open.
- **A room's AIR is not told about its smoke.** The froxel mist lights a
  room's air by the camera's enclosure, and a plume standing in it is a
  separate thing drawn over it. Where the two meet is ADR-013's open
  question, not this one's.
- **Wind shelter is cover-based**, `pt_wind`'s own rule, not an obstacle
  test: smoke in the lee of a boulder is not sheltered by the boulder.
- **Nothing is saved.** Smoke is a moment, as the felling debris is.

## What phase 1 built

**A campfire smokes.** `smoke_frame` (main.cpp, beside `spark_frame` and
`flame_frame`) throws `particles.json`'s `smoke` row off every flickering
light within 140 m, and ADR-013's translucent layer draws it. It is the
first thing in the game to use that layer at all -- until now its only
rows were ones its own guard threw.

**The row is the decision.** `size_m` 1.1-1.9, `life_s` 6-11, a cone of
one or two at 0.7-1.4 m/s, `buoyancy` 2.3 against `drag` 1.1 and the
`wind`, `collide: none`, `budget` 420. A campfire holds **fifteen to
twenty-six elements**, each a metre and a half across -- which is decision
1, and it is what the whole of ADR-013 rests on: the one-workgroup sort,
the O(n^2) cross-element shadow and a volumetric bake per element are all
affordable only because there are tens of these and not thousands.

**THE RATE AND THE SIZE COME FROM THE LIGHT'S OWN LUMENS**, as the sparks'
and the flames' do: `sqrt(lumens / 1500)` scales both, so a campfire
plumes and a torch wisps with one law and nothing to keep in step by hand.
Measured over thirty seconds: 149 elements thrown by two campfires against
28 by a torch, **2.66x a fire against the law's 2.74x**.

**The gate is `flicker > 0`**, the engine's own word for a flame, and it is
`> 0` rather than a threshold because of the recorded trap -- the sparks'
gate was `flicker < 0.5`, which silently put out a candle authored at 0.45.
A 1500 lm steady light throws **nothing**, which is what keeps the cave
mushrooms from smoking.

**It is emitted ABOVE the flames**, which are thrown below the light:
smoke leaves where the flame ends, not where it starts.

### Phase 1 was claimed built before it was (2026-12-06)

The phase list asks for "the elements' positions asserted against the
**buoyancy-and-wind** arithmetic". The wind half was done properly from the
start -- the gust check compares two plumes' drift with `wind_gust_at`'s
own prediction -- and the buoyancy half was a bare `rise > 1.0 m`, which is
a DIRECTION and not a number. "What phase 1 built" above said it was built
anyway. It is now, and the gap was found by being asked whether the next
phase was really next.

Both terms have closed forms, because the integration is linear:
`vel += (air - vel) * drag * dt` with `vel.y += buoyancy * dt`, and `air`
is horizontal. So the VERTICAL relaxes to `buoyancy / drag` and the
HORIZONTAL to the air's own speed where the element stands; `1 / drag` is
the time constant, and past three of them an element is within 5% of both.
Only elements older than that are counted.

    rise 2.081 m/s against buoyancy / drag = 2.300 / 1.100 = 2.091
    drift 4.804 m/s against the wind where each one stands,
          mean error 0.146 m/s (3%)

**Both expectations come out of `particles.json`**, so retuning the row
moves them with it and the check cannot go stale. It verifies the
INTEGRATOR against the TABLE -- applying buoyancy twice, or dropping drag,
or wiring the wind to the wrong place would all show -- and deliberately
says nothing about whether the row's values are the right ones to ship.

**THE DRIFT'S MUTANT IS WRITTEN INTO THE MEASUREMENT** rather than run as a
second binary, because "it drifts roughly right" is true of the weather's
MEAN wind too: the same elements are scored against the mean as well, and
what is asserted is that the local gust fits better. It fits **twenty times
better** -- 0.146 m/s against 2.902 -- which is the shared gust field
earning its keep, measured per element this time rather than as a ratio
between two plumes.

The rise needs no mutant run separately: with no buoyancy it relaxes to 0
and with no drag it grows without bound, and a 3% band round 2.091
excludes both by arithmetic.

### `--smoke-test`, and it asserts on POSITIONS

ADR-008's Layer D learned this the expensive way and the phase list above
states it as a rule, and **the emitter was still checked with a pixel count
first** -- 41,545 pixels changed against `--no-smoke` -- which is worth
nothing: two captures of a ground-level wood differ on 14,755 pixels by
over 32 levels with the layer DEAD. That number went in the bin.

Four lights in one eight- (now thirty-) second run, each its own subject,
elements attributed to the nearest: two campfires sixty metres either side
of the camera, a torch, and a steady light. It asserts that a plume is
**few and large** (both ends: a hundred small elements would pass a bare
"some smoke"), that it **rises**, that the **rate is the lumens** (a band,
not a floor), that a **steady light does not smoke**, and the gust claim
below.

**THE RATE IS MEASURED ON WHAT WAS THROWN, NOT ON WHAT IS ALIVE**, and the
first version was not. A live count is a sample of a random rate: two
IDENTICAL campfires came out at 15 and 26 elements, a 1.7x spread on a law
whose whole claim is a 2.74x, so the check would have been a coin toss.
`smoke_frame` tallies emissions per light for this mode alone (null
otherwise), and thirty seconds of cumulative counts gives 2.66x against
2.74x twice running.

### The gust field buys something, and here is the number

This is the one claim in phase 1 that the shared field earns its keep, and
it is measurable because gust cells are ~90 x 45 m: **two fires 120 m apart
are in different cells, so the field predicts their plumes drift by
DIFFERENT amounts where the mean wind alone predicts the same amount.**

The test samples `wind_gust_at` -- the same function the grass bends in,
with the same weather state the particles are given -- at each fire every
frame, and compares the plumes' downwind drift with it:

> A/B drift 16.28 / 20.24 m = **0.804x**; the field predicts **0.837x**
> (the mean wind alone predicts 1.000x)

The measurement is six times nearer the field's answer than to the mean's,
which is the assertion. It is guarded by its own precondition: where the
two sites' gusts happen to land within 14% of each other there is nothing
to tell the two predictions apart, and the claim is reported rather than
asserted rather than passed vacuously.

### What phase 1 does NOT do

Everything indoors. `pt_escape_dir` has still never been executed -- a
fire under a roof fills the room and stays there, because nothing yet
reads the enclosure. That is phases 2 and 3, and the risk register below
is unchanged by phase 1.

## What phase 2 built

**`pt_escape_dir` has been executed.** It was written on 2026-11-28, dual
compiled, and called by nothing for eight days; this phase is its first
run, and it was right first time -- the instrumented print from a tunnel
reads `here=17, -z=16, esc (0, 0, -1)`, which is the gradient pointing
exactly back down the tunnel towards the mouth.

**Smoke's behaviour moved to the CPU, as decision 1 says.** `SmokeField`
(`engine/particles/smoke.{h,cpp}`) owns the elements outright: it steps
them and hands the finished records to `Particles::write_cpu_slice`, which
copies them into the kind's own ring. The GPU draws them like any other
particle -- the sort, the group shadows, the six-way bake and the fire's
own light never learn that anything is different -- and `cs_integrate`
leaves the slice alone.

- **A COPY, NOT A COMPUTE PASS**, because a kind's slice is CONTIGUOUS
  (ADR-008's per-kind rings): one `CopyBufferRegion`. The WHOLE ring is
  written each frame, not just the live elements, or dead slots keep last
  frame's records and the draw shows elements the CPU has forgotten.
- **The skip is PER PARTICLE, in `PT_CPU_BIT`** -- bit 31 of the colour
  word, free since the draw mode moved to the kind word -- because every
  float of `KindGpu` is spoken for, and because it is the RECORDS that
  must not be stepped.
- **The pool's bit map is now shared C++/HLSL** (`particle_sort.h`). It was
  HLSL-only, which was enough while only shaders packed a particle; a
  second copy of that packing is exactly the drift that would put a kind in
  the wrong draw pass with nothing to say so. `Particles::packed_words`
  packs a kind the way `cs_spawn` does, and `draw_code` is now one function
  instead of two copies of a ladder.
- **The environment arrives as three callbacks**, so `SmokeField` knows
  nothing about the renderer, the near field or worldgen -- the line
  `TreeFelling` keeps against `engine/build`. Phase 3 widens `solid` to ask
  the BVH as well, and the rules do not change.

### Three faults, and all three were the rules being right

The gradient was correct from the first run. Everything that went wrong was
somewhere else, which is worth recording because each one looked like the
escape rule failing:

- **THE SOLIDITY TEST WAS INVERTED.** `edited_density > 0` is rock; the
  first version asked for `< 0`, so every element was inside a wall on all
  six sides, every axis of the step was refused, and the plume stood still
  in OPEN AIR. It reported "41 of 41 sealed under a ceiling" over a meadow,
  which is at least a legible way to fail.
- **THE WIND BLEW DOWN THE TUNNEL.** `pt_wind` shelters itself with
  `pt_cover`; computing the wind directly skipped that, so drag was pulling
  every element towards a 7.6 m/s airstream while the escape rule's own
  terminal speed is `kEscape / drag`, about 2.9. The plume travelled ONE
  METRE in thirty seconds, steering correctly the whole way. The flood's
  own label is the shelter: air with open sky above it reads 0.
- **BUOYANCY PINNED IT INTO A SCALLOP.** Decision 2 says "RISE **while it
  can**", and the second half is load-bearing. A dug roof is a chain of
  spheres, so an element held against it by buoyancy sits in a hollow where
  the step along the tunnel lands in rock: 2.2 m in thirty seconds. Once
  there is a way out, buoyancy now applies only as far as that way goes UP
  (`max(0, esc.y)`), and the same tunnel gives 17.6 m.

**The ADR's own mutation test, as specified.** `--no-smoke-escape` ignores
`pt_escape_dir`'s answer:

| | steering | travelled back | reached open air |
| --- | --- | --- | --- |
| the rules | 38 | 17.6 m | 98 element-frames |
| the mutant | 0 | 0.4 m | 0 |

### What it cost

Walking the shipping world, where nothing is lit: 6.36 ms against 6.40.
A camp of EIGHT fires at 1440p, 277 live elements: the GPU frame 7.843 ms
against 7.496 (+0.35, the draw's own overdraw) and the wall clock 9.016
against 7.888, so **about 0.8 ms of CPU**. That is the think tick -- six
solidity probes and six cache lookups an element, five times a second --
and it is the number that scales with how many fires are in view.

### One check was superseded, not dropped

Phase 1's gust check compared two plumes' MEAN drift 120 m apart. Section 0
now makes the same claim per element, each against the wind where it
actually stands, and gets 3% error where the mean wind is 20x worse. The
aggregate ratio read 0.804 against the field's 0.837 on the GPU simulation
and 1.048 on the CPU one with nothing wrong in either: a ratio of two means
over thirty-odd elements can fail by chance, and a check that can do that
is worse than none. It is printed and no longer asserted.


## What phase 3 built

**A fire in a hut no longer smokes through its roof.** Decision 3's other
half: the pieces arrive as RAYS against their own oriented boxes
(`BuildBvh::occluded`, the traversal every other ray in this engine already
goes through), exact at any wall thickness and any angle. Null where
nothing is built, so the shipping world pays one null check an element and
the BVH is never asked -- walking it is 6.39 ms either way.

**THE ROOM RULE IS ASKED FIRST, and it has to be.** A hut stands in the
OPEN, so the flood reads the air inside it as 0 -- open sky straight above,
which is true of the ground it is built on -- and phase 2's terrain rule
would send the plume happily up through the roof and be RIGHT to. One ray
up asks whether something built is overhead; only if nothing is does the
flood get a say.

**And the way out of a ROOM is a handful of rays**, as decision 3 says:
sixteen directions, slightly downward (a doorway is below the roof that is
holding the smoke in), and the ones that reach seven metres without meeting
a piece are ways out. Their mean is where the plume goes.

### Three faults, and two of them were the SUBJECT or the SEAMS

- **FOUR 2 m WALLS ROUND A 4 m SQUARE LEAVES THE CORNERS OPEN.** The first
  hut measured 12,993 element-frames leaving a "sealed" room because it was
  not sealed. A wrong subject, not a wrong rule -- and the third time in
  this ADR that a measurement was of the test rather than the engine.
- **A WAY OUT IS WIDER THAN A SEAM.** Where two walls meet at a corner
  their boxes share an edge exactly, and a ray along the diagonal threads
  it: one direction in sixteen read as open from inside a sealed hut, and
  the plume steered into the corner. A direction now counts only if a
  NEIGHBOUR is clear too -- a doorway two metres wide at three metres
  subtends three or four of sixteen, and a seam has no neighbours. The ray
  set lost its alternating lift for this: neighbours have to be comparable
  for the rule to mean anything.
- **AND THE CONTAINMENT TEST HAD THE SAME PROBLEM, which the escape rule's
  fix does not touch.** An element pinned against a wall and rising leaves
  exactly where the lid's rim meets the wall's top, because it is sliding
  along the very plane that contains the seam -- a measure-zero gap it
  finds reliably. The step's segment now reaches 0.2 m PAST its
  destination, which is under a piece's own thickness, so nothing is
  stopped that was not about to be. That one line took the sealed hut from
  12,988 element-frames outside to **0**.

**A fourth was the WIND**, and it is phase 2's lesson arriving again from
the other side: the flood shelters smoke from a cave roof by reading 0 only
where there is sky straight above, and a hut's inside reads 0 because it
really is under open sky. So 7.6 m/s of drag drove every element at the
walls whatever the escape rule had decided. An element under something
built is sheltered now, which is what `pt_cover` does for the terrain.

### The guard, and its mutant

`--smoke-test` section 7 builds a 4 m hut of eight walls, a deck and a lid,
with the fire in the middle, and asserts what the ADR asks for by name -- a
COUNT OF ELEMENTS OUTSIDE THE BOX:

| | outside the hut | not by the doorway |
| --- | --- | --- |
| sealed | **0** of ~40 elements over 600 frames | -- |
| one wall removed | 11,875 element-frames | **0** |
| the mutant | 14,952 | 15,090 of 15,090 |

`--no-smoke-escape` now takes the room rule away as well as the gradient,
so one switch is the mutant for both phases.

### What is left

The containment is RAYS, and rays between abutting boxes leak at seams:
0.2 m of reach past the step closes it for a wall's thickness and is not a
proof. A piece thinner than that, or two boxes meeting at a shallow angle,
could still thread. The honest fix is an inflation parameter on
`BuildBvh::occluded` so abutting boxes overlap for containment queries,
which is a small addition to the BVH and is not made.


## Phases, each with a headless test

1. **Rise and drift in the open**, no enclosure at all. `--smoke-test`: a
   plume off a campfire, the elements' positions asserted against the
   buoyancy-and-wind arithmetic, and a gust measured to move the plume and
   the grass together -- which is the one claim that the shared field buys
   anything. **BUILT** (2026-12-06; "What phase 1 built", above).
2. **Terrain enclosure.** A fire in a dug tunnel (`--dig-tunnel` already digs
   one): the plume must reach the mouth and leave by it. **Mutation test:
   with `pt_escape_dir`'s answer ignored it does not**, and the check goes
   red. `pt_escape_dir` has never been executed, so this phase is also its
   first run. **BUILT** (2026-12-06; "What phase 2 built", above).
3. **The building's half.** A fire inside `--leak-test`'s sealed hut: every
   element stays inside, asserted as a COUNT OF ELEMENTS OUTSIDE THE HUT'S
   BOX, which must be zero. Then the doorway opened: elements leave, and
   leave only through the doorway. That is the same shape of assertion as
   `--nav-report` H's "crosses the ring of walls only at the doorway", which
   is a good sign it is the right shape. **BUILT** (2026-12-06; "What
   phase 3 built", above).
4. **Handover to ADR-013** for how it is lit, and the first still anybody
   judges. **DONE OUT OF ORDER** (2026-12-06): ADR-013 was built first, so
   phase 1 connected to it immediately and the stills have been judged --
   twice, by a player, which is what produced the shape pass and the birth
   scale in ADR-013's 3b and 3c. Nothing is left in this phase.

**ASSERT ON POSITIONS, NOT ON PIXELS**, for phases 1 to 3. This is Layer D's
most expensive lesson carried in rather than rediscovered: *a count of changed
pixels could not see it at all* -- two captures of a ground-level wood differ
on 14,755 pixels by over 32 levels with the layer DEAD, against 16,196 with a
plume in frame. Where a picture must be measured, it is an absolute mean over
a box where the effect is against the same box where it is not, because a
plume lightens a shaded wood and darkens a tunnel.

**And a second-hand lesson worth one line**: Layer D's "it dilutes before it
reaches the roof" was an INFERENCE from probes with a two-metre gap in them,
and it was wrong, and it had been written into three documents before anyone
probed the gap. A cliff and a tail look the same through widely spaced
samples. Probe the gap.

## Risks

- **`pt_escape_dir` has never run.** It is written, it is dual-compiled, and
  it is called by nothing. Phase 2 is its first execution and should be
  treated as such.
- **The reaches bound what smoke can know.** The flood is capped at 96 m and
  the near field's volume is 128 x 64 x 128 m. Both are generous for a hut
  and neither covers a cave system.
- **The flood is asynchronous.** A fire lit in a freshly dug room gets its
  answer 0.1 to 0.6 s later, and until then the blocks hold the "not
  labelled" rule, which calls air under the top surface sealed. Smoke will
  briefly behave as though trapped, which is the safe direction.
- **CPU cost scales with elements times rays**, and nothing caps the number
  of fires a player may build. ADR-013 decision 2's cap bounds the DRAW;
  this needs its own bound on how many groups think per frame, and the
  trample map's budget rule (player first, then nearest, stop when full) is
  the precedent.
- **The gradient may be too coarse a guide at a doorway.** Distance-to-sky
  is on a 1 m lattice, and decision 3 keeps pieces out of it, so the gradient
  near a built doorway comes from terrain alone. It may point at a wall and
  need the BVH to veto the step rather than only to detect the ceiling.

## Alternatives considered

**Layer D again** -- the sparse world grid with advection. Rejected on the
record: the mechanics worked and the picture did not earn the machinery, and
nothing about the machinery has got cheaper. Its lessons are kept in ADR-008
and the tag `smoke-last` holds the code.

**Behaviour on the GPU**, with the elements in the particle pool like every
other kind. Rejected because it is decision 1 inverted: it would need the
sky-access volume (which the GPU has) AND the pieces (which it does not, on
the CPU side, except through the BVH's uploaded copy), and it would put the
decision-making where it cannot be stepped through or asserted on positions.
The counts do not justify it.

**Many small particles with a fill rule.** ADR-008 already rejected this and
the rejection stands, but it is worth noting WHY it stands and what has
changed: it was rejected because filling a chamber takes a great many large
soft cards, needs inter-particle pressure, needs sorting, and would be lit
differently from the mist it stands in. Decision 1 accepts the first three
by making the elements few and large rather than many and small, and ADR-013
decision 5 addresses the fourth. The old rejection was of many SMALL
particles, and it is still right about those.

**Pieces back in the sky-access flood.** Rejected by ADR-012's own
measurement, quoted in decision 3.

**Precomputed escape routes per room**, navmesh-style: find the rooms once,
store an exit direction per room, look it up. Rejected because "room" is not
a concept this engine has -- a building is a bag of pieces and a cave is a
field -- and inventing one is a bigger feature than the thing it would
serve. The flood already computes the same information continuously and
without needing rooms to exist.

## Open questions

- Does a plume need to know the roof's SHAPE -- running along a ceiling to
  its lowest point, say -- or is the escape direction enough? The flood's
  gradient may already encode it; phase 3 is where that is found out.
- Do steam and dust want `escape` at all, or only `buoyancy` and `expire`?
- Smoke as a hazard, and smoke that creatures can see. Both are gameplay
  rather than rendering, and both are what decision 4's element count would
  be queried for.
- Whether a smoke emitter should be a row in `particles.json` or a block on
  the light, the way a piece's `light` block works. The second is tidier for
  fires and useless for anything that is not a light.
