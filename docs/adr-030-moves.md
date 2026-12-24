# ADR-030: moves -- animations as data

2026-12-24. Built. Played once: the throws kept; the thrust, "a little sluggish",
retuned after (0.30 s to the blow, a 1 m step, the lunge held) and not played since. The spear's thrust and throw, and the
torch's throw.

## Why

The clip library has no thrust and no overarm throw. The thrust borrowed the
sword slash; a throw left the hand on the click and a punch played after it.
More custom animation will follow, so this is a way to write one, not two clips.

## Decisions

1. **A move is a ROW** of `game/data/moves.json` (`engine/character/moves.h`).
   It says where the FIST goes, which way the thing in it POINTS, how the trunk
   turns and where the feet step. It names no joint. `CharacterAnimator::
   apply_move` solves the joints every frame for the body it is on, over the
   locomotion. Hands' places scale with the arm.
2. **Its clock is `u`, and gameplay's**: -1 the press, 0 the moment (the blow
   lands, the thing leaves the hand), 1 the end. items.json owns the seconds
   (`impact_s`, `recover_s`; a throw's `draw_s`, `release_s`), so an animation
   cannot drift from its blow.
3. **The spear is one-handed**, to sit beside a shield later. No two-handed mode:
   with no shields one-handed would only be the worse choice. A polearm can be
   two-handed.
4. **The thrust is underarm, the throw overarm, and they are opposite grips.**
   Overarm, the thumb is towards the butt. The spear keeps pointing forward while
   the FIST rolls over (`thumb` against `point`) and slides to the balance.
5. **A wrist only goes so far** (50 to 110 degrees from the forearm); past that the
   thing leans in the fist.
6. **The thrust carries the body** 1 m (`travel`, through physics: `lunge_frame`).
   A walk already that fast gets nothing on top. Half of it crouched; none over an
   edge, in water or in the air.
7. **Quick throw**: 0.2 s back, 0.08 s through. **Aimed**: the arm is half back at
   once and the rest with the strength; a click lets go 0.08 s later. Letting the
   right button go after the click does not stop it; putting the thing away does.
8. **The legs are the move's only standing still**; walking keeps its own.

The spear is 25 cm longer and its reach 2.8 m (was 3.2): its point is drawn 2.4 m
ahead of the feet at full stretch.

## Making one

Write the row, then `engine.exe --move-sheet <id>` (`--move-view side|front|play`,
`--move-frames n`, `--move-pitch rad`, `--move-numbers`, `--character female`) and
`python -I tools/profile/move_strip.py <id>` for a strip and slow GIFs. The report
gives the point's speed, the elbow, and anything out of reach. F12 reloads the
table in the game. What was learned:

- Put full stretch just AFTER 0, or the hand is slowing as the blow lands.
- Give the held thing a `point` track. Left to the fist, a wrist limit reached in
  the whip snapped a torch round at 50 m/s.
- Try both bodies: narrower shoulders carry the hand less far for the same twist.

Guards: `--throw-test` A3 (the table) and H (timing, the draw, cancelling, the step,
the brink); `--reload-test`.
