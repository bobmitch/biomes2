# ADR-018: What a death leaves -- thrown loot, ragdolls, and the body bursting

Status: **proposed**, 2026-12-12. **Phases 1 and 2 are built**: loot
thrown out of the body as physics objects, a shape per item, caught by E
or by touch (`--combat-test` E); and the body as an articulated ragdoll for
every kind, thrown by the killing blow, at rest in one to two seconds,
lying there and then sinking away (`--wildlife-test` W12). **Phase 3 is
built**: the body swells and bursts into chunks and spray, the blast shoves
what is round it, and the Gore slider scales it or fades the body instead
(`--wildlife-test` W13). **Phase 4 is built**: the burst lays blood on the
ground, logs and walls round it as splats (W13 again). None of it has been
played in the window.

Decided with Mitch on 2026-12-12:

- **Loot comes out of the body as physics objects**, popped out so it
  scatters, and is collectable once at rest -- or DURING its flight: E on
  one mid-air, and a drop still in the air that hits the player is caught
  outright. "Be fun to catch stuff."
- **The corpse is an ARTICULATED ragdoll, for every kind** -- the
  quadrupeds and the humanoids (the mimic and the Satyr Lord, on the
  player's 65-joint mesh) -- with a mass from its body.
- **Once it has come to rest, after a short delay, it EXPLODES**: it
  twitches and swells for about 1.5 s, then bursts into physics chunks
  (bouncing off terrain, logs and buildings) and several GPU particle
  systems (blood, a mist, small bits).
- **The blast SHOVES what is near it and hurts nothing**: loot, logs, other
  corpses, the player.
- **Blood leaves SPLATS** on the ground, logs and walls, fading over a few
  minutes; chunks lie a while and fade.
- **Every kind explodes, each with its own gore**: a `gore` block in
  creatures.json (blood colour, chunk colours, how much). The mimic may
  bleed black; the Satyr Lord goes bigger.
- **A display option, "Gore"**: a slider, 0 (no burst -- the body just
  fades) to 3x (ludicrous), 1 by default, scaled by body size.

## Context

- **A drop was SET DOWN, never dropped** (drops.h, ADR-009 decision 12b):
  placed on the edited ground under it with a static capsule and no falling
  phase, because a dynamic heap of logs kept coming to rest standing on its
  ends. That was right for firewood and is wrong for a sheep's loot, which
  should come out of the sheep.
- **Every drop was a heap of three logs, tinted.** Wool and mutton were
  firewood-shaped -- invisible as a problem while they never moved, and
  absurd once a "log heap" is tumbling through the air off a dead sheep.
- **A dead quadruped plays a roll-over clip for 12 s and sinks**
  (`Corpse` in main.cpp); a dead humanoid simply vanishes. Nothing about a
  body has a physics body once it is dead.
- **The particle layer already does most of a burst's spray** (ADR-008):
  ballistic cutout kinds that collide with the near field, `blood` among
  them, and ADR-013's sorted translucent pass for anything soft. What it
  does not do is BOUNCE OFF A LOG: the near field's occupancy is terrain at
  1 m, so anything that must roll over a felled trunk or rattle off a wall
  has to be a Jolt body.
- **There are no decals.** Nothing in the engine projects onto a surface
  after the fact.

## Decisions

### 1. A drop is thrown, then set down

A kill no longer calls `Drops::add`; it calls `Drops::throw_out`, which
makes a drop with a DYNAMIC body at the creature's middle and a velocity:
up `pop_up_ms`, out `pop_out_ms` on a bearing of its own, and a tumble of
`pop_spin` rad/s (items.json's `drops` block), every roll from the
creature's own hash so a death is repeatable. A drop of count n is thrown
as up to `max_thrown` (8) separate objects, the count split between them,
because six mutton coming out of a two-star sheep is six things in the air,
not one.

**A flying drop is never merged.** It settles when it has been under
`settle_speed` (0.15 m/s) for `settle_s` (0.4 s), or Jolt has put it to
sleep, or it has been in the air `air_max_s` (8 s) -- and settling is the
old drop exactly: the body goes, the pose it came to rest in is kept, it
merges into a resting drop of the same item within `merge_m`, and a bundle
gets its static capsule. **So the cost is bounded by what is in the air**,
and a field of loot after a hunt is the same handful of static poses it
always was. A drop that settles below the ground under it (it fell through
an edit seam) is put back on the ground.

The other callers -- felled wood, a destroyed piece's refund, a spit taken
down, a sapling's branches -- keep `add`. Wood coming apart is a round
fading into a bundle where it stood, and nothing about that wanted to fly.

### 2. A drop's shape is its item's

items.json `drop_shape`, a closed vocabulary: `bundle` (the three logs, the
default), `branch` (one stick), `haunch` (a joint of meat on a bone) and
`fleece` (a lumpy tuft). The item's `drop_colour` still tints it. Each
shape is ONE procedural mesh, drawn in one instanced call per shape, and a
CONVEX HULL built from the same vertices for the flying body -- the felled
pieces' rule that what collides and what is drawn come from one set of
numbers. A vertex carries a MATERIAL as well as a position and normal (0
the item's tint, 1 bone, 2 fleece), because a haunch is meat AND bone and
no tint can say both.

Mass is the shape's nominal one (a haunch 1.2 kg, a fleece 0.6, a bundle
6), which only matters for how far the blast in phase 3 throws them.

### 3. Caught by E, or by touch while in the air

**E works on a moving drop** because `aim` reads the drop's live pose; a
flying one gets a third more radius, since the crosshair is chasing it.

**Touch catch**: a drop that is AIRBORNE -- no contact for the last
`kAirborneGap` (0.1 s), and past a `catch_grace_s` (0.2 s) after being
thrown, so the creature's own corpse is not a catcher -- whose swept path
this frame passes within the player's capsule radius plus its own goes
straight into the bag (`Caught: Raw mutton`). On foot only, and not when
the bag has no room: a drop the player cannot hold bounces off them like
any other. A drop rolling along the ground is NOT caught by walking into
it; it is kicked, which is the bump mechanic (physics_world.h's `bumps()`),
and E picks it up.

### 4. Saving

A flying drop is saved where it is, with a flag; it loads as a dynamic body
at rest there, so a save taken mid-flight falls the rest of the way on
load. `drops.bin` is DROPS003 (a flags byte); 001 and 002 still load.
Nothing else in this ADR is saved: a ragdoll, a chunk, a splat is a
moment, not a thing.

### 5. The ragdoll (phase 2)

Jolt's `Ragdoll`: a capsule per MAJOR bone and a swing-twist constraint per
joint, built at startup per kind from its rig -- the quadruped rig's 25
joints, and for the humanoids a reduced set of about twelve (pelvis, two
spine, head, upper and lower arms and legs) with every other joint riding
on its nearest mapped ancestor. Its mass is the body's VOLUME at 1000
kg/m^3, times the star scale cubed. At death the ragdoll is posed from the
animator's current pose with the velocity the creature was moving at, plus
the killing blow's impulse at its point, and from then on the mesh is
skinned from the ragdoll's bodies. A ragdoll is near the player by
construction (a kill happens within reach), so its cost is a handful of
them at once; `kMaxRagdolls` caps it and the oldest goes first.

**Rest** is the body's MASS-WEIGHTED speed under 0.1 m/s for 0.5 s, or
Jolt asleep, or 10 s -- and then every part is put to sleep, as a log at
rest is told it has arrived (`rest_body`). Not the fastest part: a mimic's
forearm lying on the ground against its own cone limit swung 8 cm either
way at 3 Hz for seconds while the rest of it lay still (traced), and that
is a twitch to cut short, not a body still falling. Before that, 1.5 s
after death the joints STIFFEN (angular damping 1.2 -> 4) -- rigor, which
is what most of that hum was missing.

**Built (phase 2)**: `engine/character/ragdoll.{h,cpp}` and
`PhysicsWorld::add_ragdoll`. Every joint not carrying a part rides on its
nearest ancestor's, and NOTHING IS AUTHORED IN A REST POSE: the parts are
placed from the skin matrices the animator handed the renderer that frame
(a joint's world position is its skin applied to its bind position), so a
sheep and a satyr go through the same code. Masses: an amalthea 82 kg
(wool is air: the density is cut by the fleece's inflation cubed), a
mouflon 101, the mimic 79. The swell is phase 3's, with the burst it
leads to; until then a body lies `kCorpseLie` (6 s) and sinks.

### 6. The burst (phase 3)

- **The swell first**: once a body has lain at rest a moment, 1.5 s of its
  torso's joints scaled up to 1.25 with a twitch of noise -- a scale in the
  skin matrices about the barrel part's centre, which the rigid skinning
  makes one multiply -- the delay and the length in the kind's `gore`
  block. Moved here from phase 2: a swell that led to nothing but a sink
  would be a promise the body did not keep.

- **Chunks are Jolt bodies**: a few dozen convex lumps (meat, bone shards,
  fleece, sized from the body and the kind's palette), bouncing off terrain,
  logs and buildings, faded after `chunk_life_s`. A global cap
  (`kMaxChunks`) retires the oldest, so ten bodies bursting at once cannot
  cost more than one big one.
- **Spray is particles**, in particles.json, as several rows: `gore_blood`
  (cutout droplets, the existing `blood` row's look), `gore_bits` (small
  cutout scraps), and `gore_mist` through ADR-013's TRANSLUCENT pass, which
  was built for exactly this -- a few large soft elements, sorted and lit by
  the six-way bake. A row's colour is overridden per burst by the kind's
  blood colour, riding in the spawn request's spare words as the emitter
  radius does.
- **The blast** is an impulse on every dynamic body within `blast_m` --
  drops (a resting drop is re-thrown: it gets a body again), logs, other
  ragdolls, chunks -- and a knock on the player's velocity, falling off
  with distance. No damage anywhere.
- **The Gore slider** (Graphics, saved) multiplies every count and the
  chunk size; at 0 the body fades with the trees' dither once it has
  rested, and nothing bursts. Body size scales it first: a burst's budget
  is proportional to the body's volume. (2026-12-13: its 1 is now twice
  the tuned burst and it runs to 6, twelve times -- for fun.)

**Built** (2026-12-12), with three departures from the above:

- **A row's colour is NOT overridden per burst.** The kind's `gore` block
  in creatures.json NAMES its rows instead (`blood`, `mist`, `bits`), and
  particles.json carries `gore_ichor` and `gore_ichor_mist` beside the red
  ones -- the mimic bleeds black with no change to the pool. A colour is a
  row, as everything in that table is, and the spare words stay spare.
- **Chunks are GIBS in the drop layer** (`Drops::throw_gib`), because it
  already throws, poses and draws convex lumps: three new shapes (meat,
  bone, fleece), a size and a colour each, never picked up, caught, merged
  or saved, gone after `chunk_life_s`, the oldest first past `max_chunks`.
  Their count is `chunks_per_kg` of the body's mass, clamped, times the
  slider and the kind's `amount`; their mass is flesh's for their size.
- **The swell is a 3 x 3 per PART in `ragdoll_skin`** (a part's frame
  times its own matrix, so a scale is about its middle): the TORSO parts
  (`RagdollDef::Part::torso` -- the quadruped's barrel, the humanoid's
  pelvis and chest) scale to `swell`, and every part turns a few degrees
  about an axis of its own, jerking -- the twitch. Nothing physical moves.
- **The blast is `PhysicsWorld::blast`** -- an impulse of `speed` (and
  `lift`) times the body's own mass, falling to nothing at the edge, so a
  log and a chunk move alike -- plus `Drops::shove`, which gives a resting
  drop a body again, and `knock_character`, a horizontal push that dies
  away over a third of a second. The ragdoll leaves physics FIRST, so it
  does not shove itself. Its reach grows with the root of the body's mass.

**Measured** (`--wildlife-test` W13, a sheep 2.6 m from the player): at
Gore 1 it swells to 1.25 and bursts 1.9 s after coming to rest, into **25
chunks** (82 kg x 0.3), **348 blood, 41 bits and 7 mist** elements; the
blast throws a bundle of wood lying beside it **2.3 m** and knocks the
player **0.33 m**, their health untouched; six seconds later all 25 chunks
lie within 5 cm of the ground and none past 12 m. At Gore 3, **74 chunks
and 1,044 blood**. At Gore 0 the body fades and nothing is thrown. The
physics step over the first third of a second of a burst is 0.13 ms
against 0.055 with no body. Stills `build/gore_swell.bmp`,
`gore_burst.bmp`, `gore_after.bmp`.

**A comment row in particles.json takes the whole table down.** The first
build put the gore rows' note in a row of its own with no `id`, as
creatures.json allows; the particle loader refuses that, so EVERY particle
kind went with it -- chips, flames, smoke -- and the only trace was a line
in `build/startup.txt`. The burst's own counts reading 0 is what found it.

### 7. Splats (phase 4)

A small decal layer: oriented boxes projected onto the depth buffer in one
screen-space pass before the composite, MULTIPLYING both scene targets by
the blood's colour ratio (for a diffuse surface, multiplying the radiance
by the ratio of albedos is changing the albedo), with a wet sheen and a fade
over `splat_life_s`. Placed by CPU rays from the burst's centre into
physics (terrain, logs, built pieces), not by reading GPU particle hits
back: a ray is deterministic and needs no readback. `kMaxSplats` (256),
oldest first.

**Built** (2026-12-12; `engine/render/splats.{h,cpp}`,
`shaders/splats.hlsl`), as decided, with these particulars:

- **Drawn after the opaque scene and before anything blended** (the build
  ghost, the sparks), into the THREE scene targets with no depth buffer
  bound -- the depth is read as a texture for the length of the pass. A
  splat's box is drawn by its BACK faces, so it draws with the eye inside
  it, and the blend is a multiply that leaves the direct and ambient
  targets' alpha alone (they carry the contact-shadow and AO shares) and
  takes the puddle's reflection away under the blood.
- **It does not smear down the side of a trunk**: the surface's own normal
  is taken from the depth (its derivatives, before any discard) and a
  pixel facing away from the splat's normal takes none of it.
- **The rays are `PhysicsWorld::static_ray`**: static bodies only, so no
  splat is laid on a log that then rolls away or on the burst's own
  chunks, and the normal comes back with the distance. One ray straight
  down for the pool under the body (half as big again), the rest mostly
  downward, nearer bigger; `splats` of them times the Gore slider, out to
  `splat_reach_m` times the root of the body's size (creatures.json's
  `gore` block). A kind's `splat` colour is its own -- the mimic's ichor
  leaves black.
- **The pattern is procedural**: a ragged pool from two octaves of value
  noise round the middle and droplets on a jittered grid flung round it,
  darker where it is deep. A splat fades over the last third of its 20 s
  (180 s at first, which lingered far too long), and presses the grass
  once as it lands rather than every frame.

**Measured** (`--wildlife-test` W13): a sheep at Gore 1 lays **9 splats**,
every one on the ground within 1 cm, the furthest 0.8 m out; at Gore 3, 28;
at 0, none. In the picture -- the same still with the layer on and off,
twice off for the drift floor, the ground cover off -- **5,738 pixels move
over 60 levels against a floor of 1,749**, and 5,085 of them get darker.
**Cost**: 256 splats overlapping in one 6 m patch at 1440p, **0.18 ms**
(the frame 6.19 -> 6.38 ms); 64, about 0.02; none, the pass is not
recorded. `--shot ... --splats <n>` lays n in front of the camera for
`--gpu-profile`; `--no-splats` is the A/B.

**The ground cover hides most of it.** The meadow is 60 cm of sward over
the ground the blood lies on, and the blades are near vertical, so the
facing test rightly gives them none: in the spawn meadow a burst's pool is
glimpsed between blades. The picture check is taken with the grass off for
that reason -- and because two captures of one camera in a swaying meadow
differ on 22,712 pixels, more than the blood itself.

**The grass is pressed round it** (2026-12-13, after the first look):
in a 60 cm meadow a splat under the sward and a chunk in it were nearly
invisible, so the trample map presses a disc 0.55 m wider than each, as it
does for loot; a pressed blade lies face up and the decal tints it. The
map's cap went 64 -> 160 stamps for it, for 0.005 ms. Pressed every frame
they lay there, both held the sward rigid and read as the grass being
worked on constantly, so now a splat presses once as it lands and a chunk
paints only its PATH -- a swept capsule while it moves along the ground --
and nothing once it rests; the map's slow fade stands the grass back up.

## Phases

1. **Thrown loot** (decisions 1-4). Guard: `--combat-test` E -- a kill
   throws its loot as flying drops, every one settles, the counts are the
   roll's, a thrown drop is caught by touch and another by E mid-air, and
   a save mid-flight falls on load.
2. **Ragdolls** (decision 5). Guard: a kill on a slope ends with the body
   down the slope from where it fell, every part on the ground and none
   inside it.
3. **The burst** (decision 6), and the Gore slider. Guard: chunks and
   particles counted per gore level, 0 at 0, the blast moves a nearby drop.
4. **Splats** (decision 7). Guard: `--wildlife-test` W13 -- splats laid on
   the ground by the burst, more at a higher setting and none at 0, in the
   picture against a drift floor, and gone when their life is up.

## Not decided

- Sound: there is no audio.
- Whether a burst should ever hide loot inside the body (loot thrown out
  of the explosion rather than at death). Today it is thrown at death.
