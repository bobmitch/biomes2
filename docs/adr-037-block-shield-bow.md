# ADR-037: the guard, the shield and the bow

2026-12-27. ADR-036 phase 2, agreed as a plan. **All three parts
are built, not yet played.**

## 1. The guard and the parry

1. **Hold the right button** and what is in the hand is held up in the way: any axe, pick,
   club or knife. Not bare hands, the hammer or the jackhammer, and not what the right
   button aims, the spear and the torch.
2. **A blow from the front 120 degrees**: 40% of its damage comes through, 60% of the poise
   it would wear, against the body's own plus 15 of the guard's; it costs 0.8 stamina a
   point of its damage, and 2 points of the weapon. With no stamina for it the blow lands
   whole. A knife lets 65% and 80% through. What a blow builds (bleeding) goes with the
   damage.
3. **Heavy blows break it.** Broken poise is the stagger it always was, so no new rule:

   | | nothing worn (10 + 15) | leather (26 + 15) |
   | --- | --- | --- |
   | satyr, 20 | the third within 5 s | the fourth |
   | goat, 22 | the second | the fourth |
   | cyclops, 45 | at once | the second |

4. **A parry is a guard raised no more than 0.2 s before the blow**: nothing lost, and 30
   off the attacker's poise. One staggers a satyr or a goat, three a cyclops.
5. **The parry is the press's.** A guard that comes back up by itself after a swing or a
   stagger, the button still down, only blocks; and one let down and put straight up again
   gives none for 0.4 s.
6. **It is a walk**, facing the look. A swing, a dodge or a sprint drops it. A committed
   swing (ADR-031) cannot be blocked out of. A dodge goes from it as from a jog.
7. **Not a falling tree**, a fire or a long drop.
8. **The player struck judges it** (ADR-036 decision 4): `meet_guard` asks only what they
   are doing (`Player::guard`) and where the blow came from.

Numbers: items.json `player.guard`, and a tool's own `guard`. Timing:
`engine/player/guard.h`. Look: moves.json `guard`, whose u runs 0 (held) to 0.4 (knocked
back). Guard: `--block-test`; `--block-test --block-stills <item>` with
`tools/profile/move_strip.py guard_<item>` to look at it (a second word is worn for it,
`wooden_shield`; a third, `rest`, is not guarding).

## 2. The shield

1. **A slot of its own** (`kWearShield`, the fifth thing worn), on the left arm beside
   whatever the right hand holds. So its weight (4 kg) is in the load, and saving, graves
   and mending came with it. No blow lands on it by chance: it stops what it is held up to.
2. **With one on the arm the right button always guards**: the spear and the torch give up
   the aimed throw, and the spear keeps its quick one. Bare hands can guard with it; the
   hammer cannot.
3. **On the back with both hands busy** (a pick, later the bow) and in the water. A pick
   then guards as it does without one.
4. **It stops 90%** of the damage and 65% of the poise, for 60% of a weapon's stamina, and
   a parry with it takes 40 off the attacker:

   | | nothing worn (10 + 15) | leather (26 + 15) |
   | --- | --- | --- |
   | satyr, 20 | the fourth within 5 s | the sixth |
   | cyclops, 45 | the second | the third |

5. **It wears by what it stops**, 8 points a satyr's blow of its 250. Worn through it comes
   off the arm into the bag, broken. 8 wood and 2 leather at a workbench.
6. **Drawn from a row** (`wear.shield`, `build_shield`), rigid, and placed by the forearm
   (`CharacterAnimator::shield_matrix`): square to it, as near as that goes to facing out
   from the side, or straight ahead while it is up. The renderer holds two things a body
   now, `kHeldBone` and `kOffBone`. The guard's pose is moves.json `shield_guard`; in every
   other clip the arm carries it as it swings.

## 3. The bow (built and played 2026-12-27)

- **Hold left to draw, let go to loose, right lets it down.** 0.8 s to fully back, 6
  stamina to begin and 4 a second held there. Under a quarter drawn nothing is loosed. A
  press while the arm is still coming back from the last is kept while it is held.
  Drawing, the player walks, faces the look, and the camera goes over the shoulder as for
  an aimed throw. A stagger, a dodge, water, a raft or changing hands lets it down.
- **No arc** (ADR-027): two ticks close on the crosshair. The arrow leaves for the point
  under it at 20 to 60 m/s by the draw and falls: 0.7 m in 15 and 2.8 in 30 (the world's
  gravity is 22).
- **An arrow is an item with a `throw` row** and flies as the spear does (`fly_point`), but
  it is SPENT (decided in play; they could be taken back at first). It sticks where it hits
  at any angle, stands there `stays_s` (60 s) and fades. Nobody can take it, it is not
  saved, and past 40 of them the oldest goes.
- **One that hits a creature stays in it** (`body_arrow_in`, main.cpp): the flight is met
  with the skin as posed that frame, and the arrow fixed to the joint it went in at, so it
  moves with the creature, falls with its body and goes when that bursts.
- **A STREAK follows it** (`engine/render/trails.h`; the row's `trail_s` 0.4 and `trail_m`):
  a pale ribbon along where it has been, never under 3 pixels wide, tapering and fading, as
  it could not be seen in flight. Its own pass, beside the lightning's; its brightness goes
  by the eye's exposure, and less at night. The spear has none; any `throw` row may.
- 28 damage fully drawn, by the speed it hits at; three times that on a creature that has
  not noticed. `bows` is its skill. The bow wears a point an arrow.
- **Two-handed**, so a shield is on the back, and a bow blocks nothing.
- **Drawn in the LEFT hand** (`CharacterRenderer::set_bow`), the arrow in the right. The
  mesh is on two bone records, the bow's and its string's middle, and the string's is drawn
  back to the right fist: that is what bends it. The pose is moves.json's `bow_draw`.
- The machine it was loosed on says what it hits (ADR-036 decision 4).

`--bow-test` is the guard; `--bow-test --bow-stills` with `move_strip.py bow` the pictures.

## Not here

A blocking skill, a riposte bonus on a parried enemy, lock-on, creatures that guard.
