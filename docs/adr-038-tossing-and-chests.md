# ADR-038: throwing things down, and chests

2026-12-31. Agreed with the user the same day. **Built, and played 2027-01-01.**

Until now nothing could leave a bag except by being used, thrown as a weapon or lost in a
grave, and there was nowhere to put anything.

## 1. Throwing things down

1. **Dragged off the inventory panel, a stack is thrown down** a step ahead of them; with
   Shift, half of it. Taken with a click and clicked beside the panel, the same. Let go on the
   panel but on no slot, it still goes back.
2. **It does not jump back.** Pick-up reach and the touch catch leave a tossed thing alone,
   for everybody, as Valheim does; E takes it. So it can be left for a friend.
3. **How long it lies** (the user's rule): within build range of a workbench, for ever.
   Anywhere else three game days, as all loose things do, but never a tool, a garment or
   what does not stack: losing the cage key would end the smith's quest. The workbench is
   looked for when the days are up, so nothing is stored; taken down, what lay by it has up
   to three more days.
4. **What it looks like.** A tool, a shield and a bow are their own held meshes, with a body
   of that shape. Anything else with no shape of its own, clothes too, is a leather POUCH
   with its cord in the item's colour. That is the look, not a stand-in (2027-01-01): a model
   apiece is much work for things seldom on the ground. An item that should have one says so
   (items.json `drop_shape`).
5. Wear goes with it, and two things worn differently never become one pile.

## 2. Chests

1. **A piece with a `store` block.** The first is ten slots for ten wood, built near a
   workbench. Another size is another row.
2. **Anybody may open any of them.** Anyone can take down what anyone built, so a lock would
   protect nothing.
3. **E opens it beside the bag**, and its slots work as the bag's do. Ctrl + click sends a stack
   across; "Take all" and "Stack alike" do what they say. Walking off shuts it.
4. **One person at a time** (2027-01-01; the user's call, "for now"). Opening one is asked of the
   host (`Ask::Chest`), who keeps who has it on the piece (`Placed::used_by`, told to all, never
   saved). Nobody else may put in, take out, sort, take it down, or make things out of it. They
   may still break it.
   **Nobody can keep one they are no longer at**: it is free when they shut it, when their line is
   given up (`Host::forget`), when they are some 12 m off it, and when they have not said for 8 s
   that they still have it, which an open panel says every 2 s (`Host::tend`).
   Each thing moved still says what they saw in the slot, and is refused if that has changed.
5. **Broken or taken down, what is in it lies round it.**
6. **The lid, its sounds and what shows inside go by `used_by` and the store alone**
   (`lids_frame`, main.cpp), so everybody sees and hears one opened and nothing is sent for it.
   The chest is modelled board by board and hollow (`build_chest`); the lid turns in the vertex
   shader (`chest_lid`, build.hlsl); pouches in it say how full it is, in three steps.

## 3. Making things out of them

1. **From the first day** (the user's call; it is among Valheim's most used mods): what is in
   any chest within 10 m of a player counts for what they make, mend and build.
2. **The bag is spent first**, then the nearest chest.
3. **The host takes it, all or nothing**: for a piece, in the same moment as it is placed; for
   anything else just before it is made, and it is given back if the making then fails.
4. **A world with "only the bag"** is `storage.craft_m` 0 in pieces.json. As a server's own
   setting it is for later.
5. Fires and spits are still fed from the bag.

Guards: `--chest-test`; `server --self-test chests` (the lock, over three lines); `--join-test`'s
company and returns (two at one, and a program ended with one open); `server --self-test messages` (bad lines) and `changes` (a second
world told of it); `--map-test` G, the drag.
