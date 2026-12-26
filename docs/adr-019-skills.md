# ADR-019: Skills -- XP from doing, 0 to 100, and what a level buys

Status: **proposed**, 2026-12-13. **Phase 1 is built** (`--skills-test`,
`--wildlife-test` W14, the woodcutting line in `--fell`). Not yet played in
the window.

Decided with Mitch on 2026-12-13:

- **Doing a thing trains it.** Most actions give XP in a skill, and every
  skill runs from 0 to 100. Early levels come fast and later ones slowly
  (diminishing returns).
- **The first skills**: sneaking, sprinting, jumping, swimming, the weapon
  TYPES (axes, clubs, spears, unarmed), the weapon USES (one-handed,
  two-handed, thrown), woodcutting, and **pick-up reach**.
- **A swing at a creature trains its type AND its use.** Chopping wood
  trains **woodcutting**, not axes, so a forester and a fighter grow
  apart.
- **Benefits are smooth, and the best ones unlock at milestones.** Every
  skill gives a continuous bonus from 0 to 100 (less stamina, less noise,
  more damage). Named PERKS switch on at a fixed level and grow from there.
  The first one is the **critical hit**, from level 50 of a weapon type.
- **Death costs the progress toward the next level**, and never a whole
  level. A level you have reached stays reached.
- **Pick-up reach** is a radius, 0.5 m at level 0 to 5 m at 100, inside
  which items lying on the ground go into the bag with no key pressed. It
  covers **everything a player's action put on the ground**: a kill's loot,
  a felled tree's wood, the branches a struck sapling drops, and what a
  broken building piece refunds. It does NOT cover forage (loose stones,
  fallen branches, berry bushes, untouched plants), which still need E,
  and it never covers a grave.

## Context

- **Nothing in the engine remembers what the player is GOOD at.** The
  character file holds the bag, the foods, the held set (which unlocks
  recipes), the journal and the per-world records. A player who has felled
  three hundred trees chops exactly like one who has felled none. Valheim's
  skills are what this follows, as the survival rules already do
  (memory: gameplay follows Valheim).
- **Every action this ADR trains already happens in ONE place.** The swing
  lands in `land_swing`. Sprinting, swimming and the drains are
  `Survival::update`. A jump is paid for in one line of the window loop.
  The player's noise and visibility are `Stealth::update`. A pick-up is
  `pick_up` (E) or `drops_catch` (loot caught in the air). So XP and the
  benefits each hang off a call that exists.
- **Every item lying on the ground is already a player's doing.** The
  layer that holds them (`engine/props/drops.h`) is fed only by felled
  wood, kill loot, a struck sapling's branches, refunds, the cooking spit
  and a Gift that did not fit. Forage (stones, fallen branches, plants) is a
  separate layer (`engine/props/forage.h`), and graves and gibs are drops
  that already mark themselves. So the rule "auto-pickup only what an
  action left" needs NO new flag. It is "every drop that is not a grave or
  a gib".

## Decisions

### 1. A skill is a ROW of data

`game/data/skills.json` (outside the golden hash, like everything in
`game/data/`). A row is `id`, `name`, `group` (for the UI: movement,
weapons, uses, gathering), `rate` (a multiplier on the XP it is given),
`effects` and `perks`. `engine/player/skills.{h,cpp}` loads it and refuses
a typo the way every table here does: an unknown effect name, an unknown
action, a perk with no level.

**The engine never names a skill.** It names ACTIONS, a closed vocabulary
(`sprint`, `jump`, `sneak`, `swim`, `chop`, `pickup`, and a weapon's own
`skill` and `use_skill` from items.json). skills.json's `actions` block
binds each action to the skill it trains. The fist's type is the player
block's `fist.skill`. That is invariant 7's rule applied one table over: an
engine that tests `"axes"` is an engine that has to be edited to add maces.

### 2. The curve: Valheim's, in data

A skill holds a whole LEVEL (0..100) and the XP gathered toward the next.
The XP one level costs is

    need(L) = base + scale x (L + 1)^power

and skills.json's `curve` block is `{base 0.5, scale 0.5, power 1.5}`,
which is Valheim's. Level 1 costs 1 XP, level 10 about 18, level 50 about
182 and level 99 about 500. With one XP a swing that is about 70 swings to
level 10, about 4,000 to level 50 and about 20,000 to 100: quick at first,
then a long road. `xp_scale` multiplies every gain, so the whole pace is one
number.

The value every benefit reads is the level PLUS the progress, so a skill
improves a little with every action and not in steps.

### 3. Where XP comes from

The amounts are skills.json's `xp` block, per action, scaled by the skill's
`rate` and `xp_scale`:

| action | when | trains |
| --- | --- | --- |
| `sprint` | per second sprinting on foot | sprinting |
| `jump` | per jump paid for | jumping |
| `sneak` | per second moving crouched; double with a creature within `sneak_near_m` | sneaking |
| `swim` | per second swimming under way | swimming |
| a weapon hit | per creature a swing strikes | the tool's `skill` and `use_skill` |
| `chop` | per piece of wood a swing bites (not "too hard") | woodcutting |
| `pickup` | per stack picked up, by E, caught or by reach | pick-up reach |

**A hit trains; a swing at the air does not.** Otherwise standing still
and clicking is the best way to learn a weapon.

### 4. Benefits: smooth effects and milestone perks

An effect is a number that moves with the skill. It is a closed vocabulary
the engine reads, each with its value at level 0 and at level 100,
interpolated linearly in between:

| effect | applies to |
| --- | --- |
| `stamina_mult` | the action's stamina cost (sprint drain, jump, swim drain, a swing) |
| `damage_mult` | a weapon type's damage on a creature; woodcutting's on wood |
| `noise_db` | added to the crouched gait's level (sneaking) |
| `visibility_mult` | on the crouched visibility (sneaking) |
| `radius_m` | pick-up reach |
| `carry_mult` | what is left of what a tool in the hand takes off a run (ADR-033), by its use |

A PERK is an effect with a `from` level. It is nothing below that, its
`start` value at `from`, and its `end` value at 100. The first is the
critical hit, on every weapon type: `crit_chance` from 5% at level 50 to
20% at 100, each crit doing `crit_mult` (2x). The roll is deterministic
from the swing's own count, so a test can reproduce it. A crit says so on
the HUD and throws a bigger burst of blood.

Woodcutting's is A CLEAN BITE (2026-12-26): from 25, one swing in ten does wood
double damage, one in four at 100, by the same two effects on the `chop` action's
skill and a roll of its own (`clean_bite`). It says so, louder and with three times
the chips. Creatures never feel it, nor wood a weapon's critical hit.

More perks are rows, not code, as long as they are made of effects the
engine already reads.

### 5. Weapons: type and use, woodcutting apart

items.json gives each tool a `skill` (its type: `axes`, `clubs`,
`spears`) and a `use_skill` (`one_handed`, `two_handed`). The fist is
`unarmed` and has no use. The two skills split the benefits so a hit means
something in both:

- the **type** raises damage and unlocks crits;
- the **use** lowers the swing's stamina cost, and from 25 what carrying it takes off a
  run. Mining and digging train a pick's use too (2026-12-26).

An axe swung at a tree trains **woodcutting**, which raises the damage done
to wood (so the same axe fells in fewer swings). It does not lower the
swing's stamina: that is paid on the press, before anyone knows whether
the swing will meet wood or a creature, so it is the use skill's. A swing that hits a tree AND a creature trains both.

**`thrown` exists and nothing trains it yet.** Nothing in the game is
thrown (the spear is not). The row is in the table, hidden from the UI
while it is at zero, so it appears the day a throw does.

### 6. Death loses the progress toward the next level

`Skills::on_death` sets every skill's progress to zero and leaves its level
alone. That is the cost Mitch chose: dying hurts most a player who was
about to level up, and never takes back what was reached. It is one place,
`die_and_wake`, beside the grave.

### 7. Pick-up reach: what is lying about comes to the bag

Every frame on foot, every drop within the skill's radius of the player's
body goes into the bag, if there is room for the whole stack. "Within" is
the GAP between the body's surface (the capsule) and the drop's own, so at
level 0 a hand's breadth -- walking into a thing picks it up. (It was first
measured from the capsule's axis to the drop's middle, and a wood bundle,
which is solid, could then never be reached at all.) A drop
qualifies if it is not a grave, not a gib, and not fading out. A flying
drop qualifies once it is past `catch_grace_s`, like the touch catch,
which stays as it is.

**Everything it would take is CUED**: pale motes rise off it (a `glint`
particle, scaled to the eye so it reads by day and night without lighting
anything), so a thing lost in the grass or down a hole can be found. Built
2026-12-13; see CLAUDE.md's Skills section.

**It flies to them** (2026-12-23): what qualifies sets off for the player, with
no body, and is in the bag when it reaches the middle of them. Room is asked
for as it sets off and again as it arrives; with none by then it falls beside
them. E, the touch catch and a thrown weapon coming back go the same way.

It reports "Picked up: 3 Wood" as E does, and trains the skill. E still
works on a drop out of reach.

**Not done, and needed the day it exists**: a player DROPPING something
from the bag would have it swept straight back up. Valheim marks a dropped
item so it is not picked up until the player has walked away from it. That
is one flag on the drop when that feature is built.

### 8. Saved with the CHARACTER

Skills belong to the person (ADR-015 decision 10): `skill <id> <level>
<progress>` lines in the character file, written by id so the table can
change under a save. A skill the table has not got is dropped. A new skill
starts at 0.

### 9. What the player sees

- **A Skills panel** in the journal (J), as its own tab: each skill's name,
  level, a bar for the progress to the next level, its current benefits in
  words ("Sprint stamina -18%"), and the next perk and the level it
  unlocks at.
- **A toast on level-up**, through the journal like a recipe's ("Sprinting
  rose to 12"), so it is also in the log. When a perk unlocks, the toast
  says so.

## Phases

1. The table, the curve, saving, death, XP from every action above, every
   benefit above, crits, pick-up reach, the panel and the toasts.
   `--skills-test` is the guard: the curve, the effects and perks, a save
   round trip, death, and through the window's own paths (`land_swing`,
   the pick-up frame) a hit that trains a type and a use, a chop that trains
   woodcutting, a crit that does double damage, and loot swept up at the
   radius and not beyond it.
2. Later: thrown weapons, perks that are not just numbers (a sprint that
   lasts longer, a quieter landing), and a dropped-by-the-player flag.

## Not decided

- Whether high skill should ever be capped by something else (a
  station-level, a boss).
- Whether skills should DRAIN without use, as some games do. Not planned.
- Exact numbers. They are all in skills.json and are guesses until played.
