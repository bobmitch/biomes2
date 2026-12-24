# ADR-022: Aetos Dios, the guide, and the hermit who knows where the copper is

Status: extended by ADR-028 (2026-12-23): the hermit is Dionysus, and his hut
stands in the meadow at the forest's edge, not in it.

Status: **built**, 2026-12-19 -- all four phases the same day, NOT YET
PLAYED (`--guide-test`; see each "Phase N as built" at the end). Written with Mitch in a design session
(questions asked and answered; no code changed). Meant to be built a phase
at a time by a session that can run the test suites.

**Read before building any phase**: ADR-015 decisions 0 (data and Lua
first; C++ provides verbs), 6 (the sites layer) and 8 (progression is Lua
and world state); ADR-016 phase 4 (map marks); ADR-017 phase 3 (bodies
built from a row of numbers -- the eagle is built the same way); CLAUDE.md's
"Saves and progression", "Sites (layer 11)", "Creatures and stealth" and
invariants 7 and 9.

## Context

The tier-1 loop works (ADR-015 phase 6) and the player has nobody telling
them what it is. The oracle tablet beside the spawn marks the satyr shrine,
but nothing sends a new player to the tablet. The Satyr Lord's horns make
the horn pick, but nothing says so. And copper, the first ore the pick
breaks, is something the player has to stumble on, because nothing in the
game points to it at all.

Valheim answers this with Hugin, a raven who lands near the player at
fixed points and says one useful thing. Ours is **Aetos Dios**, Zeus's great
golden eagle. And because "where is the copper" is a question a *person*
should answer, there is an **old hermit** living alone in the dark woods
who knows -- and who will not talk to anyone who has not earned it.

The intended first hours:

1. A new character wakes. Within a minute the eagle comes down, lands a few
   metres off and, when spoken to, points them at the tablet by the spawn.
2. The tablet marks the shrine (built). The offering summons the Satyr Lord
   (built).
3. He dies. The eagle comes down again: make a pick from his horns at a
   workbench.
4. The pick is made. The eagle comes a third time and marks the **hermit's
   hut** on the map: a small hut with its own campfire, in the forest, at
   least a kilometre from the spawn.
5. The hermit, spoken to by someone who has held a pick, marks the three
   copper nodes nearest his hut. Spoken to by someone who has not, he
   rebukes them and tells them nothing.

Steps 1, 3 and 4 are this ADR's; step 5 is its other half. Later tiers get
more eagle visits through the same machinery.

## Decisions

### 1. A conversation is a row of data; what it DOES is Lua

`game/data/dialogue.json` holds conversations by id: a speaker (a display
name), and a list of lines. Nothing in C++ knows what any conversation is
for. The script chooses which conversation to start and is told when it
ends (`on_dialogue_done(id, player)`), and only there do reveals, marks and
journal entries happen -- so a conversation abandoned half way reveals
nothing, and a reveal has exactly one place in the code.

- No branching or choices in the data for now. The hermit's two answers are
  two conversations, and the script picks one. Choices can arrive later as
  a closed vocabulary if a conversation needs them.
- Every line spoken is copied into the journal (`JournalCat::Dialogue`), so
  a missed line can be read again.
- F12 reloads it with `progression`'s key. A missing id named by the script
  is logged to `progression_log.txt` and the game runs on.

### 2. The dialogue panel

`game/ui/dialogue.rml`, `game/scripts/dialogue.lua`: a panel low on the
screen, above the HUD's bars, showing the speaker's name and one line at a
time. **E or a click advances**, and the last line closes it. It does NOT
pause the game -- creatures go on, the clock goes on. **The mouse stays
captured** (built that way, against the first draft): the camera still
looks, a click is the next line rather than a swing, and the panel takes no
input of its own. Walking more than `dialogue.json`'s `leave_m` (6 m) from
the speaker closes it, and counts as abandoned (decision 1). **The HUD stays
up** (also changed from the draft, which hid it): a conversation does not
pause the world, so health and stamina are still worth seeing; the panel
goes with the HUD when the map or a menu covers the view.

### 3. State a person keeps about a world: `player_state`

The gates are per CHARACTER and per WORLD: the first-morning visit is
owed to every new character in every world they enter, and the hermit's
mark, like every map mark, belongs to the person in that world. World state
(ADR-015) is the place's and is wrong for this; the journal and the held set
are the person's but not per world.

So the character gets the per-world flat map that world state is for the
place: `Survival`'s records keyed by field id, beside the map marks and the
bed (`pstate <fieldid> <key> <value>` lines in the character file), and Lua
gets `player_state.get(player, key)` / `set` / `keys`, with world state's
rules exactly (one-word keys, number / string / boolean, the engine gives no
key a meaning). Also new: `held(player, item)` -- whether the character has
EVER held it, read off the held set that recipe discovery already keeps.
That is "has earned the pick", and it survives dropping the pick, death and
a reload, as capabilities do.

### 4. Aetos Dios is a VISITOR, not a creature

Creatures live in zones, spawn by rules, walk a navmesh, freeze and save.
The eagle does none of that: it exists for the length of one visit, flies,
and is about one player. So it is its own small system, `engine/guide/`,
with the progression script as its only caller:

- **`guide.visit(player, id)`** queues a visit (id: a key into
  `game/data/guide.json`, which names the conversation, whether it may
  happen at night, and anything else per visit). The queue is SAVED in
  `player_state` (`guide.pending.<id>`), so quitting before the eagle
  arrives does not lose it. `on_guide_done(id, player)` is raised when it
  has been heard (and `on_dialogue_done` before it, for the conversation).
- **It comes only when the player is under open sky, on foot, out of the
  water and not in a fight** (no creature hunting them within 30 m), and
  waits for that. "Under open sky" is the build field's enclosure and the
  near field's sky access at the player, both of which already exist for
  the exposure.
- **The visit**: it appears high (80-120 m) and a few hundred metres out
  in the direction the camera is NOT facing, so it is not seen popping in;
  circles down in a spiral (soar, with a few flaps); picks a LANDING SPOT
  -- dry, level enough, clear of trunks, rocks and pieces, 4-8 m from the
  player, in their view, with clear air above it (a few physics rays) --
  glides in, flares and lands. It turns to face the player and waits, with
  `[E] Listen to Aetos Dios` as the prompt. When the conversation ends it
  takes off and climbs away out of sight.
- **Ignored, it FOLLOWS -- it never gives up and leaves.** A visit the
  player has not heard stays landed where it is while they are within
  `follow_m` (100 m) of it, so going off to finish something nearby does
  not lose it. Once they are further than that, it takes off, flies after
  them and re-lands near them by the same landing search, as though
  arriving afresh (a cry on landing, so they notice). The player never has
  to go back and find the exact place it last landed. If they are
  somewhere it cannot land (indoors, in a cave, swimming, fighting), it
  circles overhead or waits on the nearest open ground until they come
  out, then lands beside them. An abandoned conversation (walking off
  mid-dialogue, decision 2) leaves it landed and the visit unheard, under
  the same rules. Only while it is following does it look up its target
  again, so a long ride or a swim across a strait is followed rather than
  lost.
- **No collision, no physics body, never struck**: the swing volume does not
  see it. It is a moving drawing with a position and a state machine, plus
  a sound event per wingbeat and a cry on arrival (audio.json rows).
- **Not saved mid-visit.** A save during a visit keeps the pending flag; the
  next session starts the visit again from the beginning.

### 5. The eagle's body and its animation: procedural, from a row

ADR-017 built four-legged animals from numbers and no art; the eagle is
built the same way, so it needs no model files and its proportions are data.
`engine/character/bird.{h,cpp}`: a skeleton (pelvis, chest, neck in three,
head, beak, tail; each wing as humerus, forearm and hand; legs and talons)
and a mesh of lofted tubes for the body, a tapered surface for each wing,
**primary feathers as separate fingered slats** at the wing tip (the
silhouette that says "eagle"), and a tail fan. Materials packed per vertex
as the quadruped's are: golden-brown feather (noise in bind space, with
darker bars on the flight feathers), golden nape, yellow cere and feet, dark
beak tip, eye. Proportions in `guide.json`'s `body` block. **It is a big
eagle**: a real golden eagle spans about 2.2 m and this one 3.2 m (a scale
of 1.45), so it reads as the god's bird and can be seen landing.

The animator (`BirdAnimator`) is arithmetic, as the quadruped's is: a
**soar** pose (wings set in a shallow V, primaries spread, the tail
steering), a **flap** cycle (a big downstroke and a folded upstroke, at a
frequency from the speed), a **glide-in**, a **flare** (wings up and forward,
tail fanned down, legs reaching), a **perched idle** (wings folded, the head
turning in quick steps and holding, an occasional rouse of the feathers),
**talking** (head bobs and the beak opens on each word of the current line,
timed from the line's length), and a **take-off** (a crouch, then three hard
downstrokes). The character renderer already draws any number of models
(`add_model`), so the eagle is one more, with shadows in the cascades and in
the lights' faces. `--pose-sheet` gains the eagle's poses, and
`--shot ... --guide-pose <pose> <ahead m>` stands one for a still.

### 6. The hermit's hut is a layer 11 site, anchored to the spawn

`hermit_hut` in archetypes.json's `sites`, **appended last** so every older
kind keeps its index: one a world, anchored to the spawn with `min_m` 1000
and `max_m` 4000, `where` either, biome `forest` at a weight of 0.5 (so it
stands well inside the woods -- the forest is ADR-021's ring 2, the dark
old-growth woods), `needs` a gentle slope and dry ground, and a `pad` stamp
of about 10 m. **Any landmass**: if the nearest qualifying forest is across
water, getting there is part of the journey.

It moves the golden hashes, so it is a **generator version bump** (v50),
and worlds made by v49 are refused and offered Regenerate, as for any bump.
validate's `sites` check gains the hut: placed on every one of 200 seeds,
in forest, between 1000 and 4000 m on the straight line from the spawn, and
the report prints how many are on the spawn's own landmass (a reading, not
a check).

### 7. The hut is built from ordinary pieces, owned by the world

The hut and its campfire are pieces from pieces.json, laid out by a PREFAB
(`game/data/prefabs.json`: piece ids, offsets and yaws in the site's frame),
placed by the progression script the first time the hut's site is near
(`world_state` `hermit.built`), so they are in `structures.bin` like
anything else and the surface cache, navmesh, collisions and grass all
already know what to do with them. A small one-room hut of walls, a door
gap and a thatched roof, with a campfire a few metres out front.

But they are the **world's**, not the player's: `Placed::owner` (a new
field, a save format bump to BUILD004) marks them, and a world-owned piece
cannot be taken back with the hammer, takes no damage from any blow or tree,
and refunds nothing, so the hut cannot be stripped for free wood. The fire
has no fuel limit. A player can still build next to it.

### 8. The hermit is a creature row that talks

`hermit` in creatures.json: `model: player` with a grey-brown tint, a scale
of 0.94 and a stoop (a stand-in, as the Satyr Lord is), no `attack`, no
`fears`, no `hunts`, and a new flag **`npc: true`**, which means:

- The swing volume, creature blows and a falling tree do nothing to him
  ("He steps back from the blow."), nothing hunts or fears him, and he never
  freezes away while his zone is awake. He is spawned by the script once a
  world next to his fire (`world_state` `hermit.id`), saved with the zones
  like every creature.
- **E within 3 m of him talks** (`[E] Talk to the hermit`), raising
  `on_npc_talk(kind, id, player)`. His script (`creatures/hermit.lua`)
  keeps him by the fire by day and in the hut at night, and turns him to
  face whoever is talking.

What he says is progression.lua's:

- **Never held a pick** (`held(player, "horn_pick")` is false): the
  `hermit_rebuke` conversation -- the right to ask has not been earned --
  and nothing else.
- **Held one, first time**: `hermit_copper`, and when it ends the three
  copper nodes nearest his hut are marked on that player's map as SCRIPT
  marks (`kind = "ore"`), which the player cannot remove. The nodes are
  found by a new verb `rocks.nearest(kind, from, n, max_m)`, which asks
  layer 9 directly through the same pure per-cell functions validate uses,
  so it answers anywhere in the world, not just where rocks are streamed.
  A node already mined out is skipped.
- **After that**: `hermit_again`, a line or two, nothing more revealed.

"Any pick" is a list in sites.json's or a new `npcs` block's data, not a
name in the script, so a later tier's pick also counts.

### 9. The gates, in progression.lua

| visit | raised by | says |
| --- | --- | --- |
| `first_morning` | a character's first session in a world (a new event, `on_session_start(player, fresh)`) | "an old friend of an old friend": find wood, build a shelter, stay warm, back when you're rested (until 2026-12-23: read the stone by the spawn) |
| `rested` | `on_slept`, a character's first night in their bed, once `first_morning` is heard (2026-12-23) | where the satyrs leave their offerings; marks the shrine |
| `after_satyr` | `on_creature_killed` for the satyr lord, to every player the Gift went to | make a pick from the horns at a workbench |
| `hermit` | `on_item_received` for the first pick a player holds | an old man in the dark woods knows where the copper is; marks the hut |

Each is set in `player_state` (`guide.done.<id>`) when heard, so it is owed
once per character per world. The hut's mark is made in `on_guide_done`.
If the player reaches the hermit before the eagle has marked him, he talks
to them anyway, by the rules of decision 8.

## Phases

Each phase leaves the game playable and has its own guard.

1. **Talk** (no new art, no worldgen): `player_state` and `held`, the
   dialogue table and panel, `npc: true` creatures and `on_npc_talk`, and
   `rocks.nearest`. The hermit is spawned by `--shot`'s `--creature hermit`
   for testing. Guard: `--guide-test` -- the table's refusals, the rebuke
   without a pick and the copper with one (three marks, the nearest three,
   a mined node skipped), the state through a save, an npc unharmed by an
   axe, and the conversation abandoned by walking away revealing nothing.
2. **The hut** (v50): the site, the prefab, world-owned pieces, the hermit
   spawned by his fire. Guards: validate's sites check over 200 seeds;
   `--guide-test` walks to the hut on seed 0 (the hammer refused, an axe
   doing nothing, the fire never going out).
3. **The eagle's body**: `bird.{h,cpp}`, the animator's poses, the pose
   sheet. Judged by eye on stills and on a turntable of each pose.
4. **The visits**: `engine/guide/`, the landing search, the flight, the
   three gates. Guard: `--guide-test` runs each visit headlessly -- the
   eagle lands within 4-8 m, in view, on clear ground, waits, is heard,
   leaves; ignored, it stays put while the player is within 100 m and
   re-lands within 4-8 m of them once they go further (moved 150 m and
   then 400 m away, it is beside them both times); held off indoors, in a
   cave, swimming and in a fight, and lands once they come out; pending
   through a save. Then it has to be PLAYED: a still cannot judge a flight.

## Not decided

- What the eagle and the hermit actually SAY. Placeholder lines go in with
  phase 1; the voice of both is Mitch's to write.
- Whether the hermit can ever be harmed or die. Untouchable for now.
- Night visits: the eagle waits for daylight by default (`guide.json`
  per visit); whether that is right is a play question.
- How copper is shown later "without his knowledge" (Mitch's note) -- a
  dowsing tool or a skill, probably; not this ADR.
- Multiplayer: everything is per player id already, and nothing is tested
  with more than one.

## Phase 1 as built (2026-12-19)

- `engine/progress/dialogue.{h,cpp}` is the table; the conversation open
  now is `main.cpp`'s `g_talk` (`talk_start`, `talk_next`, `talk_frame`,
  `aim_npc`, `talk_to`). E and a click advance; `talk_frame` closes it when
  the player walks off or the speaker is gone.
- `player_state` lives on `Survival` (`player_state(world)`, `pstate` lines
  in the character file), `held(player, item)` reads the held set.
- `rocks.nearest` is `main.cpp`'s `rocks_nearest`, square rings of the
  kind's cells outward through `worldgen::rocks_in_cells`, stopping once n
  are in hand nearer than the next ring can reach; `--guide-test` checks it
  against a brute-force scan.
- The hermit is `creatures.json`'s `hermit` (`npc: true`,
  `creatures/hermit.lua`: potters about home, turns to face anyone within
  5 m). An `npc` kind takes no blow from the player's swing (it says he
  steps back) or from a creature's, and `fears` / `hunts` by `any` or
  `foreign` skip it. Nothing spawns him yet: phase 2's site does; for now
  `--shot ... --creature hermit 2.5` or a test.
- progression.lua: `on_npc_talk` picks `rebuke`, `first` or `again` from the
  npc row; `on_dialogue_done` for `first` sets `told.<kind>` in player state
  and marks `reveal.count` nodes of `reveal.rock` nearest the SPEAKER as the
  script's (`map.json`'s new `ore` icon).
- The journal has a `dialogue` category (the Spoken tab).
- `--shot ... --talk <conversation> [line]` opens one for a still; add
  `--ui "dialogue.update(false)"` to draw the panel.

## Phase 2 as built (2026-12-19, v50)

- **The site**: `hermit_hut` in archetypes.json's `sites`, appended last:
  one a world, forest at 0.5, a 9 m `pad`, anchored to the spawn 1000-4000 m
  out. The anchor took a new option, `landmass: "any"`: without it the pick
  keeps to the spawn's own landmass until its last rung, which is the
  shrine's rule. The pick is the NEAREST candidate in range, so the hut is
  usually a little over a kilometre out. Measured over 200 seeds: placed on
  all of them, in range on all of them, on the spawn's landmass on 117 (the
  rest across water, as asked). Seed 0: (-895, 59.9, 616), 1.28 km. validate's
  `sites` line now prints every anchored kind's distances from the spawn.
- **v50**: the pad and the site's claim move trees, rocks and forage, so
  the golden hashes moved. **Every world made before v50 -- bob1 included --
  is outdated and the main menu offers Regenerate.**
- **The hut** is `game/data/prefabs.json`'s `hermit_hut`: four floors, seven
  2 m walls (the doorway front left), four thatch roof slopes with the ridge
  along x, four gables, a candle inside and his campfire 5 m out front,
  and a `hermit` mark beside the fire. `build.prefab(id, pos, yaw)` (main.cpp
  `build_prefab`) lays the deck at the highest ground under every piece that
  does not stand on the ground itself, turns the frame by `yaw`, and hands
  the marks back on the ground.
- **World-owned pieces** (`Placed::world`, structures.bin `BUILD004`, a flags
  byte; 001-003 still load): `damage` takes nothing, the hammer says "That is
  not yours to take down", nothing refunds, and a world-owned fire is always
  full and never goes out.
- **When**: sites.json's row names the `prefab` and the `npc`, and
  progression.lua's `settle` puts both up from `on_site_discovered` -- the
  first time anyone comes within map.json's discover_m (100 m) ON FOOT --
  turned `(site.id % 4) x 90` degrees, once a world (`built.<id>` and
  `npc.<id>` in world state).
- `startup.txt` names the hut with a `--cam` in front of its door.
- **Not done**: he does not go into the hut at night (decision 8 said he
  would); the hut is put up 100 m off, which in a wood is out of sight but
  is still a pop if someone is watching that way; a world built before the
  script could put it up (no pieces table) never tries again for a character
  who already discovered the site.

## Phase 3 as built (2026-12-19)

- **The body** is `engine/character/bird.{h,cpp}`, from `game/data/guide.json`'s
  `body` (a real golden eagle's numbers: span 2.1 m, length 0.86) drawn at
  `scale` 1.45 -- 3.05 m across, standing 0.98 m. 19 joints (root, pelvis,
  chest, neck, head, a JAW for the lower mandible, tail, three a wing, three
  a leg), about 2,000 vertices. The REST pose is flying level, wings spread,
  legs hanging; every bind is the identity, as the quadrupeds'. The wing is
  a flattened, skinned tube out to the hand with six fingered primaries
  curling up at their tips; the tail a fan; the legs feathered to the toes,
  yellow toes and black talons; a hooked beak with a yellow cere; golden
  crown and nape.
- **The quadruped's mesh builder moved** to `engine/character/proc_body.h`
  (unchanged: rings, tubes, skin weights, the packed material) so the eagle
  could share it rather than copy it.
- **Shading**: a new packed class, FEATHER (5), in `character.hlsl`: uv.x
  counts rows of overlapping feathers (each darker toward its tip, its edge
  pale, the row's step bumped), uv.y >= 0 bars a flight feather in the tint
  record's grey (the body's `bar` colour).
- **The animator** (`BirdAnimator`) is pose parameters cross-faded over a
  third of a second: PERCH, SOAR, FLAP (a 55% downstroke, the hand folding
  on the upstroke, at `set_flap_hz`), GLIDE, FLARE and TAKEOFF (a crouch,
  then harder beats). Perched the head turns in quick steps and holds;
  talking the beak works about four syllables a second with a small nod.
  `skin` takes a yaw, pitch and roll about the pelvis, for banking in
  phase 4.
- **A folded wing narrows across its chord** (`Params::chord`, 0.32
  perched): a rigid membrane folded at the elbow and wrist stacked three
  full-depth panels and read as a shield, where a real wing's feathers slide
  over each other. The joints scale the skinning matrix across the chord
  (never the joints' places), and the wing is rolled chord-UP before it is
  swept back, or it stood out sideways like a cape.
- **Drawn** through the character renderer as one more model beside the
  creatures' (`build_guide_model`, startup.txt's `the eagle:` line); phase
  4's visits put bodies in `g_guide_bodies`, which `publish_creatures` draws.
  `--shot ... --guide-pose <pose> [ahead] [t] [turn] [talk] [up]` stands one
  in a still.
- **Guard**: `--guide-test` F, on CPU-skinned vertices: the span soaring
  (3.09 m against guide.json's 3.05), perched talons on the ground (1 mm) and
  wings folded within 0.28 m of the middle, a wingbeat's 0.90 m of wrist
  travel, the beak opening when he talks and closing when he stops, and the
  cross-fade; it writes `build/guide_eagle_perch.bmp` and `guide_eagle_soar.bmp`.
- **Not done**: the folded wing's membrane still creases where it folds; the
  primaries are rigid slats; nothing animates the tail's fan or the
  feathers in the wind; the eagle casts into the cascades but not into a
  local light's faces unless they are redrawn anyway (the creatures' rule).

## Phase 4 as built (2026-12-19)

- **`engine/guide/guide.{h,cpp}`**: the visits, with no GPU and no engine
  globals -- what the eagle asks of the game is a `World` of callbacks, so
  the test drives the code the window runs. `GuideTable` reads guide.json's
  `flight` (arrive_m 220, arrive_up_m 90, cruise 13 m/s, circle_r 22,
  circle_up 14, land 4-8 m, follow_m 100, listen_m 10, leave_s 18) and
  `visits` (each a conversation, whether he may come at night, a delay),
  refusing a conversation dialogue.json has not got.
- **The states**: WAITING (queued; comes once the delay is up, the player is
  on foot, out of the water, under open sky and not in a fight, and -- for
  a day visit -- the sun is up), ARRIVING (appears 220 m BEHIND the camera
  and 90 m up), CIRCLING (round the player, a landing spot looked for every
  2 s), LANDING (a glide to 12 m out and 5 m up along his own line, then
  down it, flaring over the last 6 m), PERCHED (faces the player; E within
  10 m listens; ignored past 100 m he FOLLOWS -- takes off, flies to them,
  lands again), LEAVING (takeoff, then away, gone after 18 s). He banks into
  turns and pitches with his climb (`BirdAnimator::skin`'s roll and pitch).
- **"Under open sky"** is the edited ground over the head (an overhang, a
  cave, a pit) or a built piece within 40 m straight up; **a fight** is a
  creature that hunts the player within 30 m that noticed them in the last
  5 s; **daylight** the sun over -1 degree. The **landing spot** is the
  first of a fan of candidates within 40 degrees of the player's gaze, 4-8 m
  off: dry, within 2.5 m of their height, level to 0.45 m, no trunk within
  2.2 m, no prop under it, nothing built within 1.2 m, open overhead.
- **The conversation** is the visit's, spoken where he stands, and its walk-
  away distance is land_max + leave_m (he may be 8 m off). Heard, the talk
  closes into `Guide::heard` and the script hears `on_guide_done`. He talks
  with his beak (the animator's talking flag) while it is open.
- **progression.lua**: a visit asked for is a promise on the character
  (`guide.pending.<id>`, then `guide.done.<id>`); `on_session_start` (raised
  by `enter_session`) asks again for every open promise and for
  `first_morning`; the Satyr Lord's death asks for its shrine row's
  `guide_after` (`after_satyr`) for every player given the trophy; the first
  pick held (the hermit row's `earned_by`) asks for `hermit`; `on_guide_done`
  for `hermit` marks the nearest hermit's hut. Lines are placeholders in
  dialogue.json (`eagle_first_morning`, `eagle_after_satyr`, `eagle_hermit`).
- **Guard**: `--guide-test` G -- the table's refusals; the session's start
  asking for the first morning; he appears 220 m off straight BEHIND the
  camera and is down 45 s after the session began, 6 m off and in view; E,
  the beak working, heard in three presses, the promise kept, gone 18 s
  later; the pick asking for the hermit's visit; ignored 60 m off he waits;
  150 m and 400 m off he follows and is down beside them 16 s and 24 s
  later; the hut marked when heard; a floor overhead holds him off for 30 s,
  the promise survives a save into the next session, and he is down 28 s
  after the roof goes. Stills `build/guide_visit_flare.bmp` and
  `guide_visit_perched.bmp`.
- **Not done**: not played; no sound (a wingbeat and a cry want audio.json
  rows and files); his flight ignores tree crowns (they are not colliders);
  swimming and a fight holding him off are coded and untested; a visit in
  progress is not saved (the promise is, and he comes again next session);
  the 'nearest open ground to wait on' the decision described is circling
  overhead instead.
- **Found in play (2026-12-19): a pick MADE at a workbench never asked for
  the hermit's visit.** `Survival::craft` marked the item held but never
  raised `on_item_received`; G4 had handed its pick over with `give()`, so
  it tested every path but the player's. Crafting now raises it, G4 crafts
  at a bench (mutation-tested: 6 failures with the fix taken out), and
  `on_session_start` also asks for the hermit's visit when a pick is already
  held -- the event is a moment, and saves made before the fix had passed it.

## After the first play (2026-12-19, v51)

Played through and working. Three things changed:

- **The hut is 600-3000 m out** (was 1000-4000: "a touch too far to
  reach"), and the forest is still required. Because the anchor takes the
  NEAREST candidate in range, the minimum is what moves it.
- **He prefers the start's own landmass** (`anchor.landmass: "prefer"`, a
  new option): home within range, then any landmass within range, then
  further. v51 made the world more archipelagic, and there is no boat: with
  `any`, his hut was across water on 109 seeds in 200, and a swim is about
  eight seconds of stamina. With `prefer` it is on the start's island on 183.
  Where the start's island has no forest in range he is still across water.
  That waits on a boat (gaps.md).
- **He stands beside his fire, not in it**: the prefab's mark is 3.2 m from
  the fire (was 1.8 m off at an angle that his 3 m amble walked into the
  fire), and he ambles 1.2 m. `--guide-test` E asserts 2.5-4.5 m.

## The shrine waits on a night's sleep (2026-12-23)

The stone by the spawn marked the satyr shrine in the first minute, so the
first day was spent following a mark. Now nothing at the spawn says where it
is:

- **The stone is a landmark**: no prompt, no pin (`oracle_tablet` in
  sites.json). The `read` verb and `reveals` stay for later tiers' tablets.
- **The first visit names nobody and marks nothing**: wood, a shelter, warmth,
  and that he will be back. He does not say whose eagle he is.
- **The first night slept** in a claimed bed raises `on_slept(player)`
  (`sleep_now`), kept as `slept` in player_state; the `rested` visit follows
  in the morning, once they are out under the sky, and hearing it marks the
  nearest shrine. Slept before hearing the first visit: that one comes first,
  then this. Someone who has held the shrine's trophy is not sent.
- **A shrine found on foot is still pinned** at 100 m, as any site is.
- Guard: `--guide-test` G3b, through `try_sleep` and `sleep_frame`;
  `--boss-test` B that the stone does nothing.
