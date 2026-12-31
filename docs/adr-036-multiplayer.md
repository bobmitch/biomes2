# ADR-036: multiplayer

2026-12-27. Phase 0 is measured, and it can be afforded. Phase 1 is begun: the clock and
the `Player` struct, creatures minding several, and the rest of the world with them. Phase 3 is begun:
the world is out of the renderer, and a windowless server opens a save and runs its creatures,
whatever falls in it, and what a hit does to either, and what a player does to the world is
a message the host answers, and what becomes of the world is told to whoever has joined it, so
that a second world built from the seed is the same one, with the creatures, logs, thrown things and
people in it moving as they do in the first; and a player's copy of the world can be drawn, with
everybody else in it. Phase 4 is built and played on two real computers: two copies join by address, and
a guest can fight and be hurt. Phase 5 is begun: hosting and joining from the menus, everybody saving
together, sleep, the map, vessels that anybody can sail with everybody aboard, and the story for everybody.

## Goal

Co-op for **4: one player hosting, three friends**. Later a **dedicated server for up
to 8**. No PvP: if it is ever wanted it is another server or another mode. **Single
player runs on the same server**, in the same process, with no network.

## What went wrong elsewhere

| Problem | What we do |
| --- | --- |
| **Valheim: the first player into an area simulates it**, and the server only relays. One bad connection makes it bad for everyone there, and that player notices least [1][2]. | The host simulates every creature. That job never moves to a player (1). |
| **Valheim: a parry that works alone misses in co-op.** The blow travels from the creature's owner to the server to you, and the window is timed on arrival [3]. | The player being hit judges the blow, against what their own screen shows (4). |
| **Valheim: items lost** when a station changed owner or filled up while the item was on its way; creatures left unkillable by a change of owner [2]. | One owner. An item leaves the bag only when the host says yes (6). |
| **Valheim: a fixed send limit** (reported as 64 KB/s) delays chests and buildings while players still move smoothly [4]. | Send by priority and measured bandwidth, not a constant (7). |
| **Valheim: every terrain edit was a network object**; a patch rewrote it for "fewer network instances" [5]. | A dig is one small operation in an ordered log (5). |
| **Valheim: everyone must be in bed**; several mods exist to undo it [6]. | Half, with an option for all (9). |
| **Valheim: items duplicated** by restoring an old character file [7]. | Accepted among friends; world and characters save together, so it cannot happen by accident (8). |
| **Enshrouded: one player finishes the quests for all**, some of them offline [8]. | Events are the world's, knowledge is each character's (9). |
| **Enshrouded, Minecraft: the local server lags its own host** [9][10]. | The server has a time budget, measured from the first phase (2). |

[2] and [3] are modders' accounts; [1], [4], [6], [7], [9] and [10] are reports by
players, server hosts and mod pages; only [5] quotes the developer. [8] was read as a
headline and summary. They agree on the mechanisms, but none is a post-mortem.

## Decisions

### 1. The host owns the world, always
Creatures, drops, trees, buildings, digs, fires, the clock, the weather and the story
are decided in one place. No area or creature is ever handed to a player. Three things
are a player's own: **their body**, **the vessel they are steering** (taken and
given back by an explicit request, at the tiller; anyone aboard is sent relative to it),
and, since 2026-12-30, **where a felled log goes while they are at it** (phase 5, "Logs").
What a log is worth, whether it breaks and what it hits stay the host's.

### 2. One game, in two halves, and single player uses both
`server` (simulation, no graphics) and `client` (input, camera, drawing, UI, sound)
talk **only by messages**.

- Alone, or on the host's machine, messages are moved through a queue in memory: no
  socket, no encoding, no waiting. Over a network the same messages are encoded.
- The server steps at a fixed 60 Hz (the game steps by frame time today). The local
  client gets every step; a remote one about 20 updates a second, drawn slightly in
  the past and interpolated.
- The generated world is read-only and shared. The client never reads anything else of
  the server's, even in the same process.
- **What keeps this true is the build**: the server is a library that cannot include
  the renderer or D3D12, and a windowless executable links it, on Linux in CI too. That
  executable becomes the dedicated server.
- A debug switch puts the local queue through encoding, delay and loss, so ordinary
  play can exercise the network path.
- A menu pauses the world only while nobody else is in it.

### 3. You move your own body
Your machine runs your character as now, so walking, jumping, dodging and swimming
never wait. The host checks only for the absurd (speed, distance), and trusts friends.

### 4. Hits: you judge what your own screen shows
- **Hitting a creature**: the attacker's machine runs the swing and reports who was hit
  and where. The host checks reach and that the creature lives, then applies damage,
  poise, conditions and death. The spark and sound are immediate; health is the host's.
- **Being hit**: the host runs the creature and sends its windup, its aim and when it
  commits. The victim's machine plays that and decides, *when it sees the blow land*:
  hit, dodged or (later) blocked. The host waits for the answer. None within a second is
  a miss.
- The full timing window is therefore each player's, whatever their ping. The cost is
  that a friend may see a blow land on you that you dodged. In co-op that is the right
  way to be wrong.
- Long windups and committed swings (ADR-031, 035) already hide most delay. **New
  attacks keep at least 0.4 s of windup.**

### 5. The world is sent as a seed and what changed
- A joiner needs the seed and generator version (the terrain is identical across
  machines), then changes, nearest first. Play starts when the ground round them is in;
  the loading screen waits for the host's word, not a timer.
- A **dig** is sent as centre and radius. The host orders digs and everyone applies them
  in that order. The digger sees theirs at once. Bricks are compared by hash and re-sent
  if they differ.
- The sea, wind and weather are functions of seed and clock: only the clock is sent.
- Particles, wakes, gore, ragdolls and hair are each machine's own.
- A different game version, generator or data table is refused, saying which.

### 6. Anything that can be lost is a request and an answer
Picking up, feeding a fire, cooking, crafting at a station, building and taking down.
The host does it once and answers; a refusal leaves the item in the bag. Requests carry
an id, so one sent twice counts once.

### 7. The connection
- **GameNetworkingSockets** (Valve, BSD), behind our own small interface: direct IP and
  LAN first. For release, the Steam version of the same API, for invites and relays
  that need no open ports. A relay only when a direct route fails: Enshrouded is reported
  to relay even games on one LAN.
- Two kinds of message: reliable and ordered (events, requests) and newest-only
  (positions). Big things (joining, a crater) go in pieces and never hold up either.
- Each player is sent what is near them, by importance. Target: **under 32 KB/s a player
  in normal play**, so a host with three friends needs about 1 Mbit/s up. A guess to test.
- Everything from the network is treated as hostile: lengths and ids are checked.

### 8. Saves
- The **world** is the host's and stops when they leave. "Export a copy" hands the world
  folder to a friend; the two copies then go separate ways. No host migration.
- **Characters** stay on each player's machine and may enter any world. When the host
  saves, everyone saves, so a crash returns world and characters to the same moment. A
  dedicated server may later keep characters itself, as a setting.

### 9. The rules of play

| | |
| --- | --- |
| Sleep | The night passes with **half** the players in bed. World option: all. |
| Story | An event happens once a world. What it teaches is earned by being there or by visiting after; someone who joins late can always catch up. The smith's quest already works so. |
| Creatures | Tougher for each further player near. Done by dividing damage they take, so it changes smoothly as people come and go. Not their own damage. |
| Loot | Lies in the world for anyone. A boss's Gift and trophy go to everyone near. |
| Friendly fire | **Off for direct attacks**: a friend's swing, throw or arrow does nothing to you. **A tree still hurts whoever it falls on**, whoever felled it (the user, 2026-12-29). World option: on. |
| Building | Anyone may build on, repair or take down anything. A bed is its claimant's. |
| Graves | Only their owner can empty one. |
| Map | Explored ground and marks are personal; a ping is seen by all. Friends show on the map unless they turn it off. |

## What is hard

1. **The host has no ground under a distant friend.** Collision comes from meshes the
   GPU makes round the camera. The server must build its own near each player, on the
   CPU, from the field and the edits, as the navmesh does. **Measured (phase 0, below):
   affordable, for 8 players apart.**
2. **One player is assumed everywhere.** `g_surv` alone is used 980 times; creatures
   perceive one player, zones wake round one, and target 0 means "the player".
3. **The renderer holds the game's state**: edits, drops, forage, trees, rocks, weather.
   It has to move out before a server can exist.
4. **Up to 8 sets** of zones, navmesh and collision on one machine. Overlap is shared;
   the worst case is everyone apart.

## Order

Each phase leaves the game playable and every existing test passing.

0. **Measure** server-side collision for 1, 4 and 8 players apart. Done.
1. **Players as a list.** A `Player` struct; creatures, zones, combat and scripts take
   several. A test puts a second, scripted player in the world. In three parts:
   - **Built:** the clock is the world's (`progress/world_clock.h`; Survival ran it, so two
     characters would have run two days at once), and what is a person's is one struct
     (`player/player.h`). `g_feet`, `g_surv` and the rest are names for the local player's.
   - **Built:** creatures. Zones, spawning, the navmesh and bodies go round everyone in
     `g_players`; a kind's `max_active` is each player's own country's. A creature minds
     ONE player, the nearest it sees, and keeps to them unless another comes within 0.6 of
     their distance or strikes it; a strike holds it 5 s from any range, so a thrown spear
     pulls one off a friend. A blow lands on that one, through their own armour, dodge and
     poise. `--players-test` puts a second player in the world and is the guard.
   - **Built:** the rest. A tree falls on whoever is under it. Loot goes to whoever is by
     it, and between two to the nearer that has room; a thrown weapon comes back only to
     its thrower. Stations in reach, conversations, dying (a grave with their name, waking
     at their own bed) and coming upon a site are each player's. The scripts are answered
     about any player by id: who is near, where, what they hold, keep, are given and told.
     `join_world` / `leave_world` are how one comes and goes; what the game has to say to
     somebody at another machine waits in `Player::said` for phase 3 to send.
   - Left to phase 5, and built there: sleeping, the eagle's visits, vessels, what a friend has explored.
   - Known until phase 3: there is no ground for a player over 90 m from the host's, so
     creatures by them go along the mesh with no body, and see through hills.
2. **Block and the bow**, on that struct and by rule 4 (docs/adr-037). Built.
3. **Split server and client**, with the queue in memory. Single player runs on it. No
   frame may cost more than it does now by over 0.5 ms. In steps:
   - **Built:** the world out of the renderer. `GameWorld` (`engine/world/`) owns the
     generated ground, the digs, the trees and rocks, the plants, what lies on the ground
     and the weather, and compiles with no graphics. The renderer reads it and is told when
     the ground changes. `server` (`tools/server`) opens a world's save and runs it at
     60 Hz, never writing it; CI builds it and runs its `--self-test` on Linux.
     Cost: none found. At 4K on a player's own save, old build and new by turns, three runs
     each: 13.05 to 13.10 ms a frame in the median against 13.00 to 13.17 standing still
     with the camera going round, 11.20 to 11.30 against 11.22 to 11.27 flying.
   - **Built:** the creatures, at a fixed step. `Simulation` (`engine/server/`) has the zones,
     the spawning, the senses and scripts, the blows, the bodies and the navmesh, and takes
     sixty steps a second whatever the frame rate. The game and `server` run the same one.
     The steps run up to the frame's moment and at most one past it, and a creature is drawn
     between the last two, at that moment: nothing is shown late, and at 60 frames a second
     it is one step a frame, as it was. `server` makes its own ground, trunks and rocks to
     collide with (`GroundWorld`, phase 0's tiles), loads what is built and who lives there,
     and only COUNTS a blow on a player: judging it is that player's machine's (decision 4).
     Cost: none found. At 4K on a copy of a save, old build and new by turns, three runs each:
     12.99 to 13.07 ms a frame in the median against 13.00 to 13.13 standing with the camera
     going round, 11.23 to 11.33 against 11.20 to 11.28 flying. `server` steps that save in
     0.18 ms in the median, 0.54 at worst, 18 creatures awake.
   - **Built:** what falls, rolls and floats, at the same fixed step. Felled trees
     (`TreeFelling`), what lies about and every loose body in physics are `Simulation`'s, and
     each is drawn between its last two steps. A trunk is measured by `prop_shapes.h`, with no
     renderer, so `server` reads `trees.bin` and lays the logs where they lay. The trees, the
     rocks and the trunks to walk into go round everybody, 192 m each.

     **How a player moved by the frame shares one physics world with bodies moved by the
     step.** They take turns. A frame moves the player first, against the bodies where their
     last step left them, and then takes the steps it owes. What the player does to a body
     (their weight, a shove, the knock of walking into it) is an impulse worth that frame's
     own time, which the body's next step turns into motion: so at 144 frames a second the two
     or three frames between steps add up to what one long frame would have given. A body is
     at most a sixtieth of a second from where the player meets it, and at 60 frames a second
     not at all. A raft, still the frame's, says where its deck is going, and each step takes
     it its share of the way. Not taken: stepping the player too and drawing them between
     steps (it delays your own walking, which decision 3 forbids), and leaving the bodies to
     the frame (a tree then falls differently on every machine).

     One tree felled at 37, 60 and 144 frames a second is in the same place to 0.3 cm all the
     way down, where it was out by 6.3. Past its first touch nothing repeats, at one rate
     either: Jolt's contacts come in no fixed order. So where a thing stops is the host's to
     say, never something two machines may work out for themselves.
     Cost: none found. At 4K on a copy of a save, old build and new by turns, three runs each:
     11.44 to 11.50 ms a frame in the median against 11.38 to 11.44 standing with the camera
     going round, 9.99 to 10.01 against 9.99 to 10.01 flying. `server` steps that save, its
     three logs in it, in 0.12 ms in the median, 0.58 at worst, 19 creatures awake.
   - **Built:** what a hit DOES (`engine/server/hits.cpp`), at the same fixed step: health,
     poise, bleeding and burning on creatures, a death and its loot whoever brought it, a
     wall coming down with its cost on the ground, the wood a log leaves, and the fires that
     are built (burning down, cooking, the rain). In `server` too, where a creature another
     one killed used to be simply gone. How it looks and sounds, and what the story makes of
     it, goes out through `Simulation::Effects`.

     **A condition on a PLAYER is that player's own**, not the host's. What a blow builds
     goes by the armour, guard and dodge their machine judged it with (4), and what stops it
     by how they move, roll or wade (3): to have it on the host would be to send all that
     there and the health back. The host needs only to be told that they burn, to show it.

     **The loot is the host's; the burst is each machine's.** It is owed from the moment of
     the death, rolled from the creature. Where that machine has a body lying, its bursting
     says when it comes out and where (`Simulation::pay`), so alone it looks as it did. Where
     nobody has one it is thrown at once, and a body that never says is not waited for past
     30 s. Between machines, the host's word that it is out is what a friend's body is to
     burst on.

     A sheep three seconds alight, or bleeding, has the same health to the last bit at 37, 60
     and 144 frames a second, and dies of it on the same step.
     Cost: none found. At 4K on a copy of a save, old build and new by turns, three runs each:
     13.07 to 13.16 ms a frame in the median against 13.07 to 13.15 standing with the camera
     going round, 9.42 to 9.44 against 9.42 to 9.44 flying.
   - **Built:** the queue, with what a player ASKS FOR (`engine/server/messages.*` the messages,
     `host.*` the host's end, `link.*` the line between). Seventeen requests: strike a creature, wood,
     a sapling, ore or a piece; dig; place a piece and take one down; pick up, take what has arrived,
     pick a plant, take a round of a log, empty a grave, set down; tend a fire, put on and take off a
     spit. The host checks that the thing is there and in reach, does it once and answers. `server`
     runs the same end of it.

     **When the host serves a request: between two steps, never inside one**, in the order they
     arrive, and each player's own in the order they asked: one that has overtaken another waits for
     it. Alone, the player's frame already lies between two steps, so a request is served on the spot
     and answered before the asking returns: queued for the next step it would only be late. One that
     comes twice is done once and given the same answer again.

     **What the player sees while waiting.** At once, because it is only a picture or is theirs: the
     swing, blood, chips, dust, the sounds, and what it costs them (stamina, wear on the tool,
     practice). With the answer: a creature's health and its death, the hole, the piece, the tree
     falling, the words on the screen, the item. What a request will cost (the wood of a wall, a log for
     the fire) stays in the bag but is SPOKEN FOR: it cannot be counted, crafted with, put in a grave or
     spent again until the answer spends it or lets it go. E on something already asked for does
     nothing. So at 150 ms a wall stands 150 ms after the click, and the next one snaps to it from then.

     **The digger sees their hole at once** only where a copy is drawn (below), as decision 5 wants: that needs
     ground of their own to be wrong in.

     **An item changes hands in two steps**, since what is in the bag is each player's own. Picked up, it
     flies to them; when it arrives the host asks, their machine says how much fits, and the host hands
     over that much and lets the rest fall. Asked and not answered in 10 s, it falls.

     **What the host does not check** is what only their machine knows, and friends are trusted with (3):
     the strength of a blow, that they had the wood, the gift an ore wants of its miner.

     The debug switch is `--net-rough <ping ms> <loss %>`, or Network in the tuning panel: every message
     is encoded, takes half the ping each way give or take a fifth, and is lost or sent twice that often.
     What is lost is asked again until answered.

     **Measured** at 4K on a copy of a played save, old and new by turns, three runs each: standing 11.82 ms
     old and 11.85 new, flying 10.07 and 10.05. Every test mode gives what it gave, through memory and at
     150 ms and 2% loss.
   - Still stepped by the frame, in the game alone: the player's body (it stays so, decision
     3) and what they bleed and burn, vessels, a corpse's swelling and bursting, the story.
   - Not in the server yet: those, and players who can join. The bushes a swing breaks and
     the caves' mushrooms are still the renderer's.
   - Not asked of the host yet, done straight to the world as before: throwing and loosing an arrow,
     bushes and cave mushrooms, offerings, crafting, sleeping, laying a grave.
   - **Built:** the world's changes, sent out by the same queue (`engine/server/feed.*` the host's end,
     `mirror.*` a player's own copy of the world, `things.*` what a world is made of past its seed): dug
     ground, what is built and burning and cooking, trees struck and felled, logs, ore, plants, what lies
     about, the clock and the weather. A second `GameWorld` made from the seed and fed nothing else ends up
     the host's. What moves is the next step's.

     **Every player is OWED things.** A thing that changes is owed to them, and sent whole, as it is when
     its turn comes. A wall struck ten times while the line was busy goes once. A dig alone is sent as an
     act, a sphere of 19 bytes, done by everybody in the host's order.

     **Joining is being owed everything**, so it is no case of its own. It all goes down one line, in the
     order it was sent: what changes before its turn is sent as it has become, what changes after is owed
     again, and nothing can be missed or done twice. The one thing that could go wrong is a dig, which is
     only good on ground that was the same to start with: a player still owed any brick it reaches is owed
     the bricks it wrote instead. Nearest first; "you can begin" is said once all within 96 m is with them.

     **A change is noticed in one place a store**, not where it is made: every write of the ground ends in
     `GameWorld::dig_done`, a piece can only be written through `Structures::write`, a tree is hurt by one
     function, and so on (feed.h lists them). Drops and logs are moved by physics and by dozens of rules,
     so those are looked at each time against how they were last told. What somebody forgets all the same
     is found by the MARKS: 32 bits for each thing a player has been told of, a stretch of them a second,
     round and round; theirs differs, they say so, and it is sent again. So a brick that has come out
     different is made good, and so is one missing or one too many of anything.

     **By distance:** within 192 m at once, nearest first. Further off a change waits a second, to be sent
     once for however often it comes, and goes after what is near. What lies on the ground is told of
     within 192 m and forgotten past 224. Everything lasting is told of wherever it is: it is what the
     place looks like from the next hill, and most of it is under fifty bytes.

     Events are bundled, up to 1200 bytes a message, and one that overtakes another waits for it. They
     used to be thrown away and sent again.

     **Measured.** Two people digging, building, felling and picking up within sight of each other for a
     minute: 0.5 KB/s to one of them, 0.8 in the worst second, against a target of 32 for all of it, with
     creatures and bodies to come. Joining a copy of a played world (11 bricks, 22 pieces, 14 trees felled):
     30 KB, all there in 0.3 s at 150 ms and 2% loss. Joining one with a 90 m crater in it: 4 MB, 29 s.
     Working out what to say takes the host 0.005 ms, twenty times a second. The 4K frame of a
     played world alone is unchanged: 12.93 ms against 12.94 turning, 11.35 against 11.36 flying.

     `--mirror` puts that second world into any run of the game and compares the two at its end
     (`build/mirror.txt`).
   - **Built:** what MOVES, sent beside them (`engine/server/places.*`): creatures, logs that fall or roll,
     things in flight, and other people's bodies, which each one's machine sends up and the host hands on.
     These are the second kind of message (7): sent once, never again, and one that comes after a newer is
     thrown away. The two kinds share the road and nothing else, so neither waits for the other.

     **How a creature is split between them.** Reliable, because it must arrive: that it is there, its
     kind, stars, health, whether it grazes or is alert, that it bleeds or burns, that it died or only
     went out of sight, and WHERE IT STANDS WHEN IT IS STILL. Newest-only, because the next one makes a
     lost one good: where it is on its way, its facing and speed, whether it swims or falls, a stagger,
     and the blow it is making: how long until it lands, and whom it is for. Both say WHEN, on the
     host's clock, and go into one line of moments at the other end, so it does not matter which came
     first: the last place on the way and the place it lies are two moments of one path. Logs and drops
     are split the same way. A creature that burns is told of five times a second at most. What it is
     minded to do, where it is going and what it remembers stay with the host.

     **How far in the past it is drawn: 0.15 s** on the host's clock as it is known here (which is the
     shortest road's delay behind, 60 ms at 150 ms of ping), 0.25 and 0.45 s for what is sent less often. That
     is three sendings, so one lost is not seen. It is always BETWEEN two moments that have come, never
     guessed beyond the last. Where nothing has come in time the thing stands, and then goes up to half as
     fast again until it has caught up: late, but only ever where the host had it. A line that keeps this
     up is given up to 0.2 s more, taken back slowly. Not taken: guessing on from the last speed, which is
     wrong at every turn and has to be slid back, and a blend back to the right place, which goes where
     nothing went. What was PUT somewhere, a thaw or a teleport, says so with a count that a lost
     message cannot hide, and is there with nothing between.

     A blow's landing is told as a moment, so it is drawn landing when its body is: whoever is hit judges it
     by what they see (4).

     **How often, by distance:** twenty times a second within 48 m, ten to 96, five to 192, and a creature
     whose blow is for you always twenty. People twenty to 96 m, ten to 192, once a second beyond, for the
     map. Nothing for what is still, but for a person's once a second. Out of 24 KB/s: where that is not
     enough, whoever has waited longest for their turn goes first, blows and people before the rest, then
     the nearest. So a crowd is all seen, only less often.

     **A person's place is believed** unless it is absurd: over 25 m/s along the ground, or 90 up or down.
     Then it is not handed on and they stay where they were, until the host itself has moved them
     (`Bodies::let_jump`).

     **Measured** (`server --self-test moving`; two watching a fight, a tree falling, things thrown and
     people running, a quarter of a minute on each line; the worst of any run):

     | | through memory | 150 ms, 2% loss | 150 ms, 30% loss |
     | --- | --- | --- | --- |
     | a creature, from where the host had it at that moment | 0.13 m | 0.12 m | 0.30 m |
     | a falling log | 0.07 m | 0.07 m | 0.57 m |
     | a thing thrown (it cuts the corner where it bounces) | 0.14 m | 0.30 m | 0.58 m |
     | all of them, in the mean | 0.002 m | 0.001 m | 0.002 m |
     | drawn how long after | 0.21 s | 0.42 s | 0.48 s |

     All of that is corners cut between two places that came: a body that went no faster than v can be
     v x gap / 2 off the straight way between them, and the test holds every look to it.

     Every blow is seen to land to the millisecond, and all that lies still lies exactly where the host has it.
     A fight of four players and five satyrs, with a herd and a tree falling: **4.3 KB/s down to each**, 5.4
     in the worst second, against a target of 32. Telling them takes the host 0.01 ms.
     The 4K frame of a copy of a played world, old and new by turns, three runs each: 12.98 to 13.15 ms in the
     median against 12.89 to 13.03 turning, 8.96 to 9.05 against 8.91 to 9.07 flying.

     `--mirror` holds creatures against each other too, and says how far what moved was from where it was.
   - **Built: the game DRAWS a player's copy** instead of the host's world (`--draw-mirror`, or "Draw what a
     player is told" under Network in the tuning panel; off, the game is as it was). One program holds both:
     the host's world is simulated, and the picture is made of nothing but what the second was told.

     **What drawing read directly, and the plan made from it.** The renderer reads a world in four places
     only: its `GameWorld` (ground, trees, rocks, plants, weather), its `Structures`, the list of felled wood
     and the bodies `main.cpp` poses for it. Those are pointed at another world (`Renderer::show_world`), and
     nothing in it knows whose it is. `main.cpp` read the simulation in some thirty places to draw: they ask
     `drawn_mobs`, `drawn_drops`, `drawn_builds` and so on now, one answer for either world. What DOES
     something (a blow, a dig, E, a ghost wall) still asks the host's.

     **What stands still is drawn from the copy as it is; what moves, through a `Picture`**
     (`engine/server/picture.*`, no graphics, in the server's library so its rules are tested there). It
     draws every thing as it was at ONE moment: its place out of `Tracks`, and its state (health, crown on or
     off, on its way into a bag) as of that same moment, for which the mirror keeps the last seconds of what
     it was told. Otherwise the word comes first: a tree known to be down is gone from the wood 0.15 s before
     its log is there to be drawn. So a tree goes on standing until its fall is drawn, and a log until its
     halves are.

     **What nobody sends is made up, once each**: that a blow began, that a creature staggered or flinched,
     the crown coming off in clumps, a round of firewood fading.

     **A death.** Nobody else is told of a body lying: each machine makes its own ragdoll from the pose it
     drew last, and they need not lie alike. But the loot is one and the host's, and has to come out as the
     body bursts. So the host says WHEN, before it: with a body of its own, as that begins to swell; with
     none, 3.6 s after the death (`Tell::Burst`). Every machine's body swells to that moment.

     **Your own hole is there the frame the pick lands** (decision 5). It is dug in the copy as a guess, and
     asked for. When any word of the host's about the ground comes, the guesses are lifted off, the word is
     done, and they are laid on again; the guess the word was for is dropped, and one refused is rock again.
     So what stands in the end is the host's, in the host's order.

     **The host says when it has moved somebody**: waking in a bed or at the start, coming into a world
     (`Feed::let_jump`). They are drawn there with nothing between.

     **Its clock never goes back.** A copy that finds itself ahead of the host's goes slower until it is not:
     stepped back, waves ran backwards for a frame and the wind's drift was summed again from the start.

     **Measured.** One place with creatures, a felled tree, a fire, things lying and a hole, drawn from both
     worlds: no 8 x 8 square of the picture differs by over 16 levels, nor when the host's world is then
     changed and the copy not told. A sheep's loot is seen within 0.03 s of its body bursting, through memory
     and at 150 ms with 2% lost. At 4K on a copy of a played save, by turns, three runs each, the median of a
     frame turning: 13.01 ms before; 12.98 to 13.10 with the switch off; 13.13 to 13.23 with it on, 13.07 to
     13.19 at 150 ms. Switching it on makes the second world, which stops the game about four seconds.
     Played at 4K: a small lag in kicking logs and felling trees, well within what is reasonable.
   - **Built: ANOTHER PLAYER'S BODY is drawn**, in the host's world and in a copy of it.

     **What is sent, and which way.** What a body LOOKS LIKE must arrive, and is said when it changes
     (`What::Person`; up from their own machine as a request, `Ask::Look`): the name, what each part shows,
     the tool in hand, whether a torch burns in it, whether the shield is on the arm or the back, that they
     bleed or burn, and that there is a body at all. What it is DOING goes with its place, twenty times a
     second: how it moves and where it looks, and one ACT with its clock: a swing, a dodge, a guard and when
     it was last struck, an arm drawn to throw and the throw, a bow drawn and loosed, a flinch, and what
     with. An act is its moment of beginning, not a word of it: an act that lost its first message is seen
     from where it has got to, and one is never begun twice. Not sent, being worked out from those: the
     arrow on the string, the hand a throw has emptied, the pose.

     **What had to become one for each person.** The player's own drawing was written for one:

     | One player's | Now |
     | --- | --- |
     | `g_anim`, fed by `update_character` from physics, the camera and the keys | an animator each, fed from what was said of them. Which move they are in and how far (`move_of`) is one function for everybody |
     | the clothes (`dress_player`) | what each shows, through the same `outfit_of`: one outfit a combination, whoever wears it |
     | right hand, shield, bow and string (`set_held`, `place_shield`, `place_bow`) | the same four for each body (`CharacterRenderer::set_creature_dress`) |
     | last frame's pose and grips, for motion vectors | by a number of the body's, new when it was put somewhere |
     | hair, the hat on it and the clothes it lies on | by that number: the hair system already kept eight |
     | the carried torch (the renderer's own light 0) | a light each, as a thrown torch has, with the hand cleared from round it |
     | fire and blood on them | as creatures have it |

     Their bodies go in with the creatures' (`set_creatures`), first, so they are never what is left out.

     **Nobody plays them yet.** `--friends <n>` (or "Scripted friends" under Network in the tuning panel)
     puts up to three beside the player, who keep up with them and run through all of it. Every other one is
     "elsewhere": a body the host does not move, heard of by the queue alone.

     **Measured.** Two friends doing the same things side by side, one moved by the host and one elsewhere,
     drawn from both worlds: every pose of their hands and head is one they were really in, and each of theirs
     is seen, to 11 cm at worst; each swing, dodge, throw and flinch is begun once; nothing is seen between
     where they fell and where they woke. The same at 150 ms with 2% lost. In the library alone, at 30% lost as
     well. A fight of four, everybody swinging, is 4.7 KB/s to each (4.3 before), 5.9 in the worst second,
     against 32. At 4K on a copy of a played save, by turns, three runs each, the median of a frame turning:
     12.79 to 12.93 ms before, 12.84 to 12.93 alone now, and about 0.6 ms for each friend close by, strand hair,
     clothes, shadows and torch included (13.6, 14.1 and 14.7 with one, two and three).

4. **Two machines, direct IP**: walk, dig, build, fight one satyr, at 150 ms and 2% loss.
   This is the point to decide whether to go on.
   - **Built (2026-12-28; played on one PC): TWO COPIES OF THE GAME, joined.** `--host [address:][port]`, or "Let
     friends join" under Network in the tuning panel; `--join address[:port]`, with `--char-name` for a
     character that is kept. Port 7636 (UDP). Walking, wearing and holding, swinging, digging, building,
     picking up, throwing, dying and waking. Blows on a friend are the second half, below.

     **The road.** `engine/server/transport.*` is all that knows the sockets library:
     GameNetworkingSockets 1.6.1, built from its sources with protobuf 21.12 (the last that needs no Abseil),
     both submodules, nothing to ship beside the game. It encrypts with Windows' own bcrypt, on Linux with
     OpenSSL's libcrypto. `Link` already ordered, split and sent again, so what goes over the
     socket is the same bytes as through memory, UNRELIABLE; only the words before the game are the library's
     reliable ones. Its measured ping now sets how soon something is sent again. Alone, nothing goes near a
     socket.

     **Who is let in** (`party.*`). The first word is the protocol, the generator's version, the world's own
     changes to it (`BIOMES_L0`) and a mark of each table that both must have the same (items, pieces, recipes,
     creatures, archetypes). The first that is not the same is said by name, to both. The host answers with a
     number for them, the seed and the world's field id, which the joiner checks before it builds anything. Four
     in all. The answer to a refusal takes under half a second, no world having been made.

     **A joiner's world IS its copy.** The mirror's stores are the game's own (`g_world`, `g_structures` and the
     rest), so what is walked on, aimed at and drawn is one thing, and nothing on that machine steps any of
     it: no creatures, no felled wood, no fires, no clock. Its own body, what it bleeds, and the splinters it
     throws about are its own. The loading screen stays until the host's changes round it are all in.

     **Three things had to be asked for** that were done straight to the world: a grave laid, waking (at
     their own bed, or where the world begins; the host then expects them there and nowhere else), and a thing
     thrown, with where it leaves the hand and how fast, held to what the item can do.

     **What the host had to learn.** Its menu stops nothing while somebody is there. It does not pick up,
     catch or call back things for those who ask for themselves. And a friend far off stands on ground the
     host has not drawn, so the server's own (`GroundWorld`) is laid under them: 138 m off, a spear thrown came
     to rest 0.15 m from the surface.

     **Measured.** `--join-test` starts two real copies, each with a script at its keys, and compares all
     that each has, field by field (`facts`, by the same visit as `differences`): **0 differences**, at no
     delay and at 150 ms with 2% lost, and 0 again after the guest had left, the host had built, and the guest had
     come back. Everybody was seen to walk, dress, change what they hold and swing. A guest whose program is
     ended is noticed and gone. In the scripts' ordinary play each way is 0.5 to 1.1 KB/s, 2.0 in the worst
     second, against 32: with three sheep near and nobody fighting, so it is not the figure for a fight
     (4.7, above). Alone at 4K on a copy of a played save, by turns, three runs each, the median of a frame
     turning: 12.11 to 12.15 ms before, 12.12 to 12.15 now. Two computers have not been tried.
   - **Built (2026-12-29; played on one PC at 150 ms and 2% lost: playable): A GUEST CAN BE HURT**, and his own machine says by what (decision 4).

     **A creature's blow.** Nothing new is sent down: his machine already draws the blow, and knows when it lands
     and at whom. As it is seen to land it asks what the host asks for a player of its own (`Combat::finds`, one rule
     for both): is he in reach, in the arc, not got round it, not in a dodge's safe part, and is nothing built
     nearer. Then `take_blow`, which is what a player alone is hurt by: guard, parry, armour, wear, poise, bleeding and
     burning. The host is told what it met (`Ask::Judge`): missed, the body, a guard or a parry, and what with.

     **The host waits.** A blow due at somebody who judges for himself is kept (`Combat::judged`), a second at most,
     and is then a miss. A parry wears the attacker's poise by what the thing held up is worth in the host's own
     table; one that missed goes on to whatever is built behind. The creature's script hears how every blow at a
     player went, whoever judged it (`on_blow`). A word about a blow nobody struck, or somebody else's, is refused.
     A creature thrown off balance in the last twentieth of a second is not seen to land its blow.

     **A falling tree.** Nobody is asked: no creature is waiting to know. His machine has where the wood was drawn and
     where it is drawn now, so how fast each point of it goes, and what it weighs is worked out as physics would have
     made it (`Heft`). The rest is felling's own arithmetic, shared (`fall_on`).

     **Lines to read** that the host has for a guest are sent (`Tell::Said`), 200 characters at most and nothing in
     them that cannot be shown.

     **Measured.** `--join-test` has one satyr set on the guest: a blow that lands (25 health to 21.4, through
     leather), one rolled through, one parried, which throws it off balance, and its death; then a tree the host
     fells comes down on him. At no delay and at 150 ms with 2% lost: 0 failures, every blow answered in time, and
     **0 differences** between the worlds after it all. The tree does him 29 and 30 by his own reckoning, 31 by the
     host's. That fight, one satyr and nobody else swinging, takes **1.2 KB/s down to the guest and 0.8 up**, 1.8 in the
     worst moment, against 32. Alone at 4K on a copy of a played save, by turns, three runs each, the median of a
     frame turning: 12.86 to 13.00 ms before, 12.94 to 12.98 now. Two computers have still not been tried.
     In the library alone (`server --self-test judged`), through memory, at 150 ms with 2% lost and with 20%: each
     blow is seen to land once, the host has what was said of it, and the longest answer took 0.45 s.
   - **Played on two real computers (2026-12-29): it worked well, and the user goes on with multiplayer.** One fault
     was found: E did nothing for a guest at a stone or a fallen branch.
   - **Fixed (2026-12-29, played): PLANTS GO ROUND EVERYBODY.** The host had them within 150 m of its own camera alone, so
     further off it did not find the one asked for, refused, and the guest was told nothing. Beside the host it
     always worked. `Forage` streams now as trees and rocks do (`GameWorld::keep_round`, 192 m round each of the
     others), and what one player still wants is not dropped for another. Drawing them and clearing the grass
     from under them go by the machine's own camera, as before. A pick-up the host refuses is said in a line.
     `--join-test` picks a stone and a branch and strikes a sapling beside the host and over 250 m off;
     `server --self-test plants` does it 450 m off. Both fail with the plants round one point.
5. **Everything else**: story, vessels, sleep, saves, joining late, the options.
   - **Built (2026-12-29, played): HOST AND JOIN FROM THE MENUS.** "Let friends join" stands beside Play and in
     the pause menu, which also says who is in the world and what a friend types (this machine's addresses on its
     own network, and the port). Join a friend takes a character and an address, and remembers both.
     **The host is called from the menu itself**, with the same words as any guest's (HELLO), and hung up on once he
     has said WELCOME; only then does the engine start again, in his world, and call a second time. So another
     version, other files, a full world and nobody at home are read on the menu at once. Refused the second
     time, or by `--join`, that program becomes the main menu instead of ending. Whoever loses the host, or is sent
     away, comes out at the main menu, which says why.
   - **Built with it: EVERYBODY SAVES AS THE HOST DOES** (decision 8; `Tell::Save`, `kProtocol` 8), at the autosave, F6
     and save and quit, and only then: a guest's own save every minute is gone, and his F6 says so.
     - **The same moment, whatever the line does.** What a guest asks for is on its way for a ping, so "now" is not
       one moment for both. The host's word says which of the guest's requests are in the world he saved (they are
       done in order). The guest saves when just those have been answered, with what later ones took out of his bag
       put back; an answer to a later one that comes too early is dropped, and comes again (link.h).
     - **Leaving**, he saves, and the host's world is saved after him.
     - **When the line goes** he cannot know whether the host crashed. What he has is kept BESIDE his character
       (`.aside`), with the number of that run of the world (`Welcome::run`). Back in the same run it is his again; if
       the host has loaded a save since, his character is as it was at that save, as the world is.
     - **As the host quits**, what he has told his guests is waited for, a second and a half at most, before he hangs up.
     - **Measured.** `server --self-test judged` has a guest carry wood about while the host saves in the midst of it:
       of 340 pieces none is in both the world and the bag, or in neither, at no delay, 2% lost and 20% lost. Without
       the rule about early answers, 17 are at 20%. `--join-test` comes in by the menu and has the host killed (no
       delay) or quit (150 ms); 0 failures and 0 differences. Alone at 4K on a copy of a played save, by turns, three
       runs each, the median of a frame turning: 11.86 to 11.92 ms before, 11.86 to 11.88 now.
   - **Built (2026-12-29, played): THE RULES OF PLAY**, decision 9's sleep, friendly fire, map and creatures
     (`kProtocol` 9).
     - **Sleep.** In company E on a bed is a request (`Ask::Sleep`) and the host keeps who is in one
       (`engine/server/night.h`). The game runs on: whoever lies down is seen lying there, can be struck, and gets up
       with E or a step. With half of those in the world abed (1 of 2, 2 of 3, 2 of 4), everybody is told "The night
       passes" (`Tell::Night`), and 1.2 s later the clock and the weather go to the morning. Whoever is up goes on
       walking and sees the sky change; only the sleepers wake healed, and no blow lands on one while it passes.
       Getting up, dying, leaving, losing the bed and the dawn each take somebody out. Alone it is as it was.
     - **Friendly fire** needed no change: a swing, a throw and an arrow look for creatures, trees, ore and pieces and
       never for people. What was missing was anything to keep it so: `--players-test` D8 strikes a friend and a satyr
       in the same place with every kind of weapon there is, and `--join-test` has the host strike his guest.
     - **The map.** Friends are arrows with their names on both maps, and a dot on the minimap's edge when beyond it.
       "Friends see you" on the map turns oneself off (`PersonState::hidden`), and is kept with the settings. A ping goes
       to everybody (`Ask::Ping`, `Tell::Ping`), one a player, with its owner's name.
     - **Found with it: somebody who stood still could be drawn as they no longer were.** A change of what they hold is
       told surely, with where they stood, and coming late it was laid over what they had begun since, for up to a second:
       a friend lying down with something else in the hand stayed on their feet. It corrects the place alone now
       (`Tracks::add`); `--copy-test people` at 150 ms fails without it.
     - **Tougher creatures.** What a creature takes is divided by 1 + 0.3 for each player past the first within 100 m
       of it (creatures.json `company`; Valheim's own two numbers), burning and bleeding too. Its poise is not.
     - **Measured.** `server --self-test company`: a blow of 50 takes 42.5 off a satyr with one player near, 32.7 with
       two, 26.6 with three, 22.4 with four. `--join-test` at no delay and at 150 ms has a guest sleep a night away while
       the host walks through it: 22 h to 6, the guest whole again and up where it stood. Alone at 4K on a copy of a
       played save, by turns, three runs each, the median of a frame turning: 12.92 to 12.97 ms before, 12.85 to 13.01 now.
   - **Built and played: vessels** (`kProtocol` 10; decision 1). Anybody can launch, board, steer, leave, shove
     and take back a raft or a ship, and several can be aboard one.
     - **Hers and theirs.** The host has every vessel: that she is there, her kind, health, sinking, and who is at her
       tiller (`What::Vessel`; `Raft::helm`). The tiller is asked for and given back (`Ask::Helm`), and between the two
       she goes where that player's machine has her, sent like their own body: a point on the map, a heading and the
       rung of the ladder (`Place::Of::Vessel`). The host believes it of that player alone and no faster than a vessel
       goes. With nobody at the tiller he sails her himself. The rule held up: she answers the tiller at once at any ping.
     - **How she rides the waves is not sent.** Heave, pitch, roll, the set of the yard, her wake and her spray come of
       the sea and the clock, which every machine has, and are each machine's own.
     - **Aboard, a place is on her** (`Place::on`, with where they stand and face measured from her). It is put in the
       world as it is drawn (`People::decks`), from wherever this machine has her, so nobody slides on a deck.
       Stepping on or off is eased over a tenth of a second.
     - **Changing hands.** Whoever moves her next has her up to a ping behind or ahead. The difference is made up over two
       or three seconds, starting from nothing (`Raft::owed`): made up at once she leapt, and in a third of a second she
       lurched by 2 m/s under everybody's feet. Whoever gives her back goes on moving her until the host's word of her is
       younger than his answer (`engine/server/helm.h`, the game's and the self-test's).
     - **Harm.** She strikes land where the one who steers sees it, and the host works out what it costs, from no more
       speed than she can have (`Ask::Ram`). A creature's blow from below on a guest at the tiller hits the hull. She is
       sunk by the host alone, and taken out of the water only with nobody else aboard, for what she cost, once.
     - **Lost at the tiller**, she is the host's again and glides on to a stop: one vessel, where they left her. She is
       saved with the world, whoever steers.
     - E on a vessel somebody else is steering climbs aboard, out of the water too: a ship's side is too high to swim onto.
     - **Found with it: a host whose game stood still for a moment made everything stutter for his friends, for
       minutes.** His clock was behind from then on, and a friend's guess at it only came down by 2 ms a second, so what
       moves was asked for before it had come. It goes by the last couple of seconds now (`ClockGuess`):
       `--self-test moving` has 278 uneven frames without that and none with it.
     - **Measured** (`server --self-test vessels`, through memory, at 150 ms and 2% loss and at 20%): the host has a ship
       steered by a guest within 5 mm of where she was, 0.18, 0.23 and 0.30 s after, and a third player 0.15, 0.33 and
       0.45 s after; those aboard are within 2 mm of their place on her. `--join-test` sails her with two real copies, the
       guest at the tiller and then the host, both keep their place on her, and the guest's program is ended as it
       steers. Alone at 4K on a copy of a played save, by turns, three runs each, the median of a frame turning: 15.54
       to 15.68 ms before, 15.52 to 15.57 now.
   - **Built (2026-12-29, not yet played): THE STORY FOR EVERYBODY** (`kProtocol` 11; decision 9;
     `engine/server/story.*`). A guest talks to the hermit and the smith, reads a tablet, lays an offering at a shrine
     and is visited by the eagle, and what comes of it is in their own character's save.
     - **Where it runs.** `progression.lua` and the world state are the host's. What a person knows is their character's:
       what they have ever held, their notes (`player_state`), their marks. Their machine says all that once as they come
       in (`Ask::Know`), and from then on the host has a copy to answer the script from. The script did not change for it.
     - **What they ask** (`Ask::Talk`, `Heard`, `Visited`, `Site`, `Got`): the host checks that whoever talks is there
       and near, that the conversation is the one they are in, that the eagle was promised, that the shrine takes what they
       lay down. What is in their bag is their word, sent with the question.
     - **What is done to them** (`Tell::Story`): given, taken, noted, marked, written in the journal, a site come upon, a
       conversation opened, the eagle asked for. **All one event does to one person is one lot**, done as a whole or not
       at all, so nobody is remembered as having been told of the copper with no mark of it.
     - **Nothing lost and nothing twice.** A lot has a number, and a character is saved with the number of the last it has
       had. The host keeps each lot with the world (`owed.txt`) until that character is known to be saved with it.
       Whoever comes back with an older number, after a lost line or a crash of either program, is told of everything
       since. It goes by a number of the character's own, made up the first time it joins anybody. A lot that comes while
       a save is still to be made is held until after it.
     - **A conversation is each person's own**, and so is the eagle, as Hugin is in Valheim: the lines are turned on
       their own machine, two can talk to one man at once, and nobody sees another's eagle. Leaving in the middle is
       walking away: he tells it again.
     - **The world's part was sent already**: the hut, the camp, the cage and its door, the boss and the smith are pieces
       and creatures like any others. Lightning that the story calls down is new (`Tell::Strike`).
     - **Coming late.** The smith teaches whoever has not been taught, as he did. New: once he is free, the hermit
       no longer sends anybody to find him, nor does the eagle.
     - **Found with it, alone as well**: a conversation walked away from could be taken for the next one heard, so that the
       eagle gave away the smith's name.
     - **Measured.** `server --self-test story` runs the game's own script for two friends at no delay and at 150 ms with a
       quarter of everything lost: visits, a night, both at the hermit, an offering, the Gifts with one of them cut off as
       they are given, come back, crashed and come back saved, and what no machine should say. `--join-test` does it with
       two real copies (`BIOMES_JOIN_STORY=1` that part and the ship's alone): the hut goes up 800 m from the host, both
       talk at once, the eagle lands beside the guest four times, a shrine is answered, the warden dies, the smith is let out
       and comes to live by the guest's furnace; after a lost line and a crash it still has one Gift.
       Alone at 4K on a copy of a played save, by turns, three runs each, the median of a frame turning: 15.32 to 15.41 ms
       before, 15.29 to 15.40 now.
   - **Built (2026-12-30, not yet played): LOGS answer whoever is at them** (`kProtocol` 12; decision 1;
     `engine/server/logs.*`). A guest walks into a log, leans on it, stands on it or swims against it, and it goes at
     once, on land and afloat, and everybody has it in the same place after.
     - **Why a floating log could not be touched.** A guest's machine gave a log something to walk into only where the
       host had said it lay still. One afloat bobs, so it never does: there was nothing there. For the same reason an axe
       missed it: a swing looked for it where it had last been said to rest.
     - **Not lockstep.** Every machine running the same physics on the same pushes would need them all in the same step
       of the same world, and they are not: each has its own ground near itself, its own bodies, and Jolt's contacts do
       not come out the same twice even on one machine. It would also make everybody wait for the slowest line.
     - **Whoever touches it has it for a while.** Their machine moves it, by the physics they play in, and says where it
       goes along with where they are themselves. It asks for it (`Ask::Hold`) as it touches it and does
       not wait: refused, it eases back. Left alone for a second and a half and lying still, or afloat, it is given back.
       The host has a body of his own go where he is told, so whatever the log meets in his world it meets.
     - **What the host believes of them.** Only of a log he has lent them, within reach of it, at no more than 15 m/s,
       and out of the water with no more energy than somebody can put into one by running at it and heaving. Twelve logs a
       person at most. After four seconds with no word he can believe, or when they are gone, it is his again.
     - **Two at one log.** Whoever was first keeps it as long as they are at it, and what anybody else does to it is sent
       on to them as a push (`Ask::Lean`, `Tell::Lean`), so both move it, the second one a ping late. Once the first steps
       away it is the next one's. The host's own player counts as one of them.
     - **One log into another**: the second is theirs too, a moment before it is struck.
     - **Chopped or split while somebody has it**, it is gone from their hands and two new ones lie there, the host's.
     - **What it runs into.** People are pushed or hurt by it as they see it, and creatures, pieces and trees by the
       host's body of it, at its real weight. A creature is not in its way on the guest's machine.
     - **Drops and thrown things** could go by the same scheme and do not yet: nothing is done with a drop but to pick
       it up, and a thing thrown is out of one's hands. Splinters, crowns and gibs are for looks and each machine's own.
     - **Measured.** `server --self-test logs`: at no delay, at 150 ms with 2% lost and with 20%, a log gives
       within two hundredths of a second of being touched, and once left alone lies in the same place on all three
       machines. Of eleven faults put in on purpose it finds ten; the one it misses is a log snapping instead of easing
       as it changes hands. `--join-test` has a guest push one ashore and one afloat, with two real copies.
       Alone at 4K on a copy of a played save, by turns, three runs each, the median of a frame turning: 12.93 to 12.98 ms
       before, 12.89 to 13.03 now.
6. **The dedicated server for 8.** Built 2026-12-30, not yet played on, and not yet on a real Linux machine.
   `server --home <folder>` (`engine/server/dedicated.*`, `tools/server/serve.cpp`; [server.md](server.md) is how it is
   run): a world opened or made, a port listened on, and everybody in it a guest. The decisions:
   - **One set of rules, used by both.** What only the window's program did for its guests moved out of it, and it uses
     the same: `Company` (letting in, where everybody is, what is told that is no part of the world, the night, whom
     creatures hear and see), `Deeds` (what the story does to the world: craters, the breach, prefabs, arrivals), `Keep`
     (a world's files, vessels' sea and wind and hulls, things thrown), `sun.h` (the sun, for whoever has no picture).
     `Dedicated` joins them up as `main.cpp` does. The story is the same script; every person in it is a guest.
   - **Nobody is player 1.** Numbers for guests go from 2 as they did, and nobody has 1.
   - **With nobody in it the world stands still**: no hours, fires, creatures or weather. A server that went on would
     burn everybody's fires out by the next evening, and nobody would have seen it.
   - **It is saved** every five minutes with somebody in, two seconds after somebody leaves, and as it stops (Ctrl-C,
     SIGTERM, a terminal that closes, `--tell stop`), beside the last save and then in its place. Everybody's character
     is saved with it on their own machines (decision 8), and they are told before the lines close.
   - **What it cannot read whole it does not open.** Several of a world's files cut short had been read as if they were
     all there was, and would have been saved over: each is now known for it, in the game too.
   - **A password, by default.** The first start makes one up. It is never sent: the host says a number, and the guest
     answers with that number under the password (HMAC-SHA256), so what is overheard opens nothing. It does not hide the
     game from whoever sits on the line between, and nothing here claims to know who somebody is.
   - **Who comes in from the open internet is taken to mean harm**, until the password and as far as can be after it:
     - at the door: four at once from one address, eight seconds to say something, three minutes to build the world,
       five wrong passwords and ten minutes of not being listened to; a ban by address, kept in a file;
     - on the line: so many messages a second and no more read; one who goes on past that, sends what cannot be read, or
       never says they have heard, is shown out;
     - in the world: a purse of what may be asked, dear things dearer; nobody believed further than they can have
       walked; at most 50,000 pieces and 800 in one place, 1,500 things lying, 300 graves; the testing jackhammer does
       not dig; logs of errors stop growing at a megabyte.
     - **What is still taken on trust** is what decision 4 leaves with each player: the damage of a blow, the tool it was
       struck with, what is in their bag, that they paid for what they built. A tester who writes their own client can
       cheat, and build or tear down what they like; they cannot stop the server or read its files. A password and
       backups are the answer to that, for testers.
   - **Orders while it runs** (`who`, `say`, `kick`, `ban`, `save`, `stop`) go by a file in its home, so that whoever may
     write there may give them and nobody else, and there is no second door on the network.
   - **Linux is what is supported** (Ubuntu 22.04 on), as an ordinary user under systemd. The same program on Windows is
     for trying it and for the tests. `server --self-test same` compares the ground a server stands people on with
     what it is on Windows, which the golden hashes do not see.
   - **A matching pair is made from one commit** (`tools/package/package.py`): the server's 3 MB, and a zip of the game,
     453 MB, for a tester to unpack and run: the program, the C++ runtime and shader compiler, its shaders as sources and
     compiled, the packed textures and models. All of what is in it may be passed on: CC0 scans, models and sounds, OFL
     fonts, the libraries under MIT, BSD, zlib and FreeType licences, AMD's and Microsoft's as they allow for programs
     that use them. The notices go with it.
   - **Found on the way.** Guests had made no sound and stood in the dark, to creatures, in a game somebody hosted, and
     so were hardly noticed: `Company::senses` now works out both, there too. A thing a guest threw struck with the
     host's skill and was counted his. Whatever was slow to be answered was asked for twenty times a second; now it is asked for less and
     less often. The compiled shaders were kept under a key with the folder's full path in it, so a zip that
     carried them made every tester compile them all again, four minutes: the key leaves it out now (`shader_compile.h`).
   - **The guards**: `server --self-test dedicated` (strangers, wrong passwords, silence, rubbish and floods, a full
     server and an empty one, the night, saving, stopping, coming back, files cut short, eight at once), `same`;
     `engine --server-test [0|150]`, the real program and two real copies of the game; and in CI the server from its own
     archive on Ubuntu, joined by eight, stopped by SIGTERM and started again.
     Ten faults put in on purpose are all found by the first: the password not asked for, no purse, guests not told of a
     save, time going by in an empty world, no senses, a file cut short taken for whole, a ban not kept, the weather not
     moved on by a night, any number of silent callers, and the bushes left out of a save.
   - **Measured** (Ryzen 7 5800X3D, Windows, `server --crowd`; a step has 16.7 ms):

     | | A step, mean / worst | Processors used | Memory | Sent out, all together |
     | --- | --- | --- | --- | --- |
     | 1 player | 0.18 / 0.8 ms | 0.06 | 39 MB | 0.2 KB/s |
     | 4 together | 0.24 / 1.2 ms | 0.22 | 39 MB | 9 KB/s |
     | 8 together | 0.23 / 1.3 ms | 0.24 | 39 MB | 28 KB/s |
     | 8 together in a played world, 28 creatures | 0.9 / 27 ms | 0.53 | 38 MB | 49 KB/s |
     | 4 apart, each running their own way | 0.31 / 3.2 ms | 1.3 | 63 MB | 2 KB/s |
     | 8 apart, the same | 0.46 / 2.6 ms | 2.2 | 73 MB | 4 to 10 KB/s |
     | 8 apart, held to two processors | 1.2 / 78 ms | 2.0 | 63 MB | the same |
     | 8 apart, held to one | 4.2 / 140 ms | 1.0 | 60 MB | the same |

     The last two are what a small VPS is like, and were before the work that can wait was made to give way there
     (`background.h`, Linux only). Two processors and 2 GB is what [server.md](server.md) asks for. In the window, at 4K, by
     turns: 13.87, 13.93 and 13.90 ms a frame in the median before, 13.93, 13.88 and 13.91 now, turning on a copy of a played save.
7. **Steam**, when there is a page on it. It would add invites from the friends list, friends' names in place of typed
   ones, relays (nobody opens a port, no address is seen, and two people behind strict routers can meet), and a sure
   answer to who somebody is, which bans and passwords here cannot give. A server on a VPS has a public address and needs
   none of it. The line is already Valve's library (`transport.*`), so it is the Steam version of the same calls behind
   the same class. **What it needs from the user**: a Steamworks account with its fee paid, an app id, the SDK
   downloaded under that account, and for a server on Steam's own list a second app id for the server.

## Seen and heard of others (2026-12-30, not yet played)

What another player does is seen and heard by everybody within 90 m of them, on a dedicated server and in a game
somebody hosts. **Nothing is sent for it**, so no protocol was changed and a server that is running needs no update.

- **`Shows`** (`engine/server/onlook.*`) is what one act throws up and sounds like. The one who does it calls it
  (`g_shows`), and so does everybody who sees it done (`g_onlook.shows`): there is one place that says what a blow looks
  like. **A new act that is seen or heard goes there**, never as an `emit_particles` or a `sound` where it is done.
- **`Onlook`** works out when. A body's place already carries what it is at and since when, so the moment a friend's axe
  lands is known here. The same wedge the swinger had is swept through the world as it is here, from where they stand
  and look, and what it meets is what flies.
  - **A guest** then takes what the world is told of it for the rest: that the tree goes, that ore broke off, that a blow
    which from here seemed to miss did land. A word usually comes before the blow is drawn (what moves is drawn 0.15 s
    ago), and is held until it is. What is gone by then is still there to be struck.
  - **The host** is asked for every blow, so he knows exactly what was struck and where. That too waits for the body.
- **Nobody is shown their own doings twice**: what this machine has asked for is known (`Onlook::mine`), and a change
  that is put down to it raises nothing.
- **Nothing plays for what was over before**: a guest hears of changes only once the world is whole, a body first seen
  half way through a swing that has landed is not heard to land it, and a change nobody is seen to have made is let go.

What was looked at, and what there was before (seen and heard by somebody beside them):

| What they do | A guest, on a server or hosted | The host, of a guest | Now |
| --- | --- | --- | --- |
| Axe on tree or log: knock, chips, leaves, `tree_fall` | the tree shook; felled wood's dust | the same | all, in both |
| Swing through the air, a weapon on a trunk or rock | the body alone | the body alone | heard, sparks and all |
| Pick on ore: grit, ring, lumps breaking off | the node smaller | the same | all |
| Fist or tool on a sapling | the branch lying there | the same | leaves, and it whips |
| A bush struck | nothing | nothing | rustles and sheds leaves; not broken (gaps.md) |
| A built piece struck or taken down, put up | it changed | the same | chips, knock, both sounds |
| A creature struck: blood, sound | it flinched | it flinched | all |
| A creature thrown off balance, or bitten by another | the body alone | seen and heard | all |
| Digging: dirt, dust, pebbles, sound; ground too deep | the hole | the hole | all |
| A throw, and its landing | seen in the air | the landing | all |
| A bow drawn and loosed, its arrow | the body alone | the body alone | heard, and an arrow flies |
| Guard, parry, being hurt, stagger | the body alone | seen and heard | all |
| Dodge, jump, landing, footsteps, grit, swimming | the body alone | the body alone | all |
| A vessel launched, hauled out, striking land | it changed | the last | all |
| Lightning, craters, fires lit, burning, bleeding, leaping creatures | there already | there already | unchanged |

Eating, feeding a fire, picking things up, and a tree or a creature breaking what is built have nothing to be seen or heard
for whoever does them either, so there is nothing to pass on (gaps.md).

**The guards.** `server --self-test onlook` has one player do all of it, counts what their own machine raises and holds it
against what a bystander's and the host's raise: at no delay, at 150 ms with 2% lost, and with 15%. The counts
are the same in all of them. With the onlookers left out (`BIOMES_ONLOOK=0`) 120 of its checks fail. It found one fault
as it was written: a creature killed by a blow bled twice for a guest. `--join-test` and `--server-test` have two real
copies count what the other did, and `--server-test` passes as well against a server built before any of this.
`BIOMES_NO_ONLOOK=1` leaves it out of the game.

**Measured**: eight at one tree, all their blows in the same frame: under 0.01 ms a frame, and 0.4 ms in the frame they
all land.

## Phase 0, as measured

`build\ground_bench.exe` (`tools/ground_bench`, `engine/server/ground_tile`), windowless
and linked without the renderer: a real 60 Hz clock, everyone sprinting for 15 s through
different biomes over 1.5 km apart, six creatures and eight falling logs each, collision
to 48 m and the navmesh to 192 m (trunks and rocks in it). Ryzen 7 5800X3D, 3 workers.

| | Cores used, sprinting | Ground on arrival (to 24 m / 48 m) | Navmesh on arrival | Server's own thread, median / worst | Ground and navmesh |
| --- | --- | --- | --- | --- | --- |
| 1 player | 0.08 | 0.03 / 0.3 s | 4 s | 0.14 / 0.4 ms | 6 MB |
| 4 apart | 0.75 | 0.2 / 2.3 s | 22 s | 0.6 / 1.0 ms | 34 MB |
| 8 apart | 1.6 | 0.5 / 4.0 s | 40 s | 1.3 / 2.5 ms | 58 MB |
| 8 together | 0.25 | 0.1 / 1.6 s | 18 s | 0.7 / 1.3 ms | 9 MB |

- **Nobody outran their ground**: once moving, none was ever missing within 45 m of a
  player (creatures have bodies to 38), even with one worker for four players. A dig's
  tiles rebuild in 21 ms, 49 at worst.
- **It had to be made cheaper first.** The navmesh works each column's height and biomes
  out again at every half metre down it. Once a column (`worldgen::density_column`),
  collision tiles cost 5 to 9 times less and navmesh tiles 2 to 7 times (0.3 to 0.5 s from
  0.9 to 3.4). Done the old way, four players used 2.6 of the 3 workers and took 108 s to
  arrive. **The game's own navmesh is built this way too**: at the spawn 247 ms a tile from
  792, a fallen log's tiles in 0.3 s from 1.4 and a dig's in 0.7 from 1.8, the
  `--nav-report` otherwise the same to the digit (`BIOMES_NAV_BY_SAMPLE=1` is the old way).
- **It is the right ground**: 0.7 cm off the field in the median, 23 cm at the 99th (the
  half-metre lattice, as in the game), no gaps between tiles.
- **Arrival is the slow part**, and it is the navmesh, not the ground. People arrive one
  at a time, creatures can wait for it, and 6 workers halve it (22 s for eight): a dedicated
  server should use them.

Not measured: the game running on the same machine, a heavily dug or built place, the
colliders of trees, rocks and buildings, and Linux. Phase 3 has to look at the first.

## Not here

PvP, host migration, more than 8 players, anti-cheat, voice, text chat, crossplay.

## Sources

[1] [xgamingserver, Valheim network issues](https://xgamingserver.com/docs/valheim/troubleshooting-network) ·
[2] [ValheimCommunityPatch](https://thunderstore.io/c/valheim/p/MidnightMods/ValheimCommunityPatch/v/0.43.1/) ·
[3] [CoopParryFix](https://thunderstore.io/c/valheim/p/Ageous27/CoopParryFix/) ·
[4] [J. A. Chambers, send limits](https://jamesachambers.com/revisiting-fixing-valheim-lag-modifying-send-receive-limits/) ·
[5] [PC Gamer, patch 0.150.3](https://www.pcgamer.com/valheim-patch-overhauls-terrain-buffs-hoe) ·
[6] [NowYouSleep](https://thunderstore.io/c/valheim/p/Hex_Viking/NowYouSleep/) ·
[7] [Steam forum, item transfer](https://steamcommunity.com/app/892970/discussions/0/3105766250707064244) ·
[8] [GamesRadar, Enshrouded](https://www.gamesradar.com/enshrouded-players-frustrated-to-discover-that-one-player-can-progress-quests-for-everyone-on-the-survival-rpgs-16-person-servers-even-if-youre-not-actually-online) ·
[9] [Steam forum, Enshrouded](https://steamcommunity.com/app/1203620/discussions/0/591768952135252287) ·
[10] [Mojang MC-118106](https://mojira.dev/MC-118106) ·
[GameNetworkingSockets](https://github.com/ValveSoftware/GameNetworkingSockets)
