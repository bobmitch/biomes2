# ADR-029: Strand hair

Status: phase 1 built (2026-12-24), not yet played. Section "What was built" at
the end has the measurements.

Hair as individual strands, simulated, for the player and for the creatures that
are worth it (bosses, people met face to face). Everything else keeps its simple
shader.

## What the shipped systems do

Read in full: EA's article on Dragon Age: The Veilguard, Microsoft's interview
with its technical director, Tafuri's "Strand-based Hair Rendering in Frostbite"
(SIGGRAPH 2019, slides and notes), Kulikov's "Strand-based hair and fur in Indiana
Jones and the Great Circle" (SIGGRAPH 2025, slides and notes), the README and
constants of Scthe's frostbitten-hair-webgpu (an open re-implementation of the
Frostbite rasteriser), and Lipp et al., "Deferred Software Rasterization for
Efficient Real-time Hair Rendering" (2026; HTML, the later sections by summary).
Not read: Taillandier and Valdes' 2020 talk "Every Strand Counts" (video only),
which the others cite for the Frostbite rasteriser.

| | Veilguard (Frostbite) | Indiana Jones (MOTOR) |
| --- | --- | --- |
| Strands | up to 50,000 a character, points a strand up to 255 | capped at 65k (32k low spec) |
| Raster | compute, "each strand individually" | compute, a lane a segment, trapezoids, InterlockedMin |
| Visibility | not published | 3 ordered layers + additive coverage, 32 bits: 22 segment, 10 depth |
| Self shadow | hero shadow maps per light, fitted to the hair, decimated | visibility baked per vertex, L1 SH |
| Shading | Marschner + dual scattering, 4-layer deep opacity maps (2019) | Marschner per vertex, strand space |
| Blending | alpha split round the transparents: hair's transparent depth first, transparents behind, hair, transparents in front by stencil | a sorted quad a groom among the transparents |
| Simulation | GPU, ~2 ms, spikes to 5; grid for friction and volume | PBD (Mueller 2012), every strand, head SDF, no body collision |
| Cost | 3 ms at 60 fps on consoles for eight grooms | 1.6-2.4 ms all in |
| Memory | 128 MB + 300-600 scalable | 131 MB + 10-30 an asset |
| Fallback | card hair on low settings | none |

What each of them says went wrong is worth more than the table:

- **Hardware raster is the wrong tool**: segments are thinner than a pixel, and
  MSAA only multiplies the overdraw (Frostbite 2019, both later engines).
- **Everything needs an upper bound** (IJGC's own conclusion): strands,
  segments, pixels. Close-ups were assumed rare by both and were not.
- **Writing the layers is the cost**, not the maths. Culling against the last
  layer first saved up to half.
- **Simulating 1 strand in 10 and interpolating** was worth 5x (Frostbite 2019).
  IJGC simulates everything and says dynamic hair is what still does not fit.
- **Self shadow is the look.** R and TT are bright from most directions; without
  self shadow the hair glows. Deep opacity maps cost a raster per light.
  A marched density volume serves every light, but it is soft, and at too low a
  resolution strands shadow themselves. IJGC baked instead, and accepted that it
  breaks in strong wind and for long hair.
- **Hair against transparents** has no free answer.

## Decisions

1. **Compute raster into a layered visibility buffer**, IJGC's: 32 bits a
   fragment (10 depth, normalised over the groom's own bounds; 22 segment), four
   ordered layers by InterlockedMin, and a sum of coverage. FXC and Shader Model
   5.1, as everything else here: no wave operations, no 64-bit atomics needed.
   Coverage is analytic (a box filter across the strand), so there is no MSAA and
   TAA has nothing to rescue. The hidden rest of a pixel's hair is reconstructed
   from the layers seen, weighted to the deepest. Total coverage is
   1 - exp(-sum): strands land at random, so their gaps are Poisson. (IJGC fit a
   polynomial to a simulation of the same thing.)
2. **Guides are simulated, strands are interpolated.** ~1,000 guides of 16
   points; each drawn strand follows the three guides whose REST SHAPE is nearest
   its own (not whose roots are: across a parting, the nearest root belongs to
   hair going the other way), carrying its own offset turned with the guide.
3. **The solver is position based, in the head's own translating frame.** Points
   are relative to the head, and the head's acceleration arrives as a force and
   its velocity as wind. That is exact (Galileo), nothing is ever dragged 13 cm in
   a frame at a sprint, and world coordinates kilometres from the origin never
   reach a float. Rotation is real: the roots turn and the hair is left behind.
   Per substep: gravity, drag against the LOCAL air, friction towards the
   neighbours' velocity (a grid), then a sweep root to tip of shape (global, fading
   to the tip), bend (the segment's rest direction carried down the strand's own
   frame), length (follow-the-leader with Mueller's velocity correction) and
   collision with a baked head SDF and, for the rest, the body's own skin: points of
   it posed each frame and flooded into a 64^3 field (`cs_body_*`). Hand-placed
   capsules came first, and left a quarter of a swimmer's hair inside them.
4. **One density volume, 64^3 round the groom, for everything that asks how much
   hair is in the way**: sun, local lights, sky. It improves on IJGC's bake exactly
   where that breaks: this hair is long enough to move, and a torch moves. In the
   units the scattering wants -- strands crossed per metre -- and corrected for
   LOD, so decimated hair is not paler hair. The skull is solid in it.
5. **Marschner (R, TT, TRT) with Frostbite's approximations, and dual scattering
   from the strand's OWN averages.** Tafuri's: attenuation at h = 0 for TT and
   h = sqrt(3)/2 for TRT. The forward and backward averages dual scattering needs
   are integrated on the CPU from those same lobes when a groom's colour is set,
   so a new colour needs no tuning. The colour authored is the hair's, as seen;
   absorption is derived from it (Chiang 2016).
6. **Shaded per strand point, and only the points a pixel saw.** The raster marks
   them. The key light reads the cascades from where the ray LEAVES the groom, so
   the hair's own casters do not shadow it twice.
7. **Composited after the lit scene and after the sea**, as a premultiplied
   layer that writes depth and motion where it is mostly there. In the G-buffer it
   would be one more surface with one depth, and the haze, the AO and the sea would
   each treat a wisp over the horizon as either all hair or all sky. Hair under
   the water goes in BEFORE the sea, so it is seen through it.
8. **LOD is a prefix.** Strands are stored in random order: fewer are drawn, each
   wider by what is missing. Bounded three ways: strands a groom, segments a pixel
   of the groom, pixels in all.
9. **Grooms are DATA, grown at startup** (`game/data/hair.json`,
   `engine/hair/groom.cpp`), not files made in a tool. A region on the skin, a
   parting, a comb direction, lengths, layers, clumps, waves; strands are grown
   from the skin of the model they are for, round its own SDF. A new style is a
   row, F12 re-grows it, and it works on a procedural goat as on a packed man. An
   artist's curves would come in as a second source of the same strands; a
   grooming tool is not needed until someone wants a braid.
10. **Weather is not a special case.** Wind is the gust field the grass bends in,
    less what a building or a cave keeps out; the mass of the hair shelters its own
    inside. Rain and water make it WET: heavier, less moved by air, gathered into
    strings, darker and shinier, and it dries.
11. **The kit's sculpted hair is the fallback**: a graphics option, a body beyond
    the budget, or a machine where the shaders fail.

## Not decided here

Braids and tied hair (attachments between strands); anything that keeps hair's
VOLUME apart (Frostbite's grid pressure: here the shape constraint does it, and
only friction is felt between neighbours); a hat; streaming.

## What was built (2026-12-24)

Everything above, in `engine/hair/` and `engine/render/shaders/hair_*`. Five
grooms: the player's medium waves (48,000 strands) and the female pack's long ones,
the Satyr Lord's mane and beard, the stranger's grey ones, and a goat's beard and
crest, which proves the `band` region on a body built from numbers. Grown in
70-180 ms each at startup; 114 MB in all.

**Cost at 3840 x 2160 on an RX 7900 XT** (`--hair-test cost`), the passes
serialised, one head:

| | guides | strands, density | raster | shading | resolve | GPU frame, on / off |
| --- | --- | --- | --- | --- | --- | --- |
| in play, 4.5 m | 0.17 | 0.04 | 0.05 | 0.03 | 0.02 | 11.35 / 11.15 ms |
| 0.75 m, a head filling the height | 0.16 | 0.07 | 2.20 | 0.21 | 0.13 | 13.90 / 11.45 ms |

Several heads close up at once have not been timed.

**What it taught:**

- **Follow-the-leader without Mueller's velocity correction never comes to
  rest.** A length kept by moving only the outer point makes that point massless
  and its parent never feels the pull: a chain of whips. A still head in a calm
  moved its hair 30 mm rms in half a second. With the reaction given back to the
  parent's speed: 0.002 mm. It looked fine in a still.
- **A step of no time is not a step.** The first frame of a groom put on while the
  clock stood divided by zero, and the hair was NaN from then on -- drawn as a
  white stubble, since roots are placed and not simulated.
- **A parting stops at the crown.** Combed apart all the way down, hair bares the
  nape. And neighbouring locks must wave nearly in step, or the highlight breaks
  into a hide's spots.
- **A highlight with no spread between strands is a sheet.** Straight hair with
  the sun behind the eye lit whole; a few degrees of tilt to each strand's own
  makes it glints.
- **Hair lying on skin must not coast.** Pushed clear of a shoulder, a point kept
  the push as speed and twitched there for good. The damping meant for it asked
  whether the point was touching AFTER it had been pushed clear.
- **A wave belongs to a lock, not a strand** (`long_loose`, the player's second
  style): moved by each strand's own length, neighbours crossed one another.
- **Under water, letting go of the style was the change that mattered**, not less
  gravity; and with it gone the chain folded at the joints, so a joint has a tightest
  turn, and a strand follows one guide instead of being strung between three. And in
  water a strand's speed is the water's alone. Taken from where the constraints left
  it, as in air, the hair writhed at 16 cm/s in water that stood dead still -- which
  looked like eddies until calming the eddies changed nothing. Now 0.4 against 5.
- **Drawn after the composite, hair must bring its own air.** It takes the haze,
  the height fog and the mist from the composite's own functions
  (`post_constants.hlsli`, `haze.hlsli`), or a distant head stands out of the mist.
- **Hair went flat out of the sun because the sky was not hair light** (2026-12-26).
  The ambient ignored the strand's direction, so with no sun nothing did not. Two
  cures were put side by side under cloud, in shade and at dusk. A HERO LIGHT from
  the sun or moon, never shadowed: a white patch on the fringe at dusk, from the
  moon's side while the glow was opposite. The SKY AS A SOFT SOURCE, a share of the
  light that arrives put through the fibre from where most of it comes: the waves
  read all round the head, a cave stays dark, and nothing jumps when the moon takes
  over. It shipped (`Settings::sheen`). Straight overhead it left the lengths dark;
  leaning to the side the hair faces brought them in, along a ray already marched.
  The strength, 1 on top of the ambient (1.5 was tried first), is by eye.
- **"Hair takes no light from a torch"** (2026-12-26) was reported and not reproduced
  by night: at 4K with FSR, clothed, and in the window's own loop, a torch and a
  campfire lit it. By day and at dusk it was so. Flames are drawn up to the eye
  (`fire_gain`), what they cast is not, and hair sends back a tenth of what skin does.
  So on hair a flame's light is raised too, by that gain to the power 0.7: a warm lock
  by the torch at dusk, an ember's edge at noon, nothing changed at night.
