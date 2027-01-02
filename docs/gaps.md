# Known gaps

Open items to revisit, gathered in one place. Each line is the short form;
the section of CLAUDE.md named in brackets has the measurement and the why.
None of these blocks anything that works today. Ordered by area, not by
priority.

Last gathered: 2026-11-21, after the exploration fog; creatures added
2026-11-27, combat the same day; particles and smoke (ADR-008) 2026-11-28;
the data and script reload (ADR-015 phase 0) 2026-12-07.

## Gameplay: survival, the inventory, forage

- **The window loop's play has not been played.** Every rule is tested
  headless (`--survival-test`) and the HUD and inventory are checked in
  stills, but the live parts -- Tab and 1-8 through the script, sprint
  drain and a jump's cost under real physics, fall damage from a real
  landing (`character_supported()` as "on the ground"), the respawn, the
  clock running -- have not been driven by hand. [Survival]
- **The main menu, saving and the death were PLAYED on 2026-12-13** --
  saved, died and tested in the window, on top of `--session-test`'s
  headless coverage. Nothing was reported broken; the lines below are what
  is still missing, not faults. [Saves and progression]
- **Changing world restarts the engine** (6-10 s) with no loading screen:
  the window closes and a new one opens. A runtime world switch would mean
  tearing down every per-seed system; the relaunch is also what keeps one
  world's state out of the next. [Saves and progression]
- **Graves restore by `give`, not by slot**: everything comes back, but the
  hotbar is refilled in pick-up order rather than as it was, and what was in
  hand is not re-equipped. There is no corpse-run buff, no "Take all" with a
  full bag beyond what fits, and anyone's grave can be emptied by anyone
  (there is one player). [Survival]
- **The bed does not check that it is the character's own build.** [Survival]
- **Outdated worlds are regenerated, never migrated**: a world's edits,
  buildings and history stay in the kept `<name>_v<N>` folder and are lost
  to play. Migrating them needs the generator to settle (CLAUDE.md's "a
  silent change corrupts them"). [Saves and progression]
- **The character's body (`--character male|female`) is not on the
  character**: it is a command-line flag carried through a relaunch, so
  every character is the same pack. [Saves and progression]
- **Snapshots (F8) carry neither the player nor the picks**, and nothing
  saves on quit outside a session (`--no-menu`, `--cam`, `--snapshot`): F6
  only. [Survival]
- **Tools have no models in hand** -- the axe swings an empty fist, and the
  torch is a light over the fist. [Survival]
- **Only two foods exist** (strawberries, glowing mushrooms), so the third
  food slot and "too full" are reachable only in the test table. [Survival]
- **Forage plants cast no shadow and do not sway**; they pop between ripe
  and flowering (no growth stages). The flowers are the only cue a picked
  plant will bear again. [Forage]
- **Nothing collides with a plant**, and a dig under one leaves it floating
  (rocks and trees settle; plants do not). [Forage]
- **Wood before the axe (v32): what the saplings and branches leave.**
  [Forage]
  - A SAPLING HAS NO COLLISION, casts no shadow and does not sway: it is
    drawn by the forage layer, which has none of the three. A player walks
    through a 2.2 m stem.
  - A stripped sapling VANISHES on the third blow -- no snap, no fall, no
    stump -- and a struck one looks no thinner for having lost two
    branches: the blows are counted and saved, not drawn.
  - A knocked-off branch (`Drops::Shape::Branch`) is the drop layer's own
    plainer stick: tinted with the item's colour, no bark or leaves, and
    unlike a fallen branch the grass is not cleared from under it, so in a
    tall meadow it is easy to lose.
  - Saplings are used up FOR GOOD (a decision, `regrow_days` 0); fallen
    branches come back after 2 game days, so a start area can never run
    dry of wood before the axe. A world where the spawn's saplings are
    all gone still has every branch under every tree.
  - The WOODEN axe is wood alone, by hand, and stays so: it is the first
    tier and fells only soft wood (the stone axe, since 2026-12-12, is the
    next).
  - A punch has ONE clip (`Punch_Jab`); `Punch_Cross` is in the library and
    a second punch alternating with the first would read better.
  - A punch at what the player has built does nothing at all, by choice;
    a punch at a log lying about says "too thick" as a standing trunk does.
- **Stones, axe tiers and campfire fuel (2026-12-12; see CLAUDE.md's
  Forage, Felling and Building).** Not done:
  - ~~The conifers (hardness 3) cannot be felled at all.~~ The copper axe
    (tier 3, ADR-015 phase 7) fells them; it needs copper, so the boss and a
    pick come first.
  - **The stone axe needs no binding**: 3 wood and 2 stone, where a real one
    wants cordage. And no axe wears out.
  - **Stones lie only in meadows, forest, wetland, highland and taiga**;
    badlands, ashlands, glacier, rift and olympus have rocks (layer 9) and
    no loose stones, and nothing harvests a layer-9 rock yet.
  - **Feeding a fire is one press a wood**: no "fill it" and no way to take
    fuel back out short of taking the fire down.
  - **A fire burns while the player is anywhere** -- it is a time, not a
    simulation -- which is the intent, but it means one built on day 1 and
    left is cold on day 5 with no warning beyond the prompt.
  - **The out look was judged at night only** (`build/campfire_out.bmp` is
    dark by construction); the charcoal logs and ash bed have not been seen
    by day.
  - **What a wooden axe does to a creature** is its damage, 18, where the
    old testing axe did 60: the mimic (40 health) now takes three swings of
    it, as the club's 18 does. Not tuned as combat.

## Cover, rain on fires, warm beds (built 2026-12-23; what is left)

- **Not played**: `cover.walls` 0.7, `douse_s` 15 and `heat_m` 10 are first
  guesses.
- Anything the GI sees counts as wall or roof: a tall furnace beside a bench
  closes the directions it fills. A piece with `occludes_light` false (a pane,
  when one exists) counts as neither.
- Trees and placed rocks are no cover.
- A fire cares about rain only while the game runs: a night slept through a
  storm leaves an uncovered fire burning.
- The spit, the furnace, candles and the carried torch ignore the rain.
- Only the bench asks for cover among the stations; the others are one key
  (`needs_cover`) away in pieces.json. Claiming a bed, and waking in it after a
  death, ask for nothing.

## Visibility and atmosphere

- **The exploration fog has no shadows.** Its first 150 m (`glow_from`)
  take the horizon's mean so the shade round the eye does not glow with
  the sun's aureole; past that, a hill or a wood between the eye and a low
  sun does not shade the fog behind it. At dawn and dusk the valley layer
  and the mist lay a warm veil over a wood's floor (the spawn wood at 18:30
  meters ~1.9x what it does with the fog off, with the low-sun x0.5) -- by
  design, but judged only in stills. [The exploration fog]
- **The exploration fog's base is sea level everywhere.** A high plateau
  (highland, glacier: 90-110 m base, relief to 300 m and more) sits in clear
  air and sees further than the lowland. Next lever if it shows: a regional
  base from the fog map, blurred over a few km. [The exploration fog]
- **The far terrain rings, the far terrain shadow and the canopy shell still
  draw to their old reach**, which the exploration fog now hides. Cutting
  the draw distance to what can be seen would pay for the fog. [The
  exploration fog]
- **Lightning and local lights do not light the exploration fog**; the
  froxel mist carries them near the camera. [The exploration fog]
- **No fog that lifts where the player has been**, the exploration layer
  ADR-004 L4 proposed; `FogMap` is the hook. [Mist and volumetric light]
- The froxel mist's reprojection goes through float world space (TAA's no
  longer does); low-frequency and not seen to shake. [Gotchas: TAA shook]

- **Dark vision's floors and constants were set from timed headless runs,
  not judged in play**: night -0.5 (+1.0 is the ~2 stops darker a
  survival night wants), underground +1.5, lit -2, the lit key 1.5 stops,
  0.8 s / 0.3 s. The light presence measures at the ground under the eye
  with physics rays; a fire round a corner lighting a wall you see does
  not count (no clear line to it). [Dark vision]
- **Two stills of the same view differ on a steep dug bank** (found
  2026-12-12 by `--build-test` 25f). Probes beside a near-vertical cut sit
  under the top surface, so they are traced with fresh random jitter every
  update, and each still settles to its own noise: 7,098 pixels over 8
  levels between two identical captures of the ambient target, worst 29,
  all on the bank `level_pad` digs. 25f now holds the near field off (it
  measures the surface cache); the noise itself is unchanged. In play TAA
  averages it; whether it reads as crawl on a real cut bank has not been
  looked at.
- **After walking into a tunnel its unlit depths still darken for ~5 s**
  (the meter's 10th percentile 0.08 -> 0.007 nits, 20 m in at 11:00).
  NOT the probes' history any more: with every covered probe traced every
  other frame it is unchanged, and so with the heightfield GI rebuilt
  every frame, and with the mist and height fog off. Its curve follows the
  eye's own adaptation (adapted EV100 2.2 -> 1.5 over the same seconds,
  the same shape) -- something exposure-dependent in what the meter reads
  is the next suspect. [Near field; Dark vision]
- **The dark floor's colour fade is by each pixel's own luminance**, not
  by the eye's adaptation: a dim wall beside a bright one greys even while
  the eye is light-adapted. A real eye's rods take over only once it is
  dark-adapted. [Dark vision]

- **The near field's per-pixel reader is no longer a cost worth chasing**:
  since the visibility volume took its march out, the terrain pass with
  the reader is BELOW `BIOMES_NF_NOREAD`'s on every view measured (chamber
  2.65 against 2.71 ms, dug tunnel 1.47 against 1.54) -- the heightfield's
  covered fallback it replaces costs more. Left: eight probes' meta and
  SH, 40 loads a pixel. [Near field]
- **Three campfires in a pit at 4K cost ~1.6 ms**: terrain +0.9, grass +0.7
  (every lit pixel walks its cluster, each light with its shadow cube).
  Grass is the bigger share for its overdraw. [Local lights]

## The near field's two levels (built; what is left)
- ~~**NOTHING LIGHTS THE INSIDE OF A BUILDING**~~ **DONE** (docs/adr-012,
  phases 0-5f). The probe approach -- a 1 m lattice, then a scalar volume,
  then a directional one, then the near field's own probes with a 0.5 m
  cascade and DDGI visibility -- is removed; tag `indoor-probe-last`. A
  per-face lightmap on the pieces themselves replaced it, and all four of
  `--leak-test`'s building verdicts PASS at two to four orders past the
  40x bar: a sealed hut 10,480x, the hall 1,387x from its middle and
  4,321x from one end, with a storey 7,994x, a lamp 157x. [Building; Near
  field]
- **Three dead float4 in the shadow cbuffer** (`l_build`, `l_nf2`,
  `l_cas`), marked as such. Closing them up shifts every offset after them
  in a layout that is written twice -- shadow.hlsli and renderer.cpp's
  ShadowConstants -- and a silent mismatch there is worse than 48 unused
  bytes. Tidy when something else touches that struct. [Rendering]
- **Far sunlit walls still arrive second-hand.** The coarse level's direct
  sun at a hit fades from 6 to 24 m of ray (`kNfCoarseSunFar`): unfaded,
  its 4 rays a bin found a sunlit patch 20-40 m down a tunnel by chance,
  and the unlit tunnel's 90th percentile wandered 4x over seconds (its
  standard deviation 70% of its mean). That light now comes through the
  fine probes beside the patch, one bounce later. Sampling sunlit surfaces
  as lights (next-event estimation) is what would bring it back.
  [Near field]
- **Some fine rays find no coarse probe** and march to 48 m themselves,
  with the old fade (one side of a 4 m tunnel whose blocks put their probe
  near the other wall; `BIOMES_NF_DBG=1` paints them green). [Near field]
- **The merge's parallax is a visibility test**, not the cascades'
  bilinear fix: a coarse probe that sees the ray's 6 m point (and, where
  its own 6 m point is air, that too) lends its bin. A probe on the
  surface seen through a tunnel's mouth can still lend its view along a
  ray the tunnel would have closed. [Near field]
- **Far hits skip a moving light**: the carried torch's light reaches
  walls past 6 m from a probe only second-hand, through the fine probes
  by it (the coarse level's 1 s memory would trail it). A campfire just
  placed fades in at far hits over that second. [Near field; Local lights]
- **Glowing mushrooms** (a test collectable): picks are not saved; a
  cluster on ground dug out from under it floats (rocks and trees settle,
  these do not); no inventory, only a count; a torch does not light them
  (they take no local light, or their own cluster's burnt them white);
  their clusters are ordinary local lights, so past the 24 shadowed ones
  they light through rock within 5 m and give no bounce -- the emitter
  plan (glowing cells the probes' rays see) is still the better design for
  many small lights. [Glowing mushrooms]
- **Fast lights are held fast for 60 frames**, not seconds: 0.4 s at 144
  fps; at most 8 a frame. [Near field]
- **Caves cost the near field what their covered air is** (measured with
  caves back on in a scratch biome table, 1440p): standing on the surface
  over sealed caves 8,022 live probes and 0.58 ms; in a 42 m chamber
  21,440 and 1.19 ms, of which the coarse level ~0.55 (its 48 m rays do not
  stop in open cave air); a screen of cave wall costs the reader 0.6 ms.
  Probes in sealed air with no light near no longer trace (`nf_gated`:
  1.17 -> 0.11 ms in the chamber), but OPEN cave air -- a sinkhole floor,
  a cave with any way out -- still traces every covered probe (the trench
  floor 6,484 live, 0.44 ms). The merge's per-ray test now runs for open
  coarse probes only, which took that to 0.26 ms; what is left is the fine
  probes' own rays. Priority by distance from the camera is next.
  [Near field; Sky access]
- **The sky-access flood is a CPU flood on its own thread**: answers
  trail the camera and the edits. A dig forgets the distances of every
  cell within the reach of it (~670k cells over the tunnel at spawn), so
  digging steadily keeps the worker busy (840 ms over 40 digs, against
  48 when it only labelled open or sealed) and its answers a second or
  so behind; the GPU keeps the old ones meanwhile, so breaking into a
  cave lets the light in that much later. Forgetting only the cells
  whose path can pass through the edit (their distance plus the straight
  distance to it within the reach) would cut it. A roof the player
  builds over open air is only seen by the bricks with edits in them
  (`open_above` reads `column_top` per brick); `sky_floor` reads it for
  the column. [Sky access]
- **The air past the volume is judged by the camera's own access** (step
  2): from inside a cave whose mouth is in view, the far air is lit by the
  camera's access, not by where along the cave it is -- the flood only
  answers inside the volume. A distance volume larger than the near
  field's, coarser, would carry it. The directional part of the plan
  (light arriving from the mouth's side) was not built: inside the volume
  the probes carry direction, and past it nothing was seen to need it.
  [Near field; Mist; Sky access]
- **The live list has no priority**: past 8,192 covered probes (a big cave
  system, when caves come back) it is walked in longer turns, near and far
  alike, and every probe's history covers its turn. The camera's
  surroundings first would be the next step. [Near field]
- **A probe dug fresh keeps its old light until its turn** (a frame or
  two at stride 2), then starts over. [Near field]
- **A light jump is judged from the sun and the sky only**: a storm
  rolling in, or the clouds' shadow arriving, is followed at the probes'
  memory (0.35 s fine, 1 s coarse), not at once. [Near field]

## Shadows and light

- **Moving casters past 28 m shadow at 30 or 15 Hz**: the cascades are
  time-sliced. Before creatures, built structures or particles move out
  there: cache each cascade's static map and draw dynamic casters over a
  copy every frame. [Shadows]
- **Woods are a little lighter under the cascades than they were under RT
  shadows**; the casters were matched to the real leaves, not re-checked
  since RT left. [Shadows; Hardware ray tracing: REMOVED]
- **The heightfield GI**: crowns do not bounce green, local lights are not
  in its bounce (in the open their fill stands in; under cover the near
  field carries them), nothing past 256 m, and a big cavern sees only its
  nearest opening's light. [Heightfield GI]
- The canopy map is static in the wind; leaf flutter is raster only.
  [Weather]
- **The lightning flash casts no shadows**, the sea's glint does not see
  it, no sheet lightning across cloud tops from above, and no thunder
  (no audio; the report gives the delay). [Lightning]

## Weather, water and wet

- **Floating (ADR-026 phase 0) is a first version.** Nothing splashes yet:
  the water events are drained and counted, and phases 1-2 hang rings, foam,
  particles and a sound off them. A floating body is not carried by the
  waves' orbital motion or the wind (no fluid velocity is passed), so it bobs
  in place. Floating drops keep their physics bodies uncapped (each kill's
  loot is at most eight; nothing caps the sum). A body afloat in a flooded
  TUNNEL is buoyed (water is the half-space) but the near field will not see
  phase 1's ripples there. A player boarding the raft from the water raises
  no exit event (the held branch zeroes the state). Drop densities are first
  guesses; not played. [ADR-026]
- **The wakes (ADR-026 phase 1) are a first version.** No foam and no
  splash particles yet (phase 2); no sub-metre ripples (the 0.25 m grid's
  honest reach is ~1 m; phase 3); physics does not feel them (decided: visual
  first, phase 4). The depth under each texel is the GENERATED field's, asked
  when the texel scrolls in, so a dug pit or channel gets no wakes and an
  edit made while the window holds a texel is not seen. One dispersion depth
  (16 m) everywhere: a wake does not slow over a shoal. All characters stroke
  on one clock. The window does not follow a raft that outruns the camera
  (it follows the camera). Tuned on stills, not played. [ADR-026]
- **Phase 1b/1c's look (ADR-026)**: tuned on stills of one hull run and one
  shallow shelf. Caustics come from the wakes and the two ripple tiles, not
  the Gerstner trains or the swell, so a swell over a shallow bed in still
  air casts none; they are on terrain and rocks only (not the character,
  trees, drops or built pieces under the water), a frame late, and the dug
  or edited bed takes them by the generated depth's sea level like any other
  point under it. The milky lane's noise and the white water do not move
  with the water (nothing carries them). No reflection cubemap (set aside as
  later polish). [ADR-026]
- **Splashes (ADR-026 phase 2)** are SILENT: synthesised sounds were built
  and removed as artificial (commit be1adab has the generator), and the
  Kenney packs hold no water -- recorded CC0 splashes are wanted; a wader's footsteps in the shallows throw nothing and
  stay silent (footsteps are not posted in water at all); the particles end at
  the MEAN sea level, not the wave they meet; an entry dimple reads dark at a low angle the frame after a heavy
  body goes in. [ADR-026]
- **The fine window (ADR-026 phase 3)** covers 20 m round the player only:
  a swimmer 15 m from the player shows no sub-metre ripples, and nothing under
  a metre exists past ~8 m from the player's feet. Raindrops do not press on
  it yet (the rain's screen-space rings stand in). A wake's caustics are held
  to 2x by design, so they read as bands rather than a real caustic's thin
  lines. [ADR-026]
- **Wakes floating things (ADR-026 phase 4)** push nothing sideways: a body
  rides a wake up and down and tilts on it, but waves carry nothing along
  (no drift force), and nothing presses back on the wake beyond its own
  dent. Physics floats on the field two frames old. Only the coarse window is
  read, so a swimmer's sub-metre ripples move nothing. The first frames of a
  body in the water ride the sea alone. Not played. [ADR-026]
- **The far wake (ADR-026 phase 5)** is barely visible behind a raft:
  millimetre waves and a diluted slick 100 m back, which is the solver's own
  physics carried on. Only four tracks are drawn and only within 256 m of
  the camera; a track's curve is followed by the nearest-point trick, so a
  hard turn's inside folds; the fit is to one hull's shape at two speeds; no
  depth (shallows), and physics floats nothing on it. There are no NPC
  boats to use it yet. [ADR-026]
- **Waves and depth (ADR-026 phase 6)**: four depth levels, so between them
  a wave's length is the interpolation's (13% long over 0.6 m); nothing
  breaks or steepens in the shallows (linear waves only, no shoaling of
  height beyond what the levels give); the depth is the GENERATED terrain's,
  so dug water is as deep as the land over it says; the far wake ignores
  depth. Judged by the test's numbers, not yet in a still or played. [ADR-026]
- **The raft under weight (2026-12-20)**: only the PLAYER loads and kicks
  it; a creature, a drop or a log on the deck weighs nothing. A heaving raft
  radiates no waves after the landing's one ring (a pressure that followed
  its heave would pump its own bob, as phase 4 found with a log). [ADR-023]
- **The speed map (2026-12-21) is not yet played**: every vessel's speeds
  are designed numbers, and the point-of-sail curve (no-go 50 degrees, best
  115, the run at 60% of the way up) is one shape for every vessel. The
  sail's wing (lift, stall, brace) now only poses the yard and fills the
  cloth, so where the yard is braced and how fast she goes are two models
  that agree only roughly. Gusts move a vessel's speed through the map's
  wind (0.3-2.2x the mean), capped at the gale's. [ADR-023]
- **The holkas (2026-12-20), played and liked** -- but every number in its
  `vessel` block was set on the polar (`--ship-test` C) and a storm beside a
  raft (D), not at the helm. Its RECIPE is a stand-in (one wood): the real
  one wants planking, pitch, linen and bronze, none of which exist. As the
  raft, an EMPTY ship holds her place: standing up off the helm (Space) she
  stops, so there is no walking her deck under way in play (the test holds
  her way by hand), and no second hand at the helm. Her deck's colliders are
  PUT at her pose each frame with no velocity, so a dynamic body on her deck
  (a drop, a gib) is not carried by friction and slides off a moving ship;
  only the player is carried (`raft_frame`). Only the player loads her.
  The steering oars and the tillers are drawn fixed: they do not turn with
  A / D, nor do the brails furl the sail -- the stowed sail is a bundle under
  the yard, swapped per ladder step. The hull's lines are written TWICE
  (HolkasLines in piece_table.cpp and `in_hull` in water.hlsl), and only the
  four ships nearest the camera keep the sea out of their holds; an eye
  under water inside a hold is not handled. No creature can board her and
  no navmesh runs over her deck. Her wake numbers (`wake_pressure` 0.45,
  `wake_stir` 0.4) were set on one measured run at 5.4 m/s, 1.4x her hull
  speed -- a speed a real merchantman would not reach: half sail in 16 m/s of
  wind drives her there, and `wave_drag` may want raising. Since the speed
  map (2026-12-21) she makes 9 m/s in a gale by design; her wake was
  remeasured there (a ~0.3 m crest astern) and she rides 0.4 of the wakes.
  In a full gale short crests still rise over her sides OUTSIDE her plan
  (the mask only keeps the sea out of the volume over her deck). [The holkas]
- **The bow's spray (2026-12-21)** was tuned on stills. It passes over the deck and
  is gone: nothing gets wet, no water runs along the planking, nothing lands on
  a body or on the lens, and there is no sound (synthesised splashes were
  tried and taken out as artificial; recorded ones would hang off `BowJet`).
  A sheet knows nothing of the hull once it has left it -- what the wind
  carries back goes through her, hidden by the depth test alone. The cards
  are unsorted against smoke and dust, and their sun is the clouds' MEAN share,
  not the shadow where they are (no ship, sail or headland shades them). A
  bow shoved clean under is damped (`h > rail + 0.8`), not shown as green
  water coming aboard. A crest nearer the eye than the sea's grid reaches is
  still not drawn when the camera is low between waves (seen in a still).
  Drops end at the sea's MEAN level, as every colliding particle does, so in a
  big sea some fall on through a wave above it and show as teal specks under the
  water. The spray writes no motion of its own (only the reactive mask), so a
  fast sheet is a little soft under TAA. How hard a bow slams is set for the
  holkas's lines; the raft's flat front is two guessed numbers (flare 0.45,
  narrowing 0.55) and barely slams, at 2.8 m/s in a storm never past half
  strength. Its lighting has been looked at under an overcast and in a calm,
  not at night, at sunset or by a torch. [The bow's spray]
- **One GPU hang, unexplained (2026-12-21)**: a single `--ship-test` run lost the
  device (DXGI_ERROR_DEVICE_HUNG, 0 of the frame's 502 operations done); every
  run since was clean, before and after the spray. The particles' request
  buffer was then shared by both frames in flight and is not now, but nothing
  ties the two together. [The holkas]

- **No drops on the camera lens.** [Volumetric clouds ... not done]
- **Underwater is a first version**: no waterline across the lens (the
  view switches whole as the eye crosses the surface, so a swimmer's eye in
  a crest flips it for a frame), no caustics, no light shafts, no
  particles; in a shallow storm the sheet clamped over the bed in a trough
  shows from below as dark patches on the sand. [Under the water]
- **Water is a half-space** (everything under sea level), drawn by the
  depth test alone, with the sea's waves weighted by the GENERATED depth: a
  dredged harbour or a channel dug across a beach stays calm and never gets
  the sea's waves (by choice); a deep narrow pit's water reflects the sky
  where SSR finds no wall on screen; light in a flooded tunnel is the near
  field's air (no light through water). Air pockets, seepage and filling
  were dropped on purpose (ADR-006, superseded). [Water is a half-space]
- **A dark band on a swell's back near the shore in a gale**, at a grazing
  view from just over the water (`--cam 604 1.6 -310 3.2 -0.25 --sea-state
  0.8`, seed 0): a straight-edged dark slab across the water, round at one
  end. Not the foam, not dug water, not SSR (`--no-ssr` keeps it), and the
  displacement and normals there are smooth: most likely the "reflection
  closed by the next wave" term (`open` in water.hlsl), which shades a back
  slope with the water's own dark colour. To fix. [The sea]
- A faint strip just under the horizon where the sea's SSR misses land.
  [The sea]
- **Puddle reflections are screen space** (nothing off screen or behind a
  nearer object), a far hit is fogged twice, nothing runs down a slope or
  drips off a rock, and wetness is the same everywhere the sky reaches.
  [The wet world]
- The swash and its foam have only been judged in stills, and wet sand has no
  drying time. The surf lines keep a clock of their own (6.5 s), not the
  waves', so a line does not always arrive with an uprush; local lights do
  not light the foam (nor the sea). [The shoreline]
- No rain, cloud or fetch shelter behind islands. [Weather]
- Clouds at the shipped quarter resolution show 4 x 4 stair-steps along a low
  sun's lit edges; "Cloud resolution" at half cures them (CLAUDE.md). Their
  fine detail has only been judged in stills. The march also runs in full behind trees and hills (it never reads the
  depth), which is most of a wood's 2.3 ms at full resolution. [Volumetric clouds]
- The cascades' texel grids are pinned to a point that moves every 48 m of
  travel, and that one frame still redraws every leaf's shadow. [Shadows]
- Clouds: no 1/16-pixel-a-frame rendering (the cheap path), and the base
  can read as a flat ceiling from the ground. [Volumetric clouds]
- One unexplained init failure, "ocean detail pso cs_cols", once, not
  reproduced. [The sea's ripples]

## Performance (the F2 profile, 2026-12-13)

- **Crown cores were built and removed** (2026-12-13, tag
  `crown-cores-last`): up to -1.6 ms of tree work, rejected in play -- they
  popped at the LOD switches (no dither) and stood rigid behind fluttering
  cards. Untried, if it is ever reopened: a core that sways and flutters
  with its cards and fades by shrinking rather than dithering; a small
  puff per leaf cluster instead of one core a crown. Judge any of it in
  motion, not on stills. [Trees, Crown cores]
- **Leaf masks: what is left** (2026-12-13; the trees' depth prepass was
  the procedural leaf pattern's arithmetic, and is now a baked mask --
  -2.1 ms of tree work on bob1's hut view). Willows not looked at; 16 variants
  a category may show as repeats on a large flat crown. [Trees]
- **A tree LOD budget was built and dropped** (2026-12-13): scaling the LOD
  switch distances by the mesh trees' screen area saved ~1 ms in a dense
  wood and was judged not worth moving detail with the view. [Trees]
- **Thinning LOD 1 crowns by dropping cards does not pay** (2026-12-13,
  prototyped and removed): each card a random rank (optionally the crown's
  far side first), the dropped ones eroded away and the kept ones' leaf
  blobs grown to make up. Ramped with distance across LOD 1 it saved almost
  nothing (1.78 -> 1.59 ms of LOD 1 prepass on bob1's hut view), because
  LOD 1's screen area is mostly trees just past 45 m; uniform across the
  band, 60% kept saved 0.52 ms and 45% kept (far side first) 0.68, with
  the crowns visibly ragged and see-through on stills -- and the weights
  would move as the camera does. Thicker blobs cannot replace lost layers.
- **Tree crowns at LOD 1 cost their CARD AREA, which is LOD 0's.** Per
  limb LOD 1 has ~43 cards at 1.9x the leaf (3.6x the area) against LOD
  0's ~155: the same total, so crowns do not thin at the 45 m switch, and
  a far wood's depth prepass rasterises ~24 layers a covered pixel -- 1.7-
  3.0 ms at 4K in the bob1 save. Draw order cannot help (CLAUDE.md, "The
  frame profile"). Shrinking the LOD 1 leaf to 1.6x took the prepass 2.36
  -> 1.98 ms and to 1.45x -> 1.79, and at 1.45 the far crowns visibly
  thin: sky through them. A look decision, not taken. Other levers: a
  LOD 1 made of fewer, more opaque cards; impostors from nearer than
  170 m. [The frame profile (F2)]
- **AO is 0.7 ms at 4K for an ambient-only term.** Four steps a direction
  instead of six saves 0.22 ms and moves the AO itself (4 levels lighter,
  40% of pixels by more than 4): not taken. A quarter-resolution AO above
  1440p, or sampling a half-resolution depth for cache locality, are the
  untried levers. [The frame profile (F2)]
- **The frame does not reach 60 fps with vsync even with GPU headroom**:
  the bob1 hut view runs at 73 fps with vsync off and 50-58 with it on
  and three back buffers. Not run down; two frames in flight on the CPU
  are the first suspect. [The frame profile (F2)]
- **The F2 panel still costs ~0.7 ms of CPU a frame** in the UI's draw,
  with a 7 ms worst frame at each refresh. [The frame profile (F2)]
- **The composite (0.75 ms at 4K) and the tonemap pass (0.52) have not
  been looked into**: one fat full-screen shader each.

## Ground cover, trees and rocks

- **A stump cannot be chopped out.** A felled tree leaves one for good: it
  is static, has no health, and gives no wood. Valheim's gives a little.
  [Felling]
- **The crown's clumps are spheres to physics however they are drawn.** A
  band of branches lands and settles like a beach ball, so a clump can
  come to rest standing where a tangle of branches would have sprawled;
  and a clump that falls on the player pushes them. They are gone in a few
  seconds, which is why it has not been worth a hull. [Felling]
- **A felled tree's pieces do not burn, build or stack in the world.** The
  wood goes into the inventory and stops there -- there is no construction
  yet, and a campfire (V) takes no fuel. Wood now BUYS something (ADR-009
  phase 1 is built: it makes a hammer and a club, and teaches the
  workbench), but nothing can be placed in the world.
  `docs/adr-009-materials-recipes-construction.md` is the plan for the
  rest: 1 m modules, 8 m build cells, instanced draws, one merged static
  mesh shape per cell, and the `solid(box)` + generation contract ADR-008
  decision 11 asks for. [Felling; Survival]
- **A dead creature drops its kind's loot** since ADR-017 phase 1, but
  every drop is the LOG BUNDLE mesh tinted by the item's `drop_colour` --
  wool and mutton are coloured heaps of logs. Items need shapes of their own
  on the ground. [Creatures and stealth; Items on the ground]
- **A drop's `merge_m` cannot serve both jobs it has.** It must be under a
  round's spacing along a log (1.2 m) or a whole log's wood collapses into
  one pickup, which leaves 0.8 m -- too small to merge a 1 m-module wall
  coming down, which is what merging was for. A destroyed building should
  leave one drop per CELL rather than per piece; nothing does that yet.
  [Items on the ground; ADR-009]
- **A bundle cannot be shoved about**: it is a STATIC capsule, by choice,
  so nothing accumulates dynamic bodies. The cost is that the bump
  mechanic lost its best subject -- a 111 kg round of firewood, which a
  sprint sent metres -- and what is left to shove is logs and halves,
  which at 0.34 m across the player climbs as often as moves.
  [Items on the ground; Felling]
- **A bundle never falls**: it is set down on the ground under where it
  was made. A drop from a destroyed wall five metres up will appear at
  its foot rather than tumbling, which nothing has noticed yet because
  the only source is a log already lying down. [Items on the ground]
- **A drop casts no shadow and is not in the cascades, the local lights'
  faces or the heightfield GI's top-down pass**, unlike the rocks. It is a
  40 cm object; it has not looked wrong yet. [Items on the ground]
- ~~**A TEXEL HOLDS A SHARE OF THE SKY AND NOTHING ELSE**~~ **MOSTLY DONE**
  (ADR-012 phase 5, 5d). A wall passes the sky AND a lamp on to the wall
  beside it now, four passes of radiosity on the piece's own six per-face
  means, and a floor under a ceiling went from 11% of its pixels at
  EXACTLY zero ambient to none. What is still missing is the COLOUR: the
  sender's albedo is its drawn colour as a luminance, one scalar, so no
  wood tints what it bounces. That wants a piece MATERIAL (ADR-009
  decision 11b), which does not exist, and it is ADR-010's open question 3
  arriving in the new layer. [Building; ADR-012]
- ~~**THE SUN IS NOW THE LIMITING TERM IN A SMALL ROOM.**~~ **FOUND AND
  FIXED, 2026-12-04, and it was not the cache, the bias or the terrain**:
  `BuildRenderer::prepare` culled the pieces against the CAMERA's frustum
  and the cascades drew that same list, so the roof over the eye and the
  wall behind it were in no shadow map at all. The mist in a sealed hut was
  lit as open daylight (1.89 -> 0.0029 nits, 17.5x -> 10,480x). The list is
  partitioned now: in frustum first for the camera, all of it for the
  casters. [Building; ADR-012 phase 1]
- **THE MIST'S SKY SHARE IN A ROOM IS LIT AS OPEN SKY.** `cs_fog_inject`
  weights the sky and ground term by `nf_openness`, which has known nothing
  about pieces since 2026-11-30, and `k_here` calls a room's air KNOWN --
  so it overrides `cam_sky`, the one term carrying the building's
  enclosure. A gate for it (the building's own factor, on the same ramp
  back to open air that `cam_sky` takes) was written and DELETED on the
  measurement: it moved nothing to four figures in `--leak-test`'s hut, in
  the 12 m hall, or at twelve times the mist's density, and the only thing
  it did move was to dim a room with a DOORWAY by 7%. A room is a couple
  of metres of path, and the sun -- which WAS the leak -- was a thousand
  times the sky over it. It is wrong and it is under the histogram floor;
  a thicker mist, a much bigger room or an emissive-heavy scene is where
  it would first read. [Building; mist]
- **SUN SHAFTS IN THE MIST UNDER A THATCHED ROOF** (seen 2026-12-06,
  building the roof corners, and NOT caused by them): inside a sealed
  room roofed with the shipping `wood_roof_2x2` at 10:00, the room's air
  shows banded sun shafts whose stepped edges are the thatch courses'
  profile. `--no-fog` removes them, and a control built from the existing
  pieces alone (a 4 m span, ends closed by walls stacked to the ridge, no
  gable and no cap) shows them identically. The surfaces are dark; it is
  the froxel mist's cascade lookup under a 12 cm plate. Unmeasured beyond
  that. [Building; mist]
- **THE NEW ROOF PIECES' LIGHT IS AN APPROXIMATION, ON PURPOSE**
  (2026-12-06). A hip's and a valley's GI parts are conservative strips,
  four per triangle, so they hold **25% more wood** than the plate and
  stand up to rise / 4 proud of it (above the roof outside a hip, in the
  attic under a valley) -- the price of no hole, which `--build-test` 33d
  asserts. A gable's strips are cut at their middle and leave a sliver of
  h / 16 under its top edge, covered by the roof plate on that edge; a
  gable standing ALONE, with no roof on it, leaks through that sliver. A
  cap's and a corner's thin rims and a cap's chevron ends are not faces of
  the lightmap and take the nearest one's light. More strips (kMaxParts is
  8) or a sheared part are the levers. [Building; ADR-012]
- **THATCH: what is left** (rebuilt 2026-12-22, engine/build/thatch.cpp).
  A piece's straw is one mesh per TYPE, so every 2 x 2 has the same lumps;
  the weathering is the world's, which hides it in stills. Two pitches meeting
  (a mansard's kink) are treated as one slope going on, with a small gap or
  overlap in the straw at the bend. The GHOST always shows the piece as it
  would stand alone: its eave and verges go when it is placed. The eave and
  verge straw is drawn only: it hangs ~0.2 m below a doorway's head, and
  nothing collides with it. [Building]
- **THE CASTER LIST IS DISTANCE-CULLED AND NOTHING MORE.** Every piece
  within `kDrawDist` (160 m) is drawn into every cascade AND into every
  face of every shadowed local light, where the trees cull per cascade and
  the rocks keep a sun list of their own (boulders 200 m, outcrops 600 m).
  A hut is 24 instances and it does not show; a thousand-piece base pays
  for all of it six times over per light. A per-cascade cull, and a
  per-light one, is the lever if it ever bites. ~~`kMaxDrawn` (16384)
  still truncates in silence~~ **IT IS COUNTED NOW** (2026-12-05): the
  shot report's `build draw:` line gives the instances, the frustum's
  share, the casters out of it and how many were IN RANGE WITH NO ROOM,
  and `--build-test` 29 drives the real renderer past a small cap to
  prove the counter fires. It still DROPS them -- what falls off is an
  occluder, so the symptom is sun through a wall -- but it can no longer
  do it without saying so. [Building; ADR-012]
- **A CREATURE CANNOT USE THE STEEP STAIR** (2026-12-05). `wood_stair_2x2x2`
  climbs 2 m over a 2 m run and the navmesh's own ceiling here is
  **26.57 degrees**: `rcFilterLedgeSpans` calls a span a ledge when its
  walkable neighbours' heights span more than one climb, and on a flight
  the two along the slope are one cell up and one cell down, so the rule
  is 2 x (the rise over a 0.5 m cell) <= the 0.5 m climb. The shallow
  stair is 26.57 exactly and paths (`--nav-report` H2, 4.4 m); the steep
  one is an obstacle the mesh routes AROUND, so nothing gets stuck -- it
  simply cannot be climbed by anything but the player, who walks up it
  perfectly well (`--build-test` 32c: 1.96 m of the 2 m climb). Three
  levers, in the order they are worth trying: an OFF-MESH CONNECTION from
  the foot to the head, which is what Detour has them for and what
  `nav_tile.cpp` never fills in (`Locomotion` would have to traverse one);
  an agent that climbs a whole metre, which would let creatures step up a
  metre EVERYWHERE; or a finer cell size, which is the 0.5 m edit lattice
  and four times the nav build cost. [Building; creatures]
- ~~**THE GROUND A ROOM STANDS ON**~~ **MOSTLY DONE, and the diagnosis
  that got there was wrong twice.** A room with no deck in it read **108
  nits against 139 with the lighting not told, 1.3x -- 78% of the daylight
  outside**, where the same room with a plank floor reads 0.00291 and
  10,480x. The obvious reading is "terrain inside a room is lit as open
  meadow", which is TRUE and was not the cause: forcing the terrain's whole
  ambient to zero in the pixel shader changed that 108 nits by nothing at
  all. **It was the SURFACE CACHE counting the ground as sky.** The trace
  tests oriented boxes and terrain is not one, so every ray pointing down
  escaped and counted as open -- and `lm_ray` is cosine-weighted about the
  face's own normal, so an interior wall's hemisphere is half downward.
  Harmless under a deck, which blocks those rays itself; ruinous without
  one, which is what most people build first. The trace now carries ONE
  HORIZONTAL PLANE at the world height under the piece (`LmJob::ground`,
  from the renderer's own field through `set_ground_fn`, so this layer
  still knows nothing about worldgen) and a descending ray that reaches it
  first is blocked. **The floorless room goes 108 -> 0.719 nits, 1.3x ->
  43.8x**, past ADR-012's own 40x bar; the floored hut is UNMOVED at
  10,480x, which is what says the plane only does something where there is
  no deck. A window's room 0.614 -> 0.438 nits and a doorway's 51.2 ->
  40.9, both correct and both still inside their own bounds: a room whose
  floor is not a hole to the sky is darker.
  **Not done**: the residue is 2.3%, which is real light under the walls
  over ground the flat plane does not follow; the ground BOUNCES onto a
  piece and the cache has nowhere to put that, so an outdoor wall's foot
  is now a little too dark (the same missing channel a coloured sky bounce
  wants); and **the floorless room has no standing guard** --
  `BIOMES_LEAK_NOFLOOR=1` measures it by hand and nothing in CI does.
  [Building; ADR-012]
- **AND THE TERRAIN INSIDE A ROOM IS STILL LIT AS OPEN MEADOW**, which the
  above does not touch: the near field owns terrain and knows nothing about
  pieces (decision 4). `--leak-test`'s camera sits at 1.5 m looking nearly
  level, so it sees walls and air and almost no floor, which is why zeroing
  the terrain's ambient moved its reading by nothing -- **the measurement
  that exists cannot see this, and any attempt at it needs a camera pitched
  at the floor first.** A 2D ground-level enclosure map was built for it
  (the same 32 rays, sampled a metre apart round the camera, CPU-filled
  only where pieces are, one buffer and one bilinear fetch in the terrain's
  ambient) and REMOVED: it drove half the frame's ambient to exactly zero
  in `--build-test` 21a-c and made two captures of one camera differ, and
  the cause was not found -- the field order, the descriptor, the upload
  and the barrier all check out. The approach is still the right one; it
  wants a fresh attempt with a probe on the buffer's own contents.
  [Building; ADR-012]
- ~~**A LAMP'S LIGHT DOES NOT BOUNCE**~~ **DONE** (ADR-012 phase 5d). The
  per-face mean carries a RADIANCE beside the share, so a wall passes a
  lamp's light on exactly as it passes the sky's -- the room at 23:00 is
  **149.0x** against 91.3x for the direct hit alone, past ADR-011's probe
  volume at 114x. The lamp's own panel is no longer black between its
  caps either: a texel on an emitter's face cannot see that face, and it
  takes what the wall round it bounces back. [Building; ADR-012 phase 5d]
- ~~**THE BOUNCE'S ALBEDO IS THE PIECE'S DRAWN COLOUR**~~ **DONE**
  (ADR-009 decision 11b, 2026-12-05): it is the MATERIAL's, so the paint
  no longer decides what the timber passes on. **A COLOURED SKY BOUNCE IS
  WHAT IS LEFT, and it is a memory question rather than a data one.** A
  lamp's bounce is tinted -- the texel's `.rgb` is an absolute radiance
  and an albedo can multiply it -- but the `.a` is a SHARE of the hour's
  sky that the pixel shader multiplies the sky's own colour by, and a
  tinted share needs three channels where the atlas has one. The other
  three are the lamps, so it is a SECOND atlas: +128 MB at today's
  12.5 cm texels, or a format both can share (R11G11B10 is out -- a typed
  UAV store to it writes nothing on this machine, ADR-012 phase 0).
  Worth it only if a red wall throwing red daylight is worth 128 MB.
  [Building; ADR-012]
- **A FIRE IN A CAVE DOES NOT KNOW IT IS SHELTERED.** How hard a flame
  gutters -- and since 2026-12-18 how far it LEANS, which swings every
  shadow it throws -- is the wind at it, and that wind is taken down by
  what the player has BUILT (`flame_shelter`: pieces within 5 m along
  three of the four horizontal axes, through the build BVH) and by nothing
  else -- so a campfire 40 m inside a tunnel leans in a gale exactly as one
  in an open meadow does. The same four axes asked of the TERRAIN would
  answer it (the application's physics ray, or a march of the edited
  field), but the physics ray also meets trunks, which would call a wood a
  room; it wants terrain only. Nothing in the game lights a fire
  underground yet except the player's own torch, which is carried.
  [Lighting; ADR-005]
- **`--wildlife-test` W13's splat check is flaky**, on the committed build
  as well (2 runs in 3 red on 2026-12-19): two splat-free stills of one
  scene differ by 1,500-2,600 pixels a quarter darker, run to run, against
  a bar of twice that plus 600, and the splats are worth 1,800-4,700. The
  stills already pin the wind, the ground cover and the shadow filter;
  what still moves between them was not found. [Creatures; ADR-018]
- **The goat's other targets are still on sight.** It is territorial
  toward the PLAYER only (goat.lua's PROVOKE_M); mimics and foreign
  creatures it still charges from as far as it sees them. Nothing is drawn
  in the hand for the hunting knife (as for every tool), and a sneak attack
  says so on the HUD only. [Creatures; ADR-017]
- **ONLY FOUR FLAMES WANDER, and they share twelve faces a frame**
  (`kMovingFlames`, `kFlameFacesPerFrame` in renderer.cpp). The fifth fire
  in importance keeps a fixed light and shadow, and with three or four
  wandering their shadows update at 15-20 Hz, each light holding still
  between its redraws. Played with one campfire and the torch, not with a
  camp of them; if a camp's shadows read as stepping in time, the budget
  is the dial. [Lighting]
- **A FLICKERING LIGHT'S BOUNCE THROUGH THE CACHE IS STEADY**, and only
  that share of it. A candle's direct light flickers, and so does
  `local_fill_irradiance`'s 20% wrapped bounce, which reads the light's
  live intensity and is at full strength indoors -- so most of what a
  flame puts into a room moves with it. The surface cache's share (+13%
  of the candle's room) does not: it is baked into a piece's per-face
  mean beside an emissive lamp's radiance, in the same three channels,
  so the pixel shader cannot tell the two apart and cannot scale one
  live. That is the cache being purely a function of the GEOMETRY,
  which is what lets its schedule be a dirty queue with nothing
  temporal in it, so the fix is not to make the bake follow the clock:
  it is a channel of its own for lights that flicker, which is the same
  second atlas a coloured sky bounce wants (above). Nobody has looked
  at whether a fifth of the indirect standing still is visible beside
  four fifths that do not. [Building; ADR-012]
- ~~**`occludes_light` has no row**~~ **DONE** (ADR-012 phase 4,
  2026-12-05): `wood_window_1x2` is a wall module with a hole, and a room
  with one reads 211x a sealed room and 1% of a doorway. **The frame
  occludes**: a piece with an opening contributes four boxes to the GI
  (two jambs, a sill and a lintel), which is ADR-011 decision 3's
  `shape.parts` where it is cheapest -- the GI alone, with the mesh, the
  hull and the lightmap tile all still one. `occludes_light` goes back to
  being what a GLAZED pane and a railing use. [Building; ADR-012 phase 4]
- **A WINDOW IS UNGLAZED, AND HAS NO REVEAL.** The hole is a discard on
  the two big faces, so nothing is drawn in the 12 cm between them: the
  opening's rim shows the wall's thickness only where the geometry
  already had an edge. At 0.12 m there is little to see, and a glazed
  pane -- a second piece of `glass`, drawn and still ignored by the GI --
  is a row rather than a feature. [Building; ADR-012 phase 4]
- ~~**The trace is the O(n) box loop, not a TLAS**~~ **DONE: a software
  BVH** (ADR-012 phase 2, 2026-12-05; `engine/build/build_bvh.{h,cpp}`).
  Every GI box in the world is in one binned-SAH tree, rebuilt whole when
  the piece map's generation moves, traversed by the bake (`cs_lm_trace`)
  and by the CPU's own casts alike. The 512-box per-piece gather is gone:
  on a 4,000-piece build it had been capping **15,984 traces out of
  16,000**, so most of a real build was lit against a truncated room.
  Measured in CLAUDE.md's Building section. [Building; ADR-012 phase 2]
- **THE BVH IS NOT ORDERED, AND THE ORDERED VARIANT WAS NOT MEASURED**
  (2026-12-05). A textbook traversal keeps a small stack and visits the
  nearer child first, so its `t` bound shrinks sooner; this one is
  STACKLESS, threaded with escape indices, because CLAUDE.md forbids the
  stack -- "never index a shader's local array by a value known only at
  run time", and FXC puts such an array in `dcl_indexableTemp`, which on
  this GPU is scratch memory. The alternative is a stack in groupshared,
  64 lanes deep, in a kernel that already holds three groupshared arrays.
  The stackless tree was built, measured and shipped; **the stacked one
  was never built**, so what the ordering would be worth here is a
  guess, not a number. The published figure for incoherent rays is
  1.2-1.5x. [Building; ADR-012 phase 2]
- **A FULL REBUILD IS 2.5 ms AT 10,240 BOXES** (2026-12-05). There is no
  refit: a piece placed or taken away rebuilds the whole tree, once on the
  frame `build_world_changed` drains. 4,000 boxes is 0.90 ms and 10,240 is
  2.54 ms (worst 2.72), so on a base that size a single placement is a
  2.5 ms hitch -- under a 60 Hz frame beside the scene's own 4.6, and far
  under the 2.2 s the ten thousand placements themselves cost. Past that a
  refit of the changed subtree, or two trees (a static one and a small
  recent one), is the next lever; neither is worth building until a base
  is big enough to feel this. [Building; ADR-012 phase 2]
- **THE CPU'S ESCAPE TAKES THE FIRST BOX THAT MOVES; THE SHADER SUMS THEM
  ALL.** `BuildField::escape` applies the escape of the first box holding
  the point and starts the pass again (up to BG_ESCAPE_PASSES), where
  `lm_escape` in the shader adds every box's escape at once. They were
  already different before the BVH and the BVH did not change either, so
  this is a note and not a regression: it only shows where a point is
  inside two pieces at once, and the CPU's points are the camera, a body
  and the test's own probes, which are in air. [Building; ADR-012]
- **`BuildField::settle_` IS NEVER INCREMENTED**, so the camera
  enclosure's "running mean while it is young, exponential after" is
  always `a = 1` -- the accumulation does nothing and `camera_enclosure`
  returns that frame's own twenty-four-turn average. Left exactly as it
  was through the BVH change, because every nits figure in `--leak-test`
  is measured through it. Whether the blend is wanted at all is a
  decision, not a bug report: the 24 turns may already be smooth enough.
  [Building; ADR-012]
- **`--build-test` 21e's "one wall there" READING JITTERS BY 1/32.** It is
  a single point at 32 rays and the ray set's rotation comes from the
  frame counter, so a run that renders one more frame before the probe
  reads 0.500 where another reads 0.531. The assertion is on the ordering
  (crossed < one wall) and does not depend on it, but the printed number
  is not reproducible and should not be quoted as if it were.
  [Building; ADR-012]
- ~~**THE BOUNCE READS THE FIRST BOX A RAY HITS, NOT THE NEAREST**~~
  **FIXED** (ADR-012, 2026-12-04). Phase 1 could stop at the first box a
  ray met, because all it asked was whether the ray got out, and phase 3
  kept that wherever nothing within reach emits. Phase 5 then hung the
  BOUNCE off whatever that first box happened to be -- and "first" is the
  order `boxes_near` returns them in, not the order the ray meets them,
  so a wall picked up its neighbour's light or the light of something
  behind it depending on how the piece list was arranged. With an emitter
  in reach the loop ran to the end and found the nearest, so the two
  cases did not agree with each other either. The early-out is gone and
  cost nothing: a batch is +1.28 ms where it was +1.71.
  [Building; ADR-012 phase 5]
- ~~**A PLACE-AND-REMOVE DOES NOT PUT THE CACHE BACK**~~ **WITHDRAWN: it
  was the weather.** The 140,267 pixels this entry was written around
  came from an `--emitter-cycle` whose hand-written `--cam` put the
  camera OUTSIDE the building, looking at a sunset over the sea -- clouds
  and waves advancing between captures, deterministic run to run, which
  is why the number survived five code changes unaltered and read as a
  finding. From the snapshot's own camera with the exposure pinned, a
  load-built cache and a retrace from scratch are bit-identical and the
  cycle comes back clean. **A count that does not move when the code does
  is not measuring the code**; `--emitter-cycle` should be pointed at a
  view with no sky in it. [Building; ADR-012]
- ~~**A LOCAL LIGHT'S BOUNCE IS STILL `local_fill_irradiance`**~~ **DONE
  for a STATIC one** (2026-12-05): its irradiance goes analytically into
  the per-face mean, so the walls round a campfire pass its light on and
  the fill no longer has to pretend. **What is left is anything that
  MOVES** -- the carried torch, a creature with a lantern, a dropped
  burning brand -- which can never be in a cache keyed on geometry, and
  keeps the fill's wrapped 20%. A moving light's indirect is therefore a
  different quality from a standing one's, which nobody has looked at
  side by side. [Building; ADR-012; Local lights]
- **A texel is traced once and never refreshed**, so the queue is the only
  thing keeping the cache true. `build_changed` feeds it, as it feeds the
  navmesh and the grass -- but a piece that moved without going through
  place/remove/damage would be invisible to it. **And a piece whose
  neighbour changed more than kBgReach away is no longer hypothetical**:
  since phase 5 a texel's value depends on what its neighbours can see as
  well as on its own rays, so the dependency cone is kBouncePasses rings
  of kBgReach (56 m) where `invalidate_box` dirties one (14 m). A piece
  14-28 m from a change can hold a stale BOUNCE. It was looked for and
  did not show -- the hut goes to the histogram floor with kBgReach cut
  to 2.5 m, where the restart ring is smaller than the room -- because
  the second bounce is albedo squared, about 9%. Widening the ring is the
  fix, and it costs re-traced pieces on every click.
  [Building; ADR-012 phase 1]
- **The atlas is a fixed 128 MB whether one shed or ten thousand pieces
  are built**, allocated at startup beside the piece table. It holds 12,091 of
  the costliest tile in the table, which clears the 10,000 pieces the
  design is written round, and a piece past that is counted rather than
  given a stranger's texels -- but nothing GROWS it, so a build bigger
  than the atlas simply has pieces with no cache. Growing it means
  reallocating and re-filling, which phase 1's update schedule has to own
  anyway. [Building; ADR-012 phase 0]
- **The packer wastes 44% of the atlas on the shipping table**, almost all
  of it the one-texel separation paid by faces thinner than a texel -- a
  2 x 2 wall's four edges are 8 x 1 each, and a beam's tile is 29% used.
  A thin face could share a strip with its three siblings instead of
  getting a rect of its own. The density HAS gone finer -- 12.5 cm on a
  4096 atlas since phase 5b, 128 MB -- so the waste is now 96 MB rather
  than 24, and this is the first thing to do if the atlas ever has to
  hold more. [Building; ADR-012 phase 0]
- **THE BUILDING'S FIELD REACHES 32 m FROM THE CAMERA AND STOPS.** It is
  64 x 32 x 64 cells of 1 m, and `BuildField::kGather` carries only the
  48 pieces within 20 m, so a base further off than that is lit as though
  it were not there -- a room seen through its door from 25 m away is as
  bright as the meadow, and dims as you walk up. Nothing has been seen to
  pop yet (a room that far off is a few pixels), and the fix when it is
  is a second, coarser field rather than a bigger one.
  [Building; ADR-004 L6]
- **A 1 m field blurs a room's edges by about half a metre.** The normal
  bias keeps a wall's own face honest, but the sealed hut still keeps
  7.7% of the open room against the 5% floor it is allowed, and a 2 m
  closet would keep more. Finer cells are the answer and cost memory
  rather than time (the fill is ~0.19 ms); nobody has needed them yet.
  [Building; ADR-004 L6]
- **A hut's inside is lit by its own four walls, a lamp if one is in
  it, and nothing else.** A room reads as a dim room (`--leak-test`:
  sealed, 27 nits against 458 with the lighting not told) and one
  `mushroom_lamp` takes it from the display's floor to 0.115 nits at
  night, 114x (ADR-010 phase 6). Two levers are still missing: **a piece
  has no window**, so the only way light gets in is a doorway or a gap;
  and **the walls' own bounce is the terrain's, scaled**, rather than
  the piece's colour -- a ray that ends on a lamp comes back carrying
  its radiance, and a ray that ends on a lit wall comes back carrying
  nothing at all, so a lamp's light is never passed on round the room.
  That is ADR-010 open question 3 and it wants a piece MATERIAL
  (ADR-009 decision 11b), which does not exist. [Building; ADR-004 L6;
  ADR-010]
- **An emissive piece wears the shape it was given.** Its glow is a
  lattice of caps laid on the model's own x/y, which is right for a
  WALL -- the only kind `mushroom_lamp` could be and land on the build
  lattice -- and would be laid across the wrong two axes on a floor or
  a beam. A lamp of its own shape is furniture's business (ADR-010
  phase 7). The emission is also the whole BOX's, so a lamp lights
  equally out of its back; with a 12 cm panel against a wall nothing
  can see that, and a free-standing lamp would show it.
  [Building; ADR-010 decision 7]
- **The build layer's passes are UNDER-OCCUPIED, and three
  optimisations were judged against the wrong reason for it.** Both
  fills and the emissive pass cost about the same however few cells they
  are given, which was written down three times as a FIXED per-pass
  charge -- the dispatch, the box filter, the writes. It is not: A2
  measured the fine fill at a constant box with the cell shrunk, so
  every cell added does the same work, and it goes 0.326 ms at 3,072
  cells, 0.405 at 24,576, 0.865 at 82,944 and 1.681 at 196,608 -- nearly
  flat to the shipping size and then linear at 7.2 ns a cell. 3,072
  cells is 48 thread groups and each thread walks up to 128 boxes out of
  a constant buffer serially; there are not enough waves to hide that
  loop, so the pass spends most of its time waiting. With nothing built
  there is no dispatch at all (0.001 ms), so it is not dispatch
  overhead. **What that costs today**: about 0.27 ms of the fine fill
  and a similar share of the emissive pass is the machine idling, and
  the three interleaves that "bought nothing" (alternate cells,
  alternate thread groups twice) each halved the groups of a pass that
  was already starved -- correct observations, wrong explanation, and
  none of them a reason the work is free. What to attack is the
  occupancy: fewer, fatter passes, or the occluders folded into a pass
  that already fills the machine. [Building; ADR-010 A2]
- **A distance transform over the near field's occupancy is BUILT AND OFF**
  (`BIOMES_NF_DIST=<first jump>`, `BIOMES_NF_DIST_SLAB`,
  `BIOMES_NF_DIST_ALWAYS`, `BIOMES_NF_SPHERE`; ADR-010 A3). A jump flood
  over the toroidal volume, 10 MB and nine dispatches, allocated only when
  asked: 0.462 ms for the whole volume at 7 steps, and it only has to run
  on a frame that FILLED BLOCKS -- 3.6% of frames at a walk -- so 0.017 ms
  a frame amortised. It is kept because it is what cone tracing (ADR-010
  part D) would need and because the measurement has to be reproducible,
  and it is off because **sphere tracing the march with it is 19% SLOWER**
  (0.086 -> 0.102 ms) for the same picture: the march already strides 2 m
  through empty 4 m cells. Nothing reads the field. What would make it
  worth switching on is cones per octahedral bin, which is a quality
  argument and not a cost one. [Lighting; ADR-010 A3; ADR-011 phase D]
- **The near field can trace the player's pieces and nothing reads the
  answer** (`BIOMES_NF_PIECES=<gate radius m>`; ADR-011 phase 1, measured
  and off). The boxes go into `nf_march` analytically and the cover gate
  widens to them: at the widest sensible gate 1,340 live probes become
  5,138 and the live trace goes 0.103 -> 0.175 ms, of which the box tests
  are 0.005 and the new probes 0.067. Against ~0.9 ms of build-field
  fills to delete that is a GO. **It is off because a second gate has not
  been built**: `hfgi_sample` only consults the near field where a point
  is under the terrain's top surface, so a wall inside a hut never asks
  it and the picture is bit-identical today. A building has no analogue
  of `nf_depth`, and deciding the blend is ADR-011 phases 3 and 4.
  **Phase 2 built that gate** (the enclosure, as predicted) and piece hits
  that return radiance off an exact face normal: the bounce is worth +8%
  of a room (337 -> 364 nits). **It also showed the 2 m probe lattice
  cannot light a 4 m room** -- the near field alone reaches 73.6% of the
  untold room where the build field's 0.5 m lattice reaches 5.9%, 1.4x
  against 17x -- so the fine cascade is the mechanism rather than an
  optimisation, and phase 2's own guard waits on phase 3.
  **Phase 3 built the 0.5 m analytic cascade** and with it the near field
  seals a room BETTER than the build field: 43.9x against 17.0x, and a
  doorway worth 6.4x the sealed room against 2.3x. Three things are left
  before phase 4 can delete the build field. **The enclosure's 5% FLOOR is
  a design call the near field does not apply** -- it reads 2.3% of the
  untold room where ADR-010 chose 5% on the grounds that a timber shell is
  boards with gaps. **The cascade's gate (3 m, `BIOMES_NF_CAS`) is
  unmeasured in the one place it decides anything**: every surface
  `--leak-test` meters is within a metre of a piece, so 1 m and 3 m read
  the same 10.4 nits, and what the radius really sets is the middle of a
  room wider than twice it, where a gated-off probe hands the reader back
  to the 2 m level. **And a still's running mean is what bounds the
  cascade's `--shake` number**: a capture restarts the count and averages
  a handful of 32-ray turns where play blends at 0.988, so the still reads
  0.592 mean |dLuma| against the shipping picture's 0.477 while forcing
  that keep to 0.99 reads 0.260. Letting a probe that already holds a
  converged answer skip the ramp is a change the 2 m level shares and was
  not made here.
  **The noise regression is FIXED and the cause was not the probes**
  (2026-12-03): it was `camera_enclosure`, 32 rays at ONE point on the
  CPU, whose 1/32 quantisation multiplies the haze and the mist over the
  whole frame. Averaged over 24 rotations of its ray set, the hut
  snapshot reads **0.198** mean |dLuma| a frame against phase 4's 1.357
  and the build field's own 0.477, with the `--no-build-gi` control at
  0.085 -- so a built scene is quieter than it ever was. The entries
  below are kept for what they ruled out. What is still open is small
  and named in the ADR: the count is SWEPT and not reasoned (the series
  is not monotonic in it and a golden step is worse, so something
  resonates and nobody knows what), and the remaining 0.198 against the
  control's 0.085 is the probes themselves, where it always was.
  **Phase 4 deleted the build field** -- both volumes, all six payloads,
  the fill and emissive passes, the per-pixel reader and eighteen heap
  slots -- and the near field lights a building on its own. Three things
  are open after it. **The probes' noise now reaches the picture
  undiluted**, where ADR-010's scalar multiplied it by 0.05. **The first
  of the two levers is spent and it was not one**: the 2 m probes' rays
  are an R2 sequence over updates since 2026-12-03 (the ADR's section),
  and three runs of each, round robin, put it at 2.810 against the hash's
  2.826 on the hut, 0.830 against 0.846 in a torch-lit tunnel and a dead
  heat on a sunlit shaft -- correct, free, never worse, and nowhere near
  what this needs. **And the number itself was half an artefact**:
  `--shake` renders a STILL, which takes the plain mean of its own turns
  where play blends at a fixed keep, so `BIOMES_NF_PLAY=60 --shake 300`
  reads **1.356** on the same camera against the still's 2.826 (the
  `--no-build-gi` control 0.085 either way). So the regression a player
  meets is about half of what phase 4 recorded, and 16x the control
  rather than 33x. **The cascade's own estimate was the second lever and it is not
  one either.** It is two thirds of the change (1.357 lit, 0.519 with the
  cascade off, 0.085 not lit), and sixteen times its memory
  (`BIOMES_NF_CAS_MEM`, a dial now, default unchanged) buys 2% and
  asymptotes at 1.316 -- so it is not a blend chasing a noisy sample. Also
  ruled out: the fine rays' jitter, the cloud shadow, the wind, and the
  bounce through the pieces (albedo 0 is WORSE, 2.891 against 1.747, so
  the bounce damps it). **What it actually is remains open, and the shape
  of it is the clue**: two consecutive frames differ over the whole face
  of every piece, tracing the planks and studs rather than speckling at
  the 0.5 m probe pitch; the frame's mean luma oscillates instead of
  drifting; the waveform keeps its shape at every albedo and only scales,
  so it is DETERMINISTIC; TAA halves it (3.422 to 1.778); and it grows
  with the run (1.357 at 300 warm-up frames, 2.198 at 3000). That points
  at a per-frame CADENCE -- the live list's stride, the heightfield GI's
  60-frame rebuild, the round robin -- rather than at an estimator, and
  it wants its own look. And **the still's ramp** is now a measurement
  problem as much as a rendering one: a figure that doubles with the
  capture's schedule should be quoted in both. The floor, the emission, AO and both
  gate radii were ruled out by measurement earlier.
  **The floor went to 0 on 2026-12-03** (the ADR's own section), which opens the meter
  ~1.7 stops in a sealed room and takes `--shake` there from 2.499 to
  2.828 -- the same one case, with the pixels over 20 levels unmoved at
  0.0081%. **What the floor leaves open is a piece's own TRANSMISSION.**
  The argument for 5% was never wrong, only misplaced: a timber shell is
  boards with gaps, so until a row carries its own leak (decision 2's
  `occludes_light` machinery, a number rather than a bit) a sealed timber
  shed is darker here than it physically should be -- where one global
  constant had a stone cellar paying for the planks.
  [Lighting; ADR-011 phases 1 to 4]
- **An escaping probe ray carries GENERIC SKY, not what it met through
  the door** (ADR-010 decision 3a, inherited by ADR-011). The other half
  of that decision -- depth moments, to stop a reader on one side of a
  12 cm wall interpolating a cell on the other -- **is answered and wants
  no moments**: the volume it was proposed for is deleted, and the near
  field marches line of sight per voxel instead (`cs_nf_vis`, 27 bits a
  voxel), so a probe a wall away contributes nothing rather than being
  interpolated down. What is left is the escape: a ray that leaves the
  volume takes the heightfield's sky and bounce FOR ITS OWN DIRECTION,
  which is most of what was wanted, but not what lies along that
  direction through the opening. It would show through a window onto
  something unusual. [Building; ADR-010 decision 3a]
- **A local light past the 72nd still lights through a wall**, its
  bounce fill with it, and nothing attenuates it (ADR-010 decision 8c,
  deferred). The budget went 24 -> 72 with the atlas's new tile sizes, so
  in any house a player builds every lamp holds a slot and is correctly
  shadowed; this is a stress case now, not a gameplay one. It is deferred
  rather than done because nothing in the frame attenuates a light by
  geometry it is not shadowed against. The attenuation this entry used to
  propose -- scaling by the build field's scalar at the light against the
  receiver's -- went with that field, and it could not have done the job
  anyway: it fixes indoor against outdoor exactly and does nothing for two
  rooms of one house, which both read the same. The probes carry direction
  now and would have to be asked, which is a reader a light does not have.
  Raising the
  budget further is not the answer either -- a shadowed light costs about
  0.012 ms in a dense scene, measured, so the budget is a scene's worth and
  not the light list's. [Lighting; ADR-010 decision 8c]
- **Hardware ray tracing for the build layer is written and not built**
  (ADR-010 decision 6 phase 5; ADR-011 decision 10 keeps it cancelled and
  puts a number against it), and three measurements say it should not be
  yet: the mesh and the box give the SAME answer (`--build-test` 23,
  mean 0.0004 of the share open against one ray's 0.0312), the layer's
  cost is a fixed per-pass charge rather than ray work (phase 4), and
  `rt-last` was removed for ~1.2 ms and 300-600 MB of BLAS upkeep. What
  flips it is automatic now: section 22 going red (a piece gains a hole or
  stops being convex) or section 23 going red, and the cost argument flips
  with FURNITURE -- section 23 traced 60 triangles where a furnished room
  is hundreds a piece. Not started: the BLAS per piece type from
  `hull_triangles`, the bubble TLAS, the DXC path and the hardware gate.
  [Building; ADR-010 decision 6]
- **The AIR's enclosure samples a CAP, not a sphere.** Phase 4 took the
  per-surface scalar away -- every surface in a room reads the probes'
  own spherical harmonic now, which has a direction -- and what survives
  is `camera_enclosure`, the CPU's single evaluation at the eye that
  scales the haze and the mist. Normal-independence is right for air,
  which has no normal; the RAY SET is the gap. It is an equal-area spiral
  from 19 degrees below the horizon to the zenith, chosen when a doorway
  was the only opening anyone could build, so a room lit from BELOW --
  a hatch, a stair well, a lit floor one storey down -- is not sampled at
  all. A full sphere costs the same 32 rays. [Building; ADR-010
  decision 3]
- **THE OCCLUDER TAG DISAGREES WITH TODAY'S BEHAVIOUR ON THE POST AND THE
  BEAM, and nothing has decided which is right** (ADR-011 phase 0,
  decision 1). The tag is derived -- the largest of a piece's GI box faces
  against two cells of the fine cascade's 0.5 m pitch, 0.50 m2 -- and
  `wood_post_2` and `wood_beam_2` measure **0.400 m2**, so the rule leaves
  them out of the field where every piece is traced today. It is 80% of
  the line, which is exactly the discontinuity decision 1 says to measure
  once rather than discover: a portal frame of two posts and a beam
  currently casts indirect shadow and would stop when a consumer first
  reads the tag. The rule's own argument is on its side -- a 0.2 m post is
  smaller than the pitch in two dimensions, so the field cannot carry its
  shadow however exactly the ray was traced, and the cascades, GTAO and
  the contact shadow all still see it. Nothing reads the tag, so nothing
  has broken; what is owed is the DECISION, and a measurement of a room
  with a post-and-beam frame in it taken both ways. [Building; ADR-011
  decision 1]
- **`occludes_light` has no row that sets it**, so the bit that makes a
  window a hole is built, loaded, reported and unexercised in the shipping
  table -- there is no window, no railing, no grate and no open frame to
  put it on. That is phase 5's `shape.parts` and the piece rows beside it.
  Until then a sealed timber shed is the darkest thing a player can build
  (8.68 nits by day against 457 outside) with no opening but a missing
  module, which is also the honest cost the enclosure floor's removal
  recorded. [Building; ADR-011 decisions 2 and 3]
- **SCREEN-SPACE BOUNCE INDOORS IS MEASURED AND NOT ADOPTED** (ADR-011
  part C, 2026-12-03). With nothing emissive it buys nothing: a sealed hut
  8.682 -> 8.694 nits and a doorway 62.36 -> 62.42, three pairs round
  robin and the runs do not overlap. Beside an emissive piece it looks
  right -- a cool bleed that falls off smoothly, +17 luma and 3 units less
  warm 5 px from the lamp panel, half of it by 30 px, gone by ~160 -- but
  it is **the same path twice**: the probes already model a lamp exactly
  (decision 5), and at 23:00 the room goes 0.112 -> 0.195 nits, +74% on
  top of a bounce already there. It also lights a room whose lamp is NOT
  told from 0.00159 to 0.00897 nits, which breaks `--leak-test`'s own
  control. +0.22 ms at 1280 x 720 standing in the room. ADR-010 decision
  2's rejection stands; the "small additive colour-bleed term" ADR-011's
  alternatives keep alive would first need an energy split that nothing
  proposes. [Lighting; ADR-011 part C]
- **A 4 m hut with ONE course of wall and a roof on it has no navmesh
  inside it at all**, so nothing can walk in however wide the door --
  measured in `--nav-report` H, where the same hut with TWO courses and
  the roof above them works. It is not the wiring: 2 m of wall less the
  roof plate's own vertical drop and the floor's thickness is 1.83 m of
  headroom against an agent 1.8 m tall, which Recast quantises up to its
  0.25 m cell (2.0 m), and what is left of a 4 m room once the agent's
  radius is eroded off it is at `rcBuildRegions`' minimum region area.
  Either lever moves it -- a finer `kCh`, a smaller minimum region, or
  simply a lower roof pitch -- and all three change every tile in the
  world, so none has been pulled on a hut nobody has built yet.
  [Building; ADR-007]
- **Grass is bared by a 0.5 m COLUMN, which is all that is left of this
  one.** The piece's own footprint decides now rather than its world box
  (ADR-010 decision 1, phase 3: a 2 m wall at 45 degrees bared 16 columns
  with the meadow cleared 1.06 m off its line, and bares 10 hugging it),
  but the mask is still a grid of columns, so a 12 cm panel clears the
  0.25 m2 column it stands in and a piece at an angle has a staircase
  edge. The quantisation is the foliage bake's and would have to move
  with it. [Building; Ground cover]
- ~~**A placed piece takes no damage**~~ **DONE** (ADR-009 phase 4,
  decision 12, 2026-12-05): a falling tree, the player's axe and a
  creature's blow all hurt a piece, all in the axe's own currency, and a
  piece they take down returns its full cost to the ground through one
  door. **What is left is a REASON**: a mimic breaks a door only because
  the player is behind it and reach does not know about walls -- nothing
  in any script makes a creature attack a base it cannot see anyone in,
  and nothing picks the weakest wall. That is behaviour (ADR-007's Lua),
  not damage. [Building]
- **THE ATLAS IS A FIXED 128 MB** whether one shed or ten thousand pieces
  are built (12.5 cm texels on a 4096 atlas since ADR-012 phase 5b; this
  entry said 32 MB until 2026-12-05, from before the density changed).
  [Building; ADR-012 phase 0]
- **`--build-test`'s run of six walls (section 9) fails about one run in
  five**, and only that section: "collinear to 3.762 m, 4 of 6 ON THE
  LEVEL", where a good run is 0 mm and 6 of 6. Seen once in roughly a
  dozen runs while building phase 3 and not chased. The run is aimed a
  little further along a line each time and the target comes off a ray,
  so the suspect is what the ray meets on a frame where the terrain or a
  prop has not finished streaming -- which would make it the same class
  of fault as `--fell`'s old flakiness, fixed there by starting each
  phase from the same stand-off rather than from wherever the last one
  left off. [Building]
- **A wall run cannot close a loop, and two parts built apart do not
  share a frame.** Target-first placement makes every piece exact in its
  PARENT's frame, which is enough for runs and planes; what it cannot do
  is notice that the fourth wall of a square should meet the first, or
  line up a hut raised on one side of a clearing with one raised on the
  other. That is what a per-structure frame is still for (ADR-009
  decision 9b, B), and it wants a `frame_id` on `Placed` -- a save
  migration if it is added after people have built. [Building; ADR-009]
- **The piece's rotation is one axis.** The wheel turns about the world
  vertical, which is what a wall, a floor, a post and a beam want; a roof
  cannot be pitched or rolled, and a piece cannot be laid on its side.
  [Building]
- **A creature's sight is blocked only by trunks within 40 m of the
  PLAYER.** Trunk, stump and log colliders are streamed round the player
  (`TreeFelling::stream`), so the far half of a 45 m sight line runs
  through a wood that has no colliders in it at all and a creature sees
  through it. The terrain does block at any range (mesh shapes stream
  further), and a creature only matters when it is near, so this has
  never been seen in play -- but it is why a creature at the edge of its
  own view range sees better than it should. [Creatures]
- **The ghost is one blended layer and does not sort against itself.**
  Front faces only, which is exact for a convex piece and is all there
  is today; a future L-shape or arch would show its far side through
  its near one. It also writes depth, so the post chain's AO and
  contact shadows treat a thing that is not there yet as an occluder --
  a faint darkening round its silhouette, which the old opaque ghost
  had too. [Building]
- **NOTHING LIMITS HOW TALL OR HOW FAR OUT A STRUCTURE GOES**, and the
  decision is deliberately NOT taken yet: it depends on materials that
  do not exist (stone on a wood frame is a different question from
  stone on stone), and on how much realism the game wants, and both are
  better answered once building has been played. Support is "touch the
  ground, or touch a placed piece" and it does not propagate, so a
  tower of a hundred walls stands on one and a cantilever forty metres
  out stands on nothing. What is SOLID, so the decision can be taken
  later without archaeology:
  - **The graph is recorded and now records the truth.**
    `Placed::contacts` is every piece a piece was placed against, and
    `Placed::grounded` whether it touches the real, EDITED ground.
    `support` is reserved and unused. Contacts are rebuilt
    geometrically on load (cheap, so they are not in the file);
    `grounded` is in the file, because only `Placement` can work it
    out. **`grounded` was a hard-coded false until 2026-11-30** -- the
    only setter was the loader, so every save ever written recorded
    every piece as ungrounded, which is worse than not recording it:
    the saves would have been WRONG when the rule first read them.
  - **There is exactly ONE place to hook a recompute.** `place`,
    `remove` and `damage` are the only writers, each already dirties
    its 8 m cells and bumps a generation.
  - **A piece has no MATERIAL.** ADR-009 decision 1b's own example JSON
    shows `"material": "wood"`; the loader has never read it and
    pieces.json has never carried it. A rule like "stone may not stand
    on a wood frame" needs that field first, and it is one line in
    `PieceDef` and one in the loader.
  - **The graph has no EDGE LENGTH.** Valheim's rule falls with
    distance along the connection graph, far faster horizontally than
    vertically, which is what caps a span without a ground contact --
    the starting point the player named. `contacts` is a bare id list,
    so the distance and the direction of each join would have to be
    derived from the two pieces' poses (available) or recorded.
  - **GROUND CONTACT GOES STALE and nothing notices.** The terrain is
    editable and a structure is never told about a dig (phase 3), so
    digging out from under a wall leaves it `grounded`. The trees and
    rocks already solve this shape of problem (`settle_on_ground`,
    `settle_rocks`, driven by the edit store's generation); a
    structural rule would want the same hook.
  - **A save written before the rule** is the one genuinely awkward
    part: an existing tower either stands grandfathered or falls down
    on load, and that is a design choice, not an implementation one.
  [Building; ADR-009 decision 11]
- **A snap can only be reached by POINTING at it.** The crosshair picks
  the join and there is no override, so one you want but cannot get the
  crosshair near -- the far side of a piece, or one of two points a
  centimetre apart on screen from where you stand -- means moving your
  feet. That is the deliberate trade for losing R (ADR-009 decisions 9c
  and 9d); if it bites, the escape is a key that steps to the
  SECOND-nearest join, which is an index into a list the player can see,
  unlike the one R indexed. [Building]
- **The dead centre of a tile is ambiguous and the ghost jumps.** Four
  adjacent places are equally far from a 2x2 piece's middle, so the
  crosshair crossing the centre line swaps the ghost from one quadrant
  to the next, and at the exact diagonal of a corner two placements tie
  on everything and the order of iteration decides. It is inherent in
  "point at the join you want" and the dots show the alternatives; a
  hysteresis on the chosen join would steady it if it reads as
  twitchy. [Building; ADR-009 decision 9d]
- **Snapping will not CHOOSE a join that buries the ghost, even when
  that is what you want.** A piece deliberately sunk into another --
  trim let into a wall, a post through a floor -- has to be placed in
  free mode (Q, or Alt held), because the solver scores those
  placements out. Nothing refuses them; it just will not aim for
  them. [Building; ADR-009 decision 9d]
- **In third person the player's own body sits under the crosshair.**
  The walk camera orbits a pivot straight over the feet with no shoulder
  offset, so aiming down at the ground near the player -- which is most
  of building -- puts the character model over the thing being pointed
  at. The aim itself is correct now (the reach and the ray are in one
  frame, ADR-009 phase 2e), but you still cannot SEE the join you are
  taking without stepping back or zooming in, which is how the aiming
  bug came to be reported as "the model was interfering". An offset
  camera, or fading the body while the hammer is out, would fix
  it. [Building; the player character]
- **The dots ignore depth and still include points behind you.**
  Everything within 2 m of the crosshair is drawn, through walls, so
  standing in a finished room paints the lattice of the far wall over
  the near one. Culling to what the ghost could actually reach, or
  fading them with distance, would thin it. [Building]
- **A piece set down over empty air drops to the ground unless it
  snaps.** With neither the terrain nor a piece under the crosshair the
  ghost sits at arm's length and is pulled to the ground if nothing
  joined it. Since 9d the gesture for carrying a deck out over a drop is
  to point at the DECK rather than past it, which works at any reach;
  pointing past the edge still falls to the grass below unless a join is
  within the snap radius (1 m). [Building]
- **Mixed pitches meet at a kink, silently.** Two roofs of different
  `rise` share a ridge exactly -- both lattices are whole metres in plan
  -- so a 45 degree plate will happily continue a 26.6 degree one and
  the join is exact while the slope is not. Nothing refuses it and
  nothing says so. [Building]
- **A built piece has ONE wood and no scan.** The grain is procedural
  from the model-space position (`build.hlsl`, ADR-009 decision 6c), so
  a wall read from 30 cm is flat colour and a bent normal -- no bark,
  no weathering, no per-material look, and the boards of two abutting
  pieces line up only because both sit on the module. A planks scan
  would mean a new ambientCG set in `scans.json` and the fetch script,
  and the build pipeline binding the scan arrays; the procedural
  pattern has to stay as the fallback for a checkout with no packs.
  [Building]
- **Pieces interpenetrate and nothing hides it.** Decision 9c gave up
  the overlap refusal, so a wall is set 6 cm into the floor it stands on
  and a beam is half buried in the post it crosses. Nothing shows at
  these sizes, and the plan is to shape pieces so it stays that way --
  but no piece has yet been shaped FOR it, and a thicker material will
  make the sink proportionally bigger. [Building]
- **The build menu does not say WHY a tile is grey at a glance.** A tile
  short of materials shows its cost in red; one short of a workbench
  shows it in green and is merely dim, and the two read alike until the
  footer is read. With one station and one material it has not bitten.
  [Building]
- **A structure is never cleaned up**: cells far from the player drop
  their bodies but the pieces are kept for ever, and nothing limits how
  much may be built. [Building]
- **No transmog screen, and headgear knows one way with hair** (tucked). Both are
  planned in ADR-033 decision 10; the engine half of transmog is built.
- **Clothes do not move on their own.** A skirt is skinned to the thighs and a
  hood to the head and shoulders; nothing swings or settles, and there is no cape.
  The neck has no slot (ADR-033 phase 6). A foot wrap's windings are soft, and boots make the footsteps bare feet do. Creatures and the hermit wear nothing. The
  first time a combination is put on is a hitch of ~120 ms, most of it the
  hair's surface. There are no levels of detail (30-45k triangles a tunic, 21-36k a pair of boots or wraps). There are
  no feathers. Armour applies to creature blows
  only (a falling tree's per-frame blow is left alone on purpose). The
  tanning rack is drawn plainly, and a station's panel is the inventory's
  crafting column, not a UI of its own. [Survival; Building; Recipes,
  crafting and the journal]
- **Crafting is instant**: no progress bar, no partial work. [Recipes,
  crafting and the journal]
- **Bleeding and burning (docs/adr-034, decisions 12 and 13)**: played, the numbers still
  first guesses. There is no bandage, fire does not spread, and no creature keeps
  away from a flame it is not wearing. A burning body's light has no shadow, and its
  skin does not char. In first person the player's own flames are not drawn.
- Damage types: every number is still a first guess.
  Frost, lightning, chill and poison are an outline there and not built;
  nothing but the goat strikes with anything but blunt, so leather's slash is
  never used. A spear that GRAZES a trunk or a rock and skids off loses
  nothing. Mending a
  thing that costs two of its material costs as much as a new one. A worn
  tool looks as it did when new, in the hand and in its icon. Nothing says
  on the HUD that a garment is going but the message at 20%.
- **Debris stamps nothing and shades no grass**: it is left out of the
  trample map and the navmesh on purpose (a rebuild for something that
  lives five seconds), so a crown lies ON the sward rather than in it.
  [Felling; Ground cover]
- **Every piece of every felled tree keeps a body for ever.** Logs always
  did; breaking one up makes four of them, each a sleeping dynamic body
  and a draw, however far away the player walks. Nothing despawns and
  nothing is pooled. [Felling]
- **A knocked tree still kicks its butt out.** Only a tree the player cuts
  hinges on its stump; one brought down by another is a free body, so the
  look the hinge was built to fix is still there whenever a chain runs.
  A hinge released as soon as it is fought, or a two-axis joint, would do
  it. [Felling]
- **The crown no longer props a falling tree.** Its physics is a trunk-thick
  capsule now, so a tree lies flat instead of coming to rest on its
  branches at about 75 degrees. The clumps do appear the moment that
  capsule's crown band touches anything, so what is missing is the prop,
  not the timing. [Felling]
- **A falling tree hangs up on what it fails to fell, for ever.** A blow
  that is not enough simply stops the faller against the standing trunk's
  static capsule, which is right -- that is what a hung-up tree is -- but
  nothing resolves it: it is not felled, it cannot be pushed on, and
  chopping it is chopping a log that happens to be at forty degrees. A
  real woodcutter's problem with a real answer (a winch, a second cut),
  and none of it exists. [Felling]
- **Debris cannot hit the player.** The crown's clumps are not Pieces and
  are left out of the blow test, so the one part of a falling tree that
  arrives after everything else has stopped is harmless. They weigh ~44 kg
  and would be under the energy floor anyway, which is why it has not been
  worth plumbing. [Felling]
- **Nothing else dynamic can hit the player.** Rocks are static and
  creatures have their own `attack` block, so "a physics object with
  momentum hurts you" reaches exactly as far as felled wood. A rockfall,
  a cart or anything thrown would each need wiring of their own. [Felling]
- **A blow's damage ignores WHERE up the struck trunk it landed.** A
  cantilever fixed in the ground bends by the moment, so the same blow
  near the top is worth far more than one at the base, and a thick trunk
  resists as the cube of its radius where its health is about linear in
  it. The energy is honest about the faller and says nothing about the
  victim's shape. [Felling]
- **A falling trunk passes through its neighbours' crowns**, which carry no
  collision at all -- only trunks do. It meets their trunks, and the
  analytic blow (which does use a crown sphere) is what decides damage, so
  nothing is missed; it is the picture that is thin. [Felling]
- **Nothing exercises the sustained heave.** Everything in the test world
  is under the character's 0.4 m step-up, so the player climbs it rather
  than leaning on it, and the knock does the work. The heave only matters
  against a bole too tall to clamber -- a big oak's is 0.7 m across -- and
  no test stands next to one. [Felling]
- **The player does not rebound off what they bump.** Jolt's character
  hands the log its momentum and stops dead: no stagger, no knockback, no
  cost for charging a three-tonne oak at a sprint. [Felling]
- **The clumps of crown are convex**, so a tangle of branches lands and
  settles like a rolled die rather than sprawling. Twenty faces stop it
  rolling away, which was the complaint; the shape is still wrong.
  [Felling]
- **Nothing but the player can shove a log.** Creatures get Jolt's default
  100 N and no bump of their own, so a boar cannot roll one, and nothing
  pushes a log but the player or a blow from another falling tree.
  [Felling; Creatures]
- **A falling tree hurts trees and nothing else.** Not the player, not a
  creature, not a rock, not another log: the test is against the standing
  trunks only. A tree dropped on a mimic should flatten it. [Felling;
  Creatures]
- **Grass grows through rock footprints and puddles**: the bake is cached
  per 16 m tile and sees neither rocks nor puddles (it does see dig edits
  now). [Rocks; Ground cover; The wet world]
- **Underground walls bounce with one fixed albedo** (0.26, 0.23, 0.20):
  a dug wall in the badlands sends back the same grey-brown as one in a
  meadow. The mesher's per-biome rock material (`terrain_material`) at the
  hit would tint it. [Near field]
- **Emitters are not a kind of light yet.** The plan is that glowing
  things (algae pools, lit particles) are local lights -- dim, unshadowed,
  no visible model -- so they light walls directly and through the probes
  like a torch. Nothing places one, and the local light list (256, sorted
  by importance; 24 shadowed, the rest light through rock) has not been
  sized for many small ones. [Near field; Local lights]
- **`--no-near-field` leaves a sealed space's mist glowing**: the old path
  lights the air near the eye by the camera's sky share, which the
  heightfield cannot see is zero 8 m underground. Only the A/B switch
  takes that path near the camera (the volume always holds the eye).
  [Near field]
- **A light past the 24 shadowed ones lights through rock**, its fill
  with it. The near field's probes leave it out (they would carry it
  through rock), so under cover such a light has no bounce at all.
  [Local lights; Near field]
- **The near field reaches 64 m round the camera and 32 m up and down**:
  past it, the heightfield's old covered branch answers (a search for a
  way out, else black). A mine deeper than 32 m below the eye is fine (the
  volume follows the camera); a tunnel seen from far above is not.
  [Near field]
- **A filled edit is not in the near field the way a dug one is**: its
  1 m points take the edit's value only where the 0.5 m lattice point falls
  on one, so a fill thinner than a metre can be missed. [Near field]
- **A dug pit's floor reads as turf**: the terrain shader picks the
  biome's ground scan by slope, so a flat floor two metres down takes the
  same grass-soil scan as the meadow over it (with no blades). An
  edit-aware material (bare soil where the edits are) would sell a hole.
  [Digging]
- **A dense wood still costs ~5.5 ms of a 4K frame** after the depth
  prepass (12.3 ms against 6.8 without trees; 24.1 before). Good enough for
  now. If it has to come down again, the candidates, measured with
  `--gpu-profile` at seed 0's densest stand (`tools/profile/prof_ab.ps1`),
  roughly in order of payoff for risk -- none built:
  1. **Cascade 0's LOD 0 casters past its 28 m slice on the card path**,
     as its LOD 1 casters already are. Most of cascade 0's 1.3 ms. Their
     shadows reach the near ground only when looking into a low sun, where
     the dapple would turn into the dithered average: judge that view.
  2. **A baked leaf-coverage texture** instead of the procedural leaf cells:
     the test is still ~60% of the prepass (2.5 ms) and of cascade 0's
     casters. A few variants of the smooth coverage field, bilinear and cut
     at 0.5 like a distance field; check near cards at 4K stay sharp and
     the impostor bake still matches.
  3. **Fewer, denser leaf cards per crown**: 15 surviving layers per covered
     pixel where ~5 at 55% already block 98% of the sky. Cuts the prepass,
     the casters and the vertex work together, but it is a tree-mesh change
     (`tree_mesh.cpp`): judge the crowns' look and the canopy map's shade.
  4. **Front-to-back instance order within a level** (sort the visible list
     or the tiles by distance): more of the prepass rejected by early depth.
     Cheap to try; a single crown's own layers are most of the overdraw, so
     expect a modest gain.
  5. **The grass and bushes through the same prepass** if foliage ever
     grows: today 0.27 ms, not worth it.
  6. **The post chain**, 3.3 ms at 4K, was not looked at here: AO, TAA,
     the composite and the sea scale with pixels.
  7. **Casters standing in terrain shadow** cast nothing visible: for a
     heightfield, if a crown's top cannot see the key light, no point
     under it can (lowering an observer only raises its horizon), so
     every ray from the tree towards the light already meets terrain and
     every receiver of its shadow is in the terrain's. `cs_hf_light`'s
     sun march can also keep a per-texel CLEARANCE HEIGHT,
     max(h_i - d_i tan(elev)) along the march, the height above which the
     column sees the light; cull a standing tree's casters when its crown
     top (a few points across the crown) is under that by more than the
     sun's half-angle plus the PCSS filter. Conservative by construction
     (ridges past the map are missed, so it culls less, never wrongly)
     and edit-safe (the map is drawn from resident terrain, edits
     included). Only for trees standing ON the top surface: one under an
     overhang is below the map's height and can still see a side-lit sun.
     Pays only in shade -- low sun, valleys, moonlight -- and mostly in
     cascade 0 (1.3 ms of the 2.3 at 4K), since cascades past 28 m are
     time-sliced: take it after (1), which goes after the same cost more
     simply, and after the per-cascade static cache (Shadows and light,
     below), which would leave cascades 1-3 little to save. A baked
     sun-track horizon could extend it past the map's 256 m; that assumes
     the sun's daily path stays fixed (`Sky::light_dirs`, one declination,
     no seasons). **Measure first**: the casters it would cull at 07:00,
     17:30 and under the moon, in hilly woodland, as `--gpu-profile` A/Bs.
  [Trees: What a wood costs at 4K]
- **Root flares assume flat ground**: on a steep slope the downhill side
  can float. [Trees]
- The level cross-fades and the far fade still dither on the screen, and
  the grass's clump cards fade against the blades the same way. [Trees]
- The rocks' LOD switch pops (no cross-fade); no GPU far cards for single
  trees on a skyline from the air. [Rocks; Far forest]
- Surface scans: ground hex-tiling is on the dominant ground candidate's
  dominant plane only -- steep ground still tiles -- and turns directional
  scans at random (the seabed's sand ripples); ground has no parallax under
  it. Terrain rock is hex-tiled with a far layer (Cliffs), but only the
  heaviest rock candidate, and the placed rocks not at all; cliffs have no
  procedural strata or streaking yet, and the worst case (a cliff filling
  half a 1440p frame at 20-40 m) costs +0.38 ms. No second ground material per biome; no BC
  compression, none for grass, leaves or rocks; parallax has no
  silhouettes. The heightfield GI's top-down albedo (`ps_top`) does not
  see the macro variation or far detail. [Surface texture; Bare ground:
  hex-tiling and far detail; Cliffs]

## Conifer needle sprays (built 2026-12-18; what is left)

- **Judged in stills only.** The sprays sway with their cards, but how a
  frond's fine needles hold up in motion under TAA, and at the LOD 0 -> 1
  switch (LOD 1 cards are 1.7x bigger, so the needles get bigger with them),
  has not been looked at in play.
- **A pine tuft's far silhouette is scalloped**, a fan with lobes at its rim,
  and from 20-40 m a tuft can still read a little like a broad leaf. More
  shoots, or an envelope rounder than the shoots' own reach, would close it.
- **No twig colour.** The mask's four channels are coverage, silhouette and
  the normal, so twigs and needles are one colour; a brown twig and paler new
  growth at the tips would want a fifth channel (a second texture).
- **The impostors** take a needle card's silhouette from the procedural
  `leaf_cluster` at bake time, not the needles, which is right at their
  distance but not compared against the mesh at the switch.
- **Cypress** shares the frond, where a real cypress is scale foliage.

## Terrain

- **The CPU and GPU disagree by up to 2 cm in layer 6's overhang term** on
  v18's rougher ground (`--probe-field --probe-at -4000 1500`; 0.2 mm with
  `--no-overhang`, 1.6 mm on v17's layer 0 at the same spot). A tolerance,
  not a hash, by invariant 8 -- but the trees and rocks stand on the CPU's
  surface and the mesh is the GPU's. Not looked into. [The engine's own
  checks]
- **The river carve steps up to 0.37 m** where two segments of different
  widths meet; all five cases were within 35 m of an axis, unexplained.
  [Gotchas: the river carve]
- **Layer 6's 3D simplex noise is not continuous** (found 2026-12-16, ADR-021
  phase 2). `simplex3` (worldgen/shaders/noise.h) is Gustavson's classic
  kernel, radius squared 0.6, which reaches past the simplex it is evaluated
  in, so the noise JUMPS where a point crosses a simplex boundary. On v38's
  seed index 115 at (-5708.6, -34, -2781.5) the overhang term's ridged value
  went 0.5045 -> 0.5064 inside one centimetre with the blended strength
  identical on both sides: a 5.4 cm step in the density, 34 m under the sea.
  It is everywhere layer 6, the ring's face and the caves' wall noise read
  simplex3, at a few centimetres at most -- under a 0.5 m voxel, invisible --
  and validate's blend-seam check now takes the 3D step's median over three
  heights so a boundary plane is not charged to the blend. The fix is a 0.5
  kernel (and a new normalising constant), which reshapes every overhang and
  is a generator version of its own; it should be judged in the engine, not
  slipped into another change. [The engine's own checks; v38]
- The near-black patches on distant coarse-LOD terrain are geometry, not a
  fault, but their cause is not settled. [The engine's own checks]
- `--adaptive-budget`'s CPU cost that grows with chunks a frame was never
  found. [Gotchas: the per-frame mesh budget]
- **Flat sites are not marked or used by anything yet**: no map marker, no
  spawn preference, no build mode. `SeedWorld::flats` is the list.
  [Micro-relief and flat sites]
- **The forest map and canopy shell do not know the sites**: past the
  trees' draw distance a site's glade is covered by the shell's canopy
  (sites are 1-3 of its 20 m texels). [Micro-relief and flat sites]
- **The 4-16 m band is filled (v21); 1-4 m is not.** The fine detail field
  stops at a 4 m period, which is eight voxels at LOD 0 -- going finer
  starts costing LOD agreement (0.73 of a voxel, limit 1.00, is where it
  stands) and would have to be faded against the voxel more carefully than
  another octave at gain 0.5 does for free. Below 1 m is the scans' and
  POM's job, not geometry's; see why tessellation was removed.
  [Micro-relief and flat sites; Bare ground]
- **The fine band's amplitudes are capped by the flat sites' shoulder, not
  by taste.** At 0.54 rise/run against a limit of 0.6 there is little
  headroom, and the cap bites hardest in exactly the three biomes that
  grow sites. `build_flats` tests the shoulder end-to-end (`dh` against
  `max_grade * outer`) and does not bound its local gradient at all, so
  bounding that is the prerequisite for a bumpier meadow.
  [Micro-relief and flat sites]
- **Nothing suppresses the fine band inside a flat site's pad.** It does
  not need to -- `flat_apply` pulls the pad to its own mean afterwards --
  but the pad's mean is computed from 33 samples of a now-bumpier surface,
  so a site's level wanders a little more from seed to seed than it did.
  Unmeasured. [Micro-relief and flat sites]

- **The beach is one sand for every biome** (`seabed.beach`, 2026-12-22): a
  black ashland shore or a shingle under a cliff would want the biome's own
  choice. Its width follows the ground's slope alone, so flat coasts have
  wide ones. [The shoreline]

- **Thousands of edit bricks in one place break the overlay, and the
  device with it.** `BIOMES_DIG_SKY=1 --crater-test 100 20 --crater-sync`
  writes 3,773 bricks in one bowl: no dug chunk ever swaps in, physics never
  gets the new ground, and Present fails (`DXGI_ERROR_INVALID_CALL`;
  `device_removed.txt` finds no unfinished command list) -- with only 369
  of the pool's 2,048 slots leased, so it is not the pool. Untested guess:
  a coarse chunk over the edit needs more brick headers or resident bricks
  than a frame can give (`kMaxBrickHeaders` 4096) and is held for ever. A
  crater no longer gets near it (561 bricks at 100 m, since a dig stopped
  writing the sky); a player who digs long enough in one region could.
  [Digging]
- **The first frame after a 100 m strike can reach 58 ms**: 332 trees
  felled at once (15-17 ms of the blast before it). Under the bolt's flash;
  spreading the blast over a few frames is the lever. ADR-015 decision 7
  lists what else the breach still wants. [Digging, Felling]

## Placed caves (v19)

- **Only meadows and forest have caves**, and nothing is in them yet: no
  resources, no danger, no sealed pockets (`sealed` is built, 0 everywhere,
  waiting for a way to find one).
- **Floors are the capsules' rounded bottoms**, not levelled; walkable, but a
  wide cavern's floor is a shallow bowl.
- **Two biomes' caves can overlap** (each biome its own grid); rare at
  700-1000 m cells, not checked.
- **The forest density is 1.83 a km2 for 2** (meadows 0.98 for 1): what
  fails is mostly thin strips of forest on a coast or a border, where no
  spot passes. Raise `per_km2` a little if the target must be met exactly.
- **The canopy shell does not know a mouth's trees are gone**: from past the
  trees' draw distance a forest mouth is under canopy.
- **One flight worst frame of 14 ms** with caves on (7 ms off) over the
  forest caves, not reproduced or run down.

## The player character

- **No starts, stops or turns**: locomotion is one blend by speed, so a
  stop is the stride fading into idle and turning on the spot is the body
  rotating over still feet. `Jump_Start` is unused (physics leaves the
  ground at once). [The player character]
- **The axe swing is the library's `Sword_Attack`**, one-handed, on the
  upper body; nothing holds an axe. [The player character]
- **No foot IK**: the lowest heel or ball is planted on the capsule's
  ground, so on a slope the uphill foot sinks and the downhill one floats. [The player character]
- **TAA has motion vectors since ADR-024 phase 1** (2026-12-19): every body
  is skinned twice and writes its own motion. Not yet seen in play, and no
  headless mode moves a character through the field -- every mode that moves
  one renders its stills frozen. [The player character]
- The free kit has no clothing beyond the base body. [The player
  character]
- **A body's light indoors is ONE POINT for the whole body**
  (`light_bodies`, at its middle): a player half through a doorway is lit
  wholly as inside or wholly as out. And it carries the sky and the
  emissive pieces only -- not the bounce of a LOCAL light off the walls,
  which the surface cache holds for the walls (`light.bounce`) and the
  body does not get, so beside a candle the walls read warmer than the
  body. A creature past the camera's 20 m gather is lit as the open air
  even inside a building. [The player character]
- **MetaHumans as a better character, for later** (looked into
  2026-12-14; nothing built, parked under "visual polish is deferred").
  - **The licence is not the blocker.** Since UE 5.6 (June 2025),
    MetaHumans may be used in any engine, a custom one included. They come
    under the standard Unreal licence: free under $1M revenue, Unreal's
    standard terms above it. Press coverage says the characters are
    "non-engine products", so a game built outside Unreal owes no 5%
    royalty. Two things to re-check before relying on it:
    - Shipping Epic's RigLogic runtime CODE in our engine may not count as
      a non-engine product.
    - A forum post says the FAQ forbids using MetaHumans for deep
      learning; the official text did not confirm it.

    Making the characters still needs Unreal (MetaHuman Creator is inside
    it now), so its EULA covers the tooling. Ready-made MetaHumans can
    also be bought on Fab. Sources: metahuman.com/license, CG Channel
    2025-06-04 ("You can now sell MetaHumans, or use them in Unity or
    Godot").
  - **What fits already**: the body skeleton is the UE5 mannequin's, which
    is ours, so the retarget at load and the UAL clips should mostly carry
    over (MetaHuman's extra twist and corrective joints can be ignored
    at first). The skinned draw and the packer are the right shape.
  - **What does not**:
    - The face, which is where the quality is: hundreds of joints,
      corrective blend shapes and animated wrinkle maps, all driven by
      RigLogic from a DNA file. We have no blend shapes and no facial
      animation, and the face may want more than four joint influences a
      vertex.
    - Skin wants subsurface scattering (none here; without it, it reads
      waxy).
    - Hair is strands up close and cards further out; we would take the
      cards.
    - Eyes and teeth have their own shading.
    - MetaHuman makes humans only: the mimic, the Satyr Lord and the
      animals would stay procedural or kit, which may look mismatched.
  - **The order if it is ever done**:
    1. A mid-LOD body and head with hair cards, no face rig, through
       `pack_character.py`: a day or two, and it says whether the rest is
       worth it.
    2. Skin SSS and eye shading.
    3. A working face. That only pays with dialogue or close cameras; the
       default camera sits 4.5 m behind the player.

  [The player character]

## Moves (ADR-030; built 2026-12-24, what is left)

- **The thrust has not been played since it was retuned** (0.30 s, a 1 m step).
- **Committed swings (ADR-031) and the dodge (ADR-032) have not been played**, and
  there is no block to go with them. Whether a 0.33 s safe window is
  generous or mean against windups of 0.6 to 1 s is a guess.
- **Nothing SHOWS a creature committing**: its windup looks the same before and after,
  so the moment to step is learnt by its timing alone.
- **`--satyr-test`'s hillside check fails** (65 of 71 placements seen), the same before
  creatures committed. Not looked into.
- **Looking 40 degrees up or down, a thrown thing starts 0.2 to 0.4 m from the
  drawn hand** (0.1 m level): the throw starts from the head's line, the arm turns
  about the shoulders.
- **The feet are placed on level ground**: a lunge along a steep slope floats or
  buries one (no foot IK anywhere).
- **The guard has been seen only in stills** (docs/adr-037): how the raise, the recoil and
  a parry feel at speed, and whether 0.2 s is the right window, want playing. In first
  person nothing shows that it is up.
- **The off arm belongs to the move**: with a shield on it, a thrust or a throw still
  waves it about as if it were empty.
- **Only players are drawn with a shield**: a creature has
  one held thing.
- **Only the spear and the torch use it.** The picks still swing the sword slash;
  a two-handed one needs the left hand held to the haft.
- **Creatures cannot make one**: their blows name no move.

## UI and scripting

- **Interaction is checked only through `--shot --ui`**: every screen and
  tab renders, and `engine.set` from Lua reaches the renderer, but the
  mouse and keyboard paths (clicks, slider drags, Esc, F1, recapture on a
  click past the panel) and switching to borderless and back had not been
  exercised by hand when the layer landed. (The bag's clicks and E, and the
  map's editor, are driven by real window messages in `--map-test` F and G;
  the camera not jumping as the mouse is taken back is not tested.)
  [UI and scripting]
- The UI renderer draws no clip masks, layers, filters or shaders:
  `transform`, `filter`, `mask-image`, `box-shadow` and gradients either do
  nothing or, for `transform`, stop overflow boxes clipping. No image
  loading (`LoadTexture` returns nothing), so no `<img>` or image
  decorators. Selects have no arrow glyph. [UI and scripting]
- The tuning panel is not saved; there is no "write these to
  archetypes.json". Fog layer edits move the layers live but not the
  per-biome mist map, which is baked once. [UI and scripting]
- Keys are fixed: the controls screen is a table in `menu.lua`, not a
  binding table. The engine's own hotkeys stay in `wnd_proc`. [UI and scripting]

## Reloading data and scripts (ADR-015 phase 0, built)

- **Archetype hot reload is not done** (roadmap A6), and it is the one a
  world-shape phase will want: fourteen engine files read
  `archetypes.json`, it feeds the field function itself, and reloading it
  means regenerating the world -- `g_arch` re-uploaded, every resident
  chunk re-meshed, the forest (~380 ms) and fog maps re-baked, the scan
  library's texture arrays rebuilt, flat sites, caves, trees, rocks and
  forage re-placed, the navmesh thrown away, the golden hash moved.
  [Reloading what is data]
- **A reloaded `pieces.json` cannot introduce a NEW scan pack.** The
  texture arrays are built once in `Renderer::init` from the names
  `set_extra_scans` was given before it, so a row naming a pack that is
  not loaded would silently draw layer 0 -- a real scan, the wrong one.
  `reload_builds` names it instead and the piece keeps its procedural
  grain until a restart. [Reloading what is data]
- **A script or data file ADDED after startup is not watched.** The glob
  runs once; its key still fires if a sibling moved, so a new module that
  an existing script requires is picked up, and a brand-new one on its own
  is not. [Reloading what is data]
- **`tools/progression/validate.py` still reads `data.py`**, not the
  shipping JSON (ADR-015 decision 9 says it moves when the JSON becomes
  the source). So its REACHABILITY rule lives twice: in that script for
  the catalogue, and in `RecipeTable::reachable` for the tables the engine
  loads. CI runs both but over different data. [Reloading what is data]
- **`RecipeTable::reachable` checks a cycle, not a GATE.** It asks whether
  a recipe's cost and station can ever be reached; it does not ask whether
  the tool to harvest a `world` item can be, which is what `validate.py`'s
  tool tiers do. Those are ADR-015 decision 0's capabilities and do not
  exist in the engine yet. [Reloading what is data]
- **The UI reload loses whatever was open** (it lands on the HUD) and
  recreates the UI's own D3D12 pipeline, because the Lua state owns the
  documents and dropping it is the only way to be sure no old closure is
  left. A finer unit would need the scripts to be reloadable module by
  module. [Reloading what is data]
- **A creature's per-tick session state is reset** by a script reload: the
  tick phase and whether `on_wake` has run. Its behaviour's own `state`,
  `state_t` and `mark` live on the `Mob` and come through. [Reloading what
  is data]
- **The reload is not reachable headlessly except through
  `--reload-test`**, which drives `reload_data` directly. There is no
  `--reload <key>` flag for a mode that wants to swap one table mid-run.
  [Reloading what is data]

## Creatures (ADR-007)

- **Every phase of ADR-007 is built**, and the chase has been played in the
  window (four mimics at once); the blows have not. Each part is tested
  headless (`--mob-test`, `--nav-report`, `--move-test`, `--satyr-test`,
  `--combat-test`). [Creatures and stealth]
- **Combat is one blow each way and nothing round it.** Built: a creature's
  windup, reach and arc, its recovery, the player's axe, death both ways,
  `on_hurt`, the HUD's red wash. Not built, in rough order of what a fight
  wants next:
  - **Poise and stagger (ADR-033): a first play called them a solid opening**,
    to be revisited soon. Still to judge: whether
    every satyr blow staggering an unarmoured player is a lesson or a misery
    (items.json `player.poise.base` 21 would let the first be held), and
    whether the axes' loss against creatures feels fair (a stone axe 53 ->
    22). A creature's body does not travel when it staggers, its legs snap out
    of a gallop into it, and nothing on its nameplate shows its poise.
  - **Weight and loads (ADR-033 phase 3) feel good on a first play.** What a tool in the
    hand takes off a run has been played too, and the perk that eases it at 25; a pick can no longer jog round a satyr's blow. To judge:
    whether medium
    (-3% speed, -10% stamina back) is felt at all, and heavy, which only the test `lead_vest`
    reaches.
  - **No blocking, dodging or parrying**, and no armour: the only defence
    is to be out of reach or behind it when the blow lands.
  - **One weapon** (the axe, 15 damage, 2.6 m, impact 0.47 s, recover
    0.33). A tool's
    `tool` block is the hook, and it already carries the swing's timing and
    clip, so a second weapon is data: nothing has been tuned against the
    axe's numbers, and no clip but `Sword_Attack` has been tried.
  - **The dig (right mouse) still acts on the press**, with no swing, no
    animation and no buffer -- only the swing of a tool is in two parts.
    Clicks ARE buffered now (`swing_buffer_s` 0.3 s), but there is no
    hold-to-swing: chopping a tree is still click after click.
  - **The clip blends in over its first 0.1 s**, so the pose lags the
    swing's own clock slightly; `impact_s` was measured on the clip, not
    on what is drawn. Nothing marks the impact in the picture either (no
    hit spark, no sound, no pause).
  - **A swing is a VOLUME now, and what is left of that** (built
    2026-12-12, from "hitting the new enemies seems tricky"; CLAUDE.md,
    Creatures and stealth, "The swing volume"). It was ONE RAY from the
    head, the first thing met took the whole blow, and a quadruped was an
    upright 0.3 x 0.8 m capsule on its feet. Now `swing_query` (main.cpp)
    sweeps the tool's wedge (`arc_deg` / `arc_v_deg`, a fan of rays the
    head's width apart) through every creature, sapling, trunk, log and
    piece, each struck once; wood, pieces and the ground SHIELD what is
    behind them per ray; a quadruped is three capsules along its spine,
    posed by its animator. What is not done:
    - **The wedge is taken at the IMPACT, all at once**, from the head
      along the view -- not swept along the clip's path over the frames
      after it. The arc stands in for the sweep; a blow that should land
      on something moving across the view after the impact does not.
    - **A built piece is struck only by the crosshair** (the centre ray's
      first shape), deliberately: a wedge biased below the view line
      would chip the floor under every fight indoors and the walls either
      side. A swing therefore never takes two pieces at once.
    - **A humanoid creature is still its upright body capsule** (the
      mimic, the satyr lord): right for a standing figure, and not posed
      by its animator the way a quadruped's capsules are. Its drawn scale
      is not in it either (the satyr lord at 1.4 is hit as a large class).
    - **Nothing marks a hit yet**: blood, chips and leaves are thrown at
      each target's own point, but there is no hit spark, pause or sound.
      `swing_query` is where they would go.
    - **A creature's own blow is not a volume**: it is still reach and arc
      against the player or one target, and a piece in the way decided by
      one ray (`Combat::set_build_probe`).
    - **The ground is asked lazily**: only of the ray that reached each
      target first, then up to five more, so a target reached only by a
      seventh ray that passes under a crest may be missed. It costs a
      march of the field per target, not per ray.
  - **Nothing drops** from a creature with no `drops` list (the mimic):
    ADR-017 gave a kill loot and a quadruped a body for a moment, but a
    humanoid creature is still simply removed, and the player's death
    still keeps the inventory (no tombstone, gaps above).
  - **A hit is silent to perception**: the axe's swing is already 82 dB but
    a landed blow adds nothing, so hitting a creature does not draw others.
  - **The creature's swing is the library's `Sword_Attack`** on the action
    layer, the player's own clip: no windup pose of its own, and nothing is
    in its hands. The telegraph is therefore weaker than its 0.6 s.
  - **No creature health is shown** -- no bar, no hit flash on the body:
    the only feedback is the message line.
  - **A windup is not saved**: a creature frozen mid-swing thaws and swings
    afresh (health is saved). [Creatures and stealth]
- **Sound passes through rock**: hearing is distance and level only, so a
  creature hears a jog through a hill. Sight is blocked by terrain,
  trunks and rocks (physics), not by crowns, bushes or grass.
  [Creatures and stealth]
- **A behaviour's session memory is lost on a freeze** (the mimic's
  listening and looking timers, its 3 s grace): it resumes its saved state
  and mark, and starts those afresh. The body turns to look; no head turn.
  [Creatures and stealth]
- **Movement**: no jumping, climbing or turning on the spot (the body
  turns as it walks); far-off creatures ignore a rolling log until it
  rests and is stamped; no creature steers round the player (by choice:
  a body slides round theirs); the sidestep is local (2 m), so a wide
  obstacle the mesh has not seen is given up after 4; a far-off swimmer
  floats at a fixed depth, with no waves; creatures do not tire, drown or
  take falls; a stuck creature only gives up its goal after 3 s.
  [Creatures and stealth]
- **Spawn ground falls back to the 2.5D generated height** where no nav
  tile is in yet (a fresh start, the edge of the area), and a creature dug
  under does not settle. [Creatures and stealth]
- **Navmesh**: only the human size class is built; no in-engine overlay
  (the report's map only); a tile costs ~335 ms of a worker, all field
  evaluations -- sampling at 0.25 m for a finer mesh would cost 4x, and
  interpolating the 0.5 m lattice instead is the cheaper road; crowns,
  bushes and grass do not block; a flooded cave or a pit below sea level
  gets no swim surface (only a column's top floor does); a tree that
  settles into a dig is stamped where its tile last saw it; overhang and
  cave floors are in the spans but no test walks one. [Creatures and stealth]
- **A moving creature does not redraw a cached light face**: it is drawn
  into faces redrawn anyway, so a torch's shadow of a creature that has
  walked can lag up to 240 frames. Only the player's body has the
  bookkeeping. [Creatures and stealth]
- **No culling of creature bodies**: all drawn (up to 31) in every pass and
  cascade. Fine at the mimic's cap of 4. [Creatures and stealth]
- **Snapshots (F8) do not carry creatures.** [Creatures and stealth]
- **Crouching keeps the capsule's height**: no crawling under a low roof.
  [Creatures and stealth]
- **The light on the player is approximate**: the cloud cover's mean
  (not the shadow map where they stand), the CAMERA's open sky, and crowns
  do not shade it -- standing in a wood at noon counts as full sun.
  [Creatures and stealth]
- **No ambient masking yet**: wind and rain do not cover footsteps (the
  perception call takes `ambient_db`, passed 0). No audio at all: sound is
  a gameplay number. [Creatures and stealth]
- **Creatures that cannot bear light** (blinded by a torch, hiding by day)
  need a gain CURVE, not `dark_gain`; foliage and crowns do not block a
  creature's sight. [ADR-007]

## Wildlife (ADR-017; phase 1 built 2026-12-12)

- **ADR-017 has not been PLAYED**: every phase is tested headless and in
  stills, but nobody has walked up to a herd in the window yet, hunted one,
  or been charged by a mouflon. Its numbers (flee distances, herd sizes,
  spawn chances, the mouflon's 10 damage) are first guesses.
- **Mouflon spawn on slopes by gradient alone**: "rocky" ground (near
  outcrops) is not a test, and there is no per-biome tuning of herd size.
- **The cooking station** (ADR-017 decision 6): nothing turns the meat or
  shows smoke or dripping fat; the meat lumps are small and the four slots
  are the same shape; meat casts no shadow; cooking runs everywhere in the
  world, near the player or not (Valheim only cooks where it is loaded);
  and the snap over a fire ignores the fire's own rotation.
- **The quadruped bodies are a prototype's** (ADR-017 decision 5): lofted
  tubes, so the joins (neck to barrel, legs to body) are blends and not
  anatomy; the sheep's head is a rounded cone; wool reads as lumpy but with
  darker blotches than real fleece; no muscle, no fur cards, no silhouette
  fuzz. No foot IK -- hooves follow the gait, not the slope, and a planted
  hoof rises up to ~4 cm at the ends of its stance (a rigid leg swung about
  its top). No turning in place (it faces where it goes), no swim pose.
- **A procedural model is never freed**: an F12 reload of creatures.json
  adds new meshes beside the old (the GPU may still be drawing them).
- **A corpse is visual only** and not saved; the drops are the record.
- **Creature sight of creatures ignores light and cover**: a mouflon sees a
  mimic at night as well as at noon, and through grass. Creatures do not
  hear each other. [ADR-017 decision 4]
- **The player cannot see which creature is about to strike which**: no
  animation tells a mouflon's windup on a mimic from one on the player
  until phase 3's headbutt.
- **A frozen fight is forgotten**: targets, threats and foes are Lua session
  memory, so a zone that freezes mid-fight thaws with everyone idle (their
  saved state integer says otherwise, and the scripts fall back to it).
- **Star chances are flat**, Valheim's: they do not rise with the danger
  field inward. [ADR-017 decision 1]
- **A starred creature is drawn bigger and collides at its size class**:
  the 10-20% is visual only. [ADR-017 decision 1]
- **A nameplate shows through foliage** (the clear test is physics, and
  crowns and grass are not colliders), and a still has no terrain
  colliders, so in a still it shows through hills too. [ADR-017 decision 3]
- **Every kill must go through `creature_died`** (the player's swing and
  creature blows both do); anything new that kills and does not, drops
  nothing.

## What a death leaves (ADR-018; all four phases built 2026-12-12)

- **The grass is pressed round blood and chunks, and only nearest first**:
  `stamp_trample` spends what is left of the map's 160 stamps a frame on
  them after the player, creatures, logs, bodies and loot, so a camp
  littered with bursts in a dense wood can run out and the furthest stand
  back up. A blade lying over a splat is tinted; one still standing over
  it, rooted outside the disc, is not. [ADR-018]
- **A splat is flat colour**: no wet sheen while fresh, no darkening as it
  dries, and its pattern is procedural noise, not a texture.
- **Splats are laid only by a burst**, never by a blow (the `blood` burst
  on a hit leaves nothing) or by gibs where they land, and they are not
  saved. They are laid only on what physics has -- terrain near the
  player, trunks within 40 m, rocks, built pieces.
- **Chunks still read small at a grazing angle**: pressed, a chunk sits in
  a clearing, but from eye height across a meadow 7-17 cm of meat is a
  speck. Seen in `build/gore_after.bmp`.
- **The burst has not been PLAYED**, only measured headless: its counts,
  the blast's reach and the swell's timing are first numbers
  (creatures.json `gore`).
- **The blast and the knock are one size whatever bursts** (grown only by
  the root of the body's mass), and the knock ignores walls between.
- **A body that is past the ragdoll cap, or has no ragdoll, still sinks**
  (the overflow path and the roll-over fallback); only a ragdoll bursts.
- **Gibs land through nothing physics does not have**: no colliders are
  streamed past 40 m of the player for trees, so a burst far off drops its
  chunks through trunks onto the ground.
- **A ragdoll limb can stop mid-swing.** Rest is the body's mass-weighted
  speed, so a light forearm still swinging at up to 0.55 m/s when the body
  settles is put to sleep where it is. Rigor at 1.5 s takes most of that
  out first; the rest is visible as a limb that stops a little abruptly.
- **The ragdoll's parts do not collide with each other**, so a leg can
  fold through the barrel or an arm through the chest; and its joints are
  swing-twist cones measured from the death pose -- a knee bends both ways.
- **A creature that dies out of sight leaves no body**: the ragdoll is
  posed from the animator, which exists only for creatures being drawn.
- **Bodies are not saved**, and a reload of creatures.json clears them.
- **The killing blow's throw is a constant** (`kBlowThrow`, `kBlowLift`:
  2.2 and 0.9 m/s of the body's mass), not the weapon's -- a fist throws a
  sheep as far as an axe does.
- **Thrown loot has not been PLAYED**: `--combat-test` E throws, settles,
  catches by touch and by E, and saves mid-flight, all headless; nobody has
  run under a falling joint of meat in the window yet. pop_up_ms 3.6 and
  pop_out_ms 2.2 are first guesses -- they scatter a kill's loot about
  1.8 m out and it is at rest in under two seconds.
- **Loot is still half hidden in a tall meadow.** The grass is pressed flat
  0.7 m round anything at rest (the trample map, sixteen nearest, last in
  its 64-capsule budget), which shows a clearing and most of the drop, but
  a 15 cm joint in 60 cm of sward is found by its clearing more than by
  itself. A highlight on the nearest pickable drop would settle it.
- **A haunch reads as a red ball past a few metres**: the bone is 4.5 cm
  across. The shapes are a prototype's (visual polish deferred).
- **A drop at rest cannot be kicked again**: once settled it has no body
  (haunches and fleeces have no collider at all), so walking into it does
  nothing -- only a burst's blast (`Drops::shove`) re-throws it.

## Future design: NPC simulation by distance (nothing built)

*ADR-007 settles this for CREATURES: a zone that leaves the active area
freezes its creatures as they are and saves them, with no catch-up (a
player cannot shake a chase by leaving). The catch-up below is for
persistent NPCs with schedules, still to come.*

A note from 2026-11-23, before any NPC code exists, so the first NPC work
does not simulate every NPC in the world. NPCs and player constructions
will NOT edit voxels; constructions are expected to be their own layer
(not the brick store, maybe not the tree/rock instance streamers either --
undecided).

- **Simulation tiers by distance, as the terrain has LODs.**
  - *Full* (~0-200 m, about physics' LOD 0-2 reach): physics capsule,
    animation, real pathing, perception, combat. A hard cap on how many.
  - *Reduced* (~200 m-1 km): no physics or animation; moves along a coarse
    nav graph, ticked a few times a second round robin under a fixed
    per-frame budget (as the mesh queue's budget). Drawn cheaply if at all
    -- the exploration fog hides most of this band.
  - *Abstract* (the rest): no per-frame update. A zone holds a compact
    record (who lives there, what they are doing, stocks, construction
    progress) and the time it was last simulated.
  - *Never visited*: no state. Population and layout are a pure function
    of seed and zone, as trees and rocks are of their cell.
- **Catch up, do not tick.** Waking a zone resolves the elapsed time in one
  step -- the weather's and the wet world's trick (state from the clock,
  nothing stored). Schedules (sleep, work, travel) make "where is NPC n at
  time t" a function to evaluate on activation. Cap the catch-up (a day or
  so) so a week away is not a burst of work.
- **Boundaries**: hysteresis -- wake at ~1.2 km, sleep at ~1.5 km -- or a
  walk along the line thrashes it (the LOD hold's problem). Promote NPCs
  into plausible spots out of view. A traveller between sleeping zones is
  an event with an arrival time, not a moving entity.
- **What a zone is**: a fixed grid of a few hundred metres aligned to the
  64 m tiles, or -- since v18's archipelago -- a landmass, where travel
  between them is rare and slow and so easy to abstract; big landmasses
  split by grid.
- **Ambient vs persistent NPCs**: ambient ones (wildlife, generic
  passers-by) spawn procedurally round the player and are dropped out of
  range, like grass, never saved. Only persistent ones (named, owners of
  constructions, anyone the player has dealt with) carry records through
  the tiers. Keeping most of the population ambient keeps the persistent
  set small.
- **Constructions ride the same zones**: waking a zone loads its buildings
  and its people together, and its catch-up advances construction too.
  *Whatever layer they live in, they must be VOXELISABLE on demand: see
  the next section and ADR-008 decision 8.*

## Particles and smoke (ADR-008; phases 1-5 built, layer D removed)

`docs/adr-008-particles-and-smoke.md`, proposed 2026-11-28. The
substrate, the table, the ballistic layer, the lights a kind can cast and
the ambient fields are in the tree (`engine/particles/`); the media are
not. Three categories over one
dual-compiled substrate, split by what is STORED rather than by what the
effect is called: **ballistic** (sparks, chips, leaves, dust, blood -- a
persistent buffer, spawned and freed, drawn as unsorted cards),
**ambient fields** (snow, pollen, ash, fireflies -- no state at all, a
hash of index and time, the rain's pattern generalised), and **media**
(smoke first, but steam, gas and dust clouds the same code -- a sparse
1 m world grid injected into the mist's froxels, `cs_fog_inject`, for its
lighting and its drawing). Rising, filling and spilling come from the
sky-access flood's distance-to-sky, already built, already threaded,
already edit-aware. **A kind is a row in `game/data/particles.json`, not
a C++ type**, emitted from C++ or Lua, with `on_hit` naming another kind
so particles compose -- that decision is what the design turns on.

**Layer D, the medium, was built and REMOVED** (git tag `smoke-last`,
docs/adr-008 "Layer D: built and removed"): both phases worked and the
picture did not earn the machinery -- a campfire's plume read as a soft
grey drift, under a 4 MB toroidal grid, five compute passes, a block list
with an indirect dispatch, a probe with its own readback and a fourth root
parameter on the mist. It can come back when there is a reason to want
smoke badly enough to tune it; the ADR lists what it taught, and the two
things worth repeating here are that a cell under a ceiling could never be
filled in a BACKWARD advection (it pulls, so a purely horizontal velocity
pulls only from empty neighbours), and that "it dilutes before it reaches
the roof" was an INFERENCE from probes with a two-metre gap in them that
reached three documents before anyone probed the gap.

**A GPU HANG WENT UNDIAGNOSED, AND THE INSTRUMENT ARRIVED AFTER IT**
(2026-12-06). A play session froze placing a campfire; the Windows System
log named it a TDR (display driver stopped responding and recovered,
D3DDRED2 fault bucket) and the engine said nothing at all, because its
fence waits were `INFINITE` and `Present`'s HRESULT was thrown away. DRED
and bounded waits are in now (CLAUDE.md's gotcha on `DXGI_ERROR_DEVICE_HUNG`
has the detail), so the next one writes `build/device_removed.txt`.

**IT HAPPENED AGAIN AND THE INSTRUMENT CAUGHT IT** (the same day). The
report: `DXGI_ERROR_DEVICE_HUNG` -- **our own commands did not finish**, so
a genuine TDR inside this engine's work and not a reset from elsewhere --
noticed by `Present`, with the frame's command list **40 of 333 ops
completed** and the op it stopped on a **Dispatch**.

- **IT IS NOT ADR-013's TRANSLUCENT PASS**, which was the prime suspect.
  That pass is recorded in `record_post`, around op 300 of a 333-op frame;
  the hang is at op 40, in the frame's opening. What surrounds it says
  where: a run of alternating Dispatch and ResourceBarrier, then three
  barriers, then the stall, then one more dispatch and a
  `CopyBufferRegion` six ops later -- which is the shape of `record_frame`'s
  head, the chunk mesher's kernels followed by `record_counter_copy`.
  **That is a reading of the op pattern, not a name**, which is the whole
  weakness the markers below remove.
- **FOUND, FIXED, AND THE OP-PATTERN READING ABOVE WAS WRONG**
  (2026-12-06, later the same day). `--shot ... --put campfire x z` turned
  out to reproduce it from the command line every time -- it had been
  filed as "exits 1 and writes no BMP, NOT investigated" for a day,
  because the only copy of its error was on a modal dialog (see below).
  The fault is **an EMPTY BVH**: `cs_lm_trace`'s three traversals start at
  node 0 unconditionally, an empty node buffer reads node 0 as zeros whose
  `next` is 0, and the ray never leaves it. `campfire` is
  `occludes_light: false`, so a build of ONE campfire has pieces but no
  boxes -- a campfire and a wall is fine, a wall alone is fine, a campfire
  alone hangs the device. Guarded by a node count in `LmConstants`;
  `--build-test` 34 is the regression. CLAUDE.md's BVH entry has the
  detail, including that the CPU's own four entry points had carried
  `if (node_.empty())` all along.
- **THE READING OF THE OP PATTERN WAS WRONG, AND IT CONVICTED THE WRONG
  PASS.** The entry above read the surrounding ops as "the chunk mesher's
  kernels followed by `record_counter_copy`"; it is `cs_lm_trace`, which
  has the same silhouette -- alternating Dispatch and ResourceBarrier with
  a `CopyBufferRegion` a few ops later. It was offered as "a reading of
  the op pattern, not a name" and it was still taken as a lead. **A
  breadcrumb without a NAME narrows the frame and does not name the pass**,
  and the markers that would have named it are still unexercised, because
  this hang -- like the first -- had no marker in that stretch.
- **WHAT ACTUALLY FOUND IT WAS A ONE-LINE BISECTION** over the switches
  that already existed: `--no-build-lightmap`, `--no-build-trace`,
  `--no-build-gi`, `--no-translucent`, `--no-particles`, six runs, and
  `--no-build-trace` came back clean. The A/B switches this file asks for
  on every feature paid for themselves here.
- **Is it the play freeze?** Very likely the same fault -- same error,
  same early Dispatch, and the player was placing a campfire -- but not
  proven: their dump read 40 of 333 ops where this one reads 22 of 624,
  and if they had other pieces standing the tree would not have been
  empty. It is the only reproducible device hang this engine has, and it
  is gone.
- **The breadcrumb walk ran on real data and worked; the PASS NAMES have
  not.** `dred_marker` now labels the frame's phases and every chunk the
  mesher records, and the report prints the last name passed before the
  stall. DRED 1.2 contexts are confirmed available here (the report says
  `pass names on`), but a deliberate removal leaves no unfinished list, so
  the naming itself has only been exercised by inspection. The next real
  hang is its first test.
  **AND THE NEXT REAL HANG CAME AND THE NAMES STILL DID NOT FIRE**: the
  campfire hang above reported `<no marker before this point>`, because
  `cs_lm_trace` runs in a stretch of the frame with no `dred_marker` in
  it. The breadcrumbs gave the op INDEX and the op KIND, which was enough
  to rule out the translucent pass and no more. **A marker belongs before
  every dispatch-heavy pass, not only at the frame's phase boundaries** --
  the surface cache's trace, the near field's live trace, the build
  field's fills and the particle passes are all long compute with nothing
  naming them.
- **STILL NOT KNOWN: the modal box on the headless path was found by a
  SIDE SESSION, not by a test.** `--shot`'s capture failure boxed and
  wrote nothing, so an exit code was the whole report; it writes
  `build/engine_error.txt` now and says when the device has gone. Nothing
  checks that the other headless paths do not box -- the rule has now been
  broken twice (`--band-report` in 2026-11, this in 2026-12) and both were
  found by someone running into them.
- **AN HRESULT ON A LIVE DEVICE NOW ASKS WHETHER THE DEVICE IS THE REASON**
  (`Renderer::check_hr`), which is the general form of the campfire bug's
  second half: `hr_text` can only say which call failed, and mid-session
  that is usually the wrong half of the story. The capture's two readback
  allocations go through it; **the other 54 `hr_text` sites do not**, and
  most of them are init, where a device that was never created cannot be
  lost. The ones that are not init have not been audited.
- **`BIOMES_FAKE_DEVICE_LOSS` DOES NOT REACH THE CAPTURE PATH.** Set to
  frame 5, a `--shot` still completes and writes its BMP, with no dump and
  no error -- so the synthetic switch exercises the window loop's
  detection and not the capture's. What exercised the capture's for real
  was the campfire hang, which is better evidence than a synthetic one
  and is not a thing anyone can ask for on demand. CLAUDE.md's "verified
  that far, and no further" on this switch is still true, and now has a
  second limit beside it.

**ADR-013 PHASE 1 IS BUILT** (2026-12-06): the translucent pass draws after
the composite where the sea draws, applies its own haze, and fades where it
meets the ground. `--shot ... --translucent-test`, `--no-translucent` for
the A/B. What is left of it, and what it could not measure:

- ~~**IT DOES NOT SORT.**~~ **DONE** (phase 2, the same day): a gather and
  a one-workgroup bitonic sort, back to front, asserted on the LIST rather
  than on pixels -- 0 pairs out of order against 24 in pool order. It came
  out CHEAPER than phase 1, because the gather took the draw from the whole
  22,600-slot ring down to the 2,048 cap: 6.44 ms against 6.45 gated off,
  where phase 1's full-pool walk cost +0.28 ms. **The pixels could not see
  it** -- three forms of the ADR's own pixel test measured drift and
  nothing else, since two adjacent captures of one scene differ on 193,190
  pixels by more than two levels on their own.
- ~~**An element is lit as a flat grey thing under the sky**~~ **DONE**
  (phase 3): six-way lighting, baked procedurally at startup in 28 ms, so
  an element is self-shadowed -- the six channels differ by 0.639 on
  average, where 0 would be a flat bake. Energy conservation is exact
  (0.000000 off 1.0 from any direction) because the weights are a convex
  combination by construction. **What is left of it**: the bake is in the
  CARD's frame, so it is view-dependent, and the escape (an octahedral set
  of views, as the impostors use) is not built; one bake serves every
  element, so two puffs side by side have identical insides.
- ~~**An element does not know that the elements ABOVE it are shading
  it**~~ **DONE** (phase 4), and **not with the volume the ADR decided
  on**: because an element is large and few, they shadow each other
  DIRECTLY -- one thread an element, the analytic chord through every ball
  between it and the light. No grid, so no cell size to be wrong at, which
  is the fault that killed three attempts at indoor light. The darkest
  element in a tight clump keeps 0.000 of the key light and an isolated
  one keeps 1.000; both ends are asserted, since a pass that shadowed
  everything equally would pass a check that only looked for darkening.
- **What is left of ADR-013 is users, not phases.** All four are built and
  the layer costs nothing when nothing emits (6.44 ms held open against
  6.45 gated off). **It has a user now: ADR-014 phase 1's `smoke`**, off
  every flickering light, which is the first thing in the game to draw
  through this layer; `vapour` and `vapour_dark` remain rows the guard
  throws. Smaller things left in the layer itself: the sky's
  share of the group shadow is a guessed 0.55 rather than a measurement;
  nothing shadows an element against the WORLD, so terrain, trees and
  buildings do not occlude a plume; the group shadow is computed at an
  element's centre and applied across its whole card; one six-way bake
  serves every element; the bake is view-dependent with the
  octahedral-atlas escape unbuilt; and **how much an element WIDENS over
  its life is a shader constant** (`kTransGrow`, 2.8x) where decision 3
  says it should be the row's -- a puff at arm's length and a plume twenty
  metres up do not widen alike, and the sparks' nits are the same gap in
  the pass next door.
- **THE HAZE IS UNTESTED, and the reason is worth keeping.** Decision 1's
  headline claim -- that the pass hazes each element at ITS OWN distance,
  which is the whole reason it draws where it does -- has no assertion
  behind it. A translucent element is worth half a level to five levels of
  its own box's mean in a tonemapped frame, and the air in front changes a
  fraction of that, which is under the drift between two captures of one
  scene: measured at 36 m, 151 m and 242 m, at 1x, 3x and 8x fog, the haze
  toggle moved both the near and the far box LESS than their own drift.
  The number is printed and not asserted. What it needs is a subject
  coloured unlike the sky (the air pulls everything towards that colour,
  and a pale grey element starts there) against dark terrain several
  hundred metres off, which the default `--shot` vantage has nowhere to
  put. [ADR-013 phase 1]
- **An element casts no shadow and writes no motion vector**, both named
  in ADR-013 decision 7. The second is what will bite first: smoke is slow
  enough to get away with it, water spray is not.

**SMOKE IS TAKEN UP AGAIN, 2026-12-06, and NOT as a grid**:
docs/adr-014-smoke-behaviour.md keeps every one of Layer D's findings and
drops the machinery, on one decision -- a smoke element is LARGE AND FEW
(tens per fire, metres across), so its behaviour runs on the CPU against
`pt_escape_dir`, the sky-access flood and the building BVH, with nothing
advected and nothing stored. docs/adr-013-translucency-layer.md is how it
is drawn. ADR-013 is built end to end and **ADR-014 PHASE 1 is built**
(2026-12-06): a campfire smokes in the open, its rate and size from its
own lumens, carried by the GUST field rather than the mean wind -- two
fires 120 m apart drift 0.804x of each other where the field predicts
0.837x and the mean wind alone predicts 1.000x. `--smoke-test`,
`--no-smoke` for A/B. **Phases 2 to 4 are not built, so everything about
smoke INDOORS below is still a gap**, and `pt_escape_dir` has still never
been executed.

- **THE RATE CHECK HAD TO BE MOVED OFF LIVE COUNTS, and that is a lesson
  about every "few and large" layer.** A live count is a sample of a
  random rate, and decision 1 deliberately makes the sample tiny: two
  IDENTICAL campfires came out at 15 and 26 elements, a 1.7x spread on a
  law whose whole claim is a 2.74x. `smoke_frame` tallies what it threw,
  per light, for the test alone. Anything else that asserts on a count of
  these elements has the same problem.
- **THE FIRE UNDER THE PLUME HAS NO STANDING GUARD.** ADR-013 decision 5
  is built (2026-12-06) and is worth **10,001 pixels over 8 levels against
  a drift floor of 0** -- the capture is deterministic with the weather
  pinned, so a guard here would be about as clean as this engine gets.
  Nothing asserts it: `--smoke-test` takes no stills and
  `--translucent-test`'s scene has no fire, and putting one in it would
  move every other check's numbers. `--no-emit-light` re-measures it in
  one command. It is exactly the shape of thing that broke silently for
  four phases.
- **ONE BAKE SERVES EVERY ELEMENT, and turning it per particle only helps
  where they are SPARSE.** Many randomly-turned copies of one card, stacked,
  tend back to radial symmetry, so the top of a plume reads torn and the
  dense base still reads as a soft mass. Several bakes picked by the
  particle's seed would fix it and are cheap -- one is 126 ms at 128^2, and
  the atlas or array to hold four is a day's work at most. Not built.
- **PHASE 2 IS BUILT: smoke finds its way out of a CAVE, not out of a
  HUT** (2026-12-06). `pt_escape_dir` has run at last, the behaviour is
  on the CPU where decision 1 puts it, and `--smoke-test` section 6
  carries the ADR's own mutation test (38 steering / 17.6 m travelled /
  98 element-frames out, against 0 / 0.4 m / 0 with the gradient
  ignored). What is left is phase 3.
- **THE THINK TICK IS WHAT SCALES, and it is CPU.** Six solidity probes
  and six flood lookups an element, five times a second: a camp of
  EIGHT fires at 1440p (277 live elements) costs about **0.8 ms of CPU**
  a frame on top of +0.35 ms of GPU for the draw. One or two fires is
  nothing; a village would want the probes cached per cell rather than
  per element, which is the obvious next move and is not made.
- **THE SHELTER IS A STEP, NOT A GRADIENT.** `pt_wind` thins the wind
  with `pt_cover`; the CPU rule has no such map and uses the flood
  instead -- full wind where the air has open sky above it, none where
  it has not. So a plume crossing a cave MOUTH meets the wind in one
  step rather than over a few metres. It is the same approximation
  `pt_cover` exists to avoid, on the other side of the line.
- **PHASE 3 IS BUILT: a sealed hut holds its smoke in** (2026-12-06),
  and lets it out of a doorway and nothing else -- 0 element-frames
  outside a sealed 4 m hut, and 0 of 11,875 leaving by anything but the
  door once one is opened. ADR-014 is built end to end.
- **CONTAINMENT IS RAYS, AND RAYS LEAK AT SEAMS.** Where two pieces
  abut, their boxes share an edge exactly, and an element sliding along
  that plane threads it -- which is not a freak case, it is what an
  element pinned against a wall by buoyancy does every time. The step
  now reaches 0.2 m PAST its destination, which closes it for a wall
  thickness and is not a proof: a thinner piece, or two boxes meeting
  at a shallow angle, could still thread. The honest fix is an
  INFLATION parameter on `BuildBvh::occluded` so abutting boxes overlap
  for containment queries. It is a small addition to the BVH and is not
  made.
- **A ROOM'S WAY OUT IS SIXTEEN RAYS FROM EACH ELEMENT**, which is
  decision 3's "a handful" and is fine for a room. A long corridor or a
  warren would want the room found once and shared, the way the flood
  shares its labels -- the rays are per element per think tick and
  nothing caches them.
- **THE SHAPE'S DIALS ARE ENV VARS, NOT THE ROW'S** (`BIOMES_SIXWAY_ERODE`,
  `_BITE`, `_THICK`): one card serves every translucent kind, so steam and
  spray will want their own and cannot have them. That is decision 3's rule
  arriving in a third place, beside the sparks' nits and `kTransGrow`.
- **A plume is not shadowed by the world and casts no shadow of its own**
  (ADR-013's gap above, now with a user): smoke drifts through a tree's
  shade unchanged, and a fire under a canopy lights its own plume as
  though it stood in a field.
- **BUOYANCY DOES NOT FALL WITH AGE**, which ADR-014 decision 2 asks for:
  smoke cools as it rises and should stop rising, and the table has no
  curve for it. `drag` stands in -- buoyancy against drag gives a terminal
  rise speed (about 2 m/s here) rather than a column that accelerates for
  ever -- so a plume rises at a constant rate instead of levelling off.
  It is a force module with an age term, not a new concept.

What is recorded here because it constrains OTHER work:

- **Buildings must be voxelisable, whoever owns them.** Smoke's fill and
  spill read the near field's 1 m occupancy and the sky-access flood, and
  both see only the field and the edit store. A building neither can see
  gets smoke through its walls -- and, sooner, the near field's probes
  lighting its inside with open sky. This does NOT mean constructions
  must live in the brick store (the note above expects their own layer,
  and ADR-008 agrees): it means the layer must answer "is this 1 m cell
  solid" over a box and bump a generation when a building is placed,
  changed or destroyed, so the flood can forget the cells near it the way
  it forgets a dig's. The precedent is `nav_tile.h`, where the main
  thread gathers trunks, rocks, stumps and resting logs and the worker
  stamps them as solid spans. **The navmesh will need the same stamp list
  regardless**, or creatures path through walls; smoke is a second
  consumer of it. A building that MOVES re-floods, so moving structures
  are the case to settle first.
  **BOTH HALVES HAVE SINCE BEEN ANSWERED, AND NEITHER BY VOXELISING.**
  The navmesh's half is BUILT (ADR-009 phase 3): a building reaches it as
  world hull TRIANGLES through Recast's own rasteriser, not as a stamp,
  because a roof is a plate leaning over a room and a box stamped solid
  fills the room. Smoke's half is ADR-014 decision 3: terrain and digs
  from the flood as before, and what the player has BUILT from
  `BuildBvh::occluded` -- one ray, exact at any wall thickness and any
  angle. Pieces are deliberately NOT put back in the 1 m flood, because
  ADR-012 measured what that costs: a one-metre doorway floods as sealed
  and a two-metre one floods open, a 72x step with no falloff either
  side, and no tuning reaches it because the lattice is the quantum.
- **Decals do not exist.** "Blood splats" is two features: airborne
  droplets (particles) and a mark that stays. Nothing in the engine
  leaves a mark on a surface. The trample map is the shape to copy -- a
  toroidal camera-centred texture of world state with a decay, read by
  whichever shader already draws that surface, forgetting whatever
  scrolls past its edge. Blood, scorch and char all fit it. Undecided.
- **Soft alpha was foreclosed, knowingly, and the fourth escape was
  tried in anger and GAVE UP THE EFFECT. SUPERSEDED by ADR-013**
  (docs/adr-013-translucency-layer.md, proposed 2026-12-06, nothing
  built): a sorted blended pass after the composite, where the sea
  draws, with each element shaded as a VOLUME rather than as a lit
  card. The reasoning below is kept because that ADR rests on it and
  because it was right about the layer it described -- what changed is
  that the sea's post-composite slot now exists (haze and soft
  intersection fall out of placement), four effects want the capability
  rather than one, and ADR-014 makes a smoke element large and few, so
  sorting is exact at those counts. The arithmetic about hard alpha
  spending whole pixels is unchanged, and is exactly why the new layer
  does not try to win with coverage alone. Particles sort nothing,
  which is only free because additive blending is order-independent
  and alpha-TESTED cutouts write depth; semi-transparent soft alpha is
  the case that excludes. The first want of it was dust, exactly as
  the ADR predicted, and the answer was a `cloud` draw mode: a card
  cut into a lattice of specks that thins with age, the trees'
  `leaf_cluster` trick, still alpha-tested and order-independent with
  no new target. **It was built, tuned twice, and then taken out of
  the game (2026-11-28) because it never convinced anybody.** The
  limit is arithmetic, not tuning: hard alpha spends WHOLE PIXELS, so
  a mote buys softness by throwing pixels away and reads only where
  dozens overlap several deep. A cloud is therefore a DENSITY of
  motes, and one wide enough to be a tree coming down needs motes so
  big it stops looking like dust. The mode and the per-kind `opacity`
  it forced are still in the engine with no row using them, so the
  next attempt starts further on -- and `--particle-burst` has a note
  where its cloud subject used to be, because a guard can only see
  what is in shot. The other escapes, cheapest first, are unchanged:
  push it to the medium layer (ruled out for a small near puff by the
  ADR's own decision 9 -- froxels are view-aligned and log-spaced, so
  the first metre is blobby); accept additive; weighted-blended OIT, a
  real fallback at a real cost (two more targets and a resolve on
  every scene PSO, plus the translucent overdraw the trees' depth
  prepass exists to kill). **Dust is the effect waiting on it**, and
  with it anything a player should see THROUGH rather than past.
  [ADR-008 decision 13]
- **A kind's emissive brightness is a shader constant, not data**, which
  decision 3 says it should not be -- and HALF of this is now fixed, so
  the other half has a worked example to copy. A cloud mote's thickness
  WAS such a constant and is now the row's `opacity`, carried in six
  bits of the particle's kind word beside the cut and the group
  (`PT_OPACITY_SHIFT`); what forced it was a second cloud kind
  (`dust_cloud`) needing a different density from the first, which is
  exactly the case this entry predicted -- and both of those kinds have
  since gone, so `opacity` is in the engine with no row using it, ready
  for whatever draws as a cloud next. `kSparkNitsLo/Hi` in
  `particles_draw.hlsl` are still one pair for every additive kind
  alike, tuned for NIGHT, because one range cannot serve both ends of
  the day (an ember reads as an ember only near where the exposure
  clips, and that is tens of nits beside a fire and thousands at noon).
  A second additive kind meant to be seen in daylight is what breaks
  it, and the kind word has bits left. [ADR-008 decision 3] **Since
  2026-12-06 both additive kinds follow the eye by day** (`fire_glow`,
  the entry on fire by day below), so the pair stays a night tuning and
  daylight is a gain on it rather than a second range.
- **Most of the game's own emitters are still tested by nobody.**
  `--fell` swings through `land_swing`, so the axe's chips and the
  dust of a falling tree are asserted, and `--walk` asserts the
  `footstep` grit -- that one deliberately in the mode that goes
  through `publish_character`, the window's own path, rather than in
  a mode that would call the emitter itself. Still unchecked: blood
  (`swing_at_creature`, `on_hurt`), the leaves off a struck tree, and
  the sparks off a campfire or a torch. `--combat-test` drives the
  real swing at a creature but never renders, so it cannot see a
  particle; giving it a render loop is what would close the blood
  half. **`spark_frame` is in the WINDOW loop alone** -- no headless
  mode calls `survival_frame` -- so nothing checks that a fire's own
  sparks are thrown, or that the group light they cast follows a
  moving torch. `--particle-burst` throws its showers itself, as it
  throws its chips, so it proves the layer and not that caller.
- **A capture ADVANCES the simulation, which is a trap for a still of
  anything short-lived.** It renders sixteen warm-up frames for TAA
  and those frames step the particles, so a still of a landing
  photographed a cloud that had aged most of a life while the shutter
  was open -- which is why dust read as nothing in every `--fell`
  still while 852 motes were alive and in frame. `--fell` freezes the
  simulation for its two shutters now. Every other still of something
  that lives a second or two has the same problem and nobody has
  looked. [Particles and smoke]
- **Only felled wood can throw anything on impact** (and no longer
  dust: a landing raises turf and soil, and nothing at all under
  `kTurfJoules`, where the dust used to be). The rule is the energy
  at a contact (`felling.h`'s `kTurfJoules`, `kDirtJoules`) and would
  serve any dynamic body, but the contact listener only watches the
  felling pieces: creatures, the player and anything a future physics
  feature drops are not watched, so none of them kicks up anything.
  Whoever wants that generalises `PhysicsWorld::watch_contacts` rather
  than writing a second rule.
- **Turf and soil are thrown wherever a tree lands**, with no idea what
  the ground is: a trunk coming down on bare rock or a beach still
  throws grass blades. The biome and the ground cover are both known at
  that point (the foliage bake has the cell), so it is a lookup nobody
  has written, not a missing fact.
- **The carried torch has no model.** `set_torch_anchor` puts the light
  over the right fist and the animator holds the arm up (`Idle_Torch_
  Loop`), and sparks now come off it as off any flame -- but there is
  nothing drawn in the hand, so the light and the sparks come from
  mid-air. A first-person view would want one too.
- **A cloud mote's shading is per-mote, not through the cloud.** Each
  one is lit on its own normal and returns a fixed share of the light
  (`kCloudLit`), so a puff has no self-shadowing and no real depth
  gradient -- the far side of a thick cloud is as bright as the near
  side. That is the honest limit of hard-alpha motes; the medium layer
  (ADR-008 decision 6) is what actually solves it.
- **Particle lights share the ONE light budget, by design** -- built
  (phase 4), and the `spark` row carries one. A kind's live particles are
  reduced on the GPU to one light per GROUP (`"group"`: the centroid,
  lumens summed and capped; or `"each"`, one per particle, a few at most),
  each an ordinary local light taking a slot of `kMaxLights` 256 and
  joining the existing importance sort on lumens over distance squared --
  no reserved budget, so a fire 5 m off beats a spark shower 40 m off with
  no policy to maintain. Thousands of individually lighting particles are
  structurally out of reach, not merely untuned: the clustered forward
  path is O(lights in the cluster) per pixel and 46.5 per lit cluster
  already costs 4.42 ms. Whoever adds emitters that want to light the
  ground en masse needs a different technique (light it from the medium,
  or splat an irradiance volume), not more slots. [ADR-008 decision 7]
- **A group is an EMITTER, matched within two metres, and more emitters
  than `max_lights` share a light.** The CPU puts a burst in the nearest
  group within `Particles::kGroupMerge` (2 m), else a free one, else the
  DIMMEST -- so with the `spark` row's six groups, a seventh fire in
  earshot re-homes the group with least alight and two fires briefly share
  a light hanging between them. Nobody has seen seven fires at once; the
  fix if it matters is more groups, not a different rule.
- **A kind thrown by `on_hit` cannot light, and the loader says so.** The
  hit burst is spawned on the GPU from a collision the CPU never sees, so
  it has no emitter group; the table refuses a lighting kind as an
  `on_hit` target rather than letting one light nothing quietly. Giving a
  hit a group of its own is the work that would lift it.
- **`"each"` is built and nothing uses it.** One light per particle, the
  newest few, found by walking back from the ring cursor on one thread --
  which is why the loader caps such a kind's budget at
  `kMaxEachBudget` (64). It is covered by `--particle-test` and by no
  picture at all: the first thrown torch or dropped ember is what will
  actually exercise it.
- **A group light is a frame or two behind its particles**, because the
  centroid is reduced on the GPU and read back on the light stats'
  contract. Invisible for a shower that lives a second; a long-lived fast
  kind (a thrown torch) would trail, and the fix is the same one the
  carried torch already has -- `LocalLightGpu::moving` and the near
  field's fast-light memory -- which a particle light does not set.
- **An ambient field is visible in the SUN and nowhere else**, by rule.
  A mote with no sun on it has no contrast against the air it stands in,
  and hard alpha (decision 13) spends whole pixels, so one drawn anyway is
  a speck of dirt on the lens -- measured at (45, 59, 59) against air at
  (100, 125, 125). Its coverage goes with `max(shadow, kMoteShadeFloor)`,
  so pollen appears in the beams and in the open and is gone under a
  crown. The floor (0.12) is what an overcast day leaves, chosen by eye;
  snow under cloud is the case that will want a better answer than a
  constant. [ADR-008 decision 5]
- **A field's transport is the MEAN wind, not the gust.** A closed form in
  time is what lets layer C store nothing, and a gust that varies with
  position cannot be integrated without state, so the gust is read at the
  mote's own place and drives its SWAY instead. A gust is therefore seen
  to stir the field but not to carry it downwind in a body, which is what
  a real one does.
- **Nothing in a field is sheltered by anything but ROCK.** `pt_cover`
  (the near field's top surface) thins motes out under a roof, which is
  what keeps pollen out of a cave; the canopy map, which the rain uses to
  keep drops out from under crowns, is not read, so pollen drifts through
  a closed canopy as if it were open. It is one fetch in the same shader
  whenever anyone wants it.
- **Its `where` is a density at ONE POINT, the camera's**, so a field is
  all-or-nothing across a boundary the camera has not crossed: standing a
  metre inside a meadow puts pollen over the whole box, forest included.
  The box is 28 m and biome blends are hundreds of metres, so this has not
  shown; a field whose density varied per mote would need the biome blend
  per mote, which is a world lookup in a vertex shader.
- **Ribbons, trails and beams are not a particle kind.** An arrow's wake,
  a sword arc, a whip, and the magic beams `local_lights.h` already
  anticipates are connected geometry extruded along a path over time: a
  fourth renderer over the same substrate. Additive work, not blocked by
  anything, but nobody should assume particles cover it.
- **Nothing writes motion vectors**, so fast particles will ghost under
  TAA, as the character already does (see "The player character"). Either
  particles get velocity output or they draw after TAA; untried.
- **Smoke past the near field's 128 m volume has no walls and no
  escape route** and falls back to a drifting plume with no grid. A fire
  seen across a valley is a column, not a volume. By design, unmeasured.
- **Fire by day: what is left** (the fault itself is fixed, 2026-12-06).
  Flames, sparks, the campfire's embers and a burning piece's glow
  (a piece whose own light flickers: the candle) were NIGHT nits and
  vanished at noon; they now follow the eye through
  `Renderer::fire_gain` -- middle grey over the fireside night's 0.15
  nits, to the power "Fire by day" (`--fire-day`, 0.9 ships, 0 the old
  behaviour) -- applied by `fire_glow` (shadow.hlsli) and capped by the
  brightest channel at 60,000 nits so the hue survives. What it does
  not do:
  - **The flames themselves are lifted further by day** (2026-12-22, "faint
    orange with opacity"): flame_cards.hlsl takes a `day` from the same gain
    and makes a noon flame opaque, brighter in its body, and a candle's bigger
    with a halo (its nits were already at the target's ceiling). Night is
    untouched. Judged on stills, not in motion.
  - **A noon fire cannot clip like a night one.** The scene targets are
    half float, which holds about four stops over daylight grey where a
    night fire sits seven over its own; at `--fire-day 1` the ember bed
    goes to one flat orange. 0.9 is the compromise, by eye.
  - **The candle's flame (`wick_flame`, 2026-12-07) is judged on stills
    only.** A still flies it through `--burn`'s 1/30 s frames; in the
    window it runs at the frame's own dt and has not been watched. With
    wind it sheds a tongue downwind now and then, which reads as a
    candle in a breeze; in still air it should be one teardrop. Nothing
    asserts it is thrown at all (as for the campfire's flames, below).
  - **A candle's shaded side reads near-black against sunlit grass**
    now that the stick no longer glows: it was so before, under a glow
    worth nothing by day. Not looked into.
  - **The candle's emitter is still its whole box** in the surface cache
    (half its room's light) while only its top face is drawn glowing:
    an 18 cm stick at 120 nits is a lamp the picture no longer shows.
    `--leak-test`'s candle numbers were tuned with it in; taking it out
    leaves an honest 13 lm candle at 4.8x its unlit room and turns
    those checks red.
  - **Smoke reads as a dark smudge over a fire by day**, against a bright
    overcast sky. Not looked at.
  - **No standing guard.** `--shot ... --put campfire x z --burn --time 12`
    against `--fire-day 0` is the A/B, by eye; the shot report's
    `fire by day:` line prints the gain. The lamp panel is deliberately
    NOT scaled (bioluminescence is invisible at noon).
  - The gain is a feedback loop through the meter (a fire lifts the
    exposure that lifts the fire); weak, since a fire is a small share of
    the 10-90% band, and unmeasured in a frame a fire fills.
- **`flame_frame` is in the WINDOW loop alone**, as `spark_frame` is: a
  capture runs neither unless `--burn` is given (which hooks both into
  the still's own frames), so nothing headless asserts that a placed
  campfire throws flames -- `--build-test` 28g asserts only that the
  piece's light is a flame bright enough to have them.
- **The campfire's recipe is free and needs no bench**, on purpose until
  its cost is decided (a costless PIECE is now allowed by the recipe
  loader; a costless item is still refused). It has its own geometry
  through `PieceDef::draw_verts`, a detailed mesh drawn inside a box
  everything else is derived from; a second piece that wants a mesh of
  its own is the point to make that a general model kind rather than a
  second special case. The V key's fires are still a bare light with
  flames and no body.
- **A built piece's face turned from the sun reads near BLACK at midday**,
  scans or not (the build test's own stills show it). The ambient target
  has it lit -- `--post-debug 7` -- and the meter keyed to sunlit grass
  puts a dark wood (luminance ~0.09) in shade four to five stops under
  middle grey. Not caused by the scans; worth a look at how open-air
  ambient on a vertical face compares with the terrain's.
- **The ghost keeps the procedural grain**: it is washed green or red and
  half transparent, and a scan under that would cost the same and show
  little. One line in `build_renderer.cpp` gives it the row if wanted.

## ADR-015 phase 1: `--leak-test`'s flame-wander check

**2026-12-18: it reads PASS (692,152 channels against 9,087 pinned on
2026-12-19, the flame's faces now redrawn from where it has wandered), and
until 2026-12-18 it was measuring the candle's SHADING, not its shadows** --
the shader looked the cube up from its own centre, so no shadow moved at
all (CLAUDE.md, Building, "THE WANDER IS A REAL MOVE"). The
note below is kept for the measurement lesson.

`--leak-test` reads RED since generator_version 23 on ONE sub-check,
which the hut verdict then carries (`ok_dir`): "its shadows swing with
it" counts 159,135 channels moving in 0.1 s against 138,658 with the
wander pinned -- a signal 15% over its own drift floor.

Every lighting number in the same report is strong: the sealed hut
24,973x (the ADR's bar is 40x), a doorway 2,799x the sealed room, the
hall 112x from its middle and 333x from one end, a storey 423x, the
window 203x, the lamp 119x, the candle 7x and its bounce +11%, and the
lamp and candle removals back to the floor to six figures.

CLAUDE.md records this measurement being got wrong three times, always
the same way: a count of moved pixels against a floor that is nearly as
big as the signal. The spawn moving to a brighter, more open site raises
the floor (the clouds, the sea and the ambient field all move between
captures), and the margin was never large. It wants a measurement with
more separation -- the report's own note says each pair must be run
twice and the second kept, which is a workaround for the same
narrowness -- not a looser threshold.

## ADR-015 phase 1: `--nav-report` H2, the stair

`--nav-report` reads RED since generator_version 23 on its stair check:
the shallow stair's top tread is "0.16 m up against 1.00 asked" and no
path reaches it. Everything else in the report is good and some of it is
better than before -- 54 tiles all built, **100.0%** of dry ground under
35 degrees on the mesh (97.8% before), the mesh 0.46 m clear of every
trunk, the hut walked into through its doorway.

**The tread is not buried, and the number that says so is that BOTH
stairs read the same 0.16 m** -- the 1 m climb and the 2 m climb alike.
Burial would show the taller stair standing proud of the shorter one;
one height for both is the GROUND being measured, so the navmesh is not
forming on the treads at all at this site.

Placing the stair on the highest ground under its footprint, which is
what --build-test's hut deck now does, was tried and moved it 0.21 ->
0.16 m: neutral, so it was taken out again rather than left in as
unexplained code.

The pattern worth naming, because this is the third: **several engine
guards stand a structure on whatever ground the spawn happens to give
and assume it is flat.** The hut's deck was laid tile by tile at four
different heights; 26b's ratio depends on how much light the doorway
admits; this stair wants ground that does not fight Recast's ledge
filter. They were all written against a spawn in a closed, level wood
and the inverted world puts the spawn on a rim island. The fix is for
those guards to level or choose their ground -- a flat site, or a dig --
rather than for the world to keep providing it.


## ADR-021 phase 1: the creature tests bisected (2026-12-16)

Seen on v38 and bisected across v34 (main), v35, v36 and v37:

- **`--nav-report` H2 (the stair) fails on v34 already**, as the entry above
  says -- not ADR-021's. Still the guard standing a structure on whatever
  ground the spawn gives.
- **`--move-test` passed at v35 and v36 and failed two checks from v37**
  (the ring rebalance moved the spawn into a wood). One was a REAL fault: an
  off-physics walker's 2 cm slide along the mesh clamped on a polygon edge
  (Detour's moveAlongSurface searches neighbours within half the step's own
  length) and froze for a minute while a 6 m slide from the same point
  crossed it. Fixed in locomotion (the slide looks a metre ahead and takes
  only the frame's step of it): check C 26.3 m in 17.8 s. Its route choice
  also now refuses a path over 1.5x the straight line.
- **Still RED: the head-on pair 70-90 m out at (45, 2145) -> (59, 2160)**.
  The two meet in a narrow gap beside what looks like a trunk stamped into
  the mesh, one sidesteps INTO it (its sidestep point lies past an edge it
  cannot cross) and they never pass. `BIOMES_MOVE_SKIP=1` / `2` takes the
  next bearings and both pass. A limit of the avoidance steering in a
  narrow corridor, not of the slide; not fixed.
- **`--combat-test` E3** (a joint thrown at the player from 3 m is not
  caught) fails at v37 with or without the locomotion change: another guard
  on the spawn's ground, not investigated.
- Instruments added: `--move-test` prints check C's route, the path's
  corners, where the walker stopped and the mesh along the way;
  `BIOMES_LOCO_TRACE=1` writes every creature's steering state four times
  a second to `build/loco_trace.txt`.

## Mining, capabilities and breath (ADR-015 phase 7; built 2026-12-15, what is left)

A pick breaks an ore node and the Gift grants `dive` (CLAUDE.md, "Mining,
capabilities and breath"). What it leaves:

- **Not yet played in the window.** `--survival-test` B6 swings the pick
  through `g_swing` and `land_swing`, the window's own path, at a real
  node; nobody has walked to one, mined it by hand and smelted the ore.
- **Smelting is instant**, a wood of fuel a bar, at a furnace that never
  goes out. No charcoal, no kiln, no time, no fuel block on the furnace.
  Coal is placed (layer 9) and used by nothing.
- **Ore reads as tinted rock, not as ore** (the entry below), and grass
  grows through a node's footprint, so a 2 m copper node -- the one 41 m
  from seed 0's spawn -- is mostly hidden in a meadow. A node a player
  cannot see is a node they cannot find.
- **A node SHRINKS uniformly as it breaks**: no fragments, no cracks, no
  pieces knocked off the mesh. It reads as "smaller", not as "broken".
- **Tin is dived to but never MINED by a test**: `--dive-test` takes the
  real physics to the nearest tin bed and back with and without the Gift,
  and swings nothing. Meteoric iron, in crater floors, is visited by
  nothing. The `needs` refusal is tested on copper with its look edited for
  the moment (no shipping ore asks for a capability a player can get).
- **The golden hash cannot see tin**: v34's `shore_within_m` moved which
  tin beds exist and every golden seed hashed the same, because the pinned
  rock sample (24 sites, boulders and outcrops) holds no tin bed. CLAUDE.md's
  own rule -- a layer whose features are smaller than the hash grid must be
  pinned by its buffer -- applies to the site-bound ore kinds and is not
  done; validate's rocks check only asserts that tin GROWS.
- **A deep channel carries the deep sea's waves**: the wave layer is
  weighted by the GENERATED depth, and an 11 m aqueduct reads as 11 m of sea
  however enclosed it is, so some swell runs along a drowned channel inland.
- **`--move-test` G, a creature's swim, FAILS** (found 2026-12-15): the
  swimmer reaches its goal over 6.1 m of water with its feet 2.33 m under
  where it floats at 1.35. Not this phase's: identical with the dive regime
  off (`BIOMES_NO_DIVE=1`) and with the site stamps off
  (`BIOMES_L0="site_stamp=0"`); CLAUDE.md records this swim at 3.7 m of
  water, so the course moved at some earlier version. Not investigated.
- **A diver hovers**: with no input it holds its depth anywhere, which is
  what makes working a channel's floor possible and is not buoyancy.
- **The dive is the player's alone**: creatures pass no dive intent and
  float as before.
- **`RecipeTable::reachable` cannot see tools**: copper ore is a `world`
  item, so the furnace reads as reachable whether or not a pick can be
  made. Decision 0's capabilities exist now; a tool-reachability rule does
  not.
- **Five capabilities are names without verbs**: `carry_hot`, `grapple`,
  `ground_lightning`, `work_steel`, `aegis_ward`. Fulgurite and the aether
  seam need the last, and nothing grants it.
- **Breath has no waterline**: it follows the ear's under-water test
  (-0.15 m), so a swimmer bobbing at the surface spends and refills it in
  turns. It is not saved (a character comes up full), and a creature has
  none.
- **The copper tools' numbers are first guesses**: the pick's 22 and 34, the
  copper axe's 70 (median 3 swings round the spawn, against the stone
  axe's 4). Nothing measured them as play.
- **Picks do not wear out**, like every other tool.

## The pick digs the ground (built 2026-12-19; what is left)

A pick swing that strikes nothing else digs half a metre where the
crosshair meets terrain, no deeper than its `dig.depth_m` under the
ORIGINAL surface (CLAUDE.md, "Mining, capabilities and breath"). What it
leaves:

- **Not yet played in the window.** `--survival-test` B7 drives the
  window's own swing (`g_swing`, `land_swing`) from a third-person eye and
  down a shaft; nobody has dug by hand.
- **Protected ground is a hook with nothing in it**: `dig_refusal` is the
  one place a refusal goes, and today it only asks the depth. A site's
  pad, the hermit's world-owned hut and the shrine can all be dug under.
  Nor is a STRUCTURE told the ground went from under it (its `grounded`
  goes stale, as for the jackhammer).
- **The navmesh rebuilds round every dig** (~350 ms on a worker). Fine at
  one half-metre dig a second; a hoe levelling a disc, or a bigger pick,
  will want the rebuilds coalesced.
- **The depth search is approximate past 2 m, on purpose**: a 1 m grid to
  4 m and a 1.5 m grid beyond, its error centred, so a floor lands within
  about half a metre of a pick's limit either way (the copper pick's test
  shaft stops at 8.42 m). Measured on a flat patch with the air straight
  above; air off the axes (a hillside, a cave wall) can be off by a little
  more. A refusal costs 1.0 ms at 4 m and 2.2 ms at 8 m on one core, once
  a lattice point; 16 m, the loader's cap, would be ~8 ms.
- **Pick holes are BLOCKY, by the lattice**: a 0.5 m sphere on a 0.5 m
  lattice is one voxel, so runs of swings carve 90-degree steps half a
  metre tall, and surface nets draws them as faceted shelves. Their TEXTURE
  is fixed (the crease normal, 2026-12-20); the shape is not, and a pit
  cleared methodically reads as a clean square cut, which is fine. 0.75 m
  digs were tried for a still and read just as angular, only coarser.
- **A SMOOTH UNION WAS TRIED AND DROPPED (2026-12-20)**: the polynomial
  smooth-min in `plan_sphere`, a tool's `dig.blend_m`, judged on
  `--shot ... --dig-pit x z half depth` (a 2.5 m pit, 1.5 m deep, cleared a
  layer at a time). Blended against EVERY point -- with the fillet scaled
  by the angle between the two surfaces' gradients, so one surface twice
  does not creep (smin(a, a) is a - k/4) -- it took 146 swings to 95 (each
  dig pulled its neighbours through zero), left the pit irregular, and cut
  a grid of thin dark SLITS in its floor: at a 0.5 m lattice, lattice
  points pushed patchily just under zero are drawn as slots. Blended only
  against ORIGINAL ground (no creep possible, no slits) it touches only the
  rim, by at most k/4 -- 25 cm at the 1 m the edit band allows -- and the
  pit came out indistinguishable from the hard union. Rounding at this
  scale wants a finer lattice or a sharp-feature mesher, not a blend.
- **The fins at a pit's rim -- FIXED (2026-12-20), with a residue.** A dig
  centred on a lattice point leaves its equator's ring at exactly zero
  (d - r), which the mesher counts as air; where the original ground lay a
  few centimetres over the next lattice layer, the point above such a ring
  point stayed barely rock with sky over it -- a shelf one point thick over
  the hole, drawn as a fin. `plan_sphere` now CRUMBLES it: a point the dig
  opened at or below its centre, with rock straight above and air above
  that, takes the rock with it (`BIOMES_DIG_NO_CRUMBLE=1` is the A/B). On
  the engine's own pit lattice an offline surface-nets replica counts 7
  triangles off their vertex normals or facing down before and 1 after; on
  synthetic relief 44 -> 2 and 45 -> 1. Two things were tried first and
  were WORSE: the ring a hair on the rock side (the ground round the pit
  dropped half a metre and folded: 34-77 undersides), and other dig radii
  (under 0.5 m `keeps_roof` refuses the top layer, over it every dig clears
  its neighbours). A second rule -- a ring point under REAL rock is rock by
  a hair -- bought 45 -> 34 on steep relief only and is not shipped. What
  is LEFT: where the ground lies a couple of centimetres over the dug top
  layer, the rim is a 45-degree chamfer facet, rock-textured and in shade,
  which at a corner reads from above as a dark wedge (`--dig-pit 378 333
  1.25 1.5`, the +x corners). That is the lattice's nearest to a right
  angle, not an overhang.
- **A still's vegetation moves with the MESHER's source**: changing five
  lines of surface_nets.hlsl (2026-12-20) left terrain identical without
  trees and grass, and moved the trees' and the grass's sway in the same
  still by up to 89 levels on 12% of pixels -- deterministically, each
  version against itself 3-10 pixels apart, a cold shader cache no different.
  So something in a capture's warm-up that advances the wind or the sway
  depends on the mesher's work. Not a play issue (the window runs on real
  time); it does mean any A/B of a meshing change must be shot with
  `--no-trees --no-foliage` or it measures the wind.
- **A body's near-field light is blended per PIXEL** (`NF_BLEND_VIS`,
  2026-12-20): 8 visibility loads and 64 bit tests a pixel, 0.86 -> 1.74 ms
  at 4K with the character filling 40% of the frame in a cave (the worst
  case; at the usual camera distance a fraction of it). A body's ambient
  is low-frequency: per VERTEX it would be smooth and nearly free, as the
  trees read the canopy. Terrain still reads one voxel's mask, so a wall can
  step where a probe turns visible between voxels; none showed in the cave
  that found this.
- **A one-voxel shaft is a pinhole**: half a metre a swing straight down
  leaves a hole about a voxel across, which the grass bake bares a metre
  square round. Widening a pit is a swing per lattice point.
- **A thrown stone is boulder-sized**: a drop is drawn at the one global
  `drops.size` (0.85 m), so a stone -- and every copper ore lump before it
  -- reads as a rock the size of a forage boulder. A size per item, or per
  drop shape, would fix both.
- **An open pit's floor wears the biome's surface ground**: a floor under
  a ROOF is already rock (mesh.hlsl, by the near field's top map), and the
  grass is already bared over any dug column, but a pit open to the sky
  keeps the meadow's soil scan however deep it is. The `dug` flag already
  reaches the pixel shader (the shore's wet band reads it); a per-biome
  SUBSOIL (a dirt or gravel scan for the first metre or two, the biome's
  rock below) would want the mesher to pack how far the surface sits inside
  the generated rock, not one bit. Deferred as presentation (2026-12-19).
- **The yield is one item a dig**: no soil, clay or sand by biome, and
  nothing from digging soil. The hoe's raise (when it comes) is meant to
  spend stone.
- **Not built, decided (2026-12-19)**: buried ore, as layer 9 MESHES
  arranged to read as a voxel structure (Valheim's way), not an ore field
  in worldgen; and the hoe -- level, raise for stone, and paths through
  the edit store's material byte, which is saved and read by nothing.

## ADR-015 phase 3: the trace bar has 20% of headroom

`validate`'s rocks check allows a kind a trace of up to 5% of its own
busiest biome in a biome that does not grow it, and the shipping table's
worst is **fulgurite into taiga at 4.0%**. That is a pass with a fifth of
the bar to spare, and it is the number to look at first when a rarer kind
is added or `rocks.blend_sharpen` is touched.

Two things were measured and neither explains the leak:

- **It is not mostly the density blend.** Dropping `blend_sharpen` from 2
  to 1 -- which widens every kind's reach across a border -- left the
  check passing over 200 seeds.
- **It is not small-sample noise at 200 seeds.** The check withholds
  judgement on a reading inside two of its own standard errors and
  withheld none at 200 seeds, so every figure there has power behind it.

The likely remainder is the CREDITING, not the placement: validate
samples a cell and credits the instance to the dominant biome at the
cell's CENTRE, while `rock_at_cell` places it at a jittered point and
credits `RockInstance::biome` to the dominant biome THERE. Near a border
those differ, and the coarser a kind's grid the further the jitter
reaches. Nobody has measured that split.

## ADR-015 phase 3: ore reads as tinted rock, not as ore

An ore node is drawn as an outcrop in its kind's `look.tint` -- the
biome's own rock scan multiplied by a colour, eight bits a channel in the
instance's one spare word. It is enough to tell copper from bedrock at a
few metres and it is not a mineral: no veins, no crystal faces, no
glitter, no emissive on the aether seam, and nothing that says at a
distance "that rock is worth walking to". The mesh family is a row's
`form`, so a real ore mesh is a new form and new code in `rock_mesh.cpp`,
which is the shape the layer was given for exactly this.

Measured, the tint does reach the shader: boulders tinted blue move 218
pixels by up to 80 levels in a frame with three rocks drawn.


## ADR-015 phase 4: the sites' GPU path (BUILT; what it costs and what is left)

The sites are on the GPU since 2026-12-08, so the drawn and collided ground
carries them. The records ride in the RIVER buffers after layer 5b's flat
sites -- the mesher's root signature is at 60 of 64 DWORDs, so there was no
new root UAV to be had -- and `real_apply_sites` in
`engine/field/real_field.hlsl` applies them where `terrain_height` does.

What is worth knowing if this is touched again:

- **A site is not two float4s.** It is a HEADER entry (marker -2) carrying the
  middle, footprint, shoulder, level, floor and stamp kind, a PARAMETER entry
  after it, and one entry per polyline segment, laid out consecutively. Only
  the header goes in a bin; the rest is found from it by index.
- **The three stamp verbs were already dual-compiled.** `site_level`,
  `site_bowl`, `site_terraces` and `site_seg_distance` live in
  `worldgen/shaders/field.h`, so the shader calls the same functions
  `world.cpp` does and only the records had to be moved. That is ADR-001's
  line doing its job: the index question stays in the caller, every metre
  comes out of the dialect.
- **`real_field.hlsl` HARD-CODES the SiteStamp values** (3 trench, 4 bowl, 5
  terraces) because a shader cannot include `archetypes.h`. A `static_assert`
  in `world_gpu.cpp` fails the build if the enum is reordered, rather than
  letting the GPU draw a crater as a pad while the CPU draws a crater.
- **The continuation marker (-3) is defensive and nothing reads it.** Only
  headers are binned and `real_apply_sites` walks a site's run by index. It is
  there so a stray entry in a dump says what it is, and so binning a
  continuation later cannot quietly make it a river segment of width zero --
  which could not carve but could win the nearest-channel search.

**Measured** (`engine.exe --probe-field --probe-at x z`, the GPU's density
against the CPU's over one chunk's 729 corners). Before: 2.27 m at a shrine,
7.98 m at a crater, 6.37 m at an aqueduct. After, over all five stamp kinds
and two controls:

| | pad | sunken | trench | bowl | terraces | none | control |
| --- | --- | --- | --- | --- | --- | --- | --- |
| worst (m) | 0.000164 | 0.000082 | 0.000015 | 0.000162 | 0.000086 | 0.000353 | 0.000053 |

Which is the tolerance the two sides have always had. **Cost: none
measurable.** Walking the shipping world 6.53 / 6.69 ms against 6.53 / 6.71
with `BIOMES_L0="sites=0"`; a flight over the crater field, which is where
the bins actually hold sites, 5.29 ms mean / 4.84 median against 5.34 / 4.90.
A bin holds at most one site, and a site is one header and up to eight
segments.

**What is left**: the ashlands chunk's residue is 0.0014 m where the control
is 0.00005, and that is the TERRAIN's own float error at a 35 m base and an
85 m amplitude, not the stamp -- measured by turning the stamps off on both
sides, where the same chunk reads 0.0020. Nothing to do; it is noted because
the number looks out of family until it is explained.

## ADR-015 phase 4: a stamped pad is not level in 3D -- FIXED (v44 sites, v45 flat sites)

**v44 fades layer 6's overhang out over every STAMPED site's footprint and
shoulder** (field.h `site_overhang_keep`, CPU and GPU), and validate's
`sites` line reads **0.25 m** of 3D relief over a pad where it read 25.00 m.
**v45 does the same over layer 5b's FLAT sites**, pad and shoulder (through
`flat_site_at` on the CPU and the flats' own entries in the river bins on
the GPU, gated on the same `site_flatten`): `flat sites` reads **0.00 m**
where it read 4.25 m. What is below is the record of the finding.


`terrain_density` adds layer 6's overhang term ON TOP of the height
`terrain_height` returns, so a site pad level to **0.000 m** in the
heightfield carries **24.25 m** of relief when the real surface is marched in
3D. Decision 6 called this unmeasured and it is measured now, with a control
that is the point of the reading: layer 5b's own flat sites, shipping for
eight versions and level to 0.000 m by the same test, read **4.50 m**.

So this is the generator's own behaviour and not something layer 11
introduced; layer 11's figure is larger only because its kinds sit in
ashlands, olympus and badlands, whose overhang terms dwarf the meadow, forest
and wetland the flat sites grow in. Nothing suppresses layer 6 over a stamp
and nothing should until someone decides what a terraced temple on a crag
ought to look like -- but a site whose whole POINT is somewhere to build (the
cold forge, the sky-temple) will want it suppressed, and the lever is a
per-kind fade on `overhang_strength` inside the footprint, which is a field
change and so a generator version.

Measured by `validate`'s `sites` and `flat sites` lines, which both print it.

## ADR-015 phase 4: the sites' two unassertable readings

Both are printed per kind by the `sites` check and neither is a bar, because
decision 6 places by BIOME and never by landmass:

- **How many of a kind are on the SPAWN'S OWN landmass**, and the nearest on
  foot. Tier 1 is fine by construction (the shrine is anchored to the spawn),
  and tiers 2 to 5 are mostly across water: drowned_aqueduct 3.1 of 8.1 a
  seed, drowned_temple 1.5 of 3.5, meteor_crater 2.5 of 10.0, cold_forge 1.1
  of 3.5, war_temple 0.9 of 3.5, **sky_temple on foot on 11 of 200 seeds**.
  That is a progression question for phases 5 and 6 rather than a placement
  bug -- a boat is tier 2's own answer -- and it is visible now instead of
  being discovered when a tier stalls.
- **Which relax rung a kind used.** `spread` is measured only on the seeds
  that used none, so a count met by dropping spread cannot pass the count
  check while defeating the spread check beside it. The shipping table
  relaxes the drowned temple on 139 seeds of 200 and the war temple on 151.

## ADR-015 phase 4: a shrine on 198 of 200 seeds, not 200

Decision 6 wants a satyr shrine within 1.5 km of spawn. The anchored pick
takes the nearest candidate inside `[min_m, max_m]` on the spawn's own
landmass, and widens past `max_m` and then off the landmass in RECORDED
rungs rather than failing silently. Measured: within 1.5 km on **198 of 200**
seeds and on the spawn's own landmass on 198, worst **2040 m** against the
3000 m bound the check asserts.

The two that miss start on a landmass too small to hold one -- 47 seeds in
200 start on fewer than sixteen cells. The levers are all data (a wider
`anchor.max_m`, a looser `max_slope` on the shrine, or a spawn criterion that
refuses a bare islet) and none was pulled, because 2 km on foot is a fine
opening and tuning the table to make a bar green is how a bar stops meaning
anything.

## ADR-015 phase 4: the site stone is rubble, not architecture

`shrine_stone`, `ruin_block` and `basalt_column` make a site visible for three
data rows and no engine code, by reusing layer 9's mesh families, tints,
streaming, colliders and draw. What they are is a SCATTER ON A GRID inside the
site's footprint -- so a shrine reads as a ring of pale stones only in the
sense that stones are there, and a ruin as rubble rather than as walls.

A deliberate arrangement (a stone circle, a standing lintel, a broken
colonnade) wants one of two things, and neither is cheap: worldgen placing
ADR-009 construction pieces, which it may not -- structures are engine-side,
saved, and the field function may not read world state (invariant 5) -- or a
mesh family of its own with a per-site layout. Both wait until a site MEANS
something, which is phase 5.

## ADR-015 phase 4: what else is not done

- ~~`game/data/sites.json` does not exist.~~ **Built in phase 5** (below):
  the table, the `offer` / `read` verbs at a site, and the script that hears
  them. Who is SUMMONED where is still phase 6.
- ~~Nothing harvests tin or meteoric iron.~~ A pick does since phase 7:
  tin lies 11 m down, which the `dive` Gift's breath makes workable (the
  phase 7 entry).
- **A site does not keep caves off it, only the other way round.** Layer 11
  runs after the caves and gives way to them, because the cave layer carries
  a density GUARANTEE and the sites do not. A site rejects any footprint with
  a cave capsule under it, which is conservative: a crater 7 m deep over a
  tunnel 40 m down is refused for nothing.
- **`per_km2` is a candidate GRID over the disc, not a realised density over
  land.** The ruin's 1.5 realises as 47.3 a seed, which is decision 6's "~1
  per 2 km2 of land" over 96 km2 -- but the two numbers are not the same
  thing and the row has to be tuned against the measurement, as it was.
- **The anchored pass costs every world a spawn search.** `build_world` now
  calls `find_spawn` (about 91 ms a seed), which the metrics loop was paying
  anyway but the adjacency check's 200 builds and the contact sheet's 64 were
  not. It is part of why the harness is 80.2 s against v24's 51.3.
- **`site_reject`, `site_cands` and `site_overlap_seen` are diagnostics on
  `SeedWorld`** that the engine carries and never reads. They are small
  (nine ints a kind) and they are what `--site-reasons` is; a leaner build
  would drop them.

## ADR-015 phase 5: the save split and the progression API (BUILT; what is left)

CLAUDE.md's "Saves and progression" has what was built. What it leaves:

- ~~No save on quit and no autosave.~~ **Built 2026-12-13** with the main
  menu (CLAUDE.md, "Saves and progression"): a session saves itself on a
  timer, on Save and quit, and when the window closes.
- ~~No bed and no explored area.~~ Both are built: the explored map with
  ADR-016 phase 2, the bed on 2026-12-13 (`Survival::set_bed`), each a
  per-world record on the character keyed by the field id.
- **A KNOCKED tree's butt can roll off its own stump** (found 2026-12-10
  fixing `--fell` phase 9). A knocked tree is a free body sitting on its
  stump's static capsule, whose top is a dome: thrown across its lean, a
  14 m tree went straight to 45 degrees and then its butt slid 0.8 m off
  sideways and the trunk swung 86 degrees round. A CUT tree is hinged and
  never does it, and phase 9 now cuts; but `--fell-chain`'s knocked
  trees and the breach's blast throw trees exactly this way, so a falling
  wood can still turn aside on its own stumps. A flat-topped stump (a box
  or a convex hull, not a capsule) is the likely fix.
- **`--particle-burst`'s night pair is lit LIME GREEN** (found 2026-12-10).
  The mode jumps the clock from 14:00 to 23:00 between captures, and the
  ground and canopy come out bright saturated green where a plain
  `--shot --time 23` of the same place is properly dark: daylight's bounce
  (green, off grass and leaves) is carried across the jump in something
  that the "a jump of the light starts over" rule (The near field) does not
  reset. The check it hosts passes regardless -- the sparks over it are
  7,504 pixels against 250 -- but a still is lying about the night, and
  anything else that jumps the hour may be too. Not investigated.
- **ADR-015 phase 6 leaves four things** (2026-12-10). The Gift (Naiad's
  Breath) grants `dive` since phase 7, which lifts the breath limit from
  20 s to 60 -- what working tin 11 m down takes (`--dive-test`). A large creature's PHYSICS
  body is the player's own capsule -- `Locomotion` calls `add_walker` with
  no size -- so the Satyr Lord is drawn and struck at 2.4 m and collides
  at 1.7. Where the ring meets the ground near sea level the bolt's outer
  crater floods (water is every bit of air under sea level) into a pool in
  front of the passage's mouth. And the offering's recipe is temporary,
  wood and strawberries, until something provides horn, hoof and honey.
- **`discover_m` is one number for every site kind** (ADR-016 phase 4).
- **A map ping is the player's alone and stands on the GENERATED ground**
  (2026-12-23): over a deep pit or a tall building its icon is at the old
  surface. There is no one to share it with until there is networking.
- **One player.** Every verb takes a player id and `players_within` answers
  rather than assumes, but the engine has one, id 1, and a character name
  given on the command line.
- **Only the player's swing raises `on_creature_killed`.** It is the only
  thing that kills a creature today; a falling tree that kills one, or a
  creature that dies some other way, will need the same call where it
  happens.
- **`Survival::new_game` sets the clock**, because it is a new GAME. A new
  character joining an EXISTING world (the multiplayer case) must not use it
  as it stands, or it puts that world back at the start hour. Found by the
  carry test's own ordering, not by a player.
- **Journal timestamps are in the clock of the world they were written in**,
  so a character carried to a second world has entries dated by the first
  world's day. Harmless while the journal shows them as a log; worth knowing
  before anything sorts or compares them across worlds.
- **A prepared crater's staleness is "anything wrote the store"**, coarser
  than decision 7's per-brick test: a jackhammer bite a kilometre away
  during the fight throws the plan away and the kill pays the full dig
  (~130-170 ms on the worker at 90 m, which lands under the flash anyway).
  Exact staleness is a per-brick stamp compared against the plan's box.
- **Only the shrine interacts.** The other boss sites' offerings, and which
  ruins hold a tablet, arrive with phase 6's items; `satyr_offering` is in
  items.json with no recipe, so `--give satyr_offering` is the only way to
  hold one.
- **The legacy fallback reads the old flat save only while `build/saves/`
  holds nothing for this world and character**, and never deletes or
  migrates it. Once F6 has written the new layout the old files are simply
  never read again.

## v27: the ring, the start, and the guards that moved with them

**The guards built at the spawn all moved, and none of it was a fix.**
`--build-test` reads 2 failures where the brief's known-red baseline is 5
(21a, 21b and 32c now pass), `--nav-report`'s H2 stair now PASSES while its
DOORWAY check fails instead, and `--leak-test` reads 2 reds where v26's own
world -- reproduced with `pocket` 0.15 and
`BIOMES_L0="wall_noise=0,shore_spawn=0"` -- reads 3. Every one of those
subjects is built at the start, and v27 moved the ground under it. They
still want subjects of their own rather than numbers retuned to suit each
new world, which is the same thing phase 1 recorded about them.

**What IS v27's own**: `--build-test` 31c's drift floor went 96,733 ->
104,232 pixels, because the ring's mist drifts on the weather's clock and
the wall is in that frame. The mode holds it off now
(`FogMap::wall_mist_scale`, thrown before the map bakes), as it already
holds the clouds and the ambient field off. Any other still with the ring
in frame has the same confound and nobody has looked.

**What is left**

- **The crest noise is ONE BAND**, 22 m over a 120 m period with four
  octaves, so the finest thing on the top is about 15 m. Below that the
  scans' normal maps and POM carry it, as they do on any terrain. A second
  finer band would want the same treatment layer 4 gives `detail_fine` --
  its own period and amplitude, bounded by the same half-period rule the
  loader now enforces.
- **"Following the biome's own rules" was simplified to the wall's own
  fbm.** The ask was for a top that reads like the terrain around it, and
  reusing the blended biome profile would have meant a RELATIVE crest,
  which is the closure failure v23 measured (2759 places, 108.5 m at
  worst). A one-sided fbm is closed by construction; matching the local
  biome's character would need its profile threaded into `wall_apply` and
  a proof that it can only add.
- **The minimum walk to the ring moved hardly at all**: 280 -> 291 m over
  60 seeds, where the median went 1061 -> 1385. `pocket` moves the median
  and barely touches the tail, so a seed that starts close still does.
  Making the TAIL the thing that is tuned means a spawn criterion on the
  distance to the ring, which is a rung on the relax ladder and a
  different change.
- **The ring's mist is baked, so it cannot follow the weather.** It is in
  the per-seed `FogMap`, so it does not thicken in rain or thin in a gale
  the way the valley layer does; and the switch is read at bake time, so
  nothing can turn it off mid-session.
- **`--leak-test` has no A/B for the ring's mist in its own report**, and
  the two reds above were diagnosed by hand with `--no-wall-mist` and a
  restored world rather than by anything the mode prints.

## v28: the start's clearance from the ring

`far_from_wall` with `min_m` 800 puts a FLOOR under the walk to the ring,
which `pocket` could not: a share of land outside the ring moves the
median and promises nothing about the seed that starts closest.

**What it does not do: tune one seed.** The candidates along a bearing are
DISCRETE, so the threshold chooses a floor over the population and the
seed itself lands on the first candidate past it. On the engine's seed 0
that is 558 m at a threshold of 400 and 1454 m at 600 or 800, with nothing
between -- so raising the number by 200 m moved that seed by 900. Anyone
tuning this by eye on one seed will conclude the dial is broken.

**`--build-test`'s subjects HAVE ground of their own now, and what was
left is three genuine faults.** They had been a weathervane for wherever
the spawn landed: three world moves in one session each reshuffled which
of them passed -- 5 failures before v27, 2 after it, 5 again after v28
with a THIRD set -- because every subject was built on whatever the start
happened to sit on, and the site search took the flattest of 24 points on
one 9 m ring however bad it was (0.73 m of relief over 5 m at v28's
spawn, a 15% grade). `level_pad` cuts them a pad instead, as `--overhang`
phase B digs its own ceiling, and the ground-dependent failures are gone
on every seed tried: seed 0 **5 -> 1**, seed 1 **0**, seed 7 **4 -> 2**
(`BIOMES_BUILD_PAD=0` is the A/B). What survives is world-independent and
NOT retuned:

(Both of these were mended on seed 0 on 2026-12-27, "The failing tests, mended"; seed 7 has
not been run since.)

- **25f** (seed 0, 816,691 of 921,600 pixels bit-identical, worst 7
  levels against a bound of 2). The drift floor is 0, so the two captures
  are exact, and `cs_lm_fill` writes `float4(0, 0, 0, lm_fill)` -- rgb
  zero -- so at the flat 1.0 the shading arithmetic either side really is
  `ambient * 1 + albedo * 0`. Something other than the multiply differs
  between reading the atlas and not reading it. It passes on seed 1, so
  it is scene-dependent rather than constant.
- **26b and 31c** (seed 7). Both fail with the pad and WITHOUT it, so
  they are not the pad's. 31c's own drift floor is **917,756 of 921,600
  pixels** -- the whole frame moving between two IDENTICAL captures --
  which makes the check VOID there rather than red: it excludes drifting
  pixels, so all of them are excluded and it measures nothing. The
  exposure is pinned at EV100 13.5 and the clouds, the ambient field, the
  wall mist and (since this change) the weather are all held off, so
  whatever is unsettled on that seed is none of those. A check whose
  exclusion can swallow its own subject should say VOID, as the engine's
  other reports do, instead of FAIL.

**The pad is a CUT to the lowest ground over its own footprint**, so a
32 m pad on 4 m of relief leaves a shelf with a 6 m fillet round it
rather than a flat world. Nothing has looked at whether that lip is close
enough to any subject to matter; it is 6 m of rounded slope outside the
pad's own edge, and every subject sits well inside.

**It costs about 7.5 s a pad** (841 digs for the 32 m one, then 240
frames of settling so the cut reaches the mesher and physics), and the
mode runs five of them: `--build-test` went from 80 s to about 95.
Nothing bounds the settle by asking whether the chunks have landed -- it
is a fixed frame count, chosen because 8 frames left every ghost refusing
to stand on ground that was no longer there.

**The one-seed cost of the floor is not recorded anywhere a player sees.**
A seed whose bearing is sparse can be pushed a kilometre further out than
the floor asks for, which is a longer first walk than the criterion
intends; `validate --spawns` prints the walk per seed, but nothing reports
how far the criterion MOVED the point, as `shore_move` does for v27's
projection.

## ADR-015 layer 1b: the ring's 3D face (v29)

**NOT A GAP: the apron is 18 m under a 284 m cliff ON PURPOSE.** Real
talus runs a third to a half of the cliff's height, and v30 shipped a
twelfth of it. That was first written down here as something to unlock
later; it is a DECISION, and the reason is narrative rather than
geological -- a cliff with too little debris at its foot reads as a thing
that was PUT there rather than one that weathered into being, and as one
that has been standing a long time without shedding much. The ring is
exactly that: ADR-015's wall is artificial, and the apron is the quietest
way the ground says so. Anyone enlarging it should know they are trading
that away.

What it costs, so the trade is visible: `kTalusMaxSlope` keeps the foot at
or under 1.0 (at 0.71 a 100 m apron needs 170 m of run), and the ring's
claim grows by the apron's whole reach, so every metre of run is a metre
of candidate ground taken from trees, rocks, forage, the flat sites and
layer 11 -- the sites layer already paid for 42 m of it. If a taller apron
is ever wanted, the route is the apron applied BEFORE the site stamps so a
pad cuts into the rubble instead of floating on it, which is a change to
`terrain_height`'s ordering (`wall_apply`'s own comment explains the
ordering is there so the ring dams what it crosses rather than filling the
interior).

**The blocks are the plain `boulder` mesh.** A shattered cliff drops
slabs: flatter, with fewer and deeper cuts, and lying on their broad
faces. `rock_mesh` already makes boulders by cutting icospheres with
random planes, so a slabbier aspect and a lower cut count is a parameter
on that family rather than a third one -- but it would need a `form` of
its own, and nothing yet varies a form by its row.

**At a few hundred metres the apron reads as a smooth gravel ramp.** The
blocks are sub-pixel past ~300 m and only the material carries it, so the
thing that says "rubble" close up says "sand" from the far side of the
lake. The ring's own `ground_scan` (Gravel040) is doing all the work
there; what it wants is either a coarser far scan of its own through
`rock_look`'s far layer, or relief in the apron itself at the 5-20 m band,
which the modulation deliberately does not have (two octaves, for the
gradient reason above).

**The plan-scale form is bounded by the taper's 22.5 m run.** The cut
moves the face within the skirt and no further, so the ring cannot have a
100 m promontory or a bay: at any height the cliff line stays inside
`half_width`. That bound is what keeps every exclusion exact and is worth
the trade, but it means the big in-and-out of a real coastline can only
come from `wander_m`, which may not fade with the voxel (it moves the
RADIUS, and the skirt turns a metre of radius into 12.6 m of height) and
so is stuck at a 600 m period.

**Strata are FORM but not COLOUR.** The ring has its own rock since v29
(`wall.material`: a hard grey cliff over a gravel scree, one more
materials row the engine reads after the seabed's), so "the rock reads
sandy" is fixed -- but the bedding the 3D carve cuts has no colour
following it. A real layered cliff reads by its bands as much as by its
ledges, and `rock_look`'s own "strata and streaking as procedural colour
over a cliff" has been on this list since the hex-tiling pass; the ring is
now the place that most wants it, and it would be unique per cliff by
construction. The material is also ONE row at every distance: the hex
tiling and the far rock layer vary it with the pixel footprint, which is
what carries it from 20 m to 1.4 km, and nothing switches to a different
photograph for the far view.

**A few shadowed hollows remain at the foot of the face.** At `keep` 0.45
the gullies no longer eat to the base over most of the ring, but where the
ground under it falls away they still cut small pockets whose insides are
in the cliff's own shade: real geometry, correctly lit (both the
heightfield GI and the near field were cleared by A/B, and cracks stay 0),
and they read as flat dark blobs with hard silhouettes. Raising `keep`
further flattens the face itself (visibly so by 0.65). What it really
wants is a cap that tapers over the last few metres before the foot, as
`kFaceRim` does at the rim -- one more smoothstep in `wall_face_carve`,
and another hash move.

**FIXED in v30: `claimed_distance` follows the wandered ring.** It tested
a CIRCLE at the nominal radius where `wall_near` has used
`wall_ring_radius` since v27, so the two disagreed by up to 60 m in both
directions. v30's apron forced it: widening a claim already that far out
cost the sites layer real candidate ground. The cheap nominal circle is
still the reject, so the fbm is never paid away from the ring, and
throughput came back to 462 ns/sample.

**The face has no guard in the ENGINE, only in validate.** `wall face`
measures the LOD agreement in radius on the CPU; nothing checks that the
GPU's meshed face agrees beyond `--probe-field` at one hand-placed chunk,
and nothing takes a still of the ring on a schedule. A `--wall-shot` mode
that stands outside the ring at a fixed bearing would be the cheap version.

## ADR-019: skills, phase 1 (built 2026-12-13; what is left)

- **Not played.** Every number in `game/data/skills.json` is a first guess:
  the curve, the XP per action, every effect's range. Tune by playing.
- **No way to SET a level for a playtest.** `Skills::set` exists and the
  tests use it; there is no key, flag or Lua verb, and a session loads the
  character over anything set at startup.
- **`thrown` is trained by nothing**: nothing in the game is thrown (the
  spear is not). The row is hidden at zero until a throw exists.
- **Sneaking at 100 may be too strong**: -12 dB takes a crouch walk to
  23 dB, under the mimic's 34 dB threshold at ANY distance, so a maxed
  sneak is silent to it. Valheim keeps some noise; a floor or a smaller
  range may be wanted.
- **Woodcutting has no stamina effect**: the swing's cost is paid on the
  press, before anyone knows whether it will hit wood or a creature, so it
  is the weapon's use skill that lowers it.
- **The pick-up cue was judged in stills, not played**: day, dusk and night
  on a meadow at the spawn. Not looked at down a dug hole, in a cave, in
  rain or under the sea; at night up close the cross can read as a little
  blob rather than a star; and it is the camera's nearest 48 within 40 m,
  so a big pile of loot shows only part of itself.
- **The flames, candles and sparks share the weak rate hash** the cue
  stopped using: `(id * 2654435761) ^ (tick * 40503)` sweeps only a seventh
  of its range a second. Harmless at two blobs a frame; a slow emitter
  built on it is bursty for seconds at a time.
- **The pull has not been PLAYED** (2026-12-23): the flight's time, lift and
  shrink (items.json `drops.pull_*`) and the glass tick's level and pitch are
  first guesses, the sound chosen by its file's name and measured loudness,
  not by ear. A drop flies through walls, as reach has always taken it
  through them.
- **Perks are only numbers.** A perk that changes behaviour (a longer
  sprint, a quieter landing, a second jump) needs an effect the engine
  reads first.

## Felling dust, impact chips and a rolling log's trail (built 2026-12-14; what is left)

`engine/trees/felling.cpp` (`landing_dust`, `impact_fx` in `impacts_frame`,
`roll_frame`), the `dust` row in `game/data/particles.json`, and the six-way
bake's second layer (`sixway.cpp`'s dust card). `--fell` and `--fell-chain`
assert them on what felling ASKED the particle layer for (`FxStats`).

- **The dust is one colour everywhere.** A landing on sand, ash or snow
  throws the same tan cloud. A per-burst tint would need a word in the spawn
  request, and all four of its spare words are spent (`radius`, `group`,
  `size`, and the count in `dir_count.w`); the ground's colour is on the CPU
  (`g_arch`'s materials), so it is a struct change, not a lookup problem.
- **The contact listener reports a contact only when it BEGINS**
  (`OnContactAdded`). Landing dust only wants the begin, but the rolling
  trail counts a piece as on the ground if it touched within the last 0.3 s
  (`kRollGround`), which is a stand-in for "touching now". Adding
  `OnContactPersisted` would make it exact, and would record every resting
  log's contacts every frame now that EVERY piece is watched.
- **The energy a roll loses is an estimate**: tan(pi/8) m g v, the prism's
  rolling resistance, whatever the log is actually doing -- sliding loses
  more and a bounce loses it all at once. It sets how much dust a rolling
  log trails, not anything physical, so it was not refined.
- **What a cloud costs is fill**: one landing burst of 6 large elements six
  metres from the eye is ~0.4 ms of the translucent pass at 4K, and the same
  row stacked 54 deep is 2.6 ms. A tree landing beside the camera is the
  worst case and lasts the dust's 3-6 s life. Nothing culls dust by
  distance or overdraw.
- **The translucent budgets now sum to 1,870 of the sort's 2,048**
  (dust 600; `vapour` and `vapour_dark` trimmed to 110 and 40, which is all
  `--translucent-test` throws). Another translucent kind of any size wants
  either a budget taken from these or the sort raised (4,096 in one
  workgroup is the next step; past that it is a multi-pass sort).
- **Not seen in play yet**: judged on `--shot ... --puff` stills in the
  open. `--fell`'s own landing still is shot through the wood the tree fell
  in and shows none of it.
- **The firewood burst is judged on stills**, not in play. The sawdust is
  one colour whatever the species, and the bark flakes are too.
- **A bundle's bark is one species' (`Bark012`, oak) whatever the tree**:
  the drop knows its item, not the tree it came out of. A birch's bundle
  should be white. The same row also serves a destroyed wooden wall's
  refund, which is boards, not logs.

## A kill's loot out of the burst (built 2026-12-14; what is left)

- **An F12 reload of creatures.json while a body lies there pays its loot
  early**, from `build_creature_models`, with the table already swapped:
  `creature_drops` reads the kind by INDEX, so if the reload moved the
  kinds the loot rolls against the wrong row. A few seconds' window, and
  only while tuning.
- **Loot comes out of the root part's centre**, not the torso's: the
  burst uses its own mass-weighted middle, but the fade, the sink and a
  save use `Corpse::centre`.


## Sound, phase 1 (ADR-020; built 2026-12-14, what is left)

- **Not yet heard in the window.** `--audio-test` mixes into memory with no
  device and asserts the levels, the panning, the cap and the duck, and
  `--fell` asserts the game posts its sounds; nobody has listened to the
  mix in play. Every volume and pitch in `audio.json` is a first guess.
  [Sound]
- **Only the player makes a noise.** Creatures have no voices (phase 4),
  no footsteps, and their blows on each other and on built pieces are
  silent; a creature's blow on the PLAYER plays `player_hurt`. [Sound]
- **No footsteps in water and none crouched.** `footstep_frame` returns
  off dry ground, and a crouched gait throws no step (as it throws no
  grit). Wading and swimming want sounds of their own -- Kenney has none,
  so they belong with the synthesised beds of phase 2. [Sound]
- **One ground surface.** A step is `footstep` (grass) or `footstep_wood`
  (a built piece underfoot, by `column_span`). Rock, sand, snow and the
  seabed all sound like grass; the terrain material under the feet is the
  obvious key, as a data column on archetypes.json's `materials`, never
  a name in code. [Sound]
- **Occlusion is decided once, as a sound starts**: a one-shot that plays on
  while the player steps behind a wall keeps its route. Fine for foley;
  a long sound would want re-testing. The ambience beds (wind, rain, surf)
  are not occluded at all -- they are scaled by the ear's openness instead.
  [Sound]
- **Physics knows only what is near the player**: occlusion and the room
  test against static bodies, which exist round the player (terrain LOD
  0-2, trunks within 40 m), plus the generated height past 30 m. A building
  far off, or a dug tunnel's walls out of physics range, are not in it.
  [Sound]
- **The room has no material**: a hut and a cave of the same size ring the
  same; damping follows size only. Pieces carry a material now (ADR-009
  11b); the rays could read it. [Sound]
- **No waterline**: the ear is under the sea or not, at -0.15 m against a
  wavy surface, so a swimmer bobbing at the surface can flick between the
  two. The camera's own underwater test (`--swim`) has the same edge.
  [Sound]
- **The beds (phase 2) are first guesses by ear-less arithmetic.** Their
  levels and characters were set against `--audio-test`'s measurements, not
  listened to at length: wind at 18 m/s is 0.15 rms against a footstep's
  peaks, surf at a beach 0.05-0.22. Tune in `synth.cpp`'s constants (they
  are not in data yet -- a `beds` block in audio.json is the obvious home).
  [Sound]
- **No birds, insects or night sounds**: what lives in a biome by the hour
  is recordings or careful synthesis, not filtered noise. [Sound]
- **A fire handed to another voice jumps**: the four fire voices go to the
  four nearest flames each frame, so walking past a camp of six can move a
  voice's position from one fire to another in a frame (its level eases, its
  place does not). Sticky assignment by light id would fix it. [Sound]
- **The ear is at the head, but its SHELTER is measured at the camera**:
  `Renderer::ear_openness` is the heightfield GI's open sky and the build
  enclosure, both computed for the camera. In third person, standing in a
  hut's doorway with the camera outside (or the reverse), the beds take the
  camera's shelter. Measuring the enclosure at a second point is what
  `BuildField::body_light` already does for the body's light. [Sound]
- **Wind does not grow with height** and a hilltop sounds like a valley at
  the same gust; and the shore probe reads the GENERATED height, so a beach
  dredged into a harbour still sounds like the beach it was. [Sound]
- **A jump and a punch are still `db` in the table but nothing else is**:
  a creature cannot hear a tree land, a log roll or a build placed. Giving
  those a `db` is a row each; feeding them to `perception` needs a sound
  at a POINT rather than the player's own level, which stealth does not
  model yet. [Sound]

## ADR-021 phase 3: mountains (v40, built 2026-12-17; what is left)

- **Olympus has no place in the world.** It is RESERVED: the final boss is
  meant to turn one of the three boss mountains (the true one) into the
  final level's biome when triggered. That needs a runtime override of a
  placed biome -- the materials, the trees, the forage, the creatures and
  the map all read the generated biome -- and is not built. Until then
  nothing in the world is olympus, and its fulgurite and aether grow only in
  glacier and rift.
- **Tier-5 ground near the start.** The mountain row is `glacier`, tier 5,
  and a small massif can stand 3-5 km from the start, so tier-5 ground (and
  whatever the creature difficulty rule spawns there, decision 0b) can be
  reached early. Gentle by construction (the heights are skewed small at the
  centre), but the fauna is not -- decide whether a centre mountain should
  carry ring-1 danger.
- **Badlands overhangs on a mountain's flank.** Layer 6's overhang term is
  the biome's, and a massif's lower flank (under the 50 m snowline) is
  whatever biome it stands in: on badlands that is holes and arches cut
  through a steep slope. Natural enough on badlands; fading the overhang
  with the lift is the lever if it reads wrong.
- **The spawn-anchored engine tests moved with the ground again** (v40's
  quotas moved seed 0's start 30 m): `--build-test` 21b and 25f,
  `--nav-report` H2's stair and `--move-test`'s unseen log (and `--fell`
  phase 8, fixed 2026-12-24) fail at the new spawn, and fail as well
  (some differently) with `BIOMES_L0="mountains=0"`, whose spawn is
  elsewhere again -- weathervanes, not the mountains. Four others that
  failed for the same reason were TEST bugs and are fixed: `--fell` chose
  its tree nearest the ORIGIN (630 m from a central start, outside the
  physics), `--mob-test` held every creature to the mimic's rule,
  `--combat-test` C1 swung from an eye level with a rising ground, and
  `--map-test`'s reveal slack was a texel at R 10 km (now the texel's own
  width), and `--wildlife-test` W13 now pins the weather calm for its splat
  stills (the weather is a function of the field id, which a bump moves).
- **The boss candidates' growth test is conservative**: two parts of one
  island that join outside the 60 m box read as two islands and the spot is
  refused. And it is measured at 60 m, so an islet under that can be
  touched; validate's cell-level landmass count (39.2 against 39.8 with the
  mountains off) is the reading that would catch a merge.

## ADR-021 phase 6: forest's karst overhangs wait for 6e (2026-12-17)

- **Forest's `overhang_strength` stays 0.10.** ADR-021's table asks for
  karst overhangs in the old-growth woods ("overhang_strength up"), and
  phase 6a tried 0.15, 0.20 and 0.30. The placed-cave cover rule
  (`shape_cave`'s `covered`) charges `overhang_strength x overhang_scale`
  against every path point's rock cover -- the guard against daylight
  through a roof thinner than the near field's 1 m grid -- so forest's
  guaranteed 2 caves a km2 fell to 1.93 -> 1.72 at 0.15, 1.26 at 0.20 and
  0.43 at 0.30 over 30 seeds, against a 1.8 floor. Deeper caves made it
  worse: the binding stretch is just behind the mouth, shallow whatever the
  tunnel's final depth.
- **What unblocks it**: phase 6e's 3D density work (highland strata,
  badlands arches) -- a karst carve in the density, bounded and placed away
  from cave mouths, instead of layer 6's global overhang reach that every
  cave has to budget for. Or a cover rule that charges the overhang only
  where the term can actually drop the surface over the path.

## ADR-021 phase 6c: rift's overhang buried its stamped sites -- FIXED in v44

- **Fixed by fading layer 6's overhang over every stamped site's footprint
  and shoulder** (field.h `site_overhang_keep`; `validate --no-site-flatten`
  and `BIOMES_L0="site_flatten=0"` are v43's ground). The drowned aqueduct is
  a flooded straight channel now where it was a pocked groove, and a site pad
  carries 0.25 m of 3D relief against 25.00 m. CPU/GPU parity 0.26 mm at the
  ruin and the aqueduct (`--probe-field --probe-at`).
- **What is left: the karst ruin is a SUNKEN court.** Its floor is levelled
  to the HEIGHTFIELD's mean over the footprint, and the rock round it still
  carries rift's overhang (up to ~7 m above the heightfield), so the floor
  sits in a hollow with the colonnade on it and karst walls round it. Fine
  for a ruin in the karst; a site that wants to sit ON the rock rather than
  in it would need its level taken from the real (3D) surface, or rift's
  overhang lowered by phase 6d's terraces.

## ADR-021 phase 6: `--dive-test` sits on its thresholds (2026-12-17)

- **v47 fails one check of `--dive-test`: "a diver with no input holds its
  depth (0.12 m)" against 0.1.** The diver settles 0.12 m during its hold --
  inside the 0.15 m "on the bottom" band -- but is not grounded when the
  drift is read, so it is held to 0.1 m and not the resting 0.16 m.
- **It is the SUBJECT, not the physics.** Phase 6a moved tin from the
  wetland to rift's drowned aqueducts, so the nearest tin bed is a different
  trench: (1756, -10.5, 5282) on seed 0 at v47. With `BIOMES_L0=
  "site_flatten=0"` the nearest bed moves to (1774, -10.7, 5328), the drift
  check passes (0.02 m, resting) and a different one fails instead: the
  descent at 1.22 m/s against a 1.2 limit. Both readings are marginal; which
  one trips depends on which bed is nearest -- the "spawn-anchored tests are
  weathervanes" class (ADR-021 phase 3 above), now live for the dive.
- **Not changed**: the thresholds are a decision. The options are the
  resting rule taking any floor contact during the hold (not only at the
  end), a little slack on the pace (1.25), or the test choosing a bed whose
  floor is level.

## ADR-021: the final level -- a massif becoming Olympus (nothing built)

`olympus` is RESERVED since v40: no land is placed for it. The final fight
is meant to happen on the TRUE MOUNTAIN -- the one of ring 5's three boss
candidates `true_summit` names -- after the final boss TRANSFORMS that massif
into the `olympus` biome. Nothing in the engine can do that: a biome is a
pure function of the seed, upstream of the golden hash, and changing one at
runtime means an override the field reads (outside the hash, like the edit
store), re-meshing every resident chunk under it, its materials, sites,
trees and creatures re-derived, and the override saved with the world.
ADR-021 phase 7, which would wire the reveal to the true mountain, is
DEFERRED (2026-12-18) while the early game is refined.

## `--fell` phase 11 is intermittent (2026-12-18) -- FIXED the same day

The phase now waits until every felled piece is asleep (the navmesh's
`resting`, which is `rest_body`'s verdict), up to 12 s, before its quiet
second starts, and fails as NEVER SETTLED if one never sleeps. Four runs
pass; one of them waited 6.33 s for a piece still creeping, which the fixed
1.5 s would have counted. What it said before:


"A log rolling: at rest for a second it threw 0 bursts" read 1 burst on one
run in three at v48 with nothing changed between the runs: whether the half
has fully settled when the second starts is the physics' own run-to-run
variance. The fix is to wait for `rest_body` (or a speed under the roll
threshold) before the second is timed, rather than a fixed delay.

## ADR-022 phase 1: talking (built 2026-12-19; what is left)

- **Nothing spawns the hermit yet.** Phase 2's site (v50) and prefab hut do;
  until then he is put down by `--shot ... --creature hermit` or a test, so
  the conversation has not been PLAYED, only driven through E headlessly.
- **No choices.** A conversation is lines, start to finish; the hermit's
  two answers are two conversations. Choices wait until one is needed.
- **The lines are placeholders** (dialogue.json says so): the eagle's and
  the hermit's voices are Mitch's to write.
- **Phase 2's hut (v50) is put up 100 m off on foot**, by discovery: out of
  sight in a wood, but a pop if someone is watching that way. And a character
  who discovered the site in a session where the pieces did not load never
  triggers it again (discovery is once per character).
- **The hermit does not go into his hut at night** (ADR-022 decision 8); he
  potters by the fire round the clock.
- **Phase 3's eagle**: the folded wing's membrane creases where it folds
  (scaled across its chord, not re-laid); the primaries are rigid slats;
  nothing moves the tail's fan or the feathers in the wind; the upper wing
  reads paler tawny than the body in full sun (the coverts' shading, left as
  it is: a real golden eagle's are paler).
- **Phase 4's visits are not played.** No sound (a wingbeat and a cry need
  audio.json rows and files); his flight ignores tree crowns; swimming and a
  fight holding him off are coded and untested; a visit under way is not
  saved (the promise is, so he comes again next session); where he cannot
  land he circles rather than waiting on the nearest open ground.
- **An npc's death is not impossible, only unreached**: no blow lands, but
  anything that sets health directly (a script, a future fall or fire)
  could still kill him. Nothing does today.

## `--wildlife-test` W13 "the splats are in the picture" fails at HEAD (found 2026-12-19)

Red on the last commit before ADR-022 phase 1 (5e675e5), twice in a row:
1,584 and 1,547 pixels a quarter darker with the splats against a drift
floor of 715 and 718 -- the check wants more headroom over the floor than
that. With phase 1 on top it read 3,455 vs 2,591 and 1,949 vs 1,727, so the
floor itself moves a lot run to run. Every other W13 check passes (nine
splats laid, on the ground). Probably the subject's framing on v49's ground,
like the three tests `ded7f03` re-aimed; not looked into.

## No boat, and v51's archipelago (2026-12-19)

v51 made layer 0 more archipelagic (straits of 200-500 m round the start on
seed 0), and nothing in the game crosses water but swimming: about eight
seconds of stamina, then drowning. The copper, the satyr shrine and the
oracle tablet are on the start's own landmass by construction; the hermit's
hut prefers it (183 of 200 seeds) but needs forest, so on the rest he is
across water and cannot be reached. `validate`'s "on foot from spawn" is 18%
of land (was 27%).

**The raft is built** (ADR-023, 2026-12-19, `--raft-test`), NOT YET PLAYED.
What it leaves open:

- **Every speed is a first guess.** Full sail runs at about 0.55 of the
  wind, the paddle 1 m/s; a 210 m strait takes 72 s in a 6 m/s wind. In a
  calm (58% of the time) it is a paddle at walking pace.
- **The default weather's wind may be against the crossing**, and a square
  sail cannot beat upwind by design: the answer is to paddle or wait.
- **No repair.** The game has none; a rammed raft is taken back with the
  hammer and rebuilt.
- **The tiller and the rudder are not animated**, and the passenger sits in
  the crouch pose (no sitting clip is used).
- **Its collider is a kinematic box**: the player stands on it, is carried
  by it and shoves it, but creatures and logs riding it are not carried
  (only the player is), creatures do not target it, and the navmesh does not
  know it is there. An empty raft holds its place, so it moves under someone
  standing on it only while a shove's glide lasts.
- **The passenger cannot fall off** in a storm, and nothing aboard gets
  wet.
- **Only one raft has a passenger** (one player).
- **The sail is drawn at four fixed shapes**; it does not swing to the
  wind, and the stays and sheets do not move.
- **Ramming is tested at 13 points of the hull's bottom** against the edited
  field: a thin spit of rock between them is missed.
- **The map does not mark a raft**, so one left on a far shore can be
  lost.
- **The sailing gauge's turning dial (2026-12-22) has been judged in stills**
  (`--shot ... --put raft ... --raft-board --ui "map.update(true)"`), not in
  play. Its ring leaves out the turn and the waves.
- **A sail in light air hangs nearly slack while it drives a ship at 5.8 m/s**:
  the speeds are designed and the cloth fills by the wind there is.

## Placed rocks and terrain inside a room are lit as open ground

A boulder inside a built room is lit by the open air's rules, as terrain
there is (ADR-012): neither reads the surface cache. `--build-test` 26b hides
rocks for its measurement since v51 put one inside its hut on seed 0.

## Motion vectors and the upscaler (ADR-024; phase 1 built 2026-12-19, what is left)

- **FSR's masks are first guesses and not judged in motion** (ADR-024 phase
  4): the glows' 0.9, the difference's gain and cap, the sea's 0.3. The
  translucent difference also catches anything ELSE that changes the scene
  after the sea (none today besides smoke, dust, rain and the bolt).
- **FSR 4.1 and other upscalers are DEFERRED to a release** (decided
  2026-12-19 after playing FSR 3.1.6, which looked great). FSR 4.1 needs
  Shader Model 6.6, which this machine's Windows 10 runtime lacks: the
  Agility SDK would bring it. DLSS and XeSS would each be a wrapper beside
  `fsr.{h,cpp}` over the same motion field, render size and masks.
- **FSR is given no exposure of ours** (auto exposure instead), and its own
  sharpening is off with our CAS after it.
- **Below a render scale of 1 the picture is only RESAMPLED** (`cs_upscale`,
  Catmull-Rom), so it is softer than the window's own pixels; FSR is what
  reconstructs. The option is there now for the frame time alone.
- **The static samplers take no mip bias** (the trees' leaf masks, the
  foliage's, the clouds', anything bound as a root signature's static
  sampler): only the scans' sampler table does. A biased set means remaking
  those root signatures per scale.
- **Not looked at below scale 1**: the UI and map over an upscaled frame (they
  draw at the window's size and should be unaffected), the build-test and
  leak-test guards (all run at scale 1), and play.
- **What writes no motion of its own**: the trample map's push (held between
  the two frames; it moves slowly next to the frame), a pollen mote's sway
  (its drift only), the sea's waves (written as static: the sea will be a
  reactive mask), translucent smoke and dust and the rain (no depth, no
  motion target), the build ghost (static).
- **No test moves a character through the field.** The check in ADR-024 is
  wind on trees and grass; the skinned path was compiled and drawn but its
  motion has only been reasoned about.
- **A felled log's last-frame transform is the last REBUILD's**, which is
  every frame while felling publishes; were it ever to publish less often,
  the motion would span several frames.
- **`cs_motion` costs 0.15 ms at 4K** on its own; it could be folded into
  TAA's own read once an upscaler takes TAA's place.

## The look pass on water, sky and bounce light (2026-12-22)

- **Not played.** Judged on stills and on raw frames from a still camera: foam
  trails, the clouds' reconstruction under a turning camera and stars under
  FSR have not been seen in motion.
- **The sea costs more where it fills the frame**, spread over every addition
  (register pressure under the SSR march) and not in any one: switching them
  off one at a time was worth ~0.1 ms each at 4K.
- **A storm's sky is still nearly flat from the ground**: the deck has folds
  now, but the rain's mist and the exploration fog lie over most of it.
- **The sky panorama has no terrain and no stars**: off screen, a mountain is
  not reflected.
- **The moon is always full**, opposite the sun.
- **`--build-test` 26c fails now and then on a handful of pixels** (3 and 6 of
  2.7 million, before this pass and after it); the cause was not looked for.
- **No guard covers the whitecaps' map, the panorama, the cirrus or the stars.**

## The undergrowth (2026-12-22) [The undergrowth]

- **Not played**: the wind on bushes, the burst and the levels' cross-fades
  have been judged in stills only.
- **A bush has no collider**: the player, creatures and logs walk through it,
  the navmesh does not know it, and it neither hides the player
  (`grass_at` is the sward alone) nor blocks a creature's sight.
- **A broken bush is gone for good**, as a sapling is. `strike` keeps no time,
  so regrowth would need one beside each id in `bushes.bin`.
- **A bush in flood or fire** does nothing; a falling tree does not break one.
- **Fern, flower and heather cards are drawn, not photographed**: ambientCG has
  single leaves and no fronds or blooms.
- **Ashlands grows none** (it has no `ground` block either), and wetland and
  highland have only been checked by their placement, not looked at.

## `--build-test` 26c is intermittent (2026-12-22)

Two captures of one camera now and then differ on one pixel (3-6 channels,
worst 206 levels). Seen on main at 6735c2b as well (one run in two) and with
`--no-undergrowth`, so it is neither the undergrowth nor the surface cache's
own numbers; which pass flips that pixel is not known.

## `--fell-chain` can miss its tree under load (2026-12-22)

One run in seven failed, with two other engines running beside it: the faller
hung up on a neighbour before it reached the tree it was aimed at. Six of six
passed alone. Which frame the neighbours' colliders stream in is the likely
difference; not run down.

## Throwing (ADR-027 phases 1 and 2, built 2026-12-22; what is left)

- **Not played.** The charge, the speeds (7 to 22 m/s, about 4 to 17 m level),
  the camera's shift and the arc's look are first guesses, judged on stills.
- **A thrown spear never crits**, though the spears skill's perk says a spear may.
- **A spear sticks in stone as it does in wood**: what it met is not known.
- **A spear in a creature falls at its feet** rather than staying in it.
- **The bow (2026-12-27)** was played once and felt right. In first person only the
  crosshair shows it is drawn. An arrow in a creature hangs on one joint, so where skin
  bends between two it can slide a little; a creature with no posed body (out of drawing
  range) keeps none. There is one bow and
  one arrow; fire arrows are not built.
- **The throw's clip is `Punch_Cross`**: the library has no throw, and the thing
  leaves on the click, not at a moment in the clip.
- **Creatures neither hear it land nor mind the flame.**
- **It hurts nothing but creatures**: it sets nothing alight, and passes through
  bushes and saplings.
- **At rest it has no body**: a creature walks through it, and on a raft or a
  ship's deck it stays where it lay when the vessel sails, then falls.
- **The arc is the build layer's marks**, so `--no-build` has none.
- **A still draws a loaded torch's light but not the torch** (bodies are posed by
  the running game).
- **No more than 47 bodies are drawn at once**, creatures first, so a great many
  thrown things beside a full herd would lose the last of them (their light stays).

## Pockets round the start (v52, built 2026-12-23; what is left)

- **They are scenery.** creatures.json spawns only in meadows, forest and
  glacier, so a wetland, rift or badlands pocket near the start holds nothing
  that would send a player round it. DEFERRED on purpose (2026-12-23): the
  first biomes' creatures and behaviours come first, and what playing the
  early game shows decides what these want.
- **Not played.** The strengths were chosen on 200 seeds' numbers and maps.
- **`--build-test` has four reds at seed 0's new start** (the ear in the hut,
  25f, 26c, 31c), all green on v51's. Seeds 1 and 2 fail the same checks under
  v51 and v52 alike, so it is the site and not the world: 25f and 31c are
  already logged above as scene-dependent. The ear's "9 m outside" stands in
  the cut pad with a bank round it (56% of its rays come back).
- **Four tests chose their ground by luck** and were mended for it: the boss
  killed from 60 m (a clear bearing), W12's ragdolls (the levellest way), the
  raft's strait (one it can be launched from) and the diver (timed once the
  last stroke's way is off).

## The cyclops (a placeholder, 2026-12-23; what is left)

- **A stand-in throughout**: the mimic's mesh (two eyes) and script, first
  guesses for its numbers, and no sound of its own: nothing is heard coming.
- **It walks in the player's capsule** (physics and the navmesh have one body),
  so its arms and head pass through trunks and branches, and it follows a
  player through a doorway its drawn body could not fit.
- **`--satyr-test` 5 is red at seed 0's v52 start**: one slope placement lies
  past the mimic's sight range. Green on seed 1; it is the ground there.

## Tests red on seed 0's v52 start, and it is not the loading (2026-12-23)

Run with the world fully loaded first (`load_world_for_test`) and without, the
same checks fail, most with the same numbers:

- **`--ship-test`**: her wake trims her 4.2 degrees (limit 4), and no slam hard
  enough to photograph (0.74).
- **`--fell-chain`**: the pair it picks, not the burst count alone. A 31.6 m
  faller aimed at a 7.5 m tree 20.6 m off never reaches it: three runs gave 0
  blows, 0 blows, and 3 (one tree down, two logs broken, but nothing struck
  that HELD, which it also asserts). The picker looks at trunks and not at
  the ground, and what else stands beside the fall is left to luck. Seed 2
  passes (2026-12-25); seeds 1 and 3 to 7 fail on the pair as seed 0 does.
  Nothing tests a log broken by a tree OTHER than the one that felled it.
- `--build-test` (four) and `--satyr-test` 5 are logged above.

The loading screen covers entering a game. F9 in a running session loads the
world under the player with no screen.

## ADR-028: the smith's quest (built 2026-12-23; what is left)

- **Not played.** The fight's numbers (warden 440 health, 18 a blow, three mimics
  beside him) are guesses for a player in leather with a spear.
- **Hephaestus only talks** once he is home: no trade, no better tools, no effect on
  the furnace beside him. He stands where he arrived and never moves.
- **`masonry` is granted by nothing**, so the stone blocks are free-build only, and
  their costs in loose stones are guesses.
- **The stone's wear is drawn only**: a stone stands up to 8 mm proud of the box
  physics has, and a type's joints fall in the same places in every block of it
  (the chips, depths and tones differ). An upright joint between two pieces runs
  unbroken up a wall, since each piece ends on whole joints.
- **The Warden, Dionysus and Hephaestus are all the player's mesh**, scaled and
  tinted. Hephaestus is said to be lame and does not limp; there is no orchard round
  the stranger's hut, and he talks of one.
- **A furnace taken down leaves him standing** where it was.
- **F9 while he is on his way forgets it** until the next session or the next
  furnace (an arrival is session state).
- **The fort can be dug under** (gaps.md's sites entry): its walls take no blow, but
  a pick opens a way in. Left as a second way to play it.
- **Which camp is chosen by the first player to be told** in a world, by what THEY
  have explored.

## Strand hair (ADR-029, built 2026-12-24; what is left) [Strand hair]

- **A head filling the view is dear with close-up detail on High**: +9.9 ms at 4K
  native, 8.2 of it `cs_raster` writing 60,000 strands at every pixel (Medium 4.5, Low
  2.6). About 2 ms in play, and accepted. Not tried: a rectangle fitted to the hair
  and not to its reach (the one drawn is several times the hair's own area), fewer
  strands where they are wider than a pixel, strands behind the head left out.
- **Additive glows in front of hair are painted over by it**: flames and sparks draw
  with the scene, hair after the composite. A torch held between the eye and the
  head loses its flame there. Smoke and rain draw after, and are right.
- **Near clouds are not laid over it** (the one term of the composite's air it
  leaves out); only a head inside or behind a cloud would show it.
- **No volume force between strands**, so nothing but the shape constraint keeps
  hair from thinning to a sheet under a strong steady wind.
- **A cape moved by cloth physics** is not skinned to joints, so its points for the
  hair to lie on would have to come from there. Under a cap only the DRAWN strands
  are drawn in, not the guides, so the hair there does not press on anything.
- **Fingers are thinner than a cell** (1.4 cm) of the body's field and pass through
  hair; palms, arms and shoulders do not. Nor is a held tool in it.
- **A strand is kept out where it is, not carried round**: 0.1% of the drawn points
  are still over 2 mm in while swimming, 0.02% standing.
- **A re-grown groom's old buffers are kept until the engine closes** (tens of MB
  an F12 of hair.json).
- **Several heads close up have not been timed.** Eight at most wear strands, the
  largest on screen first.
- **No braids, no tied hair, no tool to draw a style with**: a region, a comb and
  waves do a head, a beard and a mane.
- **Stills with FSR at 67% have dark rims** round leaves and pollen against the sky.
  Found while testing this, and there without it: the same with HEAD's post.hlsl
  and no hair. Not looked into; not checked in the window.
- **A few long strands on a shoulder still twitch**: 5 guides of 1,200 moved over a
  millimetre in half a second under a still head (76 before contact damped them).
- **Blotches where thin hair lies on the temple, at 4K from 0.75 m**: probably the
  sun's shadow map, one texel to many pixels there. Not the layers' depth: a bit
  more of it changed nothing. The play camera stops at 1.2 m.

## The satyr (2026-12-24)

- **Not played.** Its numbers are the mimic's own (40 health, 8 a blow, 0.6 s of
  windup); only its body, its club and its swing are new.
- **The club goes with the body**: a dead satyr's hand is empty and nothing drops
  (its row has no `drops`). A horn, a hoof and the club are the obvious ones.
- **The Satyr Lord carries the same club** at his own scale, and his script is his own.
- **No foot IK**, as for the player: across a slope one hoof stands off the ground.
- **No strands on the eighth body and up**: a satyr takes two, so four fill the
  system and a fifth (or the player among four) shows the plain coat.
- **Cost**: the strands' posed-body field is made twice a satyr, once for the head
  and once for the pelt (1.4 ms for three at 4K). One field over both would halve it.
- **A burst's chunk can still fall through the ground** (`--wildlife-test` W13, 0 or 1
  of 49; it was 1 to 4 before chunks were started clear of it). It sinks "in water"
  below sea level and never settles, out of sight, until its 20 s are up.

## The failing tests, mended (2026-12-27)

`--build-test`, `--float-test`, `--guide-test`, `--dive-test`, `--fell` and `--fell-chain`
are green on seed 0. What was wrong, since each kind will come back:

- **The site or the hour had moved, and the test had been built on it.** 31c's wall stood
  behind a rise that hid half the window (it hangs in the air now); the float and dive tests
  ran in whatever weather the hour brought, once a near-storm (they pin a sea of 0.3 unless
  given `--sea-state`); `--fell-chain` needs a blow that is HELD, which the wood at the new
  start never gave its one tree (it drops a second).
- **It judged what it had said it would not.** `--fell` 8 still asked how far a piece slid.
- **It took something else for its subject**: a thin tree the swing also felled, in `--fell` 8;
  a log that phase 9's tree had broken up, in phase 11.
- **It asked for what the game no longer does**: the goat has not hunted satyrs since they
  took the mimic's place in its meadows.
- 26b's bar is in LIGHT (under half), not its square root; 25f allows ten stray pixels. A cache
  2% off moves 32,000.
- **One fault was the game's: a floating body was dragged against STILL water**, so it was
  held back from every wave. `float_bodies` gives the drag the water's own rise at the
  surface, gone by a metre down. In a storm a trunk keeps within 0.15 m of the sea's trains
  where it was 0.45.

Left: **a carcass wallows 2 to 3 m under in a storm** (`--float-test --sea-state 0.71`). At
980 kg/m^3 it has almost nothing to rise with once a crest has gone over it. It bursts within
seconds, so nobody has seen it.

## Multiplayer: the world out of the renderer (ADR-036 phase 3, step 1, 2026-12-27)

- **Bushes and the caves' mushrooms are still the renderer's.** Both hold state a rule
  reads (what a swing broke, what E picked) beside what draws them: `Undergrowth` wants
  the split `Forage` had. Mushroom picks are not saved at all.
- **The renderer still decides what streams in**: trees out to its own draw distance, round
  the camera. A host needs what is round every player, at a reach of its own.
- **`server` never saves**, and names the files of a save it does not read.

## Multiplayer: the creatures at a fixed step (ADR-036 phase 3, step 2, 2026-12-27)

- **Rafts and the story are still the frame's** (the ADR lists it).
- **A creature's blow is judged by the step, up to a sixtieth of a second before the frame
  that shows it** (only when the frame rate is not 60). Its swing is drawn on the frame's own
  time (`Combat::swing_u`'s `back`).
- The gameplay tests that step `g_minds`, `g_combat` and `g_loco` themselves do not go
  through `Simulation::step`; `--players-test`, `server --self-test` and the window do.

## Multiplayer: what falls, rolls and floats (ADR-036 phase 3, step 2, 2026-12-27)

- **In the game the rocks to walk into go round one point** (`RockRenderer::sync_colliders`, the
  local player). Trees, rocks, plants and trunks go round all.
- **At a low frame rate walking into a log can miss it.** At 37 frames a second a jog is 14 cm
  a frame, and two goes in six carry the player over a log with no knock (at 60 and 144, none);
  the rest are softer. It was so before the bodies had steps of their own
  (`BIOMES_BODIES_BY_FRAME=1` gives the same numbers): the player's own body is the frame's.
- **A corpse's rules are the frame's** (`corpses_frame`: stiffening, swelling, bursting); only
  its body is stepped. Gore is each machine's own (decision 5), so this may stay.
- **`TreeFelling::load` adds to what is there** (F9 over a world already cut in keeps both).
  `clear()` exists now; `load_world` does not call it.
- **Flying (F10), loose bodies go on moving.** They used to hang in the air until the player
  walked again, while felling's clocks ran on.

## Multiplayer: what a player asks for (ADR-036 phase 3, 2026-12-28)

- **Some things are still done straight to the world**: throwing and arrows leaving the hand, bushes,
  the caves' mushrooms, rafts and ships, offerings, crafting, sleeping, a grave being laid.
- **The asker still reads the host's world** to aim, to draw the ghost, to know what a spit has on it, also
  where a copy is drawn (below). Only the CHANGES go by message.
- **The digger waits for their hole** unless a copy is drawn: only that has ground of their own.
- **A run of walls waits for each wall** at a real ping, since the next snaps to the last.
- **A blow refused has still trained the arm and worn the axe**: both are spent at the swing.
- **Over a bad line two answers can come in the other order**, so two messages on the screen can.
- **What does not fit the bag is now set down**: the overflow of a plant picked, or of a piece taken
  down with a full bag, used to vanish.
- **`--net-rough` in a headless mode does not make it wait** (every mode but `--request-test`): the
  line's own clock is run on until each thing is answered, so those try the bytes, the loss and the
  order, not playing with the delay.
- ~~Nobody is dropped for not answering~~: somebody whose line is lost has gone (phase 4).

## Multiplayer: the world's changes sent out (ADR-036 phase 3, 2026-12-28)

- **Joining a world with a great crater is slow**: 398 bricks are 4 MB, 29 s at the 128 KB/s a player is
  allowed, and they cannot begin before it is there if they stand by it. The host could keep the big digs
  as the spheres they were, with the save, and send those.
- **How fast a player may be sent to is a constant** (`Feed::rate`), where decision 7 wants it measured.
  The sockets library measures it; phase 4 has it to use.
- **An answer and the event of what it did travel apart**: a player told "placed" has the wall itself up to
  a twentieth of a second and a ping's wobble before or after.
- **A log lapped by the sea is told of again and again**, about twice a second at most, as it stirs and lies.
- **Not sent**: bushes and the caves' mushrooms (the renderer's), arrows standing where they hit,
  the story, which piece was built against which (`Placed::contacts`, read by nobody yet).
- **A tree torn out by a blast stands again after a load** (from the code, not tried): `trees.bin` holds
  stumps, and it left none.

## Multiplayer: what moves, sent out (ADR-036 phase 3, 2026-12-28)

- **The host uses a friend's last place as it came**, twenty times a second and half a ping old, so a
  creature aims a little behind somebody running on a bad line, and it moves in steps. They could be run on
  from their speed. Phase 4 will show whether it matters.
- **A player on the host's own machine is told twenty times a second too**, and would draw 0.15 s late,
  where decision 2 gives them every step.
- **A thing that bounces cuts the corner** by up to 0.3 m, between two places a twentieth of a second apart.
- **Twenty times a second is counted in frames**: at 144 a second it is 18.
- **Where two creatures' steps and the bodies' come apart by over a tenth of a second**, time having been
  dropped, everything of that kind is a tenth of a second out for a moment.

## Multiplayer: a player's copy drawn (ADR-036 phase 3, 2026-12-28)

- **Sounds and dust are the host's, and come first**: a tree is heard to land, and its dust is up, 0.15 s and
  half the ping before it is seen to.
- **The player still walks among the host's bodies**: a log is bumped into where the host has it, which on a bad
  line is up to a quarter of a second from where it is drawn. Trunks and rocks are the host's too.
  Played: the lag shows a little in kicking a log and in felling a tree, and is well within reason.
- **Aiming at wood, plants, drops and pieces, the ghost and a spit's food ask the host's world.** Only a dig and
  a creature are aimed at where they are drawn. A thing THROWN is judged where the host has a creature.
- **A crown comes apart more simply** in a copy: its clumps fall and slide with no physics.
- **Arrows standing where they hit** are this machine's own; bushes and cave mushrooms are the host's in
  both worlds, and so are vessels while a copy is drawn on the host's own machine.
- **A body bursts when it is told to**, so one still rolling down a hill at 3.6 s bursts as it rolls.
- **Switching it on stops the game about four seconds**, and costs a second world's memory.
- **While the copy is drawn the host keeps trees and rocks only 192 m round people**, so switching back streams
  the rest in again.

## Multiplayer: another player's body (ADR-036 phase 3, 2026-12-28)

- **A death leaves no body.** They are gone from where they fell, a grave is there, and they stand where they
  woke. A ragdoll would be each machine's own, as a creature's is.
- **Their swimming leaves no wake**: its strokes splash, and that is all.
- **The first time anybody wears a combination of clothes** its outfit is made in that frame, 60 to 120 ms.
- **Everybody is the local player's body and hair**: which pack and which groom a friend has is not sent.
- **Their shadow in a fire's or a torch's cached faces** is redrawn only when the face is, as a creature's is.
- **Their health is not sent**, so there is no bar over them. Friends are not on the map either.
- **Hair is kept for eight heads in all**, satyrs' two each among them; past that a friend has the sculpted hair.
- **What they look like and where they are come on two lines.** Each is held to its moment, but a look that had
  to be sent again (2% of them, on a bad line) can come after its moment has been drawn, and for that fifth of a
  second they hold what they held before.
- **`--friends` people walk through trees and rocks**: they have no body in physics.

## Multiplayer: what a hit does (ADR-036 phase 3, step 2, 2026-12-27)

- **Whether one falling tree hurts one wall can turn on the step they meet in.** Probably because
  the blow is read from the log's speed after physics, which the wall may already have
  stopped; not run down. In `server`, one tree on one worn wall: untouched in one run of four.
  The self-test puts three in its way, and all came down in five runs of five.
- **A clock that jumps cooks what is over a fire** (from the code, not tried). Cooking runs by
  the world's clock, so a night slept, or F9 into a later hour, roasts and burns what was on
  the spit in one step.
- **In `server` nobody hears of a death**: the story (`Effects::dying`) is not there yet, so a
  boss that died there would leave no Gift.

## Multiplayer: two copies joined (ADR-036 phase 4, 2026-12-28 and 29)

- **Nothing says whose blow, or whose tree, killed somebody.**
- **A parry is seen at once and the stagger it causes is not**: that is the host's to say, and comes the ping and
  about a sixth of a second later (0.4 s at 150 ms). Played at 150 ms, it was playable.
- **A blow judged more than a second after it landed on the host's side counts there as a miss**, though it has hurt
  the guest. Only a very bad line does it: at 150 ms and 20% loss an answer took at most 0.45 s there and back.
- **Whether a friend's guard parried or only blocked is a guess on a third player's machine**: by how long it had
  been up when the blow met it. The host is told, and is right.
- **A log that rolls on after its guest has judged it stays judged by its peak**, as the host's does, but its speed is
  worked out from how it was drawn: 49 against 50 damage with no delay, 59 against 68 at 150 ms.
- **Only the host can** dig with Zeus' bolt and move the clock.
- **Logs** (2026-12-30, `engine/server/logs.*`):
  - A tree that is still falling, or still has its crown, has nothing to walk into on a guest's machine.
  - A log a guest pushes goes through creatures as they see it: only the host's body of it meets them.
  - The host sees a log stand still for about a ping after a guest has taken hold of it, and then follow.
  - Whoever pushes a log somebody else has hold of feels it give a ping later.
  - A changed program could lift a light log slowly: what it may put into one is bounded each second, not in all.
  - Loose drops and things thrown are still the host's alone to move: a guest's push does nothing to them.
  - `server --self-test logs` does not notice a log that snaps instead of easing as it changes hands.
- **Not seen of each other**: broken bushes and picked cave mushrooms (each
  machine has its own, so both can take the same one).
- **What a guest carries is his word.** The host checks reach, speed and what an item can do, not that he has it.
- **The host's F9 and F12 are refused while a friend is there**: a joined copy cannot be told of another world yet.
- **A guest whose own game crashes goes back to the host's last save, and the world does not**: what he put down
  since is there and in his bag, and what he picked up is in neither. Five minutes of it at most (the autosave).
- **A host started with `--no-menu` saves by F6 alone**, and so do his guests; quitting, he saves nothing.
- **A guest away from the keys holds nobody up, and nobody is put out for idling.**
- **Leaving goes through starting the program again**, as changing worlds does: 6 to 10 s to the menu.
- **No world options**: a night that wants everybody in bed, and friendly fire on, are decision 9's and not built.
- **The story** (2026-12-29):
  - What a guest picks up is told to the script as it comes, and a word of it lost with the line is not said again. The
    first pick and the first ore are made good as they next come in; a map scrap (`shrine_map_scrap`, which nothing in the
    game gives yet) picked up in that second would show nothing.
  - What the script knows of a guest's bag is as old as what they last asked: `carries` is right in a conversation and
    at a shrine, and nowhere else.
  - On a guest's machine the eagle takes any creature that hunts within 20 m for a fight, noticed or not.
  - The one Gift a late comer has to earn again is the shrine's: another offering calls the Satyr Lord again.
  - A copy of a character file has the same number of its own. With both in one world, only the first to come in is written
    in the book; the other loses what it had not been told of when its line went.
  - Two worlds made of one seed are one place to a character, marks and notes alike, as they always were.
  - The story is not in `server` yet, which can only test it.
- **A sleeper is healed by the hour the night leaves them, not by the hours they lay there**: down a moment before
  the others is as good as all night.
- **"Friends do not see you" is kept by the friends' own machines.** The host must know where everybody is, and what
  he sends to draw a body is what a changed program could put on a map.
- **A creature's poise is not tougher in company**: four players stagger one as fast as four single ones would.
- **Vessels** (2026-12-29):
  - A guest who leaves while aboard comes back where they were on the map, which may by then be open sea.
  - A vessel that is steered cannot be shoved or taken back by anybody, the one steering included until they let go.
  - The host's save has a ship a guest is steering where he last heard of her, a ping behind.
  - A swell lifts each machine's own copy of her, so on a very bad line two people see her a little higher or lower
    than each other at one moment.
  - A guest's wake reaches a friend's sea as that friend's own machine makes it, from where she is drawn there.
  - `--join-test 150` has now and then somebody aboard seeing her lurch by more than 1 m/s in one frame: up to 6.0,
    in three runs of four before the story was built, and up to 1.4 since. Not looked into; at no delay it has not been seen. On 2026-12-30 and 31 the
    HOST saw it, riding with the guest at the tiller, in four runs of four (1.1 to 2.5): `--join-test 150 --only sails`
    shows it in a minute and a half.
  - Nobody can be pushed off a deck by a friend: people do not collide with each other.
  - Whether a friend aboard is in the way of the tiller is not asked: two can stand in one place.
- **Nothing finds a game on the LAN**, and no name can be typed for an address.
- **The pause menu knows only this machine's addresses on its own network.** For a friend elsewhere the host has to
  find his router's, and send UDP port 7636 on to this machine. It lists three at most, those with a way out first;
  a VPN's may be among them.
- **Joining builds the world in a program of its own**, 6 to 10 s after the host has said yes, and calls again: a
  place taken in between is a refusal then, shown at the main menu.
- **Not known to work through a router.** Two real computers have been joined (2026-12-29). The first `--host` on Windows brings up the firewall's
  question; `--host 127.0.0.1` does not.
- **Ground under a friend far off is worked out by the server's own tiles** beside the host's frame: with three
  friends each far from the others the cost has not been measured.

## Multiplayer: the dedicated server (ADR-036 phase 6, 2026-12-30)

- **Played on a real Linux server** (2026-12-30). What was missing: a struck tree did not shake for a guest, and felled
  wood came down without dust, soil, leaves, chips or a sound, as nobody was there to see it on the server. A copy now
  raises them from what it sees (`TreeFelling::fall_on`, `Picture::felled`); nothing is sent for it.
- **What others do, seen and heard** (`engine/server/onlook.*`, 2026-12-30, not yet played). Left out, and why:
  - **A bush a friend breaks only rustles here, and stands.** Which bushes are broken is each machine's own; telling it
    is a kind of thing of its own in the world's changes, and would need the server's update.
  - **An arrow a friend looses is drawn from where they look, not from its real flight**, and in a creature it does not
    stay standing. Sending arrows would be a message each for something gone in a second.
  - **A critical hit, a clean bite and a sneak attack look like plain ones** to others: they are rolled where they are made.
  - **A friend hurt while they swing makes no sound on a third player's machine**: the swing is what is told of them.
  - **A tree that comes down on a friend draws no blood here.**
  - **Out of 90 m nothing is raised**, though a falling tree might carry further.
  - **With one's own blow and a friend's at the same tree in the same moment**, whose felled it can be put down wrong, and
    `tree_fall` then sounds twice or not at all. The tree falls once.
- **Nothing to be seen or heard by anybody, whoever does it**: a tree or a creature breaking what is built, eating,
  feeding and lighting a fire, picking up (a tick for the taker alone), dying. They want an effect first.
- **Only tried with two real games at once**, and with eight callers that have no game behind them. Eight people drawn
  together in one place has been tried by nobody: hair is for eight heads at once, bodies for 31.
- **What a guest says of their own blows, tools, bag and payments is believed** (decision 4). Somebody with the password
  and a client of their own could take down what others built, or build for nothing.
- **A ban is of an address.** There is nothing else to know a person by until there is Steam.
- **The line is encrypted but nobody's name on it is proved**: a server that passed itself off as yours at the same
  address could not learn the password, but could be played on.
- **Characters are not kept by the server** (decision 8 has it as a setting for later): somebody who loses their PC
  loses theirs.
- **Bushes broken by guests come back**: the bushes are each picture's own, and the server keeps what a world came with.
- **Grass hides no guest from a creature**: how high it stands is worked out by the renderer. Nor does it hide them in a
  game somebody hosts.
- **An address must be numbers**: the game looks up no names, so a server cannot be given out as `play.somewhere.com`.
- **Sun and wind lose their smoothness after days without a pause**: they are worked out from the seconds there have been
  somebody in, in single precision. It begins again whenever the world has been empty and has gone on over four hours.
- **The clean-up of a crowded world is a refusal**: at 1,500 things lying, nothing more is set down until some go (they do
  after their days), and what a full bag cannot hold may be lost.
- **A tester's zip is 453 MB**, nearly all of it surface scans, uncompressed on the card and in the file. Block
  compression would make it perhaps a quarter.
- **`--join-test 0` counted one blow "judged too late" in one fight of six.** Probably the satyr had died with its blow
  still being judged, which is no fault, but it has not been caught at it.
- **Nothing is anybody's own**: a chest is open to all (docs/adr-038), as anyone may take down what anyone built.

## Tossing and chests (ADR-038, 2026-12-31)

- **Played once** (2027-01-01, "works well so far"). How far a thing is thrown, the 10 m a chest may be crafted from and its 10 slots are first guesses.
- **No limit of its own on what lies by workbenches for ever**, nor on gear in the wild. A server refuses more past
  `lying` (1,500); a game somebody hosts has no limit. To be looked at again.
- **Only 120-odd bodies are drawn** (`CharacterRenderer::kMaxBodies`), and a tool on the ground is one: a camp with more
  than that many lying about does not show them all.
- **Dragging out of a chest and off the panel does nothing**: it must go through the bag to be thrown down.
- **One person at a chest at a time** is for now; two at one worked before, and every move still says what it saw.
- **Breaking a chest somebody has open is allowed**, and its contents spill.
- **The chest's mesh has no coarser one for afar**, and its sounds were picked by length and name, not heard.
- **Fires and spits take from the bag alone**, not from chests.
- **No server setting yet for "the bag only"**: pieces.json `storage.craft_m` 0 is it, and the host's table and the
  guests' must be the same.

## Sponges, olives and oil

All three parts are built: sponges and seaweed; olives, the press and oil; and what the two are for
(the oiled sponge, padded wool, oiled meat, olives and berries). Decided 2027-01-01, and not built:

- **Olive trees nearer the start**, the next time the generator version moves anyway. Today they
  grow in the Rift alone, so oil is a mid-game find.

Open:

- Nothing lives in the sea but the sponges, and the weed does not answer a swimmer.
- Sponges cast no shadow.
- The press does not move or make a sound when oil is made, and E on it does nothing.
- Nobody has felled an olive tree where it grows: the test gives an oak its fruit.
- **Against a club padded wool beats leather**, and is light: a satyr's 8 takes 1.4 through it and 2.7 through
  leather. The blunt share comes off before the armour, whose curve then squares it. Leather is the better
  against blades. To be judged in play.
- **A damaged wool piece in a CHEST cannot be padded until it is taken out**: chests count only what is whole
  (`stores_hold`), and an upgrade is no exception. On them or in the bag it can, and stays as damaged.
- Using an oiled sponge has no sound, and nothing is seen on the body, by them or by anybody else.
- That a falling tree ends one is a line in `felling_hits_frame` no test reaches.

## Multiplayer: to discuss, nothing decided (2026-12-28)

Two ideas of the user's, for around phase 4, when two machines show what the lag is really like.

- **Packing dug ground smaller for somebody joining.** Only a world with much digging wants it: a 90 m crater
  is 4 MB, 29 s, where an ordinary save is 30 KB and play a few KB/s. In order: keep a great dig as the sphere
  it was, with the save (a few bytes; no good for ground picked at thousands of times); send each point of a
  brick as its difference from what its neighbours foretell; then a common compressor (zstd, LZ4) over that.
  The last two are perhaps 5 to 10 times smaller: a GUESS, to be measured on a played save's bricks first.
  They touch only how a brick is packed, and could shrink `edits.bin` too.
- **Moving felled wood here first, the host's word after**, as a player's own dig is. Logs are done, another way:
  whoever is at one moves it (ADR-036, "Logs"). What is left:
  - Worth guessing: the START of a tree's fall, on its hinge, until it meets anything.
  - The host's alone: where a tree lands and what it hits, and what it breaks.
  - Local already, and to stay so: ripples, wakes, splashes, trampled grass, gore, bodies. Waves, wind and
    clouds are worked out by each machine from the shared clock and weather.
