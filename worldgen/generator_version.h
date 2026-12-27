// ---------------------------------------------------------------------------
// The generator's version: one number, declared once, in the thing it versions.
//
// A save stores edits as ABSOLUTE density against the base terrain (invariant
// 5), so a save means nothing against a world the generator no longer produces.
// This number is what says which world that was.
//
// Bumping it is the ONLY way to pin a different world. The build runs the
// golden seeds and fails when their hashes move; `validate --bless` refuses to
// re-pin moved hashes while this number is unchanged. So the sequence is
// forced: change the generator, the build goes red, and it stays red until you
// either revert or come here and say, deliberately, that the world is allowed
// to be different.
//
// It lives in a header of its own rather than in golden.json so that the two
// are independent: the version is what the generator CLAIMS to be, golden.json
// records what was actually measured and at which version. A gate needs both
// halves, and a file that holds only one of them cannot tell a deliberate bump
// from an accidental drift.
// ---------------------------------------------------------------------------
#ifndef WORLDGEN_GENERATOR_VERSION_H
#define WORLDGEN_GENERATOR_VERSION_H

namespace worldgen {

// History, so that a bump is never a mystery a year later. Taken from the
// commits that moved it, not from memory:
//   1  A3: validate becomes a real gate, and the world is pinned at all
//   2  A4 part one: layer 4 height composition, in metres
//   3  A4 part two: rivers as real drainage
//   4  pow removed from the field function -- not bit-reproducible
//   5  cos and sin removed from the cell scatter -- same reason, and the one
//      that moved three golden seeds in eight. Versions up to here had been
//      passing CI by luck; see invariant 9 in CLAUDE.md.
//   6  a 35% mean land fraction: the world becomes an archipelago
//   7  A5: 3D density, caves and overhangs
//   8  A7: cave entrances
//   9  continuous region-cell blend: weights now fall to zero as a cell ties
//      with the fifth nearest. The 4-cell blend had been cutting a live
//      weight wherever the 4th and 5th traded places -- straight-line steps
//      in the heightfield up to 63 m, and dark serrated overhang walls.
//  10  rounded ridged crests (kCrestRound = 0.05) in layer 4's ridged octaves
//      and layer 6's overhang term. The knife-edge 1 - 2|n| rendered as
//      zigzag teeth along every ridge line; rounding cut them from 2.7% to
//      1.8% of a rough hillside. Caves keep the exact abs.
//  11  caves off: every cave_density 0 in archetypes.json, so layer 6 carves
//      no tunnels and layer 7 builds no shafts (a shaft must end in cave
//      air). They were unreachable -- residency stopped 64 m down -- and cost
//      geometry. To be brought back with better seeded placement.
//  12  layer 8, trees: one candidate per 4 m cell, kept by biome density
//      inside seeded patches, species by biome weight and altitude band.
//      A tree is a pure function of its cell, which is its save identity.
//  13  layer 8's river exclusion fixed. v12 wrote it as one expression that
//      read the river width in the same expression as the call that writes
//      it; MSVC and GCC evaluated it in different orders and grew different
//      forests, so v12 never existed on Linux. Trees now keep a metre clear
//      of every channel on both.
//  14  layer 9, rocks: boulders on 8 m cells and outcrops on 48 m cells that
//      want a slope, kept by biome density inside seeded patches, standing
//      on the real surface (layer 8's bisection, shared and bit-identical),
//      sunk by a share of their size, clear of rivers, the shore, every tree
//      trunk and (boulders) every outcrop. A rock is a pure function of its
//      cell; rock_id is its save identity. Terrain and trees are unchanged.
//  15  layer 9 rocks are set below the lowest ground under their footprint
//      (the lowest of four heights at its edge), and outcrops sink 0.30 of
//      their size, not 0.40: set from the centre, an outcrop on a hillside
//      showed its whole face downhill and read as a block standing on the
//      slope rather than bedrock coming out of it.
//  16  the home biome is wooded and the world a little more islandy. meadows'
//      trees.cover 0.20 -> 0.85, so about a quarter of it is clearing rather
//      than four fifths (layer 8 keeps 20.2% of its candidate cells against
//      5.1%), and wetland's 0.45 -> 0.60; land_offset re-solved for a 32% mean land fraction, not 35%:
//      8.1 landmasses a seed rather than 7.2, the spawn mass holding 67% of
//      the land rather than 74% (200 seeds).
//  17  calm land is less uniform, and level ground is rare and deliberate.
//      Layer 4 gains micro-relief: one shared 3-octave field from 72 m
//      down, scaled per biome (meadows 4.0 m, wetland 2.8, forest 2.4), and
//      meadows' flatness 1.6 -> 1.3, wetland's 2.4 -> 1.8. Layer 5b, flat
//      sites: one candidate per 320 m cell, kept by biome chance where the
//      land is already gentle, dry and clear of rivers, its pad pulled level
//      to the mean of its own heights with an eased shoulder; trees and rocks
//      keep off. Sites are smaller than the hash grid, so they are hashed by
//      their buffer.
//  18  layer 0 is an archipelago with no home floor (the design doc's "land
//      as a lottery with fences", in part). centre_floor 0.20 -> 0. A regime
//      field (7 km, its own feature seed, read in standard deviations) adds
//      0.028 per std to the continent mask and moves the weight of a new
//      fine continent noise (1564 m, 4 octaves, its own feature seed):
//      0.63 at an average regime, 0.34 less per std. The coarse and fine
//      noises' outputs are blended, variance kept. land_offset -0.0540 ->
//      -0.05442. 200 seeds: 34.4 landmasses a seed (8.1), the spawn's
//      holding 21.6% of the land (66.9%), 29.4% land (32.1%), 2.8 flat
//      sites (19.1), 66 river segments (356).
//  19  caves come back as PLACED features (layer 7, docs/worldgen-design.md):
//      per biome a jittered grid of 1 km / sqrt(per_km2) cells, the first spot
//      deciding whether a cell owes a cave, retried for a workable one; each
//      a pure function of its cell -- a mouth bowl, a winding tunnel that
//      descends at a walkable grade, chambers of overlapping capsules --
//      carved in the old shafts' buffers with wall noise and the feathering
//      outside the wall. Meadows 1/km2 (shallow, big mouth), forest 2/km2
//      (long tunnel, a cavern). Trees and rocks keep off a mouth. The shafts
//      and the ridged tunnels stay off. Hashed by their buffer and ids.
//  20  layer 10, forage: plants to pick. Per species a grid of candidate
//      cells (strawberries: 40 m, meadows 0.35), each holding at most one
//      patch of 1-3 plants within 2.5 m of its middle, on the real ground,
//      clear of trunks, rocks, rivers, flat sites and cave mouths, kept less
//      often on a slope. Its own feature seed; no other layer moves. Plants
//      are smaller than the hash grid, so they are hashed by their instances
//      at the 24 land sites the trees and rocks use.
//  21  layer 4 grows a FINE micro-relief band: a second shared detail field
//      at 16 / 8 / 4 m (detail.fine_period, fine_octaves) beside the 72 m
//      one, each biome scaling it by its own `detail_fine` metres. The band
//      between the profiles' finest octave (18 m on the three biomes that
//      carried `detail`, 37-110 m on the rest) and the 0.5 m voxel was
//      empty, so the ground was an exact interpolation of a field that said
//      nothing about it -- smooth underfoot however close you stood. Two
//      fields rather than more octaves on one: `gain` would otherwise tie
//      the two bands' amplitudes together, and v17 tuned the coarse one by
//      eye. Its own feature seed (FEATURE_DETAIL_FINE), so no other layer
//      moves, and g_arch grows to six rows.
//  22  a cell is a LAND cell (given a biome by layer 3) when ANY of it is
//      land, not more than half (WorldParams::land_cell_share 0.5 -> 0). On
//      v18's archipelago a coast's mostly-sea cells left 3.4% of all dry
//      land (5.3% on the worst seed, every one of 200) with no land cell
//      among the four the blend reads: bare layer 0 with no profile or
//      micro-relief, the seabed's sand, nothing grown -- 365 m from the
//      spawn on seed 0. validate's `land coverage` now asserts none.
//      Quotas were already counted in land area, so slivers cost their
//      biome only what they hold: quota error max 8.3% -> 5.7%, Spearman
//      min 0.92 -> 0.95. Land cells a seed 685 -> 1305; land, landmasses
//      and the density per dry hectare unchanged.
//  23  ADR-015 phase 1, the INVERTED world. Danger runs inward --
//      D = saturate(1 - (r / r_land)^2 + w fbm), r_land 0.85 -- so the calm
//      start is the outer land ring and Olympus is the centre. With it: a
//      centre floor (0.20) and an additive DOME (0.70) blending out by
//      r 0.20, which puts the world's highest point at the centre on every
//      seed, deliberately (the design doc rejected exactly this dome for
//      exactly that reason, and for Olympus it is the specification); a
//      tenth biome row, `olympus`, placed by GEOMETRY rather than by quota
//      (centre_radius 0.12), because its disc is a fixed 4.5 km2 while a
//      seed's land runs 84-107 km2 and any fixed area_fraction misses the
//      10% quota tolerance on both tails; and a WALL, one closed ring whose
//      radius is solved per seed so the land outside it is the start tiers'
//      quota plus a pocket (r 0.691, 0.663-0.721), with its crest solved per
//      seed too. danger_preferred runs in tier order now, because layer 3
//      orders by danger and nothing else, so tiers that disagreed with it
//      took the start tiers' land.
//
//      AND THE GATE'S INSTANCE PINS MOVED, which is a change to what is
//      SAMPLED and not to the world. Layers 8, 9 and 10 were pinned at "the
//      first 24 land cells", and scatter_cells emits points centre-outward,
//      so those sites sat at mean r 0.136 -- the calm middle, which was also
//      the lush middle. Inverted, the same sites land in rift and glacier:
//      1141 trees a seed became 99, and layer 10 pinned ZERO instances. The
//      sites are 24 cells spread through the sorted danger range now. It was
//      verified as a test-only change before the world moved: with the
//      ADR-015 switches off, every reading validate prints was identical to
//      the digit and only the hashes moved.
//  24: ADR-015 phase 2, decision 5: ORE AND NODES ARE ROCK KINDS. Layer 9's
//      two fixed classes became an open LIST of kinds in archetypes.json --
//      layer 10's shape exactly -- each on a candidate grid of its own,
//      hashed from its own key base (kind * 16). Nine ore kinds join the
//      plain boulder and outcrop: copper outcrops, sulphur vents, obsidian
//      flows, garnet and onyx faces, iron and coal seams, fulgurite and
//      aether seams. TIN BEDS and METEORIC IRON are deliberately out: they
//      want decision 6's drowned-aqueduct and crater SITES, which is phase 4.
//
//      The world moves for three reasons and only three. Boulder and outcrop
//      keep their key bases (0 and 16) and every placement number, so what
//      moved in them is the new EXCLUSION: a kind keeps clear of every kind
//      of strictly higher priority, so boulders now give way to ore nodes as
//      well as to outcrops, and outcrops give way to ore. Forage keeps clear
//      of every kind rather than of two. And find_spawn's `near_ore_kind`
//      was FAKED at v23 -- copper_outcrop was any layer-9 outcrop, which
//      ADR-015 said to do until the kinds existed -- and now walks copper's
//      own grid, which moves the spawn on 38 of 200 seeds. Fewer than
//      expected, and measured rather than assumed: see ADR-015 phase 3.
//
//      rock_id is 64 bits (kind 16, i and j 24 signed each) where it was 32
//      with ONE bit of kind. Not for the kind count: a kind's CELL is data,
//      so a legal table with a small cell would have overflowed a tight i/j
//      field and two rocks would have shared an identity in silence. Nothing
//      persists a rock, so it costs nothing now and is the save migration
//      not taken later.
//  25: ADR-015 phase 4, decision 6: THE SITES LAYER (layer 11). Shrines,
//      ruins, aqueducts, temples, craters, fissures, forges and the
//      sky-temple, as rows in archetypes.json's new `sites` block, placed on
//      the CPU at world init and applied by terrain_height as stamps after
//      the flat sites. Layer 5b's shape, widened to a LIST of kinds the way
//      layer 9 was: a kind owns a candidate grid, its jitter and its rolls,
//      and a candidate is a pure function of its cell.
//
//      THREE OF THE FIVE STAMP KINDS ARE ONE VERB. flat_apply pulls the
//      ground to a level over a footprint and eases back across a shoulder,
//      and nothing in it requires the level to be the footprint's own mean or
//      the footprint to be a disc: pad, sunken_floor and trench are that one
//      function with a different level and a different distance. Only `bowl`
//      and `terraces` are new geometry.
//
//      The world moves for five reasons. The stamps themselves. The two
//      ore kinds decision 5 deliberately left out -- tin beds, which want a
//      drowned aqueduct and a floor below sea level, and meteoric iron, which
//      wants a crater -- which arrive as a `site` test on a RockKind rather
//      than as a second placement mechanism. Three more rock kinds that make
//      a site visible (shrine_stone, ruin_block, basalt_column), since every
//      stamp is a ground modification and without them a shrine is a lawn.
//      The one shared "this ground is claimed" predicate, which replaces
//      three separate calls in trees, rocks, forage and the caves and so
//      moves them all by one more exclusion. And find_spawn, which now runs
//      INSIDE build_world, because the satyr shrine is anchored to the spawn.
//
//      THE SHRINE GUARANTEE IS MADE FROM THE PLACEMENT END, and that was
//      measured rather than assumed. Tried first as a spawn CRITERION --
//      near_site_kind, un-faked, asking for a shrine within 1.5 km on foot --
//      and it read 105 of 200 seeds strict against a 95% bar, binding on 125
//      and dropped outright by 57. The archipelago is why: four shrines
//      scattered over 32 landmasses a seed are almost never on the spawn's
//      own, and `spread` pushes them further apart. A shrine PLACED from the
//      spawn is on its landmass by construction. near_site_kind stays live
//      and un-faked, and the loader REFUSES it naming an anchored kind,
//      because that circle would read as "no site" on every candidate in
//      silence rather than failing.
//
//      A SITE IS NOT A FLAT SITE, and the first table said it was. max_slope
//      was authored at layer 5b's 0.08-0.14 out of habit, and it was the
//      binding test on every kind that came up short -- a site STAMPS the
//      ground, so what it needs is somewhere that is not a cliff, where layer
//      5b needs ground that is already level because rare natural level
//      ground is its whole point. The reject histogram (validate
//      --site-reasons) is what said so: the drowned aqueduct had 183
//      candidates left after land and biome and max_slope took 154 of them.
//  26: v25's PIN WAS A WINDOWS-ONLY ARTEFACT, and the two-OS matrix is the
//      only thing that could have said so. The world is v25's; what changed
//      is that both compilers now agree about it.
//
//      build_sites tested a trench vertex against the channels with
//      `nearest_river(w, wp, g.bx, g.bz, rw2, rd2) < rw2 + outer +
//      river_clear` -- reading the out-parameter rw2 in the SAME expression
//      that writes it, whose operand order C++ leaves unspecified. MSVC read
//      rw2 first (still 0) and GCC called first (the channel's real width),
//      so the two builds rejected different aqueduct candidates. This is
//      CLAUDE.md's own documented gotcha, the same function and the same
//      shape as the v12 tree bug, and the comment at the `trees` call site
//      twelve hundred lines up spells out why it must be two statements.
//
//      It moved ONE of eight golden seeds, which is the tell: a parameter
//      change moves most seeds, an unsequenced read moves the seed that
//      happens to straddle it. On seed 0, grid, entrances (where the sites
//      are pinned), trees and rocks all differed between the OSes while
//      biomes and forage agreed -- the ground moved and everything standing
//      on it followed. With the call sequenced first, Windows now reproduces
//      Linux's six layer hashes exactly, so GCC had been computing the right
//      answer all along and v25's hashes were the wrong ones.
//
//      v25 never reached main, so no save is anchored to it. It is spent
//      rather than re-pinned because the gate refuses to re-bless moved
//      hashes under an unchanged version, and that refusal is the whole
//      point of having two places to look.
//  27: THE RING IS NOT A CIRCLE, ITS TOP IS NOT A PLANE, AND THE START IS ON
//      THE SHORE. Four changes, three of them shaping the wall and one the
//      spawn, taken together because since v26 they are coupled: the spawn
//      must be outside the ring and the satyr shrine is anchored to the
//      spawn, so moving either moves the other and a separate bump for each
//      would have re-pinned the same world twice.
//
//      THE RING MOVED INWARD. `pocket` 0.15 -> 0.35, which is a share of
//      land left outside the ring rather than a radius, so it sits at a tier
//      boundary per seed as it always has. 0.35 is where it stops rather
//      than where it looked right: at 0.5 the sites check goes short on a
//      seed and forest cave density falls to 1.79/km2 against its 1.8 floor,
//      so this is the largest value every other check survives.
//
//      THE PLAN WANDERS and the top is noisy, by two noises that are
//      separated by LOD AGREEMENT and not by taste. The wander moves the
//      ring's RADIUS, and the skirt turns one metre of radius into about
//      thirteen of height, so it may not fade with the voxel -- it is long
//      enough (600 m) to be resolved at the coarsest one instead and is
//      passed a voxel of 0. The crest noise is a HEIGHT, so it fades like
//      every other octave and disagrees by its own amplitude at worst; the
//      loader refuses an amplitude over half its period, which is where that
//      bound sits. Measured: LOD agreement 0.65 of a voxel against a limit
//      of 1.00.
//
//      THE CREST NOISE IS ONE-SIDED, and that is what keeps the ring CLOSED.
//      wall_apply lifts towards a crest solved to beat the highest ground
//      the ring crosses; noise that only adds leaves that minimum intact.
//      Two-sided noise reopens the failure a relative crest was measured
//      into at v23 -- 2759 places over 200 seeds where a player walks over
//      the top and down. Measured after: 0 gaps, and the crest clears the
//      ground beside it by 33.6 m at worst.
//
//      EVERY CALLER ASKS ONE FUNCTION where the ring is (wall_params and
//      wall_ring_radius), because wall_near is what keeps trees, rocks,
//      forage, the flat sites, layer 11's sites and the spawn off it: a ring
//      that wandered out from under its own exclusion would grow trees on
//      its face. solve_wall_crest marches the wandered ring too. The old
//      march happened to span a 60 m wander, but only by luck of two numbers
//      that are both data.
//
//      THE START IS PROJECTED OUT TO ITS OWN SHORE, inside the candidate
//      sweep and BEFORE the criteria are tested -- every criterion is a
//      distance measured on foot within reach_m, so projecting afterwards
//      would qualify a point on what is near somewhere the player never
//      stands. What stops the march is leaving the land or leaving the
//      landmass, NOT failing to be a good start: stopping on passes() read
//      as a projection while doing nothing, six of twelve seeds moving 0 m,
//      because one hill or stream on the radial ended it.
//
//      Measured over 60 seeds, the walk from the start to the ring: median
//      1061 m before, 1385 m after, of which the pocket is about 220 m and
//      the projection about 105. The complaint that started this was a
//      one-minute walk, and the median was never the problem -- the LOW TAIL
//      was, and the minimum went 280 m -> 291 m, which the pocket moves
//      hardly at all. Strict spawns 195/200 -> 193/200 (96.5%, bar 95%);
//      throughput 456 -> 461 ns/sample.
//  28: THE START IS KEPT CLEAR OF THE RING, by a criterion rather than by a
//      wider band. v27 moved the walk to the ring's MEDIAN (1061 -> 1385 m
//      over 60 seeds) and barely touched its TAIL (280 -> 291): `pocket` is
//      a share of land outside the ring, so it widens the band everywhere
//      and cannot promise anything about the seed that starts closest. The
//      floor has to be asked for, and `far_from_wall` asks for it.
//
//      IT IS THE FIRST "CLEAR OF" CHECK in a vocabulary of "near" ones, and
//      it reuses `within_m` as a MINIMUM on purpose: the relax ladder's
//      set_within then loosens it by lowering what it demands, exactly as
//      it loosens the others by raising theirs, and the ladder needs no
//      fourth verb. The loader REFUSES it without `min_m`, because the near
//      checks read 0 as "the spawn block's reach" and a minimum of the
//      reach is a criterion nothing could meet.
//
//      TESTED FIRST, before meets() takes its river lookup, which it needs
//      nothing from: one normalise and one fbm against a bin walk. It also
//      rejects hard, which is where a cheap test earns most -- throughput
//      came back DOWN to 456 ns/sample from v27's 460, because candidates
//      near the ring now fall out before anything dear is asked of them.
//
//      800 m is where it stops being free, and the sweep is what says so.
//      At 400, 600 and 800 the minimum walk over 100 seeds comes out at the
//      threshold itself (400, 605, 803) with the strict rate unmoved; at
//      1000 the minimum falls to 844, because the seeds that cannot meet it
//      strictly were already relaxing for RESOURCES and land where they
//      land. Measured over 200: 193 of 200 strict (96.5%, bar 95%), exactly
//      v27's rate, with 6 seeds on rung 1 and ONE dropping this check at
//      the last rung, and 0 past the ladder.
//  29: THE RING'S FACE IS 3D. From the outside the wall read as a smooth
//      unnatural slab, and the reason is structural rather than a want of
//      noise: wall_apply builds the ring out of a HEIGHTFIELD, which has ONE
//      sample per column, while the cliff IS a column up to 284 m tall. Every
//      feature the 2.5D ring can put on its own face it must put there once
//      for the whole height of it, so the face can carry nothing that varies
//      with ALTITUDE -- no bedding, no ledges, no overhangs -- and nothing
//      that does not run straight down the fall line. On top of that the
//      skirt is 22.5 m of run under up to 284 m of rise, so the face is a
//      CONE: developable, one normal, the same light on every part of it,
//      and shading is what the eye reads a cliff by.
//
//      THE NOISE ALREADY THERE CANNOT REACH IT, and that is worth keeping
//      because more of it is the obvious lever. A vertical lift of H moves a
//      surface at angle t perpendicular to itself by H * cos(t), and at this
//      gradient that is H / 12.6: v27's 22 m of crest noise is 1.8 m of
//      relief at the rim and tapers to nothing down the face -- which is
//      exactly the picture it made, a crenellated top over a dead flat wall.
//
//      So the face is CARVED OUT OF THE 3D DENSITY, where the noise may be a
//      function of y. terrain_height is split (terrain_height_nowall plus the
//      ring) and terrain_density subtracts wall_face_carve from layer 6's
//      output: ridged 3D noise with y sampled face_stretch times slower, for
//      the vertical fluting every weathered cliff reads by, plus a BEDDING
//      term whose sheets lie nearly normal to y -- the one thing a
//      heightfield cannot have at any price. terrain_height is untouched, so
//      placement, the rivers, the navmesh and the spawn see the ring they saw
//      at v28; what moves is what is MESHED, and only inside the band.
//
//      THE FIRST VERSION DISPLACED THE DISTANCE AT WHICH THE RING'S PROFILE
//      IS READ, AND THAT FOLDED THE FIELD. It looked like the cheap way: the
//      surface stays wall_lift's own output, so it is between the local
//      ground and the crest BY CONSTRUCTION, and no bound in the engine has
//      to learn anything. What it does not bound is the GRADIENT. The density
//      is d = h(x, y, z) - y, so dd/dy = slope * dcut/dy - 1, and `slope` on
//      this skirt is 12.6: bedding of 6 m over a 55 m vertical period makes
//      |dcut/dy| about 0.7, so |dh/dy| is about 9 -- the field stops falling
//      with height and climbs again above the surface. Rock over air over
//      rock, whose undersides are lit by nothing, which is how a player found
//      it: large dark mottled regions with hard sawtooth edges on the face at
//      dusk. I had proved the VALUE stayed between the ground and the crest
//      and never once checked the derivative. In daylight I had read the same
//      regions as ledge shadows in my own stills.
//
//      CARVING THE DENSITY IS THE SAME NOISE WITH A FACTOR OF 12.6 OF
//      HEADROOM. There the fold condition is |grad cut| < 1 rather than
//      slope * |dcut/dy| < 1, and the field's SIGN is never in doubt, so
//      where the carve does win it is an honest overhang and not an inverted
//      sheet. The loader refuses an amplitude over an eighth of its own
//      period, which is what keeps |grad cut| well under 1 on both terms.
//
//      AND THE CARVE IS BOUNDED SO IT CANNOT LEAVE DETACHED SHELLS, by
//      arithmetic rather than by sampling. With q = grad * cut the
//      perturbation is q * (1 - |d| / 2q), which is smaller than |d| itself
//      once |d| > 2q/3 -- so every zero of the carved field lies within 2q/3
//      of a zero of the old one, and there is one surface, not a cave system
//      hanging in the cliff.
//
//      A CUT, NEVER A BULGE, and both halves of that were measured. A ridged
//      field has a POSITIVE mean -- its ridges are its +1 and the deep cuts
//      are rare -- so a two-sided relief pushed the whole face OUT by about a
//      third of its amplitude, and wherever that reached the rim it stood
//      shelves of plateau over the cliff: grass, hanging halfway down a 284 m
//      face, which is what the first version drew. Cutting into the nominal
//      cone instead makes it the envelope, so no column is ever lifted higher
//      than the 2.5D ring would lift it and every bound in the engine stays
//      the crest.
//
//      THE PLATEAU IS PROTECTED BY A RIM BAND, not by hoping. The carve is
//      weighted by a smoothstep kFaceRim (4 m) either side of the rim, so the
//      255 m of dead level top is untouched: a band 2 * ((1 - taper) *
//      half_width - kFaceRim) = 247 m wide keeps the FULL crest at every
//      height, which is what keeps the ring CLOSED. It has to be arithmetic,
//      because validate's `wall closed` check samples terrain_height ON THE
//      CENTRE LINE and so cannot see the 3D face at all, and a notch through
//      the ring is the one thing the ring must never have.
//
//      AND THE CUT IS CAPPED BY THE LIFT IT HAS TO WORK WITH. Left alone, the
//      natural scale of this relief is the taper's RUN -- 22.5 m, not the
//      284 m of height it carries -- so 15 m of it cut slots clean through to
//      the meadow and the material was right to draw them green. A gully now
//      leaves face_keep of the distance to the foot, and wall_shape is linear
//      in d on the skirt, so it leaves exactly face_keep of the lift, at any
//      point of any seed's ring. The loader refuses keep <= taper.
//
//      face_keep IS 0.45 AND IT WAS SWEPT, not chosen. At 0.22 the gullies
//      ate far enough toward the foot to leave little shadowed hollows round
//      the base -- real geometry, correctly lit (the A/Bs cleared both the
//      heightfield GI and the near field, and cracks stayed 0), but they read
//      as flat black blobs with hard silhouettes. Dark pixels along the foot
//      of one view: 4089 at 0.22, 1331 at 0.45, 342 at 0.65 -- and the FACE's
//      own relief is indistinguishable between 0.22 and 0.45 and visibly
//      flatter at 0.65. 0.45 buys 3x the foot for nothing.
//
//      RADIAL METRES ARE THE HONEST UNIT on a near-vertical surface: that is
//      how far the face moves perpendicular to itself, which is what the
//      silhouette and the shading follow. The same relief written as a height
//      would be 12.6 times larger, so validate measures the face's LOD
//      agreement IN RADIUS -- march in along the radial at a fixed height,
//      find where the density changes sign, compare that radius at each voxel
//      against LOD 0's. 0.17 of a voxel against a limit of 1.00 over 4760
//      probes, where the height check reads 0.65 and cannot see this surface;
//      with the face off the same probe reads 0.11, which is what says it is
//      live.
//
//      Measured: 200 seeds PASS with the wall's closure, spawn, trees, rocks,
//      forage, sites and caves unmoved; cracks 0; flight holes 0 at every
//      LOD; CPU/GPU parity on the face 6.9 mm of density against a control of
//      7.1 mm at the same chunk with the face off -- the carve costs parity
//      nothing, where the height formulation cost 21 mm. Walking the shipping
//      world 7.53 ms against 7.52 with the face off, null because the start
//      is 1.4 km from the ring and the radial reject is a subtract and a
//      compare; flying over the ring, where it does run, median 3.73 against
//      3.74 ms for 0.2% more triangles. Throughput 462 ns/sample. The
//      volumetrics reading moves (subsurface cave air 0.01% -> 0.17%,
//      columns that overhang 2.4% -> 2.6%) and that IS the feature: it counts
//      air under the 2.5D height, and every gully the face cuts is exactly
//      that.
//
//      The hash moves because it samples terrain_density -- layer 6 at every
//      64th column, two depths each -- and about 67 of those samples land in
//      the ring's band. With face.relief_m and strata_m at 0 all eight golden
//      hashes come back to v28's exactly, which is what says the split of
//      terrain_height and the factoring of wall_apply into wall_lift moved
//      nothing on their own.
//
//      The ring also has its OWN ROCK now, which is presentation and is not
//      in this hash at all: see CLAUDE.md. It is one more materials row the
//      ENGINE reads out of archetypes.json's wall block, after the seabed's.
//  30: TALUS AT THE RING'S FOOT. v29 gave the ring a craggy 3D face and left
//      it meeting the grass along a clean line; every real cliff meets its
//      ground in a cone of its own debris. The apron is a HEIGHTFIELD term in
//      wall_apply, NOT a density carve, and that is the whole design: a pile
//      is SINGLE-VALUED, so putting it in the height hands it to physics, the
//      navmesh, real_ground, the terrain's own ground-versus-rock slope rule
//      and the residency band for nothing -- column_band samples
//      terrain_height, so the apron is already inside its margin where v29's
//      face had to be told. It is also the only part of the talus that
//      survives past the rocks' ~700 m streaming reach, and the ring is seen
//      from kilometres: the far forest shell's own argument, applied to
//      rubble.
//
//      THE JOIN IS A max(), and that is what makes it safe: continuous, it
//      cannot lower the ground, and it cannot open a notch in the ring. The
//      skirt climbs at crest / (taper * half_width), about 12.6 m per metre,
//      so it overtakes an 18 m apron within 1.4 m of half_width -- the break
//      of slope where the two cross IS the junction, with nothing having to
//      place it.
//
//      THE PROFILE IS CONCAVE, which is what a debris cone is: steepest at
//      the cliff, where the fall delivers material, easing to the toe, where
//      it has run out of energy. H(s) = rise * (curve * s^2 + (1 - curve) * s)
//      with s = 1 at the foot, so the gradients are DERIVED -- 0.71 at the
//      foot and 0.15 at the toe at 18 m over 42 m -- and the loader refuses a
//      foot gradient over kTalusMaxSlope, because the apron exists to be the
//      RAMP to the cliff foot and one the character cannot climb is a second
//      wall in front of the first.
//
//      EVERY OCTAVE OF AN fbm ADDS THE SAME GRADIENT, and that is what sized
//      the modulation. The cone is scaled by the FACE's own noise at the
//      column's ground height -- thick under a gully, thin under a buttress,
//      which is coalescing cones and is what makes the apron read as this
//      cliff's debris rather than a ring stuck round it. But in an fbm of
//      gain 0.5 and lacunarity 2 each octave halves its amplitude AND its
//      period, so each contributes equally to the slope, and the modulation
//      scales the cone's RUN, which moves the toe and swings the whole
//      profile. Measured, the apron's added gradient was a clean
//      0.71 + 1.42 * vary at the face's five octaves (0.85 / 0.99 / 1.14 /
//      1.42 at vary 0.1 / 0.2 / 0.3 / 0.5). Two octaves at twice the period
//      halve it to 0.71 + 0.71 * vary and take the apron's outward climb from
//      0.458 m to 0.000; vary 0.35 lands at 0.96 against the 1.00 limit, and
//      a cone 240 m across is the scale real debris cones coalesce at anyway.
//
//      AND THE CLIFF'S OWN DEBRIS IS NOT CARVED. Running v29's face cut down
//      through the apron undercut it -- a row of shadowed alcoves the length
//      of the junction, 28,129 dark pixels at the foot of one view against
//      8,178 with the face off. The cut now fades out at the highest the
//      apron can reach in that column and back in over kFaceFoot above it:
//      11,418. It uses the UNMODULATED maximum so it costs two compares
//      rather than a second fbm, and gating a little high only means the
//      lowest metres of a cliff above a small cone keep less relief, where
//      nothing can see past the rubble anyway.
//
//      THE RING'S CLAIM IS THE APRON'S LARGEST REACH, and that is a
//      correctness bound rather than a taste: wall_apply runs AFTER the site
//      stamps and the flat sites, so anything stamped under the apron has the
//      apron added on top of it. At half that width a site pad that had been
//      level to 0.000 m came out 2.938 m out of level and a sliver of new dry
//      land appeared outside every biome cell's reach.
//
//      THAT FORCED A STANDING GAP CLOSED. claimed_distance -- the predicate
//      nine callers go through -- tested a CIRCLE at the nominal radius while
//      wall_near has used the wandered one since v27, so the two disagreed by
//      up to 60 m in both directions. Widening a claim already that far out
//      cost the sites layer real candidate ground. It follows wall_ring_radius
//      now, with the cheap nominal circle still the reject, so the fbm is
//      never paid away from the ring.
//
//      The ground the apron does take is still real: drowned_temple places 3
//      or 4 sites out of ten surviving candidates and came up short on 3
//      seeds in 200. Its wetland threshold goes 0.30 -> 0.15, which widens
//      the pool it chooses from and leaves its count, its share on the home
//      landmass and its distance on foot unmoved (3.5 / 1.3 / 6.3 km).
//
//      THE BLOCKS ARE A ROCK KIND BOUND TO THE RING, exactly the shape
//      shrine_stone and tin_bed are bound to a site: same candidate grid,
//      same rock_id, exempt from the ring's own claim, and skipping the rock
//      patch noise, which exists to clump loose rock into fields and leave a
//      biome bare -- an apron is already clumped, by the cliff. Its density is
//      the ROW's rather than a per-biome one, because the ring crosses every
//      biome and rubble under a cliff does not care which; validate's rocks
//      check exempts such a kind from the grows-where-configured rule for the
//      same reason and asserts only that it grows. Size is graded from
//      wall_grade at the foot to 1 at the toe: big blocks roll further, which
//      is what sorts a real talus slope.
//
//      Measured: 200 seeds PASS with the ring's closure, spawn, trees,
//      forage, sites, caves and LOD agreement (0.65) unmoved; the new `wall
//      talus` check reads 22.9 m of apron at worst, no added gradient over
//      0.96 against a 1.00 limit, no outward climb, and LOD agreement on the
//      apron itself. 86 static rock bodies within the 40 m prop radius
//      against the terrain's own 133; the navmesh on the apron covers 96.8%
//      of walkable dry ground over 55 tiles with none failed, so the talus
//      does NOT wall the ring off from creatures; cracks 0; flight holes 0;
//      flying over the ring 3.75 ms against 3.76 with the apron off, and the
//      terrain's own triangles slightly FEWER with it (2.298 M against
//      2.307 M -- the apron smooths the foot); walking the apron 6.97 ms with
//      1,865 rocks resident; throughput 462 ns/sample.
//
//      A/B: validate --no-talus, BIOMES_L0="wall_talus=0". --walk-from x z
//      and --nav-from x z are new, because every other mode could be aimed
//      at a place and these two could not, so nothing away from the spawn
//      could be walked over or pathed on at all.
//
//  31  ADR-015 phase 6: THE ORACLE TABLET. A layer 11 kind, oracle_tablet,
//      ANCHORED to the spawn 12-80 m from it (as the satyr shrine is
//      180-1500 m), one a world, no stamp; and a rock kind, tablet_stone,
//      bound to it as shrine_stone is to a shrine, so it can be seen. Both
//      are appended LAST to their lists so no other kind's index, candidates
//      or ids move; what moves is the ground the tablet CLAIMS -- trees and
//      rocks keep off its 4 m -- which is why every golden seed hashes
//      differently.
//
//      ITS OWN spacing_m, 12 and not the table's 160: that spacing keeps
//      STAMPS from overlapping and a tablet has none, and at 160 a ruin
//      within 170 m of the spawn blocked every candidate it had -- twelve
//      seeds relaxed, some tablets 300 m out. Measured over 200 seeds: one
//      tablet a seed on every seed, none relaxed, every one on the spawn's
//      landmass; the anchored kinds inside their anchors on 396 of 400
//      (seed, kind) pairs; strict spawns 193/200 as before; throughput
//      455 ns/sample. validate's rocks check exempts a stone bound to an
//      ANCHORED site from grows-where-configured (the tablet stands where
//      the spawn is, which has always been meadows), as v30 exempted the
//      ring's talus, and its anchor report now names every anchored kind.
//  32  Layer 10 grows WOOD before the axe: two forage species appended
//      after the strawberry, so its index, candidates and ids are unmoved.
//      `sapling` (24 m cells, meadows, forest, wetland) is a small tree the
//      engine has the player STRIKE -- bare fists included -- for branches;
//      `fallen_branch` (16 m cells) lies on the ground and is picked with E,
//      and carries the first placement rule that wants something NEAR rather
//      than clear of it: near_trees_m, every branch within 7 m of a trunk
//      (still 1.4 m clear of it). Patches with no trunk in reach are
//      rejected before the rocks are gathered (FORAGE_NO_TREES). What every
//      golden seed hashes differently is the new plants themselves.
//  33  Layer 10 grows STONES: a fourth forage species appended after the
//      fallen branch, so every earlier species' index, candidates and ids
//      are unmoved. 18 m cells, 1-3 a patch, in meadows, forest, wetland,
//      highland and taiga; picked with E for the stone axe and the
//      campfire, and never come back (the engine's regrow_days 0). What
//      every golden seed hashes differently is the new stones themselves.
//  34  The DROWNED AQUEDUCTS are deep: layer 11's trench is cut 11 m under
//      the lowest ground of its footprint where it was 3, over a shoulder of
//      at least 8 m where it was 5, and layer 9's tin beds keep to its
//      floor (below_sea_m 9 where it was 0.3). Tin is gated by DEPTH now
//      (ADR-015 phase 7): the engine's dive is a free-diver's 1.2 m/s, so
//      the floor is ~20 s of a 25 s breath away there and back, and the
//      Satyr Lord's Gift (`dive`, 60 s) is what makes working it possible
//      -- where it had been a bare `needs` flag over water 3-4 m deep that
//      the base breath reached anyway. An aqueduct can lie well out in a
//      shallow lagoon, so tin also asks for standable ground (1 m of water
//      at most) within 12 m (RockKind::shore_within_m, sixteen fixed
//      bearings): the gate is vertical, never a long swim. And a trench's
//      FIRST vertex is now tested against claimed ground like the rest --
//      it never was, so a channel could start inside a flat site's
//      shoulder, which 3 m hid and 11 m did not (validate's flat sites,
//      2.53 rise over run). What every golden seed hashes differently is
//      the deeper channels; the tin beds are not in the hash's sample.
//  35  ADR-021 phase 1: the world turns OUTWARD again. Danger runs from
//      the centre, now normalised to the land radius (D = (r / r_land)^2 +
//      wobble); every biome row's danger_preferred, band and tier is
//      retuned into five rings (meadows alone in ring 1, forest and taiga
//      in 2, wetland and rift in 3, badlands, highland and ashlands in 4,
//      glacier and olympus in 5); olympus is a quota row again, no longer
//      placed at the centre, and layer 0's centre floor and dome are off.
//      The ring wall is switched off in the data (wall.enabled false), so
//      no radius is solved and nothing is claimed. The spawn sweeps outward
//      from the centre within spawn.band (0.25 of the land radius), and
//      far_from_wall left the criteria with the ring. Iron and coal leave
//      taiga, fulgurite and aether leave rift.
//  36  The v27 shore march is REMOVED, with its flag (shore_spawn): it
//      marched every spawn candidate out along its radial to its own
//      coast, which suited a rim start walking inward and pushed v35's
//      central start to the band's edge. The start is now the first
//      candidate the outward sweep finds that meets the criteria. The
//      spawn moves, and the satyr shrine and oracle tablet anchored to it.
//  37  Ring 1 was too big and ring 2 too far, in play: meadows 17% ->
//      12% of land, forest 12% -> 15% (danger_preferred 0.22 -> 0.18, so
//      it starts closer in), taiga 10% -> 12%.
//  38  ADR-021 phase 2: continents and a 12 km disc. The DISC grows to R
//      12 km while the LAND keeps a radius of its own (WorldParams::
//      land_radius, 10 km): layer 0's edge taper, r_land and the start's
//      band are shares of the land now, so the land, the rings and the start
//      keep their absolute size and the 2 km between them is sea, room for
//      phase 3's outer range. The land fraction is a share of the land's disc,
//      so 29.4% still means what it meant. More cells (the cell area is held),
//      and the river flood's grid is a 78.125 m CELL rather than 256 cells,
//      so rivers keep their catchment. And the regime takes a RADIAL BIAS
//      (decision 3): +1.5 std at the centre fading out by a twelfth of the
//      rings' area, -1.0 std from there to 0.40 and out, with the land offset
//      re-solved for the same mean (regime_bias_land). The start's landmass
//      goes from 22.5% of land to 30.7%, the outer rings break into smaller
//      islands. Two placement fixes the new world surfaced also move it:
//      real_ground refuses a surface that is not air 5 cm up and rock 5 cm
//      down (a stone stood 1.5 cm under a skin of rock on an overhang's lip),
//      and the drowned temple's max_slope is 0.30 (it came up short on 2
//      seeds of 200). validate --radius 10000 --no-regime-bias is v37's land,
//      rings and start; 5 of 8 golden seeds differ from v37 by those fixes.
//  39  (never merged: tag range-ring-last) ADR-021 phase 3 as a RING range
//      of mountains with walled passes. Played and dropped: it read as a
//      wall. The number is spent, since local saves were written under it.
//  40  ADR-021 decision 4, revised 2026-12-17: MOUNTAINS. Massifs scattered
//      by the seed (archetypes.json `mountains`), lifting land only -- each a
//      warped, elongated, lopsided footprint, a rounded summit over concave
//      flanks, spur ridges with valleys between them, crags, and satellites
//      beside some -- added to layer 4's ground before the drainage, so the
//      rivers cut their gullies. About 15 a world, more and taller outward,
//      at least 3 of 305 m or more in the outermost ring (the potential
//      final-battle summits, one true by a hash). Glacier is the MOUNTAIN ROW,
//      placed by geometry on every cell whose lift clears a 50 m snowline,
//      with conifers, forage and mouflon; olympus is RESERVED (no place in
//      the generated world until the final boss transforms a mountain). The
//      other eight rows are rescaled to share all the quota land.
//  41  ADR-021 phase 6a: the rings' CONTENT, before their look. A biome's
//      trees block takes a per-species `scale` on the height band (layer 8,
//      blended by each biome's share of the species picked): forest's oaks
//      x1.45 (ancient), taiga's spruce and fir x1.3. Meadows: oak 3 -> 1 and
//      birch 2 -> 3 (open birch groves), flats 0.5 -> 0.65, caves 1 -> 0.3 a
//      km2. Wetland: snags planted (1.5), mist x1.5 (engine only), tin and
//      the drowned AQUEDUCTS move out to rift (the karst; the aqueduct's
//      max_slope 0.22 -> 0.50, since rift is steep), the drowned temples
//      stay. Forest's overhang is NOT raised: placed caves charge
//      overhang_strength x overhang_scale against their rock cover, so 0.15
//      already took forest's guaranteed 2 caves a km2 to 1.72 (floor 1.8).
//  42  ADR-021 phase 6b: four species APPENDED to layer 8 (so every older
//      id holds): apple (meadows, beside the birch), cypress and olive (rift,
//      which had no trees: density 0.22, cover 0.45) and grey_willow
//      (wetland's dead grey willow; snag 1.5 -> 0.5 beside it). A species
//      added to the list moves every biome's species pick where it is
//      planted, and the pick feeds the hash.
//  43  ADR-021 phase 6c: three sites and their stones, APPENDED (older
//      site kinds and rock kinds keep their indices): a barrow in forest (a
//      new `mound` stamp, the bowl turned over), a sunken stone circle in
//      wetland, and a classical karst ruin in rift (a pad). A rock kind may
//      keep to a RING round its site's middle (site_ring_m): the barrow's
//      kerb, the circle, the colonnade.
//  44  Layer 6's overhang FADES OUT over a stamped site's footprint and
//      shoulder (field.h site_overhang_keep, CPU and GPU), so a stamped floor
//      is the real floor: a pad level to 0.000 m in the heightfield carried up
//      to 25 m of 3D relief since layer 11 shipped, the karst ruin's pad 7 m
//      of rock and the aqueduct's trench was filled back in. `site_flatten=0`
//      / validate --no-site-flatten is v43's ground.
//  45  The same fade over layer 5b's FLAT sites, pad and shoulder (v44 did
//      layer 11's sites only), gated on the same `site_flatten` A/B.
//  46  ADR-021 phase 6d: karst TERRACES in rift's height profile (a
//      biome's `terrace`: step_m 16, riser 0.3, fine 0.1; field.h
//      layer4_terrace, cut from the biome's coarse octaves before the blend,
//      the risers kept sharp until a step is a voxel tall -- widening them
//      sooner failed LOD agreement), rift's overhang 0.70 -> 0.25 and its
//      detail_fine 1.2 -> 0.6 so the steps read.
//  47  ADR-021 phase 6e: STRATA (one field, archetypes.json `strata`, a
//      biome's strata_m; highland 1.4 m with its overhang 0.35 -> 0.20 so the
//      beds read) -- the ring face's bedding term as a cut at the surface --
//      and the badlands' wind-carved ARCH, a layer 11 site whose stamp is 3D
//      only: a rib of rock over a one-segment polyline, unioned into the
//      density on the CPU and the GPU.
//  48  Layer 5's channels are DRY VALLEYS (rivers shelved, ADR-021 decision
//      7), so trees, rocks and forage no longer keep clear of them as water:
//      every valley had been a ~70 m bare strip. The engine follows (the
//      grass bake, the forest map, and the map, which painted them blue).
//      Nor do cave mouths, flat sites, layer 11's sites or the spawn keep
//      clear of one; the spawn's criteria are near_shore (flint) and copper,
//      near_shore_or_river and near_river (clay, a waterwheel) retired.
//  49  Layer 4's ROUGHNESS mask (field.h layer4_roughness, detail.rough_period
//      220 m): one slow shared field pushed to its ends, each biome scaling
//      its detail_fine between its own `rough` lo and hi (meadows 0.35-2.8,
//      forest 0.4-2.4, wetland and taiga 0.5-2.0), so a biome has smooth
//      lawns and broken hummocky ground; and the fine band's fourth octave,
//      2 m, four voxels at LOD 0. `roughness=0` / validate --no-roughness.
//  50  ADR-022 phase 2: the HERMIT'S HUT, a layer 11 site (appended last):
//      one a world in forest, anchored to the spawn 1000-4000 m out on ANY
//      landmass (a new anchor option, `landmass: any`), its pad levelled for
//      the hut the engine builds on it. Its pad and its claim move trees,
//      rocks and forage off it, so the hashes move.
//  51  A more ARCHIPELAGIC layer 0, after ADR-022 was played ("too
//      landmassy"): the centre's regime bias 1.5 -> 0.3 and the fine noise
//      given back over the centre (regime_fine_centre 0.4), so the start's
//      land breaks into islands with narrow channels; a land offset coming in
//      from t 0.1 to outer_t and gone by rim_t (sea_bias -0.06), so the seas
//      widen through the middle rings and the boss ring keeps its land; land
//      re-solved to 27% (was 29.4%). 48.7 landmasses a seed (38.9), the
//      start's holding 20% of land (28%). And the hermit's hut 600-3000 m out
//      (was 1000-4000), still in forest.
//  52  POCKETS AND BANDS of the next rings in the start's own ring ("too
//      predominantly meadows"): 63-86% of the land within 2 km of the start
//      was the calmest biome, and the nearest third-ring ground a median
//      2.7 km off. The danger field gets more wobble and winding bands over
//      the centre alone (field.h layer1_centre: boost 0.30, band 0.30, gone
//      by the middle rings), and the quotas move: meadows 0.14 -> 0.11, taiga
//      0.14 -> 0.11 (a sixth of its land was placed out of its band, at the
//      rim), the six to wetland, rift, highland, badlands and ashlands. The
//      world before it is danger_centre_boost=0,danger_band=0 with the old
//      quotas.
//  53  ADR-028, the smith's quest: three SMITH'S CAMPS a world in forest near
//      the start (a new layer 11 kind, appended last, all three taken by the
//      anchor's rule: anchor.all, apart_m), a 20 m pad each; and the hermit's
//      hut out of the forest into the meadow at its edge (a new site need,
//      `beside`).
//  54  The start is 200-700 m from the DARK FOREST (a new spawn check,
//      near_biome: a biome's ground on a straight walk over land, none of it
//      nearer than min_m). A played seed started on an all-meadow lobe 2.4 km
//      on foot from any forest, 8% of seeds had none within a kilometre, and
//      38% had it within 200 m. The anchored sites move with the start, so
//      the hashes do; no layer above it changed.
static const int kGeneratorVersion = 54;

}  // namespace worldgen

#endif  // WORLDGEN_GENERATOR_VERSION_H
