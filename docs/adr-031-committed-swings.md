# ADR-031: a swing is committed

2026-12-24. Built, not yet played. The first step towards a souls-like fight.

## Why

The blow was aimed by the camera as it LANDED, and the player could walk, turn
and jump all the way through, so a badly judged attack cost nothing.

## Decisions

1. **The direction is the look's on the PRESS** and stays there (`Swing::aim`). Not
   the body's facing: with a crosshair and no lock-on, someone running sideways would
   strike what they are not looking at. The camera goes on turning freely;
   `land_swing` puts the aimed look back for the blow, so the wedge, the piece under
   the crosshair and the pick's ground all ask the same one.
2. **From the press until `free_s` after the blow the body is the swing's**
   (`swing_locked`): no walking, turning, jumping, crouching, changing hands, picking
   up or aiming a throw. Then the player may move, though the next swing waits for
   `recover_s`. A press near the end is kept, as before.
3. **Each tool says how long** (items.json `free_s`): spear 0.38 s after its blow, club
   0.26, fist 0.12, knife 0.04; axes and picks the default 0.08, so chopping and mining
   stay loose. One rule for all: an axe with no commitment would be the best weapon.
4. **The run is not cut dead**: it dies away over 0.1 s, about 0.4 m from a jog. In the
   air the body flies on as it was going. A swimmer's or a passenger's feet are not
   held, only their aim.
5. **Nothing the player does ends a swing early.** Dying does.

## Not here

A dodge, a block, stagger, lock-on, and cancelling a recovery with any of them.

Guard: `--commit-test`, with a control that keeps no aim and hits the wrong sheep.
