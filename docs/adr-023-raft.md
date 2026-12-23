# ADR-023: The raft, the first thing that crosses water

Status: **built**, 2026-12-19 -- phases 1 to 3 the same day, NOT YET
PLAYED (`--raft-test`; see "As built" at the end). Specified by Mitch, with
the gaps filled by questions asked and answered the same day (every one
took the offered default).

**Read before changing it**: CLAUDE.md's "Building", "Survival", "Weather:
the wind, and the sea it raises" and "The sea is swimmable"; ADR-009
decisions 10 (stations) and 12 (a piece's health is the axe's currency);
docs/gaps.md "No boat, and v51's archipelago".

## Context

v51 made the world an archipelago. The start is an island of about
1.5 km with straits of 200-500 m to the islands round it, and nothing in
the game crosses water but swimming: about eight seconds of stamina, then
drowning. The hermit is across water on about 17 seeds in 200, and the
later biomes are across water on most. A craft is the next piece of the
early game the world asks for.

## Decisions (the user's spec)

1. **A raft**: 50 wood, 12 leather and 6 wool, at a workbench. Leather is
   a goat's skin at the tanning rack; wool is the sheep's.
2. **Built only IN WATER**, within a workbench's `radius_m` -- the build
   layer's own station rule, asked of where the raft would float.
3. **Shoddily roped-together logs with a leather sail**, room for ONE
   passenger. Procedural, from the piece's own numbers like every built
   thing; no model files.
4. **Driven by the wind**: the weather's real wind times the gust field AT
   THE RAFT (`wind.h`, the function the grass bends in and smoke drifts on).
5. **A rudder** steers it while occupied, and in no wind it paddles it
   SLOWLY forward or back. Every speed is data.
6. **Four sail levels** set the speed.
7. **It floats on the sea the swimmer floats on** (`ww_sea_at`), bobbing,
   pitching and rolling on the waves, and **never capsizes**.
8. **It sinks only at zero health**: from creatures, and from ramming the
   land. Health and damage are data, in the build layer's currency.

## Decisions (the gaps, asked and answered)

9. **Controls are Valheim's ladder.** E on a raft in reach boards it; E
   aboard stands up and steps off onto the nearest DRY ground within
   `leave_m` of the hull, else into the water beside it. A and D push the
   tiller. W and S step ONE ladder: paddle back < stop < paddle forward <
   reefed < half < full. The paddle steps drive only with the sail stowed;
   stop, and both paddles, ARE the stowed sail.
10. **The sail levels**: stowed 0, reefed, half and full -- shares of the
    sail's area (`sail_levels`, 0 / 1/3 / 2/3 / 1). The drive is that
    share times the APPARENT wind squared times how well a square sail
    takes that wind: all of it from astern, some on a beam reach, nothing
    within `dead_deg` (45) of the wind's eye -- no beating upwind. The
    raft also drifts slowly with the wind at every level (windage).
11. **Sinking**: at zero health it settles under over `sink_s` and is
    gone. The passenger is left swimming with their whole inventory -- a
    raft has no hold -- and nothing is refunded. The hammer (middle click,
    nobody aboard) takes it back for its full cost, like any piece. **No
    repair**: the game has none yet (gaps.md).
12. **Creatures**: only what can swim reaches it, which today is the
    mimic. A creature's blow at a passenger from below the deck lands on
    the HULL -- it cannot reach over it -- and the build layer's rule
    otherwise holds: whichever is nearer takes the blow.
13. **Saved with the world**, where it was left: pose, health, sail. A
    player saved aboard loads aboard.
14. **The camera** is the usual third-person orbit, centred on the seated
    passenger, mouse look free, the wheel zooming.

## Decisions (made here)

15. **A raft is a VESSEL, not a placed piece.** It is a piece TYPE --
    pieces.json `raft`, kind `raft`, `placement: "water"` -- so the menu,
    the recipe, the ghost, the station rule and the draw are the build
    layer's own; but placing one hands it to `engine/build/raft.h`
    (`Rafts`), not to `Structures`. Everything `Structures` hangs off a
    placement -- the 8 m cell, the merged collider, the BVH, the surface
    cache, the navmesh, the grass -- assumes a piece never moves, and a
    raft moves every frame.
16. **Its physics is its own, and has no Jolt body.** A raft is a heading,
    a horizontal velocity and a yaw rate, integrated against forces (sail,
    windage, paddle, quadratic drag fore-and-aft and much heavier abeam),
    with substeps of at most 1/60 s. Heave, pitch and roll are springs
    towards the plane fitted to the water at five points of the hull, and
    the tilt is CLAMPED (`max_tilt_deg`) -- which is what "never capsizes"
    is, by construction. It touches the world in three places, each a
    callback so the class knows nothing of the renderer: the water over a
    point (`ww_sea_at`, with the generated column's depth, so dug water is
    calm), the wind at a point, and whether a point of the hull's bottom
    is solid (the EDITED field).
17. **Ramming is a hull point entering rock.** Eight points round the
    hull's bottom; one that is solid is a contact, its normal the
    horizontal line from the middle out to it. The closing speed there
    past `ram_safe_ms` is damage, `ram_damage` a m/s over it, once per
    `ram_cooldown_s`; the velocity into it is taken away (with a little
    bounce), and a step that would push the hull deeper is undone. So a
    raft paddled onto a beach grounds for free and one sailed into a cliff
    at full speed breaks in two or three blows.
18. **An empty raft holds its place.** Left alone it bobs and does not
    drift, as if tied up: a raft that blew away across the sea while its
    owner was ashore would be lost for nothing.
19. **The passenger is HELD by physics.** `PhysicsWorld` places the
    character at the seat each step, dry, no gravity, no medium, so
    stamina, breath and swimming do not see the sea under a raft; the
    animator gets a crouch, standing still, facing the bow.
20. **The sail's level is DRAWN**: the table derives three more types from
    the raft row (`raft@1` .. `raft@3`: reefed, half, full), each with the
    sail let down that far; a stowed sail is rolled on the yard. They have
    no recipe and are never in the build menu.

## Phases

1. **The piece**: the row, the recipe, the drawn mesh and its three
   variants, `placement: "water"` in the solver. Guard: `--raft-test` A
   (the row and the loader's refusals, the ghost red on land and green in
   water near a bench, red out of the bench's reach).
2. **The vessel**: `Rafts`, boarding and leaving through the window's own
   `pick_up`, the ladder and the tiller, the wind, the waves. Guard:
   `--raft-test` B-E (the four sail levels' speeds before the wind, beam
   and head winds, the paddle in a calm, steering, a storm's pitch and roll
   bounded and never over, an empty raft holding its place).
3. **Damage, sinking, saving**: ramming, a mimic's blow, sinking with the
   passenger left swimming, the hammer's refund, a save and a load aboard.
   Guard: `--raft-test` F-H. And the CROSSING: a real strait near seed 0's
   spawn, found by marching out from the start, sailed by an autopilot on
   the tiller and the ladder alone, the time reported and the passenger
   asserted to step off dry with the inventory intact.

## As built (2026-12-19)

Not yet played. `engine.exe --raft-test` (`build/raft_test.txt`, exit code =
failures) is the guard: 39 checks, all passing on seed 0, about two minutes.

- **The piece.** `pieces.json` `raft` (2 x 3 m of 0.32 m logs, health 300,
  a `vessel` block of every number below; an unknown key, a stowed sail that
  is not 0, a raft not on water or water under anything else are REFUSED by
  the loader). `recipes.json` `raft`: 50 wood, 12 leather, 6 wool at a
  workbench, `building/vessels`. `build_raft` (piece_table.cpp) draws the
  logs, the lashing (an X of rope at every crossing, `mat` 3.2), mast, yard,
  stays and sheets, the tiller and rudder over the starboard quarter, and the
  leather sail (`mat` 3.4, stitched hides) at its level; `raft@1..3` are the
  derived types. The box the six lightmap faces come from is a TOKEN (a raft
  never gets a surface-cache tile -- the full box asked the loader for 3,664
  texels against a 1,536 cap) and so is its GI box and its one snap point;
  `lo`/`hi`, which the draw culls on, are the whole raft, mast included.
- **Placement** (`Placement::solve_water`): where the aim meets sea level,
  within the reach plus four metres (a raft is big and a beach shelves), the
  bow the way the player looks, 0.5 m of EDITED water under the middle and
  four corners, the recipe's station in reach of the player and the raft.
- **The vessel** (`engine/build/raft.{h,cpp}`, `Rafts`): as decided above.
  Thirteen hull points test for ground at the hull's bottom under the
  FITTED water (so a crest can carry it a little way up a gentle beach, as
  it would). A step that closes on the land is undone and the closing speed
  past `ram_safe_ms` is damage. The passenger is held by
  `PhysicsWorld::set_character_held`. Drawn as `BuildRenderer` EXTRAS (its
  type's mesh at its own pose, no cache, casting like any piece).
- **Glue** (main.cpp, "The raft"): `raft_frame` each frame before physics
  (the step, rams, the thrown, the sunk, the seat, the draw), E boards
  (`aim_raft`: the crosshair's hull hit within `board_m` of the hand, or the
  body within a metre of the hull) and steps off (`step_off_point`: the
  nearest ground within `leave_m` of the hull over the water there AND the
  beach's run-up, with room to stand; else over the side), the window loop
  hands A/D and W/S to `raft_controls` while aboard, the prompt line is the
  raft's state, the hammer's middle click takes it back (`raft_remove`),
  the creature blow probe gives the hull any blow from a creature below the
  deck whose reach takes in the hull while someone is aboard, a death
  leaves the raft, `rafts.txt` saves with the world (`RAFT001`, types by id,
  the passenger's raft), and F12's piece reload carries them across by id.
- **Measured** (`--raft-test`, seed 0): before a 6 m/s wind on the MEAN
  wind, stopped 0.40, reefed 2.29, half 2.82, full 3.14 m/s; full sail with
  the wind on the quarter 3.10, the beam 2.26, dead ahead -0.40 (drifting
  back). In a calm the rudder sculls 0.99 forward and 0.69 back. The tiller
  turns her 16.7 deg/s paddling and 32 under sail, to the camera's right for
  D. A storm (dial 0.92, 3 m swell): heaves 6.3 m, pitch and roll 8.2 deg
  rms, worst 22.0 against the 22 clamp, 0.34 m off the water on average,
  an empty raft drifting 0.00 m and a manned one with the sail stowed 110 m
  in a minute of gale; a calm, 0.000 m and 0.00 deg. Sailed at a beach at up
  to 6 m/s: four rams, 300 -> 90 health, stopped at the water's edge;
  paddled onto it, no damage. A mimic's 8-point blow from the water lands on
  the hull, not the passenger. Saved and loaded aboard to the millimetre.
  **The crossing**: the shortest strait from the spawn with deep water and
  land behind both shores is 210 m, from (517, 207) heading (0.77, -0.64);
  launched 7 m off the beach, it is crossed in **72 s at 2.92 m/s made
  good** (3.6 at best) before a 6 m/s wind thirty degrees off the line,
  gusting as the weather gusts, with no ram, and E steps the passenger onto
  dry sand 0.49 m over the sea with every stack and all their health.
  Stills: `build/raft_ghost.bmp`, `raft_aboard.bmp`, `raft_crossing.bmp`,
  `raft_ashore.bmp`.
- **The sailing trials take the MEAN wind**, and that is the lesson worth
  keeping: on the gust field a 40 s run crosses several gust cells of 0.3 to
  2.2 times the mean, and the first readings had full sail SLOWER than half
  (1.96 against 2.74). The crossing sails in the gusts.

## The second pass (2026-12-19, after the first play)

Asked for after playing it: a wind panel, a collider to shove and stand on,
a faster paddle, a safe drop when leaving, and Space to stand up. The turn
rate was liked as it is.

- **The wind panel** (game/ui/minimap.rml `#wind`, map.lua `update_wind`,
  `engine.raft()` -> main.cpp `raft_view`): under the minimap, only while
  piloting. A north-up dial with the wind's arrow (map.json's `wind` icon,
  turned to where the air GOES, in the minimap's own frame), the speed and
  its Beaufort name, the POINT OF SAIL (running from 155 degrees off the
  wind, broad reach from 110, beam reach from 75, close-hauled from
  `dead_deg`, in irons inside it), the TACK (the side the wind comes over),
  WITH / ACROSS / AGAINST the wind in green, amber and red, "going about" or
  "gybing" for four seconds after the wind crosses the bow or the stern, the
  sail and the way on her, and a bar of how hard the sail is drawing (its
  share of the area times how well it takes the apparent wind).
- **STARBOARD IS MODEL -X**, which the first pass had the other way round in
  its comments and in the rudder's side. The view is right-handed: facing
  +z, the screen's right is -x (Camera::basis). The tiller itself was always
  right (D turns to the camera's right); only names and the rudder moved.
- **The hull is a body**: a Jolt KINEMATIC box per raft (the hull's box,
  `PhysicsWorld::add_kinematic_box` / `move_kinematic`, kept by main.cpp's
  `raft_bodies`), so the player and everything else collide with it and can
  stand on it. It goes when the raft starts to sink.
- **Shoving**: walking or swimming into a raft nobody is piloting pushes it
  with `push_n` (800 N) along the walk asked for, easing off at `push_speed`
  (1.5 m/s). An empty raft's way dies away over `moored_tau_s` (3 s), so a
  shove glides it a couple of metres and it holds its place again. AGROUND
  it rubs: `ground_friction` (0.3) x g times the share of its 13 hull
  points aground, so a raft half up a beach takes a hard shove and one just
  touching a little.
- **The paddle is half as fast again**: `paddle_n` 105 and `paddle_back_n`
  60 -- 1.47 m/s forward and 1.02 back, measured.
- **Leaving puts the body down at the SURFACE**: over the side abeam (then
  port, astern, ahead, the first with room) at the water's height or the
  ground's, whichever is higher, and physics drops it; ashore, at the ground
  or the water, whichever is higher. It had been put 1.2 m UNDER the
  surface, which in the shallows a raft runs aground in is inside the
  seabed. A raft breaking up throws its passenger the same way.
- **Space stops piloting and stands the player on the deck** (and is not
  also a jump); E there takes the tiller again.
- **`--shot ... --put raft x z yaw --raft-board [rung]`** launches a raft
  for a still (it had gone into the Structures), boards it at that rung of
  the ladder, and refreshes the UI so `--ui "map.update(true)"` shows the
  panel.
- **Measured** (`--raft-test`, 47 checks): the panel's words for the wind
  from 180, 130, -90, 60 and 10 degrees; "going about" said when the bow is
  turned through the wind; the deck under a ray 0.00 m from its box; Space
  leaves the feet on the deck, dry; E takes the tiller again from it; over
  the side put down 0.05 m over the surface, in the clear, swimming;
  swimming into the stern for 4 s shoves it 2.6 m, and it is still 10 s
  after; aground on 1 of 13 points a 3 s shove moves it 1.66 m against
  1.74 afloat. The crossing this run: 53 s.

## The third pass (2026-12-19): carried on deck, and a boat-relative gauge

- **A player standing on a moving raft is carried.** Jolt's character put on
  a kinematic box stays where it stood while the deck slides away. main.cpp's
  `raft_frame` now finds the raft whose box is the character's GROUND BODY
  (`PhysicsWorld::character_ground_body`), and after the step moves the body
  by the raft's move and its turn about its own middle
  (`PhysicsWorld::carry_character`: the position only, so a walk on deck
  keeps its velocity). Measured: a raft gliding 2.4 m and turning 33 degrees
  under someone standing on it leaves their feet 0.00 m from where the deck
  took them and 0.00 m over it.
- **The north-up wind panel is replaced by a BOAT-RELATIVE GAUGE** under the
  minimap, after Valheim's but drawn from our own physics rather than from a
  rule of thumb:
  - the raft's silhouette in the middle always points up, its bow;
  - the RING is the raft's own POLAR: 36 segments, each lit by the speed she
    would settle to with the wind from that side at this wind and this sail
    (`Rafts::steady_speed`, the step's own sail, windage and drag balanced
    fore and aft AND abeam) -- dark where the sail cannot draw (the dead
    zone, `dead_deg` either side of the bow), deep gold to white towards
    the fastest, dimmed when the sail is stowed, when it shows what full
    sail would do. Valheim's ring is a fixed rule (side winds best); ours is
    whatever the raft really does, so retuning the vessel retunes the ring;
  - the POINTER on the ring is where the wind comes FROM, pointing the way
    the air goes: lit while the sail is drawing, grey in the dead zone or
    with the sail stowed;
  - a small N on the ring is north;
  - the speed under the silhouette; the wind and its Beaufort name, the
    point of sail and the tack (or "going about" / "gybing"), with / across
    / against in colour; and the ladder -- back, stop, row, reef, half, full
    -- with the rung in force lit.
- **The polar is checked against the trials**: at 6 m/s and full sail it
  predicts 3.14 running against 3.14 measured, 2.26 on the beam against
  2.26, and drifting astern dead ahead. Leaving leeway out of it put the beam
  at 2.84.
- `--shot ... --put raft x z yaw --raft-board [rung]` now steps the raft once
  at the still's weather, so the gauge reads the wind the still is shot in:
  `build/raft_gauge_run.bmp`, `raft_gauge_beam.bmp`, `raft_gauge_irons.bmp`
  are the three it was judged on.

## The fourth pass (2026-12-19): she goes where she points; the sail is a wing

Asked for: always travel where the craft points, the wind only deciding how
much drive there is; the sail turned to the wind by proper sailing
technique; and the sail billowing with the wind.

- **A KEEL.** Piloted, her velocity is turned with her bow every step (the
  logs act as a keel): the wind no longer pushes her sideways at all. Empty,
  she still takes a shove sideways (with the heavy abeam drag), since a
  raft on a beach has to be shoved off it. `sail_side` and `dead_deg` are
  gone from the data; the dead zone now comes out of the trim.
- **THE SAIL AS A WING, TRIMMED.** Read up first: a square rig is limited by
  how far its yard can be BRACED round before it fouls the rigging, which
  keeps it from pointing much closer than 60-67 degrees to the true wind;
  a sail drives by lift at a modest angle of attack, stalls past it, and is
  all drag square to the wind (running); its power goes as the apparent
  wind squared. So: lift rises to `lift_max` (0.9) at `stall_deg` (18) of
  attack and falls away past it, drag runs from `drag_min` (0.06) to
  `drag_flat` (1.3); the yard may be braced from square across down to
  `brace_deg` (45) from the centreline; and `Rafts::sail_trim` finds, for
  the APPARENT wind's angle, the brace that drives hardest along the bow
  (preferring square, so a running sail is not braced over for nothing).
  The drive is `sail_force` x share x A^2 x that over a running sail's.
- **What that gives**, at 6 m/s of wind and full sail (measured, and the
  gauge's polar predicts every figure to 0.01): astern 2.80 m/s, the quarter
  3.31, the beam 3.70, 60 degrees off 1.53, 45 degrees off nothing (drifting
  back), dead ahead -0.94 -- a REACH is fastest, as in real sailing, and it
  does not beat upwind. `drag_fwd` went 30 -> 70 and `sail_force` 45 -> 60
  to keep a reach from running away (apparent wind grows on a reach); the
  paddle went 105 -> 195 N forward and 60 -> 95 back to keep its 1.5 and
  1.0 m/s.
- **THE YARD IS BRACED ROUND, VISIBLY.** The rig (yard, what is rolled on
  it, the sail and its sheets) is drawn APART from the hull and turned about
  the mast (`kRaftMastZ`) by the raft's `brace`: square across running,
  turned (90 - trim angle) as the wind comes forward, the WINDWARD yardarm
  forward, hauled round over `brace_tau` (1 s). Measured on a beam reach
  from starboard: braced 45 degrees off square (the apparent wind is well
  forward of the beam at speed), sideways 0.000 m/s; from port, the other
  way; running, square.
- **THE SAIL FILLS.** `fill` 0..1 eases (0.6 s) to the push on the cloth --
  the trimmed sail's normal-force coefficient and the apparent wind against
  `fill_wind` (8 m/s) -- and is 0 when the sail cannot draw or is stowed.
  The loader derives a rig for each sail level and each of six steps of
  fill (`id@s<level>b<fill>`, 19 in all with the stowed one) beside the
  hull alone (`id@hull`); the row's own type is still the whole raft
  stowed, for the ghost and the menu. A slack sail hangs nearly flat and
  rippled; a taut one bellies a third of a metre to leeward.
- **The gauge** reads the trim: "in irons" is the sail unable to fill at the
  apparent wind it has, the pointer is lit while it draws, and the ring's
  dark zone is wherever the polar is not moving her.
- Stills: `build/raft_rig_beam.bmp`, `raft_rig_run.bmp`,
  `raft_rig_light.bmp`, `raft_rig_close.bmp` (`--shot ... --put raft x z
  yaw --raft-board`, which now sails the raft three seconds in place so the
  yard and the sail are where the wind puts them).

## Its scans (2026-12-19)

The raft wears the CC0 ambientCG scans the rest of the built wood does, and
two new ones from the same source: the dressed timber (mast, yard, poles,
tiller, `mat` 4.8) the posts' and beams' **Wood059**; the logs (`mat` 5.05)
the oak bark the firewood wears, **Bark012**, tiled 1.8x finer than a trunk;
the sail **Leather030** (laid flat across the sheet, `sheet_scan`, with the
procedural seams over it); the lashing and stays **Rope001**, wrapped round
each strand 3x finer than its tile. Each is retinted to the raft row's own
`scans` block (`{"timber": {"scan", "colour"}, "bark", "sail", "rope"}`); the
row's scan row holds timber and leather, the detail row after it bark and
rope (`PieceDef::scan_detail_b`, `rafter_scan`'s `second`). Without the packs
every part keeps its procedural look.

**By explicit UVs, not a projection** (the same day, after play: the
textures swam as it bobbed). The placed pieces' scans are projected in model
space and OFFSET by where the piece stands (`uvoff`, from its world position,
so a run of walls does not repeat one photograph) -- harmless on a thing
that never moves, and on a raft every bob and every metre sailed slid the
bark along the logs. `PieceDef::Vertex` carries a `uv` now (56 bytes, was
48), written by the mesh builders: a tube's is (around, along) in metres, a
quad's its x and -y, a box face's planar. The raft samples by it
(`uv_scan`, a tangent frame from the uv's own derivatives) and never reads
`uvoff`; each log and pole starts at its own place in its scan. Wood059's
grain runs along the image's u and Bark012's along its v, so the dressed
timber turns its uv a quarter round. Every other piece is drawn as before.
`build/raft_uv_a.bmp` and `raft_uv_b.bmp` are one raft 8.5 m apart from the
same relative camera: the same grain on every log.

The raft is 21 piece types, so the renderer now lets types with the same
scans in the same tints SHARE a scan row: the raft takes one pair of the 64,
where it would have taken 42. Leather030 (7.5 MB) and Rope001 (4.2 MB) are in
`assets/textures/scans.json` with their sha256; `python -I
tools/textures/fetch_scans.py` fetches them. Still: `build/raft_scans.bmp`,
`raft_scans_near.bmp`.

## The gauge turns with the wind (2026-12-22)

Played: "it doesn't rotate, it seems slightly rotated off-center". Both were
true. The ring was fixed to the hull by design (lit where the wind OUGHT to come
from), and it was lopsided by a bug: the gauge asked `sail_target` for angles up
to 350 degrees and only 0-180 was ever meant, so the port side faded out and the
dead zone ran from 75 degrees to port to 45 to starboard. Folded now; the sailing
itself never asked past 180.

- **The dial turns; the bow stays up.** Each point of the ring is a heading she
  could steer, so the question it answers is "which way should I turn".
- **Per vessel**: `gauge_icon`, the hull's own proportions, her name and hull
  health, and a ring stretched between her slowest and fastest heading.
- **One wind.** The speed map drives by the true wind; the panel's words and the
  yard went by the apparent one, which for a fast ship in light air is dead ahead
  on every heading. All of it is the true wind while the sail is set.
