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
