# ADR-034: wear, repair and damage types

2026-12-26. **Wear, breaking and repair (decisions 1 to 5) are built, not yet played.
Damage types (decisions 6 to 10) are an OUTLINE: nothing of them is built.** Every
number is a first guess and lives in data.

## Wear and repair (built)

### 1. A thing has a durability, and what it meets spends it

items.json `durability`, in points, on a tool or a garment; without one it never wears
(the hammer, the torch, the jackhammer). How worn it is belongs to the SLOT
(`Slot::wear`), as a share, so a retuned table leaves a thing as worn as it was. It goes
wherever the thing goes: the bag, the body, a throw, a grave, a save.

- **A swing costs by the dearest thing it met, once**, not by the sum: a sweep through
  three sheep is one blow. The air costs nothing.
- The costs are a table by the tool's use (`wear.contacts`):

| | tree | too hard a tree | bush | flesh | ore, can't bite | something built |
| --- | --- | --- | --- | --- | --- | --- |
| axe | 1 | 4 | 0.5 | **10** | 15 | 4 |
| weapon | | | 0.5 | 1 | 4 | 2 |
| pick | | | 0.5 | 6 | 4 (1 if it bites) | 4 |

  A pick's dig in the ground is 0.5, a thrown spear landing 1.
- **Armour on a creature** is its `hide` (creatures.json), a multiplier on flesh: 1.5 for
  the cyclops and the Satyr Lord, 2 for the warden. Nothing in the game wears real armour
  yet; when something does, this is its number.

What that makes of the axes, which fight well and early on purpose:

| | points | swings at trees | blows on a satyr (hits to kill) | on the warden |
| --- | --- | --- | --- | --- |
| wooden axe | 120 | 120 | 12 (3) | 6 |
| stone axe | 240 | 240 | 24 (2) | 12 |
| club | 120 | | 120 (3) | 60 |

### 2. Worn, a tool hits softer

All of its damage down to half its condition, then falling to 60% as it breaks
(`dull_from`, `dull_damage`), on creatures, wood, ore and pieces alike. Its poise, reach
and tier do not change. The inventory shows the damage it does NOW.

### 3. Clothes turn blows in full until they break

A creature's blow lands on one part of the body: chest 40%, legs 25%, head 20%, feet 15%.
The garment there loses the blow's DAMAGE in points, before armour. One part and not all
four, so a set gives out a piece at a time. Bare parts cost nothing. A falling tree, a
fall and a dodged blow wear nothing.

### 4. Broken is not destroyed

At nothing left it leaves the hand or the body and lies in the bag, and cannot be taken up
or put on until it is mended. A garment that breaks with the bag full stays on and turns
nothing. The player is told at 20%, and again when it goes, with where to mend it.

### 5. Repair is a tab at the station

- **What mends a thing is worked out from its recipe**: the ingredient it takes most of,
  two of it from broken to whole, one from half, at the station it is made at. What the
  hands make (wooden axe, club) is mended at a workbench.
- **Never more than a new one costs.** The leather cap takes one leather to make, so it
  takes one to mend.
- With one unit in the bag and two wanted, a click mends half.
- An item's own `repair` {`item`, `units`, `station`} overrides any of the three.

**To watch in play:** a thing that costs only two of its material (hood, boots, foot wraps)
costs as much to mend from broken as to make. Mending at half is what pays, which may be
the right lesson. If not, `repair_units`, or dearer recipes.

## Damage types (outline)

### 6. Two lists, not one

Your six are of two kinds, and it is cleaner to keep them apart:

- A **damage type** says how a blow hurts at the moment it lands. A creature or a garment
  can be strong or weak to it.
- A **condition** is something the body then has for a while. It has a length and it ends.

A blow carries any number of types at once, each with its own damage (`"damage":
{"slash": 14, "fire": 6}`), and builds up any number of conditions.

| type | what it is good at | weapons |
| --- | --- | --- |
| **slash** | bare flesh; poor on armour | axes, knives, later swords |
| **pierce** | armour, single targets | spear, arrows, picks, horns |
| **blunt** ("kinetic") | poise, stone and bone | club, fists, hammers, falling trees |
| **fire** | wool, wood, thatch | torch, braziers, later sulphur |
| **frost** | the quick | glacier things |
| **lightning** | the wet, and metal armour | Zeus, fulgurite, storms |

| condition | from | does | ended by |
| --- | --- | --- | --- |
| **bleeding** | slash and pierce | health over time, worse while running | standing still, a bandage |
| **burning** | fire | health over time, fast and short; wears clothes | water, rain, a dodge roll |
| **chilled** | frost, cold water | slower feet, stamina back slowly; little or no health | a fire, wool |
| **poisoned** | nightshade, leeches (marshes) | health over time, slow and long; no healing | an antidote, time |

### 7. Where this differs from what was asked

- **Bleed is a condition, not a type.** As a type, armour would have to resist it at the
  blow AND over time. As a condition it is simply what a clean slash leaves.
- **Ice should slow, not tick.** Fire, ice and bleed as three health drains are one effect
  in three colours. Cold taking legs and wind is a different problem to solve, and warmth
  is already in the game (beds, fires, wool).
- **Blunt already has its effect: poise.** Damage of its own on top would make the club
  best at everything. Its strength should stay breaking poise.
- **Lightning and poison are added** because the world already has them: a storm god as
  the last boss and wet ground everywhere; leeches and nightshade in the marsh catalogue.
- **Not added:** holy, magic, acid. Nothing in the world would use them.

### 8. Conditions build up

Each has a meter, as poise has: a blow adds to it, full it sets the condition, and it
drains when left alone. So a condition is earned by keeping at it, big creatures take
longer, and `engine/poise.h` is most of the code.

### 9. Resistance is one short row

Per creature and per garment, a multiplier a type, 1 when not given:
`"resists": {"slash": 0.6, "fire": 1.5}`. Armour's curve stays as it is, on the sum of
what is left. `hide` then comes from the slash row instead of being its own number.

### 10. The environment uses the same door

A campfire burns, glacier water chills, a storm shocks the wet: each is a blow with a type
and no attacker. Rain, wetness and shelter are already known at every point.

### Order, if it is taken up

1. Slash, pierce, blunt, with `resists`. Changes which weapon to bring, and needs no new art.
2. Bleeding and burning: the meter, the HUD's icons, water putting a fire out.
3. Chilled, with warmth. 4. Poison with the marshes, lightning with the storm.

## Guards

`--craft-test` C (every rule, on a table of its own, and that everything in the shipping
table can be mended), `--combat-test` 1b, 2 and 3 (leather worn by a satyr's blow, an axe
by a satyr, an axe that breaks), `--throw-test` G7b. `--worn-out <0..1>` wears everything
in the bag and `--at-station workbench` stands at one, for a still of the tab.
