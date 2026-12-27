# ADR-027: throwing what is in the hand

2026-12-22. The torch (phase 1) and the spear (phase 2) are built, not yet
played. The bow is decided here and not built.

## The controls

**Hold the right mouse button to aim, left click to throw, let go of the right
button to put the arm down.** The strength builds over the item's `charge_s` and
stays at full; the wheel sets it by hand from then on, because a strength that
only climbs can be overshot and then only cancelled. Aiming, the player faces the
view, cannot sprint, and the camera eases out over the right shoulder -- from
straight behind, the arc runs up the player's own back and cannot be read.

Right mouse was free for this: the hammer's menu and the jackhammer's fill are
the only other things on it, and neither can be thrown.

## Decisions

1. **What a throw is worth is a row, not code** (items.json `throw`: speeds,
   charge, loft, spin, damage, stamina, mass, density, `arc`, skill, clip). Any
   tool with a `held` mesh can have one. A typo is refused.
2. **A thing thrown is one more DROP** (`Drops::Shape::Held`), so physics,
   floating, saving and E are the drop layer's. It is the player's own, and so
   unlike loot: it never merges, never despawns, is never caught. **E takes it**
   (and coming near it, for a row that says `auto_pickup`), and it goes back into the hand it left if
   that is empty. With another of the same in the bag, that one comes to hand IN
   THE SLOT THE FIRST WAS THROWN FROM, so the hotkey goes on working and the hotbar
   marks it; fetched into an empty hand, a thing returns to that slot too.
3. **The arc shown is the arc flown.** The body has no drag until it first
   touches something, and the arc is stepped as physics steps it, ended by
   the thing's own shape swept along it, turning as it will turn (a thin ray slid
   past slopes that half a metre of tumbling torch clips; a 20 cm ball ended the
   arc on a trunk the torch goes by, 17 m short: end over end it is 3 cm across).
4. **The blow is spent on the flight it was thrown on**, once, at the first
   creature. It goes through `strike_creature`, so it bleeds, is remembered, and
   turns the creature on the thrower like any other. The torch does 1.
5. **A burning torch carries its light** (`thrown_lights`): the torch's own 200
   lm, flames and sparks, a shadow, out of the surface cache because it moves.
   Water puts it out; picked up, it burns again.
6. **What it lay on can go** -- dug, taken down, sailed away -- and it falls.

## The spear (phase 2)

- **Left click throws it at 75% of its hardest speed**, no aiming (`quick`);
  right mouse aims it as the torch is aimed, up to all of it. **Its thrust moved
  to MIDDLE click**, since one button cannot be both. The quick throw shows no
  arc, so it is aimed at the point under the crosshair and not beside it by a
  shoulder's width, a little high: level at about five metres, dropping after.
- **It flies POINT FIRST and STICKS** (`flight`: `point`). In the air it has no
  body: it goes along its exact path and its point is swept, from the head on
  the first frame, so nothing at arm's length is passed through. It sticks in
  whatever that meets, skids off anything met at under twelve degrees, and the
  sea takes its way off it and floats it.
- **Damage goes with the speed it HITS at** (`damage_by_speed`): 40 at the
  hardest throw, 30 at the quick one, 15 at the weakest, times the spears skill;
  thrown from a height it does more, to half as much again. A thrust does 24.
- **Taken back by coming near** (`auto_pickup`): within a metre of the body, or
  pick-up reach if that is further, into an empty hand. The torch has no such
  key, on purpose: it is left lying to see by. E takes either.
- **It cannot be lost up a tree**: stuck where its middle is over 2.6 m from the
  ground, it works loose after three seconds. What it is stuck in going (dug,
  felled, taken down) drops it too.
- From a creature it falls to the ground; it does not stay in it. One that did
  would leave with a fleeing sheep, and freeze and be saved with it.

## What else this should carry

- **The bow: the same aim, no arc** (`"arc": false`), because reading the drop is
  the skill, as Valheim has it. The row and the aim carry over; four things do
  not. Ammunition (what leaves the bag is not what is in the hand). Convergence:
  with no arc the crosshair must mean something, so an arrow leaves the bow aimed
  at the point under it. A draw that shows: a pose, and a crosshair that closes,
  since the arc is what shows the strength now. And letting go of ONE button to
  loose, rather than a click, is worth trying in play. Arrows are also many and
  small: they should be simulated as rays, not bodies, and become drops only
  where they land.
- **Later rows with no new code**: a stone (a lure or a cheap ranged blow), a
  firepot once something can burn.
- **Creatures and a thrown thing**: it makes no noise they hear and they do not
  mind the flame. A torch as a lure, or as a thing beasts keep away from, is the
  most promising idea here and belongs to the perception layer (ADR-007).

## Thrown on the run (2026-12-26)

Played: torches "disappeared", mostly when thrown on the move. They had not gone
into the ground: **the player ran into them**. A soft throw is slower than a
sprint, and the knock that lets a player shove logs gave whatever they walked into
70 kg times their speed -- on 0.7 kg, 800 m/s, a kilometre off in two seconds. So
(`PhysicsWorld::update`, `step_body`):

- **A knock never sends a thing off faster than it was walked into**, however
  light. Loot in the air had the same fault. Logs, heavier than the player, are
  knocked as before.
- **What is thrown passes through the player** (`thrown_`), so the arc flown is
  the arc shown on the run too. `BIOMES_THROWN_SOLID=1` is the A/B.

Section S of the guard throws at a sprint and follows each torch until it lies;
`BIOMES_THROW_SWEEP="<runs> <m/s> <fps>"` runs that alone for longer, to
`build/throw_sweep_<m/s>_<fps>.txt`. Before: 16 of 109 lost. After: 0 of 388,
standing and sprinting, at 30, 60 and 144 fps.

**The guard goes by the rule, not the hill** (2026-12-27): the start has stood on a slope
since v54, where a torch rolls on 7 m and a flat throw of the spear skids. Section G1 asks
that a spear sticks or skids as the angle it met says; section L how far a torch goes on
ground cut level (3.5 m at most).

## The guard

`--throw-test` (`build/throw_test.txt`, exit code = failures; stills
`throw_arc.bmp`, `throw_torch.bmp`, `throw_close.bmp`). Twelve throws at three
strengths land within 0.09 m of the arc's end (0.74 before 2026-12-23). **A contact is not reported when it
begins as a speculative one**, so a fast glancing bounce went unseen and the thing
flew on armed to its second: a thrown thing's knock is read from its velocity too
(`Drops::update`).

**The arm behind a throw, and when the thing leaves the hand: docs/adr-030-moves.md.**

## How it lands (2026-12-23)

- **The body is the thing's own shape** (`build_thrown_models`,
  `PhysicsWorld::add_compound`): the haft a six-sided stick, the head the hull of
  what stands out of it, each as dense as its material. One hull round the lot
  was a smooth cone. The drop's pose is of the CENTRE OF MASS, which is what
  flies the arc.
- **`friction` is what it finds on the ground** (0.65, wood on turf; `bounce`
  0.12). Terrain bodies carry Jolt's default 0.2 and two frictions combine as the
  root of their product, so 0.8 asked of a body alone was 0.4 underfoot. Logs and
  loot still are: they were tuned that way. A torch at strength 0.6 goes 0.2 to
  3.7 m along the ground (the last down a slope); drag acts on it only there.
- **Only the ground presses the grass** (`Drop::grounded`,
  `PhysicsWorld::on_ground`): every loose drop had pressed it every frame of its
  flight, so a throw mowed a path under its arc. A trail where it slides, a disc
  where it lies, a spear where its point is in the ground, nothing in the air or
  against a trunk. `touches()` says when a contact BEGAN; `on_ground` that there
  is one. Kill loot and gore chunks go by it too. `--throw-test` B1.
