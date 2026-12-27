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
6. *(Superseded by ADR-035: creatures track and come on now.)* **Creatures commit too** (the same day). For the last `commit_s` of its windup
   (creatures.json `attack`) a creature may neither turn nor walk, whatever its script
   asks, and for 0.3 s past the blow (`Combat::committed`, `Locomotion::held`). Before
   that it follows its mark. Scripts call `c:face` every tick they see the player, so
   until this a sidestep could never work. The window is sized so that jogging round it
   from the moment it commits gets clear of its arc: mimic 0.42 s, goat 0.35, the Satyr
   Lord and the cyclopes 0.60. It leaves about a tenth of a second to react.

## Not here

A block, stagger and lock-on. The dodge is ADR-032, and cuts a recovery short.

Guards: `--commit-test`, with a control that keeps no aim and hits the wrong sheep;
`--combat-test` C4, every attacking creature stood before, stepped round, and stepped
round with nothing held (the control, which is hit).
