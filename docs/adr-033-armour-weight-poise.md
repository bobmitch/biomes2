# ADR-033: armour slots, weight, poise and stagger

2026-12-25. **Phases 1 and 2 are built and played ("a solid opening
for now"; the numbers may be revisited soon)**: axes against flesh, and poise
and stagger for both sides. **Phase 3, weight and loads, is built and played (2026-12-26,
"feels good so far")**; what a tool in the hand takes off a run was added after that.
**There is NO COPPER ARMOUR** (Mitch, 2026-12-26): the first heavy set is BRONZE, and waits
for tin. The neck and its charms wait too.
**Phase 4, the feet, is built and played (2026-12-26, "feels good"); NOTHING IS WORN ON THE HANDS**
(decision 1). What differs from the plan is under "As built". The rest is proposed. Every number here is a first guess to be
played, and lives in data. The garments it dresses the player in (leather and wool:
head, chest, legs) are built; the rules they play by are what this changes.

## Why

- **Armour asks no question.** Leather costs 16% more stamina on everything and takes
  an 8-point blow down to 2.67. The player wears it or does not, and nothing about how
  they fight changes.
- **Being hit means nothing but health.** Neither side can be interrupted, so
  committed swings (ADR-031) are a risk only in numbers, and two creatures in reach are
  an unbroken stream of blows (gaps.md).
- **The aim** is Elden Ring's fighting on Valheim's progression: what is worn should
  decide HOW a fight is fought, and materials how far the player has come.

## Decisions

### 1. Five slots: four of armour and a charm

| slot | share of a set | wool | leather | bronze |
| --- | --- | --- | --- | --- |
| head | 20% | hood | cap | later |
| chest | 40% | tunic | tunic | later |
| legs | 25% | leggings | trousers | later |
| feet | 15% | foot wraps | boots | later |
| neck | none | a charm: no armour, no weight, not cloth | | |

- The share applies to armour, weight and poise alike, so a piece is judged by its
  size and its material, and a mixed set is simply the sum. There is **no set bonus**:
  it would punish mixing, which is the interesting part.
- **A charm works only while worn**, from a closed list of effects the loader checks.
  It is not a capability: those are kept for ever once held (ADR-015).
- **No slot for the hands** (Mitch, 2026-12-26). Mitts and gloves were built and taken out
  the same day: the hands hold things, and clothing on them has to work with every tool,
  weapon and grip there is or will be. What goes on a hand later is a WEAPON (claws, say),
  which is held like any other. Their tenth went half to the head and half to the feet.
- No cloak yet. It needs cloth that moves.
- **Slots of their own**: what is worn is out of the bag, so a set costs none of its 32
  cells. An older save's marks (`worn <part> <slot>`) are moved across on load, and
  `WearSlot` gains feet 3 and neck 4 AFTER the three it had so that they can be.

### 2. Three numbers a piece, and `stamina_cost` goes

`armor` (health kept), `weight_kg` (movement lost) and `poise` (being knocked about).
Whole sets, all four pieces:

| set | armour | weight | poise | noise | character |
| --- | --- | --- | --- | --- | --- |
| none | 0 | 0 | 10 (the body's own) | 0 | |
| wool | 2.5 | 4 kg | +4 | 0 | light and quiet; warmth, when cold exists |
| leather | 6 | 10 kg | +16 | +2 dB | the all-rounder |
| bronze | 10 | 20 kg | +42 | +6 dB | stands its ground, and is heard coming |

- **The Valheim armour curve stays.** Health taken from the blows there are now:

| blow | none | wool | leather | bronze |
| --- | --- | --- | --- | --- |
| satyr, 8 | 8 | 5.5 | 2.67 | 1.6 |
| goat, 10 | 10 | 7.5 | 4.17 | 2.5 |
| cyclops, 16 | 16 | 13.5 | 10 | 6.4 |
| Satyr Lord and warden, 18 | 18 | 15.5 | 12 | 8.1 |

  Leather already makes one satyr harmless in health. That is why bronze adds little
  armour and a great deal of poise.
- The set totals of wool and leather are today's, now spread over four pieces, so
  the three there were are 85% of a set.
- Noise is added to the gaits' levels (items.json `stealth`). A bronze set's walk is
  heard by a satyr at 12.6 m instead of 6.3, its crouch walk at 2.2 instead of 1.1.

### 3. Weight costs movement, never every action

The weight WORN picks one of three loads. What is in the bag or the hand does not
count: a hotbar key would otherwise change how the player rolls in mid-fight.

| load | worn | jog and sprint | stamina regen | dodge from a jog / sprint | time | safe | again |
| --- | --- | --- | --- | --- | --- | --- | --- |
| light | to 6 kg | as now | as now | 4.2 / 5.3 m | 0.62 s | 0.05-0.38 s | 0.10 s |
| medium | to 14 kg | -3% | -10% | 3.8 / 4.8 m (now) | 0.65 s | 0.05-0.38 s | 0.12 s |
| heavy | over 14 kg | -8% | -25% | 3.0 / 3.8 m | 0.75 s | 0.05-0.30 s | 0.35 s |

- **Stamina costs stop scaling with clothes.** A dearer axe swing is a tax on chopping
  wood, not a choice in a fight. `stamina_cost` and `Survival::stamina_scale` go.
- **Tiers, not a slope**: a slope has nothing to aim at. A line gives a puzzle, and the
  weights are set so it is a good one: a bronze chest with leather everywhere else is
  14 kg, just medium; a leather chest over wool is 6.4, just past light; leather
  trousers with wool elsewhere are 5.5, light.
- **Light and medium share one safe window.** Leather is what most players will wear,
  and a shorter window there would be a tax on progress.
- A heavy jog is 4.6 m/s against a satyr's run of 5.0, so the heavy player cannot back
  off for ever. A heavy sprint, 7.4, still outruns everything there is.

### 4. Poise: a bar a blow wears down

- Each blow has a `poise` of its own. It is taken from the struck body's poise. **While
  any is left** the blow does its damage and nothing else: a swing in flight goes on and
  lands. **When it reaches nothing, the body staggers.**
- It comes back whole 5 s after the last blow (a creature's after 6), and as a stagger
  ends. It does not trickle back, so the player can count.
- Armour does not reduce poise damage. Two reductions would hide each other.
- **The stamina a creature's blow takes now is taken only when poise breaks.** Holding
  should be worth something.

Blows on the player, and which one in a row staggers:

| | poise | none (10) | wool (14) | leather (26) | bronze (52) |
| --- | --- | --- | --- | --- | --- |
| satyr | 20 | 1st | 1st | 2nd | 3rd |
| goat | 22 | 1st | 1st | 2nd | 3rd |
| Satyr Lord | 40 | 1st | 1st | 1st | 2nd |
| cyclops | 45 | 1st | 1st | 1st | 2nd |
| warden | 50 | 1st | 1st | 1st | 2nd |

A satyr strikes every 2.4 s and a cyclops every 3.4, so inside the 5 s: in leather the
player may trade ONE blow with a satyr, in bronze one with a cyclops, and unarmoured
none at all. Stars multiply it by 1, 1.25 and 1.5, so a two-star satyr (30) staggers
leather at once.

### 5. Stagger, for the player

- **0.5 s**: no walking, turning, swinging, aiming or changing hands (`body_locked` is
  the one question to extend), and a step of about half a metre away from the blow.
- **A swing whose blow has not landed is lost**, its stamina with it. This amends
  ADR-031 decision 5: besides dying, a broken poise ends a swing.
- **A dodge may cut the last 0.2 s of it**, and a press is kept as during a swing.
- **No second stagger until 1 s after it ends.** Blows still hurt; nobody is held
  helpless by a crowd.
- None in water, in the air, at a raft's helm or while asleep. A falling tree and a
  long drop hurt as they do now.

### 6. Stagger, for creatures: the same rule

Built together with the player's. One-sided, it would be only a penalty.

| creature | health | poise | staggered for |
| --- | --- | --- | --- |
| satyr | 40 | 30 | 1.0 s |
| goat | 60 | 25 | 0.8 s |
| cyclops | 220 | 90 | 1.4 s |
| warden | 440 | 120 | 1.4 s |
| Satyr Lord | 600 | 140 | 1.2 s |

- A stagger **cancels its blow, even a committed one**, and stops its feet and its
  turning (`Combat` and `Locomotion::held`; the script is not asked, but hears an
  `on_stagger`). Then it cannot be staggered again for 1.5 s.
- An animal with no attack has no poise: it runs, as now.
- Creatures wear each other down by the same numbers.

What the player's blows take:

| | damage to a creature | poise | what it is for |
| --- | --- | --- | --- |
| fist | 6 | 4 | |
| hunting knife | 10 | 5 | the sneak attack; never breaks anything |
| spear, thrust / thrown | 24 / up to 40 | 14 / up to 20 | reach and damage |
| wooden, stone, copper axe | 18 / 22 / 30 | 14 / 18 / 20 | a tool that fights |
| horn, copper pick | 16 / 20 | 14 / 18 | the same |
| **club** | 18 | **22** | **breaking poise** |

A club staggers a satyr on its 2nd blow, a cyclops on its 5th and the Satyr Lord on
every 7th.

### 7. An axe's damage to wood is not its damage to flesh

**Needed first, or none of the above can be tuned.** The stone axe does 53, which is
what felling an oak in four swings takes, and the same 53 is done to a creature: it
kills a satyr (40) in one blow, and the copper axe does 70. No poise matters against
that, and no weapon is worth making. A tool gains `creature_damage` (its `damage` when
not given), with the numbers in the table above. Wood, ore and built pieces keep
`damage`.

This makes the axes much weaker in a fight than they are today. It is the one change
here a player will feel as a loss.

### 8. What it looks and sounds like

- UAL has `Hit_Chest` (0.33 s) and `Hit_Head` (0.43 s). They are flinches: right for a
  blow that poise HELD, played on the upper body over whatever the legs do.
- **A stagger is a move of our own** (ADR-030, `moves.json`): the trunk thrown back
  and a foot caught behind. A flinch slowed to a second would read as slow motion. It
  works on every two-legged body, the cyclops's by its `tempo`; the goat's is
  arithmetic in `QuadAnimator`, as its butt is.
- Three different sounds: a blow held, a stagger, a creature's stagger.
- **The HUD** shows poise only when some is missing: a thin line under the health bar,
  gone when it is whole. The inventory shows five boxes, the worn weight against the two
  lines, and the load by name.

### 9. Foot wraps and boots

- Made as the other garments are, by two new cuts (`wraps`, `boots`).
- A sole puts 1 to 2 cm under the foot, so the planted foot rises by it.
- Trousers go INTO leather boots and OVER foot wraps: the order says what is `covers`ed.
- Cost: 2 wool or leather. A leather set becomes 8.

### 10. What is worn and what is shown are two things

**The foundation is built (2026-12-25); hiding headgear is the first use of it.**

- Each part of the body has a LOOK beside what it wears (`Survival::look`, saved with the
  character as `look <part> <value>`): nothing for the garment worn, `-` for none, or
  another garment's id. `Survival::shown` is the one question the drawing asks; armour,
  poise and every other number only ever ask `worn`.
- **"Show headgear"** in the inventory is `-` on the head. It outlasts taking a hat off,
  changing it and dying: it is a choice about the character, not about a hat.
- A look over a part with nothing on shows nothing, so it is never free clothing.
- **Transmog, later, is a screen and a rule, not a system**: the engine already draws one
  garment for another. To decide then: which looks are on offer (every garment ever HELD
  is already kept, and is the natural answer), and whether it costs anything. Boots
  get it by being a slot.

**Hair and headgear, later.** One key on a headgear item, `hair`, when an item needs it:

| `hair` | the strands | for |
| --- | --- | --- |
| `tuck` | as now: hidden inside, free below the rim | caps, open helmets, hoods; the default |
| `hide` | none on the head | a closed helmet, a deep cowl |
| `free` | the item is ignored | a circlet, a headband |

A beard stays under `hide` unless the item says the face is covered too. None of it is
work in the hair's simulation: `hide` leaves a groom out, `free` hands over no `HairHat`.
Until then a hat that suits no hairstyle can be hidden.

### 11. Heavy is a way to play, not the next step up

Assumed, since it was asked and not answered: **each age of materials should offer a
light and a heavy way**, so what a player likes in the first hour is still there in the
last. Bronze is the first heavy set; its light partner is a better wool or leather,
decided when it is made. If instead heavy is only the later tier, decisions 1 to 7
stand and only the bronze row's numbers move.

## Order

1. **Axes against flesh** (decision 7), and the numbers `--combat-test` and
   `--wildlife-test` expect. Small, and everything after is tuned on it.
2. **Poise and stagger, both sides** (4, 5, 6, 8), with the clothes there are. The
   heart of it, so it is played before more is built.
3. **Weight and loads** (2, 3), `stamina_cost` removed.
4. **Feet** (1, 9): the slot, the cuts, wool and leather.
5. **Bronze armour**, the first heavy set: hammered plates over leather, a new look. Waits
   for tin.
6. **The neck and its charms.** Waits too.

Phases 2 and 3 can swap. Until 5 is built nothing worn reaches heavy, so its numbers
can only be tried with a test item.

## As built (phases 1 and 2)

- **One struct for both sides**, `engine/poise.h`: `Combat` keeps one a creature, main.cpp
  the player's (`g_poise`). Numbers: items.json `player.poise`, a tool's and a garment's
  `poise`; creatures.json's `poise` block, a kind's `poise` and `stagger_s`, its attack's
  `poise`.
- **Leather is +12.8 today, not +16**: three of its five pieces exist, each with its own
  slot's share. Decision 4's table still holds.
- **A star multiplies a creature's own poise as well as its blow's.**
- **Two moves**, `stagger` and `stagger_fore` (moves.json), by whether the blow came from
  ahead or behind. A creature's body does not travel; the player's goes its half metre, but
  not off an edge.
- A swing asked for in the last 0.3 s of a stagger goes as it ends.
- A flinch plays only on a body that is not in the middle of a blow of its own.
- **Three satyrs swinging as fast as they can hold an unarmoured player staggered 31% of the
  time.** Two in three of any three seconds are the player's.

## As built (phase 3)

- **The loads are rows** (items.json `player.loads`: `to_kg`, `speed`, `regen`, and a
  `dodge` that says only what differs from `player.dodge`). `Survival::load` is the one
  question; `jog_speed` and `sprint_speed` (main.cpp) are what a run asks. A walk, a
  crouch and a swim keep their speeds.
- **A garment has `weight_kg` and `noise_db`**; `stamina_cost` is refused by the loader.
- **Each piece has its own slot's share of armour, weight and noise, as poise already was.**
- **A dodge keeps the load it began with.** Bare or in wool the player now has the light
  dodge, longer and quicker than the one played before.
- Noise is on every gait on foot, wading and crouched included; not swimming, not a spike.
- The inventory has a bar of the weight worn with a mark where each heavier load begins,
  and putting a garment on says so when the load changes.
- **`lead_vest`** (20 kg, no armour, in no recipe) is the test item for heavy:
  `--give lead_vest`, or `--wear lead_vest`.
- **Jogging round a blow still works in heavy** (`--combat-test` C4, at 4.6 m/s): clear of
  all five creatures, by 4 to 5 degrees less than at a full jog. The narrowest are the
  Satyr Lord and the satyr, 6 and 7 degrees outside the arc.

### What is in the hand (added after the first play)

- **A tool in the hand slows a jog and a sprint**: 10% with one hand taken, 20% with two,
  on top of the load (items.json `player.hands_speed`, a tool's `hands`: `light`, `one` or
  `two`; one unless it says). The club, the hunting knife and the torch are light. Axes,
  the spear and the hammer take one hand, the picks two. The debug jackhammer is light.
- **Only the run.** Decision 3 kept the hand out of the LOAD so that a hotbar key could not
  change the dodge in mid-fight, and it still cannot.
- **Stepping round a blow** at a jog (`--combat-test` C4, reported and not asserted): one
  hand gets clear of everything, even in heavy (0 to 1 degree to spare against the satyr and
  the Satyr Lord there). Two hands are HIT by the satyr and the Satyr Lord, and in heavy
  by the cyclops and the warden too. A pick has to dodge.
- In leather with a spear a sprint is 6.98 m/s against a goat's 7.0: it is no longer outrun.

**Skill eases it (built 2026-12-26).** An effect `carry_mult`, the share of the
slowdown left, on the USE skills (`one_handed`, `two_handed`): the type skills already
give damage and crits. Two things decided it:

- **Linear from 0 would not be felt.** Halving the slowdown at 100 makes level 20 (390 hits)
  worth 1% of a run. So it is a PERK, "a practised grip": from level 25 (about 670 hits)
  a quarter of the slowdown gone, half of it at 100.
- **`two_handed` hardly trained**: only striking a creature did it, and nobody fights with
  a pick. Mining and digging now train the pick's use as well as `pickaxes`, by the same
  XP. Chopping does not train `one_handed`. The hammer has no use skill, so nothing eases it.

## As built (phase 4)

- **Two cuts, `boots` and `wraps`**: the foot wraps go UNDER the trousers, have no sole, and
  are wound.
- **A pair is cut a side at a time**, each on a grid of its own (6.2 mm), into one mesh (`build_pair`, garment.cpp). What it is cut from is
  placed by the joints, not by heights, so both bodies fit from one row.
- **Trousers are DRAWN IN to a boot's top** (`Garment::tuck`): the part below the edge is
  left out as under any garment, and what stands above it closes on the shaft over 7 cm.
  Without it a loose leg stood outside the boot with a ragged end.
- The boots' `sole_m` (1.2 cm) lifts the body by as much (`CharacterAnimator::set_sole`).
- A garment weighs, turns a blow and holds by its slot's 15%, so a full set of leather is
  again armour 6 (a satyr's 8 takes 2.67) at 10 kg, medium, and one of wool 2.5 at 4 kg,
  light.
- **The four slots are under the bag and apart from it** (`Survival::worn` is an item, not a
  bag slot): a right click or a hotbar key puts a garment on, and what it replaces takes its
  place in the bag; a click on the slot takes it off, which a full bag refuses. The fifth
  comes with the neck.
- Cost: nothing measurable at 4K for the boots' 36,000 triangles.

## Guards

- **`--poise-test`**, built: each row of decision 4's table by counting blows; poise whole again at 5 s and not at 4.9; a swing that goes on while
  it holds and is lost when it breaks; the second and a half in which a creature cannot
  be staggered again; a crowd of three satyrs that never holds the player for more than
  a third of the time. Its control has poise set so high that nothing breaks.
  `--poise-stills <kind|player> [behind]` with `tools/profile/move_strip.py
  stagger_<who>` is how a stagger is looked at.
- **`--combat-test` C4 again in heavy armour.** ADR-031 sized each creature's
  `commit_s` so that JOGGING round it gets clear with about a tenth of a second to
  spare. At -8% that margin shrinks and may be gone. If it is, heavy has to dodge or
  hold; that is acceptable, but it should be known.
- `--dodge-test` for each load, `--survival-test` A1b for the slots and an old save,
  `--craft-test` B for the recipes.

## Not here

A block or parry, lock-on, a riposte on a staggered enemy, poise lent by a heavy
weapon's own swing, damage types, durability, warmth. The first three are what the next
ADR on fighting is for; poise is what they would stand on.

## To decide by playing

1. Whether an unarmoured player staggered by EVERY satyr blow is a lesson or a misery
   in the first hour. If a misery, raise the body's own 10 to 21: the first is then held.
2. Whether 5 s is long enough to remember and short enough to use.
3. Whether the axes' loss is felt as fair.
