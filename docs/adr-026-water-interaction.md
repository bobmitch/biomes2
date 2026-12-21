# ADR-026: Water that answers back -- wakes, ripples and splashes

Status: **proposed, investigation only** (2026-12-20). Nothing here is built.
Four of the five open questions were answered the same day ("Decided",
below): visual first, bodies float by material, NPC boats later, foam
tunable. **Phase 0 is built** (the same day): every dynamic
body floats or sinks by its material, and going in and coming out of the
water are reported as events. See "Phase 0, as built" below. **Phase 1 is
built** too: the wake field, its sources and the sea drawing it; see "Phase 1,
as built".
This is the research and a recommended design, put up for discussion on the
branch `water-wakes-investigation`. Asked for by Mitch: "the best and most
visually realistic but still performant way to have physics objects create
waves and ripples in the water ... wakes for any type of water craft, players
and NPCs entering water, as well as any currently active physics objects ...
both geometry and shaders ... if our approach to current water needs to
change, I am open to this."

**Read before changing anything here**: CLAUDE.md's "The sea", "Weather: the
wind, and the sea it raises", "The sea's ripples and whitecaps", "The
shoreline", "Edges and foam, per pixel", "Under the water" and "The raft
(ADR-023)"; `engine/render/water_wave.h`, `engine/render/shaders/water.hlsl`
(`vs_main`), `engine/render/ocean_detail.{h,cpp}`,
`engine/render/shaders/ocean_fft.hlsl`, `engine/foliage/trample.h` (the
toroidal camera-centred map this borrows its shape from).

## The short answer

**Keep the sea as it is and add a third layer to it: a small, camera-centred,
dynamic wave field, solved EXACTLY in Fourier space with the deep-water
dispersion relation (the exponential integrator of Tessendorf's eWave), fed by
a list of "disturbers" -- hulls, swimmers, creatures and any physics body
crossing the surface -- as pressure on the water.** It is drawn as geometry
(the projected grid's vertices sample its height) and as shading (its slopes
on the normal, its folding and a foam field on the foam), and it costs on the
order of 0.15 ms a frame at 512^2 (to be measured; the engine's existing FFT
tiles cost 0.03 ms for six transforms of 256^2).

Three things make that the recommendation rather than one option among five:

1. **A wake is a dispersion pattern, and only a solver with the right
   dispersion draws one.** The V behind a boat (half angle 19.47 degrees,
   curved transverse crests a wavelength 2 pi U^2 / g apart, short diverging
   waves along the arms) is not drawn by anyone -- it falls out of deep-water
   waves of different lengths travelling at different speeds. A solver whose
   waves all travel at one speed (the plain wave equation, which is what most
   game "interactive water" is) draws a shock cone, like a supersonic jet's,
   and expanding rings that look like sound rather than water. In Fourier
   space the exact dispersion is free: each wavenumber is rotated by its own
   omega, unconditionally stable at any frame time.
2. **This engine already has the hard half.** `ocean_fft.hlsl` does radix-2
   FFTs in group memory for 256^2 tiles every frame; `trample.h` already
   keeps a toroidal map centred on the camera with a WRAP sampler; the
   projected grid already samples a texture-driven function per vertex. And
   an FFT domain is periodic by construction, which is exactly what a
   toroidal camera-centred window is.
3. **The current sea does not need to change**, and must not lose what it
   has: the 32 Gerstner trains are one function shared by the shader, the
   swimmer, the raft and `--sea-report`, and that agreement is worth more than
   anything a replacement would buy. The dynamic field is a small-amplitude
   PERTURBATION that rides on top of it, the way the FFT ripples already do.

The one structural change it does ask for is outside the renderer:
**rigid bodies have no buoyancy at all** (felled logs, dropped items, gibs,
pebbles and ragdolls fall through the sea as if it were air;
`physics_world.cpp` floats only characters). "Active physics objects make
waves" first needs them to know they are in water. Jolt has
`BodyInterface::ApplyBuoyancyImpulse` for exactly this, and the surface
height is `ww_sea_at`, which physics already asks.

## What the sea is today (and why it cannot make a wake on its own)

- **Geometry**: a 257^2-vertex PROJECTED grid (`vs_main`) laid out on the
  screen and dropped onto the sea plane, so a cell is the same few pixels
  wherever it lands -- about 0.3 m across at the camera's feet. Each vertex
  evaluates the 32 Gerstner trains (`ww_surface`) at its rest point, faded
  by what the grid can carry (`minwl = 6 x spacing`), depth-tamed by the
  GENERATED column, plus the swash on the low beach.
- **Shading**: two 256^2 FFT tiles (31 m and 7.7 m, Phillips spectrum, deep
  dispersion) synthesised every frame as slopes and the Jacobian -- normals
  and foam only, never geometry and never physics; whitecaps where the
  surface folds; per-pixel shore edge and contact foam from the depth copy.
- **Physics**: the swimmer and the raft ask `ww_sea_at` on the CPU -- the
  identical function. Rigid bodies ask nothing.

Every term is a pure function of (x, z, t, weather). That is why it is
cheap, deterministic and in agreement with physics -- and also why it cannot
remember that a raft passed through a minute ago. A wake is HISTORY. Some
layer has to store state.

## What a wake, a splash and a swimmer actually look like (the targets)

| source | what you see | numbers |
| --- | --- | --- |
| raft at full sail, a reach (3.7 m/s, measured ADR-023) | Kelvin V, transverse crests ~8.8 m apart, short diverging waves on the arms, white water at the stern and along the centreline | lambda_T = 2 pi U^2 / g = 8.8 m; half angle 19.47 deg (narrower above Froude ~0.5 by hull length, Rabaud & Moisy 2013) |
| raft paddled (1.49 m/s) | a small V, ~1.4 m crests | 1.4 m |
| swimmer (~1 m/s) / swimming creature | a small V of sub-metre ripples plus a ring each stroke, foam at the head | lambda_T ~0.6 m -- below a 0.25 m grid's honest reach |
| body entering (player off a cliff, a log, a gib) | a crown splash (particles), then a ring train spreading out with the long waves leading and the short ones trailing -- the dispersive signature | rings outrun at the group speed of each length |
| raft heaving on the swell | rings radiating from the hull each heave | falls out of the pressure source |
| rain | the existing screen-space rings (`rain.hlsl`) already sell it | -- |

## The options, measured against this engine

### A. Spectral deep-water solver (eWave's exponential integrator) -- RECOMMENDED

Tessendorf's iWave (Game Programming Gems 4, 2004) put the linear water-wave
equations on a heightfield and evaluated the vertical derivative operator as
a 13x13 convolution; his eWave note (2014) replaced the time stepping with an
EXACT exponential integrator in Fourier space. Jeschke & Wojtan (2023) use
the same integrator for their Airy-wave half and report "a numerically
perfect re-creation of theoretical water wave dispersion patterns".

For a height h and surface velocity potential phi, linear deep(ish) water is,
per wavenumber k (|k| = k):

    dh^/dt   =  k tanh(k D) phi^
    dphi^/dt = -g h^ - p^ / rho          (p: pressure on the surface -- the source)

which has the exact solution over a step dt, omega = sqrt(g k tanh(k D)):

    h^'   = h^ cos(omega dt) + (k tanh(kD) / omega) phi^ sin(omega dt)
    phi^' = phi^ cos(omega dt) - (g / omega) h^ sin(omega dt)

times a damping exp(-(gamma0 + gamma1 k^2) dt) (artistic, so a wake fades in
tens of seconds rather than the physical viscosity's hours). It is
**unconditionally stable** and its dispersion is **exact at any frame time**
-- a 33 ms frame and an 8 ms frame draw the same wake. Horizontal (choppy)
displacement and slopes are the same spectrum times -i k/|k| and i k, so
the crests sharpen and the normals come out of the same inverse transforms the
existing ripple tiles already do.

**Shape for this engine**:

- **One field, 512^2 texels of 0.25 m = 128 m, centred on the camera,
  TOROIDAL** (`trample.h`'s rule: world texel w lives at w mod N, a WRAP
  sampler is `frac(xz / 128 m)`). The FFT treats the domain as periodic,
  which a toroidal store is. When the camera crosses a texel the strip that
  scrolls in is cleared in the spatial domain; a sponge layer (h and phi
  multiplied down over the outer ~8 m) stops waves wrapping round to the far
  side. 64 m to the edge in every direction: a raft's full-sail wake is
  visible for several crests behind it, and a wake behind the camera's own
  raft is the one that matters.
- **State in the spatial domain** (h, phi as one packed complex buffer), so
  that scrolling, the sponge, the land mask and the sources are all simple
  per-texel operations. Each frame: splat sources -> one forward FFT
  (h + i phi) -> rotate and damp each texel -> inverse FFTs of (h + i phi),
  (slope x + i slope z) and (Dx + i Dz) -> mask land, sponge the edge ->
  write a texture (height, Dx, Dz, Jacobian) for the sea to sample.
  Four complex 512^2 transforms; the existing kernel does a whole 256-line
  per group, and a 512-line fits in 4 KB of group memory.
- **Depth**: a single representative depth (D in tanh(kD), say 16 m) in the
  first version, which is deep for every wavelength the field carries. Over
  a shoal real wakes slow and steepen; Jeschke's answer -- integrate at 4
  depths (1, 4, 16, 64 m) and interpolate per texel by the local depth --
  is the later refinement (phase 5), at four times the rotate step (not
  four times the FFTs).
- **Land**: zero h and phi where the ground is over sea level, from the near
  field's per-column top map (`cs_nf_top`, 1 m, edits included, the same
  128 m window). Crude -- part absorption, part reflection -- and enough:
  wakes washing onto a beach are the swash's job, which already exists.
  Limitation: a flooded TUNNEL under a roof reads as land and gets no
  ripples (the top map sees the roof).
- **Rendering, geometry**: `vs_main` samples the field at the vertex's rest
  point (bilinear, faded over the domain's last 8 m) and adds height and
  horizontal throw after the Gerstner displacement. The projected grid is
  ~0.3 m at the camera, so geometry carries the field's waves from about a
  metre up -- every raft wake and splash ring -- and the shading carries
  the rest.
- **Rendering, shading**: the field's slopes go into the normal (before the
  ripple tiles, so the wind's ripples ride on the wake), its Jacobian into
  the whitecap test, and a FOAM field (below) through the existing bubble
  pattern (`foam_pattern.h`), so wake foam reads exactly as surf foam does.
- **Cost, estimated**: ~0.1 ms for the four transforms (the existing six
  256^2 transforms are 0.03 ms; a 512^2 is ~4.5x a 256^2), plus the splat,
  the rotate, the mask and the foam, ~0.15 ms in all; 12-16 MB. Nothing at
  all when nothing is in the water: the field can be skipped wholesale
  while it is empty and no disturber has been seen for its decay time.

**What it cannot do**: waves shorter than ~1 m (a swimmer's V, a pebble's
ring) at 0.25 m texels -- hence the fine cascade (phase 3); breaking and
spray -- particles do that; wakes beyond 64 m -- see E.

### B. Wave equation on a grid (iWave without the exact operator; Crest's "dynamic waves")

A damped finite-difference wave equation on a camera-centred grid, the
cheapest stateful option and the most common in games. Crest (Unity) runs one
per LOD of its multi-resolution grid with each LOD's wave speed set for its
own wavelength, so dispersion is approximated band by band. Its own docs warn
of "ring" artefacts at strong settings and an origin limit of ~10 km (our
world is 24 km across), and it needs a Courant number and substeps.
**Rejected**: a single-speed wave equation draws shock cones and sound-like
rings -- exactly the look Jeschke & Wojtan describe as "ripples similar to
acoustic shock waves" -- and the multi-LOD patch is more code than the
spectral solver for a worse answer.

### C. Wave particles (Yuksel, House & Keyser, SIGGRAPH 2007)

Each disturbance emits particles carrying a fixed-shape bump that travel and
subdivide as their fronts spread; the surface is their splat. Analytic,
unbounded (no domain edge), scales to hundreds of interacting objects, and
two-way coupled with rigid bodies in the original. **Not the core** because
every particle travels at one speed with one shape, so there is no
dispersion: a boat draws a fan of bumps, not a Kelvin wake. **Worth keeping
in mind for the far field** (E) and if dozens of boats ever share a sea.

### D. Shallow water + Airy decomposition (Jeschke & Wojtan, ToG 2023)

The current state of the art for a heightfield: each step splits the surface
into a bulk flow (solved with the shallow-water equations, so it floods,
runs up beaches and spills over dams) and surface waves (solved with the
exponential integrator, so wakes are exact), and recombines them. 512^2 at
1 m, ~100 fps for the simulation alone on a laptop RTX 2080 -- i.e. ~10 ms,
87% of it in the decomposition. **Rejected for now**: our water is a
half-space with no flow by design (ADR-006 was superseded for exactly that
reason), so the shallow-water half buys nothing we want, and its cost is two
orders of magnitude over A. Its surface-wave half IS option A, so A is the
upgrade path should water ever move (rivers were shelved; see "Rivers
shelved").

### E. Analytic far field: a Kelvin decal, or Water Surface Wavelets

A Kelvin wake for a hull on a steady course is a stationary pattern scaled by
U^2 (thin-ship theory; the Liege thesis renders it in Unreal from Michell's
integral). As a decal it costs nothing and is unbounded -- and it is wrong
the moment the boat turns. Jeschke et al.'s Water Surface Wavelets (2018)
store wave amplitude per position AND direction and wavenumber, which is
unbounded and handles turning, at a much higher memory and code cost.
**Neither is needed while there is one raft and the camera is on it.** If
NPC boats ever sail past at a distance, a per-boat analytic wake texture
beyond the 64 m field is the cheap answer.

### Who does what in shipped games

Rare's Sea of Thieves (SIGGRAPH 2018 talk) is a Tessendorf FFT ocean with a
separate GPU water simulation (after Mei et al. 2007) for the shallow,
splashing water on deck; Atlas (GDC 2019, NVIDIA and Grapeshot: "Wakes,
Explosions and Lighting") built interactive wakes and explosions on a
Tessendorf ocean -- its slides were too large to fetch for this
investigation, so its method is not summarised here. World of Warships has a
SIGGRAPH talk on its sea surface. The pattern across all of them is the one
recommended: a spectral open ocean that never changes, plus a local
interactive layer near the camera, plus particles for what breaks.

## Sources: how things put energy into the field

All sources are PRESSURE on the surface (the -p/rho term), splatted into
the spatial grid each frame. A moving pressure patch is physically what a
hull is, which is why the Kelvin wake comes out without being asked for.

- **The DISTURBER list**, built on the CPU each frame, capped (64, nearest
  the camera first -- the trample map's budget rule): shape footprint (a
  capsule, sphere or box, flattened to an ellipse where it cuts the water),
  position, velocity, how deep it is in the water and how fast that is
  changing. From:
  - **rafts** (`Rafts`): the hull's footprint and draft; the heave, pitch and
    roll already computed against `ww_sea_at` are what make the heave rings;
  - **the player and creatures** (`PhysicsWorld` walkers, the mimic swims):
    the body capsule where it is in the water, plus a pulse on each swim
    stroke from the animator's own phase (the footstep rule: the caller,
    not the layer, decides the moment);
  - **every dynamic Jolt body crossing sea level in the domain** (felled logs,
    drops, gibs, pebbles, ragdoll parts) -- a broadphase box query at sea
    level round the camera.
- **Pressure** = rho g x submerged depth over the footprint (hydrostatic: a
  floating thing simply presses down by its weight), plus an impulse term
  when the submerged volume CHANGES fast (entry, a heave, a stroke). A body
  resting on still water makes a static dimple hidden under it; a body
  moving makes a wake; a body falling in makes rings in proportion to its
  momentum.
- **Turbulence -> foam**: the same list deposits foam into a second
  toroidal field (R16F, same window) by speed x draft at the stern and along
  a hull's sides, and by impact energy at an entry. The foam field decays
  over ~15-30 s and diffuses a little; it is drawn through the bubble
  pattern. The white water in a wake is, at a distance, more visible than its
  waves -- especially in a storm, where a 30 cm wake is lost among 3 m seas
  but its foam line is not.
- **Splashes and spray** are particles, not waves: an entry above a speed
  throws a `splash` row (cutout droplets, the existing ballistic layer) and
  a `spray` row (translucent, the dust card's machinery), and posts a
  `splash` sound event. **The particle layer does not know the sea exists**
  -- droplets would fall through it -- so a sea-level plane test in
  `cs_integrate` (kill, optionally inject a tiny ring) comes with it.

## Physics feedback

**One-way first** (the field is drawn; physics floats on `ww_sea_at` alone).
Wakes are tens of centimetres against a swimmer's and a raft's own waves, so
nothing reads wrong for a first version. Two-way later (phase 4): an async
readback of the field downsampled to 128^2 (64 KB, two frames late -- the
engine's existing readback pattern) that `ww_sea_at`'s callers add to the
analytic sea, so a log bobs in the raft's wake and the raft rocks crossing
another wake. Presentation and physics stay one sea that way, which is the
rule water_wave.h exists for.

## Phases (proposed)

0. **Rigid bodies float** (prerequisite): `ApplyBuoyancyImpulse` per dynamic
   body under sea level, the surface from `ww_sea_at`, per-shape density
   (wood floats, stone sinks, gibs sink slowly); water-ENTRY and EXIT events
   from the transition, which phase 2's splashes hang off. A gameplay change
   on its own -- logs float -- and worth deciding separately.
1. **The dynamic field**: 512^2 x 0.25 m, spectral, toroidal, sponge, land
   mask; the disturber list; the projected grid's height and throw and the
   normal; `--no-wakes` the A/B; `--wake-test` the guard (below).
2. **Foam, splashes and sound**: the foam field; `splash` / `spray`
   particle rows and the sea-plane kill; `splash` audio event.
3. **The fine cascade**: 256^2 x 0.0625 m = 16 m round the camera, the same
   solver, keeping only wavelengths under ~1 m (trivial in Fourier space:
   zero the modes the coarse field owns, so nothing is counted twice) --
   a swimmer's V, stroke rings, pebbles, raindrops on the sea if wanted.
4. **Two-way physics**: the readback above.
5. **Far-field wakes for other boats** (decided: NPC boats are expected):
   an analytic Kelvin wake per hull beyond the 128 m field, blended in where
   the field fades out.
6. **Depth-dependent dispersion** (Jeschke's four-depth interpolation).

## Phase 0, as built (2026-12-20)

- **Buoyancy is Jolt's** (`Body::ApplyBuoyancyImpulse`, Game Programming
  Gems 6's exact submerged volume of the body's own shape), applied in
  `PhysicsWorld::float_bodies` before every step to every dynamic prop and
  ragdoll part, against the plane of the swimmer's own sea over its centre of
  mass -- height AND normal, through `ww_sea_at_n`, which `ww_sea_at` is now
  a thin wrapper of, so there is still one sea. A body whose lowest point is
  over every train in phase is dry without asking the sea.
- **Density**: a body's own mass over its shape's volume (felled wood at 650
  kg/m^3 floats a little under half sunk), unless `set_float_density` says
  otherwise. Drops say otherwise by SHAPE (items.json
  `drops.float_kg_m3`, a closed vocabulary refused on a typo: bundle 600,
  branch 550, fleece and gib_fleece 250 float; haunch and gib_meat 1060 sink
  slowly; gib_bone 1900, lump and gib_pebble 2600 sink) because their masses
  are nominal; a carcass floats low at `buoyancy.carcass_kg_m3` (980).
  `buoyancy` holds the water's density and Jolt's two drag factors.
- **Sleep**: a body asleep in water stays asleep while its water is still
  (a pit) and is woken once the surface it slept on moves 2 cm (the sea).
- **Rest rules learned about water**: a felled piece in the water is never
  `rest_body`'d (`PhysicsWorld::in_water`); a drop AFLOAT (in water and
  lighter than it, `PhysicsWorld::afloat`) keeps its body instead of being
  frozen static on a moving surface; a drop SINKING settles only once on the
  bed (asleep, or still within half a metre of the edited ground) -- the
  8 s `air_max_s` had frozen meat half way down.
- **Events**: `take_water_events` -- props, ragdoll parts, the player and
  every walker, on the step their submerged volume becomes non-zero or zero.
  `water_frame` (main.cpp, from `drops_frame`) drains and counts them;
  nothing throws a splash yet (phases 1-2).
- **`--float-test`** (`build/float_test.txt`, `float_test.bmp`, exit code =
  failures): deep level water nearest the spawn (seed 0: 148 m off, 5.7 m
  deep), one of everything dropped in, 25 s. The trunk's axis 0.02-0.07 m
  under the surface; wood and wool afloat with their bodies; meat sinking at
  0.5-0.6 m/s and settling ON the bed; stone, bone and pebble on the bed; the
  carcass 0.27 m low; 14 entries reported, the player's among them. The
  mutant -- buoyancy off -- puts the same trunk on the bottom in 6 s.
  `BIOMES_NO_BUOYANCY=1` is the A/B everywhere. Cost: a physics step 0.041
  ms with four bodies afloat against 0.045 with buoyancy off (noise).
- `--fell`, `--combat-test`, `--wildlife-test`, `--survival-test`,
  `--raft-test`, `--swim 30` and `--dive-test` pass.

## Phase 1, as built (2026-12-20)

- **The solver** is `engine/render/wakes.{h,cpp}` and `shaders/wakes.hlsl`,
  exactly as option A describes: 512^2 texels of 0.25 m, the window centred
  on the camera and stored toroidally, the state (h + i phi) kept in the
  spatial domain between frames. A frame is six dispatches: `cs_prepare`
  (clear what scrolled in and ask the field how deep the water under it is,
  zero the land, the sponge, the sources), a forward FFT in rows and columns
  (512-point radix 2 in group memory, 256 threads), `cs_rotate` (the exact
  rotation and the damping per wavenumber, and the gradient i k h), and the
  inverse FFTs back into the state and into an R16G16B16A16 texture of
  (h, dh/dx, dh/dz). ~13 MB. It runs only while something has pressed on the
  water within 3 x `damp_s`, and starts clean when it wakes.
- **The sea reads it** (`water.hlsl`, t10 through the wrap sampler, which is
  now visible to the vertex shader): `wake_at(xz)` faded out 10-16 m inside
  the window's edge; the projected grid adds its height at each vertex's rest
  point, and the pixel shader adds its slopes to the ripples', so the wind's
  ripples ride on a wake. `--water-debug 15` paints its height (red up, blue
  down, +/- 0.2 m). No horizontal throw, no foam yet (phase 2).
- **The sources** (`wake_sources_frame`, main.cpp, from `water_frame` every
  frame; `PhysicsWorld::water_bodies` lists what is in the water): every
  raft's hull (an ellipse the hull's length by its beam, `hull_pressure` x its
  draft of head); every floating body (its footprint, `body_pressure` x its
  depth in the water up to `body_pressure_max_m`); every character in the
  water (`character_pressure_m`, plus `stroke_impulse_m` each `stroke_s`
  while it moves -- at a swimmer's size the rings of its strokes read more
  than its wake); and a body going in fast (`entry_impulse` m per m/s of
  entry speed x sqrt(mass / 80 kg)). Nearest the camera first, 64 at most.
  The numbers are archetypes.json's `wakes` block (presentation, beside
  `water`).
- **`--wake-test`** (`build/wake_test.txt`, `wake_field.bmp` -- the field from
  above -- and `wake_sea.bmp` -- the sea as drawn): a 3 m x 1.5 m hull
  pressing 0.15 m driven at 2.5 m/s across calm deep water near the spawn.
  **Transverse waves 4.05 m apart against Kelvin's 2 pi U^2 / g = 4.00; the
  arms (where the wake's energy peaks across the track) 17.7 degrees off it**;
  6.3 cm high on the track. Its energy falls to 0.17 of itself in 20 s with
  nothing pressing. **The mutant** (omega = c k with c = U / 2, every
  wavelength at one speed) draws waves 0.97 m apart and a 28.8 degree cone --
  the Mach angle asin(1/2) is 30 -- and fails both checks.
- **Cost**: the solver 0.074 ms a frame at 2560 x 1440 and 0.081 at 3840 x
  2160 (`--gpu-profile`'s "sea: wakes": resolution-independent, as it should
  be); the sea's own draw unchanged within noise. Nothing at all with nothing
  in the water.
- `--swim` now runs `water_frame`, so its third-person still shows the
  swimmer's wake and stroke rings. `--swim`, `--raft-test`, `--float-test`,
  `--dive-test`, `--combat-test`, `--wildlife-test` and `--survival-test`
  pass; `--fell` phase 8 (a log shoved at each gait) failed 3 runs in 8,
  including 1 in 4 with buoyancy off -- where nothing on this branch touches
  that phase -- so it reads as flakiness that predates it, not confirmed
  against main.

## Phase 1b: making it SEEN (2026-12-20)

**Played: "physically correct, extremely hard to see".** The diagnosis was
arithmetic, not lighting: the test hull's wake is 6 cm on 4 m waves, a slope
of ~0.09 at most, against the wind's ripples' rms slope of ~0.18 at 6 m/s and
~0.11 at 2 m/s -- the wake was no steeper than the noise it lay in -- and
looking down, the surface reflects ~2%, so a slope barely shows at all. A
reflection cubemap was considered and set aside (later visual polish): the
sea already reflects the composited sky, and the cubemap would help the
grazing view, which already worked. What makes real wakes visible was built
instead:

- **Stronger sources** (data): the raft `hull_pressure` 0.6 -> 1.6 (a
  quarter-metre of head on its 0.16 m draft), bodies 0.3 -> 0.6 (at most 0.4
  m), characters 0.10 -> 0.25 and their strokes 0.025 -> 0.04 m. A real raft
  or dinghy makes 10-30 cm.
- **`slope_gain`** (2): the wakes' slopes doubled in the SHADING only.
- **Crests catching the light** (`crest_tint` 0.35): the body brighter on a
  wake's crest and darker in its trough, per 10 cm -- the one cue that works
  looking straight down into deep water.
- **TURBULENCE**, a second field the solver keeps beside the waves (not
  dispersive: spatial only, ping-ponged so it spreads at `spread_m2_s`): WHITE
  WATER (`white_s` 3 s) and the SLICK (`slick_s` 45 s), stirred in by every
  source at `Wakes::stir_rate` (a hull's pass leaves `stir` 1.5 behind it at 2
  m/s and over) and at once by a body going in (`splash_stir`). The texture
  is two slices now: [1] holds them. The sea draws:
  - the SLICK: the wind's ripples flattened by `slick` (0.85) x 2 x the slick,
    so the unresolved roughness falls with them -- a smoother lane, which is
    what shows a ship's wake from kilometres off and in a breeze;
  - WHITE WATER: the stern's froth and a splash's (and a wake crest steep
    enough to break) as foam through the bubble pattern, never more than three
    quarters whole -- whole, it was a white raft at a low angle;
  - the MILKY LANE (`bubbles` 0.6): churned water paler and greener, in
    clouds of a noise rather than a band (a smooth band read as a beam of
    light), from the white water and only a little from the slick.
- **CAUSTICS** (`caustics` 1, `--no-caustics`): the bed under shallow water
  brightened by 1 / det(I + 0.248 d H) -- the sun refracted by a surface of
  curvature H onto a bed d deep -- with H from the wakes' slopes and both
  ripple tiles' by central differences at the bed point. The SHORT ripples
  (the 7.7 m tile) are what draw the bright web; the 31 m tile alone made
  soft mottling. On the sun's share only (clouds and terrain), faded out from
  3 to 8 m of water and by the pattern's footprint on the bed. They come from
  the ripples with no wake at all, so every sunlit shallow in a breeze has
  them; in calm air (under 1.2 m/s, no capillary ripples) and in cloud shade
  they go, as real ones do. `--water-debug 16`: red the gain over 3, green
  the sun's share, blue the depth over 8 m.
- **Measured**: `--wake-test` now also asserts the turbulence -- white water
  0.92 two metres behind the hull and 0.008 thirty metres back; the slick 0.43
  on the track twenty metres back and 0.000 eight metres beside it. Stills
  `wake_steep.bmp` (7 m up, 45 degrees down: the view the wake was invisible
  from) beside `wake_sea.bmp`; `BIOMES_WAKE_PLAIN=1` takes the new look away
  and `BIOMES_WAKE_SEA=<dial>` sets the weather, for a before and after.
  Caustics over a 1-5 m shelf at noon in a 4 m/s breeze: 207k pixels of a
  720p still move by more than 8 levels, up to 70.
- **Cost at 3840 x 2160**: the solver 0.099 ms (turbulence +0.02); the sea's
  draw +0.04 ms with a wake in view; caustics +0.27 ms with sunlit shallows
  filling the screen, the worst case.

## Phase 1c: caustics where they fall, and the shallows (2026-12-20)

**Played: no caustics seen on the ground under the water, and nothing in
very shallow water.**

- **Caustics moved from the sea's shader to the GROUND'S**
  (`shaders/caustics.hlsli`, `caustic_gain`, called by `mesh.hlsl` and
  `rocks.hlsl` on their direct sun). Drawn by the sea, they existed only on
  the bed seen THROUGH the water from above -- never from under it -- and
  brightened the bed's whole colour, ambient included. Now any terrain or
  rock under sea level takes them on its own sun: from where the sun's ray
  crossed the surface (along the key light, not straight up), the wakes'
  and both ripple tiles' curvature there, `1 / det(I + 0.248 d H)` over the
  ray's length in the water. The ripple tiles (t32) and the wakes (t33) are
  two more ranges of the terrain's table, LAST frame's (they are made in
  `record_water`, after the scene), read only once written; the constants
  ride in the two holes ADR-012 left in ShadowConstants (`l_build` ->
  `l_caus`, `l_cas` -> `l_caus_wake`). Underwater on the shallow shelf by the
  spawn: 330k pixels of a 720p still move over 8 levels, up to 72.
  **They still need sun and a breeze**: no direct sun (cloud or terrain
  shadow), no caustics; mean wind under ~1.2 m/s, no capillary ripples and so
  none from the wind (a wake still casts them).
  Cost at 3840 x 2160: +0.12 ms of the terrain pass with a shallow bed
  filling the screen (the sea's version was +0.27 of its pass), none on land.
- **The shallows had no wakes because the solver killed them**:
  `cs_prepare` multiplied the waves by depth / 0.4 m every frame, so in 30
  cm of water x0.75 a frame -- nothing within a second. It is depth / 0.06 m
  now: the land, not the shallows. `--wake-test` asserts a 5 cm splash in
  knee-deep water (0.2-0.32 m) still has rings 1.5-3 m out after 1.5 s:
  3.1 mm, and **0.0000 with the old 40 cm put back**. Waves in shallows still
  travel at deep-water speed (phase 5's depth-dependent dispersion).

## Phase 2, as built (2026-12-20): splashes

The foam half of phase 2 arrived early, as 1b's white water. What was left:

- **Caustics brighter first** (asked for): `caustics` 1.0 -> 1.8, which
  strengthens the pattern past the lens's own, and the focal lines may reach
  12x the sun (6x before); the gaps are floored at 0.12, so a strength over 1
  never takes the sun away altogether.
- **The particles know the sea** (`particles.hlsl` cs_integrate, the sea
  level in the simulation's two spare constants): a COLLIDING particle that
  falls through the still water's level ends there, with its `on_hit`, as on
  rock -- only crossing from above, since under sea level is water already.
  So a splash's drops, sparks, chips and blood rain back INTO the sea, where
  they had fallen through it. `BIOMES_NO_PARTICLE_SEA=1` is the A/B.
- **Two rows** (particles.json): `splash` (big drops, 2-5.5 m/s up a 32
  degree cone) and `spray` (fine mist, wider and slower, in the wind), both
  CUTOUT -- the translucent sort is all but full (2,030 of 2,048).
- **`splash_frame`** (main.cpp, from `water_frame`): a body going in --
  physics' water events -- throws a burst by its speed down
  (and a third of its speed across) and, gently, its mass: under 3 kg a few
  drops, heavier up to ~105 drops and ~165 motes of spray. A swimmer throws
  a little with each stroke (the wakes' stroke clock, now `water_frame`'s); a
  raft over 1.2 m/s throws spray off both sides of its bow,
  as often as it is fast.
- **The sounds were MADE, and taken out** (played: "incredibly artificial").
  `tools/audio/make_splashes.py` built them -- an impact, the churn, and
  Minnaert bubbles (a damped sine at 3.26 kHz over the radius in mm) -- since
  the Kenney packs hold no water; it is in the history at commit be1adab
  for whoever comes back to it. Splashes are silent until recorded ones are
  found.
- **`--float-test`** now asserts the splashes (7 bursts and 3 plops for the
  twelve bodies and the player going in) and that **40 drops thrown down at
  the sea from 2 m are all gone 0.8 s later -- 39 of 40 still alive under it
  with `BIOMES_NO_PARTICLE_SEA=1`**; `build/float_splash.bmp` is the moment
  they go in (the drops, the entry dimples and their white water, and ring
  caustics on the bed 5.7 m down under the splash rings).

## Phase 3, as built (2026-12-20): the fine window

- **A second solver, the same code**: `Wakes` takes its texel size, heap
  slots and BAND at init; the renderer runs the coarse window (0.25 m texels,
  128 m, round the camera) and a FINE one (4 cm texels, 20.48 m, round the
  PLAYER -- `set_wake_focus`, the feet on foot or swimming, since a
  third-person camera is 4.5 m behind them). A HARD band split at `split_m`
  (1 m): the coarse window carries nothing under it and the fine one nothing
  over it, in `cs_rotate`, so the two sum to one spectrum and no wavelength
  is counted twice -- a hard edge, because zeroing out-of-band modes every
  frame leaves every in-band one untouched.
- **Surface tension** joins gravity in the dispersion in both windows,
  `dphi/dt = -(g + T k^2 / rho) h` with T / rho 7.28e-5 m^3/s^2: what makes a
  capillary ripple outrun a longer one; nothing over ~10 cm notices.
- **The fine window's own damping and sponge** (`fine_damp_short` 0.0002,
  `fine_sponge_m` 1.5): the coarse window's short-wave damping, there to
  kill grid noise, would end a 10 cm ripple in a twentieth of a second.
- **Drawn as SHADING only** (t11 in the sea's table, `wake_fine_at`): its
  slopes and height join the coarse window's in the normal and the crest
  tint (the steep-crest foam stays the coarse window's, or every stroke ring
  foamed). The grid, ~0.3 m at the camera, cannot carry a 10 cm ripple as
  geometry. `--water-debug 16` paints its height (+/- 5 cm).
- **Caustics** take its curvature too (t34 in the terrain's table,
  ShadowConstants' `l_caus_fine`), and **a wake's focusing is now held**:
  both windows' curvature together under 0.3 of a focus, so a wake brightens
  the bed by at most 2x (about 3x at `caustics` 1.8). Unheld, a swimmer's wake
  -- smooth waves near a metre long, focusing near the bed across a broad
  band -- drew a saturated neon V on the bed at the gain's 12x cap. The wind's
  ripples keep the full range: they draw the thin web, and the shallow shelf
  by the spawn is pixel-identical to before.
- **The swimmer's pressure came DOWN**, 0.25 -> 0.05 m: 1b raised it while
  only the coarse window existed, damped short waves hard and needed help to
  show anything; in the fine window, almost undamped and near the Froude
  number at which a body makes its biggest waves, 0.25 m of head made a wake
  0.48 m high.
- **`--wake-test`** adds the fine window: a 0.6 m swimmer at 1 m/s leaves
  transverse waves **0.64 m apart against Kelvin's 0.64**, 9.6 cm high, and
  the coarse window holds **0.0078 m** there against the fine's 0.096 --
  nothing counted twice. The coarse wake is unmoved by the split (4.05 m
  against 4.00, the arms at 17.8 degrees), and the shallows' splash rings are
  3.4 mm. `--no-fine-wakes` puts the whole spectrum back in the coarse window.
- **Cost**: the fine window 0.097 ms at 3840 x 2160, the coarse 0.096.

## Phase 4, as built (2026-12-20): the wakes float things

- **Physics reads the coarse window back** (`Wakes::latch`, `sample`): its
  waves' slice is copied into a read-back slot per frame in flight and taken
  by the CPU in `next_frame`, once that frame has finished -- the live
  exposure's own path -- so physics floats on the field two frames old,
  bilinear. 2 MB, 0.10 ms of CPU a frame, and only while something is in the
  water to float on it (`set_physics`). The fine window is not read: under a
  metre is too short to move anything a body notices.
- **Three things ride it**: every floating body (`float_bodies`: the height
  on the sea's, the slope into the surface's normal, so a log pitches on a
  wave), every character (`water_y_`), and every raft (`raft_water_y`, at
  its five hull points) -- through one callback, `PhysicsWorld::set_wave_fn`,
  `wake_wave_at` in main.cpp.
- **Nothing floats on its own dent.** A source now carries its OWNER (a body,
  a character, a raft), and `own_dent` takes back what that owner pressed
  into the field. A still pressure P stands the water P lower once steady,
  but the coarse window keeps nothing under the split, so it holds a small
  footprint's dent LOW-PASSED: its depth is what the band's sharp cut keeps
  of the footprint's spectrum, (1 - r^2)^2 transforming as J3(kR) / (kR)^3,
  with an ellipse taken at R = 1 / sqrt((1/a^2 + 1/c^2) / 2) (the narrow
  axis rules); its shape the footprint widened to hold the same volume.
  `--wake-test` holds five still sources of 0.15 to 1.5 m against it: worst
  **5.7 mm of a 10 cm dent** (a Gaussian low-pass was 23 mm out).
- **A body's pressure is now its WEIGHT, eased** (archetypes.json
  `body_pressure`, now a share of the head that holds its own volume of water
  over its footprint, eased in over 1.5 s). Following the body's draft frame
  by frame, as phases 1-3 did, a bob changed the dent faster than the waves
  can answer -- `own_dent` takes back the steady dent at once, the field holds
  it only once settled -- and the mismatch pumped the bob: a log in calm
  water heaved half a metre on its own, its pressure swinging 0.1-0.4 m
  (`BIOMES_FLOAT_TRACE=1` writes the trunk's trace, `build/float_trace.txt`).
  A character's is eased the same way.
- **`--float-test`**: a trunk at rest sits **0.033 m** off the sea with the
  wakes in physics against **0.044** with them out; the MUTANT that floats on
  its own dent sinks to **0.146**. A raft-sized hull driven past 5 m off at
  2.5 m/s heaves it **0.27 m** against **0.06 m** with the wakes out. Every
  float check now measures against the sea plus the wakes with every dent
  taken out (the water as a body floats on it). `--no-wake-physics` is the
  A/B.

## Phase 5, as built (2026-12-20): the far wake

- **A hull lays a TRACK** (`FarWakes`, far_wakes.h): every `Wakes::Source`
  marked `hull` -- a raft today, an NPC boat later -- drops a crumb every 4 m
  (where, when, how fast), kept `far_age_s` (90 s), 64 at most; the four
  tracks nearest the camera are drawn.
- **Its wake is CLOSED FORM** (far_wake.h, C++ and HLSL alike): a point of
  the sea takes its nearest point on the track, x behind and y aside, and
  the Kelvin wake there is stationary phase's -- the transverse and divergent
  systems at k0 sec^2 psi, each weighted by the hull's footprint at its
  wavenumber, damped by its age as the solver damps it, cut where the
  coarse window's band cuts, and only where the hull had been far enough
  back to make it (its energy runs at half its speed). The slick lane the
  same, spreading and fading as the solver's.
- **Three numbers stationary phase cannot give were FITTED TO THE SOLVER**,
  at two speeds (`tools/profile/far_wake_fit.py` on `--wake-test`'s dumps):
  the arms stand inside Kelvin's 19.5 degrees and closer the faster the hull
  goes for its length (y drawn 1 + 0.3 Fr times as far aside: Rabaud &
  Moisy's narrowing), the cusp's 1 / sqrt(|g''|) capped at 0.65, faded over
  0.065 past it. Then ONE gain, `far_gain` 0.19, matches both speeds (0.190
  and 0.182 fitted), and `far_slick` 1.18 the lane.
- **Measured** 14-46 m behind a 3 m hull, the far wake against the solver's
  own field: correlation **0.80** at 2.5 m/s and **0.57** at 3.7 m/s -- the
  same waves, not just alike in size; the centre line alone is 0.99. The
  slick 0.999 at both. Two sign errors in the first version (a pressure
  presses DOWN; stationary phase's quarter turn) read as a correlation of
  -0.15 and then a wake a quarter wave ahead, and the dump found each.
- **Per TEXEL, not per pixel**: walking 64 crumbs per sea pixel, in the
  vertex and pixel shaders, cost +2.3 ms at 4K. A compute pass
  (`far_wakes.hlsl`) writes it once into a 512^2 texture of 1 m texels round
  the camera, already faded where the solver's window draws, and the sea
  samples that (t12): **+0.016 ms at 4K**, +0.007 at 720p, and nothing at
  all with no track.
- **What it shows, honestly: little, for a raft.** 100 m behind a raft its
  waves are millimetres (Kelvin's 1 / sqrt(r), and 40 s of damping) and its
  slick has spread to a quarter strength over a lane metres wide; from above
  in a breeze the far wake moves ~2,400 pixels of a 720p frame. It carries
  the wake on where it would otherwise stop at the window's edge, and it is
  there for bigger hulls -- an NPC boat is a `hull` source and nothing more.
  `far_gain` is the dial if a raft's should read further than physics says.
  `--no-far-wakes` is the A/B.

## Phase 6, as built (2026-12-20): waves feel the depth

- **Jeschke & Wojtan's four depths**: the coarse window's spectrum is rotated
  at four depths (`depth_levels`, log-spaced from `depth_min_m` 0.25 m to
  `depth_m` 16: 0.25, 1, 4, 16 m), each transformed back, and every texel
  takes the two levels that bracket its own generated water, by the log of
  the depth (`cs_blend`). A wave over a shelf goes as the water under it
  says -- slower, shorter, bending towards the shore -- which no single
  dispersion relation can give. Four rotations and four inverse transforms,
  one forward.
- **The fine window keeps one deep level**: under a metre the depth hardly
  matters (a 1 m wave over 0.25 m feels tanh 0.92), and with one level the
  inverse transform writes the field straight out, as before.
- **`--wake-test`** sets the window's water to one depth (`set_depth_override`)
  and drives the hull over it: at 2.6 m/s over **1 m** the transverse waves
  are **5.19 m apart against theory's 5.16** (U^2 = (g / k) tanh(k d)), where
  deep water makes 4.33 -- and the MUTANT with one deep level (`--no-wake-depth`)
  makes **4.30**. Between two levels it is the interpolation's own error: over
  0.6 m at 1.9 m/s, 2.91 m against 2.57 (deep 2.31).
- **The test had to keep off the critical speed**: at 2.8 m/s over 1 m (0.89
  of sqrt(g d)) it read 5.4 m against 7.1, because a transverse wave's energy
  there runs almost as fast as the hull -- the wave x behind was made x /
  (1 - n) back, 280 m for 40 m -- and no run in a 128 m window is that long.
- **Cost**: the coarse window 0.224 ms at 4K against 0.106 with one level
  (+0.12). The deep-water checks (Kelvin 4.05 m against 4.00, the far wake's
  fit, the dent model) are unmoved.

## How it is measured (the guard, in this engine's style)

`--wake-test`, headless, on calm water: drive a raft (or a scripted pressure
patch) in a straight line at a known U, read the field back, and assert
- the **wake half-angle** -- the envelope of the crests -- within a degree of
  19.47 at moderate Froude number;
- the **transverse wavelength** along the track within 5% of 2 pi U^2 / g;
- a **dropped body's ring**: crest radius against time follows each
  wavelength's group speed (long waves lead), not one speed;
- **nothing leaks**: the field's energy falls monotonically once the sources
  stop; nothing wraps round the domain; nothing grows on land.
The mutant is the one that matters: replace omega(k) with c |k| (a
non-dispersive wave equation) and the angle and the wavelength checks must
go red. A guard that passes with the dispersion deleted is not measuring a
wake. Cost by `--gpu-profile` marks ("sea: wakes"), at 1440p and 4K, with
and without disturbers.

## Decided (Mitch, 2026-12-20)

1. **Visual first.** Wakes are drawn only; the raft, swimmers and floating
   bodies keep floating on `ww_sea_at`. Physical pushback stays phase 4.
2. **Rigid bodies float BY MATERIAL** (phase 0): wood and wool float and can
   drift off; stone, metal and gore chunks sink, slowed by the water. Every
   one splashes and makes rings as it goes in. A density per drop shape /
   item and per felled piece, in data.
3. **NPC boats are expected later.** Phase 1 stays the 128 m field round the
   camera; the far-field analytic wake (option E -- a per-boat stationary
   Kelvin pattern scaled by U^2, beyond the field's edge) moves from "only
   if" to a planned phase, after the near field works. The disturber list is
   written for any number of hulls from the start.
4. **Foam is TUNABLE, starting between a thin realistic line and heavy
   white water**: the deposit rate, the decay time and the diffusion are
   data (a `wakes` block beside `water`), with tuning-panel dials, as the
   other look numbers are.

Still open: **wakes in dug water** (a pit, a flooded channel, a crater pool).
The design does it for free wherever the near field's top map shows open
water, so the default is yes; under a roof (a flooded tunnel) it does not.

## Sources

- Tessendorf, "Interactive Water Surfaces", Game Programming Gems 4 (2004):
  https://jtessen.people.clemson.edu/reports/papers_files/Interactive_Water_Surfaces.pdf
- Tessendorf, "eWave: Using an Exponential Solver on the iWave Problem" (2014):
  https://jtessen.people.clemson.edu/reports/papers_files/ewavealgorithm.pdf
- Tessendorf, "Simulating Interactive Surface Waves":
  https://jtessen.people.clemson.edu/reports/papers_files/SimInterSurfWaves.pdf
- Jeschke & Wojtan, "Generalizing Shallow Water Simulations with Dispersive
  Surface Waves", ACM ToG 2023 (DOI 10.1145/3592098):
  https://research-explorer.ista.ac.at/download/14240/14725/2023_ACMToG_Jeschke.pdf
- Jeschke et al., "Water Surface Wavelets", SIGGRAPH 2018:
  https://pub.ista.ac.at/group_wojtan/projects/2018_Jeschke_WaterSurfaceWavelets/WaterSurfaceWavelets.pdf
- Yuksel, House & Keyser, "Wave Particles", SIGGRAPH 2007:
  https://cemyuksel.com/research/waveparticles/
- Crest ocean system, dynamic waves:
  https://crest.readthedocs.io/en/4.23.0/user/waves.html
- Kelvin wake pattern: https://en.wikipedia.org/wiki/Kelvin_wake_pattern
- Real-time ship wakes from thin-ship theory (Liege thesis):
  https://matheo.uliege.be/handle/2268.2/25042
- Chalmers thesis, boat-centred GPU wake simulation:
  https://odr.chalmers.se/bitstreams/72eeb17c-9864-4265-8b9f-81ab66f05545/download
- Ang, "The Technical Art of Sea of Thieves", SIGGRAPH 2018 talks:
  https://history.siggraph.org/wp-content/uploads/2022/09/2018-Talks-Ang_The-Technical-Art-of-Sea-of-Thieves.pdf
- Mihelich & Tcheblokov, "Wakes, Explosions and Lighting: Interactive Water
  Simulation in Atlas", GDC 2019 (not read: too large to fetch):
  https://gpuopen.com/gdc-presentations/2019/gdc-2019-agtd6-interactive-water-simulation-in-atlas.pdf
- Müller et al., heightfield fluids:
  https://matthias-research.github.io/pages/publications/hfFluid.pdf
