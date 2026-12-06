# ADR-013: Translucency is a pass of its own, after the composite

Status: **accepted**, 2026-12-06. **ALL FOUR PHASES ARE BUILT** -- the pass
and where it draws, the soft intersection, the sort, six-way lighting baked
at startup, and the shadow one element casts on another. What the layer
still has no user for is an effect: nothing in the game emits a translucent
kind, and connecting it is ADR-014's smoke.
**Supersedes ADR-008 decision 13**, which foreclosed soft
alpha and was right to, for the layer it described; what has changed is
written down below rather than waved at.
ADR-014 is smoke's own behaviour and depends on this for how it is drawn;
this document is about drawing and says nothing about what anything does.

Tuning goes in data (ADR-008 decision 3), never in the golden hash:
nothing here is upstream of it.

## Context

### What decision 13 said, and what was right about it

ADR-008 decision 13, written before a line of the particle layer existed:

> **Soft alpha.** Layers B and C sort nothing, which is only free because
> additive blending is order-independent and alpha-TESTED cutouts write
> depth. **What is excluded is soft, semi-transparent alpha.**

Every word of that is still true as a statement about that layer. The pool
is a per-kind RING with dead slots and the draw is `DrawInstanced(6, pool)`
in slot order; `over` is not commutative, so two overlapping soft cards give
the wrong answer, and the wrong answer CHANGES AS THE CAMERA MOVES, which
reads as flicker rather than as a mistake. The two shipping modes both dodge
the requirement rather than meet it: cutout is alpha-TESTED and writes depth,
so the depth test sorts per pixel, exactly and for free; additive commutes,
so order cannot matter.

The ADR named three escapes -- the medium layer, accept additive,
weighted-blended OIT -- and a fourth was found and built: the `cloud` draw
mode, the trees' `leaf_cluster` trick, a card cut into a lattice of specks.
**It was tuned twice and taken out of the game** (2026-11-28), and the
verdict bounds what this ADR must achieve:

> The limit is arithmetic, not tuning: hard alpha spends WHOLE PIXELS, so a
> mote buys softness by throwing pixels away and reads only where dozens
> overlap several deep.

The mode is still in the engine with no row using it, and so is the per-kind
`opacity` it forced.

### Three things have changed since, and only the third is new thinking

1. **A BLENDED PASS AFTER THE COMPOSITE NOW EXISTS AND IS PROVEN.** When
   decision 13 was written the only place to draw was among the opaque
   scene. Since ADR-004 L7 the sea draws in `record_water`, AFTER
   `cs_composite`, onto the lit scene, with copies of the scene and the
   depth buffer already made for it -- and it applies its own haze and mist
   through `haze.hlsli`, shared with post.hlsl, rather than inheriting the
   composite's. That is a slot, and it did not exist before.
   Separately, the build ghost (ADR-009) is `SRC_ALPHA / INV_SRC_ALPHA` at
   half opacity, recorded last of the opaque scene, so alpha blending in
   this frame is not theoretical. It gets away without sorting by being one
   convex object that writes depth -- the trick that does not generalise,
   and the reason this ADR exists.
2. **MORE THAN ONE EFFECT WANTS IT NOW.** Dust was the first and gaps.md
   records it as waiting. Steam, water spray off a fall or a swash, and
   smoke all want the same capability, and a capability wanted by four
   effects is infrastructure rather than a special case. ADR-008's own test
   for whether a split was drawn in the right place was that each excluded
   thing is additive work; this is that work being done.
3. **ADR-014 DECIDES THAT A SMOKE ELEMENT IS LARGE AND FEW.** That is the
   new idea, and it is what makes the rest affordable: at tens of elements
   rather than thousands, sorting is exact and nearly free, and per-element
   volumetric shading fits in a frame. Decision 13 was reasoning about a
   layer whose counts are in the thousands, and it was right about that
   layer.

### What was never the problem

The fault of 2026-11-28 -- six measurements concluding something false about
the additive pipeline -- was that `record_draw_additive` was recorded among
the OPAQUE geometry, so every pass after it passed its own depth test
against untouched depth and painted over the sparks. Nothing was wrong with
the PSO, the blend or the shaders. It is fixed, the pass is recorded last of
the scene, and it is not evidence against blending. It is, however, why
decision 1 is stated as a placement decision and not as an implementation
detail.

## Decisions

### 1. ONE PASS, AFTER THE COMPOSITE, WHERE THE SEA DRAWS -- three problems solved by placement rather than by code

Where a blended pass is recorded decides what it can be correct about:

- **HAZE.** `cs_composite` applies aerial perspective at each pixel's VIEW
  depth. Something blended before it with no depth write inherits the
  atmosphere of whatever is behind it -- a plume at 20 m against open sky
  would be given six kilometres of haze and wash out. After the composite,
  the layer applies its own, through the same `haze.hlsli` the sea uses, at
  its own depth. This is not a refinement; it is the difference between a
  translucent thing being in the world and being painted on the lens.
- **SOFT INTERSECTION.** `record_water` already copies the depth buffer, so
  a card crossing the ground fades by the depth difference instead of
  cutting a hard line across it. Inside the scene pass, depth is bound as
  DSV and is not readable, so this is impossible there without a copy of its
  own.
- **IT IS STILL BEFORE TAA**, so TAA resolves it as it resolves everything
  else, which is what the engine's dithering and stochastic coverage rest
  on.

**It draws AFTER the sea**, which writes depth: then the depth test puts
translucent things correctly in front of or behind water with nothing said.
Translucent things seen from UNDER water are out of scope (decision 7).

The copies are the sea's. If the pass ever has to run at a different point
in the frame than the sea, a second full-res copy is about 0.1 ms at 1440p,
and that is the cost of moving it -- named here so it is a known price and
not a surprise.

### 2. SORTED BACK TO FRONT, BECAUSE AT THESE COUNTS SORTING IS EXACT AND NEARLY FREE

The reason decision 13 did not consider sorting is that it was reasoning
about a pool of 40,000. The elements this pass serves are counted in tens: a
campfire plume at a few a second with a lifespan of several seconds is tens
of elements, and five fires in view is a few hundred.

A few hundred keys is **one workgroup bitonic sort in groupshared, a single
dispatch**: build an index-and-depth list from the live elements, frustum
cull into it, sort, and draw through the index list. Microseconds, no
multi-pass ping-pong, no radix histogram.

**The cap is a DECISION, not a limit to be discovered later.** Past the
single-workgroup size the sort becomes multi-dispatch, which is a different
and larger piece of work. The layer therefore has a stated maximum, and
**going over it REFUSES rather than clamps**: this exact rule has been
broken in this layer before -- `kMaxPerBurst` was 64 and a row asking for
more was clamped IN SILENCE, so the table lied about its own numbers and
doubling a cloud's motes bought nothing. The loader refuses now, and so does
this.

### 3. AN ELEMENT IS SHADED AS A VOLUME, NOT AS A LIT CARD

This is the half the `cloud` mode did not attempt, and the half that decides
whether any of this is worth building.

Partial coverage is necessary and not sufficient. A flat card with correct
alpha, lit by one N dot L, is still a flat card. What makes smoke read as
smoke -- and steam as steam -- is **self-shadowing**: bright where the light
enters, dark on the far side, with the gradient between them bending round
the form. Cloud mode could not have that at any coverage, and neither can a
card.

**Six-way lighting** is the industry's answer and it suits this engine
unusually well. Six lightmaps are baked, one per axis direction, recording
how the element is lit from that side; at runtime the shader blends them by
the current light direction. One bake relights correctly under any light at
any hour, for about six dot products a pixel -- which is the property that
matters, because decision 2's elements overlap and a per-pixel march would
pay its full cost at every layer of overdraw.

**BAKED PROCEDURALLY AT STARTUP, NOT AUTHORED.** Six-way is normally fed
flipbooks rendered offline in an effects package, and this project has no
art pipeline and no intention of growing one. It does, twice, have exactly
this machinery: the tree impostors are baked at startup from 8 x 8
hemi-octahedral views with a CPU mip chain in about 180 ms, and the foam
pattern is a tileable 512^2 bake at about 20 ms. A six-way set baked from a
procedural density function at startup is the same move a third time, costs
no download, and keeps the project's rule that the look is generated rather
than shipped.

Six-way's known weakness is **view dependence** -- the bake is for one
viewing direction, so an asymmetric element is wrong from elsewhere. The
engine's own answer to precisely that problem is the impostor atlas: bake a
small octahedral set of views instead of one and blend. That code exists,
including its CPU mip chain, and reusing it is what makes the weakness a
cost rather than a limit.

### 3b. THE CARD'S SHAPE, AND WHY IT WAS A CIRCLE (2026-12-06)

A player, watching a plume: *"smoke looking like large circles/blobs being
emitted one at a time - a noisier texture would look much better as well as
having it fade in at the beginning of the particle lifetime too."* All three
halves of that were true and each had a different cause.

**THE NOISE MULTIPLIED, SO IT COULD NEVER CHANGE THE SILHOUETTE.** The bake
was a ball, `shell^2 * (0.45 + 0.75 * fbm)` -- noise that scales a density
can vary the interior and never reach zero, so the outline stayed exactly
the ball's at every setting. It is five lobes smooth-unioned now (one
sphere is a disc on screen however it is shaded), with the fbm SUBTRACTED
so it cuts holes and tears the rim, plus a low-frequency bite that removes
whole lumps. `BIOMES_SIXWAY_ERODE`, `_BITE`, `_THICK` are the dials.

**EVERY ELEMENT WAS THE SAME CARD.** One bake serves the layer, so every
puff was identical. The card is turned per particle now -- the hex-tiling
lesson, where every hex gets its own rotation -- and **the BASIS turns, not
the uv**, which is what keeps the lighting right for free: `cr` and `cu`
are the frame the pixel shader projects the light into, so turning them
turns the shape and its six-way bake together by construction. Rotation
and not a flip, because a mirror reverses the quad's winding.

**...AND A ROTATION AVERAGES OUT WHERE THEY OVERLAP.** Many randomly-turned
copies of one shape, stacked, tend back to radial symmetry -- so the turn
buys variety where elements are SPARSE (the top of a plume reads torn) and
buys nothing at the dense base, which still reads as a soft mass. That is
roughly what a real smoke column does, and it is also the honest limit of
one card: real variety needs several bakes, which is cheap (one is 126 ms
at 128^2) and is not built.

**FOUR MEASUREMENTS WENT WRONG GETTING THERE, and three of them the same
way.** Worth more than the result:

- **The COUNT of covered texels is not how solid a card is.** Eroding takes
  optical depth out of every texel it does not delete, so the count can
  barely move while the element goes half as thick. Tuning against it sent
  the plume faint twice. `--translucent-test` prints the MEAN coverage now,
  and the row's `opacity` is set to hold `opacity x mean` constant when the
  shape changes.
- **A picture of the RESULT cannot say whether the CARD is ragged.** Two
  rounds were judged off a still of a plume six metres away, where a dozen
  elements overlap and the nearest fills a third of the frame.
  `BIOMES_SIXWAY_DUMP=1` writes the bake's own coverage to
  `build/sixway_card.bmp` -- which showed the card was correctly lumpy
  while the plume still read round, and that is what moved the search from
  the bake to the overlap.
- **AUTO-EXPOSURE ATE AN A/B.** One intermediate version measured 164,606
  pixels over 8 levels against no-smoke -- 17.8% of the frame -- and was
  read as "three times more present". A plume dense enough to move the
  meter moves EVERY pixel, which is the trap ADR-008 records for the
  particle-light check, met again. Pin the exposure before comparing.
- **And the obvious suspect was innocent twice**: the element is not
  clipping (the shape is still round at a fixed exposure four stops down)
  and the draw does read the bake (`--no-sixway`, a perfect disc, differs
  on 24,196 pixels).

**The fade-in was already there and was still the right report.** A tenth
of life, linear -- and the element spends that tenth growing from nothing
to 2.8x, so it arrives small and nearly solid: a blob switching on. It is a
quarter now, eased at both ends, which puts the alpha's rise under the
size's so a puff is faintest while it is smallest.

**"One at a time" was literal.** 2.4 elements a second against a six-to-
eleven-second life is twenty elements, far enough apart in time to be
counted. 4.2 is about thirty-five -- a column rather than a string of beads,
and still LARGE AND FEW by ADR-014 decision 1. Cost at 1440p beside a fire
filling much of the frame: the post chain 1.713 ms against 1.635.

### 3c. BORN SMALL (2026-12-06)

The same player, on the result: *"could it also during its initial fade (or
maybe over a second or two to be more realistic) start smaller and scale up
to where it's at now?"* It could and it should: the growth curve started at
1x and `sqrt` is steepest at zero, so an element was already 1.57x by a
tenth of its life -- it arrived near full size and what grew afterwards was
the slow half.

The card now scales from `kTransBirth` (0.30) to 1 over `kTransBirthS`
(1.6 s) of REAL TIME, on top of the growth curve. **Seconds and not a share
of life**, which is the one judgement here: a row's life is a RANGE (6-11 s
for smoke) and a fraction would make the long-lived elements expand visibly
slower than the short-lived ones beside them, where what the eye reads is a
RATE. It is in the card alone, like the growth, so the simulation, the sort
and the shadows see nothing.

**AND IT BROKE THE GUARD, WHICH WAS RIGHT TO BREAK.** `--translucent-test`
flies its burst for sixteen warm-up frames at 1/60 -- 0.27 s -- on a premise
written when the fade was a tenth of life and the card was born full size:
*"past the fade, and barely any travel"*. Both halves of that premise had
since gone, so the subjects were being drawn at a THIRD of their size, a
ninth of the area, and "the pass drew" fell under its own drift floor. The
fix is the premise: 1.6 s of warm-up, with `vapour`'s emit speed dropped to
0.05-0.15 m/s so the subjects can age without travelling out of their
measuring boxes or pulling the sorting pair apart (it is a row the guard
throws and nothing else uses). "The pass drew" went from 3x its floor to
36x.

**AND PINNING THE EXPOSURE, WHICH THIS MODE SHOULD HAVE DONE FROM ITS FIRST
LINE.** With the elements bigger the layer became enough of the frame to
move the METER, and a meter that moves moves every pixel: the buried box
read 1,368 changed against a floor of 82 with nothing drawn anywhere near
it, because whole 160-pixel rows at the top of the frame had shifted
together. **That is the third time this trap has been paid for** -- ADR-008
records it for the particle lights, this layer's own shape pass hit it a
day earlier -- and the fix each time is one line. Pinned at the scene's own
EV100; pinning it somewhere arbitrary is its own trap, since 10 against a
scene that meters 13.7 clips everything and separates nothing.

**A MUTANT THAT MOVES WHAT IT MEASURES IS NOT A MUTANT.** The depth check's
mutant put the subject the same distance ABOVE the ground, which carried
its box across the frame to somewhere brighter with its own drift floor:
131 changed against 131, passing with the depth test mutated. It is placed
a quarter of the way along the SAME ray now -- the same pixel, the same
floor, unarguably in open air -- and reads 10,787 against 739 where the
buried subject reads 76 against 77.

### 4. CROSS-ELEMENT SHADOW IS A SEPARATE TERM, AND A SMALL VOLUME IS HOW IT IS GOT

Decision 3 gives each element its own internal shading. It cannot tell an
element that the elements above it are shading it, and in a plume that term
is most of the form.

Two candidates, both real:

- **Half-angle slicing** (Green's volumetric particle shadows, after Kniss
  in GPU Gems): sort the elements along the vector halfway between view and
  light, then alternate between drawing to the screen and accumulating into
  a single 2D light buffer. Exact, and one small buffer.
- **A small per-group lighting volume**: splat the group's elements into
  roughly 16 x 32 x 16 cells, sweep once along the key light and once from
  the local light, and let each element read its own attenuation.

**Decided: the volume**, for three reasons -- and **building it chose
something simpler that meets all three; see "What phase 4 built" below.** It does not constrain the draw
order, which decision 2 has already spent on view depth and which the
half-angle axis would want for itself. It handles a light from BELOW as
cheaply as one from above, which is not a detail -- a plume lit orange from
underneath by its own fire is the picture smoke exists for at night, and
ADR-014 decision 5 makes the fire the source. And it is rebuilt from the
element list every frame, so there is nothing to invalidate.

**THIS IS NOT LAYER D RETURNING, and the difference is the whole of it.**
Layer D's grid WAS the simulation: advection, a ping-pong, a block list with
an indirect dispatch, a probe with its own readback, and a fourth root
parameter on the mist -- 4 MB in the near field's window, carrying state
from frame to frame. This grid carries no state at all. It is written from
the element list each frame and read in the same frame, and it accumulates
shadow and nothing else. Because there is no advection there is no backward
advection, and **Layer D's recorded fatal bug -- a cell under a ceiling can
never be filled, because a backward advection PULLS and such a cell can only
pull from its empty neighbours -- cannot occur here.**

### 5. THE LIGHT ARRIVES AS CONSTANTS, NOT THROUGH THE CLUSTER LIST

A plume is lit by the fire under it. That fire is already a `LocalLight`
with lumens, a colour and a flicker, and `flame_frame` and `spark_frame`
already walk every flickering light each frame to find it. Passing its
position and lumens as per-group constants is cheaper than a descriptor
range, and it is MORE correct: a second fire thirty metres away contributes
nothing to this plume and the clustered path would have it contribute
something. The sea is not lit by the clustered lights either, for the same
structural reason, so this breaks no precedent.

The sun, the sky and the cloud shadow come from the shadow constants the
sea's root already binds.

**BUILT 2026-12-06, AND PHASES 1 TO 4 DID NOT BUILD IT.** All four phases
shipped with the key light and the sky alone, and the gap only showed when
ADR-014 gave the layer its first real user: **a plume over a campfire at
night was lit by the MOON** -- a dark smudge over the brightest thing in
the frame, in the one scene the whole layer exists for. The sentence at the
top of this decision had been written and not read.

What it is: the brightest `flicker > 0` lights near the camera, at most
four (`kTransEmitters`, shared by `particle_sort.h` so the two sides of
`TransConstants` cannot disagree), as position + range and candela, picked
by the light list's own importance measure so this agrees with which lights
the rest of the frame thinks matter. Each element takes them through the
SAME six-way bake as the key light, so a plume is bright on the side facing
the fire and dark above it, and `shade` -- the phase 4 term -- is what makes
the smoke above a fire shadowed by the smoke below it.

**No extra discount for the medium**, which was the tempting fix when the
first still came out blown: the six-way bake IS the medium's transmission,
so a second factor would double-count it. The still that looked wrong was
taken six metres from the fire, where a 5 m element fills the view; at
sixteen metres, which is where anyone stands, it reads as a warm glow over
the flames. **Four stops over middle grey is what a photograph of a
campfire plume looks like.**

Measured (`--no-emit-light` is the A/B, the fires still lit and the
elements still drawn): **10,001 pixels over 8 levels and 7,619 over 32,
against a drift floor of 0** -- two captures of this scene are bit
identical, because the simulation is deterministic and the weather pinned.
The shot report's `smoke:` line says how many fires lit the plumes, because
the SELECTION is the half that can break silently; the shading is in plain
sight in any still with a fire in it. **There is no standing guard**
(gaps.md).

**Indoors, an element's ambient is scaled by enclosure**, the way a body's
is: `BuildField::body_light` casts the build layer's own rays at a body's
middle once a frame and multiplies its whole ambient by the share, which is
what stopped a player in a sealed hut reading as a pale cut-out lit like the
meadow outside. An element in a room takes the same treatment from the same
code. **The ray set must be FIXED, not turned per frame** -- that is the
recorded finding from the body: turned per frame the share flickered 2.9
luma levels a frame, and with eight evenly spread turns about a re-rolled
one it resonated to 19.1, against 0.288 fixed.

### 6. THE EXISTING MODES ARE NOT MOVED, AND THIS IS A FOURTH HOME

`cutout` stays in the scene pass for chips, leaves, grit, blood and grass
blades; `additive` and `flame` stay in the pass after it for sparks and
flames. Both are exact and nearly free for what they carry, and
`--particle-burst` and `--fell` are built around them.

A row asks for this layer with `draw: "translucent"`. Moving what works buys
a regression risk and nothing else, and the engine has four draw modes
already because each is right for something.

### 7. WHAT THIS DESIGN DOES NOT SUPPORT, SAID PLAINLY

Decision 13's own discipline, carried forward, so each is a known cost
rather than a discovery mid-playtest:

- **An element casts no shadow.** It is not drawn into the cascades or into
  any local light's faces, so a plume does not darken the ground under it.
  Decision 4's volume shadows elements against each other and nothing else.
- **No motion vectors.** Nothing in this engine writes them for particles,
  so a fast translucent element ghosts under TAA. Smoke is slow and will
  mostly get away with it; water spray will not, and that is where this
  first bites.
- **Nothing is seen through water from below.** The pass draws after the sea
  and tests its depth.
- **Unbounded counts**, by decision 2, and refused rather than clamped.
- **Refraction (heat shimmer over a fire) is AVAILABLE and not decided.**
  The pass has the scene copy in hand, so distorting the uv is a small
  change rather than a structural one. Named here so that the next person to
  want it knows it is a decision and not a rewrite.

## Phases, each with a headless test

1. **The pass itself**, with an existing kind recoloured to exercise it; no
   new shading. `--shot ... --translucent-test`: an element of known colour
   and alpha over a known background, the composite compared against the
   blend computed on the CPU; the soft intersection measured where it meets
   the ground as the ABSENCE of a hard edge; the haze verified by the same
   element at two distances against `haze.hlsli`'s own answer.
2. **Sorting.** Two overlapping elements of different colours, the camera
   orbited round them: the composite must be the same whichever order the
   pool holds them in. **Mutation test built first: with the sort disabled
   the check goes red** -- the threshold is chosen after the mutant runs,
   not before (section 21's lesson in `--build-test`, where a bound written
   before the mutant would have passed it).
3. **The six-way bake.** Energy conservation first (the six directions sum
   to the omnidirectional response), then one element lit at four times of
   day, then the bake's cost in `startup.txt` beside the impostors' own.
4. **The group shadow volume.** An element inside a dense group is darker
   than the same element alone, measured as an **absolute mean over a box
   where the effect is against the same box where it is not**.

**On measuring ANY of this, two findings are carried in rather than
rediscovered.** Layer D's: *a count of changed pixels could not see it at
all* -- two captures of a ground-level wood differ on 14,755 pixels by over
32 levels with the layer DEAD, against 16,196 with a plume in frame, and
freezing the clock does not touch it. And `--particle-burst`'s: *a test that
stands in for the caller tests everything except the caller*, so a guard
that calls the emitter itself proves the layer and says nothing about
whether anything in the game reaches it.

## What phase 1 built, and what it measured

Built 2026-12-06. `engine/particles/shaders/particles_trans.hlsl`, the pass
and its root signature in `particles.{h,cpp}`, `Renderer::record_translucent`,
a `vapour` row in particles.json, and `--shot ... --translucent-test` with
`--no-translucent` as its A/B.

**THE DRAW MODE RAN OUT OF BITS, which decided where it now lives.** It was
the top TWO bits of the particle's COLOUR word, and thirty bits of 10:10:10
colour leave exactly two: cutout, additive, cloud and flame had all four.
A fifth mode could only have been a bit in the colour and a bit somewhere
else, so it moved WHOLE into the kind word's spare 28..30, beside the cut,
the group and the opacity -- every other per-kind thing the draw looks up and
has no kind buffer to read, because the pool takes the one root SRV. The
colour's top two bits are free now and `particle_common.hlsli` carries the
whole word's bit map in one place, because two phases writing one spare word
is a fault this codebase has paid for before.

**The pass reads `depth_` itself, not the sea's copy.** The copy is only made
inside `record_water`, so a frame with `--no-water` would have had a stale
one; `depth_` already carries the sea's own depth and is readable for the
whole post chain. The pass also owns its sky, aerial and mist transitions
rather than relying on the sea having run.

### The numbers

Against the same scene with `--no-translucent` (the mutation), and against a
MEASURED drift floor -- a fourth capture with the layer off in both, so every
threshold is a ratio rather than a guess:

| | drawn | mutant | drift |
| --- | --- | --- | --- |
| changed pixels in the near element's box (24 levels) | 5,995 | 1,061 | 977 |
| pixels part way along a scanline through it, of 231 | 71 | 13 | -- |
| changed pixels in the BURIED element's box | 6 | -- | -- |

The scanline is what says soft alpha works at all: a cut-out spends whole
pixels, so its edge is one or two pixels wide at any size. The buried
element -- six metres under real ground -- is the depth test on its own.

No regression: `--particle-test` 0 failures, `--particle-burst` every check
ok (including the additive pass and the group light, which the mode move
could have broken silently), `--fell` PASS with 219 chips from the game's own
emitters. Shaders compile in 15 ms and 110 ms.

**The steady cost is zero, and the FIRST gate was not enough.** Recording the
pass only when a ROW asks for it is the obvious guard and it is defeated the
moment such a row exists: with `vapour` in the table and nothing emitting it,
the pass walked 22,600 dead slots a frame and cost **+0.28 ms at 1440p for a
pass that drew nothing** (6.65 against 6.37 ms walking the shipping world).
The gate is on LIVENESS now -- true from an emit until the longest life that
row can roll has run out, run down on the simulation's own clock so a frozen
capture holds it open -- and walking the shipping world is 6.36 ms against
6.37 with the pass switched off entirely. A pool walk nobody can see is the
one cost this layer has no excuse for, and it took a measurement to notice
it was being paid.

### THE HAZE IS REPORTED AND NOT ASSERTED, and that is the honest outcome

Decision 1's own headline claim is the one phase 1 could not measure. Three
instruments were built and all three failed for the same structural reason:
**a translucent element is worth half a level to five levels of its own box's
mean, and the air in front of it changes a fraction of THAT** -- which is
under the drift between two captures of one scene. Switching the pass's haze
off moved the near box by -1.32 levels and the far box by -0.81, both below
their own drift, at 36 m, 151 m and 242 m, at 1x, 3x and 8x fog.

The haze is not absent; it is small and a tonemapped BMP is coarse. Two
things would be needed: a subject whose colour is FAR from the sky's (the air
pulls everything towards that, and a pale grey element starts there), and
dark terrain several hundred metres off to stand it against -- which the
default vantage has nowhere to put, since looking down from 22 m the furthest
terrain-backed sight line in frame is 36 m and everything past it is skyline.

Tuning the threshold until it went green would have been a guard that passes
with the haze deleted. The number is printed and the claim is untested;
gaps.md carries it.

### Three things that cost a measurement each

- **The soft check PASSED WITH THE DRAW DELETED** at its first threshold.
  Drift alone spends 11 of a scanline's 231 pixels part way and the bar was
  8. Drawn it spends 71. The bar is 30 now -- and the lesson is the one
  `--build-test` 21 already wrote down: run the mutant BEFORE choosing the
  threshold, not after.
- **A pale element against pale sky contributes nothing a pixel count can
  see.** The far subject was placed over the skyline twice, at 242 m and
  151 m, and both times its own contribution measured BELOW the drift in its
  own box -- it was being drawn perfectly and was simply invisible.
- **Scaling the far subject by the full distance ratio buried it.** At 35x it
  was 28-49 m across, so lifting it 2 m left most of it underground and the
  depth test correctly discarded it. The lift has to go with the size.

## What phase 2 built, and the test that could not see it

Built 2026-12-06. `shaders/particles_trans_sort.hlsl` (three dispatches: a
one-thread clear, a gather, a bitonic sort), `particle_sort.h` for the cap,
and the draw reading through the list.

**IT IS CHEAPER THAN PHASE 1, which is not what a sort usually is.** The
gather keeps only live translucent elements in front of the eye, so the draw
asks for the cap's worth of instances (2,048) where phase 1 walked the whole
ring (22,600) to find a few dozen live ones. Measured with the pass held
open at 1440p: **6.44 ms against 6.45 ms with it gated off** -- within noise,
where phase 1's full-pool walk cost +0.28 ms. The three dispatches cost less
than the walk they removed.

The vertex shader reads the list's own count, so there is no
`ExecuteIndirect` and nothing is read back for the draw: instances past the
count collapse.

**The cap is refused at LOAD, not clamped at run time.** `kTransSortN` is
2048 -- 1024 threads, the most a thread group may have, and two slots each,
which is the largest single-workgroup bitonic sort there is. The loader
refuses a table whose translucent budgets sum past it. Past one workgroup a
bitonic sort becomes a multi-dispatch ping-pong, which is a different and
much larger piece of work, so the limit is a decision rather than something
discovered later as elements going quietly missing -- this layer has clamped
in silence once already (`kMaxPerBurst`).

### THE PIXELS CANNOT SEE A SORT, and three tests had to fail to learn it

The ADR's own phase 2 test was "two overlapping elements of different
colours, the camera orbited round them: the composite must be the same
whichever order the pool holds them in". Every pixel-based form of that
failed, and all for one reason: **two adjacent captures of one scene differ
on 193,190 pixels by more than two levels on their own**, and two
overlapping elements swapping order is worth far less than that.

- A box mean over the overlap: 0.36 levels darker against 5.35 of drift --
  the right SIGN and no margin at all.
- A signed pixel count, which should have been robust to the background:
  9,099 pixels darker against the mutant's 8,579. Drift.
- The same with the pair the other way round: 6,709 against 6,777. Drift.

**What the sort claims is exact and is in the LIST**: non-increasing view
depth, farthest first. So that is what is asserted now -- the list is copied
back and walked -- and the pixel numbers are kept as a reading, asserted on
nothing. Measured: **0 pairs out of order sorted, 24 in pool order, worst by
39 m**. A photograph was the wrong instrument for a claim about an ordering.

### Three faults in the test, none in the sort

The sort was right from the first build. Everything that went red was the
guard, which is worth recording because each one is a general trap:

- **THE LIST WAS READ AFTER THE WRONG CAPTURE.** The sorted list reported
  17 pairs out of order, and it was the readback from the *last* capture --
  the deliberately unsorted one. A readback holds whatever the most recent
  frame wrote; the place to read it is immediately after the capture whose
  state you mean.
- **AN UNSORTED LIST FOLLOWS THE GATHER, WHICH FOLLOWS THE POOL -- and a
  kind's slice position is its order in particles.json, not the order the
  bursts were emitted in.** The first pairing put the pale kind near and the
  dark one far, and since `vapour` is declared first its entries came first
  either way, so the unsorted order was already back-to-front by accident
  and the check could not fail.
- **TWO ELEMENTS OF THE SAME COLOUR COMPOSITE IDENTICALLY IN EITHER ORDER**,
  which is arithmetic, not tuning: `a*c + (1-a)(b*c + (1-b)B)` and
  `b*c + (1-b)(a*c + (1-a)B)` are the same expression. A same-colour test
  passes with the sort deleted. `vapour_dark` exists for that reason alone.

The mutation now lives INSIDE the run: the same elements are read back with
the sort off and must be out of order, so a subject that happened to be
sorted by luck fails the test rather than passing it. `--no-translucent-sort`
is the external A/B and takes the run red.

No regression: `--particle-test`, `--particle-burst`, `--fell` and phase 1's
own four checks all pass.

## What phase 3 built: six-way lighting, baked at startup

Built 2026-12-06. `engine/particles/sixway.{h,cpp}` bakes it, the
translucent pass samples it, `--no-sixway` is the A/B.

Phases 1 and 2 bought correctness and nothing about how it LOOKS: an
element was a flat grey card lit by one dot product. What makes smoke read
as smoke is SELF-SHADOWING -- bright where the light enters, dark on the
far side -- and a card cannot have that at any coverage, which is the half
the `cloud` draw mode never attempted and the reason it was removed.

Six lightmaps, one per axis of the CARD's own frame, blended at runtime by
where the light actually is. **Baked procedurally at startup in 28 ms**,
between the foam pattern's 20 and the impostors' 180, from a ray-marched
ball of value noise: a view march for the coverage, and a march towards
each of the six through the same density, which IS the self-shadowing.
Two RGBA8 cards hold it -- A is (+right, -right, +up, coverage), B is
(-up, +towards, -towards) -- so **the round rim now comes out of the same
march as the volume** instead of an analytic falloff that had to be kept in
step with it.

### The numbers

| | measured | mutant / floor |
| --- | --- | --- |
| texels covered, of 4,096 | 2,203 | -- |
| the six channels' spread, averaged over covered texels | **0.639** | 0 is a flat bake |
| energy: the blend of an all-ones texel, any direction | 0.000000 off 1.0 | -- |
| at an axis: the blend against that axis's own channel | 0.000000 | -- |
| pixels moved by lighting it six-way, near element's box | **13,269** | 1,187 with `--no-sixway`, drift 982 |

Cost at 1440p with the pass held open: **6.33 ms**, against 6.44 for phase 2
and 6.45 with the pass gated off -- within noise. Six dot products and two
texture fetches a pixel is the property decision 3 chose this for, because
these elements overlap and a per-pixel march would pay its cost at every
layer of overdraw.

### Energy conservation is by construction, not by tuning

The weights are `|l|` per axis over their sum, so they add to ONE for any
direction: the result is a convex combination of the six and cannot exceed
them. That is why the measured error is 0.000000 rather than small -- there
is nothing to tune, and the check is of the arithmetic the shader actually
ships (`SixWay::blend`, called by the guard and mirrored in HLSL).

### A CHECK ON BAKED DATA CANNOT SEE WHETHER THE SHADER READS IT

The first four checks are exact and all of them stay GREEN with
`--no-sixway`, because the bake happens either way -- the data is right and
unused. That is the same blindness `--particle-burst` had when it called
the emitter itself, and it needed the same answer: an adjacent capture pair,
lit against flat, measured in the near element's own box. 13,269 pixels
against 982 of drift, and 1,187 with the switch off. It is the only check
here that can fail if the draw stops reading the bake.

### What it does not do

View dependence is decision 3's named weakness and is unaddressed: the bake
is in the card's frame, which for a billboard is reasonable, and the escape
(an octahedral set of views, as the tree impostors use) is not built. One
bake serves every element, so two puffs side by side have identical
insides. And six-way gives an element its OWN interior and cannot tell it
that the elements above it are shading it, which in a plume is most of the
form -- that is phase 4.

## What phase 4 built, and why it is not the volume decision 4 chose

Built 2026-12-06. `cs_trans_shadow` in `shaders/particles_trans_sort.hlsl`,
one float an element, `--no-group-shadow` the A/B.

Six-way gives an element its own insides and cannot tell it that the
elements above are shading it -- and in a plume that term is most of the
form. This is that term, and it is **not the small per-group volume this
ADR decided on**, which is worth the paragraph.

Decision 4 chose a volume over half-angle slicing on three grounds: it must
not constrain the draw order, it must handle a light from BELOW as cheaply
as one from above, and it should carry no state between frames. Writing it
made a fourth option obvious that meets all three and is simpler than
either. **Because ADR-014 makes an element LARGE AND FEW, the elements can
shadow each OTHER directly**: one thread an element, walking the list and
accumulating the optical depth of everything between it and the light. A
ball has an ANALYTIC chord along a ray, so there is no march, no grid, no
resolution to choose and nothing to invalidate.

**And no cell size to be wrong at**, which is the fault that killed three
attempts at indoor light before ADR-012 -- "a wall is 0.12 m and every
lattice tried was 0.5 m or coarser". A volume here would have had the same
question to get right and this has no lattice at all.

It is O(n^2), which is only affordable because n is bounded by the sort's
cap: 2,048 is 4.2M pair tests in one dispatch, and in practice n is tens.
That bound is phase 2's cap doing a second job it was not chosen for.

### The numbers

| | measured | with `--no-group-shadow` |
| --- | --- | --- |
| the darkest element keeps, of the key light | **0.000** | 1.000 |
| the brightest keeps | 1.000 | 1.000 |
| elements shaded below 0.85, of 47 | 41 | 0 |

**Both ends are asserted**, and that is the point: a pass that shadowed
everything equally would sail through a check that only looked for
darkening. The test subject is extreme on purpose -- a 3 cm burst of
0.8-1.4 m elements, so they are stacked inside one another and the ones
behind are fully occluded. A real plume is spread out and milder.

Cost at 1440p with the pass held open: **6.44 ms against 6.45 gated off**,
unchanged from phases 2 and 3.

### A SWITCH THAT REMOVES A TERM MUST LEAVE THE IDENTITY BEHIND

The first version skipped the DISPATCH when the term was switched off, so
the buffer was never written: zeros, and the draw multiplied every element
by nothing. `--no-group-shadow` turned the layer black rather than turning
one term off. The A/B is on the EXTINCTION now -- zero sigma gives
`exp(0) = 1` -- so the pass always runs and always leaves a valid buffer.
The guard caught it at once, because it asserts the BRIGHT end too.

### What it does not do

The sky term is shadowed more gently than the key light (a fixed 0.55),
which is a guess rather than a measurement: ambient arrives from the whole
hemisphere and one line of sight says little about it. Nothing shadows an
element against the WORLD -- terrain, trees and buildings do not occlude a
plume, only other elements do. And the shadow is computed at the element's
CENTRE and applied across its whole card, so a large element is uniformly
lit by it; six-way carries the within-element variation and this carries
the between-element part, and where they meet is not modelled.

## Risks

- **FILL IS THE REAL ONE.** Large soft elements overlapping several deep is
  exactly the translucent overdraw the trees' depth prepass was built to
  kill, and that prepass cannot help here -- these must not write depth.
  Three things bound it: decision 3's shading is a handful of dot products
  and two texture fetches by design, precisely so it survives overdraw;
  decision 2's cap; and ADR-008 decision 10, distance LOD, which is not
  optional. What makes this different from the trees is the COUNT -- tens of
  elements, not a crown of cards per tree across half the frame.
- **TAA ghosting, unmitigated**, per decision 7.
- **Six-way's view dependence**, with the impostor atlas as the answer if
  one bake proves not to be enough.
- **The bake could be the wrong abstraction for a thing that deforms.** A
  six-way set is baked from one density function; an element that changes
  shape over its life is reaching past what one bake describes. The escape
  is a small flipbook of bakes over the life, which is more memory and no
  new ideas.

## Alternatives considered

**Weighted-blended OIT**, decision 13's own third escape. Rejected: it buys
order independence for arbitrary depth complexity, and its weighting
function degrades exactly where this layer lives -- many layers of low-alpha
coverage. At a few hundred elements a sort is EXACT, is one dispatch, and
needs no extra targets and no resolve. (gaps.md's note that OIT would cost
"two more targets and a resolve on every scene PSO" overstates it -- a
transparent pass binds its own targets -- but the conclusion is unchanged
and the sort is still cheaper.)

**Accept additive**, decision 13's second escape. It cannot work for the
effects that want this: smoke and dust must DARKEN what is behind them by
day, and additive can only add. Sparks and flames are additive and stay so.

**Keep the `cloud` mode and tune it.** Rejected on the arithmetic that
removed it: hard alpha spends whole pixels, so a cloud becomes a DENSITY of
motes, and one wide enough to be a plume needs motes so big it stops looking
like a cloud.

**Push it to the medium layer** (ADR-008 Layer D), decision 13's first
escape. Ruled out for a near effect by ADR-008 decision 9's own argument:
froxels are view-aligned and log-spaced, so the first metre is blobby, and
the first metre is exactly where a puff of dust or a wisp of steam lives.

**Ray-march each element per pixel.** Correct, and the best-looking answer
by some distance: true self-shadowing, any light direction, no bake, no view
dependence. Rejected on fill. A march is steps times secondary steps at
EVERY layer of overdraw, and overdraw is what this layer is made of. Worth
revisiting for a single hero element where the count is one.

**Authored flipbooks** baked offline. Rejected: no art pipeline, and it would
mean shipping textures in a project whose entire look is generated.

## Open questions

- Where the cap sits, and whether it is per group or global.
- Whether the group shadow volume is per emitter or one volume round the
  camera. Per emitter is simpler and handles the fire-from-below case
  cleanly; one volume is fewer dispatches when several fires are in frame.
- Whether this layer should serve the froxel mist at all, or stay wholly
  separate from it. They will meet where a plume stands in a shaft of lit
  air, and nothing here says what happens there.
- Refraction, per decision 7.

## References

Six-way lighting, as Unity ships it in VFX Graph, is the clearest write-up
of the bake-and-blend scheme decision 3 takes:
<https://unity.com/blog/engine-platform/realistic-smoke-with-6-way-lighting-in-vfx-graph>
and <https://docs.unity3d.com/Packages/com.unity.visualeffectgraph@17.0/manual/six-way-lighting.html>.
A 2026 neural extension addresses its view dependence and smoke-obstacle
interaction, filed as interesting rather than needed:
<https://arxiv.org/abs/2604.03748>.

Decision 4's half-angle alternative is Green's "Volumetric Particle
Shadows", after Kniss's volume shading in GPU Gems:
<https://turing.une.edu.au/~cosc330/lectures/cuda-samples/Samples/5_Domain_Specific/smokeParticles/doc/smokeParticles.pdf>
and <https://people.utm.my/asmawisham/wp-content/uploads/sites/651/2016/08/GPU-Gems-Chapter-39.-Volume-Rendering-Techniques-17.pdf>.
