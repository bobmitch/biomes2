# ADR-008: Particles, ambient fields, and smoke as a medium

Status: **accepted**, 2026-11-28. Phases 1 to 7 are built
(`engine/particles/`); decals are not.

**A medium is not a fluid simulation and is not trying to be one.**
Physical correctness is not the goal here: fixed constants and simple
behaviour are the goal, and what a medium owes is that it honours the wind
wherever the wind reaches it, looks convincing, collects under a ceiling
and leaves by an opening in a way that reads as plausible, and dies in
finite time so the simulation cannot grow without bound. Numerical
accuracy is explicitly NOT a place to spend effort; the alternatives at
the end say what was considered and left.
Everything below is the plan, with what building it changed marked **BUILT**
in place. Tuning goes in data (decision 3), never in the golden hash:
nothing here is upstream of it.

Amended twice the same day, before any code. First after *"is this open
ended enough to accommodate ideas we have not had yet?"* -- which it was
not: the architecture held, but the INTERFACE had been written around the
six effects that prompted it, so kinds became data (decision 3), ambient
fields became a category of their own (decision 5), and what the design
forecloses was written down (decision 13). Then after *"can particles act
as light sources?"* -- which decision 4 had forbidden outright and should
not have: decision 7 is the answer, and media gained an emission channel
(decision 6). The reasoning for each is kept in "Alternatives considered",
so the arguments are not had twice.

## Context

The world has fires, falling trees, an axe that bites wood and blows that
land on flesh, and nothing in the air to show for any of it. Wanted, in
rough order of how soon: sparks off a fire, leaves shaken loose when a tree
is struck, dust when one comes down, wood chips from the axe, blood from a
blow, and **smoke** -- which is not like the others.

**Those six are the occasion for this design, not its specification.**
Playtesting will invent effects nobody has thought of, and a system where a
new effect costs a rebuild stops accumulating ideas. Decision 3 exists
entirely because of that.

What already exists and shapes every decision here:

- **A shared gust field.** `engine/render/wind.h` compiles as C++ AND HLSL
  and is sampled at `p - drift`, so a gust is seen to cross a meadow and
  then a wood at the air's own speed. Grass, trees and the sea already read
  it. Anything blown must read the same one, or a gust crosses a wood
  without touching the smoke standing in it.
- **A camera-centred volume of the world as it is now.** The near field
  (`engine/render/near_field.h`) keeps 128 x 64 x 128 voxels of 1 m --
  the field plus the player's edits -- as occupancy with mips to 16 m
  (`g_nf_occ`, t27), toroidal, refilled a block at a time as the camera
  moves. One fetch says whether a point is solid.
- **A per-column map of the real top surface** (`g_nf_top`, t28), read by
  `nf_depth(p, out dh)`: how far a point is under the rock over it.
  Indoor/outdoor is already a texture fetch, per point.
- **A flood that knows the way out.** `engine/render/sky_access.h` gives
  every air cell under the top surface the length of the **shortest path
  through air to the open sky**, exact within the reach
  (`underground.sky_reach_m`, 96 m), `kNoSky` (255) past it or sealed. It
  runs on its own thread, in 8 m blocks of 512 cells, and an edit forgets
  only the cells it can have changed. The GPU holds it as a byte a voxel
  (`u_sky`).
- **A lit, temporally stable froxel volume.** `cs_fog_inject` (fog.hlsl,
  160 x 90 x 128 froxels, log-spaced to 6 km) already gives each froxel the
  sun through the cascades and the clouds' shadow, the sky and ground
  through the near field's own openness, **every local light in its cluster
  through that light's own shadow**, the lightning flash, and a reprojected
  1:12 history. `cs_fog_integrate` accumulates it front to back and the
  composite applies it at each pixel's view depth.
- **A precedent for each category.** Rain (`engine/render/rain.h`) is
  100,000 stateless drops, a pure hash of index and time wrapped into a box
  round the camera -- which is decision 5 already built, for one effect.
  The trample map (`engine/foliage/trample.{h,cpp}`) is world state in a
  toroidal texture with two decay rates, and its budget rule is the one
  decision 3 borrows. Foliage bakes tiles and emits from them on the GPU.
- **Data tables with behaviour in Lua are how this codebase extends.**
  Biomes, trees, rocks and forage in `archetypes.json`; items in
  `items.json`; creatures in `creatures.json` with their behaviour in
  `game/scripts/creatures/*.lua` against a documented `engine.*` surface
  (`engine/ui/script_api.h`). Particles are not special.
- **Three scene targets.** Since the wet world every scene PSO declares
  direct, ambient and the puddle mask (`scene_out.hlsli`); the targets'
  ALPHA carries how much contact shadow and AO a surface takes.

## Decisions

### 1. Three categories, not one system -- split by physics, not by name

A spark, a chip, a leaf, a dust mote and a blood droplet are one thing: an
independent point, spawned at a moment, with a velocity and a lifetime,
aware of nothing but the ground. Snow, pollen, ash fall and fireflies are
NOT that -- they have no spawn moment and no lifetime; they are a field
that simply exists wherever the player is. Smoke is neither: it occupies
space, occludes what is behind it, and has to know where the walls and the
exits are.

Three different answers to "what is stored", so three implementations:

| | layer | state | drawn as |
| --- | --- | --- | --- |
| A | **the substrate** | none; it is four queries | -- |
| B | **ballistic** | a persistent buffer, spawned and freed | unsorted cards |
| C | **ambient fields** | **none** -- a hash of index and time | unsorted cards |
| D | **media** | a sparse world grid | the mist's froxels |

The split is physical, not a taxonomy of today's effects, which is why it
should survive effects nobody has named yet. **A shape that fits none of
them is a fourth renderer over the same substrate, not a tweak** -- see
decision 13 for the two already known.

### 2. Layer A, the substrate: `engine/particles/environment.h`

Ordinary C++ that also compiles as HLSL, in the style of `water_wave.h`,
`wind.h` and `tree_sway.h`. Four questions, one answer each, the same
answer on the CPU and the GPU, read by all three layers above it:

| question | what it reads |
| --- | --- |
| the wind here | `wind_gust_at(p - drift, ...)`, the field everything else bends in |
| indoors or out | `nf_depth(p, dh)`: how far under the real top surface |
| is this solid | `g_nf_occ`, 1 m occupancy with mips |
| the way out | `u_sky`: metres to the sky by path |

These are facts about the WORLD, not about any effect, which is why this
layer is expected to outlast everything built on it.

**Indoor/outdoor is NOT a raycast from the emitter.** `nf_depth` answers it
per PARTICLE for one fetch, and per particle is the answer that is wanted:
smoke leaving a cave mouth should take the wind up gradually across the
threshold, not all at once when the emitter's ray clears the rock. Past the
near field's 128 m volume, fall back to the heightfield GI's top map and
the canopy map's vertical transmittance -- which is also the "under crowns,
so less wind" answer, and is what the rain already uses to keep drops out
from under a canopy.

Sharing the header is the point. A second copy of a formula drifting from
the first is this codebase's recurring bug: it is why `wind.h` and
`tree_sway.h` were lifted out of their shaders in the first place.

### 3. A KIND IS A ROW OF DATA, not a C++ type

**This is the decision that makes the rest open-ended, and the one the
first draft left implicit.** `game/data/particles.json`, beside
`items.json` and `creatures.json`, one row per kind:

```json
"wood_chip": {
  "layer": "ballistic",
  "draw":  "cutout",
  "mesh":  "chip",
  "life_s": [2.0, 4.0],
  "emit":  { "shape": "cone", "half_angle_deg": 35,
             "speed": [2.0, 5.0], "count": [6, 12] },
  "forces": ["gravity", "drag", "wind"],
  "collide": "bounce",
  "restitution": 0.25,
  "on_hit": { "kind": "dust_puff", "chance": 0.3 },
  "budget": 2000
}
```

The C++ knows a **closed vocabulary of modules** -- emit shapes, forces,
collision responses, draw modes -- and the row composes them. **A new
effect is a row and zero C++.** A genuinely new MODULE is C++, and that is
meant to be the rare case; if it stops being rare the vocabulary is wrong.

Three things follow, all of which are cheap now and awkward later:

- **Anyone can emit, from either language.** One public
  `ParticleSystem::emit(id, where, ...)`, plus `engine.emit(id, x, y, z)`
  on the Lua surface next to `engine.player()` and `engine.messages()`, so
  a creature behaviour or a gameplay script invents effects with no
  rebuild. `land_swing`, `impacts_frame`, the crown shed, `bumps()`,
  `Piece::struck` and `on_hurt` are then simply **the first six callers**,
  not a fixed list.
- **`where` is a TRANSFORM, optionally ATTACHED.** A fixed world point
  cannot express fire on a burning creature, blood dripping from a wounded
  mob, or smoke off the torch in a moving hand. An emitter may name a
  body, or a creature and a bone, and the system moves it each frame --
  `set_torch_anchor` already does exactly this for the carried light.
- **`on_hit` names another kind, so particles emit particles.** A chip
  striking stone throws a puff; a droplet hitting ground leaves a decal
  (when decals exist); a spark landing in dry grass starts a fire (when
  fire spreads). **Combinations nobody anticipated become data rather than
  code**, which is the whole point of the exercise.

**With that comes a budget, or a playtester will tank the frame.** Every
row carries one, there is a global cap, and the rule is the trample map's,
which already solved this: *"The order is the budget: 64 capsules a frame,
player first, because `add` stops when it is full."* Effects the player
caused outrank ambience. A kind over its cap drops the oldest, never the
newest -- a burst must always show something.

### 4. Layer B, ballistic particles

GPU-simulated, persistent buffer, CPU-fed spawn queue.

- **Spawn on the CPU, simulate on the GPU.** Unlike tree placement, nothing
  here is gameplay-authoritative -- no particle is ever chopped, picked or
  saved -- so there is no reason to keep the simulation on the CPU. The
  game pushes `{kind, transform, count, seed}` into a ring buffer; a
  compute pass appends to a free list and a second integrates every live
  particle.
- **Lit through `lighting.hlsli` like everything else** -- `gi_diffuse`,
  the local lights' cluster walk, the near field's probes -- so a chip in a
  cave is dark and a chip by a campfire is lit. Emissive kinds (sparks)
  skip it: additive, ambient alpha 0 so GTAO does not darken them.
  **Emissive and illuminating are different things**: by default such a
  kind is bright on screen and lights nothing around it. What it takes to
  actually cast light, and what that costs, is decision 7 -- which the
  first draft got wrong by forbidding it outright.
- **Three scene targets, like every other scene PSO**, with the puddle mask
  written zero: a chip falling over a puddle should clear it, as grass and
  rock do.
- **BUILT, and the one thing the plan did not say: the ADDITIVE pass is
  recorded LAST of the scene, after the ground cover.** Emissive kinds are
  blended and must not write depth -- a glow has no business occluding what
  is behind it -- so they leave the depth buffer holding whatever was there
  before, which near the camera is the distant ground. Recorded with the
  cutout pass among the opaque geometry, every pass that follows (forage,
  the character, the trees and their prepass, the ground cover) passes its
  own depth test against that untouched depth and paints over them. That
  cost a day of looking at the PSO, the blend state and the pixel shader,
  all of which were correct. Blended last is the ordinary rule; additive
  being commutative is why these still sort among THEMSELVES not at all,
  which is the property decision 13 depends on.
- **BUILT: the vocabulary grew by three, all of them parameters of modules
  that already existed rather than new modules** -- which is the test
  decision 3 set itself. A `cloud` draw mode (decision 13); a `flutter`
  force, because drag can only pull a particle towards the air's own motion
  and so cannot make a leaf sheer as it falls; and an emitter RADIUS, which
  is the one that says something about the interface. A fire is half a
  metre across and a torch is not, and both throw the same `spark` row, so
  the scatter of a burst's origin belongs to the EMITTER and not to the
  kind: it is an argument to `emit`, with the row's `emit.radius_m` as the
  fallback for a caller that has no opinion. Decision 3's `where` was
  already "a TRANSFORM, optionally ATTACHED"; this is the first piece of
  that transform to be wanted, and it was wanted within a day of play.
- **BUILT, and it took a player to see it: an emissive kind cannot be
  authored in absolute nits alone.** A spark reads as an ember only while
  its luminance is within a stop or two of where the exposure clips --
  beside a campfire at night that is tens of nits, and at noon it is
  thousands. One constant is either invisible by day or white by night, and
  no tonemap setting changes that, because the RATIO to the scene is what
  decides and exposure cannot alter a ratio. Sparks are tuned for night,
  where fires are. A kind that must read in both would need its brightness
  relative to the adapted exposure, which is a departure from ADR-004 L1's
  "everything in physical units" and should be taken deliberately if ever.
- **BUILT: what the layer costs to test.** A pixel count over the whole
  layer cannot tell the two passes apart -- it read the same with the
  additive pass drawing nothing at all. Each draw mode needs its own A/B
  (one capture per pass suppressed) and its own subject in frame, and the
  captures must be compared with their NEIGHBOURS, because successive
  captures of one scene drift and the drift grows with how far apart they
  are. `--gpu-profile`'s pipeline statistics answer "did this draw
  rasterise anything" outright and should be the FIRST instrument reached
  for, not the last.
- **Collision against the occupancy volume**: one fetch, bounce, friction,
  settle, then `on_hit`. Past the volume, the heightfield GI's top map, as
  the rain's splashes already do.
- **Budget: ~0.2 ms at 1440p** for tens of thousands, measured with
  `--shot ... --gpu-profile` under its own mark.

### 5. Layer C, ambient fields: stateless, and already prototyped

Snow, pollen, ash fall, drifting spores, fireflies, insects over a bog.
These have no spawn event and no lifetime: they are everywhere the player
is, always. Running them through a spawn queue and a free list would be
strictly worse than what the rain already does.

**So they are the rain's pattern, generalised**: a pure hash of index and
time, wrapped into a box round the camera, nothing stored, 100,000 of them
for a fraction of a millisecond. A row in `particles.json` with
`"layer": "ambient"` gives the box, the count, the fall and drift, and the
draw -- and a **where**: a biome weight, an altitude band, a weather
condition, or a distance from something (ash near a volcano, snow in
glacier, pollen in meadows in spring). Density is a field evaluated at the
camera, not a spawn decision.

This category was missing from the first draft entirely, which is how a
design gets quietly tied to its examples: all six founding effects happen
to be Layer B or D.

**BUILT** (`engine/particles/ambient.{h,cpp}`, `shaders/ambient.hlsl`),
and what building it settled:

- **The `where` is split in two, and the half that names biomes is not in
  particles.json.** Invariant 7 forbids naming a biome in engine code, and
  a table the engine owns is the same thing: so a biome's OWN row in
  archetypes.json carries `"ambient": {"pollen": 1.0}`, exactly as it
  carries `fog`, `trees` and `forage`, and the kind's row carries only
  what it IS -- the box, the count, the fall, the sway -- plus the parts of
  the `where` that are not about biomes (an altitude band, an hour window,
  a rain ceiling). `AmbientField` re-parses archetypes.json for that block
  the way `FogMap` re-parses it for `fog`: worldgen's own loader is
  untouched, so nothing in layer C can reach the golden hash.
- **The density is blended with the SAME weights layer 4 mixes heights
  with** (`worldgen::biome_mix` at the camera's column), so a field fades
  across a biome boundary exactly as the ground under it does.
- **Transport is the MEAN wind, and the gust drives the SWAY.** A closed
  form in time is what makes "nothing stored" possible, and a gust that
  varies with position cannot be integrated without state. So the gust
  field is read at the mote's own place and decides how hard it is thrown
  about, which is enough for a gust to be seen crossing the pollen as it
  crosses the grass -- the thing decision 2 asks for -- without a frame of
  state anywhere.
- **`pt_cover` is layer C's first outside caller**, and it is the
  substrate working as designed: the SAMPLING is per caller (the ambient
  draw reads `g_nf_top` off the terrain's root where the ballistic pass
  reads its own binding) and the MEANING is `environment.h`'s, written
  once. A mote drifting into a cave mouth thins out across the threshold
  rather than vanishing at a line, because cover is a ramp.
- **A mote is not a plate, and a mote in the shade is not there.** Two
  measurements, in this order. A shaded mote came out (45, 59, 59) against
  air at (100, 125, 125) and read as a speck of dirt on the lens -- so the
  ambient term was doubled, on the honest grounds that a mote intercepts
  light from every direction where a surface gets a hemisphere. That moved
  it to (50, 68, 58) and no further: **a mote's light is not the ambient,
  it is the SUN it scatters**. Hard alpha (decision 13) spends whole
  pixels and cannot draw "slightly darker than the background", so a mote
  with no sun on it has no business being drawn at all. Its coverage now
  goes with how sunlit it is, and pollen appears where pollen is actually
  seen: in the beams and in the open, gone under a crown. Sunlit motes
  were already right at (232, 224, 186), which is why the sun term was
  never touched.
- **Sub-pixel is handled the rain's way**: a mote is never drawn thinner
  than about a pixel and the coverage it did not earn is taken back
  stochastically, in the card (not on the screen -- the willow's lesson),
  which TAA resolves. Without it a 3 cm mote at 3 m was a nine-pixel dark
  blob and the same mote at 20 m was aliasing.
- **Cost: 0.037 ms at 1440p for 18,000 motes**, and the frame is within
  run-to-run noise (5.716 ms against 5.835 with the field off -- the
  measurement that matters is the pass's own). Which is what this
  category was for.

### 6. Layer D, media: a sparse world grid

**Smoke is the first instance of this layer, not the layer.** Density,
temperature and albedo advected against walls describes steam, a dust
cloud in a collapsing cave, poison gas, a fog bank off the sea and cave
damp equally well -- different numbers, same code. The code should be
named for the medium, not for smoke.

State is density and temperature, 1 m cells, in **sparse 8 m blocks -- the
sky access flood's own block size** (`SkyAccess::kBrick`, 512 cells), so a
block's escape data is the result that already exists for it. Blocks are
allocated only where there is medium, only within the near field's reach,
and freed when they empty.

Advection is semi-Lagrangian: one backtrace, one fetch, CFL-clamped.
Temperature decays and buoyancy follows it, so a plume rises fast at the
fire and lazily at its top. The velocity is **derived, not solved** --
there is no pressure projection and no fluid simulation. A medium with
negative buoyancy (gas heavier than air) pools in hollows by the same
arithmetic with the sign flipped, which is free and worth having.

**BUILT** (`medium.{h,cpp}`, `shaders/medium.hlsl`), and four things it
settled:

- **The store is DENSE and the sparsity is in the DISPATCH.** 128 x 64 x
  128 cells of density and temperature is 4 MB a buffer, less than one of
  the scans, and an allocator to save it would cost more to write and far
  more to debug than the memory is worth. What actually matters is the
  WORK, and that is per 8 m block: a block with nothing in it, and no
  neighbour with anything, is never dispatched. Measured at 1440p: **0.019
  ms with a plume over a campfire (45 blocks live), 0.010 ms in a world
  with no fire in it at all.**
- **It shares the near field's window exactly** -- the same origin, the
  same cells, toroidal the same way -- so phase 7's walls (the occupancy
  volume) and escape routes (the sky-access flood) will line up with it
  cell for cell without a second addressing scheme.
- **A source smaller than a cell EVAPORATES**, and that is the thing to
  know before tuning one. A campfire authored as a 0.5 m ball on a 1 m
  grid put about 0.005 of density into one cell; the next frame's
  semi-Lagrangian fetch split it over eight neighbours, each fell under
  the "this cell is empty" epsilon, and the whole plume vanished with the
  block list reading 0. A source has to be at least a cell or two across
  AND dense enough to survive the splitting: 1.1 m and twenty-two units a
  second, which is a quantity with no physical meaning and is simply what
  that grid needs.
- **The semi-Lagrangian smear is the look's ceiling.** Six seconds is 180
  advection steps and each one is a trilinear fetch, so a campfire's plume
  arrives soft and wide rather than as a crisp column. That is decision 9's
  own prediction -- the crisp first metre belongs in Layer B -- and not a
  bug to tune out.

**A medium carries EMISSION as well as density and albedo**, one more
channel, and it is what makes flame possible at all. Fire is a hot
emissive medium: without an emission term a flame can only be faked as a
grey cloud with a light hidden inside it. In `cs_fog_inject` an emissive
froxel simply adds its radiance before the phase-weighted sum, so it is
volumetrically self-illuminated, it glows through its own smoke, and it
needs no light slot to look right. **It still lights nothing around it**
-- for that it wants one local light beside it, which is decision 7, and
the division of labour there is the point: the emission is the LOOK, the
light is the ILLUMINATION, and trying to make either do both is what
makes fire look wrong.

### 7. Particles as light sources: three tiers, one budget

**Emissive and illuminating are different things**, and the first draft
collapsed them by ruling that "a spark must not become a real light". That
is right as a DEFAULT and wrong as a rule: it would have had someone
reinventing from scratch a pattern that is already in the tree, or
concluding the engine could not do this at all.

**The precedent is the glow mushrooms**, whose header describes almost
exactly what a particle group wants: *"each cluster is one local light at
its middle... its lumens the mushrooms LEFT times `lumens_each`, shadowed
like any other so it does not light through rock -- while it is among the
24 most important (lumens over distance squared)."* One light for nine
mushrooms, dimming as they are picked. A spark burst is the same shape: a
group of emitters inside a metre or two, dimming as it dies.

So a row in `particles.json` may carry a `light`, and there are three
tiers:

| `light` | what it does | cost |
| --- | --- | --- |
| *(absent)* | additive emissive: bright on screen, illuminates nothing | free |
| `"group"` | ONE light at the live particles' centroid, lumens summed | 1 slot of 256 |
| `"each"` | one light per particle, hard-capped at a few | 1 slot each |

- **`"group"` is the default for anything bursty**, and it is very nearly
  free visually: at any distance where a shower's illumination reads at
  all, the shower is smaller than its own falloff, so a point at the
  centroid and the true sum are indistinguishable.
- **BUILT, and the plan had the grouping wrong: a group is an EMITTER, not
  a kind.** "ONE light at the live particles' centroid" reads as one light
  per ROW, and that is wrong the moment two campfires throw the same
  `spark` row -- the centroid of every spark in the world hangs in the air
  between them, lighting neither fire. So `max_lights` is how many GROUPS
  the kind may hold, the CPU picks a burst's group when it queues it (it is
  the one place the emitter is known: within two metres of a group's last
  origin joins it, else a free slot, else the dimmest -- the trample map's
  budget rule again), and the index rides in three spare bits of the
  particle's kind word, as the cut and the draw mode already ride in
  theirs. A `spark` row with six groups gives a light to each of six fires.
- **BUILT: the REDUCTION is on the GPU, and the light is a frame late.**
  The centroid and the live count are facts about the simulation, and the
  simulation is on the GPU; the alternative was for the CPU to model what
  its own bursts were doing from their emit times and the row's life range,
  which is a second copy of the simulation free to drift from the first --
  the bug `environment.h` exists to prevent. One thread group per group
  slot, striding the kind's ring; the result is copied back and read when
  that frame index comes round, which is the light-stats contract already
  in `record_lights`. A frame or two on a shower that lives a second is not
  visible, and the arithmetic is checkable: `--particle-test` section D
  compares the GPU's centroid with the CPU's own mean over the same pool.
- **BUILT, and loud rather than silent: a lighting kind may not be an
  `on_hit` target.** An `on_hit` burst is spawned on the GPU from a
  collision the CPU never sees, so its particles would have no emitter
  group and would light nothing -- quietly. The loader refuses it, as it
  refuses an unbuilt layer and for the same reason. Giving a hit a group of
  its own is real work, not a line.
- **BUILT, and a trap worth naming: a particle light must not call itself a
  flame.** `flicker` is the engine's own word for one, and `spark_frame`
  throws a spark burst off every light with it -- so a spark group's light
  claiming to flicker would throw sparks off itself, for ever.
- **`"each"` is real but small** -- a thrown torch, a dropped ember, a
  single magic bolt. Two to four, not two hundred.
- **Thousands of individually lighting particles are not a budget to tune
  but a structural impossibility.** The clustered forward path is O(lights
  in the cluster) per pixel; `--lights-report` already measures 255
  campfires at 46.5 lights per lit cluster costing 4.42 ms, and 256 is the
  whole budget, which fires and torches need. Anyone wanting "every ember
  lights the ground" is asking for a different technique -- light the
  ground from the MEDIUM, or splat into an irradiance volume -- not for
  more slots.

**What a group light gets for free**, because it is an ordinary
`LocalLightGpu` and nothing about it is special:

- **volumetric glow** -- `cs_fog_inject` walks every light in the froxel's
  cluster with its own shadow;
- **bounce on nearby walls** -- the near field's fine hits are lit by the
  frame's first 32 shadowed lights;
- **terrain, trees and grass**, which already walk their pixel's cluster.

Movement is handled too: `LocalLightGpu` carries `moving` ("moved within
60 frames... the near field's far hits skip it"), and the fast-light path
gives probes within 10 m a 0.1 s memory so the bounce tracks instead of
lagging. That machinery exists because of the carried torch, and a spark
shower is the same problem.

The rules, which are what keep this from eating the frame:

- **Particle lights enter the EXISTING importance sort** -- lumens over
  distance squared -- as ordinary lights, with no reserved budget of their
  own. A fire 5 m away then beats a spark shower 40 m away automatically,
  and there is no second budget to balance against the first.
- **Unshadowed by default**, so they light through walls. For a burst a
  metre from the fire that threw it, nobody will see that. Shadowed is
  opt-in and stays rare: 24 slots, and 64 campfires cost 2.98 ms
  unshadowed against 3.55 with eight shadowed.
- **Every row declares a maximum light count and a lumens ceiling**,
  enforced like the per-kind particle budget of decision 3.

**Fire wants three mechanisms, not one**, and this is the clearest case
for the whole split: the LIGHT is a single well-placed local light (which
campfires already have), the LOOK is an emissive medium (decision 6), and
the SPARKS are emissive-only particles lighting nothing. Each does the one
thing it is good at, and none pretends to be the others.

### 8. Fill and spill: the sky-access gradient IS the escape route

Per cell, in order:

1. **Buoyancy up**, proportional to temperature.
2. **Blocked above?** One occupancy fetch. If so, spread laterally along
   the ceiling instead -- which is what fills a chamber from the top down,
   as real smoke does.
3. **The lateral direction is down the sky-access gradient.** Medium that
   cannot rise follows decreasing distance-to-sky and arrives at the exit.
   This is the whole fill-and-spill mechanic and **the data is already
   built, already threaded, already edit-aware**.
4. **`kNoSky` means it simply fills.** Sealed, or no exit within 96 m: the
   smoke has nowhere to go and the chamber fills. That is correct, and it
   is a mechanic -- smoke yourself out of your own cave, then dig a vent.
5. **Outdoors** (`nf_depth` says nothing is over it) buoyancy hands over to
   the wind field and the plume drifts and shears.

The gradient is a good escape route and not a perfect one: it points at the
NEAREST opening, which may be below the smoke, where real smoke would hold
at the ceiling and only sink once the chamber was full. Buoyancy running
first is what keeps that honest -- the gradient is only consulted once a
cell cannot rise.

**BUILT, and the finding that got it there is worth the space, because
the first reading of it was wrong in three documents.**

The plume used to stop dead a couple of metres over the fire, and that was
filed as "it dilutes before it reaches the roof" -- an INFERENCE, from
probes at 1.0 m (2.58), 2.5 m (0.75) and 4.5 m (rock) with nothing in
between. Probing the whole column says otherwise: 2.58, 1.55, 0.75, then
**exactly 0.000 in the topmost air cell**, every tick, for ever. Not a
tail: a cliff.

**The cell under the ceiling was the one cell that could never be filled.**
This advection is BACKWARD -- a cell does not push its medium on, it PULLS
from wherever its own velocity came from -- and decision 8 above reads
naturally as "blocked above, so it spreads sideways INSTEAD". Written that
way the ceiling cell has a purely horizontal velocity, so it pulls only
from its empty neighbours, and nothing can ever arrive from below. The
rise always stands now, and the roof stops the medium by being ROCK: the
cell above is solid, holds nothing, and is written empty. Blocked above
only ADDS the run along the ceiling.

Three more things the measurements asked for:

- **Under a roof is a BAND, not a cell.** A round tunnel's topmost air cell
  is a ridge one cell wide with rock either side, so a spill that only
  runs where the cell directly above is solid has nowhere to go -- every
  horizontal neighbour is rock. Two cells of headroom is what makes the
  whole top of a tunnel run along it.
- **A source is a COLUMN, not a ball.** What lifts a fire's plume is
  entrainment, which this layer does not model and is not going to, so the
  column is injected: a vertical capsule a couple of metres tall, hot at
  its base and cooling up it. The same modelling move phase 3 made when a
  spark burst gained an emitter radius rather than hoping the simulation
  would scatter one.
- **The spill's speed is FIXED**, in metres a second, and not a share of
  the buoyancy the roof denied: a speed derived from a temperature the
  grid has already diluted away is how the spill came to be worth
  centimetres a second. 1.6 m/s, and faster is WORSE -- at 4 m/s the layer
  is swept out from under the fire before it can build up and three metres
  along a room went from 0.134 to 0.035.

**What it does now**, measured in a room the test digs itself:

| | open sky | roofed, with a way out | sealed |
| --- | --- | --- | --- |
| over the fire, 1 m | 2.29 | 2.29 | 3.08 |
| under the roof, 3.4 m | -- | 0.22 | 1.07 |
| 3 m along the ceiling | -- | 0.13 | 0.00 |
| downwind / upwind at 1.5 m | 0.48 / 0.00 | -- | -- |

In the open it rises and leans downwind; roofed it collects under the roof
and runs along it towards the way out; sealed it collects and stays, which
is decision 8's "`kNoSky` means it simply fills" and is a mechanic. The
ceiling layer attenuates about threefold a metre (0.53, 0.43, 0.13 at one,
two, three metres), so it is thin by six metres and nothing by eight: that
is the advection's per-tick loss, it is reported rather than asserted, and
the alternatives below say why it is not being chased.

### 9. Media are drawn by the mist, not by cards

The medium raises `sigma_t` in `cs_fog_inject` and carries its own albedo
(soot is dark, steam is not). Free, by doing it there:

- the fire lighting its own column from inside, through the local lights'
  cluster walk that kernel already does, each with its own shadow;
- the sun, the cascades and the clouds' shadow, so a plume in the open is
  lit from the right side and shadows itself;
- correct depth compositing against the whole scene, and the temporal
  history, so it does not boil;
- **no sorting, and no overdraw** -- the cost is the froxel count, not the
  amount of smoke. This engine has fought translucent overdraw hard enough
  in the trees to be worth avoiding by construction;
- a seamless meeting with the mist that is already there, instead of a
  visible edge where one system's fog stops and another's starts;
- **genuine occlusion**, which cards fighting a depth prepass cannot give.

**Its one weakness, and the fix.** Froxels are view-aligned and log-spaced,
so the crisp curling first metre over a flame will be blobby. Put that bit
in Layer B as a handful of ordinary lit cards: a volumetric column with
particle wisps at its source. The hand-over is by distance from the
emitter, not by distance from the camera.

### 10. Distance LOD is not optional

Sky access is requested per 8 m block round the camera and the occupancy
volume is 128 m across. A fire 500 m away has neither. Three tiers:

| distance | the medium |
| --- | --- |
| inside the volume | the grid: buoyancy, walls, fill and spill |
| past it, in view | a cheap drifting plume injected straight into the froxels, no grid |
| far | nothing, or a billboard column under the haze |

The expensive treatment applies only where the player can walk into the
smoke, which is the only place the difference can be seen.

### 11. Buildings must be VOXELISED -- not necessarily stored as voxels

**Noted now, deferred by agreement; nothing is built for it.**

Fill and spill ride entirely on the occupancy volume and the sky-access
flood, and today **both read the field plus the EDIT STORE** -- the field
at a 1 m voxel, the player's edits at the 1 m lattice points. A building
invisible to both means smoke pours straight through its walls (and, worse
and sooner, the near field's probes light the inside of a hut with open
sky).

`docs/gaps.md` already leans the other way for good reasons: *"NPCs and
player constructions will NOT edit voxels; constructions are expected to be
their own layer."* **That is not in conflict with this**, and the
distinction matters: smoke needs buildings VOXELISED, not STORED as voxels.

**The precedent is the navmesh, which already does exactly this.**
`engine/nav/nav_tile.h` keeps no props in the field: the main thread
GATHERS the trunks, rocks, stumps and resting logs, hands the worker a flat
list, and the worker stamps them as solid spans inflated by a whole cell.
The worker never touches engine state. A building layer of its own can feed
the same kind of list to two more consumers:

- **the near field's fill**, where a block's cells are evaluated -- a cell
  inside a building's hull is written solid, as an edit would be;
- **the sky-access flood's batch**, which already reads the edit store
  under a shared lock and can take buildings as a third source.

What buildings must then offer is small and nothing they would not want
anyway: a cheap "is this 1 m cell inside something solid" query over a box,
and a **generation that bumps when one is placed, changed or destroyed** --
at which point the flood forgets the cells within reach of it, which is the
machinery a dig already uses. A building that MOVES would re-flood, so
moving structures are the case to think about before allowing them.

None of this is work the smoke imposes on its own: **the navmesh needs
buildings stamped regardless**, or creatures will path through walls. Smoke
is a second consumer of one stamp list.

It blocks nothing here. Smoke in caves and in dug tunnels works with what
is in the tree today.

### 12. Decals are a separate feature, named here and not decided

"Blood splats" is two features. The airborne droplets are Layer B. The
mark that stays on the ground is a decal, and there is no decal system.

The trample map is the precedent for the shape it should take: a toroidal
camera-centred texture of world state with a decay, read by whichever
shader is already drawing that surface -- which costs one fetch in shaders
that already run, needs no new draw and no sorting, and forgets anything
that scrolls past its edge. Blood, scorch marks and char all fit it.
`on_hit` (decision 3) is how a particle would ask for one. Not decided
here.

### 13. What this design does NOT support, said plainly

So that it is a known cost rather than a discovery mid-playtest:

- **Soft alpha.** Layers B and C sort nothing, which is only free because
  additive blending is order-independent and alpha-TESTED cutouts write
  depth. **What is excluded is soft, semi-transparent alpha** -- and it
  went unnoticed in the first draft precisely because all six founding
  effects are cutouts or additive. The first idea wanting a soft puff of
  dust, or a translucent wisp too small for froxels, hits this. Escapes,
  cheapest first: push it to Layer D; accept additive; weighted-blended
  OIT, which is a real fallback and a real cost.
  **BUILT, and there is a FOURTH escape the first draft missed**, which is
  the one `dust_puff` took: a `cloud` draw mode that cuts the card into a
  lattice of SPECKS thinning with age rather than drawing one disc. It is
  the trees' `leaf_cluster` trick -- solid blobs instead of a halftone,
  with TAA resolving them into something soft -- so it stays alpha-tested,
  order-independent and depth-writing, and costs no new target and no
  change to any other pass. The lattice follows the card's size on screen,
  one cell up to fourteen, because a fixed lattice on a four-pixel card is
  a lottery per pixel. **It is not soft alpha and does not pretend to be**:
  there is no partial coverage per pixel, so it reads as a cloud of motes
  and not as a veil, and the first thing that must be seen THROUGH rather
  than past still hits the wall and still has the three escapes above.
  Layer D was weighed first and ruled out by decision 9's own argument: the
  froxels are view-aligned and log-spaced, so the near metre is blobby, and
  that is the bit the ADR already says belongs in Layer B.
- **Ribbons and trails** -- an arrow's wake, a sword arc, a whip, a comet.
  Connected geometry extruded along a path over time: a fourth renderer
  over the same substrate, not a particle kind.
- **Beams** -- magic, which `local_lights.h` already anticipates ("Torches,
  fires, later magic"). Same answer as ribbons.
- **Liquids** -- pouring, streams, splashing volumes. Water is a half-space
  at sea level (ADR-006 superseded) and nothing here changes that.

None of these is blocked by anything above; each is additive work, which is
the test that the split in decision 1 was drawn in the right place.

## Phases, each with a headless test

1. **The substrate. BUILT.** `environment.h`, dual-compiled, with a CPU-side test
   that its four queries agree with the GPU's at sampled points -- the
   `--probe-field` pattern, a tolerance comparison, never a hash.
2. **The data table and one kind: wood chips. BUILT.** `particles.json`, the
   module vocabulary, `emit` from C++ and Lua, the per-kind budget. Spawn
   from `land_swing`, collide, settle, fade. `--particle-test`: a chop,
   counts live and settled, a kind added by editing JSON only (the test
   writes its own table, as `--survival-test` does, so retuning the
   shipping data moves nothing), a still, and the pass's cost.
3. **The rest of the founding kinds. BUILT** except the decal half of
   blood (decision 12): sparks (additive, from a campfire),
   leaves (from a struck tree), dust (from `impacts_frame` when one lands,
   beside the trample stamp that already fires there), blood (from
   `on_hurt`), and one `on_hit` chain to prove kinds compose.
4. **A kind that casts light** (decision 7). **BUILT**, and the test is
   not where this said it would be. `--lights-report` places lights and
   measures cost; it does not throw particles, and "the walls lit up" is a
   PICTURE, so the check belongs where the pictures already are.
   `--shot ... --particle-burst` now throws a shower over real ground as
   well as in front of the camera -- a guard can only see what is in shot
   -- and takes a THIRD night capture with the group light suppressed. The
   sparks are drawn identically in both, so every pixel that moves is
   ground the shower lit: 4,052 pixels over 96 levels, 0.4% of the frame,
   against a drift floor of 106 with `--no-particle-lights` (which is the
   mutation test: the check goes red). The UPPER bound is asserted too,
   because a light bright enough to move auto-exposure would move the whole
   frame and prove nothing about where its light went; 97% of the moved
   pixels are in the two screen cells holding the shower. Cost 4.008 ms
   against 4.021 with the light suppressed -- within noise, as this
   predicted. The lumens ceiling and the sum are `--particle-test` section
   D's, and the shot report prints each group's importance against the best
   placed light's, which is the "sorted out by a nearer fire" claim as a
   number rather than a rule.
5. **One ambient field**: pollen, by biome, no spawn queue. **BUILT.**
   Cost 0.037 ms at 1440p for 18,000 motes, the frame within noise, which
   is the rain's own order. The world-locked half is `--ambient-test`, and
   the shape of it is worth keeping because the obvious version does not
   work: four captures, at the camera and a metre right, each with the
   field and without, differenced into two MOTE MASKS. Comparing the masks
   at zero shift and asking for little overlap separates nothing (0.025
   against the mutant's 0.113) -- a mote's coverage is stochastic and its
   shading depends on where it is, so even a field riding along with the
   camera does not repaint the same pixels. What separates them is not HOW
   MUCH the masks overlap but WHERE: a field that travels with the camera
   lines up best AT ZERO SHIFT by construction, and one standing in the
   world lines up nowhere in particular, because every mote moves by its
   own parallax. Measured 0.020 at zero against 0.050 sixteen pixels
   across; the mutant (`BIOMES_AMBIENT_FOLLOW=1`, in the tree) gives 0.113
   against 0.070 and the check goes red.
6. **Media in the open**: the grid, buoyancy, wind, injection into the
   froxels. A campfire plume. **BUILT.** `--shot ... --smoke-test` lights
   a campfire six metres ahead, RUNS the world for six seconds (a plume
   takes seconds to climb, where a still's warm-up is under one), shoots
   it, and shoots it again with the volume unread -- which is the only
   A/B this layer can have, because it is drawn by the mist and there is
   no draw call to delete. It asserts the smoke is in the picture and that
   its middle is ABOVE the fire that made it. Cost 0.019 ms at 1440p.
   **Two measurement bugs cost most of the day and are worth the lines.**
   The ping-pong was keyed on the renderer's frame index, and
   `step_offscreen` -- which is what this mode and every other "run the
   world forward" mode uses -- does not advance it: the simulation
   advected an empty buffer every frame, nothing ever accumulated, and the
   symptom was indistinguishable from the volume never reaching
   `cs_fog_inject`. The ping-pong is the class's own counter now. And the
   `--gpu-profile` mark went in after the medium's passes with no mark
   before them, so it measured the particle simulation as well: three A/B
   runs came back identical to the millisecond before anyone noticed they
   were all measuring the same other pass.
7. **Media under cover**: the ceiling rule and the sky-access gradient.
   **BUILT.** `--smoke-test` DIGS ITS OWN ROOM -- the `--overhang` phase B
   precedent -- so the ceiling rule does not depend on another mode's
   geometry or on where a fire happens to land: fourteen metres long, four
   tall, its floor six metres down, with the camera standing in it, and
   `--smoke-room roofed` adds a shaft from its far end to the surface so
   the flood's distance-to-sky points down the room (12, 8, 4, 1 m), while
   `--smoke-room sealed` leaves it closed and the flood reads 255
   throughout. Three worlds, each asserted on what it is for: the open sky
   (the plume leans DOWNWIND, 0.48 against 0.00 upwind), the roofed room
   (it collects under the roof and runs along it), and the sealed one (it
   collects and stays, 1.07 under the roof against the roofed room's
   0.22). In all three, nothing is inside rock. The volume is PROBED at
   ten world points, which is the only way to ask a layer with no draw
   call anything, and the pair of captures compares a box where the plume
   is against one where it is not (+1.06 against -1.17 in the open, -34
   against +2 in a room, 0.65 of difference with the medium dead).

## Alternatives considered

**No particle lights at all.** The first draft's flat rule, and wrong:
"emissive, never illuminating" is a sensible default dressed up as a
constraint, and it hid the fact that the aggregate pattern was already
shipping in `glow_mushrooms.h`. Kept as the default (a row with no
`light`), dropped as a rule.

**A light per particle, with a bigger light budget.** Rejected: it is not
a tuning problem. The clustered forward path is O(lights in the cluster)
per pixel, and the measured cost at 46.5 lights per lit cluster is already
4.42 ms; raising `kMaxLights` makes that worse rather than better, and the
256 are spoken for by fires and torches. A hundred emitters inside one
metre want one light, which is also what they look like.

**A separate light budget reserved for particles.** Rejected as a thing to
balance forever: two budgets need a policy for how they trade against each
other, and the engine already has the right policy for free -- one
importance sort on lumens over distance squared, which a particle light
joins as an ordinary light and wins or loses on its merits.

**Kinds as a C++ enum, with each effect written as code.** The first
draft's unstated assumption. Rejected on the second reading: it makes every
idea from a playtest a rebuild, and a system that charges a rebuild per
idea stops collecting ideas. It also has no answer for a creature script
wanting an effect of its own. The whole codebase already decided this the
other way -- biomes, items and creatures are all tables.

**Two categories (ballistic and medium), with ambient effects forced into
the spawn queue.** Also the first draft. Snow and pollen have no spawn
moment and no lifetime; giving them one means a queue, a free list and a
lifetime per flake to express a field that is simply everywhere. `rain.h`
already demonstrates the better answer at 100,000 drops.

**Smoke as particles, with a fill rule.** One system, simpler to start.
Rejected: filling a chamber takes a great many large soft cards, which is
exactly the translucent overdraw the trees' depth prepass was built to kill;
it needs inter-particle pressure to fill anything convincingly; it needs
sorting against the scene; and it would be lit by a different path from the
mist it stands in, so the two would not match where they meet. The froxel
route is cheaper, better lit and bounded.

**A less diffusive advection** -- MacCormack, BFECC -- and tuning the step
so the CFL number lands where the smearing is least. Both are off the
table by the same argument, and the arithmetic is worth writing down so
nobody re-derives it. Semi-Lagrangian advection on a cell of size h with a
step that moves a fraction a of a cell has a numerical diffusivity of
about `h^2 a (1 - a) / (2 dt)`: WORST at a = 0.5 and zero at a = 0 or 1.
A plume moving a twentieth of a cell a tick is near the a = 0 end
already, which is why moving to a 10 Hz tick -- six times the step, a
still-small a -- changed the plume hardly at all. The remedy is not a
better CFL number but a scheme whose error is third order rather than
first, and that is two more passes over the volume for a layer whose job
is to look like smoke. The ceiling layer attenuates about threefold a
metre and the room is lit convincingly anyway; a medium is not a fluid
simulation and does not need to be one.

**A real fluid solver** (pressure projection on the medium grid). Correct,
and far more than is needed: the behaviour wanted is "rise, then fill, then
find the way out", and the flood already answers the third part exactly.
A solver would also have to be told about walls that the occupancy volume
already describes.

**Its own volumetric pass, separate from the mist.** Would duplicate the
sun, cloud-shadow, local-light, sky-share and temporal machinery of
`cs_fog_inject` -- several hundred lines that are already written and
already debugged against `--leak-test`.

## Later

Medium pooling against a built ceiling (decision 11); smoke that puts the
player off, stings, or is seen by creatures; wind shelter behind terrain
and buildings; decals (decision 12); ribbons, beams and soft alpha
(decision 13); particles writing motion vectors -- nothing in this engine
does, and fast particles will ghost under TAA, as the character already
does; smoke casting a shadow; particles saved across a session (none are,
by choice -- they are moments, as the felling debris is); audio, which
`on_hit` is the natural place to hang.
