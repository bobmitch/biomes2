# ADR-025: What the character holds, drawn in its hand

Status: **phases 1-3 built** (2026-12-20): the grip socket, the fist,
every tool drawn in the hand from its own items.json row, and the carried
torch's flame on its drawn head. Phases 1 and 2 played ("looks good");
phase 3 not yet played. See "As built" at the end.

**Read before changing it**: CLAUDE.md's "The player character", "Survival"
(tools and the hotbar), "Creatures and stealth" (the swing and the swing
volume); `engine/character/character_model.{h,cpp}`,
`engine/character/character_renderer.{h,cpp}`,
`engine/render/shaders/character.hlsl`, `publish_character` in main.cpp.

## Context

**Nothing is drawn in the hand.** Two things stand in for it:

- **The swing** plays the tool's clip (`tool.anim`, `Sword_Attack` for every
  tool but the knife's `Punch_Jab`) on the upper body (`upper_mask_`), so the
  arm moves as though it held something, but no axe, pick or club is drawn.
- **The torch** is a light and nothing else. `publish_character` puts it at
  `hand_r` plus 0.12 m ahead and 0.25 m up, offset by the BODY's yaw, not by
  the hand's rotation (`Renderer::set_torch_anchor`). `Idle_Torch_Loop`
  raises the right arm (`right_arm_mask_`), but the flame does not follow the
  hand's orientation, and there is no stick under it.

Ten tools exist (items.json): wooden, stone and copper axes, horn and copper
picks, club, spear, hunting knife, hammer and torch -- plus the jackhammer,
a debug item. The game is third person by default; in first person
(`first_person()`) no body is drawn at all.

### What the skeleton gives

Quaternius's Universal Base Character, 65 joints, UE5-mannequin names:
`hand_r` and `hand_l` with full fingers (`index_01_r` .. `thumb_04_leaf_r`).
**There is no weapon socket** -- no `weapon_r`, `ik_hand_gun` or
`ik_hand_r`, which some UE skeletons carry. Where a grip sits in the hand has
to be worked out here.

### What the clips give (measured)

The right-hand finger curl at the middle of each clip, degrees from the
T-pose, from the library's own glb:

| clip | hand_r | index_02 | middle_02 | ring_02 | thumb_02 |
| --- | --- | --- | --- | --- | --- |
| Idle_Loop | 15 | 77 | 77 | 77 | 26 |
| Walk_Loop, Jog_Fwd_Loop, Sprint_Loop | 12-24 | 77 | 77 | 77 | 26 |
| Sword_Idle, Sword_Attack | 15, 68 | 77 | 77 | 77 | 26 |
| Idle_Torch_Loop | 15 | 77 | 77 | 77 | 26 |
| Punch_Jab | 28 | 77 | 77 | 77 | 26 |
| **Crouch_Fwd_Loop** | 11 | **15** | **26** | **26** | 24 |
| Pistol_Idle_Loop | 40 | 45 | 63 | 40 | 41 |

**The library holds a closed fist almost everywhere**, so a handle through it
looks gripped for free. **The crouch clips open the hand**, and a tool would
float in an open palm there. `Sword_Idle` -- a ready stance with something
held -- is in the library and unused.

There is no THRUST clip (for the spear) and no two-handed swing (the picks'
`use_skill` is `two_handed`, but they swing the one-handed sword slash).

## Decisions

1. **The grip is a SOCKET DERIVED FROM THE FIST, not hand-placed numbers.**
   Once per character model, after the library is retargeted onto it, pose
   the fist (Idle_Loop's first frame) and find, in `hand_r`'s own frame:
   - the **centre** of the hole through the fist: the mean of the four
     fingers' second joints and the thumb's second joint;
   - the **handle axis**: pinky knuckle (`pinky_01_r`) to index knuckle
     (`index_01_r`), so the handle leaves the fist on the thumb side, as a
     sword in `Sword_Attack` does;
   - the **edge direction**: from the hand's root towards the middle knuckle,
     made square to the axis -- which way an axe's blade or a pick's point
     faces.
   Stored as one 3 x 4 matrix in `hand_r`'s local space
   (`CharacterAnimator::grip_local`). Each frame the socket is `hand_r`'s
   world matrix times it. The male and female packs get their own from their
   own fists, with no number typed per pack. A mirrored `hand_l` socket costs
   the same and is made beside it, unused until the off hand (later).

2. **While something is held, the right fingers are a fist whatever the clip
   says.** A finger mask (the right hand's finger and thumb joints) blends
   the fist's rotations over the clip's whenever the hand holds an item, so
   the two crouch clips grip too. In every other clip the fist is what the
   clip already has, so this changes nothing visible there.

3. **The item is drawn by the BODY'S OWN SKINNED DRAW, through a spare bone
   record.** A body's block is 255 records; the player uses 65 and record 254
   is the tint (`kTintBone`). **Record 253 is the held item** (`kHeldBone`):
   the socket's world matrix times the item's own grip offset, written by
   `set_pose` beside the joints, and its LAST frame's copy in the block's
   second half like every joint's. The item's mesh has every vertex weighted
   fully to 253, and `draw_bodies` draws it straight after its body, with
   that body's block still bound. So with no new pipeline, root parameter or
   buffer it gets everything a body gets:
   - the cascades, and the local lights' faces the body is redrawn into;
   - motion vectors (ADR-024), from last frame's record 253;
   - the indoor light share (`body_room`) and the lamps;
   - the body's scale (`set_scale`), crouch and all.
   The item's mesh is skeleton-free, so the same mesh serves the male and the
   female pack, and later any body that can hold something.

4. **A tool's mesh is MADE FROM ITS ROW, not authored** -- the rule pieces,
   quadrupeds, the raft and the eagle already follow. A `held` block on an
   items.json row:
   - `haft`: length, radius, taper, and where the hand grips it (metres from
     the butt);
   - `head`: a kind from a CLOSED vocabulary -- `axe`, `pick`, `knob` (club),
     `point` (spear), `blade` (knife), `hammer`, `torch`, `none` -- and its
     numbers (length, width, thickness);
   - `wrap`: an optional leather binding at the head or the grip;
   - colours, and a material per part.
   The loader refuses an unknown kind or key, as every table here does. Built
   at startup into a `CharacterModel` with one joint, PACKED materials
   (bit 31, a class in 24..30, the vertex's colour in the low 24: quadruped.h's
   scheme). New classes in `character.hlsl` beside fleece, hair, horn and
   hoof: **wood** (grain along the haft), **stone** (knapped facets),
   **copper**, **leather** (the wrap), **embers** (the torch's head, emissive).
   Ten tools, one data row each, and a new tool is a row.

5. **The torch's flame is at the DRAWN torch's head.** The socket times the
   torch's own `head` offset replaces the yaw-relative offset in
   `publish_character`, so the light, the sparks, the flames and the smoke
   (`flame_frame` and `spark_frame` read the light's position) ride the
   stick through `Idle_Torch_Loop`, a turn and a swing. The torch's own mesh
   is inside the light's `kTorchBodyClear`, so it casts no shadow from its own
   flame; that radius grows by what it has to clear if the head turns out to
   reach past it.

6. **The body's bounds take the item in.** `bound_r_` is the joints' sphere
   plus 0.3 m, and a 0.8 m axe held out reaches past it, so a local light's
   cached faces could miss the axe head moving through them. The held item's
   far end goes into the sphere.

## Phases

1. **The socket and the fist** (decisions 1 and 2), proved with ONE PLAIN
   STICK: a 0.7 m cylinder through record 253 (decision 3). `--pose-sheet`
   takes the item in hand (`--give` and the hotbar, or a flag of its own), and
   its nineteen poses -- idle, walk, jog, sprint, jump, swim, torch, the axe,
   crouch -- are the stills the grip is judged by, male and female. A check
   asserts the socket's centre lies within a few centimetres of the curled
   fingers' mean in every pose, and that the crouch fist matches the idle's.
2. **Tools from rows** (decision 4): the `held` block on every tool, the mesh
   builder, the material classes, and a still of each tool in hand.
3. **The torch** (decision 5) and the bounds (decision 6): the light, sparks,
   flames and smoke at the drawn head; `--pose-sheet --time 23 --torch` and
   `--lights-report`'s carried torch unchanged in cost.
4. **Played.** Then the later decisions below, as asked for.

## Gaps and later decisions

Not part of phases 1-3; each is its own call when it is wanted.

- **First person draws no item.** No body is drawn there, so nothing is held.
  A FIRST-PERSON VIEW-MODEL (arms or just the tool, drawn at a fixed place
  relative to the camera) is a separate piece of work. Valheim has no first
  person, so it may never be wanted.
- **The spear swings like a sword** (DONE: docs/adr-030-moves.md). It wants a THRUST, and the library has
  none. Options: a procedural thrust (the arm driven forward along the view
  over the swing), `Punch_Jab` scaled up, or a clip from another CC0 set
  retargeted as UAL is. The swing volume's narrow 40-degree wedge already
  assumes a thrust.
- **The picks swing one-handed.** Their `use_skill` is `two_handed`. A
  two-handed hold puts the LEFT hand on the haft, which needs IK on the left
  arm (no IK exists: CLAUDE.md, "foot IK" is not done either) or a two-handed
  clip.
- **The torch in the off hand.** Valheim carries a torch in the left hand and
  a weapon in the right. That needs a second hand slot in the survival layer,
  the light no longer tied to the hand item, a left-arm mask on
  `Idle_Torch_Loop` mirrored, and the `hand_l` socket decision 1 already
  makes.
- **Tools on the back or belt.** What is in the hotbar but not in hand, drawn
  stowed. Another socket on `spine_03` or `pelvis`; purely a look.
- **Creatures holding things.** The hermit and the Satyr Lord are on the
  player's mesh, so record 253 in THEIR blocks holds a staff or a club with
  nothing new but a `held` item named on the creature row. Their blows would
  still be the creature's own numbers, not the item's.
- **The hammer and the jackhammer** get a mesh like any tool; the hammer has
  no swing of its own (it places pieces), so it is only ever seen at rest.
- **Holding food, a stone, a branch.** Eating has no animation and a stone
  is not a tool. Anything held for a moment (eating, a throw) is later, and
  wants clips the library lacks.
- **Grip by item.** One socket for every tool, with each row's grip offset
  sliding the haft through the fist. A knife held blade-down, or a torch held
  higher up its stick, is that offset; a grip that needs the fingers posed
  differently (a pistol grip) is not covered.
- **Scans on the tools.** The pieces and the raft wear photographed wood
  (Wood059, Bark012) through a scan library row. The body's draw reads the
  character's own two texture arrays, not the scan library, so the tools are
  procedural shading first; scans on them mean binding the scan arrays in the
  character's table, which is a renderer change of its own.
- **Damage and wear shown.** Nothing in the game wears a tool out; when
  something does, a worn tool's look is a number on the same record.

## As built: phase 1 (2026-12-20)

- **The socket** (`CharacterAnimator::compute_grip`, run at the end of
  `bind`): Idle_Loop's first frame posed, the hole's middle the mean of the
  sixteen right-finger joints knuckle to tip, +Y pinky knuckle to index
  knuckle, +Z hand_r to the middle knuckle made square to it, stored in
  hand_r's frame. `held_matrix` places it with skin()'s own world transform,
  the body's scale included. Measured: the fist's joints sit **2.3 cm**
  round the hole's axis on the male pack and **2.2 cm** on the female (joint
  centres, so the hole itself is about a finger's half thickness less), its
  middle 10.2 and 7.5 cm from hand_r; the two directions were 0.37 off
  square before squaring. `startup.txt` prints the line.
- **The fist** (decision 2): `right_fingers_mask_` (everything hand_r
  carries), blended to the fist at 12 / s while `LocomotionInput::held`.
  `fist_error_deg` reads it: **0.00 degrees in all 22 poses**, crouch
  included, where the crouch clips leave the fingers 50-60 degrees open.
- **The draw** (decision 3): `CharacterRenderer::kHeldBone` (253),
  `set_held(model, socket)` after `set_pose`, the record and last frame's copy
  written in `prepare`, the item drawn in `draw_bodies` right after block 0
  -- so the main pass, the cascades and the local lights' faces all carry it.
  `set_held` widens the body's bound by the item's reach (decision 6).
- **The test haft** (`engine/character/held_item.{h,cpp}`,
  `build_test_haft`): 1.6 cm radius, 0.14 m below the fist to 0.55 m above
  it, and a stone wedge on its +Z side near the top so a still shows which
  way an edge faces. A new WOOD class (6) in `character.hlsl`, grain along
  +Y. **Every equipped item draws this haft** until phase 2 (`held_in_hand`:
  `g_surv.hand()` is not None) -- the torch included, which phase 3 replaces.
- **The guard**: `--pose-sheet --pose-held` holds the haft in every pose and
  exits with the failures (the socket missing, the item not drawn, or the
  fingers more than 2 degrees off the fist). Three close-ups of the right
  hand were added to the sheet for everyone: `pose_hand_idle`,
  `pose_hand_crouch`, `pose_hand_chop`. Judge them with `--no-foliage
  --no-trees`; the meadow at the spawn hides a hand at hip height.
- **What the stills show**: the haft through the closed fist, head forward
  and the edge down at rest (the library's fist is thumb forward), the crouch
  fist closed on it, and the swing carrying it. **Seen, not fixed**: at rest
  the head passes close to the thigh and can touch it in a crouch; the
  female's hand is a little small for a 1.6 cm haft. Both are phase 2's
  numbers (the grip offset and each tool's own radius).

## As built: phase 2 (2026-12-20)

- **The `held` block** (items.json, `player::HeldShape`, parsed in
  `items.cpp`'s `parse_held`): `haft` (`length_m`, `butt_m`, `radius_m`,
  `taper`, `material`, `colour`), `head` (`kind`, `at_m`, `length_m`,
  `width_m`, `thick_m`, `curve_m`, `back_m`, `material`, `colour`) and
  `wraps` (a list of `at_m`, `length_m`, `material`, `colour`). Every level
  is a CLOSED set of keys and an unknown one refuses the table, as do a head
  kind or material outside the lists and sizes out of range. All eleven tools
  carry one.
- **The heads** (`held_item.cpp`): `axe` (a blade lofted out along +Z, thick
  at the eye, thin and flared at the edge, a poll of `back_m`), `pick` (a
  point bending down by `curve_m`, a second of `back_m` behind), `knob` (the
  handle swelling into a lumpy club head), `point` (a flat leaf-shaped spear
  point with a socket), `blade` (a knife's, straight-backed, edge on +Z),
  `hammer` (a square block across the handle), `torch` (a lumpy bundle).
- **The materials** are shading classes in `character.hlsl`'s
  `quad_surface`, which now also returns a METAL share and an EMISSION:
  wood 6, stone 7, copper 8 (0.7 metal: fully metal read dark brown where no
  bright sky reflects in it), leather 9 (its turns from uv.x), embers 10
  (charred, cracks glowing through `fire_glow`), metal 11, and worked horn
  12. **Held horn is not the goats' class 2**: that one's ridge bump was
  sized for an animal's horns and drew a knife blade and a horn pick as black
  and white stripes.
- **One mesh per item**, built after the item table loads
  (`build_held_models`, and again on an F12 reload of the items -- a model
  is never taken away, so a reload adds a set). The equipped item's mesh is
  drawn (`held_item_now`); an equipped item with no `held` block draws
  nothing in the hand, but its fingers still grip. The phase 1 test haft is
  gone.
- **The guard**: `--pose-sheet --pose-held [item]` (the axe if none) holds
  that item through every pose, then every TOOL in turn close up,
  `build/held_<id>.bmp`, failing any tool with no mesh. 0 failures;
  `--craft-test` and `--reload-test` 0 failures.
- **Seen, not fixed**: at rest every head hangs edge-down by the thigh (the
  library's fist is thumb forward), and longer heads can touch the leg; the
  copper reads as a dull orange rather than bright metal; the jackhammer's
  head is near black. **The torch's flame is still where it was** -- 0.25 m
  over the fist -- not at the drawn torch's glowing head: that is phase 3.

## As built: phase 3 (2026-12-20)

- **The torch's light is at its drawn head**: the socket times the head's
  top (`held_flame_point`, cached per item in `g_held_flame`) plus
  `kTorchFlameAbove` (0.15 m) -- a light sits half way up its flame, and the
  flame emitter throws from 0.15 m under a torch's light, so the flames start
  AT the head's top. 0.10 put them 5 cm inside the bundle. First person still
  carries it beside the eye, as before.
- **The carried torch has flames and sparks now; it never had any.**
  `flame_frame` and `spark_frame` walk the PLACED lights, and the carried
  torch is not one of them, so it was a light and nothing else.
  `carried_fire` hands them one more fire while a torch is drawn in the hand.
  A spark now starts 0.44 x the fire's radius over its light where it was a
  flat 0.22 m (a campfire's is unchanged; a torch's 8 cm; a candle's 2 cm).
  No smoke: the smoke field is not given it (see gaps below).
- **It is carried UPRIGHT**: `Idle_Torch_Loop` holds the fist at the hip
  thumb-forward, so the torch was a horizontal stick with its flame at the
  far end. Four clips were tried over the right arm; `Pistol_Idle_Loop` holds
  the forearm forward with the fist thumb-up, which stands the handle up. A
  held block's new `hold_anim` and `hold_weight` say which clip the right arm
  carries an item on and how strongly (`LocomotionInput::hold_anim`, blended
  over `right_arm_mask_` in the torch arm's place); the torch's is 0.8, which
  holds it raised before the chest rather than up in front of the face.
- **AN ADDITIVE PARTICLE OVER OPEN SKY WAS THROWN AWAY, ENGINE-WIDE**, and
  the raised torch is what showed it: its flames rose against the sky and
  vanished, with 15 of them alive within half a metre of the head. The
  additive pass (flames, sparks, the pick-up glint) writes its glow into the
  AMBIENT target, and on a sky pixel the composite read that target only as
  the "nothing drawn here" marker -- thousands of nits in its colour -- so a
  glow there was discarded. Every campfire's sparks rising into a night sky
  were lost the same way. The marker is in the ALPHA now
  (`kSkyClearA`, 2.0; lighting_units.h) with the colour cleared to black, so
  a sky pixel's ambient colour is exactly the glow laid over it and the
  composite adds it in front of the sky. Subtracting the old marker instead
  would have quantised a 5-nit night flame to the half float's 2-8 nit steps
  at 5,000. The crack test compares the new marker; 0 cracks, and
  `--particle-burst` passes.
- **The guard**: the held sheet lights the torch's still (its flames and
  sparks thrown and flown over 30 captured frames) and prints how many are
  alive and how many within 0.5 m of the head, and fails if no head was
  drawn.

## Gaps after phase 3

- ~~The torch's flame reads as a column of separate drops~~ -- replaced by
  a flame card, below.
- **A carried torch throws no smoke** (`smoke_frame` walks the placed lights;
  the smoke field has never been given a moving emitter).
- **The flame's own light clears only 0.4 m round itself**
  (`kTorchBodyClear`), and the fist is 0.6 m under it now, so the hand and
  the top of the arm cast shadows from their own torch -- straight down,
  which is right, but not looked at in play.
- **The mist's glow round the torch sits a hand or two off the light** in a
  close still: the froxel volume's resolution near the eye, not the light's
  place (with the mist off the light is where it should be).

## The flame (2026-12-20)

**Played: the torch's flame read as a column of separate drops, and it was
distracting.** It was the campfire's `flame` particle row scaled down by the
torch's 200 lm: about 47 buoyant blobs a second, each a few centimetres,
rising at their terminal speed and living up to 0.75 s, so they came apart
into a stack long before they could overlap into a flame. The candle had the
same problem in its own row (`wick_flame`) and only tuning held it together.

**The fix is the method games use for one small flame**, from a short
survey of the usual references (a stylised torch write-up, the godotshaders
candle and torch shaders, Fuller et al.'s real-time fire paper): one CARD,
upright and turned about its own vertical to face the eye, holding a
procedural flame --

- a **teardrop** mask (`fc_width`: a round foot, widest a quarter of the
  way up, to a point);
- moved by two **upward-scrolling noise** layers -- a slow sway of the whole
  flame, more at the top, and faster turbulence rising through it;
- **eroded** by a third noise against a threshold that rises with height,
  which tears the top into tongues and leaves the foot whole;
- coloured by **heat** (hottest low in the middle) through a ramp -- red,
  orange, yellow, white-yellow -- with a faint blue foot on a candle.

It is `engine/particles/shaders/flame_cards.hlsl`, drawn by `Particles`
straight after the additive particles in the same blend (`cards_pso_`, an
upload buffer per frame in flight, `Particles::FlameCard`), into the ambient
target through `fire_glow` like every glow. The RENDERER builds the list
each frame (`Renderer::build_flame_cards`): the carried torch at its anchor,
and every placed flickering light (a campfire as a CLUSTER: below). Its size is the light's own lumens -- a candle's 1.2 by 3.4 cm, a
torch's 17 by 35 -- and the light sits 40% of the way up a candle's flame and
55% up a torch's, which rises out of its burning head. It leans with the
draught at the light (`flame_draught`, the same gust field the grass bends
in) and a carried one trails behind the way it is moving. A torch's flame is
ROUGH (more sway, a ragged edge, most of its top torn away, a cooler core)
and a candle's smooth and steady (`FlameCard::style`: 1 a candle, 0 a
torch, -1 a campfire's).

No fire throws flame particles any more (`flame_frame` returns while the
cards are on); the sparks and the smoke stay particles. `--no-flame-cards`
is the A/B (the particles come back).

**Measured**: the held sheet shoots the lit torch at four moments 0.31 s
apart (`build/held_torch.bmp`, `_1` to `_3`): one flame, its tongues
different each time, white-hot in the core and orange at its edges at
night, orange against the sky by day. A candle (`--shot --put candle ...
--burn`) has a small upright flame on its wick. **Judged on stills only**:
the motion -- how fast the tongues rise and the flame pumps -- is a first
guess until played. Cost: one quad a small fire.

### The campfire's flames (2026-12-20)

**Played: the torch's card looked great, and the campfire's particle flames
had the same fault in a wind** -- blown sideways, the blobs strung out into a
horizontal line of separate drops a metre and a half long.

A campfire (a light at or over `kFlameClusterLumens`, 1000) is now a
CLUSTER of five cards over its bed: a middle one 0.5 by 1.05 m, and four
0.3-0.4 by 0.6-0.9 m on a ring 0.12-0.2 m out, placed from the light's id so
a fire keeps its layout, all scaled by sqrt(lumens / 1500). Each faces the
eye about its own axis, so from any side the fire has depth and its flames
cross. They share the light's lean, so the fire blows over as one sheet; the
lean is twice what it was (0.6 of the draught over still air, at most 1.1 of
the height), for every card -- a torch in a gale leans more too.

**The torch's style was the wrong one at this size**, and it took four
stills to see why: most of a rough card's top is eroded away and its light
goes as heat^1.5, so at a campfire's size what survived was a narrow pale
wisp with a flat top. The campfire's style (`style` -1, `big` in the shader)
keeps more of the body (a fuller edge, the erosion lower and later, the noise
less stretched vertically), lets its light fall off as heat^0.85 so the
ORANGE body shows and not only the white core, and stops its colour short of
white, since five cards overlap. The card is taller too (to 1.3 of the
flame's height, was 1.15): a flame pumping past 1.15 was cut flat across
the top. A big flame flickers more slowly, about 1 / sqrt of its size, so a
card wider than a torch's runs its clock slower (the middle card at 0.69x).

**TAA now honours the reactive mask** (post.hlsl `cs_taa`): where a glow
wrote it, the frame keeps up to 60% of itself where it kept 10%. A flame's
colour stays inside its own 3x3 neighbourhood as its noise rises, so the
history clip never caught it, and nine parts of the last frame drew the
rising noise as vertical streaks. Sparks and the pick-up glint get the same;
`--particle-burst` passes. Cards are drawn nearest first within
`kFlameCardReach` (150 m), at most 256 (`kMaxFlameCards`).

**Measured on stills only** (a placed campfire at 23:00 calm and in 12 m/s,
and at 14:00): one fire with tongues breaking off its top at night, a
continuous sheet blown downwind in the gale, orange and visible by day. The
body still reads a little pale and translucent at night against firelit
grass. Not played; the motion, the lean and the brightness are first
guesses.

**And the flames HIDE what is behind them** (2026-12-20, from that pale
look: "a touch more opaque"). A purely additive card can only add light, so
over lit ground it read as a see-through wisp. The cards keep the additive
pass's depth state but blend PREMULTIPLIED on the three colour targets
(particles.cpp's `cards_pso_`): the glow is added and the direct light, the
ambient and the puddle's reflection behind are kept at 1 - the card's alpha;
the targets' own alpha (contact shadow mask, AO factor, sky marker) is the
surface's and is kept. The opacity is the body times the heat (a dim red edge
that hid the ground would darken it, a smoky fringe) times 0.75 for a
campfire's, 0.55 a torch's, 0.35 a candle's. Over open SKY it hides nothing:
the composite adds the sky after it. Stills at 23:00 and 14:00: a solid
orange body by day, and at night the logs no longer show through the fire.
