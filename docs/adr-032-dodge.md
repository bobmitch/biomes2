# ADR-032: the dodge

2026-12-24. Built, not yet played. The way out that committed swings (ADR-031) need.

## Decisions

1. **It is the crouch key, judged by the pace** (`dodge_frame`): at a jog or a sprint
   it is a dodge the way the player is GOING; standing, slow walking (Caps Lock) or
   already sneaking it is the crouch it always was. In water Ctrl still dives. The pace
   is the one ASKED FOR, so it answers on the first step of a run.
2. **3.8 m from a jog, 4.8 from a sprint, in 0.65 s**, fastest as it goes and down to
   about a jog as the feet come under again. Its way and the body's facing are set: it
   is as committed as a swing, and nothing else can be done in it.
3. **No creature's blow lands from 0.05 to 0.38 s of it** (`dodge_safe`). After that the
   player is getting up and can be hit. A falling tree and a long drop still hurt.
4. **12 stamina** of the 50 a new player has; with too little there is no dodge.
   0.12 s between two.
5. **A press is kept 0.3 s.** During a committed swing it goes as the swing lets go,
   cutting the rest of its recovery short; earlier than that it is lost. A swing clicked
   during a dodge goes as the dodge ends.
6. **It is as low as a crouch** to physics, so it passes under what a crouch does; with
   no room to rise the player is left crouching.
7. **The clip is UAL's `Roll`** (CC0, already packed), its first 1.1 s played in the
   dodge's time over the whole body (`LocomotionInput::body_clip`).

The numbers are items.json `player.dodge`; F12 reloads them.

## Not here

Rolling off a ledge is allowed, as walking off one is. No weight or armour makes it
slower. No backstep from standing: crouch there is a crouch.

Guard: `--dodge-test`; `--dodge-test --dodge-stills 12` with `tools/profile/
move_strip.py dodge` to look at it.
