# ADR-034: wear, repair and damage types

2026-12-26. **Wear, breaking and repair (decisions 1 to 5) are built and played ("works
great"). Slash, pierce and blunt, with what each creature and garment takes of them
(decision 11), are built, not yet played.** Fire, frost, lightning and every condition
(decisions 6 to 10) are still an OUTLINE. Every number is a first guess and lives in data.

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
| weapon | | 3 (any tree) | 0.5 | 1 | 6 (any rock) | 2 |
| **spear** | | **30** | 0.5 | 1 | **40** | **30** |
| knife | | 10 | 0.5 | 1 | 20 | 10 |
| pick | | | 0.5 | 6 | 4 (1 if it bites) | 4 |

  A pick's dig in the ground is 0.5, a thrown spear landing 1.
- **A spear's point is ruined by a tree, a rock or a wall**, thrust or thrown: four hits on
  trees finish it. An item's own `contacts` stand over its use's row. In a melee only what
  the CROSSHAIR is on counts, and a rock only if the swing met nothing else, so fighting
  among trees costs nothing by itself. One blow that takes 15% or more is said.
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

1. ~~Slash, pierce, blunt, with `resists`~~ (built: decision 11, as `takes`).
2. ~~Bleeding and burning~~ (built: decision 12).
3. Chilled, with warmth. 4. Poison with the marshes, lightning with the storm.

### 11. As built: slash, pierce and blunt

`engine/damage.h`, one rule both ways.

- **A blow is SHARES of the types, adding up to 1**, not a damage for each as decision 6
  has it: skill, wear, stars and crits multiply one number, and an axe has two (wood and
  flesh). A tool's and an attack's `types`; blunt when a row says nothing.
- **A body has what it `takes` of each**, 1 for all of it. Named so because a "resistance
  of 1.2" that hurts MORE reads backwards.
- `hide` stays its own number: how hard a thing is on the blade is not how little it feels.

| | slash | pierce | blunt | |
| --- | --- | --- | --- | --- |
| satyr | 1 | 1.15 | 0.85 | |
| Satyr Lord | 0.8 | 1.1 | 0.9 | |
| sheep | 1.1 | 1.2 | 0.7 | a fleece is padding |
| goat | 1 | 1.2 | 0.6 | made for butting |
| cyclops | 0.6 | 1.2 | 0.9 | thick hide |
| warden | 0.5 | 1.15 | 0.8 | thicker |
| wool | 1 | 1.1 | 0.85 | |
| leather | 0.8 | 0.95 | 1 | |

| weapon | types | satyr | goat | cyclops | warden |
| --- | --- | --- | --- | --- | --- |
| wooden axe | slash and blunt, even | 3 blows | 5 | 17 | 38 |
| stone axe | slash 70, blunt 30 | 2 | 4 | 15 | 34 |
| club | blunt | 3 | 6 | 14 | 31 |
| spear | pierce | 2 | 3 | 8 | 16 |
| knife | slash and pierce, even | 4 | 6 | 25 | 54 |

- **The spear is the answer to the giants**, and pays for it by breaking on what they stand
  among. The club is the answer to poise. An axe on a cyclops is a poor idea twice over.
- **A garment counts by how much of the body it covers** (chest 40%, ...), the same for
  every blow wherever it lands: a set of wool lets 85% of a blunt blow through, a wool
  tunic alone 94%. This comes BEFORE armour. Broken, it does nothing.
- Every creature's blow is blunt but the goat's, 30% pierce for its horns. So wool now
  takes a satyr's 8 to 4.3 where it was 5.5, and leather's slash waits for something with
  a blade.
- **The player is told once a session** for each kind: "hardly feels that" at 75% or
  under, "bites deep" at 115% or over. The inventory shows a weapon's types and what a
  garment changes.
- Poise takes no notice of types. A falling tree does not go through them.

### 12. As built: bleeding and burning

`engine/conditions.h`, one rule for the player and every creature; the numbers are
items.json's `conditions`, what a blow `builds` on the tool's or the attack's row, and what
a creature `gives_in` at on its own (the player's in `conditions.player`).

- **A blow builds a meter**, times how well its types suit what it struck, so a knife opens
  a satyr quicker than a cyclops. It drains by 2 a second. Full, it is the condition; full
  again, that starts over and never doubles.
- **Bleeding**: 8 s of 1 health a second and 0.5% of the whole. Twice as much at a run; for
  the player it stops three times as fast standing still. Armour does not come into it.
- **Burning**: 4 s of 2.5 and 1%, by what is taken of **fire, now a fourth damage type**
  (sheep 1.5, wool 1.4, leather 0.8). It wears everything worn. Water puts it out at once,
  full rain in a third of the time, a dodge takes 2 s off.
- **The torch is a weapon**: a left click swings it, 4 damage, six parts in ten fire. Two
  blows light a satyr, one a sheep. Thrown, it builds fire only while it burns.
- **Standing in a lit campfire** sets anyone alight in about half a second.
- A death by either is the killer's: the player's if the player's blow began it, with loot
  and progress as any other. People (`npc`) take neither.
- Shown by two icons over the health (faint with a bar while building), the same on a
  creature's nameplate, flames and a light on what burns, drips off what bleeds.
- **The flames are FLAME CARDS** (docs/adr-025), as a campfire's are, a dozen or so rooted
  on the POSED body: round the trunk, off the shoulders, the head, the forearms and the
  legs, a sheep's along its back and flanks (`body_flames`, `Renderer::BodyFlame`). They
  climb as it takes, sink as it burns out, lean with the wind and trail a runner. A
  column of particles, the first version, was a white shape with nobody in it. The light
  stands at the crown: inside the chest it bleached the skin, and well over the head its
  halo in the mist hung free. **Smoke** leaves the tips of the flames, small, dark and
  many (particles.json `body_smoke`, `body_smoke_frame`), and trails behind a runner.
- **A torch wears** as any tool does: 60 points, 3 a blow on flesh, 4 on a tree or a wall,
  6 on a rock, thrown or swung; mended with wood.
- Session state, as poise is: not saved, gone on death.

| blows to begin it | satyr | sheep | cyclops |
| --- | --- | --- | --- |
| knife, bleeding | 2 | | 5 |
| stone axe, bleeding | 4 | | |
| torch, burning | 2 | 1 | 5 |

Those are blows without a pause, before the drain. Left out: a bandage; fire that spreads,
to grass, thatch or the next body; creatures that keep away from a flame.

### 13. Who minds being alight

A creature's row says (`on_fire`, creatures.json): **fight**, which is nothing at all, and
what a row that is silent gets; **panic**, running about; **water**, making for the sea if
any is within 24 m, which puts it out, else panic.

| satyr | sheep | goat | cyclops | Satyr Lord | warden |
| --- | --- | --- | --- | --- | --- |
| water | water | panic | panic | fight | fight |

- `scripts/creatures/on_fire.lua` runs it IN PLACE of its own script until the fire is out
  (`Minds::set_alight`), so no creature's script knows about fire, and it then takes up
  where it was -- usually still after whoever lit it.
- The blow it was making is lost as it catches.
- So fire is the way to break off a fight with a cyclops, at five blows of a torch, and
  buys nothing but damage on a boss.

## Guards

`--combat-test` F is decisions 12 and 13 (`build/burning*.bmp` its stills, `--afflict` the
HUD's), and `--move-test` G2 a satyr that reaches the sea.

`--craft-test` C (every rule, on a table of its own, and that everything in the shipping
table can be mended), `--combat-test` 1b, 2 and 3 (leather worn by a satyr's blow, an axe
by a satyr, an axe that breaks), `--throw-test` G7b and G8 (a spear into the ground, and into a post). `--combat-test` 3 also
thrusts a spear at a tree and prints every weapon against every kind. `--worn-out <0..1>` wears everything
in the bag and `--at-station workbench` stands at one, for a still of the tab.
