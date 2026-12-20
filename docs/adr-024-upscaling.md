# ADR-024: Motion vectors, and an upscaler (AMD FSR through the FFX API)

Status: **phases 1-4 built** (2026-12-19): every scene surface writes
motion vectors, the scene renders at a render size of its own, AMD FSR (3.1.6
on this machine) can stand in for TAA and the resample, and FSR is given its
reactive and transparency masks. **Played the same day (FSR, 67%): "looks
great".**

**Decided after playing (2026-12-19): FSR 3.1.6 stays.** FSR 4.1 (which needs
the Agility SDK on this machine, phase 3's notes) and the other major
upscalers (DLSS, XeSS) are left until a release or early access, when the
set a player's hardware needs is worth the work. Nothing in phases 1-4 is
FSR-specific except `fsr.{h,cpp}`: the motion field, the render size and
the masks are what any of them consume. Asked for by Mitch, to make FSR 3.1.6 an
option; the SDK turned out to offer FSR 4.1 on this machine's card as well.

**Read before changing it**: CLAUDE.md's "The frame: HDR targets and the post
chain", "Motion vectors (ADR-024)", "Trees", "Ground cover"; scene_targets.h;
shaders/motion.hlsli.

## Context

Everything renders at one resolution (`Renderer::width_` / `height_`, about
70 dispatch sites), and TAA reprojected every pixel by DEPTH and the camera's
motion alone. So anything that moves on its own -- a character the camera
follows, a tree in the wind, a sheep, loot in flight -- was reprojected as if
it stood still (docs/gaps.md: "TAA has no motion vectors"), and no temporal
upscaler could be fed: every one of them needs a motion vector per pixel.

The user plays at 3840 x 2160 on an RX 7900 XT (RDNA3), GPU-bound at 9-19 ms
a frame. Rendering at 1440p internally and upscaling is the largest frame-time
lever left.

### What the SDK is

AMD's **FSR SDK 2.4.0** (GitHub, `GPUOpen-LibrariesAndSDKs/FidelityFX-SDK`,
tag v2.4.0, 2026-10-28). Since SDK 2.0 the effects are AMD-SIGNED DLLs behind
one small API, the FFX API: an application links the loader
(`amd_fidelityfx_loader_dx12.dll`, 37 KB, and its `.lib`), which finds the
upscaler (`amd_fidelityfx_upscaler_dx12.dll`, 55 MB) by name. The upscaler DLL
holds **FSR 4.1.2 (machine learning), FSR 3.1.6 and FSR 2.3.4**, and picks the
best the GPU supports. **SDK 2.3.0 added FSR 4.1 on RX 7000 (RDNA3)**, so this
machine should get FSR 4.1, with 3.1.6 as the fallback. All three take the
same inputs through the same calls.

Licence (`third_party/ffx/license.md`): redistribution in binary form, no
reverse engineering, and the notice must ship with the game.

## Decisions

1. **The SDK is FETCHED, never committed** (`tools/fsr/fetch_fsr.py` into
   `third_party/ffx/`, ignored), as the scans and the character kit are. Every
   file is pinned to its GIT BLOB HASH at the tag, which is what GitHub's tree
   records -- checked against the release itself, not a hash anyone typed --
   and the script reports AMD's Authenticode signature on the DLLs. Without
   them the engine runs its own TAA.
2. **Motion vectors are a fourth scene target**, R16G16_FLOAT, in uv, THIS
   frame's position minus LAST frame's, jitter excluded (`scene_targets.h`).
   Every scene pipeline declares the same four (`scene_targets::declare`), so
   a pipeline can never declare a different list from the one the frame binds.
3. **A static surface writes nothing of its own.** `scene_out` writes
   `kMotionStatic` (16384, exact in half float), "only the camera moved
   here", and the post chain's `cs_motion` fills it in by depth -- the same
   reprojection TAA always did, now in one place. Terrain, rocks, built
   pieces, mushrooms and splats change nothing in their shaders.
4. **A surface that moves gives its vertex shader where the vertex IS and
   where it WAS** (`motion.hlsli`), both as positions RELATIVE TO THIS
   FRAME'S CAMERA, through two matrices composed in double on the CPU
   (`l_mv_now`, `l_mv_prev` in ShadowConstants). A vertex that did not move
   goes through both with the same small numbers, so only the camera's own
   motion is left -- kilometres from the origin as at it. The two clip
   positions are interpolated and divided per pixel.
5. **One function works out a mover's displacement for both frames** --
   `tree_vertex_offset`, `blade_tip` / `blade_point`, `wind_at_t`, the
   forage bend -- called with this frame's clock and wind, then last frame's.
   Two copies could disagree about anything; one can only disagree about the
   wind.
6. **Where the "last frame" lives**, per kind of mover:
   - the wind and the clock: last frame's, handed over each frame
     (`prev_wind_v`, `prev_wind_drift`, `prev_time` in the tree and foliage
     frames; `Renderer::update_weather` copies them before overwriting);
   - skinned bodies: last frame's bones in the second half of each body's
     block (`CharacterRenderer::kBlockRecords`), found by a stable id (a
     creature's serial; a ragdoll's creature with the top bit; the guide's
     own). A body that jumped more than 4 m takes this frame's;
   - felled trees, stumps, pieces and debris: remembered by tree id, kind and
     band at each rebuild of the instance list, which is rebuilt once more
     after anything moved so a log at rest stops moving;
   - drops, gore chunks, forage plants: by their id, each frame;
   - a raft's parts: by their place in the extras list;
   - particles and pollen: back along their own velocity by the frame's step.
7. **The sea writes static motion over what it covers** (a second target on
   its pipeline): its surface is reprojected by the depth it wrote, and a
   swimmer under it no longer shows its motion through the water. The wave
   motion itself is not written; an upscaler will be told about the sea by a
   reactive mask (phase 4).
8. **TAA reads the field DILATED**: the motion of the nearest surface in the
   3x3, so a moving thing's edge follows the thing.
9. **Not in any pass that does not need it**: a uniform branch keeps the
   second evaluation out of the depth prepasses and every shadow pass.

## Phases

1. **Motion vectors** -- BUILT (2026-12-19). See "As built".
2. **A render resolution of its own** -- BUILT (2026-12-19). Scene, composite, sea, particles, AO,
   clouds and the mist at the render size; exposure, depth of field, the
   tonemap and the UI at the display size. A render-scale option; a NEGATIVE
   mip bias on texture samplers (log2(render / display), the scan sampler
   table and the static samplers that sample textures); everything sized in
   pixels (contact shadows, the leaf clusters' blur, the rain's and the
   glints' least widths, foam octaves) on the render size. Puddle reflections
   read last frame's TAA history and need a render-size source.
3. **FSR through the FFX API** -- BUILT (2026-12-19), in place of `cs_taa`: the loader linked, the
   DLLs copied beside engine.exe by the build when fetched, a context made
   per display size and quality, the jitter from `ffxQuery` (its phase count
   follows the ratio), dispatch with colour (linear HDR), depth (not
   inverted, finite far plane), the complete motion field (`motion_full_`,
   scale -1 x the render size, since FSR wants last minus now), the exposure
   as a 1 x 1 texture (last frame's: our meter runs after the upscaler), the
   frame step and a reset on a camera jump. Native AA (ratio 1) first, then
   the quality modes. Our TAA stays as the fallback and the A/B.
4. **Masks** -- BUILT (2026-12-19): the reactive mask and the transparency-and-composition mask
   for what has no motion of its own -- the sea, the additive sparks, flames
   and glints, smoke and dust, rain, the lightning bolt, the build ghost.
   FSR's own helper can generate the reactive mask from an opaque-only copy;
   the sea already takes one (`scene_copy_`).

What it does NOT include: frame generation (it replaces the swap chain and
changes how the UI is drawn: a job of its own).

## As built (phase 1, 2026-12-19)

- **What writes its own motion**: the player and every creature, ragdoll and
  the guide (skinned twice); trees (sway, flutter, a chop's shake, felled
  pieces and debris) and their impostors (the lean); grass blades, clump cards
  and bushes (the wind; the trample push is held); forage plants (the bend
  and a struck sapling's shake); drops and gore chunks; a raft's parts;
  cutout particles; pollen and the other ambient motes. Everything else is
  the camera's, by depth.
- **Checked by the picture's own next frame**: two consecutive raw frames
  (`--shake 30 2 --no-taa`, 14 m/s of wind in the spawn wood) and the motion
  field of the second (`--post-debug 9`). Warping the first frame by the field
  predicts the second with **5.20** levels of mean error on the pixels that
  moved, against **7.14** for "nothing moved" and **9.51** for the field with
  its sign reversed. What is left is leaf flutter under alpha test and moving
  shadows, which no warp can predict.
- **Cost**: `cs_motion` 0.15 ms at 4K; the second evaluation of the movers
  nothing measurable -- walking at 1440p 6.19 / 6.23 ms against 6.18 / 6.18
  with `--no-motion`. ShadowConstants is 1056 bytes in a 2048-byte buffer;
  the tree, drop, forage and build instances grew by 32 bytes (prev_pos,
  prev_rot), the forage one by 16.
- **Instruments**: `--post-debug 9` paints the field (red and green the motion
  in pixels, 0.5 still, a full step per 8 px; blue where a surface wrote its
  own); `--no-motion` A/Bs the movers (the field is the camera's alone).
- **Not done**: see gaps.md -- the trample push's own motion, the sway of a
  pollen mote, the sea's waves (a mask's job), the build ghost (written as static), the
  translucent smoke and dust (no depth, no motion: a mask's job), and a test
  that moves a CHARACTER through the field (every mode that moves one renders
  its stills frozen).

## As built (phase 2, 2026-12-19)

- **Two sizes.** `Renderer::rw_` / `rh_` is the RENDER size, the window's
  times `render_scale_` (never under 64 x 64): depth, the four scene targets,
  the sea's copies, AO, the screen-space bounce, the composite, the motion
  field, TAA's history, the clouds, every scene viewport, the local lights'
  clusters, the jitter and every "radians a pixel". `width_` / `height_` stay
  the WINDOW's: the swap chain, the upscaled image, the meter, depth of
  field's half-size targets, `ps_final`, the UI, a still's BMP.
- **The upscale is its own pass** (post.hlsl `cs_upscale`, after TAA,
  `upscaled_` at heap `kOutSrv` / `kOutUav`, t21 / u10): Catmull-Rom as five
  bilinear taps, clamped to the four texels round the sample so it cannot
  ring. It only RESAMPLES -- nothing is reconstructed from the jitter -- so a
  scale under 1 is softer; it is the placeholder FSR replaces in phase 3.
- **At a scale of 1 nothing changes by construction**: the upscale is not
  dispatched, `metered()` reads TAA's history as it always did (flag 64 says
  which), and `to_render()` is the identity. (Two stills of one binary differ
  on ~160k pixels from run to run here, so that cannot be shown by comparing
  stills.)
- **The passes after TAA go through two functions**: `metered(p)` (what is
  shown, at the window's size) and `to_render(p)` (the render pixel under a
  window pixel, for the depth and the motion field). PostConstants' `width`,
  `height`, `inv_size` are the render size; `out_w`, `out_h`, `out_inv` the
  window's.
- **Texture mip bias**: the scans' sampler table (terrain, rocks, bark, the
  character, drops, built pieces) is rewritten with log2(render / window)
  whenever the scale changes (`write_scan_samplers`, GPU idle). The STATIC
  samplers are not biased (gaps.md).
- **The option**: Graphics, "Render scale" -- 50% (performance), 59%
  (balanced), 67% (quality), 77% (ultra quality), 100% -- FSR's own ratios
  (2.0, 1.7, 1.5, 1.3); saved; live (a change waits for the GPU and rebuilds
  the render targets). `--render-scale <k>`. Every shot report says `render:
  <w> x <h> of the window's <w> x <h> (scale k), upscaled`.
- **Measured**, walking at 3840 x 2160: **9.89 ms at 100%, 6.35 at 67%, 5.14
  at 50%** (99th 14.06 / 9.82 / 8.56). Cracks 0 at 67%; `--particle-burst`
  passes at 100%.

## As built (phase 3, 2026-12-19)

- **`engine/render/fsr.{h,cpp}`** is the whole of the FFX API's use. It
  loads `amd_fidelityfx_loader_dx12.dll` from beside engine.exe at RUN time
  (`LoadLibraryW`, `ffxLoadFunctions`), never links it, so a checkout without
  the SDK builds (`__has_include` compiles a stub) and runs our TAA. The build
  copies both DLLs beside engine.exe when `third_party/ffx/bin` has them.
  The SDK is fetched in its own layout (`third_party/ffx/api/include`,
  `upscalers/include`): `ffx_upscale.h` includes `../../api/include/...`.
- **The context**: HDR, auto exposure (FSR meters for its own decisions; the
  picture's exposure is still ours, after it), dynamic resolution, max render
  size and upscale size the window's; remade when the window changes. Before
  creation the API is asked which versions this card is offered
  (`ffxQueryDescGetVersions`) and the newest is requested by id
  (`ffxOverrideVersion`).
- **The dispatch** replaces TAA (and the resample) in `record_post`: the
  composited scene, depth (R32, not inverted, finite far plane), the motion
  field (scale -render size: ours are uv NOW minus LAST), the upscaled image
  as output; the frame step, the camera's near, far and vertical FOV, and a
  reset whenever TAA's history would have been invalid. The jitter is FSR's
  own sequence (`ffxQueryDescUpscaleGetJitterOffset`, its phase count from the
  ratio), in render pixels, turned into NDC as 2x / w, -2y / h. The FFX
  backend binds its own heaps and root signature, so the post chain's are
  put back after it. **Our TAA history is still filled**: the scene is copied
  into it, because the puddles reflect last frame's lit picture.
- **The option**: Graphics, "Upscaler" -- TAA (built in) / AMD FSR; saved,
  live (waits for the GPU). `--fsr`, `--no-fsr`. Every shot report's
  `render:` line names the upscaler the LAST FRAME used (the report is written
  after shutdown, which takes the context) and, when FSR was asked for, the
  versions the card was offered and, if it is not running, why.
- **FSR 4.1 is not offered here, and why**: the DLL offers this RX 7900 XT
  **3.1.6 and 2.3.4** only. FSR 4's network is `cs_6_6` (Shader Model 6.6),
  and this device, on Windows 10's own D3D12 runtime, reports **Shader Model
  6.5** (`startup.txt`'s `device:` line). Microsoft's **Agility SDK** (a newer
  D3D12 runtime shipped beside the exe: `D3D12Core.dll` in a subfolder and
  two exported symbols, `D3D12SDKVersion` and `D3D12SDKPath`) is what brings
  6.6 to Windows 10; it is not done -- it changes the runtime the whole engine
  runs on, and is a decision of its own.
- **Measured**, walking at 3840 x 2160 (FSR 3.1.6): **11.63 ms at 100%
  (native AA), 7.41 at 67%, 5.91 at 50%** (TAA: 9.89 / 6.35 resampled / 5.14
  resampled). The FSR pass is 1.38 ms at 4K output (TAA 0.59). At 67% FSR is
  visibly sharper than the resample and close to the full-size image
  (`build/fsr_compare.png`: TAA 100%, resample 67%, FSR 67%). Cracks 0 at
  100%, 67% and 50%; `--particle-burst` passes on TAA.
- **Not done**: phase 4's masks (FSR 3.1.6 has none: particles, the sea,
  smoke and rain are accumulated as if they were opaque surfaces); our own
  exposure is not handed to FSR (auto exposure instead); FSR's own sharpening
  is off and our CAS still runs after it; not yet played.

## As built (phase 4, 2026-12-19)

- **A fifth scene target, REACTIVE** (R8_UNORM, `scene_targets.h`): every
  opaque surface writes 0 (scene_out's default); the additive pass -- sparks,
  flames, glints -- writes its own coverage times `kGlowReactive` (0.9),
  blended MAX (`scene_targets::declare(pd, false, true)`); blended passes
  (splats, the ghost) leave it alone.
- **What is drawn OVER the scene after the sea** -- smoke and dust, rain, the
  lightning bolt -- is found by difference: the scene is copied right after
  the sea (`fsr_base_`), and `cs_fsr_masks` (post.hlsl, after `cs_motion`)
  adds `saturate(2 x |change in luminance| / the brighter) x 0.8` to the
  glows' value. Under the sea the view is tinted after the copy, so the
  difference is left out there.
- **TRANSPARENCY AND COMPOSITION is the sea**: 0.3 wherever the sea's depth
  is in front of the depth before it drew (the sea's own copy,
  `depth_copy_`). Its refraction and reflections move without the surface's
  motion, so the history is blended there rather than locked.
- **Only while FSR runs** (`fsr_masks_now_`); `--no-fsr-masks` is the A/B.
  `--post-debug 10` paints them: red reactive, green transparency and
  composition, blue the glows' own share.
- **Seen**: at the coast in rain with two fires burning, the smoke plumes and
  every rain streak are reactive and the sea is composition (54% of that
  frame); up close at night the flames and sparks are the glows' own. Not yet
  judged in motion -- that is what the masks are for.
- **Cost** at 4K output, 67%: the masks pass 0.18 ms; walking 7.70 ms
  against 7.53 with `--no-fsr-masks`. `--particle-burst` and `--build-test`
  pass on TAA.
- **The numbers are first guesses** (`kGlowReactive`, `kTransReactive`,
  `kTransGain`, `kSeaComposition` in post.hlsl and particles_draw.hlsl).

