# Olympus: biome progression and item design

Design notes, 2026-12-07, written with Mitch. A copy of the Claude Doc of
the same name, kept here as the source from now on. Where this and
[ADR-015](../adr-015-world-layout-and-progression.md) differ, the ADR
wins: notably the wall's radius (solved per seed, about 0.82 of the land
radius, not 0.7) and the spawn search. The full item and recipe tables
are [catalogue.md](catalogue.md), generated from
`tools/progression/data.py`.

## Summary

The inverted world (rim start, Olympus at the centre) costs one sign flip
in the danger field plus a new spawn search, because the equal-area maths
works just as well measured inward from the rim. Gating is done in two
layers: a tool tier as the baseline, plus one signature Gift per demigod
that unlocks the next tier's key material by changing how you reach or
handle it, not just how hard you hit it.

- **World:** flip `D` to `1 - r^2` (normalised to the land radius), spawn
  on a seed-chosen bearing near the rim, and pin a guaranteed Olympus
  landmass at the centre. The danger wobble stays, so tier-3 pockets near
  spawn still make seeds meaningful.
- **Gating:** each boss drops a Gift. Gifts appear in recipe costs, so
  ADR-009's "known once held" rule unlocks the next tier's recipes with no
  new system.
- **Wall:** the hard gate. A generated ring, closed over the sea, breached
  by Zeus' strike when the first Satyr Lord dies.
- **Water:** keep the global sea level. Waterwheels need a river or sea
  placement check, not simulation. Causeways and stilts replace drainage.
- **Recruits:** the solo balance lever. Solo players get more recruit
  slots; group play gets Valheim-style enemy scaling and a shared cap.
- **Story:** Zeus split the god of war in two; the player is the half that
  lost its memory.

## What biomes2 already gives us

Read from `main` at f6b3e9f.

| System | As built | What it means here |
| --- | --- | --- |
| Danger field (layer 1) | `D = r^2 + 0.6 fbm`, 2 km feature, on normalised area | Flipping it keeps equal-area rings. The wobble already gives hostile pockets near spawn |
| Quota assignment (layer 3) | 9 biomes sorted by `danger_preferred`, each with a share of land and a danger band | Tiers are a data edit in `archetypes.json` |
| Spawn | `find_spawn` searches outward from the origin for the calmest biome | Needs a rim-side search |
| Land | Archipelago, about 30% land, tapering to ocean from r 0.8 to 1.0 | The outer rim of land sits near r 0.75 to 0.85 |
| Centre | No centre floor since v18, but `centre_floor` is still a parameter | Olympus can reuse it |
| Water | ADR-006: one global sea level; all air below it is water | No drainage or pumps; diving and flooded ruins are free |
| Rivers (layer 5) | Traced and carved to the sea | Ready-made waterwheel sites |
| Edits | Sparse overlay; digging persists | A meteor crater can be an edit |
| Recipes | Known once every item in the cost has been held | Boss drops in costs give free unlocks |
| Creatures | ADR-007 zones, Lua minds, one kind so far | Bosses and recruits are new rows and minds |

## Tiers on the existing biomes

| Tier | Mythic biome | Existing rows (danger preferred) | Notes |
| --- | --- | --- | --- |
| 1 | Olive Scrublands and River Deltas | meadows (0.06), forest (0.17) | Forest becomes olive and oak groves |
| 2 | Sunken Marshes and Ruined Aqueducts | wetland (0.28) | Flooded ruins below sea level come free |
| 3 | Volcanic Badlands and Crater Ridges | badlands (0.48), ashlands (0.68) | Ashlands the inner, hotter half |
| 4 | Marble Highlands and Wind Canyons | highland (0.38 -> ~0.6), taiga (0.58) | Taiga becomes Arcadian cedar uplands |
| 5 | Storm-Wracked Acropolis | glacier (0.79), rift (0.90), new olympus (0.97) | Snow peaks and shattered sky-ridges |

Moving highland into tier 4 means raising its `danger_preferred` to about
0.6, then re-running the 200-seed validate.

## Gating materials behind boss kills

A player who spawns next to a tier-3 pocket can walk in, fight, loot
scraps and see the prize, but cannot farm its key material until the
previous boss is dead.

| Boss killed | Gift (capability) | Unlocks | Where it bites |
| --- | --- | --- | --- |
| Satyr Lord (T1) | Naiad's Breath (`dive`) | Long dives, underwater mining | Tin lies in drowned aqueduct beds below sea level |
| River God (T2) | Styx Quench (`carry_hot`) | Quench trough and tongs | Meteoric iron sits in still-glowing crater glass |
| Forge-God (T3) | Automaton Grapple (`grapple`); his hammer (`work_steel`) | Climbing sheer walls; the steel forge | Orichalcum veins run in canyon walls |
| War Goddess (T4) | Aegis Ward (`ground_lightning`) | Surviving strikes in storm zones | Fulgurite forms only where lightning hits |

- Gifts in costs are held, not used up, so the discovery rule announces
  the gated recipes the moment the boss drops one.
- Each Gift is a verb (dive, carry hot, climb, survive lightning), so the
  obstacle is visible and specific rather than "your pick is too weak".
- **The bold-player reward:** gated biomes leave surface scraps that need
  no Gift. Holding one writes a journal entry naming what it is for and
  which Gift is missing.
- Considered and not chosen as the main gate: tool tier only (kept as the
  baseline), divine seals on veins (arbitrary), hazard auras (kept as a
  secondary layer).

## The wall and the sea

The ring sits on the inner edge of tier 1: a wall the gods raised to keep
mortals on the outskirts. Killing the Satyr Lord draws Zeus' attention,
and his bolt smashes a breach near the player. It is the opening set
piece and the first big test of the terrain tech.

- **Generated** as a ridge in layer 4, rising from the seabed where it
  crosses water, so it is one closed ring a raft cannot sail around.
- **The breach is an edit**: a crater-and-gap written into the overlay.
  The crater is seeded with meteoric-iron scraps, a tier-3 teaser.
- **Hard gate:** the only way in is the breach. Tier-4 sapper charges can
  later blast your own hole, as a reward rather than a skip.
- **Risk:** an 80-100 m crater at 0.5 m voxels is far bigger than any
  player dig; spike-test edit size, remeshing and nav rebuild.

**Sea travel is open early but dangerous far out.**

| Danger | Driven by | Effect |
| --- | --- | --- |
| Hull wear | Generated depth (distance from shore) | A raft breaks up on long crossings; better boats wear slower |
| Rough weather | The weather-driven sea and storms | Waves over a hull's rating swamp it; lightning seeks the tallest thing at sea |
| Sea creatures | ADR-007 spawn rules keyed to depth | Deep-water hunters that attack boats |
| Exposure | Stamina and food | No resting at sea; faster drain |

Boats form a ladder: raft (start), reed boat (T1), galley (T2), trireme
(T4). Hugging the coast stays safe on a raft.

## Water tech under a global sea level

| Tech | Verdict | How |
| --- | --- | --- |
| Waterwheels | Keep | Placement check: paddles in at least 1 m of water. Full power on a river, reduced at the coast, none on dug still water |
| Irrigation | Keep, simplified | Below sea level a channel fills itself; above it, a channel touching a river carve counts as irrigated |
| Draining bogs | Replace | Below sea level is always water. Stilts, platforms and causeways instead |
| Retaining walls and pumps | Defer | Needs local water levels, which ADR-006 dropped |
| Paved roads | Keep | Building plus a cart speed bonus |

## Item progression

Stone and copper, then bronze, meteoric iron, steel and orichalcum, then
the gods' aether metal. Each tier: enter a biome, find its signature
material, build that tier's station, craft gear that makes the next biome
survivable, kill the patron for the Gift that opens the next material.
Marble is building stone in tier 2 and armour in tier 4.

| Tier | Key materials | Core station | Signature weapon | Armour set (bonus) | Boss |
| --- | --- | --- | --- | --- | --- |
| 0 Washed ashore | Wood, stone, flint, figs | Workbench | Club, stake | Rags | None |
| 1 Scrublands | Hardwood, copper, hide, olives, honey | Copper smelter, forge | Copper spear | Goat-hide (stamina recovery) | Satyr Lord |
| 2 Marshes | Tin, bronze, bogwood, cut stone, rough marble | Bronze forge, stonecutter | Dory and aspis | Bronze hoplite (cheaper blocks) | River God |
| 3 Badlands | Meteoric iron, obsidian, sulphur, slag | Crater furnace, Anvil of Hephaestus, clockwork bench | Glaive | Iron scale (fire resistance) | Forge-God |
| 4 Highlands | Steel, orichalcum, fine marble, onyx | Steel forge, marble works, siege workshop | Kopis | Orichalcum-marble (phalanx aura) | War Goddess |
| 5 Acropolis | Aether alloy, fulgurite, storm-glass | Lightning harvester, storm anvil | Thunder spear | Aether panoply (lightning immunity, dash) | Zeus |

Ladders across the tiers:

| Ladder | T0 | T1 | T2 | T3 | T4 | T5 |
| --- | --- | --- | --- | --- | --- | --- |
| Power | Muscle | Waterwheel | Waterwheel, carts | Lava heat, clockwork | Wind | Stored lightning |
| Fuel | Wood | Charcoal | Charcoal, peat | Lava | Coal | Charge |
| Light | Torch | Oil lamp | Bronze lamp | Sulphur lantern | Marble brazier | Storm-glass lamp |
| Building | Wood, thatch | Wattle, brick, tile | Stone, rough marble | Basalt, slag brick, iron fittings | Fortified marble | Olympian marble |

- **Food:** Valheim's three slots. Later dishes use earlier biomes'
  ingredients, so old biomes stay worth visiting.
- **Upgrades:** stations gain levels from attachments placed beside them
  (bellows, anvil, quench trough); `station_level` already exists.
- **Durability:** gear wears and is repaired at a station of its tier, a
  soft reason for forward bases.
- **Trophies:** all four open Olympus's gate; placed in a hall, each gives
  a settlement bonus.
- **Recruit gear:** recruits wear what you craft for them.

## Recruitment, roles and settlements

| Tier | Who you recruit | How | Roles |
| --- | --- | --- | --- |
| 1 | Villagers, shepherds | Rescue from satyr raids; food and a bed | Forager, woodcutter, miner |
| 2 | Marsh folk, the drowned dead | Lay oath-stones to rest | Fisher, diver, hauler |
| 3 | Cyclops smiths, salvaged automata | Repair automata; trade iron | Smith, turret-keeper, heavy miner |
| 4 | Amazons, centaurs | A duel or siege trial | Guard, hunter, patrol leader |
| 5 | Lesser titans, storm spirits | Story choices | Siege, harvester crew |

- A role is a Lua mind (ADR-007 routes behaviour to Lua).
- A settlement out of range ticks an abstract yield per game hour from its
  recruits' roles, capped by storage, and only of its own biome's
  materials.
- Each recruit needs a bed and food.

## Solo and multiplayer

- Enemy health and damage scale with players near the fight; bosses more
  than trash. One field per creature row.
- Recruit cap per world: large solo, shared in a group.
- Recruitment itself does not scale with player count; settlement raids
  do.
- Optional solo blessing, lost when a second player joins.
- Every player within the Gift radius when a boss dies gets its Gift
  (ADR-015).

## Story spine: the amnesiac war god

Zeus could not destroy the god of war, so he split him: Athena kept the
cunning; the body and fury were wiped of memory and thrown to the edge of
the world. That is the player.

1. **Tier 1.** You wake on the rim with no name. The Satyr Lord laughs that
   "the old one" is back. Zeus' bolt breaks the wall the moment you win.
2. **Tier 2.** The Ferryman refuses your obol: your name is on neither
   list.
3. **Tier 3.** The Forge-God made your old armour and knows the scars.
4. **Tier 4.** The War Goddess is your other half. Beating her returns your
   memory and a war-god ability; sparing her may make her a recruit.
5. **Olympus.** Zeus fights to keep you from the throne. Take it or break
   it.

Survivors start calling you by an old title long before you know why.

## Open questions

- Keep taiga and glacier as Greek reskins, or cut to fewer biomes?
- How much RTS command (patrols, formations) before networking exists?
