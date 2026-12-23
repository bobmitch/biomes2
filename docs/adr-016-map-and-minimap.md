# ADR-016: The map and the minimap

Status: **proposed**, 2026-12-10. **All four phases are built** (2026-12-10). It is an
interstitial ADR: it comes before ADR-015 phase 6, which needs it, and it
answers ADR-015's open question "how a tablet marks the map before there is
a map UI".

Decided with Mitch on 2026-12-10: a site is pinned by coming within 100 m
of it OR by a clue (a tablet, an interaction, a clue item), which picks
among a kind's candidates by seed; the look is plain for now; the explore
radius is a fixed 100 m; everything unexplored is hidden, the sea included.

## Context

- **ADR-015 phase 6 is a loop that ends on a map.** An oracle tablet reveals
  a boss candidate by MARKING it (decision 7), and the tier 1 tablet stands
  at the spawn so the opening loop never stalls. Phase 5 built the verb:
  `map.mark(pos, label[, player])` records a `Survival::MapMark` on the
  CHARACTER, keyed by the world's field id, saves it as a `mark` line,
  lists it to the scripts and writes a journal entry. Nothing draws it, so
  today a tablet tells the player a shrine exists and gives them no way to
  find it.
- **The explored area is already promised in the same shape as marks.**
  ADR-015 decision 10 puts "the bed, map marks and explored area" on the
  character, keyed by field id; `survival.h` says so, and gaps.md lists both
  the bed and the explored area as not built.
- **The world is meant to be found.** The exploration fog (CLAUDE.md,
  "The exploration fog") exists so that climbing a hill does NOT show the
  shape of the island. A map that showed the whole disc from the first
  frame would undo that on purpose. The danger runs inward and the wall
  hides the middle; the map has to respect both.
- **The world is 20 km across** (`WorldParams::radius` 10 km), the same
  size as a Valheim world. Valheim's map is 2048 texels across, about 10 m
  a texel, and that is where these numbers start.
- **The viewer already paints seeds as maps** (`tools/view`,
  `tools/shared/render.h`): biome colour, relief shading, sea by depth,
  rivers at their width. It is a TOOL -- downstream of the hash and not
  linked into the engine -- and its look is for judging seeds, not for
  play. What it proves is that a seed paints from worldgen's own queries in
  seconds without a GPU.
- **The UI is RmlUi, and C++ routes, Lua decides.** RmlUi's renderer has no
  clip masks (CLAUDE.md, UI) and makes textures only from `icon:` sources
  painted on the CPU; it has no notion of a texture that changes every few
  frames.
- **M is the wireframe toggle**, a debug key from M0.
- **The sky called world +x WEST and +z SOUTH, and the 3D view
  disagreed.** `Camera::basis` puts +x on the screen's right when the
  camera faces -z, so in the game the sun rose on the player's LEFT as they
  faced "north". A map has to match the view the player is walking
  through -- see decision 4, which got this backwards first. The sky was
  mirrored to agree on 2026-12-10: +x is east.

## Decisions

### 1. The map is PAINTED from the seed, once, on the CPU

A 2048^2 RGBA8 image (`engine/map/map_paint.{h,cpp}`), 9.77 m a texel over
the disc, painted when the world is built, on every core, from worldgen's
own queries -- the way `ForestMap` and `FogMap` are baked:

- **land** in its biome's colour, blended across borders by
  `worldgen::biome_mix` (the ground's own weights), shaded by relief;
- **water** by depth, in two or three steps (shallows, shelf, deep);
- **rivers** at their channel width, and the flat sites, as the terrain
  carries them;
- **the wall** as what it is -- a ridge in the relief -- with no special
  case.

The biome colours come from `archetypes.json`: each biome's MATERIAL
`ground` colour, which is already authored and which is what the player
has seen underfoot, so a meadow on the map is the meadow's colour. A biome
row may override it with a `map_colour` (presentation, outside the hash,
the way `fog` and `ambient` are). Invariant 7 holds: the painter reads
colours from data and names no biome.

**Plain, on purpose.** Flat biome colours, a relief shade and water by
depth -- the viewer's honest look, not a stylised one. The world's biomes,
their colours and the disc's size are all still moving, and a plain painter
follows them for free where an illustrated one would have to be redrawn.
Every colour and shade is one function (`map_paint`), so a later look is a
change there and nowhere else.

**Base terrain only.** The player's edits, felled trees and buildings are
not on it -- a crater is not mapped, and neither is a hut. That is
Valheim's rule too, and it keeps the image a pure function of the seed:
nothing to invalidate and nothing to save. The breach is world state, and
the script can MARK it.

**Not the GPU.** Drawing the clipmap from above (as the heightfield GI and
the far shadow do) gives the edited world, but only what is resident --
128 m to a few km -- and the map is twenty. The CPU paint is the same
function at any distance and needs no device, which also lets
`--map-test` run headless.

**Cost**: 4.2 M texels at worldgen's ~460 ns a height sample is about 2 s
of one core; spread over every core and done on a worker at world build,
it should be ~150-300 ms, beside the forest map's 380. If it is not, paint
at 1024 and upsample the relief: the measurement decides.

### 2. The map shows only where the player has been

An **explored mask**, 2048^2 bits (512 KB), on the character, keyed by
field id (ADR-015 decision 10). A texel is revealed when the player stands
within `explore_radius_m` of it: a FIXED 100 m (data, Valheim's figure),
not following visibility, the hour or the weather. Unrevealed ground is
drawn as a neutral fog -- not black -- and so is unrevealed SEA: showing
the water would show every coastline by its outline.

- **No bonus for height.** Valheim reveals the same radius on a peak as in a
  valley. That is deliberate here twice over: the exploration fog exists so
  that a summit does not show the island, and a map that did would be the
  same leak by another route.
- **Revealed from the player's own position** on a timer (every 0.5 s or
  every 4 m walked), as a disc stamped into the bits. On foot, swimming and
  in a boat alike; **not while flying** (F10 is a debug camera).
- **Saved beside the character, not in it**: `characters/<name>.explored/
  <fieldid>.bin`, run-length encoded (an explored area is a few blobs, so
  kilobytes). The character's text file stays text.
- **A mark reveals nothing.** A tablet tells you WHERE a shrine is, not
  what lies between you and it (Valheim's Vegvisir does the same). Getting
  there is the exploring.
- A data flag `map.reveal_all` (false) for testing and for a world that
  wants it; and `--map-reveal` on the command line.

### 3. Marks are one list: the script's and the player's

`Survival::MapMark` grows a `kind` (an icon name from data: `shrine`,
`tablet`, `pin`, `home`, `death`, ...) and a `by` (script or player).
Everything that marks the map goes through it:

- **the script**: `map.mark(pos, label, {kind = "shrine"})` -- a tablet's
  reveal, the breach, a boss killed;
- **the player**: from the full map, a click places a pin with a kind and a
  label; a click on their own pin removes it. Script marks cannot be
  removed by the player (a tablet's reveal is not a note they wrote);
- **the engine**, for two facts it owns: where the player last DIED (one,
  replaced each death) and, once there is a bed, the bed.

**A site is pinned two ways** (decided with Mitch, 2026-12-10):

- **By coming near it.** Within `discover_m` of a site (100 m, the
  explore radius, overridable per kind in `sites.json`) the engine raises
  `on_site_discovered(site, player)` once per character per site, and the
  shipping script pins it with its kind's icon. The engine detects; the
  SCRIPT decides whether a kind is worth a pin -- a ruin at 1.5 a km2 may
  not be, a shrine is. Which sites a character has discovered is a per-world
  record on the character, beside the explored mask, so a discovery is never
  raised twice and a pin the player deletes does not come back.
- **By a clue**: reading a tablet, interacting with something, or
  RECEIVING a clue item. The script asks for a candidate of a kind and the
  engine answers with one:
  `sites.reveal(kind, {player = p, pick = "seeded" | "nearest"})`.
  `seeded` picks among that kind's candidates by
  `hash(field id, clue id)`, so the same clue in the same world points at
  the same site for everyone, and different clues spread over the
  candidates; candidates the character has already pinned are skipped, so a
  second clue reveals a second site. `nearest` is what ADR-015's tier 1
  tablet at the spawn wants. A clue ITEM is an `items.json` row with a
  `clue` block (`{"kind": "satyr_shrine", "pick": "seeded"}`), and the
  engine raises `on_item_received(item, player)` from `Survival::give` --
  the one place every item enters a bag -- so a clue found, crafted or
  dropped by a boss all reveal through the same rule. A REVEALED site is
  pinned but its ground is not explored (above): you know where, not the
  way.

Icons are painted from data like item icons (`icons.h`: ellipses,
rectangles, polygons in a unit square), in a `map.icons` block -- no image
files, which RmlUi's renderer cannot load anyway.

### 4. The engine draws the map; RmlUi draws everything round it

The map image, the explored mask and the icons are drawn by an engine pass
(`engine/map/map_renderer.{h,cpp}`, `shaders/map.hlsl`) into a RECT the UI
reserves, on the back buffer after the scene and before RmlUi's overlay.
RmlUi draws the frame, the legend, the coordinates, the pin dialog and the
LABELS, positioned by Lua from `engine.map_to_screen`.

- **Why not an RmlUi image**: the explored mask changes every half second,
  and RmlUi would re-upload a 16 MB texture to show a disc of new texels;
  zoom and pan would be RmlUi transforms over an image with no clip masks
  -- the exact trap CLAUDE.md records for the options list. A pass of our
  own takes the mask as an R8 texture updated by dirty rectangle (a few KB
  a reveal), samples both with a proper filter, and clips to its rect.
- **C++ routes, Lua decides** as everywhere: the script says whether the
  map is open, where its rect is, its centre and zoom, and which marks to
  show; `engine.map_view{...}`, `engine.map_to_screen(x, z)`,
  `engine.map_to_world(px, py)`, `engine.map_marks()`, `engine.map_pin(...)`
  and `engine.map_unpin(id)` are the API. A new kind of mark is a data row
  and maybe a line of Lua, never a renderer change.
- **North-up, and THE MAP FOLLOWS THE VIEW**: screen up is world -z and
  screen right is world +x, so what is on the player's right in the game is
  on the right of their arrow, and turning right with the mouse turns it
  clockwise. Written once (`map_view.h`), in the pass's constants, and
  asserted by the test (decision 7) against `Camera::basis` itself.
  **The first build had it backwards** -- east on the right with east taken
  as -x from the sky's naming -- and its test, written against the same
  naming, passed. A player saw the arrow turn the wrong way within a
  minute. The readout calls the map's right "east", and since the sky was
  mirrored to match (`sky.cpp`, 2026-12-10) the sun rises there; the test
  asserts that too.

### 5. The full map: M, and the game keeps running

- **M opens and closes it** (Valheim's key). The wireframe toggle moves to
  **Shift + M**; headless runs never used the key and keep `--wire`.
- Full screen, centred on the player, the wheel zooms (from the whole disc
  to ~1 m a pixel, past which the 10 m texels are only blurred), drag pans,
  a key re-centres. The player is an arrow at their heading.
- **The game does not pause** -- Valheim's choice, and the one that makes a
  map a risk to open in the wrong place. The mouse is released while it is
  open, as the inventory releases it.
- **Coordinates** are shown as a bearing and distance from the spawn, not
  raw x / z, which stay in the window title and `--pick` as debug views.

### 6. The minimap: a corner of the same thing

The same pass into a second, smaller rect, top right under the clock
(`hud.rml` reserves it):

- **North-up, the player's arrow turning** -- Valheim's minimap. A rotating
  map is a taste, and a data flag (`minimap.rotate`, false); north-up is
  the default because it agrees with the full map, so the two never have to
  be mentally turned into each other.
- **Square, ~300 m across**, zoomed by two keys (data: three steps), showing
  the explored mask, the marks that fall inside it, and the player. A mark
  outside it is drawn as a pip on the edge pointing at it, so a tablet's
  reveal points the way without opening the map.
- **Hidden** while the full map, the inventory or the pause menu is open,
  and with the HUD.
- **Its cost is one draw of a quad**: two texture reads a pixel over a
  ~250 px square, under 0.02 ms. Measured as part of the test.

### 7. The test

`engine.exe --map-test` (`build/map_test.txt`, exit code = failures),
headless as far as it can be:

- **A. the paint** -- the image is a pure function of the seed (painted
  twice, the same bytes); a known land point and a known sea point come out
  land- and sea-coloured; the spawn's texel carries its biome's colour;
  the paint's time.
- **B. orientation** -- against `Camera::basis`: facing -z, a point 1 km
  ahead maps 200 px UP and one 1 km to the view's right 200 px RIGHT; a
  turn to the right (yaw lowered, CLAUDE.md) swings the heading clockwise;
  `map_to_world` inverts `map_to_screen` to under a texel.
- **C. exploring** -- a fresh character has nothing revealed; walking 200 m
  through `update_character`'s own path reveals a band the explore radius
  wide and nothing further; flying reveals nothing; the mask saves and
  loads; another world's mask is not shown here and is kept.
- **D. marks** -- a script mark, a player pin and a removal, through the
  same calls the UI makes; a script mark cannot be removed by the player;
  marks round-trip through a save; the minimap's edge pip points at a mark
  outside it. **Discovery**: walking to 90 m of a site raises
  `on_site_discovered` once and pins it, 110 m does not, and a deleted pin
  stays deleted on a second approach. **Clues**: a `seeded` reveal of a kind
  with four candidates gives the same site twice in a row from a fresh
  character and a different one for a different clue id; a second reveal
  skips the pinned one; `nearest` gives the nearest; a clue item handed over
  through `Survival::give` (`--give`) pins its site, and the revealed site's
  ground stays unexplored.
- **E. stills** -- `build/map_full.bmp` and `map_mini.bmp` through
  `--shot ... --ui "map.open()"`, and the frame cost with the minimap on
  and off.

### 8. Where it lives

| What | Where |
| --- | --- |
| Painting the map | `engine/map/map_paint.{h,cpp}` (engine, not `tools/`: it is game state's picture, and the engine does not link `tools/`) |
| The explored mask, marks on the character | `engine/player/survival.{h,cpp}` (marks exist), `engine/map/explored.{h,cpp}` |
| Drawing | `engine/map/map_renderer.{h,cpp}`, `engine/render/shaders/map.hlsl` |
| The UI | `game/ui/map.rml`, `game/scripts/map.lua`, the minimap's rect in `hud.rml` |
| Tuning | `game/data/map.json` (explore radius, minimap size and zoom steps, icon shapes, colours of fog and water) -- gameplay data, outside the hash; a biome's `map_colour` in `archetypes.json` |
| Discovery and clues | a site kind's `discover_m` in `sites.json`; an item's `clue` block in `items.json`; which kinds get pinned in `progression.lua` |

## Phases, each with a test

1. **Paint and show** (decisions 1, 4, 5): the image, the pass, M opens a
   full map with everything revealed (`map.reveal_all` on for this phase
   only), the arrow, pan and zoom. Test sections A, B, and E's full still.
   **BUILT 2026-12-10.** The paint is 699 ms on 16 threads and the same
   bytes on 5; `--map-test` passes 14 checks, the still matching the paint
   to 0.7 levels against 39.3 off its mirror image. With no mask yet,
   everything shows; there is no `map.reveal_all` flag to turn off until
   phase 2 builds the mask it would override. The paint starts on a worker
   when the UI comes up rather than at world build, so headless modes pay
   nothing. Wireframe is Shift + M.
2. **Explore** (decision 2): the mask, its save, the fog. Section C.
   **BUILT 2026-12-10.** `engine/map/explored.{h,cpp}`: a byte a texel on
   the paint's own grid, uploaded as an R8 texture by dirty rectangle
   (three upload buffers, one per frame that may be in flight), the edge
   graded over `explore_fade_m` so the fog's edge is soft. Revealed from
   `publish_character`, every `explore_step_m` (4 m) walked, never while
   flying. Saved as `characters/<name>.explored/<fieldid>.bin`,
   run-length: a 200 m walk is **1,439 bytes** against 4 MB raw. A file
   named for one world that holds another is refused, and a mask that
   will not load leaves the map unexplored rather than refusing the
   character. `game/data/map.json` holds the numbers and the fog colour;
   `reveal_all` there or `--map-reveal` shows everything. `--map-test`
   section C: 9 checks, and a still (`build/map_explored.bmp`) asserting
   the walked band is drawn and 300-840 m off it is fog.
3. **Minimap** (decision 6): section E's second still and its cost.
   **BUILT 2026-12-10.** The same pass draws a second rect, the client box
   of `#mm` in `game/ui/minimap.rml` (top right, 200 dp), which
   `map.lua` reads each frame and hands over -- so the frame's markup
   decides where the map goes. North-up, centred on the player, 300 m
   across by default; numpad + and - step `map.json`'s
   `minimap_spans_m` (150 / 300 / 600). Hidden behind the full map, the
   inventory, the journal, the build menu and the pause menu; the toasts
   moved below it. `--map-test`: the minimap still matches the paint to
   2.0 levels against 30.6 off its mirror, the spans step, the inventory
   hides it. **Its cost was not measured on its own**: one quad of about
   28,000 pixels with two texture reads each, inside the overlay, which no
   profiler mark covers. **At 300 m across a 167-pixel frame is magnifying
   the 9.77 m paint about 5.5 times**, so it reads soft; a 4096 paint
   (64 MB with mips, ~3 s on 16 threads) is the lever if that matters. The
   edge pip for a mark outside it arrives with phase 4's marks.
4. **Marks** (decision 3): the icons, pins from the map, the death marker,
   the edge pip, discovery within 100 m, `sites.reveal` and clue items, and
   ADR-015's tablet drawing its mark. Section D.
   **BUILT 2026-12-10**, with three departures from the text above, each
   for a reason found building it:
   - **A discovery pin is the PLAYER's own** (`map.mark(..., {own =
     true})`), not the script's. The decision asked for both "a pin the
     player deletes does not come back" and "script marks cannot be removed",
     which cannot both hold of one mark; a site you walked up to is your
     note, a tablet's or a clue's reveal is not, and discovery being raised
     once is what keeps a deleted one gone.
   - **Icons are RmlUi images** (`icon:map.<kind>`, painted from
     `map.json`'s `icons` by the items' own painter), placed each frame
     through `engine.map_to_screen`, rather than drawn by the map pass --
     so a new mark kind is one row of data and the labels sit beside them
     for free.
   - **The player's arrow is drawn AFTER the UI** (`draw_arrows`, a blended
     PSO of its own), because a mark is an element over the map and the
     death mark you respawn beside covered it. `--map-test` found it: the
     arrow check went red with the icon 10 px away.
   Measured: `--map-test` D, 10 checks -- discovery at 90 m and not 110,
   a removed pin staying gone, a clue (`shrine_map_scrap`, the first clue
   item) marking a shrine as the script's and exploring nothing, the same
   clue giving the same shrine and a second clue another, eight clue names
   over three shrines, `nearest`, a kind with no sites, the marks and the
   discovery through a save, one death mark after two deaths -- and E's
   stills: the death icon where it is, a pip on the minimap's edge for a
   shrine 13.8 km off. **Not done**: a pin cannot be renamed or given
   another kind from the map (typing needs the UI to take the keyboard,
   which it only does paused), and `discover_m` is one number, not per
   site kind. ADR-015
   phase 6 starts after this one.

5. **Named markers and the ping** (2026-12-23, asked for after play).
   **BUILT**, not yet played. Right click puts a marker down and opens a box
   beside it -- a name and one of ten icons (`map.json`'s `pin_kinds`) -- and
   right click on one of the player's own opens it again, where Delete is.
   What phase 4 lacked was the keyboard: a focused TEXT FIELD now takes every
   key whether or not the game is paused (`Ui::typing`). MIDDLE CLICK pings:
   one place, never saved, shown for `ping_s` (15 s, counted only while the
   play view shows) as an icon at the place with its distance, an arrow at the
   screen's edge while it is off it, and an icon or a pip on the minimap.
   `--map-test` F drives all of it by window messages.

## What this does NOT do

- **No cartography table**: sharing a map between players (Valheim's) waits
  for networking, and with one player there is nobody to share with.
- **No edits on the map**, as decision 1 says -- a dug channel or a breach
  is not drawn; the script marks the breach.
- **No creatures, other players or items** on either map.
- **No "no map" mode** (Valheim's `nomap`), though `map.json` could carry
  it later as one flag.

## Open questions

- **Which kinds the shipping script pins on discovery.** It is a
  `map_icon` on a `sites.json` row: the satyr shrine, the three temples and
  the cold forge have one; ruins, aqueducts, craters and fissures do not.
  Whether they should wants playing to decide.
- **A stylised look** (parchment, ink coastlines, hatched relief) once the
  biomes and the disc's size stop moving. Deferred, not rejected.
- **An explore radius that follows visibility** (the fog map at the
  player, so a misty night reveals less than a clear day). Fixed at 100 m
  for now.
