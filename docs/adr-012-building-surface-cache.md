# ADR-012: The light on a building lives ON the building

Status: **DECIDED, nothing built**, 2026-12-03. Supersedes ADR-010 and
ADR-011 for buildings; both are marked superseded and keep their findings,
which are the reason this document can be short.

Read ADR-011's "A sealed room at a ROOM's scale", "The seam was a BIN
LYING ABOUT ITS MEAN" and "The 2 m level gets the visibility term, because
the box WALKS" first. Every number below comes from there. The code those
sections describe is deleted; the tag `indoor-probe-last` has it.

## Context

### One fault, five times

ADR-009 phase 3, ADR-010 and ADR-011 are three attempts at the same
question -- what lights the inside of something the player built -- and all
three failed the same way:

| attempt | the lattice | what it could not express |
| --- | --- | --- |
| ADR-009 phase 3, first | 1 m occupancy, geometry quantised | a doorway: 1 m sealed, 2 m fully open, a 72x step with no falloff |
| ADR-009 phase 3, second | 1 m scalar volume, the RESULT quantised | one number a room, so a wall's two faces were lit alike |
| ADR-010 | 1 m + 0.5 m, with a direction | a wall 0.12 m thick inside a 0.5 m cell |
| ADR-011 | 2 m probes + a 0.5 m cascade | the same, plus a box centred on the camera |
| ADR-011, after four rounds of mitigation | as above, with DDGI visibility | the same hall at 9.8x and 72.5x depending where you stand |

**A wall is 0.12 m.** Every lattice tried has been four to sixteen times
coarser than the thing it is meant to be occluded by, and every artefact
followed from that: a bracket that straddles a wall, a depth bin that
straddles a discontinuity, a visibility mask quantised to 1 m voxels, a
probe escaped out of a wall to the wrong side of it, a camera-centred box
whose edge walks through a room. The mitigations are textbook and they all
work -- Chebyshev visibility, filtered depth maps, conservative moments, a
normal bias -- and each one bought a factor and surfaced the next.

**The ratios were never the complaint.** A sealed hut reached 145x darker
than the same scene with the lighting not told, which is a good number. A
player's verdict on the same build was "far far far from what we need",
and they were right, because what you see is not the ratio: it is a seam
that stays bright, a pattern on a ceiling, and a large area that changes
brightness as you walk. Those are lattice artefacts, not energy errors, and
no amount of energy accuracy removes them.

### What the project actually needs

Stated by the user, and it rules several things out at once:

1. Pieces are **freely rotated** -- circular rooms are built from walls at
   arbitrary yaw. Nothing may assume a world grid, or any grid.
2. A build is **a few hundred to 10,000 instanced pieces**, more for large
   ones. An O(n)-per-ray loop over the pieces is finished; today's costs
   1.1 ms a frame at 204 pieces.
3. A **separate** lighting system for buildings is welcome. It does not
   have to be cohesive with the near field in any algorithmic sense -- only
   to look right beside it.

(3) is what makes this ADR possible. ADR-011's premise was "one probe
system", and it was a good instinct for code that has to be maintained;
it was the wrong direction for buildings, which have structure the terrain
does not and which was thrown away by sampling them on a grid.

## Decision

**Store a building's light on the building's own surfaces, not in a volume
round them.** A small texel grid per piece face, in the piece's own UV
space -- a lightmap, kept live.

### 1. Why this removes the artefact class rather than mitigating it

- **There is no interpolation across a wall, ever.** A texel on the inside
  face gathers over its own hemisphere and belongs to that face. The
  bracket that straddles a wall does not exist, so neither do leak,
  Chebyshev, depth moments, bin contamination or escape.
- **There is no camera-centred anything.** The cache is anchored to world
  surfaces, so walking cannot change what a wall reads. That was the
  player's actual complaint.
- **There is no volumetric lattice to alias**, so no sawtooth, no stars,
  no blocky patches at a probe pitch.
- **Rotation is free**: texels are in piece space (constraint 1).
- **It scales the right way** (constraint 2): light on surfaces is 2D. A
  2 x 2 m face at 25 cm is 8 x 8 = 64 texels, about 1.5 KB a piece and
  ~15 MB at 10,000 -- against the hundreds of megabytes a volume fine
  enough to resolve 0.12 m would need over the same space.

### 2. It only has to carry LOW-FREQUENCY light, and that is the reason it can work

Sun through a doorway -- the door-shaped patch on the floor, the thing a
player reads first -- is the **shadow cascades'** job and already works.
This cache owes the sky and the bounce, which are smooth. Texel-level
blockiness is therefore survivable in a way it would not be if this had to
carry direct light.

### 3. What traces the rays: analytic first, a TLAS second

Phase 1 fills the cache with the box tracing that exists. At a few hundred
pieces the O(n) loop is survivable, and the only question worth money is
**does a surface cache look right**. If it does not, no acceleration
structure saves it.

Phase 2 replaces the tracer with a DXR TLAS: 12 static BLAS, one instance
per piece, refit on placement. This is where constraint 2 is paid for, and
it is a performance change with no picture risk.

**Tracing a probe lattice's rays with DXR fixes nothing**, and this is the
single most expensive misunderstanding available here. The leak was never
in how a probe's rays were cast; it was in how a shaded point interpolates
between probes. RT pays only because it lets the lattice go.

### 4. The near field keeps the terrain and is not touched

It is good at what it was built for -- the natural sealed chamber reads
0.00101 nits, a dug tunnel 20 m in EV100 7.01, both unchanged by the
removal. Pieces are out of it: out of the occupancy, out of the scatter,
out of the sky-access flood, out of its rays. A surface reads whichever
system owns it. The two need only share the sun and sky so they agree in
tone.

### 5. The occluder tag survives and finds its job

ADR-011 phase 0 derived `occludes` per piece row and nothing read it. With
a TLAS everything in the structure occludes exactly, so the tag stops
being about size and becomes **what gets a cache** (a lit surface) against
**what merely occludes** -- which is the "macro occluder" distinction the
user asked for. `occludes_light` stays what a window will be.

## Phases

| # | what | the guard |
| --- | --- | --- |
| 0 | Room-free: a cache allocated per piece face, filled with a constant, drawn. Proves the plumbing and the atlas. | `--build-test`: every piece drawn with its cache, no change to the picture at a flat value. |
| 1 | Fill it from the existing analytic box tracing, amortised over frames. **The decision point.** | `--leak-test`'s three building verdicts, which are RED today: the hut, the hall from one end, the hall with a storey on it, at the 40x bar. And `--shake` on a built scene, for the update schedule's noise. |
| 2 | Swap the tracer for a DXR TLAS. | The same verdicts unmoved, and a 10,000-piece build at frame cost. |
| 3 | Emissive pieces back: a lamp is a surface that adds radiance. | `--leak-test`'s lamp rows -- 0 lux two metres outside its wall, and the room at 23:00 against the same with its light not told. |
| 4 | Windows: `occludes_light` on a row, a pane that passes most of the light. | A room with a window is between a sealed one and a doorway. |

## Risks

- **The update schedule is the real unknown.** How fresh a texel has to be,
  and what it costs to keep it there, is not predictable from here. It is
  the first thing phase 1 measures, before anything else is tuned.
- **Lag when the world changes.** A wall going up, a lamp lit, a door
  opened: the cache has to notice. The near field's dirty-box machinery
  (`build_world_changed`) already does this for four other consumers and
  is the model.
- **Atlas allocation** for 10,000 pieces of varying size. Routine, fiddly,
  and a source of bugs that look like lighting bugs.
- **Texel blockiness** at face edges and on small pieces.
- **Weeks, not days.** Said here so it is not discovered at week three.

## Alternatives considered

- **Keep going with the probe lattice.** Rejected on four rounds of
  evidence in one day: each mitigation bought a factor and surfaced the
  next artefact, and the remaining one is a 7x discrepancy within a single
  room depending where the camera stands.
- **A finer volume -- 0.25 m, or probes inside build cells.** This is the
  2026-11-30 failure with a smaller number, and the lattice was never the
  proximate problem; being coarser than the geometry was. At 0.12 m walls
  it would have to go finer still, and the memory is cubic.
- **Analytic rooms: flood-fill enclosed space, treat openings as
  rectangles, evaluate the solid angle in closed form.** Genuinely
  attractive -- exact, smooth, nearly free -- and **withdrawn on
  constraint 1**: opening detection on a circular room built from freely
  rotated walls is not a rectangle problem.
- **DXR under the existing probe lattice.** Rejected: see decision 3.
- **No indoor GI at all**, Valheim's answer: interiors dark until lit. Not
  chosen, but it remains the fallback, it ships today, and with the
  exposure hold already in place it reads acceptably. If phase 1 says a
  surface cache does not look right, this is where to stop.

## Open questions

1. **Texel density**, and whether it is per piece kind or derived from the
   face's area. 25 cm is a guess made to size the memory, not a decision.
2. **What a piece's albedo is.** Inherited unanswered from ADR-010 and
   ADR-011: `grain_look`'s mean until pieces have materials (ADR-009
   decision 11b).
3. **Whether the cache also serves the AIR in a room.** The mist and haze
   need a scalar at the eye, which `BuildField::camera_enclosure` still
   provides on the CPU. A surface cache does not obviously answer it.
4. **Whether furniture gets a cache or only occludes**, which is decision
   5's tag in practice and wants a real chair to decide.
