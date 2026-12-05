# ADR-012: The light on a building lives ON the building

Status: **PHASES 0 AND 1 BUILT**, 2026-12-04 (decided 2026-12-03). Supersedes ADR-010 and
ADR-011 for buildings; both are marked superseded and keep their findings,
which are the reason this document can be short.

Read ADR-011's "A sealed room at a ROOM's scale", "The seam was a BIN
LYING ABOUT ITS MEAN" and "The 2 m level gets the visibility term, because
the box WALKS" first. Every number below comes from there. The code those
sections describe is deleted; the tag `indoor-probe-last` has it.

## Context

### One fault, five times

ADR-009 phase 3, ADR-010 and ADR-011 are three attempts at the same
question -- what lights the inside of something the player built -- and all
three failed the same way:

| attempt | the lattice | what it could not express |
| --- | --- | --- |
| ADR-009 phase 3, first | 1 m occupancy, geometry quantised | a doorway: 1 m sealed, 2 m fully open, a 72x step with no falloff |
| ADR-009 phase 3, second | 1 m scalar volume, the RESULT quantised | one number a room, so a wall's two faces were lit alike |
| ADR-010 | 1 m + 0.5 m, with a direction | a wall 0.12 m thick inside a 0.5 m cell |
| ADR-011 | 2 m probes + a 0.5 m cascade | the same, plus a box centred on the camera |
| ADR-011, after four rounds of mitigation | as above, with DDGI visibility | the same hall at 9.8x and 72.5x depending where you stand |

**A wall is 0.12 m.** Every lattice tried has been four to sixteen times
coarser than the thing it is meant to be occluded by, and every artefact
followed from that: a bracket that straddles a wall, a depth bin that
straddles a discontinuity, a visibility mask quantised to 1 m voxels, a
probe escaped out of a wall to the wrong side of it, a camera-centred box
whose edge walks through a room. The mitigations are textbook and they all
work -- Chebyshev visibility, filtered depth maps, conservative moments, a
normal bias -- and each one bought a factor and surfaced the next.

**The ratios were never the complaint.** A sealed hut reached 145x darker
than the same scene with the lighting not told, which is a good number. A
player's verdict on the same build was "far far far from what we need",
and they were right, because what you see is not the ratio: it is a seam
that stays bright, a pattern on a ceiling, and a large area that changes
brightness as you walk. Those are lattice artefacts, not energy errors, and
no amount of energy accuracy removes them.

### What the project actually needs

Stated by the user, and it rules several things out at once:

1. Pieces are **freely rotated** -- circular rooms are built from walls at
   arbitrary yaw. Nothing may assume a world grid, or any grid.
2. A build is **a few hundred to 10,000 instanced pieces**, more for large
   ones. An O(n)-per-ray loop over the pieces is finished; today's costs
   1.1 ms a frame at 204 pieces.
3. A **separate** lighting system for buildings is welcome. It does not
   have to be cohesive with the near field in any algorithmic sense -- only
   to look right beside it.

(3) is what makes this ADR possible. ADR-011's premise was "one probe
system", and it was a good instinct for code that has to be maintained;
it was the wrong direction for buildings, which have structure the terrain
does not and which was thrown away by sampling them on a grid.

## Decision

**Store a building's light on the building's own surfaces, not in a volume
round them.** A small texel grid per piece face, in the piece's own UV
space -- a lightmap, kept live.

### 1. Why this removes the artefact class rather than mitigating it

- **There is no interpolation across a wall, ever.** A texel on the inside
  face gathers over its own hemisphere and belongs to that face. The
  bracket that straddles a wall does not exist, so neither do leak,
  Chebyshev, depth moments, bin contamination or escape.
- **There is no camera-centred anything.** The cache is anchored to world
  surfaces, so walking cannot change what a wall reads. That was the
  player's actual complaint.
- **There is no volumetric lattice to alias**, so no sawtooth, no stars,
  no blocky patches at a probe pitch.
- **Rotation is free**: texels are in piece space (constraint 1).
- **It scales the right way** (constraint 2): light on surfaces is 2D. A
  2 x 2 m face at 25 cm is 8 x 8 = 64 texels, about 1.5 KB a piece and
  ~15 MB at 10,000 -- against the hundreds of megabytes a volume fine
  enough to resolve 0.12 m would need over the same space.

### 2. It only has to carry LOW-FREQUENCY light, and that is the reason it can work

Sun through a doorway -- the door-shaped patch on the floor, the thing a
player reads first -- is the **shadow cascades'** job and already works.
This cache owes the sky and the bounce, which are smooth. Texel-level
blockiness is therefore survivable in a way it would not be if this had to
carry direct light.

### 3. What traces the rays: analytic first, a TLAS second

Phase 1 fills the cache with the box tracing that exists. At a few hundred
pieces the O(n) loop is survivable, and the only question worth money is
**does a surface cache look right**. If it does not, no acceleration
structure saves it.

Phase 2 replaces the tracer with a DXR TLAS: 12 static BLAS, one instance
per piece, refit on placement. This is where constraint 2 is paid for, and
it is a performance change with no picture risk.

**Tracing a probe lattice's rays with DXR fixes nothing**, and this is the
single most expensive misunderstanding available here. The leak was never
in how a probe's rays were cast; it was in how a shaded point interpolates
between probes. RT pays only because it lets the lattice go.

### 4. The near field keeps the terrain and is not touched

It is good at what it was built for -- the natural sealed chamber reads
0.00101 nits, a dug tunnel 20 m in EV100 7.01, both unchanged by the
removal. Pieces are out of it: out of the occupancy, out of the scatter,
out of the sky-access flood, out of its rays. A surface reads whichever
system owns it. The two need only share the sun and sky so they agree in
tone.

### 5. The occluder tag survives and finds its job

ADR-011 phase 0 derived `occludes` per piece row and nothing read it. With
a TLAS everything in the structure occludes exactly, so the tag stops
being about size and becomes **what gets a cache** (a lit surface) against
**what merely occludes** -- which is the "macro occluder" distinction the
user asked for. `occludes_light` stays what a window will be.

## Phases

| # | what | the guard |
| --- | --- | --- |
| 0 | **BUILT.** A cache allocated per piece face, filled with a constant, sampled in the draw. Proves the plumbing and the atlas. | `--build-test` section 25, below. |
| 1 | **BUILT.** Filled from the analytic box tracing, amortised over frames. **The decision point, and the answer is yes.** | `--leak-test`: all four building verdicts PASS the 40x bar by three to four orders of magnitude, once the pieces were made to cast shadows out of the camera's frustum. `--build-test` 26. |
| 2 | Swap the tracer for a DXR TLAS. | The same verdicts unmoved, and a 10,000-piece build at frame cost. |
| 3 | **BUILT.** Emissive pieces back: a lamp is a surface that adds radiance. | `--leak-test`'s lamp rows: 0 lux two metres outside its wall, and the room at 23:00 **19.6x** the same with its light not told. All four building verdicts PASS. |
| 4 | **BUILT.** Windows: `shape.opening` cuts the hole in the draw AND the shadow pass, and `occludes_light` takes the piece out of the GI. | `--leak-test`: sealed **0.0029** nits, a window **1.83**, a doorway **48.5** -- 629x the sealed room and 4% of the doorway, asserted at both ends. |
| 5 | **BUILT.** The bounce: a ray that hits a piece brings back what that piece passes on. | The sealed hut UNMOVED at 10,480x (the fixed point is 0), and a player's own room with no texel left unlit. |
| 5d | **BUILT.** The lamp bounces with the sky: the per-face mean carries a RADIANCE beside the share. | The room at 23:00 **149.0x** against 91.3x for the direct hit alone, past ADR-011's 114x, with every daylight number unchanged to the digit. |
| 5e | **BUILT.** 1024 rays, a variance-stopped 5 x 5, and a capture that waits for the cache. | Against an UNFILTERED 4096-ray reference, a player's L-shaped room goes 1.46 -> 0.69 rms, and its darkest band 14.8% -> 7.0% relative. |

## What phase 0 built, and what it measured

`engine/build/build_lightmap.{h,cpp}`, `shaders/build_lightmap.hlsl`, the
face derivation in `piece_table.cpp`, one texel coordinate on the piece
vertex and one float in `BuildGpu`. `--no-build-lightmap` is the A/B and
`--build-lightmap <k>` sets the flat fill; both are in the tuning panel's
Build group. CLAUDE.md's "Building" section has the engineering.

**A FACE IS A QUAD OF THE MESH**, and that is the whole of the derivation
(decision 1b, which is not negotiable here). Every kind in the table is six
quads, each a ring v0 v1 v2 v3 with u along v0 -> v1 and v along v0 -> v3,
so the faces, their metric extents and their UV space all come out of the
numbers the mesh came out of. A new row in pieces.json gets a lightmap with
nothing typed twice. Rotation never enters it: a texel is in piece space.

**Open question 1 is settled at 25 cm**, on the measurement it was waiting
for. Per face `ceil(extent / 0.25)` texels, never under one; the six rects
shelf-packed into one tile per piece TYPE, so every instance of a type has
the same internal layout and the allocator hands out a tile ORIGIN. The
costliest tile in the shipping table is a 2 x 2 roof at 18 x 19 texels and
the cheapest a 1 m panel at 5 x 19; a 2048 x 2048 atlas therefore holds
**12,091 roofs or 43,763 panels in 32 MB**, which clears the 10,000 pieces
constraint 2 is written round with room over. The density can go to 12.5 cm
for 4x the memory if phase 1 says the blockiness needs it; it cannot go
coarser without a 2 m wall's own face dropping under 8 texels.

**The packer wastes 44%** over the shipping table, and most of that is the
one-texel separation paid by faces thinner than a texel -- a 2 x 2 wall's
four edges are 8 x 1 each. Surrounding each rect by a gutter rather than
sharing one between neighbours cost another 20 points, which is why the
separation is shared. The mapping is CLAMPED-CENTRE (u 0 on the first
texel's centre, u 1 on the last's), so a bilinear fetch mixes only one
face's own texels at any size, with no dilation pass and no dependence on
what is in the gutter -- the separation is there for a wider filter and for
phase 1, not for bilinear.

**Allocation is BANDS.** A band is a strip the full width of the atlas and
exactly one type's tile tall, holding `kW / tile_w` slots; it is claimed
when a type runs out and never given back, and a removed piece's slot goes
on its type's free list. No fragmentation within a type, waste bounded by
one part-used band per type, O(1) either way. A piece that finds no room
gets no tile and draws at the open-ground answer; `overflow()` counts it
for the shot report and for the test, because a silent cap in this layer
has been wrong three times out of three.

**Three things cost a measurement each, and the last is the one to keep.**

- **A TYPED UAV STORE TO R11G11B10_FLOAT IS NOT GUARANTEED**, and on this
  machine it silently writes nothing. The atlas was 16 MB of it, the fill
  pass wrote nothing, every piece multiplied its sky and bounce by a
  cleared zero, and a hut rendered as a black cut-out -- which with no
  debug layer here looks exactly like a shading bug. It is
  R16G16B16A16_FLOAT (32 MB, and the fourth channel is waste) and the
  format's `UAV_TYPED_STORE` support is now asked for at init and REFUSED
  rather than drawn black.
- **A still of a building compares two captures, so it needs the exposure
  PINNED** -- a quarter of the ambient moves the meter, and then the
  comparison measures the meter.
- **AND IT NEEDS THE AMBIENT TARGET, NOT THE FRAME.** The cache scales the
  sky and the bounce and nothing else. Against the finished frame, a
  SHADED wall of the test hut is almost all haze -- its own light is a
  couple of per cent of the pixel -- and a SUNLIT one is almost all sun;
  a quarter of the ambient moved 1,307 pixels over 8 levels against a
  drift floor of 1,881, a measurement that would have passed with the
  sample deleted. On `--post-debug 7` at a fixed exposure the same
  mutation is a factor of four: **85,247 pixels, 9.2% of the frame,
  against a drift floor of 0.** CLAUDE.md's own rule, learned again the
  same way: look at the ambient target before concluding anything about
  what a surface is or is not getting.

**At the flat 1.0 the picture does not move**: 899,911 of 921,600 pixels
bit-identical to the same scene with the cache not read, no pixel over 2
levels (the multiply by one, rounded -- FXC does not emit the same
instructions either side of it). Every nits figure in `--leak-test` is
identical with `--no-build-lightmap`. Cracks 0. Walking the shipping world,
where nothing is built, 6.50 / 6.51 ms against 6.51 / 6.51; standing in
`--leak-test`'s hut, 4.391 ms against 4.389.

**The three building verdicts in `--leak-test` are still RED**, unchanged
to the digit. That is the point: phase 0 traces nothing, and phase 1 is
where they are meant to move.

## What phase 1 built, and what it decided

`cs_lm_trace` in `shaders/build_lightmap.hlsl`, the batch and the queue in
`build_lightmap.cpp`. `--no-build-trace` is the A/B. **The pixel shader did
not change**: phase 0's `ambient_light(...) * lm` was already the right
multiply, and all phase 1 does is put the right number in `lm`.

**A texel holds the COSINE-WEIGHTED SHARE OF THE OUTSIDE ITS OWN FACE CAN
SEE** -- BG_RAYS rays over a hemisphere about that face's normal, against
the pieces' own oriented boxes, with the same slab test, the same escape
and the same reach ADR-011 phase 4 left behind. One scalar.

**A scalar is enough here and was not in the volume, and that is the whole
structural win.** Decision 3 of ADR-010 had to give a cell a mean DIRECTION
because a cell of air faces no way at all, and a mean radiance alone was out
by 59%; a TEXEL belongs to one face with one normal, so the cosine weight is
applied where the rays are cast and what comes back is already the
directional answer. No payload, no reconstruction, and no cosine lobe that
takes every ceiling to black.

**And it is purely geometric, which is what the update schedule turned out
to be.** The sky's colour, the sun and the hour stay in the pixel shader;
this scalar moves only when the geometry does. So a texel is traced ONCE and
re-traced when a piece near it is placed or taken away: a dirty queue, 64
pieces a frame, and no accumulator, no history, no ray-set turn and no
temporal blend. ADR-012's first risk was "the update schedule is the real
unknown"; the answer is that there is nothing to schedule but the dirt.
`--shake` was going to be pointed at this and has nothing to find --
`--build-test` 26c captures one camera twice and gets **0 of 2,764,800
channels** different.

**The boxes are gathered round the PIECE, not round the camera.** That is
the difference between a cache and the volume it replaces: a texel's rays
want the walls near that texel, and `BuildField::gather`'s camera-centred
20 m would have made what a wall reads depend on where the player is
standing -- which was the player's actual complaint about every attempt so
far. `Structures::boxes_near` round the piece's own middle, within its
radius plus a ray's reach, capped at 512 and counted when it binds.

### The numbers

| | before | phase 1 | the bar |
| --- | --- | --- | --- |
| sealed hut | 1.1x | **17.5x** | 40x -- FAIL |
| hall, from one end | 12.2x | **4,544x** | 40x -- PASS |
| hall, a storey on top | 12.3x | **9,845x** | 40x -- PASS |
| natural sealed chamber | 0.00101 nits | 0.00101 nits | unchanged |

A doorway is worth 25.7x the sealed room. The three building verdicts were
RED by design at the end of phase 0 and two of them are now green by three
orders of magnitude. (That table is phase 1 as it stood; the hut's FAIL was
not the cache, and the section below has the numbers since.)

**THE HUT'S RESIDUE IS NOT THE CACHE, and the measurement that says so is
the one to keep.** Run with every piece's sky and bounce forced to ZERO
(`--no-build-trace --build-lightmap 0`) the sealed hut reads **1.89 nits --
the same number the trace gets**, so the cache is already at the floor its
own surfaces can reach and no amount of tracing will move it. At 23:00 the
same hut reads the histogram floor both ways. What is left by day is
therefore the SUN, on surfaces inside a room the cascades think are lit.

### The residue was the sun, and the sun was not in the shadow map

Phase 1 said to start at the sun and not at the cache. That was right, and
the sun turned out not to be on a surface at all: it was in the MIST, and
it was there because **`BuildRenderer::prepare` culled the pieces against
the CAMERA's frustum and the cascades drew that same list**. Standing in a
sealed hut, the roof over the eye and the wall behind it are not in the
camera's frustum, so they were in no shadow map -- every cascade, and every
face of every shadowed local light. The sun poured through them into the
froxels, and `cs_fog_inject` scattered 100,000 lux of it at the eye.

Four measurements got from "1.89 nits" to the line, and the shape of them
is the part worth keeping:

- **Zero the mist's SUN term and the room reads 0.00101 nits, the
  histogram floor.** Not the sky, not the bounce, not the terrain: one
  term, all of it. Taking a term out wholesale is what localises a leak;
  gating it is what hides one.
- **The sky/ground share was gated by the building's own enclosure first,
  and it moved NOTHING to four figures** -- in the hut, in the 12 m hall,
  and at twelve times the mist's density. A room is a couple of metres of
  path and the sun was a thousand times the sky over it. That gate was
  written, measured and deleted; what it would have fixed is real and is
  in gaps.md.
- **A bias of ONE METRE towards shadow changed nothing.** That is what
  says the map is empty rather than mis-sampled, and it is the measurement
  that turned this from a bias hunt into a culling bug. No constant can
  shadow a point against an occluder that was never drawn.
- **The still showed a SHAFT.** A soft diagonal boundary across the room's
  air, which is a shadow edge -- so something was casting, and something
  else was not.

**A guard that reads a surface could not have seen any of this.** Every
interior surface of a sealed room faces away from the sun, so its direct
target is zero whether the roof is in the shadow map or not; it was read as
"the cascades shadow the room" for a day. The air is the only receiver in
there with no normal to hide behind.

**And the mist kept its own copy of the shadow bias**, a flat 0.12 m, long
after that was fixed everywhere else (shadow.hlsli, 2026-12-01: 3 cm plus a
tenth of a texel). A build piece is 0.12 m thick, so the constant cancelled
a wall or a roof EXACTLY -- the same number against the same geometry that
put a bright line along every wall foot three days earlier. With the
casters fixed it is still worth 2.5x on its own (the hut 4,202x -> 10,480x,
the hall from one end 4,545x -> 9,790x), and outdoors it moves only the
shafts' edges: a misty wood at dawn differs on 5% of pixels with its mean
luma unchanged (110.41 against 110.46).

| | phase 1 | the casters fixed | the bar |
| --- | --- | --- | --- |
| sealed hut | 17.5x | **10,480x** | 40x -- PASS |
| hall, from its middle | 12.7x | **2,571x** | 40x -- PASS |
| hall, from one end | 4,544x | **9,790x** | 40x -- PASS |
| hall, a storey on top | 9,845x | **27,323x** | 40x -- PASS |
| natural sealed chamber | 0.00101 nits | 0.00101 nits | unchanged |

The sealed hut is **0.00291 nits** against the histogram floor's 0.00101,
so there is almost nothing left in it to find. `--leak-test`'s hut verdict
still says FAIL, on the LAMP alone (`ok_emit`): the emitter's light went
with ADR-011's probe volume and phase 3 is what puts it back.

**It costs nothing measurable.** Standing in the hut 4.382 ms told against
4.125 not told, which is phase 1's 4.393 / 4.125; the two-storey hall 3.085
against 2.340, which is phase 1's 3.058 / 2.292; walking the shipping
world, where nothing is built and no group is ever filled, 6.48 ms.
`--build-test` and `--craft-test` 0 failures, cracks 0.

(The hall from one end had almost none of the leak before the fix --
4,544x against a floor of 5,929x -- which fits: looking along a hall the
camera's frustum holds the far wall, and it was the near ones, behind and
above the eye, that were missing from the map.)

**Cost.** Walking the shipping world, where nothing is built, 6.49 / 6.52 ms
against 6.51 / 6.51 before. Standing in `--leak-test`'s hut 4.393 ms told
against 4.125 not told, which is phase 0's 4.391 / 4.140 -- the steady cost
is zero by construction, since an empty queue dispatches nothing. A frame
that refills the whole atlas AND retraces everything standing is +0.39 ms,
an upper bound on a batch (a real retrace refills nothing).

### Three things that cost a measurement

- **TRACING AT THE FACE'S RIM.** The uv mapping is clamped-centre, so texel
  0's centre IS the face's edge, and tracing there put the corner texel of
  every wall where it could see round the corner. The texel is traced at its
  own centre in the HALF-OPEN sense instead and read with the clamped-centre
  uv; the two differ by half a texel at the rim, which is the price of not
  sampling the corner. The sealed hut went 12.4x -> 17.5x on that line
  alone.
- **A COST MEASUREMENT UNDER VSYNC MEASURES VSYNC.** `--build-test` runs
  with it on, and the first version of the batch timing read 16.69 ms busy
  against 16.99 idle -- 60 Hz, both of them, and it could not have seen
  anything.
- **AND THEN IT WAS MEASURED TWICE MORE, WRONG BOTH TIMES.** Forty idle
  frames followed by forty busy ones had the BUSY half come out faster,
  because the scene was still settling from the captures before it;
  alternating frame by frame had it come out faster again, because with
  vsync off and two frames in flight a frame's wall time alternates with the
  swapchain's own back-pressure and the parity of the interleave landed
  exactly on it. A B A B in blocks of 150, after sixty warm-up frames, is
  what finally gave the same answer twice.

### What it looks like

The thing phase 1 exists to answer. A wall with a doorway opened, shot from
inside: the light falls off smoothly across it, the plank grain reads
through, and there is **no seam, no pattern at a probe pitch, and nothing
that changes as the camera moves** -- the three artefacts that killed
ADR-009 phase 3, ADR-010 and ADR-011. What IS visible is texel tenting where
the gradient is steepest, near the ceiling: soft rectangles about 25 cm
across, which is the density doing exactly what it was sized to do. It is
the blockiness the ADR listed as a risk, it is mild, and it is the thing to
look at again before deciding whether 12.5 cm is worth four times the
memory.

**The verdict on the decision point: a surface cache looks right.**

## What phase 3 built: a lamp lights its room again

`cs_lm_trace` keeps the nearest box along each ray instead of stopping at
the first, and where that box emits, the texel takes its radiance.
`--no-build-emit` is the A/B and the gain is a tunable, as it was.

**A TEXEL NEEDS NO DIRECTION, and that is the win again.** ADR-010 decision
3 had to store a mean DIRECTION beside the mean radiance -- a directionless
payload was out by 81% of the mean -- because a CELL OF AIR faces no way at
all and the same number had to serve every surface round it. A texel has one
normal, so the cosine is applied where the rays are cast and what comes back
is already the directional answer: `lm_ray` is a cosine-weighted hemisphere
about that face, and the mean over it times kPi is the irradiance, by the
same convention `lighting.hlsli` multiplies kSkyMean by. `bg_emit_weight`
and the second volume it needed are not wanted here at all.

**THE CHANNELS SPLIT.** Alpha is the share of the outside the face can see,
a multiplier on the sky and the bounce; RGB is what the room's own lamps put
there, coloured. A multiplier could never carry a lamp: at 23:00 the sky is
nothing, and anything times nothing is nothing. The atlas was already
R16G16B16A16 with its fourth channel called waste, so phase 3 costs no
memory and no format change.

**AND A LAMP HAS TO BE THE NEAREST BOX TO BE SEEN**, which is why the ray
returns a distance. A mask cannot tell "the lamp" from "the wall in front of
the lamp": both say the ray met a box. `bg_ray_t` has returned that distance
since ADR-010 phase 6 and survived the removal; so did `Structures::Box::em`.
Phase 3 is mostly those two being used again.

### The numbers

`--leak-test`'s lamp rows, which are the ADR's own guard for this phase:

| | phase 1 | phase 3 |
| --- | --- | --- |
| the sealed room at 23:00 | 0.00101 nits (the histogram floor) | **0.0198** |
| ... with its light not told | 0.00101 | 0.00101 |
| the ratio | 1.0x -- FAIL | **19.6x -- PASS** |
| by day | 0.00291 | 0.0384 |
| lux 2 m outside its wall | 0 | **0** |

**ALL FOUR BUILDING VERDICTS NOW PASS.** The hut's was held RED by this one
row (`ok_emit`) after the casters were fixed, and it is green.

**19.6x where ADR-011's probe volume reported 114x, and both are honest.**
That volume bounced through the near field's own probes and lit the AIR of
the room as well; this is ONE bounce onto surfaces. A room with a single
lamp is mostly indirect light, so the difference is the missing bounce and
not a fault in either. It wants a piece MATERIAL, which is the same thing
the sky-only texel has wanted since phase 1 (gaps.md).

**Cost: 0.02 ms, against the volume's 0.30.** Standing in the lit room at
1280 x 720, 4.375 ms with the lamp against 4.354 with it taken away. The
piece-level `any_emit` flag is what buys that: where nothing within reach
emits -- every room anyone has built so far -- the inner loop keeps phase
1's early-out on the first hit, so a wall with no lamp near it costs what it
cost before. Standing in the unlit hut 4.364 ms told against phase 1's
4.382; walking the shipping world 6.54 ms. `--build-test` and `--craft-test`
0 failures, cracks 0, 26c still 0 of 2,764,800 channels.

**What it looks like**, which is the half a ratio cannot report: the wall
the lamp hangs on is lit round it and falls off smoothly, the plank grain
reads through, and the side walls go dark because a flat panel seen
edge-on subtends almost nothing -- which is what a panel does. The one
wrong thing is the lamp's OWN face: a texel on it cannot see the caps
beside it, so the wood between them is black (gaps.md).

**A shader that will not compile reads as "the piece table did not load".**
`build.hlsl` failed to build for one run here and `--leak-test` reported
`VOID: the piece table did not load`, which points at the JSON; the real
error was in `build/startup.txt` under `pieces NOT loaded (no building)`.
`g_build_ok` is the table AND `init_builds`, and the message names only the
first.

## What phase 5 built: the bounce, and why a room needed it

A player built a room, stood in it and said it read as "a 1 m bilinear
interpolated lightmap - at best". Their snapshot named the fault in one
reading: **11% of that floor's pixels had EXACTLY ZERO ambient**. Not dark
-- zero. A floor texel's rays are a cosine hemisphere about UP, and in a
room with a ceiling every one of them is blocked, so a cache that stores
the share of the SKY a face can see stores nothing at all for it. There
was no gradient to interpolate, and the only structure left was where the
share crossed zero, which is a hard edge. **It was never the density**:
12.5 cm texels and 128 rays had both been tried first and neither touches
a zero.

**A ray that hits a piece now brings back what that piece passes on**:
the mean share of the FACE it entered through, times the sender's albedo.
The receiver's albedo is applied in the pixel shader as it always was.

**IT IS STILL PURELY GEOMETRIC, which is the property worth protecting.**
Every term is a share of the same sky, so a texel is still ONE SCALAR that
the pixel shader multiplies by the hour's own sky; the cache still knows
nothing about the time of day, and the schedule is still a dirty queue
with nothing temporal in it. `--build-test` 26c captures one camera twice
and gets 0 of 2,764,800 channels different, as it did before.

**A SEALED ROOM STAYS SEALED BY CONSTRUCTION, and that is the whole reason
it is the piece's own share and not a constant.** In a sealed room every
face's mean is 0, and 0 is the fixed point of the iteration. Measured:
`--leak-test`'s sealed hut is 0.00291 nits and 10,480x, unchanged to the
digit from before the bounce. The flat stand-in that was measured first --
every blocked ray worth 0.2 -- makes the room read correctly and takes
that same hut to **1.4x**, keeping 74% of the untold room, because a
constant cannot tell a wall with a lit room behind it from a wall with
nothing behind it.

### PER FACE, NOT PER PIECE

The first version stored one mean per piece and the sealed hut collapsed
to 6.8x. A wall's OUTSIDE is in daylight and its inside is not; one number
for the two is the very failure this ADR was written to end ("a 0.5 m cell
holds both faces of a 0.12 m wall and has to pick one"). So a piece keeps
six means, one per mesh face, and the slab test says which one: the entry
axis is whichever near plane is crossed LAST, which the test already takes
a max over, and the sign of it says which of that axis's two faces. That
is `bg_ray_t_face`, beside the `bg_ray_t` ADR-010 added for emitters.

**The box's faces are matched to the mesh's NUMERICALLY at init**, normal
against normal, rather than by assuming an order: `add_box` emits -x, +x,
-y, +y, -z, +z and a roof's own mesh does not use that order at all, and a
roof's gi box is its pitched PLATE. Six dot products per face per type,
once, and no match leaves -1, which bounces nothing.

### The numbers

| | phase 3 | phase 5 |
| --- | --- | --- |
| sealed hut | 10,480x | **10,480x** (the fixed point is 0) |
| hall, from its middle | 1,891x | 1,799x |
| hall, from one end | 7,027x | 5,067x |
| hall, a storey on top | 19,212x | 9,418x |
| the lamp at 23:00 | 88.8x | 88.8x |
| the player's floor, pixels with NO ambient | 27,548 | **0** |

The hall's own verdicts come down by about the geometric series, which is
right: a room with a small leak in it has that leak bounced round, and
1 / (1 - albedo) is about 1.4. Everything is still two to four orders past
the 40x bar.

**Cost.** A batch -- a full atlas refill AND a retrace of everything
standing, which is the upper bound on one frame -- is 1.48 ms against
phase 3's 1.28. Walking the shipping world, where nothing is built and the
queue is empty, 6.58 / 6.63 ms against 6.55; standing in the test hut
4.398 ms told against 4.151 not told, which is phase 3's 4.364 / 4.166.
Cracks 0, `--build-test` and `--craft-test` 0 failures.

**The iteration is the schedule.** A piece is traced `kBouncePasses` (4)
times after it is dirtied: pass 0 is the sky it sees directly and each
pass after it adds a bounce. The series is geometric in the wood's albedo,
so four is inside a per cent of the limit, and every pass is amortised at
`kJobsPerFrame` like the first. A piece that is dirtied RESTARTS its count
(`restart`), because what it bounced off may have moved.

**One bug cost an hour and is worth the line.** Phase 3 wrote `em.w = 0`
and phase 5 wrote the face map into the same spare word -- three lines
earlier. The later line won, every face mapped to face 0, and a sealed hut
read 7.4x. Two phases writing one spare word is exactly where to look when
a new term behaves as though it were constant.

## Risks

- ~~**The update schedule is the real unknown.**~~ **SETTLED in phase 1,
  and smaller than it looked**: the scalar is purely geometric, so a texel
  is traced once and only a placement can make it stale. A dirty queue, 64
  pieces a frame, nothing temporal.
- **Lag when the world changes.** A wall going up, a lamp lit, a door
  opened: the cache has to notice. The near field's dirty-box machinery
  (`build_world_changed`) already does this for four other consumers and
  is the model.
- **Atlas allocation** for 10,000 pieces of varying size. Routine, fiddly,
  and a source of bugs that look like lighting bugs.
- ~~**Texel blockiness** at face edges and on small pieces.~~ **SETTLED,
  and it was not the density.** Seen in phase 1 as soft 25 cm tenting and
  reported by a player after phase 3 as blockiness with "a very lit wall
  tile and darker ones either side". It is the 32-RAY QUANTISATION: a
  texel holds k / 32, so where two or three rays escape a room at all,
  one ray more is a half-stop, and every texel casts the same 32
  directions so the error arrives as blocks. `kLmRays` is 128.
  **Then the density, and in that order**: 12.5 cm measured FIRST, at 32
  rays, did not help -- a finer grid over a noisy signal only resolves
  the noise -- and measured again with the rays up and the bounce in, it
  is what the picture wanted. 12.5 cm on a 4096 atlas, 128 MB, and the
  reconstruction eased to C1 (smoothstep between texel centres).
  **And then the last of it was the ray set being the SAME at every
  texel**, which makes a bias rather than noise and reads as structure at
  the texel pitch. Scored by rms against a 2048-ray reference: one fixed
  set 11.20, a per-texel turn of the azimuth 4.42 (free), plus a 1-2-1
  tent inside each face 2.19, and the shipped 256 rays 1.29. A high-pass
  measure said the WORST of those was the best, because correlated error
  is smooth -- a reference is the only honest instrument here.
- **Weeks, not days.** Said here so it is not discovered at week three.

## Alternatives considered

- **Keep going with the probe lattice.** Rejected on four rounds of
  evidence in one day: each mitigation bought a factor and surfaced the
  next artefact, and the remaining one is a 7x discrepancy within a single
  room depending where the camera stands.
- **A finer volume -- 0.25 m, or probes inside build cells.** This is the
  2026-11-30 failure with a smaller number, and the lattice was never the
  proximate problem; being coarser than the geometry was. At 0.12 m walls
  it would have to go finer still, and the memory is cubic.
- **Analytic rooms: flood-fill enclosed space, treat openings as
  rectangles, evaluate the solid angle in closed form.** Genuinely
  attractive -- exact, smooth, nearly free -- and **withdrawn on
  constraint 1**: opening detection on a circular room built from freely
  rotated walls is not a rectangle problem.
- **DXR under the existing probe lattice.** Rejected: see decision 3.
- **No indoor GI at all**, Valheim's answer: interiors dark until lit. Not
  chosen, but it remains the fallback, it ships today, and with the
  exposure hold already in place it reads acceptably. If phase 1 says a
  surface cache does not look right, this is where to stop.

## Open questions

1. ~~**Texel density**, and whether it is per piece kind or derived from
   the face's area.~~ **SETTLED at 25 cm in phase 0**, derived per face
   from its own extent: see above for what it holds and what it costs.
   Whether 25 cm is fine enough to look right is phase 1's question, not
   an allocation one.
2. **What a piece's albedo is.** Inherited unanswered from ADR-010 and
   ADR-011: `grain_look`'s mean until pieces have materials (ADR-009
   decision 11b).
3. **Whether the cache also serves the AIR in a room.** The mist and haze
   need a scalar at the eye, which `BuildField::camera_enclosure` still
   provides on the CPU. A surface cache does not obviously answer it.
4. **Whether furniture gets a cache or only occludes**, which is decision
   5's tag in practice and wants a real chair to decide.

## Phase 5f: the bake, and the measurement that was poisoned

Two things, found together on 2026-12-04 after a player reported "really
bad perf for several seconds" while the cache settled.

**The trace was latency-bound, not work-bound.** `cs_lm_trace` was one
thread group per PIECE with a thread per texel, each thread walking all
of its rays in series. A small batch is one group -- 64 lanes of a card
with thousands -- so the per-frame TEXEL BUDGET, which exists to bound a
frame, was cutting the groups dispatched and starving the machine: 900
texels a frame measured 36.73 ms, and raising the budget 22x measured
51.36 ms. Eighteen times the work for 1.4x the time.

It is a group per TEXEL now, the 64 threads splitting that texel's rays
and reducing through groupshared; the denoise and the per-face means want
the whole tile, so they became a second pass (`cs_lm_filter`, a group per
piece). A full atlas refill and a retrace of twenty pieces in one frame
is **5.99 ms against 4.28 idle**, where the same work was 36.73, and the
budget rises to 20,000 texels so a room settles in four frames.

A related correctness fix: the bounce queue swapped the next pass in the
moment the current one drained, which could be mid-batch, so a pass could
be traced against means the filter had not written yet. The batch now
stops when a sweep drains -- a sweep boundary is a frame boundary -- so
the iteration is exact whatever the budget.

**And every rms number phases 5c and 5e recorded was measured against a
still taken before the cache had settled.** The settle fix landed in the
same hour as those measurements and nobody re-ran them. An untraced texel
holds the fill value 1.0, which is open ground, so the "reference" was
mostly pieces lit as though they stood in a field; the error scale
(11.20 down to 1.29) was an artefact of that, and the ray count, the
filter and the texel size were all chosen against it.

A reference is the estimator at a high sample count, with no filtering
**and fully converged**. Measured that way, from one binary:

| variant | rms | darkest band |
| --- | --- | --- |
| one ray set for every texel | 1.15 | 12.2% |
| no filter | 1.31 | 13.2% |
| 256 rays, 5 x 5 stopped tent | 0.73 | 7.1% |
| 1024 rays, 5 x 5 stopped tent | 0.44 | 3.5% |
| 25 cm texels (32 MB) instead of 12.5 | 1.31 | 6.9% |

A tenth of the old numbers, and the ranking survives: correlated error
first, then the filter, then samples. The new reading is the last row:
**the grid limits how well a gradient is carried and the rays limit the
dark end's relative noise**, and only the second is what reads as
pixelation. The lamp converged by 256 rays (158.4x against 1024's
157.3x), so phase 3's "still climbing at 128" does not extend.

1024 rays and 12.5 cm ship: 256 is visually indistinguishable and four
times cheaper to bake, but the bake stopped being the constraint and the
dark band is what a player calls noise.

How this was found is worth the line: a restructure that is bit-identical
by construction scored *worse* against the old baseline, and `git stash`
on HEAD reproduced the "regression" exactly. **A baseline that moves when
nothing changed is a broken baseline, not a regression.**
