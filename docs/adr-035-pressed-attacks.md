# ADR-035: creatures press their attacks

2026-12-26. Built, not yet played. Supersedes ADR-031 decision 6; the player's own
swings stay as committed as they were.

## Why

A creature stood still through its windup and was set for the last 0.35 to 0.6 s of
it, so walking backwards beat every attack in the game.

## Decisions

1. **It tracks until 0.15 s before the blow** (`commit_s`), every frame, not on its
   script's think tick (`Combat::drive`, which `Locomotion::drive` puts over its path,
   its script and `held`). It aims where its mark WILL be by the blow, so going round it
   steadily is hit and only a change of mind inside the last 0.15 s steps aside.
2. **It comes on while it swings** (`advance`: walk or run), to half a metre inside its
   reach, along the navmesh. The satyr and the Satyr Lord run: backing off at a jog is
   hit, sprinting away is not. The cyclopes walk, and turn at half the rate (`tempo`).
3. **Arcs are narrower** (100-110 to 40 degrees, the cyclopes' 80 to 36): the tracking
   does the aiming now, and a wide arc would make the last-moment step useless.
4. **Planted for 0.6 s after the blow** (`follow_s`), hit or miss: the player's opening.
   Then it closes again while it waits out `recover_s`.
5. **The goat rears from a standstill and stomps** (`leap_m` 2.2 over the last `leap_s`
   0.22). It turns after its mark while it is up, never past 90 degrees either side of
   the way it faced as it reared (`track_deg` 180), and nobody behind that line is hit.
   It is up in a third of a second and hangs there for another (`windup_s` 0.85; it was
   0.6 and too quick to read).
   It rears only at what is in front of it. This replaced the butt.
6. **A stagger ends any of them**, as before (ADR-033).
7. **A swing belongs to a creature, not its id** (`Mob::serial`): ids are given out
   again, and a fresh satyr was once driven by a dead one's swing.

## Known

- The goat's longer rear can be jogged out of, or round, by someone who goes within
  about 0.2 s of it. Later than that it takes a sprint or a roll.
- A last-moment jog aside clears the satyr and the goat. The Lord and the cyclopes stand
  further off, so theirs wants a sprint or a roll.

Guard: `--combat-test` C4, each attacker against a player standing, backing off,
sprinting off, going round and stepping late, with nothing driving it as the control.
`--shot ... --creature goat 3.2 0 0 1 0 3.4 90` stands the goat in its rear (3 to 4 is
the blow, 3.5 landing).
