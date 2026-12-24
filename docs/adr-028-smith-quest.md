# ADR-028: the smith's quest -- Dionysus remembers, and Hephaestus is freed

2026-12-23. Decided with Mitch (questions asked and answered) and built the same
day; NOT YET PLAYED. `--smith-test` is the guard.

## Why

The early game was Valheim's: a boss gives a pick, a pick gives ore, ore gives
tools. This puts PEOPLE in that chain. Metal is not something the player works
out from holding a rock; it is something one god knows, another has forgotten,
and a third has locked up. The shape -- someone remembers, somewhere is chosen,
someone is freed, they come to live with you -- is meant to be used again.

## The story as played

1. The eagle sends the player to a STRANGER who keeps an orchard where the meadow
   meets the dark forest. He tells where the copper is (ADR-022), and goes quiet
   at the horn on their pick.
2. The first copper ore: the eagle comes again. It is only rock; take a piece back.
3. With a piece in his hand he remembers his friend Hephaestus, held in a camp of
   pale stone. He marks it, and gives his own name: DIONYSUS. The Satyr Lord was
   one of his who went bad, and he was hiding from the shame of it. He would come
   too, but who would pick the figs?
4. The camp: an ashlar fort, a cyclops WARDEN and three mimics. The warden's death
   gives the cage key. E on Hephaestus with it opens the cage.
5. He gives his TONGS, which grant `forge`: the furnace, smelting and everything of
   copper are known at last. "Build a furnace where you live."
6. The first furnace built, he comes to live beside it.

## Decisions

1. **Knowledge is a capability, held** (recipes.json `needs`). A recipe may want one
   of items.json's `capabilities` as well as its ingredients. The tongs grant
   `forge`, so it survives death, dropping them and a reload, like a Gift, and
   nothing new is saved. Copper itself grants `forge` too: nobody new comes by a bar
   without him, and a character from before keeps what they could do.
2. **The camp is chosen when he remembers, not by the seed.** Three `smith_camp`
   sites a world (v53), all taken by the anchor's rule near the start. The script
   ranks them: unexplored on the start's island, then on the island at all, then
   unexplored, then any. Being on the island beats being unexplored, because a camp
   across water is a worse surprise than a wood already walked. The other two stay
   empty glades and are never pinned. One choice a world.
3. **It is put up at that moment**, however far away, so nobody sees it appear.
4. **The fort is a prefab of world-owned pieces** (prefabs.json), as the hut is: no
   blow, no hammer. The cage door is a piece type of its own (`cage_door_bar`), found
   by what it is, because piece ids do not survive a load.
5. **Nothing can strand him.** The key goes straight to every player within 40 m
   rather than into a corpse, and once the warden is dead the cage opens without it.
6. **He walks nowhere.** `arrive(kind, pos)` puts him beside the furnace the first
   moment the player could not see it, and the one at the camp goes. An escort was
   left out: camps can be across water and creatures cannot ride a raft.
7. **What is the world's and what is the player's.** The camp, the warden, his
   freedom and his home are world state. What each player has been told, and the
   names they know (`name.<kind>`), are theirs. A second character is taught by him
   directly, without the quest.

## Masonry

`shape.kind: block` is a solid box to physics, the light and the snap lattice,
drawn as dressed stones in half-metre courses: stretchers a metre long, headers of
half one on alternate courses, each stone chamfered, quoined at the corners. The
pattern starts and ends on a whole joint at the piece's edge, so any two blocks on
the lattice read as one wall. The surface is ambientCG's Concrete012 (CC0) retinted
to limestone.

`stone_block_1x1x1`, `1x2x2` (2 m wide, 2 high, 1 deep), `2x2x2`, `stone_floor_1x1`
and `2x2`. **Locked**: they need `masonry`, which nothing grants until the
stonecutter is designed. `--free-build` shows them.

## Worldgen (v53)

- A site anchor may say `all` (every one of the count is taken near the start) and
  `apart_m`.
- A site may need to be `beside` another biome. The hut moved from the forest to the
  meadow within 220 m of it; such a kind gets a finer candidate grid, because a
  border is a thin band (on the coarse one a seed had no hut at all).

## Not decided

- What Hephaestus does at home. Today he talks. Trading, better tools at his
  furnace and the next metal are the obvious uses.
- What grants `masonry`.
- The fight's numbers (the warden: 440 health, 18 a blow) are guesses until played.
- Every line of dialogue is a draft for Mitch.
