# CLAUDE.md

Procedural voxel world generator for a bounded disc world. Full design in
`docs/worldgen-design.md` — read it before changing anything in `worldgen/`.

**ADR-021 (`docs/adr-021-outward-world.md`, proposed 2026-12-16) reshapes
the world layout** -- danger outward again, a central start, MOUNTAINS
scattered by the seed (decision 4, revised 2026-12-17: the ring range with
walled passes was built, read as a wall, and dropped -- tag
`range-ring-last`), water as the sea everywhere -- and supersedes ADR-015
decisions 1-3. Read it before starting any of its
phases. **Phase 1 is built (v35, v36)**: danger outward, five rings, a
central start (`spawn.band`, no shore march since v36), the ring wall
disabled in the data (`wall.enabled` false) and the breach off. **Phase 2
is built (v38)**: the DISC is R 12 km and the LAND keeps a radius of its own
(`WorldParams::land_radius`, 10 km), so the land, the rings and the start
keep their size and the outer 2 km is sea for phase 3's range; and layer 0's
regime has a RADIAL BIAS (continental centre, broken middle rings, the rim
left alone). `validate --radius 10000` / `--no-regime-bias` and `BIOMES_L0`
`radius=10000` / `regime_bias=0` are the A/Bs. Anything that means "where the
land ends" reads `land_radius` (or `worldgen::land_edge`), not `radius`.
**Phase 3 is built as MOUNTAINS (v40)**: ~15 massifs a seed
(archetypes.json `mountains`, `field.h` `mountain_one`), 61-610 m over
their foot, more and taller outward, LAND ONLY so no coast moves -- except
the three boss candidates of 305 m+ in ring 5, which are in layer 0's MASK
and may grow their island (one island, no new islet, 240 m clear of any
other). `glacier` is the mountain row, placed by geometry above a 50 m
snowline, with trees, forage and goats; `olympus` is RESERVED (no land
until the final boss transforms a mountain -- engine work not done). On the
GPU each massif is two float4s of `WorldConstants` read by index
(`WG_MOUNTAIN_A/B`); in C++ `MountainParams` is passed by reference
(`WG_IN`) -- a struct of eight 32-float arrays by value cost the field 15%.
`startup.txt` lists every massif with a `--cam`, the boss ones marked.
`validate --no-mountains` / `BIOMES_L0="mountains=0"` are the A/Bs.
**Phase 6a is built (v41)**, the rings' content before their look: a
biome's `trees.scale` (a map by species, on the height band, blended by each
biome's share of the species picked) makes forest's oaks x1.45 and taiga's
spruce and fir x1.3; meadows grow birch groves (fewer oaks), more flats,
fewer caves; wetland has snags and 1.5x mist;
drowned aqueducts and tin moved to rift (their `max_slope` 0.50, since rift
is steep). Forest's overhang is NOT raised: a placed cave charges
`overhang_strength x overhang_scale` against its rock cover, and 0.15 already
cost forest its guaranteed caves (ADR-021 phase 6). `validate --tree-sites <seed> --tree-sites-at x z` lists the
nearest and TALLEST tree of each species round a point.
**Phase 6b is built (v42)**: apple (meadows), cypress and olive (rift, its
first trees) and grey_willow (wetland's dead grey willow, the `snag` form
with pale bark), appended so no older species id moves. Two new mesh forms
(`columnar`, `gnarled`) and two shape numbers (`spread`, `twist`), all 0 by
default so every existing tree builds the mesh it did.
**Phase 6c is built (v43)**: a barrow (forest; a `mound` stamp, the bowl with
a negative depth), a sunken stone circle (wetland) and a classical karst ruin
(rift; a pad), each with a site-bound stone kind kept to a RING round the
site (`site_ring_m`: the kerb, the circle, the colonnade); rock kinds have two
more mesh families, `standing` and `column`. **Since v44 layer 6's overhang
fades out over every stamped site's footprint and shoulder** (field.h
`site_overhang_keep`, CPU and GPU), so a stamped floor is the real floor: a
site pad's 3D relief 25.00 m -> 0.25 m, the aqueduct a flooded channel again.
`validate --no-site-flatten` / `BIOMES_L0="site_flatten=0"` is the A/B.
**Phase 6d is built (v46)**: karst TERRACES as a biome height profile -- a
row's `terrace` (`step_m`, `riser`, `fine`; rift 16 m, 0.3, 0.1) quantises the
biome's own coarse octaves into treads before the blend (field.h
`layer4_terrace`), and rift's overhang is 0.25 (was 0.70) so they read. The
risers do NOT widen with the voxel: that changed the terrace's shape between
LODs and failed LOD agreement (1.46 at 4 voxels); at 1 it is 0.79.
`layer4_profile` is one fbm loop now (three blew FXC's register budget),
bit-identical for every biome without terraces. **Phase 6e is built (v47)**:
STRATA (archetypes.json `strata` and a biome's `strata_m`; highland 2.5 m on
20 m beds, field.h `strata_carve`, the ring face's bedding term as a cut at
the surface, refused over period / 8) and the badlands' ARCH, a layer 11 site
whose stamp is 3D only (`site_arch_density`, a rib unioned into the density,
SITE_STAMP_ARCH 6). On the GPU one site bin walk returns both the overhang
fade and the arch: two walks blew cs_vertices' register budget. `validate --height-line x0 z0
x1 z1` prints terrain_height along a line on seed 0; `--site-list <seed>`
lists every layer 11 site.
**Phase 6f is built** (presentation only, no version bump): wetland
ground is peat (Ground051), rift ground terracotta clay (Ground025) under
limestone rock (Rock052), highland rock marble (Rock026) -- `scans.json`
and archetypes.json's `materials`. **Phase 7 (progression rewired) is
DEFERRED** (2026-12-18): the early game is refined on prototype feedback
first. Its reveal now points at the TRUE MOUNTAIN (`true_summit`, one of the
three boss candidates), not a summit reached by tunnels, and turning that
massif into the reserved `olympus` at the final boss is not built (gaps.md).
The v23-v30 entries below describe the ring and
the rim start, which are not in the world any more; their coordinates are
stale again -- take a `--cam` from `build/startup.txt` (seed 0 spawns at
(129, 44.7, 328) since v52). `validate --river-water` is phase 0's reading.
**v51 is a more ARCHIPELAGIC layer 0** (after ADR-022 was played: "too
landmassy"): the centre's regime bias 1.5 -> 0.3 with the FINE noise given
back over the centre (`regime_fine_centre` 0.4), so the start's land breaks
into islands with narrow channels, and a land offset (`sea_bias` -0.06) full
from the regime's outer_t and gone by rim_t, so the seas widen through the
middle rings while the boss ring keeps its land (faded across it, 2 seeds in
200 came up short of a boss candidate); land re-solved to 27% (was 29.4%,
validate's target moved with it). 48.7 landmasses a seed (38.9), the start's
holding 20% of land (28%), the landmass a land cell is on by ring
20/13/8/7/6% (25/18/13/10/7). Both terms are WorldParams and `BIOMES_L0`
keys, 0 being v50's world; `validate` now reads `BIOMES_L0` too. A seed
with no valley is a reading, not a failure (6 in 200: valleys need a
landmass big enough to drain). **There is no boat**, and a swim is ~8 s of
stamina: see gaps.md.
**v52 puts POCKETS AND BANDS of the next rings round the start** ("too
predominantly meadows": 63-86% of the land within 2 km of it was, and the
nearest tier 3 ground a median 2.7 km off). Biomes are placed by DANGER
alone, and its wobble (typically 0.15) could not lift the centre to the 0.24
where tier 3 begins. So the field takes more wobble (`danger_centre_boost`
0.30) and winding bands (`danger_band` 0.30, where a second noise crosses
zero) over the CENTRE alone (field.h `layer1_centre`, gone by r 5 km: the
same noise everywhere mixes the outer rings and fails the radial order), and
the quotas moved: meadows and taiga 0.14 -> 0.11, the rest to tiers 3 and 4.
Over 200 seeds the calmest biome holds 47% within 2 km, tiers 3 and up 9%, on
196 seeds (`validate`'s `start mix` reading); radial order's worst 0.79 ->
0.83. `--danger-centre 0 --danger-band 0` (and `BIOMES_L0`) with the old
quotas is v51 bit for bit. **Pockets are empty of creatures**: only meadows,
forest and glacier have spawn rules (gaps.md).
**v54 starts the player 200-700 m from the DARK FOREST** (spawn check `near_biome`:
sixteen straight lines, over land all the way, none of it nearer than `min_m`; then
1200 m, then dropped). A played seed's start was an all-meadow lobe 2.4 km on foot
from any; 8% of seeds were over 1 km off and 38% under 200 m. It chooses the START,
not the biomes: the field is v52's. 200 of 200 seeds strict; it is the criterion that
binds (134 seeds).
Rivers are SHELVED (ADR-021 decision 7): above sea level (tag
`river-levels-last`) and cut below it (tag `channels-last`) were both built,
played and dropped. Water is the sea; rivers are layer 5's dry valleys.
**Since v48 nothing treats a valley as water**: trees, rocks and forage grow
in it (they had kept clear of a ~70 m strip down every one), the grass bake
and the forest map follow, and the map no longer paints it blue. A valley cut
below sea level holds the sea by the half-space rule and draws as water.
Nor do cave mouths, flat sites, layer 11's sites (the aqueduct's trench
included) or the spawn keep clear of a valley, and the spawn's criteria are
`near_shore` (flint) and copper: `near_shore_or_river` and `near_river` (clay
on a bank, a waterwheel's depth) are retired and REFUSED by the loader, as is
a site's `needs.near_river_m`. `validate --site-list <seed>` also lists the
ten valleys nearest the spawn.

**ADR-022 (`docs/adr-022-guide-and-hermit.md`, 2026-12-19)** adds Aetos
Dios, the eagle who guides, and the hermit who marks the copper. **Since
2026-12-23 the satyr shrine is marked by the eagle's `rested` visit, the morning
after a character's FIRST NIGHT'S SLEEP (`on_slept`)**, not by the stone at the
spawn, which does nothing; the first visit only says to find wood, build and
rest. Phases 1
(talking, `player_state`, `rocks.nearest`, the hermit's rules) and 2 (his
hut, a v50 layer 11 site 600-3000 m from the spawn since v51, put up from WORLD-OWNED
pieces), 3 (the eagle's procedural body and animator) and 4 (his visits,
the three story gates) are built -- not yet played; see "Talking" below.

**ADR-028 (`docs/adr-028-smith-quest.md`, 2026-12-23) is the SMITH'S QUEST**,
built, not yet played: metal is KNOWLEDGE now. The hermit is a stranger who keeps
an orchard at the forest's edge (his hut moved there, v53) and is DIONYSUS once he
remembers; shown copper ore he marks a camp in the dark forest where HEPHAESTUS is
caged; the cyclops WARDEN's death gives the key; freed, he gives his tongs, which
grant the `forge` capability the furnace and all copper things need (recipes.json
`needs`), and comes to live by the first furnace the player builds. Three
`smith_camp` sites a world, one chosen WHEN HE REMEMBERS (progression.lua
`smith_camp`: unexplored and on the start's island first) and put up there and then
as a 272-piece prefab. New script verbs: `carries`, `take`, `map.explored`,
`remove_creature`, `arrive` (someone appears beside a place when nobody can see it),
`build.remove`, `build.find`; events `on_piece_placed`, `on_creature_arrived`.
**Their stones are WORN in the vertex shader** (2026-12-24, `worn_stone`): the
mesh stores the plain box's points and a code for each one's row on its stone;
joints, chipped arrises and how proud a stone stands come from the WORLD
position, so no two blocks match. Two meshes a type (`lod_verts` past 16 m,
`kStoneNear`), and it CASTS as its plain box. **A joint between two pieces shows
a BURIED face's side, whose light texels are zero**: it drew black lines, so a
vertex near a rim also carries the texel over that rim (`tan[1]`).
**A box edge has ONE list of points, both its faces sewn to it**: cut apart, a
joint running out at the top left a hole to the sky. `--build-test` 36 checks it.
**Stone blocks** (`shape.kind: block`, `build_block`, mat 18 in build.hlsl) are
drawn as ashlar courses and locked behind `masonry`, which nothing grants yet
(`--free-build` shows them). `--smith-test` is the guard.

**ADR-029 (`docs/adr-029-strand-hair.md`, 2026-12-24) is STRAND HAIR**, built, not
yet played: hair as simulated strands on the player and on any creature whose row
names a groom (`hair` in creatures.json; the Satyr Lord, the stranger, the goat
today). A groom is a ROW of `game/data/hair.json`, GROWN on the wearer's own skin
at startup. See "Strand hair" below; `--hair-test` is the guard.

**THE SATYR (2026-12-24)** stands where the mimic did (`was: ["mimic"]` carries
saves over; `--mimic-test` is `--satyr-test`), built, not yet played. `"model": "satyr"` (`engine/character/satyr.{h,cpp}`) is the
MALE pack to the waist -- its skin, face, clips and moves -- on a goat's legs made
at startup: the haunches and tail one surface-nets skin, hooves, horns, ears, reed
pipes and satchel as tubes, numbers in the row's `body`. The Satyr Lord wears it too.
- **THE LEGS ARE SOLVED, NOT PLAYED** (`CharacterModel::Digitigrade`,
  `solve_digitigrade`, last thing in the animator's update): the joints keep the
  man's REST pose, which the clips and moves are written on, and a goat's BIND
  pose; each hoof goes where that foot's ball is, and thigh, shank and cannon fold
  between it and the hip. Anything reading a posed leg after `update` gets the goat's.
- **Its fur is a second groom, a PELT** (hair.json `"pelt": true`, a creature's
  `pelt`): bands with heights (`y0`, `y1`) on skin facing any way (`all`), no rigid
  field (its joint's legs move apart), guides matched by skinning. Two of
  HairSystem's eight bodies a satyr; past them the coat's shading and a stand-in
  beard (character.hlsl classes 13, 14). Nothing grows on horn, hoof or leather.
  Three satyrs within 5 m at 4K: +3.4 ms, 0.3 of it without strands.
- **A creature HOLDS an item** (`"holds": "club"`, `set_creature_held`) and swings
  it by a MOVE (`attack.move`, `club_smash`) on the blow's own clock
  (`Combat::swing_u`), so the club comes down as the windup ends. `--creature satyr
  3 0 0 1 0 3.5` stands one at the blow (pose 3 to 4 is the move, 3.5 landing).

**CLOTHES ARE CUT FROM THE BODY THEY ARE WORN ON** (2026-12-25, played;
`engine/character/garment.{h,cpp}`, a wear item's `garment` block). All eight pieces
are drawn: a hood or cap, tunic, leggings or trousers, foot wraps or boots, in wool and leather.
- The cloth is a surface let out from a BLURRED distance field of the body (from the
  skin itself it is body paint), cut to its edges, those rolled and whip-stitched,
  skinned as the skin under it, a skirt as the thighs. Six `cut`s, two `cloth`s
  (character.hlsl classes 15 leather, 16 wool, over the Leather030 and Fabric001
  scans in the bind pose). Heights are the MALE body's and are mapped by joint onto
  another's, so one row fits both packs.
- **WHAT IS UNDER IS LEFT OUT** (`covers`): skin by any garment, trousers by the
  tunic, the tunic by the hood, so nothing pokes through. An OUTFIT is made per
  combination the first time it is worn (`outfit_of`, main.cpp; ~120 ms for a set).
- **NOTHING IS WORN ON THE HANDS**: they hold things. Gloves were built and removed; what goes
  on a hand later is a weapon.
- **FEET ARE A PAIR**, cut a side at a time on a finer grid (`build_pair`), placed by the joints. Trousers go over foot wraps and INTO boots: `Garment::tuck` draws them in
  to the boot's top. A boot's `sole_m` lifts the body (`set_sole`).
- **A HAT TELLS THE HAIR** (`HairHat`, hair_sim.hlsl `under_hat`): a strand under it
  has no width, and by a cap's rim it is drawn in to the head. Never call a function
  that moves a point inside the constructor that reads it.
- **WHAT A PART SHOWS IS NOT WHAT IT WEARS** (`Survival::look`, `shown`; ADR-033
  decision 10): drawing asks `shown`, every number asks `worn`. "Show headgear" in the
  inventory is its first use, transmog the next; `--hide-headgear` for a still.
- `--wear a,b,c` puts them on through the bag; `--pose-sheet --pose-only
  wear_all,wear_head,wear_nape,wear_legs,wear_sprint,wear_crouch,wear_feet,wear_feet_side` are stills;
  `BIOMES_GARMENT_OBJ=<path>` writes a mesh. 4K cost: within noise.

**ADR-023 (`docs/adr-023-raft.md`, 2026-12-19) is the RAFT**, the first thing
that crosses water: built in water near a workbench (50 wood, 12 leather, 6
wool), boarded with E, sailed with the weather's wind at four sail levels on
a Valheim ladder (W/S), steered by a tiller (A/D) that also paddles it in a
calm, riding the swimmer's own sea and never capsizing, damaged by ramming
land and by a satyr's blows, sunk at zero health, saved with the world. Not
yet played; see "The raft" below and `--raft-test`.

**ADR-026 (`docs/adr-026-water-interaction.md`, 2026-12-20) is WAKES,
RIPPLES AND SPLASHES**: proposed as a 128 m camera-centred spectral wave
field (eWave's exponential integrator, exact deep-water dispersion) on top of
the unchanged Gerstner sea, fed by hulls, swimmers and bodies as pressure.
Decided: visual first, bodies float by material, NPC boats later, foam
tunable. **Phase 0 is built**: every dynamic body (felled wood, drops, gibs,
ragdolls) is buoyed through Jolt's exact submerged volume against the
swimmer's own sea (`PhysicsWorld::float_bodies`, `ww_sea_at_n`) at its
material's density (items.json `buoyancy`, `drops.float_kg_m3`), and going
in or out is an event (`take_water_events`). Before it they fell through the
sea. `--float-test` is the guard, `BIOMES_NO_BUOYANCY=1` the A/B.
**Phase 1 is built**: `engine/render/wakes.{h,cpp}` + `shaders/wakes.hlsl`
solve a 512^2 x 0.25 m toroidal window round the camera in Fourier space
(0.08 ms a frame, only while something is in the water); the sea adds its
height per vertex and its slopes per pixel (`wake_at`, t10;
`--water-debug 15`). Sources (`wake_sources_frame`, main.cpp, through
`PhysicsWorld::water_bodies`): raft hulls, floating bodies, characters and
their strokes, entry impulses -- numbers in archetypes.json `wakes`.
`--wake-test` measures a driven hull's wake against Kelvin (4.05 m against
2 pi U^2 / g = 4.00, arms at 17.7 degrees) and the non-dispersive mutant
fails it. **Phase 1b makes it SEEN** (played: "physically correct, extremely
hard to see" -- the wake was no steeper than the wind's ripples, and a
surface looked down on reflects 2%): stronger sources, a shading-only
`slope_gain`, crests tinted, a TURBULENCE field beside the waves (white water
3 s, the SLICK 45 s: the wind's ripples flattened in the lane, which is what
shows a wake from afar), a milky lane, and CAUSTICS on a shallow bed from the
wakes' and the ripples' curvature (`--no-caustics`, `--water-debug 16`).
`BIOMES_WAKE_PLAIN=1` / `BIOMES_WAKE_SEA` are the test's before-and-after.
**Phase 1c**: caustics are drawn by the GROUND now (`caustics.hlsli`'s
`caustic_gain` on the direct sun in `mesh.hlsl` and `rocks.hlsl`, the ripple
tiles and the wakes at t32/t33 of the terrain's table, constants in
ShadowConstants' `l_caus` / `l_caus_wake`), so they show from under the
water too; and the solver no longer damps the last 40 cm of water (a splash
in knee-deep water makes rings). **Phase 2 is built**: splashes --
`splash_frame` (main.cpp) throws particles.json's `splash` / `spray` off
physics' water events, a swimmer's strokes and a raft's bow (silent:
synthesised splash sounds were built and removed as artificial); and a colliding particle that
falls through sea level ends there (`BIOMES_NO_PARTICLE_SEA=1` the A/B).
Caustics are 1.8 strong, their focal lines up to 12x the sun.
**Phase 3 is built**: a FINE window (4 cm texels, 20 m, round the player's
feet: `set_wake_focus`) beside the coarse one, the same `Wakes` with a hard
band split at 1 m (coarse above, fine below: nothing counted twice), surface
tension in the dispersion, its own light damping; drawn as shading (t11,
`--water-debug 16`) and in the caustics (t34, `l_caus_fine`), where a wake's
focusing is held under 0.3 of a focus (a swimmer's wake had drawn a neon V).
`--no-fine-wakes` is the A/B; 0.1 ms at 4K.
**Phase 4 is built**: the wakes FLOAT things. The coarse window is read back
to the CPU per frame in flight (`Wakes::latch` / `sample`, two frames old,
0.1 ms only while something floats) and bodies, characters and rafts ride
it through `PhysicsWorld::set_wave_fn` -- less each one's OWN dent
(`Wakes::own_dent`: a source has an owner; the coarse window's dent is the
footprint low-passed by the band's sharp cut, 5.7 mm worst of 10 cm). A
body's pressure is its weight, eased over 1.5 s: by its draft, it pumped its
own bob. `--float-test` phase 4; `--no-wake-physics` the A/B.
**Phase 5 is built**: the FAR wake. A `Wakes::Source` marked `hull` (a raft;
an NPC boat later) lays a track (`FarWakes`, a crumb every 4 m for 90 s), and
past the window its Kelvin wake is drawn in closed form along it
(`far_wake.h`, C++ and HLSL: stationary phase, the arms' narrowing, cusp and
gain FITTED to the solver at two speeds, `tools/profile/far_wake_fit.py`;
correlation 0.80 / 0.57, the slick 0.999), written per texel by a compute
pass into a 512 m texture round the camera (+0.016 ms at 4K; per pixel it was
+2.3). For a raft it is millimetres 100 m back -- honest, and there for
bigger hulls. `--no-far-wakes` is the A/B. `far` and `near` are Windows
macros: not variable names.
**Phase 6 is built**: waves feel the DEPTH. The coarse window's spectrum is
rotated at four depths (0.25, 1, 4, 16 m: `depth_levels`, `depth_min_m`),
each transformed back, and every texel blends the two that bracket its own
water (Jeschke & Wojtan; `cs_blend`). Over 1 m a 2.6 m/s hull's waves are
5.19 m apart against theory's 5.16 (deep: 4.33; the one-level mutant 4.30);
between levels the interpolation is ~13% off. +0.12 ms at 4K;
`--no-wake-depth` the A/B. The fine window keeps one deep level.

**ADR-024 (`docs/adr-024-upscaling.md`, 2026-12-19) is MOTION VECTORS and,
to come, an UPSCALER** (AMD's FSR SDK 2.4.0 through the FFX API: FSR 4.1 on
this RDNA3 card, 3.1.6 the fallback). Phase 1 is built: every scene surface
writes its motion into a fourth scene target and TAA reads it (a fifth,
REACTIVE, feeds FSR's masks since phase 4); see "Motion
vectors (ADR-024)" below. Phase 2 is built: the scene renders at a RENDER
SIZE of its own (Graphics, "Render scale"; `--render-scale <k>`) and is
upscaled to the window after TAA. Phase 3 is built: AMD FSR (Graphics,
"Upscaler"; `--fsr`) stands in for TAA and the resample -- **3.1.6 on this
machine**: FSR 4.1 needs Shader Model 6.6 and this device reports 6.5 on
Windows 10's own D3D12 runtime (the Agility SDK would bring 6.6). **Played
2026-12-19, "looks great", and 3.1.6 STAYS**: FSR 4.1 and other upscalers
(DLSS, XeSS) wait for a release or early access.
The SDK is fetched, never committed:

```bash
python -I tools/fsr/fetch_fsr.py
```

**ADR-025 (`docs/adr-025-held-items.md`, 2026-12-20) draws what the
character holds in its hand.** Phases 1-3 are built (1 and 2 played): a GRIP
SOCKET worked out from each pack's own fist (`CharacterAnimator::
compute_grip`, in hand_r's frame), the right fingers held to that fist while
anything is equipped (the crouch clips open the hand), and the item drawn by
the body's own skinned draw through bone record 253
(`CharacterRenderer::kHeldBone`, `set_held`) -- so it is shadowed, lit and
given motion vectors as the body is. Each tool's mesh is BUILT FROM ITS ROW
(items.json `held`: a handle, a head of a closed set of kinds -- axe, pick,
knob, point, blade, hammer, torch -- and bindings, each part a material that
picks a shading class in `character.hlsl`; `engine/character/held_item.cpp`),
a closed set of keys refused on a typo; a block's `hold_anim` names the clip
the right arm carries it on (the torch: `Pistol_Idle_Loop`, upright). The
carried torch's light, flames and sparks are at its drawn head
(`carried_fire`; it had no flames or sparks before), and every fire's flame
is FLAME CARDS (upright procedural flames: teardrop, scrolling noise, a heat
ramp; `engine/particles/shaders/flame_cards.hlsl`,
`Renderer::build_flame_cards`, `--no-flame-cards`) where flame particles read
as a column of drops: one card for the torch or a candle, a cluster of five
for a campfire (`kFlameClusterLumens`), leaning with the draught and
blended premultiplied, so a flame hides part of what is behind it. TAA keeps
less history where the reactive mask says a glow was drawn. **The sky's ambient
marker is in the ALPHA now** (`kSkyClearA`, the colour black): it was
thousands of nits in the colour, and the composite threw away any ADDITIVE
glow -- flames, sparks, the glint -- laid over open sky. `--pose-sheet --pose-held [item]` is the guard (exit code =
failures), with `pose_hand_*` close-ups and every tool in hand as
`build/held_<id>.bmp`; judge them with `--no-foliage --no-trees`.

**ADR-027 (`docs/adr-027-throwing.md`, 2026-12-22) is THROWING what is in the
hand.** Phase 1, the torch, is built, not yet played: hold RIGHT MOUSE to aim (the
strength builds, the wheel sets it, the arc is drawn), LEFT CLICK throws, letting
go cancels. An item's `throw` row in items.json is all it takes
(`engine/player/throwing.h` the arithmetic, `throw_frame` / `throw_release` /
`thrown_frame` in main.cpp); the thing flying is a drop, `Drops::Shape::Held`,
drawn as its held mesh by the character renderer, that never merges or despawns
-- E takes it, back into an empty hand. A burning torch carries
its light and the water puts it out; it does 1 damage. The arc shown is the arc
flown (its own turning shape swept along it: within 9 cm). It lands as a compound
of haft and head, and a drop presses the grass only while physics has it on the
GROUND (`Drop::grounded`). **What is thrown passes through the player, and a knock
never sends a thing off faster than it was walked into** (2026-12-26): a sprint
overtakes a soft throw, and the log-shoving impulse fired it off at 800 m/s. `--throw-test` is the
guard. **Phase 2, the SPEAR, is built**: LEFT CLICK is a quick throw at 75% of its
hardest speed (middle click the thrust), it flies point first with no body
(`Drops::fly_point`), sticks in, does damage by the speed it hits at, and is taken
back by coming within a metre (`auto_pickup`; never the torch). A bow (no arc) is
decided there.

**ADR-030 (`docs/adr-030-moves.md`, 2026-12-24) is MOVES: animations written as
DATA**, built; the throws played, the thrust retuned since. A row of `game/data/moves.json` says where the fist
goes, which way the thing in it points, how the trunk turns and where the feet
step; `CharacterAnimator::apply_move` solves the joints for any body, over the
locomotion. Its clock `u` (-1 the press, 0 the moment, 1 the end) is gameplay's:
items.json owns the seconds. A tool or a throw names one with `move`. The spear
(one-handed now) thrusts underarm and is CARRIED 1 m by it (`lunge_frame`), and
is thrown overarm: 0.2 s back on a quick throw, with the strength when aimed, and
it leaves the hand 0.08 s later (`ThrowArm`, `throw_begin`). `--move-sheet <id>`
with `tools/profile/move_strip.py` is how one is looked at; `--throw-test` A3 and
H the guard.

**ADR-031 (`docs/adr-031-committed-swings.md`, 2026-12-24) is COMMITTED SWINGS**,
built, not yet played: a blow lands where the look was on the PRESS, and until
`free_s` (items.json, a tool's own) after it the body is the swing's -- no walking,
turning, jumping or changing hands (`swing_locked`, `commit_frame`; the aim is
`Swing::aim`). Start a swing with `start_swing`, never `g_swing.begin` alone.
`--commit-test` is the guard. The PLAYER's alone since ADR-035.

**ADR-035 (`docs/adr-035-pressed-attacks.md`, 2026-12-26) is CREATURES PRESSING THEIR
ATTACKS**, built, not yet played: they turn to the player all through the windup but its
last 0.15 s (`commit_s`), aiming where they will be, and come on at them meanwhile
(creatures.json `advance`: satyrs run, cyclopes walk), then stand planted `follow_s`
(0.6) -- the opening. The goat rears from a standstill and stomps 2.2 m forward
(`leap_m`, `track_deg` 180: behind it is safe). `Combat::drive` moves the body, over its
path and its script. `--combat-test` C4 is the guard.

**ADR-032 (`docs/adr-032-dodge.md`, 2026-12-24) is the DODGE**, built, not yet
played: the crouch key at a jog or a sprint rolls the way the player is going
(`dodge_frame`, items.json `player.dodge`, UAL's `Roll`); still, slow or sneaking it
crouches. 12 stamina; no creature's blow lands from 0.05 to 0.38 s of its 0.65
(`dodge_safe`; how far, how long and how safe is the LOAD's since ADR-033 phase 3). What asks whether the body is the player's asks `body_locked`, a
swing's or a dodge's. `--dodge-test` is the guard.

**ADR-037 (`docs/adr-037-block-shield-bow.md`, 2026-12-27) is the GUARD and the PARRY**,
the SHIELD and the BOW (built, not yet played). Hold the right
button with a weapon that is not thrown: less damage and poise from the front 120 degrees,
for stamina; raised within 0.2 s of the blow, a parry, 30 off the attacker's poise.
`engine/player/guard.h` is the timing, `meet_guard` (main.cpp) what a creature's blow finds,
for ANY player; items.json `player.guard` and a tool's `guard` the numbers. Whatever takes
the body over must drop it (`g_guard.lower()`, or `guard_ready` saying no). `--block-test`
is the guard. **A shield is WORN**, a fifth slot (`kWearShield`), so weight, saves, graves
and mending are the garments'; ask `shield_on_arm(p)` whether it is on the arm (not the
back, not broken) and `guard_with(p, g)` what somebody would hold up. It is not cloth:
`place_shield` draws it, never `outfit_of`.

**The BOW** is `ToolUse::Bow`, never swung: `g_archer` (`engine/player/bow.h`; `g_bow` is
the SHIP'S spray), `archer_frame`, an item's `bow` block. Its arrow is a RESOURCE with `held`
and `throw` blocks, so nothing may assume a `Shape::Held` drop is a tool or goes back into
the hand. An arrow is never taken back: it stands where it hit for `stays_s`, or in the
creature it hit, on a joint (`g_body_arrows`). The streak behind it is `Trails`
(`engine/render/trails.h`, fed by `trails_frame`). `held_item_now` is the arrow while drawing; the bow is in the left hand
(`place_bow`). `--bow-test` is the guard.

**ADR-038 (`docs/adr-038-tossing-and-chests.md`, 2026-12-31) is TOSSING AND CHESTS**, built and
played. Dragged off the panel, a stack is thrown down (`toss_from`, `Ask::Toss`, `Drops::toss`).
- **`Drop::tossed`: reach and the touch catch leave it, for everybody**; E takes it.
- **What lies within a workbench's range never despawns** (`drops.keep_by`, `Drops::set_keep`), nor
  does gear or what does not stack anywhere (`ItemDef::lasts`).
- **An item with no model is a leather POUCH, clothes too, for good**, its cord in the item's colour; a tool, shield or bow lies as its held mesh.
- **A piece with a `store` is a chest** (10 slots, 10 wood). What goes where is `engine/server/store.*`;
  `Structures::set_store` is the one way one is written. Broken or taken down, it spills.
- **Making, building and mending count the chests within `storage.craft_m`** (10 m): ask
  `Survival::at_hand`, never the bag alone, for what something can be made of. The bag is spent
  first; the rest is the host's to take, with the piece (`Place`'s `stacks`) or before it (`Draw`).
- What comes OUT OF A CHEST or back off the ground is no find (`give`'s `again`).
- **ONE PERSON HAS A CHEST OPEN AT A TIME** (2027-01-01, `Placed::used_by`, the host's: `Host::chest`,
  `tend`): freed by shutting it, by leaving, by distance and by 8 s of silence. Any new way to reach
  into one checks it, and any new way a player can go is covered by `Host::forget` or `tend`. The lid,
  its sounds and the pouches in it follow from that and the store (`lids_frame`): nothing is sent for them.
- `--chest-test`, `server --self-test chests` are the guards.

**ADR-033 (`docs/adr-033-armour-weight-poise.md`, 2026-12-25) is POISE AND
STAGGER, built and played 2026-12-25 (a solid opening; may be retuned soon)**; its neck slot and BRONZE armour (no copper armour: decided 2026-12-26) are only proposed, and wait (feet built and played 2026-12-26; no hands slot).
- **WEIGHT PICKS A LOAD** (phase 3, 2026-12-26, played): what is WORN, never the bag
  or the hand, is light (to 6 kg), medium (to 14) or heavy (items.json `player.loads`):
  the speed of a jog and a sprint, stamina regen and the dodge. Ask `Survival::load`,
  `jog_speed()`, `sprint_speed()`, never `kJogSpeed`, for what the player does; a dodge
  keeps the numbers it began with (`g_dodge.how`). `stamina_cost` is gone and refused.
  `--give lead_vest` is heavy, until bronze armour is. `--dodge-test` does each load.
- **A TOOL IN THE HAND slows a run too** (`Survival::hand_speed`, a tool's `hands`: one
  unless its row says `light` or `two`; `player.hands_speed`): 10%, 20% with two (the
  picks), nothing for club, knife and torch. Never the load or the dodge. The use skills
  ease it from level 25 (`carry_mult`); mining trains `two_handed` too.
- **A tool's `damage` is to WOOD, ore and pieces; `creature_damage` (`ToolStats::flesh`),
  where given, is to creatures** -- the stone axe 53 and 22. Ask `flesh()` for a fight.
- **A blow wears POISE** (`engine/poise.h`, one rule for the player and every creature):
  while any is left the blow only hurts; gone, a stagger. Whole again 5 s after the last
  blow (creatures 6). The player: `wear_player`, `g_poise`, body 10 + what is worn, 0.5 s,
  a swing not yet landed is lost, the last 0.2 s can be dodged out of, no other for 1 s.
  A creature: `Combat::wear` through `wear_creature`; it loses even a committed blow and
  `Locomotion::held` keeps its feet. A blow's `stamina` goes only with a stagger.
- `body_locked` and `feet_held` are what to ask whether the body is the player's.
- `--poise-test` is the guard; `--poise-stills <kind|player> [behind]` the pictures.

**ADR-034 (`docs/adr-034-wear-repair-damage-types.md`, 2026-12-26) is WEAR AND REPAIR**,
SLASH, PIERCE AND BLUNT, and FIRE, BLEEDING AND BURNING, all built and played; frost, lightning, chill and poison are its outline.
- **`engine/conditions.h` is what a body has after a blow**, one rule both ways: a blow `builds`
  a meter (tools, attacks), full at what the body `gives_in` at; numbers in items.json
  `conditions`. A creature's are `Simulation::step_conditions`, a player's
  `conditions_frame`. **A creature's death goes through `Simulation::die(id, killer)`**, whatever brought it. The torch swings, and wears. `--combat-test` F.
- **Who minds being alight is the row's `on_fire`** (creatures.json: fight, panic, water; the
  bosses fight): `creatures/on_fire.lua` runs it in place of its own script meanwhile. The
  flames are flame cards rooted on the posed body (`body_flames`), never particles.
- **`engine/damage.h` is the one rule, both ways**: a blow is SHARES of the types adding up to
  1 (`types`, a tool's or an attack's; blunt if not given), a body has what it `takes` of each
  (creatures.json; a garment's in items.json, by how much of the body it covers, before
  armour). Anything that hurts passes its `types` to `Survival::hit`, or multiplies by
  `damage_through`; `strike_creature` does it for every blow of the player's.
- An item's own `contacts` stand over its use's: a spear loses 30 of 120 on a tree, 40 on a rock.
- An item's `durability` is points; how worn it is, `Slot::wear`, a SHARE (0 as made, 1
  broken) that goes with it: bag, body, a throw (`Drop::wear`), a grave
  (`player::Carried`), a save. Anything that moves an item hands its wear on.
- **A swing costs by the DEAREST thing it met** (`met` in `land_swing_now`; items.json
  `wear.contacts` by tool use): a tree is 1 to an axe, flesh 10 times the creature's
  `hide`. A creature's blow takes its damage in points off ONE garment (`Survival::hit`).
- **Broken is never destroyed**: out of the hand or off the body into the bag, and refused
  until mended. A garment is whole until then; a tool under half does less (`hand_tool`).
- **Repair is the workbench's second tab** (craft.lua, `Survival::repairs`): two of the
  ingredient its recipe takes most of, one from half, never more than a new one costs; an
  item's own `repair` overrides. A new thing with a `durability` needs a recipe or that.
- `--craft-test` C, `--combat-test` 1b to 3, `--throw-test` G7b. `--worn-out <0..1>` wears
  what `--give` gave, `--at-station workbench` opens the tab in a still.

**ADR-036 (`docs/adr-036-multiplayer.md`, 2026-12-27) is MULTIPLAYER**, proposed:
4 players with one hosting, later a dedicated server for 8, and single player on the same
server through memory. Phase 0 is measured (`build\ground_bench.exe`, `--only check` the
guard, `--only run --case 0..3` the timings, one at a time): a server can build its own
ground (`engine/server/ground_tile`) for 8 players apart. Walk a column of the field with
`worldgen::density_column` / `density_at`, never `terrain_density` a sample at a time: the
game's navmesh does since 2026-12-27 (247 ms a tile at the spawn from 792, the same tiles;
`BIOMES_NAV_BY_SAMPLE=1` the A/B). **Phase 1 is begun**: what is a person's is
`engine::player::Player` (`engine/player/player.h`), and `g_feet`, `g_surv`, `g_swing` and
the rest are names for the LOCAL one's (`g_me`), kept so its code and the tests read as
they did. Anything that must be right for somebody else takes a `Player` and uses none of
them; the camera, keys, HUD and sound are the machine's and stay out of it. The clock is the
WORLD'S (`g_clock`, `progress/world_clock.h`), not Survival's. **Creatures take everyone
in `g_players`** (`Creatures`, `Minds`, `Combat`, `Locomotion`, `NavWorld`: each `update`
has a list, and an overload for one that the tests use). A creature minds ONE player
(minds.h: `kSwitchShare`, `kKeepS`, `kStruckS`), its scripts are told of no other, and
`Combat::Blow::player` says whose blow it is. **So does the rest of the world**: trees,
loot (`share_out`), stations, talking, dying and every script verb go by the player's id
(`player_of`, `bag_of`); a message goes through `tell(p, ...)`, never `hud_say`, unless it
is the local one's by nature; an event passes `p.id`, never 1. `--players-test` is the guard. **Phase 3's first step is built: THE
WORLD IS OUT OF THE RENDERER** (2026-12-27). `GameWorld` (`engine/world/game_world.h`;
`g_world` in main.cpp) owns the generated ground (`SeedGround`; `WorldGpu` is only its
upload), digs, trees, rocks, forage, drops and the weather; the renderer reads it and is
told of a dig (`on_edit`). `DropRenderer` and `ForageRenderer` draw the last two. **The
`game_world` library may not include the renderer, D3D12 or windows.h**: `build\server.exe`
links it (`tools/server`: `<world folder> [--seconds n]`, or `--self-test`; it never writes a
save it opened) and CI builds and runs that on Linux, which is what catches it. New state a
rule reads goes there. Bushes and the caves' mushrooms are still the renderer's (gaps.md).
**The second: THE CREATURES ARE STEPPED AT A FIXED 60 Hz** (2026-12-27) by `Simulation`
(`engine/server/simulation.h`; `g_sim` in main.cpp, `g_creatures`, `g_combat`, `g_loco`,
`g_minds` and `g_nav` are names for what is in it), in the `game_server` library, under the
same rule as `game_world`. `creatures_frame` takes the steps a frame owes (`FixedStep`), so
nothing in `combat_frame` may assume it runs once a frame, and what DRAWS a creature asks
`g_sim.drawn` for its place, never `Mob::pos`. `server` runs it on ground of its own
(`GroundWorld`). A trunk's or a rock's solid shape is `engine/world/prop_shapes.h`'s to say.
**The third: WHAT FALLS, ROLLS AND FLOATS IS STEPPED THERE TOO** (2026-12-27,
played). `TreeFelling` is the simulation's (`g_felling` is a name for it) and knows no
renderer: sizes from `PropShapes`, chips, dust and sound out through `Effects`.
- **`PhysicsWorld::step_player` is a frame's, `update_bodies` a step's**, in one physics
  world: the player meets a body where its last step left it, and what they do to it is an
  impulse worth their frame's time. `bodies_frame` (main.cpp) takes the steps a frame owes,
  each of them `Simulation::step_bodies` (bodies, felling, drops), then `drops_catch` and
  `thrown_step`. Code there takes the step's `dt`, never the frame's.
- **What DRAWS a body asks for it between its last two steps**: `body_drawn`,
  `ragdoll_drawn`, `Drops::drawn`, `TreeFelling::draw_list`. A pose read raw is up to a
  sixtieth of a second ahead.
- **Trees, rocks, plants and trunks to walk into go round EVERYBODY** (`GameWorld::keep_round`,
  `StreamAt`, `TreeFelling::stream`): 192 m round each. `felling_frame` is the game's frame
  of it. A tile still wanted by one of them is never dropped for another.
- A fall is repeatable to the digit only until its first touch: Jolt's contacts do not come
  out the same twice. `--players-test` C2 fells one tree at 37, 60 and 144 fps and compares
  the fall (0.3 cm); `BIOMES_BODIES_BY_FRAME=1` is the old stepping, and fails it (6.3).
**The fourth: WHAT A HIT DOES IS WORKED OUT THERE** (2026-12-27, not yet played;
`engine/server/hits.cpp`): a creature's health, poise, bleeding, burning, death and loot, a
piece taking a blow and its refund, a log's wood, and the fires (fuel, cooking, rain:
`step_fires`, taken by `fires_frame`). main.cpp's `strike_creature`, `build_take_blow` and the
rest are its half: who was struck, and what it looks like (`sim_effects`).
- **Anything new that hurts a creature calls `Simulation::strike` or `die`**, never `kill`; what
  it shows goes through `Simulation::Effects`, which a server leaves empty.
- **A PLAYER'S bleeding and burning are their own machine's**, as the blow was theirs to judge.
- **LOOT IS OWED BY THE SIMULATION, never by a corpse**: a body that bursts says when
  (`pay`, by `Mob::serial`); no body and it is thrown at once.
- **A piece refunds by the recipe that builds its type** (`recipe_of`), so one out of a save
  gives its cost back as one just built does. It gave nothing before.
- `--players-test` C3 and `server --self-test hits` are the guards (a part's name runs it alone).

**The fifth: WHAT A PLAYER DOES TO THE WORLD IS A REQUEST THE HOST ANSWERS** (2026-12-28,
played at 200 ms): striking anything, digging, placing and taking down, picking up, plants, graves, fires and
spits. `engine/server/messages.*` are the messages, `host.*` checks and does them, `link.*` carries
them; main.cpp's end is `asking(what, id)` and `ask(request, then)`.
- **New code that changes the world for a player adds an `Ask`**: its fields and their RANGES in
  messages.cpp's one list (which writes, reads and checks), a check of reach and the doing of it in
  host.cpp. Never call `forage().pick`, `structures.place`, `chop_wood`, `dig` or `Drops::take` for a
  player from main.cpp.
- **What the host puts in an `Answer` must be in that list too**, or somebody alone is told what nobody
  else is: the self-test puts every answer through its bytes and compares all of it.
- **What comes of it goes in `then`, which may run later**: capture by value, look things up by id
  again. Sparks, sounds, stamina and wear are done at the asking, not in it.
- **What it costs is HELD** (`Survival::hold`, `hold_for_build`, then `settle`): in the bag but not in
  `count_of`. What it brings goes through `pocket`, which sets down what does not fit.
- Alone it is answered before `ask` returns. `--net-rough <ping ms> <loss %>` (and Network in the
  tuning panel) puts it through bytes, delay and loss; anything that replaces the world, saves it or
  reloads the tables calls `g_link.settle()` or `clear()` first.
- `--request-test` (the window's functions over three lines) and `server --self-test messages` are the
  guards.

**The sixth: THE WORLD'S CHANGES ARE TOLD TO WHOEVER HAS JOINED** (2026-12-28, not yet played):
`engine/server/feed.*` sends, `mirror.*` keeps a player's own copy, `things.*` reads, puts and marks each
kind of thing (`What`). Each player is OWED things, sent whole as they are when their turn comes; joining is
being owed everything. Digs alone go as acts, in order. With nobody joined it does nothing.
- **A store's writes go through its one gate, which notes them** (`Touched`): `GameWorld::dig`,
  `Structures::write`, `TreeFelling::hurt_tree`, `Mining::strike`, `Forage::pick` and `strike`. Never write a
  `Placed` past `write`. Logs and drops are looked at instead and need nothing.
- **New state that another player should see** is a field in messages.h's state, in messages.cpp's list, in
  `read` and `put` (things.cpp), AND in `differences`, which compares two worlds by the stores and knows
  nothing of messages: it is what shows a field nobody sends.
- What runs by the clock (fuel, cooking) is not sent as it runs; both sides work it out.
- `server --self-test changes` and `bandwidth` are the guards, `server <world folder> --join` measures
  joining a save, and **`--mirror` beside any mode of the game** keeps a second world, fed as the bodies are stepped,
  and compares at the end (`build/mirror.txt`): run a new feature's test with it. A mode that steps no
  bodies (`--build-test`) is only compared at its end.

**The seventh: WHAT MOVES GOES OUT TOO** (2026-12-28, not yet played): creatures, logs, things in flight and
other people's bodies, as PLACES (`engine/server/places.*`), the line's second kind of message (`Link::cast`):
sent once, never again, an older one thrown away. Only a copy is drawn from them (the eighth, below).
- **A creature is split between the two lines**: that it is there, its kind, stars, health, conditions, its death
  and where it STANDS are events (`What::Creature`, by `Mob::serial`); where it is on its way, its facing, speed,
  stagger and blow are places. New state of a creature's that others should see goes with whichever fits: must it
  arrive, or does the next one make it good.
- **What is drawn is 0.15 s ago** (`kPast`), between two places that have come, never guessed past the last. Ask
  `Mirror::tracks.drawn`, never the mirror's `Mob::pos`, which is only where it was last SAID to be. A creature gone
  is still drawn to its end: `Mirror::creature(serial)` says what it was.
- **`Mob::moving`** is set at the end of `Simulation::step`: stirring, turning or striking, until it has stood
  0.25 s. A thing put somewhere needs nothing said: `Feed::walk` sees that nobody could have walked it. A PERSON the
  host moves does: `Feed::bodies.let_jump(id)`, or their next place is refused as absurd.
- Everything told of what moves is stamped with the moment of its STEP (`Feed::stamp`), not of the frame.
- `server --self-test moving` is the guard, `bandwidth` what a fight costs (4 KB/s a player), and `--mirror`
  compares creatures too and says how far what moved was from where it was (`engine/server/watch.h`).

**The eighth: THE GAME CAN DRAW A PLAYER'S COPY** (2026-12-28, played): `--draw-mirror`, or Network in
the tuning panel, draws a `Mirror` in place of the host's world, through memory or `--net-rough`.
- **Whatever DRAWS asks `drawn_mobs()`, `drawn_mob(id)`, `drawn_drops()`, `drawn_builds()`, `drawn_felling()`,
  `drawn_world()`, `drawn_time(t)`** (main.cpp), never `g_creatures.live()` or `g_world` itself; a creature's
  body asks `body_now(m)`. What does something to the world is the host's as before.
- **What moves is drawn through `engine/server/picture.*`**: each thing whole as it was at the one moment that
  is drawn (`Mirror::as_of` its state, `Tracks` its place). A new state of a creature, log or drop that is seen
  is read there from `as_of`, or it shows before the thing has got there. What nobody sends (a flinch, a
  blow beginning, a crown's clumps) is made up there, once each.
- **A body is each machine's own; when it bursts is the host's word** (`Simulation::bursts`, `Tell::Burst`), as
  the loot comes out of it then.
- **Their own dig is a guess laid on the copy** (`Mirror::guess_dig`), lifted off and laid again round every word
  of the host's about the ground. Whoever moves a player says `g_feed.let_jump(id)`.
- Left: sounds are the host's and come early.
- `--copy-test world` (the window's functions; stills `build/copy_host.bmp`, `copy_copy.bmp`) and
  `server --self-test picture` are the guards.

**The ninth: ANOTHER PLAYER'S BODY IS DRAWN** (2026-12-28, played), in both worlds. There is still no
second machine: **`--friends <n>`** (or Network in the tuning panel) puts up to three scripted people beside you.
- **What a body looks like is `PersonState`** (`What::Person`, reliable; up as `Ask::Look`): name, what each part
  shows, the tool in hand, torch lit, shield on the arm, bleeding, burning. **What it is doing is an `Act`** in its
  `Place`: swing, dodge, guard, aim, throw, thrown, draw, loosed, flinch, with a clock. Anything new a body can
  be SEEN at is one of the two: `person_state` or `what_at` (main.cpp) to say it, `move_of` or `fellow_input` to
  pose it, and `differences` for a look.
- **`move_of` is the local player's rule too**: a move added for the player there is seen on everybody.
- **An act is known by when it began**, so losing a message never begins one twice. `Person::began` is true for
  one picture: a clip is triggered there and nowhere else.
- **Drawing asks `drawn_people()`**, never `g_players`. Each is a `Fellow` (animator, light, fire), dressed through
  `outfit_of` and `CharacterRenderer::Dress`; put somewhere, they are another body to the renderer.
- `Player::elsewhere` is one another machine moves: the host takes their place as told and runs none of their
  survival.
- `--copy-test people` (`engine/server/people_test.inl`; `BIOMES_PEOPLE_LINE=0..3` one of its four alone; stills
  `build/people_*.bmp`) and `server --self-test people` are the guards.

**WHAT OTHERS DO IS SEEN AND HEARD** (2026-12-30, not yet played; `engine/server/onlook.*`): nothing is sent for it.
- **What an act throws up and sounds like is a method of `Shows`**, called by who does it (`g_shows`) and by who sees it
  (`g_onlook.shows`). A new one goes there, never as an `emit_particles` or `sound` where the thing is done.
- **`Onlook` works out when**, from a drawn person's `Act` and its clock, by the swinger's own wedge through the world
  here. A guest takes the outcome from what the world is told (`Mirror::before`); a host from the requests (`Host::did`).
- A new act that others should see: its method in `Shows`, when it is raised in `Onlook::person`, a scene in
  `tools/server/onlook_test.inl`, which counts the doer's against a bystander's and the host's.
- `server --self-test onlook` is the guard; `--join-test` and `--server-test` compare two real games.

Until it is built, new gameplay code keeps to
three of its rules: the player being hit judges the blow, a new attack has at least
0.4 s of windup, and state that is a player's goes beside that player's other state,
never in the renderer.

**A LOOK PASS ON WATER, SKY AND BOUNCE LIGHT (2026-12-22, not yet played).**
Presentation only; the golden gate is unmoved. At 4K: +0.25-0.5 ms in most
views, +0.75 with the sea filling the frame.
- **Ripples**: `od_phillips` left out each texel's area of the spectrum, so
  the 7.7 m tile carried 1/16 of its share (0.0010 against 0.0157; now 0.0087
  and 0.0088). Caustics take that tile at 0.42 of its slope for it.
- **Whitecaps leave foam** (`engine/render/whitecaps.{h,cpp}`,
  `whitecaps.hlsl`, `whitecap.hlsli`): a 1024^2 x 0.5 m toroidal window (t13),
  a quarter a frame; new texels are integrated backward from the waves, so a
  still has trails. A slow noise decides which crests break.
- **The sky panorama** (`clouds.hlsl` `cs_env`, 128^2 paraboloid, a sixteenth a
  frame, t14 of the sea): what a reflected ray off screen sees. It was the bare
  sky table, with no clouds in it. Read blurred ~5 degrees.
- Light through crests; SSR 24 steps in clip space; natural ground under
  the sea is seabed whatever its cells (`surface_nets.hlsl` `under`).
- **Clouds**: six scattering octaves losing a quarter each (four losing half
  returned 0.08 of the sun where a cloud returns ~0.2: grey at noon); sky light
  occluded from above, bases lit by thickness (`g_heavy`). Below full quality
  the march looks at a different quarter of its pixel each frame and
  `cs_temporal` resolves at TWICE its size. **Cirrus** (`clouds.cirrus`,
  `--cirrus <k>`): push noise across its fibres by less than their width or it
  marbles.
- **Stars, a Milky Way, a moon with seas** (`post.hlsl` `stars`, `--stars
  <k>`), in `cs_composite_night` alone: in the one shader they cost every
  daylit pixel 0.1 ms in registers.
- **Bounce light** (`lighting.hlsli`): `sky_facing` lights a surface by the side
  of the sky it faces (`--sky-facing <k>`), `leaf_glow` is the green light
  through crowns (`--leaf-bounce <k>`), and clouds now shade the bounce
  (`cs_hf_light`, and the ground's in `fill_light`). `l_sun_lux.w`,
  `l_sky_mean.w` and `l_ground.w` carry them.

**A BEACH AND ITS FOAM (2026-12-22, not yet played).** Presentation only; the
golden gate is unmoved. See "The shoreline" for both.
- **The line across the land by the water was the wet-shore shading**: gloss
  (0.35, a film at 0.06) up to one HEIGHT over the sea, so at a grazing eye a
  strip of mirrored sky ended on a contour of the meadow. Found by taking the
  fog, the grass and the band out one at a time. The biome blend was suspected
  first and surveyed: no jumps worth the name.
- **Every natural coast has a beach** (`engine/field/shore.h`, C++ and HLSL;
  archetypes.json `seabed.beach` [lowest, highest top, metres over the sea]):
  the seabed's sand runs up out of the water to a top that wanders, and the
  sward thins into it by the same function (the bake, and `grass_at` on the CPU).
- **The foam is a net that comes apart** (`foam_pattern`, `foam_net` in
  water.hlsl), driven by a density: the swash's front, surf lines, what a wave
  left on the sand, a ring round what stands in the water. `--shore-foam <k>`
  and the Water group's "Shore foam" (0 the A/B).
- **The sea reads the sun's cascades** (`sun_shade`): trees shade the water, its
  glint and its foam.

## Layout

| Path | What |
| --- | --- |
| `worldgen/shaders/` | The field function. Ordinary C++ that also compiles as HLSL. |
| `worldgen/world.{h,cpp}` | Cell scatter, per-feature seeding, world build, carved terrain. |
| `worldgen/assign/` | Quota assignment (layer 3). Portable C++, no host deps. |
| `worldgen/data/` | `archetypes.json` — the biome table. All tuning lives here. Since v23 each row carries a `tier` (ADR-015), one row carries `centre_radius` instead of an `area_fraction` (placed by geometry, not by quota), and a top-level `wall` block holds the ring: `outside_tier`, `pocket`, `width_m`, `taper`, `rise_m`, `abs_m`, `inside_pull`, and since v29 a `face` block (`relief_m`, `period_m`, `stretch`, `keep`, `octaves`, `strata_m`, `strata_period_m`, `strata_tilt`) read by the 3D DENSITY alone a `material` block -- the ring's OWN rock and scree, which only the ENGINE reads, as it reads `seabed` -- and since v30 a `talus` block (`rise_m`, `run_m`, `curve`, `vary`), the apron at its foot, which IS in the heightfield and so in the hash. Since v24 the top-level `rocks` block is an open LIST of `kinds` (ADR-015 decision 5: boulders, outcrops and nine ore kinds), each biome naming the ones it grows. Since v26 a top-level `sites` block holds layer 11's nine kinds (ADR-015 decision 6), the rocks list holds five more kinds bound to a site by a `site` field, and a `_note` row inside a `kinds` list is a comment (an entry with no `name` and no `_note` is refused, never skipped). |
| `worldgen/golden/` | Pinned seed hashes. Changes must be deliberate. |
| `engine/trees/` | Tree meshes (procedural, made here), the CPU tile streamer over layer 8, GPU culling and impostors, and felling: the fall, the crown coming off, the trunk broken into firewood, and a falling tree knocking the next one down (`felling.h`, in the `game_server` library, no GPU). |
| `engine/foliage/` | Grass, generated on the GPU each frame (`foliage.hlsl`); the UNDERGROWTH -- bushes, ferns, wild flowers -- placed on the CPU (`undergrowth.{h,cpp}`, `undergrowth_mesh.cpp`); and `trample.{h,cpp}`, the map of where something has stood in it. |
| `engine/ui/` | The UI layer: RmlUi's D3D12 renderer, input routing, and the `engine` Lua module (tunables). |
| `game/` | What the UI and scripts ARE: `scripts/*.lua` (entry `main.lua`) and `ui/*.rml`, `*.rcss`. |
| `engine/character/` | The player's character: the packed model, the procedural animator, the skinned draw -- and four-legged animals built from a creature row's numbers (`quadruped.h`, ADR-017), and any of these bodies going limp (`ragdoll.h`, ADR-018). |
| `engine/hair/` | ADR-029, strand hair: `groom.h` (hair.json, and growing a groom's strands on a model; no GPU), `hair_system.h` (simulation, raster, light, shadows, the resolve), `hair_bsdf.h` (Marschner's lobes, C++ and HLSL), `hair_test.inl` (`--hair-test`, included by main.cpp). |
| `tools/models/` | `pack_character.py`: the rigged glTF characters and the animation library in `assets/models/` (not in git) to `assets/models/packed/` (`*.chr`, `ual.anim`). |
| `engine/rocks/` | Layer 9's rocks: procedural meshes, the CPU tile streamer, instanced drawing on the terrain's root signature, static colliders, `rock_look.h` -- the half of a rock KIND worldgen never reads (its tint, and the harvest block) -- and `mining.h`, an ore node breaking under a pick (ADR-015 phase 7). |
| `engine/props/` | Things to pick up: the caves' glowing mushrooms (`glow_mushrooms.h`), layer 10's forage plants (`forage.h`) -- streaming in 64 m zones, picks and regrowth, drawing, picking with E -- and items lying on the GROUND (`drops.h`), which is where a billeted log's wood goes and, later, a destroyed building piece's refund. |
| `engine/player/` | The player's survival: items (`items.h`), the 8 x 4 inventory, health / stamina / food / the game clock (`survival.h`), item icons painted from data (`icons.h`), the player as heard and seen (`stealth.h`), what can be made (`recipes.h`), what the player is good at (`skills.h`), the log of what has happened (`journal.h`) and what one swing reaches (`swing_volume.h`). No GPU. |
| `engine/world/` | ADR-036 phase 3: the world with nothing about drawing it, linked by the game and by `server.exe`. `seed_ground.h` (one seed's generated ground on the CPU), `game_world.h` (digs, trees, rocks, forage, drops, weather, and what stands on dug ground), `weather.h`. No GPU, no Windows. |
| `engine/server/` | ADR-036 phase 3: `simulation.h` (creatures, senses, blows, navmesh, felled trees and loose bodies, at `fixed_step.h`'s 60 Hz; the game's and the server's), `ground_world.h` (a server's collision: `ground_tile.h`'s tiles built from the field on workers, and rocks; trunks are felling's), `messages.h`, `host.h` and `link.h` (what players ask for, who answers, and the queue between), `feed.h`, `mirror.h` and `things.h` (what they are told of the world, and their copy of it), `places.h` (what moves) and `picture.h` (what is drawn of it). No GPU, no Windows. |
| `engine/nav/` | The navmesh (ADR-007): `nav_tile.h` builds one Recast/Detour tile from the field's solid spans, the water and the obstacles; `nav_world.h` streams tiles round the player on workers and answers queries. Recast/Detour is the `third_party/recastnavigation` submodule (v1.6.0, zlib). |
| `engine/particles/` | Particles, ambient fields and smoke (ADR-008; phases 1, 2 and most of 3): `environment.h`, the substrate -- the wind at a point, whether it is under cover, whether a point is solid, the way out -- compiled as C++ AND HLSL, sampling per language (three of the four read the near field's textures), the MEANING shared; `--env-probe` checks the two agree. `particle_table.h` reads `game/data/particles.json`, where **a kind is a ROW, not a C++ type** -- a closed vocabulary of modules (emit shapes, forces, collision responses, draw modes) that a row composes, with `on_hit` naming another kind so they chain. `particles.h` is the ballistic layer: the pool is **per-kind RING slices**, so "a kind over its cap drops the oldest" falls out with no free list, no compaction and no atomics; the CPU owns the cursors and rolls each burst, the GPU spawns and integrates (`particles.hlsl`), colliding against the near field's occupancy. `--particle-test` covers the table's rules and the simulation on a synthetic world. The draw (`particles_draw.hlsl`) is on the TERRAIN's root signature after the rocks and mushrooms, as they are -- no vertex buffer, `DrawInstanced(6, pool)` with the quad from `SV_VertexID`. **Three draw modes, two passes**: `cutout` (alpha-tested, depth-writing, lit like any other surface) and `cloud` share one pass and branch in the pixel shader; `additive` has its own, blended and depth-testing only, recorded LAST of the scene (below). Both passes walk the whole pool and drop what is not theirs -- the mode is the top two bits of the particle's packed colour, since the draw has one root SRV and the pool takes it; `Renderer::emit_particles(id, pos, dir)` throws a burst, and `land_swing` throws wood chips where the axe bites -- **played and confirmed** (2026-11-28): chopping throws chips that fall, bounce and fade as the table asks. Cracks 0 with an empty pool. `--shot ... --particle-burst` is the guard: it throws a burst 2.5 m ahead, lets the still's own sixteen warm-up frames fly it (`--post-dt` held at 1/20, since nothing moves during a capture -- `--trample`'s problem with the other answer), reads the pool back, then shoots the scene again and counts the pixels that move. It takes FOUR captures in two adjacent pairs: the shot against the layer off (the chips), and -- AT 23:00 -- the scene against itself with the additive pass off (the sparks). The night pair is forced by what a spark is: it reads as an ember only while its luminance is within a stop or two of where the exposure clips, which beside a campfire is tens of nits, and tens of nits against a daylit scene of thousands is nothing AT ANY EXPOSURE -- the ratio is what matters and exposure cannot change it. **Both of those things matter.** Comparing both against the first shot put the additive measurement against a drift floor bigger than its own signal (the two captures of a windy wood differ by 226 pixels over 96 levels on their own, two apart, against 6 adjacent), and the check passed with the additive draw deleted. And the SIMULATION IS FROZEN for the two comparison captures (`--post-dt` 0): each capture flies the burst another 0.8 s, so without it the second shot holds the same chips somewhere else and the count was the chips' own movement -- 204 pixels, exactly the chips' number, with no spark among them. Current: sparks 2330 against a floor of 37, chips 734 against 6. `<shot>.particles.txt`, exit code = failures. **It throws its own subject for each draw mode**, because a guard can only see what is in shot: chips at 2.5 m, sparks at 1.1 m and a METRE BELOW the view line (at the chips' distance a one-centimetre spark is a two-pixel dot and seventy of them are under the drift; and a spark RISES at about 1 m/s, so thrown 0.25 m low it had left the top of the frame by the night pair and the check read 70 pixels against its 250 with the pass working -- 7,504 a metre down, 2026-12-10, with the weather PINNED as --build-test pins it, since automatic weather had put the default still in a downpour), and chip bursts from 0.9 m over REAL GROUND found by marching the view ray from low in the frame upward -- which is how `on_hit` is observed at all. Each subject is a tuning problem in BOTH directions: with the additive pair shot in DAYLIGHT, the dust burst that used to stand in for the cloud mode resolved differently enough under TAA between captures to take the sparks' floor from 67 pixels to 758, which was more than the sparks were worth -- moving that pair to night removed the problem rather than tuning round it. And `on_hit` is counted only within 4 m OF THE LANDING SITE, because another burst of the same kind was in shot and a bare count said "yes" with the collision never recorded. **Phase 3 in part**: seven ballistic kinds (`wood_chip`, `leaf`, `blood`, `spark`, `grit`, `dirt`, `grass_blade`) and pollen, with leaves shaken from a struck tree, blood at the blow (`swing_at_creature`'s own hit point) and on the player when a tree lands on them, and sparks off every campfire within 45 m on a 0.11 s clock. **The additive pass was DRAWN IN THE WRONG PLACE, and nothing was wrong with the PSO, the blend or the shaders** (fixed 2026-11-28). It is blended and writes no depth -- a glow must not occlude what is behind it -- so it leaves the depth buffer holding what was there before it, which near the camera is the distant ground. Recorded among the opaque geometry with the cutout pass, every pass that followed -- forage, the character, the trees and their prepass, the ground cover -- passed its own depth test against that untouched depth and painted straight over the sparks; in the spawn wood that is most of the frame. `record_draw_additive` is now recorded after the ground cover, last of the scene, and sparks read as sparks in daylight. Blended last is the ordinary rule; additive is commutative, so they still sort among themselves not at all. **Six measurements had each concluded something false about the pipeline**, and the reason is worth keeping: a pixel count over the WHOLE layer cannot tell the two passes apart, so "the spark kind set to cutout draws" and "the additive PSO draws nothing at 100x brightness" were both read off a number the cutout chips dominated. What settled it was `--gpu-profile`'s pipeline statistics -- the additive draw rasterising 100 primitives and running 1,171 pixel-shader invocations a frame while nothing reached the screen, which rules out every state and every shader in one reading -- and then a marked debug colour (`scene_flat`) with `--no-trees --no-foliage --no-forage`, where the sparks appeared. **Reach for the pipeline statistics before bisecting a PSO.** **What a spark is WORTH went round twice, and the second trip is the lesson.** 40 nits is five stops under middle grey in daylight, so a spark was correctly invisible even once it was drawn; raised to 3000 it was visible by day and came out WHITE at night, which a player reported. That is not the tonemap: beside a campfire the meter settles near 2.7 nits of middle grey, so anything over ~250 clips every channel and AgX takes it to white, while an orange ember wants its RED clipped and its green near the clip -- 40 to 110 nits. **One constant cannot serve both ends of the day, and night is what sparks are for**, so it is now 8 to 200 nits PER PARTICLE (skewed low, from the seed) and cooling as it ages, dimmer and redder: a shower holds dim embers, bright orange ones and a few white-hot, which is the variety a flat constant cannot give however it is set. In daylight they are faint, as real sparks at noon are. It is still a shader constant pair, which decision 3 says it should not be -- the draw has one root SRV and the pool takes it, so there is nowhere a per-kind table could be read from (gaps.md). **`on_hit` fires, once per landing, and is guarded**: the ring cursors moved to the GPU (an atomic per spawn, so `cs_integrate` can allocate too -- two allocators on one ring is a race), a collision records a `HitEvent`, and `cs_hit_spawn` spawns from it in a pass of its OWN after a barrier, since writing a particle into a slot another thread is integrating would tear a store nothing makes atomic. **It works in play** (seen 2026-11-28: chopping a felled trunk throws chips, the chips land, and `dust_puff` appears -- nothing else can spawn that kind). **`--particle-burst` saw none of it, and the test was the thing that was wrong**: its chips were thrown from 2.5 m ahead of a camera 22 m up, so they were still 16 m in the air when the still was taken. The window is 0.8 s by construction (the burst has to stay in frame), so a landing is arranged in SPACE rather than waited for in time -- the guard now finds real ground along the view ray and throws from 0.9 m over it. It counts the puffs BY KIND (nothing else spawns a dust puff during a capture) and asserts them, where `live - emitted` also moves when a life runs out. That immediately found a second fault: **a hit fired every frame, not once**. A chip at rest is in contact every frame -- cs_integrate holds it at its last good position and the next step still wants to enter the rock -- and the roll is a fixed function of the seed, so one chip threw a fresh puff per frame for as long as it lay there: 42 live puffs under 18 chips where the chance is a quarter. A spent bit in the particle (the kind word's top bit) fixed it; 7 puffs now. **The dust is a CLOUD, not a disc** (2026-11-28; the dust is REMOVED -- see the end of this entry -- and this and the paragraph on motes below are kept for what they taught): it read as a flat grey lozenge, which is decision 13's foreclosed soft alpha arriving exactly where the ADR said it would. Of the three escapes the ADR names, the medium layer is ruled out by its own decision 9 (froxels are view-aligned and log-spaced, so the first metre is blobby -- that bit belongs in Layer B), and weighted-blended OIT costs two more targets and a resolve on every scene PSO plus the translucent overdraw the trees' prepass exists to kill. What is done instead is a fourth escape the engine had already invented for the trees: **`draw: "cloud"`**, a third draw mode that stays alpha-TESTED -- order-independent, depth-writing, no new target, nothing else in the frame changed -- and cuts the card into a lattice of SPECKS whose coverage thins with age, so a puff tears apart and goes instead of a disc switching off. It also GROWS to 2.6x over its life (in the card alone; the simulation is untouched) and is lit by `leaf_sun_light`'s wrap and transmission, because dust catches light from every side and a plate's N.L turns a puff black the moment the sun is behind it. **The lattice follows the card's size on screen**, one cell up to fourteen -- the trees' `leaf_cluster` lesson: a fixed five cells on a four-pixel puff is a lottery per pixel, and it came out as nothing at all. Two traps on the way: the mode needed two bits, which is why on_hit's spent flag moved to the kind word; and **a screen-space derivative inside the cloud branch is undefined** (non-uniform control flow) -- `fwidth` there returned NaN, every comparison went false and the whole kind drew nothing, so the card's pixel width is measured in the caller. **What a first play session changed** (2026-11-28, all of it from watching rather than measuring). **Sparks**: white at night (above); half as many as wanted; and thrown from ONE POINT, where a fire is half a metre across. A burst now carries its own emitter RADIUS -- scattered over a disc at the origin -- and it belongs to the emitter and not to the kind, since the same spark row serves a campfire and a torch; it rides in the spawn request's dead words (`begin`, `ring`, `base` have meant nothing since the ring cursors moved to the GPU), and a row's `emit.radius_m` is the fallback. `spark_frame` takes the rate AND the radius from the LIGHT'S OWN LUMENS -- a campfire's 1500 gives two bursts a tick over half a metre -- so there is one rule and nothing to keep in step by hand. The RATE has a floor of one burst a tick, though, which straight lumens does not give: a torch's 200 came out at one burst in four ticks and read as the odd stray ember rather than as a flame, where what is wanted is a small campfire. Only the radius really falls away with the flame (18 cm for a torch). It also gates on `flicker`, the engine's own word for a flame, which stops the cave mushrooms (local lights too, 4 lumens of steady blue) throwing orange sparks at anyone who walks into a cave. **Leaves fell without turning, and the spin was not the problem: the SHAPE was.** A cutout speck was cut as a disc, and a disc cannot show that it is rotating however carefully it is spun. Cutout specks have a SHAPE of their own now -- the row's `cut`, disc or triangle -- elongated up to 2.4x from the particle's own seed, and the card rolls on the particle's own age at a rate that goes with its speed, so a chip flips as it flies and a leaf turns over as it falls, for no new force. `wood_chip` is a TRIANGLE: a splinter, narrowed across rather than squashed along, so a high aspect is a long thin one and not a squat wedge. The cut rides in the KIND word's spare bits (the kind itself is the low sixteen) for the same reason the draw mode rides in the colour: the draw has one root SRV and the pool takes it, so there is no kind table to look anything up in. **Sizes are the ones they started with**: chips 1.5-4.5 cm and blood 1.2-3.5 cm were doubled when they seemed too faint to see, and put straight back -- what was missing was the SHAPE, not the area. Leaves also gained **`flutter`**, a force module of their own: drag can only ever pull a particle towards the air's own motion, so it cannot make a leaf sheer from side to side, which is the thing that makes one read as a leaf. **Dust is DOZENS OF MOTES, not one clever card** (removed since; see the end), and that took two goes. The first cut a single card into a lattice of specks across its face, and the verdict on it was exact: "a disc texture of dots instead of voluminous dust puffs". It is right and it is structural -- every dot on one card lies in one plane at one depth, so no pattern however good gives the thing volume. **Volume comes from the motes being in different places.** `dust_puff` throws 40-56 of 4-13 cm over a 16 cm radius now, and each one is TRANSLUCENT, by spending COVERAGE instead of alpha. Decision 13 forecloses soft alpha and dust is the effect that really wants it; what the layer can do instead is keep a SHARE of a mote's pixels at random and let TAA resolve them -- the trees' dither used as translucency rather than as a fade. Two things make that work rather than crawl: the pattern is fixed in the CARD, so it travels with the mote (a screen-fixed one stands still while the thing slides under it -- the willow's lesson), and a cell is ONE PIXEL, because at a pixel and a half the kept pixels read as flecks: at this coverage a cell is only kept now and then, so anything bigger shows up as a speck of its own. **The per-mote share is not the cloud's opacity and is nowhere near it** -- the motes overlap about nine deep in the middle, so they compound: half a mote measured 97% opaque in the core, which is what "too opaque" looked like, and a sixteenth (`kCloudOpacity` 0.06) is roughly half. MEASURED, not judged: `--particle-burst`'s two shots compared over the puff give the share of pixels the dust took. A mote no longer shrinks as it ages either -- that was fighting the growth, and sqrt(0.3) x 2.4 is hardly any expansion at all. It keeps its disc, grows over the WHOLE life rather than at the end of it, and thins away instead, which is what a puff of dust does. Getting there was a balance, and both ends of it look wrong in a way worth remembering: motes bigger than the spread are a heap of pale pebbles, and motes smaller than it are a scatter of separate lumps -- a cloud wants them OVERLAPPING at the core and frayed at the silhouette. **Then it was a flat white cut-out anyway**, and the reason is not the silhouette: at a 0.29 albedo in full sun a mote is thousands of nits against a shaded wood, every one of them clips, and the billows cannot show until the near side is lit and the far side is not. Two things fixed that. A mote's normal is its own direction of TRAVEL -- a sphere emit hands each one an outward velocity already, which is exactly a lump's normal -- and a mote returns only `kCloudLit` (a third) of what reaches it, direct AND ambient, because a puff of dust is not an opaque Lambertian plate and most of the light goes through it. Scaling the sun alone was not enough: the sky term held it over the clip by itself. And it came only from an axe on a log, because `on_hit` was the only thing throwing it -- a falling TREE now raises it where it lands, at up to six places along its length (`felling.h`'s `kDustApart`, 1.2 m apart, over `kDustSpeed`), which is what a trunk coming down actually does. Remembering the places is what stops a body at rest -- in contact every frame from then on -- pouring dust out forever, and they are FORGOTTEN once it has lain still for `kDustForget`, so a log knocked about later is a new landing rather than silent for having landed once. **What else comes up is the ENERGY's business**, half m v squared on the piece's own mass at the contact: dust is what any landing raises, `grass_blade` over `kTurfJoules` (2 kJ) and `dirt` over `kDirtJoules` (8 kJ), so a round of firewood dropped puffs and a bole coming down throws turf. Energy and not speed, because a three-tonne oak and a billet arriving at the same speed are not the same event. It applies to every piece with a body of its own, which today is all the felled wood there is -- creatures and the player are not watched for contacts, so nothing else in the engine can raise dust yet (gaps.md). **The guard proved the layer and nothing that USES it** (2026-11-28, found by a player, not by a test): every check was green while chips, blood and dust had stopped reaching the screen, because `--particle-burst` calls `emit_particles` ITSELF. It exercises the pool, the simulation, both passes and the draw, and says nothing about whether chopping throws chips -- the game's own emitters had no test at all. `--fell` drives a real tree from the first blow to firewood and renders every frame, so it is where that belongs, and it was chopping by calling `TreeFelling::chop` DIRECTLY -- past `land_swing`, which is the only place the axe's chips and blood are thrown. It now swings the way the player does (`land_swing` returns the chop result for it) and ASSERTS that the axe threw chips and the falling tree raised dust: 108 and 134 on the shipping seed, 0 and FAIL with the one emit line removed. **A test that stands in for the caller tests everything except the caller.** **Phase 4: a kind can cast LIGHT** (decision 7), and the `spark` row does -- 1.5 lm a particle, 7 m, capped at 140. **Emissive and illuminating are different things**, and the plan's grouping was wrong in a way worth keeping: "one light at the live particles' centroid" reads as one light per KIND, which is wrong the moment two campfires throw the same row -- the centroid of every spark in the world hangs in the air between them, lighting neither. **A group is an EMITTER**: `light.max_lights` is how many groups a kind may hold, the CPU picks a burst's group where it queues it (within `kGroupMerge` 2 m of a group's last origin joins it, else a free slot, else the DIMMEST -- the trample map's budget rule), and the index rides in three spare bits of the particle's kind word as the cut and the draw mode ride in theirs. **The reduction is on the GPU and the light is a frame late**: the centroid and the live count are facts about the simulation and the simulation is on the GPU, where the alternative was the CPU modelling its own bursts from their emit times and the row's life range -- a second copy of the simulation, free to drift, which is the bug `environment.h` exists to prevent. `cs_group_light` is one thread group per slot striding the kind's ring, copied back and read when that frame index comes round (`record_lights`'s own contract, beside the light stats). A group light is an ORDINARY `LocalLight`: no reserved budget, so it joins the one importance sort and a nearer fire outranks it by arithmetic (the shot report's `particle lights:` line prints that comparison); unshadowed unless the row asks; and **flicker 0, which is not cosmetic** -- `spark_frame` throws sparks off every light that calls itself a flame, so a spark group claiming to be one would feed itself for ever. **A lighting kind may not be an `on_hit` target**, and the loader refuses it: a hit burst is spawned on the GPU from a collision the CPU never saw, so it has no group and would light nothing silently. `--particle-test` section D is the arithmetic -- the GPU's centroid against the CPU's own mean over the same pool, two independent sums of the same particles -- and `--particle-burst` is the picture: a shower thrown over REAL GROUND (a guard can only see what is in shot) and a third night capture with the light suppressed, where the sparks are drawn identically in both so every pixel that moves is ground the shower lit. 4,052 pixels over 96 levels, 0.4% of the frame and 97% of them in the two screen cells holding the shower, against 106 with `--no-particle-lights`; the frame 4.008 ms against 4.021. **The upper bound is asserted as well as the lower**: a light bright enough to shift auto-exposure would move the WHOLE frame, which reads as an enormous count and proves nothing about where the light went. `"each"` (one light per particle, a few at most) is built and nothing uses it. **LAYER D, THE MEDIUM (smoke), WAS BUILT AND REMOVED** -- git tag `smoke-last`, and ADR-008's "Layer D: built and removed" for what it taught. Both phases worked; the picture did not earn the machinery (a campfire's plume read as a soft grey drift, under a 4 MB toroidal grid, five compute passes, a block list with an indirect dispatch, a probe with its own readback and a fourth root parameter on the mist). The two findings to carry forward: **a cell under a ceiling could never be filled**, because a BACKWARD advection PULLS and "blocked above, so it spreads sideways instead" leaves that cell pulling only from its empty neighbours; and **"it dilutes before it reaches the roof" was an INFERENCE** from probes with a two-metre gap in them, which reached three documents before anyone probed the gap. **Phase 5: LAYER C, the ambient fields** (`ambient.{h,cpp}`, `shaders/ambient.hlsl`) -- pollen, and snow, ash and fireflies by the same code. **Nothing is stored**: these have no spawn moment and no lifetime, so there is no pool, no queue and no free list -- a mote is a hash of its index and the clock, wrapped into a box round the camera, which is `rain.h`'s pattern made general. The whole of the class's bookkeeping is DECIDING HOW MANY there are: the row's `where` is a field evaluated at the camera, and zero density is zero instances and no cost. **Which biomes is NOT in particles.json**: invariant 7 forbids naming a biome in engine code and a table the engine owns is the same thing, so a biome's own row in archetypes.json carries `"ambient": {"pollen": 1.0}` as it carries `fog` and `forage`, read there by `AmbientField` the way `FogMap` reads `fog` -- worldgen's loader untouched, nothing upstream of the hash. The blend is `worldgen::biome_mix`'s own weights, so a field fades at a boundary as the ground does. **Transport is the MEAN wind and the GUST drives the sway**, because a closed form in time is what lets it store nothing and a gust that varies with position cannot be integrated without state -- so a gust is seen to stir the field without being the thing that carries it. `pt_cover` is the substrate's first outside caller (the sampling per caller, the meaning shared), so a mote thins out across a cave mouth instead of vanishing at a line. **Two measurements decided what a mote IS.** A shaded mote came out (45, 59, 59) against air at (100, 125, 125) and read as dirt on the lens; doubling its ambient on the honest grounds that a mote intercepts light from every direction where a plate gets a hemisphere took it to (50, 68, 58) and no further -- **a mote's light is not the ambient, it is the SUN it scatters**. Hard alpha spends whole pixels and cannot draw "slightly darker than the background", so coverage now goes with how sunlit a mote is and pollen appears in the beams and in the open and is gone under a crown (sunlit motes were right all along at (232, 224, 186)). Sub-pixel is the rain's rule: never thinner than about a pixel, the coverage it did not earn taken back stochastically IN THE CARD. **Cost 0.037 ms at 1440p for 18,000 motes**, the frame within noise. `--shot ... --ambient-test` is the guard, and its shape is the lesson: four captures (here and a metre right, with the field and without) differenced into two MOTE MASKS, compared not by HOW MUCH they overlap but by WHERE -- comparing at zero shift separates nothing (0.025 against the mutant's 0.113), because a mote's coverage is stochastic and even a field riding the camera does not repaint the same pixels, while a field that travels with the camera lines up BEST AT ZERO SHIFT by construction and one standing in the world lines up nowhere (0.020 at zero against 0.050 sixteen pixels across; the mutant, `BIOMES_AMBIENT_FOLLOW=1`, 0.113 against 0.070, and the check goes red). `--particle-burst` holds the field OFF throughout: layer C moves on the weather's clock, which that mode's frozen simulation does not stop, so its motes landed on every pair's drift floor (the chips' count 155 -> 500 the day pollen arrived). **A FIRST POLISH PASS, and the DUST CAME OUT AGAIN** (2026-11-28). Every kind's `emit.count` is doubled bar the spark's, and a wood chip is 3-9 cm where it was 1.5-4.5 -- the size that was tried and reverted when the fault was the SHAPE, and which stands now that a chip is a triangle. **The dust is gone**, both kinds: a landing raises turf and soil (the energy rule, unchanged) and nothing below `kTurfJoules`, and a chip landing throws `grit` instead of a puff. It was removed on the picture, not on the cost -- 'visible now, but not sure how to make it look convincing' -- and the reason it cannot be made convincing is structural, which is why it waits rather than gets tuned: **hard alpha spends whole pixels**, so a `cloud` mote buys its softness by throwing pixels away, and it only reads where dozens overlap several deep. That makes a cloud a DENSITY of motes, not a count of them -- and a cloud wide enough to be a tree coming down needs motes so big it stops looking like dust. ADR-008 decision 13's foreclosed soft alpha, arriving exactly where the ADR said it would. The machinery stays in the engine with nothing using it: the `cloud` draw mode, and the per-kind `opacity` the attempt forced (gaps.md). **Three real faults were found getting there, and all three are fixed and worth keeping.** **`kMaxPerBurst` was 64 and a row asking for more was CLAMPED IN SILENCE**, so the table lied about its own numbers -- doubling a cloud's 56 motes to 112 bought nothing. It is 256 now and the loader REFUSES a bigger count rather than clamping it (`particles::kMaxBurstCount`, static_asserted equal). **A mote's thickness is the ROW's**, six bits of the kind word beside the cut and the group (`PT_OPACITY_SHIFT`, 1/63): one constant could not serve a puff at arm's length and a cloud ten metres off, which is decision 3's rule arriving where the spark's nits still have not. **And the last one was the TEST: a capture renders sixteen warm-up frames for TAA, and those frames advance the particles like any others.** A still of a landing therefore photographed a cloud that had aged most of a life while the shutter was open -- and a cloud mote thins to nothing as it ages -- so dust read as nothing in every `--fell` still with 852 motes alive, in frame and in front of the camera. `--fell` freezes the simulation for its two shutters (`--particle-burst` sets the same dial the other way, because it WANTS its burst flown) and shoots one camera 0.4 s apart: `fell_crown.bmp` is the contact, `fell_land.bmp` what it threw. Every other still of something that lives a second or two has the same problem and nobody has looked. **`grit` is the emitter you can walk out and see**: three to five specks of the ground, cutout and bouncing, off the boot as it plants AND where a chip lands -- the same effect, so the `on_hit` chain keeps a user now the dust has none. The boot's is on the ANIMATOR'S OWN gait phase (advanced by distance over the blended stride, so it cannot drift out of step with the leg that threw it), with a stride of travel standing in where there is no animator; crouching has a phase of its own, so a sneaking player throws none. `--walk` asserts it and nothing else does, because that mode goes through `update_character` and `publish_character`, which is the window's own path: a mode that called the emitter itself would prove the layer and not the caller. Doubling pollen to 36,000 motes is within run-to-run noise (an uncapped walk 3.86 ms against 4.05 with the fields off). Lua `emit` is not there. **FLAMES** (2026-12-05) are a fourth draw mode, `flame`: drawn in the ADDITIVE pass (top colour bits 3), a soft upright blob that swells, thins and cools from the row's yellow-white to red as it rises -- soft alpha is allowed there because that pass is blended and addition commutes. `flame_frame` (main.cpp, every frame, beside `spark_frame`) emits them off every flickering light of a torch's 100 lm and up, its RATE (130 a second at 1500 lm) and SIZE from the light's own lumens, through two new per-burst arguments: `size` (a scale on the row's `size_m`, riding in the spawn request's last dead word) and a `count` that overrides the row's roll -- a request is a dispatch of 256 threads whatever it holds, so a running emitter asks for its count rather than queueing a burst per blob. Tuned at night (4-14 nits a blob). **FIRE BY DAY** (2026-12-06): flames, sparks, the campfire's embers and a burning piece's glow were invisible at noon -- night nits eight stops under a daylit exposure -- and now follow the eye: `Renderer::fire_gain` is middle grey (from `live_exposure`) over the fireside night's 0.15 nits, to the power "Fire by day" (Lighting group, `--fire-day <k>`, 0.9 ships, 0 the A/B), applied by `fire_glow` in shadow.hlsli (the dead `l_nf2` slot is `l_fire`) and capped by its BRIGHTEST channel at 60,000 nits so an orange flame stays orange -- the half-float target holds only about four stops over daylight grey. A piece burns when its own light flickers, and its emissive is stored NEGATIVE to say so; the mushroom lamp does not scale. The composite now clamps both scene targets on load, so a stack of daylight flames that overflows half float cannot become a NaN. A capture's warm-up frames had never read the exposure back, so a still also needed `read_live_exposure` there. The shot report's `fire by day:` line prints the gain (x24,560 at 1 on a noon campfire; gaps.md has what is left). **The flame cards go further by day** (2026-12-22): `day`, from the same gain, makes a noon flame opaque and brighter in its body, and a candle's bigger with a halo; night is unchanged and so is every light. **A CANDLE HAS A FLAME** (2026-12-07): `flame_frame` throws particles.json's `wick_flame` off any flickering light under a torch's 100 lm -- 80 blobs a second from the wax's top, 3 cm under the light, blobs 1.2-2 cm across that rise at buoyancy 0.35 over drag 3 (a twelfth of a campfire's) and live a fifth of a second, so a dozen overlap in one teardrop; a campfire's row scaled down was a fountain, and at a quarter metre a second of rise they came apart into a stack of drops. The candle KEEPS its `emissive` but DRAWS it on its top face alone (build.hlsl's `piece_glow`): drawn as a lamp is, it glowed the whole stick in the cap pattern and read as a white block -- and taken out of the row, the room went 9x -> 4.8x and `--leak-test`'s candle checks went red, because the surface cache traces that emitter and it is half of what lights a candle's room. **SOFT ALPHA, at last, as a FIFTH draw mode in a pass of its own** (`translucent`, docs/adr-013; `particles_trans.hlsl`, `particles_trans_sort.hlsl`, `sixway.{h,cpp}`). Decision 13 foreclosed soft alpha because `over` does not commute and the pool is in no order; the escape is a pass that SORTS -- a bitonic sort of up to 2,048 entries in ONE workgroup's groupshared memory, which is affordable only because ADR-014 makes a smoke element LARGE AND FEW. It draws after the composite where the sea draws, so it hazes each element at its OWN distance; it is lit by a SIX-WAY bake (six axis-direction lightmaps blended by the light's direction, baked procedurally at startup like the tree impostors and the foam pattern), so an element has insides and is self-shadowed; and one element shadows another ANALYTICALLY -- a thread an element walking the list and accumulating the chord each ball in front of it cuts out of the light, with no grid, no march and no resolution to be wrong at, which is the fault that killed three attempts at indoor light. `--shot ... --translucent-test` is the guard, thirteen checks. **SMOKE** (docs/adr-014 phase 1, 2026-12-06) is its first user and the first thing in the game to draw through it: `smoke_frame` throws the `smoke` row off every FLICKERING light, rate and size from the light's own lumens as the sparks' and flames' are (149 elements from two campfires against 28 from a torch, 2.66x against the law's 2.74x), emitted ABOVE the flames because smoke leaves where a flame ends. A campfire holds 15-26 elements a metre and a half across. **IT RISES AT buoyancy / drag AND DRIFTS AT THE WIND WHERE IT STANDS**, which is phase 1's own wording ("positions asserted against the buoyancy-and-wind arithmetic") and was HALF DONE for a day -- the wind half was asserted against the gust field and the buoyancy half was a bare `rise > 1 m`, a direction and not a number, with the ADR claiming the phase built. The integration is linear (`vel += (air - vel) * drag * dt`, `vel.y += buoyancy * dt`, `air` horizontal), so the vertical relaxes to `buoyancy / drag` and the horizontal to the air's own speed, both in closed form: measured **2.081 m/s against 2.091**, and the drift 3% off the wind at each element's OWN position. Both expectations come out of particles.json, so retuning the row moves them with it -- it checks the INTEGRATOR against the TABLE and says nothing about whether the row's values are right. **The drift's mutant is written into the measurement**, because "it drifts roughly right" is true of the MEAN wind too: the same elements are scored against the mean as well and the local gust fits **twenty times better** (0.146 m/s against 2.902). `--smoke-test` asserts on POSITIONS and not on pixels, which is Layer D's most expensive lesson -- a plume in frame changes 16,196 pixels over 32 levels where two captures of the same DEAD scene change 14,755 -- and the rate is asserted on what was THROWN, not on what is alive: two identical campfires come out at 15 and 26, a 1.7x spread on a law whose claim is 2.74x. Its sharpest check is that the plume rides the GUST field and not the mean wind: two fires 120 m apart are in different gust cells, and their drifts come out at 0.804x of each other where `wind_gust_at` -- the function the grass bends in -- predicts 0.837x and the mean wind alone predicts 1.000x. **AND THE FIRE UNDER THE PLUME LIGHTS IT** (decision 5, built 2026-12-06): phases 1 to 4 shipped with the key light and the sky alone, and the gap only showed once smoke gave the layer its first real user -- **a plume over a campfire at night was lit by the MOON**, a dark smudge over the brightest thing in the frame, in the one scene the layer exists for. The brightest four flickering lights now ride in the constants as position, range and candela (not through the cluster list: a fire thirty metres off contributes nothing by inverse square, which is the decision's own argument), and each element takes them through the SAME six-way bake as the sun, so a plume is bright on the side facing the fire and dark above it. **No extra discount for the medium** -- the bake IS the transmission, and a second factor would double-count it; the still that looked blown was taken six metres from the fire, where a 5 m element fills the view. Worth **10,001 pixels over 8 levels against a drift floor of 0**, and it has no standing guard (gaps.md). **THE CARD WAS A CIRCLE, AND THE NOISE ON IT COULD NEVER HAVE FIXED THAT** (2026-12-06, a player: "large circles/blobs being emitted one at a time; a noisier texture would look much better, as well as having it fade in"). The bake was a ball times `(0.45 + 0.75 x fbm)`, and **noise that MULTIPLIES a density can vary the interior and never reach zero**, so the silhouette stayed exactly the ball's at every setting. It is five lobes smooth-unioned now, with the fbm SUBTRACTED so it cuts holes and tears the rim, plus a low-frequency bite that takes whole lumps out, at 128^2 (126 ms). The card is also TURNED PER PARTICLE -- the hex-tiling lesson -- and **the BASIS turns, not the uv**, which keeps the lighting right for free: `cr`/`cu` are the frame the pixel shader projects the light into, so the shape and its six-way bake turn together by construction. **Four measurements went wrong getting there and three the same way**: the COUNT of covered texels is not how solid a card is (erosion takes depth out of every texel it does not delete, so the count barely moves while the element halves -- the test prints the MEAN now, and the row's `opacity` holds `opacity x mean` constant when the shape changes); a picture of the RESULT cannot say whether the CARD is ragged, so `BIOMES_SIXWAY_DUMP=1` writes the bake itself to `build/sixway_card.bmp`, which is what moved the search from the bake to the overlap; and **auto-exposure ate an A/B** -- an intermediate version read 164,606 pixels over 8 levels, 17.8% of the frame, which is the meter moving and not the plume (ADR-008's particle-light trap, met again). Both obvious suspects were innocent: it is not clipping (still round four stops down) and the draw does read the bake (`--no-sixway` differs on 24,196 pixels). The fade-in WAS already there and the report was still right -- a tenth of life, linear, spent growing from nothing to 2.8x, so a puff arrived small and nearly solid; a quarter, eased, puts the alpha's rise under the size's. And "one at a time" was literal: 2.4 a second against a 6-11 s life is twenty elements, far enough apart to be counted, so it is 4.2. Post chain 1.713 ms against 1.635 at 1440p beside a fire. **BORN SMALL**: the card also scales from 0.30x to 1 over 1.6 s of REAL TIME on top of the growth curve -- seconds and not a share of life, because a row's life is a RANGE and a fraction would make long-lived elements expand visibly slower than short-lived ones beside them, where the eye reads a RATE. **It broke `--translucent-test` and was right to**: that mode flies its burst 0.27 s on a premise written when the fade was a tenth of life and the card was born full size, so its subjects were drawn at a third of their size and "the pass drew" fell under its own drift floor. The premise is fixed (1.6 s of warm-up, `vapour`'s speed dropped to 0.05-0.15 m/s so the subjects age without leaving their boxes or pulling the sorting pair apart) and the check went from 3x its floor to 36x. **THE MODE NOW PINS ITS EXPOSURE**, which it should have from its first line: with bigger elements the layer moved the METER, and a meter that moves moves every pixel -- the buried box read 1,368 against a floor of 82 with nothing drawn near it, whole 160-pixel rows shifting together. Third time this trap has been paid for. Pin it at the SCENE'S OWN EV100: 10 against a scene that meters 13.7 clips everything and separates nothing. **And a mutant that moves what it measures is not a mutant** -- the depth check's used to place its subject the same distance ABOVE the ground, carrying its box somewhere brighter with its own floor (131 against 131, passing with the depth test mutated); a quarter of the way along the SAME ray is the same pixel, and reads 10,787 against 739 where the buried subject reads 76 against 77. `--no-smoke`, `--no-translucent`, `--no-sixway`, `--no-group-shadow`, `--no-translucent-sort`, `--no-emit-light` for A/B. **PHASE 2: IT FINDS THE WAY OUT OF A CAVE** (2026-12-06). `pt_escape_dir` -- written 2026-11-28 and called by nothing for eight days -- has run, and was right first time. Smoke BEHAVIOUR is on the CPU where ADR-014 decision 1 puts it (`engine/particles/smoke.{h,cpp}`): `SmokeField` owns the elements, steps them against the sky-access flood, and hands the finished records to `Particles::write_cpu_slice`, which COPIES them into the kind own contiguous ring -- no compute pass -- while `cs_integrate` skips them on `PT_CPU_BIT`, bit 31 of the colour word. The draw, the sort, the group shadows and the six-way bake never learn anything is different. **Three faults on the way and all three were somewhere else, with the gradient right throughout**: the solidity test was INVERTED (`edited_density > 0` is rock), so every element was walled in on six sides and a plume stood still in open air, reporting "41 of 41 sealed" over a meadow; the WIND blew down the tunnel because computing it directly skips `pt_wind`'s own `pt_cover`, so drag pulled every element toward 7.6 m/s while the escape rule terminal speed is 2.9 and the plume moved ONE METRE in thirty seconds; and BUOYANCY pinned it into a scallop of the dug roof, which is decision 2's "rise WHILE IT CAN" being only half implemented -- buoyancy now applies only as far as the way out goes up, and the same tunnel went 2.2 m to 17.6. The ADR's own mutant, `--no-smoke-escape`: 38 steering / 17.6 m / 98 element-frames out, against 0 / 0.4 m / 0. **Cost**: walking the shipping world 6.36 ms against 6.40; a camp of EIGHT fires at 1440p (277 elements) +0.35 ms of GPU and about 0.8 ms of CPU, which is the think tick and is what scales. **PHASE 3: A SEALED HUT HOLDS IT IN** (2026-12-06), and lets it out of a doorway and nothing else: the pieces arrive as RAYS against their own oriented boxes (`BuildBvh::occluded`), exact at any wall thickness. **The room rule is asked FIRST and has to be** -- a hut stands in the OPEN, so the flood reads its inside as 0, open sky straight above, and phase 2's terrain rule would send the plume up through the roof and be right to. The way out of a room is sixteen rays, slightly downward, and **a way out is WIDER THAN A SEAM**: where two walls meet their boxes share an edge exactly and one ray in sixteen threads it, so a direction counts only if a NEIGHBOUR is clear too (a 2 m doorway at 3 m subtends three or four of sixteen; a seam has none). **The same seam bit the CONTAINMENT test and the escape fix did not touch it**: an element pinned against a wall and rising leaves exactly where the lid's rim meets the wall's top, because it slides along the plane that contains the gap -- the step now reaches 0.2 m PAST its destination, under a piece's own thickness, which took the sealed hut from 12,988 element-frames outside to **0**. A fourth fault was the WIND again, from the other side: a hut's inside reads as open sky because it IS under open sky, so 7.6 m/s of drag drove every element at the walls whatever the escape rule decided; an element under something built is sheltered now. **Measured**: sealed, 0 outside; one wall removed, 11,875 element-frames out and **0** by anything but the doorway; the mutant 14,952 and 15,090 of 15,090. Walking the shipping world 6.39 ms either way -- null where nothing is built. **Not a proof**: rays between abutting boxes leak at seams and 0.2 m of reach closes it for a wall thickness only (gaps.md). **DUST IS BACK, AS SOFT ALPHA** (2026-12-14): a `dust` translucent row, LARGE AND FEW like smoke, thrown by a felled tree where it meets the ground and trailed by a log rolling (see Felling). A translucent row names its baked shape with `card` (`smoke` or `dust`), which picks a LAYER of the six-way bake -- now a Texture2DArray, the dust card many small torn lobes where smoke has five billows -- and rides in the particle's CUT bits, which only cutout kinds read. The `disc` emit shape is real now: outward, square to the aim, lifted by up to the half angle (it was a cone). The dust card is THROWN, not born: half size and full alpha in a third of a second, where smoke swells for 1.6 s. **The translucent budgets share one 2048-entry sort and now sum to 1,870**: `vapour` and `vapour_dark` were cut from 900 to 150 between them, which is all `--translucent-test` throws. `--shot ... --puff <kind> x z [size] [count] [age s]` (repeatable) photographs bursts in the open at a chosen age. |
| `engine/mobs/` | Creatures (ADR-007, being built): `perception.h`, the arithmetic of hearing (dB) and sight (cone, range, light); `creature_table.h` (`game/data/creatures.json`); `creatures.h`, the zones that spawn, freeze, save and thaw them; `locomotion.h`, how they move; `minds.h`, what they notice (perception on a think tick) and the Lua host for their behaviours (`game/scripts/creatures/*.lua`); `combat.h`, blows both ways. No GPU. |
| `engine/build/` | What the player builds (ADR-009 phase 2): `piece_table.h` (`game/data/pieces.json`, where a piece is a SHAPE and its numbers and the mesh, the hull, the snap points AND the lightmap's faces are all derived from them), `structures.h` (the placed pieces, the 8 m BUILD CELL and one merged static mesh per cell), `placement.h` (the ghost, snapping, what may go where), `build_renderer.h` (one instanced draw per piece type), `build_lightmap.h` (ADR-012: the surface cache's atlas, its tile allocator, the trace and its schedule) and `build_bvh.h` (every GI box in the world in one binned-SAH tree, which the bake and the CPU's own casts both traverse), and `raft.h` (ADR-023: rafts, which are launched rather than placed and move). |
| `game/data/` | `audio.json` (ADR-020): the sound events, and the dB creatures hear of the noisy ones. `items.json`: every item, the player's numbers, the clock, the start inventory, and the `logs` block (what a felled tree is worth and what it takes to break up). `recipes.json`: what can be made, from what, and where. `pieces.json`: what a construction piece is, including whether it gives light off. `skills.json` (ADR-019): the skills, their curve, what trains them and what a level buys. `sites.json` (ADR-015 phase 5): what a layer 11 site kind MEANS -- its name, and what E does there (`offer` / `read`) -- with every other key the progression script's. Gameplay data, outside the hash. |
| `engine/map/` | ADR-016, the map: `map_paint.h` (the picture, painted from the seed on the CPU), `map_view.h` (world to screen and back, north-up, +x RIGHT -- the view's handedness, not the sky's: one function each way), `map_renderer.h` (its own small pass, under RmlUi). The UI is `game/ui/map.rml` and `game/scripts/map.lua`. |
| `engine/progress/` | ADR-015 phase 5: `world_state.h` (what has happened in a world, saved with it), `site_meanings.h` (`sites.json`), `progression.h` (the Lua host for `game/scripts/progression.lua`: decision 8's events and verbs). No GPU. |
| `engine/save/` | ADR-015 decision 10: where a CHARACTER and a WORLD are saved (`saves.h`: paths and `world.txt`). The orchestration is `save_world` / `load_world` / `save_character` / `load_character` in `main.cpp`. |
| `tools/validate/` | Headless N-seed harness. CI entry point. |
| `tools/server/` | `server.cpp`: the windowless server, as far as it goes (ADR-036 phase 3): a save opened and run, creatures, felled trees and all; `--self-test`. |
| `tools/view/` | Native world viewer (Win32), Windows only: seeds as maps plus their gameplay numbers. See "The world viewer". |
| `tools/shared/` | Presentation (`render.h`) and gameplay measures of a seed (`seed_metrics.h`), shared by the harness and the viewer. |
| `assets/textures/` | `scans.json`, the CC0 surface scans' manifest. Downloads and packs are fetched, never committed. |
| `assets/audio/` | The sound files, COMMITTED (CC0, 4.8 MB): Kenney's RPG Audio and Impact Sounds under `kenney/`, and the looped recordings (rain, biome ambience). `README.md` says where each came from. |
| `engine/audio/` | ADR-020, sound: `audio_table.h` (`game/data/audio.json`, the EVENTS -- no device) and `audio.h` (miniaudio's `ma_engine`, three buses, a voice pool per event). `miniaudio_impl.c` is miniaudio's and stb_vorbis's implementation, compiled once as C. miniaudio is the `third_party/miniaudio` submodule (0.11.26, public domain / MIT-0). |
| `tools/textures/` | `fetch_scans.py`: downloads the scans and packs them for the engine. `build_foliage.py`: the same for the undergrowth's leaf cards. |
| `engine/` | Track B runtime (D3D12, `docs/adr-003-*`). Since M1 it evaluates the REAL field: `engine/field/real_field.hlsl` is the caller's side of ADR-001's line (which cells, rivers and shafts are near a point), and `world_gpu.{h,cpp}` uploads them. |

Open gaps -- things built but not finished, and things seen but not fixed
-- are gathered in `docs/gaps.md`; add to it when a section here grows a
"Not done".

**`worldgen/` is everything upstream of the golden hash; `tools/` is
everything downstream.** That line is what makes invariant 9 checkable — the
metrics legitimately use `atan`, and they are on the far side of it.

## Build

```bash
tools\validate\build.bat && build\validate.exe
```

```bash
build\view.exe
```

The engine's surface scans are not in git; fetch them once (about 180 MB from
ambientCG, checked against the manifest's sha256). Without them the terrain
and bark fall back to their procedural detail.

```bash
python -I tools/textures/fetch_scans.py
```

The bushes' and wild plants' leaf cards are baked from ambientCG's CC0 leaf
scans the same way (~26 s after the download; without them every leaf is one
plain shape):

```bash
python -I tools/textures/build_foliage.py
```

The broadleaf trees' leaf cards come from the same scans (~45 s; without them
the crowns keep the procedural leaves):

```bash
python -I tools/textures/build_tree_leaves.py
```

The player's character is packed the same way, from the CC0 kit in
`assets/models/` (not in git either); without a pack the engine walks with
no body drawn, and `build/startup.txt` says what to run.

```bash
python -I tools/models/pack_character.py
```

```bash
build\engine.exe
```

`build.bat` is a thin wrapper over cmake and builds everything; there is no
`CMakePresets.json`, and the `cmake --preset dev` line that used to be here had
never worked. To drive cmake directly:

```bash
cmake -S . -B build/cmake -G Ninja && cmake --build build/cmake
```

**Spawn** is `worldgen::find_spawn`, and since ADR-015 phase 2 it is a
BEARING and a list of CRITERIA (`archetypes.json`'s `spawn` block): the
seed draws a direction, and the first candidate along it that is outside
the wall, passes the ground tests, and meets every criterion wins. The
checks are a closed vocabulary -- `near_shore`, `near_ore_kind`, `near_site_kind`,
`same_landmass`, since v28 `far_from_wall` (with `min_m`), and since v54
`near_biome` (`min_m` and `within_m`) -- all
measured on foot on the spawn's own landmass, and
nothing meeting them walks a RELAX LADDER of three verbs (`set_within`,
`set_reach`, `drop`) a rung at a time, recording which rungs it used.
Past the last rung the old rule picks the point. **195 of 200 seeds meet
every criterion strictly** (97.5%, bar 95%), 0 past the last rung. Since
v24 `near_ore_kind` names a REAL kind -- phase 2 faked copper as any
layer-9 outcrop, which ADR-015 said to do until decision 5's kinds
existed -- and that did NOT cost the rate (v23: 194, and copper bound on
22 seeds either way). **Since v26 `find_spawn` runs INSIDE `build_world`
and its answer is cached on the world**, because the satyr shrine is
ANCHORED to the spawn (ADR-015 decision 6) and an anchored stamp moves the
ground: asking again after the world is built would search a different
world and could answer differently. One world, one spawn.
**Since v27 the chosen point is then marched OUT to its own shore** along
its own radial -- while it is still land and still the same landmass,
keeping the furthest point that still passes the ground tests -- and the
criteria are tested THERE. Projecting after the test would qualify a point
on what is near somewhere the player never stands.
`near_site_kind` is un-faked too and names a real site kind, but it is not
in the shipping `require` -- naming an ANCHORED kind there is circular and
the loader refuses it. Measured the other way round first, with the shrine
as a criterion: **105 of 200 seeds strict against a 95% bar**, because four
shrines over 32 landmasses a seed are almost never on the spawn's own.
A number that does not move when the code does is
usually a check that is not being exercised, so it was mutated: with
copper's density set to 0 in both its biomes, **0 of 200 are strict and
all 200 walk past the last rung**. The criterion is live; copper is
simply seeded at a density that makes it as findable as the fake was,
and the spawn is in a tier-1 biome by construction. **No libm in the search**: the
bearing is a direction drawn by rejection sampling, not an angle,
because an ULP of difference between two C runtimes in an ORDERED search
moves the spawn, and two machines in one world must agree about where it
is. The old rule survives only as the last fallback: the point nearest
the RIM (the rings run inward when the danger field does) that
stands well inside the CALMEST biome (lowest `danger_preferred`; weight
>= 0.75 there and a majority on a 60 m ring), on dry, gentle ground, clear of
rivers and trunks. A new character starts there (the window itself opens
on the MAIN MENU: see "Saves and progression"), and `--walk`,
`--flight`, `--fell`, `--tab-test`, `--lights-report` and `--shot`'s default
vantage (70 m behind it, 22 m up) all start from it; `build/startup.txt`
names it. `validate --spawns` lists it per seed (v18: 200 of 200 strict,
median 240 m from the centre, max 1.9 km, ~5 ms). **Searching outward
from the origin was not merely wrong after v23 but unaffordable**: the
calmest biome is at the rim, the search is square rings at 16 m, and
reaching r 0.75 is ring 469 -- 881k grid points a seed against ~1k, and
find_spawn runs once per seed in validate's own metrics. Running the
rings inward is the same rule with the radius reversed, and it is a
PLACEHOLDER: ADR-015 decision 4 (phase 2) replaces the ordering with a
per-seed bearing and a list of criteria, and deletes "nearest to
anything" with it. It moves nothing in the
golden hash. Before v16 every one of those started at a fixed (0, 0) or
(10, -70), which on the default seed was wetland. On v18's default seed it
is (736, 41.6, -288).

**v23 INVERTED the world, and this file's coordinates with it AGAIN**
(ADR-015 phase 1, docs/worldgen-design.md's layer 1 and the new layer
1b). Danger runs INWARD now -- `D = saturate(1 - (r / r_land)^2 +
w*fbm)`, r_land 0.85 -- so the calm start is the OUTER land ring and the
hostile end is the centre, where a floored, domed **Olympus** massif
stands on every seed inside r 0.12 as a tenth biome row placed by
geometry rather than by quota. A **wall** -- one closed ring, radius and
crest both solved per seed -- separates the start tiers from everything
else; on seed 0 it is at r 6674 m with a 314 m crest. `danger_preferred`
was retuned into tier order with it. **Every coordinate, `--cam` line
and measured view in this file that predates v23 is somewhere else
again**, and the spawn has moved from the middle of the disc to its rim:
the ENGINE's seed 0 spawns at (7149, 21.2, 3868), where v18 put it near
(736, 41.6, -288). **`validate --spawns` SALTS the seed**
(`0x5EED * 1000003 + s`), as every per-seed listing in the checks does, so
its "seed 0" is a different world and reads (4893, 6.5, -5646) -- which
this file quoted as the engine's for two versions. Take a coordinate meant
for a `--cam` from `build/startup.txt` or `--rock-sites`, which are raw,
never from a check's listing. **v24 moved the spawn on 38 of 200 seeds**
-- un-faking `near_ore_kind` changes which candidates pass -- and v26's
sites moved none, measured on the engine's own seed 0 against
`BIOMES_L0="sites=0"` and `site_stamp=0` alike. `build/startup.txt` names the spawn,
the wall's radius and crest, and a `--cam` that stands outside the ring
looking in. The A/Bs are `validate --no-invert` / `--no-wall` /
`--dome <k>` / `--centre-radius <k>` / `--r-land <k>`, and
`BIOMES_L0="danger_invert=0,centre_floor=0,centre_radius=0.40,dome_amp=0"`
puts the engine back on the old field.

**v27 MOVED THE RING INWARD, MADE IT ORGANIC, AND PUT THE START ON THE
SHORE** (generator_version.h has the full history). On seed 0 the ring is
at r 6674 m with a 314 m crest where v23 put it at 6952 and 293, and the
walk from the start to it went **286 m -> 558 m**. Four changes, taken in
one bump because since v26 they are coupled -- the start must be outside
the ring and the satyr shrine is anchored to the start, so moving either
moves the other.

- **`pocket` 0.15 -> 0.35**, a share of land left OUTSIDE the ring rather
  than a radius, so the ring still sits at a tier boundary per seed. 0.35
  is where it stops rather than where it looked right: at **0.5** the
  sites check goes short on a seed and forest cave density falls to
  1.79/km2 against its 1.8 floor.
- **The plan WANDERS and the top is NOISY**, and the two are separated by
  LOD AGREEMENT rather than by taste. The wander moves the ring's RADIUS
  and the skirt turns one metre of radius into about thirteen of height,
  so it may not fade with the voxel: it is long enough (600 m) to be
  resolved at the coarsest one and is passed a voxel of 0, which
  `octave_weight` reads as "no fade". The crest noise is a HEIGHT, fades
  like any octave, and the loader REFUSES an amplitude over half its
  period -- the bound that would otherwise have turned up as a red LOD
  agreement. Measured 0.65 of a voxel against a limit of 1.00.
- **The crest noise is ONE-SIDED** (`0.5 * (1 + n)`), which is what keeps
  the ring CLOSED: the solved crest stays the top's minimum, so v23's
  measured failure -- 2759 places over 200 seeds where a player walks over
  the top and DOWN -- cannot come back. After: **0 gaps, and the crest
  clears the ground beside it by 33.6 m at worst.**
- **Every caller asks ONE function where the ring is** (`wall_params` and
  `wall_ring_radius`, the noise sampled at the point PROJECTED onto the
  nominal ring so it needs no angle and so no `atan`). `wall_near` is what
  keeps trees, rocks, forage, the flat sites, layer 11's sites and the
  spawn off the ring: a ring that wandered out from under its own
  exclusion would grow trees on its face. `solve_wall_crest` marches the
  wandered ring too -- the old march happened to span a 60 m wander, but
  only by luck of two numbers that are both data.
- **The START is projected out to its own shore**, inside the candidate
  sweep and BEFORE the criteria are tested: every criterion is a distance
  measured on foot within `reach_m`, so projecting afterwards would
  qualify a point on what is near somewhere the player never stands.
  **What stops the march is leaving the land or the landmass, NOT failing
  to be a good start** -- stopping on `passes()` read as a projection
  while doing nothing, six of twelve seeds moving 0 m, because one hill or
  stream on the radial ended it.
- **The median was never the problem; the LOW TAIL was.** Over 60 seeds
  the walk to the ring went median 1061 -> 1385 m (the pocket about 220 m
  of it, the projection about 105), but the minimum went only 280 -> 291 m
  -- and 286 m is what started this. Strict spawns 195/200 -> 193/200
  (96.5%, bar 95%); throughput 456 -> 460 ns/sample.
- **Cost**: walking the shipping world 6.03 ms against 6.02 with the noise
  off -- null, because the radial reject rejects before any fbm and the
  start is 558 m away. Flying over the ring, where it does run, 4.18
  against 4.12 ms. CPU/GPU parity ON the ring 0.0003-0.0013 m at four
  bearings, against a control of 0.000054.
- **Mist on the crest** (`fog.wall` in archetypes.json: density, height,
  drop), so the top is not quite readable from the ground. The height-fog
  LAYERS are the wrong lever and that is worth knowing: they are global by
  ALTITUDE, so thickening them to hide a 314 m crest hides every hill at
  314 m with it. This rides the map `FogMap` already bakes per seed --
  inside the band the mist's base is lifted to just under the crest and
  given its own density, weighted by `wall_shape` so it cannot draw an
  edge the wall does not have. Worth 1.6-2.0% of a frame at 07:00.
- **A FRESH GAME STARTS AT 04:30 FACING THE SUNRISE** (items.json's
  `clock.start_hour`, and the yaw from `Sky::light_dirs` at that hour
  rather than a hard-coded east -- declination +15 at latitude 40 puts
  sunrise north of east). **`--time`'s default stays 14**, because every
  headless mode takes it and every measured view in this file was shot at
  it. One game hour is 75 real seconds at a 30-minute day, so 04:30 is 47
  real seconds before sunrise at 05:08; 05:00 would have been ten.
- **A/Bs**: `validate --no-wall-noise`, the engine and viewer's
  `BIOMES_L0="wall_noise=0"`, and the engine's `--no-wall-mist`.
  `validate --spawns` prints the walk to the ring per seed. **The shore
  march and its flag (`shore_spawn`) were REMOVED in v36** (ADR-021): it
  pushed a central start out to the band's edge.
**v28 KEEPS THE START CLEAR OF THE RING BY ASKING, not by widening the
band.** `pocket` is a share of land outside the ring, so it moves the
walk's MEDIAN and can promise nothing about the seed that starts closest:
v27 took the median 1061 -> 1385 m and the minimum only 280 -> 291. So the
floor is a CRITERION now, `far_from_wall` with `min_m` 800.

- **The first "clear of" check in a vocabulary of "near" ones**, and it
  reuses `within_m` as a MINIMUM on purpose, so the ladder's `set_within`
  loosens it by lowering what it demands exactly as it loosens the others
  by raising theirs -- no fourth verb. The loader REFUSES it without
  `min_m`: the near checks read 0 as "the block's reach_m", and a minimum
  of the reach is a criterion nothing could meet.
- **Tested FIRST**, before `meets()` takes its river lookup, which it needs
  nothing from -- one normalise and one fbm against a bin walk. It rejects
  hard, which is where a cheap test earns most: **throughput came back
  DOWN to 456 ns/sample from v27's 460**, because a candidate near the ring
  now falls out before anything dear is asked of it.
- **800 m is where it stops being free**, and the sweep says so: at 400,
  600 and 800 the minimum walk over 100 seeds comes out AT the threshold
  (400, 605, 803) with the strict rate unmoved; at 1000 it falls to 844,
  because the seeds that cannot meet it strictly were already relaxing for
  RESOURCES. Over 200: **193 of 200 strict (96.5%)**, exactly v27's rate,
  6 seeds on rung 1, ONE dropping this check at the last rung, 0 past the
  ladder.
- **THE THRESHOLD IS NOT A SMOOTH DIAL on any one seed**, which is worth
  knowing before anyone tunes it by eye: candidates along a bearing are
  DISCRETE, so on the engine's seed 0 the next one past 558 m is at
  1454 m and nothing in between. 400 leaves that seed at 558 and 600 or
  800 put it at 1454. The number sets a FLOOR over the population; where
  one seed lands is the first candidate past it.

- **THE GUARDS BUILT AT THE SPAWN ALL MOVED, and none of it was a fix.**
  `--build-test` went 5 failures to 2 (21a, 21b and 32c now pass on
  different ground), `--nav-report`'s H2 stair now PASSES while its
  doorway check fails instead, and `--leak-test` reads 2 reds where v26's
  own world reads 3. Every one of those subjects is built at the start
  and the ground under it changed. The one that WAS mine: 31c's drift
  floor went 96,733 -> 104,232 pixels because the ring's mist drifts on
  the weather's clock and the wall is in its frame, so `--build-test`
  holds the mist off as it already holds the clouds and the ambient
  field off.

**v29 GIVES THE RING A 3D FACE AND ITS OWN ROCK, because a heightfield can
have neither.** From outside, the wall read as a smooth unnatural slab, and
more noise was never going to fix it: `wall_apply` builds the ring out of a
HEIGHTFIELD, which has ONE sample per column, while the cliff IS a column up
to 284 m tall. Everything the 2.5D ring says about its own face it must say
once for the whole height of it -- so the face can carry nothing that varies
with ALTITUDE (no bedding, no ledges, no overhangs) and nothing that does not
run straight down the fall line. On top of that the skirt is 22.5 m of run
under 284 m of rise, which makes the face a CONE: developable, one normal,
the same light on every part of it, and shading is what the eye reads a cliff
by at any distance.

- **THE NOISE ALREADY THERE CANNOT REACH IT**, and that is the part to keep
  because "raise `crest_noise_m`" is the obvious lever. A vertical lift of H
  moves a surface at angle t perpendicular to itself by H x cos(t), which at
  this gradient is H / 12.6: v27's 22 m of crest noise is 1.8 m of relief at
  the rim and tapers to nothing down the face. That is exactly the picture it
  made -- a crenellated top over a dead flat wall -- so the lever buys a
  twelfth of what it costs, and the loader refuses it past half its period.
- **So the face is CARVED OUT OF THE 3D DENSITY**, where the noise may be a
  function of y. `terrain_height` is split (`terrain_height_nowall` plus the
  ring) and `terrain_density` subtracts `wall_face_carve` from layer 6's
  output: ridged 3D noise with y sampled 2.8x slower, for the vertical fluting
  every weathered cliff reads by, plus a BEDDING term whose sheets lie nearly
  normal to y -- the one thing a heightfield cannot have at any price.
  `wall_crest_at` and `wall_lift` are the profile, factored out so the 2.5D
  and 3D halves cannot drift apart. `terrain_height` is untouched, so
  placement, the rivers, the navmesh and the spawn see v28's ring; what moves
  is what is MESHED.
- **THE FIRST VERSION DISPLACED THE DISTANCE AT WHICH THE PROFILE IS READ,
  AND THAT FOLDED THE FIELD.** It looked like the cheap way -- the surface
  stays `wall_lift`'s own output, so it is between the local ground and the
  crest BY CONSTRUCTION and no bound in the engine has to learn anything.
  What it does not bound is the GRADIENT. The density is `d = h(x,y,z) - y`,
  so `dd/dy = slope * dcut/dy - 1`, and the slope on this skirt is **12.6**:
  bedding of 6 m over a 55 m vertical period makes `|dcut/dy|` about 0.7, so
  `|dh/dy|` is about **9** -- the field stops falling with height and climbs
  again above the surface. **Rock over air over rock, whose undersides are
  lit by nothing**, which is how a player found it: large dark mottled
  regions with hard sawtooth edges on the face at dusk. I had proved the
  VALUE stayed between the ground and the crest and **never once checked the
  derivative** -- and in daylight I had read the same regions as ledge
  shadows in my own stills.
- **CARVING THE DENSITY IS THE SAME NOISE WITH A FACTOR OF 12.6 OF
  HEADROOM**: there the fold condition is `|grad cut| < 1` rather than
  `slope x |dcut/dy| < 1`, and the field's SIGN is never in doubt, so where
  the carve does win it is an honest overhang and not an inverted sheet. The
  loader refuses an amplitude over an EIGHTH of its own period, which is what
  keeps `|grad cut|` well under 1 on both terms.
- **AND THE CARVE CANNOT LEAVE DETACHED SHELLS, by arithmetic rather than by
  sampling.** With `q = grad x cut` the perturbation is `q (1 - |d| / 2q)`,
  which is smaller than `|d|` itself once `|d| > 2q/3` -- so every zero of
  the carved field lies within `2q/3` of a zero of the old one, and there is
  one surface, not a cave system hanging in the cliff.
- **A CUT, NEVER A BULGE**, and both halves of that were measured. A ridged
  field has a POSITIVE mean -- its ridges are its +1 and the deep cuts are
  rare -- so a two-sided relief pushed the whole face OUT by about a third of
  its amplitude, and wherever that reached the rim it stood shelves of
  PLATEAU over the cliff: grass, hanging halfway down a 284 m face, which is
  what the first version drew. Cutting into the nominal cone makes it the
  ENVELOPE instead, so no column is ever lifted higher than the 2.5D ring
  would lift it and every bound in the engine stays the crest.
- **THE PLATEAU IS PROTECTED BY A RIM BAND, and that is what keeps the ring
  CLOSED.** The carve is weighted by a smoothstep `kFaceRim` (4 m) either
  side of the rim, so the 255 m of dead level top is untouched: a band
  `2 x ((1 - taper) x half_width - kFaceRim)` = **247 m** wide keeps the FULL
  crest at every height. It HAS to be arithmetic, because validate's `wall
  closed` check samples `terrain_height` ON THE CENTRE LINE, so it cannot see
  the 3D face at all, and a notch through the ring is the one thing the ring
  must never have.
- **AND THE CUT IS CAPPED BY THE LIFT IT HAS TO WORK WITH.** Left alone, the
  natural scale of this relief is the taper's RUN -- 22.5 m, not the 284 m of
  height it carries -- so 15 m of it cut slots clean through to the meadow,
  and the terrain's ground-versus-rock split was right to draw them green. A
  gully now leaves `keep` of the distance to the foot; `wall_shape` is linear
  in d on the skirt, so it leaves exactly `keep` of the lift, anywhere on any
  seed's ring, and the loader refuses `keep <= taper`. **The green comb at
  the foot was the material being right about geometry that was wrong.**
- **`keep` IS 0.45 AND IT WAS SWEPT, not chosen.** At 0.22 the gullies ate
  far enough toward the foot to leave little shadowed hollows round the base
  -- real geometry, correctly lit (the A/Bs cleared both the heightfield GI
  and the near field, and cracks stayed 0), but they read as flat black blobs
  with hard silhouettes. Dark pixels along the foot of one view: **4089 at
  0.22, 1331 at 0.45, 342 at 0.65** -- and the FACE's own relief is
  indistinguishable between 0.22 and 0.45 and visibly flatter at 0.65. 0.45
  buys 3x the foot for nothing.
- **RADIAL METRES ARE THE HONEST UNIT on a near-vertical surface**: that is
  how far the face moves perpendicular to itself, which is what the
  silhouette and the shading follow. The same relief written as a height
  would be 12.6 times larger. So validate's `wall face` check measures the
  LOD agreement IN RADIUS -- march in along the radial at a fixed height,
  find where the density changes sign, compare that radius at each voxel
  against LOD 0's. **0.17 of a voxel against a limit of 1.00** over 4760
  probes, where the main height-domain check reads 0.65 and is blind to this
  surface; with the face off the same probe reads **0.11**, which is what
  says it is live.
- **THE RING HAS ITS OWN ROCK**, one more materials row the ENGINE reads out
  of `archetypes.json`'s `wall.material`, after the seabed's -- presentation,
  outside the golden hash, and the seabed's own pattern throughout
  (`world_gpu.cpp` fills the `g_arch` row set at `nbiomes + 1`,
  `scan_library.cpp` pushes the matching scan row, and
  `surface_nets.hlsl`'s `terrain_material` gives it weight slot
  `w_biome_count + 1`). The ring crosses whatever biomes it crosses and wore
  THEIR rock, which in the start tiers is a pale soil-coloured sandstone; a
  280 m cliff should not be made of the meadow it stands in, and no biome can
  be changed to say so without changing every cliff in it.
  - **ONLY ON THE SKIRT**, and that is the whole of why the share is shaped
    the way it is: 255 m of the ring's 300 m width is dead level plateau with
    the biome's own meadow on it, so the share crosses from 0 to 1 over the
    RIM -- `wall_face_carve`'s own weight, for its own reason -- and runs
    `kWallScree` (7 m) PAST the foot, where the terrain's slope rule picks
    the GROUND half: scree at the bottom of the cliff, and on its ledges. So
    the row carries a gravel as well as a rock (Gravel040 and Rock060).
  - **TWELVE SLOTS AND NO MORE.** The weights ride in a `uint3`, one byte a
    slot, so with the seabed and the ring there is room for ten biomes
    exactly. `world_gpu.cpp` REFUSES a bigger table rather than wrapping the
    ring onto a biome's slot.
  - **It was 2.5 hours of debugging a STALE BINARY.** The first build after
    the material landed returned exit 1 and I read it as a compile error from
    the filtered output; it was the GOLDEN GATE, red because the density
    carve had moved the hashes and they were not re-blessed -- and the gate
    aborts the build before the engine links. So the shader was live and the
    binary was not, which reads exactly like "the feature does nothing":
    a probe colour of pure blue in the data changed nothing at all. **Clear
    the gate before debugging anything else**, and treat `build.bat` exit 1
    as "nothing you built is new" until you have read which step failed.
- **Measured**: 200 seeds PASS with the ring's closure, spawn, trees, rocks,
  forage, sites and caves unmoved; cracks 0; flight holes 0 at every LOD;
  CPU/GPU parity on the face **6.9 mm of density against a control of 7.1 mm**
  at the same chunk with the face off -- the carve costs parity nothing,
  where the height formulation cost 21 mm. **Cost**: walking the shipping
  world **7.53 ms against 7.52** with the face off, which is null because the
  start is 1.4 km from the ring and the radial reject is a subtract and a
  compare; flying over the ring, where it does run, median **3.73 against
  3.74 ms** for 0.2% more triangles. Throughput 462 ns/sample. The
  `volumetrics` reading moves and that IS the feature -- it counts air under
  the 2.5D height, and every gully the face cuts is exactly that: subsurface
  cave air 0.01% -> 0.17%, columns that overhang 2.4% -> 2.6%.
- **The numbers are `wall.face` in archetypes.json** (`relief_m`, `period_m`,
  `stretch`, `keep`, `octaves`, `strata_m`, `strata_period_m`, `strata_tilt`)
  and 0 relief is v28's bare cone, bit for bit. **A/Bs**: `validate
  --no-wall-face`, and `BIOMES_L0="wall_face=0"` for the engine and the
  viewer. There is no A/B for the material: it is a row in the table.
- **TUNE IT THROUGH THE `face` BLOCK, NOT BY KEY NAME.** A sweep script that
  replaced the file's first `"octaves"` took layer 4's `detail.octaves` from
  3 to 5 and every shot after it was of a different world, with nothing
  saying so. `archetypes.json` has many keys by those names; anchor inside
  the block. **And never open the file for writing in the same expression
  that computes what to write** -- `open(p, "w")` truncates first, so a
  helper that raised while computing left archetypes.json EMPTY. Build the
  text, write a temp, rename.
- **THE DARK CLIFF WAS TWO FAULTS, and only one was the geometry.** With the
  fold fixed, the dusk still still read 46,879 dark pixels; `--no-hfgi` took
  it to 9 and `--no-near-field` changed nothing, which named the heightfield
  GI exactly. Its covered branch read `if (dh < -4.0f) k = 0.0f;` -- "more
  than 4 m under the top surface is a tunnel" -- and **on a 12.6:1 face a
  point need recede only 0.32 m horizontally to sit 4 m under its own
  column**, so every gully was classified as a sealed chamber and given zero
  sky. The near field would normally answer for a real tunnel, but its volume
  is 64 m tall and the wall is 284. The branch now asks for a STEEP way out
  (`hq < world.y - rad`, 45 degrees) instead of a deep one, and the depth
  rule is gone: **11 dark pixels**, matching the `--no-hfgi` control of 9,
  with `--leak-test`'s sealed chamber still 0.001014 nits and the dug tunnels
  still at the exposure floor.
- **Not done**: see gaps.md -- no talus at the foot, so the cliff still meets
  the grass along a clean line; the plan-scale form is bounded by the taper's
  22.5 m, so the ring cannot have a 100 m promontory; a few shadowed hollows
  remain at the foot at `keep` 0.45; and `claimed_distance` still tests the
  NOMINAL ring radius where `wall_near` tests the wandered one.

**v30 PUTS TALUS AT THE RING'S FOOT, and it is a HEIGHTFIELD term rather
than a carve.** v29 gave the ring a craggy 3D face and left it meeting the
grass along a clean line; every real cliff meets its ground in a cone of its
own debris. A pile is SINGLE-VALUED -- that is what a pile is -- so putting
it in the height hands it to everything for nothing: physics, the navmesh,
`real_ground`, the terrain's own ground-versus-rock slope rule, and the
residency band, which samples `terrain_height` and so already carries the
apron in its margin where v29's face had to be told about separately. It is
also the only part of the talus that survives past the rocks' ~700 m
streaming reach, and the ring is seen from kilometres: the far forest shell's
own argument, applied to rubble.

- **THE JOIN IS A `max()`**, and that is what makes it safe: continuous, it
  cannot lower the ground, and it cannot open a notch in the ring -- which no
  additive apron could promise. The skirt climbs at `crest / (taper x
  half_width)`, about 12.6 m per metre, so it overtakes an 18 m apron within
  **1.4 m** of `half_width`, and the break of slope where the two cross IS
  the junction, with nothing having to place it.
- **THE PROFILE IS CONCAVE**, which is what a debris cone is: steepest at the
  cliff, where the fall delivers material, easing to the toe, where it has
  run out of energy. `H(s) = rise x (curve s^2 + (1 - curve) s)` with s = 1 at
  the foot, so the gradients are **DERIVED** -- 0.71 at the foot and 0.15 at
  the toe at 18 m over 42 m -- and the loader refuses a foot gradient over
  `kTalusMaxSlope`, because the apron exists to be the RAMP to the cliff foot
  and one the character cannot climb is a second wall in front of the first.
- **EVERY OCTAVE OF AN fbm ADDS THE SAME GRADIENT**, and that is what sized
  the modulation. The cone is scaled by the FACE's own noise at the column's
  ground height -- thick under a gully, thin under a buttress, which is
  coalescing cones and is what makes the apron read as this cliff's debris
  rather than a ring stuck round it. But in an fbm of gain 0.5 and lacunarity
  2 each octave halves its amplitude AND its period, so each contributes
  equally to the slope; and the modulation scales the cone's RUN, which moves
  the toe and swings the whole profile. Measured, the apron's added gradient
  is a clean **0.71 + 1.42 x vary** at the face's five octaves (0.85 / 0.99 /
  1.14 / 1.42 at vary 0.1 / 0.2 / 0.3 / 0.5). **Two octaves at twice the
  period halve it** to 0.71 + 0.71 x vary and take the apron's outward climb
  from 0.458 m to **0.000**; `vary` 0.35 lands at **0.96** against the 1.00
  limit, and a cone 240 m across is the scale real debris cones coalesce at
  anyway.
- **AND THE CLIFF'S OWN DEBRIS IS NOT CARVED.** Running v29's face cut down
  through the apron undercut it -- a row of shadowed alcoves the length of the
  junction, **28,129 dark pixels** at the foot of one view against 8,178 with
  the face off. The cut now fades out at the highest the apron can reach in
  that column and back in over `kFaceFoot` above it: **11,418**. It uses the
  UNMODULATED maximum so it costs two compares rather than a second fbm, and
  gating a little high only means the lowest metres of a cliff above a small
  cone keep less relief, where nothing can see past the rubble anyway.
- **THE RING'S CLAIM IS THE APRON'S LARGEST REACH**, and that is a
  correctness bound rather than a taste: `wall_apply` runs AFTER the site
  stamps and the flat sites, so anything stamped under the apron has the
  apron added on top of it. At half that width a site pad that had been level
  to 0.000 m came out **2.938 m** out of level, and a sliver of new dry land
  appeared outside every biome cell's reach.
- **THAT FORCED A STANDING GAP CLOSED.** `claimed_distance` -- the predicate
  nine callers go through -- tested a CIRCLE at the nominal radius while
  `wall_near` has used the wandered one since v27, so the two disagreed by up
  to 60 m in both directions. Widening a claim already that far out cost the
  sites layer real candidate ground. It follows `wall_ring_radius` now, with
  the cheap nominal circle still the reject, so the fbm is never paid away
  from the ring. The ground the apron does take is still real:
  `drowned_temple` places 3 or 4 sites out of ten surviving candidates and
  came up short on 3 seeds in 200, so its wetland threshold goes 0.30 ->
  0.15 -- which widens the pool it chooses from and leaves its count, its
  share on the home landmass and its distance on foot unmoved (3.5 / 1.3 /
  6.3 km).
- **THE BLOCKS ARE A ROCK KIND BOUND TO THE RING**, exactly the shape
  `shrine_stone` and `tin_bed` are bound to a site: same candidate grid, same
  `rock_id`, exempt from the ring's own claim, and skipping the rock patch
  noise, which exists to clump loose rock into fields and leave a biome bare
  -- an apron is already clumped, by the cliff. Its density is the ROW's
  (`wall_density`) rather than a per-biome one, because the ring crosses
  every biome and rubble under a cliff does not care which; validate's `rocks`
  check exempts such a kind from the grows-where-configured rule for the same
  reason and asserts only that it grows. Size is graded from `wall_grade` at
  the foot to 1 at the toe: **big blocks roll further**, which is what sorts a
  real talus slope. It draws with the existing `boulder` form.
- **Measured**: 200 seeds PASS with the ring's closure, spawn, trees, forage,
  sites, caves and LOD agreement (0.65) unmoved; the new `wall talus` check
  reads **22.9 m** of apron at worst, no added gradient over **0.96** against
  a 1.00 limit, no outward climb, and LOD agreement on the apron itself.
  **86 static rock bodies within the 40 m prop radius** against the terrain's
  own 133; the **navmesh on the apron covers 96.8%** of walkable dry ground
  over 55 tiles with none failed, so the talus does NOT wall the ring off from
  creatures; cracks 0; flight holes 0; flying over the ring **3.75 ms against
  3.76** with the apron off, and the terrain's own triangles slightly FEWER
  with it (2.298 M against 2.307 M -- the apron smooths the foot); walking the
  apron 6.97 ms with 1,865 rocks resident; throughput 462 ns/sample.
- **The numbers are `wall.talus` in archetypes.json** (`rise_m`, `run_m`,
  `curve`, `vary`) and the blocks are the `talus_block` row in `rocks.kinds`
  (`on_wall`, `wall_density`, `wall_grade`). **A/Bs**: `validate --no-talus`,
  and `BIOMES_L0="wall_talus=0"` for the engine and the viewer.
- **`--walk-from x z` and `--nav-from x z` are new**, and they exist because
  every other mode can be aimed at a place and these two could not: a walk and
  the nav report both started at the spawn, so nothing that happens 1.4 km
  away -- the ring, its apron, a far biome -- could be walked over, collided
  with or pathed on at all. `--nav-from` aims the report by moving `g_spawn`,
  which is what the mode's dozen references all mean.
- **THE APRON IS DELIBERATELY SMALL.** Real talus runs a third to a half of
  the cliff's height and this is a twelfth of it, which is a DECISION and not
  a budget: too little debris at a cliff's foot reads as a thing that was PUT
  there rather than one that weathered into being, and as one that has stood
  a long time without shedding much. The ring is artificial, and the apron is
  the quietest way the ground says so.
- **Not done**: see gaps.md -- the blocks are the plain `boulder` mesh
  rather than the slabbier, deeper-cut shape a shattered cliff drops; and at
  a few hundred metres the apron reads as a smooth gravel ramp, because the
  blocks are sub-pixel there and only the material carries it.

**v18 moved the world, and this file's coordinates with it.** Layer 0 became
an archipelago (below), so every position, `--cam` line, snapshot and
measured view in this file that predates v18 -- the badlands hillside, the
spawn tunnels at (-96, -440), the densest wood -- was taken on v17's world
and now lands somewhere else, often in the sea. The measurements stand as
records of what was found; re-find a view before reusing it (`--pick`,
`validate --tree-sites`, the viewer's inspector).

**Layer 0** ("land as a lottery with fences", docs/worldgen-design.md)
ships in part since v18: no centre floor, a 7 km regime field (0.028 mask
per std) and a fine 1564 m continent noise weighted 0.63 - 0.34 x regime,
chosen by eye in the viewer -- 34 landmasses a seed, the spawn's holding
22% of the land, 29.4% land, 2.8 flat sites (rare on purpose: building
sites are meant to be dug). Since v38 the regime takes ADR-021's radial bias
(+1.5 std at the centre, -1.0 through the middle rings, none on the rim):
39.8 landmasses, the spawn's holding 31%. The land fraction is a share of
the LAND's disc (`land_radius`), not the 12 km disc. The per-seed draws, the
shelf and the knee are still prototype, off by default. `view.exe` has a slider for each part
("Layer 0 prototype..."); `validate` takes a flag for each and prints the
readings under `islandness` (reach on foot, biomes on foot, shelf area,
knee, draws); the engine builds a variant from
`BIOMES_L0="centre_floor=0,regime_amp=0.1,shelf_width=0.06,knee=1,..."`.
One parser, `worldgen::apply_param_spec`, reads that string for the engine
and the viewer (which starts from it if it is set); the viewer's Copy
command writes it. Feature sizes are `*_feat` in metres.

**ADR-015 phase 1's A/Bs**, each turning one decision off on its own,
which is how the inverted world was measured a piece at a time:
`validate --no-invert` (the old danger field, bit for bit),
`--no-wall` (no radius solved, no crest, `wall_apply` inert and every
`wall_near` false), `--dome <k>`, `--centre-radius <k>`, `--r-land <k>`.
The engine and the viewer reach the same four through `BIOMES_L0`
(`danger_invert`, `dome_amp`, `centre_radius`, `r_land`). **v27 adds two
more**, deliberately separate because the ring moved inward AND the start
moved outward and one switch could not say which bought the walk:
`validate --no-wall-noise`, or `BIOMES_L0="wall_noise=0"` (the shore
march's `--no-shore-spawn` went with the march in v36). **v29 adds one more**, separate
again because the ring's 3D FACE is a different layer from its plan and its
top: `validate --no-wall-face`, or `BIOMES_L0="wall_face=0"`. **v30 adds the
last**, separate for the same reason -- the apron at the foot is a
heightfield where the face is a carve: `validate --no-talus`, or
`BIOMES_L0="wall_talus=0"`.

`validate.exe`, `view.exe` and `engine.exe` all read data by paths relative to
the repository root, so run them from there. `engine.exe --shot <path>` renders
one frame at a fixed camera and writes a BMP without opening a window.
Every mode renders at 1280 x 720 unless given `--res W H` (borderless, so
2560 x 1440 fits a 1440p screen exactly); measure costs at the resolution
that will be played -- per-pixel passes scale 4x from 720p to 1440p.

**THE TEST LIST is `engine/test_list.h`** (docs/fastertests.md), and the one way a test is found:
a row's name, sections, function, how much of the game is up when it runs (`needs`) and its CLOCK.
`Fixed` steps by simulated time and does not wait for the display; every other is `Wall`. Names
match whole, and of two on one command line the first ROW runs.
- **A test is a function in an `.inl` beside its feature** (`engine/player/bow_test.inl`,
  `engine/trees/fell_test.inl`, `engine/build/build_test.inl`; the stills are `engine/render/shot.inl`),
  included by `main.cpp`, which holds none. It takes a `TestRun`: the window, the command line and
  what `WinMain` read out of it. A new one is that file, its name in the header's declarations and a
  row; `over<run_x>` for one that leaves shutting down to its caller. What several share is
  `engine/test_helpers.inl`.
- `--only <section>[,<section>]` runs part of one, and an unknown section fails: **`--join-test 0
  --only plays`** is a minute and a half where the whole is eleven (door, plays, fights, company,
  sails, logs, story, forages, returns). A new section puts its own starting point there when the
  ones before it are left out (`script_part`).

The engine's headless modes all write a text file under `build/` and exit:
`--profile-log <s>` (the WINDOW LOOP itself, with the F2 panel open: <s>
seconds in it writes `build/profile.txt` -- the CPU's sections and every GPU
pass -- and `build/profile.bmp` with the panel over the frame, and closes;
`BIOMES_NO_VSYNC=1` beside it measures the frame instead of the display; see
"The frame profile (F2)"), `--shot`, `--flight <s>`, `--walk <s>`, `--overhang`, `--dig`, `--dig-save`,
`--dig-verify`, `--dig-stress`, `--check-dialect`, `--probe-field`,
`--band-report`, `--sea-report`, `--swim`, `--dig-water`, `--blend-report`, `--tab-test`,
`--shot ... --emitter-cycle` (a lamp placed into the loaded build, the surface cache settled, the lamp taken away and settled again: what a removal leaves behind, counted inside the lamp's own footprint),
`--env-probe` (the particle substrate as C++ against HLSL, on its own bare device: no window, no world; see `engine/particles/`),
`--particle-test` (the particle table's rules, on a table it writes itself, and the light groups' arithmetic against the CPU's own mean over the pool),
`--shot ... --ambient-test` (layer C: four captures from two places, the mote masks compared by WHERE they line up),
`--shot ... --particle-burst` (the particle draw AND the light a kind casts, a pass at a time: bursts flown by the still's own frames, against the same scene with the group light off, then the additive pass, then the layer),
`--shot ... --translucent-test` (ADR-013's translucent layer: four subjects in one frame, the sort read back as a LIST, the six-way bake's arithmetic and the shadow one element casts on another),
`--smoke-test` (ADR-014 phase 1: a campfire's plume, asserted on the elements' own POSITIONS -- a pixel count cannot see smoke),
`--skills-test` (ADR-019: the curve, effects, perks, death, a save and the refusals, on a table it writes itself and the shipping one; no device),
`--audio-test` (ADR-020: the event table's refusals, the mix READ BACK with no audio device -- panning, distance, cooldown, voice cap, buses, the pause duck -- an event's `db` reaching stealth, and every shipping file decoding; see "Sound"),
`--bush-test` (the undergrowth: where it grows, and a bush broken through the window's own swing; see The undergrowth),
`--move-sheet [id]` (ADR-030: a move's stills and numbers),
`--commit-test` (ADR-031: a swing nobody can get out of),
`--dodge-test` (ADR-032),
`--poise-test` (ADR-033: poise and stagger on both sides),
`--request-test` (ADR-036: what a player asks of the host -- strike, dig, build, pick up, a fire -- through memory, at 150 ms and 2% loss, and at 25%),
`--throw-test` (ADR-027: a torch thrown, landing where its arc said, its light, a blow, a save, the sea),
`--dive-test` (ADR-015 phase 7: the tin bed nearest the spawn dived to with and without the Gift, through the real physics; see Mining),
`--raft-test` (ADR-023: the raft from its row to a strait near the spawn crossed by an autopilot on the tiller and the ladder; see The raft),
`--craft-test` (recipes, discovery and the journal, on a table it writes itself and then on the shipping one; no device at all -- it exits before the renderer is built),
`--reload-test` (ADR-015 phase 0: the F12 reload driven through `reload_data` itself -- live state carried across a table whose indices all moved, and a table that will not load refused with the old one still running),
`--hair-test [phys|look|cost]` (ADR-029: the hair's guides read back and measured; stills `build/hair_*.bmp`, `--hair-only <word>` for some of them; GPU time at `--res`. Each writes `build/hair_test_<part>.txt`, so parts can run side by side -- not `cost`),
`--session-test` (the main menu's session: the version gate, entering a world in place, the grave and the bed, the atomic save, and two more processes it starts itself -- `--session-carry 2` back into the same world, `--session-carry 3` the character into a new world of another seed; saves under `build/session_test/`; see "Saves and progression"),
`--progress-test` (ADR-015 phase 5: `sites.json`, the world state, every progression verb and event through E and the swing, and the save split -- a character carried from one world into another, in this process and then on the NEXT SEED in a second process it starts itself, `--progress-carry`; saves and its F8 snapshot under `build/progress_test/` -- it used to write `progress_test_w` and `last.txt` into the player's own `build/saves`, so Continue opened the test's world, a player built in it, and the next run saved over the building; see "Saves and progression"),
`--build-stress [n]` (a BIG build -- rooms by the hundred -- for what the surface cache's bake and its BVH cost when a player has built something nobody designed a test around),
`--build-test` (the construction layer, **on ground it DIGS ITSELF**: `level_pad` cuts each group of subjects a pad -- the lowest ground over its own footprint, spheres of 6 m on a 2 m grid so the residue between two is 3.5 cm, then 240 frames so the cut reaches the mesher and physics -- because the old rule took the flattest of 24 points on one 9 m ring HOWEVER BAD, which at v28's spawn was 0.73 m over 5 m and made the mode a weathervane for wherever the start landed (5 failures, then 2, then 5 with a different set, over three world moves in one session). Seed 0 went 5 -> 1, seed 1 to 0, seed 7 4 -> 2, and `BIOMES_BUILD_PAD=0` is the A/B. Two things came with it: every `wg.height` in the mode became the EDIT STORE's ground, since the generated 2.5D height goes on answering with the hillside that was cut away -- a terrain ray landed 3.09 m from where it was aimed and a run of walls on a dead level pad 'failed' to climb the 0.86 m the generated hill still claimed; and the weather is pinned, as the clouds and the wall's mist already were. **The first wall's facing was never broken**: it compared a piece's horizontal `face` against the 3D aim of a player looking DOWN at the ground 3 m ahead, which caps the dot at cos(24 deg) = 0.912 against a bound of 0.9 -- so it was measuring the camera's pitch, and read 0.883, 0.887 and 0.865 on three worlds while the facing was right in all three. By HEADING it is 1.000, and the bound is half the wheel's own 22.5 degree snap. Also: a workbench through the window's own path, a hut, one body per cell, a character walked at a wall, what placement refuses, snapping, a save, the VOXELISATION every phase 3 consumer rests on, the grass a floor bares, -- section 21 -- the TIGHT builds a room does not exercise, asserted on ambient measured in nits, -- section 24 -- the occluder tag every row derives, against a calibration table it writes itself, -- section 25 -- the SURFACE CACHE's allocation, its caps counted out of pieces.json, and the picture it does not move, and -- section 26 -- its TRACE: the queue drains, a room's inside darkens while the outside of the same wall does not, and nothing shimmers, and -- section 30 -- the BVH every ray goes through, against a brute force scan over the same boxes),
`--mob-test` (creatures: spawning, freezing, saving, thawing; see Creatures and stealth),
`--nav-report` (the navmesh round the spawn: tiles, coverage, trunks, paths, a swim, a log, a dig, a hut walked round and into, and a map),
`--move-test` (creatures walking, running, swimming, handed from the mesh to physics, frozen mid-walk, and one walked ROUND a hut),
`--satyr-test` (the satyr's script: heard, unheard, seen, chased, stared, lost, by moonlight and torchlight),
`--combat-test` (blows both ways: a windup that lands or is stepped out of, the player's axe, a death),
`--wildlife-test` (ADR-017: sheep fleeing, a herd's alarm, a goat ignoring the player at 15 m and butting them at 4, fighting a satyr, a knife's sneak attack, loot from a creature's kill),
`--clock-jump` (with `--shot`: the light under the ground after the clock
jumps or runs, `build/time_jump.txt`; see The near field),
`--sky-report` (CPU only, no device: the atmosphere against clear-sky
references), `--pose-sheet` (the character in nineteen fixed poses from fixed
cameras -- idle, walk, jog, sprint, jump, swim, torch, the axe, crouch, and towards and away from the sun -- `build/pose_*.bmp` and `pose_sheet.txt`; `--pose-only a,b` those alone, `--pose-hours 18,19.5` each at each hour in one process, `--pose-at x z` somewhere other than the spawn, `--pose-run` with the clock RUN between them: the first still after a clock jump keeps the old hour's bounce), `--shot ... --gpu-profile [frames]` (per-pass GPU times,
pipeline statistics and the trees' overdraw, `<shot>.gpu.txt`; see Trees),
`--leak-test`
(ADR-004 L6: a sealed chamber, unlit and torch-lit, the heightfield GI against
the bare fallback -- and ADR-009 phase 3's sealed HUT on the surface, a 12 m
sealed HALL metered from its middle and from one end, and that same hall with
a storey built on top of it, each against itself with `--no-build-gi`;
docs/adr-012's acceptance test, and since 2026-12-04 the darkness passes
in all four -- the hut's verdict is held RED by the LAMP alone, whose
light phase 3 puts back. `BIOMES_LEAK_DECK=<m>` lifts the whole hut clear
of the ground, eye and all: the deck is laid at ONE height and the ground
under a 4 m footprint is not flat, so terrain stands through it and is lit
as open meadow (ADR-012 decision 4), which is worth ~11% of what the room
reads. **It had been FORCING the mist back on** after its cave
configurations, so `--no-fog` was silently ignored for the whole hut and
hall section -- three A/Bs in a row read identical to four figures and
nearly cleared the term that turned out to be the leak. A mode that
configures the renderer must put back what the COMMAND LINE asked for, not
a constant),
`--lights-report` (ADR-004 L3: local lights at night, six
configurations timed), `--fell` (with `--fell-save` / `--fell-verify`), `--fell-chain`, `--dig-settle`,
`--crater-test [diameter] [depth]` (ADR-015's breach: Zeus' bolt, the blast and the crater, every stage timed; see Digging),
`--boss-test` (ADR-015 phase 6, the tier-1 loop end to end: the tablet, the summon, the Gift in radius and not outside it, the breach bored once; see Saves and progression),
`--guide-test` (ADR-022 phase 1: dialogue.json's refusals, player state through a save, rocks.nearest against a brute-force scan, and the hermit through E -- the rebuke, a conversation walked away from, the copper marked, `again`, the axe refused; see Talking),
`--smith-test` (ADR-028: the smith's quest end to end -- the lock, the stranger's memory, the camp chosen and put up, the cage, the furnace; stills `build/smith_*.bmp`),
`--map-test` (ADR-016: the map's paint, its orientation and a still of it; see The map) and
`--survival-test` (the player's rules -- breath and capabilities in A1c -- the forage layer, and B6, a copper node mined through the window's swing, and B7, the pick digging the ground to its depth limit; see Survival and Mining).
Every mode takes `--seed <n>` (which world; 0 by default, and every view
measured in this file is seed 0), `--character male|female` (which pack; male by default) and
`--time <hours>` (ADR-004 L2: 14 by default, which is the
pre-L2 sun), the weather's `--sea-state <0..1>`, `--wind <m/s>`,
`--wind-dir <deg>` and `--swell <m>` (automatic weather otherwise), `--torch` (carry one), `--give <item> [count]` (repeatable: put something in the bag as if it had been picked up, so it teaches its recipes and raises its toast -- what a still of the crafting panel needs), `--no-light-shadows`, `--no-fog` and
`--fog-density <k>` (a multiplier on the authored mist, 0.5 by default since 2026-12-22; it scales the height fog too), `--no-far-shadow`, `--no-pom`,
`--aniso <1|2|4|8|16>` (the scans' filtering), `--no-terrain-prepass`, `--no-rocks`, `--no-drops`, `--no-build`, `--no-build-gi` (a building's
own half of the lighting, leaving it drawn), `--no-build-lightmap` (the
SURFACE CACHE, leaving the pieces drawn), `--no-build-trace` (its phase 1
TRACE, leaving the atlas read and holding the flat value) and
`--build-lightmap <k>` (what an untraced texel holds; 1 is open ground),
`--build-enclosure <k>`
(what a sealed room keeps of the open sky), `--no-build-emit` and
`--build-emit <k>` (the light an emissive piece puts into its room,
leaving the piece glowing) and `--free-build` (infinite
materials, for build testing: see Building), `--no-particle-lights` (the light a
particle kind casts, leaving the particles drawn), `--no-hair` (strand hair, ADR-029: the sculpted hair instead), `--no-ambient` (layer
C's fields), `--no-smoke` (ADR-014's plume off a fire, leaving the flames
and sparks), `--no-translucent` (ADR-013's whole soft-alpha pass),
`--no-translucent-sort`, `--no-sixway`, `--no-group-shadow` and
`--no-emit-light` (its four terms, one at a time: the sort, the six-way
bake, the shadow one element casts on another, and the FIRE under the
plume),
`--no-audio` (the window opens no audio device; the event table still loads, since stealth reads it),
`--no-wall-mist` (v27's mist on the ring's crest, which `--build-test` holds
off for every section because it drifts on the weather's clock),
`--no-forest-shell`, `--no-clouds`, `--no-rain`, `--rain <0..1>`, `--wet <0..1>`,
`--no-lightning`, `--no-height-fog` and `--height-fog <k>` (scales the
exploration fog, on by default, and turns it on); `--shot` also
takes `--lights <n>` (campfires round the camera), `--put <piece> x z
[yaw deg [y]]` (a piece built on the edited ground there -- or at height y -- its light lit with
it; repeatable), `--burn` (the fires burn in the still: sparks and flames
thrown every captured frame at 1/30 s over 45 frames -- a capture runs no
emitters otherwise), `--lightning <dist m>
<bearing deg> [1]` (a strike for the still, at the peak of its first stroke,
the bearing from the camera's forward; 1 in the cloud) and `--ground` (the
`--cam` x and z at eye height on the ground). `--flight` also takes `--settle`, `--holes` and
`--flight-speed <m/s>` and `--flight-from x y z`; `--walk` takes
`--walk-from x z` and `--nav-report` takes `--nav-from x z`, so a walk and a
navmesh can be measured somewhere other than the spawn; `--shot` takes
`--slot-report` and `--shake <frames> [raw]` (a still camera through that
many frames with the clock running, then `raw` consecutive raw frames, 8
by default and up to 256, `build/shake_000.bmp` onward, to measure whether
the image moves -- and EIGHT CANNOT SEE A PERIOD, which is what the second
number is for); every mode takes `--mesh-debug 1|2|3|4|5` (curtain, creases, the shading
normal against the triangle's, the vertex normal against it, how the near
field answered: green its eight probes, blue the 27-probe fallback, RED
walled off, yellow probes seen but dark, grey it knows nothing) and
the streaming A/B switches `--no-lod-align`, `--no-ring-hysteresis`,
`--no-lod-hold`, `--no-prioritise`, `--adaptive-budget` and
`--lod-fade <frames>`, and the tree switches `--tree-distance <m>`,
`--tree-debug 1|2|3|4` (tint by level; only LOD 0 / LOD 1 / impostors),
`--tree-lod0 <m>`, `--no-trees`, `--no-shadows`, `--no-foliage`,
`--foliage-debug 1`, and the post chain's `--no-taa`, `--no-ao`,
`--no-contact`, `--no-post` and `--post-debug 1|2|4|5` (AO alone, contact
shadows alone, how each puddle pixel found its reflection, the clouds' shadow on the key light), and exposure's `--ev-comp <stops>`, `--ev100 <v>` (fixed,
no meter), `--tonemap 0|1|2` (raw pre-L1 path / AgX / fitted ACES),
`--agx-sat` and `--agx-power`. `--shot` also takes `--ui "<lua>"`: bring up the UI, run the code
(`menu.open()`, `menu.show_screen('options')`, `tuning.toggle();
tuning.select('Fog')`, `engine.set('time', 19)`) and draw the UI into the
still -- without it a shot holds no UI. `--sea-shot` only PLACES the camera: pair it with `--shot`,
or it falls through to the window loop with no window and never exits. `--walk` takes `--uncapped` to time frames at ground
level, where the grass is, and `--cam-dist <m>` (the third-person camera's
distance, 0 for first person). It is a GUI subsystem binary, so a shell does not wait
on it: run it with `Start-Process -Wait` or the file you read will be the
last run's.

## Invariants — breaking one of these is a bug, not a tradeoff

1. `worldgen/` imports nothing from `tools/` or `engine/`.
2. The field function is ORDINARY C++ that also compiles as HLSL behind
   `worldgen/shaders/field_types.h`. Every function carries `WG_FN` — `inline`
   in C++, empty in HLSL — because more than one translation unit includes
   these headers. Structs are fine and preferred over long scalar argument
   lists. Only the builtins declared in `field_types.h`, which invariant 9
   explains. Kernel code (`surface_nets`, anything with workgroup memory,
   atomics or barriers) stays hand-written per backend: it never needs CPU
   evaluation, so it gains nothing from being shared.
   There is no WGSL and no generator. That was ADR-001's one bet, taken given
   a browser prototype; `docs/adr-002-*` retires it along with the prototype.
   ADR-001's other decisions stand, including why a GPU can never anchor a
   golden hash.
3. Noise is an analytic integer hash. Never a permutation texture — those are
   not bit-reproducible across our two backends.
4. Per-feature seeds: `hash64(world_seed ^ FEATURE_ID)`. Never thread one RNG
   through the layers in order.
5. Base terrain is never stored. The edit store holds player edits only, as
   ABSOLUTE density + material, never as deltas against the base function.
6. World coordinates are centred on the origin: ±R, never 0..2R.
7. No biome names in shader or engine code. The generator reads
   `archetypes.json` and knows nothing about meaning.
8. Never compile the field function with fast-math. FMA contraction breaks
   CPU/GPU parity. The C++ build (`/fp:precise`, `-ffp-contract=off`) is the
   determinism authority: golden hashes come from it, and CPU-to-GPU agreement
   is a TOLERANCE comparison, never a hash. Shader languages permit
   reassociation and fusion at the implementation's discretion — WGSL §15.7.5
   says so outright, and HLSL needs per-expression `precise` to pin anything —
   so an exact check against a GPU is impossible whichever backend ships.
9. EVERYTHING THAT FEEDS THE GOLDEN HASH uses only `+ - * /`, `sqrt`, `floor`
   and comparisons — the field function AND the layer-2 scatter AND layer 3.
   No `pow`, `exp`, `log`, `sin`, `cos` or `atan`: libm is not exactly
   specified and glibc disagrees with the MSVC CRT by an ULP.
   It is not a theoretical worry. `cos`/`sin` in the cell scatter moved cell
   positions by an ULP, which was far too little to change which cell is
   nearest but enough to perturb the layer-4 blend weights, which moved a
   height across a quantum, which moved a river. Three golden seeds in eight,
   and versions 1 and 2 had passed CI *by luck* because the heights happened
   not to straddle a quantum. Only the two-OS matrix ever catches this.
   For directions use rejection sampling normalised with `sqrt`; for shape
   curves use a rational like `flatness_curve` in `worldgen/shaders/field.h`.
   Metrics that never reach the hash (the slope check's `atan`) are exempt.

## Gotchas that have bitten us

- Radial quantities are defined on normalised AREA (r²), not normalised radius.
  Disc area grows as r², so equal-width rings are not equal-area rings
  (`r_k = R * sqrt(k/N)`). Using radius silently skews every biome quota.
- Octave count must fall with voxel size, at the Nyquist limit, with the last
  surviving octave faded rather than cut. Otherwise LOD levels disagree and
  terrain visibly morphs as you approach it.
- Blend heights across biome boundaries, never noise parameters. Interpolating
  octave counts and lacunarity produces mush exactly where the player is looking.
- Changing any generator parameter changes the world. If golden hashes move,
  either revert or bump `generator_version` — saves store edits anchored to the
  base terrain, and a silent change corrupts them.
- A D3D12 buffer bound through a ROOT UAV must be created with
  `ALLOW_UNORDERED_ACCESS`. Root descriptors are not bounds checked and the
  debug layer is not installed on this machine, so the whole of M1's world
  upload missing that one flag showed up as `DXGI_ERROR_DEVICE_HUNG` —
  indistinguishable from an infinite loop in the field function, which is
  where two hours went. A flat-constant shader hanging too is what separates
  the two: that rules out the field and leaves the binding.
  **THERE IS AN INSTRUMENT FOR THIS NOW** (`engine/render/dred.h`,
  2026-12-06), because the guess above was still the only method a player's
  frozen session could be met with. **DRED** — Device Removed Extended Data
  — is turned on before `D3D12CreateDevice` and is NOT behind `--debuglayer`:
  it is part of the core runtime where the validation layer is an optional
  SDK component that is not installed here, so `--debuglayer` prints nothing
  and this works. On a lost device it writes `build/device_removed.txt`: the
  reason, which call noticed, and the GPU's own **auto-breadcrumbs** — the
  operations each command list had actually COMPLETED, with the one it
  stopped on marked, which the frame's pass order turns into a pass name.
  A page fault also names the allocation, which is why `name_object` exists.
  **AND THE FENCE WAITS ARE NO LONGER `INFINITE`**, which is what made a TDR
  present as a freeze rather than as an error: the driver resets, the fence
  is never signalled, and the app waits for a GPU that will never answer.
  `wait_fence` checks the device every two seconds (the driver's own watchdog
  interval) and keeps waiting only while it is still there; `Present`'s
  HRESULT is checked, where it had been thrown away. The window puts up a box
  and quits instead of hanging.
  `BIOMES_FAKE_DEVICE_LOSS=<frame>` takes the device away on purpose
  (`ID3D12Device5::RemoveDevice`) so the detection, the dump and the exit can
  be exercised without hanging a real GPU — and a clean software removal
  leaves no unfinished command list, so the report says which of the three
  silences it is rather than guessing. Two limits on that switch, both
  found by using it: it does NOT reach the CAPTURE path (set to frame 5, a
  `--shot` still completes and writes its BMP), and it cannot produce a
  breadcrumb walk at all.
  **THE WALK HAS NOW RUN ON REAL DATA** (2026-12-06, the campfire hang
  below): `build/device_removed.txt` named `DXGI_ERROR_DEVICE_HUNG` and
  the Dispatch it stopped on, 22 of 624 ops. **What it did NOT give is a
  PASS NAME** — `<no marker before this point>`, because `cs_lm_trace`
  runs in a stretch with no `dred_marker` in it, so the walk narrowed the
  frame and the bisection named the pass. A marker belongs before every
  dispatch-heavy pass, not only at the frame's phase boundaries.
  **And an HRESULT on a LIVE device should ask whether the device is the
  reason** (`Renderer::check_hr`): `hr_text` alone says which call failed,
  and mid-session that is usually the wrong half — a
  `CreateCommittedResource` returning `DXGI_ERROR_DEVICE_REMOVED` is the
  first call that NOTICED a removal from earlier in the frame, and reading
  it as the fault sends you to the wrong end of it.
- Residency over the real field needs a PER-COLUMN band, and the band must
  sample the FULL height, not layer 0 padded by the biggest biome amplitude.
  That padding made the band 610 m tall over a column whose surface moves
  1.6 m, so the slot pool filled with air and the ground was never reached.
  `engine.exe --band-report` prints the band, the relief, the resulting chunk
  count and whether the sampling misses the surface, at every LOD.
- **A `.gitignore` pattern with no leading slash matches at EVERY depth.**
  `build/` was meant to be the output directory and also hid
  `engine/build/` -- the whole construction layer, source and all --
  which `git status` then never mentioned: it was invisible for a day and
  would simply not have existed in a fresh clone. The rules are anchored
  now (`/build/`, `/out/`). After adding a directory whose name is a
  common output name (`build`, `out`, `dist`, `bin`), run
  `git check-ignore -v <a file in it>`; a clean `git status` is not
  evidence that anything is tracked.
- CI's `actions/checkout` does NOT fetch submodules. A `FATAL_ERROR` in
  CMakeLists for a missing Jolt submodule killed the windows-latest job for
  nine commits while the Linux job stayed green — and the two-OS matrix is the
  only thing that catches the libm divergence invariant 9 exists for. A
  missing submodule now SKIPS the engine instead. Check `gh run list` after
  anything that touches the build, because a half-red matrix looks like a
  working one from here.
- **The view is right-handed: +yaw turns LEFT on screen.** `Camera::basis`
  gives right = (-cos yaw, 0, sin yaw), and the view matrix puts that on
  screen right, so at yaw 0 screen right is -x. Mouse look added dx to yaw
  and walk mode strafed along (+cos, -sin), so both were mirrored, while fly
  mode's A/D, which use `basis()`, were right. Take sideways directions from
  `basis()`, never from a hand-written sin/cos pair.
- **Never read an out-parameter in the expression that writes it.**
  `nearest_river(..., rw, rd) < rw + 1.0f` reads `rw` beside the call that
  sets it, and C++ leaves the operands' order unspecified. MSVC read `rw`
  first (still 0) and kept trees in river channels; GCC called first and
  kept them out. Every terrain sample and every river segment agreed bit
  for bit between the OSes and v12's trees did not: 95 trees in a tile on
  Windows, 42 on Linux. Not floating point at all -- the two-OS matrix
  caught it anyway, which is the case for keeping it. The gate's failure
  report now prints per-layer hashes, per-tile tree counts with reject
  reasons, and the river buffer's hash; one CI run each took it from
  "8 of 8 moved" to the line. Fixed in v13.
  **It happened again in v26, same function, same shape**: layer 11's trench
  test wrote `nearest_river(w, wp, g.bx, g.bz, rw2, rd2) < rw2 + outer +
  st.river_clear`. It moved ONE of eight golden seeds, which is the tell --
  a parameter change moves most seeds, an unsequenced read moves the one that
  happens to straddle it -- and on that seed grid, entrances, trees and rocks
  all differed between the OSes while biomes and forage agreed. Sequenced,
  Windows reproduced Linux's six layer hashes exactly, so GCC had been right
  throughout. **Grep `nearest_river` before adding a caller**: every other
  call site in `world.cpp` uses two statements and one carries the comment
  saying why.
- **`SV_VertexID` does NOT include `BaseVertexLocation` on this driver.**
  Every tree model was drawn with its own base vertex and every one read
  model 0's vertices through its own indices. LOD 0 trunks lined up by
  accident -- every species emits a 10-sided trunk first -- so trees looked
  plausible and crowns merely "sparse"; LOD 1 trunks twisted, caps joined to
  tube vertices drew lines to the middle of the screen, and every impostor
  was baked from an oak. The terrain never met it: its indices were always
  absolute. Make indices absolute and pass base vertex 0, so the answer
  does not depend on the driver. `--tree-debug 2|3|4` isolated it to one
  level in one run.
- **An upload heap the GPU reads when the frame RUNS needs one per frame in
  flight.** The mesher's brick header table and brick staging were single
  buffers with two frames in flight. A dig burst too big for one frame's 64
  brick uploads spilled into the next, whose CPU then overwrote the staging
  and the headers the previous frame had not executed yet: bricks copied
  into the wrong pool slots and marked uploaded, chunks reading the wrong
  brick lists -- a channel dug through a beach drawn as untouched sand,
  for good, while physics and the edit store had it. Found by
  a flood test (since removed) that dug 54 bricks at once; 16 at once never
  showed it.
  Both are halved by `begin_frame_bricks(ring)` now. Next to it,
  `push_brick_headers` returned 0 when the table was full and the chunk read
  the first chunk's bricks as its own; `plan_work` now checks the room first
  and holds the chunk a frame (`header_deferrals`), and a capture throws
  chunks away over a brick whose upload was deferred, as the frame loop did.
- **Never read back from an upload heap.** It is write-combined, uncached
  memory. The impostor mip chain averaged each level by reading the one
  above out of the upload buffer it had just written: a 20 s startup for
  work that takes 180 ms in ordinary memory.
- **HLSL's `&&` and `||` do NOT short-circuit** (before HLSL 2021): both
  sides run. `cheap_test && costly_call(...)` pays for the call on every
  pixel and discards it. The near field's reader cost the terrain 0.33 ms
  at 1440p that way with no pixel using the result; a magenta debug paint
  showed none taking the path, which is what made it hard to see. Put
  anything costly inside an `if`.
- **Never index a shader's local array by a value known only at run
  time.** The terrain's `scan_surface` kept its four material candidates in
  arrays (`sc[4]`, `wc[4]`, `tint[4]`, `rscale[4]`) and picked the heaviest
  and the hex-tiled one BY INDEX; FXC kept all four in dynamically indexed
  temps (`dcl_indexableTemp`, 32 float4), which this GPU's compiler puts in
  scratch memory. Written as four named variables: terrain at 4K in a lit
  pit 8.1 -> 6.0 ms, the image the same to 2 levels in 255. It looked like
  "ALU cost": mip bias, fewer fetches and a quarter of the bytes all barely
  moved it. Read the assembly before guessing -- `fxc /T ps_5_1 /E ps_main
  /O3 /Ges /I . engine/render/shaders/mesh.hlsl /Fc out.asm` from the root,
  and look for `dcl_indexableTemp` and `x0[r...]`. An array indexed only by
  `[unroll]` loop counters (`top_two`'s `wts[12]`) is fine.
- **A dual-compile header's OUT parameters must be spelled per language.**
  `T out[1]` decays to a pointer in C++ and works; in HLSL an array parameter
  is passed BY VALUE and the write never reaches the caller. The wave normal
  was uninitialised for the whole first version of the sea, and it did not
  look broken — Fresnel saturated and the water came out exactly the colour of
  the sky at every depth, which reads as a shading choice. Sampling three
  pixels at three different depths and getting one identical value is what
  caught it. Use `WW_OUT_F3` (`T&` / `out T`).
- A D3D12 root signature holds **64 DWORDs**. Root constants cost one each, a
  descriptor costs two. 44 floats of camera state plus a CBV plus ten root
  UAVs is 66, `CreateRootSignature` returns `E_INVALIDARG`, and renderer init
  fails. Put anything bigger than a handful of values in a CBV.
- **Never put a modal dialog on a headless path.** That root-signature failure
  raised a message box behind every other window, and a `--shot` that should
  have failed in two seconds hung for ten minutes with the real error already
  written to `build/engine_error.txt`. Init failures now only box when a
  window is going to be shown.
- A threshold must be normalised against what the LOD actually delivers, not
  against the ideal. The whitecap test compared crest height to the sea's full
  amplitude while the grid was carrying two thirds of it, so foam covered 2.9%
  of a storm and did not move when the threshold changed — twice. Measure the
  numerator before tuning the constant.
- Most of the clipmap meshes to nothing — nine chunks per LOD 0 column and the
  surface crosses one. A chunk that meshes to zero vertices gives its slot back
  and keeps its key: dropping the key would requeue it every frame. Any code
  path that meshes outside the frame loop has to reclaim too: `capture()` did
  not, and from 1400 m up it spent the whole pool on the air around the camera
  and returned an empty sky over 483,590 triangles it never reached.
- There was no skirt pass for five years' worth of commits, while a comment in
  `streamer.h` said there was. Eight LOD levels took a ground shot from 71
  cracks to 569. The first fix was a LIP: the outermost ring of cells dropped
  two voxels. **The lip was itself the V-shaped seam bug.** A chunk's ghost
  cell is its neighbour's cell 0, so the one vertex row two same-LOD
  neighbours share was dropped by BOTH, and nothing covered it. Every chunk
  border was a V groove two voxels deep (1 m at LOD 0, 8 m at LOD 3), with a
  V notch wherever it crossed a ridge. Lip-at-0 A/B made the Vs vanish and let
  1147 crack pixels through. Before that, the lip had also put a character
  two voxels low at chunk edges via the collision mesh, which read as 0.53 m
  of fake non-persistence in `--dig-verify`.
  **Now a real skirt, and surface vertices are never moved.** Same-LOD
  neighbours weld exactly at their shared row. Each border cell gets a second
  vertex two voxels into the solid along −normal and one voxel OUTWARD across
  the chunk face along the surface (never upward), and `cs_quads` hangs a
  double-sided curtain from every mesh-border edge on an X/Z face
  (`border_side`). A skirt vertex's normal is stored at HALF length; shading
  normalises it, and `is_skirt_vertex` tests the length exactly. Do not
  normalise normals in the kernel. The physics patch is compacted without
  skirt vertices, so nothing downstream needs a predicate. It costs +12%
  vertices and +19% triangles, and slots are now 4608 vertices.
  `g_cell_vertex` packs the surface index (low 16 bits) and the skirt index
  (high 16 bits).
- **The toothed ledges are CREASES, not LOD seams.** They were called seams
  for a whole commit, on the strength of a debug tint that marked pixels
  whose interpolated normal was short. A sharp crease shortens it too, so
  the tint counted ridge lines as curtain. `--mesh-debug 1` now flags the
  curtain exactly: the vertex shader passes a 0/1 skirt flag, non-zero only
  on curtain triangles. `--mesh-debug 2` shows creases (short normal, flag
  zero). On the rough hillside at (2420, 118, 3390): curtain 0.48% of the
  frame, creases 2.71%. The creases are the ridged noise's `1 - 2|n|`, a
  knife-edge crest in layer 4's ridged octaves and in layer 6's 3D term,
  which a voxel grid samples as zigzag teeth.
  Two seam fixes built on the wrong diagnosis were measured and judged:
  - **Seam conformance** (blend a ring-edge chunk's density to the coarser
    level's field) moved the curtain from 0.48% to 0.47%. Removed: two
    kernel passes and a remesh-on-ring-move mechanism for nothing.
  - **Ring alignment** is kept. A 7-wide camera-centred ring's edge fell
    mid-way across a coarser chunk about half the time, and the coarser
    level keeps chunks only partly covered, so two meshes of the same ground
    were drawn in one place. Rings are now 8 wide on the coarser grid
    (`--no-lod-align` for A/B). It costs ~2% of the uncapped frame and 22%
    more resident chunks, and removes the double-drawn ground by
    construction. The curtain view cannot see that benefit, so it is
    unmeasured.
  **Crests are rounded since v10** (`kCrestRound` = 0.05 in `field.h`,
  `crest_abs`), in layer 4's ridged octaves and layer 6's overhang term.
  Hillside creases went 2.70% → 1.80% (k 0.1 gave 1.25%), and the teeth went
  with them. It lowers every ridge tip slightly, so ridged land reads a
  little weathered; 0.05 over 0.1 was chosen by eye. The caves pass 0 and
  keep the exact `abs`: `cave_field` thresholds the crest with a smoothstep
  up to 0.97, and a rounded crest topping out at 0.9 would narrow every
  tunnel. `sqrt(n*n + k*k) - k` is WRONG: it lifts the whole ridged field by
  2k, and the A/B camera ended up inside a hill.
- **Rough terrain ran the slot pool dry; it is 1536 × 6144 now.**
  `--shot --slot-report` writes per-chunk vertex and index counts against
  the caps. On the hillside the 768 × 4608 pool held geometry in every slot
  with 96 chunks queued, and 4 chunks were over the cap (max 5250). A
  60 m/s `--flight ... --flight-from 2420 140 3390` never finished settling
  (91 queued after 30 s), had 1654 frames with work and no free slot, and
  retired 384 held chunks early (each a hole). The hole metric saw only 3
  frames of it, because a chunk with no slot is invisible to a metric that
  looks for surface chunks without cover. With the bigger pool: settled in
  3 s, 0 starved frames, 0 early retires, 0 overflows, same frame time.
  ~440 MB against a 20 GB card. The flight report now counts starved frames.
  A variable-size allocator would recover the ~65% of each slot a typical
  chunk leaves empty, if memory ever matters.
- **The biome blend looks at four cells, and its weight reached further than
  four.** `blend_width` (500 m) let a FIFTH cell carry weight, and where the
  4th and 5th traded places along a straight bisector that weight vanished
  in one step. Through v8 that was 791 heightfield steps over 1 m per 900 km
  of transect, up to 63 m. Layer 6 multiplied the same cut into overhang
  walls a metre high, which rendered as the dark serrated seams: a straight
  45° step drawn at 0.5 m voxels zigzags. Two halves fixed it, both in
  `field.h`. `blend_weight` subtracts the weight the 5th cell would carry, so
  every weight reaches zero as its cell ties with the 5th. `blend_divisor`
  floors the land-only normaliser at 5% of the total weight, ocean included.
  Without the floor, a lone land cell among ocean cells kept a 100% share
  until the instant it left. `validate`'s **blend seams** check asserts no
  step over 5 cm, and was mutation-tested against each half.
  **The golden hash could not see any of it** — one sample per 156 m against
  a seam a few metres wide — which is how it lasted eight versions. The walk
  had been stepping over one: worst single-frame step 0.53 m on v8, 0.02 m
  on v9.
  `engine.exe --blend-report` surveys it; `--shot --cam x y z yaw pitch
  --pick px py` names what is at a pixel; `--no-overhang` A/Bs layer 6.
- **The river carve steps where two segments of different widths meet**, up to
  0.37 m, found while building the seam check and NOT fixed: the carve takes
  the nearest segment's width, and that switches on the bisector between them.
  All 5 cases seen were within 35 m of an axis, which is unexplained.
- **A LOD change must not retire the old chunk before its replacement is
  drawn.** It did: retirement was immediate and replacement waited on an
  8-chunk-per-frame queue, so at 60 m/s 85% of frames had ground missing
  (`--flight 15 --vsync --settle --holes`). Now an unwanted chunk is HELD,
  drawn, until no CORE chunk queued overlaps its footprint. It then
  dither-fades out over 16 frames while its replacements fade in on the
  same clock, with complementary 4×4 thresholds, so each pixel is drawn by
  exactly one. Holes went to 0 at 15 and 60 m/s. Physics still drops the
  chunk at once. A capture settles every fade first, so `--shot` shows no
  fade. `--no-lod-hold` restores the old behaviour, and `--lod-fade <frames>`
  sets the length.
  **Measure holes from a settled world:** without `--settle` a flight spends
  its whole length on the initial load (a 1200-chunk backlog) and counts
  that as holes at every level.
- **Holding traded holes for latency until the queue learned what matters.**
  The first hold waited for a coarse chunk's WHOLE footprint, and 84% of what
  gets meshed is air or solid rock in the band's overhang and cave padding.
  LOD 0 detail at 60 m/s took 27 frames at the 90th percentile, up to 55.
  The queue now meshes CORE chunks first (inside the column's sampled
  surface range, from `column_band`'s `core_lo/core_hi`), nearest first, with
  a boost for chunks that complete a held swap. Holds wait on core chunks
  only. Result: 3 frames, max 5. LOD 3 went from 209 to 7, with holes still
  0. `--flight --holes` prints latency and deficit per LOD;
  `--no-prioritise` restores distance-only order for A/B. The cost is the
  99th-percentile frame, 20.1 → 21.3 ms under vsync, consistent over runs.
  Overhang-displaced surface outside the core band is meshed after the core
  and does not hold a swap, so it can show a late patch. The hole metric
  probes the 2.5D height and cannot see those.
- **A coarse chunk asked the edit store about every brick cell it covers**
  (fixed 2026-12-14, from a player's F8 snapshot that stalled when the camera
  moved a few metres). `BrickStore::bricks_in_box` hashed each 8 m cell of
  the box: a LOD 6 chunk spans 1056 m, 2.3 M lookups, a LOD 7 one 18 M --
  **30-100 ms of CPU for every coarse chunk meshed once the world held a
  single edit**, all of it under "render: record commands". It now walks the
  bricks instead when there are fewer of them than cells. And the stall fed
  itself: the snapshot's camera sat 8 cm from x = 7168 (7 x 1024 m, a LOD 6
  ring edge), each 100 ms frame let the third-person camera ease across it,
  and the rings -- a pure function of the camera -- flipped, retiring and
  re-meshing 24-36 coarse chunks every 0.7 s with the player standing still.
  **The rings now have HYSTERESIS**: a level keeps its ring while the rule
  would still choose it within half a chunk of the camera (margin never
  under 2.5 chunks, 40 m at LOD 0), falling back to the rule if that would
  stop it containing the finer level. Orbiting the camera over that line:
  336 chunks re-meshed in 17 s without it, 0 with; a 60 m/s flight meshes 5%
  fewer chunks, holes 0 and latency unchanged. `--no-ring-hysteresis` is the
  A/B. **The instrument**: `BIOMES_FRAME_LOG=<path>` writes one line a frame
  from the window loop (wall time, camera, what the streamer meshed, retired
  and held, ring moves, edits, and the four CPU sections that frame spent
  most on), and `BIOMES_AUTO_ORBIT=<rad/s>` turns the walking camera round
  the feet with no hand on the mouse -- with `--snapshot <dir> --profile-log
  <s>` and `BIOMES_NO_VSYNC=1`, that reproduces "it hitches when I look
  about here" from a save.
- **`column_band` made the engine CPU-bound for its whole life.** 25 full
  height evaluations per column, ~392 columns, every frame, for a static
  world: about 13 ms of a 13.6 ms frame. Every fps figure before this,
  including the handover's 77, was measuring that loop. Cached per column,
  the uncapped `--flight 10` frame is 0.37 ms (2,684 fps), with the same
  1.1 M triangles. A/B'd by disabling only the cache lookup.
- **A resident chunk may have NO slot** (`kNoSlot`: it meshed to nothing and
  gave it back), and `Streamer::slot_of` still says true. `stage_meshes`
  copied from it and the driver removed the device (DXGI_ERROR_INVALID_CALL,
  no unfinished work) on entering any dug world from the main menu, where the
  loaded edits re-mesh every chunk at once. "Invalid call" with DRED finding
  nothing means a command was RECORDED badly: `Close()` reports it, and the
  frame's is checked now.
- **The per-frame mesh budget is wired to more than the queue.**
  `kReadbackChunksPerFrame` must be at least the budget: a chunk meshed past
  the readback's capacity never reports its heights, so physics never gets
  it, and an EMPTY chunk is only noticed through that readback, so its slot
  is never returned and the pool fills with air. It was 8 = 8. Both now come
  from `kMeshBudgetMax`. `--adaptive-budget`, which grows the budget while
  GPU meshing is under 4 ms, is opt-in: it bought a frame or two of latency
  and took the 99th-percentile frame to 27 ms through some CPU cost that
  grows with chunks per frame and is NOT in the meshing timestamps. Not
  found yet; the height-residual check was tried and capped, and was not it.
- **Physics must receive terrain every frame, walking or not.** A chunk's
  heights reach physics once, in the frame its readback lands, and
  `Renderer::render` clears those events at the start of the next frame. The
  window loop synced only while walking, so Tab after any flight dropped the
  character into a physics world with no ground: 0 bodies, feet at -334 m
  six seconds later. `step_window_physics` syncs every frame, and
  `--tab-test` drives that same function. Physics now takes LOD 0–2 only
  (`kPhysicsMaxLod`): the character is always inside the LOD 0 ring, and
  bodies at coarse LODs cost about 1 ms a frame in flight for ground nobody
  can reach. 524 bodies became 133.
- **Overhang collision was never broken: the test misjudged a slide.**
  v9's terrain gave `--overhang` its first real ceiling, a 3.75 m slab, and
  the test said the capsule "passed straight THROUGH". A ray cast up at the
  launch hit a LOD 0 mesh shape 1.62 m over the head. Logging the feet showed
  why it still got past: the capsule hit the inclined underside and SLID
  sideways along it (0.2 → 2.5 m in ten frames, as collide-and-slide should),
  cleared the edge of a roof only 1 m wide, and rose past it. The verdict had
  been judged by height alone. It now takes WHERE the head crossed the
  underside: inside the roof's footprint is a failure, outside is a slide.
  The search prefers a roof at least 3 m wide and level underneath, and says
  when it had to fall back (no such roof within 1.8 km of spawn on v9).
  **Phase B digs its own ceiling** so the verdict cannot depend on the
  world: a 3.5 m sphere 7 m under flat ground, the capsule launched from its
  floor. A dome funnels any slide back to its apex, so a working collision
  MUST stop it. It does: the head peaked 0.43 m under the apex. With mesh
  shapes withheld (the mutant), phase B says THROUGH.
  The real weakness was latency. Until its mesh shape lands, an overhang
  chunk is a heightfield, which is SOLID up to its top surface, and the 2-a-
  frame mesh readback was spent on coarse chunks physics then discarded. Now
  only LOD 0–2 are read back (`kCollisionMaxLod`): the backlog peak went
  from 271 chunks to 45.
  `PhysicsWorld::probe_up` (rays up, with and without back faces, plus the
  kind of body hit) and `chunk_shape` are the instruments.
- **EVERY mesh handed to Jolt is wound the other way from the draw.** D3D's
  front faces here are clockwise, Jolt's counter-clockwise. The rocks and
  the built pieces flipped theirs; the TERRAIN's mesh chunks (where digging
  or layer 6 makes an overhang) did not until 2026-12-20, and it hid because
  the character collides with back faces (CharacterVirtual's default) while
  rigid bodies and rays do not: a felled tree fell straight through dug
  ground the player was standing on. `--overhang` phase C drops a body on a
  dug cavity's floor; `BIOMES_PHYS_MESH_UNFLIPPED=1` is its mutant.
- **A gradient arm must not scale with the voxel.** `field_normal` took a
  central difference at half a voxel, which is 0.25 m at LOD 0 and 32 m at
  LOD 7 — a difference between two unrelated pieces of terrain, not a
  gradient. 14.8° of mean error at a 64 m voxel and 6% of normals pointing
  more than 90° from the surface's own. The density function already fades
  octaves by `voxel`, so the field is smooth at coarse levels and a SHORT arm
  is the correct gradient there. `engine.exe --normal-check` measures it, with
  the CPU at the shader's own arm as a control: a large error with a zero
  control means the formula is wrong rather than the GPU.
- A short gradient arm inside a fully carved cave finds **no gradient at
  all** — layer 6 pins density at exactly `-cave_carve` — and `normalize(0)`
  is NaN, which shades to pure black. Guard it.
- **The dual-compile field function is expensive to inline, and the budgets
  bite without warning.** `field_normal` holds six whole field evaluations;
  twelve is `error X4505: Sum of temp registers ... exceeds limit of 4096`.
  FXC inlines everything, so a second call to the field is not a small change.
- A chunk's index cap must track its vertex cap at about **6 per vertex** — a
  closed quad surface has roughly as many quads as vertices. A flat 16384
  against 4096 vertices overflowed on chunks the vertex cap was happy with,
  and an overflow is dropped geometry, which is a hole.
  `--flight` prints what the worst chunk actually wanted.

- **A normal map must not light what the geometry turns away from the
  sun.** Under a low sun, golden ovals of unshadowed light lay on a dark
  forest floor in the cascades but not under `--rt-shadows`. The terrain
  (and rock) shader skipped the shadow lookup where the GEOMETRIC N.L was
  <= 0 and used visibility 1 -- harmless while the shading normal was the
  mesh's, but the scans' normal map still caught a 6-degree sun on every
  gentle dip facing away from it. Found with a temporary shadow-debug
  view: the cascade index lit the ovals as "past the last cascade", and a
  distance view showed them at "over 50 m" where the floor around was
  20 -- both were the skip's 1, not a distance. Now no direct light where
  the geometric N.L <= 0, faded in over its first six degrees
  (`saturate(lam * 10)`). Daylight barely moves: the badlands at 14:00
  differ on 1% of pixels, mean luma 98.46 -> 98.57.
- **`--ground` can put the camera inside the terrain** where the 2.5D
  height is not the real surface (overhangs, the badlands): 233k-520k
  undrawn pixels in a still. Give the eye height explicitly -- `--shot ...
  --pick 640 360` from above names the ground under the centre.
- **TAA shook the picture by up to a pixel, worst far from the origin.**
  Two bugs in one reprojection. It rebuilt a pixel's world position with
  the JITTERED inverse, so a still camera fetched history from
  `uv - jitter` and the accumulated image moved by each frame's jitter. And
  it inverted a float view-projection whose translation is kilometres from
  the origin: the inverse's error changed with every jittered matrix, so
  the shake grew as you travelled outward and "started late in a run". Now
  the CPU composes ONE matrix in double, this frame's unjittered clip space
  to last frame's (the identity for a still camera, wherever it is), and
  `cs_taa` multiplies clip by it. `--shake` measured it with phase
  correlation between consecutive raw frames: the badlands hillside, 4 km
  out, moved up to 1.0 px a frame, more than the jitter itself (0.81 px);
  now at most 0.014 px there and at spawn. The mist's own reprojection
  (`fog.hlsl`) still goes through float world space; it is low-frequency
  and has not shown it.
  **The same float inverse made the CLOUDS swim** (fixed 2026-12-11): the
  cloud march, the sky's aerial table, the composite's `world_at` and the
  rain each rebuilt rays from `invert4` of the WORLD view-projection in
  float. At v23's spawn, 8 km out, a ray's direction was off by up to 0.34
  degrees and by a different amount at every camera position, so walking
  made the clouds jump 3-8 px a frame in no particular direction (eight
  stills 8 cm apart, tiles block-matched) -- and the error varying per
  quarter-res pixel drew 4x4 stair-steps along every cloud edge. They take
  `inv_rel_` / `inv_rel_nj_` now: the inverse WITHOUT the translation, made
  in double, mapping clip space to a point relative to the camera; shaders
  add `cam_pos`. After: 0 px on every tile. **Never invert a matrix that
  carries the camera's world translation in float.**

### Startup, shaders and the cache

- **Shaders are cached** under `build/shader_cache/<hash>.cso`. The hash covers
  the preprocessed source with its includes, the entry point, target, flags
  and compiler version, so editing a shader or anything it includes (field.h)
  recompiles it and nothing else. Warm start ~1 s, cold ~18 s, most of it
  foliage's `cs_bake` (7.8 s) and the mesher's `cs_vertices` (4.1 s).
  `--no-shader-cache` forces compiles; `--check-dialect` always compiles,
  because compiling is the thing it checks. `build/startup.txt` times every
  shader and init phase on every start.
- **How a field call is written decides compile time.** Startup had grown to
  45 s, 40 of it `cs_vertices`, because `field_normal` wrote its six field
  evaluations out longhand and FXC compiled six whole copies of the field.
  The same six calls in a `[loop]` compile in 3.3 s with bit-identical normals
  (`--normal-check` 0.0° at every voxel). `[unroll]` on that loop does NOT
  compile (X3511, too large), so a "faster unrolled" variant is not
  available.
- **A failed compile looked like a cache miss.** The log line was written
  before the result was checked, and a failed compile is never cached, so
  each run "recompiled". It now logs FAILED. That run also hung: the report
  modes (`--band-report`, `--probe-field`, `--normal-check`,
  `--blend-report`) were missing from the headless list, so the failure put
  up the invisible modal box the gotcha above warns about. They are headless
  now.
- **An A/B that stashes the SOURCES must REBUILD after `git stash pop`.**
  The engine compiles its shaders from `engine/**/*.hlsl` at startup, so an
  exe built from the stash runs the popped shaders and nothing says so. On
  2026-12-18 a change that grew `LocalLightGpu` 64 -> 80 bytes was A/B'd
  that way: the old exe read the new shaders' light list at the wrong
  stride, every local light lost its shadow, a player played the build in
  that state, and four measurements (a 4K profile, the lights report, a
  GIF) were of the mismatch. Pop, then build, then measure.
- **The stale-report trap caught this session too.** A flight that failed at
  init left the PREVIOUS run's `flight.txt` in place, and its numbers were
  read as the failed variant's. Delete the report before the run and check
  `build/engine_error.txt` after; numbers identical to the digit to an earlier
  run are the tell.

### Snapshots: standing exactly where someone was (F8, `--snapshot`)

F8 in the window writes `build/snapshots/<yyyymmdd-hhmmss>/`: a WORLD
save and a character (since ADR-015 phase 5, through the same
`save_world` / `save_character` F6 uses: `world.txt`, the edits, trees,
structures, creatures, drops, forage picks and world state, and
`character.txt`), `shot.bmp` (the view as a still) and
`snapshot.txt`, whose `args:` line is command-line flags -- `--cam`,
`--time`, the weather fixed as it was (`--sea-state --wind --wind-dir
--swell`), `--wet` (the ground's wetness is the weather's HISTORY: fixing
the dial alone replayed a soaked tunnel dry, and dry soil is twice as
bright), `--ev-comp`, `--torch`, `--rain`, and `--snap-walk` with the feet
and camera distance when walking -- plus the exposure the still adapted
to. `engine.exe --snapshot <dir>` appends those flags to its own command
line (anything typed first wins), loads the world through `load_world`
(and the character if the folder kept one), and opens
there (walking again once the ground has streamed in, 90 frames);
`--snapshot <dir> --shot <path>` makes the still. `--shot ...
--write-snapshot` writes one headless (its folder in
`build/last_snapshot.txt`). Campfires (V) are kept as `--fire x y z`,
one each; `--fire-ground x z` puts one on the edited ground under a point
(a pit's floor, for a test). V itself now lands a fire on the EDITED
ground, found down from eye height: it used the generated height, so a
fire dropped into a pit floated where the surface had been. **What the
player has BUILT travels with a snapshot** (`structures.bin`, the same
file F6 writes): a snapshot is for standing exactly where someone was,
and since ADR-009 phase 2 that is as likely to be a hut as a hillside --
without it a report about a building reproduced as bare ground, which is
how a day went by with a lighting fault in one nobody could re-open.
`snapshot.txt` says how many pieces it carries. Not kept: logs' poses
beyond trees.bin, the clock's own weather.

### Talking: the hermit, and the eagle to come (ADR-022)

`docs/adr-022-guide-and-hermit.md`; **all four phases are built**
(2026-12-19), not yet played. `--guide-test` is the guard.

- **What is said is `game/data/dialogue.json`** (`engine/progress/dialogue.h`):
  conversations (a speaker and lines) and an `npcs` block handed WHOLE to
  progression.lua. The engine never knows what a conversation is for: the
  script starts one (`dialogue.start(player, id, {creature=})`) and hears
  `on_dialogue_done` only when it is heard to its LAST line, so walking
  `leave_m` off mid-way reveals nothing. E and a click advance (the mouse
  stays captured; a click never swings while one is open). Every line goes
  into the journal's `dialogue` category (the Spoken tab). F12 reloads it
  with `progression`.
- **`npc: true` on a creature row** is a person: E within `talk_m` and in
  front raises `on_npc_talk(kind, id, player, ev)`; no blow lands on him
  (`strike_creature` and `apply_creature_blows` skip him) and `fears` /
  `hunts` by `any` or `foreign` never mean him. The hermit is the player's
  mesh as a stand-in; nothing spawns him until phase 2.
- **`player_state`** is world state's twin on the CHARACTER, per field id
  (`Survival::player_state`, `pstate` lines): the gates the eagle and the
  hermit answer to. `held(player, item)` is "has ever held", so the hermit
  talks to anyone who has held a pick, dropped or not.
- **`rocks.nearest(kind, pos, n, max_m)`** asks layer 9 itself (square rings
  of cells through `rocks_in_cells`), so it answers anywhere in the world;
  a node mined out is skipped. The hermit marks the three copper nodes
  nearest HIM (`ore` icon, the script's marks).
- `--shot ... --creature hermit 2.5 --talk hermit_copper 2 --ui
  "dialogue.update(false)"` draws the panel.
- **His hut is a layer 11 site (v50)**, `hermit_hut`: one a world in forest,
  anchored to the spawn 600-3000 m out (v51; was 1000-4000), PREFERRING the
  start's own landmass (`landmass: "prefer"`, v51: home in range, then any
  landmass in range, then further -- on 183 of 200 seeds he is on the start's
  island, where `any` gave 91), levelled by a pad. Seed 0's is at (-830,
  69.3, 985), 1.37 km; `startup.txt` gives a `--cam` at its door. He stands
  3.2 m from his fire and ambles 1.2 m about that mark (he stood IN it). sites.json's row names
  a `prefab` and an `npc`, and progression.lua puts both up the first time
  anyone comes within discover_m on foot (`build.prefab`,
  `game/data/prefabs.json`).
- **A prefab's pieces are the WORLD'S** (`Placed::world`, structures.bin
  BUILD004): no blow takes them down, the hammer refuses ("That is not yours
  to take down"), nothing refunds, and a world-owned fire never burns out.
  `--guide-test` E shoots `build/guide_hut.bmp` and `guide_hut_dusk.bmp`.
- **Aetos Dios's body** (phase 3, `engine/character/bird.{h,cpp}`) is built
  from `game/data/guide.json`'s numbers at startup, as a quadruped is from
  its row -- 19 joints, a 3.05 m span at the drawn `scale` 1.45 -- and the
  quadruped's mesh builder now lives in `proc_body.h` for both. A packed
  FEATHER class (5) in character.hlsl shades rows of feathers and the flight
  feathers' bars. `BirdAnimator` cross-fades PERCH, SOAR, FLAP, GLIDE, FLARE
  and TAKEOFF; talking works the beak. A folded wing narrows across its chord
  (a rigid membrane folded at elbow and wrist read as a shield). Guide bodies
  in `g_guide_bodies` draw beside the creatures; `--shot ... --guide-pose
  perch 3.2 2 0 1` stands one in a still. `--guide-test` F measures it.
- **His VISITS** (phase 4, `engine/guide/guide.h`, the game reached through
  a `World` of callbacks): progression.lua asks `guide.visit(player, id)`
  (guide.json's `visits`) and hears `on_guide_done`. He waits until the
  player is on foot, dry, under open sky (`guide_covered`) and not in a
  fight, appears 220 m BEHIND the camera, circles, lands 4-8 m off within 40
  degrees of their gaze (`guide_landing_spot`), and waits: `[E] Listen to
  Aetos Dios`. Ignored past 100 m he follows and lands beside them again.
  The gates: `on_session_start` (raised by `enter_session`) asks for
  `first_morning` and every promise still open (`guide.pending.<id>` in
  player state); the Satyr Lord's death asks for `after_satyr` (sites.json's
  `guide_after`); the first pick asks for `hermit`, whose `on_guide_done`
  marks the hermit's hut. `--guide-test` G flies all of it on simulated
  time.

### Sound (ADR-020)

`docs/adr-020-audio.md`; phases 1 (foley), 2 (the synthesised beds) and 3
(occlusion, the room, under water) are built (2026-12-14). **miniaudio** (`third_party/miniaudio`) with the Kenney CC0 packs
committed under `assets/audio/` (Interface Sounds was tried and dropped: it read as science fiction, so the menus use quiet leather and paper); the environment (wind, rain, surf, fire,
thunder) is to be SYNTHESISED from the weather in phase 2, occlusion and
reverb from the voxel queries in phase 3.

- **A sound is an EVENT, a row of `game/data/audio.json`** -- files, volume,
  pitch range, distances, cooldown, voices, bus -- and the engine names
  events, never files. A missing file, an unknown key or a duplicate id
  REFUSES the table. F12 reloads it.
- **ONE TABLE for what the player hears and what creatures hear**: `jump`,
  `land`, `axe_swing`, `punch` and `dig` carry a `db`, and the stealth
  spikes are copied out of it (`stealth_tuning()` in main.cpp); `items.json`
  REFUSES the old `*_db` spike keys. The gait levels stay in items.json.
- **`sound(id, pos, gain)` is the only way the game makes a noise**, and it
  counts every post (`sound_posts`) whether or not a device is open, so a
  headless mode asserts the CALLER: `--fell` checks the swing, chop, tree
  fall, log landing and pickup were posted, and `--walk` the footsteps
  (only it goes through `publish_character`, where a step is decided). Lua: `engine.sound(id [, x,
  y, z])`. Felling has a `set_sound` hook, as the build and combat layers
  have theirs.
- **The device opens in the window only** (`--no-audio` keeps it shut);
  every headless mode is silent and touches none. **The ear is the
  CHARACTER'S HEAD on foot** (`ear_position`: the third-person camera is
  4.5 m behind and above the body) and the camera when flying, FACING the
  view's forward, so left and right are the screen's (`--audio-test`
  asserts the handedness through `Camera::basis`; `--walk` that the ear is
  at the head with the camera 4.5 m back). Paused, the world and
  ambience buses duck to a quarter; the interface does not.
- **Wind, surf, fire and thunder are SYNTHESISED** (`engine/audio/synth.h`,
  phase 2): wind (pink noise, its band rising with the gust field's speed AT
  THE EAR, leaves where trees stand), surf (breakers at the swell's period),
  fire (crackle at the four nearest flames, placed) and thunder (every strike,
  distance / 343 s late). Each is a miniaudio data source the mixer pulls; the
  main thread only sets targets (`ambience_probe` in main.cpp, which `--walk`
  prints). Everything scales by `Renderer::ear_openness` (caves, pits, huts).
  1% of a core with every bed at full. `--audio-test` F renders each one.
  audio.json's `synth` block is how loud wind and surf are (both 0.5).
- **Surf is heard only near the SHORELINE**, from the land or the water
  (`surf_near`: whole to 6 m, gone by 45): nothing inland, nothing out at sea.
- **RAIN AND EACH BIOME'S AMBIENCE ARE RECORDINGS THAT LOOP** (2027-01-01;
  audio.json's `loops`, `LoopBed`). `rain_light` and `rain_heavy` are mixed by
  how hard it rains; a biome's row in archetypes.json names its own with
  `soundscape` (Arcadia's `forest_ambience`). **A new biome's is a file, a row in
  `loops` and that key, no code.** Any file loops without a seam (its end is laid
  over its beginning, `fade_s`); set `volume` by its level, since recordings
  differ by 20 dB. Under a roof they are quieter and dull, down a cave silent.
- **The space round the ear** (phase 3): a placed sound behind something is
  quieter and darker by one of two OCCLUDED routes (the line to it against
  the static bodies, then a line over the top); sixteen rays from the ear
  give the ROOM (how many come back, how far) and so the reverb, with no
  notion of indoors; under water everything goes through 450 Hz and an
  underwater bed takes over. The environment's low-pass and reverb are ONE
  node of our own: **a splitter there pulled every source twice and played
  the world at double rate** -- only `--audio-test`'s thunder TIMING caught
  it, so that check guards the mixer's rate. `--build-test` 3 checks the
  room in its hut; `--walk` prints the room outdoors.
- **WATER IS HEARD** (2027-01-01; recordings in `assets/audio/splashes/`): `splash_small` for what is small
  and for bodies, off physics' water events; `hull_splash` where a bow throws a sheet of spray (`slam_sounds`: one a slam,
  3 s apart a vessel) and for a felled trunk; `boat_launch`. **A hull's own water is a PLACED loop** (audio.json `placed`,
  `Audio::set_placed`, `hull_sounds`), from the point of her nearest the ear, its level `hull_loudness`: her speed against her
  best, and the sea. A new vessel's is a file, a row in `loops` and her row's `sound` (and `sound_gain`), no code.
- **Options**: an "Audio" group (master, effects, ambience, interface) on the
  options screen, saved with Graphics in `build/settings.lua`.
- **Vorbis is stb_vorbis**: miniaudio decodes WAV, FLAC and MP3 itself and
  Ogg only when stb_vorbis's header is seen first, so `miniaudio_impl.c`
  includes it either side of the implementation. `far` is a Windows macro,
  as `small` is: not a variable name.

### UI and scripting: Lua and RmlUi

Esc opens the pause menu (resume, options, controls, tuning panel, quit) and
stops the game clock, physics and the camera; the frame keeps drawing. F1 or
` toggles the tuning panel over the running game. Submodules: `third_party/
lua` (5.4, compiled as C++ so errors unwind), `RmlUi` (6.3, static, with its
Lua plugin), `freetype` -- all built inside the engine block only; worldgen
and validate do not see them.

- **C++ routes, Lua decides.** `engine/ui/ui.cpp` feeds Win32 input to RmlUi
  and calls `game.on_key` (Esc, F1, `, Tab, J, 1-9, and the RIGHT and
  MIDDLE mouse buttons as `"rmb"` and `"mmb"`) and `game.on_update`; what
  any key or button DOES is in `game/scripts`. The two buttons reach the
  script whether or not the mouse is captured -- a captured player right
  clicking with the hammer out is exactly the case the build menu exists
  for -- and are consumed only if the script returns true, so the
  window's own bindings (the jackhammer's fill, the hammer's remove) are
  the fallback. While paused the UI takes every key and
  click; otherwise it takes the mouse only while uncaptured, and a click on
  no element falls through to the game (and captures).
- **Tunables are the API.** `main.cpp`'s `register_tunables` lists named
  numbers with a range, getter and setter; `engine.tunables()` hands them to
  Lua, which builds the options screen (group "Graphics", saved to
  `build/settings.lua`) and the tuning panel (every other group, live, NOT
  saved) from the list. A new knob is one line there and appears in the UI
  with no script change. The fog layers are shown as sea-level visibility
  (3.912 / sigma) and thickness.
- **Display**: windowed (client size) or borderless (a popup over the
  monitor, the swapchain at the chosen size and stretched by DXGI; WM_SIZE
  keeps the chosen size). `--res` on the command line beats saved settings.
- **The renderer** (`ui_render_d3d12.cpp`) is one pipeline, drawn last onto
  the back buffer through its own descriptor heap via `Renderer::set_overlay`;
  `capture()` skips it unless `--ui`. No clip masks: never centre with
  `transform` -- an overflow box inside a transformed element then does not
  clip (the options list spilled over its Back button until the menu was
  centred with flexbox).
- Script errors and RmlUi warnings go to `build/ui_log.txt` (no console). A
  UI that fails to start leaves the engine as before (Esc releases the mouse,
  then quits) and says why in `build/engine_error.txt`.
- **A press belongs to what it was over BEFORE its handler ran** (`Ui::on_message`):
  a handler that redraws its own slot removes the element under the mouse, and the
  click then read as one on nothing, took the mouse and shut the bag. A key the
  script consumed is SPENT until let go (`spent_key_`). Taking the mouse back turns
  nothing (`g_look_stale`). E closes a panel E opened; a press beside a panel closes
  it. A stack is clicked OR dragged (a press that moved a tenth of a slot), the worn
  slots too; a slot is rebuilt only for its CONTENT, or the picture under a press is
  gone and the button up reaches nothing. 1-8 with the bag open send what is under the mouse to that hotbar
  slot (`inventory.assign`), else use it. `--map-test` G drives them by window messages; a test finds an element with
  `Ui::centre_of(id)`.
- **THE LOOK IS PAINTED GREEK POTTERY** (2026-12-26): black glaze, terracotta,
  bronze, marble, square corners. The palette and its rules head
  `game/ui/common.rcss` (RCSS has no variables). `"Marcellus SC"` for titles,
  buttons and names (small capitals: write "Like This", never bold), `"GFS
  Neohellenic"` for the rest (small for its size: 15dp or more); both OFL, in
  `game/ui/fonts/`. The F2 profile keeps RmlUi's Lato (`LatoLatin`) and Roboto Mono.
- **Ornaments** (Greek key, panel frame, rule, wreath, palmette) are images
  `icon:orn.<name>`: rows of `game/data/ornaments.json`, WRITTEN BY
  `tools/ui/build_ornaments.py`, painted white at twice their dp and tinted by
  `image-color`. They alone may tile (`repeat-x`). Classes `.frame`, `.meander`,
  `.rule`; `.cap` is a key, which `widgets.keys` makes of "[E]".

### The frame profile (F2)

`engine/render/cpu_profile.h`, `gpu_profile.h`'s live windows
(`Renderer::set_live_profile`, `live_profile_tick`), `game/ui/profile.rml`,
`game/scripts/profile.lua`. **F2 cycles: by system, every pass, off** (it
used to write `build/shot.bmp`; F8's snapshot writes a still). Nothing is
timed until it is open.

- **The GPU alternates half-second windows**: the frame's own time with no
  barriers between passes (what it really costs), then pass by pass with
  each serialised behind a NULL UAV barrier (`--gpu-profile`'s marks,
  where it goes). The panel shows both totals so the serialisation's own
  cost is seen. The script groups the marks into SYSTEMS (`GROUPS` in
  profile.lua -- presentation, so a new mark shows under its own name until
  it is given one).
- **The CPU is LAPS** (`cpu_profile().lap("name")`): the time since the
  last lap is that name's, so every microsecond of the frame lands in some
  section and they add up to it. The window loop laps at its seams and
  `Renderer::render` inside itself; "wait for the GPU" and "present" are
  WAITING, and the panel takes them out of "working" and says whether the
  frame is GPU-bound, CPU-bound or held to the display.
- **The frame opens before the chunk meshing and closes after the UI** in
  `render()` (`GpuProfiler::begin_frame` is idempotent within a frame), so
  the mesher and the overlay are in it; a still's warm-up frames close it
  in `record_post` as before. New marks split the old "post chain" and
  "ambient field" catch-alls: atmosphere, mist, clouds, AO, composite, TAA,
  exposure/tonemap, props, built pieces, particles, forage, characters.
- **The panel's own cost was the first thing it measured**: rebuilding its
  markup twice a second put the UI's draw at 2.2 ms a frame with a 35 ms
  hitch at every refresh. Its rows are built once per mode now and only
  text and widths that changed are touched (the HUD's rule): 0.7 ms.
- **Streaming is timed part by part** ("streaming: rocks", "tree tiles",
  "mushrooms, forage", "bushes, ferns, flowers", "trees on dug ground", "the
  trees' draw list"). `BIOMES_FRAME_LOG=<path>` works with `--flight` too: a
  line a frame, every CPU section over 0.05 ms. **To place a hitch, fly a COPY
  of the player's save**: a folder of its files plus a `snapshot.txt` holding
  `args: --seed N --cam ...`, then `--snapshot <dir> --flight 20 --settle
  --flight-from x y z --flight-speed 10 --flight-straight <yaw>` with their
  own settings (`build/settings.lua`: 2 km of trees here). Without
  `--flight-straight` a slow flight circles and streams nothing.
- **What it found on a real save** (bob1, 4K, vsync, dense birch wood):
  GPU-bound, the CPU working ~3 ms. By the hut at night the GPU frame was
  19.2 ms and the game sat at **exactly 30.0 fps** -- see "THREE BACK
  BUFFERS" below. Biggest systems: trees 3-5 ms (the LOD 1 depth prepass
  alone 1.7-3.0), terrain 1.8-2.4, sun shadows 1.6-1.9, grass 2.7 (before
  its prepass, below), AO and composite ~0.75 each, TAA and the tonemap
  ~0.52 each.
- **THREE BACK BUFFERS** (`kBackBuffers`, `back_` apart from `frame_`;
  `BIOMES_BACK_BUFFERS=2` is the A/B). With two and vsync, a frame the GPU
  finishes after the vblank waits for the next one: anything over 16.7 ms
  is 30 fps -- and **the lock feeds itself**, because a GPU idle half of
  every frame clocks down: the same fixed view measured 18.8 ms GPU at 30
  fps with two buffers and 12.0 ms with three. A third buffer lets the GPU
  go on into the next frame. Walking view: 30.0 -> **58.1 fps**; the hut
  at night 29.9 -> 50.4 (73 with vsync off). The engine's frame resources
  are still two in flight. **A waitable swap chain (frame latency 2) was
  tried on top and cost 5 fps** (53.1); it is not used.
- **Draw order cannot cut an alpha-tested depth pass's fill here**, and two
  attempts measured it: sorting the tree instances near to far, and
  ordering each crown's cards outside in, both left the trees' prepass PS
  invocations unchanged to 1%. A shader that discards writes its depth
  LATE, so fragments drawn close together cannot reject each other however
  they are ordered. What a prepass's fill costs is its rasterised area.

### Reloading what is data (F12), ADR-015 phase 0

`game/data/*.json` and `game/scripts/*.lua` are re-read into the running
game. "Everything that might change is data or Lua" (ADR-015 decision 0) is
only worth anything if it can be changed without a restart, and a restart
here is fifteen seconds of shader cache, world build and streaming.
`engine/reload.h` is the watcher; `reload_data` in `main.cpp` is the
orchestration, beside the globals it swaps. `build/reload.txt` is the
report, one HUD line says whether anything failed.

- **One key, but only what MOVED is reloaded** (modification time and size,
  per key). The five tables cost wildly different things: recipes.json is a
  parse, pieces.json is a GPU flush, a mesh rebuild, a scan-row rebuild and
  a re-trace of every wall standing. A key you think twice about is not a
  key you use while tuning a number. Six keys from a cold start: **107 ms**
  (a seventh since phase 5, `progression`: `sites.json` and
  `progression.lua` together, the script tried in a Lua state of its own
  before it replaces the running one)
  for all of them.
- **ITEMS AND RECIPES ARE ONE KEY**, because they are one load: a recipe
  table is validated against an item table, so recipes carried over an item
  reload would be a table nobody has checked against the items it now names.
- **A TABLE THAT FAILS IS REFUSED AND THE OLD ONE STAYS.** Every loader in
  the engine clears its table before it can throw, so calling one again on a
  bad edit would leave the game with NO items rather than the ones it had.
  Each reload loads into a temporary and only then copies it into the global
  -- **into it, not over it**, so the object's ADDRESS does not move and
  every `&g_items` the engine handed out stays good. What moves is the
  INDICES. The two that cannot be made atomic say so: `reload_particles` and
  `reload_builds` put the OLD table back if the GPU rebuild fails, and the
  layer goes off only if that fails too.
- **A RELOAD IS A SAVE-AND-RESTORE BY ID, and that machinery already
  existed.** A slot holds an item index, a `Mob` a kind index, a `Placed` a
  type index, a live particle its kind in a packed word -- and every one of
  those systems' SAVES already writes the string id and remaps on load,
  because a save under an edited table is the same problem.
  `Survival::remap_items` and `Creatures::remap_kinds` are that rule applied
  to live state; **the placed pieces go round through `Structures::save` and
  `load` themselves** rather than through a second remap written for this.
  Particles are simply thrown away: a particle is a moment, not a thing.
- **A VALUE COPIED OUT OF A TABLE AT STARTUP GOES STALE IN SILENCE.** The
  stealth tuning, the log tuning, the drops' tuning and tint and the minds'
  light curve are copies, not pointers; they are re-pushed. This is the
  class of fault the whole comment block in `reload_items` exists to stop.
- **The scripts.** `Ui::reload` is shutdown-then-init, which is the only
  honest unit: one Lua state owns the documents, their listeners and every
  closure the scripts made. It picks up `.rml` and `.rcss` with the `.lua`
  and costs whatever was open (the reload lands on the HUD). `Minds::init`
  was already shutdown-then-init, so the creature scripts reload for free;
  what goes is per-creature SESSION state (the tick phase, whether
  `on_wake` has run), while the behaviour's own `state` and `mark` live on
  the `Mob` and come through.
- **`RecipeTable::reachable`**: the one check `tools/progression/validate.py`
  has that the loader did not, and the one a table only fails by accident --
  a cycle, or a station nothing can build before the recipes that need it.
  It runs from `load`, so startup refuses an unreachable table too. **The
  seeding rule needed a flag and `--craft-test` is what found it**: a
  PRIMARY was "an item no recipe outputs", which is right until an item is
  both gathered and crafted -- craft-test's own fixture has a `planks`
  recipe that OUTPUTS wood, so wood stopped being a primary and the bench
  that costs wood read as a cycle. `ItemDef::world` (items.json `"world":
  true`, on wood, strawberries and glowing mushrooms) says the world
  provides it, in one key. It still says nothing about whether the TOOL to
  harvest one can be reached: that is ADR-015 decision 0's capabilities and
  does not exist yet.
- **What it does NOT do: `archetypes.json`.** Fourteen engine files read it,
  it feeds the field function itself, and reloading it is regenerating the
  world -- `g_arch` re-uploaded, every resident chunk re-meshed, the forest
  map (~380 ms) and fog map re-baked, the scan library's texture arrays
  (built ONCE in `Renderer::init`) rebuilt, flat sites, caves, trees, rocks
  and forage re-placed, the navmesh thrown away and the golden hash moved.
  That is roadmap A6 and a phase of its own. For the same reason a reloaded
  `pieces.json` may not name a NEW scan pack: the arrays are built once, so
  `reload_builds` reports the name and the piece draws its procedural grain
  until a restart.
- **`--reload-test` is the guard, and the half with teeth is section E and
  F.** A reload feature usually ships with "press the key, nothing crashed".
  Sections C and D are that plus the refusal; E and F insert a row at the
  FRONT of items.json and pieces.json, so every index after it moves by one,
  and assert the bag and the hut come back **by id**. **Mutation-tested, and
  the result is the lesson**: with `remap_items` deleted, section C passes
  (an unchanged table has unchanged indices, so there is nothing to remap)
  and only E goes red; with the pieces' round trip skipped, "every placed
  piece came back" passes -- the COUNT is right and the ids are wrong -- and
  the one assertion that fires is "each the same piece in the same place, by
  id". **A count is not the check.**
- **Not done**: see gaps.md -- a script file ADDED after startup is not
  watched; a reloaded `pieces.json` cannot introduce a scan pack; and
  `validate.py` still reads `data.py` rather than the shipping JSON, so the
  reachability rule is enforced in C++ and in CI only through the engine.

### The map (ADR-016)

`docs/adr-016-map-and-minimap.md` is the plan, and **all four phases are
built**: the picture, the draw, **M** opening a full map, the map showing
only where the character has been, the minimap, and marks. `--map-test`
is the guard.

- **The picture is PAINTED from the seed on the CPU** (`map_paint.cpp`):
  2048^2, 9.77 m a texel, world-aligned like `ForestMap`, two passes (every
  texel's height, then colour, so the hillshade and the coast read
  neighbours rather than paying three heights a texel). A biome's
  `map_colour` in archetypes.json, else its material's ground colour --
  which is the colour under the grass and reads too alike between biomes,
  so all ten rows carry one. Blended by `biome_mix`, hillshaded from the
  north-west, water in three steps by depth, rivers by the SHARE of a texel
  inside the channel so a stream narrower than a texel is still a faint
  line, the coast darkened a texel deep. **Base terrain only**: no edits,
  trees or buildings, so it is a pure function of the seed and nothing
  invalidates or saves it. **699 ms on 16 threads**, 1.4 s on 5, the same
  bytes either way.
- **Painted on a worker when the UI first comes up** (`start_map_paint`),
  on half the cores, so a headless mode that never shows a map never pays
  for one; `map()` says not ready, and the map reads "Drawing the map...",
  until the image is on the draw pass. A `--shot ... --ui "map..."` waits for
  it. The job joins in its destructor: a joinable `std::thread` at static
  destruction is `std::terminate`.
- **THE MAP FOLLOWS THE 3D VIEW**: screen up is world -z and screen RIGHT
  IS WORLD +x, because `Camera::basis` puts +x on the right facing -z. The
  first build put +x on the LEFT -- the sky then called +x west and a
  compass map has east on the right -- its test was written against the
  same naming and passed, and a player saw the arrow turn the wrong way
  within a minute: the view and the sky disagreed about handedness, and a
  map that obeyed the sky was a mirror image of the world being walked
  through. **The SKY was the one in the wrong** and is mirrored now (see
  The atmosphere and time of day): +x is east, the sun rises on the map's
  right. **`--map-test` B now asserts against
  `Camera::basis` itself**: facing -z, the view's right lands on the map's
  right, and a turn to the right swings the heading clockwise.
  `map_view.h` is the only arithmetic (C++, the Lua API, the test); the
  shader holds the one other copy, and **the still is read back and
  compared point by point to the paint through that arithmetic AND through
  its mirror image** (0.5 levels against 38.7), so the two copies cannot
  drift apart. The drawn arrow is checked facing +x: it must point right,
  its wide base behind its centre (44 px against 18 ahead).
- **Its own pass, drawn first in the overlay** (`map_overlay`, then
  `g_ui.draw`), so RmlUi's title bar, readout and buttons land on top. Not
  an RmlUi image: no clip masks, and phase 2's mask changes every half
  second. Off, it is one compare a frame.
- **The script owns the view** (`engine.map`, `map_show`, `map_to_screen`,
  `map_to_world`; script_api.h). The wheel zooms about the cursor (0.75 m
  to the whole disc a pixel), a drag pans, "Centre on me" follows the
  player again. The game does not pause behind it, the HUD hides, and the
  readout is a distance and compass bearing from the start, not raw x / z.
- **The explored mask** (`explored.{h,cpp}`, phase 2): a byte a texel on
  the paint's grid, revealed round the FEET every 4 m walked by
  `explore_frame` in `publish_character` -- on foot and swimming, never
  flying -- within a FIXED 100 m, edge graded over 20 m (`game/data/
  map.json`). No bonus for height, on purpose: the exploration fog exists
  so a summit does not show the island. Unseen ground AND sea are one flat
  fog colour, or the fog's edge would draw every coastline. Uploaded as an
  R8 texture by dirty rectangle, kept current whether or not the map is
  open. **Saved with the CHARACTER** beside its text file
  (`<name>.explored/<fieldid>.bin`, run-length: 1.4 KB for a 200 m walk),
  one file per world, the others left alone; `save_character` /
  `load_character` carry it, so F6, F9 and F8 snapshots do. `--map-reveal`
  or `reveal_all` shows everything.
- **The minimap** (phase 3) is the same pass into a second rect: the client
  box of `#mm` in `game/ui/minimap.rml`, read by `map.lua` each frame
  (`offset_left + client_left`, ...), so the markup decides where the map
  goes. North-up, 300 m across by default, numpad + and - step
  `map.json`'s spans; hidden whenever anything covers the play view. It
  magnifies the 9.77 m paint ~5.5x and so reads soft. **Lato has no arrow
  glyphs**: U+2191 drew as a box. Under it, the BIOME the player stands in
  (`engine.map().biome`; a biome row's `title`, so "Arcadia", "Erymanthus"): the
  dominant share, changing only once another leads by 0.2 (`BiomeNamer`,
  main.cpp), empty over the sea.
- **Marks** (phase 4) are on the CHARACTER per world (`Survival::MapMark`:
  a kind, an owner -- script, player or engine -- the site, an id; saved as
  `mark2`, old `mark` lines still load). **Three ways a mark arrives**:
  coming within `map.json`'s `discover_m` (100 m) of a site raises
  `on_site_discovered` ONCE per character per site (`found` lines) and the
  script pins kinds whose `sites.json` row has a `map_icon`, as the
  player's own; a CLUE item (`items.json` `clue`, the first is
  `shrine_map_scrap`) entering the bag through `Survival::give` raises
  `on_item_received`, and the script asks `sites.reveal(kind, {pick =
  "seeded" | "nearest", clue = ...})` -- seeded by the world and the clue,
  skipping what is already marked -- and marks it as the script's, which
  the player cannot remove; and the engine marks where they last fell
  (`death`, one a world). **Icons are RmlUi images** (`icon:map.<kind>`, `map.json`'s
  `icons`, the items' painter) placed through `engine.map_to_screen`; on
  the minimap a mark outside the frame is a PIP on its edge pointing at it.
  **The player's arrow is drawn AFTER the UI** (`draw_arrows`), or the
  death mark you respawn beside covers it.
- **The player's own markers have a NAME and an ICON** (2026-12-23, not yet
  played): right click puts one down and opens a box beside it (`#edit` in
  map.rml, `edit_*` in map.lua), right click on one of their own opens it
  again; Enter or a click elsewhere keeps, Escape puts back, Delete is in the
  box. The ten icons are `map.json`'s `pin_kinds`, each needing an `icons`
  row (refused otherwise); `Survival::edit_player_mark` is the only way in. An
  unnamed one is "-" in the save and "" to the scripts. **A focused text field
  takes the WHOLE keyboard, paused or not** (`Ui::typing`, ui.cpp), Escape
  alone reaching the script first: any later text field gets that for free.
- **The PING** (`ping.lua`, `ping.rml`): middle click on the full map. One
  place, never saved, `ping_s` (15) seconds counted only while the play view
  shows: an icon there with its distance (`engine.view_point`, the
  nameplates' projection), an arrow on an ellipse at the screen's edge while
  it is off it, and a mark or a pip on both maps. `--map-test` F drives the
  editor and the ping through real window messages; stills
  `build/map_edit.bmp`, `map_ping.bmp`, `map_ping_edge.bmp`.
- **Not done**: a per-kind `discover_m`, and `map.json` is
  not on F12's reload. Played only through scripted calls: the wheel and a drag
  were exercised by calling the handlers in a still, not by a hand.

### Saves and progression (ADR-015 phase 5)

`engine/save/`, `engine/progress/`, `game/data/sites.json`,
`game/scripts/progression.lua`; `--progress-test` is the guard.

- **A CHARACTER AND A WORLD ARE SAVED APART** (decision 10, Valheim's
  convention). F6 writes `build/saves/characters/<name>.txt` and
  `build/saves/worlds/<name>/` -- `world.txt` (name, seed, generator
  version, field id, the CLOCK), `edits.bin`, `trees.bin`,
  `structures.bin`, `drops.bin`, `forage.bin`, `mobs.bin`,
  `world_state.txt`. F9 reads the world first (it sets the clock) and then
  the character (which does not touch it). The character is "player" and
  the world one folder PER SEED ("seed0") unless `--char-name <n>` /
  `--world-name <n>` say otherwise, so `--seed 1` and F9 carries a
  character into another world. With nothing in `build/saves/` yet F9
  reads the old flat save in `build/`, handing its `player.txt` clock to
  the world.
- **THE WINDOW OPENS ON A MAIN MENU** (2026-12-13; `game/ui/mainmenu.rml`,
  `game/scripts/mainmenu.lua`, the session block in `main.cpp`;
  `--session-test` is the guard; played in the window the same day --
  saved, died, tested). Continue, Play (a character and a world,
  either of them new -- a world from a typed seed, a word, or a random one),
  Options and Quit, over a BACKDROP world held still behind it. **Any
  character goes into any world.** Nothing is saved from the menu; choosing
  ENTERS a session, and from then on the session saves itself: every
  `--autosave <min>` (5 by default, real time), on the pause menu's "Save
  and quit" / "Save and quit to main menu", and whenever the window closes
  (not after a lost device). F6 is the same save by hand.
  - **A SESSION IS ENTERED ONCE A PROCESS, and changing world starts the
    engine again.** The world is built inside renderer init and every layer
    is per seed, so the menu enters IN PLACE only when the world asked for
    is the seed already built behind it and nothing has been entered yet;
    otherwise it starts `engine.exe --enter --world-name W --char-name C
    --seed S [--new-world]` and quits, and "quit to main menu" starts
    `--menu --seed S`. It costs a startup (6-10 s) and buys the one thing a
    world switch most needs: nothing of one world can leak into the next.
    The backdrop is the LAST session's world when it can still be played
    (`build/saves/last.txt`), so Continue is in place and costs nothing.
    `--no-menu` is the old start (a fresh world at the spawn, F6 alone
    saves, no autosave), and so is any `--cam` or `--snapshot`; `--free-build`,
    `--debuglayer`, `--map-reveal`, `--character` and `--saves-root <dir>`
    are carried through a relaunch.
  - **A WORLD MADE BY ANOTHER GENERATOR VERSION IS NEVER LOADED.** Its edits
    are anchored to a base terrain this build does not produce. The field id
    is a hash of the generator version and the seed
    (`SeedGround::field_id_for`), so the menu knows a world is outdated from
    its world.txt alone, lists it greyed with why, and refuses it --
    `enter_session` on the version, `load_world` again on the field id
    beneath it (the mutant with the first check removed is still refused, by
    the second). **Regenerate** keeps the old folder as `<name>_v<N>` and
    writes a FRESH world under the name from the same seed -- a world.txt and
    nothing else, which `load_world` reads as a world where nothing has
    happened. Migrating edits across versions is not attempted.
  - **A save is written beside the last and swapped in**
    (`saves::commit_dir` / `commit_file`): the world into
    `<world>.saving/`, then the old folder becomes `<world>.old/` and the new
    one takes its name, and the character the same way a file at a time --
    so a save interrupted half way leaves the last one standing, and one
    generation of backup is always there. A `.saving` folder left by a save
    that died is moved to `build/saves/trash` by the next. Delete from the
    menu MOVES a save to `build/saves/trash/`; nothing in the engine
    deletes one.
  - **The character remembers where it stood in each world** (`place
    <fieldid> x y z yaw` in its file) and a session starts there; a new
    character starts at the spawn, at the WORLD'S hour --
    `Survival::new_character`, where `new_game` also sets the clock.
- **THE LOADING SCREEN** (2026-12-23; `loading_frame`, `world_streamed` in
  main.cpp, `game/ui/loading.rml`). It is up from the CLICK on Continue or Play:
  the menu holds it (`loading.hold`) and asks the engine a few frames later, since
  entering blocks. Before the first frame, and between one process and the next, the
  window paints the same picture by GDI (`engine/ui/splash.h`; keep it in step
  with loading.rml), and the old window stays until the new one covers it. A player waiting to be put down (`g_snap_walk_frames` >= 0:
  a session entered, a snapshot, `--no-menu`) is behind it until the clipmap,
  the collision meshes, the trees and the rocks have been in for 8 frames
  running, then until they stand or swim; the game's clock and every input are
  held, and it fades once the controls are theirs. It was a count of 90 frames,
  with the camera free. 3.4 s at seed 0; it gives up after 30 s and says so in
  startup.txt.
- **THE GAMEPLAY TESTS WAIT THE SAME WAY** (`load_world_for_test`: that and the
  navmesh, round the spawn). A test that moves elsewhere waits there itself.
  `BIOMES_TEST_COLD=1` skips it. No test that was red went green by it; one was
  green only because the trees had not arrived (`--boss-test`'s kill from 60 m).
- **Which side a thing is on is one question: the PERSON or the PLACE.**
  The held set is the person's (recipe discovery is derived from every
  item ever held, so a character who has held bronze knows bronze
  anywhere), and so is the journal, and so are the records a person keeps
  ABOUT a world -- map marks today, the bed later -- KEYED BY ITS FIELD ID,
  so a mark made in one world is kept and not shown in another. The CLOCK
  is the place's: two characters in one world share one day.
  It is `g_clock`, apart from Survival, since ADR-036 phase 1
  (`Survival::load` reports a pre-split
  `clock` line through `legacy_clock` and never applies it).
- **`world.txt` names the world, and a folder naming ANOTHER field id is
  refused whole** -- each file would refuse itself anyway, and the one
  honest message is "that is another world". A file that is missing is
  left alone, so an old snapshot (three files) still loads.
- **`new_game` is a new GAME and sets the clock.** The carry test went red
  on its own ordering before it found anything: a fresh session started
  after a world's history was set put that world back at 14:00. A future
  "new character in an existing world" must not call it as it stands.
- **What a site MEANS is `game/data/sites.json`**, keyed by layer 11's kind
  names; a name archetypes.json has not got is REFUSED, as is a verb
  outside the closed vocabulary (`offer` with its `accepts` item ids, or
  `read`) and an offering items.json does not list. The engine reads
  `name` and `interact` and hands the WHOLE row to the script
  (`sites.meaning(kind)`), so `tier`, `boss` and whatever phase 6 adds are
  keys the script reads. **Standing within a site's reach is the aim** (its
  kind's radius unless the row says `reach_m`): a site is tens of metres of
  ground and the crosshair has nothing to point at. E there comes after
  everything the crosshair is on (drops, wood, forage), and the prompt says
  what the site wants when the bag has none. **The shrine is the only site
  that does anything today**, accepting `satyr_offering` -- one items.json
  row from the drafts, with no recipe, so `--give satyr_offering` is how to
  hold one.
- **Progression is Lua** (decision 8; `progression.h` lists the API): the
  events `on_offering_placed(site, item, player)`,
  `on_creature_killed(kind, pos, ev)` and `on_tablet_read(site, player)`;
  the verbs `world_state.get/set/keys`, `players_within`, `player_pos`,
  `give` (through `Survival::give`, so a Gift is HELD and teaches; what
  does not fit is set down at the feet), `spawn_creature`, `edit.crater`
  (`{bolt=, blast=}` for Zeus' strike), `edit.prepare_crater` /
  `commit_crater`, `map.mark`, `sites.list/nearest/get/meaning`, `say`,
  `journal`, `clock`, `log`. A player is an ID and `players_within`
  ANSWERS rather than assumes, so the script does not change the day a
  host owns it. One Lua state of its own (a UI that fails does not stop
  progress); errors go to `build/progression_log.txt` and the game runs on.
  The shipping script records offerings, kills by kind and tablets read
  into the world state, and summons nothing: that is phase 6.
- **The world state is a flat map of one-word keys to a number, a string
  or a boolean**, and the engine gives no key a meaning -- a rule that
  wants a new fact is a new key in Lua. Saved with the WORLD, under its
  field id; a world with no file is a world where nothing has happened.
- **The prepared crater** (decision 7's plan-before-the-kill) is
  `GameWorld::prepare_dig` / `commit_prepared_dig`: `dig_async` with the
  plan HELD, so `finish_async_dig` will not land it until committed. The
  plan is a CACHE, never a promise: `dig()` and `load_edits()` DISCARD a
  held plan rather than land it (a crater arriving because the player swung
  a pick would be worse than a slow one), and commit then digs afresh, so
  the crater always lands. Stale is judged by "anything wrote the store",
  which is coarser than the ADR's per-brick test and only costs speed.
- **Measured** (`--progress-test`, seed 0, then seed 1 in the second
  process, 14 s): 86 checks -- 76 here and 10 in the second process -- 0 failures; `--survival-test`, `--craft-test`,
  `--reload-test`, `--combat-test` 0 failures. **Mutation-tested both
  ways**: with the clock written to and read from the character, 4 checks
  go red in this process and 1 in the other (world B took A's 09:00 on day
  1); with `load_world` not reading `world_state.txt`, 5 go red -- and
  "the world state is B's" PASSED that mutant until the test made the live
  state something else before loading B, because it was already "B". A
  check that can pass by standing still is not a check.
- **PHASE 6, THE TIER-1 LOOP, IS BUILT** (2026-12-10, v31; ADR-015 has the
  four decisions it rests on). The ORACLE TABLET is a layer 11 site
  anchored 12-80 m from the spawn, with its own `tablet_stone`; reading it
  marked the nearest satyr shrine until 2026-12-23 (the eagle does now, after a
  first night's sleep: ADR-022). An offering at
  a shrine summons its `boss` there; his death hands the shrine's `gift`
  and `trophy` to every player within `gift_radius_m` and -- once a world
  -- **bores the breach**: `edit.breach(pos)` (`bore_breach` in main.cpp),
  a crater where the bolt lands at the ring's outer foot, a 10 m passage
  through the wall's root along the radial nearest the shrine, a crater
  inside, as a queue of ordinary async digs landed one a frame by
  `breach_frame` (146 of them, about 2.5 s). Not a full-height gap: that
  is about 6,000 bricks of solid rock against an overlay of about 2,000.
  The Satyr Lord is the player's mesh at a creature `scale` of 1.4. The
  offering's recipe (wood and strawberries) is TEMPORARY until hunting.
  `--boss-test` is the guard, and its "nothing given from 60 m" goes red
  at an 80 m radius. **World state numbers come back as FLOATS in Lua**:
  `"boss_at." .. id` read back as `boss_at.2550136832.0` and never cleared
  the key it had set -- `math.tointeger` before a number is a key again.
- **Not done**: see gaps.md -- one player id, only the player's swing
  raises `on_creature_killed`, the Gift does nothing yet, and a large
  creature's physics body is still the player's capsule.

### Surface texture

`T` in the window, or `--texture 0|1|2|3`: flat, the scans (default), a
metric grid (1 m lines, heavier every 10 m), scans and grid. **Shift + M**
toggles wireframe (M alone is the map since ADR-016; with no UI, M still
toggles it; headless, `--wire`). The window title shows both.

**The scans** are CC0 PBR sets from ambientCG -- albedo, normal, roughness,
occlusion, height -- listed in `assets/textures/scans.json` and fetched and
packed by `tools/textures/fetch_scans.py` (1K, mips built in linear light,
normals renormalised). `engine/render/scan_library.{h,cpp}` uploads them as
two Texture2DArrays (heap [67..68]) with a per-biome table at [69].
archetypes.json chooses them: each material's `ground_scan` and `rock_scan`,
each species' `shape.bark_scan`, a raft row's `scans` block (ADR-023), since v29 `wall.material`'s own pair (the
ring's cliff and the scree at its foot: see v29 above), and since 2026-12-05
pieces.json's material `scans` (the built wood: see Building). Presentation only; the
golden gate confirmed it twice.

- **The authored colour stays.** A scan's albedo is RETINTED by authored /
  scan mean (both linear), and its roughness scaled to the authored value,
  so a biome looks the colour it was tuned to and the GI and the
  heightfield's top-down pass -- which still read the per-vertex
  blended colour -- see the same mean. The scan brings structure only.
- **Per-vertex material WEIGHTS**, not colours, drive it: the mesher writes
  a second parallel buffer, `g_vertex_wts`, one byte per biome and one for
  the seabed (12 at most), from the same four-cell `blend_weight` as the
  colours. Interpolating material ids across a triangle is meaningless;
  interpolating weights is not. +113 MB of pool.
- **The terrain shader** takes the two heaviest biomes, each its ground
  and its rock by slope (up to four candidates), samples each triplanar
  (whiteout normal blend, u mirrored on back faces, a plane under 1% skipped)
  and blends them by HEIGHT as well as weight (`kScanBlendDepth` 0.2), so
  rock breaks through sand at a slope change instead of cross-fading. The
  scan's normal shades; the geometric normal still decides and offsets the
  shadow lookup. Its occlusion multiplies ambient only.
- **Bark** uses the trunk's uv, which is already in metres (around, along),
  with a tangent frame from screen-space derivatives -- the tree vertex has
  none. The birch's is TextureCan's CC0 "Birch Tree Bark" (Wood 0027, since
  2026-12-22): authored, not photographed -- neither ambientCG nor Poly Haven
  has a birch or a white poplar. A set in `scans.json` from elsewhere carries
  its own `url` and `maps`. Its `bark` came down to 0.76, a mean with the dark
  marks in it.
  Impostors keep the procedural bark; the retint keeps their mean equal.
- **A material with no scan falls back** to the old noise detail, per
  material; a checkout with no packs renders exactly as before. startup.txt
  says how many sets loaded and what to run if any are missing.
- **Cost**, walking (`--walk 15 --uncapped`, packs present vs moved aside):
  2.75 / 2.89 ms against 2.69 / 2.72; startup +132 ms; 247 MB of textures
  at 1K. The flight's median rose to 2.50 ms with far more terrain on screen.
- **What the scans cost at 4K, and the filtering option.** Measured on the
  lit pit snapshot (`build/snapshots/20261122-175849`, `--res 3840 2160
  --gpu-profile 60`): the terrain pass 8.05 ms before, 5.61 after the
  array fix (the gotcha above) at 4x anisotropy; flat (`--texture 0`) ~3.4.
  What is left of the scans is texture work, not arithmetic: one cached
  texel per fetch costs what flat does. Of it, anisotropic filtering is the
  biggest part: per level, terrain 5.10 (trilinear), 5.61 (4x, the
  default), 5.96 (8x, the old fixed sampler), 6.16 (16x); 4x and 8x differ
  on 0.04% of pixels by more than 8 levels. Graphics, "Texture filtering",
  saved; `--aniso <n>`. It covers terrain, rocks, the character and bark.
- **The terrain draws a depth prepass** (`record_scene`; `--no-terrain-prepass`
  and the Terrain tunable for A/B). The chunks draw in slot order, not near
  to far, so every wall behind a wall was shaded and painted over: 1.63
  terrain pixel-shader invocations per screen pixel in a dug chamber. Now
  `vs_main` with `ps_depth` (the LOD fade clip, nothing else) writes depth,
  0.11 ms at 4K, and the colour pass tests EQUAL with no write -- the
  trees' scheme. Measured at 4K: the dug chamber (`build/snapshots/
  20261122-192039`) terrain 8.44 -> 5.74 ms, frame 14.6 -> 11.9; the lit pit
  5.59 -> 3.49, frame 15.7 -> 13.7; a 1440p flight's median 5.90 -> 4.92;
  invocations exactly 1.000 a pixel; stills the same to 2 levels; flight
  holes 0. Rocks and the character keep their LESS, writing pipelines and
  test against it. **The fade clip must be identical in both passes**
  (`lod_fade_clip`, shared). It was checked by forcing every chunk
  mid-fade: the pit's still matched with and without; the chamber's
  differed on 1.4% of far pixels, scattered singly, where the forced test
  (not complementary, unlike a real fade) drew two LOD levels over the same
  ground and their depths rounded equal -- LESS keeps the first, EQUAL the
  last. A real fade's dithers are complementary, so no pixel is drawn twice.
- **s5 is a TABLE, not a static sampler**, on the terrain's and the trees'
  root signatures: `Renderer`'s sampler heap holds one sampler per level,
  made once and never rewritten, and the option only changes which one the
  table points at (`scan_sampler()`), so it is live with no pipeline
  rebuilt. Limiting it in the shader instead (lengthening the short
  gradient) was built and measured: ~480 instruction slots for 14 inlined
  calls, and 8x -> 4x saved 0.1 ms where the real sampler saves 0.35.
  **Every `SetDescriptorHeaps` goes through `bind_shader_heaps`**
  (`shader_heaps.h`): the call unbinds every heap it is not given, and a
  pass that bound only the CBV heap would leave the terrain, rock and tree
  pipelines with no sampler -- with no debug layer here to say so. The
  UI's own heap, drawn last, is the one exception. Every
  `SetGraphicsRootSignature` of the terrain's or the trees' root sets the
  table next to it.
- **Not done**: anti-tiling on the placed rocks (terrain rock has it: see
  "Cliffs" below), BC compression -- 247 MB of scans at 1K would be ~62 MB, and the BC7
  proxy (no fetch reading the top mip, a quarter of the bytes) took
  0.35-0.4 ms off the 4K terrain pass: worth it for memory, not the frame --
  scans for the grass, leaves and placed rocks, silhouettes.

**Bare ground: hex-tiling and far detail** (archetypes.json `ground_look`,
the tuning panel's Terrain group, `--no-ground-look` for A/B). A 2.5 m
scan repeated on one square lattice read as rows from ~10 m out and a
wallpaper grid over a clearing. Three parts (`scan.hlsli`, `mesh.hlsl`):

- **Hex-tiling** (Mikkelsen, "Practical Real-Time Hex-Tiling", JCGT 2022,
  `hex_sample`): a hex lattice over the uv, every hex its own random
  offset and rotation (the rotation from the hash as a direction, no
  trigonometry), three hexes per pixel blended by barycentric weight^7
  biased by luminance; the normal map's xy turned back by each rotation.
  Only for the heaviest GROUND candidate, only in its dominant triplanar
  plane -- everywhere was +1.1 ms at 1440p -- and a corner under 1% of the
  heaviest weight is not fetched, so most pixels take one sample. No
  ground parallax under it: the march reads the height map straight and
  would not match a turned scan (ground parallax was 3-5 cm to ~10 m).
- **Far detail** (`scan_far_ratio`): the same scan at 5.3 x its tile,
  hex-tiled, as a colour ratio to its own mean, multiplied over the near
  scan from 10 m out (`far_detail` 1.2): clumps, bare patches and colour
  shifts over metres, from the photograph rather than from noise. Two mips
  coarser than the footprint asks: it is structure, the near scan is grain.
- **Macro variation** (`ground_macro`): value noise at 97 and 41 m, a 63 m
  dry/lush noise (dry warmer and paler, towards straw or dust -- going to
  the luminance read as grey ash), and the terrain's curvature: hollows
  darker and lusher, crests paler. The curvature is a channel of the
  heightfield GI's map (R32G32: height, curvature over 6 m), written once
  a texel by `cs_hf_light`; five height reads a pixel cost 0.15 ms.
- **What did not work, and why it is gone.** The first attempt FADED the
  scan to its mean from 30-110 m and laid noise and a far-grass colour on
  top. It removed the grid by removing the detail: the ground past 50 m was
  a flat colour, which read worse than the repetition, and the 10-50 m rows
  were untouched. The fade remains only as a far LOD (350-700 m, under the
  haze). Far grass changed nothing visible in meadows and cost 0.1 ms;
  removed. Value-noise octaves at 17 and 7 m went when the far detail took
  that band: every noise in this shader is paid by every pixel.
- **Measured**: `tools/profile/tiling.py` on straight-down stills (the
  autocorrelation at the tile's lattice lags after a high-pass, against
  half-period lags): from 20 m up 0.416 -> 0.001, 60 m 0.240 -> -0.016,
  140 m 0.105 -> -0.024 (baselines 0.00-0.05). Cost at 1440p: the terrain
  pass +0.18 ms in a walk-like view; walking 6.69 / 6.53 against 6.36 /
  6.30 ms. Profile THE WALK'S view, not an eye-level still: the third
  person camera sees far more ground at 5-40 m, and an eye-level profile
  understated the first version's cost by half.
- **Flags**: `--no-hex`, `--far-detail <k>`, `--macro-var <k>`,
  `--detail-fade a b`. Not `--ground-...`: `--ground` is a flag and
  `find()` matches it inside one -- an A/B still was taken at eye height
  for that.

**Cliffs: rock hex-tiling and a far rock layer** (archetypes.json
`rock_look`, the Terrain group's "Rock:" knobs, `--no-rock-look` for A/B).
A 5 m rock scan along a cliff read as evenly spaced vertical streaks from
~20 m out, and as stripes at 140 m. Both parts are `scan_rock`
(`scan.hlsli`), for the HEAVIEST rock candidate only (`mesh.hlsl`):

- **Hex-tiling in EVERY triplanar plane**, not just the dominant one: a
  slope near 45 degrees weighs two planes alike and the dominant one swaps
  across it, so hex in one plane would draw a seam there. Each hex turns
  at most `hex_turn_deg` (15) either way, not at random: rock's streaks and
  beds follow gravity. Parallax follows the hexes (`scan_pom_shift`'s
  `hexed`): it marches in the frame of the hex the point is most in.
- **The far layer**: the same scan at `far_scale` (5) x its tile, always
  hex-tiled, offset in the world, one mip coarser than its footprint --
  cross-faded in over `far_fade` (15-60 m) to a `far` share of 0.7, then to
  all of it by 4 x 60 m, where the near scale is not sampled at all.
  Colour, height and NORMAL: past ~40 m the near normal map has gone to its
  mips, and the far layer's ledges and cracks are what a cliff reads by. It
  goes in before the height blend, so rock breaks through ground at the far
  scale too.
- **Code size was the cost, not the fetches.** Written as hexed
  `scan_triplanar` calls at three sites (two rock candidates and the far
  layer) it cost +0.55 ms on a cliff filling half a 1440p frame; the same
  samples with the far site's hex code removed came in UNDER the baseline.
  One `[loop]` over (scale, plane), so `hex_sample` is written once: +0.38.
  Rock fetches a hex corner only from 10% of the heaviest weight
  (`kRockHexCut`; ground 1%): -0.06.
- **Measured** on the F8 snapshot `build/snapshots/20261126-083030` (a
  ~47 degree coastal bank, Rock060), from 20, 60 and 140 m along its normal:
  the high-passed autocorrelation at one tile's lag along the wall went
  0.347 -> 0.043 (baseline 0.04), 0.390 -> 0.230 (baseline ~0.26), 0.632 ->
  0.320 (baseline ~0.39) -- the excess at the tile is gone at every
  distance. **Cost** at 2560 x 1440, terrain pass: the snapshot's own view
  0.96 -> 1.02 ms; the bank filling half the frame at 20-40 m, the worst
  case, 1.69 -> 2.07. `--no-rock-look` matches the pre-change still within
  run-to-run noise (tree shadows).
- **Flags**: `--no-rock-look`, `--no-rock-hex`, `--rock-far <k>`,
  `--rock-scale <x>`, `--rock-turn <deg>`.
- **Not done**: the placed rocks (`rocks.hlsl`, outcrops to 10 m) keep the
  plain scan; strata and streaking as procedural colour over a cliff (a
  look pass, unique per cliff by construction).

**Parallax occlusion** (`engine/render/shaders/pom.hlsli`; `P`, `--no-pom`)
on the scans' height channel, terrain and bark. No silhouettes and no depth
write: outlines stay the mesh's, so nothing downstream (TAA, AO, the crack
count, physics) sees it. `depth_m` per set in `scans.json` says how many
metres the height map's range stands for: ground 3-5 cm, rock 15-18 cm,
bark 1.5-3 cm.

- **Since 2026-12-18 it reaches the bare ground and the built wood, and has a
  DEPTH.** It had been left OFF on hex-tiled ground -- every patch of bare
  ground -- because the march read the map straight under a turned scan;
  it now marches in the heaviest hex's frame as rock always has
  (`scan_pom_shift`'s `hexed`, rot -1). The built pieces' scans march too
  (`build_scan`, the view and key light taken into model space by the
  piece's inverse quaternion; its self-shadow on the sun). Graphics,
  "Parallax depth" (`--pom-depth <k>`, 0.25-2, **0.75** by default): a
  multiplier on every set's own `depth_m`, carried in the shadow constants'
  `l_shadow_frame.y` (0 is off); the REACH stays on the authored depth, so
  turning it up costs no distance. A set under 10 cm takes at most 8 steps
  where rock takes 20: twenty over every bare-ground pixel cost the terrain
  +0.56 ms at 4K in a meadow, eight +0.38, and look the same.

- **Terrain**: the heaviest of the four candidates, in the triplanar plane
  the normal faces most; its shift moves every candidate's sample point.
  Not when that candidate is hex-tiled ground (in practice, rock only):
  the march reads the height map straight, under a scan turned per hex.
  Only where one plane clearly dominates (`dom`): where two weigh alike the
  dominant one flips pixel to pixel and the shift with it. Every triplanar
  fetch now takes EXPLICIT gradients from the unshifted position, or the
  shift's discontinuities pick wild mips.
- **Bark**: the trunk's metre uvs and the derivative frame already there.
- **Self-shadow** towards the key light, six taps from the hit, multiplying
  the direct term only (the shadow-map lookup keeps the geometric normal),
  faded out as the light grazes, where six taps stride across the map and
  find occluders that are not there.
- **Reach scales with depth**: 300 x depth_m, 10 to 45 m, fading over the
  far half -- 3 cm of meadow stops at 10 m, 15 cm of rock carries to 45.
  A flat 45 m cost +0.33 ms walking, mostly meadow under grass, where 3 cm
  cannot be seen; scaled, **+0.12 ms** (2.93 / 2.96 against 2.82 / 2.82).
- **What it looks like**: it reads on rock at a grazing angle -- the badlands
  cliff at (2453.4, 106.5, 3402) yaw 1.91, 09:00, ledges that hide what is
  behind them and shadow what is below -- and barely under grass. A thin
  high ridge in a height map hides a dark band of the map's floor behind it
  from a grazing view; that is the effect working, and Rock029's 20 cm made
  it look like a smudge, so it is 15 cm.

**Hardware tessellation was built, measured and REMOVED (2026-11-27), and
nothing in the engine tessellates.** A hull/domain pair on the terrain
displaced the near LOD 0 chunks along their normals by two octaves of value
noise, per biome, in the band below the 0.5 m voxel that the scans'
parallax (3-18 cm) does not reach. It worked -- crack-free, no shimmer,
flight holes 0 -- and **it was not worth seeing**: +0.34 ms at 1440p
(terrain 1.275 ms against 0.985, its prepass 0.120 against 0.086), walking
6.35 against 6.08 ms, for ground that reads almost the same, because the
scans' normal maps and POM already carry everything at that scale. What it
taught, so the next attempt starts further on:

- **The amplitude is capped at a boot sole by everything else.** Physics,
  the navmesh, the grass bake, rocks, trees and forage all stand on the
  UNDISPLACED ground, and only the camera's two passes were tessellated
  (the cascades and the rest keep `vs_main`, which is only honest while the
  displacement stays inside the shadow bias). 2-9 cm is what that allows,
  and 2-9 cm at a 0.5 m period is not visible against the scans.
- **Halving the subdivision kept 96% of the image change**, because the
  look came from the analytic gradient of the noise turning the shading
  normal, not from the triangles. Geometric displacement only buys the
  silhouette and real self-occlusion, which at this amplitude is nothing.
  **Any detail at or below the scan's own scale belongs in the pixel
  shader or in a better height map, not in geometry.**
- **The band that is actually empty is 1-18 m, not sub-voxel** (below), and
  that one belongs in `layer4_detail`, where collision and the navmesh
  would get it too.
- Two mechanics are worth remembering if geometry ever is displaced: a
  patch edge's tessellation factor must come from that edge's two endpoints
  alone, through their midpoint (`(a + b) * 0.5` is commutative in IEEE, so
  both patches compute the same float), and with that plus a displacement
  that is a pure function of world position, skirt curtains need no special
  case -- a curtain quad's top edge IS a surface edge.
- **Check which biome a test site actually weighs before judging ground.**
  The first site, an open-looking "meadow" at (808.9, 26.6, -873.8), is
  about 90% SEABED by vertex weight -- an ocean cell's share of the blend
  is what makes coasts sandy -- so with the seabed amplitude at 0 the
  effect was invisible there and the feature looked broken for an hour.

### Trees

**Placement is layer 8, in `worldgen/`, under the golden hash (v12, fixed
in v13 -- see the out-parameter gotcha).** One
candidate per 4 m cell; the cell's hash decides the jitter, the keep test,
species, height, yaw and mesh variant, so a tree is a pure function of its
cell and `tree_id(i, j)` is its save identity -- nothing is stored. Per biome,
`archetypes.json` gives `trees.density` (chance a cell in a patch holds a
tree) and `trees.cover` (share of the biome that is patch, the rest clearing,
from a 3-octave fBm thresholded at its MEASURED quantile -- `validate
--tree-quantiles` printed the table `tree_cover_threshold` bakes; the guessed
table was 4 points of cover out). Species weights are relative; each species
has an altitude band, and its upper end is what moves broadleaf to conifer
uphill and makes the treeline. A tree stands on the REAL surface, bisected
inside layer 6's overhang displacement: testing for air and rock 0.75 m
either side of the 2.5D height rejected 80% of forest candidates. For trees
the biome blend weights are raised to the 4th power (`blend_sharpen`) so a
forest's trees do not reach into the next cell over.

**Placement is authoritative on the CPU.** The engine streams 64 m tiles
round the camera on three worker threads (`TreeField`); the GPU only culls and
draws. A GPU evaluation of the keep test could land an ULP the other side of
its threshold (invariant 8), which is a tree you can see and not chop.

**Drawing** (`TreeRenderer`): CPU-generated meshes, two levels per species x 4
variants, in metres at the species' nominal height; a compute pass culls
against the frustum and the draw distance, picks LOD 0 (< 45 m), LOD 1 (< 170
m) or an octahedral impostor, with a dithered cross-fade at each boundary and
a dithered fade over the last 12% of the distance, and appends to per-draw
lists for two ExecuteIndirect calls. Impostors are baked at startup from 8x8
hemi-octahedral views, premultiplied, mip-chained on the CPU (~180 ms).
Trees use the terrain's sun, sky term and fog. The draw-distance slider is
`-`/`=` (100-2000 m, default 500); terrain is unaffected. Cost, uncapped:
~0.4 ms a frame at spawn, ~0.6 ms over the densest forest.

**The first level's reach is a player's option** (Graphics, "Tree detail
distance", 30-150 m, 60 by default (was 45), saved; `--tree-lod0 <m>`), against the
coarser crown's long stray cards on a skyline and its pop. It is the CAMERA'S
alone: the shadow passes stop at `cast_lod0` (45 m, `--tree-cast-lod0`), and
LOD 1 always keeps a band past it (1.3x). Frame at 4K in the densest wood of
seed 0, 45 / 70 / 100 / 150 m: 10.9 / 11.4 / 11.8 / 12.5 ms with FSR at 67%,
13.6 / 13.9 / 14.5 native to 100 m; a meadow 7.9 / 8.1 / 8.4 / 8.6.

**The instance list is edited in place, and only what moved is sent**
(2026-12-22). At a 2 km draw distance it is 15 MB, and it was rebuilt, copied
twice and uploaded whole each time a tile landed (9-12 ms, most of it six
sines a tree for a rotation that never changes) and EVERY FRAME a felled
thing moved. Now rotations come from the tile's worker (`standing_rot`), what
felling owns has a block of its own at the front (`tree_extra_room_`, its empty
places a tree 10,000 km off), so a rolling log rewrites 256 entries, and
`instances_changed` names the run each frame's buffer has yet to get: 2 ms
when a tile lands. The dug-ground checks ask only the trees that have just
landed, or after a dig only the 64 m squares with an edit
(`BrickStore::edited_near`), and a rock found to stand is not asked again at
that edit generation. **Tree shadows dither by the TREE's own hash**, not its
place in the list, which re-rolled every shadow in the wood as a tile landed.

**The instance list has a CAP and a cap cuts its END** (`TreeRenderer::
kInstanceCap`, 262,144 since 2026-12-18). A felled tree, its stump, its
logs and the crown's clumps ride in the same list as the standing trees
(`set_tree_extras`), and they used to be appended LAST: at a 2 km draw
distance, once phase 6a/6b thickened the woods, a player's world held
135,808 standing trees against the old 131,072, the cut took every felled
thing, and a tree vanished the moment it was chopped while its body, dust
and trample carried on. Felled things go FIRST now, and a list still over
the cap keeps the NEAREST standing trees (`update_trees`' nth_element, only
on a list that is over). The shot report's `trees:` line prints standing,
felled, the cap and what was cut. A still now draws a loaded save's felled
trees too (`felling_draw`, after `load_world`): they reached the
renderer only from a frame of play, which a still never runs. `--fell` takes
`BIOMES_FELL_SPECIES=<index>` to fell the nearest tree of one species.

**Trunks stand on roots** (`root_flare` in `tree_mesh.cpp`): a lobed tube
round the base, from 0.6 m under the ground to 3.5 x the trunk's radius +
0.25 m up, widening concave to (1 + 0.85 x `shape.roots`) at the ground in
4-6 buttress ridges of random strength, normals from the lobes' own slope;
the strongest send a root out along and into the ground. Its randomness is
a COPY of the tree's generator, so every tree keeps its branches.
**The flare was BLACK, and its winding was why.** The bark shader flips
the normal of a back face (`ps_mesh`, for double-sided cards), and the
flare's rings run counter-clockwise where `tube()`'s run clockwise:
wound like `tube()`, every face of it was a back face, its normal pointed
into the trunk, and it shaded black -- a dark skirt with teeth where it
poked through. The first "fix" chased the teeth (an inset too shallow for
the trunk's facets: the middle of a flat face is cos(pi / sides) of the
radius out, 5% in at ten sides, 13% at six), was judged on a still where
the black base passed for shade, and missed it. Both are fixed; the inset
is now the facet depth + 3%, and each ring follows the trunk's axis.
Hand-built geometry on this shader: wind it as `tube()` does, and check a
SUNLIT close-up.
archetypes.json `shape.roots`: beech 1.5, oak 1.3, willow 1.1, maple and
spruce 1.0, fir, alder and snag 0.9, pine 0.8, birch 0.5, scrub 0.
Presentation only (validate's golden hashes unchanged); walking cost within
noise. The flare is bark, in the casters like the trunk.
**On a slope the flare is BENT onto the ground** (2026-12-19, trees.hlsl
`flare_bend`). A tree stands on the real surface at its centre, and the
flare reaches a metre or more out and only 0.6 m under, so on a slope its
downhill side and roots stood in the air. The tree field's workers take each
tree's ground slope from four 2.5D heights a metre round it (`TreeField::
ground_slope`, capped at 1.5; zero for a tree settled into dug ground) and it
rides in the instance's `axis_hi`, unused by a standing tree or a stump;
everything below the cut (`kCutHeight`) is lifted onto that plane -- fully at
and under the ground, fading to nothing at the cut, so a stump and the log
cut from it still meet -- with a little extra drop by distance out
(`kFlareSink` 0.25) for a convex slope. The NORMAL goes through the same
map's Jacobian: unturned, a buttress stretched down a 0.7 slope shaded as a
pale flat slab. A stump keeps its tree's slope. Worked out from the rest
position, so the prepass, every shadow pass and both frames of a motion
vector agree. No seed, hash or collider moves; `BIOMES_NO_FLARE_BEND=1` is
the A/B. Every shot report now prints each nearby tree's ground slope and
the steepest big rooted tree within 300 m, which is how to find a subject
(seed 0: an oak at (365.8, 43.0, 443.0) on a 0.72 slope).

**Distant leaf cards are solid clusters, not a halftone.** Once a card is
too small for its leaves (`blur * 6`, ~30 m on), its coverage used to be
the pattern's average tested against the screen-fixed dither: the dots
stayed still while the leaves slid under them, so TAA dropped its history in
motion and mid-distance crowns went see-through and blurred; and every card
tested against the SAME screen pattern, so overlapping cards kept the same
pixels and a crown never got denser than one card. `leaf_cluster`
(`leaf.hlsli`) takes over on that switch: per-card value-noise blobs at a
fixed 0.5 cut, set so a card keeps leaf_coverage's own 55%.
**Willows are the exception, and were a regression twice.** Blobs on a
tall strand card read as fat painted tongues; streaks within it as
hatching; one solid strip per card as blocks. A willow's `narrow` cards keep
their own sharp leaves at every distance, cut at 0.5 -- fixed to the card,
so TAA averages them into a soft curtain. And the willow's LOD 1 was a
DIFFERENT TREE: 4-5 branches a limb and one strand 1.7x as wide where LOD 0
had 7-8 and three, so it drew a different number of randoms and every
branch after the first moved. Now both levels have the same branches and
the same three strands, each from a generator of its own (`srng`, one
draw from the tree's), so the far level's fewer, longer cards hang where
the near level's do. Cost: +0.25 ms walking in a willow wood. Sky through the
crowns' upper third of a woodland still: 10.7% before, 10.6% after. Lit pass
only -- the shadow casters keep `leaf_coverage`. Walking cost within noise. The level cross-fades and far
fade still dither on the screen (walking per frame), and the grass's clump
cards fade against the blades the same way.

**What a wood costs at 4K, and the depth prepass.** `--shot ...
--gpu-profile [frames]` is the instrument (`gpu_profile.h`): `<shot>.gpu.txt`
gives the frame's GPU time as it runs (first to last timestamp), then every
pass timed alone behind a NULL UAV barrier (so the passes serialise), the
pipeline statistics of each draw (PS invocations are the overdraw actually
PAID, after early depth), and one frame through counting variants of the tree
pixel shaders (`ps_mesh_od`, `ps_impostor_od`: per pixel, fragments
rasterised and fragments surviving the dither and leaf tests, leaf and
impostor shares) with a heat map, `<shot>.overdraw.bmp`. The test view is the
densest stand of seed 0 (`validate --tree-sites 0`: (-704, -448)),
`--cam -704 33.1 -448 0 0 --res 3840 2160` -- the eye height from `--pick`,
because `--ground` put it inside an overhang and the first profile measured
trees hidden behind rock (0 PS invocations, which is how it showed).
`tools/profile/prof_ab.ps1 <label> "<flags>" [res] [cam|none]` runs one variant.
- **Where it went, before**: 24.1 ms a frame, 6.8 without trees. The camera's
  LOD 0 draw alone 8.6 ms at **13.1 PS invocations per screen pixel**: 42
  fragments rasterised per pixel, max 261, and 14.9 surviving the leaf test
  per covered pixel, every one fully shaded (PCSS, GI, local lights) and
  then painted over. Tree shadow casters 3.9 ms (cascade 0's LOD 0 2.0, its
  LOD 1 1.2). Terrain 3.5 ms, mostly ground later hidden by trunks. Not the
  cause: distance (`--tree-distance 200` 24.0), impostors (alone 7.9),
  foliage (`--no-foliage` 24.0), the level (LOD 0 only 18.4, LOD 1 only
  17.3, `--tree-lod0 0` 20.3 -- LOD 1's cards are fewer but larger, the
  same layers per pixel). `--no-shadows` 16.4.
- **The depth prepass** (`record_prepass`, before the terrain;
  `--no-tree-prepass` and the Trees tunable for A/B): the mesh levels drawn
  depth-only with the dither, cut and leaf tests (`ps_mesh_depth`), then
  colour over that depth with EQUAL, no depth write and
  `[earlydepthstencil]` (`ps_mesh_eq`, no tests: depth already said). Both
  run the SAME vertex shader so the depths match bit for bit; a uniform
  `depth_only` flag skips the vertex GI in the prepass. Impostors stay one
  ordinary pass. Colour LOD 0 went to 0.76 invocations a pixel, and terrain
  drawn after the prepass 3.5 -> 1.7 ms. 22.4 -> 16.3 ms.
  **Underground the terrain goes first.** Looking level along a tunnel the
  whole wood overhead is in the frustum, and the prepass rasterised and
  leaf-tested its cards over half the screen before the rock that hides
  them all was drawn: the LOD 1 prepass 2.89 ms at 4K, the frame 14.9 ms.
  With the eye's open sky (`HeightGi::camera_open`, geometric) under 0.3
  the terrain draws before the prepass and its depth rejects them: 0.25 ms,
  the frame 11.5. The colour pass tests EQUAL, so the picture is the same
  (two runs of one order differ as much as the two orders).
  `BIOMES_TREES_FIRST=1` keeps the old order. `--gpu-profile` also prints
  the wall clock a frame (a still's frame waits for the GPU, so wall minus
  GPU is the CPU's share).
- **Level-major draw slots**: every model's LOD 0, then every model's LOD 1
  (`tree_cull.hlsl`'s `mesh0/mesh1`). Interleaved per model, a far LOD 1
  drew before the near LOD 0 in front of it; 24.1 -> 22.4 without the
  prepass.
- **The leaf test was the cost, not the raster**: with a trivial test the
  prepass's LOD 0 is 1.4 ms against 4.65. Three fixes, in `card_coverage`
  and `leaf.hlsli`: the clusters blend in from a tenth of the way (k was
  never 0 -- ~0.02 at 10 m at 4K -- so every near leaf paid for both
  patterns): 4.65 -> 4.12. Fragments where the card's round rim is under
  0.5 return before the leaves -- 36% of a card, EXACT, since every pattern
  is scaled by the rim: 4.12 -> 3.10 (it barely helps the shadow casters,
  whose 40-texel cards put corner and middle in one wave). One hash per
  leaf cell, three 10-bit draws, where it was three hashes of three integer
  multiplies each: 3.10 -> 2.51, and cascade 0's casters 1.95 -> 1.33. The
  leaves land elsewhere; shape, size and density are the same (mean luma of
  the 4K still 101.55 both).
- **Cascade 0's LOD 1 casters take the card path** (`ps_mesh_shadow`, packed
  bit 29): a tree past 45 m is in cascade 0's box but its shadow mostly
  lands past the 28 m slice. 1.16 -> 0.33 ms.
- **After**: 12.3 ms at 4K (prepass off, the rest kept: 18.9); 1440p 7.9
  (11.6 without the prepass); spawn at 1440p 6.9 against 9.1 -- the prepass
  wins in thin woods too. Remaining at 4K: post chain 3.3, prepass 3.0,
  tree shadow casters 2.3 (cascade 0's LOD 0 1.3), terrain 1.7, tree colour
  1.3. Cracks 0, as before.

**The leaves come from a BAKED MASK, not from arithmetic per fragment**
(2026-12-13; `leaf_mask.hlsl`, `TreeRenderer::bake_leaf_mask`,
`mask_coverage` in trees.hlsl; `--no-leaf-mask` and the Trees group's
"Baked leaf masks" for A/B). The trees' depth prepass and their first
shadow cascade tested every leaf fragment against leaf.hlsli's procedural
pattern -- a hashed leaf per grid cell in two layers, or two octaves of
value noise for the far clusters -- once per card layer, many layers deep.
**That arithmetic, not the fill, was the cost**: a cheap pattern that kept
the holes took the prepass 1.37 -> 0.36 ms (LOD 0) and 1.77 -> 0.48 (LOD 1)
at the same fragment count, which every crown experiment before it (cores,
thinning, draw order) had missed. The SAME functions now run once at
startup into a Texture2DArray -- broad leaves, a willow's and needles, 16
variants each, 512^2 RGBA8 with every mip baked from the pattern
supersampled over its texel, ~64 MB, 9 ms -- and the tests read it: R the
near leaves, G the cluster field, the rim, the hand-over and the cuts as
before. A card picks its variant from its seed, so the leaves are the same
shapes in a different arrangement. Its SRV is at heap slot 76 (t7). **The
shadow test needed an `if`, not `?:`**: HLSL evaluates both sides of a
ternary, which would have kept paying for the pattern it replaces.
Measured on bob1's hut view at 4K: tree work 5.18 -> 3.05 ms at 12:00 and
5.50 -> 3.28 at 22:00, the GPU frame 11.90 -> 9.81 and 12.18 -> 10.23;
the LOD 0 prepass 1.37 -> 0.51, LOD 1 1.75 -> 0.69, cascade 0's casters
0.51 -> 0.30; invocations a pixel unchanged (5.75 / 6.55), mean luma the
same to 0.1 level on every view, conifers checked on seed 0, and the
frame-to-frame change with the wind running 0.837 against 0.874 (the
mipped mask is a little steadier). Willows were not looked at: none grows
near seed 0's spawn or bob1.

**Broadleaf crowns wear PHOTOGRAPHED leaves** (2026-12-22, not yet played;
`tools/textures/build_tree_leaves.py`, archetypes.json `shape.leaf_card`;
`--no-photo-leaves` and the Trees group's "Photographed leaves" for A/B).
Beside the scanned bark and the photographed bushes the hashed ellipses read as
confetti. The CC0 leaf scans (oak, maple, hornbeam for beech, ...) are laid out
as boughs, 8 kinds x 4 variants, by the undergrowth's own baker; the willow's is
a strand. **What was tuned stays**: a card is filled to the procedural pattern's
own coverage (0.444 of its disc, the willow's 0.181), its far cluster field is
the same noise, the impostor bake is untouched, and its colour is a RATIO to its
own mean on the species' authored `leaf` -- mean colour of three views within
0.7 of a level. Coverage and a normal follow the procedural layers in the leaf
mask array (from layer 64); colour and thinness (veins against the sun) are an
array of their own (t9, `kLeafColourSrv`). ~90 MB. Conifers keep their needle
sprays. No pack: the procedural leaves, and startup.txt says what to run.
4K in the densest wood 12.7-12.9 ms against 13.1-13.2 without; frame-to-frame
change in a 5 m/s wind 1.83 levels against 3.10.

**Conifer needles are baked SPRAYS** (2026-12-18; leaf.hlsli
`needle_spray`, leaf_mask.hlsl, `needle_tuft` and `build_conifer` in
tree_mesh.cpp). A needle card used to be a twig with nine evenly spaced
chevron strokes clipped to a disc -- every card in a crown the same fishbone
plate, read up close as geometry. The mask now holds FOUR categories (~85 MB,
40 ms to bake): broad leaves, a willow's, a FROND (fir, spruce, cypress: a
main twig, ten pairs of side twigs shortening to the tip, the longer ones
branching again, short needles in two ranks on all of them) and a pine TUFT
(a whorl of nine to twelve short bottlebrush shoots round a leader, bare at
their base). Every needle is jittered in angle and projected length, which is
a ring of needles flattened onto a card. G is the spray's SILHOUETTE, so a far
card keeps a frond's shape instead of a blob (the near leaves fade into it too,
where broad leaves fade to their 0.55 average), and B A a needle's normal tilt
across the card: a needle is round, and `mesh_pixel` adds the tilt in the
card's own frame (from the uv derivatives) on top of the crown-shaped normal
the vertex carries ("Needle normals", Trees group, `--needle-normals <k>`, 0.6;
0 lights a spray by the crown alone). The style rides in the VERTEX KIND, so no
struct grew: `mesh_vertex` adds 0.25 x the species' `needle` (SpeciesLook's
spare word, 1 for the `pine` form) to a needle card's kind 2, and every
`kind < 2.5` test still calls it foliage. Only a unit that defines
`LEAF_NEEDLE_SPRAYS` gets the sprays. The layout changed with it: a
frond lies along its branch, one card nearly flat and at LOD 0 a narrower
second rolled steeply to one side -- a V of two flat-ish cards read as well and
cost the first shadow cascade **53% more fill**, because seen from the sun a
steep card is a sliver. A pine's limbs grow side branches over their outer
part, each ending in a tuft of cards whose plane holds the shoot, turned up.
**Measured** at 4K in a spruce stand (`--cam -5 22 3945 0 0.12`, seed 0):
the frame 8.90 -> 9.00 ms (tree passes 3.88 -> 4.35, terrain 0.56 -> 0.36 as
the denser crowns hide more). **Four sprays a pine was too few**: with four or
five shoots a tuft read as fingers, a palm's frond; and a tuft of three long
feathers radiating was a palm from a distance. `BIOMES_TREE_SPECIES=<index>`
draws every standing tree as one species (pine 6) -- drawing only -- because a
species that grows as a few among taller trees cannot otherwise be looked at:
seed 0's pines stand under 40 m spruces and over-topped by oaks.

**A tree LOD budget was built and DROPPED** (2026-12-13): one smoothed
scale on both LOD switch distances, eased in (to 30 m and 114 m) while the
camera's cull summed more than 7 screens of mesh-tree area, overlaps
counted. It saved 1.0-1.1 ms of tree work on bob1's hut view at 4K and
looked fine in play, but moved trees' detail with the view for a modest
saving, and the leaf pattern's arithmetic (below, and docs/gaps.md) was the
bigger and invisible lever.

**Crown cores were built and REMOVED** (2026-12-13; git tag
`crown-cores-last`). A crown of cards is ~24 layers deep and the trees'
discarding depth prepass paid its leaf test on every one. A solid, lumpy
core inside each broadleaf crown, drawn first in the prepass with a pixel
shader that never discards, let the hardware's coarse depth test reject the
cards behind it -- which no draw ORDER could do (see "The frame profile"):
on bob1's hut view at 4K tree work went 5.13 -> 4.24 ms with LOD 1 cores
and to 3.50 with LOD 0 cores too, the LOD 1 prepass 6.5 -> 3.4 shader
invocations a pixel. **It passed on stills and looked plainly wrong in
play**: big low-polygon masses that flickered in and out. Two causes, worth
knowing before anyone tries it again. A core cannot DITHER (its whole point
is a pass that does not discard), so it cannot cross-fade with the cards at
the LOD switches and had to pop in at a hard threshold instead; and it does
not FLUTTER with the cards, so in motion it reads as a rigid shape behind
leaves that move. **A still cannot judge a trees change**: stills are
frozen and taken at one distance, and both faults are about change over
time. Every shot report keeps the six nearest trees, for framing a tree
still (`--pick` marches the terrain and never hits a trunk).

**Felling, and what a felled tree is worth** (`TreeFelling`, tuning in
items.json's `logs` block -- gameplay data, outside the golden hash).
Trunks within 40 m of the player are static capsules; a click swings the
tool's WEDGE from the head (the swing volume, Creatures and stealth) and
takes the TOOL's `damage` off every trunk and log it reaches unshielded, of which the reference
axe's `chop_damage` (15) is one chop, and a tree has `hits_needed` of them
(2 + one per 6 cm of diameter). The id is marked felled, a stump (static)
replaces its base, and the rest becomes a chain of things:

- **AXES HAVE A TIER AND WOOD HAS A HARDNESS** (2026-12-12). A species'
  `hardness` in archetypes.json (the engine's, outside the hash) is the
  least axe `tool.tier` (items.json) that bites: **1** birch, alder,
  willow, scrub, snag -- the wooden axe; **2** oak, maple, beech -- the
  stone axe; **3** pine, fir, spruce -- no axe yet. A swing at harder wood
  takes nothing, standing tree or felled log alike (`TreeFelling::chop`'s
  `tier`, `kChopTooHard`), and says which axe would ("Too hard for this
  axe -- it needs a stone axe", named from the item table, so a new axe
  names itself). Tier 0 gates nothing: every test that calls `chop` with
  the reference damage keeps working. **Damage is set by measurement, not
  by ratio**: `--fell` prints a `swings by axe` table over every standing
  tree round the spawn and FAILS unless the wooden axe's median tree it can
  fell takes 6-7 swings and the stone axe's 3-5. Measured on seed 0 (5,542
  trees): the wooden axe, 18 a swing, fells the 1,826 birches in 5-8
  swings, median **7**; the stone axe, 53, fells all of them in 2-4,
  median **4** -- the median start tree is an OAK at the 14-chop cap (210),
  which is why 1.6x the wooden axe (29) gave 7 and not 4. A birch then
  takes 3. `--fell` now swings the STONE axe and picks its tree within that
  tier, so its subject is the oak it always felled.

- **A tree goes over on a HINGE at its stump, down its own lean.** A felled
  log used to be a free rigid body given a 0.35 rad/s kick, and a free body
  turns about its CENTRE OF MASS, which is halfway up the trunk -- so the
  butt swung out from under it the moment it was cut and the whole thing
  read as a kick rather than a topple. It is now pinned to the stump by a
  Jolt hinge about the horizontal axis square to the fall
  (`PhysicsWorld::add_hinge`), released once it has tipped
  `hinge_release_deg` (45) and slips off. Measured, in `--fell`: the butt
  drifted **0.845 m** while still under 20 degrees as a free body,
  **0.000 m** hinged. The nudge is `topple_spin_rad_s` (0.05), only enough
  to break an upright tree's equilibrium, since a pendulum balanced exactly
  on its end never falls; gravity does the rest, slowly at first and faster
  as it goes. It reaches 10 degrees at 1.2 s, 45 at 2.5, 80 at 2.9, the same
  to a tenth over four runs -- hinging made the fall repeatable as well as
  right.
  **It falls the way it LEANS.** Every tree is planted with up to three
  degrees of lean of its own (`tree_standing_rotation`), so that is already
  a direction of its own, and it is the one direction gravity helps a hinge
  go. The axe no longer steers it at all: being able to aim a fall by
  walking round the trunk was most of what made it read as a shove.
  `topple_heading` is the fallback for a tree that stands too straight.
- **A BLASTED tree is torn out, not cut** (`TreeFelling::blast`, ADR-015's
  breach). Inside the rim, `fell(..., uprooted)` leaves NO stump -- the
  ground it stood in is about to be dug away, and a static stump would hang
  in the air over the crater -- and the log runs from the root; the body is
  then given a velocity up and out (up to 18 m/s, hardest at the middle,
  a per-tree share so a wood does not leave in one sheet) and a tumble away
  from the middle. Out to 1.6 x the rim a tree is KNOCKED over outward.
  Everything after is the ordinary felling. **`set_body_velocity` wakes the
  body now**: Jolt does not, and the first blast's trees stood where they
  were with a velocity nobody integrated. Measured (`--crater-test 90 15`):
  121 torn out and 159 knocked over in 14 ms, low ends 12.5 m up, wood out
  to 96 m from the middle against a 45 m rim; `--fell` and `--fell-chain`
  pass.
- **A KNOCKED tree is thrown, not hinged** (`fell`'s `knocked`). A tree
  brought down by another is being driven somewhere it may not want to go,
  and a one-axis hinge simply refuses to go against the lean: forced across
  its own two degrees, a 24 m tree stood at three degrees off upright for
  as long as anyone watched. Working out a nudge big enough to carry it
  over its lean was tried (the rod's barrier, sqrt(3 g (1 - cos phi) / L))
  and was still not reliable. So a knock gets a free body and
  `knock_spin_rad_s` (0.35) -- which is also what being hit by three tonnes
  of oak amounts to, butt and all.
- **What falls is a tree; what stays is a trunk.** Mid-fall the body is the
  WHOLE TRUNK, cut to top, which is exactly what is drawn until the crown
  sheds. It used to be the bole plus a 6 kg/m^3 sphere for the crown, and
  that sphere is 5.7 m across on a big tree and sits 15 m up -- right where
  its neighbours' own trunk capsules are. **A tree in a wood was created
  already jammed against three of them**: as a free body it shoved its way
  out, which was the other half of why the butt jumped, and pinned to its
  stump it could not fall at all. A trunk-thick capsule passes between its
  neighbours' crowns, which carry no collision anyway, and still meets
  their TRUNKS, which is the collision worth having; the LENGTH is the
  whole tree's, so it swings at a 24 m tree's rate rather than a 6 m
  bole's. Proved by removing the sphere as a one-off and watching the same
  tree fall.
- **The crown is a TENTH of the mass, not half of it** (items.json's
  `logs.crown_mass_share`, 0.1). The falling body is two capsules in a
  compound, not one: the bole at wood's 650 kg/m^3, and the band above it
  -- branches, twigs and leaves, mostly air -- at whatever density gives it
  that share. The two overlap by a diameter, because a capsule spanning
  [a, b] is only full width between a + r and b - r and two laid end to end
  pinch the trunk to a point where they meet; overlapped, the hull is the
  same unbroken cylinder it was, so nothing about the collision changed.
  As ONE uniform capsule the crown weighed as much as the bole under it,
  which put the centre of mass at half the height instead of a third: the
  fall was slow and the thing had far too much angular momentum to shed
  once it was down. Measured on `--fell`'s 14.5 m test tree: 45 degrees at
  1.9 s against 2.1, 80 at 2.2-2.6 against 2.5, and it comes to rest
  **3.1-3.9 s** after the cut against 9.2. `crown_mass_share` 0.5 is the
  A/B: it is about what a uniform capsule gave.
  - **0.05 was tried and was worse, for a reason since fixed.** A lighter
    crown is a lower moment of inertia about the butt, so the tree falls
    faster and lands HARDER -- and at the time `impacts_frame` charged a
    blow 0.5 x the BOLE's mass whatever had struck, so the crown's own
    mass never entered it and the chain went UP: 4 trees in four runs of
    four, 1405 health, against 0.1's usual 3. The cost was not monotonic
    in the share, which is worth remembering about any number that feeds
    both the motion and the damage: sweep it rather than reason about it.
    The blow's mass is the body's own now (below), so the share and the
    chain pull the same way; 0.05 has not been re-swept since, and the
    clumps did scatter further and far less predictably (0.1-3.3 m against
    0.1's tight 1.2-1.7).
- **It sheds the crown THE MOMENT THAT CROWN MEETS THE GROUND**, which in
  the open is the first thing a falling tree touches at all: the body is
  swapped for the bole's shape alone, keeping pose and motion, and the
  crown becomes DEBRIS. On the test tree that is 2.2-2.3 s after the cut,
  about 80 degrees over, where before it waited for the log to stop moving
  (`shed_after_s` is now only the fallback for a tree hung up in its
  neighbours that never reaches the ground). Shedding on a TILT was tried
  in the first version and is still wrong -- it left a 23 m tree with a 7 m
  trunk in mid-air, sweeping nothing past 7 m.
  - **Only a contact on the crown's own band counts**, measured by taking
    the contact point into the model's frame and comparing with the bole's
    top. Any contact at all is too blunt: a hinged tree rubs its own stump
    on the way over, and a tree knocked down by another is struck ON ITS
    TRUNK by the faller -- neither takes a twig off the top.
  - **... and only against the GROUND, not against another prop**
    (`Touch::prop`). A tree falling through a wood tangles with its
    neighbours and breaks limbs on them; it does not shed its whole canopy
    on the first one -- and the canopy is also the only part of it that
    reaches a tree fifteen metres away, so a faller that sheds on a
    standing trunk is a bare bole by twenty degrees and knocks nothing
    down at all. That was measured: the chain went to 0 trees. Gating on
    the tilt instead (45 degrees, the hinge's own release) has the same
    fault more quietly -- the crown passes over its victim before then.
  - **`impacts_frame` runs BEFORE the shed**, so the frame a crown sweeps
    into a neighbour still swings the whole tree at it.
  - **The bole is given the velocity of ITS OWN centre** (`body_point_
    velocity` at its midpoint), not the whole tree's. They are metres
    apart along the trunk, and handing a new body the speed of a point it
    no longer contains is the difference between a trunk settling and one
    launched -- which did not matter while the crown came off a log lying
    still, and does now.
  - **Jolt tells it: a `ContactListener`** (`PhysicsWorld::watch_contacts`,
    `touches()`). Only watched bodies are recorded and `note_contact`
    returns on one relaxed atomic load when nothing is watched, so a world
    with no tree in the air pays nothing. A SPECULATIVE contact (negative
    `mPenetrationDepth`: Jolt looking ahead, and the step may not change a
    velocity at all) is not a touch -- a canopy exploding a few centimetres
    above the ground is the failure that rules out. `remove_body` drops the
    watch, because Jolt reuses a handle's index.
- **Nothing damps a tree going over.** While hinged the body is set to
  0.05 linear and 0.02 angular damping, and `release_hinge` puts back the
  0.6 a landing log wants (`set_body_damping`). Near the vertical gravity's
  torque is almost nothing and 0.6 is the dominant term: it was the first
  suspect for a tree that would not fall, and the measurement that cleared
  it -- undamping changed nothing -- is what pointed at the crown sphere.
- **Debris** is `debris_pieces` (3) clumps of the crown: a band of the same
  mesh on a light **ICOSAHEDRON**, spilled off the top at `debris_toss`
  (0.6) of the speed it had there, which falls, stops, lies there
  `debris_rest_s` and fades over `debris_fade_s`. The shape is the log's
  argument again -- a sphere is the perfect roller and damping cannot stop
  one on a slope, where twenty faces have to be climbed over. A regular
  icosahedron sits still on anything under 21 degrees (atan of the face's
  inradius over the solid's, 0.382), within a degree and a half of the
  octagonal trunk's 22.5, and its vertices are ON the nominal sphere so the
  hull is strictly inside it and clumps that did not overlap still do not.
  **Measured** (`--fell`'s `the crown:` line, which records each clump as
  it stops): as spheres they rolled **8.4 m** from where they came off the
  tree on average, worst 11.6, still going after 3.7 s -- the crown ended
  up nowhere near the tree. As icosahedra, **0.5-2.4 m**, stopped in about
  a second -- and **1.2-1.6 m on average, worst 1.9, in about 3.4 s** since
  the crown comes off against the ground rather than off a log already
  lying still: a clump leaves at `debris_toss` of a tip doing eight metres
  a second, so it scatters ahead of the fall instead of spilling off the
  top. **A clump's body still goes the moment it stops** (under
  `kDebrisSlow` for `kDebrisSlowFor`, or after `kDebrisAir`), because
  nothing needs to collide with a fading clump and a rolling one keeps
  knocking the log awake. The angular damping stays at 0.9 where the
  trunk's came down to 0.5: a tangle of foliage really is a parachute, so
  drag is honest there in a way it is not for a solid bole. Debris is never
  saved and never stamps the navmesh: it is a moment, not a thing.
- **A trunk is firewood in waiting.** Every PIECE of one carries health
  (`health_per_m3` of its own wood, never under `min_health`) in the axe's
  own currency. Chop a whole log through and it breaks in two at
  `split_at`; chop a half through and it comes apart into `billets` rounds,
  as many as it takes for none to be longer than `billet_max_m`. The
  pieces are the chain: 7 swings to split, 5 to billet, in `--fell`.
- **The rounds are not what you pick up: they FADE and leave BUNDLES**
  (2026-11-29, ADR-009 decision 12b). A round was a band of the species'
  trunk at whatever radius it happened to have up the tree, so the four
  pieces of one log were four different objects; wood should look like
  wood whatever it came out of, and the same bundle is what a destroyed
  wooden wall will leave. So billeting marks each round `fading` (gone
  over `kBilletFade`, 0.7 s, with a burst of chips over it) and reports a
  `Dropped` where it stood; `TreeFelling` knows nothing about items, and
  the caller drains `dropped()` into `engine/props/drops.h`. **E** picks a
  bundle up for `wood_per_m3` of the round's volume (`wood`, items.json).
  `aim_wood` and `take_wood` survive for whole logs and halves and are
  unreachable in play.
  **The cost of this is real and worth knowing**: a round of firewood was
  the best subject the bump mechanic had (111 kg, short, shoved metres by
  a sprint), and there are no rounds now. Logs and halves remain, and at
  0.34 m across the player CLIMBS one as often as shoves it.
- **Nothing new is modelled.** A piece is drawn as a BAND of the species'
  own mesh -- `kTreePiece` in the instance's packed `mode` -- with the
  cut's own disc moved to each end, scaled to the trunk's radius there and
  set on the trunk's AXIS, which wanders as it rises (`trunk_axis_at`, the
  profile `build_trunk` now keeps on the mesh): a disc on the model's
  centre line sits a third of a radius off the opening at the top of a tall
  trunk. Debris is `kTreeDebris`, the same band of the crown instead:
  branches and leaves, no discs. The band is cut per pixel on `local_y`, so
  the pieces of one trunk never overlap. `TreeGpuInstance` grew 48 -> 80
  bytes for the band, the discs and the axis; the fade rides in `mode`'s
  high bits as the share of pixels to throw away, so a zeroed instance is
  still an opaque standing tree.
- **A log is an EIGHT-SIDED PRISM to physics, not a capsule.** A capsule is
  a perfect roller, and no amount of friction changes that: in rolling
  without slipping the contact point has zero relative velocity, so Coulomb
  friction does no work there and cannot dissipate anything. What stops a
  real log is ROLLING RESISTANCE -- the contact patch deforms and the
  normal force acts ahead of the contact -- and the textbook derivation of
  that is a polygon having to lift itself over each edge. So the polygon is
  the model, not a stand-in for it: the bark ridges, the knots, the sinking
  into soil and the 5 cm stones nobody will ever place all arrive as one
  height barrier at the contact, and `sides` is where they are paid for.
  An *n*-gon stays where it is on any slope under pi/n -- 22.5 degrees at
  eight sides, tipping beating sliding, which needs 35 -- and a moving one
  loses the normal component of the impact at every facet. The faces are
  circumscribed, so the drawn trunk is inscribed in the shape (+8.2% of r,
  1.8 cm on a 0.22 m trunk, under the 0.5 m voxel). **`sides` trades
  "stays put" against "rolls smoothly"**: 8 bumps 18 mm per facet, 12 would
  bump 7.8 mm and stop at 15 degrees. Before it, `--fell`'s log was still
  turning at 3.7 rad/s twelve seconds after it fell -- the old crown sphere
  had been what wedged it, and nobody had noticed.
  **Angular damping is 0.5 and friction 0.7**, both lowered once the prism
  was carrying the load: 1.6 was picked while fighting the capsule, which
  damping cannot stop at all, and it left a log stopping limply on steep
  ground; 0.9 of friction is high for wood on soil (0.6-0.8) and was the
  difference between a round of firewood that can be shoved and one that
  cannot. On top of both, a piece that has been under `kRestSpeed` for
  `kRestFor` is told it has arrived (`rest_body`: zero velocity,
  deactivate) -- it stays dynamic, so walking into it, chopping it or
  splitting it wakes it again, and the near-field of a prism still
  micro-jitters on a contact without it.
- **The player moves what is lying about by WALKING INTO IT** (items.json's
  `player` block). A new contact with a dynamic prop hands it an impulse of
  `bump_transfer` (1) x the character's 70 kg x the closing speed, applied
  horizontally at the contact point: `PhysicsWorld::bumps()`. Only a FRESH
  contact, only above `kBumpMinSpeed` (0.6 m/s, slower is a lean), only on
  a normal within 45 degrees of level (standing on a log must not punt it
  into the ground), and not again for `kBumpCooldown` (0.35 s), so a
  contact that chatters cannot machine-gun it and holding forward is not
  the same as backing off and walking in again.
  **The distance goes as the SQUARE of how fast you came in**, because the
  impulse is linear in the approach and the slide that follows is
  v^2 / 2a. That quadratic IS the mechanic, and it needs no new key --
  walking, jogging and sprinting are already three speeds. Measured on a
  111 kg round, per knock: a walk **0.1-0.19 m**, a jog **0.7-1.5 m**, a
  sprint **2.3-5.6 m**; a 382 kg bole takes the same jog knock and goes
  0.1-0.37 m; a three-tonne oak gets 3 mm from a sprint and is right to
  ignore you. `bump_transfer` 0.6 was tried as the honest discount for a
  body that buckles rather than a billiard ball, and made WALKING into a
  log worth a centimetre a knock -- the one thing this exists for -- so it
  is 1, which is also exactly what a controller that stops dead loses.
- **A FORCE cannot do this, which is why the first version could not.**
  `mMaxStrength` is a force cap: `HandleContact` works out the impulse
  needed to match the character's velocity and then clamps it to
  `mMaxStrength * dt`, 21.7 N s a frame at 1300 N. The ground takes
  mu m g dt back every frame, 19.1 N s for a 167 kg round at mu 0.7. So
  below the breakaway force NOTHING ACCUMULATES: walking into a log a
  hundred times did exactly what walking into it once did, and the only
  way to move anything was to hold contact and out-push friction. That is
  why a rule had to exist suppressing Jolt's 0.4 m stair step-up over
  loose props (so contact could be held at all), why `--fell` passed three
  runs in five, and why it is all gone. **Clambering over logs is fine
  now.** An impulse has no threshold: every knock moves the log something.
- **The sustained heave is KEPT, for what cannot be clambered.** Leaning on
  something builds from `push_newtons` (400) to `heave_newtons` (1300)
  over `heave_ramp_s`, costing `heave_cost` (7) stamina a second scaled by
  the weight strained against (0.4-2x of a 400 kg reference); out of
  stamina there is only the nudge. The two regimes never need to know
  about each other. Against a 0.33 m bole it is now moot -- the player
  climbs it instead, which is allowed -- but a big oak's bole is 0.7 m
  across, well over the step-up, and there the lean is all there is.
  **Nothing exercises it**: see gaps.md.
  The arithmetic of what gives: rolling a piece over one facet of its
  prism takes about tan(pi/8) m g = 0.414 m g and SLIDING it 0.7 m g, so
  rolling goes first, which is what a wheel is. A 111 kg round wants 451 N
  to roll, a half 776, a 382 kg bole 1552, a three-tonne oak 14 kN.
- **The one lie: Jolt's character does not rebound.** It hands the log its
  momentum and then simply stops, so the player's own momentum vanishes
  with no stagger, no knockback and no cost. Normal for a kinematic
  controller, and the only place this model is dishonest.
- **A falling tree hurts what it lands on** -- the trees still standing,
  and the logs already lying about. Each frame a moving whole log is tested
  against both: its own trunk line, and -- while it still has its crown --
  the crown's sphere, which is what usually reaches. A tree toppling about
  its butt comes down on its branches, and they stop it about 15 degrees
  past the diagonal, so the trunk line never descends onto a neighbour's
  trunk at all. `impact_per_chop` (4000) joules is a chop of damage; a
  felled tree goes down the way it was pushed and strikes in its turn,
  keeping `impact_keep` of its speed.
- **The blow is what it delivered THERE, and three things decide it.**
  Every one of them was a flat number before, and between them they are why
  a wood used to go over like dominoes.
  - **The MASS is the body's at the point that touched**, along the line
    the blow pushes: the collision reduced mass,
    `1 / (1/m + (r x n) . I^-1 (r x n))`, straight out of Jolt
    (`PhysicsWorld::body_impact_mass`). It is not the tree's mass and for a
    long turning thing it is nowhere near it: the crown of the test oak is
    a tenth of its mass eight metres off its centre, and meets **375-820 kg**
    where a flat half of the trunk charged 1535. Measured at the strike,
    and the report prints it.
  - **The SPEED is the CLOSING speed** along the line between the two,
    where the full speed of the point counted before. A crown sweeping PAST
    a trunk at the same height closes on it hardly at all; a crown coming
    down on a shorter tree finds the top of that trunk below it, the line
    tilts upward, and the fall's own speed is the blow. Which way the
    struck tree is SHOVED is a separate thing -- the faller's travel,
    flattened, since a tree goes over sideways and never down.
  - **The DAMAGE follows the peak of the load, not the first touch.**
    `Piece::struck` is a map of what each thing has already taken, as the
    energy of the hardest blow so far, and only the INCREASE counts. A log
    lying against a trunk cannot saw it down, because its energy never
    rises -- which is what "one blow per pair" was for -- but a tree that
    brushes a neighbour at twenty degrees and then bears down on it gets
    credit for the whole load, which is what snaps a trunk. Without it the
    pair's one blow was spent on the graze and the landing counted for
    nothing. `Impact` is one entry per pair too, added to as it grows:
    frame by frame it was thirty records of a health apiece.
  - Two gates keep the standing wood out of it. A blow worth less than ONE
    CHOP is a **graze** -- bark, twigs and spring take it -- so it is not
    recorded and does not start the peak. And a tree that has tipped less
    than `impact_lean_deg` (15) is **leaning, not falling**: crowns
    interlock in a wood and a trunk is pressed against its neighbours long
    before anyone cuts it, so its first contacts are the ones it already
    had. A log on the ground is on its side, so neither gate holds one
    back.
- **And it lands on the PLAYER, which is how people die in their first
  hour.** They are one more target segment -- the capsule physics walks
  them round in, given to felling by `felling_players` before the steps --
  and the blow is a standing tree's exactly. The axe's currency is the
  player's, so the arithmetic needs no scale of its own: a crown worth 99
  health against a sapling is worth 99 against a fresh player's 25.
  Measured (`--fell`'s phase 9): a 15.8 m tree felled onto someone standing
  9.8 m out along it hits at **21.8 m/s on 175 kg = 15.7 kJ, 59 damage**
  -- it kills them twice over.
  - **Every stage of a piece is tested against them**, where only a whole
    bole is tested against trees and logs: a round of firewood rolling
    down a slope should catch someone's legs. The energy floor decides
    whether it is worth anything, and a 111 kg round at 4 m/s is under a
    kilojoule, so in practice nothing but a falling tree or a log with a
    hill behind it does.
  - **Shoving wood about must not hurt**, and does not: the blow needs the
    log to be CLOSING on the player, and a log the player walks into is
    going away from them -- `bumps()` just handed it their momentum.
    `--fell` sets the player as a target through all twenty seconds of
    phases 4-8 and asserts those cost **0 damage**, because this is the
    one thing that would turn the bump mechanic into self-harm.
  - **Only on foot** (`g_walk`): a flying camera is not a body and
    `clear_player` takes it out of the world. Nothing headless sets a
    player at all, so no report can be hit by accident.
  - `felling_hits_frame` hands the blows to `Survival::damage` next to the
    creatures' own, with the red flash. The health goes every frame the
    blow grows; the HUD line is said ONCE, since a tree bearing down on
    someone for a dozen frames is one thing happening and not twelve.
    `PlayerHit` is aggregated per log the same way `Impact` is -- a caller
    that drains it every frame gets that frame's share, one that reads it at
    the end gets the whole blow.
- **A tree a falling one brings down only FALLS** (2026-12-25): the rest of
  that blow is ignored. `Piece::felled_by` is the tree that knocked it over,
  kept by its halves, and that tree's fall cannot hurt it again. Its log is a
  new target with fresh health and the faller is still inside it, so small
  trees had gone from standing to firewood in 0.03 s. Any OTHER falling tree
  may still break it. `--fell-chain` asserts it (seeds 2 and 4 bring a tree
  down; seed 2 passes whole).
- **A log on the ground takes the same blow against its own health**, and
  the chain it already has: enough and a whole one **breaks in two**,
  enough again and a half **comes apart into rounds of firewood**, which E
  picks up. A round is left out -- it is already what a log breaks down
  into. It needs no knock: it is a real body and the contact has shoved it
  already. `split` and `billet` rebuild `pieces_`, so the blows are
  collected and applied after the loop over them, never inside it.
- **Measured** (`--fell-chain`, seed 0 before v52 and before `felled_by`, so
  its own faller no longer breaks that log; repeatable over three runs): a 23.8 m oak is cut at a 10.1 m sapling 8.4 m off. On the way it
  bears down on two big trees at 11.6 and 12.1 m/s -- 29.3 and 27.4 kJ on
  431 and 375 kg -- and **neither goes down**: they take 110 and 103
  health and hold. It fells the sapling it was aimed at (26.3 kJ on 719 kg,
  99 health against its 90), then lands across that tree's own log and
  **breaks it in two**, and both halves **into firewood**; two more trees
  take 68 and 52 health and hold. **8 blows, 1 tree down, 2 down in all**
  -- where the flat half-mass blow took 3 or 4 -- and "4 took a blow and
  held; the worst off needs 7 chops now where it needed 14", which is the
  other half of the point: a tree a neighbour fell against is quicker to
  fell with the axe.
  **The corridor the test looks for is as wide as a CROWN** (10 m, was 6):
  at 6 m the faller swiped big neighbours just outside it, hung up on them
  -- a blow that does not fell simply stops the faller, which is what a
  hung-up tree is -- and never reached what it was felled at. Picking the
  pair by trunk alone is what made the old numbers look like a chain.
- **Tests.** `--fell` is the whole life of one tree in nine phases:
  walking into the trunk, the swings to fell it, the log tipping and
  coming to rest (3.3-3.9 s; it keeps its crown to 2.2 s, where the crown
  meets the ground, and the report's `the crown broke off at` line is the
  check that it was the ground and not the `shed_after_s` timer), shoving
  the whole log and getting nowhere, chopping it in two, chopping a half
  into rounds -- which leave 3 BUNDLES of wood, the rounds themselves
  fading -- E on a bundle (`+3 Wood`, through `Drops::aim`) and the
  bundles back through a save, and walking into the remaining HALF twice
  at each gait to see the knocks scale, and a SECOND tree felled onto the
  player standing 62% of the way out along it (`build/fell_crush.bmp`),
  which is the one phase that can kill them. **Phases 4 and 8 walk in, back off and
  walk in again** rather than leaning for three seconds and seeing whether
  the terrain helped: every run starts from the same stand-off at the same
  gait, so the ground only gets to decide how far the piece then slides.
  That is what fixed the flakiness at its cause -- the lean version passed
  three runs in five, this passes four of four. **And a walk-in stops the
  moment it connects**: holding forward into a log a third of a metre
  across CLIMBS it (Jolt's step-up is 0.4 m and clambering is allowed),
  which swallowed the jog's knock entirely once phase 8's subject became a
  3.4 m half instead of a short round.
  **And phase 8 asserts the KICK, not the slide** (2026-12-10): the
  piece's peak speed in the quarter second after each knock, which is the
  impulse over the mass -- measured jog 0.85-0.97 m/s on the 380 kg half
  against the arithmetic's 0.92, and 0.39-0.52 on the 761 kg bole against
  0.46. Asserting on distance had gone flaky again once the spawn moved to
  a shore: the bole slid further per knock than the half did, one run in
  two. **Phase 9 CUTS its tree down its own lean** (`fell_toward(id, dir,
  false)`), where it had thrown it as a KNOCKED free body in whichever of
  sixteen headings had room to stand: across its lean a knocked tree's
  butt rolled off its own stump's rounded top at 45 degrees and the trunk
  swung 86 degrees round, missing the player by 5 m and phase 10's wall
  with it. `BIOMES_FELL_TRACE=1` logs the fall every quarter second.
  `build/fell.bmp`, `fell_bundle.bmp` (one bundle up close),
  `build/fell.bmp`, `fell_crown.bmp` (shot on the clumps appearing, so it
  is always the moment the crown comes off) and `fell_wood.bmp`. `--fell-save` then `--fell-verify` in a second
  process checks the log is where it rested and the tree does not stand.
  `--fell-chain` drops one tree on another and lists every blow -- one
  line per pair, with the hardest moment of it and what it cost in all --
  then checks the mechanism rather than the body count: a blow landed and
  was worth real damage, a big enough one brought a tree down, a smaller
  one only weakened what it hit (and says how many chops that saved), and
  no log was hurt by the tree that knocked it down.
  `build/fell_chain.bmp`. (A TEST's name matches whole, test_list.h; every
  other flag is still found by `find()` inside a longer one: the
  `--ground` trap.)
- **`--fell` picks a tree with ROOM TO FALL** (2026-12-24): the way it
  leans, 6 m clear either side (a crown's reach, and a run-up to the bole),
  ground under 1 in 5, a trunk of 0.28 m or more (a thinner bole is stepped
  over, Jolt's 0.4 m, with no knock). By standing room alone v52's start gave
  an oak that hung up in its neighbour 39 degrees over, and the walk-ins
  passed under it: "0 kg, jogged into 0 times". Read phase 3's "it lies ...
  degrees off level" first when a later phase reads zeros.
- **What felling throws** (2026-12-14; `FxStats`, asserted by `--fell` and
  `--fell-chain`). **Landing dust**: every ground contact the landing code
  already uses (up to six places a piece, 1.2 m apart) throws `dust`,
  2-6 elements of 0.6-1.6x size from log10 of the landing's half m v
  squared -- six and not nine because a cloud's cost is FILL (one burst six
  metres off is ~0.4 ms of the translucent pass at 4K). **Every piece is
  contact-watched now**, not only a tree on its crown: the bole after its
  crown comes off and every split piece were silent before. **Tree on
  tree**: `impacts_frame` pays chips (at the struck point, flying back the
  way the faller came) and leaves (the faller's crown, and the struck
  tree's shaken out) out of the energy a blow ADDS, a chop's worth at a
  time (`Piece::fx_owed`) -- a blow grows over a dozen frames and a burst
  a frame was a dozen thin sprays; `--fell-chain` asserts at most six
  bursts a blow. The crown breaking up throws leaves off each clump.
  **Rolling**: `roll_frame` charges the prism's rolling resistance,
  tan(pi/8) m g v, against `kRollJoules` (1200) a burst -- grit every
  burst, a small dust puff every other -- so a log at rest throws nothing
  and a kicked one a trail; `--fell` phase 11 asserts both (0 at rest; 4
  bursts from a half set rolling at 4 m/s). The contact listener only
  reports a contact as it BEGINS, so "on the ground" is a touch within
  0.3 s (gaps.md). **A round coming apart into firewood** (`firewood_burst`,
  from `billet`) throws `splinter` (the chip's triangle, on a `disc` ROUND
  THE ROUND'S OWN AXIS -- the log bursting open, where a bite's chips fly
  back at the swinger), `bark_flake` (flat, dark, fluttering down like a
  leaf) and a little pale `sawdust` (the dust card, SINKING), timed over
  the round's 0.7 s fade so it seems to dissolve into the puff;
  `drops_frame`'s old upward chip puff is gone. `--fell` phase 6 asserts it
  (4 rounds: 97 splinters, 32 bark, 7 sawdust).
- F6/F9 save/load `edits.bin` and `trees.bin` in the world's folder (same
  field id; see "Saves and progression").
  **`trees.bin` is format 3**: stumps and pieces, each with its band, stage
  and health. Older saves are refused, as another world's are.
- **Not done**: see gaps.md -- a stump cannot be chopped out, the crown's
  clumps are spheres to physics however they are drawn, and nothing is
  built from the wood yet.

### Far forest: the canopy shell

Past the trees' draw distance the TERRAIN is the forest: lifted to the
canopy and shaded as crowns wherever trees stand. Placing trees is the cost
that grows with area (a CPU decision per 4 m cell), and nothing a kilometre
away needs to be collidable, so the far forest is the placement's
EXPECTATION rather than its draw.

- **The forest map** (`engine/render/forest_map.{h,cpp}`): 1024^2 over the
  disc (~20 m texels), baked once per seed on every core (~380 ms) from
  layer 8's own terms short of the per-cell rolls -- the blend sharpened as
  trees sharpen it, density x patch noise, the species' altitude fit (so the
  treeline is the trees'), shore, slope and rivers. Per texel: cover
  (crowns dropped at random, 1 - exp(-n x crown area)), mean canopy height,
  conifer share, leaf albedo. Heap [70..71], t47..t48 in the terrain's
  table.
- **`BIOMES_FOREST_CHECK=1` checks the map against layer 8 itself**
  (`build/forest_check.txt`): every 16th texel each way, every tree cell in
  it through `tree_at_cell` -- trees grown against trees expected, texels
  the map calls wood where layer 8 grew none (and the reverse), and what
  rejected the cells. It found the visible wrong patches: rivers. Left out
  at first as "narrower than a texel", channels up to ~40 m run through
  woods, and the shell laid canopy straight over them -- 23 of 1558 sampled
  texels wood-but-bare, their cells rejected mostly by `river`. The map now
  removes the share of each texel inside a channel's width + 1 m (layer 8's
  own rule): 23 -> 3, the rest the rolls' own variance. The slope test
  became a share falling off over 0.7-1.3 x the limit, not a cut on a
  twenty-metre average: bare-but-wooded 11 -> 9. Trees grown / expected
  0.92 -> 0.98. Bake ~380 ms (the river lookups).
- **The shell** (`forest.hlsli`, `mesh.hlsl`): `vs_main` lifts up-facing
  terrain by cover x height x 0.85, faded in from 75% to 100% of the tree
  draw distance -- measured from the camera in the shadow constants, so
  every pass that draws the terrain with `vs_main` lifts it the same way:
  the cascades, the far terrain shadow and the heightfield GI's top-down
  map all see the shell, and far woods cast long evening shadows. That
  needed the terrain root's shadow CBV and table visible to the vertex
  shader. Coming in from 88% to 130% left a pale band past the trees where
  neither was whole.
- **Shading as leaves.** `ps_main` blends the canopy over the ground by the
  shell's weight, lit as `trees.hlsl` lights leaves -- `leaf_sun_light`
  (wrap, transmission), diffuse GI, no specular. On the ground's BRDF it
  read pale and blue beside the real trees: the specular reflected grey sky
  that crowns do not. The sun and sky shares (`kShellSun` 0.7, `kShellSky`
  0.85, leaves shading leaves) were matched over the shell's own footprint
  against the trees drawn to 2 km, no mist, fixed exposure: real (88.9,
  114.8, 71.1), shell (85.3, 114.9, 63.5) -- no tint needed. Measuring
  with mist, or over boxes chosen by eye, moved nothing: the mist adds the
  same grey to both, and the boxes held as much meadow as forest. The mask
  came from a temporary view of the map's own cover and weight.
- **Crowns** are jittered domes, one per cell, 7 m (4 m conifers), the
  tallest winning where they overlap, each with its own tone, and leaf
  clusters a fifth that size on them. Each scale fades into its average as
  its pixel footprint grows -- a procedural mip chain. The first version's
  value-noise bumps read as soft square blobs, low resolution beside the
  real trees, and unfaded they aliased into ripples a kilometre out. Cover
  goes through `smoothstep(0.15, 0.55)`: a wood's edge is a few metres and
  the texels twenty, so bilinear cover blurred every edge and clump.
- **The shell's sun comes from the FAR terrain shadow**, not the cascades:
  it holds terrain and the lifted shell (drawn with `vs_main`) but no trees.
  The shell already darkens itself for leaves shading leaves, and the
  cascades also hold the real trees, whose last row cast onto the shell
  behind it: a dark band between the trees and the shell. Weighting the
  cascades by the shell's fade did not remove it -- the shadows fell
  beyond the band.
- **The trees' distance-fade dither walks per frame** (`keep_pixel`'s
  `frame`, lit passes only), so TAA resolves a fading tree into a fade; the
  fixed 4x4 screen door read as a checkerboard at the border.
- **Cost**: walking within noise; a flight from 260 m, median 2.12 / 2.13
  against 1.98 / 1.98 ms; startup +380 ms (the map bake).
- **One metric for the hand-over: HORIZONTAL distance.** The trees' cull
  (`tree_cull.hlsl`), their far fade, the rocks' reach and fade, the tile
  streamers and the shell's band all measure distance flat; the trees' and
  rocks' LEVEL is still chosen by 3D distance, which is what sets the size
  on screen. The trees' draw distance used to be 3D while the shell's band
  was flat, and from 650 m up the forest under the camera was bare: its
  trees were past the draw distance, and the shell, measured flat, had not
  begun. Cost nothing measurable: a flight at 260 m 2.12 ms as before, at
  650 m 1.30 ms; walking unchanged.
- **Clearing edges are slopes of crowns, not walls.** Cover falls from 1 to
  0 across one twenty-metre texel, so with the lift following the
  sharpened cover every wood stood on a near-vertical wall -- a mesa with a
  flat top -- and the cover sampled ON the wall was partial, so it shaded
  as bare ground, grey-brown. Now the lift follows the map's own bilinear
  cover (`Forest.raw`) while the colour keeps the sharpened one, so a
  wood's margin is a slope; the vertex shader passes its lift as a share of
  the full canopy (`VSOut.shell`), which says how far up a slope a pixel
  is, and above its foot it is canopy, lit with the face's own normal (the
  mesh's normals are the unlifted ground's) and taking less sky on a side.
  Colour match unchanged (87.8, 117.0, 65.3); flight cost unchanged.
- **Not done**: GPU-generated far cards (500-1500 m, for single trees on a
  skyline from the air) -- the shell was expected to carry most of it, and
  does; no altitude gate was needed.

### Micro-relief and flat sites (v17, the fine band v21)

Calm land read as one smooth sheet: the profiles' finest octave is ~110 m,
so meadows and wetland were long even slopes. `validate --flatness` is the
instrument -- the height range over pads of 10, 20 and 40 m radius at
random land points, per dominant biome: the share under 0.5 / 1 / 2 m and
the median.

- **Micro-relief is part of layer 4.** ONE field (`layer4_detail`,
  archetypes.json `detail`: 72 m, 3 octaves, gain 0.5, its own feature
  seed) shared by every biome, each scaling it by its own `detail` metres
  before the heights are blended -- which is blending heights, never noise
  parameters. Meadows 4.0, wetland 2.8, forest 2.4; meadows' flatness 1.6
  -> 1.3, wetland's 2.4 -> 1.8. The fbm's typical swing is about a quarter
  of its amplitude: 1.8 m moved the median 0.2 m and did nothing visible.
  Faded by voxel like every octave (LOD agreement still 0.39); the GPU's
  amplitude is `g_arch` row 2's `w` (it was spare) and the field's shape is
  in the world constants. Meadows' 20 m pads level to 0.5 m went 1.2% ->
  0.3% of the land, 10 m pads 9.0% -> 1.9%; the median over a 10 m pad
  1.4 -> 2.2 m. Rolling, not hills.
- **The fine band is a SECOND field (v21)**, 16 / 8 / 4 m
  (`detail.fine_period`, `fine_octaves`), its own feature seed
  (`FEATURE_DETAIL_FINE`), each biome scaling it by its own `detail_fine`
  metres: meadows 0.75, forest 0.70, wetland 0.85, highland 1.1, badlands
  1.4, taiga 0.9, ashlands 1.2, rift 1.2, **glacier 0.35** (snow should
  read smooth, and at albedo 0.9 any relief in it shouts). Note the six
  biomes that carry no `detail` at all carry this one: their profiles are
  loud at 37-110 m and were still glass underfoot.
  **Two fields, not more octaves on one**: `gain` would otherwise tie the
  two bands' amplitudes together, and v17 tuned the coarse band by eye --
  six octaves at gain 0.5 put only 11% of the amplitude below 18 m, and
  buying more by raising `gain` changes the look from a hilltop as well.
  The last octave is 4 m, eight voxels at LOD 0, which is resolved where it
  matters and fades early enough that **LOD agreement did not move** (0.73
  of a voxel, limit 1.00). `g_arch` grew to six rows for the amplitude
  (`kArchRows` 6, `kArchFloats` 24 -- keep them equal; `--probe-field` is
  the check, 31 um at the spawn, unchanged).
  Measured: meadows' median range over a 10 m pad 2.2 -> 4.0 m; the
  capsule's feet against the field 2.4 -> 4.3 cm worst (0.7 -> 3.0 mm mean
  beyond what the capsule radius explains, so it is riding bumps, not
  sinking); the navmesh still covers 98.0% of walkable dry land; validate's
  throughput and the walking frame time both within run-to-run noise (the
  extra fbm is one more call in a function that already holds six).
- **The flat sites' shoulder is what caps it.** `validate`'s flat-sites
  check measures the steepest eased ring at 0.54 rise/run against a limit
  of 0.6, where v20 was 0.51: bumpier land round a pad makes the ring that
  eases down to it steeper. meadows 0.9 / forest 0.8 / wetland 1.0 took it
  to 0.58, which passes and has no headroom, so those three are the values
  above instead. Raising them further means bounding the shoulder in
  `build_flats` first -- its placement test is an end-to-end `dh` against
  `max_grade * outer` and does not bound the local gradient at all. Sites
  went 2.8 -> 2.6 a seed, slope budget 67.3% -> 67.0% of land under 30
  degrees.
- **Layer 6's overhang fades out over a flat site** (v45, pad and shoulder;
  field.h `site_overhang_keep`, the v44 fade layer 11's sites already take):
  a pad level to 0.000 m in the heightfield carried 4.25 m of 3D relief
  before it and 0.00 m after (validate's `flat sites` line).
  `--no-site-flatten` / `BIOMES_L0="site_flatten=0"` A/Bs both.
- **v49: the micro-relief reaches the low ground, and varies.** Layer 4's
  `land` fade (relief faded in over the first 0.12 of the continent mask,
  ~17 m) was cutting the low start meadows' hummocks to about a third -- most
  of why the ground felt smooth. The detail and fine bands are now blended
  apart and take their OWN fade, full by 0.02 (2.8 m: field.h
  `layer4_detail_fade`, `kDetailLand`); the profiles keep the long one, so no
  coast moves. A ROUGHNESS mask (`layer4_roughness`, `detail.rough_period`
  220 m, pushed to its ends) scales each biome's `detail_fine` between its
  own `rough` [lo, hi] -- meadows 0.35-2.8, forest 0.4-2.4, wetland and taiga
  0.5-2.0 -- so a biome has smooth lawns and broken ground; and the fine band
  has a fourth octave, 2 m (four voxels at LOD 0). On the GPU the three
  micro-relief fields run through ONE `layer4_detail` call in a `[loop]`
  (real_field.hlsl): a third inlined copy blew cs_vertices' 4096 registers.
  `build_flats` now refuses a shoulder steeper than 0.55 rise over run
  anywhere along it (rough ground took it to 0.78): 2.3 -> 2.0 flat sites a
  seed. A/Bs: `validate --no-roughness` / `--no-detail-land`,
  `BIOMES_L0="roughness=0,detail_land=0"`. Stills `build/rough_ab.png`.
- **Flat sites are layer 5b** (`build_flats`, after the rivers): one
  candidate per 320 m cell, jittered inside its middle 56% so no two touch
  (the load checks that), kept by the blended biome's `flats` chance where
  the land is already gentle (max_grade 0.08 across the pad and out to the
  shoulder), dry, and 15 m clear of every channel. The pad is pulled to the
  mean of its own heights (`flat_apply`, field.h) and eases back over a
  shoulder of 0.6 x radius, at least 10 m. `terrain_height` applies it
  after the river carve; nothing upstream of `build_flats` sees one.
  Trees and rocks keep 3 m past the shoulder (`TREE_FLAT`, `ROCK_FLAT`),
  so every site is a glade. ~19 a seed: meadows 9.8, wetland 6.7, forest
  2.5; radius 14-36 m, mean 26.
- **On the GPU the sites ride in the RIVER buffers**, after the segments,
  as entries with a negative width -- (x, z, radius, shoulder), (-1,
  level) -- binned on the river grid's geometry. The mesher's root
  signature is at 60 of 64 DWORDs: three more root UAVs would not fit.
  `real_nearest_river` skips them, `real_apply_flats` reads the point's own
  bin. `--probe-field --probe-at x z` compares a chunk anywhere: on the
  default seed's nearest site the pad is exact and the shoulder 4 um.
- **Hashed by buffer** (id, x, z, radius, level, in the per-layer slot 2):
  a site is tens of metres across and the hash grid samples every 156 m.
- `validate`'s **flat sites** check: every pad level to 2 cm through
  `terrain_height` (measured 0.000), every shoulder under 0.6 rise over run
  (0.49), every configured biome grows some and no unconfigured one more
  than a trace. `startup.txt` names the count and the nearest to spawn.
- **Cost**: `--walk 10 --uncapped` at 720p, v16 built beside it and run
  alternately: 4.39 / 4.40 ms against 4.28 / 4.33 -- about +0.08 ms (the
  shared fbm in every field call). Validate's throughput unchanged.

### Rocks

**Placement is layer 9, in `worldgen/`, under the golden hash (v14, set
into the ground in v15, AN OPEN LIST OF KINDS in v24)**, in
layer 8's shape: a candidate grid per KIND -- boulders on 8 m cells
(0.4-4 m across), outcrops on 48 m cells (4-10 m), and since v24 nine ORE
kinds on 120-240 m cells (ADR-015 decision 5) -- each rock a pure function
of its cell, `rock_id(kind, i, j)` its save identity. The top-level
`rocks` block holds the `kinds` list and a biome's `rocks` block is
`cover` (the share of the biome inside a rock patch) and a `kinds` map of
per-kind chances; **a name no kind has is REFUSED**, because a typo would
otherwise drop a density in silence, which is a kind that never grows
anywhere (forage's own guard). Sizes are
skewed to the small end by a cube (invariant 9: no pow). A kind with
`slope_lo < slope_hi` is kept with a chance rising between them, so
outcrops and seams stand in hillsides. A rock stands
on the real surface -- layer 8's bisection, moved into `real_ground` and
proved bit-identical by the golden gate before any rock existed -- and is
set `sink` x its size below the LOWEST of four heights at its footprint's
edge, not below its centre (v15): set from the centre, an outcrop on a
slope or a crest showed its whole face where the ground fell away and read
as a block standing on the hill. It keeps clear of rivers, the shore, flat
sites, the wall, cave mouths, every tree trunk
(trees are pinned, so rocks give way) and **every kind of strictly HIGHER
PRIORITY** -- boulder 0, outcrop 1, every ore 2, so the small loose thing
gives way to the big fixed one and the rare thing wins. Its
`biome` is the dominant one where it stands, which picks its rock scan.

- **A PRIORITY NUMBER, NOT THE LIST'S ORDER.** The order of rows in a file
  is presentation -- you will want the ores grouped by tier for reading --
  and a world-shaping rule may not move when someone regroups them. Nor a
  per-kind `clear_of` name list: that is N^2 entries to maintain for what
  is one axis. Two kinds of equal priority never scan each other, so the
  recursion stays one level deep and only boulders pay for the ores.
- **NOTHING TESTS A KIND'S NAME**, which is invariant 7's rule one level
  down. `kind` is an INDEX everywhere it is compared; `form` says which
  mesh family draws it and worldgen ignores it, as `TreeSpecies::form`
  does; `look` (the tint) and `harvest` (item, yield, tool, tool tier,
  capability) are the ENGINE's own half of a row, read by
  `engine/rocks/rock_look.h` out of the same file, as forage's `item` and
  `yield` are. `find_spawn`'s `near_ore_kind` was the last place a name
  survived and the loader resolves it to an index.
- **`rock_id` IS 64 BITS** (kind 16, i and j 24 signed each), and the
  reason is not the kind count: a kind's CELL is data, so a legal table
  with a small cell would overflow a tight i/j field and two rocks would
  share an identity in silence -- the loader refuses a cell under
  `kRockCellMin` for the same reason. Nothing persists a rock, so it costs
  nothing now and is the save migration not taken later. No GPU struct,
  shader or root signature moved: the instance never carried an id.
- **TIN BEDS AND METEORIC IRON ARE NOT IN THE TABLE.** They are decision
  5's own two exceptions -- tin wants drowned-aqueduct sites below sea
  level, meteoric iron wants crater sites -- so they belong to the sites
  layer (decision 6, phase 4) and the table does not approximate them.
- **Cost**: layer 9's share of the 200-seed harness is **6.9 s of 52.0
  (13.3%)** against v23's two classes at 4.3 s of 49.0 (8.8%) -- 5.5x the
  candidate grids for 1.6x the cost, because an ore grid is 120-240 m
  where a boulder's is 8 and a cell in a biome that does not grow that
  kind rejects before it touches the field. The full harness is 50.8 s
  against 49.6. **Measure that pair with the copper criterion removed from
  BOTH arms**: with it in and no rocks, `build_ores` returns nothing,
  every seed walks the whole relax ladder, and layer 9 measures SLOWER
  than it costs (62.6 s against a 49.6 s baseline, which is how the first
  attempt read).
- **`validate --site-reasons`** is layer 11's reject histogram, the caves' and
trees' own instrument: per kind, how many candidates were kept, how many
survived every test, and what took the rest -- in COUNTS, because rounded
percentages summed to 99% and hid the test that was binding.
**`validate --rock-sites <seed>`** lists the nearest node of every kind
  to a seed's spawn with a `--cam` for each: an ore node is a thing a
  player walks to and has to be findable from outside the engine, as the
  trees' and caves' own site listings are. Like them it takes the RAW
  seed, where the checks' own listings salt it, so `--rock-sites 0` and
  `--spawns`' "seed 0" are different worlds. On the raw seed 0 the ladder
  is in the geography -- copper 939 m, garnet 1.1 km, obsidian 1.6 km, sulphur 1.8
  km, iron 3.0 km, coal 3.4 km, onyx 3.5 km, fulgurite 3.9 km, aether
  5.7 km.
- **A PICK harvests a node** since ADR-015 phase 7: see "Mining,
  capabilities and breath" below.

**Engine** (`engine/rocks/`): `RockField` streams 64 m tiles (the FINEST
kind's cell x 8) on two workers, every kind owned by the tile its CELL
ORIGIN falls in, so none is in two tiles -- ONE rule for every kind, which
for the finest is the old cell-range loop written another way, so the
special case is gone rather than repeated nine times. `rock_mesh` builds 8
boulder and 4 outcrop models at startup, chosen by the kind's `form` (an
ore node is drawn as an outcrop, in its own `look.tint`: eight bits a
channel over [0, 2] in the instance's one spare word, so no new buffer and
no root parameter -- sulphur and aether want over 1, hence the range), in unit size with the origin at the base, two
levels each, absolute indices. Boulders are icospheres cut by random planes
into facets, flattened. **Outcrops are bedrock**: a wide, low rounded box
(superellipse), cut by vertical joints, its top pressed flat, and banded
into beds each inset by its own amount and undercut at its base, so the
face steps in ledges that slightly overhang -- the first version, a
stretched sphere with a faint sawtooth, read as a giant boulder. Outcrops
are one subdivision finer than boulders (20k / 1.3k triangles a level) so
the ledges resolve.
`RockRenderer` culls on the CPU into two lists per frame in an upload buffer
-- the camera's (frustum, 700 m, near level inside 30 + 12 x size m) and the
sun's (boulders within 200 m, outcrops within 600 m) -- grouped by model and
level, one DrawIndexedInstanced each. **They draw on the TERRAIN's root
signature**, straight after the terrain in the main pass and in each
cascade, so the constants, shadow table and scans are already bound; t0 is
rebound per group to its instance range. `rocks.hlsl` shades exactly as the
terrain does -- the shared `scan.hlsli` (scan declarations, triplanar,
`scan_pom_shift`) was cut out of `mesh.hlsl` for it, and the cliff still
came out within one level of the pre-refactor still on every pixel -- with
the biome's rock scan, parallax and its self-shadow, and a dithered fade
over the last 12% of the draw distance.

**Collision**: one Jolt mesh shape per model from its far level
(`PhysicsWorld::add_prop_mesh`), and a scaled static body
(`add_static_prop`) for every rock within 40 m of the player, diffed by id
like the trunks -- synced from `felling_frame`, which every mode with
a player already calls. **The physics copy is wound the other way**: the
draw's triangles are clockwise from outside for D3D, which Jolt takes as
back faces, and its rays ignore those -- the first probe went straight
through a boulder to the terrain under it. The `--walk` report probes it: a
ray down the nearest big boulder's axis hits a prop 6 cm under the near
level's top.

- Every `--shot` and `--walk` report has a `rocks:` line -- resident,
  drawn, triangles, colliders -- and names the largest outcrop and the
  nearest outcrop and boulder over 2 m, for a `--cam`. The badlands
  hillside draws 368 rocks, 119k triangles. **Cost: within noise**, walking
  and on a badlands flight (median 2.36 / 2.37 ms with and without).
- `validate`'s `rocks` check: each configured biome grows each KIND it is
  configured for, unconfigured ones no more than a trace, and every pinned
  rock's ground is air over rock. Measured per hectare over 200 seeds,
  boulders / outcrops: highland 14.5 / 0.57, ashlands 10.9 / 0.36, rift
  9.2 / 0.60, badlands 7.4 / 0.25, meadows 1.4 / 0.009. Ore, in its own
  biomes: copper meadows 0.015 forest 0.014; sulphur ashlands 0.071
  badlands 0.054; obsidian ashlands 0.047 badlands 0.027; iron highland
  0.066 taiga 0.013; coal highland 0.057 taiga 0.018; onyx highland
  0.014; garnet badlands 0.0059; fulgurite glacier 0.0145 rift 0.0126
  olympus 0.0094; aether olympus 0.028 rift 0.022.
- **THE TRACE HALF IS AN ESTIMATE AND IS JUDGED AS ONE.** It failed at 8
  seeds and passed at 200 with nothing between them but seeds: an ore
  node is a hundredth of a boulder's density, so on a short run a biome's
  leak is a handful of instances and the "no more than 5% of the kind's
  own busiest biome" comparison reads NOISE -- garnet in highland is 3.1%
  of badlands' at 200 seeds and 6.9% at 8. A trace fails only if it
  clears the bar by more than two of its own standard errors
  (`kRockTraceSigma`), which on a short run has no POWER rather than a
  wrong answer, and the report says how many readings it withheld
  judgement on. Mutation-tested from the other side: at a 3% bar the
  shipping table FAILS, so the rule discriminates. The biggest real leak
  is fulgurite into taiga at 4.0% against the 5% bar -- not much
  headroom, and worth knowing before anyone adds a rarer kind.
- **In every lighting system but one.** The sun's list also draws into
  every local light's shadow faces (the GPU culls it per face; +0.03-0.07
  ms in `--lights-report`) and the heightfield GI's top-down pass, with
  `ps_rock_top`'s albedo -- the scan's smallest mip times the retint, the
  authored rock colour exactly. **The far shadow does not**: it applies
  past 1.36 km at 8 m texels, and rocks stream to ~760 m.
- **Not done**: grass grows through a rock's footprint -- the bake would
  need the rocks bound and its cached tiles re-baked when rocks stream in
  after them, so it waits; the LOD switch pops (no cross-fade, by choice
  for now). Shots do not run physics: the collision probe is in `--walk`.
- **"Cascade acne" beside a badlands boulder was the CONTACT shadow**:
  blocky squares in bands on gently sloped sand at 16:00 (`--cam 2452 123
  3366 0.99 -0.2 --time 16`), long filed as acne in a middle cascade. A 5x
  depth bias changed nothing; `--no-shadows`, `--no-pom`, `--texture 0`,
  `--no-hfgi`, `--no-foliage` and `--no-ao` left it; `--no-contact` removed
  it. Fixed in the post chain's `contact_shadow` (see the frame section).
  Turn things off one at a time before believing which pass a pattern is.

### Mining, capabilities and breath (ADR-015 phase 7)

`engine/rocks/mining.{h,cpp}`, `strike_ore` in main.cpp; the `harvest`
blocks in archetypes.json's `rocks.kinds`, items.json's `capabilities`,
the furnace in pieces.json. Built 2026-12-15; `--survival-test` A1c and B6
are the guards. ADR-015's phase 7 has the reasoning.

- **An ore node is a BREAKABLE MESH, not voxels** (Valheim's copper): a
  layer 9 rock whose kind has a harvest `item`. Health is the row's
  `health` at the kind's mean size times (size / mean)^2, and so are its
  `chunks`; every health / chunks of damage throws one chunk's `yield` of
  ore (rolled from the node's id, so a node always holds the same ore)
  through `Drops::throw_out`, as kill loot is thrown. Copper: 160 health
  and 4 chunks at 3.25 m, 2-4 ore a chunk. Ore lies as a LUMP
  (`drop_shape: "lump"`, `Drops::Shape::Lump`, mat 8 in drops.hlsl: dark
  rock veined with the item's `drop_colour`).
- **The node is drawn and collided SMALLER as it breaks**
  (`RockField::set_mined`, down to 0.35 of its size, its base kept as deep
  as it was) and is GONE for good with the last chunk: left out of
  `rocks()` entirely, its collider removed and the navmesh round it
  rebuilt. `RockRenderer`'s colliders rebuild on a change of size as well
  as height now.
- **What is saved is what changed**: damage taken and the share left, by
  rock id, in the world's `mined.bin` (MINED001, under the field id;
  another world's is refused, a missing one is a world where nothing was
  mined). `load_world` applies it (`apply_mined`).
- **The PICK is a tool use** (`"use": "pick"`; `swings()` is true -- it
  fights -- and it fells no tree). It breaks every node its wedge reaches
  unshielded, if its `tool.tier` is at least the node's `tool_tier` and the
  miner holds the capability the node `needs`. Anything else -- an axe, a
  fist, a pick under the tier -- rings off the node under the crosshair
  and SAYS what it wants ("it wants a pick", "it needs a horn pick", named
  from the item table). A node is SOLID in the swing volume: it shields
  what is behind it. The damage is the tool's times the `mine` action's
  skill (`pickaxes`), which each bite trains.
- **Tools**: the horn pick (tier 1: copper, tin) from the Satyr Lord's
  trophy at a workbench; the copper pick (tier 2) and the copper AXE (tier
  3 -- the conifers, which nothing felled before) from copper.
- **The furnace** is a station (`station: furnace`) of the new `stone`
  material, a box with a 700 lm flame ABOVE it (a light may not sit inside
  its own piece), so it throws sparks, flames and smoke with nothing more
  said. Copper ore teaches it; copper is smelted at it, instant, a wood of
  fuel a bar.
- **CAPABILITIES** (ADR-015 decision 0): an item's `grants` names entries
  of items.json's CLOSED `capabilities` list (a typo is refused at load,
  and so is an ore `needs` the list lacks); a character has one if any
  item it has EVER HELD grants it (`Survival::has_capability`, derived
  from the held set and never stored, so a Gift survives dropping it,
  death and a reload). Gaining one is a journal toast with the list's own
  text. Naiad's Breath grants `dive`; the other five names wait for verbs.
- **BREATH, AND TIN GATED BY DEPTH (v34)**: the head under the sea
  (`ear_underwater`, so a flooded pit or tunnel counts) spends it --
  `player.breath_s` 20, `dive_breath_s` 60 -- and it comes back
  `breath_refill` (6) times as fast; out of it the swimmer drowns at
  `drown_damage`. Not saved: a character comes up full. Once the head is
  under BY CHOICE (Ctrl), the body is a free-DIVER (`PhysicsWorld::
  kDiveSpeed`, 1 m/s down or up, holding its depth with no input) until the
  head is out again; the surface swimmer, a crest washing over a floating
  head and every creature keep the old buoyancy (`BIOMES_NO_DIVE=1` is the
  A/B). The drowned aqueducts are cut 11 m deep and tin keeps to their floor
  (`below_sea_m` 9) within 12 m of ground standable with the head out
  (`shore_within_m`, a new layer 9 rock field), so tin needs no long swim and
  `needs` is empty: DEPTH is the gate. Stamina is spent only swimming UNDER
  WAY -- never diving down or up or holding still -- and never comes back in
  the water, so the Gift does not lengthen how far anyone can swim. The HUD's
  breath bar sits over the stamina while it is below full (`engine.player()`'s
  `breath`, `max_breath`, `capabilities`).
- **`--dive-test`** (`build/dive_test.txt`, `dive_bottom.bmp`, exit code =
  failures): the tin bed nearest the spawn, dived to through the real
  physics. Seed 0: 1.2 km out, 10.5 m down, standable ground 5.5 m off;
  down in 8.0 s and up in 8.2 s, so a 20 s breath leaves 3.8 s of work on
  the bottom and the Gift's 60 s leaves 22 s after half a minute there; no
  stamina spent.
- **Measured** (`--survival-test` B6, seed 0): the copper node nearest the
  spawn is 41 m off and 2.00 m across -- 61 health, 2 chunks, 7 ore -- and
  the horn pick takes it in 3 swings, health / damage exactly.
- **THE PICK DIGS THE GROUND** (2026-12-19; `pick_dig`, `dig_refusal` in
  main.cpp, a tool's `dig` block in items.json). A pick swing that strikes
  NOTHING else -- no creature, sapling, ore or piece, and no shape first on
  the crosshair -- takes the lattice point where the crosshair meets the
  terrain (`GameWorld::dig_target`, dig_aimed's aim without the write) with a
  sphere of `dig.radius_m` (0.5: half a metre a swing). The ray is the
  CAMERA's, the reach the HAND's (`chop_origin`), the drops' lesson.
  **Depth is the gate**: the hole's FLOOR (the point's depth plus the
  radius) may be at most `dig.depth_m` from the ORIGINAL air in any
  direction (`GameWorld::original_depth`, a nearest-first walk of lattice
  offsets against the GENERATED field, edits ignored) -- so a hillside or a
  cave wall can be dug into and a tunnel never extends its own reach. Horn
  pick 4 m, copper pick 8 m (doubled from 2 and 4 on first sight); a
  refusal names the pick that would reach.
  `dig_refusal` is the ONE place a tool's dig is refused, where protected
  ground goes when it is decided; the jackhammer is debug and does not ask.
  Past `yield.below_m` (1 m) a dig throws `yield.item` (a stone) at
  `chance` (15%), from a hash of the lattice point and the world, only for
  a point newly taken; a dig trains `pickaxes` at `xp` (0.25) of a strike.
  **A dig's target counts a point at exactly ZERO as rock**: a dig writes
  its axis neighbours as d - r = 0, the floor of every hole sits on one,
  and wanting d > 0 skipped it -- a metre a swing down a shaft (the
  jackhammer's re-digs too). Stone drops as a grey `lump` now (it had no
  drop shape and fell as a heap of logs). **A dig throws DEBRIS**
  (`pick_debris`, 2026-12-20): beside the `dirt` specks, a puff of
  particles.json's `dig_dust` (the dust card, 2-3 elements half a metre
  across, budget 40 -- the translucent budgets now sum to 2,030 of the
  sort's 2,048, and `budget.total` is 64,100) and 3-4 PEBBLES that are real
  physics bodies: gibs of the drop layer (`Drops::throw_gib` kind 3,
  `Shape::GibPebble`, mat 9 in drops.hlsl, 6-10 cm), thrown back towards
  the swinger and up so they land beside the hole, not on ground the dig is
  about to take. A gib now takes `rest_life` (a pebble goes 1.2 s after it
  comes to rest) and `max_travel` (8 m from where it was thrown -- down a
  shaft, a slope, the sea), within a 10 s life; `pebble_ends()` counts which
  ended it. A refused dig puffs smaller and throws none. B7 asserts it
  through the window's own physics step: 3 thrown, all at rest and fading
  by 2.9 s; with no terrain in physics they fell and went at 8 m in 0.98 s,
  which is the travel rule working. `build/pick_debris.bmp` is the still,
  mid-flight. `--survival-test` B7: third
  person from 4.2 m behind the hand, out of reach at 5 m, a shaft stopping
  at 3.92 m (horn) and 8.42 m (copper) under the generated surface, a stone
  per dig past the soil with the chance made certain, `build/pick_dig.bmp`;
  B6 asserts its pick swings at the node dug nothing. **The depth search is
  a COARSENING GRID, in the spirit of a limit and not a survey**: every
  0.5 m lattice point within 2 m (exact), every 1 m to 4 m, every 1.5 m
  beyond, each coarse one counted as its distance less half of (its stride
  less a lattice step) -- 0.25 m and 0.5 m -- which CENTRES the error, so a
  floor lands within half a metre of the limit either way (a whole
  half-stride off let the copper pick's floor 0.92 m past its 8 m). Nearest
  first on one core, out to `depth_m - radius` only: a refusal at 8 m is
  ~1,000 samples, 2.2 ms (the exact search was ~14 thousand, 6.5-7 ms on
  every core), at 4 m 1.0 ms, and the same point asked again 0.003 ms
  (`depth_memo_`, by lattice point -- the generated field never changes).
  **A DUG CREASE TAKES THE TRIANGLE'S OWN NORMAL** (mesh.hlsl, 2026-12-20,
  from a player's screenshot of vertically streaked pit walls). Surface
  nets smooths a vertex normal over its cell, and a pick's step is one 0.5 m
  cell tall: the rim vertex sits in a cell no edit touched and keeps the
  generated ground's "up", so the wall's one row of triangles ran from up
  to sideways -- top-plane triplanar (the streaks), the meadow's ground on a
  cliff, and lit as level. Where a triangle touches an EDITED vertex (a new
  flag, the ground roughness byte's lowest bit, beside `dug` in the rock's)
  and its vertex normal is more than ~32 degrees from its geometric one
  (ddx/ddy of the position, turned to the eye), the geometric one is used
  for everything. Natural terrain carries no edited vertex: with no trees
  or grass a still is the same to 15 pixels (max 7 levels). `--mesh-debug
  3` paints the normal USED against the triangle's own, `4` the raw vertex
  normal (green agrees, red > ~45 degrees off); `--dig-burst <n>
  --dig-burst-r 0.5` is a pick's worth of digs for a still (it digs SHAFTS,
  re-aiming into its own holes), and `--dig-pit x z half depth` a pit
  cleared a layer at a time, as a player does -- judge a dig's look on that
  (from the HIGHEST ground over the square; `BIOMES_PIT_DUMP=<path>` writes
  the lattice round it for an offline replica). A smooth-union blend at the
  rim was tried on it and dropped (gaps.md). **A SHEET OF GROUND ONE
  LATTICE POINT THICK CRUMBLES** (`plan_sphere`, 2026-12-20): a 0.5 m dig on
  a lattice point leaves its equator's ring at exactly zero, which the
  mesher counts as air, and where the ground lay a few centimetres over the
  next layer the point above stayed barely rock with sky over it -- a shelf
  over the hole, drawn as FINS at a pit's rim and corners. A point the dig
  opened at or below its centre, with rock above and air above that, takes
  that rock with it; a buried dig has rock over the rock, and the cap is
  `keeps_roof`'s. `BIOMES_DIG_NO_CRUMBLE=1` is the A/B; a 90 m crater's plan
  is the same 217-246 ms either way. **BLACK PATCHES IN A CAVE BEING DUG were
  the near field's 1 m view of a 0.5 m dig** (2026-12-20, a player's F8
  snapshot; `--mesh-debug 5` painted them RED, walled off). The near field
  point-sampled the edits at every OTHER lattice point, half of a pick's
  digs land on the odd ones, and their even neighbours hold the dig's ring
  value, exactly 0 -- occupancy 0.5, which the trilinear march reads as
  rock between the walls: a passage was sealed to its probes and readers in
  it were told "darkness". A 1 m point now takes the most open value of its
  own and its six half-metre axis neighbours' where one of those is dug AIR
  (near_field.cpp; `BIOMES_NF_POINT_EDITS=1` is the A/B): the snapshot's
  near-black pixels 5,128 -> 0, `--leak-test`'s sealed chamber unmoved at
  0.00101 nits. That opened the passage and showed the next fault: one
  voxel's visibility mask is all or nothing, so where a probe turned
  visible from one 1 m voxel to the next the light STEPPED -- hard-edged
  blotches on the character. A body (character.hlsl, `NF_BLEND_VIS`) now
  blends the masks of the eight voxels round the point, as the light is
  blended; terrain keeps one voxel, because blending it cost the 4K
  terrain pass 3.0 -> 4.3 ms in that cave. A body filling 40% of a 4K
  frame costs 0.86 -> 1.74 ms (gaps.md).
- **Not done**: see gaps.md -- smelting is instant with no charcoal; ore
  is a tinted outcrop, not a mineral; grass grows through a node, which
  hides a small one; no test visits meteoric iron; and the copper tools'
  numbers are first guesses.

### Sites (layer 11)

**Placement is layer 11, in `worldgen/`, under the golden hash (v26)**,
ADR-015 decision 6: the places the world is about -- a satyr shrine, ruins,
drowned aqueducts and temples, meteor craters, lava fissures, a cold forge, a
war temple and the sky-temple. Layer 5b's shape widened to a LIST of kinds, as
layer 9 was: records built once per seed, binned on the river grid's geometry,
applied by `terrain_height` as stamps after the flat sites and before the
ring. What a site MEANS is `game/data/sites.json` and does not exist yet.
docs/worldgen-design.md's layer 11 is the authority; the short version:

- **Three of the five stamp kinds are ONE verb.** `flat_apply` pulls the
  ground to a level and eases back across a shoulder, and nothing in it
  requires the level to be the footprint's own mean or the footprint to be a
  disc: `pad`, `sunken_floor` and `trench` are that function with a different
  level and a different distance. Only `bowl` and `terraces` are new geometry.
- **A SITE IS NOT A FLAT SITE.** Layer 5b hunts ground that is ALREADY level;
  a site STAMPS the ground, so what it needs is somewhere that is not a cliff.
  `max_slope` authored at layer 5b's 0.08-0.14 was the binding test on every
  kind that came up short -- `validate --site-reasons` is the reject
  histogram that said so, and it prints COUNTS because rounded percentages
  summed to 99% and hid it.
- **A RUIN CHANGES NO GROUND.** 48 levelled pads a world is 28x the count of
  level ground layer 5b hands out, and rare level ground is layer 5b's point.
  `stamp` is optional; `radius_m` is on the row, because a kind needs a
  footprint even when it changes nothing.
- **The shrine is ANCHORED to the spawn**, so `build_world` calls
  `find_spawn` itself and caches it (an anchored stamp moves the ground, so
  asking again later would search a different world). Measured the other way
  round first -- the shrine as a spawn CRITERION -- and it read 105 of 200
  seeds strict against a 95% bar, because four shrines over 32 landmasses a
  seed are almost never on the spawn's own. `near_site_kind` stays live and
  un-faked, and the loader REFUSES it naming an anchored kind.
- **`spread_cos`, not degrees**: the test is a dot product, and turning
  degrees into a cosine at load would be libm feeding an ordered search.
- **NO TWO STAMPS ON ONE PIECE OF GROUND**, by an EXACT gap between two
  shapes (point to point, point to polyline, polyline to polyline) shared by
  the take loop, a sweep over the finished list and validate. Sampling
  endpoints let a disc against the MIDDLE of a trench through -- one pair in
  sixty seeds -- and made the guard agree with the rule by sharing its
  mistake.
- **Tin beds and meteoric iron** are decision 5's own two exceptions: a `site`
  test on a `RockKind`, not a second placement mechanism. Tin's `below_sea_m`
  is measured where the node SITS, because layer 6 lifts the real surface
  above `terrain_height` and 72 nodes over 200 seeds were dry while the
  heightfield said otherwise.
- **`shrine_stone`, `ruin_block` and `basalt_column`** make a site visible for
  three data rows and no engine code. **It is rubble, not architecture.** Two
  rules, both of which would have failed silently: a site-bound kind is exempt
  from its OWN site's claim, and it skips the rock patch noise (which would
  have left three shrines in four bare).
- **ONE "this ground is claimed" predicate**, `claimed_distance` -- a DISTANCE
  and not a bool, because `ForestMap` takes the SHARE of a texel inside an
  exclusion. Nine callers: trees, rocks, forage, the cave mouth test, the cave
  layer's DENSITY GUARANTEE, the flat sites, `build_sites`, `ForestMap` and
  `find_spawn`'s ground test -- the last two being the two that bit when the
  wall needed telling in seven places.
- **Measured over 200 seeds**: 93 sites a seed, every kind meeting its count
  on every seed, 0 overlaps, 0 over a channel or a flat site, pads level to
  0.000 m, a shrine within 1.5 km of spawn on 198 of 200 (on its landmass on
  198, worst 2040 m against a 3000 m bound). The harness is 80.2 s against
  v24's 51.3, of which layer 11's own placement is 14.5 s (`--no-sites`);
  `terrain_height` carries one more bin lookup, 456 ns/sample against 447.
  **0 of 200 spawns moved, and that was mutated before it was believed**: at
  a 500 m claim margin 130 of 200 move, so the test is live and simply never
  binds at its shipping 2 m.
- **A STAMPED PAD IS NOT LEVEL IN 3D, and the control is the measurement.**
  `terrain_density` adds layer 6's overhang term on top of the stamped height,
  so a pad level to 0.000 m in `terrain_height` carries **24.25 m** of relief
  when the real surface is marched. Layer 5b's own pads, shipping for eight
  versions, read **4.50 m** by the same march -- so this is the generator's
  own behaviour and not layer 11's, and layer 11's is larger only because its
  kinds sit in ashlands, olympus and badlands rather than meadow and wetland.
- **`mean` versus `min` for a sunken floor was SWEPT, not argued**: over 60
  seeds `min` leaves 13 of 23,104 rim points below the floor (worst 2.10 m)
  and `mean` leaves 634 of 22,848 (worst 3.54 m), 49x the lip. `min` ships for
  the sunken kinds and `mean` for the bowl, whose raised rim IS its lip. It is
  `stamp.from`, so the other is one edit away.
- **The breach crater is NOT a site.** A meteor crater is a `bowl` inside
  `terrain_height` -- base terrain, never stored -- where decision 7's breach
  is a runtime dig into the EDIT OVERLAY, saved and anchored to the field id.
  Invariant 5 forbids the field reading world state. So the breach crater
  holds no meteoric iron.
- **Flags**: `validate --no-sites` (no records at all) and `--no-site-stamp`
  (records kept, ground untouched) are the two A/Bs, deliberately separate --
  the first is what the layer's BUFFER pin must notice and the second what the
  SAMPLED half must; `--site-reasons` is the reject histogram. The engine and
  the viewer reach both through `BIOMES_L0="sites=0,site_stamp=0"`.
- **ON THE GPU, so the drawn and collided ground carries them.** The records
  ride in the RIVER buffers after layer 5b's flat sites -- the mesher's root
  signature is at 60 of 64 DWORDs, so there is no new root UAV to be had --
  and `real_apply_sites` applies them where `terrain_height` does. A site is
  not two float4s like a flat site: a HEADER entry (marker -2), a PARAMETER
  entry, then one entry per polyline segment, with only the header in a bin.
  **The three stamp verbs were already dual-compiled** (`site_level`,
  `site_bowl`, `site_terraces`, `site_seg_distance` are in `field.h`), so the
  shader calls the same functions `world.cpp` does and only the RECORDS had to
  move -- which is ADR-001's line doing its job. `real_field.hlsl` hard-codes
  the stamp enum's values because a shader cannot include `archetypes.h`, and
  a `static_assert` in `world_gpu.cpp` fails the build if they are reordered.
  **Measured** (`--probe-field --probe-at x z`, the GPU's density against the
  CPU's over a chunk's 729 corners): before, 2.27 m at a shrine, 7.98 m at a
  crater, 6.37 m at an aqueduct; after, **0.000015 to 0.000353 m over all five
  stamp kinds**, against a control of 0.000053 -- the tolerance the two sides
  have always had. Cost none measurable: walking 6.53 / 6.69 ms against 6.53 /
  6.71 with `sites=0`, and a flight over the crater field 5.29 / 4.84 against
  5.34 / 4.90.
- **AN A/B FLAG HAS TO TAKE BOTH SIDES.** `site_stamp=0` gates the CPU's
  `terrain_height`, and until the upload was gated with it the flag made the
  mesher stamp ground the CPU had left alone -- 1.88 m of CPU/GPU disagreement
  at the cold forge, which is the very fault the flag exists to measure. The
  rest of what is open is in gaps.md.

### Glowing mushrooms: the first thing to pick up

Clusters of glowing blue mushrooms on the floors of the placed caves
(`engine/props/glow_mushrooms.{h,cpp}`, `shaders/mushrooms.hlsl`), a
collectable for testing emitters. **E** picks the one the crosshair is on,
within 2.5 m of the head (`kPickReach`), in front of whatever the camera's
ray meets; it is gone and counted (the message line). No inventory yet,
and picks are not saved.

- **Placement is the engine's, not the golden hash's**: per cave, from its
  capsules (`SeedWorld::caves`, `entrances[]`), a pure function of the
  cave's id -- `per_chamber` clusters per chamber capsule, a
  `tunnel_chance` per tunnel capsule, none in the mouth's bowl -- each on
  the floor found by marching the edited field down from the capsule's
  axis (`GameWorld::ground_below`). A cave is populated when the camera
  comes within 160 m + its length (one a frame in play, a few ms; all for
  a still). archetypes.json `glow_mushrooms`; presentation only. The
  forest cave 960 m from spawn holds 16 clusters, 87 mushrooms.
- **Each cluster is one local light**: steady blue, `lumens_each` (4) per
  mushroom left, `range` 5 m, 45 cm over the caps (lower, the floor under it
  was a hot spot), ids stable per cluster so it keeps its shadow slot;
  clusters within 70 m of the camera. Shadowed like any light while among
  the 24 most important; past them it lights through rock within its 5 m
  and the probes leave it out (gaps.md).
- **Drawn** on the terrain's root signature after the rocks: three
  procedural models (stem, gills, domed cap), double sided, absolute
  indices. Lit by the sun, sky and bounce, plus a glow (`nits` 1.2 at the
  gills, about half on the cap) into the AMBIENT target with no AO. **Not
  by the local lights**: their own cluster's light over the caps burnt them
  white; at 3 nits they were white anyway against an eye keyed to the lit
  floor. So a torch held to one does not light it.
- `--shot ... --mushroom-test` stands over the cluster nearest the camera
  (`build/mushroom_before.bmp`), picks every cap within 1.5 m by aiming at
  it as E would, after a ray at the roof that must pick nothing, and shoots
  again (`mushroom_after.bmp`); `build/mushroom_test.txt` says what went and
  the lumens lost. Every shot report has a `mushrooms:` line and the
  nearest cluster. `--no-mushrooms` for A/B.
- **Cost**, the forest cave at 23:00, 1440p: frame 5.22 -> 5.40 ms with 13
  cluster lights in reach -- the terrain walking their clusters, and the
  probes they wake in sealed air (1,674 -> 2,253 live). Nothing where no
  cave is near.

### Survival: health, stamina, food and the inventory

Valheim's rules, deliberately (`engine/player/`, data in
`game/data/items.json`, never in the golden hash):

- **Health 25 and stamina 50 at base; food raises the MAXIMUM.** Up to three
  foods at once, each a different one; a food's value is (time left /
  duration)^0.3 of its full amounts, so near full for most of its time and
  falling away at the end. The same food can be eaten again only below half
  its time (it refreshes); with all three slots full, a new food replaces
  one under half, otherwise "too full". Health regenerates in 10 s ticks by
  the foods' regen; stamina continuously, 1 s after its last use, not while
  swimming.
- **Stamina**: sprint 10 a second, swimming under way 6, a jump 10 (paid on
  the press, from the ground), a swing of the axe 8, a dig 5, and shoving a
  felled log `heave_cost` (7) a second by its weight (see Felling) -- on
  foot only; flying spends nothing. With none: no sprint, jump, swing or dig
  (an action needs at least half its cost), and swimming drowns, 5 health
  a second. **A fall** over 4 m hurts, linearly to 100 at 20 m; into water,
  nothing. **Death is Valheim's** (2026-12-13, `die_and_wake`): everything
  carried -- the hotbar and what is in hand included -- goes into a GRAVE
  where they fell (a headstone and a mound, `Drops::Shape::Grave`: a drop
  that holds many stacks, never merges, despawns, flies or is shoved, saved
  with the world in `drops.bin` 004), the map marks it "Your grave", and
  they wake with an empty bag and no food at their BED if it still stands,
  else at the spawn. **E on the grave takes everything back** that fits;
  what does not stays in it. A **bed** (pieces.json `"bed": true`, 8 wood
  at a workbench) is claimed with E -- a per-world record on the
  CHARACTER, checked against the pieces when it is needed, so a bed taken
  down simply stops being found. The death screen (`game/ui/death.rml`)
  holds four seconds over the place they wake. **E on your OWN bed sleeps**
  (`try_sleep` / `sleep_frame` in main.cpp): from sundown (the sky's own
  sun) until items.json's `clock.sleep_latest_hour` (03:00 -- no naps), the
  game paused, the screen faded down by the engine (`engine.player().sleep`,
  `game/ui/sleep.rml`), the clock jumped to `sleep_wake_hour` (06:00) while
  dark, health to its maximum, the foods untouched (they run in seconds of
  play, not on the clock). **The weather sleeps through it too**: the
  weather, sea, clouds and lightning run on the window loop's own `t` (real
  seconds of play), not the game clock, so `sleep_now` adds the night's
  worth of play (game seconds slept over the clock's rate: 7.5 h is 562.5 s)
  to `g_clock_skip` and the loop adds it to `t` while the screen is dark.
  `--session-test` C is the guard. **Not with an
  ENEMY within 20 m of the bed** (a live creature whose kind has an
  `attack` and is not an `npc`; a sheep is none): "There is an enemy
  nearby". **And nothing SPAWNS within 20 m of an interactable piece**
  (`PieceDef::interactable`, derived from a `station`, `bed`, `fuel` or
  `cook` block, `"interactable"` on a row overrides; creatures.json
  `zones.clear_of_build_m`, the spawner's `SpawnEnv::build_within`).
  Scripted spawns (a boss, the hermit) are not the spawner's and ignore it.
  `--wildlife-test` W10b is the guard.
- **The inventory** is 8 x 4; the top row is the hotbar. A pick-up stacks
  onto the same item, then fills the first empty slot from the top left, so
  new kinds land in the hotbar. **1-8** use a slot: eat a food, equip or put
  away a tool. **Tools**: the axe (left click chops, and fights, only with
  it in hand: everything in the swing's wedge takes it at the swing's
  impact, creatures and trees alike -- see Creatures and stealth, "The
  swing volume")
  and the torch (in hand = the carried light; `F` still toggles the light
  directly, for debugging). **A new game starts with NOTHING** (`start`
  in items.json is empty since v32): wood comes from saplings punched for
  their branches and from fallen branches picked up under the trees (see
  Forage), and the WOODEN axe is made from six of it by hand; loose
  stones (Forage) then teach the STONE axe (3 wood, 2 stone, at a
  workbench) and the campfire (Building). **Only the wooden axe, the
  hammer and the club are made by hand**; every other crafted thing wants
  a station (see Felling for what each axe can cut).
  The jackhammer is in no recipe: `--give jackhammer`. **Empty hands
  PUNCH** (items.json `player.fist`: 6 damage, 1.9 m, `Punch_Jab`, landing
  at 0.22 s; `punch_cost` 4 stamina; heard at `punch_db` 60 where the axe
  is 82): a punch hits a creature and knocks a branch off a sapling, and
  fells no tree -- swung at a trunk it says "Too thick to break with bare
  hands" (`TreeFelling::wood_in_reach`) -- and breaks nothing built.
  `hand_tool()` returns the fist for an empty hand and `bare_handed()` is
  the one predicate. **Left Ctrl** crouches (see Creatures and stealth).
  **What a tool DOES is `ToolUse`, and digging is one of them**: `axe`
  (chops and fights), `weapon` (fights, fells nothing -- the club),
  `torch`, `dig` (the jackhammer) and `hammer` (building, ADR-009 phase 2,
  nothing yet). `swings()` is the one predicate for "can this be swung at
  a creature".
  **Tab** opens the inventory (the old fly/walk toggle is
  **F10**, a system key: `WM_SYSKEYDOWN`): click takes a stack, click again
  places it (merge or swap), Shift + click splits into an empty slot, right
  click uses. The game runs on behind it.
- **COVER AND WARMTH** (2026-12-23, not yet played; Valheim's early nudges to
  build). One rule, `engine/build/cover.{h,cpp}` (`cover_of` in main.cpp),
  numbers in pieces.json's `cover` block: a ROOF (4 of 5 rays up) and `walls`
  (0.7) of the horizon closed, by 24 rays against the build BVH within 20 m. A
  share of the circle, not "three of four sides", so it does not turn with the
  piece: three walls of a room are 75%, a corner at most 65%. Edited terrain
  counts too, within `rock_m` (5) to the side, or 20 m under a rock roof: a cave
  or a dugout is cover. Remembered per piece until a piece or the ground
  changes.
  - **The WORKBENCH is used only under cover** (a station's `needs_cover`; the
    furnace and tanning rack do not ask). It gates E and what is made there,
    NEVER building within its reach: its own roof and walls need it. The prompt
    says what is missing; its cover coming down while in use closes it.
  - **RAIN PUTS OUT AN UNCOVERED FIRE** (`Simulation::step_fires`) in `douse_s` (15) s
    of play at full rain, longer in a drizzle; a dry spell starts it over. Its
    unburnt wood is HELD (`Placed::doused`, `doused_at`; structures.bin
    BUILD005) and E lights it again for nothing, but not in the rain. The
    world's own fires are exempt. It asks `GameWorld::rain_falling`, the weather's
    rain and not what is drawn.
  - **A BED wants COVER and HEAT** to be slept in, not to be claimed: the same
    cover rule (`cover_wants`), then a burning piece with `heat_m` (the
    campfire's 10 m) in reach, else "It is too cold to sleep".
  - Guards: `--build-test` 1b, `--survival-test` B4, `--wildlife-test` W10b,
    `--session-test` C.
- **CLOTHING: armour bought with weight** (2026-12-13; weight since 2026-12-26, ADR-033). items.json kind
  `wear` with a `wear` block -- `slot` head / chest / legs / feet, `armor`,
  `poise`, `weight_kg`, `noise_db`. WHAT IS WORN HAS SLOTS OF ITS OWN, out of
  the bag (`Survival::worn` is an ITEM, not a slot; saved as `wears <part> <id>`, an
  older save's `worn <part> <slot>` moved out on load; gone with a grave); right click
  or the hotbar key puts one on, what it replaces taking its place in the bag, and a
  click on the worn slot takes it off (`take_off`; refused by a full bag). `Survival::hit`
  takes a creature's blow through the armour on VALHEIM'S CURVE -- armour
  off the blow while it is under half of it, dmg^2 / 4a over. The weight picks
  the load (above) and costs no action anything. A falling tree is NOT
  armoured: its blow arrives a frame's growth at a time and the curve
  taken off each slice would cancel a crushing weight. The two sets, made
  at the workbench: **wool** (hood, tunic, leggings, foot wraps: 2, 4,
  3, 2 wool) is armour 2.5 at 4 kg, light; **leather** (cap, tunic, trousers,
  boots: 1, 3, 2, 2 leather) is armour 6 at 10 kg, medium -- a
  satyr's 8-point blow takes 5.5 through wool and 2.67 through leather. Each
  piece has its slot's share: 20, 40, 25, 15%. The **leather-wrapped spear**
  (4 wood, 2 stone, a leather) is a weapon of 24 damage at 2.8 m in a
  narrow 40-degree wedge, against the club's 18 at 2.4 m over 110: it must
  be aimed. The inventory, with nothing under the
  mouse, totals the armour and poise, over a bar of the weight worn; the item panel shows a
  garment's numbers and a weapon's damage and reach (`engine.item`'s
  `wear_slot`, `armor`, `weight`, `noise`, `damage`, `reach`; `engine.player`'s
  `worn`, `armor`, `weight`, `load`, `load_lines`). `--survival-test` A1b (the curve, wearing,
  swapping, the loads, a blow through armour, a move and a
  save) and `--combat-test` 1b (the satyr's real blow on a player in the
  shipping leather set, put on through the hotbar: 2.67 taken) are the
  guards, with `--craft-test` B for the recipes. Nothing is drawn on the
  character, and the spear is not thrown (gaps.md).
- **The clock** runs in the window: a day is 30 real minutes (`clock`
  `day_length_min`), day 1 at `--time`'s hour. `g_clock` is it (game
  seconds since day 1, 00:00; `progress/world_clock.h`); the renderer's hour is set from it every
  frame, and the renderer integrates the sky (~0.3 ms) every 6 game seconds of
  it (`update_sky`). PgUp / PgDn move
  it, H runs it 360x. Headless modes never run it: their clock is `--time`.
- **C++ routes, Lua decides, as before**: `ui.cpp` hands Tab and 1-9 to
  `game.on_key`; `inventory.lua` and `hud.lua` decide what a click does and
  what is shown, through `engine.player()`, `engine.inventory()`,
  `engine.item(id)`, `engine.use_slot`, `move_slot`, `split_slot`,
  `engine.prompt()` (what E would do), `engine.messages()` and
  `engine.captured()` (script_api.h). Without a UI, 1-8 still use the
  hotbar.
- **Icons are data**: each item's `icon` is a list of ellipses, rectangles
  and polygons in a unit square, painted at 64 x 64 with 4 x 4 samples
  (`icons.cpp`) when RmlUi asks for the image `icon:<id>` (the UI renderer's
  `LoadTexture`, which still decodes no files).
- **The HUD** (`hud.rml`, `hud.lua`): hotbar top left, messages under it,
  the day and hour top right, the foods (icon, time left, a bar; the border
  lights when it can be eaten again) over the health bar bottom left,
  stamina bottom centre (fading out once full), and what E would pick under
  the crosshair. It touches an element only when its text changed.
- **F6 / F9** (and the session's autosave) save and load the CHARACTER (`build/saves/characters/<name>.txt`,
  text, items by id -- and no clock, which is the world's) and the WORLD
  (`build/saves/worlds/<name>/`, the picked plants among it): see "Saves and
  progression". A snapshot (F8) carries both.
- **`engine.exe --survival-test`** (`build/survival_test.txt`, exit code =
  failures): the rules on a test table it writes itself
  (`build/survival_test_items.json`), so retuning items.json moves nothing
  there -- eating, refreshing, replacing, wearing off, the decay curve,
  regen, the stamina delay, sprint, drowning, falls into ground and water,
  death and respawn, equipping through a move, stacks and splits, a save's
  round trip; then the shipping seed's forage at the spawn (the nearest
  plant picked, ripe again exactly regrow_days later, picks saved, another
  world's refused); then stills: `build/forage_ripe.bmp`,
  `forage_picked.bmp`, `survival_hud.bmp`, `survival_inventory.bmp`.
- **Cost**: walking at 1440p with the plants 6.22 / 6.09 ms against 6.06 /
  6.10 without (`--no-forage`) -- within noise.
- **Not done**: see gaps.md -- the window loop itself (keys, the clock
  running, sprint drain, a jump's cost, fall damage, the respawn) has only
  been run through its parts headlessly, not played.

### Items on the ground (ADR-009 decision 12b)

`engine/props/drops.{h,cpp}`, `shaders/drops.hlsl`; tuning in items.json's
`drops` block. **Nothing in this engine had ever put an item on the
ground** -- everything picked up was picked from its own system by its own
path, which is also why a dead creature drops nothing. This is that code,
built once and shared.

- **A KILL'S LOOT COMES OUT OF THE BURST, NOT THE KILL** (2026-12-14). A
  body with a ragdoll OWES its loot (`Corpse::owes`, the creature as it
  died kept for `creature_drops`' own rolls) and `corpse_pay` throws it from
  wherever the body lies: at the end of `corpse_burst`, AFTER the blast so
  it is not thrown twice; at Gore 0 as the fade ends; as it starts to sink
  past the ragdoll cap; and for every body still owing, before a world SAVE
  and in `corpses_clear` (bodies are not saved). A death with no ragdoll
  -- out of sight, the roll-over fallback -- drops at once as before.
  `--wildlife-test` W13: 0 items at the kill, 3 out of the burst, 3 by the
  end of the fade at Gore 0.
- **A KILL'S LOOT IS THROWN, NOT SET DOWN** (docs/adr-018 phase 1,
  2026-12-12). `creature_drops` calls `Drops::throw_out`: a dynamic convex
  hull (`PhysicsWorld::add_convex`, from the drawn vertices) out of the
  body's middle at items.json's `pop_up_ms` / `pop_out_ms` / `pop_spin`,
  as up to `max_thrown` (8) objects a kill with the count split between
  them, every roll from the creature's hash. **A flying drop never merges**;
  it settles under `settle_speed` for `settle_s`, or asleep, or after
  `air_max_s`, and is then the old drop exactly -- body gone, pose kept,
  merged within `merge_m`, a bundle's static capsule. So the cost is what
  is in the air. Everything else (felled wood, refunds, a spit) still
  calls `add`, and `add` now takes the ITEM'S shape unless asked for a
  branch.
- **A drop's SHAPE is its item's** (items.json `drop_shape`, a closed
  vocabulary refused on a typo: `bundle`, `branch`, `haunch`, `fleece`),
  one mesh and one instanced draw per shape, and a vertex `mat` (tint,
  bone, fleece, meat) for what a tint cannot say. Wool is a fleece and the
  muttons and burnt meat haunches. Haunches and fleeces take no collider at
  rest.
- **CAUGHT two ways**: E reads a flying drop's live pose (a third more
  radius); and `drops_catch`, every frame on foot, takes any drop AIRBORNE
  (`kAirborneGap`, no contact for 0.1 s, watched through Jolt's contact
  listener) and older than `catch_grace_s` whose SWEPT path passes within
  the player's capsule -- unless the bag lacks room. `drops.bin` is
  DROPS003 (a flying flag: a save mid-flight falls on load).
- **Resting loot presses the grass** (`stamp_trample`, 0.7 m, last in the
  map's budget): a 15 cm joint in a 60 cm meadow was invisible otherwise.
- **`--combat-test` E is the guard**: a two-star sheep throws 7 objects
  holding all 9 items rolled, all at rest in 1.7 s within 1.8 m, none
  keeping a body; one thrown at the chest is caught at 0.47 s, one landing
  short is not, E takes one 1.2 m up in the air, and one saved mid-flight
  lands on the real surface (0.02 m) after loading. Stills
  `build/loot_flying.bmp` and `loot_rest.bmp`.

- **FIREWOOD WEARS PHOTOGRAPHED WOOD, AND POPS IN** (2026-12-14). A
  bundle of the logs' own item (`set_scanned`, which `set_drop_tints` calls
  for `logs.wood_item`) takes one scan library row (claimed in
  `init_builds`, beside the pieces', so a reload re-claims it): the CC0
  **`Bark012`** on the logs' sides, its OWN colour (retinted to the bundle's
  tint it came out orange) and tiled 1.6x finer than a trunk's, its
  fissures ALONG the log (u round it, v along it); and **`Wood059`** on the
  cut ends, pale sapwood with wobbled rings and a bark rim. A vertex
  carries a `uv` in metres and its log's `ax` (the normal map's frame);
  the row rides in the instance's `fade` (fade + 4 x (row + 1)), since
  `DropGpu` has no word to spare. Gradients are taken before the material
  branch (non-uniform flow); the geometric normal decides the sun. No
  packs: the old flat tint. A new bundle is set down at 80% and swells
  past full and back over `kPopS` (0.35 s), a pile topped up a little;
  `finish_pops()` is for stills, which never tick `update`.
- **A bundle, drawn the same whatever made it**: one procedural model
  (three short logs in a heap, cut ends and all), instanced on the
  TERRAIN's root signature after the mushrooms, tinted per item -- so a
  future material is a colour, not a mesh. Lit like any opaque surface,
  the local lights and the wet world included; it casts no shadow yet.
  The fade is the trees' dither, because this pipeline is alpha-tested and
  depth-writing like everything else (ADR-008 decision 13).
- **Merged on spawn, and that is the feature**: a new bundle within
  `merge_m` of one of the same item joins its count. **0.8 m is a
  compromise, not a solved problem** -- it has to be under a round's
  spacing along a log (`billet_max_m`, 1.2 m) or a whole log's wood
  collapses into one pickup, and that leaves it too small to merge a
  1 m-module wall coming down. Buildings will want one drop per destroyed
  CELL rather than per piece (gaps.md).
- **STATIC, and SET DOWN rather than dropped.** A bundle is placed on the
  edited ground under it (`set_ground`, `GameWorld::ground_below`, so one
  left over a dug pit lands on the pit's floor), given a yaw of its own
  from its id, and collided with ONE STATIC CAPSULE along its length
  (`add_static_capsule`). There is no falling phase at all. A dynamic
  body would have to tumble, settle, be levelled and then be swapped for
  this anyway, and every step of that was a way for a heap of logs to come
  to rest standing on its ends -- which is exactly what the first version
  did, because a sphere has no idea which way up its contents are. It also
  rests with its CENTRE a radius up, so the model floated by that much
  until the draw subtracted it. Both problems are gone with the body.
- **Nothing ticks and nothing moves**: `update` only notices the ones
  whose time is up. Gone `despawn_days` game days after it was made,
  compared against the clock when it is looked at -- the forage's
  regrowth rule.
- **Sized at `drops.size` (0.85 m) and the aim radius goes with it**
  (`pick_radius`, 0.25 + 0.6 x size): a fixed radius makes a big drop no
  easier to aim at than a small one, which is the opposite of what the eye
  expects.
- **THE REACH IS FROM THE HAND; THE RAY IS NOT CAPPED BY IT.** `aim`
  capped the ray at `reach` as well, and in third person the camera is
  `g_cam_dist` (4.5 m) behind the player -- so a bundle a metre from their
  hand is five metres along the ray and every one of them was rejected.
  It worked only in first person, which reads as *"the player model is
  blocking the raycast"*. `Forage::aim` had the right shape all along:
  gate on the distance from the HAND and on the terrain the ray met,
  never on how far along the ray the thing is, and score by
  `t + 3 x perpendicular` so the one under the crosshair wins.
- Saved to `build/drops.bin` on F6, anchored to the field id like the
  edits and the felled trees. `--no-drops` for A/B.
- `--fell` phases 6 and 7 are the guard: a half chopped through leaves
  **3 bundles** and 1 trunk piece, and then **the window's own `pick_up`
  and `update_prompt` are driven**, not `Drops::aim` behind them -- the
  crosshair must say `[E] Pick up 3 wood` and the wood must land in the
  inventory, **from an eye `g_cam_dist` behind the player** -- the
  distance is printed and asserted over 1 m, because the bug this phase
  exists for only happens in third person and a check that quietly became
  first person would go green with the game unplayable. A ray down onto a
  bundle must also hit a STATIC prop. The bundles come back through a
  save. Two real faults came out of writing it: the reach is measured
  from the PLAYER'S HEAD (`chop_origin`), so a test that moved only the
  camera picked up nothing -- and once it walked up properly, the
  third-person ray cap above.
  `build/fell_bundle.bmp` is one up close -- the wide shot had it four
  pixels across, which is no way to look at the thing a player walks up
  to.

### Building (ADR-009 phase 2)

`engine/build/`, `game/data/pieces.json`, `shaders/build.hlsl`;
`--no-build` for A/B. **The hammer IS build mode**: left click places,
**right click opens the BUILD MENU**, **middle click takes a piece back in
full**, **the wheel TURNS the ghost 22.5 degrees a notch**, Shift + wheel
quick-swaps the piece without opening the menu, **Q turns snapping on and
off** and Alt is a momentary free while held. Turning is what a builder
does between every placement and choosing a piece is what they do once,
so the wheel has the common verb and the menu has the other.
**R is gone** (ADR-009 decision 9c): it stepped through the joins the
pose solver would not choose, and with the solver gone there is no list
to step -- a snap is a translation, so the join you get is the one
nearest the crosshair and the way to pick another is to point at it.

- **SIZES ARE PARAMETERS, not twelve authored meshes.** A piece is a
  `shape` -- a closed-vocabulary kind (`wall`, `floor`, `roof_45`, `post`,
  `beam`) and its numbers -- and the mesh, the collision hull AND the
  snap points are all derived from them. A `3x1` wall is one more row in
  the data and no code, and a snap point can never be out of step with
  the geometry it sits on because nobody typed it twice. **Every kind
  reads its numbers the same way** -- w across, h up, thickness deep --
  except a floor and a roof, whose h is DEPTH because they lie down; the
  1 m set are *panels* and the 2 m set *walls*, which is `name` and
  `category` and nothing the engine depends on.
- **A POST STANDS AND A BEAM LIES, and for a while neither did.** Two of
  the three numbers in those rows were a lie -- a post was built square
  from `thickness` and ignored its `w`, a beam was `thickness` tall and
  ignored its `h` -- so the data said one thing and the mesh was another.
  Both are w across, h up, thickness deep now, which is the wall's own
  reading, and a portal frame -- two posts, a beam across their heads --
  is three placements and no special case.
  **Both also looked VERTICAL in play, and that half of it is gone with
  its cause.** A beam's only sockets were its two `End`s, which face
  along the beam, and snapping put the ghost socket's NORMAL onto the
  target's -- so mating an end to a post's head, which faces up, turned
  the beam's own length straight up and it stood like a short post. No
  socket has a normal any more and a snap never turns anything (decision
  9c), so that failure cannot recur; what is left of the lesson is about
  DATA, not sockets: a row that describes a shape has to be read the
  same way by the mesh, the hull and the lattice, and the way to know it
  is to look at the shape rather than at a still of it.
- **The BUILD CELL is 8 m and serves five consumers**, which is what
  makes it worth defining: the merged collision, the instance range, the
  box to re-answer when the voxelisation is asked (phase 3), the
  navmesh's obstacle list (phase 3) and a save's granularity. **Every
  write goes through `place` / `remove` / `damage`**, which dirty the
  cell and bump a generation; nothing else may touch the map.
- **A PIECE'S COLLISION HULL IS ITS DRAWN MESH, not its box.** It was
  the axis-aligned box, on the grounds that a merged cell wants as few
  triangles as it can get and nothing is gained by colliding a roof's
  bevel exactly. The first half is true and the second was wrong about
  which piece: every other kind IS a box, so the box cost nothing and
  bought nothing, and a ROOF is a sheared plate whose box is the whole
  2 x 2 x 2 m of air it leans over. **A roofed room could not be walked
  into**, and a player reported exactly that and guessed the cause
  exactly. The mesh is six quads for every kind in the table, roof
  included, so it is the same twelve triangles and the right shape.
- **AND THE PLAYER WAS 2.30 M TALL.** Jolt's capsule takes the half
  height of its CYLINDER, so the body is 2 x (half + radius), and at
  0.80 + 0.35 that is 2.30 -- half a metre taller than the character
  drawn inside it and half a metre taller than the agent the NAVMESH is
  built for (`nav_tile.h`: radius 0.4, height 1.8). Three numbers
  describing one person disagreed, and the mesh was promising headroom
  the body did not have: *"when building a floor with two poles and then
  two beams across, the player cannot enter the hole made"* -- a doorway
  two metres under a beam, which is every doorway anyone builds. It is
  0.55 + 0.35 now, an honest 1.80, which is where the walk camera's
  pivot (1.55 m over the feet) always said the head was.
  **`main.cpp` had its OWN COPY of those two numbers**, used by the view
  constants and by `--overhang`'s verdict, so the fix moved physics and
  left the test doing its arithmetic at 2.30: a capsule correctly
  stopped 3 cm under a slab was reported as "a COLLISION FAILURE". One
  source of truth now (`character_height`, `character_half_height`,
  `character_radius`), and `--build-test` asserts the body and the
  navmesh's agent agree.
  **AND THEN 1.70 (2026-12-06), for a roof's EAVE.** A roof's lattice is
  on its plate's TOP surface, where every other piece's is mid-thickness,
  so a roof sitting on 2 m walls hangs its plate's underside 0.17 m
  (45 degrees) or 0.13 m (shallow) below the wall tops: a doorway with an
  eave across it left **1.77 m** over the deck against a 1.80 m body and
  Jolt's 2 cm of padding (a player's snapshot: a walkway between two walls
  with a roof's eave spanning it). Inside a room it never showed, because
  the plate rises a metre per metre away from the wall. Collision that
  stopped at the snap surface was the other option and was not taken: a
  head 15 cm into the planks under every eave. 0.50 + 0.35 is 1.70, the
  navmesh's agent is 1.70 with it (seven 0.25 m cells where it was eight),
  and **the drawn body is SCALED TO FIT** (`CharacterAnimator::set_scale`,
  the capsule over the model's own top -- 1.84 m on the male pack, his
  hair, so 0.924; creatures share it): unscaled, a head physics lets under
  an eave goes through it on screen. The scale is in the animator's one
  placement transform, so skinning, `joint_world` (the torch, the axe's
  origin) and the planted foot agree, and the gait's speeds and stride
  scale with it or the shorter legs would skate. `--build-test` 14c is
  the reported case: 1.77 m of eave over the deck, and they walk under.
- **Collision is ONE merged static mesh per cell**, not a body per
  piece: the 14-piece hut in `--build-test` is **2 bodies**. The pieces
  stay individual in the map, so destroying one is still a piece going
  away -- the merged shape is derived, the same relationship the mesher's
  chunk has with the field. It needed `PhysicsWorld::add_static_mesh`,
  because `add_prop_mesh`'s shape table only ever GROWS (the rocks' twelve
  models are made once and never freed) and a cell remeshed on every
  placement would leak a shape each time; this body owns its mesh and
  `remove_body` takes it.
- **Drawing is instanced, one draw per piece type.** A wall of four
  hundred panels is one `DrawIndexedInstanced`; merging them would also be
  one draw call and would cost a vertex-buffer rebuild per placement, the
  per-piece tint, and a destruction path that has to re-split the merge.
  On the terrain's root signature after the drops, and into the cascades,
  so a hut shades its own floor.
- **A PIECE OUT OF THE CAMERA'S FRUSTUM STILL CASTS A SHADOW, and for the
  whole of phase 2 it did not** (fixed 2026-12-04). `prepare` culled
  against the CAMERA and `record_shadow` drew that same list, so standing
  in a sealed hut the ROOF over the eye and the WALL behind it were in no
  shadow map at all -- not a cascade, not a face of any shadowed local
  light -- and the sun poured straight through them. The mist in the room
  scattered 100,000 lux of it at the eye and a sealed hut read **1.89
  nits against 0.0029 now, 17.5x -> 10,480x**. The trees cull per cascade
  and the rocks keep a sun list of their own; here one list is enough,
  PARTITIONED -- the instances in the frustum written first, `count` of
  them for the camera, `shadow` for all of them -- so a caster costs one
  extra instance in a draw that was happening anyway. Cost: standing in
  the test hut 4.382 ms told against phase 1's 4.393, the two-storey hall
  3.085 against 3.058, and walking the shipping world, where no group is
  ever filled, 6.48 ms.
  - **A GUARD THAT READS A SURFACE COULD NOT SEE IT.** Every interior
    surface of a sealed room faces away from the sun, so its direct
    target is zero whether the roof is in the map or not -- which is
    exactly what was measured, and read as "the cascades shadow the
    room". The AIR is the only receiver in a room with no normal to hide
    behind, and the mist is what showed it.
  - **A BIAS OF ONE METRE TOWARDS SHADOW CHANGED NOTHING**, which is what
    turned a bias hunt into a culling bug: no constant can shadow a point
    against an occluder that was never drawn. Before that, zeroing the
    mist's SUN term wholesale took the room to the histogram floor and
    named the term; the still showed the leak as a SHAFT, with a soft
    diagonal edge, which is a shadow boundary and so says something was
    casting and something else was not. **Take a term out before gating
    it**: a gate hides a leak, deleting it locates one.
  - `kMaxDrawn` (16384) and `kDrawDist` (160 m) are the only culls left on
    the caster list, so a large base pays for every piece in every cascade
    and in all six faces of every light (gaps.md).
- **A SNAP MOVES THE GHOST AND NEVER TURNS IT** (ADR-009 decision 9c,
  which is Valheim's rule). The ghost goes where the player is pointing
  -- the nearer of what the terrain ray met and what the pieces did, or
  arm's length in the air with neither in reach; one of its own snap
  points is paired with one belonging to a piece near it and the ghost is
  TRANSLATED so the two coincide. Which way the piece faces is the
  WHEEL's and nothing else ever touches it.
- **WHICH PAIR is three rules, and the first version had only half of
  one.** It took the CLOSEST pair, which is "the join that disturbs the
  aim least" and is right as far as it goes -- and it could not place two
  2x2 pieces side by side at all. **The arithmetic is worth keeping,
  because it is a property of the lattice and will be true of every piece
  2 m or more across.** Point anywhere on a 2x2 floor's own deck with a
  2x2 floor in hand: the ghost sits at the hit point, so its lattice is
  the target's shifted by the aim's offset from the target's centre,
  which is at most 1 m. Every pair that can be taken moves the ghost's
  centre onto a WHOLE METRE of the target's -- 0, +-1 or +-2 m -- and the
  nearest such metre is whichever is nearest the aim offset, so it is 0
  or +-1: a whole or half burial, from anywhere on the piece. The tile
  beside it, at +-2, only wins once the aim is 1.5 m from the target's
  centre, which is half a metre PAST its edge -- off the piece, onto
  whatever is there, and over nothing at all when the deck is in the air.
  Hence "very difficult to intuitively place/snap 2x2 pieces together",
  and hence the screenshot of a deck that would not extend. A 1 m panel
  hides it, because for a 1 m piece "+-1" IS the tile beside it.
  - **A JOIN IS MEASURED FROM THE CROSSHAIR AS WELL AS FROM THE GHOST.**
    A candidate's cost is the SMALLER of how far the target point is
    from where you are pointing and how far the ghost would have to
    move. The second is the old rule and keeps the old gesture working
    -- point where the piece goes and the nearest join pulls it in.
    The first adds the gesture that was missing: **point AT a join.**
    Note what it does to the CHOICE, which is the real reason it is
    shaped this way: the crosshair's distance does not depend on which
    of the ghost's own points mates there, so all of them tie and the
    next rules decide. **The aim picks the JOIN; the alignment picks
    the MATE.**
  - **A JOIN MAY NOT BURY THE GHOST** in what is already built. This is
    what removes the half-overlaps, and it is the thing the old rule
    could not express: the overlapping placements are not merely worse
    than the tiling one, they are not placements at all. It is every
    nearby piece and not only the one being joined to, because the next
    rule would otherwise score a ghost laid exactly over some third
    piece as a perfect fit -- which it is, arithmetically. Nothing is
    REFUSED for overlapping, which decision 9c settled and which still
    stands; this is only what snapping will CHOOSE, and free placement
    puts a piece anywhere.
  - **THE BIGGEST JOIN WINS**: of what is left, the placement that lands
    the most of the ghost's own points on points already there. A 2x2
    meeting a 2x2 along a whole edge shares THREE points; the same tile
    slid a module sideways shares two; corner to corner, one. So like
    meets like -- "if the current object has, at its current
    orientation, a same length edge being snapped to, favour the whole
    edge" -- and it costs no rule about edges anywhere, because an edge
    is just where several points agree at once. It also settles what no
    single pair can see: a 2 m beam laid across two posts 2 m apart
    meets BOTH their heads where the same beam centred on one post meets
    one, so the portal frame falls out of the count. Ties go to the
    shortest move, and the first found after that.
- **BURIAL IS A SHARE, NOT A DISTANCE** (`kBuryShare`, a quarter), and
  the obvious measure is wrong in a way worth recording. Penetration
  depth -- the shortest translation that separates two boxes -- says a
  wall standing on a floor is 6 cm in (true) and that two floor slabs
  lying HALF OVER EACH OTHER are 12 cm in, because the cheapest way to
  separate two coplanar slabs is to lift one by its thickness. The
  shortest way out of a real burial is shorter than the thickness an
  honest join buries, so no distance can separate them. What does is the
  overlap measured AGAINST THE PIECES: along each of the six face axes,
  the overlap over the LARGER of the two pieces' extents on that axis,
  and the LEAST of those six. A wall on a floor is 6 cm of a 2 m wall
  (3%), a beam crossing a post 20 cm of a 2 m beam (10%), a roof climbing
  from another roof 17 cm of its 2.17 m box (15%); two pieces laid over
  each other share half of both on some axis, because the lattice can
  only offset them by whole metres along any axis they are whole metres
  through. 15% against 50% is a gap, not a guess. Six axes and not
  fifteen is EXACT rather than conservative here: every pose is a yaw, so
  the two boxes share a vertical axis and the nine cross products are the
  degenerate ones.
- **The snap radius is ONE MODULE** (`kSnapRadius` 1.0 m, and the tuning
  panel's Build group has it live). It is reasoned, not tasted: the
  lattice is 1 m, so a point anywhere on a piece's own surface is within
  half a module's diagonal (0.71 m) of one of that piece's joins, and a
  radius of a module means every surface you can point at offers you its
  lattice. Smaller and the middle of a 2x2 face reaches nothing; larger
  and it grabs at joins a whole piece away.
- **THE REACH IS FROM THE HAND; THE RAY IS FROM THE EYE, and in third
  person those are METRES APART** -- the drops' own lesson, learned here
  a second time and reported the same way: *"I had to go into 1st person
  view, the model was interfering with raycasting to objects for
  snapping"*. It was not the model and it was not the raycast.
  `Structures::aim` has always read `reach` as a distance from the hand
  and gates its hit on that, but the solver compared the hit's distance
  ALONG THE RAY against the same number -- and with the camera 4.5 m
  behind the player, a piece a metre in front of them is 5.5 m along the
  ray, so `rdist < reach` threw away every piece further than half a
  metre ahead. In third person almost nothing was ever the aim's target,
  and the ghost fell back to arm's length from the CAMERA, which is the
  player's own feet. First person has eye == hand and none of it happens.
  The reach is turned into a ray parameter once, at the top of step 2,
  and the comparison is made along the ray.
  **The terrain ray was the other half of the same mistake**: a flat
  `kBuildReach + 4` from the camera, where the camera sits 4.5 m back by
  default and as far as 18 m on the wheel, so the ground more than about
  four metres ahead was never found and zoomed out none of it was. It is
  the camera's own distance plus the reach now. Clamping the terrain HIT
  to the reach as well was tried and put back: it is a refusal nobody
  asked for, and the ray's length already bounds it.
  **Measured by putting the old line back** (`--build-test` 6c): the same
  aim from a third-person eye and a first-person one landed **3.46 m
  apart**, the third-person one joined NOTHING with its ghost 0.61 m from
  the hand where first person joined the wall at 3.17 m; and with the
  camera 10 m back, the ground 3.5 m ahead put the ghost **7.95 m** from
  where it was pointed.
- **THE SKELETON IS A 1 m LATTICE WITH NO BUILD THICKNESS.** A piece has
  thickness to the eye and to physics and none to construction: along any
  axis it is under a metre through, its points collapse to the MIDDLE of
  that axis -- centrally in the model, which is what lets a beam lie half
  sunk into the post it crosses instead of perched on it. Along any axis
  of a metre or more they run every metre, both ends included. So a 2x2
  floor has NINE points (four corners, four edge middles, a centre), a
  2 m beam three along its line, and **a 1 m panel just its two ends**:
  the spans are `n = round(extent)`, so a 1 m edge is ONE span and grows
  no midpoint. That last is the point of the arithmetic rather than an
  accident of it -- a midpoint on a 1 m piece is exactly the third slot
  that used to straddle both halves of a 2 m wall.
  A ROOF is the one shape laid out differently: its lattice is in PLAN
  and lifted onto the plate, because a 45 degree slope is 2.83 m long and
  will never be a whole number of metres while its plan depth always is.
  That is what lands an eave corner on the wall top under it and on the
  ridge corner of the plate below it, with nothing having to say so.
  Everything is on a whole metre by construction, so a run is collinear
  because both pieces' points are, and **a storey is exactly 2.00 m foot
  to foot** rather than 2.12, because a floor slab contributes nothing.
- **WHAT THIS REPLACED, and why it is worth writing down.** Snapping used
  to infer the POSE as well as the place: a target piece chosen by the
  ray with hysteresis, an edge chosen by projecting the aim into that
  piece's own normalised box, ten socket KINDS and a mating table saying
  which edges were allowed to meet, a rotation solved from the two mating
  faces, a lattice of slots sliding a smaller piece along a bigger one,
  and R to step through the joins the rules would never choose. Every
  part of it was correct and each was built to fix something real; the
  whole was unlearnable, and a player said so a day after it shipped:
  *"snapping appears to now be overly complicated and now hard to easily
  and consistently place common build items contiguously -- especially
  floors, and where you can't see the actual edge you are attempting to
  attach to... our R key system is making this too complex."*
  **The diagnosis is one sentence: it was inferring the pose.** A pose
  inferred from two mating faces is ambiguous -- a ridge offers both the
  plate that carries on up the slope and the one turned half round
  against it -- so a preference rule had to break the tie, which made
  some joins unchoosable, which is why R had to exist. And R cannot be
  used: it is an index into a list only the solver can see, so to know
  how far to step you must already know what the solver decided. Kinds
  existed to stop the pose rule satisfying a correspondence it should
  not; the edge search existed to pick which pose to infer; the slot
  lattice existed to slide the result along. Take the inference away and
  all four fall together. `placement.cpp` went from 561 lines to 211.
- **WHAT IT COSTS, said plainly**: you must turn a piece yourself before
  it will land the way you want. A wall across the end of a run is a 90
  degree turn of the wheel and the second slope of a gable is 180 --
  where R used to reach them. That is the trade, and it is the right way
  round: turning is one visible key with one visible effect, where R was
  an invisible index. The one measured consequence is that **a run on a
  slope now CLIMBS in whole metres**: the old solver placed in the
  target's frame and never consulted the ground, so six walls up a 1.36 m
  rise came out dead level; a translation puts the ghost where the player
  points, and pointing at rising ground steps the run up a module once
  the ground is more than half a module ahead. That is what someone
  walking a wall up a hill wants, and the lattice still guarantees the
  part worth guaranteeing -- a wall can never land BETWEEN two modules.
- **A ROOF'S PITCH IS A PARAMETER** (`shape.rise`, defaulting to the
  depth, which is the 45 degrees the kind is named for). The mesh, the
  hull and the lattice follow from it, including the vertical drop that
  gives the plate its thickness -- which was written as `t x 1.4142`, a
  constant only ever right at 45. `wood_roof_2x2x1` is 26.6 degrees and
  two of them share their edge to 0 mm.
- **NO CAP MAY TRUNCATE THE LATTICE IN SILENCE.** Two fixed-size arrays
  are left and both truncate at the END: the solver transforms at most
  256 of a ghost's points, and the ghost shows at most 64 dots. Over
  either, a piece would be snappable by only part of itself, or the
  player would stop being shown joins that still work. `--build-test`
  section 17 counts them out of the TABLE rather than at one site,
  because what goes over a cap next is the next row anyone adds to
  pieces.json -- which is exactly how the old join cap went over, the day
  the floor got an underside, at a site no test aimed at.
- **THE GRAIN IS A PARAMETER TOO** (`build.hlsl`'s `grain_look`), and it
  is there to be READ, not admired: **a wall's two broad faces are told
  apart** -- its +z face was CLAPBOARD and its -z face sheathing with
  studs on it, until a player saw one wall boarded two ways and both
  faces came to stand their boards up, the inside growing RAILS instead
  (below); a floor's planks run along its own x, which is the only
  thing that says which way a square is turned; a roof gets shingle rows
  across the slope; a post and a beam get grain down their length and
  RINGS on their sawn ends. All of it is a function of the MODEL-space
  position in metres, so a 1 m panel and a 3 m wall are the same boards
  at the same pitch and a new row in pieces.json needs no art -- the
  same argument decision 1b makes for the mesh. Scans were the
  alternative and the library has ground, rock and bark and no planks,
  so it would have meant 180 MB a fresh checkout does not have.
  **The studs are half a metre apart anchored at x = 0**: every piece is
  a whole or half metre wide, so one lands on each EDGE at any size and
  two walls butted together read as ONE stud at the seam -- the pattern
  tiles for the same reason the placement lattice does.
- **THE GHOST IS THE PIECE ITSELF, SEMI-TRANSPARENT**: same grain, same
  lighting, same exposure, washed green or red and blended at about half
  opacity, because which way round a wall faces is a thing to decide
  while the wheel can still change it. It was a flat colour behind a 4x4
  ordered dither FIXED IN SCREEN SPACE, and that is what read as *"a
  stand-in that fades in over time"* -- nothing faded; as the aim moved
  each pixel flipped between the ghost and the ground behind it, TAA's
  clamp fought that, and it only looked like a surface once the player
  held still. Three things follow. **Blended means LAST**: it is
  recorded after the ground cover beside the particles' additive pass,
  for the reason ADR-008 paid six measurements to learn -- though it
  still WRITES depth (front faces only, and a piece is convex, so one
  layer), which gives TAA a motion vector and hides the sparks behind
  it. **It is lit as if IN THE OPEN** -- no cascade shadow, no AO, a
  wrapped terminator: the honest version was measured first and
  vanished (tens of nits on the hut's shaded side against sunlit grass
  in the thousands), and a thing that is not there yet has no business
  standing in the shade of what it is about to join; keeping the
  exposure is what `scene_flat` threw away, so it still reads in a cave
  and a torch lights it. **And the joint markers ignore depth now**,
  which is how that was found: they tested LESS like any solid and were
  only ever visible through the dither's holes.
  `fwidth` is taken ONCE at the top of the pixel shader, before any
  branch: `mode` and `look` are per instance, and ADR-008's `cloud` mode
  lost a whole particle kind to a derivative in non-uniform flow. The
  kind rides in the instance struct's PADDING, which is exactly the room
  a one-value lookup needs.
- **The FIRST piece faces the player, and every one after it KEEPS THE
  LAST FACING.** The free branch knew only the wheel, so every wall came
  out facing world +x however you had walked up to the spot; `Aim::dir`
  was sitting there unused. Its heading is snapped to the same 22.5
  degrees the wheel steps in -- but only for the very first piece, since
  after that the pose just placed is the better answer: going on in a
  straight line is the commonest act in build mode and *"it gets
  annoying having to rotate constantly to reposition back to the same
  orientation"*. **The wheel is FOLDED INTO the kept pose and reset**
  (`keep_facing`, `g_build_turn = 0`), or the turn would be applied
  twice and every piece in a run would come out a notch further round.
  A SNAPPED piece is untouched by this: it takes its target's frame,
  which it already knew.
- **THE GHOST DRAWS THE LATTICE, not the chosen edge**: every snap point
  within 2 m of the CROSSHAIR (which is where the joins in reach now
  are -- see the join rule above) is a small blue-grey cube and the one
  actually taken
  is a larger amber one. It was the chosen EDGE as a bright bar and the
  target's other edges as faint dashed ones, which told the player where
  the solver had landed and nothing about where else it could have -- so
  finding the next join still meant walking up to it, which is the half
  of *"you can't see the actual edge you are attempting to attach to"*
  that no amount of solver work was ever going to fix. The marks are
  worked out in the SOLVER, where the geometry already is, and the
  renderer only instances a unit cube scaled by `BuildGpu::tint` (a
  marker's colour is its `mode`, so `tint` is free to carry a size).
  They are SOLID: the faint ones used to be half-dithered, which reads
  as a suggestion on a bar two metres long and as mottled noise on a
  cube three centimetres across. They ignore depth, so the lattice
  behind a wall is still visible. `build_joint.bmp` is the picture.
- **Support, for now**: the first piece must touch the edited ground and
  every later one must touch a placed piece -- and **nothing is refused
  for overlapping any more**. A zero-thickness skeleton puts a wall's
  foot on the mid-plane of the floor it stands on, so every ordinary
  join interpenetrates by half a piece thickness; the old refusal (a
  hair of slack, so coincident faces were fine and a wall through a wall
  was not) would have forbidden them all. Nothing propagates either, so a
  tower of any height stands and a cantilever forty metres out stands.
  The connection graph is RECORDED and read by nobody, because adding
  the field later is a save migration and retrofitting the graph is
  worse: `Placed::contacts` is what a piece was placed against,
  `grounded` whether it touches the real EDITED ground, `support` is
  reserved. **`grounded` was a hard-coded false** -- the only setter
  was the save's loader, so every structure ever written recorded every
  piece as ungrounded, which is worse than not recording it: the saves
  would have been WRONG when a rule first read them, which is exactly
  what reserving the field was meant to prevent. `--build-test`
  section 16 asserts the graph through a save.
  **The structural rule itself is deliberately not decided**: it
  depends on materials that do not exist (stone on a wood frame is a
  different question from stone on stone) and on how much realism is
  wanted. ADR-009 decision 11b and gaps.md list what is solid --
  including the three prerequisites nobody has: a piece has no
  MATERIAL (the ADR's own example JSON showed one the loader never
  read), the graph has no EDGE LENGTH (Valheim's value falls with
  distance ALONG it, which is what caps an unsupported span), and
  ground contact GOES STALE because a structure is never told about a
  dig.
- **A station is a PIECE with a `station` block** -- that is all a
  workbench is. A build recipe needs one within its `radius_m` (20 m) of
  the player AND of where the piece would go, or someone at the edge of
  the ring builds twenty metres further out. The workbench itself needs
  none, which is how anyone gets a first one.
- **A STATION IS USED, NOT STOOD NEAR** (2026-12-13; the workbench only UNDER
  COVER since 2026-12-23: see "COVER AND WARMTH"). E on any piece with a
  `station` block (`aim_station`, prompt "[E] Use the workbench") sets
  `Survival::set_at_station` and opens the inventory on it
  (`inventory.open_station()`); an ITEM recipe with a station is made only
  there -- in reach and not in use is `CraftResult::AtStation`, "Made at a
  workbench: use it with E" -- so the stone axe and the torch are made AT
  the bench. Tab opens it with the hands (`engine.leave_station()`), and the
  column lists the learned recipes made in THAT place alone (craft.lua's
  `made_at`): a station's own while it is in use, by hand the hands' own.
  Nothing says where the rest are made: this is a game of discovery. Walking more than
  `kStationLeaveM` (4 m) off it, or it coming down, leaves it
  (`station_frame`) and closes the panel. A BUILD recipe is unchanged: the
  hammer only needs the station in reach. `Survival::craft_why` names the
  station in every refusal, which closes the "always says workbench" gap.
  The second station is the **tanning rack** (`kind: rack` -- two posts, two
  rails and a hide, `build_rack`; the hide is `mat` 3.3 in build.hlsl, pale
  rawhide): built near a bench from 6 wood and a skin, and at it a goat's
  `skin` (creatures.json `drops`, one a goat) becomes `leather`. Holding
  a skin teaches both. `--craft-test` B and `--build-test` 1b (E on the
  real bench through `pick_up` and `update_prompt`, the stone axe refused
  then made, walking off) are the guards; `--combat-test` D5 counts the
  skin.
- **The build menu is the hammer's** (`game/ui/build.rml`,
  `game/scripts/build.lua`, right mouse): tiles grouped by the recipe
  table's own categories -- the tab is the last part of
  `"building/walls"`, so a new category is one more recipe row and no
  script -- each with its cost, greyed when it cannot be built, the one
  in hand outlined, and a footer saying why. A click puts the piece in
  hand and closes, because the next thing anyone wants is the ghost.
  Out in the world the wheel turns the ghost and Shift + wheel steps
  through these same entries, so the menu is for choosing and the wheel
  for the piece already chosen.
  **A PIECE NEVER APPEARS IN THE CRAFTING COLUMN**, and that is the
  point: `engine.recipes()` is what is MADE into the bag and
  `engine.build_recipes()` what is PLACED, two disjoint halves of one
  table (`recipe_views(bool)`). Before this, every wall sat in the
  inventory wearing "That is built, not crafted" -- a list of things you
  cannot do -- and there was nowhere to see what the wheel had just
  cycled to. A toast now says "you can now make: ...; and build: ..."
  for the same reason: the two live in different windows.
- **`can_build` is the build menu's question and `can_craft` cannot
  answer it.** `can_craft` refuses every piece with `NeedsBuilding`,
  correctly, so a menu greyed by it would grey everything. `resolve_build`
  is the second evaluator beside `resolve_craft` -- the same gates on the
  cost and the station, no room check, since the output goes into the
  WORLD -- run on a copy to ask and on the real inventory to take, so the
  greying and the click can never disagree.
- **FREE MATERIALS: a debug dial for build testing** (`Survival::
  set_free_materials`, the tuning panel's Build group -- the ` key --
  and `--free-build`). Every recipe reads as known, every cost is waived,
  and NOTHING is taken or refunded. The last part is the point rather
  than an optimisation: handing the player a stack of wood instead would
  spend an inventory slot that should hold a tool, and taking a piece
  back would hand back wood that was never spent.
  **It is a pure OVERRIDE, session state, never saved**: `known_` and the
  held set are untouched, so switching it off restores the real discovery
  exactly, no toast fires either way, and a save written under it is an
  ordinary save. One flag in `Survival` reaches everything, because
  everything already goes through `known` / `resolve_build` /
  `resolve_craft` / `refund` -- the build menu's greying, the crafting
  column, the ghost's "not enough materials" and the hammer's click.
  **The STATION gate still holds, deliberately**: a workbench is free and
  one click away, so the mode tests the real rules in everything but the
  cost. Measured at the spawn with nothing ever held: without it a fresh
  player's build menu is **0 rows** and the crafting column 0; with it,
  **12 build rows, 1 buildable** (the bench, the only piece needing no
  station) and the rest correctly greyed, and crafting a hammer leaves
  the bag's wood at 0 before and after -- the cost is waived, not paid
  from a hidden pile. The one thing that stays honest is a CRAFT's room
  check: the output goes into the bag, and with no cost coming out first
  a full bag is full.
- **Nothing had ever set the player's stations, and every station recipe
  was unbuildable** (found 2026-11-29 by the menu's own test, one day
  after phase 2 "passed"). `Placement` asks `Structures::station_for`,
  which is why the GHOST went green beside a bench -- but
  `Survival::take_for_build` asks `station_level`, off a list
  `set_stations` fills, and nobody called it. So the ghost said yes and
  the click said "You need a workbench for that", for every wall, floor
  and roof in the game; the torch, the one crafted recipe with a station,
  could never be made either. `build_frame` now hands
  `Structures::stations_near(player)` to the survival layer every frame.
  The two questions are genuinely different -- crafting asks only where
  the PLAYER is, building also where the PIECE would go -- which is how
  one of them came to be wired and the other not.
  **`--build-test` had placed the hut with `Structures::place` and the
  bench with `build_place`, and the bench is the one piece that needs no
  station**: the caller was tested, on the only piece that could not
  catch this.
- **A placed piece took NO ambient occlusion**, from the day the layer was
  drawn: `scene_out`'s `ao` was 0, which is the share for leaves and grass
  (they occlude each other everywhere inside the march and go to a dark
  carpet at full strength). A wooden wall is an opaque solid like terrain
  or rock and takes 1, which is what seats a room's corners. Found beside
  the shadow bias above, looking for what else a building was telling the
  frame that terrain is not.
- **The boxes are wound CLOCKWISE SEEN FROM OUTSIDE**, which is what D3D
  calls a front face here, as the rocks' meshes are. Wound the other way
  a thin wall still passes -- its two sides look alike and the pixel
  shader turns the normal to the eye -- but a chunky piece draws its own
  dark interior, which is how the workbench came out as a black hole in
  the grass and how this was found.
- `--build-test` (`build/build_test.txt`, exit code = failures): the
  workbench goes up through **build_frame and build_place with the camera
  aimed from a third-person eye**, the hut through `Structures` directly
  (those assertions are about the map and the cells, and aiming at
  thirteen exact poses proves nothing more); then one body per cell, a
  ray at a wall hitting a prop, a character run at a wall for three
  seconds and still outside, and **what placement refuses and what it no
  longer does** -- in mid air and 120 m from the bench are refused, and a
  wall driven THROUGH a wall is asserted to be ALLOWED, because a
  zero-thickness skeleton makes every ordinary join interpenetrate and a
  rule against that would forbid them all. Then the save's round trip;
  then the menu as the UI sees it -- no piece in the crafting column and
  no item in the menu, exactly one piece in hand, a click
  (`build_select` by id) and Shift + wheel's step off it and back, the
  selection surviving a rebuilt menu, a wheel notch turning the ghost by
  22.5 degrees (solved directly, because `build_frame` reads Alt off the
  keyboard and would otherwise pick the test's placement mode for it),
  and **a station-gated wall put up and taken back through `build_frame`
  / `build_place` / `build_remove`**, which is the check the station bug
  needed.
  **Section 6 is snapping itself**, and it starts with the LATTICE
  because everything else rests on it: nine points on a 2x2 wall, four on
  a 1 m panel, three along a 2 m beam, nine on a roof -- and a 1 m panel
  asserted to have no point across its middle, which is the arithmetic
  that keeps it out of the straddling slot. Then a wall aimed at the
  hut's wall joins it -- and the hut is ROOFED, so every join over that
  wall is buried and the solver has to find a free one further off,
  which is why the distance asserted there is the honest bound (the snap
  radius PLUS the ghost's own reach) and not the radius. One of its own
  points is
  asserted to sit ON the join to 0.0000 m, free joins nothing, **the snap
  is asserted to have left the pose alone bit for bit** (the one property
  the whole change rests on -- if it ever fails, something has started
  guessing again), four notches of the wheel turn a JOINED piece by 90
  degrees, and 40 m from anything the ghost joins nothing.
  **Section 6b is the fault a player reported**, and it is the one check
  here that must never go red again: a 2x2 floor on open ground, aimed at
  from FOUR PLACES ON ITS OWN DECK -- 0.9 m, 0.5 m and 0.2 m out towards
  one rim, and 0.9 m towards another -- each giving the tile beside it to
  **0.000 m** and sharing **3 points**, which is a whole edge. Then
  pointing at the ground where the tile GOES, which is the old gesture
  and still works to 0.000 m; then a deck LAID TILE BY TILE, each one
  pointed at to get the next. It squares the ghost to the world first
  (`forget_facing`), because the facing carries over from the pieces the
  earlier sections put down and a ghost at 45 degrees joins a square
  floor at exactly one point, by arithmetic -- correct, and not what this
  is measuring.
  **Section 6c is the SECOND thing that play found**, and it is the
  invariant rather than the symptom: the same aim from a third-person eye
  and a first-person one must put the piece in the SAME PLACE. A wall 3 m
  ahead, the aim level at its upper half so the terrain ray finds nothing
  and the piece ray is the whole question, solved with the camera 4.5 m
  back and then at the hand -- 0.0000 m apart, both joined, the join 3.17
  m from the hand. Then, with the camera 10 m back, the ground 3.5 m
  ahead is still found. Both go through **build_frame**, the window's own
  path: a check that called `solve` itself would pass with
  build_aim_from's terrain ray still too short.
  Then **a RUN of six walls** aimed a little further along a line each
  time over ground that rises 1.36 m: collinear, square, every wall a
  whole number of METRES from the first, and the run's climb within half
  a module of the ground's -- it steps up 1.00 m where the ground goes up
  1.36, which is the change decision 9c made and not a concession to it.
  The first of them is asserted to FACE the player who put it down.
  Then **a wall stood on each of a floor's four edges and a fifth across
  its middle** -- and a wall is put on a rim by TURNING it along that
  rim, which is the wheel's job and no longer the solver's: unturned it
  runs along x and has a join to make with the two z rims and none with
  the x ones, where aimed it lands across the middle, which is CORRECT
  and is the biggest-join rule arriving (three of its points on the
  floor's, where a wall hanging half off a rim has two). Four different
  places, all on the module, the fifth the floor's own centre.
  Then **a 1 m piece swept along a 2 m one**, thirteen
  aims end to end, the distinct slots asserted to be two and a module
  apart with none astride the middle; and **a post standing and a beam
  lying**. Then **the ghost is SOLID, not a screen door** -- with TAA
  off, two captures differing only by the ghost, and the share of 2x2
  blocks of the changed region that are FULLY changed: a 45% screen door
  keeps exactly two of any four pixels so it can have none, and solid has
  nearly all. **Its subject is a ghost standing CLEAR of everything** on
  open ground with the camera behind it: nothing joins it, no dots are
  drawn and nothing else differs between the two captures, so every
  changed pixel is the ghost's own area. It used to be solved against the
  hut's wall and moved the day the join rule did -- a test of the ghost's
  PAINT should not be a test of where the solver puts it.
  Section 15 is the ROOF, and every aim in it was rewritten to **aim
  where the piece GOES** rather than at a socket on the target, which is
  the whole difference the new rule makes to how a thing is built -- each
  one a module off in the target's frame and then a deliberate 10-15 cm
  out, so the snap has work to do: four 1 m pieces built from each other
  against one 2x2's plate (0 mm), a 1 m roof on a 2 m one's sloping side
  (0 mm, its two slots 1.414 m apart -- one module along the slope), two
  roofs on the two walls of a gable meeting at the ridge to 0 mm with
  **the second turned half round by the wheel**, the 26.6 degree piece,
  and **the gable at a ridge reached by eight notches** (unturned the
  slope carries on from 0.50 m away, half round is the gable from
  0.32 m). Section 16 rests a floor on a wall's head, a beam's line and a
  roof's ridge, and asserts **the floor's own PLANE lands on the join**
  rather than its underside on the top -- the visible gap is reported and
  deliberately not asserted, since asserting it would be asserting that
  pieces do not interpenetrate.
  Section 14 **walks the character through a post-and-beam doorway and in
  under a roof** -- the two halves of the headroom report -- having first
  asserted the body is the navmesh's own agent height; mutation-tested,
  the 2.30 m player stops 0.47 m short of the beam and the box hull stops
  them 0.37 m short of the roof's edge. Section 9 also puts down **two
  FREE walls from two different directions** and asserts the second kept
  the first's facing (0.00 deg apart; without the carry-over, 45).
  Section 17 counts the fullest skeleton in the table against the
  solver's own cap and the ghost's, because what goes over a cap next is
  the next row anyone adds to pieces.json.
  `build/build_hut.bmp` and `build_inside.bmp`, **with the trees off**:
  the spawn is a wood and a 4 m hut is behind three trunks from anywhere
  far enough back to see it. `build_joint.bmp` is the ghost with the
  lattice drawn -- the point taken lit amber, the others in reach faint.
  `build_face_out.bmp` and `build_face_in.bmp` are one wall and a portal
  frame beside it, and **the wall TURNS between them while the camera
  does not**: a plate has one face in its own shade at any hour, and the
  first pair came out as a black rectangle, which says nothing about
  either pattern.
- **The reason the split matters**: the workbench is INTERACTABLE now (see
  "A STATION IS USED" above), and what it opens is the crafting half --
  tools today, and later clothes, weapons and ammunition (a throwable and
  retrievable spear, a bow, arrows) from leather and materials that do not
  exist yet (feathers). Those are `item` recipes with `"station":
  "workbench"` and nothing new in the engine. Building is the hammer's half
  and needs no bench visit at all, which is why the two lists had to come
  apart.
- **What a TRANSLATION demoted**: a per-structure frame is not needed for
  straightness -- every piece's points are on the same 1 m lattice, so a
  run is collinear by arithmetic -- and is now only wanted for loop
  closure (a wall run that comes back round to meet itself) and for
  joining two parts built separately. Candidate CYCLING is gone with the
  list it indexed; the way to reach a different join is to point at it,
  and the way to reach a turned one is the wheel.
- **PHASE 3: THE REST OF THE ENGINE IS TOLD A BUILDING IS THERE.** A
  creature paths round a wall, a room meters as a room, and no grass
  grows up through a floor. Four consumers off one primitive, and the
  primitive was the first thing to measure: **`Structures::solid_cell`
  was declared, implemented and CALLED BY NOTHING** for the whole of
  phase 2, which in this layer has meant wrong three times out of three.
  It was wrong twice.
  - **It bounded the turned box on the WORLD axes** where decision 8 says
    the ORIENTED box. The same thing for an axis-aligned piece and
    nothing like it for a turned one: a 2 m beam at 45 degrees bounds a
    SQUARE in plan, so the solid cells reached as far across the beam as
    along it -- **1.41 m and 1.41 m**, where the oriented box gives 1.41
    and 0.71, and two corners of that square hold no wood and are a metre
    from the beam. The marked region has to be a BAR; it was a square.
  - **The cell it answered for was [c, c + 1), and both consumers want
    [c - 0.5, c + 0.5)**: the near field's fill and the sky-access flood
    both evaluate the field AT integer metres, so a lattice point stands
    for the cell CENTRED on it. Half a metre of silent offset, four times
    the width of the thing being voxelised.
  - **The inflation came down to HALF a cell** on a measurement of its
    own (`kVoxelInflate`). The trap decision 8 names is CONTAINMENT, and
    overlap does not have it -- any box with a volume meets the inside of
    some cell -- so the inflation is a belt on a test that needs none,
    and a whole cell takes a 12 cm FLOOR to 0.56 m above itself: all nine
    of the test hut's interior points came out ROCK, including the one
    the player stands in and the only place a 4 m room's probe can be.
  - The test is **six axes of separation, not fifteen** (dropping the
    cross products can only report an overlap that is not there, which is
    the safe side and half the arithmetic), and **strict**, or a wall
    inflated to exactly a cell claims the cells either side of it.
    `solid_block` answers a block of the lattice in one pass off the
    BUILD CELL grid -- the near field's fill asks 512 points of every 8 m
    block it scrolls in, and the first version walked every piece in the
    world per cell; an empty block is **0.07 us**.
- **THE LIGHTING HALF WAS BUILT THREE TIMES AND IS REMOVED** (docs/adr-012;
  tag `indoor-probe-last` has the last and best of it). ADR-009 phase 3
  voxelised the pieces into a 1 m lattice, then replaced that with a 1 m
  scalar volume; ADR-010 gave the volume a direction, a 0.5 m level and
  emitters; ADR-011 deleted the volume and had the near field's probes
  trace the pieces, with a 0.5 m cascade and DDGI visibility on top. The
  numbers got good -- a sealed hut 145x darker than the same scene with
  the lighting not told -- and **the picture did not**: a bright seam at
  every junction, patterns at the probe pitch, and a large area whose
  brightness changed as the player walked, because the finest level's box
  was centred on the camera.
  **ONE FAULT, FIVE TIMES: a wall is 0.12 m and every lattice tried was
  0.5 m or coarser.** docs/adr-010 and docs/adr-011 keep what each
  attempt taught, which is worth more than what any of them did -- that
  quantising the GEOMETRY and quantising the RESULT are different
  mistakes, that a shadow map cannot see a wall, that a guard is a
  SUBJECT and not a case (a 4 m hut metered from its own middle could
  never see any of this), and that ratios are not the picture.
  **At the time of the removal an interior was lit as open ground**, which
  was wrong and meant to be obviously wrong: `--leak-test`'s three
  building verdicts were RED and were the acceptance test for ADR-012's
  surface cache, which phase 1 then passed (see ADR-012 phase 1 below).
  What is KEPT from all of it: the gather (`Structures::boxes_near`),
  `BuildField`'s CPU-side enclosure at the camera for the AIR and for the
  exposure hold, the occluder tag, and every non-lighting consumer of the
  pieces -- the navmesh's hull triangles, the grass's `column_span`,
  `solid_block`.
  The navmesh and the grass still read `solid_block` / `hull_triangles` /
  `column_span` and are unchanged. The LIGHT does not: the pieces are out
  of the near field's scatter and out of the sky-access flood entirely.
  - **A 1 m LATTICE CANNOT REPRESENT A DOORWAY, and that is the whole
    finding.** A closed 4 x 8 x 4 m room with a **one** metre doorway
    floods as SEALED (255 m to the sky) and its floor is **exactly 0
    nits** of ambient -- identical to walling the door up -- while the
    same room with a **two** metre doorway floods open, traces 2-8 m to
    the sky, and its floor is **~460 nits, flat, 95%** of what it gets
    with the layer not told at all. **A 72x step for one metre of door
    width, with no falloff on either side of it.** No tuning reaches
    that: the lattice is the quantum. A finer probe tier would need 0.5 m
    probes AND a 0.25 m occupancy volume -- the whole near field again,
    for rooms that have no windows, nothing emitting and nothing in them.
  - **What replaced it is ONE SCALAR on the sky term**, through the hook
    the canopy map already uses (`lighting.hlsli`'s `gi_diffuse` /
    `gi_sky_visibility`): 32 rays cast against the pieces' **own oriented
    boxes**, so it is exact at any wall thickness and any angle and **a
    continuous scalar cannot produce a cliff**. Sealed 0.050 at the eye, a
    2 x 4 m doorway 0.169, and everything between is reached by walking.
  - **It is a FIELD, not a per-pixel cast** (`build_field.{h,cpp}`,
    `shaders/build_field.hlsl`): 64 x 32 x 64 cells of 1 m round the
    camera, R16_FLOAT, filled by `cs_build_field` and read with one
    trilinear fetch (t51, an eighth range of the terrain's, the trees' and
    the ground cover's tables). The per-pixel version shipped first on
    purpose -- build it crude, look at it, then pay for the machinery --
    and cost **11.6 ms a frame at 1440p** standing in a 24-piece hut. The
    field costs **0.19 ms** (7.079 against 6.891), and walking the
    shipping world where nothing is built is unchanged (6.47 / 6.49).
  - **THE FIELD IS ALSO ON A 1 m LATTICE AND THAT IS NOT THE SAME THING
    as what phase 3 did.** The occupancy lattice quantised the GEOMETRY --
    a cell is rock or it is air, so a 1 m door is sealed and a 2 m door is
    open sky. Here the geometry is exact and only the SMOOTH RESULT is
    sampled on a grid and interpolated. Sampling a continuous function
    coarsely blurs it; it cannot invent a cliff.
  - **The whole volume is rebuilt EVERY FRAME a piece is near**, which is
    not laziness: a cell with no box within reach rejects all 48 in a
    couple of compares, so there is no toroidal store, no incremental fill
    and no invalidation rule -- three things that would all have had to be
    right -- and a piece placed or a wall knocked down needs no call.
  - **IT IS SAMPLED ONE CELL ALONG THE NORMAL** (DDGI's normal bias, for
    DDGI's reason). The field's cells are in the AIR and a shaded point is
    on a wall, so a fetch at the surface brackets the cell just inside the
    room against the cell just outside it -- 0.05 against 1.0 -- and a
    sealed hut read **30% open with every cell in it correctly at 0.05**.
    A whole cell is the distance that guarantees both bracketing cells are
    on the room's own side of the wall, whatever the grid's phase.
  - **THE RAYS ARE AN EQUAL-AREA SPIRAL, and rings were wrong in a way
    worth keeping.** A ring puts several rays at ONE elevation, so a
    horizontal slot -- the few centimetres between a deck laid on uneven
    ground and the wall standing on it -- is either missed by all of them
    or passed by all of them: a ring at 4 degrees down passed under the
    walls of `--leak-test`'s hut everywhere and made a sealed room read
    **42% open**. A golden-angle spiral has no two rays at the same
    elevation, so a 5 cm slot 2 m off (1.4 degrees) costs one ray in
    thirty-two, or none. (The hut's deck is laid flat now too: the word is
    sealed or the test says nothing.) It reaches 19 degrees BELOW the
    horizon because that is where a doorway is, and the weights are solid
    angle rather than a cosine lobe about +y, because the scalar is
    applied whatever way the surface faces -- a lobe weighted the zenith
    so heavily that a doorway was worth almost nothing.
  - **It scales the BOUNCE as well as the sky, which the canopy does
    not** -- a crown has the lit ground under it, where the meadow a shed
    stands on is wholly outside its walls -- **and it scales the
    SPECULAR**, which cost a measurement to find: `gi_specular`'s ground
    term is not in `sky`, so with the enclosure at 0 a sealed hut still
    kept **11.8%** of the open room and every bit of it was reflected
    meadow.
  - **THE AIR IN A ROOM IS NOT A SURFACE**, and no fetch of a field over
    surfaces reaches it: the mist and the haze are lit by the share of
    open sky AT THE EYE (`cam_sky`), and a hut stands in the open where
    that is 1. So `build_gi.h` is compiled as C++ AND HLSL --
    water_wave.h's trick -- and the CPU evaluates the same scalar
    EXACTLY (no field, no bias) once a frame at the camera and multiplies
    `cam_sky` by it. Without it a sealed hut metered 107 nits against 466;
    with it, 78; with the specular too, 23.
  - **Measured** (`--leak-test`): a sealed hut **35.7 nits against 464**
    with the lighting not told (**13.0x**, where the lattice gave 15.1x
    and a 1 m door 0x), a doorway **60.2** (1.7x the sealed room, 3.4x on
    the scalar at the eye); it keeps 7.7% of the untold room against a
    floor of 5.0%, the residue being the field's own blur.
    `--build-test` and `--craft-test` 0 failures; the natural world's
    sealed chamber still 0.00101 nits; cracks 0.
  - **How dark a windowless shed is at noon is a DESIGN call, not a
    measurement**, and it is settled as a number rather than discovered
    as a test failure: `build_enclosure` (the tuning panel's Build group,
    `--build-enclosure <k>`). It was **0.05** of the open sky while the
    lattice could only say "sealed" -- a timber shell is boards with gaps
    between them, and a room metering at the display's black is a hole in
    the picture rather than a dark room. **It is 0 since 2026-12-03**, now
    the near field's own geometry answers 1.9% unaided and the constant
    was deciding the look rather than guarding it; the boards' gaps move
    to a piece's own transmission (see the ADR-011 phase 4 entry above for
    the measurement and the honest cost).
    `--leak-test`'s verdict is the RATIO now, not the flood's distance: a
    sealed hut must land at that floor (which says every ray was blocked,
    not most of them) and a doorway must raise it.
  - **Two things come free with it**: the walls still shadow the sun
    through the cascades, and `nf_cover` goes to 0 indoors, which gives a
    room back the local lights' bounce fill (a torch indoors).
- **The navmesh takes HULL TRIANGLES, not an obstacle.** Every other
  stamp in `nav_tile` is a COLUMN of solid -- the field's spans, a trunk,
  a rock, a log -- and a building is not column-shaped: a roof is a plate
  leaning over a room, and stamping its box solid fills the room. The
  pieces go through Recast's own rasteriser (the hull is already the
  drawn mesh), gathered on the main thread beside the trunks and the
  bricks. `rcMarkWalkableTriangles` by slope is then what makes a floor a
  floor and a wall a wall with no notion of either here, and **NOTHING IS
  INFLATED**, which is the difference between a hut a creature can walk
  into and one it cannot: the obstacles beside it are widened by a whole
  0.5 m cell because a thin trunk can fall between two cell centres, and
  a 2 m doorway widened half a metre either side and then eroded by the
  agent's own 0.5 m has nothing left. A rasteriser fills every cell the
  surface crosses and has no such problem.
- **Invalidation hangs off the one place it can.** `Structures` bumps its
  generation on `place` / `remove` / `damage` and nothing else may touch
  the map, so those three record the world box of what changed and
  `build_world_changed` drains the list once a frame and hands each box
  to the navmesh, the near field, the flood and the grass -- the way a
  dig's box is handed round. Past 64 boxes they merge into one: a LOAD
  places ten thousand pieces and nobody wants ten thousand tile rebuilds.
- **No grass through a floor**, through the bake's existing `bare` mask
  (the player's edits and the forage plants are already in it). **ONLY
  WHAT STANDS ON THE GROUND BARES IT**: the shader's rule is "a top at or
  above the ground less a metre", so reporting a piece's top
  unconditionally would stop a meadow under a roof four metres up and
  under a deck on posts, which is ground a player still walks on. So
  `column_span` gives BOTH ends of each column, the low end decides and
  the high end is reported, and the ground is asked only for the columns
  that hold something -- in a world with no buildings, none of them.
- **Measured.** `--nav-report` H: a 4 m hut of two courses and a roof,
  sealed, has no way in (2 tiles rebuilt in 465 ms); with its doorway
  opened the path in is complete, 7.3 m against 7.0 m straight, ends
  0.00 m from the middle and crosses the ring of walls only at the
  doorway. **`--move-test` L walks a CREATURE down it**, because a path
  query is the mesh's own answer and what phase 3 is for is a satyr that
  does not walk through a hut: a sealed one across its route, and the
  walker is there in 15.1 s, 0.59 m off, its closest approach to the
  middle **2.30 m** and **0 frames** inside the walls (not rasterised:
  0.01 m and 143 frames). **That settle loop has to RENDER**, and the
  first version did not: a tile waits on the tree and rock fields
  (`NavWorld::set_ready`) and those only advance on a rendered frame, so
  twenty thousand frames of physics alone dispatched no job at all and
  the walker set off across a mesh that had never heard of the hut. `--leak-test`'s hut: **30.9 nits sealed against 466 with the
  layer not told** (15.1x) and 404 with a doorway, and the flood puts the
  camera **255 m / 0 m / 3 m** from the sky in those three. `--build-test`
  19: a camera low over meadow sees **15134 near blades**, a 4 m deck of
  floors on that ground leaves **13871**, and the same deck FOUR METRES UP
  leaves 15134. Cost at 2560 x 1440 standing in the room **7.18 ms a
  frame against 6.93** over three runs -- more probes are under cover, so
  more of them trace, and the flood runs where it otherwise would not;
  walking the shipping world, where nothing is built, 6.41 / 6.44 ms,
  unchanged.
- **`--no-build-gi` is the A/B and the test's own control**: the pieces
  stay drawn, shadowing and collidable, and the LIGHTING is not told they
  are there, so `--leak-test` compares one scene with itself. (`--no-build`
  is a PREFIX of it and `find()` does not care, so the longer name is
  tested first -- CLAUDE.md's `--ground` trap.)
- **Three things cost a measurement each on the way, and all three are
  the same lesson about what a test is really looking at.** The first
  version of `--build-test` 18 measured the hut sections 2-17 build
  against and found all nine of its interior points solid -- correctly,
  because by section 18 a dozen test walls are standing in it; every
  subject there is its own now, and on the lattice. **A GABLED ROOF DOES
  NOT SEAL A SQUARE HUT** -- two 2x2 slopes leave the two gable ends
  open, four square metres of sky each -- and the first leak measurement
  read 29.6 nits inside a "sealed" room that was open at both ends; it is
  a flat ceiling of floor pieces now. And the GI toggle **changed nothing
  until the volume was refilled**: a block keeps its density until
  something asks for it again, so the control read the same number to
  four figures with the switch either way.
- **PHASE 6: A PIECE CAN GIVE LIGHT OFF** (ADR-010 decision 7, built
  2026-12-02). A probe ray that ends on an emissive piece comes back
  carrying its radiance, so a lamp lights the room it stands in with no
  entry in the light list and no shadow map, and a wall between the two
  blocks it exactly -- the occlusion is the same trace. A piece's
  `emissive` block in pieces.json is a colour and its nits, and the same
  number both lights the room and makes the panel look lit.
  `--no-build-emit` is the A/B: the piece stays placed, drawn and
  glowing, and the room is told nothing.
  - **`mushroom_lamp` is the first one**: a 1 m panel of glowing caps
    from wood and three glow mushrooms, which until now had no use at
    all. It is a `wall`, so it lands on the build lattice like any
    panel; a lamp of its own shape waits for furniture. **It is behind
    its material**, which is discovery doing its job and reads as a
    missing row until you know: the lamp is not in the build menu until
    a glowing mushroom has been held, so the chain runs cave ->
    mushroom -> lamp. `--build-test` 8 asserts it (12 rows, then 13).
  - **A RAY NEEDED A DISTANCE, NOT A BIT.** `bg_ray_hits` threw the slab
    test's entry distance away, which was free while every box was an
    occluder and nothing more. An emitter has to be the NEAREST box
    along the ray to be seen -- a lamp behind a wall lights nothing, a
    lamp in front of one lights everything -- and a mask cannot tell
    those apart, since both say "this ray met two boxes".
  - **IT IS NOT ONE MEAN RADIANCE A CELL, and the first version was.**
    The argument for leaving the direction out was real: decision 3 had
    to give the SKY one because the sky is equally bright in every open
    direction, where an emitter breaks a room's symmetry by POSITION and
    the field's own falloff carries most of that free. Measured over 384
    points on the test room's surfaces against the cosine-weighted
    answer: **a mean radiance alone is out by 59%, with the direction by
    7%.** So a cell also holds the radiance-weighted mean direction,
    packed `m * 0.5 + 0.5` into a second R11G11B10 volume -- the map is
    affine, so a trilinear fetch still interpolates m -- and a surface
    takes `kPi (1 - |m|) + |m| * 4 pi * max(0, m-hat . n)`, exact at
    both ends and energy-conserving between them.
  - **AND THE EMITTERS NEEDED A RAY SET OF THEIR OWN.** The enclosure's
    spiral reaches 19 degrees below the horizon because it is measuring
    the SKY, and the sky is never underfoot. A LAMP IS. Sharing it
    painted **every ceiling in a lit room black** -- a cell under the
    roof needs rays pointing steeply down to see a lamp at waist height
    -- and a lamp on a wall lighting the floor misses by the same
    arithmetic (0.5 m down and 1 m along is 27 degrees). `kBgSphere` is
    a 32-point Fibonacci sphere, equal solid angle each as the cap's
    spiral is.
  - **A PASS OF ITS OWN, dispatched only when something in reach
    emits.** It keeps the nearest emitter and its distance for each of
    the thirty-two rays -- sixty-four values a cell where the fill keeps
    one mask -- and a shader's register allocation is its worst case
    whatever branch runs, so folding it into `cs_build_field` would have
    charged every frame near a building for a feature almost no scene
    uses.
  - **THE PANEL IS DRAWN GLOWING, with a shape inside the glow.** An
    emitter as dark as the wall beside it is light from nowhere; at a
    square metre of even radiance it came out as a featureless white
    slab. The clipping is not the fault -- an emitting surface is always
    hundreds of times brighter than anything it lights and the meter
    keys to the room, which is what a photograph does -- so what it
    needed was a SHAPE: a lattice of caps at 0.11 m, jittered and sized
    from the cell's own hash, anchored at the model's origin as the
    studs are, and normalised by its own mean coverage so the drawn face
    and the traced light agree.
  - **Measured** (`--leak-test`, which puts one lamp in the sealed hut
    and takes it away again before the doorway opens, so nothing
    downstream moves): the room at 23:00 **0.115 nits against 0.00101
    with its light not told, 114x**; by day 29.3 against 26.8, which is
    the right answer -- a sealed shed was already at its 5% floor of a
    daylit world and a lamp that doubled that would be a floodlight.
    **The floor is 0 since 2026-12-03 and the day figure is now worth
    something**: 10.6 against 8.68, **+22%** where it was +9%. That is
    the only gameplay gain the floor change buys, and it is in the same
    one case the floor touches.
    78.8 and 31.5 lux at 0.5 and 1 m out along the panel's normal, and
    **0 lux exactly** two metres outside the wall it hangs on, which is
    every ray blocked rather than merely few.
  - **Cost at 1440p, standing in the lit room** (the worst case by
    construction): **7.76 ms with the lamp, 7.68 with the pass running
    and nothing reading it, 7.38 with the lamp taken away** -- 0.30 ms
    the pass, 0.08 the extra volume fetches. Nothing in reach that
    emits: no dispatch, the gain is 0 and the reader returns on one
    compare, so walking the unbuilt world is 6.57 / 6.59 ms against
    6.58 / 6.62 before.
  - **An interleave was measured to do nothing for the THIRD time in
    this layer.** Letting cells with no emitter on any ray out of the
    occlusion loop is real and took one lamp from +0.88 ms to +0.56;
    skipping three thread groups in four on top of that bought 0.30
    against 0.30. The fill learned the same twice -- and all three have
    ONE cause, which is not the fixed charge they were each written down
    as: the pass cannot fill the machine, so halving its thread groups
    changes nothing (ADR-010 A2, above).
- **PIECES OVERLAP ON PURPOSE, AND THE ESCAPE LEFT AFTER THE FIRST ONE**
  (fixed 2026-12-02; ADR-010 A1). A cell centre inside a piece has every
  ray hit it, so the fill steps it out by the nearest face, or the cell
  reads SEALED and drags the surface above it dark through the trilinear
  fetch. It stopped at the first piece that held the point -- and this
  layer ALLOWS a wall driven through a wall (a zero-thickness skeleton
  makes every ordinary join interpenetrate, so a rule against it would
  forbid them all), while players intersect pieces decoratively besides.
  Where two overlap, the escaped point lands inside the second and the
  cell reads sealed anyway: the exact failure the escape exists to
  prevent, at every deliberate intersection. `BG_ESCAPE_PASSES` (3) and
  one shared `bg_escape_box`, where there had been four copies of the
  loop -- two in the shader, two in the CPU mirror -- and the outer loop
  stops the moment nothing moves, so a point inside nothing pays one
  sweep as before.
  **`--build-test` 21e is the guard, written first and watched go red**:
  two 2 m walls crossed at their centres, and a point inside BOTH read
  **0.050 of the outside open -- the floor a sealed room keeps -- where
  it now reads 0.317**, against 0.555 with only one of the walls there.
  **The obvious assertion cannot fire, which is the lesson**: 21a-c count
  pixels whose ambient is EXACTLY zero, and the enclosure has a FLOOR (a
  sealed room keeps 5% of the open sky, deliberately), so a point reading
  sealed is dark and never zero. 21e counts them anyway, since a worse
  variant would reach zero, but it asserts the scalar. Everything else
  is unmoved: the hut 26.9 nits against 458, the lamp 0.115 and 0 lux
  outside its wall, cracks 0, the snapshot's `--shake` worst frame 0.752
  against 0.751 with the fix put back, walking 6.56 / 6.60 ms.
- **ADR-012 PHASE 0: A LIGHTMAP ON EVERY PIECE, FILLED WITH A CONSTANT**
  (`engine/build/build_lightmap.{h,cpp}`, `shaders/build_lightmap.hlsl`;
  `--no-build-lightmap` is the A/B, `--build-lightmap <k>` the fill, and
  both are in the tuning panel's Build group). Three attempts at indoor
  light put the answer in a VOLUME round the pieces and all three failed
  the same way -- a wall is 0.12 m and every lattice tried was four to
  sixteen times coarser than it -- so the light is going to live ON THE
  BUILDING'S OWN SURFACES instead. **Phase 0 traces nothing**: it
  allocates, samples, and proves the picture does not move. That
  restraint is the point, because phase 1 is the decision point (does a
  surface cache LOOK right) and the way to ruin that measurement is to
  let phase 0 drift into tracing something.
  - **A FACE IS A QUAD OF THE MESH**, and that is the whole derivation.
    Every kind in the table is six quads -- `add_box` emits six and the
    roof's own `quad()` is called six times -- each a ring v0 v1 v2 v3
    with u along v0 -> v1 and v along v0 -> v3, so the faces, their
    metric extents and their UV space come out of the SAME numbers the
    mesh does. A new row in pieces.json gets a lightmap with no art and
    nothing typed twice, which is decision 1b and is not negotiable
    here. Rotation never enters it: a texel is in piece space.
  - **THE TEXEL IS 25 cm** (`kLightmapTexel`), which ADR-012 left open
    and phase 0 settled on the measurement it was waiting for: per face
    `ceil(extent / 0.25)`, never under one, so a 12 cm wall edge is one
    texel across -- which is right, it is 12 cm of wood. The six rects
    are shelf-packed into ONE TILE PER PIECE TYPE, so every instance of
    a type has the same internal layout and the allocator only ever
    hands out a tile ORIGIN.
  - **THE MAPPING IS CLAMPED-CENTRE**: u 0 lands on the first texel's
    centre and u 1 on the last's, so a bilinear fetch mixes only that
    face's own texels at any size -- a wall's two sides can never bleed
    into each other, which is the artefact class ADR-012 exists to
    remove -- with no dilation pass and no dependence on the gutter. The
    one texel between rects is SHARED rather than wrapped round each:
    a 2 x 2 wall's four edges are 8 x 1 texels, so a border all round
    them is three quarters gutter, and sharing it took the packer's
    waste from 64% to 44%.
  - **ALLOCATION IS BANDS.** A band is a strip the full width of the
    atlas and exactly one type's tile tall, holding `kW / tile_w` slots;
    it is claimed when a type runs out, never given back, and a removed
    piece's slot goes on its type's free list. No fragmentation within a
    type, waste bounded by one part-used band per type, O(1) both ways.
    The whole band is handed to the free list at once, so a fresh slot
    and a re-used one are the same thing to everything above.
  - **NOTHING TRUNCATES IN SILENCE.** The per-face and per-mesh caps are
    the LOADER'S and refuse a row rather than clamping it; a piece the
    atlas has no room for gets no tile and draws at the open-ground
    answer, and `overflow()` counts it for the shot report and for the
    test. A silent cap in this layer has been wrong three times out of
    three (ADR-010 decision 12).
  - **The rect rides in `BuildGpu`'s `pad`**, packed `oy * kW + ox` --
    exact in a float, since the atlas is 2048 x 2048 and 2^24 is where
    exactness ends -- and the texel coordinate rides on the VERTEX,
    because the face a vertex belongs to is known in the piece table and
    nowhere else. The atlas is a new RANGE in the table the terrain root
    already binds (t31, the register ADR-011 phase 3's cascade had), so
    it costs no root DWORD.
  - **A TYPED UAV STORE TO R11G11B10_FLOAT IS NOT GUARANTEED**, and on
    this machine it silently writes nothing. The atlas was 16 MB of it,
    the fill pass wrote nothing, every piece in the world multiplied its
    sky and bounce by a cleared zero, and a hut rendered as a BLACK
    CUT-OUT -- which with no debug layer here looks exactly like a
    shading bug. It is R16G16B16A16_FLOAT now (32 MB, and the fourth
    channel is waste), and the format's `UAV_TYPED_STORE` support is
    asked for at init and REFUSED rather than drawn black.
  - **Measured.** At the flat 1.0 the cache is the identity: 899,911 of
    921,600 pixels bit-identical to the same scene with it not read, no
    pixel over 2 levels (the multiply by one, rounded -- FXC does not
    emit the same instructions either side of it). Every nits figure in
    `--leak-test` identical with `--no-build-lightmap`; cracks 0; the
    three building verdicts still RED, unchanged to the digit, which is
    what phase 1 is for. Capacity, from empty: **12,091 of the costliest
    tile (a 2 x 2 roof, 18 x 19 texels) and 43,763 of a 1 m panel, in
    32 MB** -- past the 10,000 pieces the whole design is shaped by.
    Cost: walking the shipping world, where nothing is built, 6.50 /
    6.51 ms against 6.51 / 6.51; standing in `--leak-test`'s hut 4.391
    against 4.389.
  - **`--build-test` 25 is the guard, and 25f is the half with teeth.**
    25a counts the faces and the caps OUT OF THE TABLE (section 17's
    pattern: what goes over a cap next is the next row anyone adds);
    25b asserts every vertex's uv is inside its own face's texels and
    the corners are on the first and last centres to 0.00000; 25c that
    every placed piece has a tile of its own, that no two overlap, and
    that a removed piece hands its tile back and the next of its type
    takes the same one; 25d the capacity per type; 25e drives the
    allocator 256 tiles PAST the atlas over a piece map of its own and
    asserts the excess is COUNTED, the tiles handed out are distinct,
    and the real build comes back whole. 25f takes three captures and
    asserts both halves of phase 0's claim: at 1.0 nothing moves, and at
    0.25 the picture follows.
  - **25f READS THE AMBIENT TARGET, NOT THE FRAME, and that is the
    lesson.** The cache scales the sky and the bounce and nothing else.
    Against the finished frame a SHADED wall of the test hut is almost
    all haze -- its own light is a couple of per cent of the pixel --
    and a SUNLIT one is almost all sun, so a quarter of the ambient
    moved **1,307 pixels over 8 levels against a drift floor of 1,881**:
    a measurement that would have passed with the sample deleted. On
    `--post-debug 7` at a FIXED exposure the same mutation is a factor
    of four -- **85,247 pixels, 9.2% of the frame, against a drift floor
    of 0**. Both halves matter: the exposure has to be pinned or a
    quarter of the ambient moves the meter and the comparison measures
    the meter. CLAUDE.md's own rule, arrived at from the other
    direction: look at the ambient target before concluding anything
    about what a surface is or is not getting.
  - **Phase 0 left the atlas holding a constant and nothing else; PHASE
    1 FILLS IT** (below). What phase 0 settled -- the faces, the tile,
    the allocator and the caps -- is unchanged by it.
- **ADR-012 PHASE 1: THE TRACE, AND A ROOM LIGHTS ITSELF** (`cs_lm_trace`
  in `shaders/build_lightmap.hlsl`, the queue and the batch in
  `build_lightmap.cpp`; `--no-build-trace` is the A/B, and with
  `--build-lightmap 0` beside it every piece's sky and bounce goes to
  zero, which is how to ask what is NOT the cache). **The pixel shader
  did not change**: phase 0's `ambient_light(...) * lm` was already the
  right multiply and all this does is put the right number in `lm`.
  - **A TEXEL HOLDS THE COSINE-WEIGHTED SHARE OF THE OUTSIDE ITS OWN
    FACE CAN SEE**: BG_RAYS rays over a hemisphere about that face's
    normal, against the pieces' own oriented boxes -- the same slab
    test, escape and reach `build_gi.h` has had since ADR-011 phase 4.
    One scalar.
  - **A SCALAR IS ENOUGH HERE AND WAS NOT IN THE VOLUME, and that is
    the whole structural win.** ADR-010 decision 3 had to give a cell a
    mean DIRECTION because a cell of air faces no way at all, and a mean
    radiance alone was out by 59%; a TEXEL belongs to one face with one
    normal, so the cosine weight is applied where the rays are cast and
    what comes back is already the directional answer. No payload, no
    reconstruction, and no lobe that takes a ceiling to black.
  - **AND IT IS PURELY GEOMETRIC, which is what the update schedule
    turned out to be.** The sky's colour, the sun and the hour stay in
    the pixel shader; this moves only when the geometry does. A texel is
    traced ONCE and re-traced when a piece near it is placed or taken
    away -- a dirty queue, `kJobsPerFrame` (64) pieces a frame, no
    accumulator, no history, no ray-set turn, no temporal blend.
    ADR-012's first risk was "the update schedule is the real unknown";
    the answer is that there is nothing to schedule but the dirt, and
    `--shake` -- which was going to be pointed at this -- has nothing to
    find: `--build-test` 26c captures one camera twice and gets **0 of
    2,764,800 channels** different.
  - **THE BOXES ARE GATHERED ROUND THE PIECE, NOT ROUND THE CAMERA.**
    That is the difference between a cache and the volume it replaces: a
    texel's rays want the walls near that texel, and `BuildField::
    gather`'s camera-centred 20 m would have made what a wall reads
    depend on where the player stands -- which is the player's actual
    complaint about every attempt so far. `Structures::boxes_near` round
    the piece's own middle, within its radius plus a ray's reach, capped
    at `kMaxBoxes` (512) and COUNTED when it binds. **The gather is GONE
    since phase 2's BVH** (below), and that cap is why: on a 4,000-piece
    build it bound on 15,984 traces out of 16,000. What the entry above
    says about the CAMERA still stands -- a tree over every box in the
    world is camera-independent by construction, which is the same
    property for a better reason.
  - **Invalidation hangs off `build_changed`**, beside the navmesh's and
    the near field's. It is load-bearing rather than an optimisation,
    because there is no per-frame refresh to fall back on: a texel the
    queue forgets is wrong until the next placement near it.
  - **Measured** (`--leak-test`): a sealed hut **17.5x** darker than the
    same scene with the lighting not told (it was 1.1x), a doorway worth
    25.7x the sealed room; the 12 m hall from one end **4,544x** (12.2x)
    and with a storey on it **9,845x** (12.3x) -- the two verdicts
    ADR-012 set as phase 1's bar, PASS by three orders of magnitude. The
    natural world's sealed chamber is 0.00101 nits, unchanged; cracks 0.
  - **THE HUT'S RESIDUE IS NOT THE CACHE, and the measurement that says
    so is the one to keep.** With every piece's sky and bounce forced to
    ZERO (`--no-build-trace --build-lightmap 0`) the sealed hut reads
    **1.89 nits -- the same number the trace gets** -- so the cache is
    already at the floor its own surfaces can reach and no amount of
    tracing moves it. At 23:00 the same hut reads the histogram floor
    both ways. What was left by day was the SUN: start there, not at the
    cache.
  - **AND THE SUN WAS NOT IN THE SHADOW MAP** (2026-12-04). It was in the
    MIST, not on a surface, and it was there because the pieces were
    culled against the CAMERA'S FRUSTUM before being drawn as casters --
    see "A PIECE OUT OF THE CAMERA'S FRUSTUM STILL CASTS A SHADOW" in
    Building above for the fault and the four measurements that found it.
    **The sealed hut is 0.00291 nits now, 10,480x**, against a histogram
    floor of 0.00101; the hall 2,571x from its middle and 9,790x from one
    end; with a storey, 27,323x. ADR-012's 40x bar, PASS by three and
    four orders of magnitude. The hut's own `--leak-test` verdict still
    says FAIL on the LAMP alone (`ok_emit`), whose light went with
    ADR-011's probe volume and which phase 3 puts back.
  - **The mist kept its OWN copy of the shadow bias**, a flat 0.12 m, long
    after that was fixed everywhere else (`shadow.hlsli`, 2026-12-01): the
    same number against the same 0.12 m plate that put a bright line along
    every wall foot three days earlier, cancelling a roof exactly. It is
    the scene's rule now (`l_shadow2.y` + 0.08 x the texel), worth **2.5x
    on its own** even with the casters fixed (the hut 4,202x -> 10,480x),
    and outdoors it moves only the shafts' edges -- a misty wood at dawn
    differs on 5% of pixels with its mean luma unchanged (110.41 against
    110.46). A froxel is AIR and has no normal, so the scene's 1.5 texels
    of normal offset -- the term that actually cures acne -- has no
    counterpart there; the constant only keeps a froxel just above a lit
    surface from being shadowed by that surface's own quantisation.
  - **The mist's SKY share in a room is still lit as open sky**, because
    `nf_openness` has known nothing about pieces since 2026-11-30 and
    `k_here` calls a room's air KNOWN, overriding `cam_sky` -- the one
    term carrying the building's enclosure. A gate for it was written and
    **deleted on the measurement**: it moved nothing to four figures in
    the hut, in the 12 m hall, or at twelve times the mist's density, and
    the only thing it did move was to dim a room with a DOORWAY by 7%. A
    room is a couple of metres of path and the sun was a thousand times
    the sky over it (gaps.md).
  - **Cost.** Walking the shipping world, where nothing is built, 6.49 /
    6.52 ms against 6.51 / 6.51; standing in `--leak-test`'s hut 4.393 ms
    told against 4.125 not told, which is phase 0's 4.391 / 4.140 -- the
    steady cost is ZERO BY CONSTRUCTION, since an empty queue dispatches
    nothing. A frame that refills the whole atlas AND retraces everything
    standing is +0.39 ms, an upper bound on a batch.
  - **TRACING AT THE FACE'S RIM COST THE HUT A THIRD OF ITS DARKNESS.**
    The uv mapping is clamped-centre, so texel 0's centre IS the face's
    edge -- and tracing there put the corner texel of every wall where it
    could see round the corner. A texel is traced at its own centre in
    the HALF-OPEN sense and read with the clamped-centre uv; the two
    differ by half a texel at the rim, which is the price of not sampling
    the corner. 12.4x -> 17.5x on that line alone.
  - **A COST MEASUREMENT UNDER VSYNC MEASURES VSYNC**, and then two more
    ways of getting it wrong. `--build-test` runs with vsync on, so the
    first batch timing read 16.69 ms busy against 16.99 idle -- 60 Hz,
    both, and it could not have seen anything. With vsync off, forty idle
    frames followed by forty busy ones had the BUSY half come out FASTER,
    because the scene was still settling from the captures before it; and
    alternating frame by frame had it come out faster again, because with
    two frames in flight a frame's wall time alternates with the
    swapchain's own back-pressure and the parity of the interleave landed
    exactly on it. A B A B in blocks of 150, after sixty warm-up frames,
    is what gave the same answer twice.
  - **What it LOOKS like, which is what phase 1 existed to answer.** A
    wall with a doorway opened, shot from inside: the light falls off
    smoothly across it, the plank grain reads through, and there is no
    seam, no pattern at a probe pitch, and nothing that changes as the
    camera moves -- the three artefacts that killed ADR-009 phase 3,
    ADR-010 and ADR-011. What IS visible is texel tenting where the
    gradient is steepest, near a ceiling: soft rectangles about 25 cm
    across, read at the time as the density doing what it was sized to
    do. **It was the 32-ray quantisation**, and phase 3's entry below
    has the measurement that says so.
  - **`--build-test` 26 is the guard.** 26a: every piece traced, the
    queue drained, nothing over the box cap, and what a batch costs. 26b:
    the INSIDE of the test hut darkens on its ambient target while **the
    OUTSIDE of the same wall moves 0.1%** -- the assertion no volume
    could ever pass, since a 0.5 m cell holds both faces of a 0.12 m wall
    and has to pick one. 26c: nothing shimmers. Section 25f keeps phase
    0's property and now runs with the TRACE OFF, because "at the flat
    value nothing moves" is a statement about the plumbing.
  - **Not done after phase 1**: a texel held a share of the sky and
    nothing else, so a wall never passes light on to the wall beside it
    (that wants a piece MATERIAL, ADR-009 decision 11b); the trace is
    the O(n) box loop rather than an acceleration structure (phase 2,
    done 2026-12-05); `occludes_light` has
    no row (phase 4); and the ground a room stands on is TERRAIN, which
    the near field still lights as open meadow. Emissive pieces were out
    of the cache too, and phase 3 below put them back.
- **ADR-012 PHASE 3: A LAMP LIGHTS ITS ROOM AGAIN** (`cs_lm_trace`'s
  nearest-box loop, `--no-build-emit` the A/B and `--build-emit <k>` the
  gain, both live in the tuning panel's Build group). A ray that ends on
  an emissive piece comes back carrying its radiance, so a lamp lights
  the room with no entry in the light list and no shadow map, and a wall
  between the two blocks it exactly -- the occlusion IS the same trace.
  - **A TEXEL NEEDS NO DIRECTION, and that is the structural win a
    second time.** ADR-010 decision 3 had to store a mean DIRECTION
    beside the mean radiance -- a directionless payload was out by 81%
    -- because a CELL OF AIR faces no way at all and one number had to
    serve every surface round it. A texel has ONE normal, so the cosine
    is applied where the rays are cast: `lm_ray` is a cosine-weighted
    hemisphere about that face, and the mean over it times kPi is the
    irradiance, by the same convention `lighting.hlsli` multiplies
    kSkyMean by. `bg_emit_weight` and the second volume it needed are
    not wanted here at all.
  - **THE CHANNELS SPLIT: alpha is the share, rgb is the lamps.** A
    multiplier could never carry a lamp -- at 23:00 the sky is nothing
    and anything times nothing is nothing -- so the two live in
    different channels and the pixel shader adds rather than scales:
    `ambient_light(...) * lm.a + albedo * lm.rgb`. The pi cancels (kPi
    to an irradiance, albedo / kPi back to radiance leaving), which is
    why there is none in that line. The atlas was already
    R16G16B16A16 with its fourth channel called waste, so this costs no
    memory and no format change.
  - **A LAMP HAS TO BE THE NEAREST BOX TO BE SEEN**, which is why the
    ray returns a DISTANCE: a mask cannot tell "the lamp" from "the wall
    in front of the lamp", since both say the ray met a box. `bg_ray_t`
    has returned it since ADR-010 phase 6 and survived the removal, and
    so did `Structures::Box::em` -- phase 3 is mostly those two being
    used again.
  - **Measured** (`--leak-test`): the sealed room at 23:00 **0.0198 nits
    against 0.00101 with its light not told, 19.6x**, by day 0.0384, and
    **0 lux exactly** two metres outside the wall it hangs on. **ALL
    FOUR BUILDING VERDICTS NOW PASS** -- the hut's was held RED by this
    one row after the casters were fixed.
  - **19.6x where ADR-011's probe volume reported 114x, and both are
    honest.** That volume bounced through the near field's own probes
    and lit the AIR of the room as well; this is ONE bounce onto
    surfaces, and a room with a single lamp is mostly indirect light. It
    is the same missing bounce the sky-only texel has wanted since phase
    1 and it wants the same thing, a piece MATERIAL (gaps.md).
  - **Cost 0.02 ms, against the volume's 0.30.** Standing in the lit
    room at 1280 x 720: 4.375 ms with the lamp against 4.354 with it
    taken away. The piece-level `any_emit` flag buys that -- where
    nothing within reach emits, which is every room built so far, the
    inner loop keeps phase 1's early-out on the first hit and a wall
    with no lamp near it costs what it cost before. The unlit hut 4.364
    told against phase 1's 4.382; walking the shipping world 6.54 ms;
    `--build-test` and `--craft-test` 0 failures, cracks 0, 26c still 0
    of 2,764,800 channels.
  - **What it looks like**: the wall the lamp hangs on is lit round it
    and falls off smoothly, the plank grain reads through, and the side
    walls go dark because a flat panel seen edge-on subtends almost
    nothing -- which is what a panel does. The one wrong thing is the
    lamp's OWN face: a texel on it cannot see the caps beside it, since
    they are coplanar, so the wood between them is black (gaps.md).
- **THE BLOCKINESS WAS THE RAY COUNT, NOT THE TEXEL SIZE** (found by a
  player in their own build, 2026-12-04: *"lots of blockiness in the
  result... also see very lit wall tile on far end, but darker ones
  either side"*). At 32 rays a texel can only hold k / 32 -- steps of 3%
  -- and deep in a room where two or three rays escape at all, ONE RAY
  MORE IS A HALF-STOP: the neighbouring texel reads twice as bright.
  That is both complaints at once, and the second is the first at its
  worst, where the share is small and the relative error is largest. And
  every texel casts the SAME 32 directions, so the error is correlated
  between them and arrives as BLOCKS rather than as noise.
  - **HALVING THE TEXEL WAS MEASURED FIRST AND DID NOT HELP -- AT 32
    RAYS.** The same ray count gave the same banding at half the size,
    read as mottling instead of tenting, for four times the atlas. That
    was the right answer in the WRONG REGIME and phase 5b reverses it
    (below): a finer grid over a noisy signal only resolves the noise,
    and once the rays are up and the bounce is in, the grid is what
    limits the picture again. **More rays first, finer texels second.**
  - **128 rays at 25 cm is clean and costs NO memory.** The trace is
    one-shot -- purely geometric, so nothing pays per frame -- and the
    whole charge is a batch: a full atlas refill AND a retrace of
    everything standing is **1.28 ms** against phase 1's 0.39, which is
    the upper bound on one frame. Walking the shipping world 6.55 ms,
    cracks 0, `--build-test` 0 failures, 26c still 0 of 2,764,800
    channels. 64 rays is close and still bands faintly; `kLmRays` is the
    cache's own number, where BG_RAYS (32) stays the enclosure's.
  - **THE EMITTER WAS WORSE OFF THAN THE SKY, and the lamp's own number
    says how much**: a square metre of panel seen across a 4 m room is
    under one ray in thirty-two, so most texels got NOTHING and a few
    got a spike. The room at 23:00 reads **19.6x at 32 rays, 58.4x at
    64 and 88.8x at 128** -- still climbing, which is what an estimate
    that has not converged looks like. At 32 the side walls of a lit
    room were black; at 128 they are lit, and the falloff round the
    panel is smooth.
  - The hall's own verdicts come DOWN slightly (2,571x -> 1,891x from
    its middle, 9,790x -> 7,027x from one end) and that is the right
    direction: a better-sampled room is a little less dark than a
    zero-biased one. Three orders past the 40x bar either way.
  - **A SHADER THAT WILL NOT COMPILE READS AS "the piece table did not
    load".** `build.hlsl` failed to build for one run here and
    `--leak-test` reported `VOID: the piece table did not load`, which
    points at the JSON; the real error was in `build/startup.txt` under
    `pieces NOT loaded (no building)`. `g_build_ok` is the table AND
    `init_builds`, and the message names only the first.
- **ADR-012 PHASE 5: THE BOUNCE, AND WHY A ROOM NEEDED IT** (2026-12-04,
  from a player standing in their own build: it read as *"a 1 m bilinear
  interpolated lightmap - at best"*). Their F8 snapshot named it in one
  reading: **11% of that floor's pixels had EXACTLY ZERO ambient** -- not
  dark, zero. A floor texel's rays are a cosine hemisphere about UP, and
  under a ceiling every one of them is blocked, so a cache that stores
  the share of the SKY a face can see stores NOTHING AT ALL for it.
  There was no gradient to interpolate and the only structure left was
  where the share crossed zero, which is a hard edge. **It was never the
  density**: 12.5 cm texels and 128 rays had both been tried first and
  neither touches a zero.
  - **A ray that hits a piece brings back what that piece passes on**:
    the mean share of the FACE it entered through, times the SENDER's
    albedo (the receiver's is applied in the pixel shader as it always
    was; a piece has no MATERIAL yet, so the albedo is its drawn colour
    as a linear luminance). `--leak-test`'s own numbers: the player's
    floor went from **27,548 pixels with no ambient to 0**.
  - **IT IS STILL PURELY GEOMETRIC, which is the property worth
    protecting.** Every term is a share of the SAME sky, so a texel is
    still one scalar the pixel shader multiplies by the hour's sky; the
    cache still knows nothing about the time of day, and the schedule is
    still a dirty queue with nothing temporal in it. 26c captures one
    camera twice and gets 0 of 2,764,800 channels different, as before.
  - **A SEALED ROOM STAYS SEALED BY CONSTRUCTION**, and that is the whole
    reason it is the piece's own share and not a constant: in a sealed
    room every face's mean is 0, and 0 is the fixed point. The sealed hut
    is **0.00291 nits and 10,480x, unchanged to the digit**. The flat
    stand-in measured first -- every blocked ray worth 0.2 -- makes the
    room read correctly and takes that same hut to **1.4x**, keeping 74%
    of the untold room, because a constant cannot tell a wall with a lit
    room behind it from a wall with nothing behind it.
  - **PER FACE, NOT PER PIECE, and the first version was per piece.** It
    took the sealed hut to **6.8x**: a wall's OUTSIDE is in daylight and
    its inside is not, and one number for the two is the very failure
    this ADR was written to end. A piece keeps SIX means now, and the
    slab test says which to read -- the entry axis is whichever near
    plane is crossed LAST, which the test already takes a max over, and
    its sign says which of that axis's two faces (`bg_ray_t_face`, beside
    the `bg_ray_t` ADR-010 added for emitters). **The box's faces are
    matched to the mesh's NUMERICALLY at init**, normal against normal,
    because `add_box` emits -x, +x, -y, +y, -z, +z and a roof's own mesh
    does not use that order at all -- and a roof's gi box is its pitched
    PLATE. No match leaves -1, which bounces nothing.
  - **The iteration IS the schedule**: a piece is traced `kBouncePasses`
    (4) times after it is dirtied -- pass 0 the sky it sees directly,
    each one after it a bounce -- and the series is geometric in the
    wood's albedo, so four is inside a per cent of the limit. Every pass
    is amortised at `kJobsPerFrame` like the first, and a piece dirtied
    again RESTARTS its count, since what it bounced off may have moved.
  - **The hall's verdicts come DOWN by about the series** (from one end
    7,027x -> 5,067x, with a storey 19,212x -> 9,418x) and that is
    right: a room with a small leak has that leak bounced round, and
    1 / (1 - albedo) is about 1.4. Still two to four orders past the bar.
  - **Cost**: a batch -- a full atlas refill AND a retrace of everything
    standing, the upper bound on one frame -- 1.48 ms against phase 3's
    1.28. Walking the shipping world, where the queue is empty, 6.58 /
    6.63 ms against 6.55; standing in the test hut 4.398 told against
    4.151 not told, which is phase 3's 4.364 / 4.166. Cracks 0.
  - **ONE BUG COST AN HOUR AND IS WORTH THE LINE.** Phase 3 wrote
    `em.w = 0` and phase 5 wrote the face map into that same spare word
    THREE LINES EARLIER. The later line won, every face mapped to face
    0, and the sealed hut read 7.4x. **Two phases writing one spare word
    is exactly where to look when a new term behaves as though it were
    constant.**
- **PHASE 5b: THE RECONSTRUCTION, AND THE DENSITY REVISITED** (2026-12-04,
  from the same player standing in the same room: *"that is a lot of
  'stepping' in our lighting. I think we have lots of opportunity to
  trade memory for pre-computing this -- it only has to be rebuilt on
  piece addition or removal"*). Two changes, one free and one paid for
  in memory exactly as they asked.
  - **SMOOTH BILINEAR, which costs four ALU and nothing else.** A
    bilinear fetch is C0: the VALUE is continuous across a texel
    boundary and the GRADIENT is not, so a smooth falloff reads as flat
    facets with a crease at every boundary -- which is what "stepping"
    is. Easing the fraction between texel centres with smoothstep makes
    the derivative zero AT the centres and the reconstruction C1
    (`build.hlsl`). It cannot reach past the texels a plain fetch would,
    because the ease fixes 0 and 1, so a rim still lands exactly on the
    first and last centres and a wall's two sides still cannot bleed
    together -- the one property the clamped-centre mapping exists for.
  - **12.5 cm TEXELS on a 4096 atlas, 128 MB**, where 25 cm on 2048 was
    32. `--build-test` 25d: the worst type holds **14,880** tiles, past
    the 10,000 the design is shaped by.
  - **AND THAT REVERSES WHAT THE RAY-COUNT ENTRY SAYS, which is the
    lesson.** 12.5 cm was measured first, AT 32 RAYS, and did not help:
    the same banding at half the size, read as mottling rather than
    tenting. That was the right answer in the wrong regime -- a finer
    grid over a noisy signal only resolves the noise. With the rays at
    128 and the bounce in, the signal is smooth and the GRID is what
    limits the picture again. **More rays first, finer texels second,
    and in that order.**
  - **THE PER-FRAME BUDGET IS TEXELS NOW, not pieces** (`kTexelsPerFrame`
    7000, beside `kJobsPerFrame`). What a batch costs is the texels it
    traces -- a 1 m panel is a few dozen and a 2 x 2 roof a thousand --
    so a piece count made the frame cost depend on the DENSITY, and
    halving the texel quadrupled a batch. Counted in texels a frame
    costs what it costs whatever `kLightmapTexel` is, and the density
    becomes a memory decision alone.
  - **AND THE BOUNCE WAS NOT ITERATING, which this found.** The queue is
    a STACK, so a piece re-marked for its next pass was popped
    immediately: it did all four passes in a row against neighbours
    whose means were still zero, and the answer depended on the order
    pieces happened to be in. A pass goes on a second queue now and the
    two swap when the first drains, so every piece gets pass 0 before
    any gets pass 1 -- breadth first, which is what an iteration means.
    It also makes a LOAD look right sooner: one sweep and every piece
    has the sky it sees directly. `--build-test` 26a reads 80 traced
    against 20 placed, which is the four passes.
  - **Measured**: every verdict holds -- the sealed hut 0.00291 nits and
    **10,480x**, the hall 1,660x from its middle and 4,988x from one
    end, with a storey 9,763x, the lamp 65.3x, `--build-test` and
    `--craft-test` 0 failures, 26c still 0 of 2,764,800 channels, cracks
    0. Nothing STEADY moved: standing in the test hut 4.400 ms told
    against 4.167 not told (phase 5's 4.398 / 4.151) and walking the
    shipping world 6.58 ms. What the density costs is the REBUILD -- a
    batch is four times the texels -- and that is the trade the player
    asked for and the budget above bounds.
- **PHASE 5c: THE STEPPING WAS THE RAY SET BEING THE SAME FOR EVERY
  TEXEL** (2026-12-04, a player again: *"the stepping is something we need
  to blur or smooth out somehow, what approaches exist?"*). The answer
  turned out to need an INSTRUMENT before it needed an idea.
  - **A SMOOTHER PICTURE CAN BE A WORSE ONE, and that is what made this
    hard.** The first measure tried was high-frequency energy on a wall,
    and by it the SHIPPED version looked the best of everything -- because
    its error was correlated and therefore SMOOTH. The instrument that
    settles it is a REFERENCE: trace the same scene at 2048 rays and
    score every variant by rms against it. By that measure the shipped
    cache was **11.20**, and nothing else came near it.
  - **ONE FIXED RAY SET FOR EVERY TEXEL IS THE FAULT.** `lm_ray` turned
    the same 128 directions at every texel, so every texel made the SAME
    error -- the error was a function of the geometry rather than of the
    texel, which is a BIAS and not noise. It arrives as soft structure at
    the texel pitch, which is exactly what "stepping" looks like, and no
    filter removes it because the neighbours are wrong in the same way.
    Turning the set per texel (a Cranley-Patterson rotation of the
    AZIMUTH, which leaves the elevation stratification ADR-011 paid for
    untouched) takes it **11.20 -> 4.42 FOR NOTHING**: one hash, no
    memory, no extra ray.
  - **THEN DENOISE, AND IT BEATS BUYING RAYS.** A 1-2-1 tent inside each
    face, in groupshared, over the raw shares before they are written:
    **4.42 -> 2.19**. Compare the alternatives at four times the bake --
    512 rays with no tent is **1.49**, WORSE than 256 rays with one
    (**1.29**) at half the cost. Correlated error first, then filter,
    then samples: in that order, and samples last because they are the
    only one that costs anything.
  - **Shipping 256 rays + the turn + the tent: rms 1.29 against 11.20,
    8.7x.** `kTexelsPerFrame` is halved to 3500 so the doubled rays do
    not double a frame. The tile is denoised in groupshared, so the
    whole of it must fit: `kTileTexels` (2048) and the LOADER REFUSES a
    piece past it rather than quietly keeping its raw shares -- the
    biggest in the table is 1,122.
  - **WHY NOT NOISE AND TAA, which is what was asked.** Stochastic
    texture filtering (Pharr et al. 2024) is real and would help: jitter
    the lookup inside a texel per pixel per frame and let TAA resolve it,
    and a bilinear fetch buys bicubic quality. But it improves the
    RECONSTRUCTION, and our error was in the DATA -- and correlated, so
    TAA would have had nothing to average: the same wrong value every
    frame, and grain in motion for it. **Anything that can be fixed in
    the bake costs nothing per frame, so fix it there first.** The
    reconstruction's own share of this was the C0 bilinear, and
    smoothstep between texel centres (phase 5b) already took that.
  - **Measured**: every verdict holds -- the sealed hut 0.00291 nits and
    **10,480x**, the hall 1,511x from its middle and 4,257x from one end,
    with a storey 8,066x, the lamp 91.3x; `--build-test` and
    `--craft-test` 0 failures, 26c still 0 of 2,764,800 channels, cracks
    0. Nothing steady moved: standing in the test hut 4.405 ms told
    against 4.149 not told, walking the shipping world 6.55 ms.
- **PHASE 5d: THE LAMP BOUNCES TOO**, which is the gap phase 5 left. The
  per-face mean was one scalar, the share of the sky that face sees; it is
  a float4 now -- `a` that share, `rgb` the mean RADIANCE a lamp puts on
  it. A ray that hits a face brings back the sender's albedo times BOTH,
  so a wall passes a lamp's light round a room exactly as it passes the
  sky's, through the same rays, the same occlusion and the same four
  passes. 3 MB of buffer, and no new pass.
  - **The emitter channel is NOT a share of the sky**, so it is the one
    thing in the cache that is not purely geometric: it is nits. That
    costs nothing, because an emitter's nits do not depend on the hour --
    which is the property the schedule actually rests on.
  - **The denoise covers it too.** A lamp is a small source, so its
    estimate is worse off than the sky's, and a tile is filtered as a
    float4 in groupshared now. That is 16 bytes a texel, so `kTileTexels`
    comes down to 1536 (the biggest in the table is 1,122) and the loader
    still REFUSES a piece past it rather than keeping it raw.
  - **Measured** (`--leak-test`): the sealed room at 23:00 **0.151 nits
    against 0.00101 with its light not told, 149.0x**, where the direct
    hit alone gave 91.3x -- the bounce is worth 63% more light. **Past
    ADR-011's probe volume, which reported 114x**, and with the wall
    occlusion exact rather than on a 0.5 m lattice. 0 lux exactly two
    metres outside the wall it hangs on, unchanged.
  - **AND EVERY DAYLIGHT NUMBER IS UNCHANGED TO THE DIGIT**, which is the
    check that says the two channels really are separate: the sealed hut
    10,480x, the hall 1,511x from its middle and 4,257x from one end,
    with a storey 8,066x. `--build-test` and `--craft-test` 0 failures,
    26c still 0 of 2,764,800 channels, cracks 0. Standing in the lit room
    4.388 ms with the lamp against 4.381 with it taken away; walking the
    shipping world 6.61 ms.
  - **The lamp's own panel is no longer black between its caps.** A texel
    on an emitter's face cannot see that face -- they are coplanar -- so
    it had nothing at all; now it takes what the wall round it bounces
    back. Recorded as a gap in phase 3 and closed by the same mechanism
    that closed the floor's.
- **PHASE 5e: A STILL WAS BEING TAKEN BEFORE THE CACHE HAD SETTLED**, and
  that came first because it poisons every measurement after it. The
  trace is amortised at a texel budget and the bounce is four passes, so
  a 45-piece build wants scores of frames; a capture renders SIXTEEN. The
  shot report said it plainly -- `119 traced, 45 waiting` -- and the
  picture being judged was the first pass or two of an iteration.
  `capture()` renders until the queue drains now (bounded at 900 frames,
  the shape the streaming loop above already had). Every still of a
  building before this was of an unconverged cache.
- **AND THE INSTRUMENT WAS WRONG A SECOND TIME, in a new way.** Phase 5c
  learned that a high-pass measure calls the WORST variant the best,
  because correlated error is smooth. This time the REFERENCE ITSELF WAS
  DENOISED -- traced at 2048 rays with the 3 x 3 tent still on -- so a
  variant with a DIFFERENT filter was being charged for not matching the
  reference's blur, and every filter change measured as nearly worthless.
  **A reference is the estimator at a high sample count and NO
  filtering.** Rebuilt that way (4096 rays, `kLmDenoise 0`) the ranking
  held but the numbers moved, and the conclusion below rests on it.
- **AND THE SETTLE FIX LANDED IN THE SAME HOUR AS THOSE MEASUREMENTS, AND
  NOBODY RE-RAN THEM.** Every rms figure 5c and 5e first recorded (11.20
  down to 1.29) was scored against a still taken BEFORE `capture()`
  learned to wait -- so the "reference" was a half-traced cache, and an
  untraced texel holds the fill value 1.0, which is OPEN GROUND. The
  reference was mostly pieces lit as though they were in a field, the
  error scale was an artefact of that, and the ray count, the filter and
  the texel size were all chosen against it. **A reference is the
  estimator at a high sample count, no filtering AND FULLY CONVERGED**;
  the third clause is the one that cost two days of numbers. It was found
  the only way it could be: a restructure that is bit-identical by
  construction scored 0.69 -> 1.14 against the old baseline, and `git
  stash` on HEAD reproduced the "regression" exactly.
- **The honest sweep**, every variant and the reference rendered from ONE
  binary, on a player's L-shaped room with two 2 x 2 openings, against
  4096 rays with no filter: one ray set for every texel **1.15**; no
  filter **1.31**; 256 rays + the 5 x 5 stopped tent **0.73**; 1024 rays
  **0.44**. A tenth of the old numbers, and the RANKING survives intact
  -- correlated error first, then the filter, then samples.
- **WHAT THE GRID LIMITS AND WHAT THE RAYS LIMIT ARE DIFFERENT THINGS**,
  which the clean sweep separates for the first time. 25 cm texels
  against 12.5 cm is rms **1.31 against 0.73** with the DARK BAND
  UNMOVED (6.9% against 7.1%); 256 rays against 1024 moves the dark band
  **7.1% -> 3.5%** and the rms 0.73 -> 0.44. The grid limits how well a
  GRADIENT is carried and the rays limit the dark end's RELATIVE NOISE,
  and only the second is what reads as pixelation. "More rays first,
  finer texels second" holds -- now for a measured reason rather than an
  anecdote -- and 12.5 cm earns its 128 MB on the gradient alone.
- **WHAT THE EYE SEES IS RELATIVE ERROR, which is why the dark end of a
  room is what reads as pixelation.** The absolute error is nearly flat
  across the range; it is the division by a small signal that the eye
  does, so the darkest band is 7.1% out at 256 rays where the brightest
  is 0.4%.
- **THE VARIANCE IS ANALYTIC AND COSTS NOTHING TO KNOW**: the share is a
  count of rays that got out, so its variance is p(1 - p) / N exactly.
  The 5 x 5 uses it as SVGF's edge-stopping scale -- a neighbour within a
  standard error or two is the same value seen through noise and is
  averaged in, one ten errors away is a real edge and is not. Honestly
  measured it is worth **1.31 -> 0.73**, where the poisoned instrument
  called it a wash.
- **THE LAMP CONVERGED BY 256 RAYS**: 158.4x against 1024's 157.3x. Phase
  3's "19.6x at 32, 58.4x at 64, 88.8x at 128, still climbing" was real
  and does not extend -- an estimate that has not converged looks like
  that right up until it has.
- **Shipping 1024 rays, 12.5 cm texels, the 5 x 5 stopped tent and the
  elevation jitter.** 256 is visually indistinguishable in the room and
  four times cheaper to bake; 1024 is kept because the bake stopped
  being the constraint (5f, below) and the dark band is what a player
  calls noise. Measured: the sealed hut **10,480x**, the hall 1,505x
  from its middle and 4,251x from one end, with a storey 8,063x, the
  lamp **157.3x**; `--build-test` and `--craft-test` 0 failures, 26c
  still 0 of 2,764,800 channels, cracks 0; walking the shipping world
  6.63 ms.
- **PHASE 5f: THE BAKE WAS LATENCY-BOUND, NOT WORK-BOUND** (2026-12-04,
  from a player: *"the compute cost is way more than I anticipated --
  really bad perf for several seconds as it happens"*). `cs_lm_trace`
  was ONE THREAD GROUP PER PIECE with a thread per texel, each thread
  walking all of its rays in series. A batch of one piece is therefore
  ONE GROUP: sixty-four lanes of a card with thousands, grinding a
  million ray-box tests end to end.
  - **The dial meant to bound a frame was starving the machine.** At 900
    texels a frame the batch measured **36.73 ms**; raising the budget
    22x, to eighteen pieces at once, gave **51.36 ms** -- eighteen times
    the work for 1.4x the time. Cutting the budget cut the GROUPS
    dispatched, not the time. (The near field learned the same thing
    three times and wrote it down each time: "the pass cannot fill the
    machine, so halving its thread groups changes nothing". It is the
    fourth entry in this file for one lesson.)
  - **A group per TEXEL**, the 64 threads splitting that texel's rays and
    reducing through groupshared. The DENOISE and the per-face means
    need the whole tile, so they are a pass of their own (`cs_lm_filter`,
    a group per piece, reading back what the trace wrote). **A full
    atlas refill AND a retrace of twenty pieces in ONE frame: 5.99 ms
    against 4.28 idle, where the same work was 36.73.** `kTexelsPerFrame`
    goes 900 -> 20,000, so a 45-piece room settles in four frames rather
    than eighty.
  - **A SWEEP BOUNDARY IS A FRAME BOUNDARY.** The bounce queue swapped
    the next pass in the moment the current one drained -- which could be
    MID-BATCH -- so pass n + 1 traced against means the filter had not
    written yet, and how much light a room ended up with depended on
    where the texel budget happened to fall (1% of the room's mean
    between two budgets). The batch stops when the sweep drains, so every
    pass reads exactly the pass before it, whatever the budget.
- **TAKING AN EMITTER DOWN, AND WHAT THE TEST WAS NOT LOOKING AT**
  (2026-12-04, a player: *"when I removed the test emitter, the light /
  cache was still there"*). The cache is one-shot and purely geometric, so
  a texel holds whatever the last trace put there until something dirties
  it -- a lamp taken down has to reach every texel it was lighting through
  `build_changed`, and nothing measured that. `--leak-test` DID remove its
  lamp, and only to TIME frames with it gone; `--no-build-emit`, the thing
  that was asserted, is a SWITCH, which requeues everything standing and
  so cannot miss an invalidation. It now measures the room after the
  removal and asserts it is back at the floor.
  - **The invalidation is right**: the removal re-queues **24 of 24**
    pieces and the room goes to 0.00101 nits, the histogram floor, where
    the lamp had it at 0.16. Mutation-tested from the other end too --
    `kBgReach` cut to 2.5 m, so a bounce can travel further than one ray
    and the restart ring is smaller than the room, still goes dark.
  - **What the player saw is the AMORTISATION, which the commit before
    this made 12x faster**: the same removal drains in **4 frames at
    20,000 texels a frame and 48 at the 900 that shipped before it**, and
    that scales with the build -- a 200-piece room was several seconds of
    a lamp that was no longer there.
  - **One real defect came out of looking**: the bounce slot is dense and
    RE-USED, so a fresh piece can inherit the one a removed piece had, and
    until its own first filter pass that entry still holds the other
    piece's means -- radiance included. A piece that has never been traced
    now bounces NOTHING (`Slot::seen`), which is the open-ground answer
    and the side that cannot invent light. `restart` does not clear it: a
    re-traced piece's old means are its own and approximately right.
- **AND THE SESSION IS WHERE IT GOES WRONG, not the save** (2026-12-04,
  the same player's F8 snapshot). Their LIVE frame carries the lamp's
  blue-green glow on a wall it no longer hangs on; **the same save
  rendered cold is clean**, because a cold start fills the atlas and
  traces every piece, so nothing incremental is exercised at all. That is
  the shape of every bug this layer can still have: the schedule is a
  dirty queue with no per-frame refresh to fall back on, so a missed
  invalidation is invisible to a save and to every test that starts from
  one.
  - **`--shot ... --emitter-cycle`** is the mode for it: a lamp placed
    into whatever build is loaded, the cache settled, the lamp taken
    away, the cache settled again, and the "before" asserted against the
    "after". It runs on a real build rather than a test hut, which is
    what a 4 m room of 24 identical pieces cannot stand in for.
  - **ITS FIRST VERSION MEASURED DRIFT, and said so with a straight
    face**: 1420 pixels over 4 levels with the lamp's light told and
    **1422 with `--no-build-emit`** -- a FAIL that would have survived the
    whole cache being deleted. Two captures of one world differ anyway
    (TAA, the ambient field, the sun through a gap). It counts inside the
    LAMP'S OWN FOOTPRINT now -- where the lit capture differs from the
    before -- and prints the rest of the frame beside it as the floor:
    488 of 145,028 lit pixels against 932 elsewhere, which is residue
    BELOW the drift rate. `--particle-burst` learned the same thing about
    `on_hit` and it is the same sentence: **a guard that measures the
    wrong thing is worse than none.**
  - **Two real defects came out of it, neither of them the reported
    one.** A piece that has never been traced bounces nothing
    (`Slot::seen`, above). And **an id is not enough to identify a piece
    across a load**: `Structures::clear` resets its id counter, so a load
    hands 1..n out again and a piece can inherit the slot of a DIFFERENT
    piece that stood there before. Same type, that is a stale tile the
    invalidation puts right; a different type and the tile is the wrong
    SIZE, so the trace writes past its rect into whatever tile is packed
    beside it -- one piece's light on another piece's surface, and
    nothing in the atlas trustworthy again. `sync` re-issues the slot
    when the type differs.
  - **Not reproduced**: a cold load of their build, a lamp placed and
    taken away, comes back clean. Whatever their session did to the cache
    needs the sequence, not the geometry.
- **THE STALE EMITTER: THREE REAL FAULTS, AND A DAY OF MEASURING THE
  WEATHER** (2026-12-04, the player's third report and the one with a
  fresh build behind it, so not the save after all).
  - **THE INVALIDATION'S REACH IS THE ONE WITH THE MECHANISM THAT FITS.**
    `invalidate_box` dirtied one `kBgReach` (14 m), which was the whole
    dependency while a texel only cast its own rays; since phase 5 it
    also carries what its neighbours bounce, so the cone is
    `kBouncePasses` rings. A piece outside the ring is NEVER re-traced
    and what it holds does not decay -- it keeps a removed lamp's bounce,
    which at a piece albedo near 0.2 is a fifth of the direct light, for
    ever. On a wall at night with nothing else lighting it, that is a
    glow. **20 of the player's 51 pieces were outside the old ring**, and
    their build is 19.5 m across.
  - **PASS 0 DID NOT START FROM DARK, so a restart did not restart.** The
    design says pass 0 is the sky a face sees directly and each pass
    after it adds a bounce -- and the shader was never told which pass it
    was on, so it always added whatever was in the mean buffer. `restart`
    set the count back to 0 and nothing else. The job carries the pass
    now (bit 1 of `range.z`). **Measured honestly it is worth under one
    level** on that build (the residue is albedo^4, about 0.2%); it is
    kept because it makes a texel a function of the geometry ALONE rather
    than of how often the room has been disturbed, which is the property
    the whole layer rests on, and it costs nothing.
  - **THE BOUNCE READ THE FIRST BOX A RAY HIT, NOT THE NEAREST**, whenever
    nothing within reach emitted -- which is every room without a lamp.
    Phase 1 could stop at the first box because all it asked was whether
    the ray got out; phase 5 then hung the bounce off whatever that was,
    and "first" is the order `boxes_near` returns them in. With an emitter
    in reach the loop ran to the end and found the nearest, so the two
    cases did not even agree with each other. The early-out is gone and
    **it cost nothing**: a batch is +1.28 ms where it was +1.71.
  - **AND THE REPRODUCTION WAS THE WEATHER.** `--emitter-at` with a
    hand-written `--cam` put the camera OUTSIDE the building, looking at
    a sunset over the sea. The 140,267 "changed pixels" it reported, and
    the 245,040 that read as the room going brighter, were clouds and
    waves advancing between captures -- deterministic run to run, which
    is exactly why the number survived five code changes unaltered and
    looked like a finding. **A count that does not move when the code
    does is not measuring the code.** Shot from the snapshot's own camera
    with the exposure pinned, the load-built cache and a retrace from
    scratch are bit-identical and the emitter cycle is clean.
  - Measured after all three: `--leak-test` sealed hut 10,480x, hall
    1,375x from its middle and 4,343x from one end, with a storey 8,011x,
    the lamp 157.3x, the hut's removal re-queueing 24 of 24 and draining
    in 4 frames; `--build-test` and `--craft-test` 0 failures; walking
    6.56 ms.
- **ADR-012 PHASE 2: A SOFTWARE BVH, AND THE 512-BOX CAP WAS BINDING
  ALMOST ALWAYS** (2026-12-05; `engine/build/build_bvh.{h,cpp}`,
  `cs_lm_trace`'s own traversal, `--build-stress` the instrument). Every
  ray this layer casts -- a texel's thousand, the camera's thirty-two, a
  body's, a static light's visibility ray -- went through a list the CPU
  had GATHERED: the 512 boxes nearest the piece being traced, walked in
  full by every ray. That is fine for a 24-piece hut, and it is not what
  people build.
  - **THE FIRST MEASUREMENT IS THE WHOLE ARGUMENT.** On 4,000 pieces,
    **15,984 of 16,000 traces hit the 512 cap** -- so most of a real
    build was being lit against a room with the far half missing, and
    `box_capped` had been counting it all along with nobody looking. A
    batch cost **+43.74 ms** (48.30 ms a frame against 4.56 idle) and the
    cache took **30.4 s** to settle.
  - **With the tree: +9.1 to +9.3 ms a batch, 12.2 s to settle, and the
    cap is gone** -- every trace now sees every box in the world, which is MORE
    work for a fifth of the time. **21.0 box tests a ray against 4,000**,
    with 2,000 of 2,000 hits identical to a brute force scan. The tree
    itself is 2,469 nodes over 4,000 boxes (1,235 leaves, depth 11),
    built in **1.05-1.25 ms**, 0.33 MB.
  - **It scales**: 10,240 pieces is 6,163 nodes, depth 13, **3.05 ms** to
    build, 18.4 tests a ray against 10,240 (**558x**), a batch +11.56 ms
    -- nearly flat where the old loop was linear in the build.
  - **A BVH AND NOT A GRID ON THE BUILD CELLS**, which the 8 m map
    already has: it is the DENSITY that rules a grid out, because a tower
    is one cell with hundreds of pieces in it and a sprawl is hundreds of
    cells with three. A tree's depth follows the COUNT and not the
    extent. **And not DXR**: hardware tracing was in this engine and was
    removed (tag `rt-last`) for its cost and its BLAS upkeep, where a box
    tree costs one array and traverses identically on both sides -- which
    is what lets `--build-test` 30 check the answers against brute force.
  - **FULL REBUILD, NO REFIT, ONCE A FRAME.** The piece map's own
    generation says the tree is stale, so a LOAD placing ten thousand
    pieces is one rebuild and not ten thousand; `build_world_changed`
    does it where the change list is drained, so the cost lands where a
    profile can see it, and `Structures::gi_bvh()` rebuilds lazily as the
    safety net so no call site has to remember. A rebuild at 10,240 boxes
    is 2.54 ms (gaps.md).
  - **STACKLESS, AND THAT IS CLAUDE.md's OWN TRAP TALKING.** "Never index
    a shader's local array by a value known only at run time" -- FXC puts
    one in `dcl_indexableTemp`, which on this GPU is scratch memory, and
    a traversal stack is dynamically indexed by construction. So the tree
    is THREADED: children are laid out depth first, the near child is the
    next node in the array, and every node carries the index to jump to
    when it is MISSED. One index, one loop, no array, and no groupshared
    in a kernel that already holds three. What it costs is the ORDERING
    -- a stacked traversal shrinks its `t` bound sooner -- and **the
    ordered variant was never built, so that cost is a guess** (gaps.md).
  - **THE BOXES ARE MADE IN ONE PLACE** (`Structures::piece_boxes`), cut
    out of `boxes_near` so the tree and anything still gathering cannot
    disagree about what the set IS -- including a window's four parts and
    the `occludes_light` filter. `--build-test` 30a asserts the two
    agree, count for count.
  - **THE GPU'S COPY IS WRITTEN ONLY WHEN IT MOVES**: the tree's
    generation, this layer's own allocation (a piece's bounce slot rides
    in the box), the emit dial, and the first trace of each piece
    (`seen`). On a settled build that is never; over a 4,000-piece settle
    it is 115 writes. Double-buffered, because an upload heap the GPU
    reads while a frame runs needs one per frame in flight -- the
    mesher's brick staging paid for that one already.
  - **THE NODE BUFFER'S BOUND IS 2n - 1, NOT 2n / kBvhLeaf.** A leaf
    holds at most four boxes and at least ONE, so a tree of one-box
    leaves has 2n - 1 nodes; in practice the SAH gives 3.3 boxes a leaf
    and 0.6 nodes a box, and a buffer sized on the average would have
    been a silent truncation at the worst case -- which in this layer is
    a wall a ray goes through.
  - **Nothing moved.** Every `--leak-test` verdict is identical to the
    digit (the sealed hut 10,480.2x, the hall 1,372.1x from its middle
    and 4,348.1x from one end, with a storey 7,873.9x, the lamp 146.1x,
    the window 149.8x, the candle 10x and its bounce +10%, both removals
    back to the floor), including every box count it prints;
    `--build-test` and `--craft-test` 0 failures, 26c still 0 of
    2,764,800 channels, cracks 0; walking the shipping world, where
    nothing is built and the tree is empty, 6.55 / 6.59 / 6.73 ms with the
    weather pinned -- the only per-frame cost added there is two compares
    saying the tree is not stale.
  - **THE "IDLE" HALF OF A BATCH MEASUREMENT HAS TO START IDLE**, and the
    first version of `--build-stress` did not: a busy block leaves
    thousands of pieces queued, so the idle block after it spent its
    whole length draining them and read 26.74 ms where the true idle frame
    is 4.56. It drains before every block now. `--build-test` 26a has the
    same shape and does not need it (20 pieces drain in two frames).
  - **`--build-test` 30 is the guard**: the box set against the gather's
    (30a), the escape indices terminating and covering every leaf exactly
    once (30b -- one bad escape either loops for ever or skips a subtree
    in silence), 4,000 rays finding the same box, the same SLAB and the
    same distance as a brute force scan (30c), 2,000 visibility rays
    agreeing with it (30d), a remove and a replace rebuilding a tree that
    answers the same (30e), and nothing dropped (30f). Its subject is a
    little town of four rooms with a WINDOW in one (four boxes from one
    piece) and a room at 22.5 degrees, so the tree holds turned boxes and
    overlapping ones.
  - **30e's MUTATION CHECK COULD NOT FIRE AT FIRST, TWICE.** "The answers
    did not change" says nothing unless the rays could have seen the
    change: the first version compared the box list BYTE FOR BYTE and
    found 25 of 83 different (a remove swaps the piece out of the list
    and a replace gets a new id at the end, so the ORDER moves while the
    tree is perfectly correct), and the second swept a fixed line and
    removed a piece no ray in it could see -- 0 of 1500 moved. It is
    aimed at the victim now: 394 rays move while the piece is gone, and 0
    differ once it is back.
  - **AN EMPTY TREE HUNG THE GPU, and one placement from the shipping
    table reached it** (fixed 2026-12-06; the `--put campfire` failure,
    and almost certainly the campfire freeze a player reported two days
    earlier). `cs_lm_trace`'s three traversals start at node 0
    UNCONDITIONALLY, and an empty node buffer reads node 0 as zeros --
    whose `next` is 0 -- so the ray never leaves node 0 and the dispatch
    never ends: `DXGI_ERROR_DEVICE_HUNG`, a TDR, the whole device gone.
    **`campfire` is the piece that gets there**: it is
    `occludes_light: false`, so `piece_boxes` skips it and a build of one
    campfire has PIECES BUT NO BOXES. A campfire AND a wall is fine; a
    wall alone is fine; a campfire alone is a hang. The fix is a node
    count in `LmConstants` and an early-out in all three (`lm_nearest`,
    `lm_occluded`, `lm_escape`): with no occluders nothing can be hit,
    which is what they now return.
    **THE CPU SIDE HAD THE GUARD ALL ALONG.** `BuildBvh::nearest`,
    `occluded`, `at_point` and `in_sphere` each open with
    `if (node_.empty())`. The GPU's three did not. **One side of a dual
    implementation knowing about a case the other does not is the shape
    to look for**, and it is cheap to check: the two sides are in one
    repository and the guard is one line.
    `--build-test` 34 is the regression, and it FAILS BY HANGING -- worth
    saying plainly, because before the fix it takes the device down
    rather than printing FAIL. That is a poor failure mode and still the
    right test; the alternative is no coverage of the one input that does
    it.
    **AND THE ERROR HAD NOWHERE TO GO.** The capture's failure path was a
    bare `MessageBoxA` -- CLAUDE.md's own "never put a modal dialog on a
    headless path", on `--shot`, the headless path the rule was written
    for -- so a run that failed left an exit code, no BMP and no reason
    anywhere. It writes `build/engine_error.txt` now, and when the device
    has gone it SAYS SO and calls `dred_dump`: a failed allocation is the
    first call that NOTICED a removal that happened earlier in the frame,
    not the thing that went wrong, and reading it as the fault sends you
    to the wrong end of the frame. **This is DRED's first real catch** --
    `build/device_removed.txt` named the hung Dispatch at op 22 of 624
    and put `--no-build-trace` within one bisection.
- **A PIECE IS MADE OF SOMETHING** (ADR-009 decision 11b, built
  2026-12-05). `pieces.json` grew a `materials` block and a row names
  one; the loader REFUSES a name the table has not got rather than
  falling back to wood, because a typo would put a piece's bounce, its
  window bit and one day its structural rule on the wrong axis and all
  three are invisible in a still. A row that names none takes the first,
  so a table written before this means what it always meant.
  - **It is a NAMED ROW and not a per-piece field**, because the three
    things that want it want to compare materials with each other: "you
    cannot put stone on a regular wood frame" is a statement about two
    of these, and no per-piece number can express it. That is the
    player's own reason for deferring the structural rule, and the axis
    it was waiting on.
  - **THE BOUNCE IS THE TIMBER'S, NOT THE PAINT'S.** It was Rec. 709
    over the piece's drawn `colour`, so a wall painted dark threw less
    light than the same wall painted pale -- backwards for anything but
    a thin wash, and the one thing `colour` should never have decided.
    Wood's albedo is `#73502f`, whose luminance (0.096) is the MEAN of
    the thirteen per-row colours it replaces (0.075 to 0.141), so the
    change moves how the light is spread without changing how much there
    is: the sealed hut is unmoved at **10,480x**, the hall 1,377x from
    its middle and 4,371x from one end, with a storey 8,080x, the lamp
    **154.6x** against 157.3.
  - **A LAMP'S BOUNCE IS IN COLOUR NOW; THE SKY'S IS NOT.** The texel's
    `.rgb` is an absolute radiance, so an albedo can tint it and a warm
    wall passing a cold lamp's light on warms it. The `.a` is a SHARE of
    the hour's sky, which the pixel shader multiplies the sky's own
    colour by -- a tinted share would need three channels where the
    atlas has one and the lamps have the other three. **A coloured sky
    bounce is a second atlas**, and it is the one piece of this that a
    material cannot buy for free (gaps.md).
  - **The albedo rides in ONE FLOAT**, 8 bits a channel: the GI box is
    four float4 and every word is spoken for. Exact either way -- the
    largest packed value is 16,777,215 against 2^24 -- which is the
    bound the tile origin is already packed against.
  - **`occludes_light` is the material's by default** and a row may still
    override it, so a pane is a window by being GLASS rather than by
    being a shape, and a shutter is the same glass with the bit flipped
    (ADR-011 decision 2: one bit, not a glass special case). `glass` and
    `thatch` are in the table with nothing made of them yet -- a window
    piece is ADR-012 phase 4 and a thatch roof is a recipe.
  - `--build-test` 27 is the guard, on a table it writes itself and then
    on the shipping one: a piece painted white and made of wood bounces
    wood, a glass pane is not an occluder and a glass shutter is, a row
    with no material takes the first, and `m_stone` in a table with no
    stone is refused by name. 0 failures; `--craft-test` 0; walking
    6.81 ms.
- **ADR-012 PHASE 4: A WINDOW** (2026-12-05). `wood_window_1x2` is a wall
  module with a 0.7 x 1.0 m hole in it, and a room with one sits where
  the ADR said it should: **sealed 0.0029 nits, a window 1.83, a 2 x 4 m
  doorway 48.5** -- 629x the sealed room and 4% of the doorway, asserted
  at BOTH ends, because a window that read as a doorway would mean the
  frame had stopped occluding.
  - **THE HOLE IS A PIXEL, NOT A MESH.** A frame of four boxes would have
    twenty-four faces and the surface cache allots a tile per piece with
    `BG_FACES` of 6, so the mesh stays ONE box and the two big faces
    DISCARD the opening -- in the colour pass and in the shadow pass,
    which is the one reason the caster pass has a pixel shader at all. A
    hole the eye saw through that still cast a solid wall's shadow would
    be no window.
  - **`shape.opening` is numbers on a wall**, like every other dimension
    here (ADR-009 decision 1b): w and h in metres, centred, cut in the
    faces whose normal is the thickness axis, and the loader REFUSES one
    that leaves less than a centimetre of frame or goes past 5.1 m --
    which is what the draw's packed word holds.
  - **It rides in `look`**, the instance word that has always carried the
    piece's KIND: three bits of kind, then the opening in centimetres, 9
    bits each. The struct is four float4 with every word spoken for, and
    this is the file's own precedent (the grain in a float of padding, a
    marker's half extents in `tint`, the cache's tile origin in `lm`).
  - **The light through it is `occludes_light`, which NOTHING HAD EVER
    READ.** ADR-011 phase 0 derived the tag and said so; `boxes_near`
    skips a piece that has it clear now, so the GI never sees the piece
    at all while it still collides, draws, takes damage and feeds the
    navmesh. The frame's share of the face -- 65% of this one -- is the
    error that one bit buys, and `shape.parts` is the exact fix
    (gaps.md).
  - **FILTER ON `occludes_light` ALONE, NOT `gi_occluder()`.** That is
    `occludes && occludes_light`, and `occludes` is the SIZE tag: a post
    and a beam measure 0.400 m2 and fall out of it, so the pair quietly
    took every post and beam out of the GI. **Section 23 caught it** --
    the boxes stopped agreeing with the drawn triangles, worst 0.97 of
    the share open, because two of its five subjects were no longer
    there.
  - `--build-test` 27f-h: an opening as wide as its wall is refused by
    name, the shipping window is a 35% hole that the GI never sees, and
    no other row has one -- an opening is a discard in two pixel shaders,
    so a row that grew one by accident would put a hole through a wall
    and nothing would say so. 0 failures; `--craft-test` 0; walking
    6.73 ms.
- **AN EMISSIVE PIECE IS A LIGHT IN VIEW, AND THE EYE DID NOT KNOW**
  (2026-12-05, a player: *"they work in isolation but maybe aren't
  integrated well with other cached lighting"* -- the windows and the lamp
  each worked and the room still read black). Dark vision's light presence
  sums the LIGHT LIST, and a `mushroom_lamp` is not in it: it lights its
  room off the surface cache, with no entry, no shadow cube and no lumens.
  So a room lit by a lamp panel metered as UNLIT, the eye was held at the
  open-sky floor instead of `floor_lit`, and the room read **1.5 stops**
  darker than it is -- the player's own frame sat at EV100 -0.50 where the
  same save rendered cold reads -2.00.
  - **ANALYTIC, NOT `emit_at`.** The obvious wiring is the function that
    is already there, and it is a 32-ray estimate: a 1 m panel across a
    room is under one ray in thirty-two, so it reads 0 lux from most
    places and something from a few. As a LOOK-UP that is noise the cache
    can afford to beat down with 1024 rays; as an EXPOSURE input it would
    pump the whole picture as the player walked. A flat emitter of
    radiance L and area A puts about `L A / d2` on a point facing it,
    which is the same shape as the lumens over `4 pi d2` beside it, with
    the same visibility ray and the same reason -- a lamp behind a wall
    lights nothing.
  - Measured in the one room in the engine lit by an emitter and nothing
    else, `--leak-test`'s sealed hut with its lamp: **44.3 lux on the
    ground under the eye and light presence 1.00**, where a sealed hut
    with no light list at all had 0 and 0. Every verdict unmoved (sealed
    hut 10,480x, the window 628.7x, hall 1,460x / 4,388x, storey 8,111x,
    lamp 154.6x); `--build-test` and `--craft-test` 0 failures; walking
    6.60 ms.
  - **WHAT THE PLAYER SAW WAS NOT ONE FAULT.** The hard-edged orange was
    a CAMPFIRE outside the room, correctly shadowed; the pale floor was
    the moon through the window, correctly shafted; and the room was dark
    because of this. Rendering their save cold is what separated them --
    a still has no terrain colliders, so the campfire's visibility ray
    hit nothing, presence read 1 and the room came out 1.5 stops brighter
    than they ever saw it. **The still and the session disagreed about
    which lights could be seen, not about the cache.**
- **A WINDOW IS ITS FRAME, NOT ITS MODULE** (2026-12-05, closing the one
  weakness the window shipped with). `occludes_light` is one bit over the
  WHOLE piece, so taking a window out of the list let its FRAME pass light
  too -- 65% of that face -- where ADR-011 decision 2 took the one-bit
  trade knowingly for a GLASS PANE (0.85-0.90 transmission, smaller than
  the error underneath it) and not for a stile of solid timber.
  - **A piece with an opening contributes FOUR boxes**: two jambs full
    height, a sill and a lintel across the opening. That is ADR-011
    decision 3's `shape.parts` where it is cheapest and where it is the
    whole of the benefit -- the GI alone. The mesh stays one box
    (`BG_FACES` is 6), physics and the navmesh stay one hull, the lightmap
    stays one tile; only the rays see the ring. The parts OVERLAP at the
    corners and it costs nothing: a ray blocked by either is blocked, and
    both carry the same piece's albedo and the same bounce slot.
  - **Measured, and it is the geometry almost exactly**: the room goes
    **1.83 -> 0.614 nits**, where the hole is 35% of the face and
    0.35 x 1.83 is 0.64. Still between its bounds -- 211x the sealed room
    and 1% of a 2 x 4 m doorway -- and the window row no longer needs
    `occludes_light` at all, which goes back to being what a GLAZED pane
    and a railing use.
  - `--build-test` 27i asserts it GEOMETRICALLY rather than on a nits
    reading: four boxes where every other piece gives one, the middle of
    the hole inside none of them, a jamb and the sill inside one. **It
    went red first on the test, not the code** -- a wall's model origin is
    at its FOOT, so `gi_c` is a metre up and a probe measured from the
    placement landed in the sill.
  - 0 failures in `--build-test` and `--craft-test`, cracks 0, every other
    verdict unmoved (sealed hut 10,480x, hall 1,460x / 4,388x, storey
    8,111x, lamp 154.6x); walking 6.60 ms.
- **ADR-009 PHASE 4: A FALLING TREE GOES THROUGH A ROOF** (2026-12-05).
  What the player has built is the FOURTH thing `impacts_frame` can hurt,
  after the trees still standing, the logs already lying about and the
  player themself -- and it costs no second scale of damage, because a
  piece's health is already in the AXE'S OWN CURRENCY (decision 12). The
  arithmetic is the other three's exactly: the mass the body met AT the
  contact, the closing speed there, the graze floor and the peak-load
  rule, so a tree that brushes a wall costs it nothing.
  - **The targets go in and the blows come out.** `TreeFelling` knows
    nothing about `engine/build` and must not: the caller hands it a
    piece's box and an id a frame (`set_build_targets`), exactly as it
    hands over the player, and drains `build_hits()` into
    `Structures::damage` -- which had been written since phase 2 with no
    caller at all.
  - **IT IS THE BOX, NOT A CAPSULE THE CALLER FITTED.** The loop's test
    is segment against segment, so a capsule is derived inside -- the
    longest axis, the next longest as its radius -- and then the contact
    point is GATED against the box itself. Without the gate a 0.12 m wall
    is a cylinder a metre thick and a tree falling a metre in front of
    one goes through it.
  - **A destroyed piece returns its FULL cost, onto the GROUND.** There is
    no penalty branch anywhere in this layer (decision 12): whatever took
    it down, exactly what it takes to rebuild comes back -- and it goes
    to the drop layer decision 12b built for this, because a tree can
    flatten a roof with the player two hundred metres away.
  - **A 2 x 2 WALL SHRUGS OFF ONE TREE, and that is the right answer.**
    320 health against about sixty from a 15.8 m tree landing on it: a
    tree damages a hut, it does not flatten it. So `--fell` phase 10's
    subject is a wall ALREADY down to 15 health, which the same fall
    finishes -- 0 left, IT CAME DOWN, and the wood on the ground goes
    **4 -> 8**, its recipe's cost back in full. Its recipe is registered
    as `build_place` would, or the test would prove the damage and not
    the drop.
  - **The flag was read a phase too early.** Phase 10 lives inside phase
    9, which runs AFTER the verdict line that collected phases 5-8, so
    `wall_ok` was always false there however green the phase printed. It
    goes with the crush verdict instead. A test whose own report says
    `ok` while the run says `FAIL` is the tell.
  - `--fell` PASS, `--build-test` and `--craft-test` 0 failures, every
    leak verdict unmoved (sealed hut 10,480x, the window 211.0x, lamp
    154.6x); walking 6.59 ms.
- **AND THE OTHER HALF OF DECISION 12: A BLOW, EITHER WAY** (2026-12-05).
  A piece is a TARGET KIND now, for the player's swing and for a
  creature's, and the rule is the one the axe already followed: **one
  swing, one target**, whichever is nearer. (**Since 2026-12-12 the player's swing is a
  VOLUME** -- Creatures and stealth, "The swing volume": a piece shields
  everything behind it per ray, and is itself struck only when it is the
  crosshair's first shape, so this rule still holds for pieces.)
  - **The axe takes a wall** before the tree behind it, at the tool's own
    damage and reach -- which is the piece's currency too, so an axe takes
    a wall down in the same number of blows it would a tree of that
    health and no second scale exists. The HAMMER is still how a piece
    comes back whole (middle mouse); this is how one is destroyed, and
    decision 12 gives the same full refund either way.
  - **A SATYR SWINGING AT SOMEONE BEHIND A DOOR BREAKS THE DOOR, with no
    line in any behaviour script.** It already swings when the player is
    within `reach_m`, and reach does not know about walls -- so the blow
    simply asks what is in its way first and gives itself to whichever is
    nearer. `Combat` holds a hook and knows nothing about `engine/build`,
    the way `TreeFelling` holds one for the same reason.
  - **ONE DOOR FOR EVERY CAUSE.** `build_take_blow` damages and, when the
    piece comes down, refunds its full cost to the ground through
    `build_piece_down` -- the falling tree, the axe and the satyr all
    spend through it, so there is one place where a destroyed piece's
    cost is decided and it cannot drift between them.
  - **The return means CAME DOWN, not took it**, following
    `Structures::damage`, and the first version of C3 read it the other
    way: the numbers in the report were already right (the wall 320 ->
    312, the player untouched) while the check went red. A guard whose
    own printed figures say PASS is reading the wrong thing.
  - `--combat-test` C: the axe takes 60 off a 320 wall, a wall worn to one
    swing comes down and leaves 4 wood on the ground, and a satyr's blow
    meets the wall first -- 8 off it, and the player **9 -> 9**.
  - `--combat-test`, `--fell`, `--build-test`, `--craft-test` and
    `--satyr-test` all pass.
- **A PIECE CAN BURN, AND THAT IS A DIFFERENT THING FROM GLOWING**
  (2026-12-05). A `light` block in pieces.json gives a placed piece a
  LocalLight of its own -- lumens, range, colour, height up its own axis,
  flicker, a shadow cube -- owned for as long as it stands and synced off
  the structures' generation like everything else that has to notice a
  placement.
  - **The two are not one light twice.** ADR-010 decision 7 settled this
    before either existed: *"a few rays a probe make a small bright thing
    noise, so a candle, a torch or a carried lantern stays a LOCAL LIGHT
    with its own shadow; [emissive] is for a face of real size"*. A
    centimetre of wick is under one ray in a thousand -- today's cache
    traces 1024 a texel and a 1 m PANEL across a room was still marginal
    at 32 -- and a flame wants hard shadows, which a bake cannot give. So
    `light` is what a piece casts and `emissive` is the lit surface of
    it: a candle is all light and a square centimetre of glow, a mushroom
    lamp is a square metre of glow and no light at all.
  - **`candle`: 13 lumens at 7 m, flicker 1, the flame 0.14 m up.** 13 lm
    is a real wax candle and the unit is named after it (one candela at a
    metre), so it is feeble on purpose -- the lamp is a room light and
    this is a table light. Measured in `--leak-test`'s sealed hut at
    23:00: **0.00999 nits against 0.00101 unlit, 9.9x**, with **7.67 lux**
    on the ground under the eye and light presence 1.00, so the eye opens
    to it (the emitter probe from earlier today counts a piece's light,
    and now a piece's LIGHT is a light).
  - **AND THE ROOM GOES BACK**: taken away, the hut reads **0.001014
    against 0.001014** before it was ever placed, bit for bit. Worth
    asserting because it is the class of fault a player reported twice.
  - **A +10% that was NOT a residue.** With the candle's block ordered
    before the window's, the window read 0.679 nits where it reads 0.614
    on its own -- and the cause is the camera ENCLOSURE, which is a
    running mean over frames (`0.000 -> 0.094` against `0.000 -> 0.062`
    in the verdict line). Extra captures at a spot move it, and the
    mist's share of the room moves with it. **A nits reading in this test
    is not independent of how many frames came before it.**
  - **What does NOT contribute to the surface cache: the campfire, the
    carried torch, and this candle.** They light a room through the local
    lights -- direct with a shadow cube, plus `local_fill_irradiance`'s
    20% wrapped bounce, which is at full strength indoors because
    `nf_cover` is 0 inside a building. What the cache could carry for a
    STATIC one is the bounce proper, analytically (no rays needed: a
    point light's irradiance at a texel is lumens over 4 pi d squared, a
    cosine and one visibility ray), which would put a campfire's light
    round a corner where the fill cannot. That is the next piece, and the
    torch can never have it: it moves, and the cache is keyed on geometry
    (gaps.md).
- **A STATIC LIGHT'S BOUNCE GOES INTO THE CACHE, AND IT IS AN OPTION**
  (2026-12-05). The DIRECT term stays the shadow cube's -- crisp, per
  pixel, and a bake at 12.5 cm could never match it. What the cache takes
  is what the walls round a light PASS ON, which is the one thing
  `local_fill_irradiance`'s wrapped 20% cannot do: reach round a corner.
  - **IT NEEDS NO RAYS TO BE FOUND, which is why this is cheap where an
    emitter is not.** A point light's irradiance at a texel is closed
    form -- the intensity over the distance squared, a cosine and ONE
    visibility ray -- so there is no sampling problem and no noise to
    beat down. A lamp PANEL has to be hunted by a thousand rays; a point
    is arithmetic. Measured: the candle's room **0.01065 -> 0.01297
    nits, +22%**, and 12x the unlit room against 9.9x without it.
  - **INTO THE MEAN, NOT INTO THE TEXEL.** The per-face mean is what a
    face passes on, so the light's irradiance goes there and nowhere
    else: the pixel shader keeps drawing the direct term from the shadow
    cube and cannot double it. One line in the filter, where the tile,
    the faces and the boxes are already bound.
  - **`bounce` IS A FLAG ON THE LIGHT** (`local_lights.h`, and
    `light.bounce` on a piece), true by default. **Off is a decorative
    light**: lit, shadowing, and costing the cache nothing -- which is
    what a string of them along a wall wants, since a light in the cache
    requeues every piece standing when the set changes. Off too for
    anything that MOVES: the carried torch is never in the list at all.
  - **A LIGHT INSIDE ITS OWN PIECE IS NOT OCCLUDED BY IT, and that was
    worth the whole measurement.** The first reading was **+0% to the
    digit** -- a candle's flame sits a few centimetres above its own
    stick and well inside its box, so every ray to it was stopped by the
    thing holding it. The visibility loop skips a box that CONTAINS the
    light. A plausible number would have hidden this; an exact zero is
    what made it obvious.
  - `--build-light-bounce <k>` is the dial and the A/B (0 tells the cache
    nothing and leaves every light lit), `--leak-test` asserts the room
    is brighter with it told. Everything else unmoved: sealed hut
    10,480x, the window 211.0x, the lamp 154.6x; `--build-test` and
    `--craft-test` 0 failures; walking 6.59 ms.
- **A PIECE THAT MERELY STANDS ON SOMETHING** (`placement: "surface"`,
  2026-12-05). A candle has no business on a lattice meant for walls:
  it goes where you POINT, on TOP of what is there, and snaps to
  nothing. The piece says which it is, so the furniture after it needs
  no code -- the same argument decision 1b makes for the mesh and
  decision 11b for the material.
  - **ON TOP, NOT AT THE HIT.** Point at the side of a table and the
    candle belongs on its surface, not halfway down its leg. A piece's
    box is only ever yawed, so its world top is its own origin plus the
    model's and y is never rotated -- one line, no ray of its own.
  - On the LANDSCAPE it takes the aim's own ground point, which is
    already the EDITED surface, so a candle set down in a dug pit stands
    on the pit's floor. Pointed at nothing it drops to the ground under
    it, and it is the only kind that does so in FREE placement too:
    there is no lattice to hold it in the air and nothing it could join.
  - The join is skipped outright for these, not merely unlikely to fire.
  - `--build-test` 28: the candle is a surface piece and a floor is a
    lattice one; aimed 37 cm off a deck's centre it lands at the deck's
    exact top and at the exact x and z it was aimed at, snapped 0 -- a
    lattice piece would have been dragged onto a whole metre; and with
    the deck taken away it stands on the ground.
  - **TWO FAULTS THE CANDLE SHIPPED WITH, both from tuning one row**
    (found in play: *"the candle lost its particle effect and seems to
    only be an emitter now without shadow casting and direct light"*).
    - **A LIGHT MAY NOT SIT INSIDE ITS OWN PIECE.** Every placed piece
      is drawn into every local light's shadow faces -- including its
      OWN -- so a flame 0.14 m up a 0.18 m candle is occluded by the wax
      holding it, in every direction. The piece glows and lights
      nothing, which is exactly what was reported. The flame is 0.21 m
      up now, above its own body, and **the loader REFUSES one inside**:
      no nits reading ever saw this, because the room keeps its bounce
      and its fill either way, so a guard that measures light could not
      have caught it and a rule that forbids the shape can.
    - **ANY FLICKER AT ALL IS A FLAME.** `spark_frame` gated on
      `flicker < 0.5`, which is slack and not a rule: everything that
      must stay dark sets flicker EXACTLY zero (the cave mushrooms, the
      particle groups' own lights). The one thing in between was a
      candle authored at 0.45 for a gentle guttering -- which silently
      put its flame out. The gate is `> 0` now. **A number that decides
      a yes/no should be read as the yes/no it is**, or the next author
      to pick a reasonable middle value loses a feature and is never
      told.
  - **It is filed as a LIGHT, not as furniture.** The build menu's tabs
    are the last part of a recipe's own `category`, so where a thing
    lives is data and not a script: `building/lights` puts the candle
    beside the mushroom lamp, and the lamp moved from the singular
    `building/light` so the two share one tab rather than sitting in two
    tabs of one row each.
  - **The candle's own numbers**: 13 lm, **4.5 m** of range because the
    light is small, **flicker 0.45** -- 1.0 is a campfire's guttering and
    a candle is steadier than that -- and a shadow of its own. Its room
    reads 11x the unlit one and its bounce through the cache is worth
    **+19%**.
  - **HOW FAST A FLAME FLICKERS IS ITS OWN SIZE, and every light in
    the engine had a campfire's rate** (2026-12-05, a player: *"not
    flickering (should be subtle, but there)"*). A pool fire puffs at
    about 1.5 / sqrt(D) Hz, so a half-metre campfire gutters at ~2 Hz
    where a candle's centimetre of flame oscillates near 10 -- and
    `flame()`'s three sines were fixed at 1.3, 2.2 and 3.7 Hz for
    everything, which is the campfire's band and **the worst place to
    put a candle**: the eye's sensitivity to luminance flicker peaks
    around 8-10 Hz and falls away below 4. The modulation was there
    the whole time (+-9% at flicker 0.45) in a band almost nobody can
    see it in. The band is the LIGHT'S OWN LUMENS now -- a flame's
    area goes with its output, its width with the root of that and the
    frequency with the root again, so f scales as lumens^-1/4 against
    the campfire's 1500 lm, which keeps the campfire exactly as it was
    and puts a candle at 4.3, 7.1 and 12.0 Hz. One law and nothing to
    keep in step by hand, which is the rule `spark_frame` already
    takes its rate and radius by.
  - **AND HOW HARD IT GUTTERS IS THE AIR MOVING PAST IT** (2026-12-05,
    asked for in the same breath: *"flickering should be related to wind
    speed"*). It was not, at all -- `flame()` saw a time, a seed and an
    amount. In still air a flame flickers by buoyancy alone, which is the
    authored amount; a draught stretches and tears it and that
    fluctuation grows with the speed. The wind at a light is the
    weather's mean times `wind.h`'s own GUST FIELD at that spot -- the
    field the grass bends in and the smoke drifts on -- so a gust
    crossing a meadow reaches the fire, the sward and the air at one
    speed and **the fire flares as it passes**, with no clock of its own
    and nothing stored. `kFlameWind` is 1/8 per m/s, capped at 2.5x the
    still-air amount.
  - **SHELTERED BY WALLS ROUND IT** (since 2026-12-18, `flame_shelter`):
    built pieces within 5 m of the flame along at least THREE of the four
    horizontal axes are a room and the flame feels no wind at all; two is a
    corner and halves it. Each axis is cast at three heights (0.3 m under the
    flame, 0.5 and 1.2 m over it) through the build BVH -- one height missed
    a wall standing on a rise behind a fire by 7 cm. Cached per light by
    position and the structures' generation. It used to be the build field's
    32-ray SKY share, which answers another question (an open-roofed yard is
    out of the wind and open to the sky) and only near the camera. **A fire in
    a CAVE is not sheltered**: terrain is not asked (gaps.md). The shot report
    has a `flame` line per flame near the eye: shelter, the wall along each
    axis, draught and where the wander has it at the still's clock.
  - **Measured** (`--leak-test`): the draught at the flame is **1.00x in
    the sealed room in a calm AND 1.00x in a 12 m/s blow**, where 14 m
    away in the open the same weather gives 1.00x and **2.50x**. The
    sealed pair is the assertion worth having -- a room that gutters with
    the weather outside is the failure this shape exists to prevent. The
    room's own flicker is unmoved at 1.53% a frame, since it is sealed.
    Walking with the wind pinned at 8 m/s: 6.56 / 6.48 ms against 6.50 /
    6.62 with the weather taken out of it, and 255 campfires 8.86 against
    8.81 -- within noise both ways. **Pin the wind before timing a walk**:
    on automatic weather the same binary read 6.83 ms twice and 6.56
    once, which is the grass and the clouds, not the lights.
  - **The dial is "Wind on flames"** (the tuning panel's Lighting group,
    `--flame-draught <k>`, 0 for none, which is the A/B): how violent a
    campfire in a gale should look is a taste, and nobody had a knob for
    it until now.
  - **AND A FLAME IS NOT A FIXED POINT** (2026-12-05, asked for next: *"does
    the flicker affect light position (to alter shadows) if not, it
    should"*). It did not, and a light that never moves throws shadows that
    never move however hard it flickers -- which is most of what tells the
    eye a room is lit by fire rather than by a bulb on a dimmer. The
    luminous centre now wanders over a share of the flame's own WIDTH, and
    that width is already a law: `0.5 sqrt(lumens / 1500)` m, the radius
    `spark_frame` scatters its sparks over, so a campfire is half a metre
    across and a candle five centimetres and neither is typed twice. Same
    band as the brightness, since it is one oscillation seen as a position
    rather than as a brightness; three incommensurate rates per axis, so the
    path is a wander and not a circle; and a LEAN the way the air goes, so a
    fire in a draught throws its shadows downwind.
  - **THE WANDER IS A REAL MOVE: the flame's shadow faces are redrawn
    FROM the wandered point** (2026-12-19, `record_lights`). Two cheaper
    versions came first and are worth knowing. ONLY THE GPU RECORD wandered
    (2026-12-05), the faces drawn at the slot's home -- and the shader
    projected through the home face's matrix, so the lookup answered for
    home and for two weeks the wander moved the shading and not one shadow
    (*"the campfire shadow is static"*). Then the shadow ray was MARCHED from
    the flame through the cube cached at home (four taps on one segment):
    honest only to a fraction of the wander, and at a post's silhouette that
    error showed as the shadow BROKEN INTO STEPS in play, which stills had
    not shown (*"the breaks in the shadows are too obvious"*). Now the
    `kMovingFlames` (4) most important shadowed flames wander for real, with
    a face budget of their OWN (`kFlameFacesPerFrame` 12, beside the
    lights' twelve for genuine moves), longest-waiting first -- one fire
    redraws at 60 Hz, two at 30 -- and **between redraws a flame HOLDS where
    its faces were drawn**, so its light and its shadows agree on every
    frame. `ShadowSlot::base` is the light's own position, which is what
    "moved" means everywhere else (a real move's redraw, the near field's
    fast lights), so a wandering campfire is not a moving light to them. A
    flame with no shadow slot wanders for its light alone; the rest keep a
    fixed light and shadow. The record is 64 bytes again.
  - **What made it affordable was the TREES, not the faces.** Every light
    face culled EVERY tree in the list -- 135k, read out of an upload heap --
    so a face's tree cull was ~0.35 ms at 4K, and even a still torch paid
    1.7 ms for it on a player's save. `TreeRenderer::record_light_shadow`
    now gathers the trees within the light's range + 35 m once a frame per
    light into a list of its own (`local_up_`, 65,536 at most, the whole
    list past that) and the face culls only those: the faces' tree cull
    4.2 -> 0.35 ms. **On that save at 4K the GPU frame is 16.5 ms with the
    flames wandering against 16.1 pinned, where before any of this it was
    17.3 pinned** -- the real move costs +0.4 ms and the frame is cheaper
    than the static shadow was. `--lights-report` (720p): the torch held
    4.46 against 4.29 pinned, 64 campfires 6.79 against 6.22, 255 7.90
    against 7.34. Still air sways 0.2 of the width (a campfire +-10 cm), a
    draught doubles it and LEANS the flame downwind by up to half its width
    (25 cm at 12 m/s), never more than 0.6 of it from home (`kFlameWander`,
    `kFlameLean`, `kFlameWanderMax`); up and down by the still-air sway
    only, so a bent flame does not bob into its logs.
  - **Measured** at 22:00, a campfire among three posts (`--still-t <s>`,
    new: a still's own clock): in a 9 m/s wind the flame stands 30 cm off
    home at one moment and 13 cm at another, and the posts' shadows swing
    as whole shapes; two stills 0.1 s apart differ on 47,221 channels over
    8 levels. Three walls round the same fire read shelter 0.00 and sway as
    in a calm. `--leak-test`'s candle swing 692k channels against 9k pinned;
    its other FAILs (the candle's 4x, the sealed hut's verdict) are the same
    as on the committed build -- the world moved under that test with v49.
  - The dial is "Flame wander" (the tuning panel's Lighting group,
    `--flame-wander <k>`, 0 pins it).
  - **A CAPTURE CARRIES TAA HISTORY INTO THE NEXT ONE, and the first
    reading came out backwards because of it**: 52,149 channels moving with
    the wander PINNED against 6,666 with it on, which reads as the feature
    doing nothing. The first pair after the light has moved is still
    converging from where it was. Each pair is run twice and the second
    kept. Every A/B in this engine that captures two images either side of
    a change has the same trap, and most of them settle for other reasons.
  - **The AMPLITUDE stays authored, and physics would have it the
    other way round**: a big fire is many flamelets averaging out
    where a candle is one oscillator, so a candle ought to swing MORE
    than a campfire and the comment above saying it is "steadier" is
    a look, not a finding.
  - **MEASURING THE RANGE CALLED THE BROKEN VERSION BETTER.** The
    first metric was the room's peak-to-peak over a third of a second
    and it read **5.9% on the campfire band against 5.2% on the
    candle's** -- a slow sine sweeps just as far as a fast one given
    long enough, so a range says nothing about rate, and that check
    would have passed with the fix deleted. What the eye sees, and
    what read as no flicker at all, is how much the room moves between
    one frame and the NEXT. `--leak-test` counts the mean step between
    samples 1/30 s apart, in nits so the exposure is not in it, against
    the same count of samples AT ONE INSTANT as the drift floor:
    **1.53% a frame against the campfire band's 0.74% and a floor of
    0.01%**, and the mutant goes red. `--build-test` and `--craft-test`
    0 failures, every leak verdict unmoved (sealed hut 10,480x, the
    window 211.0x, the lamp 154.6x, the candle's room 11x and its
    bounce +13%); walking 6.57 ms.
  - **WHAT FLICKERS AND WHAT DOES NOT.** The direct light does, and so
    does `local_fill_irradiance`'s 20% wrapped bounce, which reads the
    light's live intensity and is at full strength indoors -- so most
    of a candle's indirect moves with it. What does NOT is the share
    the SURFACE CACHE carries (+13% of the room): it goes into a
    piece's baked per-face mean beside an emissive lamp's radiance,
    where the pixel shader cannot tell the two apart and so cannot
    scale one live. That is the cache being keyed on geometry, which
    is the property the whole schedule rests on, and giving a
    flickering light its own channel means a second atlas (gaps.md).
- **WHAT FALLS OFF THE END OF THE DRAW LIST IS AN OCCLUDER** (2026-12-05).
  `kMaxDrawn` (16384) truncated with a bare `continue` and said nothing --
  and since the shadow-culling fix made a piece out of the camera's
  frustum a CASTER rather than nothing, an instance that does not fit is a
  wall in no cascade and no light face: **sun through it**, which is the
  one failure no guard that reads a SURFACE can see (every interior
  surface of a sealed room faces away from the sun anyway) and which hid
  for the whole of phase 2. The shot report has a `build draw:` line now
  -- pieces placed, instances, the frustum's share, the casters out of it,
  and how many were IN RANGE WITH NO ROOM. It still drops them; it can no
  longer do it quietly. `--build-test` 29 is the guard, and it needed the
  cap to be a RUNTIME value: placing 16,384 pieces to prove a counter
  fires is not a test anybody runs, so `set_max_drawn` cuts it to four
  over eight real walls and the overflow is asserted to add back up.
- **THE SURFACE CACHE COUNTED THE GROUND AS SKY** (2026-12-05). A room with
  no deck in it read **108 nits against 139 with the lighting not told,
  1.3x -- 78% of the daylight outside**, where the same room with a plank
  floor reads 0.00291 and 10,480x. The obvious reading is "terrain inside a
  room is lit as open meadow", which is true and **was not the cause**:
  forcing the terrain's whole ambient to zero in the pixel shader moved
  that 108 nits by NOTHING. The trace tests oriented boxes and terrain is
  not one, so every ray pointing down escaped and counted as open -- and
  `lm_ray` is cosine-weighted about the face's OWN normal, so an interior
  wall's hemisphere is half downward. Harmless under a deck, which blocks
  those rays itself; ruinous without one. `LmJob` carries ONE HORIZONTAL
  PLANE now, at the world height under the piece (`set_ground_fn`, so this
  layer still knows nothing about worldgen), and a descending ray that
  reaches it first is blocked. **The floorless room goes 108 -> 0.719 nits,
  1.3x -> 43.8x**, past the ADR's own 40x bar; **the floored hut is UNMOVED
  at 10,480x**, which is what says the plane only acts where there is no
  deck. A window's room 0.614 -> 0.438 nits and a doorway's 51.2 -> 40.9,
  both still inside their own bounds and both correct: a room whose floor
  is not a hole to the sky is darker. Walking 6.50 ms; `--leak-test`,
  `--build-test` and `--craft-test` 0 failures.
  **A PROBE BEAT A THEORY, and the theory had a whole feature built on
  it.** The way to tell "the floor is lit wrong" from "the walls are lit
  wrong" was to force the terrain's contribution to zero and look at the
  number -- one line, one run. Doing it first would have saved building a
  ground-level enclosure map for terrain that was never what the camera was
  measuring. gaps.md has what is left, including that the floorless room
  has NO STANDING GUARD: `BIOMES_LEAK_NOFLOOR=1` measures it by hand.
- **THE WOOD IS PHOTOGRAPHED NOW** (2026-12-05): a material's `scans`
  block in pieces.json names CC0 sets by ROLE -- `boards` (Planks012: a
  wall, a floor, a roof's underside), `timber` (Wood059: posts and beams),
  `shingles` (an uncovered roof's top; none ships) and `cover` (the thatch
  material's ThatchedRoof002A, below) -- and the scans go into the
  same texture arrays the terrain's and the bark's do. Each piece TYPE
  gets a row of the scan library's material table (`ScanLibrary::add_row`,
  after the biomes', 64 reserved): a primary scan for the face that shows
  (a wall's outside, a floor's top, a roof's shakes, a stick's grain) and a
  secondary for the rest, both RETINTED to the piece's own `colour`, so the
  palette and the bounce stay as tuned and the scans bring structure. A
  built piece's instance carries its row in `mode` as -(1 + row) -- mode is
  0 for every built piece and only the ghost and markers are positive, so
  the struct needed no new word. In `build.hlsl` every face is a plane in
  model space, so its uv is two dot products and its gradients are the
  model-space derivatives projected the same way -- exact, no screen-space
  tricks; the normal map's frame is those two directions (the packs are
  OpenGL maps, +y UP the image). Sawn ends keep the procedural rings and a
  wall's inside its studs, laid over the sheathing; the ghost keeps the
  procedural grain. **The piece table is now read BEFORE the renderer
  starts** too, for the scan names, because the arrays are built once.
  Each piece starts at its own offset in the scan (from where it stands),
  so a run of walls does not repeat one photograph. `--no-build-scans` is
  the A/B; with no packs fetched a piece draws exactly as before. Cost:
  3.41 ms a frame against 3.35 at 1440p with four pieces filling a quarter
  of the screen. `--leak-test`'s candle swing check holds the scans off
  (they took its pinned floor from 11,465 channels to 70,450: the flicker
  alone moves a photographed board's bright texels over the 8-level line);
  the doorway room reads 36.7 nits where it read 40.9, which is the scans'
  own occlusion channel on the ambient.
- **A ROOF IS THATCHED** (2026-12-05; REBUILT 2026-12-22 as a mattress, not
  yet played; `engine/build/thatch.{h,cpp}`, `straw_look` / `straw_strands` in
  build.hlsl). A roof row's `cover` names a material (`thatch`) and the DRAWN
  roof -- only the drawn one -- wears it. The first version was rows of
  flat-shaded bundles and read as wooden tiles, every piece with an eave of its
  own half way up the slope. Now each plane is one smooth-shaded mattress
  (`thickness` 0.2 m, a low soft step every `course` 0.36 m whose line
  wanders), frayed by CARDS of loose straw cut into strands in the pixel shader
  and the shadow pass, in the thatch scan by an EXPLICIT uv running down the
  straw over every edge.
  - **THE EAVE, THE VERGE AND THE RIDGE ARE VERTEX GROUPS SHOWN PER INSTANCE**:
    a deep rounded eave hung with straw (0.26 m out), a rolled verge down a
    gable, a block-cut ridge pinned with hazel rods, a wrap down a hip. Each
    piece says where its edges are (`PieceDef::roof_edges`);
    `find_straw_masks` asks, when the build's generation moves, which of them
    another roof carries on from (sides in one plane, an eave on a ridge the
    same way down the hill), and the vertex shader collapses the groups that
    do not apply (`BuildGpu::straw`). So two slopes meeting at a peak grow
    their ridge with no cap piece.
  - **PIECES MUST MEET**: every lump and wander fades out at an edge a
    neighbour may share, and a slope is a whole number of courses with its ends
    half way up one -- with ONE normal said there (`join`), or a line shows
    across the roof. `--build-test` 35 asserts the groups and the section
    (0.0000 m between types).
  - A straw vertex's `tan` is its occlusion, tone and group; a tube's is its
    axis, so `ltan` is interpolated now.
  - **1x1 corners (both pitches) and a 1x1 shallow roof** were added: four 1x1
    outer corners are the point of a hipped roof whose sides stop 2 m apart.
  - Cost at 3840 x 2160: the built-pieces pass +0.08 to +0.17 ms over a
    village, +0.63 with a roof filling the screen. Shot at `--put` villages;
    `--put` takes an absolute height as a fifth number, which is how a roof is
    stood on walls in a still.
  Under the plate, round RAFTERS run up the slope on the 1 m lattice in the
  TIMBER scan (Wood059): a roof type gets a SECOND scan row straight after its
  own (`scan_detail`) and the shader reads row + 1. A pole is round, so its uv
  is two planar projections about its axis (`Vertex::tan`) rather than a wrap
  with a seam.
- **A CAMPFIRE IS A PIECE YOU BUILD** (2026-12-05), needing no bench --
  a first night's fire comes before a workbench -- and since 2026-12-12
  costing **4 stone and 4 wood**, the wood being its first fuel.
  **IT BURNS A WOOD A GAME DAY** (pieces.json `fuel`: item, start 4, max
  10, per_day 1): `Placed::burns_until` is the game time it runs out, so
  nothing ticks -- the clock running on, or jumping, is the fire burning
  down. `Structures::tick_fuel` keeps each fire's `out` current and bumps a
  FUEL generation of its own (a fire going out is not a placement: the
  navmesh and the bodies need not hear of it), which `build_lights_frame`
  watches beside the structures' generation, so an out fire's light, and
  with it its sparks, flames and smoke, goes. Out, it stays as a cold ring:
  the build draw marks it in `emit.x` (a campfire draws through its own
  branch, which never read emit) and the logs go to charcoal, the bed to
  ash, no embers. **E on it feeds it** one of its fuel item, up to the max
  (`[E] Add wood   Campfire -- burning, 3.4 of 10 wood left`), and relights
  it. Saved as BUILD002 (burns_until after `grounded`; 001 loads, its
  fires lit from when they were placed). **Taken down -- by the hammer or
  destroyed -- it returns its stones and only what is UNBURNT of its wood**
  (`returned_count`): decision 12's "in full" is about the piece, and the
  wood was fuel. `--survival-test` B4 is the guard -- 4 to start, out at 4
  days with its light gone, E relighting it, 10 at most, the save, the
  refund -- with stills `build/campfire_lit.bmp` and `campfire_out.bmp`. `shape.kind: campfire` is the first kind that is not a box to the
  EYE: the lightmap's six faces, the hull, the snaps and the GI box are
  still its 1.1 x 0.44 x 1.1 m box, and what is drawn is `draw_verts` -- a
  ring of eleven lumpy stones, five logs in a teepee and an ember bed,
  built procedurally from the same numbers (`build_campfire`), each vertex
  carrying a `mat` (stone, log, embers) the pixel shader shades by, with
  the interpolated normal, and reading the surface cache through the box
  face it most faces. Its light is the V key's campfire (1500 lm, 30 m)
  0.62 m up -- at 0.5 the log tips were 6 cm from it and clipped white --
  so `spark_frame` and the new `flame_frame` throw off it with nothing said
  in the row. `occludes_light: false`: an open ring of stones is not a wall.
  `--build-test` 28g; `--shot ... --put campfire x z --burn --time 23` is
  the picture.
- **BOTH FACES OF A WALL ARE PLANKED THE SAME WAY UP, AND THE INSIDE
  GREW TWO RAILS** (2026-12-05, a player: *"the texture for one side of
  the walls runs horizontal and the other vertical"*). It was deliberate
  and it was still wrong: the outside was CLAPBOARD (boards across) and
  the inside sheathing (boards up), which is how the two faces were told
  apart -- and from a corner that reads as one wall boarded two ways.
  Both run UP now, in `grain_look` and in the scan's uv (`build_scan`),
  and what says which side you are on is GEOMETRY: two BRACES laid
  across the inside, near the foot and near the head, 45 mm proud.
  - **THE HEIGHT IS AN INSET FROM EACH END, NOT A SHARE OF THE WALL**,
    which is the whole of why a run of mixed pieces reads as ONE rail:
    every wall stands on the same whole-metre lattice, so a 1 m panel's
    lower rail and a 2 m wall's are both 145 mm above the floor. It is
    the studs' own argument -- half a metre apart ANCHORED AT x = 0, so
    a stud lands on each edge whatever the piece is -- on its side.
  - **DRAWN ONLY** (`draw_verts`, the campfire's and the thatch's own
    mechanism): the hull, the lightmap's six faces, the snap lattice and
    the GI box all stay the box, so a 45 mm fillet cannot move a join,
    trip a player or change what a room keeps of the sky. A rail's `mat`
    is NEGATIVE (`kMatBrace`), where the campfire's and the thatch's are
    positive: it keeps the ordinary grain and scan path -- a rail is
    wood like the wall under it -- while taking its grain ALONG itself
    and leaving the sheathing's painted studs off it.
  - **A rail is lit by the face it is LAID ON**, not by the face each of
    its own quads points at: by their own normals its top and bottom
    would take the wall's 12 cm rims, which are the squeezed gaps under
    the floor above and against the deck below.
  - Derived like `occludes`: every wall with room for two rails has
    them, `"brace": false` on the row is the override, and the mushroom
    LAMP takes it -- a panel of glowing caps is a wall in its shape
    alone and wants no joinery on it.
- **AND THE WINDOW'S HOLE HAD BEEN DRAWN AT THE FLOOR SINCE PHASE 4**,
  found while standing in front of one. A wall's model origin is at its
  FOOT, so the shader's `local.y` runs 0 to h, and `in_opening` tested
  `abs(local.y)` -- which centres the hole on y = 0: the window was a
  0.7 x 0.5 m letterbox slot at the bottom of the wall, half of it below
  the ground, while the GI took its jambs, sill and lintel from `gi_c`
  and had the same hole correctly a metre up. **Nothing in the layer
  compares the two**, so every number phase 4 reported -- 211x the
  sealed room, 1% of a doorway, four boxes, 35% of the face -- came off
  the GI's side and was right while the picture was not. The opening's
  middle rides in `look` now beside its width and height, in QUARTER
  METRES: three bits, which is all that word has left under 2^24, so the
  loader REFUSES a wall with an opening that is not a whole or half
  metre tall rather than rounding it.
- **`--build-test` 31 is the guard.** 31a: the rails are in the DRAWN
  mesh and nowhere else -- the box, its hull, its six faces and its
  lattice are a plain wall's -- and the lamp has none. 31b: a 1 m
  panel's rail and a 2 m wall's are at the same height, which is what a
  tidy-up into a share of the height would quietly break. 31c: the hole
  is measured IN THE PICTURE, because that is the only place the draw
  and the GI can be compared at all -- one camera level with the wall's
  middle, the same wall with the hole and solid, and the pixels that
  differ ARE the hole. Their mean row is 1.3% of a frame off the
  camera's own level, against **30% with the old line put back**. The
  clouds and the ambient field are held off for it: two captures of that
  view differed on 96,733 pixels with them left on, which is more than
  the hole is worth, and `--particle-burst` holds layer C off for the
  same reason.
- **Measured**: every `--leak-test` verdict holds and the sealed hut is
  DARKER -- **16,653x** against 10,480x, the rails overlapping at the
  corners and plugging what leaked there; a window's room 0.461 nits
  (252.8x the sealed room, still 1% of a doorway), the lamp 140.6x, the
  hall 1,404.7x from its middle and 4,465.3x from one end, with a storey
  8,060.7x; `--build-test`, `--craft-test`, `--combat-test` and `--fell`
  0 failures. Cost: 24 triangles a wall, and standing in the test hut
  4.420 ms told against 4.191 not told, which is phase 5d's 4.400 /
  4.167.
- **A STAIR IS A ROOF YOU WALK ON** (2026-12-05), and it is THREE SHAPES
  from one set of numbers -- which is this layer's own answer to "simple
  for the light, detailed for the eye", written out for the first time:
  - the **PLATE** is a roof's own pitched slab (`d.verts`, six quads), so
    it is the lightmap's six faces, the GI's oriented box and the snap
    lattice, and nearly all of it is the roof's existing code;
  - the **STEPS** are a box per step over that plate (`d.collide_verts`,
    new beside `draw_verts`), and that is what PHYSICS and the NAVMESH
    get;
  - the **JOINERY** is what is drawn: treads with a 3 cm nosing, risers
    set back under it, and a carriage board down each side.
  `shape.step_rise` is the riser height a row asks for and the count is
  the climb over it, rounded -- so the going and the rise come out of the
  piece's size as everything else here does. Two rows: **2 x 2 x 1** (five
  steps of 0.20 x 0.40, 26.6 degrees) and **2 x 2 x 2** (eight of 0.25,
  45 degrees -- a storey in one module, and steep with it).
- **THE STEPS AND NOT A RAMP, and both walkers say so.** The obvious
  simplification is to collide the plate and let the drawn steps float
  over it; what settles it is that a plane can only be within half a riser
  of a staircase (10-12 cm here, sinking a shin into every tread or
  hovering over it), while **both** of this engine's walkers are built for
  real steps: Jolt's `CharacterVirtual::ExtendedUpdate` has
  `mWalkStairsStepUp` at 0.4 m and sticks to the floor coming down, and
  Recast has `rcFilterLowHangingWalkableObstacles` for exactly this. And a
  45 degree ramp would have been refused outright --
  `rcMarkWalkableTriangles` is called at 45 for the pieces and tests
  `norm.y > cos(45)` STRICTLY -- where raising that limit hands every 45
  degree ROOF to the navmesh along with it. A tread is flat and none of
  that arises.
- **BUT THE NAVMESH'S OWN CEILING IS 26.57 DEGREES, and that is a fact
  about the navmesh rather than about stairs.** `rcFilterLedgeSpans` calls
  a span a ledge when its walkable NEIGHBOURS' heights span more than one
  climb, and on any flight the two neighbours along the slope sit one cell
  up and one cell down -- so the rule is 2 x (the rise over a 0.5 m cell)
  <= the 0.5 m climb, which is atan(0.5). **The 2 x 2 x 1 stair is 26.57
  degrees exactly and paths; the 2 x 2 x 2 does not, at any slope angle.**
  The player walks up both (Jolt has no such rule): `--build-test` 32c
  takes their feet up **1.96 m of the 2 m climb** in five seconds and 0.86
  of the shallow one's metre. Creatures need an OFF-MESH CONNECTION for
  the steep one, which is what Detour has them for and which nothing here
  reads yet (gaps.md); the alternatives are an agent that can climb a
  whole metre everywhere, or a 0.5 m cell size that is the edit lattice.
- **IT BLOCKS LIGHT LIKE A WALL, and the PLATE is what blocks it.** The
  risers are closed, so there is no gap to argue a window's one bit over;
  `occludes_light` is the wood material's and the GI section is the
  plate's largest face (5.7 m2 on the steep one), so `occludes` derives
  true with nothing in the row. Because the GI box is the plate and not
  the wedge, a stair blocks ALONG its slope and leaves the space UNDER it
  open to light -- which is what a stairwell wants and what a bounding box
  could never say.
- **Its lattice is the ROOF'S: laid out in PLAN and lifted onto the
  plate**, so the foot lands on the floor it stands on and the head on the
  floor it arrives at with nothing in the data saying either. A lattice up
  the SLOPE could not: 2 m over 2 m is 2.83 m of going and never a whole
  number of metres.
- **A CLOSED STRINGER WAS BUILT FIRST**, its top edge on the nosing line,
  covering the step ends -- which is what a joiner does and what a stair in
  a house looks like. From the side the whole piece then reads as **a plain
  sloping board with no stair in it at all**. The carriage board is open:
  its top edge is the plate's own surface, so every step is in the
  silhouette from any angle. Nothing stands above the walking surface
  either way, so the hull owes the sides nothing.
- **The packed `look` word carries a stair's PITCH where a wall's opening
  goes** (build_renderer.cpp): what those three fields really hold is what
  the shader needs to know about the SHAPE beyond its kind, and no piece
  needs both. A stringer's grain has to run up the slope, which is a
  direction nothing else in the draw knows. `in_opening` takes the KIND
  now, or a stair would be drawn with a hole through every step of it.
- **Guards**: `--build-test` 32 -- the plate is still six quads and six
  faces, the hull is the plate plus a box a step with **every top within
  0.0000 m of its own tread**, the lattice is nine points with three at
  the foot's level and three at the head's, and **the player walks up
  both**; `--nav-report` H2 -- the shallow stair's top tread is on the
  mesh and a path to it from the ground is complete (4.4 m), with the
  steep one REPORTED rather than asserted, because the day the agent's
  climb or the cell size changes is the day that line is worth reading.
  `--build-test`, `--craft-test`, `--leak-test`, `--combat-test` and
  `--fell` 0 failures; the nav report's own 49 tiles and 97.8% coverage
  unmoved.
- **GABLES, RIDGE CAPS AND ROOF CORNERS** (2026-12-06): the pieces a roof
  needs to close an end, a gap and a corner, for both slopes. **A GABLE**
  (`kind: gable`; 2x2, 2x1, 1x1, 1x0.5) is a right triangle w across and
  h up, low at -x, with a TIMBER along its sloping top (drawn only, like a
  wall's rails); both faces are the same boards, so the half turn that
  makes the second of a pair shows nothing. **A RIDGE CAP** (`roof_cap`,
  w along the ridge, h across it, `rise` to its peak) is two short plates
  meeting at a peak with a roll of straw on the seam: where two runs stop
  a module short of each other its eaves land on their ridges and it
  carries their pitch on up -- the small gables close its ends. **A HIP
  and a VALLEY** (`roof_ocorner`, `roof_icorner`, square) are two
  triangular planes meeting on the diagonal, `r min(u, v)` and
  `r max(u, v)`: a hip's eaves are its -x and -z edges and its apex is at
  +x +z, a valley is low only at -x -z, and each continues a straight run
  on the two edges a run meets -- one as it comes, one turned a quarter
  round. The thatch is laid by ONE function for every one of them
  (`lay_thatch`: a slope's own frame and a CLIP that is the diagonal on a
  corner), and a straight roof's is unchanged.
  - **THE LIGHT SEES PARTS, NOT A BOX** (`PieceDef::gi_parts`, piece_table.h's
    `GiPart`): oriented boxes, each with its own yaw and pitch inside the
    piece, so a part carries its own slab-to-face map in the surface cache
    (`Type::packed_parts`) and `Structures::kMaxParts` is 8. A cap is two
    plates EXACTLY; a gable eight strips cut at their middle (exact area,
    a sliver of h / 16 under the top edge, inside the roof plate there); a
    corner four CONSERVATIVE strips a triangle, 25% proud and never holed.
    A staircase is either holed or proud: a hole under a roof is sky in
    the room, so the corners stand proud. A cut at the middle was the
    first thing tried and `--build-test` 33d goes red on it (15 of 1,681
    points of the hip's plate in no part).
  - **THEIR LIGHTMAP IS FOUR OR FIVE PARALLELOGRAMS**, not six faces of a
    box: a triangle is the parallelogram on its legs, the trace takes a
    texel's point as o + u s + w t, and a drawn triangle projects onto its
    own face exactly. The half past the hypotenuse is texels nobody reads.
    So `verts` is ONLY the lightmap's faces for these kinds; what is drawn
    is `draw_verts` and what collides is `collide_verts`, as a stair's is.
  - **THE DRAW'S `look` IS NOT THE KIND.** Three bits hold it; a cap and
    both corners are roofs to the eye (the roof branch now finds each
    face's own way up the slope from its normal, `slope_up`, which is
    identical for a plain roof), and a gable is look 7 with its run and
    rise in the fields a stair's pitch uses.
  - **THREE THINGS IT FOUND, all fixed.** A RIDGE ROLL had a black wedge
    down its whole length: an 8-sided tube's smooth normals swing 22
    degrees across a facet and the pixel shader FLIPPED any normal facing
    away from the eye, so the flip ran down each facet's diagonal. The
    draw culls back faces, so a front face's normal is BENT to the
    silhouette now (`face_eye`) and only the two-winding fringe card is
    turned round -- which also helps every rafter and the campfire's
    stones and logs. Then a dark BAND under the roll: thatch took its
    surface-cache light from the face its normal points at, and a roll's
    underside picked the plate's UNDERSIDE -- the attic. All thatch reads a
    top face now, and every RAFTER an underside (its top half had been
    reading the daylit top). A `small` in a test was the Windows macro.
  - **The rafters' pale look was NOT their albedo** (fixed 2026-12-06,
    a player's screenshot of a hip room at dawn): `--post-debug 7` had
    them bright in the AMBIENT target beside a dark plate. Two lookups.
    A rafter's SIDE, bent down from its own normal, asked for
    (+-1, -1, 0), which the plate's +-x RIM meets at 1.0 and its pitched
    underside at 0.71 -- so the sides of every rafter read the plate's
    outer edge, which sees the sky. A rafter now takes the down-facing
    face most square to its own axis (`Vertex::tan`). And on a hip or a
    valley a lightmap face is the parallelogram on a triangle's legs,
    whose half past the diagonal is traced in open air: a rafter ending
    at the hip line read it as a bright band. A vertex projected there is
    pulled back a texel and a half inside (`PieceDef::lm_triangles`).
  - **What it is NOT**: the room's mist shows sun shafts under any
    thatched roof, on the shipping roofs alone, by control (gaps.md).
  - `--build-test` 33 is the guard: a corner's edges land on a straight
    run's three points each way, a cap's eaves on both ridges at the run's
    own pitch, a gable's top on a roof's edge (and a small one's on half a
    cap's end); no point of any true plate in no part; closed solids of
    their exact volume; every roof part's plate face a face of the
    lightmap. 22 and 25a learned that a piece of parts is asked of its
    parts. `--put` stills of a gabled roof with a cap, a hip roof and an L
    with a valley, at both slopes, are how it was looked at.
    `--build-test`, `--craft-test` 0 failures; every `--leak-test`
    verdict unchanged to the digit.
- **THE WORKBENCH AND THE BED ARE MODELLED** (2027-01-01, not yet played;
  `engine/build/furniture.{h,cpp}`, kinds `bench` and `bed`): split logs,
  poles in their bark, lashings, straw, a hide, a blanket, the bench's tools.
  The BOX everything is derived from is what it was, so saves and placement
  are too; what is drawn goes a little over it. A vertex's `mat` is 30 to 37
  (`furniture_look`, build.hlsl), 30 to 35 being the row's own six `scans`
  roles in order (straw, cloth, bark, rope, timber, hide), every slot always
  filled. A new piece of furniture is a builder there, on the same `Maker`.
  The bench is `occludes_light: false` now: it is open underneath.
  **Round things take the surface cache from ONE face, the top** (bench, bed,
  campfire, spit, rack): by their own normals a triangle's points chose two,
  and its coordinate crossed the atlas between them -- black and white stripes
  down every leg, in a room only. Judge a new piece INDOORS. `--build-test`
  28h, 28i.
- **Not done**: see gaps.md -- a 4 m hut with ONE course of wall and a
  roof on it has no navmesh inside it at all (2 m of wall less the roof
  plate's drop and the floor is 1.83 m of headroom against an agent
  1.8 m tall, which Recast quantises up to 2.0); NO PIECE HAS A WINDOW,
  so a sealed shed is the darkest thing a player can build and
  `occludes_light` has no row that sets it (ADR-011 phase 5); the
  occluder tag drops the post and the beam and nobody has decided
  whether it should (ADR-011 phase 0);
  pieces take no damage (phase 4); nothing is destroyed by a falling
  tree.

### The raft (ADR-023)

`docs/adr-023-raft.md`; `engine/build/raft.{h,cpp}` (`Rafts`), the `raft` row
in pieces.json (its `vessel` block holds every number) and recipes.json, the
glue in main.cpp's "The raft". `--raft-test` is the guard (59 checks, seed 0).

- **A piece TYPE and a VESSEL.** The menu, the recipe, the ghost
  (`placement: "water"`, `Placement::solve_water`: sea level, 0.5 m of EDITED
  water under the hull, a workbench in reach) and the draw are the build
  layer's; once launched it belongs to `Rafts`, never to `Structures`, whose
  cell, collider, BVH, surface cache and navmesh assume a piece never moves.
  It draws as `BuildRenderer` EXTRAS at its own pose with no cache. The
  loader derives `raft@1..3` to draw the sail reefed, half and full; its six
  lightmap faces, its GI box and its snap point are TOKENS (it is never
  placed), and `lo`/`hi` -- what the draw culls on -- are the whole raft.
- **Its physics is its own** (the hull's Jolt body is only kinematic):
  PILOTED SHE GOES WHERE SHE POINTS (a keel: her way is turned with her bow);
  her SPEED is the vessel's SPEED MAP (below) and her forces only say how
  she gets there; the sail as a WING braced against the APPARENT wind
  (`Rafts::sail_trim`: lift to `lift_max` at `stall_deg`, drag to `drag_flat`,
  the yard no closer than `brace_deg` to the centreline) now only braces the
  yard and fills the cloth; plus windage (when the sail is not driving),
  the oars and drag, in substeps of 1/60 s;
  heave, pitch and roll are springs to the plane fitted to `ww_sea_at` at
  five points, the tilt CLAMPED (that is "never capsizes"). The wind is the
  weather's mean times `wind_gust_at` there. An EMPTY raft holds its place
  and only bobs. The RIG is drawn apart from the hull, BRACED round the mast
  by the trim (windward yardarm forward) and its sail FILLED by the wind
  (`id@hull`, `id@s<level>b<fill>`).
- **Its scans**: Wood059 on the dressed timber, Bark012 on the logs (tiled
  1.8x finer), Leather030 on the sail and Rope001 on the rope -- the last two
  CC0 ambientCG sets added for it -- each tinted by the raft row's `scans`
  block. Piece types with the same scans and tints SHARE a scan row (the
  raft's 21 types take one pair of the table's 64). **It is textured by
  EXPLICIT UVs** (`PieceDef::Vertex::uv`, written by the mesh builders;
  `uv_scan` in build.hlsl), never the placed pieces' projection, which is
  offset by where a piece stands and so swam on a thing that bobs.
- **LAUNCHED, SHE FALLS IN** (2027-01-01, not yet played; `Rafts::drop`, a vessel's `drop_m`, her keel's height
  over the water, 1 m; 0 sets her down on it): free fall, then four lively seconds on her springs. What it throws up
  is `launch_plunge` and `launch_splash_frame` (main.cpp): spray all round her and four rings, one a bob. Only
  `Host::launch` drops one (`add` alone floats her: saves, tests). Each machine drops her for itself
  (`VesselState::launching`, told for a second, so whoever joins later sees none).
  `BIOMES_SHIP_BOW_ONLY=launch` with `--ship-test` is section J alone, stills `build/launch_*.bmp`.
- **Ramming**: 13 hull-bottom points against the edited field under the
  fitted water; a step that closes on land is undone, and the closing speed
  past `ram_safe_ms` is `ram_damage` a m/s. Paddled onto a beach it grounds
  for free.
- **The passenger is HELD** (`PhysicsWorld::set_character_held`): at the seat,
  dry, no medium, crouched facing the bow. E steps off onto the nearest
  ground within `leave_m` of the hull that is over the water AND the beach's
  run-up, else over the side. A creature below the deck whose reach takes in
  the hull hits the hull, not the passenger; a death leaves the raft; at zero
  health it sinks over `sink_s` and the passenger swims with everything.
- **Saved** in the world's `rafts.txt` (RAFT001, types by id, the passenger's
  raft), F12-reloaded by id. The hammer's middle click takes one back in full.
- **THE SAILING GAUGE** (reworked 2026-12-22, not yet played; `engine.raft()`,
  map.lua `update_wind`): bow up, and a DIAL THAT TURNS WITH THE WIND, each
  point of its ring a HEADING she could steer -- bright and thick where she is
  fastest, dark red in the no-go zone round the wind's arrow -- so steering
  brings the bright part under the notch. Stretched between her own slowest and
  fastest heading, so it reads alike for any vessel; the true share is in the
  words. The vessel in the middle is her row's `gauge_icon` (map.json
  `vessel_*`) at her own proportions, the yard over it braced as drawn. It had
  been a ring fixed to the hull, and lopsided: `sail_target` did not fold an
  angle past 180, so the port side read dead. **"In irons" and the yard's trim
  go by the TRUE wind while the sail is set**, as the speed map does: by the
  apparent wind a holkas making 5.8 m/s in light air was in irons on every
  heading.
- **STEERED BY ANOTHER MACHINE, she takes no sudden change of speed** (2027-01-01; `Rafts::put_at`, 20 m/s a second;
  the rest is `owed`). The host's game standing still for a tenth of a second had her stop dead under a
  guest, then make it all up in one frame. `server --self-test vessels` freezes the host for 0.2 s. What had
  stopped it was the sailing gauge, laid out and painted on the frame somebody took a tiller: `rehearse`
  (map.lua) shows it once behind the loading screen, and small UI geometry shares pages
  (`RenderD3D12::take_slot`) in place of a D3D12 resource each, which was a third of a millisecond apiece.
  `--join-test` writes her frame by frame to `join_test/<n>/sail_guest.txt` and `sail_host.txt`.
- **The second and third passes** (after play): a player standing on a moving raft
  CARRIED by it (`character_ground_body`, `carry_character`); the hull a Jolt KINEMATIC box
  (`add_kinematic_box`, `raft_bodies`) to stand on and SHOVE (`push_n`,
  `moored_tau_s`, `ground_friction` when aground); the paddle half as fast
  again; leaving puts the body down at the water's SURFACE, never under it;
  Space stands up on the deck. **STARBOARD IS MODEL -X** (the view is
  right-handed). `--shot ... --put raft x z yaw --raft-board [rung] --ui
  "map.update(true)"` photographs the panel.
- **THE SPEED MAP** (2026-12-21; `Rafts::sail_target`, `resistance`;
  supersedes the HULL SPEED cap of 2026-12-20). The speeds are DESIGNED, not
  solved: a sail's real push goes as the wind squared, so in light air the
  oars beat it, and no tuning of forces made a sail always worth setting. A
  vessel's row names `sail_min_speed` (full sail, best point of sail, the
  weather's lightest air `wind_min`) and `sail_max_speed` (a full gale,
  `wind_max`), rising as the wind's share of that range ^ `wind_curve` (0.5:
  a breeze is worth most of a gale); the POINT OF SAIL scales it by the TRUE
  wind's angle off the bow -- nothing inside `no_go_deg`, `sail_floor` of
  the best at that edge, the best at `best_deg`, `run_share` of the way up
  from the floor dead before the wind; a sail level takes `share_floor` +
  (1 - share_floor) x its share; the oars make `paddle_speed` and
  `paddle_back_speed`. The FORCE is her own resistance at that speed
  (drag_fwd v|v| + drag_lin v + wave_drag), so mass and drag set how fast
  she gathers way and carries it, and the steady speed is the number. The
  loader REFUSES a row whose full sail at the no-go edge in the lightest air
  (sail_min_speed x sail_floor) is slower than its oars: outside the no-go
  zone, a sail always beats paddling. `steady_speed` (the gauge's ring) is
  the map, or the windage drift in the no-go zone. `Rafts::set_wind_range`
  takes the weather's range (`raft_frame`). The force-model keys
  `sail_force`, `paddle_n`, `paddle_back_n` are gone (refused as unknown).
- **WEIGHT ON THE DECK** (2026-12-20): someone standing on it (or the pilot
  at the seat) is a LOAD (`Rafts::load`): the hull floats lower by their
  mass over the waterplane and leans by its moment over the waterplane's
  second moments -- 1.2 cm and 1.4 degrees for 70 kg at the rail. LANDING
  on it (`Rafts::kick`, from `raft_frame`: the feet falling, the deck new
  under them) puts the fall's momentum into the hull, which heaves and
  pitches and rolls about its middle and comes back on its springs (a 2 m
  drop: 5 cm down, 7.7 degrees of rock), and presses a one-off impulse into
  the wake field under the hull -- a ring of ripples. `--raft-test` asserts
  both and the gale polar. Jolt does not move the raft: its box is
  kinematic, and the raft's own springs are its dynamics.
- **The sailing trials take the MEAN wind**: across the gust field's cells a
  40 s run measured the gusts (full sail read slower than half).
- **Measured** (the speed map, `--raft-test`) at 6 m/s, full sail: astern
  2.29, quarter 2.46, beam 2.32, 60 degrees off 2.02, 45 off and dead ahead
  drifting back; reefed / half / full running 1.37 / 1.83 / 2.29; on the beam
  2.53 in 12 and 2.81 in 24; the oars 1.50 and -1.00; a 210 m strait from
  seed 0's spawn crossed in 85 s. `ram_damage` went 40 -> 80 with the slower
  top speed (about the same harm at full tilt). gaps.md has what is open.

### The holkas: a ship on the vessel layer

`pieces.json` `holkas`, shape kind `holkas`; built 2026-12-20, played
2026-12-21. A Greek merchantman of ten metres by three (shape `h` the length
overall, `w` the beam) on the RAFT'S machinery (`engine/build/raft.h`): a
`PieceKind::Raft` to everything that asks "is this a vessel", told apart by
`VesselDef::form` (`VesselForm::Holkas`). Recipe: ONE WOOD at a workbench, a
stand-in for testing (recipes.json's `_temporary`). `--ship-test` is the
guard (31 checks, seed 0); docs/gaps.md has what is open.

- **One description of the hull**, `HolkasLines` (piece_table.h/.cpp): the
  plan at the sheer, the sheer, the keel and the section by station `s`
  (-1 sternpost .. 1 stem) and girth `t` (0 keel .. 1 sheer), every length a
  share of the row's numbers. The mesh, the colliders, the ramming points
  (`vessel_points` in raft.cpp: drawn in to the waterline's breadth and as
  deep as the keel there), the boarding box, the dry hold and the sea's mask
  all read it. **The water shader holds a second copy** (`in_hull`,
  water.hlsl): keep them in step.
- **Modelled** (`build_holkas`, ~36k triangles; the rig apart, as the
  raft's, braced about the mast at `mast_z`): two skins of planking per
  side, the upper strakes painted ochre OUTSIDE only, a keel, a raking stem,
  a sternpost curling up and forward, two wales, a capping rail, beam ends
  through the sides, hold floorboards and half-decks fore and aft, the mast
  with partners, forestay, backstays and shrouds with deadeyes, two quarter
  rudders with blades and tillers, four oars along the rails, a wooden
  anchor with a stock and a coil of rope on the foredeck, ~40 amphorae in two
  rows a side (lathe-turned, with handles) and a painted eye at each bow.
  The rig: a drooping two-spar yard, a linen sail with brails and bands (a
  Greek sail's grid), a bolt rope, halyard, lifts, sheets and braces. New
  helpers: `add_tube_path` (a parallel-transported tube along a path),
  `smooth_path`, `add_bar`, `add_lathe`, `add_amphora`, `add_hull_paint`.
- **Every surface is a CC0 scan by explicit uv** (build.hlsl's `mat > 10.5`
  branch): the hull Planks023A (strakes along the length, v = girth fraction
  times the girth amidships, so they taper to the ends), the deck Planks039,
  the cargo Clay002, the sail Fabric001, with the raft's Wood059 and
  Rope001; paint (15 white, 16 dark, 17 ochre) is laid over the planking
  scan's relief. A ship claims a THIRD scan row (row + 2: its `deck` and
  `cargo` roles; `PieceDef::scan_extra`), all three rows or none.
- **The sea stays out of her hold, two ways**: the water shader discards any
  pixel inside a hull (`Renderer::set_hull_masks`, up to four, nearest the
  camera, from `raft_frame`; `WaterConstants` grew to 1040 bytes and its CB
  is sized from the struct), and keeps its contact foam off her bottom; and
  physics asks `Rafts::in_hold` (`PhysicsWorld::set_dry_fn`), so a body on
  her floorboards in a swell higher than they are is dry, not wading.
- **She is stood IN, not on**: `PieceDef::vessel_boxes` -- the hold floor and
  the half-decks in lengths that follow her narrowing, 24 lengths of
  bulwark up to the sheer round her curve, the cargo's rows and the mast --
  each a kinematic box (`g_raft_body` holds a list per vessel). **A ship's
  boxes are PUT at her pose with no velocity** (`move_kinematic` with dt 0):
  the character is stepped against them before the physics system
  integrates them, so moved by a velocity they lag a frame (6 cm at her
  pace, jamming every corner) and a riser running away at her speed is never
  met, so no step-up onto a deck. A body on her deck is carried with her
  WHOLE pose, pitch and roll included (`raft_frame`). The cargo leaves the
  sides of the mast clear: the gangway beside it was narrower than a body.
- **Measured** (`--ship-test`, the speed map: oars 3.0, full sail 5.0 m/s in
  the lightest air to 9.0 in a full gale): 6 m/s of wind, full sail, 6.15
  m/s on the beam, 6.93 broad reaching, 5.96 running, 4.64 sixty degrees off,
  drifting at forty; reefed 3.67, half 4.92 -- each to the hundredth of
  `steady_speed`; the oars 2.99 / -1.49; full helm 0.24 rad/s. Her drag
  (drag_fwd 160, drag_lin 500, wave_drag 0) is FEEL: ~3 s to settle under
  sail, ~7 s at the oars. In a storm beside a raft she pitches 5.6 and rolls
  8.3 degrees rms against its 6.5 and 10.0 (clamp 16), 0.38 m off the water
  on average (heave 0.7 Hz and tilt 0.5 Hz springs: at 0.45 / 0.32 she was
  0.63 m off it and sat in the crests of a gale). Under way at 3.8 m/s in a 1 m swell a body
  stands up on her stern deck, walks her length past the mast onto the
  foredeck, is held by the bulwark, and is never wet. Stills:
  `build/ship_sailing.bmp`, `ship_storm.bmp`, `ship_deck.bmp`,
  `ship_foredeck.bmp`; `--shot ... --put holkas x z yaw [--raft-board 4]`.
- **Her WAKE is a chain, not the raft's ellipse** (`wake_sources_frame`):
  six sources down her waterline, each as wide as she is at the water there
  and pressing `vessel.wake_pressure` (0.45) x her keel's depth there; the
  aftmost stirs `wake_stir` (0.4) of the white water, the middle lays the
  far wake's track. The raft's one ellipse at the wakes' `hull_pressure`
  (1.6 x her metre of draft) dug a 2.4 m hole under her at 5.4 m/s and threw
  a 0.84 m crest 8 m aft of her middle -- a wall of water under her tail, no
  bow wave -- and her trim, sampled 5 m fore and aft (past her posts), sat on
  it. Now 0.7 m and 0.28 m, a V of diverging waves off her bow and quarters,
  and she samples her trim at 0.8 of her waterline's ends: at 1.4x her hull
  speed she squats bow up 5 degrees, as a heavy hull driven that hard does.
  **Remeasured at the speed map's speeds** (`--ship-test` H, a sweep: the
  oars, light air, a breeze, 16 m/s on the quarter, a full gale, and the
  raft in a gale): the crest astern holds at 0.15 m at the oars and ~0.3 m
  from 5.8 to 9.0 m/s (at 9 m/s her transverse wave is ~52 m long: faster
  makes it longer, not taller), the trough under her 0.63-0.73 m, so
  `wake_pressure` stays 0.45. What did NOT hold was her TRIM: her own fit
  read her own wave field and she rode 5.6 degrees bow up; a vessel now rides
  `wake_ride` of the wakes (`Rafts::set_wake`; the holkas 0.4, a raft 1 --
  unchanged), and she trims 3.6 at most up to a breeze. `BIOMES_SHIP_WAKE_ONLY=1`
  runs that section alone; stills `build/ship_wake_breeze.bmp`,
  `ship_wake_quarter.bmp` (the gale), `raft_wake_gale.bmp`. A raft's wake is
  unchanged (`wake_pressure` absent takes `hull_pressure`; `--wake-test`
  green).
- **The sea stays out of the volume up to 2 m over her rail** (water.hlsl
  `in_hull`, `Rafts::in_hold`'s kHoldOverRail -- in step): in a gale the
  crests running past her had drawn straight over her deck.
- **A/B and reuse**: nothing changes for the raft (`--raft-test` all green);
  ships are piloted, saved (`rafts.txt`), shoved and rammed as rafts are.

### The bow's spray: water thrown when she drives into a wave

`engine/build/bow_spray.{h,cpp}` (`BowSpray`, `g_bow`), `bow_step` / `bow_frame`
in main.cpp, `engine/particles/spray_cards.{h,cpp}`,
`shaders/particles_spray.hlsl`; built 2026-12-21. `--ship-test` section I is the
guard. For every vessel, the raft included.

- **WHEN AND HOW HARD is physical, the look is not.** The forward hull is cut
  into five stretches a side. Each frame, at a POINT OF THE HULL there, `rise`
  is how fast the water climbs it (the wave, her plunge and her way into the
  wave's face in one difference), `impact` the closing speed along the skin's
  own normal (way x the plan's narrowing + rise x the FLARE), and `power` =
  rise x impact is what throws the water. No timer anywhere: a calm throws
  nothing, a bow lifting out throws nothing. Her own wake is left out of the
  water she meets. `Tuning::power_lo` / `power_hi` (1.2, 12) are where a sheet
  begins and is whole. The skin also shoulders the water OUTWARD at her way x
  the narrowing (`BowJet::carry`): without it she sailed over her own spray and
  it showed inside the hull.
- **Three particle rows** (`bow_sheet`, `bow_mist`, `bow_drop`), thrown at a
  RATE while the water climbs, through `Renderer::emit_jet` (`Particles::Jet`: a
  burst along a line, off something moving, at a speed of its own -- those rows'
  speeds are SHARES of it). White water is stirred into the wakes beside her.
- **A sixth draw mode, `spray`** (`PT_MODE_SPRAY`): soft cards of torn water
  lying ALONG THEIR OWN VELOCITY, in the translucent pass's place and on its
  root signature but UNSORTED (white water over white water is the same in any
  order), so the 2,048-entry sort does not cap it. The cards are baked at
  startup (a membrane, ligaments, beads, drops; `BIOMES_SPRAY_DUMP=1` writes
  `build/spray_cards.bmp`), and a card COMES APART: a threshold climbs through
  the baked "how long this water lasts". It writes the reactive mask. Its sky is
  `fill_light`'s, greyed by cloud as the sea's foam is; the raw one drew the
  spray blue under an overcast. Its sun is `Renderer::clouds_sunlit`.
- **`cut: "drop"`** is a cutout speck of WATER: along its flight, no contact
  shadow or AO. Lit as a chip of wood is, drops flew darker than the spray.
- **Measured** (90 s runs): a 6 m/s breeze 6 slams a minute past half strength,
  a storm at 7 m/s 34, lying to in it 0; mean thrown 0.18 / 0.73 / 0.01. Cost at
  4K with a sheet up: +0.95 ms from the helm, +1.9 at worst (standing behind it),
  nothing with none in the air.
- **Knobs**: `vessel.bow_spray` (a row's share; holkas 1, raft 0.6), the tuning
  panel's Water group ("Bow spray"), `--no-bow-spray`.
  `BIOMES_SHIP_BOW_ONLY=measure|look|breeze` runs that section alone, each to
  its own report (`build/ship_test_bow_<part>.txt`) so they can run at once.
- The particles' request buffer is one a frame in flight now (it was one for
  both: the brick staging's gotcha).

### A new vessel: what to set

The holkas is the pattern for the vessels to come -- a small sailboat
between the raft and her, and a longship above her, as fast but bigger.

- **Speeds are the speed map's six numbers** (The raft, "THE SPEED MAP"):
  `paddle_speed`, `sail_min_speed`, `sail_max_speed`, `sail_floor`, and the
  shared shape (`no_go_deg` 50, `best_deg` 115, `run_share` 0.6,
  `wind_curve` 0.5, `share_floor` 0.4). Keep `sail_min_speed x sail_floor
  >= paddle_speed` (the loader refuses otherwise). A first guess: the
  sailboat oars 2.2, sail 3.0-5.5, floor 0.75; the longship oars 3.5 (she is
  rowed), sail 5.0-9.5, floor 0.7.
- **Feel is mass and drag**: the time to settle on a speed is about
  mass / (2 drag_fwd v + drag_lin) at that speed; choose drag_fwd and
  drag_lin for a few seconds under sail and a little longer at the oars;
  leave `wave_drag` 0 unless she should stiffen at speed.
- **Riding the sea**: heave_hz ~0.7 and tilt_hz ~0.5 for a 10 m hull
  (faster for smaller), `max_tilt_deg` her clamp, `wake_ride` the share of
  the wakes she bobs on (shorter hull, nearer 1).
- **Her wake**: `wake_pressure` x draft is her head (0.45 for the holkas:
  a ~0.3 m crest astern at every speed); `wake_stir` her white water. A
  planked hull presses as a chain down her waterline (`wake_sources_frame`).
- **Her gauge**: `gauge_icon`, a plan in map.json's `icons`, bow up, filling its
  square.
- **Her bow**: `bow_spray` 1 to start; how hard she slams comes out of her lines
  (narrowing and flare) and her speed. A new form needs its own stretches in
  `BowSpray::step`.
- **What is HOLKAS-SPECIFIC today**: the lines (`HolkasLines`), the mesh
  (`build_holkas`), the colliders (`build_holkas_boxes`), the ramming points,
  the hold and the sea's mask all read `VesselForm::Holkas`. A new hull is a
  new form with lines of its own, or the holkas's lines generalised to take
  their proportions from the row; the water shader's copy of the lines
  (`in_hull`) must follow.

### Skills (ADR-019)

`docs/adr-019-skills.md`, `engine/player/skills.{h,cpp}`,
`game/data/skills.json`; `--skills-test` (no device) and `--wildlife-test`
W14 are the guards, with a woodcutting check in `--fell`. **Phase 1 is
built, not yet played.**

- **Doing a thing trains it, 0 to 100**, on Valheim's curve in data
  (`curve`: a level L costs 0.5 + 0.5 (L+1)^1.5 XP -- level 10 is 76 XP in
  all, 50 is 3,649, 100 is 20,301); `xp_scale` is the whole pace in one
  number. The value a benefit reads is the level PLUS the share of the way
  to the next, so it improves with every action.
- **The engine never names a skill.** It names ACTIONS (`sprint`, `jump`,
  `sneak`, `swim`, `chop`, `pickup`), bound to skills by skills.json's
  `actions` block, and a tool names its own TYPE and USE in items.json
  (`tool.skill`, `tool.use_skill`; the fist's is `player.fist.skill`). A
  tool naming a skill skills.json has not got refuses the skills
  (`skills_unknown`, the creature drops' rule). Effects are a closed
  vocabulary (`stamina_mult`, `damage_mult`, `noise_db`, `visibility_mult`,
  `radius_m`, `crit_chance`, `crit_mult`, `carry_mult`), `at0` -> `at100`; an effect with
  a `from` level is a PERK, nothing below it.
- **What trains what**: per second sprinting, swimming under way and moving
  crouched (twice as fast with a creature within `sneak_near_m`), per jump
  paid for, per creature a swing strikes (its type AND its use, so a swing
  at the air trains nothing), per piece of wood bitten (woodcutting, never
  axes), per stack picked up by E, caught or by reach.
- **What it buys**: sprint, jump, swim and swing stamina; a type's damage on
  a creature and, from 50, the CRITICAL HIT (5% -> 20% at x2; rolled once a
  swing from `g_swing_count` by `swing_roll`, so a test sets the count);
  woodcutting's damage on wood (fewer swings) and, from 25, a CLEAN BITE (`clean_bite`:
  10% -> 25% of swings do wood double); sneaking's dB and visibility,
  crouched only (`StealthInput::sneak_db` / `sneak_vis`); and pick-up reach.
  A built piece takes the tool's own damage, untouched by skill.
- **PICK-UP REACH** (`drops_reach`, after `drops_catch` in `drops_frame`):
  every drop whose SURFACE is within the radius (0.5 m -> 5 m) of the BODY'S
  surface goes into the bag, whole stacks only, on foot. **It was axis to
  middle at first, and a player walked straight over wood and took
  nothing**: a bundle has a solid collider, so the body's axis stops
  0.54 m from the bundle's at best and a 0.5 m reach measured from the axis
  could never take one. `Drops::within` now subtracts the capsule's radius
  and the drop's own extent (`extent_of`: a heap 0.6 of its half size, a
  branch its half length) -- the same one segment-distance test.
  W14 walks the character into a bundle and asserts it is taken (0.22 s in,
  a hand's breadth before contact). **No flag was needed**: every
  drop is something an action left (felled wood, kill loot, a struck
  sapling's branches, refunds, the spit, a Gift that did not fit), forage is
  another layer, and `Drops::within` leaves out graves, gibs and what is
  fading. A player DROPPING something from the bag would need a flag the day
  that exists.
- **WHAT IS PICKED UP FLIES TO THE PLAYER** (2026-12-23, not yet played;
  `Drops::pull` / `pulls` / `let_fall`, `drops_pulls` in main.cpp): reach, E on
  a drop, the touch catch and a thrown weapon coming back all only SEND it off,
  and it goes into the bag -- message, sound, XP, the hand it left -- when it
  reaches the middle of them. In flight it has no body and the rest of the layer
  does not see it; its path is a share of a FIXED time (items.json `drops.pull_*`,
  0.25-0.55 s) from where it lay to where the player is now, so running from it
  changes nothing. The bag is asked twice: as it sets off, counting what is
  already on its way (`room_past_pulls`), and as it lands -- full by then, it is
  a body again put down just clear of the player and falls. Saved in flight, it
  loads falling. Graves and forage are still instant. **A test that presses E on
  a drop and runs no frames calls `finish_pulls()`.** W14 is the guard. The
  `pickup` sound is a quiet glass tick, for everything that goes into the bag.
- **THE PICK-UP CUE** (`drops_cue_frame`, particles.json `pickup_glint`):
  pale motes rising about a metre off every drop reach would take, so a thing
  lost in the grass or down a hole can be found. A sixth draw mode, `glint`
  (`PT_MODE_GLINT`), in the ADDITIVE pass: it holds its colour (a spark
  cools to red), twinkles on its own phase, is never under 5 px across (and
  dimmed by the stretch, so a far one is a faint point) and is scaled to the
  eye by `fire_glow` AND the last tenth "Fire by day" leaves out, so it
  stands the same distance over middle grey at noon as at midnight. It is
  not a light and lights nothing. The nearest 48 within 40 m of the CAMERA,
  3 motes a second each; `--no-pickup-cue` is the A/B, and `--shot ...
  --drop <item> x z [count]` lays items for a still (run at 1/60 s a tick
  over 3 s -- at 1/15 a rising mote jumps four pixels a frame and TAA throws
  most of it away, and the first day still read as "invisible" for that
  reason alone). **Its rate hash is a real mix** (`swing_roll`): the
  flames' `(id * K) ^ (tick * 40503)` moves the bits it reads by ~158 in
  65536 a frame, so at a 5%-a-frame rate a drop went silent for seconds --
  W14 caught it at 0 motes.
- **Death loses the progress toward every next level, never a level**
  (`Survival::respawn`, so every respawn path pays it). Saved with the
  CHARACTER as `skill <id> <level> <progress>`; an unknown id is dropped.
  F12 re-reads skills.json with the items and reads the levels back by id
  (`Skills::retable`).
- **Seen in** the journal's Skills tab (J): level, a bar to the next, the
  benefits in words, the next perk; a level-up is a journal toast
  (`JournalCat::Skill`, "Axes rose to 50 -- critical hits unlocked").
- **Measured** (W14): the axe on a sheep 18 at axes 0, 22.4 at 49 on a crit
  roll (no crit: the perk is from 50), 27 at 100, 54 at 100 on a crit roll;
  one hit 1 XP each to axes and one-handed; reach at 0 takes a drop at
  0.3 m and leaves one at 3 m, at 100 takes it, a grave never. `--fell`'s
  tree, split and billeted: 14 XP of woodcutting.
- **Not done**: see gaps.md -- `thrown` is trained by nothing (hidden at
  0), no way to set a level for playtesting, every number a guess until
  played, and sneaking 100 makes a crouch walk inaudible to the satyr even
  at a metre (23 dB against its 34), which may be too strong.

### Recipes, crafting and the journal (ADR-009 phase 1)

`docs/adr-009-materials-recipes-construction.md` is the plan for materials,
recipes and construction. **Phases 1 and 2 are built** (the build layer is
"Building", above); phases 3-5 are not.

- **A recipe is a ROW OF DATA** in `game/data/recipes.json`
  (`engine/player/recipes.h`), never a C++ type: id, output (`item` OR
  `piece`), `count`, `cost`, `station` + `station_level`, `category`,
  `hidden`. A BUILD recipe's output is a piece, which is the only
  structural difference between crafting and building -- the cost, the
  station and the discovery rule are identical and share one evaluator
  (`Survival::resolve_craft`).
- **DISCOVERY IS A PROPERTY OF MATERIALS, not of recipes.** The player
  keeps one set -- every item id ever HELD, added to in exactly one place,
  `Survival::give` -- and a recipe is known when every id in its cost is in
  it. **The known list is derived, never stored**, which is the whole point:
  a recipe added to the table next month is known in a save written before
  it existed. `--craft-test` asserts that directly, by loading an old save
  against a table with one more row in it.
  Anything that hands the player an item MUST go through `give`, or its
  recipes are never learned.
- **Announcement is one journal entry per recipe and ONE TOAST for the
  group**: picking up a material that unlocks six things is one thing
  happening, not six. Silent on `new_game` and on `load` -- the recipes are
  known either way, but nobody wants a toast for what they started with.
- **The journal** (`engine/player/journal.h`) is one timestamped log and **a
  toast is a FLAG on an entry**, not a system of its own: `take_toasts()`
  drains what announced itself, and the entry stays in the log. Saved into
  the CHARACTER file as `held` and `log` lines; a reloaded toast never
  re-raises (`Journal::restore`). `take_messages()` keeps its own job, the
  transient HUD line -- a message is gone in three seconds, an entry is
  forever.
- **The UI**: `J` opens the journal (`game/ui/journal.rml`,
  `game/scripts/journal.lua`), filtered by category; the inventory grew a
  **Crafting** column (`game/scripts/craft.lua`) listing only what is known
  and only what is MADE -- a construction piece is in the hammer's build
  menu instead (phase 2) -- each row with its cost, what is in the bag and
  why it cannot be made; toasts stack under the clock. New in script_api: `engine.recipes()`,
  `engine.craft(id)`, `engine.journal(count)`, `engine.toasts()`, and
  `engine.player().hand`.
  **`J` used to toggle contact shadows**; that is in the tuning panel
  ("Contact shadows") and the key still works when the UI is absent.
- **DIGGING IS A TOOL, not a mouse button** (ADR-009 decision 13). Right
  mouse is the hammer's build menu, so the dig moved onto an equippable
  `jackhammer` -- a testing item, granted by `start` and in no recipe.
  Equipped: **left click digs, right click FILLS**, `,` `.` size it.
  Right mouse reaches it only because the script hands it back: with the
  hammer out it is the build menu, and `game.on_key("rmb")` returns false
  for every other tool. The
  fill was implemented in `edit_sphere` from the beginning ("min(old,
  d - r) for a dig, the reverse for a fill") and nothing had ever called
  it; `dig_aimed` takes a `fill` flag and centres on the nearest AIR
  lattice point just short of the surface instead of the nearest rock one.
  Every `--dig-*` mode calls `dig_aimed` directly and is untouched. With no
  item table loaded right mouse keeps the old binding, so a broken
  items.json does not take the debug dig with it.
- `--craft-test` (`build/craft_test.txt`, exit code = failures) is the
  guard, in two parts: **A**, the rules on tables it writes itself, so
  retuning recipes.json moves nothing there -- the loader's seven refusals,
  discovery, the group toast, a hidden recipe never announced, a craft
  spending exactly its cost, a refused craft spending nothing, the station
  gate both ways, a piece refused as "built, not crafted", the save's round
  trip, and the retroactive unlock; and **B**, the shipping tables, which
  is the only thing that catches a typo in the data everybody plays.
  Stills: `build/craft_ui.bmp` and `craft_journal.bmp`
  (`--shot ... --give wood 20 --ui "inventory.open()"`); the build menu
  is `--give wood 30 --give hammer --ui "...use_slot the hammer...
  build.open()"`, and its tiles are all grey until a bench stands,
  which is correct and is what a fresh player sees.
- **Not done**: crafting is instant (no progress bar), there is no repair,
  and nothing is made from leather yet (clothes, straps).

### Creatures and stealth (ADR-007)

`docs/adr-007-creatures-perception-navigation.md` is the plan: 64 m zones
that spawn, simulate and FREEZE their creatures (saved, so leaving does not
shake a chase), per-zone spawn rules with an area cap, perception by sound
and sight, Recast/Detour navmeshes built from the field, simulation by
distance, behaviour in Lua. Data in `game/data/creatures.json` (to come)
and items.json's `stealth` block; never in the golden hash. **Phases 1
(the player's side) and 2 (zones, spawning, freezing, saving, drawing) are
built, and phases 3 (the navmesh), 4 (movement) and 5 (perception and
behaviour scripts): every phase of the ADR.**

- **Crouch**: Left Ctrl toggles it on land unless jogging or sprinting (ADR-032: a dodge) (in the water Ctrl still dives
  while held; Right Ctrl does nothing); 1.4 m/s (`stealth.crouch_speed`),
  no sprint -- Shift, a jump or swimming stands the player up. The
  animator blends `Crouch_Idle_Loop` to `Crouch_Fwd_Loop` by speed on the
  crouch's own phase (`LocomotionInput::crouch`). **The capsule is
  1.20 m crouched** (`PhysicsWorld::set_character_crouched`, Jolt's
  `SetShape`, feet where they were): going down always succeeds, standing
  back up only where the whole 1.70 m body fits -- under a beam the player
  stays down whatever the key says, and `step_window_physics` makes
  `g_crouch` whatever physics granted, so the slow walk and the crouch
  animation follow the body. The camera's pivot and the first-person eye
  come down 0.5 m with it, eased. `--build-test` 14d: a beam 1.35 m over a
  deck stops a standing body, passes a crouched one, refuses to let it
  stand up beneath it and lets it once clear.
- **Sound** (`engine/player/stealth.h`): a source level in dB at 1 m --
  silent standing, crouch walk 35, walk 50, jog 60, sprint 70 (by speed,
  walk 1.4 m/s, jog 5, sprint 8), swimming 55, treading water 40, +4
  wading, nothing in the air -- and decaying spikes (30 dB/s): jump 62,
  landing 64 + 2 a metre fallen, the axe 82, a dig 78. A creature hears
  it within its `hear_range` where L - 20 log10(d) reaches its threshold
  (`engine/mobs/perception.h`): the satyr's 20 m and 34 dB hear a jog to
  20 m, a walk to 6.3, a crouch walk to 1.1.
- **Sight**: visibility by posture and speed (crouched still 0.35, moving
  0.5; standing 0.7, walk 0.85, jog 0.95, sprint 1; swimming 0.5) x the
  LIGHT on the player through a log curve (0.05 lx the floor 0.1, 400 lx
  full; moonlight 0.15, dusk 0.59, a carried torch at night 0.79), scaled
  by a creature's `dark_gain` for night vision, x its view range, inside
  its cone (the TOTAL width), with a clear ray.
- **The light on the player** is `Renderer::illuminance_at` (chest height,
  every frame): the key light's beam if a physics ray to it is clear,
  times the cloud cover's MEAN sunlit share (not the shadow map at the
  player); pi x the sky's mean radiance x the camera's open sky x
  `storm_dim`; every placed light in clear view and the carried torch.
  Crowns do not shade it (they are not colliders).
- **Grass hides** (2026-12-13). `FoliageRenderer::grass_at` is the bake's
  own rules for the player's 1 m cell, on the CPU, as an EXPECTATION: the
  blended `ground` table, the grass and canopy patch noises, the tufts,
  slope, shore and rivers -- a mean blade height (the per-blade boost's
  1.25 included) and a density. `Renderer::grass_at` zeroes it where
  nothing grows under the FEET: more than 0.5 m off the generated ground
  (a deck, a pit, a ledge, the water), an edit reaching the surface, a
  piece standing on it -- whatever the render toggle says. `Stealth::cover`
  is then `grass_hide_max` (0.85) x the share of the visible body under the
  blade (crouched 1.0 m, standing 1.7) x how full the sward is (full at
  0.7), and `grass_moving` (0.7) of that on the move; nothing swimming or
  in the air. A creature sees through it by `perception::grass_cover`:
  none of it within `grass_near_m` (3), all of it from `grass_full_m` (8),
  and none from a line looking down steeper than ~20-40 degrees (a slope
  above). All in items.json's `stealth` block. A crouched player treads a
  narrower, gentler patch into the trample map (0.35 m at 0.45 of the lean)
  so they are not drawn in a clearing of their own. `--satyr-test` 8: in a
  0.62 m sward 12 m from a satyr, crouched and still, the grass hides 48%
  and it never sees them; the same spot with the grass left out of the
  input, standing up (28%), and a satyr 2.5 m off all see them.
- **The HUD** shows it bottom right while walking (brighter crouched): the
  level in dB and the share seen in full light, as two bars
  (`engine.player()` has `crouching`, `noise_db`, `visibility` -- with the
  grass in it, as a creature out across the sward sees -- `light`, `lux`).
- `--survival-test` section A2 checks the gaits, spikes and decay, the
  hearing distances, the visibility table, the light curve, the cone and
  the sight ranges against the satyr's numbers, on the default tuning (so
  retuning items.json moves nothing there).
- **Zones** (`engine/mobs/creatures.h`): 64 m, the forage and rock tiles'
  grid. A zone whose centre is within `zones.active_m` (128 m) of the
  player wakes -- 11 at the spawn -- and freezes past `release_m` (160 m,
  hysteresis). Freezing takes every creature standing in it out of the
  live list as it is, with its rules' remaining waits; its clock stands
  still while frozen, and thawing puts back exactly what was there. A
  creature that walks into a sleeping zone freezes with that zone.
- **Spawning**: per awake zone and rule, an attempt every `interval_h` game
  hours (each zone's first somewhere in its first interval), at most one
  per call (a clock jump fires no burst), with `chance`, under
  `max_per_zone` and `max_active`, within `hours`. A point: up to 12
  random spots in the zone, on dry ground under a 0.6 slope (the 2.5D
  generated height), out of channels and cave mouths, not on a prop where
  physics has them, where the rule's biome weighs `min_weight`, 20 m from
  the player and `min_same_m` from its own kind, and NOT visible -- outside
  the view widened by 10 degrees, or both rays from the eye (to feet and
  head) blocked (`player_could_see`). Rolls hash the field id, the zone,
  the rule and the zone's attempt count. Measured at the spawn
  (`--mob-test`): the area cap (4) is reached in ~1.5 game hours (~2 real
  minutes), every satyr 61-94 m off, out of view.
- **Saving**: F6 / F9 write and read `mobs.bin` in the world's folder
  (live creatures written into their zones as frozen; kinds by id, so the
  table may change under a save; another world's save is refused).
- **Drawing**: the character renderer draws up to 31 creatures (nearest
  first, `zones.max_drawn`) on the player's mesh, each its own block of the
  bone buffer -- root SRV t0's address moved per draw -- with its kind's
  TINT in the block's last record (`kTintBone` 254), in the main pass,
  every cascade, and every light face being redrawn within 2 m of one. An
  animator each (idle for now), made when first drawn.
- **The navmesh** (`engine/nav/`): one Recast/Detour tile per 64 m zone
  within 192 m of the player (`kNavRadius`), built on three workers,
  dropped past 288 m. **Built from the field, not from triangles**: per
  0.5 m column (cells CENTRED on the edit lattice) the density is sampled
  at the lattice points down a band round the 2.5D height -- padded by
  layer 6's overhang reach, down to any placed cave, over any edited brick
  -- and every run of rock is handed to `rcAddSpan`, its ends where the
  density crosses zero. Then Recast's pipeline (agent 0.4 m, 1.8 m, climb
  0.5 m: 45 degrees over a cell). The main thread GATHERS the trunks
  (radius widened 40% of the root flare), rocks, stumps, resting logs and
  a copy of the edited bricks, AND what the player has built, as world
  hull TRIANGLES (ADR-009 phase 3: a wall is not a cylinder and a box
  stamped as a prism fills the air under a roof -- see Building); the
  worker never touches engine state.
  Obstacles are stamped as solid spans inflated by a whole cell. Areas:
  ground; WADE where the floor is within 1 m under sea level; deeper the
  floor is not walkable and a thin span at sea level - 0.5 m is SWIM (half
  a metre down so the deepest wading floor connects). Flags walk / wade /
  swim; a query includes what the creature can use, swimming costs 3x.
- **Rebuilds**: a dig (`nav_invalidate_around`), a log coming to rest or
  starting to roll (`Simulation::stream_nav` watches `TreeFelling::shapes`), a load
  (`invalidate_all`). The old tile stays until its replacement lands; a
  stale result is thrown away. Tiles wait until the trees and rocks have
  streamed in (`set_ready`).
- **Spawning uses it**: where a tile is in, a spawn point must be on the
  mesh, walkable and dry, and stands at the mesh's height.
- **Measured** (`--nav-report`, seed 0, 224 m round the spawn): 49 tiles,
  20,780 polys, ~335 ms a tile on a worker (max 608; that world, and before
  ADR-036's columns), ~203 thousand field
  samples a tile, 5.6 s for all of them from a cold start; 97.8% of dry
  land under 35 degrees on the mesh; every trunk within 100 m at least
  0.46 m from the mesh past its bark; 7 of 8 paths 80 m out complete, 1.02-
  1.22 x the straight line; a swim 182 m to 4 m of water that the
  walkers' filter cannot complete; a 10 m log across a path rebuilt in one
  tile (~350 ms) and passed 1.4 m off its axis; a 3 m dig leaves no mesh
  in the hole. `build/nav_report.bmp` is the map: 256 m at 0.5 m a pixel.
- **Two things that bit**: cells sampled at their corner put the whole
  mesh a quarter cell off the world; and eroding by one 0.5 m cell clears
  a blocked cell's sides, not its corners, so the mesh touched thin trunks
  diagonally 0.1-0.2 m from the axis. A quarter cell of inflation left
  0.09 m past the bark; a whole cell, 0.46. Contours are simplified to
  0.35 m (Recast's demo allows 1.3 m, which cut corners through trunks).
- **Movement** (`engine/mobs/locomotion.h`): a creature with a gait (1
  walk, 2 run; saved on the Mob with its goal, so a frozen chase resumes)
  follows a navmesh path to its goal -- re-planned when the goal moves 0.5
  m or every 1.5 s (3 s far off), corners passed within 0.5 m (or within half the gap to the corner before or after, if shorter: Detour rounds an obstacle with corners 0.4 m apart, and taking both at 0.5 m left a walker on the mesh heading into the obstacle for good -- found on v51's seed 0), the goal
  within 0.6 m, easing in over the last 1.5 m -- at its kind's speed,
  filtered by how it moves (walkers walk and wade, the satyr swims too).
- **Creatures and each other**: pushed apart within 1.2 m; one ahead within
  3 m and 1 m of the line of travel is steered round -- away from the side
  it is on, or, met head on, to the same hand, which both take, so they
  pass rather than mirror. Bodies (near) collide with each other and the
  player in Jolt; off physics a final pass keeps any two centres 0.75 m
  apart, back onto the mesh. Creatures do NOT steer round the player (a
  chasing one has to come up to them); a body slides round theirs.
- **Stuck** (under 30% of the asked speed for 0.8 s -- the player, a log
  the mesh has not stamped yet): a 2 m sidestep away from the nearest
  creature (else alternately left and right), then a new plan from there;
  after 4 without passing a corner, the goal is given up.
- **Near the player** (within 34 m, released past 38) a creature has a
  PHYSICS BODY: `PhysicsWorld::add_walker`, the player's capsule and its
  rules, through the same `step_body` -- ground, slopes, steps, buoyancy,
  swimming, wading's drag. Jolt's `CharacterVsCharacterCollisionSimple`
  makes the player and every creature collide. Further out it slides along
  the mesh (`NavWorld::move_along`, Detour's moveAlongSurface), feet at the
  mesh's height, or 1.35 m under the sea in a swim area at half speed, as a
  body floats. The hand-over puts the body where the creature stands.
- **Animated** from what it did -- measured speed, supported, swimming,
  vertical speed -- through the player's animator, so walk, jog, sprint,
  swim and the air come from the same clips.
- **Perception** (`engine/mobs/minds.h`), on a think tick -- 5 a second
  for a creature with a body, 1 further out, staggered: it HEARS the
  player (their level through `perception::hears`) and SEES them (its
  range x their visibility x the light on them, the cone HORIZONTAL and
  `view_vertical_deg` up or down -- the satyr's 120, no limit -- and a
  clear physics ray to their chest or head from its eye or a head's width
  either side). As a 3D cone, a player on a slope 2 m off, or lower down
  30 m away, fell out of 45 degrees; from one point, a trunk beside the
  creature blinded it to a whole sector. No player while flying.
- **What hides a player on a slope** (`--satyr-test` 7: 12 slopes of grade
  0.25-0.75 near the spawn, the player walking 8, 20 and 35 m up or down
  the slope in the cone, 67 placements): the steepest look was 33
  degrees, so a vertical limit of 60 never hid anyone; what did was a rise
  between them (7), trees and rocks (7), and a trunk right beside the
  satyr's eye (3), which the wider eye fixed: 49 seen, now 54, the other
  13 behind real crests and trunks.
- **Behaviour is Lua**: a kind's `script` returns hooks -- `on_wake`,
  `on_see(c, ev)` every tick it sees them, `on_lose` the tick it stops,
  `on_hear` every tick it hears them unseen, then `on_think(c, dt)` --
  called with a handle whose methods are listed in `minds.h` (state and
  mark are saved; `move_to`, `stop`, `face`, `random_point`, ...). One Lua
  state for every creature, apart from the UI's (a UI that fails to start
  does not stop them). Errors go to `build/creature_log.txt` and leave
  the creature standing. A kind with no script wanders
  (`Locomotion::wander`).
- **The satyr** (`game/scripts/creatures/satyr.lua`): IDLE wanders near
  home; HEARD, it stops, turns to the sound and listens (ALERT, 4 s after
  the last sound) -- turned, it often then sees; SEEN within its sight it
  walks over (APPROACH), within 40 m runs (CHASE), and closes to just
  inside its own reach (2.1 m), where it stops, faces them and swings
  (ATTACK) until they are 1.3 m further off than that -- a kind with no
  attack of its own stares instead (STARE), which is what this did before
  blows existed. Struck, it turns on whoever did it (`on_hurt`), wherever
  it was looking. Out of view it keeps on to
  where it saw them for 3 s (a pursuer weaving round trees has them out of
  its 45 degrees every few steps; without the grace it flipped to
  searching and back), then SEARCHes there, LOOKs about for 6 s and
  RETURNs home.
- **A standing creature keeps its facing**: only a creature asked to move
  turns to its travel. A body settling on a slope slid fast enough to swing
  an idle satyr 8 degrees, and a player 15 degrees off its facing fell out
  of the cone.
- **Blows, both ways** (`engine/mobs/combat.h`). A kind's `attack` block in
  creatures.json is the arithmetic -- `damage` and `stamina` off the player,
  `reach_m` chest to chest, `windup_s`, `recover_s`, `arc_deg` -- and the
  script decides WHEN (`c:attack()`, with `c:attacking()` and
  `c:attack_reach()`; a kind with no block cannot strike and only stares, as
  every kind did before). **A blow is in two parts because a blow that lands
  the instant it is decided cannot be avoided**: `begin` starts the windup,
  and when it runs out the blow lands only if the player is STILL within
  reach and within the arc of its facing -- so a step back or round during
  the telegraph is a miss, and `--combat-test` A asserts both. Then
  `recover_s` before the next. The windup is session state, not saved: a
  creature frozen mid-swing thaws and swings again. Health IS on the Mob, so
  one frozen half dead thaws half dead.
- **The player's swing is in two parts as well, and lands at the ANIMATION'S
  IMPACT** (`engine/player/swing.h`). The press starts the clip; `impact_s`
  later the blow lands, aimed from where the player stands and looks THEN,
  so a turn away mid-swing is a miss -- their side of the rule a creature's
  windup gives them -- and `recover_s` after that the next swing may start.
  Before this the tree lost a chop and the satyr its health on the button,
  a third of a second before the axe reached either. The timing is per TOOL, in items.json's `tool`
  block: the axe `impact_s` 0.47 and `recover_s` 0.33, measured from UAL's
  `Sword_Attack` -- its hand accelerates from 0.33 s and stops at 0.50,
  which is the bite. A heavier weapon lands later; a knife at once
  (`impact_s` 0, which lands on its first frame).
- **A click inside a swing is KEPT, not dropped**, if the swing is within
  `swing_buffer_s` (items.json's `player` block, 0.3 s) of ending: it is
  swung the moment the swing frees up, through the loop's own gates (the
  axe in hand, the stamina) run afresh then, since half a second has
  passed since the click. One press only -- a second inside the window
  replaces it -- so holding the button cannot stack swings up. Chopping a
  tree is click after click, and without this a click that lands during
  the swing reads as a dead button.
- **THE SWING VOLUME: one swing, everything in its wedge**
  (`engine/player/swing_volume.{h,cpp}`, `swing_query` in main.cpp; built
  2026-12-12 from "hitting the new enemies seems tricky"). A swing used to
  be ONE RAY from the head, the first thing met took the whole blow, and a
  sheep was an upright 0.3 x 0.8 m capsule on its feet -- so a sheep low in
  the grass was a few pixels the crosshair had to be on at the impact, and
  a swing at its rump went past it. Now:
  - **A wedge, sampled by a fan of rays**: out to the tool's `reach_m` from
    the head, `arc_deg` of heading across the view and `arc_v_deg` of pitch,
    two thirds of it BELOW the view line (items.json's `tool` block: axes
    100 and 60, the club 110 and 60, the fist 60 and 45). Each ray is
    swollen to the head's radius (`kSwingHeadR`, 0.15 m) and they are
    spaced so the swollen rays overlap at full reach: the axe is 247 rays.
  - **One query, every target kind**: each creature's hit shapes, every
    sapling's stem and crown (`Forage::strike_shapes`), every trunk and
    whole or half log (`TreeFelling::wood_near`), every piece's box
    (`Structures::boxes_in_reach`), struck once each, nearest the centre
    first. `strike_creature`, `strike_sapling`, `strike_piece` and
    `TreeFelling::chop_wood` apply them; `swing_at_creature`,
    `swing_at_sapling` and `swing_at_build` are the same query filtered,
    for the tests. It is the one place a hit spark, pause or sound goes.
  - **"The first thing in the way takes the blow" survives as OCCLUSION,
    per ray**: wood, pieces and the ground are SOLID and shield what is
    behind them; bodies and saplings are not, so the swing carries through
    two sheep side by side, and a sheep in front of a tree does not save
    the tree. The ground is asked LAZILY -- only of the ray that reached a
    target first (then the next, up to six) -- since a march of the field
    per ray would be 247 marches.
  - **A built piece is struck only by the crosshair** (the centre ray's
    first shape): a wedge biased downward would otherwise chip the floor
    under every fight indoors. Everywhere else in the wedge it shields.
  - **A quadruped is three capsules along its spine** -- the barrel from
    rump to breast, the neck, the head to the muzzle
    (`QuadAnimator::hit_capsules`, `quad_hit_capsules` for the rest pose)
    -- POSED by its animator where it is drawn, so a grazing sheep's head is
    down where it is struck. A humanoid creature keeps its upright body
    capsule (`creature_hit_shapes`).
  - **`--wildlife-test` W11 is the guard**, through the window's own path
    (the axe begun, flown to its impact, `land_swing`): two sheep 0.9 m
    apart with the crosshair on the grass BETWEEN them both take the blow
    (20 -> 2 each) where the centre ray alone reaches neither; a sheep aimed
    at its RUMP, 0.5 m from its middle, is struck where the old upright
    capsule misses that ray; and a sheep 2.2 m off behind a 2 x 2 m wall
    1.1 m off takes nothing while the wall takes the blow (320 -> 302), then
    the same swing with the wall gone takes it. **Mutation-tested**:
    `BIOMES_SWING_RAY=1` (the centre ray alone, no head) fails W11a (both
    sheep 20 -> 20, 0 targets) and still passes W11b -- the rump is won by
    the hit SHAPE alone, a ray is enough once the body is the right shape;
    `BIOMES_SWING_NO_OCCLUDE=1` (nothing shields) fails W11c (the sheep
    behind the wall 20 -> 2). **Cost: 0.09-0.10 ms a swing** at the spawn
    (247 rays, 6 shapes). `--combat-test` and `--fell` pass unchanged. gaps.md has what is
    left.
- **What a blow does to a creature**: the tool's `damage` (items.json's
  `tool` block). A creature at zero health leaves the live list
  (`Creatures::kill`) and its drops go down. The blow calls `on_hurt(c, ev)`
  at once, not on its tick, so a creature cannot be killed from behind
  without ever turning round: the satyr turns on whoever struck it and chases. The
  axe is HEARD where it bites (the 82 dB spike, stealth.h), not on the
  press. The swing is session state, like a creature's windup: a death
  drops one in flight, and nothing saves it.
- **Being hit**: health and stamina go (`Survival::drain` takes what is
  there and never refuses, where `spend` would), the HUD's `#hurt` reddens
  and fades over 0.8 s (`engine.player().hurt`), and death is the survival
  layer's own -- the player wakes at the spawn, foods gone. The satyr's
  ATTACK state is state 8; `--satyr-test` knows it as "reached them"
  alongside STARE.
- `--combat-test` (`build/combat_test.txt`, exit code = failures): section A
  is the arithmetic on a table of its own, so retuning creatures.json moves
  nothing there -- the windup, a step out of reach, a step round behind, the
  recovery, and the ray against a body, in front and behind; then the
  player's own swing clock on a tool of its own (nothing at 0.38 s of a
  0.4 s impact, one impact and only one at 0.4, no second swing inside the
  recovery, a tool with `impact_s` 0 landing on its first frame, and the
  click buffer: thrown away early in a swing, kept within
  `swing_buffer_s` of its end, replaced rather than queued, handed back
  once as the swing ends, and cleared with it).
  Section B is
  the shipping world at the spawn: a satyr 10 m off sees the player, walks
  up and lands a blow in 2.3 s (health 25 -> 17, stamina 50 -> 44), does not
  swing again inside its recovery and does once it is over; the player's
  first blow lands 0.48 s after the press (the axe's impact_s 0.47) through
  the window's own path -- the camera aimed as a player aims it and
  `land_swing` at the impact -- and three swings of the axe kill it; a
  wounded one comes back wounded through a save.
  `build/combat_hit.bmp` is the pair, from off the player's shoulder.
- **A RAY IS ONLY AS HONEST AS THE COLLIDERS IT PASSES, and nothing in
  this engine is a collider until something is NEAR it.** Trunks, stumps
  and resting logs are streamed within 40 m of each player
  (`TreeFelling::stream`) and terrain mesh shapes round the PLAYER, so a
  sight line cast from a creature's end while the player is somewhere
  else runs through an empty world and comes back CLEAR. `--satyr-test`
  searches for a site with 48 m of clear sight and was checking its
  candidates exactly that way: it chose one with a trunk two metres from
  the far end, and section 3 -- a sprinting player unseen at 45 m -- was
  red from the day v18 moved the world. The satyr was right not to see
  them; the check was wrong to promise it could. The cheap pass is kept
  as a pre-filter and the two lines the test asserts are SEEN along are
  now re-cast with the player STANDING at the far end and the world let
  in (`sight_confirm`; the report says how many were confirmed). Section
  3 also prints why it does or does not see -- range, the angle off its
  facing, both rays, visibility, lux -- and, when a ray is stopped,
  whether the GENERATED ground reaches the line, which is what told a
  trunk from a rise in one reading.
- `--satyr-test` (`build/satyr_test.txt`): a player whose speed, crouch and
  light the test sets, at places along a line of clear sight: a jog 15 m
  behind (ALERT 0.7 s, standing, CHASE at 1.2 s as it turns and sees); a
  walk 15 m behind and a crouch-walk 3 m behind unheard, a crouch-walk 0.8
  m heard; standing still 45 m ahead by day unseen, sprinting seen (walks,
  runs from 39 m, stares, facing them); 30 degrees off unseen, 15 seen; a
  chase lost, searched, looked about 0.6 m from where it lost them, home;
  a sprinter 25 m off unseen by moonlight, seen by torchlight; a chase
  through a save. `build/satyr_stare.bmp` is the stare.
- `--move-test` (`build/move_test.txt`): a walk near the player (1.40 m/s
  measured against 1.4; feet within 0.10 m of the mesh; a body all the
  way), a run back (5.19 against 5.0), a walk 70 m out (on the mesh, no
  body), a run in from 50 m (mesh, then a body; the biggest step in a
  frame 0.083 m, a run's own), a walk frozen half way, saved, read back and
  finished, two passing head on near (never nearer than 0.90 m) and far
  (0.92), four walking to one point (they stand round it, never nearer
  than 0.82), one standing on the path walked round (0.97), the player on
  the path slid round (0.74), a 2 m log the mesh has not seen stepped
  round (1 sidestep), and a swim from the nearest beach to 3.7 m of water
  (feet ~1.3-1.5 m under, swimming); stills `build/move_walk.bmp`, `move_swim.bmp`. Every
  body is given back. The player's `--swim` and `--walk` are unchanged by
  the refactor (eye never under; worst step 2 cm).
- **Quality stars and what a kill leaves** (docs/adr-017-wildlife.md,
  phase 1 of the wildlife ADR). `Mob::stars` (0..2) is rolled at spawn from
  the spawn's own hash and SAVED (mobs.bin v4); creatures.json's top-level
  `stars` rows are Valheim's -- `chance` CONDITIONAL on the level below
  (90% / 9% / 1%), and health, damage, drops and DRAWN scale as ABSOLUTE
  multipliers (one star 2x / 1.5x / 2x / 1.1, two 3x / 2x / 3x / 1.2). Max
  health is DERIVED (`mob_max_health`), never stored; a kind's `max_stars`
  caps it (the Satyr Lord 0). A kind's `drops` list (item, count range,
  chance) rolls from a hash of the CREATURE, times its stars' `drops`, and
  is set down where it fell through `Drops::add` -- **every death goes
  through `creature_died`**, so anything that kills must call it or the
  kill drops nothing. An item id items.json does not list REFUSES the
  creatures at startup and on F12 (and an item reload that would lose one
  is refused). An item's `drop_colour` tints its bundle on the ground.
  Two kinds exist with no spawn rule and no script yet: `amalthea` (wool and
  raw mutton) and the goat (raw goat meat; the `mouflon` then), on the player's mesh as
  placeholders. **Nameplates**: `engine.creatures()` lists every creature
  within 40 m in clear view with its head's place on screen as a FRACTION
  of the view, and `hud.lua` shows a name, `icon:ui.star`s (Lato has no
  star glyph) and a health bar within 12 m, or for 8 s after a hit, or
  while wounded within 25 m. `--combat-test` D is the guard: the table, the
  roll's distribution over 200,000 spawns (one star 0.0893 against 0.0900,
  two 0.0103 against 0.0100), derived health and its cap, a one-star blow at
  1.5x, drops per star through `creature_died` (and the same creature
  rolling the same loot), stars through a save, and the nameplate list in
  view and not behind. `--shot ... --creature <kind> <ahead m> [stars]
  [side m] [health share]` stands one in front of the camera (with `--ui
  "hud.update(false)"` for the plates).
- **Creatures see and strike each other** (ADR-017 phase 2). A kind's
  `fears` and `hunts` (kind ids, `player`, `foreign`, `any`) and its `home`
  biome (else its first spawn rule's) say who; on its think tick a creature
  sees the nearest three it fears or hunts within its range and cone
  (anything within 5 m regardless), one ray each, and its script hears
  `on_see_creature`. Verbs: `c:attack_creature(id)`, `c:creature(id)`,
  `c:flee_from(x, z, dist)`, `c:kin(r)`, `c:alarm(r, x, y, z)` (raises
  `on_alarm` in its own kind; an alarm cannot echo), `c:random_point(r, x,
  z)`; `on_hurt` gets `ev.attacker`. A creature's blow on a creature is the
  player blow's arithmetic aimed at that one, COLLECTED by `Combat` and
  applied after its update (`apply_creature_blows`), since a kill takes the
  victim out of the list it walks. Eyes are by size class now (0.7 / 1.6 /
  2.2 m). `amalthea.lua` grazes about its herd's middle and flees anything
  it fears, telling the herd; `goat.lua` stamps, charges and butts what
  it hunts; the satyr fights back when a creature strikes it.
  `--wildlife-test` (`build/wildlife_test.txt`, exit code = failures) is the
  guard, and its herd check goes red with the alarm deleted (1 of 3 runs).
- **Four-legged bodies, built from a row** (ADR-017 phase 3,
  `engine/character/quadruped.{h,cpp}`). `"model": "quadruped"` and a
  `body` block (metres, `fleece`, `horns`, `saddle`, colours) build a
  25-joint skeleton with identity binds and a mesh of lofted tubes at
  startup (`build_creature_models`; `startup.txt` lists each). **No
  textures**: a vertex's material is PACKED (bit 31, a class in 24..30,
  its sRGB in the low 24) and `character.hlsl` shades fleece, hair, horn,
  hoof and eye from noise in the BIND space it now passes through, bumped
  from the smooth octaves only (value noise's derivative draws squares);
  the saddle is a per-vertex field thresholded per pixel, its colour in
  the tint record. The character renderer now draws ANY number of models
  (`add_model`) and its pipelines come up without the player's pack, so
  the animals draw on a checkout with no CC0 kit. `QuadAnimator` is
  arithmetic: a phase by distance over the stride, walk / trot / gallop by
  the Froude number, the sweep sized on the leg's real pivot so a planted
  hoof keeps pace with the ground (0.97, guarded within 10%); the head by
  `c:set_anim("graze" | "alert" | "idle")` (`Mob::anim`, not saved); a
  creature's windup plays a butt; a dead quadruped rolls over and stays
  12 s (`g_corpses`). `--wildlife-test` W8 is the guard; `--shot ...
  --creature <kind> <ahead> [stars] [side] [share] [speed] [pose] [turn]`
  poses one (pose 0 idle, 1 graze, 2 alert, 3 butt, 4 dead).
- **A death leaves a RAGDOLL** (docs/adr-018 phase 2, 2026-12-12), for
  every kind: `corpse_from` takes the skin matrices the animator gave the
  renderer that frame, `engine/character/ragdoll.h` turns them into parts
  (15 for a quadruped -- barrel, neck, head, three down each leg -- and 11
  for the humanoid pack), `PhysicsWorld::add_ragdoll` builds a Jolt
  ragdoll IN THAT POSE (no rest pose authored; joint limits measured from
  it; the parts never collide with each other), and the mesh is skinned
  rigidly from the parts ever after, `S_j = P_p(now) P_p(death)^-1
  S_j(death)`. It moves as the creature was and is thrown by the killing
  blow (`g_last_blow`, kept by both strike paths). `corpses_frame` (run
  from `drops_frame`) stiffens the joints at 1.5 s, calls it at rest on
  the MASS-WEIGHTED speed and puts it to sleep, then it swells and
  bursts (below); at most 8 in physics, a death past that sinking the
  oldest. Bodies press the grass. `--wildlife-test`
  W12 is the guard: a sheep, a goat and a satyr killed together, 82 /
  101 / 79 kg, at rest in 1.1 / 1.0 / 1.8 s, thrown 0.6-0.9 m from the
  blow, no part centre under the ground, all gone after; +0.09 ms of
  physics for three falling. Stills `build/ragdoll_falling.bmp`,
  `ragdoll_rest.bmp`.
- **THE CYCLOPS** (2026-12-23) is a PLACEHOLDER in the forest: the satyr's
  mesh and script at `scale` 3 and `tempo` 0.5. `tempo` is how fast a body's
  clips play and how fast it turns; the GAIT is not in it (feet keep to the
  ground), so its walk speed (1.55) is what makes it half the satyr's steps.
  Size class `giant` (r 0.7, h 5.1, eyes 4.6 m) is where it is struck and sees
  from; its own blow is struck from 1.2 m up (`strike_height`), and the `dist`
  its script hears is from there too -- from its eyes, it had to stand on the
  player to be in reach. Physics and the navmesh still walk it in the player's
  capsule. `--wildlife-test` W16, `build/cyclops.bmp`.
- **Then it BURSTS** (docs/adr-018 phase 3, 2026-12-12). 0.6 s after
  coming to rest its torso parts swell to 1.25x over 1.5 s with every part
  twitching (a 3 x 3 per part in `ragdoll_skin`; nothing physical moves),
  then `corpse_burst` takes it out of physics and throws: **chunks** as
  GIBS through the drop layer (`Drops::throw_gib` -- meat, bone and fleece
  shapes, a size and colour each, never picked up, merged or saved, gone
  after 20 s, 160 at most), **spray** from the kind's own particle rows,
  and a **blast** -- `PhysicsWorld::blast` on every dynamic body in reach
  at a speed (an impulse of its own mass), `Drops::shove` re-throwing loot
  lying there, `knock_character` pushing the player -- that hurts nothing.
  creatures.json's top-level `gore` block is the numbers (swell, chunks a
  kg, chunk size and life, the blast); a kind's own `gore` block names its
  rows (`blood`, `mist`, `bits`: particles.json ids, so a kind can bleed
  black through `gore_ichor` with no colour override) and its chunk palette
  (`shape` meat / bone / fleece, a colour, a share), and an `amount` (the
  Satyr Lord 2). **The Gore slider** (Graphics, saved, `--gore <k>`, 0-6,
  1 by default) multiplies every count and the chunks' size; at 0 the body
  FADES with the trees' dither instead (`set_creatures`' fades, the tint
  record's spare `r2.w`). **Its 1 is `kGoreScale` (2) times the burst the
  numbers were tuned to** (doubled for fun, 2026-12-13, and the top raised
  from 3 to 6 -- 12x the tuned burst), done in code so a saved slider keeps
  meaning "x the default". The caps moved with it: `max_chunks` 480,
  `Splats::kMax` 512 and up to 160 splat rays a burst, the gore particle
  budgets and particles.json's `budget.total` 64,000, and a burst over 256
  particles is sent as several requests rather than clamped.
  `--wildlife-test` W13 is the guard: a sheep at
  Gore 1 swells to 1.25 and bursts into 49 chunks, 696 blood, 82 bits and
  10 mist, the blast throws wood beside it and knocks the player
  0.33 m at full health, every chunk at rest within 6 cm of the ground; at
  3, 148 chunks and 2,102 blood (the physics step 0.44 ms a frame over the
  first third of a second); at 0 it fades and throws nothing. Stills
  `build/gore_swell.bmp`, `gore_burst.bmp`, `gore_after.bmp`. **A row with
  no `id` in particles.json takes the WHOLE particle table down** (one line
  in startup.txt): put a note inside a row, never in a row of its own.
- **And it leaves BLOOD where it burst** (docs/adr-018 phase 4,
  `engine/render/splats.{h,cpp}`, `shaders/splats.hlsl`): rays from the
  burst's middle (`PhysicsWorld::static_ray`, static bodies only, with the
  normal) lay splats where they meet terrain, a trunk, a rock or a wall --
  one straight down for the pool, `splats` of them times the slider (the
  `gore` block's `splats`, `splat_reach_m`, `splat_m`, `splat_life_s`; a
  kind's `splat` colour). A splat is a DEFERRED DECAL: its box's back
  faces drawn after the opaque scene and before the ghost and the sparks,
  the depth read as a texture, the scene targets MULTIPLIED (an albedo
  change; their alpha kept) and the puddle's reflection taken away, a
  surface facing away from it excluded by the depth's own normal. 256 at
  most, faded over the last third of 20 s (was 180, too long), not saved. W13: a sheep lays
  9, all on the ground within 1 cm; in the picture 5,738 pixels against a
  drift floor of 1,749 (the grass off -- a swaying meadow differs on 22,712
  between two captures). 256 in one patch cost 0.18 ms at 1440p;
  `--shot ... --splats <n>`, `--no-splats`. **The grass is pressed flat
  round them** (`stamp_trample`, last in its budget): every splat lying on
  the ground, nearest first within 60 m, a disc 0.55 m wider than the
  splat (a blade leans in from that far) and any disc another splat
  already holds skipped. Pressed, the blades lie face up and
  the decal tints them too, so a splat reads as blood in a clearing where
  unpressed it was a few dark specks. **A splat presses ONCE, as it lands**
  (`Splat::pressed`), and the map's 18 s slow fade stands the grass back
  up over its 20 s life; re-pressed every frame it held the sward rigid
  under the blood and its stamps raced the chunks' for the same texels
  after each fade pass (cs_splat's read-modify-write is not atomic), which
  read as the grass being worked on constantly. **A chunk PAINTS ITS
  PATH**: a swept capsule from last frame's place to this one, its own
  width plus 0.2 m, only while it is moving and touching something
  (`Drop::free_t`, the catch's own airborne test) -- so it lays a trail as
  it tumbles through the sward, nothing in the air, and NOTHING once it has
  come to rest; pressed while it lay there, it held a patch rigid for its
  whole 20 s, which still read as restless. W13 asserts the trails (up to
  17 a frame over 65 frames of a sheep's burst) and that, at rest, a frame
  presses nothing at all.
  The map's cap went 64 -> 160 stamps for it (a stamp is one small
  dispatch: the trample pass 0.012 -> 0.017 ms with 128 splats held); `--shot --splats`
  holds them for the still.
- **The cooking station** (ADR-017 phase 4): pieces.json `cooking_station`,
  a `spit` kind whose `cook` block (`slots`, `fire_m`, `foods` with `raw`,
  `cooked`, `burnt`, `cook_s`, `burn_s`) is checked against items.json --
  a typo refuses the table. A cooking piece SNAPS over the fire it is
  pointed at (or the nearest within `fire_m`) instead of standing on its
  stones. It cooks over a LIT fire only, in seconds of PLAY from the game
  clock (`Structures::tick_cooking`); each slot's state rides in the
  draw's `emit` (a byte a slot: empty, raw to done, done to burnt), so
  `build.hlsl` draws the meat (`mat` 8 + slot) red to roast to char. E takes
  what is done, else puts raw meat on; taken down or destroyed, what is on
  it goes on the ground. Saved in structures.bin `BUILD003`.
  `--wildlife-test` W9 is the guard; `--put campfire x z --put
  cooking_station x z --spit-meat <n> <s> --burn` is the still.
- **Wildlife spawns** (ADR-017 phase 5). A spawn rule's `group_r` makes a
  HERD: the first anywhere in the zone, the rest within `group_r` of it,
  and only the first held to `min_same_m` (held to it, a `group` could
  never be more than one -- the mutant reads "7 herds, biggest 1"). `slope`
  [min, max] (rise over run) and `clear_of_trees_m` say what ground a
  rule wants (`SpawnEnv::slope` / `trees_within`). The amalthea spawns 3-5
  on open meadow by day, the goat 1-2 on slopes in meadow and forest.
  `--wildlife-test` W10 runs 24 game hours at the spawn: 10 sheep in 3
  herds within 6.8 m, 3 goats, caps, slopes, trees and distances held.
- **THE GOAT, ITS HORN AND THE HUNTING KNIFE** (2026-12-19). The mouflon is
  the GOAT now -- it always looked like one -- and a row's `was` list
  (`"was": ["mouflon"]`, answered by `CreatureTable::find`) carries an old
  save's mouflons over. It drops `raw_goat` (roast goat: health 22, stamina
  24, where mutton is 30 / 10; the spit cooks both), its `skin`, and a
  `goat_horn` at 25% -- a drop's `star_chance` is added a star, so 50% at
  one and 75% at two (`roll_drops`, which rolls without setting anything
  down; `--combat-test` D5b measures 2000 goats a level). **It is
  TERRITORIAL, not hostile** (`goat.lua`'s `PROVOKE_M` 5): the player
  within 5 m and seen or heard, or a blow, sets it off; once after them it
  follows at any range while it senses them; past 5 m it grazes on whatever
  it sees. Foreign creatures it still hunts on sight, satyrs only if one strikes it. The horn
  teaches the **hunting knife** (2 wood and a horn at a workbench, the
  `knives` skill): 10 damage, 2.2 m, a 60 degree wedge, on the punch's own
  `Punch_Jab` (impact 0.22 s, recover 0.12), and a tool's `sneak_mult` --
  6 -- multiplies a blow on a creature that has not NOTICED the player
  (`Minds::unaware_s`: not seen, heard or struck by them for
  `kSneakUnawareS`, 3 s). A sneak attack kills a plain goat outright.
  `--wildlife-test` W4 (ignored at 15 m for 8 s, butted from 4 m) and W15
  (60 off a one-star goat from behind, then an ordinary 10) are the guards.
  **A creature's id is not who it is**: `Creatures::clear()` hands ids out
  from 1 again and a load takes the save's, and the movement layer's body
  and the minds' memory were kept per id -- a goat spawned after a clear
  inherited a body twenty metres off. `Mob::serial` (session-unique, not
  saved) is checked by both, and they start afresh when it differs.
- `--mob-test` (`build/mob_test.txt`, exit code = failures): 24 game hours
  at the spawn (spawns, distances, biome, unseen, both caps), the player
  2 km away (all freeze, the zone's clock stands for 10 game hours), a save
  read back and another world's refused, the return (every creature back
  bit for bit, the clock where it stood), and `build/mob_test.bmp`, the
  nearest from 5 m.

### Olives, the press and the oil

Built 2027-01-01, not yet played. All numbers are data.

- **A tree may BEAR** (a species' `fruit` in archetypes.json: item, chance, count; the engine's,
  outside the hash, as `hardness` is). Half of olive trees bear 3-6 olives. Which and how many is a
  roll of the tree's own id (`TreeFelling::fruit_of`), and they leave it as its crown breaks up
  (`bear`), thrown through the drop layer by `Simulation::step_bodies`.
- **A piece may UPGRADE a station beside it** (pieces.json `upgrades`: station, levels, within_m;
  `olive_press`, 4 m, +1). Each kind counts once. Ask `Structures::station_level(id)`, never
  `station.level`. What is made AT a station goes by THAT one's level (`set_at_station(name, level)`),
  not the best in reach; short of it, `CraftResult::LowStation`.
- The press is drawn by `build_press` (furniture.cpp, mats 38 to 41); nothing is made at it, and E
  does nothing there. Its row's scan roles are a bench's, with `stone` for hide and `clay` for cloth.
- Olive trees grow in the Rift alone, for now (gaps.md).
- Guards: `server --self-test felling`, `--build-test` 1b and 28h, `--craft-test` B.

**What sponges and oil are for** (built 2027-01-01, played):

- **A REMEDY is an item kind** (`"kind": "remedy"`, `remedy` {heal_s, duration_s}; the oiled sponge): used up, it
  heals by the second until a blow lands. One at a time; refused, and not spent, by the unhurt or while one is at
  work. Saved with the character; gone at death.
- **Whatever hurts a player by HITTING them calls `Survival::struck`** beside `damage` (`hit` does it itself;
  a falling tree and a fall do). Bleeding, burning and drowning are no blow, nor is one parried or dodged.
- **A recipe that makes a thing OVER says so** (recipes.json `upgrade_of`, one ingredient; `Survival::upgraded`): the one
  worn or in hand is taken before any spare, the new one takes its place there, and damage carries over. Any later
  upgrade is that key and no code. Ask `have_for(recipe, item)` what somebody has for a recipe; no other recipe counts
  or takes what is worn.
- **Padded wool** is the wool piece made over at a level 2 bench, mended with wool. `garment.quilt_m` is what
  makes any garment look padded: channels of stitching that far apart (`Maker::quilt`, garment.cpp).
- A vertex's colour is not interpolated (`mat`, nointerpolation): shade cloth by `uv.x` (creased within 2 cm of
  an edge or a stitch line) and how open it is, never by tinting vertices.
- Guards: `--survival-test` A1d, `--craft-test` B, `--combat-test` 1c, `--join-test 0 --only fights`.

### Under the sea: sponges, and the weed round them

Built and played 2027-01-01. Outside the golden hash: retuning it moves no world.

- **A sponge is forage the ENGINE places** (`engine/props/sea_beds.h`; archetypes.json `sea_forage`):
  beds of 2-4, 18-28 m down, 1-2 sponges each, regrowing in 4 game days from a stub. **Depth is the
  gate**: a 20 s breath drowns an unfed character there, Naiad's Breath does not.
- Its ids are counted down from species 15. Ask `Forage::species_of` and `cell_of`, never `id >> 28`.
- **Weed** is undergrowth with a depth (`sea_m`, `sea_density`): ribbon grass, wrack and kelp. Kelp
  rings every bed (`beds_m`), which is how one is found: nothing on screen says so. It is moved by
  the sea (`water_lean`), takes the caustics, and is each machine's own.
- 0.4-0.5 ms of GPU at 4K in the densest views. `--sponge-test` is the guard.

### Forage (layer 10): things to pick, and the zones they live in

**Placement is layer 10, in `worldgen/`, under the golden hash (v20)**, in
layer 8's shape: per species (archetypes.json `forage.species`) a grid of
candidate cells (strawberries 40 m), each holding at most one PATCH of 1-3
plants within 2.5 m of its middle, 0.8 m apart. A biome's `forage` block is
each species' chance a cell holds a patch (meadows: strawberries 0.5),
blended across borders with the weights sharpened as trees sharpen them; a
patch on a slope is kept with that chance times (1 - slope / max_slope).
Plants stand on the real ground (`real_ground`), clear of trunks (1.4 m:
the root flare), rocks, rivers, flat sites and cave mouths, with no roof.
`forage_id(species, plant, i, j)` is a plant's save identity. Rolls are
keyed by plant and try, never by how many came before. `validate`'s
`forage` check: configured biomes grow patches (meadows 140 /km2 of DRY land
-- v22 stopped counting sea in the area; it read 103 before --, ~2 plants
each), unconfigured ones no more than a trace, every pinned plant seated;
the hash pins them by instances at the trees' 24 sites, 5 x 5 cells each.

**Zones, not a world list** (`engine/props/forage.h`). Valheim generates a
64 m zone's contents when a player first comes near and keeps what changed
as per-object records. Here generation is free -- a plant is a pure function
of its cell -- so 64 m tiles round the player are built on a worker as they
come within 150 m and dropped when they leave (RockField's shape), and the
only record is what the player CHANGED: `picked_`, id -> the game time it
was picked. A BVH would buy nothing: every query is "near the player",
which the tile grid answers by construction. **Regrowth** is a comparison,
not a timer: ripe when the clock is `regrow_days` game days past the pick
(strawberries 3 -- 90 real minutes).

- **What a plant gives** is the engine's half of its archetypes.json entry:
  `item` (an items.json id), `yield` [min, max] per plant from its id's
  hash, `regrow_days`, and `look` (size across, leaf / berry / flower sRGB).
- **Drawn** like the mushrooms, on the terrain's root after them: procedural
  meshes built at startup (`build_models`), three variants a species, each
  in three parts -- a rosette of trifoliate leaves on arching stalks (every
  plant), berries hanging at the rim with a calyx (ripe), white flowers on
  stalks (growing back). Leaves are lit as leaves (wrap, through), berries
  glossy and seeded by the BRDF; local lights, the wet world and the flash
  reach them; no shadow cast. A dithered fade over the last 15% of 90 m.
- **The grass clears from under them**: `FoliageRenderer::set_bare_fn`
  lets the bake mark columns bare where a plant stands (the bake's existing
  edit mask), and a newly streamed tile re-bakes the grass under its
  plants. Without it 25-60 cm of meadow hid a 20 cm plant.
- **E** picks the ripe plant under the crosshair within 2.5 m of the head
  (`GameWorld::aim_forage`: the plants first, and a terrain ray only when one
  is in reach, so the per-frame prompt is free when none is), into the
  inventory; a full inventory refuses before the plant is picked.
  Mushrooms (E in caves) go into the inventory too: archetypes.json
  `glow_mushrooms.item`.
- **Saplings BEND and SHAKE, and wear bark** (2026-12-18). A plant's
  instance carries `sway` (forage.h `ForageGpu`, 64 bytes): its crown's
  displacement in world metres, worked out on the CPU each frame
  (`Forage::plant_sway`) from the weather's gust field AT THE PLANT -- a lean
  downwind with the square of the speed, a slower swing about it -- plus a
  struck sapling's SHAKE (`strike`'s push direction, a damped 2.2 Hz whip
  over two seconds); the vertex shader bends each vertex by the square of its
  height up the model. Branches and stones are rigid. A sapling's and a fallen
  branch's bark is the `Bark011` scan (a scan library row claimed in
  `init_builds` beside the firewood's), wrapped by the tube's own radius (the
  kind's fraction) over a seam column; its leaves are kind 8 -- ovate, hanging,
  their teeth cut and their veins drawn in forage.hlsl, paler underneath, each
  its own shade. The shake has been seen only through its arithmetic, not in
  motion.
- **Wood before the axe (v32): saplings and fallen branches** are two more
  species, appended after the strawberry so its ids did not move. A
  species' `form` (engine-side) is `plant` (E picks it, it grows back),
  `branch` (lying on the ground: E picks it, `regrow_days` 2) or `sapling`
  (a ~2.2 m stem STRUCK by any swing, bare fists included: each blow
  shakes leaves out of its crown, the tree's own `leaf` burst, and drops
  `yield` wood at its foot as ONE LOOSE BRANCH per wood --
  `Drops::Shape::Branch`, never merged into a pile and with no collider,
  where every other drop is the log bundle that merges; after `strikes`
  (3) blows it is gone, and `regrow_days` 0 means for good). **A sapling
  says NOTHING** -- no prompt, no message -- by design: that it gives wood
  is meant to be found by hitting one. A struck kind is never picked with E (`aim` skips it) and
  `aim_strike` tests the ray against the stem as a vertical segment. The
  blows a sapling has taken are saved with the picks (`forage.bin`
  FRG2; FRG1 still loads). Branches carry the first placement rule that
  wants something NEAR rather than clear of it: `near_trees_m` (7), every
  plant within that of a trunk and still 1.4 m clear of it; a patch with
  no trunk in reach is rejected first (`FORAGE_NO_TREES`). Measured at
  seed 0's spawn: 56 saplings and 178 branches within 150 m, the nearest
  16 m and 9 m off. Meadows' forage patches went 140 -> 379 /km2.
  `--survival-test` B2 drives it through the window's own path -- the
  fist swung by `hand_tool()`, landed by `land_swing`, each branch taken
  by `pick_up()` -- and asserts the empty prompt, the leaves and three
  separate one-wood branches, with stills `build/forage_sapling.bmp`,
  `forage_sticks.bmp` and `forage_branch.bmp`. `drops.bin` is DROPS002
  (a shape byte; 001 still loads).
- **Stones (v33)**: a fourth species, `stone`, form `stone` -- a loose rock
  34-48 cm across (`look.size` 0.4: bigger than a real stone so it reads
  in grass, and `clear_tops` keeps the sward off 1.3 x its scale, or half
  a metre of meadow hides it whole -- the first still showed only grass),
  picked with E (`[E] Pick up a stone`) and NEVER coming back
  (`regrow_days` 0; picks are the only record, a few bytes each, so
  respawning would buy no memory). 18 m cells, 1-3 a patch, max_slope
  0.9, shore 0.3; meadows 0.55, forest 0.45, wetland 0.25, highland and
  taiga 0.5. Its mesh is an icosphere flattened to half its width, lumped
  and cut by six planes, drawn FLAT-shaded (kind 7 in forage.hlsl:
  mottled, speckled, a little lichen on top). **128 within 150 m of seed
  0's spawn**, nearest 18 m. A stone and wood held teach the stone axe and
  the campfire. `--survival-test` B3 drives the prompt and `pick_up()`
  and asserts the stone never returns; `build/forage_stone.bmp`.
- `--no-forage` for A/B.

### The player character

Walk mode (F10; the window opens walking at the spawn) is third person: Quaternius's **Universal Base Character**
(CC0, `assets/models/Universal Base Characters[Standard]`), male by default,
`--character female`. Chosen over the low-poly girl beside it, which has 36
clips but no licence file, for its UE5-mannequin skeleton (65 joints): the
skeleton most animation sets target. The kit ships no animation; its clips
are Quaternius's **Universal Animation Library** (CC0, `assets/models/
Universal Animation Library[Standard]`, 43 clips on the same joint names).

- **The pack** (`tools/models/pack_character.py` -> `CHR1`): body and a
  hairstyle merged on one skeleton, 1K albedo and (normal, roughness)
  arrays. The kit's hairstyles were bound on the FEMALE skeleton -- 35 cm
  out at the male's head -- so hair vertices are rebound per joint into the
  body's rest pose. Hair textures are a grey mask meant for the kit's own
  shader: tinted in linear light to an authored colour. Normals from the
  kit's OpenGL folder, stored with +y DOWN the texture.
- **The clips** (`ual.anim`, the same packer): the IN-PLACE glb, since
  physics moves the body, resampled to 30 fps; each clip's speed measured
  from the root-motion glb (walk 0.97 m/s, jog 5.36, sprint 8.25, swim
  2.18), and for gaits the frame where the left foot leads (`phase0`), so
  walk, jog and sprint blend IN STEP on one phase.
- **Retargeting at load** (`AnimLibrary::load`): the library's rest pose is
  not the characters' -- up to 17 degrees at the neck (20 on the female),
  limbs up to 8 cm different -- so copying local rotations would bend every
  joint by its rest difference. Each joint's GLOBAL rotation relative to the
  library's rest is put on the character's rest (C = G Lrest^-1 Crest), then
  turned back into locals; bone lengths stay the character's, and the
  pelvis's translation is scaled by hip height (1.035 male, 1.016 female).
- **The animator** (`character_model.{h,cpp}`) picks and blends from what
  physics did -- speed measured from the feet physics moved, on the ground
  or not, in the water or not. Locomotion is idle, then the pair of walk /
  jog / sprint either side of the speed, the phase advanced by DISTANCE over
  the blended stride so feet do not skate; `Jump_Loop` in the air;
  `Jump_Land` after a fall of more than 0.35 s, faded out by speed;
  `Swim_Idle_Loop` to `Swim_Fwd_Loop` by speed. Masked layers over that:
  `Idle_Torch_Loop` on the right arm while a torch is carried, and the
  TOOL'S OWN clip on the upper body (spine up) for a swing, the legs
  carrying on: `trigger_action(clip, len)` takes it from items.json
  (`tool.anim`, `tool.anim_s`), so a weapon can swing differently, and
  `len` plays only part of a clip -- UAL's `Sword_Attack` is 1.533 s and
  holds a SECOND strike after the first, which an axe should not show, so
  the axe plays 0.78 s of it. A library that lacks the named clip falls
  back to `Sword_Attack`; with no library at all the procedural gait plays
  nothing and the blow still lands on time, which is the swing's business,
  not the animator's. The lowest heel or ball is planted on the capsule's
  ground (`foot_drop`), no IK -- capped at 2 cm down with clips: uncapped it
  pulled a run's flight phase 18 cm down and glued a foot to the ground. In
  the water the head joint rides 1.3 m over the capsule's feet (buoyancy
  holds them ~1.3 m under): the swim clips lay the body level at pelvis
  height, which stood on the feet put the swimmer a metre under.
  On foot: a jog (5 m/s) by default, Shift sprints (8), Caps Lock walks
  (1.4) -- near each clip's own speed. A diagonal is no faster.
- **Without the clips** the animator falls back to a procedural gait: every
  delta a rotation about a MODEL-SPACE axis at the rest pose (`apply`), legs
  on gait-lab curves (Winter's walking, Novacheck's running).
- **The draw** (`character_renderer.{h,cpp}`, `character.hlsl`): GPU
  skinning, four joints a vertex, bone matrices model -> world in a root
  SRV (t0), textures at heap [110..111] (t49..t50, a tenth range of the
  terrain's table). On the TERRAIN's root signature after the rocks, in
  every cascade, and in every shadowed local light's faces. Not the
  heightfield GI's top-down map. Double sided, cull none, a back face's
  normal flipped.
- **The body in the lights' shadows** (`record_light_shadow`,
  `ps_character_light_shadow`). The faces are CACHED (a light redraws its
  six only when it moves or every 240 frames), so the body keeps its own
  bookkeeping: a bounding sphere from the skinned joints (+0.3 m), a
  `pose_serial()` that moves when any joint has moved 3 mm, and per slot
  the faces last drawn with the body in them. When the serial changes,
  the faces the sphere is in now AND the ones it was in (to take the old
  shadow out) are redrawn whole at the light's cached position, at most
  `kMaxBodyFacesPerFrame` (12) a frame on top of the lights' own twelve --
  the trees' face constants are 24 now. **The carried torch clears the
  body within `kTorchBodyClear` (0.4 m) of the flame**: it sits 0.28 m
  from the fist, and at 0.3 m the fist's far side still cast a hard black
  blot down the shin. The body darkens what is behind it from a campfire
  and throws a long shadow off a torch, its own far leg included.
  `BIOMES_NO_BODY_LIGHT_SHADOW=1` is the A/B; `--pose-sheet --time 23
  --torch` or `--fire-ground 0.4 1.7` the stills. Cost walking at 1440p
  with a torch and two campfires: 7.92 / 7.98 ms against 7.90 / 7.92,
  99th percentile +0.3 ms. Cost: within noise (`--walk 15 --uncapped` at
  1440p 5.94 ms against 6.08 in first person).
- **The camera** (`main.cpp`, `place_walk_camera`): orbits a pivot 1.55 m
  over the feet at the mouse's yaw and pitch; the wheel sets the distance
  (1.2-18 m, 15% a notch, 4.5 by default) and zooms through to the old
  first-person eye with the body hidden. A physics ray (terrain, trunks,
  rocks) and the heightfield pull it in at once and ease it back out.
  Movement is relative to the camera; the character turns to where it is
  going at 12 rad/s, and to the camera's heading when it swings the axe.
  The axe swings from the head, and the carried torch sits over the right
  fist (`Renderer::set_torch_anchor`).
- `--swim` also writes `build/swim_char.bmp`, the same moment in third
  person (its main still stays first person: it judges the waterline).
- **A BODY INDOORS KEEPS WHAT THE ROOM KEEPS** (2026-12-05, a player:
  *"player character is too bright when indoors"*). The walls of a room
  take their sky and bounce through the surface cache and the room's air
  through the camera's enclosure, but the body asked `ambient_light` --
  the open field's answer -- so a player in a sealed hut was lit like the
  meadow outside against an eye dark vision holds seven stops under it,
  and read as a pale cut-out. `Renderer::light_bodies` casts the build
  layer's own 32 rays against the pieces' boxes at each body's middle once
  a frame (`BuildField::body_light`), and the share it gets multiplies the
  body's whole ambient, exactly as a texel's share multiplies a wall's;
  the lamps arrive the way they arrive on a wall, from their direction.
  It rides in the tint record's spare words, so creatures get it too.
  Measured on the player's own snapshot at 19:34: the body keeps **0.047
  of the sky** where it kept 1.0. Two things it learned:
  - **THE RAY SET IS FIXED, NOT THE FRAME'S TURN.** Turned per frame as
    the camera's is, the body FLICKERED, and with N evenly spread turns
    about a re-rolled one it resonated -- 2.9 levels a frame at one turn,
    19.1 at eight, 5.8 at twenty-four, against 0.32 with the feature off.
    Fixed, the share is a function of where the body stands: 0.288 a
    frame, under the baseline. Eight turns (`BIOMES_BODY_TURNS`), 0.13 ms
    of CPU in a 47-piece room; creatures four.
  - **THE LAMPS ARE ANALYTIC**, dark vision's lesson again: a 1 m panel is
    under one ray in thirty-two, and `emit_at` read 0.7 / 2.1 / 3.1 lux,
    then 0.7 / 1.0 / 1.2, then 0 on successive configurations. L A cos /
    d2 with the boxes' own nearest-hit test for visibility.
  `--no-body-room` (or `BIOMES_NO_BODY_ROOM=1`) is the A/B; the shot
  report's `body room:` line prints the share, the lamps and the cost.
  **A snapshot taken walking now has its body in a still**: `--snapshot
  <dir> --shot` stands the character at the snapshot's feet, where before
  the window placed it 90 frames in, which a still never reaches.
- **Not done**: see gaps.md -- foot IK, starts,
  stops and turns, and the body's light indoors being one point.

### Strand hair (ADR-029)

`docs/adr-029-strand-hair.md` has the research and the reasoning. Frostbite's
system as published, with Indiana Jones's rasteriser, on FXC and Shader Model 5.1.
**`docs/hair-notes.md` is how to make a style** (what each number does, the order to
work in). No editor for now; a preset library for the player comes later.

- **A frame**: `prepare_hair` (renderer.cpp, before any shadow is drawn) moves
  ~1,000 GUIDES a head (`hair_sim.hlsl`), interpolates the drawn strands from the
  three guides of nearest REST SHAPE, and splats them into a 64^3 density volume.
  After the opaque scene `record_raster` writes four ordered layers a pixel
  (`hair_raster.hlsl`) and lights only the strand points seen (`hair_shade.hlsl`).
  `record_hair` lays them over the lit scene AFTER the sea, with depth and motion
  -- hair under the water before it.
- **Everything is relative to the head**: its acceleration arrives as a force and
  its velocity as wind, so a sprint drags nothing and no world coordinate reaches
  a float. The wind is the grass's gust field, less the cave's or the building's
  shelter; rain and water WET it (heavier, stringy, dark, shiny) and it dries.
- **Self shadow is the density volume**, for the sun, every local light and the sky;
  the cascades are read from where the ray leaves the hair. Hair casts into the
  first two cascades and the lights' faces.
- **WITH NO SUN ON IT the sky goes through the fibre too** (2026-12-26, "Sheen from the
  sky" in the Hair group, `--hair-sheen <k>`, 1, 0 the A/B): the ambient alone is the
  same whichever way a strand lies, and hair under cloud was a cut-out. A share of the
  light that ARRIVES (a cave stays dark), from overhead, the brighter horizon and the
  side the hair faces. Not a hero light from the sun: after sunset the key is the MOON,
  and it lit the wrong side. No extra march, +0.007 ms at most. `--hair-test look
  --hair-only shade` (or `shade_dusk` and so on) is the pairs.
- **A FLAME'S LIGHT ON HAIR FOLLOWS THE EYE BY DAY** (2026-12-26, "Firelight by day",
  `--hair-fire-day <k>`, 0.7, 0 the A/B): `l_fire` to that power, for lights with
  `LocalLightGpu::flame`. Torch and campfire always lit hair; by night it is plain, but
  by day the flame is drawn up to the eye and its light is not, and dark hair showed
  none of it. Hair alone: skin and ground still take what is cast. `--hair-test look
  --hair-only fire [--time h]` is the stills.
- **A groom is numbers**: parts (hair, beard, moustache, ridge), each a `region` of
  skin by degrees round and metres up from `centre`, or a `band` along joints;
  lengths, a parting, a comb, clumps, waves; a colour AS SEEN;
  stiffness as spring frequencies (rad/s: sag is g over its square). F12 re-grows it.
- **The kit's sculpted hair is the fallback** (`sculpted_hair`: last in the body's
  indices): the option off, more than eight heads, or a shader that fails -- which
  is a line in startup.txt, not an engine that does not start. The scalp under
  strands takes their colour (the material word's bits 16-23, the tint record's
  `r1.w`).
- **It lies on the body AS DRAWN** (`cs_body_*`, `hair::add_surface`): ~34,000 points of
  the skin, posed each frame, jump-flooded into a 64^3 field of the way out (t63);
  the skull keeps its own finer baked one. Guides and drawn strands are both kept
  out. **Clothes join by `add_surface` and `HairSystem::wear`**: any mesh skinned to
  the same joints. 0.21 ms a head. `--hair-test body` measures it against the posed
  mesh: with capsules 27% of a swimmer's hair was in them, now 0.1.
- **WET it is heavy** (`mass` in hair_sim.hlsl, 2.6x soaked): it sinks out of its
  style and flies less; the weight dries off before the look.
- **Options**: Graphics "Strand hair", "Strand hair density" and "Strand hair close-up
  detail" (`--hair-detail 0..2`: the layer buffer; hair halves its resolution to fit,
  so at 4K a head filling the view is 1/4, 1/2, 1/1 at 2.6, 4.5, 9.9 ms); the tuning panel's
  Hair group; `--no-hair`, `--hair-density`, `--hair-wet`, `--hair-debug 1|2`,
  `--hair-rigid`.
- **The player wears `long_loose`** (60,000 strands of 25 points): locks, waves that
  build to the ends, strays over the face. **A wave belongs to the LOCK**: how far a
  point is moved goes by its place along the lock's middle. By each strand's own
  length neighbours crossed, and long waves read as crimped fur.
- **Trying a style**: `--hair-style <id>` puts any groom on the player, in the window
  or in `--hair-test look --hair-only day`.
- **Cost at 4K**, that style: 0.8 ms in play, 5.1 with a head filling the view.
- **IN WATER it is carried** (`hair_under`, `h_flow`): the style lets go (it is hair
  hanging, and no gravity setting undoes that), slow eddies and the swimmer's own way
  move it, it spreads, and it stops clinging in strings, which is the AIR's doing.
  With the eye under too, hair is drawn AFTER `cs_underwater` and lays its own water:
  before it, a wisp lent its depth to the seabed showing through, a dry bright fringe.
- **A root buffer has no bounds and `||` runs both sides**: `s >= n || seen[x]` read
  past the end and hung the GPU, only once a groom passed 1,048,576 drawn points
  (its dispatch then goes in rows, the last one mostly past the end).
- `tools/profile/hair_shimmer.py`: strands move no more from frame to frame than
  the sculpted hair did (1.78 levels against 1.82 in play).

### Ground cover

Grass blades and clump cards, per biome from the `ground`
block in `archetypes.json` -- presentation only, never in the golden hash or
a save, nothing collides. 16 m tiles of 1 m cells are baked on the GPU as
they come into range (`cs_bake`: the real surface, bisected inside layer 6's
overhang as trees are; slope; river and shore; the blended ground cover; a
canopy factor from layer 8's patch noise, so a forest floor has less grass)
and cached in a 768-tile pool. Every frame `cs_emit` turns
cached cells in the frustum into: blades (5 segments to 22 m, 2 beyond),
full density inside 10 m and thinning as (10/d)^2 to 60 m with each blade
widening by the square root so cover holds, the last blade of a cell
shrinking rather than popping; crossed clump cards 48-150 m, dither-faded
against the blades. Bushes and flowers are the undergrowth's, below. A 6-8 m
tuft noise varies height and density inside a patch. Same sun, shadows and
fog as everything else. `G` toggles it. Cost: +0.3 ms a frame walking
through a meadow (`--walk 15 --uncapped`, with and without `--no-foliage`);
about 24k near blades, 13k far, 13k cards in a woodland-edge still.

The bake kernel is the third time the inlining lesson has bitten: written
longhand -- five heights and three density probes -- it exceeded FXC's 4096
temp registers (X4505). One call site per field function, each in a
`[loop]`, the probes as one loop with a little state machine.

**The ground cover has a depth prepass, as the trees do** (2026-12-13;
`foliage.hlsl`'s `*_kept` tests, `ps_*_depth` and `[earlydepthstencil]`
`ps_*_eq`; `--no-grass-prepass` and the Trees group's "Grass depth
prepass" for A/B). A sward overdraws -- 2.6 shaded fragments a screen
pixel over a 4K meadow -- and every one paid the full shading (PCSS, GI,
the local lights) at about 130 ps, so grass was the costliest system in
the frame. Now every list draws depth only (bit 8 of the draw constant
skips the per-vertex GI, computed apart from the position so the two
passes put every vertex in the same place), then again at EQUAL with no
test. **4K, the bob1 save's meadow: grass 2.65 -> 1.20 ms (0.41 prepass +
0.79 colour), the frame 13.3 -> 11.7.** The picture is the same: 274
pixels of 8.3 M differ by more than 2 levels with the trample held still,
against a drift floor of 864 between two runs of one binary (the trample's
push is integrated on real frame time, so a variant that runs faster
leaves the bush at the player's feet in a slightly different place).

**Tufts.** A placed blade draws THREE (`tuft`, `kTuftMax` in `foliage.hlsl`;
the index ranges hold three strips each): the placed one and two more 2-13
cm off its root (skewed small by u^2 -- every clump the same size across is
as regular as a grid of them), each with its own angle, 65-105% of its
height, leaning out -- one placement reads as a clump. Blades are also 1.4x
as wide. The spawn meadow went from stems over pale ground to a sward.
`--grass-tuft 1|2|3`, `--grass-width <k>`, `--grass-density <blades/m^2>`
(96) and `--grass-distance <m>` (150) for A/B, **and all four are player
options** (Graphics, saved: "Grass density", "Grass thickness", "Blades
per clump", "Grass draw distance").

**Density is the cost; distance is not.** `--walk 15 --uncapped` at
2560 x 1440 at the spawn: density 32 / 96 / 192 is 5.87 / 6.04 / 6.28 ms
against 5.68 with `--no-foliage`, so the slider spans more than the whole
of the default's 0.36 ms -- the near list holds one entry per blade
INSTANCE and each draws `tuft` of them. The distance over its whole range,
50 / 150 / 300 m, is 6.04 / 6.05 / 6.08: blades thin as 1/d^2 and the far
ones are 2-segment and sub-pixel, so reach buys resident tiles (88 / 424 /
1388 of the 1536 pool) and almost no frame time. It is a look knob here;
on a smaller card it is not.
Cost walking at 2560 x 1440: all ground cover ~1.0 ms (5.19 with
`--no-foliage`, 6.23 before); tufts of 3 +0.26, with the width +0.32,
tufts of 2 with the width +0.18. Tinting the terrain under grass toward
the sward (a 256 m grass map from the cells, read by the terrain shader)
was built and judged not to look right; left for a later quality pass.

**Every blade takes its own height and width** (`kTallMax`, `kWideMin` /
`kWideMax` in `foliage.hlsl`), from the blade's own seed in `vs_blade`
rather than packed: `b.a`'s 32 bits are all spoken for and `pad` carries
the trample push, so there is nowhere to put either, and a hash is free.

- **Height: up to 2x what the biome asked for, skewed by the CUBE**, so
  most blades stand as they did and a handful tower -- about a fifth clear
  1.5x and a fifteenth 1.8x. A meadow reads as grass by its stragglers; a
  uniform lift is just a taller lawn. It is applied AFTER the height is
  unpacked, so the 255 cm that byte holds is not a ceiling on it (wetland's
  1.15 m reeds would otherwise clamp).
- **Width: 1.5x to 2x**, where every blade in a biome used to be exactly as
  wide as every other -- only `narrow` and the distance widening moved it,
  and neither varies blade to blade. The player's "Grass thickness" still
  multiplies on top, so a slider already pushed up is now pushed up from a
  base 1.75x wider.
- **The cull bound had to grow with it.** `cs_emit` bounds a cell by the
  biome's own `hhi`; a straggler is twice that, and without `hhi * kTallMax`
  in the sphere it pops at the screen's edge. Clump cards take `kCardTall`
  (the mean boost, 1.25) so the sward does not lose height at the hand-over
  from blades at 48-60 m.
- **Cost: +0.16 ms** walking at 2560 x 1440 (6.26 against 6.10), the
  foliage pass 0.305 -> 0.421 ms in a still. The pipeline statistics say
  why and agree with the arithmetic: the ground cover's pixel-shader
  invocations went 0.545 to 1.134 per screen pixel, which is the 1.75x mean
  width times the 1.25x mean height. Near blade instances rose 11270 ->
  12146, all of it the wider cull bound letting edge cells in.

**The draw distance is ONE number and the near distances are CLAMPED, not
scaled** (`FoliageSettings::set_range`): card_far is the slider, blade_range
is min(60, m - 10) and card_near min(48, blade_range - 12). Where blades
hand over to cards is tuned, not a ratio of the reach -- `cs_emit` thins
them as (near_radius / d)^2 and widens each by the square root, and the
widen caps at 4, so past ~40 m they stop covering the ground, which is what
card_near 48 is for. Scaled proportionally (the first version, built and
shot) 300 m stretched blades to 120 m where they are far too sparse, and
50 m put the crossed cards at 16 m, where they read as dark Xs on the
ground. Clamped, the near field is the shipped one from 70 m up -- 150 and
300 m draw the same 7726 far blades and differ only in cards (4556 against
10256) -- and under that the bands compress, the cross-fade keeping 12 m
and the cards' own band 10. Setting `blade_range` alone is what the one
number exists to prevent: at 30 it leaves the 30-48 m ring bare. Bushes
reach with the rest (130 m of the shipped 150), and the slot pool is sized
for the slider's top rather than the default (kPool 768 -> 1536, ~14 MB).

**Things standing in the ground cover push it aside, and grass stays laid
over** -- the trample map, `engine/foliage/trample.{h,cpp}`,
`shaders/trample.hlsl`. `--trample x0 z0 x1 z1 r s` presses a path for a
still, `--no-trample` is the A/B.

- **The state lives in the WORLD, not in the blade.** A blade is a pure
  function of its cell and nothing about one is stored, so the memory of
  being trodden on is a texture: 2048^2 of RGBA16F at 10 cm texels, 204.8 m
  across the camera, 33.5 MB. Each texel holds a push vector in the wind's
  own measure -- a tip displacement as a fraction of a blade's height, ~1
  being lying over -- so `vs_blade` bends, shortens and leans by it without
  knowing which pushed it.
- **TOROIDAL, which costs nothing on the reading side.** World texel w lives
  at w mod N; N is a power of two, so the wrap is a mask in the kernels and
  the read is `frac(world.xz / kMapMetres)` through a WRAP static sampler --
  no origin is passed to a shader at all. Following the camera clears only
  the strips that scrolled in. The near field's occupancy volume does the
  same thing for the same reason.
- **The push IS the flatten, read at age zero.** `cs_splat` writes the same
  vector into both pairs of channels and `cs_decay` fades them at different
  speeds: the fast pair (xy, tau 0.12 s) is what a bush reads, so it is
  shoved aside and back upright a moment later; the slow pair (zw, tau 18 s)
  is what grass and the clump cards read, so a trail stays. Something
  standing still re-stamps its texel every frame and both stay full, which
  is the "pushed while on them" case with no special handling. **Two decay
  rates, not two systems.**
- **The recovery time is bounded by the map, not by taste.** Anything that
  scrolls past the edge is forgotten, so a trail that outlived the window
  would pop. 102 m from the camera to the edge is ~20 s at a jog, which is
  what tau 18 s sits under. Longer trails need saved world-space state,
  which is a different and much larger feature.
- **It rides in `Blade`'s spare word.** `cs_emit` samples the map at each
  blade's root and packs the push into `pad` as two snorm16 -- `b.a`'s 32
  bits were all spoken for and `pad` had none, which is exactly the room
  needed -- so no list grew, the vertex shaders only unpack, and clump cards
  and bushes get it free off the same struct. The push is a function of the
  root, not of where you are up the blade.
- **A stamp is a swept CAPSULE, not a disc.** The player's is last frame's
  feet to this frame's. Stamped as a disc, a log at 10 m/s leaves 16 cm gaps
  at 60 Hz -- a dotted line at 10 cm texels. The rain draws a streak as the
  path over 45 ms for the same reason. A capsule longer than the splat's
  fixed 6.4 m footprint (a felled log is ten metres) is cut into pieces on
  the CPU, so the kernel keeps one dispatch per stamp.
- **Two stamps can race for a texel** -- two feet 20 cm apart -- and the
  answer differs by less than a pixel either way, so it is left alone
  rather than paid for with atomics on a packed format.
- **Cost: 0.025 ms** at 2560 x 1440. The map's own passes are 0.012 ms a
  frame (max 0.082, the frame in eight the fade runs: a sweep of 4.2 M
  texels is 34 MB read and written, which is more than the whole of the
  ground cover if it ran every frame), and the read in `cs_emit` takes the
  foliage pass 0.280 -> 0.293. Walking at 1440p 6.10 ms with and without; a
  900 m flight at 60 m/s holds 0 holes, which is the toroidal scroll under
  the worst movement there is.
- **A still can show no trail**, because a trail is history and nothing
  walks during one: `--trample` HOLDS a path, re-pressed every frame, the
  way `--dig-row` digs before it shoots.
- **What stamps it**, all from `stamp_trample` in main.cpp, which
  `publish_character` calls once a frame in every mode that has a player:
  the player's feet, the twelve nearest creatures within 60 m (blades draw
  no further, and past that a trail is under a pixel), and every felled log
  and stump within 70 m. A creature's width is the body capsule combat and
  the navmesh already use (`body_capsule`: small 0.3 m, human 0.4, large
  0.6), so a bigger one lays a wider path with no number of its own. A log
  presses at the full lean every frame it lies there, so the grass under it
  stays flat while it is there and comes back when it is moved.
  **The order is the budget**: 64 capsules a frame, player first, because
  `add` stops when it is full and the player's own trail is the one nobody
  would forgive missing. Fell twenty trees in one place and the creatures
  stop stamping before the player does.
- **A rolling log needs no sweep, a creature does.** A log moves
  centimetres a frame, well inside its own radius, so consecutive stamps of
  its axis overlap; a creature at a run moves 8 cm against a 0.4 m radius
  and is swept from last frame's place, as the player is. A creature that
  froze and thawed elsewhere would otherwise draw a line across everything
  between, so a jump over 3 m stamps a point instead.
- **Not done**: the forage plants read nothing (they are a different
  renderer); the fade is a plain exponential, so grass starts recovering at
  once rather than holding and then springing back; nothing is saved, by
  choice.

**Half of every meadow was drawn BLACK, and it read as "the grass is laid
out in a grid".** `vs_blade` tilts each blade's normal up by 0.9 so a sward
is lit as a surface rather than as a thicket of vertical strips each in its
own shade; `ps_blade` then turned the normal to face the eye with
`if (!front) n = -n`, which negated that tilt as well and pointed it DOWN on
every blade the camera sees from behind. No sun, no sky: at 11:00 in the
spawn meadow about half the blades came out near black, in the 3-blade fans
they are placed in, which is exactly what rows of dark clumps look like.
`n.y = abs(n.y)` after the flip -- the length is kept, so nothing is
renormalised. Walking cost unchanged (6.02 / 6.05 ms against 6.05 / 6.05 at
2560 x 1440). It was found by looking at a still, not by a metric; it had
been there since the blades were written.

**The placement is NOT a grid, and the obvious fix makes one.**
`tools/profile/scatter.py` is the instrument -- `tiling.py` answers a
different question (does the same CONTENT repeat, which a scatter never
does, so it reads ~0 either way and cannot see this at all). From a
straight-down still it reports the power on the lattice's axes against a
ring of the same radius: 1 is nothing lined up. The shipped scatter --
`ceil(want)` blades per 1 m cell, each uniform within its OWN cell -- reads
3.91 on the axes against 3.70 on the diagonals, which is nothing. **A
jitter of exactly one cell cancels at the lattice frequency** (the cell's
box transform is sinc(1) = 0), so an equal count per cell is a blue-noise
scatter, not a grid. Two "fixes" were built and measured and are gone:
spilling the blades over 1.5 cells so neighbours overlap breaks that
cancellation and reads **21.75**; a per-cell random density multiplier is a
1 m square wave in its own right and reads **17.26**. What is left of the
quilt under a sward is AO and the contact shadow pooling under each clump
(`--no-ao --no-contact` removes it), which is the light being right.

**What grounds a sward is the blade's OWN root shade, not the AO pass**, and
the arithmetic says why before any tuning does. A blade read as floating over
a floor the grass itself had darkened, and the AO view shows that exactly:
over a meadow the blades come out near white and the ground between them grey
(`--post-debug 1`). Three measurements, on the near sward at the spawn
(`--cam 736 0 -288 0.9 -0.45 --ground --ev100 10 --time 12`), against the same
view with `--no-ao`:
- **The AO pass does see the sward**: the buffer reads **0.50** raw there. It
  was the flat 0.4 weight (`scene_out`'s ambient alpha) letting 8% of it
  through, so AO was worth **-1.8%** of the sward's luma -- present, and under
  the eye's threshold.
- **It could never be worth much**, which is the thing to know before anyone
  reaches for that knob: the weight scales the AMBIENT only, and ambient is
  **25% of a sunlit blade's light** (27.2 against 80.3 nits, `--post-debug 6`
  and `7`). The whole AO pass at full weight is a tenth of a blade, and on
  grass the sun actually reaches it is worth **-0.1%**. The contact shadow,
  which multiplies the other 75%, is already worth -6.0% there against AO's
  -1.8%.
- So the AO weight is now the HEIGHT up the blade (1 at the root, 0.15 at the
  tip, cards the same so the 48 m handover does not step): the flat share had
  been tuned against the one failure a sward has -- blade-on-blade occlusion
  at the tips, everywhere, which read as mud -- and paid for it at the root,
  where the occlusion is honest. **-2.7%**, and the roots darken in the AO
  view.
- **The lever is `ps_blade`'s own root-to-tip shade**: it reaches the sun as
  well as the sky, and it does not need a blade to be wide enough for a depth
  buffer to resolve, which at about a pixel it is not.
- **And it is TWO numbers, not one, because a sward blocks the sun and the
  sky differently.** Deepening the single old factor (0.5 -> 0.28) was worth
  -5.7% over the near sward -- but split by whether the sun reaches the pixel,
  that is **-7.9% on shaded grass and -1.9% on sunlit**, which is exactly
  backwards: it read in the shade and did nothing where the light is and the
  sward most wants grounding. The sky arrives from a whole hemisphere and is
  thinned gradually down through the canopy; the SUN arrives from one
  direction through the same depth of blades and near the ground is simply
  gone. So `shade_foliage` takes `ao` and `ao_dir` apart (`ao_dir < 0` means
  "the same", for every caller with no sun-specific answer), and a blade is
  `lerp(0.30, 1, pow(t, 0.95))` for the sky against `lerp(0.06, 1, pow(t,
  1.7))` for the sun -- Beer-Lambert through the sward, 6% of the sun left at
  the root and a quarter by mid-blade. **-9.9% sunlit, -14.0% shaded.** Clump
  cards take the same pair a shade gentler (0.32 / 0.10), since a card is a
  clump rather than one blade's foot and the two cross-fade over 48-60 m.
  Walking at 1440p **6.38 ms against the shipped 6.44** -- the whole change is
  four lerps and a branch.

### The undergrowth: bushes, ferns and wild flowers

`engine/foliage/undergrowth.{h,cpp}`, `undergrowth_mesh.cpp`,
`shaders/undergrowth.hlsl`; archetypes.json's `undergrowth` block (17 kinds)
and each biome's own `undergrowth` map; built 2026-12-22, not yet played.
`--bush-test` is the guard. It replaced foliage.hlsl's GPU bushes and the
coloured blade tips that stood for flowers.

- **Placed on the CPU**, because a bush can be struck: the swing, the save and
  the picture must agree on which one. A pure function of its candidate cell
  (32 m tiles, two workers, patches and shade from the tree rolls), standing on
  the real surface, clear of trunks, rocks, forage and claimed ground, and
  gone from dug or built-over ground. OUTSIDE the golden hash: retuning it
  moves no world. A mistyped key or biome entry is refused.
- **A BUSH BREAKS** (`strike_bush`, a kind with `health`): any swing, bare
  fists included (12 health: two punches, one blow of any axe), shaken leaves
  a blow, then a burst of leaves and twigs, a rustle and a snap, and ONE loose
  branch worth one wood. It never grows back: broken ids are the world's
  (`bushes.bin`, kinds by name; a missing file is none broken). Everything else
  is decoration and a swing does not see it. **An axe swung at a tree takes
  the bushes in its wedge too**, which `--fell` had to learn.
- **The cards** (`tools/textures/build_foliage.py`, `assets/textures/
  foliage.json`): photographed single leaves laid out as sprigs, with fern
  fronds and flowers drawn; colour, normal, coverage and a THINNESS channel.
  Its mips keep their coverage, or a far bush thins to twigs.
- **Light goes through them, at two scales.** A leaf passes light by its
  thinness, with a forward lobe round the sun, so veins show against it; a
  CROWN is an ellipsoid of leaves, and what the sun loses on the straight way
  through it scatters: Beer-Lambert along the chord to the light, with one
  shadow tap where the ray leaves the crown. `--plant-through 0
  --plant-scatter 0` is the A/B: against a low sun a bush goes nearly black.
- Three levels a bush, two a plant, cross-faded; a depth prepass and an EQUAL
  colour pass; casters in the first two cascades and the lights' faces; motion
  vectors; the grass's own wind and trample map; a struck bush shakes.
- **A tile landing in a world with a HUT in it held a frame for half a
  second** (found in play the same day). Whether a plant is built over is
  asked of a COLUMN, and `Structures::any_in_box` looked up every 8 m cell of
  a box 200 km tall: 25,000 hash lookups a plant. It walks the built cells
  when they are fewer (0.05 us; `--build-test` 18 guards it) -- the brick
  store's `bricks_in_box` lesson, again. The grass bake asked the same way and
  paid 40 ms. **Every timing before it was in an EMPTY world**: time streaming
  with a real save (below).
- **Never read an upload heap, again**: `g.tint[c] *= b` on a mapped instance
  cost 0.8 ms of CPU a frame for 1,000 plants. Built on the stack and copied,
  the whole gather is 0.2 ms.
- **Cost** at 3840 x 2160 against the old bushes, main built beside it: the GPU
  frame 10.51 ms against 10.62 at spawn, 11.96 against 12.15 in a forest; the
  pass itself 0.06-0.20 ms, its shadows 0.02.
- **The old bushes had never drawn 10 of their 18 leaf cards**: the index
  buffer's VIEW was still sized for the fourteen-card bush before them.
- **"Bush detail distance"** (Graphics, 15-120 m, saved; `--plant-detail <m>`,
  `UndergrowthLook::detail_m`): where the full mesh hands over; a bush's
  coarsest starts 2.8x further, and its casters' levels move with it. **60 m
  since 2026-12-22, was 15**: at 4K the pass goes 0.12 -> 0.24 ms (FSR 67%);
  native, 0.24 at 15, 0.27 at 40, 0.35 at 80 and 0.37 at 120, the frame within noise.
- Graphics options "Bushes, ferns and flowers" and "Plant density" (bushes are
  exempt from it: they are gameplay); the tuning panel's Plants group;
  `--no-undergrowth`; `--plant <kind> <ahead> <side> [variant] [scale]` and
  `--plant-sheet` stand kinds up in a still.

Dug ground grows nothing: see Digging, below.

### Digging (right mouse)

Right click digs where the screen centre (the HUD's crosshair) meets the
ground, held it digs every 0.2 s; `,` `.` step the radius 0.5 m (ONE edit
voxel) to 8 m (Shift + `,` `.` is exposure now). `GameWorld::dig_aimed`
marches `edited_density` -- the edit store at each lattice corner, else
the field at the 0.5 m voxel, trilinear between: what LOD 0 meshes -- so a
second click digs deeper into the first hole. It centres the sphere on the
nearest SOLID lattice point half a voxel past the hit, so even the smallest
dig removes rock. `--shot ... --dig-row` digs
one of each size across the view before the still and writes
`<shot>.dig.txt` (hit, centre, voxels written, ms, how far the ray now
goes). Two edit-store fixes came with it: `edit_sphere` measured each voxel
from its middle while the mesher reads it at the lattice POINT (every edit
sat a quarter voxel towards +xyz), and it wrote exactly 0 on the rim and
overwrote earlier edits.

**A dig writes a signed distance, not a fill value.** Every lattice point
inside the sphere and within `kEditBand` (1 m) outside it becomes the union
of what was there and the sphere: min(old, d - r) for a dig, the reverse
for a fill; a point it does not change is not written. It used to write
the inside only, as -strength x (1 - t^2) held under -5 cm, so the rock
point beside it kept the FIELD's value -- metres, under ground -- and every
surface vertex landed beside the air point: dug walls in half-metre steps,
blocky rims, and a toothed waterline wherever the sea crossed a wall. Now
the surface lies where the sphere's does, between lattice points. Signs are
unchanged everywhere, so the flood, sky access, physics and the near field
label exactly as before. `old` is the edit store's value, else the field
(`base`, a batch callback, spread over every core past 256 points); a
point more than kEditBand inside the sphere asks nothing, since no surface
can cross an edge it ends. The column map (grass, settling trees) marks
only points written as air: the band's rock stays rock. Cost
(`--dig-row`): 0.3 ms at 0.5 m, under 1 ms to 3 m, 1.2 ms at 4 m, 3.7 ms
at 8 m (asking the field everywhere, single-threaded: 30 ms). Saves load
as before; old edits keep their steps.

**A dig does not write the sky** (2026-12-08, ADR-015's crater spike). A
point the store does not own, lying `kEditBand` over
`SeedGround::air_above` -- the column's sampled height, `column_band`'s
margin, and the overhang reach of the biomes actually blended there (0
over a meadow, where `column_band` pads the world's whole 30 m) -- is air
before a dig and air after, with every lattice neighbour air too, so it is
neither asked about nor written. A dig sphere's inside was written whole,
sky included, and a crater's sphere is ~95% sky: a 90 m crater was 4,147
bricks against the GPU pool's 1,024, 89% of them nothing but air, and
thrashed the pager until the remesh never finished. Now 446, and the edit
reports the box it WROTE (plus a voxel) instead of the sphere's, so the
streamer, the navmesh and the light faces are not told the sky moved.
`GameWorld::last_dig_box` hands it on. It also stops a dig baring the grass
round its hole: sky points written as air marked their columns, which
cleared a ring out to the sphere's radius over ground nobody touched.
`BIOMES_DIG_SKY=1` is the A/B; an underwater dig row is pixel-identical
either way. `--crater-test [diameter] [depth]` (`--crater-at x z`) is the
instrument: one crater-sized dig at the spawn, timed through the overlay,
the GPU bricks, the remesh, the navmesh, the sky-access flood, the trees
that settle into it, and a save and load, into `build/crater_test.txt`
with `crater_before.bmp` / `crater_after.bmp` (`--no-trees` to see the
bowl). ADR-015 decision 7 has the table.

**A big dig is planned on a WORKER and written on the main thread**
(`GameWorld::dig_async`, `finish_async_dig`). `edit_sphere` is two halves
now: `BrickStore::plan_sphere` only reads -- what is there, the field where
it matters, the roof test -- and lists what to write; `apply` writes it,
looking each brick up once per run of sixteen and the grass's column map
up once per column, where it was four hash updates a carved voxel. Nothing
may write the store between the two, so `dig()` and `load_edits()` finish a
plan in flight first. The plan's field batch runs on a QUARTER of the cores:
on every one it starved the frame beside it (50-63 ms against 8), on half
still one run in two. The plan's walk also stops at the sky bound (or the
top of any brick the player already owns there), so a 75 m sphere no longer
visits 27 million lattice points to write one. A 90 m crater: 131 ms on the
worker, 9 ms of writing on the main thread, against 145 ms in one frame
synchronous. Whatever lives outside the renderer is told when it LANDS
(`breach_frame` in main.cpp: the navmesh from `last_dig_box`).

**ZEUS' BOLT, F11** (ADR-015's breach; a debug key until the progression
script calls it): `breach_strike` puts, on one frame, a summoned lightning
strike where the crosshair meets the ground (`Renderer::summon_strike`, no
storm needed), `TreeFelling::blast` (see Felling) and a 90 m x 15 m crater
on the worker, which lands under the flash. `--crater-test` drives the same
function; `--crater-sync`, `--crater-no-bolt` and `--crater-no-blast` are
its A/Bs, and `--crater-stills` adds the bolt, the blast at 0.75 s and
top-down views (a capture renders dozens of frames, so the stills are off
when the times matter).

**A dig keeps a roof thinner than the lattice.** A dig that stops 1-40 cm
under the surface leaves rock no lattice point holds -- carved on one side,
air on the other -- and drew as a hole in the ground it never reached
(a dug pit's rim on the beach). Before a rock point is carved, each neighbour that is
air and outside the sphere is asked where, along the edge between them, the
sphere's boundary and the ground's surface cross; if the sphere's comes
first, rock remains there and the point stays rock, so the roof is drawn a
voxel thick. A dig that does break through carves as before; so do the
player's aimed digs, whose sphere holds the point they hit.

- **Grass goes where an edit reaches the ground.** The edit store keeps a
  derived map (`BrickStore::column_top`, rebuilt on load, not saved): per
  0.5 m column, the highest edited lattice point that reaches it. Each
  foliage bake gets that for its tile (t3, 32 x 32 floats) and marks each
  1 m cell's four quarters bare where the top is within 1 m of the
  generated ground (`Cell.bare`, now 28 bytes). `cs_emit` drops the blades
  in a bare quarter and any card or bush in a cell with one. A dig
  re-bakes the resident tiles under it, in their own slots, before the
  frame's new tiles (`FoliageRenderer::invalidate_box`; a load re-bakes
  all). A one-voxel pit bares a metre square. A tunnel more than a metre
  under the grass leaves it.
- **Trees drop straight down to the new ground** (`GameWorld::settle_on_ground`).
  A standing tree whose trunk column an edit reaches within 1.5 m of its
  base is checked once per edit generation (`BrickStore::generation`):
  `ground_below` marches the edited field down the trunk's axis from half
  a metre over the generated base. If that ground is more than 10 cm lower,
  the tree falls from rest under gravity and lands there, upright: not
  physics. `TreeField::set_base` overrides by id, so `standing()` carries
  the new base to drawing, shadows, the canopy map and felling. It also
  persists across tile re-streams. Ground that comes back (a load) lifts it
  at once. Felling rebuilds a trunk capsule whose tree moved
  (`collider_y_`), so a sunk tree blocks and chops like any other.
- **Rocks drop too** (`GameWorld::settle_rocks`, `RockField::set_drop`),
  by the LEAST ground lost under nine points of their footprint: the
  middle and a ring at a third of their size. Each point compares the
  generated field with the edited one (`ground_below(..., with_edits)`), so
  an outcrop undercut on one side stays put, held up by the rest. Both `y`
  and `ground` move. The rock renderer rebuilds a moved rock's body
  (`collider_y_`); the draw reads the list every frame anyway.
- `engine.exe --dig-settle` is the test, `build/dig_settle.txt`. Tree: a
  3 m sphere under the nearest fellable tree to spawn. It checks the drop
  (3.87 m in 0.88 s; free fall predicts 0.89), the landing height, a ray
  at the new base hitting a prop, and felling from the bottom of the hole
  (`build/dig_tree.bmp`). Boulder: the nearest over 1.5 m, a hole under
  its whole footprint (3.48 m boulder: 3.35 m down in 0.83 s, free fall
  0.83). A ray down its axis must hit a prop at its NEW top: it hits 6 cm
  under, as `--walk`'s undisturbed probe does (`build/dig_rock.bmp`).
  It also counts frames from the dig until every chunk it threw away is
  redrawn: 1.
- **A dig swaps its chunks, it does not cross-fade them.** `invalidate_box`
  used the LOD change's hold: the old mesh stayed until the remesh, then
  the two dithered over 16 frames, so every hole arrived ~18 frames
  (0.3 s) late whatever its size, and faded in. Now an edited key goes on
  `edit_swap_`, and `plan_work` frees its held mesh and draws the new one
  the frame it is meshed (`edit_swaps_pending()`).
- **Skirts over dug ground.** Every chunk-border cell hangs a curtain two
  voxels into the rock to hide gaps between LOD levels. Under natural
  ground that is always buried. After repeated small digs the rock can be
  a lip a voxel thick. Undercut, its normal points down and the curtain
  climbs out into the air. Thin, it pokes through into the next hole.
  Those were the spiky fins with stretched streaks (a vertical face shaded
  with its vertices' "up" normals). `cs_vertices` now drops the skirt of an
  EDITED border cell unless it goes down and neither its middle nor its
  end is in dug-out air. `--shot ... --dig-burst <n>` hammers the view's
  middle with n small digs (0.5-1.5 m, fixed sequence). With
  `--mesh-debug 1` at spawn (`--cam -96 32.5 -440 0 -0.55`, over two chunk
  borders) the visible curtain went from 1427 pixels to 0, with 0 cracks.
  A LOD seam over dug ground can show a sliver now; coarse levels
  point-sample the edits and disagree with LOD 0 there anyway.

### The frame: HDR targets and the post chain

Scene shaders write TWO R16G16B16A16F targets through `scene_out.hlsli`: the
sun's direct light, and everything else (sky, bounce, fog). Then
`post.hlsl`: horizon-based AO at half resolution from depth; a composite of
direct x screen-space contact shadow (a 0.5 m march towards the sun through
depth, for small occluders the cascades are too coarse for) + ambient x AO; TAA (Halton 2,3 jitter over 8 frames, reprojection by
depth with the unjittered previous matrix, YCoCg variance clipping, 1:9
blend); the exposure meter; then exposure, a light contrast-adaptive
sharpen and AgX into the back buffer. Y / O / J toggle TAA, AO and contact
shadows. A still renders 16 frames so TAA converges. Cost: ~0.3 ms a frame
at ground level, 0.09 of it the effects.

**AO has a strength** (Graphics, "Ambient occlusion strength", 0.25-4, 2 by
default since 2026-12-23, saved; `--ao-strength <k>`): a power on the openness
in the composite, 1 being as computed. It darkens the AMBIENT alone, so it
shows in shade and corners and hardly at all in the sun.

**The contact march must not find its own surface.** It started 2 cm
along the light, so on any slope a low sun grazes it hugged the surface
for its whole length, and the depth buffer -- one depth a pixel, ~15 cm
wide at 60 m -- came out "in front" of it in pixel-sized steps: a field of
dark squares in bands. Now it starts 1.5 pixel footprints above the surface
along the depth buffer's own normal (`normal_at`), a hit must clear the
surface by more than a footprint (`wet.z` carries the pixel angle), and the
effect fades where N.L is under ~0.14, which the cascades already darken.
It was most of the cascades' flicker too: the close-floor `--shake 60` view
went from 1.77-3.50 mean luma change a frame to 0.51-1.04 (RT's denoised
shadow, before its removal, 0.76-0.95). Walking cost within noise.

### Depth of field (Valheim's kind, 2026-12-19)

`post.hlsl`'s DoF section; ON by default, strength 0.5 (chosen in play).
Graphics options: "Depth of field", "Depth of field strength", "Nearest
focus" (Valheim's own default, 50 m), "Furthest focus" (6000 m, up to the
far plane's 16 km), all
saved. **Every headless mode has it OFF** (they measure other things, and
an autofocus and a blurred sky only add drift to their pixel comparisons);
`--dof` puts it in a still, as the player sees it. The tuning panel's "Depth of
field" group has the focus time (0.3 s), the largest blur (2.5% of the
height) and a fixed focus. Flags: `--dof`, `--dof-strength`, `--dof-min`,
`--dof-max`, `--dof-focus <m>`, `--dof-max-blur`, `--no-dof`; `--post-debug
8` paints the blur's share red and the focus band blue. Every shot report
has a `depth of field:` line with the focus it chose.

- **After TAA and the meter, in linear HDR**: `cs_dof_focus` (one group,
  an 8 x 8 grid over the middle of the view, a geometric mean of the
  depths, eased in log distance, into `u_expo[3]`, which the live readback
  now copies too), `cs_dof_prefilter` and `cs_dof_bokeh` at half resolution,
  and `ps_final` lays the result over the sharp image by the full-res
  pixel's own radius. Heap `kDofSrv` / `kDofUav` (t18-19, u7-8).
- **Far field only**: what is nearer than the focus stays sharp, as in
  Valheim. The gather scales 61 taps to the pixel's OWN radius and keeps a
  tap only where ITS radius reaches back, and the prefilter weights each of
  its four pixels by its share of the largest radius -- so nothing in focus
  haloes the blur behind it (checked on birch trunks against a blurred wood).
- **The curve is Unity's built-in one, 1 - F/d, not a thin lens's**: the
  horizon blurs by `strength` x 1% of the height whatever the focus. A
  thin lens (1/F - 1/d) was built first and, focused on a hill 1 km off,
  left every pixel under a quarter-pixel of blur -- Valheim's still softens
  what lies beyond.
- **Looking at the sky focuses on it.** The sky stands at `kDofSky` (30 km),
  for its blur and its focus alike: at infinity it took the whole blur at any
  finite focus, so no slider could sharpen it. "Furthest focus" limits land
  and sea alone. The sky is the target when it is over 60% of the patch (40%
  to stay), and is left out of the mean otherwise, so gaps in a crown do not
  pull the focus past the trees.
- **The autofocus looks past the player**: `place_walk_camera` hands
  `set_dof_ignore` the camera's distance + 0.8 m, since the camera looks at
  the pivot over the head. A still (no walk) ignores nothing.
- **Cost** at 3840 x 2160 in a wood focused at 35 m: the pass 0.38 ms, the
  frame 9.45 -> 9.76 ms.
- **Not done**: no near-field blur; the gather's per-pixel turn is fixed in
  the screen (after TAA nothing would average a moving one); not yet played,
  so the focus time and strength are first guesses.

### Motion vectors (ADR-024 phase 1)

`engine/render/scene_targets.h`, `shaders/motion.hlsli`, post.hlsl's
`cs_motion`; `--no-motion` A/Bs the movers, `--post-debug 9` paints the field
(red and green the motion in pixels, 0.5 still, a full step per 8 px; blue
where a surface wrote its own).

- **A fourth scene target, MOTION** (R16G16_FLOAT): uv now minus uv last
  frame, jitter excluded. Every scene pipeline declares the four through
  `scene_targets::declare(pd, writes_motion)` -- a blended pass (splats, the
  additive particles) passes false and leaves the motion under it alone. A
  pipeline reused for a pass with fewer targets must set `RTVFormats[3]`
  UNKNOWN too, or creation fails.
- **A static surface writes `kMotionStatic`** (16384, scene_out's default)
  and `cs_motion` fills in the camera's motion by depth after the sea, into
  `motion_full_` (heap `kMotionFullSrv`, t20 in the post table; the raw
  target is t10). TAA takes the NEAREST depth's motion in the 3x3.
- **A mover's vertex shader projects where it is and where it was**, both
  RELATIVE TO THIS FRAME'S CAMERA, through `l_mv_now` / `l_mv_prev`
  (ShadowConstants, composed in double in `record_shadows`), and its pixel
  shader writes `motion_uv(now, prev)`. One function works out each mover's
  displacement for both frames (`tree_vertex_offset`, `blade_tip`,
  `wind_at_t`), fed last frame's clock and wind (`prev_time`, `prev_wind_v`,
  `prev_wind_drift`). Skinned bodies keep last frame's bones in the second
  half of their block (`kBlockRecords`), found by a stable id
  (`set_creatures`' `ids`); felled pieces, drops, forage and the raft's parts
  keep last frame's transform in their instance (`prev_pos`, `prev_rot`),
  remembered by id. Particles and motes go back along their velocity by the
  frame's step (`l_mv.y`).
- **The sea writes static motion over what it covers** (a second target on
  its pipeline, so the motion target stays a render target through
  `record_water` and is turned into a read just before `cs_motion`).
- **The second evaluation is in a uniform branch** (`lit && depth_only < 0.5`
  in trees.hlsl, `fol_motion()` in foliage.hlsl): never in a prepass or a
  shadow pass, so the prepass's depths stay the colour pass's bit for bit.
- **Checked against the next frame**: warping a raw frame by the field cuts
  the error on moving pixels 7.14 -> 5.20 levels (9.51 the wrong way round);
  ADR-024 says how it was measured. Cost: `cs_motion` 0.15 ms at 4K; the movers'
  second evaluation unmeasurable (walking 6.19 / 6.23 ms against 6.18 / 6.18).

### The render size (ADR-024 phase 2)

- **Two sizes in the renderer**: `rw_` / `rh_` (`render_width()`) is what the
  scene and the post chain up to TAA draw at; `width_` / `height_`
  (`width()`) is the window's -- the swap chain, the meter, depth of field,
  `ps_final`, the UI, a still's BMP. **A new pass sized from the screen must
  pick one**: anything that draws into or reads the scene targets, depth or
  the motion field is the render size, and so is anything measured in
  "radians a pixel" or a least pixel width.
- **`cs_upscale`** (after TAA, into `upscaled_`) resamples to the window:
  Catmull-Rom, clamped to the four nearest texels. Not dispatched at a scale
  of 1, where `metered()` reads TAA's history as before. The passes after it
  read through `metered(p)` and map to the render size with `to_render(p)`;
  PostConstants' `width` / `height` / `inv_size` are the render size and
  `out_w` / `out_h` / `out_inv` the window's.
- **The scans' samplers take log2(render / window) of mip bias**
  (`write_scan_samplers`, rewritten with the GPU idle when the scale changes).
- **Graphics, "Render scale"**: 50 / 59 / 67 / 77 / 100%, FSR's ratios; saved
  and live. Every shot report has a `render:` line. Walking at 4K: 9.89 ms at
  100%, 6.35 at 67%, 5.14 at 50%.
- **AMD FSR (phase 3)**: `engine/render/fsr.{h,cpp}` loads the FFX loader at
  run time from beside engine.exe (the build copies the DLLs when fetched; a
  stub compiles without the SDK) and dispatches in TAA's place in
  `record_post`, with FSR's own jitter sequence; the FFX backend binds its own
  heaps, so the post chain's are rebound after it, and the scene is copied
  into TAA's history for the puddles. Graphics, "Upscaler" (TAA / AMD FSR),
  `--fsr` / `--no-fsr`; the shot report names what the last frame used and
  the versions the card was offered. **A report is written after shutdown**,
  so anything it prints about a live context must be kept from the last
  frame. At 4K: FSR 11.63 ms native, 7.41 at 67%, 5.91 at 50%; the pass 1.38
  ms. **The `--ui` runs apply the SAVED settings after the command line**, so
  `--render-scale` in a run with `--ui` is overridden by `build/settings.lua`.
- **FSR's masks (phase 4)**: a fifth scene target, REACTIVE (R8), 0 from every
  surface and the glows' own coverage from the additive pass (blended MAX);
  `cs_fsr_masks` adds what smoke, rain and the bolt changed (the scene is
  copied right after the sea, `fsr_base_`) and marks the sea as transparency
  and composition (its depth against the depth before it drew). Only while
  FSR runs; `--no-fsr-masks`; `--post-debug 10` paints them. 0.18 ms at 4K.
  **A pipeline that clears the scene formats for a pass with fewer targets
  clears all five** (`RTVFormats[0..4]`).

### Light in physical units (ADR-004 L1)

**Both targets hold radiance in nits.** Since L2 the light itself comes
from the atmosphere (below); `engine/render/lighting_units.h`, which compiles
as C++ and HLSL like `water_wave.h`, keeps what does not move -- the clear
MARKER the crack test and the composite read, the ground's bounce albedo,
the clamp. Every authored colour in the engine is still sRGB-encoded as typed;
`srgb_to_linear` comes first, in the shader (or in `world_gpu.cpp` for the
terrain materials). `lighting.hlsli` has the BRDF (Lambert + GGX, Smith
height-correlated, Schlick, F0 0.04) and the ADR's shading-facing GI
interface -- `gi_diffuse`, `gi_specular`, `gi_sky_visibility` -- with its
fallback: sky irradiance from above, the ground's bounce from below, which
the heightfield GI replaces where its map reaches. Terrain, trees, grass
and the sea all light through it. Trees and grass keep a little extra fill
as a STAND-IN for inter-leaf bounce (`gi_fill`).

**Auto-exposure** meters a 256-bin log2 histogram of what TAA produced and
puts the mean of its 10-90% band at middle grey 0.18, adapting like an eye
(dark vision, below). A still adapts instantly. Every `--shot`
writes the EV100, the band and the histogram to `<shot>.txt`: spawn EV100
13.7, the badlands hillside 14.9, a sea view 15.4. Shift + `,` `.` step the
compensation; `U` cycles AgX / ACES / raw.

**Dark vision: darkness is the eye's and the display's, never added
light.** No flat or minimum ambient term anywhere in the lighting -- it
would relight sealed spaces, flatten a torch's contrast and make emitters
worth less. `Renderer::DarkVision` (renderer.h; defaults there, as there
is no exposure block in archetypes.json), the tuning panel's Exposure
group (floors open / underground / lit, the lit key, both time constants,
the display floor), `--ev-floor <open> <under>`, `--indoor-stops <n>`,
`--no-dark-display`, `--brightness`.

- **INDOORS THE EYE DOES NOT ADAPT ALL THE WAY** (`DarkVision::
  indoor_stops`, 8). The two floors below are the TERRAIN's and they are
  ABSOLUTE because what they describe is: a sealed cave reads 0.001 nits,
  so +1.5 makes it black and nothing more need be said. **A sealed timber
  room is a thousand times brighter than a cave** -- about 1 nit -- so
  +1.5 never came near binding, and a windowless shed at noon was keyed to
  middle grey and read as a comfortably lit room even once its light was
  157x down on the field outside. So where the eye is enclosed by a
  BUILDING (`BuildField::camera_enclosure`: 1 open, 0 sealed, a doorway
  between) the floor becomes **the open sky's own grey-card exposure less
  `indoor_stops`**, RAISED ONLY. Relative rather than absolute because
  that is the thing modelled -- you walk in from a field and keep most of
  your daylight adaptation -- and because it then costs nothing at night,
  where the sky's own exposure is under `floor_under` and the max keeps
  the terrain's answer. A carried torch still overrides it entirely (light
  presence takes the floor to `floor_lit` after this is applied), and a
  cave is not a building, so nothing underground moves.
  **CALIBRATE IT, DO NOT REASON ABOUT IT.** `Renderer::outdoor_ev100` is
  a grey card in an open field under this hour's sun and sky, from the
  ATMOSPHERE rather than from the picture (so it is the same number inside
  a room) -- and it reads EV100 **15.44** where the spawn wood's own meter
  reads **9.58**, 5.9 stops apart, because one is an open field and the
  other a closed birch wood at ground level. It is a reference, not a
  prediction. Swept on a player's sealed room at 15:47 (reference 14.90):
  0 stops gives EV100 2.74 (the old behaviour), 5 gives 9.90, 6 gives
  8.90, **7 gives 7.90** -- 5.2 stops under middle grey -- 8 gives 6.90,
  10 gives 4.90, and 12 is a no-op. 8 was the first default and a player
  called it still too light; 7 is where it sits. Under that the curve
  flattens in a small room (6 and 7 are hard to tell apart there) because
  the room meters 1 nit and is already near black. It makes a built room
  want a light, which is what the lamp and the torch are for. Measured unmoved: outdoors 9.58 with the hold on and off
  to the digit, a dug tunnel 20 m in 7.01 both ways, the mushroom lamp at
  23:00 still 66.9x, and every nits figure in `--leak-test` unchanged (the
  meter's histogram is absolute, so no ratio in this file was measured
  through the exposure).
- **The floor, by context**: how far down the eye adapts, EV100 -0.5 under
  the open sky (night) and +1.5 with none over it (underground), blended on
  the CPU by the eye's open sky BY GEOMETRY -- `HeightGi::camera_open`, the
  camera pass's sky visibility with no bounce. The light share
  (`camera_sky`) counted a torch's bounce as sky and read a torch-lit tunnel
  at night as open air. The old single floor was -1, tuned for moonlit
  meadows; it let a tunnel 20 m past its mouth read clearly at noon.
- **A light in view sets the exposure; the floors only make the UNLIT
  dark.** The first dark vision held a torch-lit tunnel (walls 0.05-0.2
  nits) 1-3 stops under middle grey on the +1.5 floor, and a slow rod
  phase took 75 s to settle it after walking in from daylight: "everything
  artificially dark, and the eye opens up gradually". Now the CPU sums the
  illuminance the lights put on the GROUND under the eye (a physics ray
  down; at the eye itself a torch carried by a camera 22 m up counted in
  full and lit nothing in view) -- the carried torch always, a placed light
  only in clear view of that point (a physics ray, `set_ray_query`) -- and
  between 0.03 and 0.3 lux that becomes a light presence 0..1 (the shot
  report's `dark vision:` line). It lowers the floor towards `floor_lit`
  (EV100 -2) and, in a dark scene only (EV100 under 3), keys the meter on
  the lit part of the view: the mean of its 70th-97th percentiles
  `lit_key` (1.5) stops over middle grey, INSTEAD of the frame's mean. The
  90th percentile alone jumped between a torch-lit tunnel's two humps; the
  max of the lit key and the mean let the unlit depths' slow settle drag
  the exposure along.
- **Adaptation** (`cs_exposure`): one time constant each way, 0.8 s into
  the dark and 0.3 s into the light, twice as slow for changes under a
  stop (a flame's quarter-stop flicker does not pump the picture; four
  times left a ten-second tail). The lightning hold is unchanged; stills
  snap. `--shot ... --dig-tunnel ... --adapt-test [--torch]` walks from
  daylight into the test tunnel, holds 20 m in for 75 s and walks out, a
  simulated 1/30 s a frame (`Renderer::set_post_dt_override`), logging
  every frame's target, adapted EV100, light presence and the meter's 10th
  and 90th percentiles to `build/adapt_test.txt`. With the torch: within a
  stop 1 s after arriving, settled in ~4 s (EV100 -0.7, steady to +-0.13);
  unlit: the floor (1.5) in ~3.5 s; back to the day in ~2 s.
  `live_exposure()` reads u_expo[0..1] back every frame.
- **The display's dark floor** (`ps_final`'s `dark_floor`, after the
  tonemap): colour fades round 0.015 scene nits (all there by ten times it,
  gone by a thirtieth)
  towards a slightly blue grey -- rod vision, the Purkinje shift: a
  moonlit meadow (~0.005) goes grey, a torch-lit tunnel (0.05-0.2) keeps
  its colour; then true black lifts 1.5% of the range towards a dark
  blue-grey; then the player's Brightness (Graphics, saved: a gamma).
- **Measured** (the dead-end test tunnel, `--cam -96 32.5 -440 3.14159
  -0.55 --dig-tunnel --tunnel-ramp --tunnel-len 55 --tunnel-r 2
  --tunnel-depth 8 --tunnel-in <m> --tunnel-inward`), adapted EV100: 11:00
  20 m and 35 m in, unlit, 1.5 (black); 20 m in with `--torch`, 11:00 or
  23:00, -0.9 (was clamped at 1.5); a moonlit meadow at spawn, 23:00,
  -0.48, and the same with a torch carried by that airborne camera.
  `--leak-test` sealed 0.001 nits, with a torch 0.053.

**AgX, with the reference "punchy" look** (power 1.35, saturation 1.4). Base
AgX drew every view pastel; punchy matched a fitted ACES on the A/B stills
and keeps AgX's hue handling, which a torch's orange will need.

- **A debug tint is marked, not exposed.** `scene_flat` writes a NEGATIVE
  ambient alpha; the composite turns it into alpha 0, TAA carries it, and
  `ps_final` passes the colour straight through, so `--mesh-debug 1`'s
  magenta is exactly (255, 0, 255) -- it was (236, 0, 236) through the old
  tonemap. Without the mark auto-exposure meters a 1-nit magenta against a
  5,000-nit sky and draws it black. The sea's `--water-debug` views are not
  marked: pair them with `--tonemap 0`.
- **A nearly neutral sky goes grey under AgX**, and a sea view -- all sky
  and reflected sky -- meters it to a slate. The sky's hues are the pre-L1
  sky's, linearised (blue/red ~3 at the horizon); its luminance is physical.
- **Terrain has a material per biome**: archetypes.json's `materials`
  block, indexed by `material_id`, ground and rock with a roughness each,
  plus `seabed` -- presentation only, and the golden gate confirmed it. The
  MESHER blends them per vertex with layer 4's own warp, four cells and
  `blend_weight`, so a material boundary sits where the shape changes; an
  ocean cell's share goes to the seabed, which is what makes coasts sandy.
  **That share is faded out with HEIGHT above sea level** (`seabed.above_sea`,
  [full up to, gone by] metres, 1 and 10). The cell weights say nothing about
  altitude, and since v18 made the world an archipelago a landmass is rarely
  a kilometre across, so ocean cells sit among the four nearest almost
  everywhere: at the spawn, 41.6 m up under a closed birch wood, three of the
  four nearest cells were ocean and the ground came out **70% seabed** --
  trunks standing on a tidal flat, and the sward reading as stems on pale
  sand. A beach is low ground by definition, so height is the honest test and
  it costs one smoothstep. It moves the vertex WEIGHTS too, so the scans
  follow the colour and the shore stops reaching inland in both; beaches keep
  their sand (checked at the waterline), and the golden gate confirmed it is
  presentation.
  They ride in `g_arch` rows 3-4 (`kArchRows` = 5 in `real_field.hlsl`,
  `kArchFloats` = 20 in `world_gpu.cpp` -- keep them equal; `--probe-field`
  is the check, 6 um after the change) and come out in `g_vertex_mat`, a
  buffer PARALLEL to the vertex pool so nothing that reads vertices changed
  stride. Slope picks ground or rock per pixel. Cost: meshing 0.089 -> 0.102
  ms a frame; the flight's mean frame 1.83 -> 2.05 ms, walking unchanged.
- **The sea reads duller than before L1**, grey-green where it was teal: the
  old teal came from blending in display space, and a physically blended
  grazing reflection is mostly sky. L2 did not fix it -- the sky it reflects
  is real now and the sea is no better at noon (at sunset its glitter path
  is the best thing in the engine). L7 owns water reflections.

### Volumetric clouds, rain, the wet world and lightning (ADR-005, C1-C5)

`docs/adr-005-clouds-and-rain.md` is the plan: Schneider's Nubis (Horizon
Zero Dawn, SIGGRAPH 2015/2017) with Hillaire's integration and multiple
scattering, then rain. `engine/render/clouds.{h,cpp}`, `shaders/clouds.hlsl`;
archetypes.json `clouds` block. F3 / `--no-clouds`.

- **Passes** (compute, before the composite, after the atmosphere's tables):
  noise volumes once at startup (128^3 tileable Perlin-Worley + Worley
  octaves, 32^3 Worley detail); a 512^2 weather map every frame over +-64 km
  (coverage, type, precipitation from the storm dial and a 2D noise carried
  at `drift_factor` x the ground wind's drift); the cloud-shadow map; the
  march at quarter resolution each axis, jittered per frame; a temporal
  resolve reprojected by each pixel's cloud distance and clamped to the new
  3x3, written into a fixed `out` the composite reads (heap [83..108]).
- **Field**: a spherical shell on the atmosphere's planet (y = 0 on its
  surface), base 1.5 km, the top by type (stratus 0.4 km, cumulus 1.8,
  cumulonimbus 8); base shape remapped by its Worley octaves x a height
  profile by type, coverage as a threshold, edges eroded by the detail
  volume, sheared downwind with height. Beyond the map, the storm's mean.
- **Coverage is the field's own QUANTILE, measured.** The shaped field
  (Perlin-Worley remapped, times the height profile) is FLAT: its peak along
  a sun ray lies between 0.80 and 0.90 over 80% of the sky in any weather
  (`BIOMES_CLOUDS_DBG=4` writes that peak into the shadow map and the shot
  report prints its percentiles). So the threshold is cut at the field's
  (1 - coverage) quantile, 0.895 - 0.125 x cov - 0.08 x cov^8 (the last term
  closes the deck), and past it a cloud ramps to full density over 0.06, so
  the detail erosion shapes edges rather than deleting thin clouds. The
  history: Schneider's plain 1 - coverage let nothing stand under half
  cover; then 0.7 x (1 - coverage) sat BELOW the whole field, so coverage was
  really set by a density scale and the erosion, the sky went from scattered
  to closed between coverage 0.2 and 0.4, and "50% reads as overcast" was
  this. Sunlit share of the shadow map at noon now: coverage 0.17 85%, 0.35
  70%, 0.45 60%, 0.56 45%, 0.68 20%, 0.80 2%, closed from 0.93. The storm's
  coverage reaches 1 at storm 0.85 (`clouds.cpp`), where the rain is a
  downpour. `BIOMES_CLOUDS_DBG=1` paints the weather map over the screen.
- **How bad the weather is belongs to the TIME, not the place**: the storm
  dial sets coverage and type for the whole sky, and the map only varies them
  +-0.15. At +-0.55 its low spots were clear holes kilometres wide, and with
  the clouds barely drifted early in a session one sat over spawn: the sky
  looked closed at the horizon and open above you wherever you stood (a
  player's report). `BIOMES_CLOUDS_DBG=2` charts the real cover top-down --
  a ray straight up from the ground under every pixel over +-10 km, bright
  clear, dark cloud -- which the view from the ground cannot show (straight
  up it looks between the clouds, at the horizon through all of them); `=3`
  paints the camera's own rays' transmittance.
- **Check where a looking-up camera stands**: `--ground` over water puts it on
  the seabed, and the sky through the water's underside shows no clouds --
  which read as a second cloud bug until the shot report said "over 3.8 m of
  water".
- **Lighting**: a 6-tap growing cone march to the key light (sun or moon);
  the light reaching each sample from the atmosphere's transmittance table;
  dual-lobe Henyey-Greenstein; four Hillaire octaves of multiple
  scattering; Schneider's powder; ambient from the sky above and the ground
  below by height in the cloud; energy-conserving steps, out at T 1%.
  Far clouds fade into the sky-view table over `haze_km`.
- **C2, the light under cloud**: a 512^2 cloud-shadow map, +-6 km, of the
  key light's DIRECT beam through the layer (16 taps through the layer's
  real height, with the detail erosion, no floor), indexed in the cloud BASE's plane so
  a ground point finds its texel by sliding along the light -- one map for
  every terrain height. The composite multiplies the DIRECT target by it, so
  terrain, trees and grass darken in one place and no lit pipeline changed.
  And `fill_light` greys the sky terms (not the ground's bounce) towards
  their luminance by coverage^2 x 0.9: an overcast sky is as bright as a
  clear one but colourless.
- **The clouds' shadow FADES, it does not step** (2026-12-21, a player:
  "flickery when a cloud covers the sun"). `--shot ... --cloud-flicker
  <seconds> [t0] [step_s] [keep] [drift]` is the instrument: the clock as play
  runs it, the beam's share at 49 ground points every frame
  (`<shot>.flicker.txt`). Four causes, each measured:
  - **THE SUN MOVED IN STEPS**, 6 game seconds, eight a second (the sky's
    hemisphere integral is dear). Shadows cast from 1.5 km jump tens of metres
    a step under a low sun: 53% of the beam gone between two frames at 17:30.
    `Renderer::update_sky` turns the lights EVERY frame (`Sky::turn`) and only
    eases the sky's own terms between integrals. Give it the plain hour.
  - **16 fixed samples, 300 m apart under a low sun**: clouds arrived a slab at
    a time, each opaque at once. The march is jittered and its optical DEPTH
    averaged over ten frames (never the transmittance: a thin cloud hit one
    frame in three is thin cloud, not a third of a hole). The history needs no
    resampling because **the map's texel grid rides with the clouds**.
  - **No penumbra**: `cs_shadow_along` / `_across` spread it by the sun's disc
    (1 / sin^2 of the elevation along the light, so an edge takes as long to
    pass however fast a low sun sweeps it) and by `clouds.shadow_soft` (35 m;
    Weather group, "Cloud shadow softness").
  - **Under 1.7 degrees of sun the shadow was dropped** and full sun came back
    under a closed sky. The light's slide is held at `kCloudMinY` instead.
  At 17:30 the worst frame went 0.51 -> 0.010 of the beam and the wobble
  (rms under half a second) 0.033 -> 0.001; the sunlit share of the map is
  within 2 points of before at midday. +0.07 ms at 4K. The clouds lean along
  `aloft_dir`, the heading over ~4 minutes: a 40 s shift of the surface wind
  had swung their tops at 100 m/s.
- **The march spans the layer the WEATHER makes** (`layer` in `cs_march`), not
  a cumulonimbus's 8 km: a fair day's clouds had steps of up to 300 m and were
  drawn as stacks of flat slabs towards the horizon.
- **CLOUD RESOLUTION and FINE DETAIL** (2026-12-21). Graphics, "Cloud
  resolution" (`--cloud-quality 0|1|2`, saved, live): the march at a quarter
  (ships: half looks better but not for its cost), half or all of the RENDER size each way. **On its own it buys
  almost nothing**: the finest noise is ~25 m a texel, dozens of 4K pixels, so
  quarter and full differ on under 1% of pixels by more than 4 levels -- the
  steps along a low sun's lit edges, which half already cures. What makes a
  cloud crisp is `clouds.crisp` (archetypes.json; `--cloud-crisp <k>`, the
  Weather group's "Cloud fine detail"; 1 ships, 0 is the A/B): the
  detail volume twice more, moving the SURFACE. The coarse test takes a margin
  for it (`kDensGate`), which the light march must not see, or every lit face
  goes dark; the shadow map leaves it out (`kDensShadow`), or the ground
  wobbles. "clouds" pass at 4K, quarter / half / full: 0.32 / 0.71 / 2.40 ms,
  with crisp 1 0.39 / 0.90 / 3.08; targets 20 / 79 / 316 MB.
- The sea's reflections read the composited sky, so clouds reflect.
- **Cost** at 2560 x 1440: walking +0.1 ms, a flight at 300 m +0.1-0.25 ms
  (median). One gale flight showed a 99th-percentile frame of 22 ms that a
  rerun did not (8.0 ms); the 40 ms worst frames appear with clouds off too.
- **The cloud shadow reaches every reader through one function**,
  `cloud_shadow.hlsli`'s `cloud_shadow_at`: the composite's direct target,
  the sea's body and glint (`water.hlsl`; under a storm deck the sea had
  gone on sparkling), and the mist's in-scatter (`fog.hlsl`, t60 in its
  shadow table -- LAST frame's map, because the clouds record after the
  mist; none until the map has been made once, `Clouds::shadow_ready`).
- **Rain (C3)**: `engine/render/rain.{h,cpp}`, `shaders/rain.hlsl`; drawn
  onto the scene target after the sea and before TAA, alpha-blended, RGB
  only. Intensity is `Clouds::precipitation()` (the storm dial past 0.55),
  or `--rain <0..1>`; `--no-rain`, Shift+F3. Nothing stored: a drop is a
  hash of its index with a FIXED world position wrapped into a box round
  the camera, so walking does not drag the rain along. Two layers --
  40k drops in 44 x 24 x 44 m, 60k in 132 x 36 x 132 m (the sheets a
  downpour shows at distance) -- falling at 8.5 m/s and carried at 0.7 x
  the 10 m wind. A streak is the path over 45 ms, at least 0.8 px wide with
  its opacity cut to match; drops nearer than ~4 m fade out (they smeared
  across the screen as wires). Occlusion is a manual depth test against
  the scene's depth (the sea's included). **Under crowns** the canopy
  map's vertical transmittance thins the drops and dims them (they see
  leaves above, not sky). The mist's density rises x(1 + 1.5 x rain).
  **Under the ground** no drop draws (`under_top_surface`: below the
  lowest of the heightfield GI map's four texels round it, less 25 cm; a
  dug shaft is in the map, so rain still falls down one). The depth test
  alone hid a drop only behind a wall: a tunnel under a wood drew the
  crowns' drips in its own air, white streaks that a dark-adapted eye
  showed at full strength -- the "sparkles" 20 m into a sealed tunnel.
  `--no-rain` (Shift+F3) now takes the drips too; with `--wet` it did not.
- **Splashes are WORLD points.** The first version picked random screen
  pixels and read the depth there, so every splash rode along with the
  view and looked fake. Now each of 2500 has a world (x, z) for its 0.4 s
  life, wrapped into a 72 m square round the camera like the drops, kept
  within 36 m. `splash_ground` takes a first height from the heightfield
  GI's top-surface map (heap [52]; splashes need `hfgi` on, the default),
  projects it, reads the depth there for the surface plane, and puts the
  splash where that plane meets its own vertical; it gives up if the
  depth disagrees (a trunk in front, ground the 2 m map does not describe)
  or the surface faces away from the sky. The map sees the seabed, the
  depth the sea, so under sea level the guess is 0 with a wider tolerance.
  Grass hides them (a depth test with 8 cm of tolerance), as it does real
  ones. On the sea a ring spreads to ~12 cm; on land only a ~4 cm crown
  -- rings on leaves read as bubbles. Never under ~1.5 px across, the
  opacity cut LINEARLY to match, so they still read at 30 m.
  `BIOMES_RAIN_DBG=1` draws them 0.3 m and opaque, `=2` also skips every
  check (on the map's height): which check drops them, and whether they
  hold still while the camera moves (two `--no-taa` shots a metre apart).
- **A drop must be brighter than the sky's mean.** At the mean luminance
  the rain vanished against an overcast sky and the mist, which are that
  grey: the sea view showed a dozen streaks. It is 2 x the mean less 0.4 x
  cover (a drop gathers the bright zenith and a highlight). Cloud cover
  barely dims it because this engine's overcast is as bright as a clear sky,
  only colourless (`fill_light`).
- Cost: walking at 2560 x 1440 in a downpour 8.09 / 8.13 ms against 8.07 / 8.07
  without -- within noise. Every `--shot` report has a `rain:` line.
- **The wet world (C4)**: `shaders/wet.hlsli`, read by the terrain, rocks,
  trees and grass through `l_wet` in the shadow constants (wetness,
  puddles, the rain now, a ripple clock wrapped at 1000 s; 800 bytes).
  - **State is the weather's, from its clock** (`weather.h`): `rain` from
    the storm dial (`rain_storm`, 0.55-0.9, shared now with the rain pass),
    and the rain of the last 45 min summed a minute at a time, each sample
    weighted by exp(-age / `dry_s` 900 s) -- the sea's lag trick, so a
    still and a long run agree with nothing stored. Wetness saturates over
    `soak_s` (120 rain-seconds); puddles from 240 rain-seconds to full 600
    later, and go first as it dries; the crowns' `drip` has its own 300 s
    memory. A held downpour is soaked with puddles; ~17 min after it stops
    the ground starts to dry and the trees have stopped dripping. `--rain`
    gives its steady state; `--wet <k>` sets wetness, puddles and drips.
    Every shot report's `rain:` line prints them.
  - **Porosity is the lever** (Lagarde's wet surfaces): soil (ground,
    0.9) darkens to x0.5 and reads MORE saturated but stays nearly matte;
    rock (0.3, 0.35 on terrain rock) barely darkens and takes a glossy
    film (roughness to 0.12-0.2), its fine normal partly filled. Wet soil
    at roughness 0.35 mirrored the grey sky and the meadow read as frost.
    Steep faces get 70% (they drain).
  - **Shelter**: the canopy map's sky visibility (a wood's floor gets
    45-100%) and the heightfield GI map -- under a top surface a metre and
    more above, dry. Under an overhang stays dry; in a cave it would too.
  - **Puddles** stand on flat GROUND (not rock, n.y > 0.93) where a fixed
    two-scale noise, the scan's own height map and the terrain's REAL
    hollows (the heightfield map's 4 m Laplacian, 2 m texels) are lowest,
    the threshold rising with the puddle value: dark (x0.3), roughness
    0.02, the normal up, and while it rains RINGS -- one drop per 0.4 m
    cell at a time, 3x3 cells a pixel, faded as the pixel outgrows a 5 cm
    ring. Most pixels leave before the hollow's four lookups.
  - **Bark** x0.55 and roughness 0.85 -> 0.4; **leaves and grass** x0.82
    and a SHEEN: a normalised Blinn-Phong sun lobe and the sky's mean
    radiance, Fresnel-weighted. The first sheen was the full GGX lobe and
    sky lookup and cost 0.55 ms walking -- leaves and blades overdraw --
    and at 0.6 strength greyed whole crowns (edge-on cards, Fresnel).
  - **Drips**: under crowns, drops the rain's roll rejected come back as
    drips while the crowns are wet -- up to a third of a downpour's count,
    slower (0.6 x) and barely blown -- and their splashes, so a wood keeps
    dripping after the shower.
  - **Puddles reflect the scene** (screen space). The scene has a THIRD
    target, the puddle mask (RGBA16F, heap [109], t15 in post): every scene
    shader writes it through `SceneOut` -- zero unless it is the terrain's
    standing water -- so grass, a rock or a tree drawn over a puddle clears
    it, and every scene PSO declares three targets (terrain, rocks, trees'
    mesh and impostors, foliage). The terrain takes the puddle's share of
    its sky reflection OUT of its ambient, exactly as `ambient_light` put
    it in, and leaves it in the mask (rgb) with its weight (a, env_brdf x
    puddle). `cs_composite` adds it back BEFORE the haze, after marching
    the reflected ray -- bent by the same rain rings (`ripple.hlsli`,
    shared) -- through the depth buffer in world space: 26 steps from 10 cm
    growing 1.3x, a 5-step bisection where it passes behind a surface thin
    enough to be the one it reached. The colour comes from LAST frame's
    TAA history, reprojected through TAA's own matrix: lit, hazed, clouds
    and all. No hit: what lies far along the reflected direction, if the
    screen shows it there (sky, or anything beyond the march). Only a ray
    that leaves the screen keeps the terrain's sky. Without the far case a
    grazing ray from a distant puddle -- which runs above the ground and
    hits nothing near -- took the bright horizon sky, and an evening's
    puddles glowed white like snow. `--post-debug 4`: green a hit, blue far
    along the ray, red the sky.
  - **FXC crashes ("internal error: compilation aborted unexpectedly") on
    a ternary between two TEXTURE objects** (`(c ? g_hist1 :
    g_hist0).Sample`) in this compute shader. Branch instead.
  - Cost walking at 2560 x 1440, wet against dry under the same weather:
    8.66 / 8.73 ms against 8.28 -- about +0.4 ms, of which the reflections
    ~0.2; the third target costs ~0.1 ms everywhere (dry was 8.19 before
    it). `validate` passed with the `weather` block's new keys
    (presentation only).
  - Not done: reflections are screen space -- what is off screen or behind
    a nearer object is not there; a far hit is fogged twice (its own haze in
    the history, then the puddle's); grass still grows out of puddles (the foliage bake is cached per tile);
    nothing runs down a slope or drips off a rock; wetness is the same
    everywhere the sky reaches -- a beach does not dry faster than a bog.
- **Lightning (C5)**: `engine/render/lightning.{h,cpp}`,
  `shaders/lightning.hlsl` (the bolt), `shaders/flash.hlsli` (its light);
  archetypes.json `weather.lightning`.
  - **A strike is a pure function of seed, clock and the camera's 2 km
    cell**: 2.5 s slots, each hashed for a strike (rate from storm 0.78,
    14 a minute at storm 1), its start, place (within 6 km of the cell),
    kind (40% to the ground) and 1-4 return strokes 40-150 ms apart, each a
    30 ms decay over a quarter-second continuing current. Peak 5e10 cd,
    about a real stroke's. The walk report counts strikes and lit frames;
    `--walk` always starts the clock at 0, so every run sees the SAME
    minute -- for the default seed, 1 ground strike in its first 15. That
    looked like a bug in the ground share until a replay of the schedule
    in Python matched the engine strike for strike (40.2% long run).
  - **Its light goes into the AMBIENT target** (`flash_light` /
    `flash_leaf`: inverse square from the channel's middle, or a point in
    the cloud, times the surface's sky visibility -- a wood's floor
    flickers, it does not light up like a field), never the direct target,
    which the composite multiplies by the SUN's and the clouds' shadows.
  - **The mist carries the flash**: in rain it is most of what is seen,
    and the clouds behind are lost in it. `cs_fog_inject` adds the flash
    and takes the frame whole while it is lit (1:12 history smeared a
    stroke to nothing); the decay after is an afterglow. The clouds glow
    round it too (diffused over ~1.5 km in the march).
  - **The bolt**: midpoint displacement from the cloud base to the ground
    (8 levels, sideways more than up), 3-7 dimmer branches, made on the CPU
    once per strike; core >= 1.2 px and a glow 10x, additive, depth tested
    by hand, drawn after the rain.
  - **Exposure holds through a flash** (`expo_flags` 2), or the frame after
    a stroke came out dark. At night the held exposure is a moonlit one and
    the flash is fifteen stops over it -- a white screen -- so the flash's
    own frames may stop down until it is 2.5 stops over middle grey; the
    stored state stays the held one.
  - **Storms are dark now** (`storm_dim`): a closed deck of tall cloud lets
    down a fifth of the sky's light -- every sky term in `fill_light`, the
    ground's bounce, the haze's in-scatter in the composite, the clouds'
    own ambient, the rain's drops. Before it a storm was a grey day at
    EV 14.4 and a flash added 2 luma; now EV 11.9, and a strike 2.5 km off
    takes the sky from luma 93 to 133. A grey stratus overcast keeps its
    light (storm 0.7: 0.98; 0.8: 0.4; 0.9: 0.2).
  - **The cloud-shadow map's edge**: past it, `cloud_shadow_at` returned
    full sun, and distant mist sliding out of the 12 km map lit a band down
    the frame under a closed deck. It takes the edge texel now.
  - Cost walking at 1440p through a storm with a flash lit a quarter of the
    time: 9.78 / 9.77 ms against 9.74 / 9.72 without -- 0.05 ms.
  - Not done: thunder (the report gives its delay; there is no audio); the
    flash casts no shadows of its own; the sea's glint does not see it; no
    sheet lightning across the cloud tops seen from above.
- **Not done (later phases)**: rain on the camera lens;
  1/16-pixel-a-frame cloud rendering (Decima's cost path); the base can
  look like a flat ceiling from the ground -- tuning.
- **"The sun through a gap in the storm" was the shadow's 10% FLOOR, not a
  gap.** The badlands lay in hard sun at storm 0.9 under a closed deck.
  `--post-debug 5` (the cloud shadow on the key light) read exactly 0.1 on
  every ground pixel: the floor was meant as "light scattered through", but
  the composite multiplies the DIRECT target, so 10% of a 100 klx sun was
  10 klx of sharp-shadowed beam beside a 14 klx sky, and auto-exposure
  brightened it back. Scattered light comes out diffuse; the overcast sky
  term stands for it. With the floor gone the map turned out opaque at
  EVERY coverage, which the floor had hidden: the shadow march skipped the
  detail erosion, so the faint fringe the eye never sees made every 600 m
  step opaque. Hence the erosion in the march, the taps fitted to the
  layer, and the coverage recalibration above. The shot report's `cloud
  shadow:` line (sunlit share of the whole map, mean T) is the instrument --
  one view's pixels sample too little sky to tell drift from calibration.
  Cost: walking within noise, clouds on or off.

### The atmosphere and time of day (ADR-004 L2)

Hillaire 2020 on Bruneton's Earth, with a real day's aerosol. The model is
`engine/render/atmosphere.h` (the medium, phase functions, table
parameterisations) and `atmosphere_march.h` (integration along a ray), both
compiled as C++ AND HLSL. The CPU (`sky.cpp`) builds the transmittance and
multiple-scattering tables once (~200 ms) and uploads them; the GPU
(`atmosphere.hlsl`) builds a sky-view table and a 32^3 aerial-perspective
volume every frame from them; the post composite draws the sky, the sun's
and moon's disks behind everything and the haze in front of every surface
by its depth. Scene shaders no longer fog.

- **The CPU computes each frame's light** -- the key light (sun, or the
  moon once it puts more light on the ground), its illuminance at the
  camera's altitude, the sky's irradiance integrated over the hemisphere,
  the ground's bounce, three sky samples for reflections -- in `evaluate()`
  (0.18 ms; re-run only when the hour or the camera's height changes) and
  hands it to every lit shader in the SHADOW constant buffer, which they
  already bound. The sea gets the same seven float4 in its own constants;
  `lighting.hlsli` reads them as `l_sun_dir` and friends. Shadows, contact
  shadows and impostor shadow cards follow the key light.
- **`--sky-report` is the instrument**, against the IES clear sky: the direct
  beam within 2-7% of the reference from 20 degrees up and the diffuse sky
  within 4-11%; the worst is x1.14 at 10 degrees, where the IES single-
  coefficient formula over-attenuates. **The shipped Mie is an aerosol
  optical depth of 0.005**, cleaner than any real day, and the report showed
  it: the sky on level ground at HALF the reference everywhere and the low
  sun's beam up to 8x too strong. 0.073 (single-scattering albedo 0.9) fixed
  both; 0.09 overshot the sky by 1.27x.
- **Every `--shot` checks the GPU against the CPU**: the sky-view table read
  back and 192 texels compared with the CPU's march at the GPU's step count.
  Mean 0.04%, worst 0.12% at noon; 0.52% worst at sunset, where the horizon
  is steepest; half-float storage is ~0.1% on its own. The shot report also
  prints the hour, the key light and its lux.
- **The sky is drawn in post, so the crack test survived.** The ambient
  target still clears to a constant -- now a marker, `kSkyClear` -- and the
  composite reads what fraction of it a blended sea left as the share of sky
  to show. Crack counts identical before and after on every view.
- **Time:** `--time <h>`; Page Up / Page Down step half an hour, with Shift
  five minutes; `H` runs an hour every ten seconds; the title shows the
  clock. Latitude 40 N,
  declination +15: sunrise 05:08, sunset 18:52. **World +x is EAST and +z
  south since 2026-12-10** -- the view's own handedness (`Camera::basis`
  puts +x on the right facing -z). It had been "+x is west", chosen so
  14:00's sun matched the fixed pre-L2 sun, and that made the sky the
  MIRROR IMAGE of the world it lit: the sun rose on the left of a player
  facing north. ADR-016's map had to pick a handedness and exposed it.
  **Every still, snapshot and measured view in this file that names an
  hour was taken under the old sky** -- the sun is now on the other side
  of south at the same hour (14:00 was (0.466, 0.807, 0.362), now
  (-0.466, 0.807, 0.362)), so a shadow-dependent number may not reproduce.
  `--map-test` B asserts the sunrise is on the right facing north.
- **THE GOLDEN HOURS ARE STRETCHED** (2026-12-24, not yet played;
  archetypes.json `sky`, the tuning panel's Time group, `--golden-stretch
  <k>`, `--golden-hues <k>`). The clock is untouched -- day length, sunrise
  05:08, noon, sunset 18:52 -- but the sun crosses the horizon at 1 / 4 of its
  true rate and makes it up by day and by night (`Sky::solar_hour`, inside
  `light_dirs`, so everything that asks where the sun is agrees; at most 1.32x
  the true rate). Within 8 degrees of the horizon for 3.4 clock hours a
  morning, 4.3 real minutes, against 1.5 and 1.9. **So an hour no longer names
  the sun it used to**: 18:00 is 2.8 degrees up (was 9.6), 20:00 is -4.5 (was
  -11.7), 14:00 47 (was 54); `--golden-stretch 1` is the old sky for any view
  measured before this.
- **Their hues are pushed** (`golden_grade` in post.hlsl, `Renderer::
  golden_now`): before the tonemap, warm to amber and rose, cool to violet,
  luminance kept, green spared, and least where a colour is saturated already
  (evenly, bark and skin went radioactive). By the sun's elevation, less under
  cloud, none in a cave or a sealed room; 0 is the A/B.
- **THE BRONZE BODY AT DUSK AND BEFORE DAWN WAS THE REFLECTED SKY** (fixed
  2026-12-24). `sky_radiance` (lighting.hlsli) puts the narrow lobe under the
  KEY light, and after sunset the key is the MOON: the afterglow, thousands of
  times the sky's mean, was the "opposite" horizon and filled nearly every
  direction, so skin and seed stalks mirrored it. The narrow side is now
  whichever horizon is brighter, and a rough surface's horizons are held to 3x
  the mean (a puddle's are not). Noon is unchanged. **It shows only from BELOW**:
  a camera looking down sees the body mirror the ground, so the ordinary poses
  missed it and the fix was once reverted as worthless; judge it on
  `--pose-only low_front,low_side` or a snapshot of the place.
- Two smaller things beside it: the display's dark-floor colour fade is two and
  a half decades wide (over one, a body in low moonlight broke into orange and
  silver), and `moonlight` (sky.cpp) takes most of the red off the moon's light,
  not its disc.
- **Night is a full moon opposite the sun**, 0.19 lux on the ground. The
  meter's floor decides what night looks like: anything metered darker
  renders darker than middle grey. At EV100 -2 a moonlit meadow metered up
  to a dim blue day; -1 rendered moonlight a stop under middle grey. Dark
  vision (above) made the floor depend on the open sky: under it at night
  **EV100 -0.5** by default (the tuning panel's Exposure group; +1.0 gives
  the ~2 stops darker a survival night wants), underground +1.5. The
  display's dark floor greys and blues what is under 0.05 nits (the
  Purkinje shift). No stars, no moon phases yet.
- Cost: walking 2.08 -> 2.10 ms; flying 2.05 -> 1.99 ms (the scene shaders
  lost their fog).

### Local lights (ADR-004 L3)

Torches, fires, later magic: `engine/render/local_lights.h`. Point or spot,
in lumens (a torch 200 lm, a campfire 1500), inverse square windowed to zero
at the range, flickering. Each frame `Renderer::record_lights` sorts them by
importance (lumens over distance squared; the carried torch always first),
uploads up to 256, and `lights.hlsl` bins them into 16 x 9 x 24 froxel
clusters (log slices 0.5-400 m, up to 128 a cluster). Terrain, trees and
grass walk their pixel's cluster in `local_lights.hlsli` through the same
BRDF as the sun (`direct_light`, `leaf_light` in `lighting.hlsli`).

- **The buffers reach every lit pipeline without a new root parameter.**
  They sit at heap slots [24..28] (t20..t24), and the table each pipeline
  already binds for the sun's shadow map at [0] carries a SECOND RANGE with
  `OffsetInDescriptorsFromTableStart = 24`. The cluster parameters ride in
  the shadow constants. The sea is not lit by them (its pipeline has no
  such table) -- yet.
- **Shadows: a 6144^2 atlas (144 MB), and the TILE SIZE FOLLOWS THE
  LIGHT** (ADR-010 decision 8b, phase 1; the atlas is unchanged). A cube
  of six tiles a light. **The limit was the atlas, exactly, and not the
  drawing**: 6144 / 512 is 12, so 144 tiles, and the 24 shadowed lights x
  6 faces is 144 -- there was not one tile spare, which is why the count
  had stuck at 24 (and at 8 before that, until a ninth fire lit straight
  through rock). So the first `kBigLights` (8) slots take a 512 tile out
  of the top of the atlas and every other slot takes a 256 out of the
  rest: **72 shadowed lights in the same 144 MB**, which is what a house
  full of lanterns needs. A lantern with a 6 m range across a 4 m room is
  about 2.3 cm a texel at 256 -- finer than cascade 0's 1.7 cm at the
  shipping quality -- so a small light costs a quarter of the area a
  campfire does. The sun's cascades have always done this (each draws
  into its slice at its own size, so the atlas is the biggest cascade);
  the face table was already addressed by a uv RECT, so the shader never
  knew where a tile was and only the CPU's allocation changed. **The
  shadow bias had to learn it**: `local_lights.hlsli` wrote 512 twice, so
  a 256 tile would have self-shadowed at half the bias it needs; the
  tile's own resolution is `rect.z / rect.w` and is read from the rect.
  Measured, same binary (`BIOMES_LIGHT_SLOTS=24` is the A/B): 64
  campfires **24 -> 65 shadowed for 6.30 -> 6.81 ms**, 255 campfires
  24 -> 72 for 7.21 -> 8.64 -- about 0.012 ms a light in a scene that
  dense, and at 24 slots 41 of those 65 fires were lighting through the
  terrain.
- **A cached face is refreshed when the WORLD changed, not on a timer**
  (ADR-010 decision 8a). The 24 most important shadowed lights hold slots
  and keep them while they stay in that set, so their faces stay cached;
  at most twelve faces are redrawn a frame -- never drawn or moved first,
  then the stale. **Stale used to mean 240 frames old, full stop**, a
  poll that existed only because nothing told the light a dig or a felled
  tree had happened. It is told now, two ways. `Renderer::shadows_changed`
  takes a world box -- from a dig and from `build_changed` -- and marks
  every slot whose light reaches it, so a wall goes up and its shadow is
  there THAT FRAME instead of within four seconds. And the timer itself
  now also asks whether anything drawn has moved at all: `world_gen_`
  mixes the edit store's generation, what is built, chunks meshed, the
  resident count and the tree and rock tiles, and a face older than 240
  frames is only redrawn if that differs from the one it was drawn with.
  **So a static light in a finished room draws its six faces once and
  never again**, and a walk is exactly what it was, because chunks are
  meshing. Measured (`BIOMES_LIGHT_POLL=1` restores the plain timer): 64
  campfires **2.4 -> 1.2 faces a frame** (43 -> 15 chunk draws), 6.92 ->
  6.81 ms and the 99th 7.88 -> 7.43; 255 campfires 2.5 -> 1.2. The 1.2
  that is left is entirely the CARRIED TORCH, which really does move --
  the static fires redraw nothing at all. Missing a source of change
  cannot leak light through a wall; it can leave one face a few seconds
  stale, and the timer catches it the moment anything else moves. A face draws only the chunks within the light's range
  (`Streamer::slots_near`, one ExecuteIndirect a slot), the trees through
  their own cull (`TreeRenderer::record_light_shadow`, the first cascade's
  floor: real leaves), the rocks, and the player's body -- which also
  redraws the cached faces it moves through (see The player character).
- **`--lights-report` is the instrument** -- at night, at ground level,
  frame mean over 400 frames: none 2.33 ms; torch held still 2.40; **torch
  carried at walking pace 2.51** (all six faces redrawn every frame, 72 chunk
  draws); 64 campfires 2.98 unshadowed, 3.55 with eight shadowed; 255
  campfires 4.42, 46.5 lights per lit cluster, none overflowed. Two things
  it caught in itself: a frozen clock cached the torch's shadow and called
  it free, and 255 campfires in the 64-campfire disc overflowed every
  cluster; the report now runs a clock and keeps density constant.
- **THE FILL WAS THROWING A SECOND SHADOW, and only a local light can**
  (found 2026-12-01 by a player: *"some shadows cast inside from outside a
  structure are not quite right... only for dynamic light shadow casters,
  not sun/moon light"*, and then *"it feels backwards where the shadow is
  lighter closer to the occluding object"*). Its visibility used to be the
  light's own shadow tested from a point moved TOWARDS the light by up to
  `kFillReach` (1.5 m), which erodes the fill's shadow inwards from its
  edges -- right for a bounce, and as ONE TAP AT A FIXED DISTANCE a hard
  edge 1.5 m inside the direct light's: every campfire threw the real
  shadow and then a band of 20% light inside it with a straight edge of
  its own. The sun cannot do it, because only a local light has this fill.
  **Its visibility is the DIRECT LIGHT'S now** (`kFillReach` 0), so the
  fill is exactly 0 wherever the direct light is blocked and a second edge
  inside a shadow is impossible by construction. Jittering the push was
  tried first and was still backwards: the light was arriving from a
  direction with nothing in it to bounce off. **The honest bounce into a
  wall's shadow comes from the LIT GROUND in front of the wall**, which
  this term does not model at all; what it models well is the fifth of a
  light that reaches a surface TURNED AWAY from it, and that needs no
  erosion. Measured on a campfire-lit hut at night, the fill is worth 0.73
  of a luma level of the frame's mean either way -- the reach only moved
  WHERE it landed. Sharing the direct light's lookup instead of taking a
  tap of its own also made it cheaper: `--lights-report` 64 campfires
  **6.49 ms against 7.15**, 255 campfires 7.33 against 7.98.
  **It was always there and a BUILDING is what made it show**: until
  ADR-009 phase 3's second attempt a building put `nf_cover` over its own
  floor and `kFillUnderCover` switched the fill off there, so the one
  place with flat decks, thin walls and a fire a couple of metres away
  never ran it. Both dials are live in the tuning panel's Lighting group
  -- "Light bounce fill" (`--local-fill <k>`, 0 takes it out entirely) and
  "Bounce fill reach" (`--fill-reach <m>`, which puts the erosion back,
  jittered) -- because a bounce has no ground truth here and this term is
  the only thing in the frame that can light a shadow a local light casts.
- **Each light's bounce is an instant fill** (`local_fill_irradiance` in
  `local_lights.hlsli`): 20% of what it puts at a distance of at least
  1.5 m, wrapped round the normal, diffuse only, its visibility the DIRECT
  light's own (above: it was one tap from a point moved towards the light,
  and that is what threw a second shadow). **Under cover it steps
  aside** (`kFillUnderCover` 0, by `nf_cover`, the near field's own blend
  rule): the near field's probes carry the bounce there. A/B, a torch-lit
  tunnel at 23:00: the fill alone (before) EV100 -0.94, the probes alone
  -0.90, both -0.65 (counted twice). In the open the probes only copy the
  heightfield, which no local light reaches, so the fill stays -- and on
  leaves and grass. A light past the 24th shadowed one lights through
  everything, fill included; the probes leave it out. `--lights-report` at 1280 x
  720, 23:00: torch held 4.27 -> 4.30 ms with the fill; 64 campfires, 24
  shadowed, 6.78 -> 7.74 (the fill's four-tap shadow cost 1.2 ms, one tap
  0.96); no lights 4.07 either way.
- **Local light goes into the AMBIENT target**, so GTAO darkens it in
  creases -- not quite right for a point light, cheap and honest until the
  composite has a third target. The torch has no visible model yet.
- Daytime with no lights: a uniform early-out skips every cluster read;
  walking 2.10 (L2) -> 2.18 ms. Spot lights are implemented, with a
  one-face shadow, but nothing places one yet.
- Keys: `F` carries a torch, `V` drops a campfire 4 m ahead, `C` clears them.

### Mist and volumetric light (ADR-004 L4)

A froxel volume, 160 x 90 x 128, view-aligned and log-spaced from 0.5 m to
6 km (`fog.hlsl`). `cs_fog_inject` gives each froxel the mist's density and
the light it scatters to the eye -- the key light through its cascade shadow
(one tap; this is what makes shafts behind trunks), the sky and the ground,
and every local light in its cluster through its own shadow (a torch's glow,
a campfire's halo) -- blended 1:12 with last frame's, reprojected, from a
Halton-jittered depth in the slice. `cs_fog_integrate` accumulates it front
to back. The composite applies it at each pixel's VIEW depth over the
atmosphere's aerial perspective, and its far end over the sky.

- **Where the mist is: `engine/render/fog.{h,cpp}`**, a 256^2 map over the
  disc baked once per seed on the CPU from `worldgen::biome_mix` and the
  heights -- density at the surface, thinning height, the surface it lies
  on (ground, or the sea). Per-biome `fog` blocks and a top-level `fog`
  block (sea fog, haze, morning, wind, patch size, phase, albedo) in
  archetypes.json; presentation only, the golden gate confirmed it. The
  shader adds wind-drifted patches and the hour (thickest just after dawn).
  **The central, safe biomes and the sea are the misty ones on purpose**,
  to keep the wider map to be found: visibility 1.5-5 km at noon, much less
  at 07:00, when the lowlands fill and the peaks stand out.
- **Densities are MIDDAY values.** The first pass authored them as morning
  mist, the morning factor multiplied UP from them, and noon was a grey
  veil; a haze floor of 8e-5/m also double-counted L2's aerosol (an optical
  depth of 0.48 over 6 km). Both fixed; haze is now 1e-5.
- **The shafts are measured, not judged**: at fixed exposure (`--ev100 13`),
  the sunward sky between the crowns of a wood at 07:00 is luma 152 with no
  mist, 195 with mist and no sun shadows, 176 with both -- the canopy takes
  back almost half of what the mist adds.
- **Every `--shot` prints the post chain's GPU times** (timestamps, smoothed
  over the still's frames): mist inject 0.095 ms by day, 0.142 at night with
  a torch and campfires, integrate ~0.02; `--no-fog` skips both passes. A
  timestamp with no barrier before it is written while the dispatches before
  it still run -- the atmosphere first read 0 ms, its time inside the
  mist's -- so a stamp goes after the transitions that follow a pass.
  Frame-time A/B could not resolve this on a noisy day (mist off measured
  SLOWER than on).
- `N` toggles the mist in the window. The sea's own sky reflection does not
  see the mist yet; distant sea under sea fog reads right because the
  composite fogs it.
- **The exploration layer is not built**: mist that lifts where you have
  been, or weather that rolls in. The hook is `FogMap` -- one density
  function, read in one place -- and ADR-004's L4 section lists the options.

### The exploration fog: layered height fog

How far the land can be seen is a game decision, not only an atmospheric
one: climbing a hill must not show the shape of the island or what lies on
the ground far off, while peaks and high things stay visible enough to want
to go to. `haze.hlsli`'s `height_fog`, applied in `cs_composite` to every
surface and to the sky (to infinity), and by the sea over itself and its sky
reflection. archetypes.json `fog.layers`; `--no-height-fog`,
`--height-fog <k>`. **Since 2026-12-22 both the mist's and this fog's density
default to 0.5** (`fog_density_`, `hfog_scale_`), and this one is multiplied by
both, so it stands at a QUARTER of the authored layers; the sight distances
measured below were taken at 1 and 1.

**On by default.** It was off for a day (2026-11-26) while it blew out at
dawn and dusk -- a glaring orange column over the scene at `--time 18.5`
at spawn; see its colour below. With it off the froxel mist stood in at
1.3x and stopped thinning above 60 m (`mist_top` is tied to it); both are
back as they were.

- **Extinction falls off with ALTITUDE above sea level, not with height
  above the ground.** Three layers, sigma at sea level x exp(-h / H):
  ground 0.0023 / 70 m (the lowland's ~1.5 km), valley 0.015 / 40 m
  (dawn's sea of fog), deep 0.0001 / 1000 m (peaks fade by ~20 km). From
  the lowland every near-level sight line runs through the dense air; a
  summit rises out of it; from a hill above the layer the lowland a few km
  off is hidden, because the line down to it crosses km of the dense air,
  while the ground below, seen steeply, is not. The terrain-following mist
  could do none of this: it thinned over a hilltop as much as over a
  valley, so climbing cleared the view -- that was the complaint.
- **Analytic**: an exponential layer's optical depth along a straight ray
  has a closed form (`hfog_layer`), exact at any range, sky included, with
  the stretch below the base at the base's density. The froxel mist keeps
  the near field's patches, shafts and torch glow, and now thins above 60 m
  by e-folding 120 m (`mist_top`): left alone it fogged summits inside its
  6 km as thickly as the plain, and at dawn hid the far peak entirely.
- **Its colour is the sky's own horizon**, so the land fades into the
  horizon -- warm towards the sun (the table's Mie glow), cool away, dark
  at night -- greyed by cover^2 x 0.9 and dimmed by `storm_dim` as the sky
  light is. Near the eye it takes the heightfield GI's share of open sky
  (a sealed chamber does not glow).
- **The horizon is read by SCATTERING ANGLE, not azimuth** (`hfog_colour`):
  at the azimuth whose angle to the sun is the ray's. Read at the ray's own
  azimuth, every ray towards a low sun's azimuth -- 30 degrees down at the
  grass included -- took the glow two degrees from the sun: the orange
  column, green-tinged where AgX met it, at dawn and dusk, and over the sea
  even looking AWAY from the sun at dusk. (The first fix blended rays
  looking down towards a four-azimuth mean; a quarter of the aureole was
  still a column.) A level ray keeps its own azimuth, so distant land still
  fades into the sky behind it; the glow is now a disc round the sun.
- **The first 150 m take the horizon's mean round the compass**
  (`hfog_mean`, 30/90/150 degrees from the sun; `fog.layers.glow_from`,
  carried in `hfog_b.w`), the sun's angle only past it. The fog has no
  shadows, and with the angle fixed the air round the eye -- the shade of
  a wood, the lee of a hill -- still glowed with the aureole: the spawn
  wood at dusk looking west metered 216 nits against 39 with the fog off,
  128 with this. The froxel mist draws that near stretch's sunlit air
  through the cascades. Old against new at noon and 07:00 (from 120 m up)
  differ by under 1% in the meter; the composite costs the same (1440p
  1.013-1.017 ms against 1.001-1.011).
- **Thinner while the sun is low** (an aesthetic choice, not physics):
  every layer's density x0.5 while the sun is within 5 degrees of the
  horizon, either side, easing back to x1 by 15 degrees
  (`fog.layers.low_sun` [scale, full within, gone by]; `FogMap::
  low_sun_factor`, by the sun's ELEVATION, so it follows sunrise and sunset
  through the year). 18:30 x0.50, 06:00 and 18:00 x0.72, 07:00 and 17:00
  on x1; the shot report's `height fog:` line prints it. The spawn wood
  looking west at 18:30 meters 73 nits against 106 at x1; from 120 m up
  2057 against 2423. The froxel mist is untouched: its own dawn and dusk
  bumps still veil a wood's floor.
- **The valley layer** follows the mist's dawn and dusk bumps over a midday
  floor of 8% (`valley_noon`) and is blown away by wind, (1 - U / 6 m/s)^2
  (`valley_wind`). Rain thickens every layer as it does the mist.
- **Measured** (the shot report's `height fog:` line: the layers' own 2%
  contrast distance, 3.912 / sigma, along a level line; the froxel patches
  add near the ground): at 20 m above sea 1.8 km at noon, 0.7 km at 07:00,
  0.86 km in a storm; at 300 m 37 km, 600 m 71 km. The views: spawn's wood
  closes in within a few hundred metres; from 300 m over the badlands at
  noon the far summit stands as a silhouette while the coast and lowland
  sink into the layer; at dawn a sea of fog; the sea-level view of the
  island's far headland, clear before, is gone into the haze.
- **Cost**: walking at 1440p 7.05 / 7.04 ms against 6.98 / 6.99 without.
- **THE TERRAIN SHADOWS THE HAZE** (2026-12-11, a player at sunset under
  the ring: a golden glare stood in front of a cliff that hid the sun).
  The fog's light is the sky's horizon at the ray's scattering angle, which
  towards a low sun is mostly SUN, and air in a ridge's shadow is lit by
  the sky alone. Three pieces:
  - **The far shadow march also writes the shadow's TOP over each column**
    (`far_shadow.hlsl`'s `u_top`, R32G32F at heap [72], with the penumbra
    width at the ridge that set it), because the ground's visibility says
    nothing about the air 150 m over it. `haze_shadow.hlsli` turns it into
    how lit a point in the AIR is.
  - **The aerial pass carries it** (`atmosphere.hlsl`'s `cs_aerial`, which
    already marches 32 slices of every one of its 32 x 32 rays): it gates
    the atmosphere's own single scattering of the key light per slice (the
    multiple-scattering term is the sky's and stays), and accumulates the
    exploration fog's in-scatter weight that lies in shadow, near and far of
    `hfog_b.w`, into an RG16F volume on the same grid (`u_hs`, heap
    [74..75]).
  - **`height_fog_shadowed` takes it out** with one 3D fetch, as `aerial()`
    reads the aerial volume, leaving `haze_shade.x` of it: the sky's share
    of what lights the air, 2 pi x (sky + ground) over that plus the key
    light's illuminance (`Renderer::haze_shade`). The composite (surfaces
    and the sky) and the sea's own haze read it; the sea's sky REFLECTION
    does not.
  - **A per-pixel march was built first and was the wrong shape**: 16 taps
    of the far map along each pixel's ray cost +0.42 ms in the composite
    and +0.20 in the sea at 1440p (0.03 ms a tap over a 0.16 ms floor) and
    added grain. On the aerial grid it costs nothing measurable -- composite
    0.865 against 0.876 ms, sea 0.739 against 0.742 -- and is stable (the
    air's own frame-to-frame change 0.032 levels against 0.011; the rest is
    the sea, which the glare no longer veils). The price is resolution:
    shafts are as soft as a 32 x 32 grid across the screen.
  - **Measured** at 18:08: looking at the wall from the shore by the spawn,
    the haze in front of its face 238.8 -> 190.2 with the sky over the
    crest 244.6 -> 240.3; standing under the wall, the "sun through rock"
    222.7 -> 114.4. A notch in the crest throws a visible shaft. Noon
    within the drift floor (0.48% against 0.47%), 23:00 identical, cracks 0.
  - **What is left reads lavender**, and that is the atmosphere's own
    multiple scattering at sunset, not a bug: the fog's part alone takes out
    warm light (the band 247/238/222 -> 214/202/192), and with both the
    shaded air keeps R over G ~ B. It is a judgement call, untinted.
  - `BIOMES_NO_HAZE_SHADOW=1` is the A/B (both terms). The froxel mist
    already took the key light through the cascades, which since the same
    day clamp depth so far terrain up-sun casts (Shadows).
- **Not done**: the base is sea level everywhere, so a high plateau is
  clear air (highland, glacier sit at 90-110 m base, relief to 300+) --
  a regional base from the fog map, blurred over a few km, is the next
  lever if plateaus see too far; the lightning flash and local lights do
  not light this fog (the froxel mist carries them); the far terrain rings,
  far shadow and canopy shell still draw to their old reach, which the fog
  now hides -- a draw-distance cut would pay for it.

### Hardware ray tracing: REMOVED (git tag `rt-last`)

ADR-004 L5/L6 built a DXR 1.1 ray-tracing tier: denoised RT key-light
shadows (the default for a while), a traced sky visibility through crown
volumes, DDGI probes, opaque leaf cutouts for the shadow ray, and the
`--rt-report` / `--gi-report` / `--check-rt` instruments. **It was removed**:
it cost ~1.2 ms of a 1440p walking frame (8.2 -> 7.0 ms without it) plus
~300-600 MB of BLAS, TLAS and scratch, and every future dynamic thing --
built structures, animated creatures, particles -- would have needed its own
BLAS upkeep, where the cascades shadow anything that is drawn into them.
Shadows are the cascades with PCSS and the far terrain shadow; diffuse GI is
the heightfield GI with the canopy map.

Everything is in the tag: `git show rt-last:engine/render/rt_scene.cpp`,
`git checkout rt-last -- <path>` for a file, or `git log rt-last` for its
history -- `rt_scene`, `rt_denoise`, `rt_check`, `ddgi`, `leaf_cutout`,
`gi_trace.hlsli`, `rt_shadow.hlsl`, `ddgi_update.hlsl`, and this file's old
sections on them. What it taught that still applies without it:

- **This GPU (RX 7900 XT, RDNA3) traverses in shader code**: a non-opaque
  candidate in an inline RayQuery is a branch in the same loop, so "opaque
  is 2-4x faster" does not hold, and dense geometry costs real traversal.
- **One sample a pixel a frame is grain TAA cannot remove** (it clips to
  the 3x3 neighbourhood, which holds 0 and 1); it needs its own temporal
  filter. Half-resolution traces boiled on swaying trees.
- **A leak test needs the air too**: the haze and the mist assume sunlit
  air, so a sealed chamber glowed until their in-scatter near the eye was
  scaled by the GI's share of open sky at the camera (`cs_hf_camera` now).
- **Hanika's lifted shadow-ray origin** ("Hacking the Shadow Terminator")
  cured self-shadow streaks on smooth-normalled coarse facets -- worth
  remembering for any future screen- or ray-space shadow.
- **What a probe GI's "off" probe means decides its leak**: falling through
  to a coarser cascade handed daylight into a sealed room.

### Canopy shade: the canopy map (ADR-004 L6, step 2)

On by default (`--no-canopy`, `B` for A/B). `engine/render/canopy.{h,cpp}`
splats every standing tree's crown ellipsoid (`crown_volume` in
`tree_mesh.h`) into a 512 m camera-centred map of 1 m texels on the
GPU -- vertical optical depth, tau-weighted crown bottom and top, vertical
transmittance -- then blurs it a-trous into five wider slices
(`canopy.hlsl`). `canopy.hlsli`, included by `shadow.hlsli`, reads it in
`gi_sky_visibility`, so it darkens the SKY term of `gi_diffuse` and
`gi_specular` only: bounce and local lights are untouched. The map is at
heap [38] (t25), a THIRD range of every lit pipeline's shadow table; its
corner and reference height ride in `l_canopy` (ShadowConstants, 432 bytes).

- **It was judged against traced crowns** (while RT existed: `rt-last`). 16
  crowns-only rays a pixel and compares terrain pixels inside 200 m: wood
  0.32 traced / 0.37 map (mean per-pixel error 0.066), spawn 0.51 / 0.48
  (0.077), bare hillside 1.00 / 1.00. One ray a pixel made the "error"
  mostly the reference's own noise (0.31), and pixels past the map's reach
  made it look 0.10 too bright.
- **Neither obvious model is right.** Averaging transmittance over the
  footprint left a dense wood 0.10 too bright; averaging optical depth first
  matched the wood and smeared its dark into clearings. The shipped one
  mixes them 1:3 in log space (`kCanopyMix`), with the slab's 2E3 fit
  (`kCanopyPath` 1.5) for the diffuse path.
- **Cost is the trees' leaf cards, not the map.** Building every frame was
  ~0.15 ms, so it rebuilds only when the tree list changes or the camera
  moves 16 m (39 builds in a 6,000-frame walk). Read per PIXEL, the leaf
  cards' overdraw cost 0.1 ms against 0.02 ms for all the terrain, so trees
  read it per VERTEX (`vs_mesh` / `vs_impostor`; the shadow passes have
  their own entry points, `vs_*_shadow`, because they bind the frame's
  constants where the map's corner would be). Net: +0.06 ms walking.
- At EV100 13 the shaded half of the woodland floor goes from luma 82.6 to
  62.2 (the traced sky: 58.5); crowns seen from above keep their tops.

### Heightfield GI (ADR-004 L6, step 5) -- the diffuse GI

On by default (`--no-hfgi`, `Z`). The world is
mostly 2.5D, and the light that matters -- the sky the terrain round a
point leaves, the light that terrain bounces at it -- comes as often from
off screen as on. `engine/render/height_gi.{h,cpp}`, `shaders/height_gi.hlsl`
(the update), `hfgi.hlsli` (the reader), `hfgi_common.hlsli` (the layout):

- **The map**: 256 x 256 texels of 2 m round the camera. The resident
  terrain is drawn into it from above (`mesh.hlsl`'s `ps_top`, an
  orthographic `mesh_top_pso_`: albedo into RGBA16F, depth for height),
  rebuilt when the camera has moved 8 m, the clock a minute, or 60 frames
  have passed.
- **`cs_hf_light`**: per texel the height, a normal from the neighbours,
  the sun through a march over the heightfield and through the canopy
  map, and the radiance sent back -- albedo / pi times sun, sky and the
  last rebuild's bounce (every further bounce, a rebuild at a time).
- **`cs_hf_gather`**: twelve azimuths out to ~90 m, each rise of the
  horizon a band of terrain whose radiance goes into an L1 spherical
  harmonic, open sky above the last into a visibility harmonic -- analytic
  in elevation. `gi_diffuse` evaluates both for any normal: kSkyMean x
  visibility x canopy, plus the bounce, in place of the two hemispheres.
- **Above and below the top surface**: a point 40 m above it fades to an
  open hemisphere. A point more than 1.5 m BELOW it is under rock or an
  overhang; it looks for the nearest column whose surface is below it (4,
  8, 16 m out) and takes that column's light, faded over 12 m. None: walled
  in, no sky and no bounce. "Below means covered" alone drew every
  overhang's underside black.
- **The air**: `cs_hf_camera` (DDGI's `cs_ddgi_camera` before it) -- the
  map's share of an open sky at the eye, read back, scaling the haze and
  the mist near the camera. Without it the sealed chamber's walls were
  black and its air 13.8 nits.
- **Measured**: the badlands' shade (63, 37, 25) -> (70, 31, 19), DDGI
  (81, 30, 16); the wood's shaded floor 58.1 -> 55.1 (DDGI 44.8), the birch
  trunk (83, 93, 69) -> (57, 75, 54) (DDGI 35, 53, 29). `--leak-test`'s
  no-RT config: sealed and unlit **0.001 nits** (the histogram's floor),
  where the bare fallback leaks 566. **Cost +0.05 ms walking** (2.36 ->
  2.41), against DDGI's +2.8. The DDGI figures above are from `rt-last`.
  After RT's removal, `--leak-test`: sealed 0.001 nits with and without
  mist, the bare fallback 424, outside 709.
- **Not done**: crowns as bouncers (the canopy map dims the sky, nothing
  sends the leaves' green), local lights in the bounce, anything past
  256 m, and true caves seen from inside a big cavern (it sees only the
  nearest opening's light).
- Heap [48..52] the scene's SRVs (t38..t42, a sixth range of the lit
  tables), [53..55] the update's inputs, [56..61] its UAVs; the heap is 64.

### The near field: light under the top surface

The heightfield GI is 2.5D: anything more than 1.5 m under its 2 m map was
"covered", and either borrowed light from a way out found by a search or
went black -- a hard step in every dug pit and tunnel. `engine/render/
near_field.{h,cpp}`, `shaders/near_field.hlsl`, the reader in `hfgi.hlsli`
(`nf_sample`, `nf_depth`, `nf_openness`). On by default; `--no-near-field`
for A/B, `BIOMES_NF_NOREAD=1` updates it but has no shader read it (cost
A/B). The goal set for it: deep is DARK unless something down there emits.

- **The volume**: 128 x 64 x 128 voxels of 1 m round the camera, the field
  (`real_terrain_density` at 1 m) plus the player's edits (their absolute
  value at the 1 m points, scattered from the CPU). TOROIDAL: world voxel w
  is stored at w mod N, so following the camera refills the 8 m blocks that
  scrolled in (48 a frame, dug ones first) and moves nothing. A dig refills
  its blocks and dirties every probe within 12 m. Occupancy (a 1 m ramp of
  the density, R32 so typed UAV loads are guaranteed) with mips to 16 m,
  and a per-column map of the REAL top surface at 1 m (`cs_nf_top`).
- **Probes**: 64 x 32 x 64 at 2 m, 64 rays each -- one per bin of an 8 x 8
  EQUAL-AREA octahedral map (Clarberg 2008), jittered inside it by a hash
  of the probe and the update -- marched through the occupancy at 1 m to
  6 m, where the coarse level takes over (below); the coarse mips only
  SKIP empty 4 m cells. A ray that rises above the
  heightfield's top surface, or leaves the volume, carries back the
  heightfield's sky visibility and bounce in its direction. L1 SH in the
  heightfield's own convention, blended over updates (DDGI's way) by
  exp(-interval / memory): 0.35 s (`NearField::Schedule`, the tuning
  panel's Near field group, `--nf-schedule <fine s> <coarse s> <light s>`);
  an edit's probes start over. **Every probe under cover is traced every
  other frame (the LIVE LIST, below)**; the CPU's round robin, 2048 a
  frame, only places probes and copies the heightfield into the open ones.
  (Until the live list: 4096 a frame round robin with 1.5 s of memory, and
  the 8 x 8 x 8 round the camera on a 60 Hz timer. The history notes below
  are from then.)
  - **32 rays at 0.85 everywhere made the walls DANCE** where the sky came
    in through a small opening -- the bottom of a stairwell 10 m down: a
    few of the 32 rays found it, a different few each frame. Settled at a
    fixed EV100 3.5 (300 frames, then `--shake`), 39k pixels a frame
    jumped more than 20 levels; 64 rays and the box's longer memory, 10.
    The level is unchanged (luma 102 -> 107): that stairwell sees the sky.
  - **A thread a probe was latency, not work.** The pass cost 0.8 ms at
    1440p whether it traced 4,608 probes (play) or all 131k, and doubled
    with the rays: each thread walked its 64 rays in series (up to 96 steps,
    and a lit hit gathering 8 probes), and the pass lasted as long as the
    slowest. A GROUP a probe and a THREAD a ray (the SH summed in group
    memory): **0.818 -> 0.052 ms**, same rays, same image. The timer was
    meant to win that back and could not: the box at 10 Hz cost the same
    as every frame. `BIOMES_NF_PLAY=<fps>` runs a still on play's schedule
    at that frame rate after settling, and `--gpu-profile` prints probes
    traced a frame -- the two that found it. A probe in rock moves 0.9 m along an axis into
  air or switches off. Only probes under REAL cover trace -- under the 1 m
  top map by half a metre, or 1.5 m under the heightfield's (a narrow pit)
  -- the rest copy the heightfield: open air over a slope sits under the
  2 m map's texel maximum, and tracing it doubled the walking cost.
- **A ray that meets rock is lit** (`nf_hit`, step 2): the surface found by
  three bisections, its normal from the occupancy's gradient, then the sun
  (one cascade tap half a metre out along the normal -- the volume's wall
  is a metre-resolution guess at the mesh -- times the clouds' shadow) and
  the probes round the hit (read from the buffer being written, with the
  reader's rock-in-between test): every further bounce, a frame at a time.
  Times a fixed wall albedo (0.26, 0.23, 0.20) over pi. **A fine hit (under
  6 m) is lit by the local lights too** -- the frame's first 32 with a
  shadow, each through one tap of its own map, the distance held to 0.5 m
  (`kNfLightNear`). They came out once: their bounce faded in through the
  probes' history, and a ray that struck rock beside a flame (the inverse
  square at a few tens of cm) lit its probe tenfold for a frame. Back in,
  with the clamp, the short rays, and the FAST LIGHTS: a shadowed light
  that moved or took its shadow slot within 60 frames (the carried torch
  always) gives its probes within 10 m a 0.1 s memory
  (`Schedule::light_memory`, `light_reach`; the live pass tests each probe
  against up to 8 fast lights), so the bounce follows the torch with no
  fade-in. The torch walk
  with the bounce in the probes and no coarse level: the meter's 90th
  percentile 0.234-0.399 nits, sd 0.023 -- what the fill gave. A light
  past the 24 shadowed ones is left out (it would bounce through rock).
- **Far hits are lit by the local lights too** (past 6 m: the coarse
  level's, and a fine ray's that found no coarse probe -- in sealed air
  every fine ray past 6 m, since it takes no coarse bins). Until then a fire
  10 m down a tunnel reached walls more than 6 m from a probe only
  second-hand. A far hit holds the light a FOOTPRINT away -- the patch of
  wall the ray's share of the sphere covers there, 0.25 t for the fine
  level's 64 rays, 0.125 t for the coarse level's 256 (`kNfFootFine`,
  `kNfFootCoarse`) -- or one ray striking rock beside a flame 30 m off lit
  its probe tenfold. It skips a light that MOVED within 60 frames
  (`LocalLightGpu::moving`, the carried torch always): the probes seeing it
  from far keep the coarse level's 1 s memory and would trail its old
  light. A light just placed is not moving; its far bounce fades in over
  that second, and a still shows it whole. Measured at 23:00, fixed
  exposure: a campfire 24 m down the dug tunnel at spawn, walls round the
  camera mean luma 5.84 -> 6.85 (fine rays alone, `BIOMES_NF_NOCOARSE`,
  6.19); the forest cave's chamber fire lights the tunnel walls round its
  opening from 30 m up. Near field 0.097 / 0.096 ms, unchanged; `--shake`
  frame-to-frame change within the flame's own; `--leak-test` sealed 0.001
  nits, the held torch 0.0954 -> 0.0988 (it holds still in the test).
  `BIOMES_NF_NOFARLIGHTS` A/Bs it.
- **Three things made a lit tunnel pulse and creep** (the torch walk of
  `--adapt-test --torch`, its meter's 90th percentile per frame):
  - **One rotation of the ray set for every probe.** Down a straight
    tunnel the sunlit ramp at its mouth is a sliver most rays miss; on the
    frame the shared rotation aimed one up the tunnel, every probe caught
    100 klx at once and the whole tunnel flared 10x -- 16 pulses in 75 s.
    Each probe now turns the set by its own hash (`nf_probe_turn`).
  - **The sun at a FAR hit.** Turned per probe, the same rare rays still
    lit single probes tenfold (the meter wandered 0.25-1.25 nits; 0.22-0.29
    with the near field off). The sun at a hit faded out over 4-12 m of
    ray (`kNfSunNear/Far`); that fade now applies only to a fine ray that
    finds no coarse level to take. A radiance clamp at the sky's mean did
    nothing more and cut real bounce; it went.
  - **Stale probes in the toroidal store**: a block that scrolls in
    clears its probes in the fill pass, so no neighbour reads a probe from
    the far side through `nf_hit_irradiance`. The round robin's memory
    is 1.5 s (3.3 s took half a minute to settle a tunnel walked into).
- **Measured**: 8 m into `--dig-tunnel` at 11:00 and EV100 11, the walls
  round the camera 2.1 -> 5.8 luma (the sunlit shaft bouncing in), the
  floor near the mouth 73 -> 80; sealed and unlit still 0.001 nits, the
  sealed chamber with a torch 0.046 -> 0.053 (its walls bouncing). A torch
  down a STRAIGHT tunnel barely changes: it lights every wall seen
  directly, and 0.26-albedo walls send back ~2% of a lux. Frame-to-frame
  change in that tunnel view (`--shake 60`, raw frames): 0.23 levels on
  average against 0.14 with the probes unread.
- **Cones leaked; rays do not.** The first version traced six 45-degree
  cones through the occupancy mips. At 8-16 m a cone samples 16 m cells,
  where a 6 m roof averages to half open: `--leak-test`'s sealed chamber
  went from 0.001 nits to 18.5. Rays at 1 m put it back to 0.001.
- **The reader**: `hfgi_sample` blends to the probes where a point is under
  the REAL top surface (`nf_depth`, from the per-column map) by 0.5-1.5 m,
  and wherever the heightfield's old covered branch would have run (more
  than 1.5 m under its map). Eight probes, weighted trilinearly, by facing,
  and to ZERO where either of two occupancy loads on the way to the probe
  is rock -- so a tunnel under a metre of roof does not borrow the sunlit
  probes over it. Deciding cover by the 2 m map instead put ordinary bumpy
  ground in the probe path: it keeps the HIGHEST point of each texel.
- **The air**: the mist lit every froxel with the sky's share at the EYE,
  and the composite lit the haze and the height fog the same way, so a
  tunnel seen from a sunlit shaft glowed (centre luma 58; 2 without the
  height fog). Each froxel now records how much ground over it darkens it
  (`nf_openness`: 1 in the open, the probes' mean sky visibility under the
  top surface, 1 inside rock, which nobody sees), `cs_fog_integrate`
  averages that along each view ray, and the composite multiplies its old
  rule by it. Open air keeps the old rule EXACTLY: lighting it by the
  heightfield's visibility instead moved 63% of an open meadow's pixels by
  up to 47 levels, against fog tuned to the old one. With it on, the open
  spawn view differs from `--no-near-field` on 3 pixels in 921,600.
- **`--shot ... --dig-tunnel`** digs a shaft 6 m down at the camera and a
  22 m tunnel along its heading, and stands the camera in the shaft
  looking down it; `--tunnel-in <m>` stands it that far in, looking back
  (`--tunnel-inward`: further in); `--tunnel-up` looks up the shaft;
  `--tunnel-len`, `--tunnel-r`, `--tunnel-depth` its size; `--tunnel-ramp`
  a ramp in from the surface instead of the shaft. From spawn: `--cam -96
  32.5 -440 0 -0.55 --dig-tunnel --time 11 --ev100 11`. A dead end 8 m
  down, 4 m wide, entered by a ramp (`--cam -96 32.5 -440 3.14159 -0.55
  --dig-tunnel --tunnel-ramp --tunnel-len 55 --tunnel-r 2 --tunnel-depth 8
  --tunnel-in <m> --tunnel-inward --time 11`), adapted exposure: the mouth
  EV100 4.6, 10 m in 2.6, from 20 m the meter's floor (-1).
- **Three leaks a long 4 m tunnel found** (a player's report: "my eyes
  adjusted and it was very well lit, with noise"):
  - **The sun at a ray's hit took the cascade by distance.** The near two
    are fitted to slices of the VIEW; a hit behind or beside the camera
    fell outside their maps, where the border reads lit -- full sun on the
    walls of a SEALED tunnel 12 m down, adapted to EV100 0.2-3.4 from run to
    run. Hits take the third cascade, fitted round the camera: -1.
  - **A froxel in rock counted as open air** (chosen so haze over hills
    would not thin). Down a tunnel the last slice before a wall often
    samples inside it, and lit the fog along the whole ray: bright bands a
    metre apart (`--texture 0` showed them; the rock texture hid them).
    Rock now holds no air: no mist, and no part of the ray's openness
    average. Open ground still 1 pixel in 921,600 off `--no-near-field`.
  - **The heightfield's old covered branch** (where the near field does
    not reach) took light from any column within 16 m whose surface lies
    below the point -- any slope -- and lit that sealed tunnel to EV100 5.
    More than 4 m under its map it is now enclosed.
  The reader's probe visibility marches the occupancy every half metre
  instead of two samples, which could straddle a 1 m roof -- and since
  the visibility volume (below) it does so once per voxel, not per pixel.
- **The visibility volume: the reader's march, once per voxel**
  (`cs_nf_vis`, `g_nf_vis` t30 at heap `NearField::kSrvVis`). The per-pixel
  march to eight probes (`nf_clear`, up to ~50 occupancy loads) WAS the
  reader's cost -- with it removed for an A/B the terrain pass at 1440p
  lost 0.66 ms in a cave chamber and 0.39 in a dug tunnel; the probe reads
  themselves cost little. Now each 1 m voxel holds 27 bits, one per probe
  floor(v / 2) + d (d in -1..1 each way: every cell a reader within half a
  metre of v can fall in), set by the same half-metre march from the
  voxel's point to the probe where `nf_probe_mode` places it; a voxel in
  rock may climb a metre out first (the reader 0.4 m off the surface
  rounds into rock as often as not). It is computed for the blocks filled
  each frame and the held blocks round them, skipping buried rock and air
  3 m over the top map. Terrain pass, march -> mask: sealed chamber 3.20 ->
  2.65 ms, torch-lit 3.31 -> 2.73, torch-lit 4 m tunnel 1.70 -> 1.39, cave
  mouth 2.23 -> 1.93, the shipping world's dug ramp tunnel 1.79 -> 1.47.
  Stills match the march's to 1 level (the cave mouth's leaves aside), the
  thin-roof tunnels (1-1.5 m of roof, `--dig-tunnel --tunnel-depth 3.5`)
  on 0.06% of pixels, `--leak-test` 0.001 nits. Walking 6.14 / 6.36 ms
  (shipping / caves) against the march's 6.17 / 6.38. 4 MB. Every table
  that reads the probes declares t30: terrain (rocks, character), trees,
  foliage, the heightfield GI, the mist.
- **Two levels** (Split Radiance Cascades' idea, `docs/2607.20384v2.pdf`:
  a coarser level with more directions over the longer interval, merged
  into the finer; not its hash map, screen-space split or hardware rays).
  The COARSE level (`cs_nf_coarse`) is one probe per 8 m block (2048),
  placed on the block's 1 m lattice point that is air, under cover by the
  fine probes' own rule, with least rock beside it, then nearest the
  centre (open air takes the heightfield's answer in every bin; all rock,
  none) -- kept until the block is filled again. 256 rays, four per
  octahedral bin (the cascades' branching), each in its quarter of the bin
  jittered by an R2 sequence over the probe's updates, marched from the
  probe and counted from 6 m to 48 m; a bin keeps (a R, a G, a B, a vis)
  and a, the share of its rays that got 6 m clear, blended with a 1 s
  memory (`Schedule::coarse_memory`); the covered ones are on the live
  list, every frame, the R2 sequence stepping once an update. A fine ray that
  gets 6 m clear takes ITS bin (`nf_merge`) from the eight coarse probes
  round its probe -- trilinearly, by a, and only those the fine probe sees
  (`nf_coarse_seen`, once a probe by eight threads; per ray from its 6 m
  point it was the fine pass's longest chain) and, where their own 6 m
  point is air, whose point the ray's sees -- and stops; with none, it
  marches on as before. Measured:
  - **Rays pinned to bins, not a rotated Fibonacci set.** With the set
    turned per update, WHICH coarse bin a ray landed in was a lottery: a
    sunlit mouth 25 m off caught by one ray or three, and the meter
    wandered 4x over seconds. **Equal-area bins:** the plain octahedral
    map's strata run from 0.32 to 1.65 of the mean solid angle, and a
    sunlit patch in a heavy one jumped the stairwell's mouth on 202 pixels
    where equal-area gives 19. **Fresh random jitter for the fine rays,
    not R2**: the round robin returns to a probe every ~32 frames, a stride
    that walks the sequence slowly across a bin -- updates in a row all
    miss a sunlit patch, then all catch it: 8,467 pixels.
  - **The coarse level's direct sun still fades, 6 to 24 m**
    (`kNfCoarseSunFar`). Unfaded, its 4 rays a bin found a sunlit patch
    20-40 m down the test tunnel by chance; unlit and 20 m in, the 90th
    percentile wandered 4x over seconds (sd 70% of the mean). Faded, the
    patch's light comes through the fine probes beside it. Not clouds:
    `--no-clouds` gave the identical run. A longer coarse memory (3 s)
    only stretched the settle after walking in (gaps.md).
  - **A still iterates both levels four times a frame** (`kSettleIters`)
    and the coarse level takes the plain mean of a still's updates: the
    levels bounce off each other, and a still's ~17 frames at a second's
    memory left the stairwell's side tunnel 10x too dark against play.
  - Torch walk (`--adapt-test --torch`, 20 m in): 0 frames where the 90th
    percentile doubles; it holds 0.234-0.318 nits (mean 0.265, sd 0.014;
    before: 0.217-0.431, sd 0.022). Unlit: EV100 holds the 1.5 floor, p90
    0.031 nits. Stairwell (`BIOMES_NF_PLAY=60`, `--shake 300 --ev100 3.5`,
    pixels a frame changing over 20 levels): [11, 19, 6, 1, 5, 0, 4] against
    [131, 20070, 907, 20, 95, 9, 38] -- the 20k was a round-robin probe at
    the sunlit mouth taking a 30% step. `--leak-test` sealed 0.001 nits.
  - `BIOMES_NF_NOCOARSE`, `BIOMES_NF_NOLIGHTS` A/B the two halves;
    `BIOMES_NF_DBG=1` paints a fine ray that took the coarse level red and
    one that found none green, `=2` counts (placed, bin open, visible),
    `=3` never merges (the merge's cost); view with `--texture 0 --tonemap
    0 --ev100 1`.
- **Cost** at 1440p, walking: +0.17 ms before the hits were lit, +0.22 /
  +0.25 with them (8.27 / 8.40 against 8.05 / 8.15); the probe pass is
  ~0.05 ms in a tunnel since it went to a thread a ray (above). **With two
  levels** (the torch tunnel, `BIOMES_NF_PLAY=60 --gpu-profile`): 0.115-
  0.121 ms at 1440p and 4K alike (both levels off 0.074-0.076; coarse pass
  without merging 0.107 -- the coarse pass ~0.03, latency-bound by its
  48 m rays, the merge's visibility ~0.015, the lights at hits ~0.005).
  Walking at 1440p 8.34 ms against 8.35; `--lights-report` +0.06-0.09 ms
  on every row (the coarse pass, lights or none).
- **The live list, and the clock jumping.** Fast-forwarding the clock left
  tunnels lit by daylight for ~10 s after the jump: a 3,000x fall through
  the round robin's 1.5 s memory, the box's 0.35 s, the coarse level's 1 s,
  each bouncing off the others. `--shot ... --clock-jump <hours> [s]
  [ramp s]` is the instrument (`build/time_jump.txt`: the meter's 10th
  and 90th percentiles in nits, every simulated 1/30 s, after 2 s at the
  still's hour; with a ramp the clock runs there evenly, as H does).
  - **Only probes under cover trace**: 1,128 fine and 21 coarse of 131k
    in the test tunnel. Every probe every frame was 0.45 ms. So in play the
    CPU's list is classified a THREAD a probe (`cs_nf_classify`: copy, off,
    or mark to trace -- fresh if dirty), `cs_nf_live` compacts every probe
    marked to trace into a list on the GPU (and every covered coarse
    probe), `cs_nf_live_args` writes an indirect dispatch, and
    `cs_nf_probe_live` / `cs_nf_coarse_live` trace them -- fine probes half
    the list a frame (`Schedule::live_stride` 2, ~33 ms; stride 1 is
    0.138 ms against 0.104), coarse every frame (its pass is latency, a
    handful of groups of 48 m rays, so it runs beside the fine pass with no
    barrier between: a fine ray takes a bin from this frame or the last).
    Past 8,192 fine probes a frame the list is walked in longer turns.
    The counts live in two slots by the plan's parity, so no reset
    dispatch; `--gpu-profile` prints the lists' lengths and marks each pass.
  - **A jump of the light starts over.** `Renderer` measures each frame's
    change (|ln| of the key light's and the sky's ratios, plus the key's
    turn over 0.05 rad, `NearField::set_light_change`); past 1 (a time skip
    over ~10 minutes, the key passing from sun to moon) the near field
    clears its probes and settles in the frame as a still does (both levels
    iterated four times: one frame at a still's cost, unmeasured), the heightfield GI rebuilds four
    frames running with the first dropping the old bounce
    (`HeightGi::reset_bounce`), and the mist drops its history. Shortening
    every blend by the change instead (exp(-c / 0.1)) made the meter jump
    4x frame to frame through a fast sunset; with the live list a fast
    clock is followed anyway. `BIOMES_NF_NORELIGHT` A/Bs it.
  - **Measured**: the stairwell 14:00 -> 23:00, the 90th percentile within
    10% of night in **1 frame** (9.4 s with the live list and no reset,
    over 12 s before either); the pit 04:00 -> 12:00 in 0.3 s; 17:30 -> 20:00
    over 25 s (H's rate) no frame doubling, at night before the clock
    stops. The torch walk holds 0.234-0.294 nits (sd 0.010), unlit 0.029
    (sd 0.003); the stairwell's flicker [15, 19, 9, 2, 9, 1, 4];
    `--leak-test` 0.001 nits.
  - **The R2 sequence must step once an update.** It stepped once a lap of
    the coarse round robin; traced every frame, a coarse probe re-traced
    the same 256 directions 16 frames running and blended them as new, and
    the unlit tunnel's meter came in bursts (sd 0.025 against 0.003).
  - **Cost** (the torch tunnel, `BIOMES_NF_PLAY=60 --gpu-profile`, the
    near field's marks summed): 0.104 ms at 1440p, 0.106 at 4K -- below
    the 0.115-0.121 before the live list: fill 0.001, coarse round robin
    0.007, classify 0.005, lists 0.004, live 0.087. Walking 8.37 ms; the
    lights report within noise. It was +0.8 ms twice over before two finds: the
  shallow cover test (above), and **HLSL's `&&` does not short-circuit**:
  `knf > 0 && nf_sample(...)` ran the eight probes on every terrain pixel
  and threw the result away. Call anything costly inside an `if`.
- **Sky access: a ray that leaves the volume through SEALED air is dark**
  (`engine/render/sky_access.{h,cpp}`, step 1 of the underground GI plan:
  a flood over air as the base layer, the probes as detail). With caves
  back on (a scratch biome table, `cave_density` 0.7), a 42 m chamber 750 m
  from spawn -- sealed, by a flood fill -- metered 4 nits at noon and 0 at
  23:00: a ray leaving the 128 m volume took the heightfield's sky
  (`nf_escape`), and the chamber is longer than the volume. A CPU flood
  over 1 m cells (the field at a 1 m voxel and the edits, as the GPU fill
  has them) labels underground air open or sealed: air above the column's
  height plus the overhang term's reach there is open by construction;
  a search from an unlabelled cell goes highest-first through air, and
  reaching open air labels everything it saw open, exhausting the
  component labels it sealed (over 4 M cells: sealed). Per 8 m block a
  mask goes to `cs_nf_mark`, which stores sealed air in the density
  volume less 1000 (`kNfSealBias`: still air, occupancy still 0), and
  `nf_march` returns dark when it leaves the volume from air the trilinear
  weights call sealed. **The air followed**: a line of sight from sealed
  air stays in it until it meets rock, so a camera in sealed air
  (`NearField::camera_sealed`, `l_nf.w` 2) sees nothing else. Then the
  mist takes no sun and no eye's sky share (only the probes' openness),
  `nf_openness` is 0 past the volume, and the composite's haze no longer
  ramps back to daylit air past 64 m (`storm.y`). With the probes fixed
  alone the walls went black and the haze down the 146 m tunnel glowed
  white against the dark-adapted eye; each of the three took a fixed-
  exposure A/B to find. The chamber now meters 0 nits (the 1.5 floor) at
  noon and at night, a torch in it -2 EV100; every open view (sinkholes,
  the shipping world, `--leak-test` 0.001 nits) is unchanged.
  `--leak-test` now searches for its site from the spawn: from (40, 40),
  the pre-v16 centre, it found only sea on v18 and reported nothing. With no caves and no edits a block's mask is zero without
  touching the field: the shipping world spends 0 ms, a dug tunnel 5 ms
  once. A cave world's still spends 0.2-0.8 s of CPU on it.
  The `sky access:` line of `--gpu-profile` counts bricks, searches and ms,
  and the blocks not labelled yet.
- **The flood runs on its own thread** (`SkyAccess::run`). It ran in
  `plan`: flying over the sealed chamber at 20 m/s the worst frame was
  254-267 ms, now 11.2 (median 5.2 and 99th 9.1 ms either way; the
  shipping world's flight unchanged). The main thread posts requests (a
  block's mask, the camera's cell, an edit) and takes results; the worker
  owns every label. Results carry the generation of the last edit they
  saw: the main thread drops older ones, and the worker skips a request
  made before an edit the main thread has since made (it asks again).
  The edit store is read under a shared lock only while a batch of bricks
  is evaluated; `GameWorld::dig` and `load_edits` take it exclusively
  (`GameWorld::edits_lock`). **Until a block's answer comes**, its
  marks are the "not labelled" rule: air under the top surface counts as
  sealed (`cs_nf_mark`, flag 1, read from the top map -- so the mark pass
  now runs after `cs_nf_top`): dark, never a leak. A still waits for the
  worker every frame it settles, so stills are as before to the probe
  count. **An edit forgets only what it can have changed**: every
  component of air within a cell of it, by a fill through the labels
  themselves (open-by-construction cells stop it), and the bricks it
  touched. Measured with `--dig-play 240` (a small dig every sixth frame,
  each frame timed with its dig, `<shot>.digplay.txt`): 8 m over the
  sealed tunnel, worst frame 21.0 -> 7.2 ms and the flood's work 510 ->
  48 ms; digging the 42 m chamber's floor (each dig re-labels the whole
  chamber, ~0.1 s on the worker), worst frame 83 -> 7.3 ms. The GPU keeps
  a block's old marks until the new answer, so a dig that breaks into a
  sealed cave lets the light in ~0.1-0.6 s later. A/B: `BIOMES_SKY_SYNC`
  (wait every frame) and `BIOMES_SKY_FORGET_ALL` (an edit forgets every
  label) -- both set is the old behaviour.
- **Step 2: distance to the sky, not open or sealed.** With v10's cave
  densities -- caves reached through layer 7's shafts, the likeliest kind
  of cave system -- 14 of 19 sampled open columns were 200 m or more by
  path from any opening, the farthest 1,163 m, and that air read as OPEN:
  the deepest tunnel lit at noon (walls and white haze at EV100 4) and
  dark at 23:00. (The shallow and sinkhole stress variants have none of
  this: sealed, or open within 64 m.) The flood now gives every cell the
  shortest path through air to the sky -- to air with open sky straight
  above it (`sky_floor`) -- capped at the reach, 255 past it or sealed:
  for a batch of requested blocks a forward search through air from all
  their cells out to the reach, noting every sky cell met, then a search
  back from those over what it reached, which is exact for the requested
  cells and costs the air within the reach however big the cave. The GPU
  keeps a byte a voxel (`u_sky`, R32_UINT, `cs_nf_mark` writes it; the
  density volume is no longer biased) and turns it into an access
  exp(-path / L): a ray that leaves the volume brings back the
  heightfield's sky times the access of the air it left by
  (`nf_sky_access`), probes gate on access under 0.01, and the camera's
  darkness (1 - its access, `l_nf.w` 1 + it, `storm.y` in post) dims the
  air where the near field knows nothing (`nf_beyond`: past the volume,
  and its 2 m edge band) -- and, when it is total (sealed, or no sky in
  the reach), every froxel it sees, as step 1 had it: graded, a camera
  down a tunnel still sees the sunlit air at its mouth. **L is
  archetypes.json `underground` sky_falloff_m (12 m), live in the tuning
  panel's Near field group, and `--sky-falloff <m>`; sky_reach_m (96 m)
  caps the flood**, for cave designs to come. Measured: the deepest v10
  tunnel at EV100 4 is black (luma 3, the display's floor; it was lit),
  its live probes 4,162 -> 2,021; the sealed chamber stays black (3.0 at
  EV100 6); every dug tunnel and the cave views match their stills from
  before within noise, the sinkhole's cave mouth 1% darker (122.2 ->
  120.9: cave air 20-60 m from the sky); flight and dig-play frame times
  unchanged; `--leak-test` 0.001 nits. A camera rounding into rock (a
  still's camera set in a wall) takes the nearest air within 2 m.
- **Probes in sealed air with no light near do not trace** (`nf_gated`,
  `BIOMES_NF_NOGATE` for A/B). Neither sun nor sky can reach sealed air,
  so only the hits' local lights (the frame's first 32, shadowed) can: a
  fine probe is gated past a light's range + 8 m (a hit's 6 m and the
  probes round it), a coarse one past range + 48 m. Gated, a probe is held
  VALID and black -- switched off, the reader would fall back to the
  heightfield's covered branch, which can borrow light. `cs_nf_live`
  checks the gate both ways every frame over every traced probe, so a
  torch carried in wakes its probes that frame (fresh, from black).
  Measured (1440p, play's schedule): the sealed 42 m chamber 21,440 fine
  and 502 coarse live probes, 1.17 ms -> 3,501 and 0, 0.11 ms; standing
  on the surface over caves 8,022 -> 2,712, 0.58 -> 0.10 ms; the tunnel
  under spawn 9,250 -> 2,897, 0.63 -> 0.10 ms; the list pass +0.007 ms.
  With a torch in the chamber 8,215 and 462 stay live (0.66 ms) and the
  still is the ungated one's to 1 level in 255. Sinkholes and the shipping
  world are unchanged (no sealed air). Walking the cave world 6.72 ->
  6.38 ms against the shipping world's 6.15.
- **The coarse level, A/B'd in caves** (`BIOMES_NF_NOCOARSE`; play's
  schedule, fixed exposure, stills and `--shake 300` raw frames). It
  carries daylight from past 6 m and is worth it there: a dug ramp
  tunnel 10 m in is 40% darker without it (luma 9.4 -> 5.4) with a
  1,494-pixel flicker frame, for 0.02 ms; under a sinkhole's overhang the
  ceiling loses the sunlit floor's bounce (up to 51 levels). In SEALED air
  it did nothing -- a torch in the 42 m chamber and in the 4 m tunnel
  drew the same stills with it off, for 0.36 and 0.16 ms -- so coarse
  probes in sealed air are gated with lights or without, and a sealed fine
  probe takes no coarse bins (`merge`): finding which coarse probes it
  sees cost more than its rays marching on themselves. Torch-lit tunnel
  0.32 -> 0.19 ms, chamber 0.69 -> 0.38. Rejected, measured: coarse rays
  stopping at 24 m (`BIOMES_NF_COARSE_REACH`) cost the same and darken
  the dug tunnel 20 m in by a third; coarse probes every other frame
  (`BIOMES_NF_COARSE_STRIDE`) saves 0.02 ms.
- **The merge's per-ray test is for OPEN coarse probes only.** In open
  cave air the coarse level's cost was the fine probes' merge, not the
  coarse rays: per ray, a march from its 6 m point to each coarse probe's
  6 m point along the same direction, up to 14 m to up to eight probes.
  With that test removed (an A/B) the near field went 0.44 -> 0.23 ms in a
  cave mouth, the coarse level then costing nothing, and every still
  matched within run-to-run noise -- the dug ramp tunnel included. The
  failure the test was built for is an OPEN coarse probe (meta 1: the
  heightfield's daylight in every bin) over a tunnel's mouth lending a
  ray down the tunnel the sunlit hillside, so only open ones are tested
  now. Cave mouth 0.44 -> 0.25 ms, trench floor 0.46 -> 0.26, cave 0.49 ->
  0.28; dug tunnels unchanged (their mouth's probes are open). Stills and
  `--shake` raw frames match within noise in the shaft-and-tunnel, ramp
  tunnel 10 and 20 m in, cave mouth and cave; the torch walk's 90th
  percentile 0.234 / 0.235 nits, sd 0.0100 both. Two things tried that
  did nothing, so nobody tries them again: nested ifs in place of the
  `&&` chain (the compiler already skipped), and a march that jumps empty
  4 m cells (beside a surface they are never empty).
- Heap: [40..42] (t26..t28, the range every lit table kept from DDGI): the
  probes, the occupancy, the top map; **[43] (t31) the 0.5 m analytic
  cascade** -- the first of the two slots free since DDGI went -- a range
  of its own in every table that reads probes; [112..121] the near
  field's own (its visibility volume's SRV and UAV the last two);
  [122..124] the mist's openness volumes (t16 in post). The mist root and
  the heightfield's camera pass declare the range too.
- **A 0.5 m ANALYTIC CASCADE WAS BUILT AND REMOVED** (ADR-011 phase 3;
  tag `indoor-probe-last`, docs/adr-012 for why). A third level under the
  2 m probes -- 32 x 24 x 32 probes over 16 x 12 x 16 m round the camera,
  32 analytic rays against the player's PIECES only, the 2 m level's
  answer for a ray that met none -- with DDGI depth moments and a
  Chebyshev visibility term on both levels. It worked: a sealed hut read
  145x darker than the same scene with the lighting not told. **It was
  removed because a wall is 0.12 m and the cascade was 0.5 m**, so every
  artefact was the lattice: a bracket straddling a wall, a depth bin
  straddling a discontinuity, and a box CENTRED ON THE CAMERA whose edge
  walked through a room -- the same hall reading 9.8x from its middle and
  72.5x from one end. The near field is a TERRAIN system again and the
  pieces are out of it entirely.
- **A building is in the volume too** (ADR-009 phase 3): a cell inside a
  placed piece is scattered solid in the same list the edits use, and the
  sky-access flood stops calling the air over a hut open by construction.
  See Building for the measurements and `--no-build-gi` for the A/B.
- **A BUILDING IS NO LONGER IN THIS VOLUME AT ALL** (2026-11-30): a 1 m
  lattice cannot represent a doorway, so the construction layer's light
  is a scalar cast against the pieces' own boxes instead (see Building,
  phase 3). The two entries below are kept because what they found about
  `nf_sample`'s CONTRACT is true of natural ground as well -- a probe
  leaves no bit for two unrelated reasons, and only one of them is
  darkness -- but a building can no longer be what triggers either.
- **"NO PROBE TO ASK" IS NOT "NO LIGHT HERE", and for as long as the
  volume has existed it was the same answer** (found 2026-11-30 by a
  player, in a hut they had just built: dead-black patches on the floor
  and the walls that "read as shadows, but are not from any light I think
  I have in the scene" -- and they were not shadows at all, they were the
  ambient going to exactly zero, which turns every real sun shadow inside
  a room into a hole). `cs_nf_vis` packs which of the 27 probes round a
  voxel it can see into bits 0..26, and a probe leaves no bit for two
  unrelated reasons: ROCK BETWEEN (a tunnel under a metre of roof must
  not borrow the sunlit probes over it -- the honest dark the volume
  exists for) and NO PROBE PLACED (`nf_probe_mode` switched it off, every
  candidate within 0.9 m buried). `nf_sample` saw one empty mask for both
  and returned, by its own contract, "true with zeros" -- which
  `hfgi_sample` takes at `knf >= 1` as the whole answer and paints black,
  with no fallback.
  **A BUILDING is where the second one happens**, because its lattice is
  fake rock and there is a lot of it: `solid_block` marks every 1 m cell
  the piece's box OVERLAPS, and `piece_obb` inflates a piece to at least
  `kVoxelInflate` (0.25 m) half-thickness -- so a 12 cm wall claims every
  lattice point within 0.75 m of its plane, a band a metre and a half
  wide, and a floor claims the air up to 0.75 m over itself. In a 4 m
  room the 2 m probe lattice lands in that band, every probe switches
  off, and a reader standing in real air on a real floor under an open
  sky was told its ambient was zero.
  Bit 27 (`kNfVisPlaced`, near_field_common.hlsli) separates them: set
  when at least one of the 27 was PLACED, visible or not. `nf_sample`
  returns false where it is clear -- the near field says it does not
  know, and the caller keeps its own rule for open air -- and true with
  zeros only where a probe really is walled off.
  **Measured** on `--build-test`'s hut, the ambient target alone
  (`--post-debug 7 --ev100 10`): dead-black pixels (luma < 6) **87,715 ->
  1,269**, mean 104.5 -> 139.9. `kVoxelInflate` 0 gives the same picture
  to the digit, which is what says the inflation is the proximate cause
  and the conflated answer the real one -- the bit is kept over the
  constant because it costs nothing and leaves the flood, the navmesh and
  the grass exactly as they were. **No leak**: `--leak-test` sealed
  0.00101 nits, a sealed hut 29.0 against 465.6 with the layer not told
  (16.1x) and 399.4 with a doorway. The natural world does not move at
  all -- a cave mouth still is identical (0 pixels over 2 levels), since
  wherever there is real air there is a probe in it -- and walking is
  6.42 ms, unchanged.
  **Two things made it live a long time.** `--no-build-gi` does NOT
  remove it (it takes the building out of the near field, and the patches
  that remain are the sun shadows that now have no ambient to sit in), so
  the obvious A/B exonerated the obvious suspect; `--no-hfgi` is the one
  that removes it outright, because it switches off the reader. And
  `--build-test`'s own `build_inside.bmp` had been showing it since the
  day the hut was first drawn: black wall faces beside sunlit ones read
  as contrast, not as a fault. **Look at the AMBIENT TARGET
  (`--post-debug 7`) before calling a dark region a shadow**: a shadow
  has a shape the sun explains, and 87,000 pixels of ambient zero bounded
  by straight axis-aligned edges do not.
- **AND A ROOM IS THE KINDEST SHAPE THE BUILD SYSTEM CAN MAKE** (found the
  same day, by asking whether the bit above holds for anything else).
  Sections 2-20 of `--build-test` build one hut, so the hut was all that
  had ever been measured. **Section 21** builds four subjects a room does
  not exercise -- a corridor ONE MODULE wide, a deck ONE MODULE over the
  ground with three sides closed, posts and beams, and a SEALED 1 m cube
  -- and two of the four failed, in opposite directions.
  **The deck put 1,987 dead-black pixels** on the ground where the gap
  meets a wall (`--post-debug 7 --ev100 10`), gone with `--no-build-gi`,
  so the building's own fake rock; the corridor and the lattice were
  clean. The bit above does not catch it, because it only separates "no
  probe placed" from "probe placed": here probes ARE placed and all eight
  are walled off by the inflation.
  **The eight are the TRILINEAR BRACKET; the mask describes TWENTY-SEVEN**,
  and nineteen of them were computed and never asked. Where the eight give
  nothing, `nf_sample` now sweeps the other nineteen by inverse-square
  weight. That is not a guess: it is the same line-of-sight march
  `cs_nf_vis` already made, over a wider neighbourhood, with the trilinear
  weight dropped because the point is no longer bracketed. It runs only
  where the eight gave nothing, which over open ground and in a room is no
  pixel at all.
  **The guard is in NITS, not in pixels of a still**: the capture's own
  readback already maps both HDR targets for the crack count, so it also
  counts `dark_ambient` -- drawn pixels whose AMBIENT target is exactly
  zero, over the whole frame rather than below the horizon. No exposure
  and no tonemap can hide that, and "exactly zero" is a different fact
  from "honestly dark". Section 21 asserts **0** on the three open
  subjects; mutation-tested, the widening removed gives 17-23 on the deck
  and 21b goes red. A first bound of 64 was written before the mutant was
  run and would have passed it -- **run the mutant before choosing the
  threshold, not after**.
  **No leak and no cost**: `--leak-test` sealed 0.00101 nits, a sealed hut
  30.9 against 465.6 with the layer not told (15.1x); the cave mouth still
  is identical (0 pixels over 2 levels); walking 6.45 ms.
- **WHAT IS NOT FIXED, AND CANNOT BE AT THIS LATTICE: a SEALED cavity
  smaller than the probe pitch.** The 1 m cube's interior measures 20.65
  against `--no-build-gi`'s 20.66 -- the building layer contributes
  NOTHING inside it, and it is lit by the open air's rule as though the box
  were not there. No fallback rule can fix that, because **a sealed 1 m
  cavity and an open one are the same object on a 1 m lattice**: the
  enclosure is invisible at the resolution the question is asked. The
  sky-access flood cannot grade it either -- `nf_sky_access` skips rock
  voxels and averages the AIR ones, and a building's interior air IS rock
  in that lattice, so it reads ~1 inside the cube. What it needs is a
  finer probe lattice inside build cells: at 0.5 m, any air slab thicker
  than the pitch provably holds a probe (worst case axis-aligned; a turned
  piece's diagonal slab is better covered, planes spaced p/sqrt(3)), and
  the smallest module gap is 1 m less two plate thicknesses, about 0.88 m.
  Nothing shows it yet -- a player cannot get inside a 1 m cube -- and a
  2 m sealed room is where it would first read.
- **A DISTANCE TRANSFORM OVER THE OCCUPANCY IS BUILT AND OFF**
  (`BIOMES_NF_DIST=<first jump>`, `BIOMES_NF_DIST_SLAB=<voxels of z>`,
  `BIOMES_NF_DIST_ALWAYS`, `BIOMES_NF_SPHERE`; ADR-010 A3, 2026-12-02). A
  jump flood over the toroidal volume -- in coordinates RELATIVE TO THE
  ORIGIN, because index i holds world voxel i + kN and a flood that
  wrapped would carry a distance 128 m across the world -- nine
  dispatches and 10 MB, allocated only when asked. **0.462 ms for the
  whole volume at 7 steps**, 0.388 at 5, 0.263 at 3; and it only has to
  run on a frame that FILLED BLOCKS, which is where the occupancy
  changed: **106 of 2,962 frames at a walk**, so 0.017 ms a frame
  amortised with a 0.46 ms spike on those frames. Unlike the build
  field's fills it is well occupied (16,384 groups) and scales with the
  dispatch, so a slab costs its share -- 0.140 ms for the 40 voxels an
  incremental update would need (an 8-voxel scroll and a 16-voxel halo
  either side).
  **It is OFF because the thing it was wanted for does not work**:
  sphere tracing `nf_march` with it is **0.086 -> 0.102 ms, 19%
  SLOWER**, for the same picture (mean luma 4.709 -> 4.777, 0.068% of
  pixels over 2 levels). The march does not take fixed steps -- it
  strides 2.0 m through any empty 4 m cell off mip 2 and only falls to
  0.5 m near geometry -- so the saving is confined to semi-open space,
  and the distance read swaps a hot mip-2 sample for a cold 4 MB volume.
  **And the obvious saving LEAKS**: letting the field be the occupancy
  test too (rock is a voxel at distance 0) means a ray grazing a wall
  never enters a rock voxel, because the trilinear occupancy crosses 0.5
  half a voxel earlier -- the tunnel came out 48% brighter (4.69 -> 6.95
  mean luma, 37% of pixels) and was still slower.
  **The instrument had a hole in it**: `cs_nf_probe_live` and
  `cs_nf_coarse_live`, the two passes that actually march, had no
  profile mark after them, so `--gpu-profile` charged their time to
  whatever ran next and this class's cost read as 0.001 ms. `near field:
  live trace` is that mark.
- **Not done**: see gaps.md -- the walls' own material, emitters as a
  kind of light, and the volume's reach. How dark a deep tunnel LOOKS is
  not the near field's: it gives the light (none, sealed), and dark vision
  (the exposure floor by open sky, slow adaptation, the display's floor)
  decides what the eye makes of it.

### Screen-space bounce (ADR-004 L6, an experiment, OFF by default)

`--ssgi` (`X`). `post.hlsl`'s `cs_ssgi`, at half resolution after AO:
three slices swept both ways, each depth sample a thick occluder setting
bits in a 32-sector visibility mask (Therrien et al. 2023), gathering the
light this frame's two scene targets say leaves it. The scene reads it NEXT
frame in `gi_diffuse` (`ssgi.hlsli`), reprojected through last frame's
matrix (`l_prev_vp`, `l_prev_cam` in ShadowConstants, now 576 bytes in a
1 KB buffer) with a depth check. Heap [45] SRV (t29, a fifth range of the
lit tables), [46] UAV; `--post-debug 3` shows it.

- **It measured as not worth it here**: shade +1-2% (wood floor 58.1 ->
  59.5, a firelit night 14.5 -> 15.1, the badlands 63 -> 66 red where DDGI
  gives 81) for +0.3 ms walking. The bounce that matters in this world
  comes from terrain and canopy that is OFF screen or behind the camera:
  a slope facing the camera is lit by what is behind the camera. That is
  structural, not tuning -- a 30 m reach and distance-scaled thickness
  moved it a point.
- **A debug lesson**: a reader that tests with a CONSTANT texture value
  cannot tell a wrong uv from a right one. Four probes (`BIOMES_SSGI_DBG`
  1 bounce-only ambient, 2 without the depth check) pointed at bindings and
  slots before a uv-coloured probe showed the reprojection was right and
  the content simply small; and the post view's own auto-exposure made it
  look bright. View such things at the scene's fixed exposure.

- **Cracks are counted in the engine, as UNDRAWN pixels** (ADR-004 L0):
  below the horizon, far depth, and both HDR scene targets still at their
  clear values -- read before TAA and the tonemap, so neither can hide a
  hole. Every `--shot` writes the count to `<shot>.txt`. Trust it over the
  old sky-colour test, which TAA had ALREADY blinded: on the rough hillside
  it read 0 with post on against 49 real pinholes with post off. Far depth
  alone is not a crack either -- the sea beyond the clipmap writes none.
  The sky's clear value is `kSkyHorizon` in nits, chosen to be exact in
  half float so the test compares it exactly.
- **A skirt straight down −normal is edge-on to a wall seen face-on.** The
  rough hillside's ~50 "pinholes" (2420, 118, 3390) were one slit, 5 x 20
  px: a steep wall crossed by a LOD 0 / LOD 1 border at z = 3456, viewed 15°
  off its normal, so the curtain covered nothing and the ~1 m strip between
  the two meshes showed sky. The shot report now lists the undrawn pixels;
  `--pick` on them gave the wall, the border and the LODs in one run. The
  skirt now also leans outward along the surface, as a flange under the
  neighbour: undrawn 49 → 0. Leaning two voxels along the raw tangent stood
  dark fins up on distant ridges (a coarse LOD's field normal describes
  relief its mesh lacks), so the lean is one voxel and never climbs.
- **Occlusion is per surface, in the targets' alpha.** Contact shadows over
  foliage turned every crown nearly black: leaf cards shadow each other
  everywhere inside the march, and the cascades already shadow them at their
  own scale. The direct target's alpha says how much contact shadow a surface
  takes (ground and bark 1, grass 0.3 at the root to 0 at the tip, leaves 0);
  the ambient target's alpha does the same for AO (leaves 0.6, grass BY
  HEIGHT up the blade, 1 at the root to 0.15 at the tip -- it was a flat 0.4),
  because dense grass occludes itself in depth everywhere. Measured on a
  meadow still: AO and contact shadows darken the bottom half by ~9.5%
  together; at full strength it was 13.5% and read as mud.
- The sea writes its colour to the direct target as before and only REMOVES
  ambient under it (ZERO / INV_SRC_ALPHA on target 1), so seabed AO does not
  show through it.
- **The sea zeroes the direct target's alpha**, the contact-shadow mask
  (ZERO / ZERO). It writes no depth, so the composite's 0.5 m march runs on
  the SEABED and multiplies the whole blended colour, reflection and all.
  Blending its alpha as ONE / INV_SRC_ALPHA left every water pixel at 1:
  at a low sun the seabed's contact shadows speckled the sea in a band
  that flickered with the march's jitter (`--sea-shot --time 17.5`).
  Keeping the seabed's share (1 - a) still left 5x `--no-contact`'s
  frame-to-frame change in the shallows; zero matches it exactly. RT
  shadows are also traced from the seabed's depth, but agree with the
  cascades on open water (0.7% of a sea view differs, all round the
  island's trees).

### Shadows

Sun shadows, **four cascades out to 28, 100, 380 m and 1.6 km**, cast by
the terrain and the trees and received by both through one function,
`shadow_factor` in `engine/render/shaders/shadow.hlsli`. `L` in the window,
`--no-shadows` for A/B.

- **Fitting.** The near two are fitted to a sphere round their slice of the
  view frustum (a radius that depends only on the splits and the lens, so
  it never changes size); the far two to a sphere round the CAMERA, so a
  turn between their redraws cannot leave the view outside them. Centres
  snapped to whole texels, so edges do not crawl.
- **The texel grids are pinned NEAR THE CAMERA** (`shadow_pin_`, moved every
  48 m; `BIOMES_NO_SHADOW_PIN=1` the A/B), not to the world's origin: the light
  turning by a hair swung a grid pinned 500 m away by several texels, so every
  move of the sun redrew all shadows at a new phase and leaves flickered. And
  **a caster's dither goes by that grid** (trees.hlsl `shadow_px`,
  `TreeShadowInputs::grid`), never by the map's own texel: keyed on
  `SV_Position`, every card and impostor rolled its coverage afresh each time
  the map moved a texel -- every 12 cm walked, for the second cascade. Canopy
  pixels moving over 8 levels a frame, clouds off, no wind: 0.073% -> 0.035%
  at 09:00 and 0.052 -> 0.025 at 17:00, against 0.027 and 0.014 with the sun
  frozen.
- **Resolution per cascade, in one array**: each draws into a corner of its
  slice at its own size (`shadow_scale` maps uv), so the ATLAS is the
  biggest cascade and the memory is atlas^2 x 4 B x 4 slices.
  **Graphics, "Shadow resolution"** (`Renderer::set_shadow_quality`,
  `--shadow-quality <0..4>`, saved; live -- the atlas is rebuilt and every
  cascade redrawn):

  | | cascades | c0 to | atlas | VRAM | texels | wood |
  | --- | --- | --- | --- | --- | --- | --- |
  | low | 1024 1024 2048 2048 | 14 m | 2048 | 64 MB | 3.3 / 23.6 / 38.7 / 160 cm | 5.75 |
  | **medium** | 2048 2048 4096 4096 | 14 m | 4096 | 256 MB | 1.7 / 11.8 / 19.3 / 80 cm | 6.61 |
  | high | 4096 4096 4096 4096 | 28 m | 4096 | 256 MB | 1.7 / 5.9 / 19.3 / 80 cm | 9.18 |
  | very high | 6144 6144 6144 6144 | 28 m | 6144 | 576 MB | 1.1 / 3.9 / 12.9 / 53 cm | 13.63 |
  | ultra | 8192 8192 8192 8192 | 28 m | 8192 | 1024 MB | 0.8 / 3.0 / 9.7 / 40 cm | 19.48 |

  Texels are what one holds on the ground at the spawn wood; ms are
  `--walk 15 --uncapped` at 2560 x 1440 there (the same still in the open
  meadow at (808.9, 26.6, -873.8) is 6.00 at medium against 6.91 at high).
  Cracks 0 at every level. The shot report's `shadows:` line prints the
  level, the atlas, its memory and every cascade's resolution and texel --
  read it rather than working them out, and note the texels are about twice
  what this file claimed before they were printed.
- **Above medium every cascade is raised together, because the far ones are
  free.** They are drawn every fourth frame and mostly as impostors, and
  the atlas is the biggest cascade however the others are set, so once it is
  paid for there is nothing to save by leaving them behind: 6144 everywhere
  walks the wood in 13.78 ms against 13.73 for 6144 6144 4096 4096, at the
  same 576 MB.
- **The cost above high is FILL, not the memory**, which is worth knowing
  before anyone tries to buy resolution back by shrinking the atlas. Two
  measurements say so. `--no-trees` leaves the atlas and its VRAM exactly
  as they were and collapses the high-to-ultra gap from 10.1 ms to 1.09
  (3.92 against 5.01): nine tenths of it was leaf cards. And
  8192 4096 4096 4096 holds the SAME 1024 MB atlas as ultra -- the atlas is
  the biggest cascade either way -- yet walks in 17.3 ms against 19.4, so
  the allocation is not what is being paid for. There is no VRAM pressure
  at any level on a 20 GB card; the scans (247 MB), the slot pool (~440 MB)
  and the lights' atlas (144 MB) sit beside it.
- **It was NOT at its limit, and high is worth knowing about.** The sun's
  penumbra under a crown 15-20 m up is about 14 cm, and medium's near
  cascade is 3.3 cm -- four texels across the filter, which smears a
  canopy's leaf shadows into soft blobs. At high (1.7 cm) individual leaves
  read on a trunk and the dappling on the ground is leaf-shaped rather than
  cloudy. **High costs no more memory than medium** -- the near two draw
  into a 4096 slice either way and medium uses a quarter of it.
- **The cost is all cascade 0, and it scales with its texel count.**
  Per-cascade walks (`BIOMES_CASCADE_RES="a,b,c,d"` overrides the level's
  mix, for sweeping it), cascade 0 against the rest at 4096: 2048 6.43 ms;
  4096 9.13; 5120 11.02; 6144 13.09; 8192 17.29. Cascade 1 is worth +0.40
  doubled -- it is drawn every second frame and mostly as LOD 1 cards --
  and 2 and 3 are free. It is a smooth curve in texels, which is what makes
  6144 a real level rather than a label. `--gpu-profile`
  at the wood: `shadow c0 trees lod0` 0.940 -> 2.815 ms, its PS invocations
  44.0 M -> 169.3 M, exactly 4x. At 2048 that is **10.5 invocations per
  shadow texel**: the crowns overdraw each other and the leaf test runs on
  every layer, with no early-Z to stop it because the test `discard`s. The
  cost therefore follows how much canopy is in cascade 0 -- +2.8 ms in a
  dense wood, +0.9 in the open.
- **CASCADE 0'S FAR EDGE IS THE SECOND AXIS, and at the bottom of the range
  it is far the cheaper one** (`kCascadeSplit0ByQuality`, beside the
  resolutions; `BIOMES_C0_SPLIT=<m>` overrides it as `BIOMES_CASCADE_RES`
  overrides them). The cascade is fitted to a sphere round its OWN slice, so
  halving the split halves its texel; what that costs is the trees cascade 1
  picks up with the ground handed back to it, which scales with **cascade
  1's** own resolution, while the gain runs the other way -- a texel already
  finer than the leaves buys nothing. Both ends measured at the spawn wood,
  the quality as the share of pixels more than 20 levels off an ULTRA render
  of the same frame:

  | 28 m -> 14 m | off ultra | walking (1440p) | per point |
  | --- | --- | --- | --- |
  | low (c1 1024) | 22.16% -> **9.67%** | 5.74 -> 5.75 ms | 0.001 ms |
  | medium (c1 2048) | 7.90% -> **5.48%** | 6.51 -> 6.61 ms | 0.04 ms |
  | high (c1 4096) | 3.93% -> 3.18% | 8.89 -> 9.31 ms | 0.56 ms |

  Against the RESOLUTION axis, which costs 0.054 ms a point going low ->
  medium and **0.60 medium -> high**: so the split is fifty times cheaper
  than texels at the bottom, fifteen at medium, and at high the two cost the
  same and it buys nothing worth having. Low and medium take 14 m; high and
  above keep 28. **Medium + 14 m is the best entry in the table**: cascade 0
  at 1.7 cm, which is HIGH's near texel, on medium's 256 MB atlas for
  +0.10 ms, where the high level charges +2.38 ms for it.
  **And what it fixed was not only the wall band it was tried for.** Low's
  6.6 cm map was leaking light over the WHOLE forest floor -- mean luma
  145.32 against ultra's 134.99, a fifth of the frame more than 20 levels
  out -- so a third of that error went for nothing. The 14-28 m band does go
  to cascade 1's coarser map at every level, and that is what the split
  spends; the agreement figures already net it out, since they improve at
  all three. One caveat on all of it: this is one camera in a closed birch
  wood at 08:00, which is the worst case both for cascade 0's fill and for
  leaf-shadow fidelity. A bare hillside moves less, in both directions.
- **Time-sliced** (`cascades_due`): cascade 0 every frame, 1 every second,
  2 and 3 every fourth, interleaved -- two drawn a frame. Each keeps the
  matrix its map was drawn with. **A moving caster past 28 m therefore
  shadows at 30 or 15 Hz.** Nothing moves out there yet; when creatures,
  built structures or particles do, the fix is the usual one: keep each
  cascade's static map as a cached copy and draw the dynamic casters over
  a copy of it every frame (a copy of a 4096^2 D32 slice is ~0.05 ms), so
  static cost stays sliced and moving things never lag. Four cascades every frame at 4096 was +1.4
  ms walking; sliced at 4096, +0.7; with the per-cascade sizes, **+0.1**
  (2.41 -> 2.51 ms) for four times the reach.
- **Filtering (PCSS)**: a 12-tap blocker search, the penumbra from the
  NEAREST blocker times the sun's angular diameter (0.53 degrees), never
  under 1.5 texels, then a 16-tap Poisson PCF. Pixels the search finds
  wholly lit or wholly shadowed stop there. The average
  blocker (textbook PCSS) blurred a trunk's shadow at its foot with the
  crown 15 m up; the nearest one keeps contact hard. Sunflecks now read as
  the soft discs the sun makes, not the pixel-sharp mottling 3x3 PCF drew.
- **The taps are turned PER PIXEL, and that is what TAA needs.** Under a
  canopy the shadow map is dappled at the texel (3.3 cm at cascade 0, at
  the default level) and the penumbra is a crown 15-20 m up, 0.14 m of it:
  16 taps over a disc four texels in radius are a coarse Monte Carlo
  estimate of that coverage, about +-12% a frame. **Where its error lands decides everything.** The
  rotation used to be hashed from `floor(uv * res)`, one draw per shadow
  TEXEL, so every screen pixel over a texel shared one estimate and the
  error came in blocks several pixels wide -- wider than TAA's 3x3
  neighbourhood, so the variance clamp locked on to the block and threw the
  history away. Sunlit forest floor was a mosaic of lit and unlit tiles
  that reshuffled every frame: the one thing in the engine a player calls
  noise. Hashed from `floor(uv * res * 32)` instead -- a sub-texel cell, so
  per pixel at any distance -- each pixel draws its own, the neighbourhood
  spans many draws, the history survives and TAA converges on the real
  coverage. **The estimator did not change; only where its error lands.**
  `BIOMES_PCSS` is the A/B: 0 per texel + frame (the old one), 1 per texel
  fixed, 2 per pixel + frame (the default).
  Measured at the spawn wood (`--cam 736 44.6 -288 0.9 -0.35 --time 8
  --res 1920 1080 --sea-state 0 --wind-dir 40 --ev100 10.03`), eight
  consecutive raw frames from `--shake 90`, mean |dLuma| between frames and
  the share of pixels moving over 20 levels: per texel 2.94 and 3.82%, per
  pixel **1.41 and 0.61%** -- against 1.27 with the shadows off altogether,
  so the shadow's share of the per-frame change went 1.67 -> 0.14, a 92%
  cut. The p99.9 went 99.7 -> 37.0 levels. With TAA OFF both are 9.83: the
  estimator is identical and TAA now removes 7x of it where it removed 3.3.
  What is left is fine grain on the ground, not crawling blocks.
  **Cost: none.** 1440p `--gpu-profile 120`: frame 5.673 -> 5.651 ms,
  terrain pass 0.952 -> 0.973; walking 6.36 / 6.43 against 6.47 / 6.46 ms;
  cracks 0 both; `--leak-test` 0.00101 nits as before. Where the casters are
  low-frequency there is nothing to estimate and nothing changes: an open
  meadow's still differs on 0.31% of pixels by more than 2 levels (max 21),
  and its per-frame change is 0.411 against 0.409.
- **Turn the clock AND the weather off before reading a shake.** Two
  confounds cost an hour here: auto-exposure still adapting (fix it with
  `--ev100`, or the whole frame shifts and swamps the measurement), and
  `--wind 6`, which closes the sky over this wood -- no sun, no penumbra,
  and both variants measure 0.144 and look identical. Check the still's
  mean luma before believing a quiet number.
- **Not the grass, measured.** With the shadow fixed, the per-frame change
  left is the ground cover, so a minimum screen WIDTH for a blade was built
  (`--grass-min-px`, the clamp in `vs_blade`) on the theory that sub-pixel
  blades flip their coverage as they sway. It did nothing: 1.693 at 0 px,
  1.693 at 0.75, 1.651 at 2, 1.549 at 3 -- and at 3 px the sward is visibly
  fatter. `cs_emit`'s `widen` (sqrt of the thinning) already holds a blade
  at about a pixel at every distance, so there was no sub-pixel blade to
  find. Removed; the residual is the estimator's own fine grain, which is
  what it should be.
- **Seams and the far end**: each cascade blends into the next over its
  last 12%; the last blends into the far terrain shadow over its last
  20%, 1.36-1.6 km. It used to end at 520 m with a 52 m fade, and shadows
  switched on in front of the player as they walked -- the "sudden
  appearance".
- **Terrain up-sun casts however far away it is: the cascades CLAMP depth**
  (`mesh_cascade_pso_`, `DepthClipEnable = FALSE`; fixed 2026-12-11, from a
  player at sunset under the ring). A cascade's box reaches only
  `kShadowBack` (400 m) towards the sun past its own sphere, and the wall's
  crest at 18:08 is 1.45 km up-sun of the spawn and 12 degrees over it
  against an 8 degree sun -- in front of every near plane, so the spawn
  stood in full sun under a cliff that hid the sun. Clamped to depth 0,
  anything up-sun of the box is in front of every receiver in it, which is
  exactly what it is. Measured on the direct target at the spawn: the
  ground 11.3 -> 3.4 mean, matching the far terrain shadow used everywhere
  (`BIOMES_FAR_DBG=1`) exactly; noon within the run-to-run drift floor.
  Terrain only: trees and rocks keep the 400 m (a 30 m tree's shadow
  outreaches it only under a sun below ~4 degrees), and the local lights'
  cube faces keep clipping, which a perspective near plane needs.
  `BIOMES_NO_PANCAKE=1` is the A/B. The draws are the same, so it costs
  nothing.
- **Normal offset 1.5 texels; the constant bias is 3 cm plus a tenth of a
  TEXEL, and it was 12 cm flat** (fixed 2026-12-01, found by a player
  inside a hut: a thin bright line along the foot of every wall, *"light
  leakage from sun shadow"*). A 12 cm panel standing on a floor puts its
  blocker only about 13 cm in front of the receiver along a low sun, so a
  12 cm bias cancelled almost all of that and left a band of floor as wide
  as the bias reading as LIT, hugging every wall. What a constant bias is
  really for is the depth quantisation across one texel, which is 25x
  coarser in the last cascade than in the first, so it is `l_shadow2.y`
  (3 cm) + 0.08 x texel now.
  **Measured, and the sweep is the point**: the band's ratio over the
  floor beside it goes 4.65 at 12 cm, 1.26 at 6, **1.03 at 3** and no
  further; and a far terrain view, a wood of leaf shadows and a grazing
  sun along the ground each move by **under 35 pixels in 360,000** between
  12 cm and 3 -- the 1.5 texels of normal offset are what actually cure
  the acne, and the 12 cm was buying nothing. Frame-to-frame change in the
  wood is 0.928 mean |dLuma| against 0.932, unchanged.
  **TWO PLAUSIBLE CULPRITS WERE MEASURED AND CLEARED FIRST**, which is why
  the dials exist: the normal offset (swept 1.5 -> 0 texels: 4.65 -> 4.52,
  nothing) and the PCF filter's minimum width (1.5 -> 0.35 texels: 4.65 ->
  4.91, the wrong way). A shadow-resolution sweep said the shadow map was
  responsible -- the band is 9.8 px at low, 4.0 at medium, 1.6 at high,
  gone at ultra -- but said nothing about WHICH term, and the band scaling
  with resolution is what made the texel-scaled terms look guilty.
  `--shadow-bias <m>` and `--shadow-offset <texels>`, and both are in the
  tuning panel's Lighting group.
  **At "low" the band survived the bias fix** (3.58) and no bias could
  reach it: a 12 cm wall was under two texels thick in a 6.6 cm map, so its
  foot was genuinely under-sampled. **What fixed it was cascade 0's SPLIT**
  (above), not its resolution: 14 m halves the texel to 3.3 cm for nothing,
  and the band goes 3.58 -> **1.13**, which is ultra's own number. 20 m is
  not enough (1.91) and 10 m buys nothing more (1.13). Raising the
  resolution instead reaches the identical 1.13 and costs +0.55 ms.
  The mist's `key_visibility` takes one tap of the same four cascades.
- **Past 1.6 km: the far terrain shadow** (`engine/render/far_shadow.{h,cpp}`,
  `shaders/far_shadow.hlsl`; `--no-far-shadow`). The resident clipmap drawn
  depth-only from above into 1024^2 texels of 8 m, 8 km round the camera
  (heap [64]); `cs_far_march` walks each texel towards the key light, 50
  taps growing 13% a step out to ~3.6 km, and keeps the least clearance
  over a penumbra of 0.0093 x distance + a texel -- a visibility map, R16F
  at [65] (t43, a seventh range of every lit table). `far_shadow` in
  `shadow.hlsli` reads it bilinearly by four loads and fades it out over the
  map's last tenth. Rebuilt when the camera moves 256 m, the light a
  quarter of a degree, or every 600 frames. Terrain only: trees past the
  draw distance are not drawn anyway. Cost: walking within noise (2.63 /
  2.65 against 2.64 / 2.65 ms), the 60 m/s flight's median unchanged and
  its worst frame +0.15-0.3 ms -- a rebuild. It shows on far plateaus and
  valleys with the sun behind the camera; looking into the sun, far land is
  backlit already and the A/B is pixel-identical.
  **`BIOMES_FAR_DBG=1` uses the map at every distance**, which is how it is
  judged: its shadows land where the cascades' do, blurred to 8 m.
  EVSM for the far cascade remains the alternative if a prefiltered soft
  far cascade is ever wanted; its light bleeding where terrain and trees
  overlap, and 2-4x the memory, are why it was not the first choice.

**SOMETHING DRAWS BUT CASTS NO SHADOW (or half of one): check these, in
order.** Written after the holkas cast only her timbers (2026-12-22):

1. **The caster pixel shader's `discard`s.** `ps_build_shadow` (build.hlsl)
   dropped a spit's meat by `mat > 7.5` with no upper end, and the ship's
   materials (11-17), added later, fell in it: planks, decks, sail and cargo
   gone, rails and ropes left. A test on a material, kind or mode number is
   bounded at BOTH ends, and a new number is checked against the shadow pass
   as well as the colour pass. A PART of a thing missing, split by material,
   is this one. (The same numbers clashed in the colour pass: the spit's
   fourth slot was `mat` 11, drawn as hull planking even when empty. Meat is
   8 to 10.25 now.) The local lights' faces use the same shader.
2. **Is it in the caster list at all?** Pieces culled against the CAMERA's
   frustum cast nothing (a sealed hut's roof); `kMaxDrawn` cuts the list's
   end; `kDrawDist` is 160 m. The shot report's `build draw:` line counts them.
3. **Is it a caster by design?** Drops, forage and glowing mushrooms cast
   none, nor does the sea.
4. **Past a cascade or a light**: trees cast by a coarser path in each
   cascade, terrain alone past 1.6 km, and only 72 local lights hold shadows.
5. **The receiver**: a bias near the caster's thickness, or a surface that
   never reads the cascades.

`--shot ... --put <piece> x z yaw` over open ground or shallow water with a
high sun shows the whole silhouette in one still.

The terrain casts with the depth-only draw of every resident chunk (~0.2
ms). Trees re-run their GPU cull per cascade, levelled by the CAMERA's
distance so a shadow matches its tree, with a floor per cascade: the first
keeps LOD 0 and the real leaf pattern (dappled light), the second never
goes finer than LOD 1 and tests cards at their average coverage, the third
and fourth are impostors only (the tree renderer's constant slots are
1 + 4 cascades + the light faces), each fetching one baked view's alpha along the sun. At
full detail in every cascade with four blended views per impostor pixel,
shadows cost 3.1 ms over the densest forest; with the floors, 1.7 ms. An
impostor RECEIVES its shadow from a point just outside its bound on the sun
side: its card runs through its own crown and would otherwise sit in its own
shadow. The sea casts nothing; it RECEIVES the far terrain shadow (t8 in its
table, `sea_terrain_shadow`), folded into the clouds' factor that already
takes the sun off its body and glint -- a cliff between the sea and a low sun
left it sparkling in the cliff's shade. 8 m texels are a cliff's or a
headland's shadow, which is all a sea shows; trees cast none on it.
`--water-debug 14`: red the clouds' share of the sun, green the terrain's.

**The coarse casters were the wrong darkness, and it showed as a band.**
The second cascade (28-100 m) drew tree shadows visibly lighter than the
cascades either side of it. Its cards kept their average coverage by a
dither keyed on the shadow-map TEXEL alone, so every card in a crown kept
the same texels and a crown could never block more than one card's worth:
the floor under a wood read luma 100 against the real leaves' 81. The
impostors in the third and fourth were solid silhouettes, 54. Now the
dither is offset per card (per tree for an impostor), so layers stack, and
the two constants in `trees.hlsl` (`kCardShadowCover` 0.25,
`kImpostorShadowOpacity` 0.78) are matched to the real leaves: 81.3 real,
79.5 cards, 82.2 impostors, mean floor luma at EV100 13.
`BIOMES_TREE_SHADOW_PATH=1|2` draws cascade 0's trees by cascade 1's or
2's path, which is the instrument: one view, one cascade, only the caster
path changes. Walking cost unchanged.

The renderer owns the one shader-visible descriptor heap -- [0] the shadow
map, [1..2] the impostor atlases -- because only one can be bound at a
time and terrain and trees both sample the shadow.

## The world viewer

`build\view.exe`, from the repository root: the seed as a map, and the
numbers a player meets, for judging seeds by gameplay rather than by eye.
It links `worldgen/` and builds at grid 1024, the engine's own, so its
spawn, biomes and flat sites are the engine's. Sliders off the shipping
values (danger wobble, danger feature size, land fraction, and the layer 0
prototype's) go to the engine with Open in engine, as `BIOMES_L0`.

- **Views** (1-5): biome map, shaded relief, danger, biomes over relief,
  slope. The slope classes are the game's own limits: 0.08 (a flat site's
  `max_grade`), 0.8 (trees' `max_slope`), 50 degrees (the character's
  climb, `physics_world.cpp`). A biome can be highlighted (the combo, or
  click its legend row); the legend gives each biome's quota and preferred
  danger.
- **Overlays**: spawn (and `find_spawn`'s 60 m ring), km rings round it,
  rivers at their channel width, flat sites (pad and shoulder), a
  coordinate grid, and under 3 m a pixel every tree and rock
  (`trees_in_cells`, `rocks_in_cells`, threaded).
- **Wheel** zooms about the cursor, drag pans, Home fits; PgUp / PgDn step
  the seed. Click pins a point for the inspector (height, slope, biome mix,
  danger against the biome's preferred, river, flat site, distance from
  spawn and whether it is on foot); right click drops a measuring marker.
- **This seed** (`tools/shared/seed_metrics.h`, a 50 m grid, ~30 ms): the
  spawn, landmasses, flat sites near spawn, and per biome its share of the
  land, the straight-line distance from spawn to its nearest ground, the
  same counting only land joined to spawn's without crossing water ("on
  foot"; `NO` if none), and how much of it is on spawn's landmass; then
  mean danger in rings of 0-1, 1-2, 2-4, 4-6, 6+ km from spawn.
- **Scan** N seeds from the current one, on every core (32 in ~3 s): one row
  each -- land, landmasses, spawn's landmass share, spawn's distance from
  the centre (`!` a fallback spawn), flat sites within 2 km, biomes not on
  foot, the furthest biome on foot -- and every number per biome in
  `build/seed_scan.csv`. Double-click a row to open that seed.
- **`archetypes.json` is watched**: save it and the world rebuilds (F5 by
  hand). A file that does not load keeps the last good table and says why
  in the status.
- **Open in engine** starts `build\engine.exe --cam ... --seed <n>` 60 m
  back from the pinned point (or the spawn), 40 m up, with `BIOMES_L0` set
  to the sliders' world (cleared at shipping). **Copy command** puts that
  line, prefixed `$env:BIOMES_L0="..."; `, and the matching `validate`
  line on the clipboard and in `build/view_settings.txt`.
- **Layer 0 prototype...** opens the proposal's controls (docs/
  worldgen-design.md, "Layer 0, proposed"): centre floor, the regime, the
  fine noise, per-seed draws, the shelf, the knee, and a button that
  recalibrates the land % slider to them (the status marks the curve
  STALE until then). "This seed" adds the knee, the seed's regime, and
  reach on foot WITH wading under 0.85 m (`tools/shared/reach.h`, what
  validate prints) beside its own no-water "on foot". They can differ a
  lot: an archipelago's islands often meet at saddles just under sea level
  (seed 0 at the 2026-11-23 archipelago settings: 1% without wading, 59%
  with, over ~1 km2 of shallows, with the shelf off).
- `view.exe --shot <bmp> [--seed n] [--mode 1-5] [--view cx cz m/px] [--pin
  x z] [--marker x z] [--highlight b] [--scan n] [--rivers] [--rings]
  [--grid] [--no-props] [--l0-window]` writes the window to a BMP and its panels' text to
  `<bmp>.txt`, and exits. Run it with `Start-Process -Wait`.

The view is drawn +x right and +z down, like the contact sheets -- the
same handedness as the game's own map (ADR-016) and the 3D view, and since
2026-12-10 the sky's too (+x is east): a north-up compass map.

## Testing

**RUN THEM WITH `tools/tests/run.py`**:

```bash
python tools/tests/run.py
```

Every check: the server's self-test four at a time, the engine's three, then the join and server tests alone. Names
after it pick some (`'server/*'`, `fell build-test`, `join-test-0 -- --only plays`), `--list` says what there is.
- **It keeps no list**: it asks the programs (`--list-tests`). A test that is not just `--<name>`, a report
  `build/<name>.txt` and an exit code has a row in `engine/test_list.h`'s `test_runs`; `kind` says whether it is a
  CHECK, one to be run ALONE, a REPORT that asserts nothing (run only when named) or another test's CHILD.
- **Each run has a folder of its own**, `build/tests/<when>/<name>/`: links to `engine`, `worldgen`, `assets` and
  the shader cache, a COPY of `game/` (`--reload-test` edits its tables), and a real `build/` its output and its
  children's goes to. So **a program names its output
  `build/...` and its inputs by the same relative paths, never by a path worked out from its own .exe**. It has none of
  the player's settings or saves. By hand from the root a test writes to `build/` as it always did.
- No report written in this run is a failure, as is a crash, a hang (stopped, with all it started) or a word the list
  calls one. What fails is tried once more alone; passing then it is **FLAKY, never a pass**, and
  `build/tests/history.csv` has every run's verdict and time.
- One run of it at a time on a machine: a second waits. The join and server tests have fixed ports, so two of
  either cannot run at once. `tools/tests/check_run.py` holds the runner itself against tests that go wrong.

`tools/validate` runs 200 seeds and exits non-zero on any failure. It asserts
presence, quota, radial ordering, land fraction, adjacency, edge taper,
boat connectivity, spawn, slope budget, river sanity, LOD agreement, blend seams,
land coverage (every dry point has a biome cell in reach, since v22),
trees, cave entrances, throughput and the golden hashes, and emits a 64-seed contact
sheet — look at it. Automated checks cannot tell you whether a world is
interesting.

It also *measures and prints* **islandness** — landmass count, and the share
of land on the spawn landmass — and asserts nothing about it. That is
deliberate. An earlier `foot connect` check asserted ≥75% of land be walkable
from spawn, which made a single continent a pass condition and forbade the
island clusters layer 3 is specified to produce; the design doc had left the
threshold as a literal `X%`. Whether a world should read as one continent or
an archipelago is a feel call made on the contact sheet, not an assertion.
`tools/validate/README.md` §8 has the measurement. **Land fraction is the
lever** (`--land-target`, `--land-sweep`, and a slider in `view.exe` reading in
percent). It is a **29.4% mean** since v18 (32% in v16-17, 35% before), and
layer 0 itself is now the bigger lever: with no centre floor and a fine
continent noise, a typical seed is ~34 landmasses with the spawn's holding
about a fifth of the land (v17: 8 and two thirds). `home landmass` is a
reading since v18, not a check: a bare islet is an allowed start (40 of 200
seeds start on a landmass under 16 cells). `validate --land-sweep`
tabulates the neighbouring settings. The offset is GLOBAL, never per seed:
solving per seed would flatten the spread the islandness comes from.

It also emits a shaded-relief sheet with `--relief`, and a single seed rendered
large with `--closeup <seed>`. Use the close-up for anything narrower than a
few hundred metres: a contact-sheet tile is ~87 m per pixel, so rivers are
sub-pixel there and an axis-aligned drainage network looked perfectly fine on
it.

**LOD agreement is asserted.** Octave weights fall to zero between four and
two voxels of period, faded rather than cut, and the harness checks that
every LOD from 0.5 m to 64 m matches LOD 0 within its own voxel size. The
worst case is currently 0.41 of a voxel (v10; it was 0.45 at v9). Normalise by the FULL amplitude,
never the faded one: rescaling the survivors changes the shape of what
remains, which is the thing LOD agreement forbids.

Note what the check does and does not catch. Cutting octaves ten times too
early takes it to 4.09 and fails, so it bites on over-aggressive dropping.
It did NOT notice normalising by the faded amplitude, because that error is
smaller than the worst case already present — it is a guard against the loud
version of the bug, not the quiet one.

**Caves are PLACED features since v19** (docs/worldgen-design.md, "Layer 7
-- placed caves"); the v10 ridged tunnels and their shafts stay off (every
`cave_density` 0) and their code is intact, unused. Per biome,
`archetypes.json` `caves.per_km2` (meadows 1, forest 2, the rest 0) sets a
jittered grid of 1 km / sqrt(per_km2) cells; a cell's FIRST spot decides
whether it owes the biome a cave (so the density is per km2 of the biome's
land), and up to `tries` spots find a workable one. Each cave is a pure
function of (biome, i, j), `cave_id` its save identity: a mouth bowl, a
tunnel of 8 m capsules that wanders and descends at a walkable grade, and
chambers of overlapping horizontal capsules -- all carried in layer 7's old
entrance buffers, so the carve, the GPU path and the binning are the shafts'
(`cave_wall_sd` adds wall noise and moves the feathering OUTSIDE the wall:
inside it, a 2 m tunnel pinched shut under 20-30 m of rock).
- **Cover counts the carve's real reach** -- radius, feathering, wall noise
  and layer 6's overhang drop -- every 2 m of tunnel and over a 5 x 5 grid
  per room. Checked at 8 m vertices from the radius alone, a tunnel ran out
  under the seabed and 0.7 m roofs let daylight through the near field's
  1 m grid: both showed as a GLOW deep in a cave.
- **The other glow**: a probe ray leaving the near field's 128 m volume
  through open air took the heightfield's daylight; a forest tunnel is longer
  than that. PR #6's distance to the sky (`underground.sky_falloff_m`) is what
  darkens it -- 69 -> 3 luma at EV100 2, 33 m down.
- Trees, rocks (`cave_mouth_near`) and grass (the foliage bake, within a
  metre of the carve) keep off a mouth; floors under the real top surface
  shade as rock (`mesh.hlsl`, the near field's top map).
- Streaming pads only columns that hold a cave (`cave_bottom_in_box`, in
  `column_band`'s cache and the sky-access flood's columns), not the old
  global 64 m: 808 chunks wanted at spawn, caves on or off.
- `validate`'s `cave entrances` check: the density per biome at 90% of
  per_km2 or more (200 seeds: see the PR), every capsule's axis air from mouth
  to chamber, every mouth open, no breach past the mouth. `--no-caves` A/Bs;
  `--cave-sites <seed>` lists them nearest spawn (and any breach).
- In the engine: **Insert** jumps to the next cave nearest first (Shift
  back); `startup.txt` lists the eight nearest as `--cam` lines;
  `--cave-walk <k>` walks into the k-th nearest unsettled, a frame every
  1.5 s (`build/cave_walk.txt`); `--post-debug 6|7` the direct and ambient
  targets alone. `BIOMES_L0="caves=0"` builds the world without them.
  `view.exe` draws them with the flat sites.

**Forage is pinned the same way** (v20): at the same 24 sites, 5 x 5 cells
of each species, by its plants (the sixth per-layer hash).

**Rocks are pinned the same way** (v14): at the same 24 sites, boulders over
a 64 m tile and outcrops over 3 x 3 of their cells, with their own
per-layer hash (the fifth in the gate's failure report).

**Trees are pinned by their instances**, like layer 7: a 64 m tile at each of
the first 24 land cells, every tree's id, species, variant and quantised
placement. The `trees` check compares what each biome GREW against what it
was configured for (density x cover): rank agreement at least 0.8, treeless
biomes under 5% of the densest, and no treed biome bare on more than 2% of
seeds. It credits each candidate to the dominant biome at ITS OWN position --
crediting by the sampled cell's site put 14 trees a hectare in rift, which
plants none, because the biome lookup is domain-warped by up to 1.3 km.
`validate --tree-reasons` tabulates where candidates go per biome (clearing,
roll, shore, slope, river, altitude, surface); `--tree-sites <seed>` names
the nearest tree of each species and the densest stand, for a `--cam`.

**The golden hash cannot see everything, and layer 7 proved it.** The hash
samples a 1024² grid — one density sample per 156 m — and a world has ~24
entrance shafts a few metres across. Adding the whole layer left all eight
hashes byte for byte unchanged, which would have left every entrance free to
drift through CI. The shaft buffer is now hashed directly. The general rule:
**a layer whose features are smaller than the hash grid is invisible to it and
must be pinned by its buffer.** Layer 5 escapes this only because 428 river
segments per seed carve a wide enough area to land in the samples.

The hash still does not see whether the shafts are *open*: disabling
`entrance_carve` entirely leaves the stored geometry, and so the hash,
unchanged. That is what the `cave entrances` check is for. Neither covers the
layer alone — both mutants were tested.

**Golden hashes are pinned, and since M2 the BUILD checks them.** Any change
to `worldgen/` moves them, and `cmake --build` then fails — you do not have to
remember to run anything. Eight seeds, under a second, re-run only when
something upstream of the hash changed.

The version lives in `worldgen/generator_version.h` as `kGeneratorVersion`;
`golden.json` records the hashes *and the version they were pinned at*. Two
places, because one cannot tell a deliberate bump from an accidental drift.
Three states, and only the first is a pass:

| version vs the pin | hashes | what it means |
| --- | --- | --- |
| same | match | the world is what it claims to be |
| same | moved | **a silent world change** — revert, or bump the version |
| differs | either | the pin is stale: `validate --bless` |

**`--bless` refuses the second row.** It will not write moved hashes back
under an unchanged version, which is what makes the gate a gate rather than a
speed bump — "make the red build green" has to go through editing
`generator_version.h`, where the history comment makes you say what changed.
The sequence is forced, and it was tested by moving `blend_width` 500 → 505:
build red, bless refused, version bumped, bless accepted, build green, all
reverted.

Run the full harness before any commit touching `worldgen/` anyway — the gate
only asks whether the world is the pinned one, not whether it is any good.

### The engine's own checks

The GPU cannot be hashed (invariant 8), so CPU-to-GPU agreement is a tolerance
comparison: `engine.exe --probe-field` meshes one chunk and compares its
density grid against `worldgen::terrain_density` corner by corner. At M1 that
was **6 µm over densities spanning 18 m**. On v18's rougher ground layer 6's
overhang term widens it: 31 µm at the spawn (the default chunk since v18),
up to 20 mm at (-4000, 1500), 0.2 mm there with `--no-overhang` (v17's
layer 0 at the same spot: 1.6 mm). It is also the first thing to run
when the engine renders nothing — it says whether the two disagree, or whether
they agree and the chunk really is empty.

Three engine numbers look alarming and are not, as long as the voxel is
printed beside them: the height residual (worst 10.0 m), the mesh-vertex
residual (worst tens of metres) and the dig test's fall distances. A surface
vertex is placed by linear interpolation along ONE edge, so its density is
only as near zero as the field is linear over one voxel — at an 8 m voxel
beside a cave, where `cave_carve` pins the air at -10, the worst case IS 10.
Every one of these now reports the voxel size it came from, because without it
the number cannot be read at all.

**An engine mode whose window never gets a size renders nothing, classifies
nothing — and its time-driven flags still fire.** One `--overhang` run in
roughly eight came back with 0 frames, 0 chunks and 0 physics bodies, and
concluded "it was STOPPED by the overhang" from that. The report now says so
at the top when `chunks_classified == 0`. Treat an all-zero engine report as a
void run, not a pass, and check the counts before believing a conclusion.

**The near-black patches on distant terrain are geometry, not a fault**, and
the way to tell is worth keeping because the eye gets it wrong. They read as
black beside lit ground; measured, the darkest pixel in frame is (22, 29, 21)
and `mesh.hlsl` cannot go below `rock * 0.22` ≈ (19, 26, 16), which is a
normal pointing straight down. Three causes are distinguishable without
guessing. (The colours below are the pre-L1 display path; under exposure
and AgX they no longer hold, so reproduce them with `--tonemap 0` -- or,
better, count holes with the undrawn test, which is tonemap-proof.)

| what you see | cause |
| --- | --- |
| the clear colour (102, 128, 168) below the horizon | a hole — missing geometry |
| pure black | a NaN normal, which `saturate` collapses to zero |
| the shader's floor, ~(19–32, 26–42, 16–40) | a down-facing face, correctly shaded |

It is the third: zero pure-black pixels, zero sky-coloured pixels below the
horizon, nothing below the arithmetic floor. And they are a coarse-LOD effect
rather than a mesher fault — per terrain pixel there are **280× more** of them
in a 1400 m vista than in a ground shot, where inverted normals would appear
equally at every level.

**Not settled, and twice now a confident explanation has been wrong.** The
first was "aliased overhangs"; chasing it found that `field_normal` was using a
32 m arm (below), which really was a bug and really did produce faces lit as
though they pointed away from the sun — and fixing it did not remove the
patches. What is ruled out, by measurement: holes, NaN normals, inverted
normals, and the normal formula. What is left is that they are geometry —
zoomed in they have a lit sunward rim and a dark shadow face, so they read as
coherent raised shapes.

**`--shot ... --pick px py ...` now gives that world position**, and it moved
this forward. On v9's 1400 m vista, 8 dark blobs picked: all on LOD 6–7 (32 m
and 64 m voxels), and at 6 of the 8 the TRUE field surface under the pixel
faces UP (normal y 0.90–0.98, gentle ground). So the dark is not in the
terrain. It is in the coarse mesh drawn over it, whose vertices sit up to
tens of metres off the real surface. Untested next guess: such a vertex
samples the field gradient somewhere it does not describe the ground, such
as the cave band. The near-field dark SEAMS were a different bug (the blend
seams below), and fixing them left these blobs where they were.

**Both pixel detectors above stop working once water is in frame.** The sea
sits near the clear colour, so a crack count on a seascape returns thousands of
"cracks" that are just water. Mask the water before trusting either number.

**The sea** is `engine/render/shaders/water.hlsl` over
`engine/render/water_wave.h`. That header compiles as C++ AND as HLSL, the same
trick `worldgen/shaders` uses, so `--sea-report` measures the function the
shader draws. It is **not** the ADR-001 dialect and invariant 9 does not reach
it: the sea feeds no hash, no save and no generator decision, so `sin` and
`cos` are allowed here where they are forbidden four directories away.

Wave height is set by the WEATHER (below), because storms are a planned
mechanic. The surface mean stays at sea level to 4.5 mm in every case
`--sea-report` tries -- the one thing worth asserting, because a sea that rose
with the weather would flood coastlines and no screenshot of a rough sea would
look wrong.

Controls: `--sea-shot` (stands the camera off the nearest coast, over 4-12 m of
water), `--water-debug 1..8, 9, 10, 13, 14` (depth, foam, normal, displacement, surviving
significant height, SSR source: green screen / red sky, the folding measure J,
the gusts' ripple strength; 14 the sun's share, clouds and terrain;
marked as debug, so shown unexposed), `--no-water`, `--no-ssr`,
`--no-wave-detail`, and `K` / `F7` / `F4` in the window.
Weather controls are under the weather section.

**The sea draws AFTER the composite (ADR-004 L7)**, onto the lit scene, in
`record_water` between `cs_composite` and TAA. It reads copies of the scene
and depth (heap [79..80]) and writes colour opaquely and its own depth, so TAA
reprojects the surface and the crack test sees water as drawn. The sea, not
the composite, now applies the haze and mist over itself (`haze.hlsli`,
shared with post.hlsl). This makes the older notes about the sea blending into
the two scene targets, zeroing the contact mask, and breaking the pixel
detectors historical.
- **Refraction**: the seabed from the scene copy, shifted by the normal's
  tilt (`refraction` 0.04), refusing shifts onto things in front of the water,
  dimmed per channel by `extinction` along the view leg AND the leg down to
  the seabed, filled by `deep_colour` x the light. `storm_turbidity` makes a
  rough sea murky. All in archetypes.json's `water` block.
- **SSR**: a world-space march (28 steps growing 1.35x, to ~3.8 km) against
  the depth copy, binary refinement, and a hit only if the refined point is AT
  the surface: rays that cleared a hilltop from the water but ran behind it as
  the camera sees it gave every headland a slab of reflection. Skipped where
  Fresnel < 0.06, faded out as the wind rises. Misses take the sky from the
  composited scene where the reflected direction lands on sky
  (`sky_reflection`); the sky table alone has no mist and left a blue band
  under a grey horizon. Reflections leaving below a roughness-dependent
  horizon take the water's colour (`open`): clamped, they lit every gale back
  slope with the horizon's beige and sent SSR along the sea into headlands.
- Shore foam is drifting value-noise lace, thick at the waterline.
- **Cost** at 2560 x 1440, the sea filling the frame: 0.83 ms light wind
  (SSR 0.39 of it), ~1.0 ms gale; was 0.25 / 0.38. Walking where the sea is
  incidental: +0.25 ms (the two full-frame copies and the grid).
- **Not done**: a faint strip just under the horizon where SSR misses land.

### The shoreline: swash and wet ground

The trains die over the shoal, so the sea's edge used to sit at the
still-water line in every weather, the sand dry to it in a gale as in a calm.
One function in `water_wave.h` now gives the water running up the beach and
back -- `ww_swash` -- and three things read it, so they agree on where the
water is: the sea's sheet (water.hlsl), the wet ground under it (mesh.hlsl)
and the swimmer (`ww_sea_at`, physics_world.cpp).

- **The sheet**: within 1.5 m of water depth (`ww_swash_reach`) and only on
  the LOW beach (`ww_swash_band`: gone 0.6 m over the run-up, so an inland
  column never carries it) the sea's vertices rise by the swash; the terrain
  in front hides it where the beach is higher. Its height rides the eight longest trains' elevation at the
  point over their rms, so the uprush comes in sets and varies along the
  shore, times ~7 m lobes of fixed noise (a single contour drew a
  straight-edged slab). Reach: Stockdon's gentle-beach run-up, 0.043
  sqrt(Hs x 100 m), 0.12 to 1.2 m (`Renderer::update_weather`). 0.7 Hs, a
  steep beach's, ran a 2 m sheet up a meadow coast in a storm.
- **Never below the bed**: where wet, the sheet is clamped 3 cm over the
  ground, so storm troughs over shallow water no longer bare the seabed.
- **The edge is made per pixel from the GROUND** (`edge_fade` in
  water.hlsl): the ground point behind the pixel comes from the depth copy,
  the swash is evaluated right there, and the water fades into the scene
  over its last 8 cm of depth under sea level + swash -- a true contour of
  the beach. The sheet's geometry reaches 30 cm of depth past the edge,
  riding 12 cm over the generated ground, so there is always water drawn for
  the pixel test to fade. No clip: where the sheet is drawn is the depth
  test's (below).
  Two attempts drew a staircase, worst looking along the shore: the sheet
  a few cm over the beach is nearly coplanar with it, so where they cross
  follows both meshes' triangles (and the vertex-interpolated clip stepped
  with the grid); then fading by the thickness between the SHEET and the
  ground only softened the steps, because near the shore the sheet's own
  height is interpolated across grid cells.
- **Foam** is the contact foam (below): the water's vertical thickness over
  the ground behind the pixel. A band keyed to 2.2 m of water turned the
  whole swash sheet white.
- **The beach** (`shore_sand`, engine/field/shore.h): the seabed's share of the
  ground, 0.94 under the sea to none at a top that wanders between
  `seabed.beach`'s two heights in bays of ~27 m with a ragged edge -- value
  noise in a loop (a third inlined simplex fbm in `cs_vertices` and `cs_bake`
  is what FXC is slow at). Before it a coast was its meadow's soil to 0.2 m
  UNDER the sea. Never on dug ground.
- **Wet ground** (mesh.hlsl, before lighting; the swash rides in the shadow
  constants, `l_swash_a/b`, `l_swash`): damp up to a WANDERING share of the
  run-up, drying over half a metre of height -- albedo x 0.58, roughness only to
  0.62 -- and a skin of water in the 5-18 cm a wave has just left (roughness
  0.22), squared so it soaks away; none under the water, where glossy ripples glared. Glossier, and ending at one height, it was
  the "line between land and sea". **And a second line, offshore**: the damp was
  whole under the sea down to 1.5 m and stopped there in one step, a long curve
  along that depth. It eases to nothing by then now.
- **Physics**: water is present where the running sheet covers the ground
  (`ww_sea_at`, without the swash where the feet are dug);
  `--swim 40 --wind 20` PASS, eye under 2.3%, fewer frames wading (the sheet
  covers the shallows). The `--swim` turn still shows a strip of grass at the
  bottom edge, as it did before this change; not run down.
- Cost: none measurable (the terrain branch only runs within ~1.5 m of sea
  level; walking 7.96 / 7.74 ms with and without water, as before).
- Not done: the swash in motion has only been judged in stills; no sandy
  beach checked; no drying time (wetness is the run-up band, not a history).

### The sea's ripples and whitecaps

`engine/render/ocean_detail.{h,cpp}`, `ocean_spectrum.h` (compiled as C++ and
HLSL, so the CPU sums the spectrum the GPU synthesises), `shaders/ocean_fft.hlsl`.
F4 / `--no-wave-detail` for A/B.

- **Two 256^2 FFT tiles a frame**, 31 m and 7.7 m (not multiples, so the
  repeats never line up), carrying 4.5 m down to ~6 cm and splitting at 0.6 m
  over a 15% overlap whose two bands sum to one. Phillips round the weather's
  wind (`sea_wind`), 7% kept against it. Each texel's frequency is fixed and
  the weather only reweights amplitudes, so a veering wind slides no phase.
  The random field is a hash of the texel: nothing stored. Three complex
  IFFTs a tile (two real fields packed in each): slope x + i slope z, the
  choppy displacement's derivatives, then the output (slope x, slope z,
  J - 1, foam). Rows and columns are one group a line, all eight radix-2
  stages in group memory. `half` is an HLSL type: not a variable name.
- **Never geometry, never physics.** The trains (`water_wave.h`) stay the
  surface the grid, the swimmer and every height query use.
- **Normalised to Cox-Munk**: the CPU scales the ripples so the trains' mean
  square slope plus theirs is 0.003 + 0.00512 U, at least 30% of it ripples.
  Re-summed only when the wind moves 2% or half a degree, only where each
  band is (~33k spectrum evaluations). Every shot report prints the budget:
  at 6 m/s, Cox-Munk 0.034, trains 0.015, ripples 0.018.
- **Distance**: a tile fades as the pixel's footprint (stretched along a
  grazing view) reaches a quarter to a half of its shortest ripple -- 0.6 m
  and 6 cm -- and the slope it no longer resolves widens the sun's lobe
  (Beckmann: exponent ~2 / m^2 - 2, floor ~900). Near the camera every facet
  is its own sparkle; far off they merge into a glitter track. This replaced
  a hand-set exponent on the wind (900 to 60, then 250).
- **Whitecaps where the surface FOLDS**: the trains' Jacobian
  (`ww_surface_with`'s new out parameter) plus a third of the ripples'. The
  threshold is MEASURED: `--sea-report` 3b gives the trains' J at Monahan's
  whitecap share (3.84e-6 U^3.41), 0.63 at 4 m/s to 0.84 at 20, and the shader
  uses a quadratic through it. A gale frame's lower half measured 10.6% foam
  against Monahan's 10.5%. At full weight the ripples' J made 25-30%, white
  speckle all over; without the ripples the old thresholds made none.
- **Trailing foam** lives in the 31 m tile's alpha, laid where the ripples
  compress hard (J < 0.85) and decaying over ~2 s IN THE TILE, so it streaks
  behind the moving compressions; it textures the whitecaps and, past 10 m/s,
  is laid lightly over the sea. Laid at any compression, it covered the tile.
- **Reflections**: SSR's ray and the "closed by the next wave" test (`open`)
  use the trains' normal, not the ripples': with the ripples' tilt in `open`,
  calm water at a grazing view was pocked with dark spots.
- **Cost: +0.03 ms** (1440p flight over the sea, 4.62 / 4.59 light wind,
  4.87 / 4.84 gale); ~3 MB of fields and a 1 MB output.
- **Gusts on the water (cat's paws)**: the sea samples the same gust field
  the grass and trees bend in (`wind.hlsli`, `wind_v` / `wind_drift` in the
  water constants, at p - drift), and scales the ripples by the local wind's
  Cox-Munk slope over the mean's, with a threshold -- none under 1.2 m/s,
  full by 3.8 (a softer 0.5-2.5 never let a light air's lulls go glassy).
  The 7.7 m tile answers in full, the 31 m by 60%; the trains not at all.
  Where the ripples are below a pixel, their unresolved rms slope still
  raises the angle Fresnel sees (+0.8 x) and lifts the reflected sky ray
  (+1.0 x): that is what makes a ruffled patch read dark against glassy water
  far off, where the glint width alone showed nothing. SSR fades by the
  local wind, and foam's wind is half local. `--water-debug 8` shows the
  gusts' ripple strength (grey = the mean). Cost: nothing measurable. Gale
  foam came down to 8.3% of the frame against Monahan's 10.5%: the gust
  field is skewed, most of the sea a little under the mean.
- Once in this session a shot failed at init with "ocean detail pso cs_cols"
  and the next run hung; every run since, cold and cached, was clean. Not
  reproduced or explained.

### Weather: the wind, and the sea it raises

`engine/render/weather.{h,cpp}`, tuned by archetypes.json's `weather` block.
One state that grass, trees, the mist and the sea all read; before it, grass
and trees blew one fixed way, the mist another, and the waves ran on headings
no wind chose. Presentation only -- validate and the golden gate passed with
the block added.

- **A pure function of the seed (`field_id`) and the frame's clock**, the
  clock the waves and the swimmer use, so saves, replays and stills agree.
  The storm dial (0..1) is a slow noise (period 8 min); wind = 0.5 + 23.5 x
  storm^2 m/s; the heading HOLDS AND SHIFTS (2026-12-21): every 1-5 real
  minutes (`veer_every_s`, start to start) it turns 30-110 degrees either way
  (`veer_by_deg`) over 40 s (`veer_turn_s`), a walk, so it comes to blow from
  anywhere. It was a 15-minute noise that stood nearly still for a session's
  first minutes. `--sea-report` 4a times it. The gust cells (`wind.h`) lie on
  the nearest of EIGHT fixed headings, cross-faded: axes turned with the wind
  pivot kilometres away and swept the gusts over the ground at 100 m/s. The
  wind sea answers the wind, speed and heading (`sea_dir`), averaged over 90 s; the swell (0.25-3 m Hs, ~110 m long,
  its own heading) the storm averaged over 10 min, so it outlasts a gale.
- **THE CLIMATE IS SHARES OF TIME, not noise thresholds** (2026-12-14,
  `weather.climate`: `clear` 0.6, `rain` 0.15, `thunder` 0.04). The raw
  two-octave noise is made uniform by its own distribution (256 quantiles,
  sampled from the hash once at construction -- it does not depend on the
  seed) and a piecewise-linear curve maps that to the dial through (clear,
  0.3), (1 - rain, `rain_storm[0]`), (1 - thunder, `lightning.storm[0]`),
  so the number in the data IS the share of time; the loader refuses knots
  that fold. Before it the noise was stretched and bent by hand and it
  rained **38%** of the time, thundered 15%, and the sky was clear a third.
  `--sea-report` 4b measures it over 32 seeds of a day: clear 59.9%, rain
  15.3%, thunder 4.1%; a shower lasts 5.2 min, the dry spell between 28.3.
  Wind follows the dial, so the sea and the grass are calmer too -- six
  hours of four seeds: calm 58%, light 21%, moderate 11%, fresh 7%, strong
  2%, gale 2% (was 31 / 25 / 13 / 19 / 6 / 6). Still ONE dial for the whole
  world as it runs; only a session's OPENING weather is per biome:
- **A session opens on weather drawn from the biome it loads into**
  (2026-12-21; `Weather::draw_start`, `draw_start_weather` in main.cpp). A
  biome row's `climate` (`clear`, `rain`, `thunder`; blended by `biome_mix`,
  the sea's share the world's own) gives the odds of the first sky, and the
  history is moved to a random moment of its first day with that sky -- so
  launches differ, where every one used to replay the seed's weather from 0.
  Then it runs on the world's climate. Drawn in `enter_session` and at the
  `--no-menu` start; never for `--cam`, a snapshot or a headless mode
  (`--session-test` apart). `startup.txt` says what was drawn; `--sea-report`
  4c checks the odds.
- **Drift** is the integral of the wind, cached and advanced each call.
  Anything the air CARRIES (the mist's patches, the gust field) moves by it,
  never by wind x t, which jumps as soon as the wind changes.
- **`wind.hlsli`**: gust cells ~90 x 45 m (stretched along the wind) and
  faster turbulence, sampled at p - drift, averaging 1x the mean speed.
  Grass bends with speed^2 to lying over (`wind_at` in `foliage.hlsl`).
  Trees lean downwind (speed^2, 3% of height in a 20 m/s gale), swing about
  the lean (speed^1.5) and flutter, worked out in WORLD space and turned into
  the model's frame, sampled at the trunk so a gust crosses a wood tree by
  tree. Frequencies stay fixed: one that followed the wind would slide its
  phase by t x the change. The mist drifts at `mist_drift` (0.5) of the wind.
- **The sea is 32 FIXED trains** (`water_wave.h`): golden-angle headings,
  log-spaced 157 m to 4.1 m. The weather sets only their AMPLITUDES. A
  heading or wavelength that changed at runtime would slide the phase by
  k x |x| x the change, faster than the wave travels 5 km out, so a veering
  wind hands energy to the trains already pointing its way. Sixteen trains
  was too few: two carried a gale's peak 85 degrees apart, an egg-crate
  lattice of crests that the crest foam drew as a grid of squares.
- **Spectrum**: Pierson-Moskowitz capped by fetch-limited (JONSWAP) growth
  over `fetch_km` (150), its peak frequency times `peak_shift` (1.4) -- a
  real gale's 120 m, 1-in-30 peak reads as a slow heave -- cos^2 spread round
  the wind; the swell a narrow lump, cos^8. Each normalised to its Hs, so
  the height does not depend on which trains point downwind. Trains under
  1% of the biggest height and 2% of the steepest slope are zeroed and
  skipped. Deep-water Hs: 0.26 m at 3.5 m/s, 0.77 at 6, 1.98 at 10, 3.96 at
  20; a 20 m/s gale with its swell is 7.2 m crest to trough in the report's
  patch.
- **Depth tames the waves** (`ww_depth_factor`): each train times
  tanh(2 k h) -- long swell dies first over a shoal, short chop survives
  into a lagoon -- then the local Hs is capped at 0.55 x depth
  (`WW_BREAK_HS`), so the biggest wave is about the depth, where it breaks.
  The first cap was on the SUM of amplitudes (every crest at once), ~3x what
  a random sea shows: a coast in a gale went flat. Plain tanh(k h) also took
  half the swell off coast-side cameras. Speed does NOT vary with depth:
  w(h) inside `k x - w t` winds the wavefronts into stripes as t grows.
- **Physics floats on the same sea**: `SeaParams.sea`, depth from the column
  height at the swimmer (the shader reads it at the rest point; centimetres
  apart on a beach). `--swim 40 --wind 20`: 0 frames standing in deep water,
  eye under 2.3% of frames (11% on the old storm).
- **Cost** (`--flight 10 --settle --flight-from 1638 12 838 --res 2560
  1440`, the sea filling the frame): the old 4-train sea 0.14 ms, now 0.25 ms
  in light air and 0.38 ms in a gale. The per-pixel normal takes its
  breaking scale and Q from the vertex, and the depth term uses a rational
  tanh (`ww_tanh_pos`): HLSL's tanh at 32 trains three times a pixel was
  +0.69 ms on its own.
- **Controls**: `--sea-state <0..1>` fixes the storm dial, `--wind <m/s>`
  the speed, `--wind-dir <deg>` the heading (0 = +x, 90 = +z), `--swell <m>`
  the swell's Hs; in the window `[` `]` step the dial, `;` turns the wind
  45 degrees, `\` goes back to automatic. The title shows wind and Hs.
  Every `--shot` report has a `weather:` line (and depth and Hs 25-400 m
  ahead); `--sea-report` tabulates wind, swell, depth and six hours of
  automatic weather, and asserts the mean, the inversion, growth with depth
  and no wave taller than 1.1 x its depth.
- **Trees in the wind.** The sway is `engine/render/tree_sway.h` and the
  gusts `engine/render/wind.h`, both compiled as C++ AND HLSL (`wind.hlsli`
  only adapts them) -- so the CPU could lean the RT scene's instances by the
  formula `trees.hlsl` bends the mesh with, while RT existed (`rt-last`). `small` is a Windows macro (`#define small char`): not a
  variable name in a header the C++ side includes.
  - **Impostors** move rigidly by the offset at h^2 = 0.45 (the crown's
    mass), main and shadow passes alike.
  - **Species bend**: archetypes.json `shape.bend` (presentation only),
    scaling lean and swing: birch 1.4, willow 1.3, alder 1.1, maple 1.0,
    beech 0.9, oak 0.85, pine 0.75, scrub 0.7, fir 0.6, spruce 0.55, snag
    0.25. In `SpeciesLook` for the GPU, `TreeLook` on the CPU.
  - Not done: the canopy map (1 m crowns for the sky shade) is static;
    leaf flutter is raster only (centimetres).
- **Not done**: no rain, cloud or fetch shelter behind islands.

The water asks the SHARED FIELD FUNCTION how deep it is, so the shoreline is
the real one at every LOD. That is M1 paying off somewhere other than terrain.

**Water is a HALF-SPACE at sea level: every bit of air below sea level is
water** -- the sea, a channel dug in from the coast, a pit dug inland, a
tunnel, a placed cave that descends below sea level (those flood and are
swimmable; worldgen is untouched). No connectivity, no air pockets, no
seepage, no fill, no water simulation of any kind, and no map of where water
is: the sheet lies at sea level everywhere and the DEPTH TEST decides --
terrain over sea level hides it, so any air under sea level shows water, at
any distance. This replaced ADR-006's per-pocket machinery (a connectivity
flood on the edit lattice, a timed fill, a surface mask, a roof test for
physics, a top-down capture of the bed, and the cuts between them), which
kept producing edge cases; `docs/adr-006-water-below-sea-level.md` is marked
superseded.

**The surface is two layers** (`water_wave.h`, `water.hlsl`):
- **The base, the same everywhere** -- the sea, pits, tunnels, channels:
  flat at sea level, plus the wind's ripples (the FFT tiles and the gusts'
  patches), which are normals in the pixel shader, not height.
- **The top, the deep sea's**: the trains and swell, weighted by the
  GENERATED depth (`real_terrain_height`, at the wave's rest point): none on
  land columns, rising over the shelf (`ww_depth_factor`), full in deep
  water, under the breaking cap (`WW_BREAK_HS` x depth). Storms scale this
  layer only, and the whitecaps belong to it (weighted by the generated
  depth's first metre, none in dug water).
- So inland pits and caves are calm by construction, a channel dug across a
  beach gets almost nothing (its generated depth is shallow), a dredged
  harbour stays calm, and storm surf does not funnel into dug channels --
  all accepted.
- **The swash** rides on the low beach only (`ww_swash_band`), and is
  suppressed per pixel where the pixel is DUG: the ground behind it (the
  depth copy) lies 0.3-0.6 m and more under the generated ground. A sheet
  pixel the swash or the beach's 12 cm lift raised over sea level is then
  shaded where its view ray meets sea level instead (`P` in `ps_main`), so a
  channel cut through a beach holds still water at sea level, not the
  beach's moving sheet hanging over it. Physics does the same by the feet's
  own depth under the generated ground.
- **No z-fighting on low beaches**: on the beach band the sheet rides 12 cm
  over the generated ground, and wherever it meets the ground the per-pixel
  edge has faded it into the scene, so which surface wins the depth test
  does not show. Raw frames (`--shake 30 --no-taa --sea-state 0`) at a
  grazing view of an untouched beach change only in the wind-blown grass.

**The sea is swimmable, and it is still not in residency.****The sea is swimmable, and it is still not in residency.** Physics has no
water body. The character asks `ww_sea_at` in `water_wave.h` each step -- the
same functions the shader draws, with the same level, sea state and clock:
sea level, plus the deep sea's layer at the generated depth (a trough never
under the generated bed), plus the swash on the low beach unless the feet are
0.3-0.6 m and more under the generated ground. The character is in the water
wherever its feet are below that surface. The eye uses the same call
(`Renderer::camera_underwater()`). `streamer.h` still contains no reference to
the sea. Keep it that way: `--band-report`'s "worst miss" compares the band
against `worldgen::terrain_height`, and a water surface feeding residency would
leave that check passing while it measured something else. Adding swimming
left the band report byte-identical.

`--swim [s]` walks off the gentle beach nearest SPAWN, swims out, turns and
comes back (from the origin until v19: v18's archipelago put the origin in
the sea, and every run found no beach and swam nothing). Its headline is **frames standing on the seabed in water too deep to
stand in**, printed beside the number of deep-water frames it is out of. It
also prints where the eye sat relative to the water when the shot was taken.

Three things that cost time here and will again:

- **`ww_surface` returns where the water that STARTED at (x, z) went to,**
  not the surface above (x, z). Gerstner waves move water sideways. The
  shader never needs the inverse and physics always does. Reading the surface
  at the swimmer's own point is 1.41 m wrong in a storm. `ww_rest_point`
  inverts the throw with Newton, and `--sea-report` prints the miss at every
  sea state (about 0.05 mm, float precision).
- **Buoyancy drag must act on velocity relative to the water.** Damping
  absolute velocity is a force holding the swimmer down while a crest rises
  past. In a storm it put the feet 1.9 m under against a balance of 1.35,
  with the eye under for 60% of frames. Damping relative to the water gives
  1.29 m and 11%.
- **The projected water grid assumed the camera was above every trough.** A
  swimmer's eye floating in a trough is above the water around it and below
  sea level. Every downward ray missed the plane, and the water nearest the
  swimmer was never drawn: 1.1% of the bottom quarter of the frame was water,
  and 99.6% after the fix. A camera more than 0.5 m above sea level gets the
  old plane (A/B: 1 pixel in 921,600 differed, by 2 levels).

**Under the water.** The eye is under when it is below the water's surface
over it (`cam_water`, `ww_sea_at` as physics asks it): in the sea, in a dug
pit, in any tunnel or cave below sea level. `Renderer::camera_underwater()` /
`camera_water_depth()`; every shot report has an `underwater:` line. Then:
- **The composite lays no air over a surface** (no haze, height fog, mist or
  cloud in front): the path is water.
- **`cs_underwater`** (post.hlsl), after the sea draws and before TAA, over
  every pixel by the depth the sea left: the view leg and the sunlight's leg
  down to what is seen dim per channel (the sea's own `extinction`, murkier
  with the roughness, as from above), and the water's body glows into the
  gap -- its in-scatter at depth h is the surface's (`deep_colour` x level
  water's light, the sun's part under the clouds' shadow) times
  exp(-ext h), integrated along the ray in closed form, so looking down is
  darker and bluer, looking up brighter, and a deeper eye sees a darker sea.
  0.053 ms at 1440p; the whole underwater frame 4.0 ms.
- **The surface from below** (water.hlsl, only while the eye is under, so
  no view from the air changes): Snell's window -- the sky the refracted ray
  meets (`sky_reflection`, the composited sky, clouds and all) and the sun
  spread by the ripples' unresolved slope as the glint is -- and outside it,
  total internal reflection of the water UNDER the surface: the seabed by
  SSR through the reflected ray's water, or, where SSR finds nothing
  (looking steeply up, the reflected rays leave the screen), the seabed's
  authored colour (`g_arch`'s last row set) lit as level ground. A flat deep
  colour there drew a navy ceiling over bright sand.
- No rain, splashes or lightning bolt are drawn while the eye is under.
- Stills: `--cam 575 -2.4 -288 -1.5708 0.25` (seed 0, 3 m of water west of
  spawn), `--sea-state 0.8` for a storm; `--dig-water`'s eye in an inland pit.
- **Not done**: the waterline across the lens -- the whole view switches at
  once as the eye crosses the surface, so a swimmer's eye in a crest flips
  it for a frame; caustics on the seabed; light shafts in the water; any
  particles; in a shallow storm the sheet, clamped just over the bed in a
  trough, shows from below as dark patches on the sand.

**Edges and foam, per pixel.** Everything the sheet needs to know about the
real (dug) ground comes from the ground point behind the pixel in the depth
copy (`gp` in `ps_main`):
- **The edge** fades the water into the scene over its last 8 cm of
  vertical depth (to the swash's surface on the beach), and **over the last
  1.2 m of the view ray under water where the water is dug**, so a dug wall
  shows through its own first centimetres of water: the waterline on a wall
  standing near vertical at sea level is the mesh's half-metre facets,
  toothed, and 0.4 m left them showing.
- **The shore's foam is a DENSITY, drawn by a net** (2026-12-22; it was a
  thinness threshold over a value-noise lace, eroded by round bubbles: a pale
  smear at a grazing eye and polka dots from above). Four things make it:
  the swash's FRONT (the first centimetres of `thick`); SURF lines riding
  contours of sqrt(generated depth), so they close up as they come in, only
  where the natural sea reaches (`sea_w`) and further out as it roughens; what
  is LEFT on the sand (the swash is a function of time, so `swash_history` knows
  how high it stood 1, 2.4 and 4 s ago with nothing stored -- one sincos a
  train for all four); and a RING round what stands in the water
  (`standing_near`: 24 taps of the depth copy over half a metre of the surface,
  8 first and the rest only on a hit; `thick` alone foamed only the side facing
  the eye). None on a ship's own bottom. The whitecaps and wakes go through the
  same net, weighted by the generated depth as before.
- **The net** (`engine/render/foam_pattern.{h,cpp}`, 1024^2 RGBA8 baked in ~0.13
  s): three Voronoi nets of walls inside one another, summed big over small and
  EQUALISED, so "keep what stands over 1 - density" covers exactly that share --
  big cells open first, down to threads -- and far off, where a pixel holds the
  net, the cover IS the density, with no step to calibrate. Two scales, 3.4 and
  0.8 m tiles. **Its sampler is anisotropic** (s5, 4x): foam is always seen along
  the water, and trilinear took the long axis' mip, which was the smear.
- **Lit as a froth**: diffuse wrapped past the terminator, relief from the net's
  gradient, self-shaded where it climbs towards the sun, hollows seeing less
  sky, a glint, a parallax of 3 cm up close, and its SHADOW on the bed beside
  it. Its sky is whitened 65% (by the sky's mean alone it was lavender). It is
  laid over the edge's fade, so it is the water's edge.
- **Dry ground under the sheet leaves at once** (it is drawn well past the edge).
- **Cost** at 3840 x 2160, the sea pass: an ordinary shore view 2.26 -> 2.52 ms;
  foam filling the frame, the worst case, 5.50 -> 7.38. A/B by putting the old
  water.hlsl back: shaders compile at startup, and it still binds.
- **Two fixes close to the water**: the grid's first 12 rows reach far
  below the screen (ndc -4) for an eye over the water: a vertex lifted over
  a beach (the swash and its 12 cm) moves UP the screen near a low camera,
  and at 1.2 m over the swash the grid's bottom row showed as a straight
  edge across the water. And **dug** compares the ground behind a pixel
  with the generated ground AT that ground point, extrapolated along the
  generated depth's own screen-space gradient: compared with the ground
  under the surface point, a seabed falling away offshore read as dug at a
  grazing view, and storm crests were flattened to sea level in a slab.
- **The terrain's shore wet band skips dug ground**: the swash's damp and
  film (mesh.hlsl, `l_swash`) go by height alone, so the mesher flags a
  vertex its edits put more than 0.3 m inside the generated rock (the lowest
  bit of the rock roughness byte, `o.dug`) and the band leaves it -- a pit
  dug to just over sea level wore surf on its floor.
- **`--dig-water`** (`build/dig_water.txt`) is the look and the check: from
  the coast nearest spawn, a pit dug into the beach, undercut on its inland
  side, opened to the sea by a channel (`dig_water.bmp`, `_top.bmp`,
  `_channel.bmp` along the channel from the sea, `_beach.bmp` a grazing view
  of the untouched beach beside it); 42 m inland a pit dug 2.5 m under sea
  level and walled off from the sea, and 54 m in one dug to 0.4 m over it
  (`dig_water_inland.bmp`, trees off, `_wet.bmp`, `_dry.bmp`). It asserts the
  inland pit and the channel are water to physics with a surface still at
  sea level, the higher pit dry, and an eye a metre under sea level in the
  inland pit drawn as underwater (`dig_water_under.bmp`).
  `BIOMES_PIT_DREDGE=1` also dredges a strip 18 m wide across the
  shoreline; `BIOMES_PIT_UNDERCUT=<m>` sets the undercut's centre under sea
  level (2.5, its roof tangent to the water); `BIOMES_PIT_PICK="px py ..."`
  names what the coast's still shows at a pixel, marched through the EDITED
  density (`--pick` reads the generated field). The instruments,
  `--water-debug` with `--tonemap 0`: `9` (red dug, green the natural sea's
  reach, blue the land side), `10` (red the water's vertical thickness to
  0.3 m, green the contact foam, blue the ray under water to 6 m), `13` (the
  edge's fade, the ray under water, dug).
- **Cost**, `--gpu-profile 120` at 2560 x 1440 (the sea pass now has its own
  mark, "sea"): open sea 1.034 -> 1.022 ms, the coast 0.581 -> 0.570,
  spawn 0.241 -> 0.245; the bed capture's 0.09 ms rebuilds are gone.
- **Not done**: a deep narrow pit's water reflects the sky where SSR finds no
  wall on screen, so it looks pale from above; light in a flooded tunnel is
  still the near field's air (no light through water); a dredged harbour or
  a beach channel never gets the sea's waves (by choice).

`--overhang` has no landmark to aim at: it searches for a real ceiling
(phase A), reports what it found and how the capsule left it, then digs a
cavity of its own (phase B), which is the decisive test. See the gotcha on
overhang collision above.

## Style

- Shaders: `snake_case`. C++: the existing style in `engine/`. TS: the eslint config.
- Prefer data in `archetypes.json` over constants in code.
- Commit in logical steps, with messages explaining why rather than what.
