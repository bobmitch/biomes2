# ADR-037: the guard, the shield and the bow

2026-12-27. ADR-036 phase 2, agreed as a plan. **Part 1, the guard and the parry, is
built, not yet played.** Parts 2 and 3 are the plan.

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
`tools/profile/move_strip.py guard_<item>` to look at it.

## 2. The shield (next)

A wooden shield on the left arm beside any one-handed weapon, stopping far more; it wears,
is mended and counts in the load. Two-handed tools and the bow put it on the back. **With
one, the right button always guards**, so the spear and torch give up the aimed throw and
the spear keeps its quick one. The off arm needs a layer of its own (docs/gaps.md).

## 3. The bow (after it)

Hold left to draw, let go to loose, right to cancel; no arc (ADR-027). The arrow leaves
aimed at the point under the crosshair and drops. Arrows are ammunition, flown as rays, and
become things to pick up where they land. The shooter's machine says what one hit.

## Not here

A blocking skill, a riposte bonus on a parried enemy, lock-on, creatures that guard.
