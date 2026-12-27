#include "engine/render/renderer.h"
#include "engine/render/scene_targets.h"
#include "engine/render/dred.h"
#include "engine/render/shader_heaps.h"
#include "engine/render/shader_compile.h"
#include "engine/render/water_wave.h"
#include "engine/render/lighting_units.h"
#include "engine/render/atmosphere.h"
#include "worldgen/assign/json_lite.h"
#include "engine/render/clouds.h"
#include <array>
#include "engine/build/structures.h"
#include "engine/render/build_gi.h"
#include "engine/render/wind.h"
#include "engine/render/cpu_profile.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <thread>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace engine {

D3D12_GPU_DESCRIPTOR_HANDLE Renderer::scan_sampler() const {
    UINT i = 0;
    while (i + 1 < kScanSamplers && float(1u << (i + 1)) <= scan_aniso_) ++i;
    D3D12_GPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(i) * sampler_inc_;
    return h;
}
void Renderer::set_scan_aniso(float k) {
    int i = 0;
    while (i + 1 < int(kScanSamplers) && float(1 << (i + 1)) <= k * 1.41421356f) ++i;
    scan_aniso_ = float(1 << i);
    // The trees bind their own root signature; they take the handle here
    // (and once at init, should this run before the heap exists).
    if (sampler_heap_) trees_.set_scan_sampler(scan_sampler());
}namespace {

const char* kMeshShaderPath = "engine/render/shaders/mesh.hlsl";
const char* kWaterShaderPath = "engine/render/shaders/water.hlsl";

// The far plane has to clear the clipmap's own corner or the outermost ring
// is streamed and then clipped away: 8 levels of 7 x 7 give a +/-7.2 km box,
// whose diagonal is 10.2 km.
const float kNearPlane = 0.2f;
const float kFarPlane  = 16000.0f;

// The sea surface grid. 192 cells a side is 37,249 vertices and 221,184
// indices -- small enough that the whole thing is one static index buffer
// uploaded once, and dense enough that the cells nearest the camera are about
// 0.4 m across. The spacing is quadratic, so the same grid reaches the far
// plane; see grid_offset in water.hlsl.
const UINT kWaterCells = 256;

struct WaterConstants {
    float view_proj[16];
    float cam_pos[3];
    float time;
    float sun_dir[3];
    float far_plane;
    float cam_fwd[3];
    float aspect;
    float cam_right[3];
    float tan_half_fov;
    float cam_up[3];
    float pad1;
    float sea_level;
    float sea_state;
    float grid_cells;
    float extent;
    float debug_mode;
    float cam_water;   // world y of the sea surface directly at the camera
    float foam_mean;   // the foam pattern's mean (FoamPattern::mean)
    float shore_foam;  // the shore's and the objects' foam (FoamPattern::shore_gain)
    float light[7][4]; // the frame's light (ADR-004 L2): Renderer::fill_light
    float wave_amp[WW_WAVES];   // the weather's sea (water_wave.h)
    float wave_steep;
    float sky_env;       // the clouds' sky panorama is there to reflect (clouds.hlsl cs_env)
    float pad2[2];
    // The post chain's share (haze.hlsli) and the water's optics.
    float inv_size[2];    float near_plane;    float cam_alt_km;
    float sky_sun_dir[3]; float fog_on;
    float sky_moon_dir[3]; float fog_near;
    float sun_disk[3];    float fog_log_ratio;
    float moon_disk[3];   float cam_sky;
    float extinction[3];  float ssr_on;
    float deep_colour[3]; float refraction;
    float frame;          float storm_turbidity; float pad3[2];
    float detail_on;      float detail_var0; float detail_var1; float choppy;
    float wind_v[4];
    float wind_drift[2];  float swash_runup; float clouds_on;
    float cloud_shadow[4]; // ADR-005 C2
    float hfog[3][4];      // the exploration fog (haze.hlsli)
    float far_map[4];      // the far terrain shadow (far_shadow.h): corner x, z, extent; w on
    float haze_shade[4];   // the haze's terrain shadow (haze.hlsli), as PostConstants
    float wake[4];         // the wakes (Wakes): 1 / extent, the window's middle x, z; w on
    float wake_q[4];       // ... how they are seen: slope gain, crest tint, slick, white water
    float wake_r[4];       // ... bubbles, caustics
    float wake_f[4];       // the FINE wakes (phase 3): the window's middle x, z, 1 / extent; w on
    float far_w[4];        // the FAR wakes' texture (phase 5): corner x, z, 1 / extent; w on
    // THE SHIPS the sea stays out of (Renderer::HullMask): per hull, its
    // inverse rotation, its position and whether it is there, and its lines.
    float hull_qi[4][4];
    float hull_p[4][4];    // x, y, z, 1 if this slot is a hull
    float hull_l[4][4];    // half beam, draft, freeboard, unused
    float hull_z[4][4];    // z of the stern, of the bow, unused, unused
    float white_w[4];      // the whitecaps' foam (Whitecaps): the window's middle x, z, 1 / extent; w on
};
static_assert(sizeof(WaterConstants) == 784 + 256 + 16, "WaterConstants must match water.hlsl");

// Heap slots past the RT denoiser's: the sea's copies of the lit scene and of
// depth, which it reads while it draws into the one and tests against the
// other.
// [81..82] the ripples' tiles (OceanDetail); [83..106] the clouds (Clouds).
// [109] the puddle mask (ADR-005 C4: the scene's third target, read by the composite).
// [110..111] the player character's textures (CharacterRenderer, t49..t50).
// [112..118] the near field's own (NearField); it also writes [40..41], the
// range every lit table has declared since DDGI, and [43] -- the first of
// the two slots free since DDGI went -- for ADR-011 phase 3's cascade.
// [74..75] the haze's terrain shadow volume (atmosphere.hlsl's u_hs): SRV,
// UAV -- two more of the slots the RT shadow's denoiser had (rt-last).
const UINT kHazeShadowSrv = 74, kHazeShadowUav = 75;
// [76] the trees' baked leaf masks (TreeRenderer::kLeafMaskSlot, t7 in every
// tree table) -- another of the denoiser's. [77..78] the coarse wakes' (Wakes,
// ADR-026: SRV, UAV).
static_assert(TreeRenderer::kLeafMaskSlot == 76, "the heap map above names slot 76 the leaf masks");
const UINT kWaterSceneSrv = 79, kWaterDepthSrv = 80, kPuddleSrv = Clouds::kHeapEnd,
           kFogOpenUav = NearField::kHeapEnd, kFogOpenAvgUav = kFogOpenUav + 1, kFogOpenAvgSrv = kFogOpenUav + 2,
           kFoamSrv = kFogOpenUav + 3,   // the foam's bubbles (FoamPattern), t7 in the sea's table
           // [.. +1, +2] the trample map (TrampleMap), read by the foliage
           // bake's t4 and written by its own passes.
           kTrampleSrv = kFogOpenUav + 4, kTrampleUav = kFogOpenUav + 5,
           // [.. +6 ..] was the building's own field: a scalar volume
           // (ADR-009 phase 3), then ADR-010's directional and emissive
           // volumes, then ADR-011's probe cascade. All of it is gone --
           // see docs/adr-012 and the tag indoor-probe-last -- and the
           // slots were closed up with it.
           // [.. +6, +7] the building's SURFACE CACHE (docs/adr-012 phase 0):
           // one atlas, read by the terrain table's t31 (the register
           // ADR-011's cascade had) and written by its own fill pass.
           // [+8] its BOUNCE buffer's UAV (phase 5), which must follow the
           // atlas's: the pass binds one two-descriptor table for both.
           kBuildLmSrv = kFogOpenUav + 6, kBuildLmUav = kFogOpenUav + 7,
           // [+9, +10] the translucent layer's SIX-WAY lighting (docs/
           // adr-013 phase 3), baked at startup: two RGBA8 cards read by
           // the translucent pass's own table at t6 and t7.
           kSixwaySrv = kFogOpenUav + 9,
           // [+11, +12] the depth of field's half-res targets as SRVs (t18,
           // t19 in the post table), [+13, +14] the same as UAVs (u7, u8,
           // a second range of the post chain's u6 table).
           kDofSrv = kFogOpenUav + 11, kDofUav = kFogOpenUav + 13,
           // [+15] the scene's MOTION target as the scene wrote it (t10 in
           // the post table, the register L5's traced visibility had);
           // [+16] the complete field cs_motion makes of it (t20), [+17]
           // the same as a UAV (u9). scene_targets.h says what they hold.
           kMotionSrv = kFogOpenUav + 15, kMotionFullSrv = kFogOpenUav + 16, kMotionUav = kFogOpenUav + 17,
           // [+18] the UPSCALED image at the window's size (ADR-024 phase
           // 2; t21 in the post table), [+19] the same as a UAV (u10).
           kOutSrv = kFogOpenUav + 18, kOutUav = kFogOpenUav + 19,
           // FSR'S MASKS (ADR-024 phase 4): [+20] the scene's reactive target
           // as the glows wrote it (t22), [+21] the scene after the sea and
           // before what is drawn over it (t23); [+22, +23] the masks FSR
           // reads, as SRVs, and [+24, +25] the same as UAVs (u11, u12).
           kReactiveSrv = kFogOpenUav + 20, kFsrBaseSrv = kFogOpenUav + 21,
           kFsrMaskSrv = kFogOpenUav + 22, kFsrMaskUav = kFogOpenUav + 24,
           // [+26, +27] the FINE wakes (ADR-026 phase 3): SRV, UAV -- t11 in
           // the sea's table, t34 in the terrain's (caustics).
           kWakeFineSrv = kFogOpenUav + 26, kWakeFineUav = kFogOpenUav + 27,
           kFarWakeSrv = kFogOpenUav + 28, kFarWakeUav = kFogOpenUav + 29,   // ADR-026 phase 5
           // [+30] the bow spray's water cards (SprayCards), t9 in the
           // translucent layer's table.
           kSprayCardsSrv = kFogOpenUav + 30,
           // [+31 .. +36] the cloud shadow's working textures (Clouds::kWorkSlots).
           kCloudWork = kFogOpenUav + 31,
           // the whitecaps' foam (Whitecaps): SRV, UAV -- t13 in the sea's table.
           kWhiteSrv = kCloudWork + Clouds::kWorkSlots, kWhiteUav = kWhiteSrv + 1,
           // the undergrowth's cards (Undergrowth): two arrays, t1 and t2 in its
           // own table.
           kPlantCardsSrv = kWhiteUav + 1,
           kLeafColourSrv = kPlantCardsSrv + 2,   // the trees' photographed leaves' colour (TreeRenderer), t9 in their table
           // strand hair's density volume (HairSystem, docs/adr-029): SRV, UAV.
           kHairSrv = kLeafColourSrv + 1, kHairUav = kLeafColourSrv + 2,
           kHairBodySrv = kHairUav + 1, kHairBodyUav = kHairUav + 2,   // ... and of the body it lies on
           kHeapSlots = kHairBodyUav + 1;
static_assert(build::BuildLightmap::kW == 4096 && build::BuildLightmap::kH == 4096,
              "kLmW / kLmH in build.hlsl unpack the tile origin with these");
static_assert(NearField::kFirst == CharacterRenderer::kSrvB + 1, "the near field follows the character's textures");
static_assert(BG_EMITS <= 32, "the emissive pass keeps one bit an emitter in a groupshared uint");
static_assert(CharacterRenderer::kSrvA == kPuddleSrv + 1, "the character's textures follow the puddle mask");

// Matches cbuffer ShadowConstants in shadow.hlsli: 1056 bytes, in a 2048-byte buffer.
struct ShadowConstants {
    float light_vp[4][16];
    float split[4];        // far edge of each cascade
    float texel[4];
    float depth_range[4];
    float cam[3];
    float res;             // negative when shadows are off
    float light[7][4];     // the frame's light (ADR-004 L2): Renderer::fill_light
    float cluster[3][4];   // local lights' clusters (ADR-004 L3): Renderer::record_lights
    float canopy[4];       // the canopy map (ADR-004 L6): min corner x, z, reference height, 0 off / 1 built / 2 applied
    float prev_vp[16];     // the screen-space bounce (ssgi.hlsli): last frame's jittered view-projection
    float prev_cam[4];     // ... its camera; w on
    float hf[4];           // the heightfield GI (hfgi.hlsli): map corner x, z; w on
    float shadow_frame[4]; // the shadow filter's frame, for its rotation (shadow.hlsli)
    float scale[4];        // each cascade's share of its slice (its resolution / 4096)
    float far_map[4];      // the far terrain shadow (far_shadow.h): corner x, z, extent; w on
    float forest[4];       // the canopy shell (forest_map.h): corner x, z, extent; w on
    float forest2[4];      // ... the band it fades in over, metres from the camera
    float swash_a[4];      // the swash (water_wave.h): trains 0..3's amplitudes
    float swash_b[4];      // ... 4..7's
    float swash[4];        // sea level, run-up, the frame clock, on
    float wet[4];          // ADR-005 C4: wetness, puddles, rain, the ripples' clock (wet.hlsli)
    float flash[4];        // ADR-005 C5: a lightning flash's point and intensity, cd (flash.hlsli)
    float flash_col[4];
    float look[4];         // bare ground (GroundLook): variation, detail fade start, end; the most a rock hex turns (tan)
    float near_field[4];   // the near field (near_field.h): the volume's min world voxel xyz; w ready
    float look3[4];        // ... hex-tiling on, far detail strength, far detail scale; rock hex-tiling on (RockLook)
    float look4[4];        // rock (RockLook): far layer's strength, its scale, the fade's start and end, metres
    // CAUSTICS (caustics.hlsli, ADR-026), in the hole ADR-012 left: sea
    // level, strength, the wind's ripples' strength for them, on.
    float caus[4];
    float fill[4];         // a local light's bounce (local_lights.hlsli): its share, its reach
    float shadow2[4];      // the cascades' normal offset, in texels (cascade_pcss)
    // FIRE BY DAY (shadow.hlsli's `fire_glow`): x the gain on what a flame,
    // a spark, an ember or a burning piece's glow gives off, from the live
    // exposure (Renderer::fire_gain). The rest is spare. It was ADR-011's
    // `nf2`, dead since ADR-012.
    float fire[4];
    // ... and the wakes' window for them: its middle x, z, 1 / extent, on.
    float caus_wake[4];
    // Motion vectors (motion.hlsli): this frame's and last frame's unjittered
    // view-projections, each taking a point relative to THIS frame's camera;
    // then on, the frame's step, spare.
    float mv_now[16];
    float mv_prev[16];
    float mv[4];
    float caus_fine[4];    // CAUSTICS from the FINE wakes (ADR-026 phase 3): centre x, z, 1 / extent, on
};
static_assert(sizeof(ShadowConstants) == 1072, "ShadowConstants must match shadow.hlsli");
// water.hlsl reads five fields of it at fixed registers (its packoffsets).
static_assert(offsetof(ShadowConstants, split) == 16 * 16 && offsetof(ShadowConstants, cam) == 19 * 16 &&
              offsetof(ShadowConstants, scale) == 38 * 16 && offsetof(ShadowConstants, shadow2) == 54 * 16,
              "water.hlsl's ShadowPart must match ShadowConstants");

// Matches cbuffer ClusterConstants in lights.hlsl.
struct ClusterConstants {
    float cam_pos[3];   UINT  light_count;
    float cam_right[3]; float tan_half_fov;
    float cam_up[3];    float aspect;
    float cam_fwd[3];   float near_z;
    float log_scale;    float far_z; UINT pad0, pad1;
};
static_assert(sizeof(ClusterConstants) == 80, "ClusterConstants must match lights.hlsl");

// Row-vector matrices, as everything here: clip = p * M.
void mat_mul4(const float a[16], const float b[16], float out[16]) {
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i * 4 + j] = a[i * 4 + 0] * b[0 * 4 + j] + a[i * 4 + 1] * b[1 * 4 + j] +
                           a[i * 4 + 2] * b[2 * 4 + j] + a[i * 4 + 3] * b[3 * 4 + j];
    std::memcpy(out, r, sizeof r);
}

// Frustum planes of a view-projection, dot(n, p) + d >= 0 inside, as the
// tree cull reads them (and as compute_cascades builds them).
void planes_of(const float m[16], float planes[6][4]) {
    float col[4][4];
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) col[c][r] = m[r * 4 + c];
    for (int k = 0; k < 4; ++k) {
        planes[0][k] = col[3][k] + col[0][k];
        planes[1][k] = col[3][k] - col[0][k];
        planes[2][k] = col[3][k] + col[1][k];
        planes[3][k] = col[3][k] - col[1][k];
        planes[4][k] = col[2][k];
        planes[5][k] = col[3][k] - col[2][k];
    }
    for (int p = 0; p < 6; ++p) {
        const float l = std::sqrt(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
        if (l > 0.0f) for (int k = 0; k < 4; ++k) planes[p][k] /= l;
    }
}

// One shadow face of a local light: looking along `fwd` from `pos`, with a
// field of view a little over 90 degrees so a cube's faces overlap enough
// for PCF and the normal offset at their edges.
void light_face(const float pos[3], const float fwd[3], const float up_hint[3], float fov_deg, float range,
                float out_vp[16], float right[3], float up[3]) {
    float u[3] = {up_hint[0], up_hint[1], up_hint[2]};
    float r[3] = {u[1] * fwd[2] - u[2] * fwd[1], u[2] * fwd[0] - u[0] * fwd[2], u[0] * fwd[1] - u[1] * fwd[0]};
    float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (rl < 1e-4f) { u[0] = 1.0f; u[1] = 0.0f; u[2] = 0.0f;
        r[0] = u[1] * fwd[2] - u[2] * fwd[1]; r[1] = u[2] * fwd[0] - u[0] * fwd[2]; r[2] = u[0] * fwd[1] - u[1] * fwd[0];
        rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]); }
    for (int k = 0; k < 3; ++k) r[k] /= rl;
    // up = fwd x right, so (right, up, fwd) is a basis.
    u[0] = fwd[1] * r[2] - fwd[2] * r[1];
    u[1] = fwd[2] * r[0] - fwd[0] * r[2];
    u[2] = fwd[0] * r[1] - fwd[1] * r[0];
    float v[16] = {};
    for (int i = 0; i < 3; ++i) { v[i * 4 + 0] = r[i]; v[i * 4 + 1] = u[i]; v[i * 4 + 2] = fwd[i]; }
    v[12] = -(r[0] * pos[0] + r[1] * pos[1] + r[2] * pos[2]);
    v[13] = -(u[0] * pos[0] + u[1] * pos[1] + u[2] * pos[2]);
    v[14] = -(fwd[0] * pos[0] + fwd[1] * pos[1] + fwd[2] * pos[2]);
    v[15] = 1.0f;
    const float n = 0.05f, f = range > 0.2f ? range : 0.2f;
    const float s = 1.0f / std::tan(0.5f * fov_deg * 3.14159265f / 180.0f);
    float p[16] = {};
    p[0] = s;
    p[5] = s;
    p[10] = f / (f - n);
    p[11] = 1.0f;
    p[14] = -n * f / (f - n);
    mat_mul4(v, p, out_vp);
    for (int k = 0; k < 3; ++k) { right[k] = r[k]; up[k] = u[k]; }
}

// The scene is drawn into two HDR targets -- direct sunlight and everything
// else -- which the post chain combines (scene_out.hlsli, post.hlsl).
const DXGI_FORMAT kSceneFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

// Matches cbuffer PostConstants in post.hlsl: 416 bytes.
struct PostConstants {
    float inv_view_proj[16];
    float view_proj[16];
    float prev_view_proj[16];
    float cam_pos[3];  float time;
    float sun_dir[3];  float near_plane;
    float far_plane;   float sharpen;
    float inv_size[2];
    float jitter_ndc[2];
    UINT  width, height;
    UINT  hist_cur, flags;
    UINT  frame;       float ao_radius;
    float contact_len; float debug;
    float dt;          float ev_comp;
    float ev100_fixed; UINT  tonemap;
    float meter_lo;    float meter_hi;
    UINT  expo_flags;  float agx_saturation;
    float agx_power;   float cam_alt_km;
    float sky_sun_dir[3];  float ssgi_radius;
    float sky_moon_dir[3]; float ssgi_thickness;
    float sun_disk[3];     float cam_sky;
    float moon_disk[3];    float clouds_on;
    float cam_fwd[3];      float fog_on;
    float fog_near;        float fog_log_ratio;
    float ev_floor;        float cam_open;   // dark vision: the eye's floor (EV100), blended by its open sky (0..1)
    float cloud_shadow[4]; // ADR-005 C2: the cloud-shadow map's centre x, z, half extent, base altitude
    float wet[4];          // ADR-005 C4: rain, the ripples' clock, radians a pixel, puddles on
    float storm[4];        // ADR-005 C5: x the storm deck's dimming of the sky's light (storm_dim)
    float hfog[3][4];      // the exploration fog (haze.hlsli): layers, base and on, colour
    float adapt[4];        // dark vision: into the dark fast, slow (s); into the light (s); fast stops
    float dark[4];         // dark vision's display floor: lift, threshold nits, on; the player's brightness
    float water[3][4];     // under the sea (cs_underwater): extinction + eye under; sun's in-scatter + sea level; sky's
    float haze_shade[4];   // the haze's terrain shadow (haze.hlsli): x the sky's share of the air's light; w on
    float dof_a[4];        // depth of field: on; the lens (half-res px x m); nearest, furthest focus (m)
    float dof_b[4];        // ... focus time constant (s); ignore nearer than (m); largest radius (half-res px); fixed focus (m, 0 auto)
    UINT  out_w, out_h;    // the WINDOW's size, for what follows the upscale (ADR-024 phase 2)
    float out_inv[2];
    float ao_strength;     // the composite's power on the AO
    float golden;          // the golden hours' push on the hues (golden_now)
    float pad_ao[2];
};
static_assert(sizeof(PostConstants) == 672, "PostConstants must match post.hlsl");

// Matches cbuffer FogConstants in fog.hlsl.
struct FogConstants {
    float prev_view_proj[16];
    float cam_pos[3];   float time;
    float cam_right[3]; float tan_half_fov;
    float cam_up[3];    float aspect;
    float cam_fwd[3];   float jitter;
    float near_z;       float log_ratio; UINT history_valid; float time_factor;
    float map_extent;   float haze;      float sea_level;    float patch;
    float drift[2];     float phase_g;   float albedo;
    float screen_w;     float screen_h;  float density_scale; float cam_sky;
    float cloud_shadow[4]; // ADR-005 C2: last frame's cloud-shadow map (extent 0: none yet)
    float mist_top[4];     // the exploration fog: the patches thin above x m, e-folding y m
};
static_assert(sizeof(FogConstants) == 224, "FogConstants must match fog.hlsl");
// Matches cbuffer RtConstants in rt_shadow.hlsl.
struct RtConstants {
    float inv_view_proj[16];
    float cam_pos[3];  UINT width;
    float key_dir[3];  UINT height;
    float near_plane;  float far_plane; float csm_reach; UINT frame;
    UINT  checks;      float light_radius;
    UINT  sky_rays;    UINT sky_mask;
    float sky_range;   UINT sparse; UINT leaf_mode; UINT pad1;
};
static_assert(sizeof(RtConstants) == 144, "RtConstants must match rt_shadow.hlsl");
// The mist's froxels: 160 x 90 x 128, log-spaced from 0.5 m to 6 km.
const UINT  kFogX = 160, kFogY = 90, kFogZ = 128;
const float kFogNear = 0.5f, kFogFar = 6000.0f;

// Matches cbuffer AtmosphereConstants in atmosphere.hlsl.
struct AtmosphereConstants {
    float inv_view_proj[16];
    float cam_pos[3];  float cam_alt_km;
    float sun_dir[3];  float far_plane;
    float sun_lux[3];  float pad0;
    float moon_dir[3]; float pad1;
    float moon_lux[3]; float pad2;
    float haze_far[4];   // the far terrain shadow's map: the KEY light's shadow on the aerial volume's air
    float hfog[2][4];    // the exploration fog's layers, for the haze's terrain shadow (atmosphere.hlsl u_hs)
};
static_assert(sizeof(AtmosphereConstants) == 192, "AtmosphereConstants must match atmosphere.hlsl");

// 4x4 inverse (row-major), by cofactors. In double for the TAA's
// reprojection, which float cannot carry kilometres from the origin.
template <class T>
bool invert4(const T m[16], T out[16]) {
    T inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    const double det = double(m[0]) * inv[0] + double(m[1]) * inv[4] + double(m[2]) * inv[8] + double(m[3]) * inv[12];
    if (det == 0.0) return false;
    for (int i = 0; i < 16; ++i) out[i] = T(inv[i] / det);
    return true;
}

// Halton (2, 3), the usual TAA sequence: eight sub-pixel offsets that fill
// the pixel evenly before repeating.
float halton(int i, int b) {
    float f = 1.0f, r = 0.0f;
    while (i > 0) { f /= float(b); r += f * float(i % b); i /= b; }
    return r;
}

// Cascade far edges, metres from the camera. The last one is just past the
// default tree draw distance; beyond it the shadow fades out under the fog.
// Far edges 28, 100, 380 m and 1.6 km. The last used to be 520 m with a
// 52 m fade: shadows switched on in front of the player as he walked.
const float kCascadeSplit[5] = {0.2f, 28.0f, 100.0f, 380.0f, 1600.0f};
// ... except cascade 0's far edge, which is the quality level's (below).
static float cascade_split(unsigned c, float split0) {
    return c == 1u ? split0 : kCascadeSplit[c];
}
// Each cascade draws into a corner of its slice at its own resolution, and
// the atlas is the biggest of them. Four levels (Renderer::set_shadow_
// quality); the near two are what a dappled wood is limited by, the far two
// are fitted round the camera and drawn every fourth frame.
//   0 low        1024 1024 2048 2048, atlas 2048 --   64 MB
//   1 medium     2048 2048 4096 4096, atlas 4096 --  256 MB  (the default)
//   2 high       4096 4096 4096 4096, atlas 4096 --  256 MB  (same memory)
//   3 very high  6144 6144 6144 6144, atlas 6144 --  576 MB
//   4 ultra      8192 8192 8192 8192, atlas 8192 -- 1024 MB
// Past medium every cascade is raised together: the far two are drawn
// every fourth frame and mostly as impostors, so once the atlas is paid
// for they are free -- 6144 everywhere walks the spawn wood in 13.78 ms
// against 13.73 for 6144 6144 4096 4096, the same memory either way.
// CASCADE 0'S FAR EDGE IS THE SECOND AXIS, and at the bottom of the range
// it is far the cheaper one. The cascade is fitted to a sphere round its own
// slice, so halving the split halves its texel; what that costs is the trees
// cascade 1 picks up with the ground given back to it, which scales with
// cascade 1's OWN resolution -- free at low's 1024, +0.10 ms at medium's
// 2048, +0.42 ms at high's 4096. The gain runs the other way, since a texel
// already finer than the leaves buys nothing. Per point of agreement with an
// ultra render of the spawn wood (the share of pixels more than 20 levels
// off it): 0.001 ms at low, 0.04 at medium, 0.56 at high, against 0.054 and
// 0.60 for buying the same thing with resolution. So low and medium take
// 14 m and high and above keep 28, where the two axes cost the same.
//   low     22.16% off ultra at 28 m ->  9.67% at 14, 5.74 -> 5.75 ms
//   medium   7.90%                   ->  5.48%,       6.51 -> 6.61 ms
//   high     3.93%                   ->  3.18%,       8.89 -> 9.31 ms (no)
// It is also what stops low LEAKING light at the foot of every wall (the
// shadow bias's own entry): 12 cm of panel is under two texels at 6.6 cm.
const float kCascadeSplit0ByQuality[5] = {14.0f, 14.0f, 28.0f, 28.0f, 28.0f};
const UINT kCascadeResByQuality[5][4] = {
    {1024, 1024, 2048, 2048},
    {2048, 2048, 4096, 4096},
    {4096, 4096, 4096, 4096},
    {6144, 6144, 6144, 6144},
    {8192, 8192, 8192, 8192},
};
// How far towards the sun a caster may be and still shadow a cascade: the
// tallest relief between here and the slice. Depth precision is not the
// constraint at D32.
const float kShadowBack = 400.0f;

struct MeshConstants {
    float view_proj[16];
    float cam_pos[3];
    float far_plane;
    float wire;
    float slot_vertices;   // so the vertex shader can tell which slot it is in
    float mesh_debug;      // 0 off, 1 skirt curtain, 2 creases
    float texture_mode;    // 0 flat, 1 noise detail, 2 metric grid, 3 both
};

std::string hr_text(const char* what, HRESULT hr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

// Row-vector convention throughout: clip = pos * view * proj, and the matrix
// is declared row_major in the shader. HLSL packs cbuffer matrices as
// column-major by default, which transposes silently and puts the geometry
// somewhere behind the camera -- stating it in both places is cheaper than
// debugging it once.
template <class T>
void mat_mul(const T a[16], const T b[16], T out[16]) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            T v = T(0);
            for (int k = 0; k < 4; ++k) v += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = v;
        }
    }
}

template <class T>
void build_view_proj(const ViewConstants& v, T out[16]) {
    const T R[3] = {T(v.cam_right[0]), T(v.cam_right[1]), T(v.cam_right[2])};
    const T U[3] = {T(v.cam_up[0]), T(v.cam_up[1]), T(v.cam_up[2])};
    const T F[3] = {T(v.cam_fwd[0]), T(v.cam_fwd[1]), T(v.cam_fwd[2])};
    const T P[3] = {T(v.cam_pos[0]), T(v.cam_pos[1]), T(v.cam_pos[2])};
    const T dr = R[0] * P[0] + R[1] * P[1] + R[2] * P[2];
    const T du = U[0] * P[0] + U[1] * P[1] + U[2] * P[2];
    const T df = F[0] * P[0] + F[1] * P[1] + F[2] * P[2];
    const T z = T(0), one = T(1);
    const T view[16] = {
        R[0], U[0], F[0], z,
        R[1], U[1], F[1], z,
        R[2], U[2], F[2], z,
        -dr,  -du,  -df,  one
    };
    const T h = one / T(v.tan_half_fov);
    const T w = h / T(v.aspect > 0.0f ? v.aspect : 1.0f);
    const T n = T(kNearPlane), f = T(kFarPlane);
    const T proj[16] = {
        w, z, z,                z,
        z, h, z,                z,
        z, z, f / (f - n),      one,
        z, z, -n * f / (f - n), z
    };
    mat_mul(view, proj, out);
}

// 24-bit BMP, bottom-up. Same container tools/validate writes, for the same
// reason: no image library, and anything can open it.
bool write_bmp(const char* path, int w, int h, const unsigned char* bgr) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const int row = w * 3;
    const int pad = (4 - (row % 4)) % 4;
    const int img = (row + pad) * h;
    const int off = 54;
    unsigned char hdr[54] = {};
    hdr[0] = 'B'; hdr[1] = 'M';
    const int size = off + img;
    std::memcpy(hdr + 2, &size, 4);
    std::memcpy(hdr + 10, &off, 4);
    const int ih = 40;
    std::memcpy(hdr + 14, &ih, 4);
    std::memcpy(hdr + 18, &w, 4);
    std::memcpy(hdr + 22, &h, 4);
    const short planes = 1, bpp = 24;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &img, 4);
    std::fwrite(hdr, 1, 54, f);
    const unsigned char zero[3] = {0, 0, 0};
    for (int y = h - 1; y >= 0; --y) {
        std::fwrite(bgr + static_cast<size_t>(y) * row, 1, row, f);
        if (pad) std::fwrite(zero, 1, pad, f);
    }
    std::fclose(f);
    return true;
}

}  // namespace

bool Renderer::create_device(std::string& error, bool debug_layer) {
    // BEFORE D3D12CreateDevice, and it has to be: DRED is configured on the
    // process and a device made first is not covered. It is on always and
    // not behind --debuglayer, because the validation layer is an optional
    // SDK component that is NOT installed on this machine (so --debuglayer
    // prints nothing) while DRED is part of the core runtime. A hang that
    // needs a special build to diagnose is a hang nobody diagnoses.
    dred_enable();
    UINT factory_flags = 0;
#ifndef _DEBUG
    if (debug_layer)
#endif
    {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) {
            dbg->EnableDebugLayer();
            factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
    HRESULT hr = CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) { error = hr_text("CreateDXGIFactory2", hr); return false; }

    // First adapter that makes a device. Explicitly skipping WARP: a software
    // device would "work" and then quietly miss every performance budget in
    // the design, which is worse than failing here.
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory_->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                        IID_PPV_ARGS(&device_)))) {
            adapter_vram_ = desc.DedicatedVideoMemory;
            break;
        }
    }
    if (!device_) {
        error = "no Direct3D 12 hardware adapter at feature level 11_0";
        return false;
    }

    device_.As(&info_queue_);

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_));
    if (FAILED(hr)) { error = hr_text("CreateCommandQueue", hr); return false; }
    // Named, so DRED's breadcrumbs say which queue rather than "<unnamed>".
    name_object(queue_.Get(), "main queue");
    return true;
}

// --- a GPU that died --------------------------------------------------------
// AN HRESULT ON A LIVE DEVICE SHOULD ASK WHETHER THE DEVICE IS THE REASON.
// `hr_text` alone says what call failed and that is all it can say, and in
// the middle of a session that is usually the wrong half of the story: a
// `CreateCommittedResource` returning DXGI_ERROR_DEVICE_REMOVED is the
// FIRST CALL THAT NOTICED a removal which happened earlier in the frame,
// not the thing that went wrong. Reading it as the fault sends you to the
// wrong end of the frame -- which is exactly what happened with the
// campfire hang: the capture's readback allocation was blamed for a day
// while the real fault was a compute pass that never finished.
//
// `device_lost` is idempotent and does the rest: the DRED dump with the
// breadcrumb walk, and build/engine_error.txt. Init's own `hr_text` sites
// do not need this -- a device that was never created cannot be lost.
bool Renderer::check_hr(HRESULT hr, const char* what, std::string& error) {
    if (SUCCEEDED(hr)) return true;
    error = hr_text(what, hr);
    if (device_lost(what))
        error += "\n  ...and the DEVICE WAS ALREADY GONE when this ran, so the call above\n"
                 "  is the messenger. build/device_removed.txt has the pass it stopped on.";
    return false;
}

bool Renderer::device_lost(const char* where) {
    if (device_lost_) return true;
    if (!device_) return false;
    const HRESULT r = dred_device_state(device_.Get());
    if (SUCCEEDED(r)) return false;
    device_lost_ = true;
    dred_dump(device_.Get(), r, where, "build/device_removed.txt");
    if (FILE* f = std::fopen("build/engine_error.txt", "w")) {
        std::fprintf(f,
                     "the GPU device was lost, noticed by %s.\n"
                     "build/device_removed.txt has what it was doing when it went.\n",
                     where ? where : "?");
        std::fclose(f);
    }
    return true;
}

void Renderer::wait_fence(UINT64 v, const char* where) {
    if (!fence_ || fence_->GetCompletedValue() >= v) return;
    if (FAILED(fence_->SetEventOnCompletion(v, fence_event_))) {
        device_lost(where);
        return;
    }
    // Two seconds is past any honest frame in this engine -- the heaviest
    // measured batch is tens of milliseconds -- and it is the driver's own
    // watchdog interval, so a fence that has not signalled by then has
    // either met a TDR or is about to.
    for (int waited = 0;; ++waited) {
        if (WaitForSingleObject(fence_event_, 2000) == WAIT_OBJECT_0) return;
        if (device_lost(where)) return;
        // Still there, just slow: say so once and keep waiting, because
        // giving up on a live device would be worse than the stall.
        if (waited == 0)
            startup_log().push_back(std::make_pair(
                std::string("the GPU has been busy over 2 s in ") + (where ? where : "?"), 0.0));
    }
}

bool Renderer::create_swapchain(HWND hwnd, std::string& error) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    width_  = static_cast<UINT>(rc.right - rc.left);
    height_ = static_cast<UINT>(rc.bottom - rc.top);
    if (width_ == 0) width_ = 1;
    if (height_ == 0) height_ = 1;
    update_render_size();

    // Tearing has to be asked for here as well as at present time, and it is
    // the only way to measure past the refresh rate -- Present(0, 0) on a
    // flip-model swapchain still waits for the vertical blank. The first
    // flight measurement read a median of 16.66 ms, which is the refresh
    // interval to three figures and says nothing about headroom.
    {
        ComPtr<IDXGIFactory5> f5;
        if (SUCCEEDED(factory_.As(&f5))) {
            BOOL allow = FALSE;
            if (SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                  &allow, sizeof(allow)))) {
                tearing_ok_ = allow == TRUE;
            }
        }
    }

    DXGI_SWAP_CHAIN_DESC1 sd = {};
    if (const char* e = std::getenv("BIOMES_BACK_BUFFERS")) {
        const int n = std::atoi(e);
        if (n >= 2 && n <= int(kBackBuffers)) back_count_ = UINT(n);
    }
    sd.BufferCount = back_count_;
    sd.Width = width_;
    sd.Height = height_;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.SampleDesc.Count = 1;
    if (tearing_ok_) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForHwnd(queue_.Get(), hwnd, &sd,
                                                  nullptr, nullptr, &sc1);
    if (FAILED(hr)) { error = hr_text("CreateSwapChainForHwnd", hr); return false; }

    // The engine handles Alt+Enter itself later; DXGI's own handling resizes
    // behind the app's back and invalidates the RTVs without telling it.
    factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    hr = sc1.As(&swapchain_);
    if (FAILED(hr)) { error = hr_text("IDXGISwapChain3 query", hr); return false; }
    frame_ = 0;
    back_ = swapchain_->GetCurrentBackBufferIndex();

    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.NumDescriptors = back_count_;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_heap_));
    if (FAILED(hr)) { error = hr_text("CreateDescriptorHeap", hr); return false; }
    rtv_stride_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return true;
}

bool Renderer::create_rtvs(std::string& error) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < back_count_; ++i) {
        const HRESULT hr = swapchain_->GetBuffer(i, IID_PPV_ARGS(&targets_[i]));
        if (FAILED(hr)) { error = hr_text("GetBuffer", hr); return false; }
        device_->CreateRenderTargetView(targets_[i].Get(), nullptr, h);
        h.ptr += rtv_stride_;
    }
    return true;
}

bool Renderer::create_depth(std::string& error) {
    if (!dsv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.NumDescriptors = 1;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        const HRESULT hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsv_heap_));
        if (FAILED(hr)) { error = hr_text("CreateDescriptorHeap (dsv)", hr); return false; }
    }
    depth_.Reset();

    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = rw_;    // the RENDER size (ADR-024 phase 2)
    rd.Height = rh_;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    // Typeless, so the post chain can read it as R32_FLOAT.
    rd.Format = DXGI_FORMAT_R32_TYPELESS;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE cv = {};
    cv.Format = DXGI_FORMAT_D32_FLOAT;
    cv.DepthStencil.Depth = 1.0f;

    const HRESULT hr = device_->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_DEPTH_WRITE,
        &cv, IID_PPV_ARGS(&depth_));
    if (FAILED(hr)) { error = hr_text("CreateCommittedResource (depth)", hr); return false; }

    D3D12_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth_.Get(), &dv,
                                    dsv_heap_->GetCPUDescriptorHandleForHeapStart());
    return true;
}

// The sea's own pipeline. It needs the WORLD buffers, not just a camera: the
// vertex shader asks the shared field function how deep the water is, so the
// shoreline is the real one. Those are the same bindings the mesher's compute
// root signature uses -- b1 plus u11..u20 -- because it is literally the same
// header being included.
bool Renderer::create_water_pipeline(std::string& error) {
    if (!water_root_) {
        // A root CBV, not root constants. WaterConstants grew to 44 DWORDs
        // when the camera basis went in for the projected grid, and 44 plus a
        // CBV plus ten root UAVs is 66 against a 64 DWORD root signature --
        // CreateRootSignature returned E_INVALIDARG, the renderer failed to
        // initialise, and because that path ends in a modal message box the
        // headless run simply hung. A descriptor costs 2 DWORDs however big
        // the struct behind it is.
        D3D12_ROOT_PARAMETER params[14] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[0].Descriptor.ShaderRegister = 0;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].Descriptor.ShaderRegister = 1;
        for (UINT i = 0; i < 10; ++i) {
            params[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            params[2 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            params[2 + i].Descriptor.ShaderRegister = 11 + i;
        }
        // b2: the sun's cascades, so the trees' shade falls on the water and
        // its foam (water.hlsl sun_shade).
        params[13].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[13].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[13].Descriptor.ShaderRegister = 2;
        // Since the sea draws after the composite: t0 the lit scene's copy,
        // t1 depth's copy, t2 the sky-view table, t3 the aerial perspective,
        // t4 the mist -- one table from heap [3], the post chain's base.
        // The table is visible to every stage.
        // t8 the far terrain shadow, so a cliff between the sea and a low
        // sun takes the sun off the water as it does off the land.
        // t9 the haze's terrain shadow (atmosphere.hlsl's u_hs).
        // t10 the wakes (ADR-026 phase 1, Wakes): read by the vertex shader
        // too, which is why the table and the wrap sampler are visible to all.
        // t12 the FAR wakes' texture (phase 5, FarWakes).
        // t15 the cascades, at heap [0], so the table starts there.
        D3D12_DESCRIPTOR_RANGE wr[16] = {};
        const UINT w_heap[16] = {kWaterSceneSrv, kWaterDepthSrv, 10, 11, 32, OceanDetail::kSrvSlot, Clouds::kShadowSrv,
                                 kFoamSrv, FarShadow::kSrvVis, kHazeShadowSrv, Wakes::kSrvSlot, kWakeFineSrv,
                                 kFarWakeSrv, kWhiteSrv, Clouds::env_srv(kCloudWork), 0};
        for (UINT k = 0; k < 16; ++k) {
            wr[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            wr[k].NumDescriptors = 1;
            wr[k].BaseShaderRegister = k;
            wr[k].OffsetInDescriptorsFromTableStart = w_heap[k];
        }
        params[12].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[12].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[12].DescriptorTable.NumDescriptorRanges = 16;
        params[12].DescriptorTable.pDescriptorRanges = wr;
        D3D12_STATIC_SAMPLER_DESC ss[6] = {};
        ss[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        ss[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss[3].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        // s4 the cascades' comparison; s5 the foam's: ANISOTROPIC, since foam is
        // looked at along the water -- trilinear took the long axis' mip and
        // smeared the shore's into a flat pale sheet.
        ss[4].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        ss[4].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        ss[5].Filter = D3D12_FILTER_ANISOTROPIC;
        ss[5].MaxAnisotropy = 4;
        for (int k = 0; k < 6; ++k) {
            ss[k].AddressU = ss[k].AddressV = ss[k].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ss[k].MaxLOD = D3D12_FLOAT32_MAX;
            ss[k].ShaderRegister = k;
            ss[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        ss[2].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;   // the sky table wraps in azimuth
        ss[3].AddressU = ss[3].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;   // the ripples' tiles repeat
        ss[5].AddressU = ss[5].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        ss[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;   // ... and the wakes' window wraps, read per vertex

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 14;
        rsd.pParameters = params;
        rsd.NumStaticSamplers = 6;
        rsd.pStaticSamplers = ss;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> sig, sig_err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1,
                                                 &sig, &sig_err);
        if (FAILED(hr)) {
            error = "water root signature: ";
            error += sig_err ? static_cast<const char*>(sig_err->GetBufferPointer())
                             : hr_text("D3D12SerializeRootSignature", hr).c_str();
            return false;
        }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                          IID_PPV_ARGS(&water_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (water)", hr); return false; }
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kWaterShaderPath, "vs_main", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kWaterShaderPath, "ps_main", "ps_5_1", ps, error)) return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = water_root_.Get();
    pd.VS.pShaderBytecode = vs->GetBufferPointer();
    pd.VS.BytecodeLength  = vs->GetBufferSize();
    pd.PS.pShaderBytecode = ps->GetBufferPointer();
    pd.PS.BytecodeLength  = ps->GetBufferSize();
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // Both faces. A camera under the surface -- in a flooded cave mouth, or
    // simply swimming -- has to see the underside, and culling it would show
    // the sky through the sea.
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;

    // Opaque, onto the lit scene (post.hlsl's composite has run): the sea does
    // its own see-through -- the seabed from a copy of the scene, bent by the
    // waves and dimmed by the water -- so nothing is blended. It writes depth,
    // so TAA reprojects the water's surface and not the seabed under it.
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    // ...and the scene's MOTION target (scene_targets.h), static over the sea.
    pd.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN;
    pd.NumRenderTargets = 2;
    pd.RTVFormats[0] = kSceneFormat;
    pd.RTVFormats[1] = scene_targets::kMotion;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;

    ComPtr<ID3D12PipelineState> pso;
    const HRESULT hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (water)", hr); return false; }
    water_pso_ = pso;

    // The LOD fade state, one per frame in flight for the same reason as the
    // constant buffer below. kSlots float2s, rewritten every frame.
    if (!fade_buf_[0]) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = kSlots * 2 * sizeof(float);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (UINT i = 0; i < kFrameCount; ++i) {
            const HRESULT fh = device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr, IID_PPV_ARGS(&fade_buf_[i]));
            if (FAILED(fh)) { error = hr_text("CreateCommittedResource (fade)", fh); return false; }
            D3D12_RANGE none = {0, 0};
            fade_buf_[i]->Map(0, &none, &fade_cpu_[i]);
        }
    }

    // One constant buffer per frame in flight. A single buffer would be
    // rewritten by the CPU while the GPU was still reading the previous
    // frame's copy of it.
    if (!water_cb_[0]) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        // CBVs are 256-byte aligned: WaterConstants rounded up (1040 bytes since
        // the ships' hull masks).
        rd.Width = (sizeof(WaterConstants) + 255) & ~size_t(255);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (UINT i = 0; i < kFrameCount; ++i) {
            const HRESULT ch = device_->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr, IID_PPV_ARGS(&water_cb_[i]));
            if (FAILED(ch)) { error = hr_text("CreateCommittedResource (water cb)", ch); return false; }
            D3D12_RANGE none = {0, 0};
            water_cb_[i]->Map(0, &none, &water_cb_cpu_[i]);
        }
    }

    // The grid's indices. The POSITIONS come from SV_VertexID -- a vertex of a
    // regular grid knows where it is from its own id and needs no buffer --
    // but the triangles do not follow from an id, so they are uploaded once.
    if (!water_indices_) {
        const UINT n = kWaterCells + 1;
        std::vector<UINT> idx;
        idx.reserve(size_t(kWaterCells) * kWaterCells * 6);
        for (UINT z = 0; z < kWaterCells; ++z) {
            for (UINT x = 0; x < kWaterCells; ++x) {
                const UINT a = z * n + x, b = a + 1, c = a + n, d = c + 1;
                idx.push_back(a); idx.push_back(c); idx.push_back(b);
                idx.push_back(b); idx.push_back(c); idx.push_back(d);
            }
        }
        water_index_count_ = static_cast<UINT>(idx.size());
        const UINT64 bytes = UINT64(idx.size()) * 4;

        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = bytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        // An upload heap read straight by the input assembler. It is written
        // once and never again, so the extra copy into a default heap would
        // buy nothing.
        const HRESULT ih = device_->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr, IID_PPV_ARGS(&water_indices_));
        if (FAILED(ih)) { error = hr_text("CreateCommittedResource (water indices)", ih); return false; }

        void* mapped = nullptr;
        D3D12_RANGE none = {0, 0};
        water_indices_->Map(0, &none, &mapped);
        std::memcpy(mapped, idx.data(), size_t(bytes));
        water_indices_->Unmap(0, nullptr);

        water_ibv_.BufferLocation = water_indices_->GetGPUVirtualAddress();
        water_ibv_.SizeInBytes = static_cast<UINT>(bytes);
        water_ibv_.Format = DXGI_FORMAT_R32_UINT;
    }
    return true;
}

bool Renderer::create_mesh_pipeline(std::string& error) {
    if (!mesh_root_) {
        // 24 DWORDs of constants + four root SRVs at 2 each + the shadow CBV
        // (2) and its table (1) + the scans' sampler table (1) = 36 of the 64.
        D3D12_ROOT_PARAMETER params[8] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.Num32BitValues = sizeof(MeshConstants) / 4;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[1].Descriptor.ShaderRegister = 0;
        // Per-slot LOD cross-fade state, (mode, v) as Streamer::fill_visibility.
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[2].Descriptor.ShaderRegister = 1;
        // Visible to the vertex shader too since the canopy shell, which
        // lifts far terrain from the forest map (forest.hlsli).
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[3].Descriptor.ShaderRegister = 2;
        // The shadow table: the sun's map at heap [0], and since ADR-004 L3
        // the local lights' buffers and atlas at [24..28] (t20..t24).
        D3D12_DESCRIPTOR_RANGE sr[15] = {};
        // The near field's probe visibility volume (t30).
        sr[10].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[10].NumDescriptors = 1;
        sr[10].BaseShaderRegister = 30;
        sr[10].OffsetInDescriptorsFromTableStart = NearField::kSrvVis;
        // The building's surface cache (docs/adr-012 phase 0) at t31, the
        // register ADR-011 phase 3's cascade had. A RANGE in the table the
        // terrain root already binds, so it costs no root DWORD -- which
        // matters because a root signature that does not fit fails at init
        // and this one is shared by everything opaque.
        sr[11].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[11].NumDescriptors = 1;
        sr[11].BaseShaderRegister = 31;
        sr[11].OffsetInDescriptorsFromTableStart = kBuildLmSrv;
        // The player character's two texture arrays at [110..111] (t49..t50).
        sr[9].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[9].NumDescriptors = 2;
        sr[9].BaseShaderRegister = 49;
        sr[9].OffsetInDescriptorsFromTableStart = CharacterRenderer::kSrvA;
        // The forest map at [70..71] (t47..t48): the canopy shell.
        sr[8].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[8].NumDescriptors = 2;
        sr[8].BaseShaderRegister = 47;
        sr[8].OffsetInDescriptorsFromTableStart = ForestMap::kSrvA;
        sr[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[0].NumDescriptors = 1;
        sr[0].BaseShaderRegister = 8;
        // The terrain's scans at [67..69] (t44..t46): the two arrays and the
        // per-biome table. The terrain's table only.
        sr[7].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[7].NumDescriptors = 3;
        sr[7].BaseShaderRegister = 44;
        sr[7].OffsetInDescriptorsFromTableStart = ScanLibrary::kSrvAlbedo;
        sr[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[1].NumDescriptors = 5;
        sr[1].BaseShaderRegister = 20;
        sr[1].OffsetInDescriptorsFromTableStart = 24;
        // ADR-004 L6: the canopy map at [38] (t25).
        sr[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[2].NumDescriptors = 1;
        sr[2].BaseShaderRegister = 25;
        sr[2].OffsetInDescriptorsFromTableStart = 38;
        // [40..42] (t26..t28): DDGI's probes until hardware RT was removed
        // (rt-last); the range stays declared, nothing reads it.
        sr[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[3].NumDescriptors = 3;
        sr[3].BaseShaderRegister = 26;
        sr[3].OffsetInDescriptorsFromTableStart = 40;
        // ADR-004 L6: the screen-space bounce at [45] (t29).
        sr[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[4].NumDescriptors = 1;
        sr[4].BaseShaderRegister = 29;
        sr[4].OffsetInDescriptorsFromTableStart = 45;
        // ADR-004 L6: the heightfield GI at [48..52] (t38..t42).
        sr[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[5].NumDescriptors = 5;
        sr[5].BaseShaderRegister = 38;
        sr[5].OffsetInDescriptorsFromTableStart = 48;
        // The far terrain shadow at [65] (t43).
        sr[6].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[6].NumDescriptors = 1;
        sr[6].BaseShaderRegister = 43;
        sr[6].OffsetInDescriptorsFromTableStart = 65;
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        // CAUSTICS (ADR-026, caustics.hlsli): the ripple tiles (t32) and the
        // wakes (t33), last frame's, under the water.
        sr[12].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[12].NumDescriptors = 1;
        sr[12].BaseShaderRegister = 32;
        sr[12].OffsetInDescriptorsFromTableStart = OceanDetail::kSrvSlot;
        sr[13].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[13].NumDescriptors = 1;
        sr[13].BaseShaderRegister = 33;
        sr[13].OffsetInDescriptorsFromTableStart = Wakes::kSrvSlot;
        sr[14].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[14].NumDescriptors = 1;
        sr[14].BaseShaderRegister = 34;
        sr[14].OffsetInDescriptorsFromTableStart = kWakeFineSrv;   // the fine wakes
        params[4].DescriptorTable.NumDescriptorRanges = 15;
        params[4].DescriptorTable.pDescriptorRanges = sr;
        // Each vertex's surface material (ADR-004 L1), parallel to t0.
        params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[5].Descriptor.ShaderRegister = 2;
        // Each vertex's material weights, for the scans (scan_library.h).
        params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[6].Descriptor.ShaderRegister = 3;
        D3D12_STATIC_SAMPLER_DESC cmp = {};
        cmp.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        cmp.AddressU = cmp.AddressV = cmp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        cmp.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;   // outside: lit
        cmp.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        cmp.MaxLOD = D3D12_FLOAT32_MAX;
        cmp.ShaderRegister = 1;
        cmp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        // s3: the lit pipelines' linear sampler (shadow.hlsli g_gi_linear), visible to the vertex
        // shaders too -- trees and grass read the probes per vertex.
        D3D12_STATIC_SAMPLER_DESC lin = {};
        lin.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        lin.AddressU = lin.AddressV = lin.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        lin.MaxLOD = D3D12_FLOAT32_MAX;
        lin.ShaderRegister = 3;
        lin.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        // s4: the shadow filter's blocker search reads raw depths (shadow.hlsli).
        D3D12_STATIC_SAMPLER_DESC pt = {};
        pt.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        pt.AddressU = pt.AddressV = pt.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        pt.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        pt.MaxLOD = D3D12_FLOAT32_MAX;
        pt.ShaderRegister = 4;
        pt.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        // s5: the scans, anisotropic and wrapping -- a TABLE into the sampler
        // heap, not a static sampler, so the Graphics option's anisotropy is
        // live (scan_sampler()). One DWORD: 36 of the 64.
        D3D12_DESCRIPTOR_RANGE scan_range = {};
        scan_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        scan_range.NumDescriptors = 1;
        scan_range.BaseShaderRegister = 5;
        params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[7].DescriptorTable.NumDescriptorRanges = 1;
        params[7].DescriptorTable.pDescriptorRanges = &scan_range;
        const D3D12_STATIC_SAMPLER_DESC samplers[3] = {cmp, lin, pt};

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 8;
        rsd.pParameters = params;
        rsd.NumStaticSamplers = 3;
        rsd.pStaticSamplers = samplers;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> sig, sig_err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1,
                                                 &sig, &sig_err);
        if (FAILED(hr)) {
            error = "mesh root signature: ";
            error += sig_err ? static_cast<const char*>(sig_err->GetBufferPointer())
                             : hr_text("D3D12SerializeRootSignature", hr).c_str();
            return false;
        }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                          IID_PPV_ARGS(&mesh_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (mesh)", hr); return false; }

        // One indirect argument per slot, so the entire resident world is one
        // ExecuteIndirect. No root argument changes between slots, so the
        // signature needs no root signature of its own.
        D3D12_INDIRECT_ARGUMENT_DESC arg = {};
        arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC csd = {};
        csd.ByteStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
        csd.NumArgumentDescs = 1;
        csd.pArgumentDescs = &arg;
        hr = device_->CreateCommandSignature(&csd, nullptr, IID_PPV_ARGS(&cmd_sig_));
        if (FAILED(hr)) { error = hr_text("CreateCommandSignature", hr); return false; }
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kMeshShaderPath, "vs_main", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kMeshShaderPath, "ps_main", "ps_5_1", ps, error)) return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root_.Get();
    pd.VS.pShaderBytecode = vs->GetBufferPointer();
    pd.VS.BytecodeLength = vs->GetBufferSize();
    pd.PS.pShaderBytecode = ps->GetBufferPointer();
    pd.PS.BytecodeLength = ps->GetBufferSize();
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // Back-face culling on purpose. The kernel winds its quads according to
    // which end of the edge is solid, and culling is what makes a winding
    // mistake visible as holes instead of hiding it behind a correct-looking
    // image lit from the wrong side.
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pd.RasterizerState.FrontCounterClockwise = FALSE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    // The scene's three targets: direct, ambient and the puddle mask
    // (scene_out.hlsli).
    scene_targets::declare(pd);   // direct, ambient, the puddle mask, motion
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;

    ComPtr<ID3D12PipelineState> pso;
    HRESULT hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (mesh)", hr); return false; }

    // The depth prepass (record_scene): depth only, through ps_depth's LOD
    // fade clip; then the colour pass over that depth with EQUAL and no
    // depth write, so each terrain pixel is shaded once. Both from the main
    // pipeline's description, so culling and the vertex shader are the same.
    ComPtr<ID3D12PipelineState> eq, prepass;
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC q = pd;
        q.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        q.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        hr = device_->CreateGraphicsPipelineState(&q, IID_PPV_ARGS(&eq));
        if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (mesh, equal)", hr); return false; }
        ComPtr<ID3DBlob> ps_depth;
        if (!compile_shader(kMeshShaderPath, "ps_depth", "ps_5_1", ps_depth, error)) return false;
        q = pd;
        q.PS.pShaderBytecode = ps_depth->GetBufferPointer();
        q.PS.BytecodeLength = ps_depth->GetBufferSize();
        q.NumRenderTargets = 0;
        for (UINT k = 0; k < 5; ++k) q.RTVFormats[k] = DXGI_FORMAT_UNKNOWN;
        hr = device_->CreateGraphicsPipelineState(&q, IID_PPV_ARGS(&prepass));
        if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (mesh, prepass)", hr); return false; }
    }

    // The same mesh as wireframe, for drawing over the raymarch. Depth off and
    // no culling: the point is to see where the edges land relative to the
    // marched surface, including the far side.
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D12PipelineState> wire;
    hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&wire));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (wire)", hr); return false; }

    // The terrain as a shadow caster: the same vertex shader under the
    // light's view, depth only. No culling -- a thin ridge seen edge-on from
    // the sun must still cast -- and a slope-scaled bias for acne.
    pd.PS.pShaderBytecode = nullptr;
    pd.PS.BytecodeLength = 0;
    pd.NumRenderTargets = 0;
    pd.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
    pd.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
    pd.RTVFormats[2] = DXGI_FORMAT_UNKNOWN;
    pd.RTVFormats[3] = DXGI_FORMAT_UNKNOWN;
    pd.RTVFormats[4] = DXGI_FORMAT_UNKNOWN;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.SlopeScaledDepthBias = 2.0f;
    pd.RasterizerState.DepthBiasClamp = 0.002f;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    ComPtr<ID3D12PipelineState> shadow;
    hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&shadow));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (terrain shadow)", hr); return false; }
    // ... and for the SUN'S CASCADES, the same with depth CLAMPED instead of
    // clipped ("pancaking"). A cascade's box reaches only kShadowBack towards
    // the sun past its own sphere, and the terrain that shadows a low sun is
    // often kilometres off: at 18:08 the wall's crest, 1.45 km up-sun of the
    // spawn and 12 degrees over it against an 8 degree sun, lay in front of
    // every near plane, so the spawn stood in full sun under a cliff that
    // should have hidden it. Clamped to depth 0, anything up-sun of the box
    // is in front of every receiver in it -- which is exactly what it is --
    // and still casts. Orthographic only: the local lights' cube faces keep
    // `shadow`, where a perspective near plane must still clip.
    pd.RasterizerState.DepthClipEnable = FALSE;
    ComPtr<ID3D12PipelineState> cascade;
    hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&cascade));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (terrain cascade)", hr); return false; }
    pd.RasterizerState.DepthClipEnable = TRUE;

    // The terrain from above, for the heightfield GI (height_gi.h): the same
    // vertex shader, its albedo into one RGBA16F target, depth kept. No
    // culling: the top-down matrix mirrors one axis.
    ComPtr<ID3DBlob> ps_top;
    if (!compile_shader(kMeshShaderPath, "ps_top", "ps_5_1", ps_top, error)) return false;
    pd.PS.pShaderBytecode = ps_top->GetBufferPointer();
    pd.PS.BytecodeLength = ps_top->GetBufferSize();
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RasterizerState.SlopeScaledDepthBias = 0.0f;
    pd.RasterizerState.DepthBiasClamp = 0.0f;
    ComPtr<ID3D12PipelineState> top;
    hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&top));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (terrain top-down)", hr); return false; }

    if (ready_) wait_for_gpu();
    mesh_pso_ = pso;
    mesh_eq_pso_ = eq;
    mesh_prepass_pso_ = prepass;
    mesh_wire_pso_ = wire;
    mesh_shadow_pso_ = shadow;
    mesh_cascade_pso_ = cascade;
    mesh_top_pso_ = top;
    return true;
}

// What the quality level sets. The atlas is the biggest cascade, since
// they share one array's slices.
void Renderer::apply_shadow_quality(int q) {
    if (q < 0) q = 0;
    if (q > 4) q = 4;
    shadow_quality_ = q;
    shadow_atlas_ = 0;
    // BIOMES_CASCADE_RES="a,b,c,d" overrides the level, for tuning the mix:
    // what the near cascade costs and what the far ones are worth are very
    // different questions, and the levels are a guess until swept.
    // BIOMES_C0_SPLIT=<m> overrides cascade 0's far edge, for sweeping it.
    static const char* split_env = std::getenv("BIOMES_C0_SPLIT");
    cascade_split0_ = kCascadeSplit0ByQuality[q];
    if (split_env && *split_env) {
        const float v = float(std::atof(split_env));
        if (v >= 4.0f && v <= 90.0f) cascade_split0_ = v;
    }
    static const char* mix = std::getenv("BIOMES_CASCADE_RES");
    const char* p = mix;
    for (UINT c = 0; c < kCascades; ++c) {
        UINT r = kCascadeResByQuality[q][c];
        if (p && *p) {
            const UINT v = UINT(std::atoi(p));
            if (v >= 256u && v <= 16384u) r = v;
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
        cascade_res_[c] = r;
        if (r > shadow_atlas_) shadow_atlas_ = r;
    }
}

// The atlas and its views. Called at init and again whenever the quality
// changes; the SRV is rewritten in place at heap [0], so nothing that binds
// the table has to know.
bool Renderer::create_shadow_map(std::string& error) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = shadow_atlas_;
    rd.Height = shadow_atlas_;
    rd.DepthOrArraySize = kCascades;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R32_TYPELESS;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE cv = {};
    cv.Format = DXGI_FORMAT_D32_FLOAT;
    cv.DepthStencil.Depth = 1.0f;
    // Starts readable: every frame begins with it a shader resource, so a
    // frame that skips the shadow pass still binds a valid (cleared) map.
    // Made into a temporary first: a level the card cannot hold must leave
    // the old atlas and its views exactly as they were.
    ComPtr<ID3D12Resource> made;
    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv,
                                                  IID_PPV_ARGS(&made));
    if (FAILED(hr)) { error = hr_text("shadow map", hr); return false; }
    shadow_map_ = made;

    if (!shadow_dsv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hd.NumDescriptors = kCascades;
        hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&shadow_dsv_heap_));
        if (FAILED(hr)) { error = hr_text("shadow dsv heap", hr); return false; }
    }
    const UINT dinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    for (UINT c = 0; c < kCascades; ++c) {
        D3D12_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        dv.Texture2DArray.FirstArraySlice = c;
        dv.Texture2DArray.ArraySize = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = shadow_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(c) * dinc;
        device_->CreateDepthStencilView(shadow_map_.Get(), &dv, h);
    }
    if (srv_heap_) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2DArray.MipLevels = 1;
        sd.Texture2DArray.ArraySize = kCascades;
        device_->CreateShaderResourceView(shadow_map_.Get(), &sd,
                                          srv_heap_->GetCPUDescriptorHandleForHeapStart());
    }
    for (UINT c = 0; c < kCascades; ++c) cascade_valid_[c] = false;
    return true;
}

// Live, from the options screen or --shadow-quality. The GPU may still be
// reading the old atlas, so wait before it goes.
void Renderer::set_shadow_quality(float q) {
    const int want = int(q + (q < 0.0f ? -0.5f : 0.5f));
    if (!device_) { apply_shadow_quality(want); return; }   // before init: the level is all there is to set
    if (want == shadow_quality_) return;
    const int had = shadow_quality_;
    apply_shadow_quality(want);
    wait_for_gpu();
    std::string err;
    if (!create_shadow_map(err)) {
        // The card would not hold it. The old atlas and its views are
        // untouched, so go back to the level that describes them rather
        // than leave the viewport bigger than the map it draws into.
        apply_shadow_quality(had);
    }
}

// Live too, and for the same reason with the GPU idle.
void Renderer::set_cloud_quality(float q) {
    const int want = int(q + 0.5f);
    if (want == clouds_.quality()) return;
    clouds_.set_quality(want);
    if (!device_ || !clouds_.ready()) return;   // init makes them at this quality
    wait_for_gpu();
    std::string ignored;
    clouds_.resize(rw_, rh_, ignored);
}

bool Renderer::create_shadow_resources(std::string& error) {
    // Settle the level first: the members start at medium, but the level
    // decides the atlas, and BIOMES_CASCADE_RES can override the mix.
    apply_shadow_quality(shadow_quality_);
    // The atlas and its DSVs; its SRV is written once the shared heap below
    // exists, and again by create_shadow_map whenever the quality changes.
    if (!create_shadow_map(error)) return false;
    HRESULT hr = S_OK;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    // [0] shadow, [1..2] impostor atlases, [3..11] post SRVs (the last two the
    // sky-view table and the aerial-perspective volume), [12..15] post UAVs,
    // [16..17] the atmosphere's static tables, [18..19] its per-frame UAVs,
    // [24..28] the local lights (L3): lights, cluster counts and items, the
    // shadow atlas and its faces -- reached by every lit pipeline through a
    // second range of the table that starts at the sun's map, [0];
    // [29..35] the mist (L4): its map, two inject volumes (this frame's and
    // last's, swapping), the integrated volume, and their UAVs.
    hd.NumDescriptors = kHeapSlots;   // [79..80] the sea's copies; [48..61] the heightfield GI (L6), [64..66] the far terrain shadow, [72..77] the RT shadow's denoiser
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srv_heap_));
    if (FAILED(hr)) { error = hr_text("shared srv heap", hr); return false; }
    // The scans' samplers (s5 on the terrain's and the trees' root
    // signatures): one per anisotropy level, trilinear then 2x to 16x, made
    // once and never written again, so the option only moves a table
    // pointer -- no frame in flight ever sees a sampler change under it.
    {
        D3D12_DESCRIPTOR_HEAP_DESC sh = {};
        sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
        sh.NumDescriptors = kScanSamplers;
        sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device_->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&sampler_heap_));
        if (FAILED(hr)) { error = hr_text("scan sampler heap", hr); return false; }
        sampler_inc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        write_scan_samplers();
    }
    shader_heaps().srv = srv_heap_.Get();
    shader_heaps().sampler = sampler_heap_.Get();
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2DArray.MipLevels = 1;
    sd.Texture2DArray.ArraySize = kCascades;
    device_->CreateShaderResourceView(shadow_map_.Get(), &sd, srv_heap_->GetCPUDescriptorHandleForHeapStart());

    for (UINT f = 0; f < kFrameCount; ++f) {
        D3D12_HEAP_PROPERTIES up = {};
        up.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = 2048;   // ShadowConstants is 1056 bytes since the motion vectors' matrices
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr = device_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                              IID_PPV_ARGS(&shadow_cb_[f]));
        if (FAILED(hr)) { error = hr_text("shadow cb", hr); return false; }
        shadow_cb_[f]->Map(0, nullptr, &shadow_cb_cpu_[f]);
        std::memset(shadow_cb_cpu_[f], 0, 2048);
    }
    return true;
}

// One orthographic view down the sun per cascade, fitted to a sphere round
// that cascade's slice of the view frustum. The sphere's radius depends only
// on the split distances and the lens, so it never changes size as the camera
// turns; its centre is snapped to whole shadow texels in light space, so a
// static shadow edge stays on the same texels instead of crawling as the
// camera moves.
void Renderer::cascades_due(bool due[]) const {
    const unsigned long long f = post_frame_;
    due[0] = true;
    due[1] = (f & 1u) == 0u;
    due[2] = (f & 3u) == 1u;
    due[3] = (f & 3u) == 3u;
    for (UINT c = 0; c < kCascades; ++c) if (!cascade_valid_[c]) due[c] = true;
}

void Renderer::compute_cascades(const ViewConstants& view, const bool due[]) {
    // The key light: the sun, or the moon at night (sky.cpp).
    float L[3] = {sky_frame_.key_dir[0], sky_frame_.key_dir[1], sky_frame_.key_dir[2]};
    {
        const float l = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        for (int k = 0; k < 3; ++k) L[k] /= l;
    }
    // right = normalize(cross(Y, L)), up = cross(L, right)
    float R[3] = {L[2], 0.0f, -L[0]};
    {
        const float l = std::sqrt(R[0] * R[0] + R[2] * R[2]);
        R[0] /= l; R[2] /= l;
    }
    const float U[3] = {L[1] * R[2] - L[2] * R[1], L[2] * R[0] - L[0] * R[2], L[0] * R[1] - L[1] * R[0]};
    const float diag = view.tan_half_fov * std::sqrt(1.0f + view.aspect * view.aspect);
    // The texel grid is pinned to a point NEAR THE CAMERA. Snapped from the
    // world's origin, as it was, the light turning by a hair swung the grid by
    // the whole distance out -- several texels at 500 m -- so each move of the
    // sun redrew every shadow at a phase of its own, and leaves flickered.
    // Pinned here it slides by millimetres.
    static const bool old_pin = std::getenv("BIOMES_NO_SHADOW_PIN") != nullptr;
    for (int k = 0; k < 3; ++k) {
        if (std::fabs(view.cam_pos[k] - shadow_pin_[k]) <= 48.0f) continue;
        for (int j = 0; j < 3; ++j) shadow_pin_[j] = view.cam_pos[j];
        break;
    }
    const float P[3] = {old_pin ? 0.0f : shadow_pin_[0], old_pin ? 0.0f : shadow_pin_[1], old_pin ? 0.0f : shadow_pin_[2]};
    const float pr = P[0] * R[0] + P[1] * R[1] + P[2] * R[2], pu = P[0] * U[0] + P[1] * U[1] + P[2] * U[2];
    for (UINT c = 0; c < kCascades; ++c) {
        if (!due[c]) continue;
        const float n = cascade_split(c, cascade_split0_), f = cascade_split(c + 1, cascade_split0_);
        const float rn = n * diag, rf = f * diag;
        float zc = ((f * f + rf * rf) - (n * n + rn * rn)) / (2.0f * (f - n));
        if (zc > f) zc = f;
        if (zc < n) zc = n;
        float r = std::sqrt((zc - n) * (zc - n) + rn * rn);
        const float rf2 = std::sqrt((f - zc) * (f - zc) + rf * rf);
        if (rf2 > r) r = rf2;
        // The time-sliced far cascades (redrawn every fourth frame) are fitted
        // round the CAMERA, not the view's slice: a quick turn between redraws
        // would otherwise leave the slice outside a map fitted to the old
        // direction. Coarser texels (0.19 m, 0.78 m), but no turn can break it;
        // 8 m of margin for travel between redraws.
        if (c >= 2u) {
            zc = 0.0f;
            r = f + 8.0f;
        }
        r = std::ceil(r * 1.02f);
        float ctr[3];
        for (int k = 0; k < 3; ++k) ctr[k] = view.cam_pos[k] + view.cam_fwd[k] * zc;
        const float texel = 2.0f * r / float(cascade_res_[c]);
        float cx = (ctr[0] - P[0]) * R[0] + (ctr[1] - P[1]) * R[1] + (ctr[2] - P[2]) * R[2];
        float cy = (ctr[0] - P[0]) * U[0] + (ctr[1] - P[1]) * U[1] + (ctr[2] - P[2]) * U[2];
        const float gx = std::floor(cx / texel), gy = std::floor(cy / texel);
        cx = pr + gx * texel;
        cy = pu + gy * texel;
        const float cz = -(ctr[0] * L[0] + ctr[1] * L[1] + ctr[2] * L[2]);
        const float zn = cz - r - kShadowBack, zf = cz + r + 20.0f;
        const float range = zf - zn;
        Cascade& cs = cascades_[c];
        float* m = cs.vp;
        for (int k = 0; k < 16; ++k) m[k] = 0.0f;
        for (int i = 0; i < 3; ++i) {
            m[i * 4 + 0] = R[i] / r;
            m[i * 4 + 1] = U[i] / r;
            m[i * 4 + 2] = -L[i] / range;
        }
        m[12] = -cx / r;
        m[13] = -cy / r;
        m[14] = -zn / range;
        m[15] = 1.0f;
        cs.texel = texel;
        cs.depth_range = range;
        // Rows run DOWN the map, against the light's up.
        cs.grid[0] = old_pin ? 0u : unsigned(int(gx)) & 4095u;
        cs.grid[1] = old_pin ? 0u : unsigned(-int(gy)) & 4095u;
        for (int k = 0; k < 3; ++k) { cs.right[k] = R[k]; cs.up[k] = U[k]; }
        // Planes, as in tree culling: dot(n, p) + d >= 0 inside.
        float col[4][4];
        for (int cc = 0; cc < 4; ++cc) for (int rr = 0; rr < 4; ++rr) col[cc][rr] = m[rr * 4 + cc];
        for (int k = 0; k < 4; ++k) {
            cs.planes[0][k] = col[3][k] + col[0][k];
            cs.planes[1][k] = col[3][k] - col[0][k];
            cs.planes[2][k] = col[3][k] + col[1][k];
            cs.planes[3][k] = col[3][k] - col[1][k];
            cs.planes[4][k] = col[2][k];
            cs.planes[5][k] = col[3][k] - col[2][k];
        }
        for (int p = 0; p < 6; ++p) {
            const float l = std::sqrt(cs.planes[p][0] * cs.planes[p][0] + cs.planes[p][1] * cs.planes[p][1] +
                                      cs.planes[p][2] * cs.planes[p][2]);
            if (l > 0.0f) for (int k = 0; k < 4; ++k) cs.planes[p][k] /= l;
        }
    }
}

// A BODY HAS NO LIGHTMAP (2026-12-05, a player: "player character is too
// bright when indoors"). Every wall of a room takes its sky and bounce
// through the surface cache, and the room's AIR through the camera's
// enclosure, but the character shader asked `ambient_light` -- the open
// field's answer -- so a player in a sealed hut was lit like the meadow
// outside while dark vision held the eye seven stops under that meadow. The
// same 32-ray cast against the pieces' own boxes, at the body's middle, is
// the scalar the body's sky and bounce are multiplied by, and the lamps'
// light on it is added the way a wall adds it. One point for the whole
// body: a body is the size of the air's question, not of a surface's.
void Renderer::light_bodies(const ViewConstants& view) {
    player_room_[0] = 1.0f;
    player_room_[1] = player_room_[2] = player_room_[3] = 0.0f;
    body_room_ms_ = 0.0f;
    if (!body_room_ || !character_.can_draw() || build_field_.boxes() == 0) return;
    const auto t0 = std::chrono::steady_clock::now();
    const UINT frame = UINT(frame_);
    const UINT n = character_.bodies(frame);
    for (UINT b = 0; b < n; ++b) {
        float p[3];
        if (!character_.body_point(frame, b, p)) continue;
        // A creature past the gather has no boxes near it worth casting
        // against; it keeps the open air's light.
        const float dx = p[0] - view.cam_pos[0], dy = p[1] - view.cam_pos[1], dz = p[2] - view.cam_pos[2];
        if (b > 0 && dx * dx + dy * dy + dz * dz > (BuildField::kGather + 8.0f) * (BuildField::kGather + 8.0f))
            continue;
        // Turns of the ray set, averaged: the player's from the environment
        // for the sweep (BIOMES_BODY_TURNS), a creature's fewer.
        static const char* bt_env = std::getenv("BIOMES_BODY_TURNS");
        static const int kBodyTurns = bt_env ? (std::max)(1, std::atoi(bt_env)) : 8;
        float open, emit[3], dir[3];
        build_field_.body_light(p, b == 0 ? kBodyTurns : 4, build_floor_, open, emit, dir);
        for (int k = 0; k < 3; ++k) emit[k] *= build_emit_;   // the lamps' gain, 0 with --no-build-emit
        character_.set_body_light(frame, b, open, emit, dir);
        if (b == 0) {
            player_room_[0] = open;
            for (int k = 0; k < 3; ++k) player_room_[1 + k] = emit[k];
        }
    }
    body_room_ms_ = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void Renderer::record_shadows(const ViewConstants& view) {
    ShadowConstants sc = {};
    sc.res = float(shadow_atlas_);
    for (int k = 0; k < 3; ++k) sc.cam[k] = view.cam_pos[k];
    for (UINT c = 0; c < kCascades; ++c) sc.split[c] = cascade_split(c + 1, cascade_split0_);
    const bool on = shadows_on_ && mode_ != Mode::Wireframe;
    if (!on) sc.res = -sc.res;
    sc.shadow_frame[0] = float(post_frame_ % 1024u);
    // Parallax on the scans (pom.hlsli): 0 off, else the depth multiplier.
    sc.shadow_frame[1] = pom_on_ ? pom_depth_ : 0.0f;
    sc.shadow_frame[2] = 0.0f;   // the first cascade drawn (was 2 under RT shadows; rt-last)
    // Which rotation the PCSS taps are turned by (shadow.hlsli): 2, per
    // pixel, so TAA can average the estimate's error. 0 is the old
    // per-texel rotation and 1 the fixed one, for the A/B.
    static const char* pcss_env = std::getenv("BIOMES_PCSS");
    sc.shadow_frame[3] = pcss_mode_ >= 0 ? float(pcss_mode_) : (pcss_env ? float(std::atoi(pcss_env)) : 2.0f);
    far_.constants(on && far_on_, sc.far_map);
    if (forest_.ready() && forest_on_ && trees_on_) {
        sc.forest[0] = sc.forest[1] = -0.5f * forest_.extent();
        sc.forest[2] = forest_.extent();
        sc.forest[3] = 1.0f;
        // The shell is whole by the time the trees have gone: from 75% of
        // their draw distance to 100% (their own fade is the last 12%). Coming
        // in from 88% to 130% left a pale band past the trees where neither
        // was at full strength.
        sc.forest2[0] = 0.75f * tree_settings_.max_dist;
        sc.forest2[1] = 1.00f * tree_settings_.max_dist;
    }
    if (sc.far_map[3] > 0.5f && std::getenv("BIOMES_FAR_DBG")) sc.far_map[3] = 2.0f;   // the far map in place of the cascades, to judge it
    // The swash, for the wet sand (mesh.hlsl): the same water the sea draws.
    for (int k = 0; k < 4; ++k) {
        sc.swash_a[k] = swash_.amp[k];
        sc.swash_b[k] = swash_.amp[4 + k];
    }
    sc.swash[0] = world_.params().sea_level;
    sc.swash[1] = swash_.runup;
    sc.swash[2] = view.time;
    sc.swash[3] = water_ ? 1.0f : 0.0f;
    // The wet world (C4). The ripples' clock wraps every 1000 s: their phase
    // is a fraction of a second, and float time loses it hours in.
    wetness(sc.wet[0], sc.wet[1]);
    sc.wet[2] = rain_intensity();
    sc.wet[3] = float(std::fmod(double(view.time), 1000.0));
    // Bare ground past the near field (GroundLook, mesh.hlsl).
    sc.look[0] = ground_look_.variation;
    sc.look[1] = ground_look_.fade[0];
    sc.look[2] = (std::max)(ground_look_.fade[1], ground_look_.fade[0] + 1.0f);
    sc.look3[0] = ground_look_.hex ? 1.0f : 0.0f;
    sc.look3[1] = ground_look_.far_detail;
    sc.look3[2] = (std::max)(ground_look_.far_scale, 1.0f);
    // Rock (RockLook, mesh.hlsl).
    sc.look[3] = float(std::tan((std::min)((std::max)(rock_look_.hex_turn_deg, 0.0f), 89.0f) * 3.14159265 / 180.0));
    sc.look3[3] = rock_look_.hex ? 1.0f : 0.0f;
    sc.look4[0] = (std::max)(rock_look_.far_share, 0.0f);
    sc.look4[1] = (std::max)(rock_look_.far_scale, 1.0f);
    sc.look4[2] = rock_look_.far_fade[0];
    sc.look4[3] = (std::max)(rock_look_.far_fade[1], rock_look_.far_fade[0] + 1.0f);
    // Lightning (C5).
    if (strike_.active) {
        for (int k = 0; k < 3; ++k) sc.flash[k] = strike_.flash_pt[k];
        sc.flash[3] = strike_.candela;
    }
    sc.flash_col[0] = 0.85f; sc.flash_col[1] = 0.9f; sc.flash_col[2] = 1.0f;
    fill_light(sc.light);
    // view_proj_ and cur_cam_ are still LAST frame's here: record_scene sets
    // this frame's after the shadows. Last frame's cs_ssgi used them.
    std::memcpy(sc.prev_vp, view_proj_, sizeof sc.prev_vp);
    // MOTION VECTORS (motion.hlsli). Both matrices take a point relative to
    // THIS frame's camera, so a static point goes through both with the same
    // small numbers. Now: the unjittered lens at the origin. Last frame:
    // last frame's unjittered view-projection (prev_vp_d_, world space,
    // double) behind a translation by this frame's camera -- composed in
    // double, so nothing kilometres long is ever rounded in float.
    {
        ViewConstants vr = view;
        vr.cam_pos[0] = vr.cam_pos[1] = vr.cam_pos[2] = 0.0f;
        double now[16];
        build_view_proj(vr, now);
        double prev[16];
        if (motion_prev_valid_) {
            double t[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
                            double(view.cam_pos[0]), double(view.cam_pos[1]), double(view.cam_pos[2]), 1};
            mat_mul(t, prev_vp_d_, prev);
        } else {
            std::memcpy(prev, now, sizeof prev);   // the first frame: no motion
        }
        for (int i = 0; i < 16; ++i) {
            sc.mv_now[i] = float(now[i]);
            sc.mv_prev[i] = float(prev[i]);
        }
        motion_dt_ = motion_prev_valid_ ? (std::max)(float(view.time) - motion_prev_time_, 0.0f) : 0.0f;
        sc.mv[0] = (motion_on_ && mode_ != Mode::Wireframe) ? 1.0f : 0.0f;
        sc.mv[1] = motion_dt_;
    }
    for (int k = 0; k < 3; ++k) sc.prev_cam[k] = cur_cam_[k];
    sc.prev_cam[3] = (ssgi_on_ && ssgi_valid_ && mode_ != Mode::Wireframe) ? 1.0f : 0.0f;
    // BIOMES_SSGI_DBG: the ambient is the screen-space bounce alone (1), and
    // without the reprojection's depth check (2).
    static const bool ssgi_dbg = std::getenv("BIOMES_SSGI_DBG") != nullptr;
    hfgi_.constants(hfgi_on_ && mode_ != Mode::Wireframe && !gi_dbg_hf_off(), sc.hf);
    // Under the top surface; it answers through the heightfield's reader, so it needs it.
    // BIOMES_NF_NOREAD: the near field updates but no shader reads it (cost A/B).
    static const bool nf_noread = std::getenv("BIOMES_NF_NOREAD") != nullptr;
    near_.constants(near_on_ && hfgi_on_ && mode_ != Mode::Wireframe && !gi_dbg_hf_off() && !nf_noread, sc.near_field);
    if (ssgi_dbg && sc.prev_cam[3] > 0.5f) sc.prev_cam[3] = std::atoi(std::getenv("BIOMES_SSGI_DBG")) == 2 ? 3.0f : 2.0f;
    std::memcpy(sc.cluster, cluster_consts_, sizeof sc.cluster);
    sc.cluster[2][3] = 0.0f;   // l_cam_fwd.w: was "RT shadows on" (shadow.hlsli)
    sc.fill[0] = local_fill_;
    sc.fill[1] = local_fill_reach_;
    sc.fire[0] = fire_gain();
    sc.shadow2[0] = shadow_normal_offset_;
    sc.shadow2[1] = shadow_bias_;
    // What the player has built darkens the sky term AND the bounce, through
    // the same hook (build_gi.h). The pieces are no longer voxelised into
    // the near field or the sky-access flood at all: a 1 m lattice cannot
    // represent a doorway, which is measured in that header.
    // CAUSTICS (ADR-026): the sun focused on what lies under the water, from
    // LAST frame's wakes and ripple tiles (they are made in record_water,
    // after the scene). Only once each has been written and left readable.
    {
        const Wakes::Tuning& wt = wakes_.tuning();
        const bool on = caustics_on_ && water_ && mode_ != Mode::Wireframe && wt.caustics > 0.0f;
        sc.caus[0] = world_.params().sea_level;
        sc.caus[1] = wt.caustics;
        // The wind's ripples, as the sea's shader weighs them: no capillary
        // ripples under ~1.2 m/s of mean wind, grown by ~3.8.
        const float u = tree_settings_.wind_v[2];
        const float rk = u <= 1.2f ? 0.0f : (u >= 3.8f ? 1.0f : (u - 1.2f) / 2.6f);
        sc.caus[2] = (detail_on_ && ocean_.readable()) ? rk * rk * (3.0f - 2.0f * rk) : 0.0f;
        sc.caus[3] = on ? 1.0f : 0.0f;
        if (on && wakes_.live() && wakes_.readable()) {
            float c[2];
            wakes_.centre(c);
            sc.caus_wake[0] = c[0];
            sc.caus_wake[1] = c[1];
            sc.caus_wake[2] = 1.0f / wakes_.extent();
            sc.caus_wake[3] = 1.0f;
        }
        if (on && wakes_fine_.live() && wakes_fine_.readable()) {
            float c[2];
            wakes_fine_.centre(c);
            sc.caus_fine[0] = c[0];
            sc.caus_fine[1] = c[1];
            sc.caus_fine[2] = 1.0f / wakes_fine_.extent();
            sc.caus_fine[3] = 1.0f;
        }
    }
    build_cam_enclosure_ = 1.0f;
    const bool build_gi_on = structures_ != nullptr && build_gi_ && mode_ != Mode::Wireframe;
    // ADR-011 PHASE 4: ONE GATHER, AND THE NEAR FIELD IS WHAT READS IT.
    // The boxes still come from build_field_, which is no longer a field at
    // all -- it keeps the gather, the cap reporting and the CPU's own
    // evaluation of the same arithmetic (the camera's enclosure for the
    // AIR, and what --build-test asserts), and its volumes, its shader and
    // its per-pixel reader are gone.
    const size_t build_boxes = build_field_.gather(build_gi_on ? structures_ : nullptr,
                                                   view.cam_pos, post_frame_);
    if (build_boxes > 0) {
        // THE AIR IN A ROOM IS NOT A SURFACE, and a field over the volume
        // cannot be fetched for it: the mist and the haze are lit by the
        // share of open sky AT THE EYE (cam_sky, the heightfield GI's
        // geometric one), and a hut stands in the open where that is 1.
        // Without this a sealed hut metered 107 nits against 466 not told --
        // the surfaces were already at the floor and almost all of what was
        // left was daylit air in the room, which is the same leak the near
        // field's own `nf_openness` exists for. One evaluation, exact, at
        // the camera: a line of sight from the air in a room stays in it.
        build_cam_enclosure_ = build_field_.camera_enclosure(view.cam_pos, build_floor_);
    }
    // The canopy map darkens the sky term.
    for (int k = 0; k < 3; ++k) sc.canopy[k] = canopy_origin_[k];
    sc.canopy[3] = !canopy_built_ ? 0.0f : (!canopy_on_ || mode_ == Mode::Wireframe ? 1.0f : 2.0f);
    bool due[kCascades];
    cascades_due(due);
    if (on) {
        compute_cascades(view, due);
        for (UINT c = 0; c < kCascades; ++c) {
            std::memcpy(sc.light_vp[c], cascades_[c].vp, sizeof sc.light_vp[c]);
            sc.texel[c] = cascades_[c].texel;
            sc.depth_range[c] = cascades_[c].depth_range;
            sc.scale[c] = float(cascade_res_[c]) / float(shadow_atlas_);
        }
    }
    std::memcpy(shadow_cb_cpu_[frame_], &sc, sizeof sc);
    if (!on) return;

    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = shadow_map_.Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_->ResourceBarrier(1, &b);

    D3D12_VIEWPORT vp = {};
    vp.Width = float(shadow_atlas_);
    vp.Height = float(shadow_atlas_);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sr = {0, 0, LONG(shadow_atlas_), LONG(shadow_atlas_)};
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = mesher_.indices()->GetGPUVirtualAddress();
    ibv.SizeInBytes = kSlots * kSlotIndices * 4;
    ibv.Format = DXGI_FORMAT_R32_UINT;
    const UINT dinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    for (UINT c = 0; c < kCascades; ++c) {
        // Not due: its map and matrix stand from the frame that drew them.
        if (!due[c]) continue;
        cascade_valid_[c] = true;
        // The cascade's corner of its slice; the rest stays cleared (lit).
        vp.Width = vp.Height = float(cascade_res_[c]);
        sr.right = sr.bottom = LONG(cascade_res_[c]);
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = shadow_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
        dsv.ptr += SIZE_T(c) * dinc;
        cmd_->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
        cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        cmd_->RSSetViewports(1, &vp);
        cmd_->RSSetScissorRects(1, &sr);
        cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // Terrain: every resident chunk, under the light, depth clamped so
        // relief kilometres up-sun still casts (mesh_cascade_pso_).
        MeshConstants mc = {};
        std::memcpy(mc.view_proj, cascades_[c].vp, sizeof mc.view_proj);
        mc.slot_vertices = static_cast<float>(kSlotVertices);
        bind_shader_heaps(cmd_.Get());
        cmd_->SetPipelineState(cascade_pancake_ ? mesh_cascade_pso_.Get() : mesh_shadow_pso_.Get());
        cmd_->SetGraphicsRootSignature(mesh_root_.Get());
        cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
        cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
        cmd_->SetGraphicsRootShaderResourceView(1, mesher_.vertices()->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(2, fade_buf_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(5, mesher_.vertex_materials()->GetGPUVirtualAddress()); cmd_->SetGraphicsRootShaderResourceView(6, mesher_.vertex_weights()->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
        cmd_->IASetIndexBuffer(&ibv);
        cmd_->ExecuteIndirect(cmd_sig_.Get(), kSlots, mesher_.draw_args(), 0, nullptr, 0);
        // Rocks: the same root and constants, their own casters.
        if (rocks_on_ && rocks_.ready() && mode_ != Mode::Wireframe) rocks_.record_shadow(cmd_.Get(), UINT(frame_));
        if (build_on_ && builds_.ready() && mode_ != Mode::Wireframe) builds_.record_shadow(cmd_.Get(), UINT(frame_));
        if (mode_ != Mode::Wireframe) character_.record_shadow(cmd_.Get(), UINT(frame_));
        // The hair casts into the two cascades fine enough to hold a head.
        if (c < 2 && mode_ != Mode::Wireframe)
            hair_.record_cast(cmd_.Get(), cascades_[c].vp, 2.0f / float(cascade_res_[c]));
        {
            static const char* kLabel[4] = {"shadow c0 terrain + rocks", "shadow c1 terrain + rocks",
                                            "shadow c2 terrain + rocks", "shadow c3 terrain + rocks"};
            prof_.mark(cmd_.Get(), kLabel[c < 4 ? c : 0]);
        }

        // Trees, culled against this cascade but levelled by the camera's
        // distance, so a shadow always matches the tree that casts it.
        if (trees_on_ && trees_.ready()) {
            TreeShadowInputs si = {};
            std::memcpy(si.view_proj, cascades_[c].vp, sizeof si.view_proj);
            std::memcpy(si.planes, cascades_[c].planes, sizeof si.planes);
            for (int k = 0; k < 3; ++k) {
                si.cam_pos[k] = view.cam_pos[k];
                si.light_right[k] = cascades_[c].right[k];
                si.light_up[k] = cascades_[c].up[k];
            }
            si.time = view.time;
            si.far_plane = kFarPlane;
            for (int k = 0; k < 2; ++k) si.grid[k] = cascades_[c].grid[k];
            trees_.record_shadow(cmd_.Get(), frame_, c, si, tree_settings_);
        }
        // The bushes and the plants by the camera, last: they bring a root
        // signature of their own.
        if (c < 2 && undergrowth_drawn()) {
            undergrowth_.record_shadow(cmd_.Get(), UINT(frame_), c == 0 ? Undergrowth::Cast::Near : Undergrowth::Cast::Mid,
                                       cascades_[c].vp);
            prof_.mark(cmd_.Get(), c == 0 ? "shadow c0 undergrowth" : "shadow c1 undergrowth");
        }
    }

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd_->ResourceBarrier(1, &b);
}

void Renderer::record_far(const float vp[16]) {
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = far_.depth();
    rb.Transition.StateBefore = read;
    rb.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_->ResourceBarrier(1, &rb);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = far_.dsv();
    cmd_->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
    cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    D3D12_VIEWPORT vpt = {};
    vpt.Width = vpt.Height = float(FarShadow::kSize);
    vpt.MaxDepth = 1.0f;
    const D3D12_RECT sr = {0, 0, LONG(FarShadow::kSize), LONG(FarShadow::kSize)};
    cmd_->RSSetViewports(1, &vpt);
    cmd_->RSSetScissorRects(1, &sr);
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    MeshConstants mc = {};
    std::memcpy(mc.view_proj, vp, sizeof mc.view_proj);
    mc.slot_vertices = static_cast<float>(kSlotVertices);
    bind_shader_heaps(cmd_.Get());
    cmd_->SetPipelineState(mesh_shadow_pso_.Get());   // depth only
    cmd_->SetGraphicsRootSignature(mesh_root_.Get());
    cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
    cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
    cmd_->SetGraphicsRootShaderResourceView(1, mesher_.vertices()->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootShaderResourceView(2, fade_buf_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootShaderResourceView(5, mesher_.vertex_materials()->GetGPUVirtualAddress()); cmd_->SetGraphicsRootShaderResourceView(6, mesher_.vertex_weights()->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = mesher_.indices()->GetGPUVirtualAddress();
    ibv.SizeInBytes = kSlots * kSlotIndices * 4;
    ibv.Format = DXGI_FORMAT_R32_UINT;
    cmd_->IASetIndexBuffer(&ibv);
    cmd_->ExecuteIndirect(cmd_sig_.Get(), kSlots, mesher_.draw_args(), 0, nullptr, 0);
    far_.record(cmd_.Get(), UINT(frame_));
}

void Renderer::record_hfgi(const float vp[16]) {
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    tr(hfgi_.albedo(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(hfgi_.depth(), read, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = hfgi_.rtv(), dsv = hfgi_.dsv();
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    cmd_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    cmd_->ClearRenderTargetView(rtv, clear, 0, nullptr);
    cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    D3D12_VIEWPORT vpt = {};
    vpt.Width = vpt.Height = float(HeightGi::kSize);
    vpt.MaxDepth = 1.0f;
    const D3D12_RECT sr = {0, 0, LONG(HeightGi::kSize), LONG(HeightGi::kSize)};
    cmd_->RSSetViewports(1, &vpt);
    cmd_->RSSetScissorRects(1, &sr);
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    MeshConstants mc = {};
    std::memcpy(mc.view_proj, vp, sizeof mc.view_proj);
    mc.slot_vertices = static_cast<float>(kSlotVertices);
    bind_shader_heaps(cmd_.Get());
    cmd_->SetPipelineState(mesh_top_pso_.Get());
    cmd_->SetGraphicsRootSignature(mesh_root_.Get());
    cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
    cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
    cmd_->SetGraphicsRootShaderResourceView(1, mesher_.vertices()->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootShaderResourceView(2, fade_buf_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootShaderResourceView(5, mesher_.vertex_materials()->GetGPUVirtualAddress()); cmd_->SetGraphicsRootShaderResourceView(6, mesher_.vertex_weights()->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = mesher_.indices()->GetGPUVirtualAddress();
    ibv.SizeInBytes = kSlots * kSlotIndices * 4;
    ibv.Format = DXGI_FORMAT_R32_UINT;
    cmd_->IASetIndexBuffer(&ibv);
    cmd_->ExecuteIndirect(cmd_sig_.Get(), kSlots, mesher_.draw_args(), 0, nullptr, 0);
    // Rocks on the map too: an outcrop shades and bounces like terrain.
    if (rocks_on_ && rocks_.ready()) rocks_.record_top(cmd_.Get(), UINT(frame_));
    float cloud[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (clouds_on_ && clouds_.ready() && clouds_.shadow_ready()) clouds_.shadow_params(cloud);
    // The first map lit under clouds: what was built before there was a
    // shadow map bounced the bare sun.
    if ((cloud[2] > 0.0f) != hfgi_clouded_) {
        hfgi_clouded_ = cloud[2] > 0.0f;
        hfgi_.reset_bounce();
    }
    hfgi_.record(cmd_.Get(), UINT(frame_), shadow_cb_[frame_]->GetGPUVirtualAddress(), cloud);
}


// ---------------------------------------------------------------------------
// Volumetric mist (ADR-004 L4): fog.h for where the mist is, fog.hlsl for the
// froxels, post.hlsl's composite for applying it.
// ---------------------------------------------------------------------------

// archetypes.json's "water": the sea's body, presentation only. Colours are
// authored sRGB, as everywhere; extinction is per metre and already linear.
// The wakes' numbers to both windows (ADR-026 phase 3): the coarse one
// carries every wave from the split up, the fine one everything under it,
// with its own sponge and its own -- much lighter -- short-wave damping.
void Renderer::set_wake_tuning(const Wakes::Tuning& t) {
    wakes_.set_tuning(t);
    wakes_.set_band(t.fine ? t.split_m : 0.0f, 0.0f);
    Wakes::Tuning f = t;
    f.on = t.on && t.fine;
    f.sponge_m = t.fine_sponge_m;
    f.damp_short = t.fine_damp_short;
    // Under a metre the depth hardly matters (a 1 m wave feels 0.25 m of
    // water at tanh 0.92): the fine window keeps one deep level.
    f.depth_levels = 1;
    wakes_fine_.set_tuning(f);
    wakes_fine_.set_band(0.0f, t.split_m);
}

bool Renderer::load_water_optics(const char* archetypes_path, std::string& error) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(archetypes_path);
        // The wakes' numbers (ADR-026 phase 1): presentation, beside the water's.
        if (root.has("wakes")) {
            const jsonlite::Value& k = root.at("wakes");
            Wakes::Tuning t = wakes_.tuning();
            auto num = [&](const char* key, float& v) { if (k.has(key)) v = float(k.number(key)); };
            if (k.has("on")) t.on = k.boolean("on");
            num("damp_s", t.damp_s);
            num("damp_short", t.damp_short);
            num("depth_m", t.depth_m);
            num("sponge_m", t.sponge_m);
            num("body_pressure", t.body_pressure);
            num("body_pressure_max_m", t.body_pressure_max_m);
            num("character_pressure_m", t.character_pressure_m);
            num("stroke_impulse_m", t.stroke_impulse_m);
            num("slope_gain", t.slope_gain);
            num("crest_tint", t.crest_tint);
            num("slick", t.slick);
            num("white", t.white);
            num("bubbles", t.bubbles);
            num("caustics", t.caustics);
            num("white_s", t.white_s);
            num("slick_s", t.slick_s);
            num("spread_m2_s", t.spread_m2_s);
            num("stir", t.stir);
            num("splash_stir", t.splash_stir);
            num("stroke_s", t.stroke_s);
            num("hull_pressure", t.hull_pressure);
            num("entry_impulse", t.entry_impulse);
            num("entry_impulse_max_m", t.entry_impulse_max_m);
            if (k.has("fine")) t.fine = k.boolean("fine");
            num("split_m", t.split_m);
            num("fine_sponge_m", t.fine_sponge_m);
            num("fine_damp_short", t.fine_damp_short);
            num("far_gain", t.far_gain);
            num("far_slick", t.far_slick);
            num("far_age_s", t.far_age_s);
            if (k.has("depth_levels")) t.depth_levels = int(k.number("depth_levels"));
            num("depth_min_m", t.depth_min_m);
            if (t.damp_s <= 0.0f || t.damp_short < 0.0f || t.depth_m <= 0.0f || t.sponge_m < 1.0f || t.stroke_s <= 0.1f ||
                t.sponge_m > 0.25f * float(Wakes::kN) * Wakes::kCoarseTexel || t.split_m < 4.0f * Wakes::kFineTexel ||
                t.split_m < 4.0f * Wakes::kCoarseTexel || t.fine_sponge_m < 0.2f ||
                t.fine_sponge_m > 0.25f * float(Wakes::kN) * Wakes::kFineTexel || t.fine_damp_short < 0.0f)
                throw std::runtime_error("wakes: damp_s > 0, damp_short >= 0, depth_m > 0, 1 <= sponge_m <= 32, "
                                         "split_m >= 1 (four coarse texels), 0.2 <= fine_sponge_m <= 5.12, "
                                         "fine_damp_short >= 0");
            set_wake_tuning(t);
        }
        if (!root.has("water")) return true;
        const jsonlite::Value& w = root.at("water");
        if (w.has("extinction")) {
            const jsonlite::Array& a = w.array("extinction");
            for (int k = 0; k < 3; ++k) water_optics_.extinction[k] = float(a[k].num);
        }
        if (w.has("deep_colour")) {
            const jsonlite::Array& a = w.array("deep_colour");
            for (int k = 0; k < 3; ++k) {
                const float c = float(a[k].num);
                water_optics_.deep_colour[k] = c <= 0.04045f ? c / 12.92f
                                                             : std::pow((c + 0.055f) / 1.055f, 2.4f);
            }
        }
        if (w.has("refraction")) water_optics_.refraction = float(w.number("refraction"));
        if (w.has("storm_turbidity")) water_optics_.storm_turbidity = float(w.number("storm_turbidity"));
    } catch (const std::exception& e) {
        error = std::string("archetypes.json water: ") + e.what();
        return false;
    }
    return true;
}

bool Renderer::create_fog(std::string& error) {
    if (!fog_map_.build(world_, "worldgen/data/archetypes.json", error)) return false;
    if (!weather_.load("worldgen/data/archetypes.json", error)) return false;
    if (!load_water_optics("worldgen/data/archetypes.json", error)) return false;
    if (!ocean_.init(device_.Get(), srv_heap_.Get(), error)) return false;
    if (!whitecaps_.init(device_.Get(), srv_heap_.Get(), kWhiteSrv, kWhiteUav, error)) return false;
    if (!wakes_.init(device_.Get(), srv_heap_.Get(), Wakes::kSrvSlot, Wakes::kUavSlot, Wakes::kCoarseTexel, error))
        return false;
    if (!wakes_fine_.init(device_.Get(), srv_heap_.Get(), kWakeFineSrv, kWakeFineUav, Wakes::kFineTexel, error))
        return false;
    set_wake_tuning(wakes_.tuning());
    wakes_.set_physics(true);   // the coarse window is what floats things (phase 4)
    if (!far_wakes_.init(device_.Get(), srv_heap_.Get(), kFarWakeSrv, kFarWakeUav, error)) return false;
    if (!clouds_.load("worldgen/data/archetypes.json", error)) return false;
    if (crisp_set_ >= 0.0f) clouds_.set_crisp(crisp_set_);
    try {
        const jsonlite::Value root = jsonlite::parse_file("worldgen/data/archetypes.json");
        if (root.has("sky")) {
            const jsonlite::Value& s = root.at("sky");
            if (s.has("golden_stretch")) Sky::set_golden_stretch(float(s.number("golden_stretch")));
            if (s.has("golden_hues")) golden_hues_ = float(s.number("golden_hues"));
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json sky: ") + e.what();
        return false;
    }
    if (golden_stretch_set_ >= 0.0f) Sky::set_golden_stretch(golden_stretch_set_);
    if (golden_hues_set_ >= 0.0f) golden_hues_ = golden_hues_set_;
    if (cirrus_set_ >= 0.0f) clouds_.set_cirrus(cirrus_set_);
    if (!clouds_.init(device_.Get(), srv_heap_.Get(), trans_tex_.Get(), sky_view_tex_.Get(), kCloudWork,
                      rw_, rh_, error)) return false;
    // Rain's table starts at the scene depth (heap [3]); the canopy map and
    // the heightfield GI's height (the last of its scene SRVs) are past it.
    if (!rain_.init(device_.Get(), kSceneFormat, CanopyMap::kSrvSlot - 3, HeightGi::kSrvScene + 4 - 3, error))
        return false;
    if (!lightning_.load("worldgen/data/archetypes.json", error)) return false;
    lightning_.set_seed(world_.field_id());
    if (!lightning_.init(device_.Get(), kSceneFormat, error)) return false;
    if (!trails_.init(device_.Get(), kSceneFormat, error)) return false;
    weather_.set_seed(world_.field_id());
    update_weather(0.0);

    // Timestamps for the post chain: five a frame per frame in flight.
    {
        D3D12_QUERY_HEAP_DESC qd = {};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qd.Count = 5 * kFrameCount;
        HRESULT hr = device_->CreateQueryHeap(&qd, IID_PPV_ARGS(&post_queries_));
        if (FAILED(hr)) { error = hr_text("post query heap", hr); return false; }
        D3D12_HEAP_PROPERTIES rh = {};
        rh.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = 5 * kFrameCount * 8;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr = device_->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&post_query_rb_));
        if (FAILED(hr)) { error = hr_text("post query readback", hr); return false; }
        queue_->GetTimestampFrequency(&post_query_freq_);
    }

    D3D12_HEAP_PROPERTIES dh = {};
    dh.Type = D3D12_HEAP_TYPE_DEFAULT;
    auto tex = [&](ComPtr<ID3D12Resource>& out, bool vol, UINT w, UINT h, UINT d, DXGI_FORMAT fmt, bool uav,
                   D3D12_RESOURCE_STATES state, const char* what) -> bool {
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = vol ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = w;
        rd.Height = h;
        rd.DepthOrArraySize = UINT16(d);
        rd.MipLevels = 1;
        rd.Format = fmt;
        rd.SampleDesc.Count = 1;
        rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        const HRESULT hr = device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&out));
        if (FAILED(hr)) { error = hr_text(what, hr); return false; }
        return true;
    };
    const DXGI_FORMAT f16 = DXGI_FORMAT_R16G16B16A16_FLOAT, f32 = DXGI_FORMAT_R32G32B32A32_FLOAT;
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (!tex(fog_map_tex_, false, FogMap::kSize, FogMap::kSize, 1, f32, false, D3D12_RESOURCE_STATE_COPY_DEST, "mist map")) return false;
    // Inject volume 0 starts as the one written, 1 as last frame's (read).
    if (!tex(fog_inject_[0], true, kFogX, kFogY, kFogZ, f16, true, ua, "mist inject 0")) return false;
    if (!tex(fog_inject_[1], true, kFogX, kFogY, kFogZ, f16, true, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, "mist inject 1")) return false;
    if (!tex(fog_integrated_, true, kFogX, kFogY, kFogZ, f16, true, ua, "mist integrated")) return false;
    if (!tex(fog_open_, true, kFogX, kFogY, kFogZ, DXGI_FORMAT_R16_FLOAT, true, ua, "mist openness")) return false;
    if (!tex(fog_open_avg_, true, kFogX, kFogY, kFogZ, DXGI_FORMAT_R16_FLOAT, true, ua, "mist openness along")) return false;
    fog_open_avg_read_ = false;
    fog_cur_ = 0;
    fog_hist_valid_ = false;

    // The map's texels, staged for the first frame.
    {
        const D3D12_RESOURCE_DESC dd = fog_map_tex_->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
        UINT64 total = 0;
        device_->GetCopyableFootprints(&dd, 0, 1, 0, &fp, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES uh = {};
        uh.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = total;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        HRESULT hr = device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                      nullptr, IID_PPV_ARGS(&fog_map_up_));
        if (FAILED(hr)) { error = hr_text("mist map upload", hr); return false; }
        unsigned char* p = nullptr;
        fog_map_up_->Map(0, nullptr, reinterpret_cast<void**>(&p));
        const std::vector<float>& t = fog_map_.texels();
        for (int y = 0; y < FogMap::kSize; ++y)
            std::memcpy(p + fp.Offset + size_t(y) * fp.Footprint.RowPitch, &t[size_t(y) * FogMap::kSize * 4],
                        size_t(FogMap::kSize) * 16);
        fog_map_up_->Unmap(0, nullptr);
        fog_uploaded_ = false;
    }

    // [29] map, [30..31] inject SRVs, [32] integrated SRV, [33..34] inject
    // UAVs, [35] integrated UAV.
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto slot = [&](UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE c = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        c.ptr += SIZE_T(i) * inc;
        return c;
    };
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = f32;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(fog_map_tex_.Get(), &sd, slot(29));
        sd.Format = f16;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Texture3D.MipLevels = 1;
        device_->CreateShaderResourceView(fog_inject_[0].Get(), &sd, slot(30));
        device_->CreateShaderResourceView(fog_inject_[1].Get(), &sd, slot(31));
        device_->CreateShaderResourceView(fog_integrated_.Get(), &sd, slot(32));
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = f16;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = kFogZ;
        device_->CreateUnorderedAccessView(fog_inject_[0].Get(), nullptr, &ud, slot(33));
        device_->CreateUnorderedAccessView(fog_inject_[1].Get(), nullptr, &ud, slot(34));
        device_->CreateUnorderedAccessView(fog_integrated_.Get(), nullptr, &ud, slot(35));
        ud.Format = DXGI_FORMAT_R16_FLOAT;
        device_->CreateUnorderedAccessView(fog_open_.Get(), nullptr, &ud, slot(kFogOpenUav));
        device_->CreateUnorderedAccessView(fog_open_avg_.Get(), nullptr, &ud, slot(kFogOpenAvgUav));
        sd.Format = DXGI_FORMAT_R16_FLOAT;
        device_->CreateShaderResourceView(fog_open_avg_.Get(), &sd, slot(kFogOpenAvgSrv));
    }

    for (UINT f = 0; f < kFrameCount; ++f) {
        D3D12_HEAP_PROPERTIES uh = {};
        uh.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = 256;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const HRESULT hr = device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                            nullptr, IID_PPV_ARGS(&fog_cb_[f]));
        if (FAILED(hr)) { error = hr_text("mist cb", hr); return false; }
        fog_cb_[f]->Map(0, nullptr, &fog_cb_cpu_[f]);
    }

    // Root signature: the mist's constants, the frame's shadow-and-light
    // constants, the lit pipelines' shadow table (sun map + local lights),
    // and one-descriptor tables for the map, the history, this frame's
    // inject volume read and written, and the integrated volume.
    {
        D3D12_DESCRIPTOR_RANGE shadow[6] = {};
        // The near field's probe visibility volume (t30).
        shadow[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[5].NumDescriptors = 1;
        shadow[5].BaseShaderRegister = 30;
        shadow[5].OffsetInDescriptorsFromTableStart = NearField::kSrvVis;
        shadow[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[0].NumDescriptors = 1;
        shadow[0].BaseShaderRegister = 8;
        shadow[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[1].NumDescriptors = 5;
        shadow[1].BaseShaderRegister = 20;
        shadow[1].OffsetInDescriptorsFromTableStart = 24;
        // t60, the clouds' shadow map (ADR-005 C2).
        shadow[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[2].NumDescriptors = 1;
        shadow[2].BaseShaderRegister = 60;
        shadow[2].OffsetInDescriptorsFromTableStart = Clouds::kShadowSrv;
        // The near field's probes and occupancy (t26..t27) and the heightfield's
        // maps (t38..t42): each froxel's own share of open air (nf_openness).
        shadow[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[3].NumDescriptors = 3;
        shadow[3].BaseShaderRegister = 26;
        shadow[3].OffsetInDescriptorsFromTableStart = NearField::kSrvProbes;
        shadow[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        shadow[4].NumDescriptors = 5;
        shadow[4].BaseShaderRegister = 38;
        shadow[4].OffsetInDescriptorsFromTableStart = HeightGi::kSrvScene;
        D3D12_DESCRIPTOR_RANGE one[5] = {};
        const D3D12_DESCRIPTOR_RANGE_TYPE kinds[5] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
                                                      D3D12_DESCRIPTOR_RANGE_TYPE_SRV, D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                                                      D3D12_DESCRIPTOR_RANGE_TYPE_UAV};
        const UINT regs[5] = {0, 1, 2, 0, 1};
        D3D12_ROOT_PARAMETER p[10] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].Descriptor.ShaderRegister = 2;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable.NumDescriptorRanges = 6;
        p[2].DescriptorTable.pDescriptorRanges = shadow;
        for (int k = 0; k < 5; ++k) {
            one[k].RangeType = kinds[k];
            one[k].NumDescriptors = 1;
            one[k].BaseShaderRegister = regs[k];
            p[3 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[3 + k].DescriptorTable.NumDescriptorRanges = 1;
            p[3 + k].DescriptorTable.pDescriptorRanges = &one[k];
        }
        // u2, u3: each froxel's openness and its mean along the ray.
        D3D12_DESCRIPTOR_RANGE open_r[2] = {};
        for (int k = 0; k < 2; ++k) {
            open_r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            open_r[k].NumDescriptors = 1;
            open_r[k].BaseShaderRegister = UINT(2 + k);
            p[8 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[8 + k].DescriptorTable.NumDescriptorRanges = 1;
            p[8 + k].DescriptorTable.pDescriptorRanges = &open_r[k];
        }
        for (int k = 0; k < 10; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_STATIC_SAMPLER_DESC ss[3] = {};
        ss[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss[0].AddressU = ss[0].AddressV = ss[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        ss[0].MaxLOD = D3D12_FLOAT32_MAX;
        ss[0].ShaderRegister = 0;
        ss[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        ss[1].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        ss[1].AddressU = ss[1].AddressV = ss[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        ss[1].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        ss[1].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        ss[1].MaxLOD = D3D12_FLOAT32_MAX;
        ss[1].ShaderRegister = 1;
        ss[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        // s3: g_gi_linear (shadow.hlsli), the heightfield's maps.
        ss[2] = ss[0];
        ss[2].ShaderRegister = 3;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 10;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 3;
        rsd.pStaticSamplers = ss;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) {
            error = std::string("mist root signature: ") + (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&fog_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (mist)", hr); return false; }
    }
    return create_fog_pipelines(error);
}

bool Renderer::create_fog_pipelines(std::string& error) {
    const char* entries[2] = {"cs_fog_inject", "cs_fog_integrate"};
    ComPtr<ID3D12PipelineState>* outs[2] = {&fog_inject_pso_, &fog_integrate_pso_};
    for (int k = 0; k < 2; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader("engine/render/shaders/fog.hlsl", entries[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = fog_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(outs[k]->GetAddressOf())))) {
            error = "mist compute pso";
            return false;
        }
    }
    return true;
}

void Renderer::record_fog() {
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_STATES nps = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (!fog_uploaded_) {
        const D3D12_RESOURCE_DESC dd = fog_map_tex_->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
        device_->GetCopyableFootprints(&dd, 0, 1, 0, &fp, nullptr, nullptr, nullptr);
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
        d.pResource = fog_map_tex_.Get();
        d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        s.pResource = fog_map_up_.Get();
        s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        s.PlacedFootprint = fp;
        cmd_->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        tr(fog_map_tex_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, nps);
        fog_uploaded_ = true;
    }

    // A camera that jumped starts the mist's history over, as TAA's does.
    const float jx = cur_cam_[0] - prev_cam_[0], jy = cur_cam_[1] - prev_cam_[1], jz = cur_cam_[2] - prev_cam_[2];
    if (jx * jx + jy * jy + jz * jz > 400.0f) fog_hist_valid_ = false;

    FogConstants fc = {};
    std::memcpy(fc.prev_view_proj, prev_vp_, sizeof fc.prev_view_proj);
    for (int k = 0; k < 3; ++k) {
        fc.cam_pos[k] = cur_cam_[k];
        fc.cam_right[k] = cur_right_[k];
        fc.cam_up[k] = cur_up_[k];
        fc.cam_fwd[k] = cur_fwd_[k];
    }
    fc.time = cur_time_;
    fc.tan_half_fov = cur_tan_;
    fc.aspect = cur_aspect_;
    // Where in its slice each froxel samples this frame: a Halton walk, which
    // the temporal blend turns into an average over the slice.
    fc.jitter = halton(int(post_frame_ % 16) + 1, 2);
    fc.near_z = kFogNear;
    fc.log_ratio = std::log(kFogFar / kFogNear);
    // A jump of the light (a time skip) starts the mist's history over, as
    // the near field's (record_scene): its 1:12 blend held a day's
    // in-scatter in a tunnel for a second after the jump.
    fc.history_valid = (fog_hist_valid_ && !NearField::is_reset(light_change_)) ? 1u : 0u;
    fc.time_factor = fog_map_.time_factor(time_hours_);
    const FogSettings& fs = fog_map_.settings();
    fc.map_extent = fog_map_.extent();
    fc.haze = fs.haze;
    fc.sea_level = world_.params().sea_level;
    fc.patch = fs.patch;
    fc.mist_top[0] = hfog_on_ ? fs.mist_top[0] : 0.0f;
    fc.mist_top[1] = hfog_on_ ? fs.mist_top[1] : 0.0f;
    // The mist drifts at a share of the wind (weather.h's drift integral).
    fc.drift[0] = weather_now_.drift[0] * weather_.settings().mist_drift;
    fc.drift[1] = weather_now_.drift[1] * weather_.settings().mist_drift;
    fc.phase_g = fs.phase_g;
    fc.albedo = fs.albedo;
    fc.screen_w = float(rw_);
    fc.screen_h = float(rh_);
    // Rain thickens the air near the ground (ADR-005 C3): the spray and
    // the drops past the streaks' box read as a grey veil.
    fc.density_scale = fog_density_ * (1.0f + 1.5f * rain_intensity());
    // The mist is lit through the clouds' shadow (ADR-005 C2), last frame's:
    // the clouds record after the mist. None until the map has been made once.
    if (clouds_on_ && clouds_.ready() && clouds_.shadow_ready()) clouds_.shadow_params(fc.cloud_shadow);
    fc.cam_sky = camera_sky_lit();
    std::memcpy(fog_cb_cpu_[frame_], &fc, sizeof fc);

    // The sun's shadow map and the light atlas are read by pixel shaders
    // elsewhere; this pass reads them from compute too.
    tr(shadow_map_.Get(), ps, ps | nps);
    tr(light_atlas_.Get(), ps, ps | nps);

    bind_shader_heaps(cmd_.Get());
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto at = [&](UINT i) {
        D3D12_GPU_DESCRIPTOR_HANDLE g = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        g.ptr += UINT64(i) * inc;
        return g;
    };
    const UINT cur = fog_cur_, prev = fog_cur_ ^ 1u;
    cmd_->SetComputeRootSignature(fog_root_.Get());
    cmd_->SetComputeRootConstantBufferView(0, fog_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetComputeRootConstantBufferView(1, shadow_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetComputeRootDescriptorTable(2, at(0));
    cmd_->SetComputeRootDescriptorTable(3, at(29));
    cmd_->SetComputeRootDescriptorTable(4, at(30 + prev));      // last frame's inject volume
    cmd_->SetComputeRootDescriptorTable(5, at(30 + cur));       // this frame's, read by the integrate pass
    cmd_->SetComputeRootDescriptorTable(6, at(33 + cur));       // this frame's, written
    cmd_->SetComputeRootDescriptorTable(7, at(35));
    cmd_->SetComputeRootDescriptorTable(8, at(kFogOpenUav));
    cmd_->SetComputeRootDescriptorTable(9, at(kFogOpenAvgUav));
    if (fog_open_avg_read_) { tr(fog_open_avg_.Get(), nps | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, ua); fog_open_avg_read_ = false; }
    cmd_->SetPipelineState(fog_inject_pso_.Get());
    cmd_->Dispatch((kFogX + 7) / 8, (kFogY + 7) / 8, kFogZ);
    tr(fog_inject_[cur].Get(), ua, nps);
    if (post_queries_) cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(frame_) * 5 + 2);
    cmd_->SetPipelineState(fog_integrate_pso_.Get());
    cmd_->Dispatch((kFogX + 7) / 8, (kFogY + 7) / 8, 1);
    if (post_queries_) cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, UINT(frame_) * 5 + 3);
    tr(fog_integrated_.Get(), ua, nps);
    tr(fog_open_avg_.Get(), ua, nps | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);   // the hair's pass reads it too
    fog_open_avg_read_ = true;

    tr(shadow_map_.Get(), ps | nps, ps);
    tr(light_atlas_.Get(), ps | nps, ps);

    // Last frame's volume becomes the one written next frame.
    tr(fog_inject_[prev].Get(), nps, ua);
    fog_cur_ = prev;
    fog_hist_valid_ = fog_on_;
}

// ---------------------------------------------------------------------------
// Local lights (ADR-004 L3): local_lights.h for the model, lights.hlsl for
// the clusters, local_lights.hlsli for the shading.
// ---------------------------------------------------------------------------

bool Renderer::create_lights(std::string& error) {
    D3D12_HEAP_PROPERTIES dh = {};
    dh.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_HEAP_PROPERTIES uh = {};
    uh.Type = D3D12_HEAP_TYPE_UPLOAD;
    auto buffer = [&](ComPtr<ID3D12Resource>& out, D3D12_HEAP_PROPERTIES& hp, UINT64 bytes, bool uav,
                      D3D12_RESOURCE_STATES state, const char* what) -> bool {
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = bytes;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        bd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        const HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, state, nullptr, IID_PPV_ARGS(&out));
        if (FAILED(hr)) { error = hr_text(what, hr); return false; }
        return true;
    };
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (!buffer(lights_gpu_, dh, UINT64(kMaxLights) * sizeof(LocalLightGpu), false, read, "light list")) return false;
    if (!buffer(faces_gpu_, dh, UINT64(kMaxShadowLights) * 6 * sizeof(LightFaceGpu), false, read, "light faces")) return false;
    // Root UAVs: ALLOW_UNORDERED_ACCESS is not optional (CLAUDE.md).
    if (!buffer(cluster_n_, dh, UINT64(kClusterCount) * 4, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "cluster counts")) return false;
    if (!buffer(cluster_ix_, dh, UINT64(kClusterCount) * kClusterMaxItems * 4, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "cluster items")) return false;
    if (!buffer(cluster_stats_, dh, 16, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "cluster stats")) return false;
    cluster_readable_ = false;
    D3D12_HEAP_PROPERTIES rh = {};
    rh.Type = D3D12_HEAP_TYPE_READBACK;
    for (UINT f = 0; f < kFrameCount; ++f) {
        if (!buffer(lights_up_[f], uh, UINT64(kMaxLights) * sizeof(LocalLightGpu), false, D3D12_RESOURCE_STATE_GENERIC_READ, "light upload")) return false;
        if (!buffer(faces_up_[f], uh, UINT64(kMaxShadowLights) * 6 * sizeof(LightFaceGpu), false, D3D12_RESOURCE_STATE_GENERIC_READ, "face upload")) return false;
        if (!buffer(cluster_cb_[f], uh, 256, false, D3D12_RESOURCE_STATE_GENERIC_READ, "cluster cb")) return false;
        if (!buffer(stats_rb_[f], rh, 16, false, D3D12_RESOURCE_STATE_COPY_DEST, "cluster stats readback")) return false;
        lights_up_[f]->Map(0, nullptr, &lights_up_cpu_[f]);
        faces_up_[f]->Map(0, nullptr, &faces_up_cpu_[f]);
        cluster_cb_[f]->Map(0, nullptr, &cluster_cb_cpu_[f]);
        stats_pending_[f] = false;
    }

    // The shadow atlas: 6144^2 of depth, 144 tiles of 512^2 (local_lights.h).
    {
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = kLightAtlas;
        rd.Height = kLightAtlas;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R32_TYPELESS;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = DXGI_FORMAT_D32_FLOAT;
        cv.DepthStencil.Depth = 1.0f;
        HRESULT hr = device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                      &cv, IID_PPV_ARGS(&light_atlas_));
        if (FAILED(hr)) { error = hr_text("light shadow atlas", hr); return false; }
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hd.NumDescriptors = 1;
        hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&light_dsv_heap_));
        if (FAILED(hr)) { error = hr_text("light atlas dsv heap", hr); return false; }
        D3D12_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(light_atlas_.Get(), &dv, light_dsv_heap_->GetCPUDescriptorHandleForHeapStart());
    }

    // Descriptors [24..28]: t20 lights, t21 counts, t22 items, t23 atlas, t24 faces.
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto slot = [&](UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE c = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        c.ptr += SIZE_T(i) * inc;
        return c;
    };
    auto sbuf = [&](ID3D12Resource* r, UINT n, UINT stride, UINT i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Buffer.NumElements = n;
        sd.Buffer.StructureByteStride = stride;
        device_->CreateShaderResourceView(r, &sd, slot(i));
    };
    sbuf(lights_gpu_.Get(), kMaxLights, sizeof(LocalLightGpu), 24);
    sbuf(cluster_n_.Get(), kClusterCount, 4, 25);
    sbuf(cluster_ix_.Get(), kClusterCount * kClusterMaxItems, 4, 26);
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(light_atlas_.Get(), &sd, slot(27));
    }
    sbuf(faces_gpu_.Get(), kMaxShadowLights * 6, sizeof(LightFaceGpu), 28);

    // The cluster pass: constants, the light list, three UAVs.
    {
        D3D12_ROOT_PARAMETER p[5] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        for (int k = 0; k < 3; ++k) {
            p[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[2 + k].Descriptor.ShaderRegister = k;
        }
        for (int k = 0; k < 5; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 5;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) { error = "cluster root signature"; return false; }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&cluster_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (clusters)", hr); return false; }
    }
    for (UINT i = 0; i < kMaxShadowLights; ++i) shadow_slots_[i] = ShadowSlot();
    return create_lights_pipelines(error);
}

bool Renderer::create_lights_pipelines(std::string& error) {
    const char* entries[2] = {"cs_cluster", "cs_cluster_clear"};
    ComPtr<ID3D12PipelineState>* outs[2] = {&cluster_pso_, &cluster_clear_pso_};
    for (int k = 0; k < 2; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader("engine/render/shaders/lights.hlsl", entries[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = cluster_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(outs[k]->GetAddressOf())))) {
            error = "cluster compute pso";
            return false;
        }
    }
    return true;
}

namespace {
// A draught of 6 m/s doubles how hard a flame gutters and 12 trebles it;
// past that a candle would really be out.
const float kFlameWind = 1.0f / 8.0f;      // per m/s
const float kFlameWindMax = 1.5f;          // so at most 2.5x the still air
// How far the luminous centre wanders, as shares of the flame's own
// width: its sway in still air, how far a full wind bends it downwind, and
// the most it may be from home. The faces are redrawn from the wandered
// point (record_lights), so the cap is the look's, not the bias's.
const float kFlameWander = 0.2f;
const float kFlameLean = 0.5f;
const float kFlameWanderMax = 0.6f;
// How many shadowed flames may wander at once (record_lights): the nearest
// and brightest, by the light list's own importance order. The rest keep a
// fixed light and a fixed shadow, which past the first few fires nobody is
// close enough to see swing.
const int kMovingFlames = 4;
// Faces a frame spent redrawing wandering flames, on top of the twelve the
// lights already have for what really moved, was placed or went stale.
const uint32_t kFlameFacesPerFrame = 12;
// The shelter: walls within this far of a flame, along the four
// horizontal axes. Three or more is indoors; two is a corner.
const float kShelterReach = 5.0f;
// A flame's flicker: three incommensurate sines, about +-20% at worst. A
// light with flicker 0 is steady.
//
// HOW FAST IT FLICKERS IS THE FLAME'S OWN SIZE, not a constant. A pool
// fire puffs at about 1.5 / sqrt(D) Hz, so a half-metre campfire gutters
// at ~2 Hz and a candle's centimetre of flame oscillates near 10 -- two
// different things, and until 2026-12-05 every light in the engine used
// the CAMPFIRE's band (1.3, 2.2, 3.7 Hz). That is the worst place to
// put a candle: the eye's sensitivity to luminance flicker peaks around
// 8-10 Hz and falls away below 4, so one authored at 0.45 was swinging
// its room by +-9% where almost nobody could see it, and read as no
// flicker at all. The band is the LIGHT'S OWN LUMENS now -- a flame's
// area goes with its output, its width with the root of that, and the
// frequency with the root again, so f scales as lumens^-1/4 -- against
// the campfire these numbers already describe. One law, nothing to keep
// in step by hand, which is the rule spark_frame takes its own rate and
// radius by. A candle lands at 4.3, 7.1 and 12.0 Hz.
//
// The AMPLITUDE stays authored, and note that physics would have it the
// other way round: a big fire is many flamelets averaging out where a
// candle is one oscillator, so a candle ought to swing MORE than a
// campfire rather than less. But how much a light wobbles is a look,
// and a candle by the bed wants to be subtle: flicker is that dial.
// The band, by the pool-fire law above. Shared, because a flame WANDERS
// at the same rate as it brightens: it is one oscillation, seen as a
// position instead of as a brightness.
float flame_freq(float lumens) {
    const float ref = 1500.0f;   // a campfire, whose band these numbers are
    const float f = std::pow(ref / (lumens > 1.0f ? lumens : 1.0f), 0.25f);
    return f < 0.5f ? 0.5f : (f > 4.0f ? 4.0f : f);
}

float flame(float t, uint32_t seed, float amount, float lumens) {
    const float s = float(seed % 997u) * 0.37f;
    const float f = flame_freq(lumens);
    return 1.0f + amount * (0.10f * std::sin(t * 8.3f * f + s) + 0.06f * std::sin(t * 13.7f * f + s * 1.7f) +
                            0.04f * std::sin(t * 23.1f * f + s * 2.3f));
}

// A FLAME IS NOT A FIXED POINT, and a light that never moves throws
// shadows that never move however hard it flickers -- which is most of
// what tells the eye a room is lit by fire rather than by a bulb on a
// dimmer. The luminous centre wanders over a fraction of the flame's own
// WIDTH, and that width is already a law: 0.5 sqrt(lumens / 1500) m, the
// radius spark_frame scatters its sparks over, so a campfire is half a
// metre across and a candle five centimetres and neither is typed twice.
// Three incommensurate rates per axis, so the path is a wander and not a
// circle.
//
// AND THE WIND BENDS IT. `draught` is flame_draught's answer -- 1 in still
// air or behind walls, up to 1 + kFlameWindMax in a gale -- and it does two
// things: the sway grows (a draught tears a flame about), and the whole
// flame LEANS downwind, by up to half its width, wavering as the gusts
// do. So a fire in the open throws its shadows upwind of everything and
// swings them as the gusts cross it; the same fire inside a hut sways and
// does not lean.
//
// The wander is a REAL move: record_lights redraws the flame's shadow
// faces from the wandered point, and between redraws the light holds where
// its faces were drawn.
void flame_wander(float t, uint32_t seed, float amount, float lumens, float draught,
                  float wx, float wz, float gain, float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    if (amount <= 0.0f || gain <= 0.0f) return;
    const float f = flame_freq(lumens);
    const float width = 0.5f * std::sqrt((lumens > 1.0f ? lumens : 1.0f) / 1500.0f);
    float gust = (draught - 1.0f) / kFlameWindMax;
    gust = gust < 0.0f ? 0.0f : (gust > 1.0f ? 1.0f : gust);
    const float still = kFlameWander * width * amount * gain;
    const float amp = still * (1.0f + gust);
    const float s = float(seed % 991u) * 0.41f;
    out[0] = amp * (0.7f * std::sin(t * 6.1f * f + s) +
                    0.3f * std::sin(t * 17.3f * f + s * 2.1f));
    out[2] = amp * (0.7f * std::sin(t * 7.9f * f + s * 1.3f) +
                    0.3f * std::sin(t * 19.7f * f + s * 2.9f));
    // Up and down by the still-air sway only: a flame bent by the wind
    // does not bob into the logs under it.
    out[1] = still * 0.4f * std::sin(t * 11.3f * f + s * 1.7f);
    const float lean = kFlameLean * width * gust * gain *
                       (0.8f + 0.2f * std::sin(t * 2.3f * f + s * 0.7f));
    out[0] += wx * lean;
    out[2] += wz * lean;
    const float cap = kFlameWanderMax * width * (gain > 1.0f ? gain : 1.0f);
    const float d2 = out[0] * out[0] + out[1] * out[1] + out[2] * out[2];
    if (d2 > cap * cap) {
        const float k = cap / std::sqrt(d2);
        out[0] *= k; out[1] *= k; out[2] *= k;
    }
}
}  // namespace

// HOW HARD A FLAME GUTTERS IS THE AIR MOVING PAST IT. In still air it
// flickers by buoyancy alone, which is the authored amount; a draught
// stretches and tears it, and that fluctuation grows with the speed. The
// wind at the light is the weather's mean times the GUST FIELD at that
// spot -- wind.h's own, the one the grass bends in and the smoke drifts
// on, so a gust crossing a meadow reaches the fire, the sward and the
// air at one speed and the fire flares as it passes, with no clock of
// its own and nothing stored.
//
// SHELTERED BY WALLS ROUND IT (flame_shelter): built pieces within 5 m of
// the flame along at least three of the four horizontal axes are a room,
// and a flame in a room does not feel the weather at all; two is a corner
// and halves it. It used to be the build field's 32-ray SKY share, which
// answered a different question -- an open-roofed courtyard is sheltered
// from wind and wide open to the sky -- and only within the camera's
// gather. A fire in a CAVE is still not sheltered (gaps.md).
float Renderer::flame_shelter(uint32_t id, const float p[3]) const {
    if (!structures_ || structures_->pieces().empty()) return 1.0f;
    const uint64_t gen = structures_->generation();
    if (id != ~0u) {
        auto it = flame_shelter_.find(id);
        if (it != flame_shelter_.end() && it->second.gen == gen && it->second.pos[0] == p[0] &&
            it->second.pos[1] == p[1] && it->second.pos[2] == p[2])
            return it->second.open;
    }
    float dist[4];
    const int walls = flame_walls(p, dist);
    const float open = walls >= 3 ? 0.0f : (walls == 2 ? 0.5f : 1.0f);
    if (id != ~0u) {
        if (flame_shelter_.size() > 4096) flame_shelter_.clear();
        FlameShelter& c = flame_shelter_[id];
        c.pos[0] = p[0]; c.pos[1] = p[1]; c.pos[2] = p[2];
        c.gen = gen;
        c.open = open;
    }
    return open;
}

// THREE HEIGHTS AN AXIS, not one: a wall on a rise behind a fire stands
// with its foot above the flame, and a ray at the flame's own height passes
// under it -- the first measurement of this missed a wall by 7 cm. A wall
// that low over the fire still takes the wind, so an axis counts if a ray
// just under the flame, half a metre over it or 1.2 m over it meets a piece
// within 5 m.
int Renderer::flame_walls(const float p[3], float dist[4]) const {
    for (int k = 0; k < 4; ++k) dist[k] = -1.0f;
    if (!structures_ || structures_->pieces().empty()) return 0;
    const build::BuildBvh& bvh = structures_->gi_bvh();
    static const float kDirs[4][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float kLift[3] = {-0.3f, 0.5f, 1.2f};
    int walls = 0;
    for (int k = 0; k < 4; ++k) {
        float best = -1.0f;
        for (int h = 0; h < 3; ++h) {
            const float q[3] = {p[0], p[1] + kLift[h], p[2]};
            float tm = kShelterReach;
            int face = -1;
            if (bvh.nearest(q, kDirs[k], tm, face) >= 0 && (best < 0.0f || tm < best)) best = tm;
        }
        dist[k] = best;
        if (best >= 0.0f) ++walls;
    }
    return walls;
}

float Renderer::flame_draught(const float p[3], uint32_t id) const {
    if (flame_draught_ <= 0.0f || weather_now_.wind_speed <= 0.0f) return 1.0f;
    float u = weather_now_.wind_speed *
              wind_gust_at(p[0], p[2], weather_now_.wind_dir[0], weather_now_.wind_dir[1],
                           weather_now_.gust, weather_now_.drift[0], weather_now_.drift[1],
                           float(weather_t_));
    u *= flame_shelter(id, p);
    const float k = u * kFlameWind * flame_draught_;
    return 1.0f + (k > kFlameWindMax ? kFlameWindMax : k);
}

// THE FLAMES (docs/adr-025, "The flame"): drawn as procedural FLAME CARDS,
// never as a column of particles. One card each for the carried torch (at
// its drawn head) and every flickering light under kFlameClusterLumens (a
// candle); a fire over it -- a campfire -- is a CLUSTER of five over its bed,
// a tall one in the middle and four lower round it, each its own flame, so
// the fire has depth from every side and breaks into tongues as one. Sizes
// follow the light's own lumens (a candle's 1.2 cm by 3.4, a torch's 17 by
// 35, a campfire's middle 34 by 85); a big flame flickers more slowly, as
// real ones do (about 1 / sqrt of its size). Every card leans with the
// draught at its light, and a carried one trails behind the way it moves.
std::vector<Particles::FlameCard> Renderer::build_flame_cards(const ViewConstants& view) {
    std::vector<Particles::FlameCard> out;
    const float t = std::fmod(view.time, 512.0f);
    // The lean is the light's, so a cluster leans as one.
    auto lean_of = [&](const LocalLight& L, const float vel[3], float lean[3]) {
        const float dr = flame_draught(L.pos, L.id);
        float lx = weather_now_.wind_dir[0] * (dr - 1.0f) * 0.6f - vel[0] * 0.1f;
        float lz = weather_now_.wind_dir[1] * (dr - 1.0f) * 0.6f - vel[2] * 0.1f;
        const float ll = std::sqrt(lx * lx + lz * lz);
        if (ll > 1.1f) { lx *= 1.1f / ll; lz *= 1.1f / ll; }
        lean[0] = lx; lean[1] = 0.0f; lean[2] = lz;
    };
    auto card = [&](float x, float y, float z, float width, float height, const float lean[3],
                    uint32_t key, float nits, float style) {
        if (out.size() >= Particles::kMaxFlameCards) return;
        Particles::FlameCard c = {};
        c.base[0] = x; c.base[1] = y; c.base[2] = z;
        c.width = width;
        c.height = height;
        for (int k = 0; k < 3; ++k) c.lean[k] = lean[k];
        uint32_t h = key * 2654435761u + 0x9E3779B9u;
        h ^= h >> 15;
        c.seed = float(h & 0xFFFFu) * (100.0f / 65536.0f);
        // A flame's flicker goes as about 1 / sqrt(its size): a torch's card
        // (17 cm) is the reference, and only bigger ones are slowed.
        const float slow = (std::min)(1.0f, std::sqrt(0.17f / (std::max)(width, 1e-3f)));
        c.time = t * slow;
        c.nits = nits;
        c.style = style;
        out.push_back(c);
    };
    auto add = [&](const LocalLight& L, const float vel[3]) {
        const float lm = (std::max)(L.lumens, 1.0f);
        float lean[3];
        lean_of(L, vel, lean);
        if (lm >= kFlameClusterLumens) {
            // A campfire (1500 lm, its light 0.5-0.62 m over the ground):
            // the flames stand on the embers among the logs.
            const float s = (std::min)(1.6f, (std::max)(0.6f, std::sqrt(lm / 1500.0f)));
            const float foot = L.pos[1] - 0.55f * s;
            uint32_t r = L.id * 747796405u + 2891336453u;
            auto rnd = [&]() {
                r = r * 747796405u + 2891336453u;
                const uint32_t w = ((r >> ((r >> 28u) + 4u)) ^ r) * 277803737u;
                return float(((w >> 22u) ^ w) & 0xFFFFu) / 65535.0f;
            };
            card(L.pos[0], foot, L.pos[2], 0.5f * s, 1.05f * s, lean, L.id, 2.0f, -1.0f);
            const float a0 = 6.2831853f * rnd();
            for (int k = 0; k < 4; ++k) {
                const float a = a0 + 6.2831853f * (float(k) + 0.3f * (rnd() - 0.5f)) / 4.0f;
                const float rr = (0.12f + 0.08f * rnd()) * s;
                const float w = (0.3f + 0.1f * rnd()) * s;
                const float hgt = (0.6f + 0.3f * rnd()) * s;
                card(L.pos[0] + rr * std::cos(a), foot - 0.02f * s, L.pos[2] + rr * std::sin(a), w, hgt,
                     lean, L.id * 31u + uint32_t(k) + 1u, 1.6f, -1.0f);
            }
            return;
        }
        // A candle's flame is slim, 3:1; a torch's broad, 2:1, and it rises
        // out of its burning head rather than standing on it.
        const bool wick = lm < 60.0f;
        // BIGGER BY DAY, by the same measure of day the card's shader takes: a
        // candle's 1.2 cm flame is a few pixels against a sunlit room.
        const float day = (std::min)(1.0f, std::log((std::max)(fire_gain(), 1.0f)) / 9.0f);
        const float width = 0.012f * std::pow(lm / 13.0f, 0.85f) * (wick ? 1.0f : 1.4f) *
                            (1.0f + (wick ? 0.45f : 0.15f) * day);
        const float height = (wick ? 2.8f : 2.1f) * width;
        card(L.pos[0], L.pos[1] - (wick ? 0.4f : 0.55f) * height, L.pos[2], width, height, lean, L.id,
             wick ? 14.0f : 7.0f, wick ? 1.0f : 0.0f);
    };
    if (torch_on_ && torch_anchored_) {
        LocalLight L = make_torch();
        L.id = 0;
        for (int k = 0; k < 3; ++k) L.pos[k] = torch_anchor_[k];
        float vel[3] = {0, 0, 0};
        const float dt = view.time - torch_prev_t_;
        if (torch_prev_ok_ && dt > 1e-4f && dt < 0.25f)
            for (int k = 0; k < 3; ++k) vel[k] = (torch_anchor_[k] - torch_prev_[k]) / dt;
        if (dt != 0.0f || !torch_prev_ok_) {
            for (int k = 0; k < 3; ++k) torch_prev_[k] = torch_anchor_[k];
            torch_prev_t_ = view.time;
            torch_prev_ok_ = true;
        }
        add(L, vel);
    } else {
        torch_prev_ok_ = false;
    }
    // Bodies on fire: many small tongues, dimmer than a torch's, or together
    // they are one white shape with nobody in it. One lean a body.
    {
        uint32_t who = 0;
        float lean[3] = {0, 0, 0};
        for (const BodyFlame& b : body_flames_) {
            if (b.light != who) {
                LocalLight L;
                L.id = who = b.light;
                for (int k = 0; k < 3; ++k) L.pos[k] = b.at[k];
                lean_of(L, b.vel, lean);
                // Rooted all over a body, a long lean reads as spikes.
                const float ll = std::hypot(lean[0], lean[2]);
                if (ll > 0.55f) { lean[0] *= 0.55f / ll; lean[2] *= 0.55f / ll; }
            }
            card(b.at[0], b.at[1], b.at[2], b.width, b.height, lean, b.key, 3.2f, -0.45f);
        }
    }
    // The rest NEAREST FIRST, within kFlameCardReach: a camp of many fires
    // runs out of cards at the far ones, which are a few pixels anyway.
    std::vector<std::pair<float, const LocalLight*>> fires;
    for (const LocalLight& L : lights_) {
        if (L.flicker <= 0.0f || !L.card) continue;
        const float dx = L.pos[0] - view.cam_pos[0], dy = L.pos[1] - view.cam_pos[1],
                    dz = L.pos[2] - view.cam_pos[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > kFlameCardReach * kFlameCardReach) continue;
        fires.push_back({d2, &L});
    }
    std::sort(fires.begin(), fires.end(),
              [](const std::pair<float, const LocalLight*>& a, const std::pair<float, const LocalLight*>& b) {
                  return a.first < b.first;
              });
    const float none[3] = {0, 0, 0};
    for (const auto& n : fires) add(*n.second, none);
    return out;
}

float Renderer::flame_offset(const LocalLight& L, float t, float out[3]) const {
    const float dr = L.flicker > 0.0f ? flame_draught(L.pos, L.id) : 1.0f;
    flame_wander(t, L.id * 2654435761u + 29u, L.flicker, L.lumens, dr,
                 weather_now_.wind_dir[0], weather_now_.wind_dir[1], flame_wander_, out);
    return dr;
}

void Renderer::record_lights(const ViewConstants& view) {
    // The stats this frame index last wrote have landed: the frame's fence
    // was waited for before its allocator came back.
    if (stats_pending_[frame_]) {
        void* p = nullptr;
        D3D12_RANGE rr = {0, 16};
        if (SUCCEEDED(stats_rb_[frame_]->Map(0, &rr, &p))) {
            const UINT* s = static_cast<const UINT*>(p);
            light_stats_.overflowed = s[0];
            light_stats_.max_in_cluster = s[1];
            light_stats_.clusters_lit = s[2];
            light_stats_.cluster_items = s[3];
            D3D12_RANGE nr = {0, 0};
            stats_rb_[frame_]->Unmap(0, &nr);
        }
        stats_pending_[frame_] = false;
    }
    // ...and so has the particle layer's light-group readback, for the same
    // reason and on the same contract (ADR-008 decision 7). Read before the
    // list below is built, since that is what it feeds.
    if (particles_on_ && particles_.ready()) particles_.read_groups(UINT(frame_));

    // --- this frame's lights: the torch at the camera, then the placed ones
    struct Active { LocalLight l; float importance; };
    std::vector<Active> act;
    act.reserve(lights_.size() + 1);
    const float* cam = view.cam_pos;
    if (torch_on_) {
        Active a;
        a.l = make_torch();
        a.l.id = 0;
        // In the right hand, a little low and ahead of the eye. The flame
        // wanders a centimetre or two, which the shadows follow: they are
        // redrawn every frame for a light that moves anyway.
        const float t = view.time;
        for (int k = 0; k < 3; ++k)
            a.l.pos[k] = torch_anchored_ ? torch_anchor_[k]
                                         : cam[k] + view.cam_right[k] * 0.35f - view.cam_up[k] * 0.30f +
                                               view.cam_fwd[k] * 0.45f;
        a.l.pos[0] += 0.012f * std::sin(t * 9.1f);
        a.l.pos[1] += 0.015f * std::sin(t * 11.3f + 1.0f);
        a.l.pos[2] += 0.012f * std::sin(t * 7.7f + 2.0f);
        a.importance = 1e30f;   // the light in your hand is always the one that matters
        act.push_back(a);
    }
    // The placed lights, then the mushroom clusters' round the camera (ids
    // stable per cluster, so a cluster keeps its shadow slot).
    std::vector<LocalLight> emitters;
    if (mushrooms_on_) mushrooms_.lights(cam, emitters);
    // Particle groups that are alight (ADR-008 decision 7): ordinary lights
    // with no budget of their own, so a fire near the camera outranks a
    // spark shower across the clearing by the sort below and by nothing
    // else. They are a frame or two behind the simulation, which for a
    // shower that lives a second is not visible.
    if (particles_on_ && particle_lights_on_ && particles_.ready())
        particles_.lights(emitters);
    for (size_t i = 0; i < lights_.size() + emitters.size(); ++i) {
        Active a;
        a.l = i < lights_.size() ? lights_[i] : emitters[i - lights_.size()];
        const float dx = a.l.pos[0] - cam[0], dy = a.l.pos[1] - cam[1], dz = a.l.pos[2] - cam[2];
        a.importance = a.l.lumens / (std::max)(dx * dx + dy * dy + dz * dz, 1.0f);
        act.push_back(a);
    }
    std::stable_sort(act.begin(), act.end(), [](const Active& x, const Active& y) { return x.importance > y.importance; });

    // Dark vision's light presence: the illuminance the lights put on the
    // ground under the eye -- where the player stands and looks, not the eye
    // itself, or a torch carried by a camera 22 m up lit "the view" and
    // opened the night -- as lumens over 4 pi d^2 inside each light's range.
    // A light counts only in clear view of that point (the application's
    // physics ray); the carried torch always, it is in the player's hand.
    {
        float at[3] = {cam[0], cam[1], cam[2]};
        // No physics hit (a still has no terrain bodies): the generated
        // ground if it lies below the eye, else (under rock) standing height.
        const float gen = world_.height(cam[0], cam[2]);
        at[1] = gen < cam[1] ? gen + 0.5f : cam[1] - 1.6f;
        if (ray_query_) {
            const float down[3] = {0.0f, -1.0f, 0.0f};
            const float h = ray_query_(cam, down, 40.0f);
            if (h >= 0.0f) at[1] = cam[1] - (std::max)(0.0f, h - 0.5f);
        }
        float lux = 0.0f;
        for (size_t i = 0; i < act.size() && i < 64; ++i) {
            const LocalLight& l = act[i].l;
            const float dx = l.pos[0] - at[0], dy = l.pos[1] - at[1], dz = l.pos[2] - at[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= l.range * l.range) continue;
            const float w = 1.0f - d2 / (l.range * l.range);
            const float e = l.lumens / (12.566371f * (std::max)(d2, 0.25f)) * w * w;
            if (e * 8.0f < dark_.lit_lux_lo) continue;   // too faint to matter: no ray
            const bool torch = torch_on_ && l.id == 0u;
            if (!torch && ray_query_) {
                const float d = std::sqrt(d2);
                if (d > 0.6f) {
                    const float dir[3] = {dx / d, dy / d, dz / d};
                    if (ray_query_(at, dir, d - 0.5f) >= 0.0f) continue;   // something in between
                }
            }
            lux += e;
        }
        // AND WHAT THE BUILDING ITSELF GIVES OFF (ADR-012 phase 3). An
        // emissive piece is a LIGHT IN VIEW by every meaning the player
        // has -- it is the thing making the room visible -- but it is not
        // in the light list and never has been: it lights its room off
        // the surface cache, with no entry, no shadow cube and no lumens.
        // So a room lit by a lamp panel was metered as UNLIT, the eye
        // stayed at the open-sky or underground floor instead of
        // `floor_lit`, and the room read one and a half to three and a
        // half stops darker than it is. The windows and the lamp each
        // worked; the EYE did not know the lamp was there.
        //
        // At the same point the local lights are measured from -- the
        // ground under the eye, not the eye -- and through the same rays
        // the cache traces, so a wall between the two blocks it exactly.
        if (structures_ && build_field_.emitters() > 0) {
            // ANALYTIC, NOT `emit_at`. That is a 32-ray estimate, and a
            // 1 m panel across a room is under one ray in thirty-two --
            // it reads 0 lux from most places and something from a few,
            // which as an EXPOSURE input would pump the whole picture as
            // the player walked. The cache can afford 1024 rays a texel;
            // a meter cannot, and does not need to.
            //
            // A flat emitter of radiance L and area A puts about L A / d2
            // on a point facing it, which is the same shape as the lumens
            // over 4 pi d2 above, with the same visibility ray and the
            // same reason: a lamp behind a wall lights nothing.
            build::Structures::Box eb[16];
            const size_t ne = structures_->boxes_near(at, kBgReach, 16, eb);
            for (size_t i = 0; i < ne; ++i) {
                const float L = (eb[i].em[0] + eb[i].em[1] + eb[i].em[2]) * (1.0f / 3.0f);
                if (L <= 0.0f) continue;
                const float dx = eb[i].c[0] - at[0], dy = eb[i].c[1] - at[1],
                            dz = eb[i].c[2] - at[2];
                const float d2 = (std::max)(0.25f, dx * dx + dy * dy + dz * dz);
                // Its biggest face, which is the one a panel emits from.
                const float f0 = 4.0f * eb[i].h[0] * eb[i].h[1];
                const float f1 = 4.0f * eb[i].h[0] * eb[i].h[2];
                const float f2 = 4.0f * eb[i].h[1] * eb[i].h[2];
                const float area = (std::max)(f0, (std::max)(f1, f2));
                const float e = L * area / d2;
                if (e * 8.0f < dark_.lit_lux_lo) continue;
                if (ray_query_) {
                    const float d = std::sqrt(d2);
                    if (d > 0.6f) {
                        const float dir[3] = {dx / d, dy / d, dz / d};
                        if (ray_query_(at, dir, d - 0.5f) >= 0.0f) continue;
                    }
                }
                lux += e;
            }
        }
        light_lux_eye_ = lux;
        const float lo = dark_.lit_lux_lo, hi = (std::max)(dark_.lit_lux_hi, lo + 1e-4f);
        const float s = (std::min)(1.0f, (std::max)(0.0f, (lux - lo) / (hi - lo)));
        light_presence_ = s * s * (3.0f - 2.0f * s);
    }
    if (act.size() > kMaxLights) act.resize(kMaxLights);

    // --- shadows: the most important shadowed lights keep or take a slot
    light_stats_.lights = UINT(act.size());
    light_stats_.shadowed = 0;
    light_stats_.faces_drawn = 0;
    light_stats_.chunk_draws = 0;
    light_stats_.body_redraws = 0;
    light_stats_.body_faces = 0;
    bool wanted[kMaxShadowLights] = {};
    std::vector<int> slot_of(act.size(), -1);
    if (light_shadows_on_) {
        std::vector<size_t> pick;
        for (size_t i = 0; i < act.size() && pick.size() < shadow_light_cap_; ++i)
            if (act[i].l.shadow) pick.push_back(i);
        // Keep the slots of lights still picked: their faces are cached there.
        for (size_t q = 0; q < pick.size(); ++q)
            for (UINT s = 0; s < kMaxShadowLights; ++s)
                if (shadow_slots_[s].light == act[pick[q]].l.id) { slot_of[pick[q]] = int(s); wanted[s] = true; }
        for (size_t q = 0; q < pick.size(); ++q) {
            if (slot_of[pick[q]] >= 0) continue;
            for (UINT s = 0; s < kMaxShadowLights; ++s) {
                if (wanted[s]) continue;
                shadow_slots_[s] = ShadowSlot();
                shadow_slots_[s].light = act[pick[q]].l.id;
                slot_of[pick[q]] = int(s);
                wanted[s] = true;
                break;
            }
        }
    }
    for (UINT s = 0; s < kMaxShadowLights; ++s) if (!wanted[s]) shadow_slots_[s] = ShadowSlot();

    // A FLAME'S WANDER IS A REAL MOVE (2026-12-19). Its shadow faces are
    // redrawn FROM the wandered point, as the carried torch's always were,
    // and between redraws the light HOLDS where its faces were drawn, so the
    // light and its shadows can never disagree. The first version moved only
    // the record and marched the shadow ray through the cube drawn at home;
    // a march is honest only to a fraction of the wander, and at a post's
    // silhouette that fraction showed as the shadow broken into steps.
    // `base` is each light's own position: what "has this light moved"
    // means everywhere else (the near field's fast lights, a genuine move's
    // redraw), so a wandering campfire is not a moving light to them.
    std::vector<std::array<float, 3>> base(act.size()), wpos(act.size());
    std::vector<char> is_flame(act.size(), 0);
    std::vector<float> draught(act.size(), 1.0f);
    {
        int moving = 0;
        for (size_t i = 0; i < act.size(); ++i) {
            LocalLight& L = act[i].l;
            for (int k = 0; k < 3; ++k) base[i][k] = wpos[i][k] = L.pos[k];
            if (L.flicker <= 0.0f) continue;
            draught[i] = flame_draught(L.pos, L.id);
            float wob[3];
            flame_wander(view.time, L.id * 2654435761u + 29u, L.flicker, L.lumens, draught[i],
                         weather_now_.wind_dir[0], weather_now_.wind_dir[1], flame_wander_, wob);
            if (wob[0] == 0.0f && wob[1] == 0.0f && wob[2] == 0.0f) continue;
            if (slot_of[i] < 0) {
                // No shadow to keep in step: it wanders for its light alone.
                for (int k = 0; k < 3; ++k) L.pos[k] += wob[k];
                continue;
            }
            if (moving >= kMovingFlames) continue;
            ++moving;
            is_flame[i] = 1;
            for (int k = 0; k < 3; ++k) wpos[i][k] = base[i][k] + wob[k];
        }
    }

    // Which slots draw their faces this frame: never drawn or moved first
    // (most important first, as `act` is sorted), then the stalest -- a
    // static light's faces are redrawn every few seconds so a dug hole or a
    // felled tree reaches its shadow -- within twelve faces.
    // The near field's fast lights: a shadowed light that moved, or took its
    // slot, within the last 60 frames -- the carried torch always (its flame
    // wanders), a campfire just dropped. Their probes ride the camera box's
    // timer with a short memory, so the bounce keeps up (near_field.h).
    // A light that MOVED within those frames (not one just placed) is
    // flagged in its record: the near field's FAR hits (past kNfSplit, and
    // the coarse level's) skip it, whose probes there keep a long memory and
    // would trail its old light.
    std::vector<char> is_moving(act.size(), 0);
    {
        std::vector<float> fast;
        for (size_t i = 0; i < act.size(); ++i) {
            if (slot_of[i] < 0) continue;
            ShadowSlot& sl = shadow_slots_[slot_of[i]];
            const float dx = base[i][0] - sl.base[0], dy = base[i][1] - sl.base[1], dz = base[i][2] - sl.base[2];
            const bool moved = sl.ready && dx * dx + dy * dy + dz * dz > 1e-4f;
            if (!sl.ready || moved) sl.fast_until = post_frame_ + 60;
            if (moved) sl.moving_until = post_frame_ + 60;
            if (sl.moving_until > post_frame_) is_moving[i] = 1;
            if (sl.fast_until <= post_frame_) continue;
            fast.push_back(base[i][0]);
            fast.push_back(base[i][1]);
            fast.push_back(base[i][2]);
            fast.push_back(act[i].l.range);
        }
        near_.set_fast_lights(fast);
    }
    // WHAT THE WORLD'S DRAWN CONTENT LOOKS LIKE THIS FRAME (ADR-010
    // decision 8a). A cached face only goes stale when something that
    // would be drawn into it has moved, and in a finished room nothing
    // has: the counters below stand still and the four-second timer never
    // fires. While the player walks, chunks mesh and tiles stream, so it
    // fires exactly as often as it used to. Mixed rather than summed, so
    // one counter going up as another goes down is not invisible.
    {
        unsigned long long g = 1469598103934665603ull;
        auto mix = [&](unsigned long long v) { g ^= v; g *= 1099511628211ull; };
        meshed_total_ += stats_.meshed_this_frame;
        mix(edits_.generation());
        mix(structures_ ? structures_->generation() : 0ull);
        mix(meshed_total_);
        mix(static_cast<unsigned long long>(stats_.resident));
        mix(static_cast<unsigned long long>(tree_field_.tiles_resident()));
        mix(static_cast<unsigned long long>(rock_field_.rocks().size()));
        mix(static_cast<unsigned long long>(rock_field_.tiles_resident()));
        world_gen_ = g;
    }
    std::vector<size_t> redraw;
    {
        UINT budget = kMaxFacesPerFrame;
        std::vector<size_t> stale, wander;
        for (size_t i = 0; i < act.size(); ++i) {
            if (slot_of[i] < 0) continue;
            ShadowSlot& sl = shadow_slots_[slot_of[i]];
            const float dx = base[i][0] - sl.base[0], dy = base[i][1] - sl.base[1], dz = base[i][2] - sl.base[2];
            const bool moved = dx * dx + dy * dy + dz * dz > 1e-4f;
            const int faces = act[i].l.type == 1 ? 1 : 6;
            if (!sl.ready || moved || sl.dirty) {
                if (UINT(faces) <= budget) { redraw.push_back(i); budget -= faces; }
            } else if (is_flame[i]) {
                const float wx = wpos[i][0] - sl.pos[0], wy = wpos[i][1] - sl.pos[1], wz = wpos[i][2] - sl.pos[2];
                if (wx * wx + wy * wy + wz * wz > 4e-6f) wander.push_back(i);   // 2 mm
            } else if (post_frame_ - sl.drawn > 240 && (sl.world_gen != world_gen_ || light_poll_)) {
                stale.push_back(i);
            }
        }
        std::sort(stale.begin(), stale.end(), [&](size_t x, size_t y) {
            return shadow_slots_[slot_of[x]].drawn < shadow_slots_[slot_of[y]].drawn;
        });
        for (size_t q = 0; q < stale.size(); ++q) {
            const int faces = act[stale[q]].l.type == 1 ? 1 : 6;
            if (UINT(faces) <= budget) { redraw.push_back(stale[q]); budget -= faces; }
        }
        // The wandering flames take a budget of their own, the longest
        // waiting first: two fires share it, rather than the brighter one
        // redrawn every frame and the other never.
        std::sort(wander.begin(), wander.end(), [&](size_t x, size_t y) {
            return shadow_slots_[slot_of[x]].drawn < shadow_slots_[slot_of[y]].drawn;
        });
        UINT fbudget = kFlameFacesPerFrame;
        for (size_t q = 0; q < wander.size(); ++q) {
            const int faces = act[wander[q]].l.type == 1 ? 1 : 6;
            if (UINT(faces) <= fbudget) { redraw.push_back(wander[q]); fbudget -= faces; }
        }
        light_stats_.flame_redraws = UINT(kFlameFacesPerFrame - fbudget) / 6u;
    }
    // A flame redrawn this frame goes to where its wander has it; one that
    // is not HOLDS where its faces were drawn, so its light and its
    // shadows agree on every frame.
    {
        std::vector<char> drawn_now(act.size(), 0);
        for (size_t q = 0; q < redraw.size(); ++q) drawn_now[redraw[q]] = 1;
        for (size_t i = 0; i < act.size(); ++i) {
            if (!is_flame[i]) continue;
            const ShadowSlot& sl = shadow_slots_[slot_of[i]];
            for (int k = 0; k < 3; ++k)
                act[i].l.pos[k] = drawn_now[i] ? wpos[i][k] : (sl.ready ? sl.pos[k] : base[i][k]);
        }
    }

    // --- the faces' matrices, for what is redrawn
    static const float kAxis[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float kUp[6][3] = {{0, 1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, 1, 0}};
    // `tile` is the FACE TABLE's index (slot * 6 + face), which is what the
    // light record points at; where the tile sits in the atlas, and how big
    // it is, is `light_tile_rect`'s business and differs by slot now.
    struct FaceDraw { UINT tile; UINT ax, ay, asize; float vp[16]; float right[3], up[3]; float pos[3]; float range; bool body; float clear; };
    std::vector<FaceDraw> draws;
    // The player's body: its bound, and the pose's serial (it moves 3 mm).
    float body_c[3] = {0, 0, 0}, body_r = 0.0f;
    // BIOMES_NO_BODY_LIGHT_SHADOW=1: the old behaviour, for A/B.
    static const bool body_off = std::getenv("BIOMES_NO_BODY_LIGHT_SHADOW") != nullptr;
    const bool body = !body_off && mode_ != Mode::Wireframe && character_.bounds(body_c, body_r);
    const unsigned long long body_serial = character_.pose_serial();
    auto face_of = [&](const LocalLight& L, const float pos[3], int fc, FaceDraw& d) {
        const float* fwd = L.type == 1 ? L.spot_dir : kAxis[fc];
        const float* uph = L.type == 1 ? kUp[0] : kUp[fc];
        const float fov = L.type == 1 ? (std::min)(2.0f * L.spot_outer_deg + 10.0f, 150.0f) : 95.0f;
        light_face(pos, fwd, uph, fov, L.range, d.vp, d.right, d.up);
        for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
        d.range = L.range;
        d.clear = (torch_on_ && L.id == 0u) ? kTorchBodyClear : 0.0f;
        // Does the body's sphere reach into this face's frustum?
        d.body = false;
        if (body) {
            float pl[6][4];
            planes_of(d.vp, pl);
            d.body = true;
            for (int p = 0; p < 6 && d.body; ++p)
                d.body = pl[p][0] * body_c[0] + pl[p][1] * body_c[1] + pl[p][2] * body_c[2] + pl[p][3] >= -body_r;
        }
    };
    auto push_face = [&](FaceDraw& d) {
        LightFaceGpu& g = faces_cpu_[d.tile];
        std::memcpy(g.view_proj, d.vp, sizeof g.view_proj);
        g.rect[0] = float(d.ax) / float(kLightAtlas);
        g.rect[1] = float(d.ay) / float(kLightAtlas);
        g.rect[2] = float(d.asize) / float(kLightAtlas);
        g.rect[3] = 1.0f / float(kLightAtlas);
        draws.push_back(d);
    };
    std::vector<bool> whole(act.size(), false);
    for (size_t q = 0; q < redraw.size(); ++q) {
        const LocalLight& L = act[redraw[q]].l;
        const int s = slot_of[redraw[q]];
        const int faces = L.type == 1 ? 1 : 6;
        uint32_t mask = 0;
        for (int fc = 0; fc < faces; ++fc) {
            FaceDraw d;
            d.tile = UINT(s) * 6 + UINT(fc);
            light_tile_rect(UINT(s), fc, d.ax, d.ay, d.asize);
            face_of(L, L.pos, fc, d);
            if (d.body) mask |= 1u << fc;
            push_face(d);
        }
        ShadowSlot& sl = shadow_slots_[s];
        sl.ready = true;
        for (int k = 0; k < 3; ++k) {
            sl.pos[k] = L.pos[k];
            sl.base[k] = base[redraw[q]][k];
        }
        sl.drawn = post_frame_;
        sl.world_gen = world_gen_;
        sl.dirty = false;
        sl.faces = faces;
        sl.body_faces = mask;
        sl.body_serial = body_serial;
        whole[redraw[q]] = true;
    }
    // A light not redrawn whole keeps its faces, which hold the body where
    // it stood when they were drawn: redraw the faces it is in now and the
    // ones it was in, at the light's cached position, when the pose moved
    // or the body came or went. Most important lights first.
    {
        UINT budget = kMaxBodyFacesPerFrame;
        for (size_t i = 0; i < act.size() && budget > 0; ++i) {
            if (slot_of[i] < 0 || whole[i]) continue;
            ShadowSlot& sl = shadow_slots_[slot_of[i]];
            if (!sl.ready) continue;
            if (!body && sl.body_faces == 0) continue;
            const LocalLight& L = act[i].l;
            const int faces = L.type == 1 ? 1 : 6;
            FaceDraw fd[6];
            uint32_t now = 0;
            if (body) {
                const float dx = body_c[0] - sl.pos[0], dy = body_c[1] - sl.pos[1], dz = body_c[2] - sl.pos[2];
                const float reach = L.range + body_r;
                if (dx * dx + dy * dy + dz * dz < reach * reach)
                    for (int fc = 0; fc < faces; ++fc) {
                        face_of(L, sl.pos, fc, fd[fc]);
                        if (fd[fc].body) now |= 1u << fc;
                    }
            }
            if (now == sl.body_faces && (now == 0 || body_serial == sl.body_serial)) continue;
            const uint32_t want = now | sl.body_faces;
            UINT n = 0;
            for (int fc = 0; fc < faces; ++fc) n += (want >> fc) & 1u;
            if (n > budget) continue;   // next frame
            budget -= n;
            for (int fc = 0; fc < faces; ++fc) {
                if (!((want >> fc) & 1u)) continue;
                if (!((now >> fc) & 1u)) face_of(L, sl.pos, fc, fd[fc]);   // not computed above
                fd[fc].tile = UINT(slot_of[i]) * 6 + UINT(fc);
                light_tile_rect(UINT(slot_of[i]), fc, fd[fc].ax, fd[fc].ay, fd[fc].asize);
                push_face(fd[fc]);
            }
            sl.body_faces = now;
            sl.body_serial = body_serial;
            ++light_stats_.body_redraws;
        }
    }

    // --- the GPU records
    LocalLightGpu* gl = static_cast<LocalLightGpu*>(lights_up_cpu_[frame_]);
    for (size_t i = 0; i < act.size(); ++i) {
        const LocalLight& L = act[i].l;
        LocalLightGpu g = {};
        const float dr = draught[i];
        const float amt = L.flicker * dr;
        const float cd = L.lumens / (4.0f * 3.14159265f) *
                         flame(view.time, L.id * 2654435761u + 17u, amt, L.lumens);
        for (int k = 0; k < 3; ++k) {
            g.pos[k] = L.pos[k];
            g.intensity[k] = L.color[k] * cd;
            g.spot_dir[k] = L.spot_dir[k];
        }
        g.range = L.range;
        g.type = float(L.type);
        g.cos_outer = std::cos(L.spot_outer_deg * 3.14159265f / 180.0f);
        g.cos_inner = std::cos(L.spot_inner_deg * 3.14159265f / 180.0f);
        g.shadow = (slot_of[i] >= 0 && shadow_slots_[slot_of[i]].ready) ? slot_of[i] * 6 : -1;
        if (g.shadow >= 0) ++light_stats_.shadowed;
        g.moving = is_moving[i] ? 1.0f : 0.0f;
        g.flame = L.flicker > 0.0f ? 1.0f : 0.0f;
        gl[i] = g;
    }
    std::memcpy(faces_up_cpu_[frame_], faces_cpu_, sizeof faces_cpu_);

    // --- the clusters' constants, for the cluster pass and every lit shader
    const float lscale = float(kClusterZ) / std::log(kClusterFar / kClusterNear);
    ClusterConstants cc = {};
    for (int k = 0; k < 3; ++k) {
        cc.cam_pos[k] = cam[k];
        cc.cam_right[k] = view.cam_right[k];
        cc.cam_up[k] = view.cam_up[k];
        cc.cam_fwd[k] = view.cam_fwd[k];
    }
    cc.light_count = UINT(act.size());
    cc.tan_half_fov = view.tan_half_fov;
    cc.aspect = view.aspect;
    cc.near_z = kClusterNear;
    cc.far_z = kClusterFar;
    cc.log_scale = lscale;
    std::memcpy(cluster_cb_cpu_[frame_], &cc, sizeof cc);
    cluster_consts_[0][0] = float(kClusterX); cluster_consts_[0][1] = float(kClusterY);
    cluster_consts_[0][2] = float(kClusterZ); cluster_consts_[0][3] = float(act.size());
    cluster_consts_[1][0] = kClusterNear;     cluster_consts_[1][1] = lscale;
    cluster_consts_[1][2] = float(rw_);    cluster_consts_[1][3] = float(rh_);
    for (int k = 0; k < 3; ++k) cluster_consts_[2][k] = view.cam_fwd[k];
    cluster_consts_[2][3] = 0.0f;

    // --- copies, the cluster pass, its stats
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    auto uavb = [&](ID3D12Resource* r) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        rb.UAV.pResource = r;
        cmd_->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    tr(lights_gpu_.Get(), read, D3D12_RESOURCE_STATE_COPY_DEST);
    tr(faces_gpu_.Get(), read, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!act.empty())
        cmd_->CopyBufferRegion(lights_gpu_.Get(), 0, lights_up_[frame_].Get(), 0, UINT64(act.size()) * sizeof(LocalLightGpu));
    cmd_->CopyBufferRegion(faces_gpu_.Get(), 0, faces_up_[frame_].Get(), 0, sizeof faces_cpu_);
    tr(lights_gpu_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
    tr(faces_gpu_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
    if (cluster_readable_) {
        tr(cluster_n_.Get(), read, ua);
        tr(cluster_ix_.Get(), read, ua);
    }
    cmd_->SetComputeRootSignature(cluster_root_.Get());
    cmd_->SetComputeRootConstantBufferView(0, cluster_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetComputeRootShaderResourceView(1, lights_gpu_->GetGPUVirtualAddress());
    cmd_->SetComputeRootUnorderedAccessView(2, cluster_n_->GetGPUVirtualAddress());
    cmd_->SetComputeRootUnorderedAccessView(3, cluster_ix_->GetGPUVirtualAddress());
    cmd_->SetComputeRootUnorderedAccessView(4, cluster_stats_->GetGPUVirtualAddress());
    cmd_->SetPipelineState(cluster_clear_pso_.Get());
    cmd_->Dispatch(1, 1, 1);
    uavb(cluster_stats_.Get());
    cmd_->SetPipelineState(cluster_pso_.Get());
    cmd_->Dispatch((kClusterCount + 63) / 64, 1, 1);
    uavb(cluster_stats_.Get());
    tr(cluster_n_.Get(), ua, read);
    tr(cluster_ix_.Get(), ua, read);
    cluster_readable_ = true;
    tr(cluster_stats_.Get(), ua, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd_->CopyBufferRegion(stats_rb_[frame_].Get(), 0, cluster_stats_.Get(), 0, 16);
    tr(cluster_stats_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, ua);
    stats_pending_[frame_] = true;

    if (draws.empty()) return;

    // --- the shadow faces: the chunks in each light's reach, and the trees
    tr(light_atlas_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = light_dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    cmd_->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = mesher_.indices()->GetGPUVirtualAddress();
    ibv.SizeInBytes = kSlots * kSlotIndices * 4;
    ibv.Format = DXGI_FORMAT_R32_UINT;
    std::vector<UINT> slots;
    for (size_t q = 0; q < draws.size(); ++q) {
        const FaceDraw& d = draws[q];
        const LONG x0 = LONG(d.ax), y0 = LONG(d.ay), sz = LONG(d.asize);
        D3D12_RECT rc = {x0, y0, x0 + sz, y0 + sz};
        D3D12_VIEWPORT vp = {};
        vp.TopLeftX = float(x0);
        vp.TopLeftY = float(y0);
        vp.Width = float(d.asize);
        vp.Height = float(d.asize);
        vp.MaxDepth = 1.0f;
        cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 1, &rc);
        cmd_->RSSetViewports(1, &vp);
        cmd_->RSSetScissorRects(1, &rc);
        cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        MeshConstants mc = {};
        std::memcpy(mc.view_proj, d.vp, sizeof mc.view_proj);
        mc.slot_vertices = static_cast<float>(kSlotVertices);
        bind_shader_heaps(cmd_.Get());
        cmd_->SetPipelineState(mesh_shadow_pso_.Get());
        cmd_->SetGraphicsRootSignature(mesh_root_.Get());
        cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
        cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
        cmd_->SetGraphicsRootShaderResourceView(1, mesher_.vertices()->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(2, fade_buf_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(5, mesher_.vertex_materials()->GetGPUVirtualAddress()); cmd_->SetGraphicsRootShaderResourceView(6, mesher_.vertex_weights()->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
        cmd_->IASetIndexBuffer(&ibv);
        streamer_.slots_near(d.pos, d.range, slots);
        for (size_t k = 0; k < slots.size(); ++k)
            cmd_->ExecuteIndirect(cmd_sig_.Get(), 1, mesher_.draw_args(),
                                  UINT64(slots[k]) * sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), nullptr, 0);
        light_stats_.chunk_draws += UINT(slots.size());
        // Rocks: the sun's list, culled by the face's own frustum on the GPU.
        if (rocks_on_ && rocks_.ready() && mode_ != Mode::Wireframe) rocks_.record_shadow(cmd_.Get(), UINT(frame_));
        if (build_on_ && builds_.ready() && mode_ != Mode::Wireframe) builds_.record_shadow(cmd_.Get(), UINT(frame_));
        // The player's body, last on the terrain's root: it overwrites the
        // constants' cam_pos and far_plane, which nothing after it reads.
        // Creatures (ADR-007) go into any face redrawn near one; their own
        // movement does not redraw a cached face (only the player's does).
        if (d.body || character_.creature_near(d.pos, d.range + 2.0f)) {
            character_.record_light_shadow(cmd_.Get(), UINT(frame_), d.pos, d.clear);
            hair_.record_cast(cmd_.Get(), d.vp, 2.0f / float(d.asize), d.pos, d.range, d.clear);
            ++light_stats_.body_faces;
        }
        if (trees_on_ && trees_.ready()) {
            TreeShadowInputs si = {};
            std::memcpy(si.view_proj, d.vp, sizeof si.view_proj);
            planes_of(d.vp, si.planes);
            for (int k = 0; k < 3; ++k) {
                si.cam_pos[k] = cam[k];
                si.light_right[k] = d.right[k];
                si.light_up[k] = d.up[k];
            }
            si.time = view.time;
            si.far_plane = kFarPlane;
            for (int k = 0; k < 3; ++k) si.light_pos[k] = d.pos[k];
            si.light_range = d.range;
            trees_.record_light_shadow(cmd_.Get(), frame_, UINT(q), si, tree_settings_);
            // The tree pass sets its own targets' state; put ours back.
            cmd_->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
        }
        if (undergrowth_drawn())
            undergrowth_.record_shadow(cmd_.Get(), UINT(frame_), Undergrowth::Cast::Light, d.vp);
        ++light_stats_.faces_drawn;
    }
    tr(light_atlas_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

// ---------------------------------------------------------------------------
// The atmosphere (ADR-004 L2). The static tables are built on the CPU by the
// same code the GPU samples them with (sky.cpp, atmosphere_march.h) and
// uploaded on the first frame; the sky-view table and the aerial-perspective
// volume are rebuilt every frame (atmosphere.hlsl).
// ---------------------------------------------------------------------------

void Renderer::set_time_of_day(float hours) {
    hours = std::fmod(hours, 24.0f);
    if (hours < 0.0f) hours += 24.0f;
    time_hours_ = hours;
}

float Renderer::cloud_beam_at(const float p[3]) const {
    const int n = int(Clouds::kShadowSize);
    const float* l = sky_frame_.key_dir;
    if (cloud_map_.size() != size_t(n) * n) return 1.0f;
    float cs[4];
    clouds_.shadow_params(cs);
    float f[2];
    int i[2];
    for (int k = 0; k < 2; ++k) {
        const float q = p[k * 2] + l[k * 2] * ((cs[3] - p[1]) / (std::max)(l[1], Clouds::kMinLightY));
        const float uv = (std::min)(0.999f, (std::max)(0.001f, (q - cs[k]) / (2.0f * cs[2]) + 0.5f));
        const float t = uv * float(n) - 0.5f;
        i[k] = int(std::floor(t));
        f[k] = t - float(i[k]);
    }
    auto at = [&](int x, int y) {
        x = (std::min)(n - 1, (std::max)(0, x));
        y = (std::min)(n - 1, (std::max)(0, y));
        return cloud_map_[size_t(y) * n + x];
    };
    const float a = at(i[0], i[1]) * (1.0f - f[0]) + at(i[0] + 1, i[1]) * f[0];
    const float b = at(i[0], i[1] + 1) * (1.0f - f[0]) + at(i[0] + 1, i[1] + 1) * f[0];
    return a * (1.0f - f[1]) + b * f[1];
}

// The lights move EVERY frame; the sky's integral over the hemisphere
// (~0.3 ms) is re-run when the hour has moved kSkyStep, an eighth of a second
// of play, and eased to from what was shown.
//
// The whole of it used to go in those steps, the sun with it, and a step
// showed twice (--cloud-flicker). The clouds' shadows are cast from 1.5 km and
// more, so under a low sun 0.025 degrees threw them tens of metres over the
// ground at once -- half the sunlight at a point gone between two frames --
// and every leaf's shadow was redrawn on a texel grid of another phase
// (compute_cascades), eight times a second.
void Renderer::update_sky(float cam_y) {
    const float kSkyStep = 1.0f / 600.0f;   // hours
    float* shown[5] = {sky_frame_.sky_mean, sky_frame_.ground, sky_frame_.zenith, sky_frame_.horizon_sun,
                       sky_frame_.horizon_away};
    const float dh = time_hours_ - sky_hours_;
    const bool moved = std::fabs(cam_y - sky_cam_y_) >= 5.0f;
    if (!moved && dh >= 0.0f && dh < kSkyStep) {
        if (time_hours_ == sky_frame_.hours) return;
        if (sky_.turn(sky_frame_, time_hours_)) {
            for (int i = 0; i < 5; ++i)
                for (int k = 0; k < 3; ++k)
                    shown[i][k] = sky_from_[i][k] + (sky_to_[i][k] - sky_from_[i][k]) * (dh / kSkyStep);
            return;
        }
    }
    float was[5][3];
    for (int i = 0; i < 5; ++i) std::memcpy(was[i], shown[i], sizeof was[i]);
    const bool was_moon = sky_frame_.key_is_moon;
    sky_frame_ = sky_.evaluate(time_hours_, cam_y);
    // Eased only from one step to the next of a running clock. A jump, a
    // climb or the other light takes the new sky at once.
    const bool ease = !moved && dh >= kSkyStep && dh < 3.0f * kSkyStep && was_moon == sky_frame_.key_is_moon;
    for (int i = 0; i < 5; ++i) {
        std::memcpy(sky_to_[i], shown[i], sizeof sky_to_[i]);
        std::memcpy(sky_from_[i], ease ? was[i] : shown[i], sizeof sky_from_[i]);
        std::memcpy(shown[i], sky_from_[i], sizeof sky_from_[i]);
    }
    sky_hours_ = time_hours_;
    sky_cam_y_ = cam_y;
}

void Renderer::fill_light(float out[7][4]) const {
    const SkyFrame& f = sky_frame_;
    const float* src[7] = {f.key_dir, f.key_lux, f.sky_mean, f.ground, f.zenith, f.horizon_sun, f.horizon_away};
    for (int i = 0; i < 7; ++i) {
        for (int k = 0; k < 3; ++k) out[i][k] = src[i][k];
        out[i][3] = 0.0f;
    }
    out[1][3] = 1.0f;
    out[2][3] = sky_facing_;   // how far the sky light goes by the way a surface faces
    out[3][3] = leaf_bounce_;  // the light crowns pass on
    // Under cloud (ADR-005 C2) the sky light loses its colour, not its
    // strength: an overcast sky is about as bright as a clear one, but grey,
    // and it is the clouds' own base the land is lit by. Each sky term goes to
    // its luminance as the deck closes; the sun itself is taken away per pixel
    // by the cloud-shadow map in the composite.
    if (clouds_on_ && clouds_.ready()) {
        const float cov = clouds_.coverage();
        const float g = cov * cov * 0.9f;
        // The share of the ground the sun reaches between the clouds: the
        // sun's part of the ground's bounce goes by it, and the sky's own
        // directions (lighting.hlsli sky_facing) flatten with it.
        const float sunlit = clouds_sunlit();
        out[1][3] = sunlit;
        if (gi_clouds_) {
            const float up = f.key_dir[1] > 0.0f ? f.key_dir[1] : 0.0f;
            const float alb[3] = {kGroundBounceR, kGroundBounceG, kGroundBounceB};
            for (int k = 0; k < 3; ++k) out[3][k] -= alb[k] * f.key_lux[k] * up / 3.14159265f * (1.0f - sunlit);
        }
        for (int i = 2; i < 7; ++i) {
            if (i == 3) continue;   // the ground's bounce keeps the ground's colour
            const float y = 0.2126f * out[i][0] + 0.7152f * out[i][1] + 0.0722f * out[i][2];
            for (int k = 0; k < 3; ++k) out[i][k] = out[i][k] + (y - out[i][k]) * g;
        }
        // ...but a heavy deck of tall cloud is DARK (ADR-005 C5): what reaches
        // the ground under a cumulonimbus is a fraction of a clear sky's. The
        // ground's bounce too: under the deck it is lit by that sky alone.
        const float dim = storm_dim();
        for (int i = 2; i < 7; ++i)
            for (int k = 0; k < 3; ++k) out[i][k] *= dim;
    }
}

// The exploration fog's constants (haze.hlsli): its three layers' extinction
// at sea level and scale heights, the valley layer by the hour and the wind,
// all thickened by rain as the mist is; the base; and its colour's greying
// and dimming under the deck, and the eye's share of open sky.
void Renderer::height_fog_constants(float out[3][4], bool on) const {
    for (int r = 0; r < 3; ++r) for (int k = 0; k < 4; ++k) out[r][k] = 0.0f;
    if (!on || !hfog_on_ || !fog_on_ || !fog_map_.built()) return;
    const FogSettings& fs = fog_map_.settings();
    const float wet = fog_density_ * (1.0f + 1.5f * rain_intensity()) * height_fog_low_sun();
    const float valley = fog_map_.valley_factor(time_hours_, weather_now_.wind_speed);
    out[0][0] = fs.ground[0] * wet * hfog_scale_;
    out[0][1] = fs.ground[1];
    out[0][2] = fs.valley[0] * valley * wet * hfog_scale_;
    out[0][3] = fs.valley[1];
    out[1][0] = fs.deep[0] * wet * hfog_scale_;
    out[1][1] = fs.deep[1];
    out[1][2] = world_.params().sea_level;
    out[1][3] = fs.glow_from > 1.0f ? fs.glow_from : 1.0f;   // > 0.5: on
    const float cov = clouds_on_ && clouds_.ready() ? clouds_.coverage() : 0.0f;
    out[2][0] = cov * cov * 0.9f;
    out[2][1] = storm_dim();
    out[2][2] = fs.albedo;
    out[2][3] = camera_sky_lit();
}

// FIRE BY DAY. Every flame, spark and ember in the engine is authored in
// nits for NIGHT (particles_draw.hlsl and build.hlsl say why at length):
// beside a fire after dark the meter keys middle grey near 0.13 nits, and a
// 14-nit flame blob is a hundred times over it -- an orange flame with a
// clipped core. At noon middle grey is ~3,600 nits and the same blob is
// eight stops UNDER it, so a campfire and a candle read as unlit. That is
// physically honest only up to a point (a real flame is thousands of nits
// and is plainly visible by day), and it is not what a player wants to see.
//
// So what a fire gives off follows the eye: the gain is how far middle
// grey has risen above the fireside night's, to the power `fire_day_` --
// 0 is the authored nits at every hour (the old behaviour, the A/B), 1 keeps
// a flame exactly as bright AGAINST THE SCENE at noon as at midnight, and
// 0.9 ships: at 1 a noon fire's ember bed clips to a flat orange, because a
// half-float target holds about four stops over daylight grey where a fire
// at night sits seven over its own (fire_glow's cap). Measured on a placed
// campfire at noon: grey 3,677 nits, gain x24,560 at 1, ~x8,900 at 0.9. It
// never dims a fire (floored at 1), and it reads the exposure the frame
// before last actually used (`live_exposure`), so a still that snaps its
// exposure and a session adapting over seconds both follow it.
//
// It is a feedback loop -- a fire in view lifts the meter that lifts the
// fire -- but a weak one: a flame is a few hundred pixels of a 10th-to-90th
// percentile band, and the loop's gain is that share of the frame.
float Renderer::fire_gain() const {
    const float exposure = live_expo_[1];
    if (!(exposure > 0.0f) || fire_day_ <= 0.0f) return 1.0f;
    const float grey = 0.18f / exposure;          // scene nits that land on middle grey
    const float ratio = grey / kFireNightGrey;
    if (ratio <= 1.0f) return 1.0f;
    return std::pow(ratio, fire_day_);
}

float Renderer::outdoor_ev100() const {
    auto lum = [](const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const float kPi = 3.14159265f;
    // Level ground in the open: the key light's beam by its own cosine, and
    // the upper hemisphere's irradiance (pi x its mean radiance). The clouds
    // are left out deliberately -- this is what the eye walked in WITH, and
    // a cloud passing over must not make an unlit room brighter.
    const float key = lum(sky_frame_.key_lux) * (std::max)(sky_frame_.key_dir[1], 0.0f);
    const float e = key + kPi * lum(sky_frame_.sky_mean);
    // A grey card there, and the reflected-light meter's own calibration
    // (post.hlsl: EV100 = log2(nits) + 3).
    const float grey = 0.18f * e / kPi;
    return std::log2((std::max)(grey, 1.0e-6f)) + 3.0f;
}

// A closed deck has no colour to push, and a cave's torchlight is not the
// evening's: the hues go by the cloud's cover and by the eye's open sky.
float Renderer::golden_now() const {
    if (golden_hues_ <= 0.0f) return 0.0f;
    const float cov = clouds_on_ && clouds_.ready() ? clouds_.coverage() : 0.0f;
    const float open = hfgi_on_ ? (std::min)(1.0f, hfgi_.camera_open() * 2.0f) : 1.0f;
    return golden_hues_ * Sky::golden(sky_frame_.sun_elevation_deg) * (1.0f - 0.9f * cov * cov) * open * build_cam_enclosure_;
}

float Renderer::clouds_sunlit() const {
    const float cov = clouds_on_ && clouds_.ready() ? clouds_.coverage() : 0.0f;
    const float sun = 1.0f - (cov - 0.05f) / 0.78f;
    return sun < 0.0f ? 0.0f : (sun > 1.0f ? 1.0f : sun);
}

float Renderer::illuminance_at(const float p[3]) const {
    auto lum = [](const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const SkyFrame& f = sky_frame_;
    float lux = 0.0f;
    // The key light's beam, on a body (normal to the beam).
    const float key = lum(f.key_lux);
    if (key > 0.0f && f.key_dir[1] > 0.0f) {
        const bool clear = !ray_query_ || ray_query_(p, f.key_dir, 400.0f) < 0.0f;
        if (clear) {
            // The cloud shadow map's sunlit share by coverage, as the shot
            // report measures it: 0.17 85%, 0.35 70%, 0.56 45%, 0.68 20%,
            // 0.80 2%. A mean, not the shadow at p.
            lux += key * clouds_sunlit();
        }
    }
    // The sky: pi x its mean radiance on a level surface, by the open sky.
    const float open = hfgi_on_ ? hfgi_.camera_open() : 1.0f;
    lux += 3.14159265f * lum(f.sky_mean) * open * storm_dim();
    // Local lights: lumens over 4 pi d^2 inside each light's range.
    auto add = [&](const LocalLight& l, bool always) {
        const float dx = l.pos[0] - p[0], dy = l.pos[1] - p[1], dz = l.pos[2] - p[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 >= l.range * l.range) return;
        const float w = 1.0f - d2 / (l.range * l.range);
        const float e = l.lumens / (12.566371f * (std::max)(d2, 0.25f)) * w * w;
        if (e < 1e-3f) return;
        if (!always && ray_query_) {
            const float d = std::sqrt(d2);
            if (d > 0.6f) {
                const float dir[3] = {dx / d, dy / d, dz / d};
                if (ray_query_(p, dir, d - 0.5f) >= 0.0f) return;
            }
        }
        lux += e;
    };
    if (torch_on_) {
        LocalLight t = make_torch();
        for (int k = 0; k < 3; ++k) t.pos[k] = torch_anchored_ ? torch_anchor_[k] : p[k];
        if (!torch_anchored_) t.pos[1] += 0.4f;
        add(t, true);
    }
    for (size_t i = 0; i < lights_.size(); ++i) add(lights_[i], false);
    return lux;
}

float Renderer::storm_dim() const {
    if (!clouds_on_ || !clouds_.ready() || mode_ == Mode::Wireframe) return 1.0f;
    auto smooth = [](float a, float b, float x) {
        float t = (x - a) / (b - a);
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        return t * t * (3.0f - 2.0f * t);
    };
    // A thick deck (coverage past 0.75) of tall cloud (type past 0.5): storm
    // 0.7 is 0.98, 0.8 is 0.4, 0.9 is 0.2. A grey stratus overcast keeps its
    // light, as it should.
    return 1.0f - 0.8f * smooth(0.75f, 1.0f, clouds_.coverage()) * smooth(0.5f, 1.0f, clouds_.cloud_type());
}

bool Renderer::create_atmosphere(std::string& error) {
    const double t0 = startup_now_ms();
    if (!sky_.built()) sky_.build();
    startup_log().push_back(std::make_pair(std::string("phase: atmosphere tables (CPU)"), startup_now_ms() - t0));
    update_sky(0.0f);

    D3D12_HEAP_PROPERTIES dh = {};
    dh.Type = D3D12_HEAP_TYPE_DEFAULT;
    auto tex = [&](ComPtr<ID3D12Resource>& out, bool vol, UINT w, UINT h, UINT d, DXGI_FORMAT fmt, bool uav,
                   D3D12_RESOURCE_STATES state, const char* what) -> bool {
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = vol ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = w;
        rd.Height = h;
        rd.DepthOrArraySize = UINT16(d);
        rd.MipLevels = 1;
        rd.Format = fmt;
        rd.SampleDesc.Count = 1;
        rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        const HRESULT hr = device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr,
                                                            IID_PPV_ARGS(&out));
        if (FAILED(hr)) { error = hr_text(what, hr); return false; }
        return true;
    };
    const DXGI_FORMAT f32 = DXGI_FORMAT_R32G32B32A32_FLOAT, f16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!tex(trans_tex_, false, kAtmTransW, kAtmTransH, 1, f32, false, D3D12_RESOURCE_STATE_COPY_DEST, "transmittance table")) return false;
    if (!tex(ms_tex_, false, kAtmMsSize, kAtmMsSize, 1, f32, false, D3D12_RESOURCE_STATE_COPY_DEST, "multiple-scattering table")) return false;
    if (!tex(sky_view_tex_, false, kAtmSkyW, kAtmSkyH, 1, f16, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "sky-view table")) return false;
    if (!tex(ap_tex_, true, 32, 32, 32, f16, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "aerial-perspective volume")) return false;
    // The haze's terrain shadow (atmosphere.hlsl's u_hs), on the aerial
    // volume's grid and kept in step with it.
    if (!tex(hs_tex_, true, 32, 32, 32, DXGI_FORMAT_R16G16_FLOAT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "haze shadow volume")) return false;

    // Upload buffers for the two static tables, filled now, copied on the
    // first frame (record_atmosphere).
    auto stage = [&](ComPtr<ID3D12Resource>& up, ID3D12Resource* dst, const std::vector<float>& src, UINT w, UINT h) -> bool {
        const D3D12_RESOURCE_DESC dd = dst->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
        UINT64 total = 0;
        device_->GetCopyableFootprints(&dd, 0, 1, 0, &fp, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES uh = {};
        uh.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = total;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const HRESULT hr = device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                            nullptr, IID_PPV_ARGS(&up));
        if (FAILED(hr)) { error = hr_text("atmosphere upload", hr); return false; }
        unsigned char* p = nullptr;
        up->Map(0, nullptr, reinterpret_cast<void**>(&p));
        for (UINT y = 0; y < h; ++y)
            std::memcpy(p + fp.Offset + size_t(y) * fp.Footprint.RowPitch, &src[size_t(y) * w * 4], size_t(w) * 16);
        up->Unmap(0, nullptr);
        return true;
    };
    if (!stage(trans_up_, trans_tex_.Get(), sky_.transmittance(), kAtmTransW, kAtmTransH)) return false;
    if (!stage(ms_up_, ms_tex_.Get(), sky_.multiple_scattering(), kAtmMsSize, kAtmMsSize)) return false;
    atm_uploaded_ = false;

    // Descriptors: [10] sky-view and [11] the volume for the post chain,
    // [16..17] the static tables and [18..19] the per-frame UAVs for ours.
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto slot = [&](UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE c = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        c.ptr += SIZE_T(i) * inc;
        return c;
    };
    auto srv2 = [&](ID3D12Resource* r, DXGI_FORMAT fmt, UINT i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = fmt;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(r, &sd, slot(i));
    };
    srv2(sky_view_tex_.Get(), f16, 10);
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = f16;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture3D.MipLevels = 1;
        device_->CreateShaderResourceView(ap_tex_.Get(), &sd, slot(11));
        sd.Format = DXGI_FORMAT_R16G16_FLOAT;
        device_->CreateShaderResourceView(hs_tex_.Get(), &sd, slot(kHazeShadowSrv));
    }
    srv2(trans_tex_.Get(), f32, 16);
    srv2(ms_tex_.Get(), f32, 17);
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = f16;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device_->CreateUnorderedAccessView(sky_view_tex_.Get(), nullptr, &ud, slot(18));
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        ud.Texture3D.WSize = 32;
        device_->CreateUnorderedAccessView(ap_tex_.Get(), nullptr, &ud, slot(19));
        ud.Format = DXGI_FORMAT_R16G16_FLOAT;
        device_->CreateUnorderedAccessView(hs_tex_.Get(), nullptr, &ud, slot(kHazeShadowUav));
    }

    for (UINT f = 0; f < kFrameCount; ++f) {
        D3D12_HEAP_PROPERTIES uh = {};
        uh.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = 256;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const HRESULT hr = device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                            nullptr, IID_PPV_ARGS(&atm_cb_[f]));
        if (FAILED(hr)) { error = hr_text("atmosphere cb", hr); return false; }
        atm_cb_[f]->Map(0, nullptr, &atm_cb_cpu_[f]);
    }

    {
        // t0..t1 the static tables at [16..17]; t2 the terrain shadow's top
        // (FarShadow::kSrvTop), for the aerial volume's air.
        D3D12_DESCRIPTOR_RANGE sr[2] = {};
        sr[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[0].NumDescriptors = 2;
        sr[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr[1].NumDescriptors = 1;
        sr[1].BaseShaderRegister = 2;
        sr[1].OffsetInDescriptorsFromTableStart = FarShadow::kSrvTop - 16;
        // u0..u1 the sky view and the aerial volume at [18..19]; u2 the
        // haze's terrain shadow (kHazeShadowUav).
        D3D12_DESCRIPTOR_RANGE ur[2] = {};
        ur[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[0].NumDescriptors = 2;
        ur[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur[1].NumDescriptors = 1;
        ur[1].BaseShaderRegister = 2;
        ur[1].OffsetInDescriptorsFromTableStart = kHazeShadowUav - 18;
        D3D12_ROOT_PARAMETER p[3] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 2;
        p[1].DescriptorTable.pDescriptorRanges = sr;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable.NumDescriptorRanges = 2;
        p[2].DescriptorTable.pDescriptorRanges = ur;
        for (int k = 0; k < 3; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_STATIC_SAMPLER_DESC ss = {};
        ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        ss.MaxLOD = D3D12_FLOAT32_MAX;
        ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 3;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 1;
        rsd.pStaticSamplers = &ss;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) { error = "atmosphere root signature"; return false; }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&atm_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (atmosphere)", hr); return false; }
    }
    return create_atmosphere_pipelines(error);
}

bool Renderer::create_atmosphere_pipelines(std::string& error) {
    const char* kAtm = "engine/render/shaders/atmosphere.hlsl";
    const char* entries[2] = {"cs_sky_view", "cs_aerial"};
    ComPtr<ID3D12PipelineState>* outs[2] = {&sky_view_pso_, &aerial_pso_};
    for (int k = 0; k < 2; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kAtm, entries[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = atm_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(outs[k]->GetAddressOf())))) {
            error = "atmosphere compute pso";
            return false;
        }
    }
    return true;
}

void Renderer::record_atmosphere() {
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    if (!atm_uploaded_) {
        ID3D12Resource* dst[2] = {trans_tex_.Get(), ms_tex_.Get()};
        ID3D12Resource* src[2] = {trans_up_.Get(), ms_up_.Get()};
        for (int k = 0; k < 2; ++k) {
            const D3D12_RESOURCE_DESC dd = dst[k]->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
            device_->GetCopyableFootprints(&dd, 0, 1, 0, &fp, nullptr, nullptr, nullptr);
            D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
            d.pResource = dst[k];
            d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            s.pResource = src[k];
            s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            s.PlacedFootprint = fp;
            cmd_->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
            tr(dst[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        atm_uploaded_ = true;
    }

    AtmosphereConstants ac = {};
    std::memcpy(ac.inv_view_proj, inv_rel_, sizeof ac.inv_view_proj);   // camera-relative
    for (int k = 0; k < 3; ++k) {
        ac.cam_pos[k] = cur_cam_[k];
        ac.sun_dir[k] = sky_frame_.sun_dir[k];
        ac.sun_lux[k] = sky_frame_.sun_lux_top[k];
        ac.moon_dir[k] = sky_frame_.moon_dir[k];
        ac.moon_lux[k] = sky_frame_.moon_lux_top[k];
    }
    ac.cam_alt_km = sky_frame_.cam_alt_km;
    ac.far_plane = kFarPlane;
    far_.constants(shadows_on_ && far_on_ && haze_shadow_on_ && mode_ != Mode::Wireframe, ac.haze_far);
    ac.pad0 = sky_frame_.key_is_moon ? 1.0f : 0.0f;
    {
        float hf[3][4];
        height_fog_constants(hf, mode_ != Mode::Wireframe);
        std::memcpy(ac.hfog, hf, sizeof ac.hfog);
    }
    std::memcpy(atm_cb_cpu_[frame_], &ac, sizeof ac);

    bind_shader_heaps(cmd_.Get());
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE srvs = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    srvs.ptr += UINT64(16) * inc;
    D3D12_GPU_DESCRIPTOR_HANDLE uavs = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    uavs.ptr += UINT64(18) * inc;
    cmd_->SetComputeRootSignature(atm_root_.Get());
    cmd_->SetComputeRootConstantBufferView(0, atm_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetComputeRootDescriptorTable(1, srvs);
    cmd_->SetComputeRootDescriptorTable(2, uavs);
    cmd_->SetPipelineState(sky_view_pso_.Get());
    cmd_->Dispatch((kAtmSkyW + 7) / 8, (kAtmSkyH + 7) / 8, 1);
    cmd_->SetPipelineState(aerial_pso_.Get());
    cmd_->Dispatch(4, 4, 1);
}

bool Renderer::reload_shaders(std::string& error) {
    if (ready_) wait_for_gpu();
    if (!mesher_.reload_shaders(device_.Get(), error)) return false;
    if (!create_mesh_pipeline(error)) return false;
    if (!create_water_pipeline(error)) return false;
    if (!create_post_pipelines(error)) return false;
    if (!create_atmosphere_pipelines(error)) return false;
    if (!create_lights_pipelines(error)) return false;
    if (fog_root_ && !create_fog_pipelines(error)) return false;
    // Everything resident was built by the old kernel, so start again.
    streamer_.init();
    return true;
}

bool Renderer::reload_particles(std::string& error) {
    if (!device_ || !mesh_root_) { error = "renderer not initialised"; return false; }
    // Everything below frees buffers a frame in flight may be reading.
    wait_for_gpu();
    particles::ParticleTable fresh;
    if (!fresh.load("game/data/particles.json", error)) return false;   // nothing touched
    // The table it was: `init` validates the budgets AFTER it has taken the
    // new table, so a row over the global cap leaves the layer describing a
    // pool it has not built. Putting the old one back is the undo.
    const particles::ParticleTable previous = particles_.table();
    const bool was_on = particles_on_;
    std::string perr;
    if (!particles_.init(device_.Get(), fresh, mesh_root_.Get(), perr)) {
        std::string back;
        if (!was_on || !particles_.init(device_.Get(), previous, mesh_root_.Get(), back)) {
            particles_on_ = false;
            error = perr + " -- and the old table did not come back (" + back + "): particles are off";
            return false;
        }
        // The old pool is up again, so the passes that hang off it have to
        // follow it back; whatever they say, the RELOAD failed.
        std::string ignored;
        reload_particle_passes(previous, ignored);
        error = perr;
        return false;
    }
    particles_on_ = true;
    return reload_particle_passes(fresh, error);
}

// The passes that hang off the table once the pool is up: the translucent
// draw and layer C's ambient fields. Shared by the success and the
// put-it-back paths above, so the two cannot drift.
bool Renderer::reload_particle_passes(const particles::ParticleTable& table, std::string& error) {
    const UINT tslots[7] = {3, 10, 11, 32, kSixwaySrv, kSixwaySrv + 1, kSprayCardsSrv};
    std::string terr;
    if (!particles_.init_translucent(kSceneFormat, tslots, terr)) {
        error = "no translucent pass: " + terr;
        return false;
    }
    std::string aerr;
    if (!ambient_.init(device_.Get(), table, "worldgen/data/archetypes.json", mesh_root_.Get(), aerr)) {
        ambient_on_ = false;
        error = "no ambient fields: " + aerr;
        return false;
    }
    return true;
}

bool Renderer::reload_builds(const build::PieceTable* table, std::string& missing_scan,
                             std::string& error) {
    if (!device_ || !queue_ || !mesh_root_) { error = "renderer not initialised"; return false; }
    missing_scan.clear();
    wait_for_gpu();
    // A NAME THE LIBRARY HAS NOT GOT CANNOT ARRIVE HERE. The texture arrays
    // are built once in init(), from the names `set_extra_scans` was given
    // before it, so a row naming a new pack would silently draw layer 0 --
    // a real scan, the wrong one. Said plainly instead; the piece falls
    // back to its procedural grain, which is what a checkout with no packs
    // already does.
    for (int i = 0; i < table->size() && missing_scan.empty(); ++i) {
        const build::PieceDef& d = (*table)[i];
        const std::string* names[6] = {&d.scan_primary, &d.scan_secondary, &d.scan_detail, &d.scan_detail_b,
                                       &d.scan_extra, &d.scan_extra_b};
        for (int k = 0; k < 6; ++k)
            if (!names[k]->empty() && !scans_.has(*names[k])) { missing_scan = *names[k]; break; }
    }
    // The extra rows are the piece table's alone, so handing them all back
    // and claiming them again is exact -- they are written in place.
    scans_.reset_rows();
    return init_builds(table, error);
}

bool Renderer::init(HWND hwnd, std::string& error, bool debug_layer) {
    double t0 = startup_now_ms();
    if (!create_device(error, debug_layer)) return false;
    startup_log().push_back(std::make_pair(std::string("phase: device"), startup_now_ms() - t0));
    if (!create_swapchain(hwnd, error)) return false;
    if (!create_rtvs(error)) return false;

    for (UINT i = 0; i < kFrameCount; ++i) {
        const HRESULT hr = device_->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i]));
        if (FAILED(hr)) { error = hr_text("CreateCommandAllocator", hr); return false; }
    }

    HRESULT hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            allocators_[frame_].Get(), nullptr,
                                            IID_PPV_ARGS(&cmd_));
    if (FAILED(hr)) { error = hr_text("CreateCommandList", hr); return false; }
    // Named for DRED: a breadcrumb node that cannot say which list it was
    // is most of a report wasted.
    name_object(cmd_.Get(), "frame list");
    cmd_->Close();

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) { error = hr_text("CreateFence", hr); return false; }
    fence_values_[frame_] = 1;
    fence_event_ = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!fence_event_) { error = "CreateEvent failed"; return false; }

    if (!create_depth(error)) return false;
    if (!create_shadow_resources(error)) return false;
    if (!create_atmosphere(error)) return false;
    if (!create_lights(error)) return false;
    if (!create_post_targets(error)) return false;
    if (!create_post_pipelines(error)) return false;

    UINT64 tsfreq = 0;
    queue_->GetTimestampFrequency(&tsfreq);
    t0 = startup_now_ms();
    if (!mesher_.init(device_.Get(), tsfreq, error)) return false;
    startup_log().push_back(std::make_pair(std::string("phase: meshing kernels + buffers"), startup_now_ms() - t0));
    t0 = startup_now_ms();
    if (!create_mesh_pipeline(error)) return false;
    if (!create_water_pipeline(error)) return false;
    startup_log().push_back(std::make_pair(std::string("phase: draw pipelines"), startup_now_ms() - t0));
    streamer_.init();
    pager_.init(kMaxBricks);

    // M1: build the seed and upload it before anything is meshed. The world
    // is static for the run, so this is the only place it happens.
    allocators_[frame_]->Reset();
    cmd_->Reset(allocators_[frame_].Get(), nullptr);
    t0 = startup_now_ms();
    if (!world_.build(device_.Get(), cmd_.Get(), WorldGpu::world_seed, error)) return false;
    startup_log().push_back(std::make_pair(std::string("phase: world build (CPU seed + upload)"), startup_now_ms() - t0));
    mesher_.set_world(&world_);
    {
        float lo = 0.0f, hi = 0.0f;
        world_.band(lo, hi);
        streamer_.set_band(lo, hi);
        streamer_.set_bounds(&world_);
    }

    // Every slot starts retired, so a slot that has never been meshed draws
    // nothing instead of whatever the allocation happened to contain.
    for (UINT s = 0; s < kSlots; ++s) mesher_.record_retire(cmd_.Get(), s);
    // Leave the pool in the states a frame BEGINS in. Every frame transitions
    // draw -> compute -> draw, so if init left the buffers in UNORDERED_ACCESS
    // the first frame's transition would declare a StateBefore that is not the
    // state they are in. That is undefined behaviour, and on this driver it
    // silently produced an empty screen while the counters showed half a
    // million triangles meshed.
    mesher_.record_to_draw(cmd_.Get());
    cmd_->Close();
    ID3D12CommandList* lists[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    wait_for_gpu();
    world_.release_staging();

    // Trees: models, the impostor bake, and the CPU placement workers.
    t0 = startup_now_ms();
    {
        std::vector<TreeLook> looks;
        if (!load_tree_looks(world_.table(), "worldgen/data/archetypes.json", looks, error)) return false;
        // The CC0 scans: the terrain's materials and the species' bark.
        // Missing packs are not an error: the terrain keeps its noise detail,
        // the bark its procedural fissures, and startup.txt says what to run.
        {
            const double ts = startup_now_ms();
            std::vector<uint32_t> mids;
            for (const auto& b : world_.table().biomes) mids.push_back(b.material_id);
            std::vector<std::string> bark;
            for (const TreeLook& l : looks) if (!l.bark_scan.empty()) bark.push_back(l.bark_scan);
            // ...and what the built pieces wear, named before init by
            // whoever read the piece table (set_extra_scans).
            for (const std::string& n : extra_scans_) bark.push_back(n);
            // ...and what a bundle of firewood wears (drops.h set_scanned).
            bark.push_back(Drops::kBarkScan);
            bark.push_back(Drops::kGrainScan);
            bark.push_back(Forage::kBarkScan);   // a sapling's, a fallen branch's
            if (!scans_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), mids, bark, error)) return false;
            ground_look_ = scans_.ground_look();
            rock_look_ = scans_.rock_look();
            for (TreeLook& l : looks)
                if (!l.bark_scan.empty()) scans_.lookup(l.bark_scan, l.bark, l.bark_layer, l.bark_inv_tile, l.bark_tint, l.bark_depth);
            startup_log().push_back(std::make_pair("phase: scans -- " + scans_.note(), startup_now_ms() - ts));
        }
        // The forest map for the canopy shell, from layer 8's own terms.
        {
            if (!forest_.build(world_, looks, device_.Get(), queue_.Get(), srv_heap_.Get(), error)) return false;
            char line[160];
            std::snprintf(line, sizeof line, "phase: forest map %dx%d, %.0f%% of land forested", ForestMap::kSize,
                          ForestMap::kSize, 100.0f * forest_.forested_share());
            startup_log().push_back(std::make_pair(std::string(line), forest_.bake_ms()));
        }
        if (!trees_.init(device_.Get(), queue_.Get(), looks, srv_heap_.Get(), 1, kLeafColourSrv, error)) return false;
        trees_.set_scan_sampler(scan_sampler());
        if (prof_.init(device_.Get(), queue_.Get())) {
            trees_.set_profiler(&prof_);
            foliage_.set_profiler(&prof_);
        }
        // The canopy map (ADR-004 L6) from the same models' crowns.
        if (!canopy_.init(device_.Get(), srv_heap_.Get(), error)) return false;
        // The heightfield GI (L6): the diffuse GI.
        if (!hfgi_.init(device_.Get(), srv_heap_.Get(), error)) return false;
        // The near field: the light under it.
        if (!near_.init(device_.Get(), srv_heap_.Get(), Clouds::kShadowSrv, error)) return false;
        if (!near_.load_config("worldgen/data/archetypes.json", error)) return false;
        near_.set_world(&world_, &edits_);   // the sky-access flood reads its field and the edits (sky_access.h)
        if (!foam_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), kFoamSrv, error)) return false;
        {
            char line[160];
            std::snprintf(line, sizeof line, "phase: foam pattern %dx%d, mean %.4f", FoamPattern::kSize,
                          FoamPattern::kSize, foam_.mean());
            startup_log().push_back(std::make_pair(std::string(line), foam_.bake_ms()));
        }
        // The key light's shadow past the cascades.
        if (!far_.init(device_.Get(), srv_heap_.Get(), error)) return false;
        canopy_.set_models(trees_.models(), trees_.looks());
        // Three workers: the first fill of a 500 m radius is ~300 tiles, and
        // the frame loop never waits on them.
        tree_field_.init(&world_, 3);
        // Layer 9's rocks: the meshes, on the terrain's root signature, and
        // two placement workers.
        if (!rocks_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), error)) return false;
        {
            // What each KIND looks like and gives: the half of a layer 9 row
            // worldgen never reads (rock_look.h), parsed from the same file.
            std::vector<RockKindLook> looks;
            if (!load_rock_looks("worldgen/data/archetypes.json", world_.table().rocks, looks, error))
                return false;
            rocks_.set_looks(looks);
        }
        rock_field_.init(&world_, 2);
        if (!mushrooms_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), "worldgen/data/archetypes.json", error))
            return false;
        mushrooms_.set_world(&world_.world());
        // Items lying on the ground (ADR-009 decision 12b), on the same
        // root signature right after the mushrooms. No world of its own:
        // a drop exists only because something put it there.
        if (!drops_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), error)) return false;
        if (!splats_.init(device_.Get(), error)) return false;

    // Particles (ADR-008 phase 2). A table that will not load is not fatal:
    // the engine runs with no particles and says so, as a missing character
    // pack does. The draw rides the terrain's root signature.
    {
        particles::ParticleTable ptab;
        std::string perr;
        if (!ptab.load("game/data/particles.json", perr)) {
            startup_log().push_back(std::make_pair(std::string("particles: ") + perr, 0.0));
            particles_on_ = false;
        } else if (!particles_.init(device_.Get(), ptab, mesh_root_.Get(), perr)) {
            startup_log().push_back(std::make_pair(std::string("particles: ") + perr, 0.0));
            particles_on_ = false;
        } else {
            char line[160];
            std::snprintf(line, sizeof line, "particles: %zu kinds, pool %u",
                          ptab.kinds.size(), particles_.pool_size());
            startup_log().push_back(std::make_pair(std::string(line), 0.0));
            // The TRANSLUCENT pass (docs/adr-013 phase 1), which is not on
            // the terrain's root: it draws after the composite, so it reads
            // the post chain's own textures -- the depth COPY, the sky-view
            // table, the aerial perspective and the mist. They are the sea's
            // descriptors; nothing new is created for this. A failure here
            // leaves the other two passes running and says so, as a missing
            // table does.
            // depth_ ITSELF at slot 3, not the sea's copy at kWaterDepthSrv:
            // the copy is only made inside record_water, so `--no-water`
            // would leave a stale one, and depth_ already carries the sea's
            // own depth and is readable for the whole post chain.
            // THE SIX-WAY BAKE (docs/adr-013 phase 3), before the pass that
            // reads it. Procedural and at startup, as the impostors and the
            // foam pattern are: no art pipeline, no download.
            {
                double sw_ms = 0.0;
                std::string serr;
                if (!sixway_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), kSixwaySrv, sw_ms,
                                  serr)) {
                    startup_log().push_back(
                        std::make_pair(std::string("six-way: ") + serr, 0.0));
                } else {
                    char sl[128];
                    std::snprintf(sl, sizeof sl, "phase: six-way lighting %ux%u, 6 directions",
                                  SixWay::kSize, SixWay::kSize);
                    startup_log().push_back(std::make_pair(std::string(sl), sw_ms));
                }
            }
            // THE SPRAY CARDS, torn water, baked beside it.
            {
                std::string serr;
                if (!spray_cards_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), kSprayCardsSrv, serr)) {
                    startup_log().push_back(std::make_pair(std::string("spray cards: ") + serr, 0.0));
                    particles_.set_spray(false);
                } else {
                    char sl[128];
                    std::snprintf(sl, sizeof sl, "phase: spray cards %dx%d, %d layers", SprayCards::kSize,
                                  SprayCards::kSize, SprayCards::kLayers);
                    startup_log().push_back(std::make_pair(std::string(sl), spray_cards_.bake_ms()));
                }
            }
            const UINT tslots[7] = {3, 10, 11, 32, kSixwaySrv, kSixwaySrv + 1, kSprayCardsSrv};
            std::string terr;
            if (!particles_.init_translucent(kSceneFormat, tslots, terr))
                startup_log().push_back(
                    std::make_pair(std::string("particles: no translucent pass: ") + terr, 0.0));
        }
        // Layer C, the ambient fields (ADR-008 phase 5). Nothing is stored
        // and there is no pool: it only needs the table's ambient rows and
        // the biomes' own `ambient` blocks, which it reads out of
        // archetypes.json itself as FogMap reads `fog`.
        if (particles_on_) {
            std::string aerr;
            if (!ambient_.init(device_.Get(), ptab, "worldgen/data/archetypes.json",
                               mesh_root_.Get(), aerr)) {
                startup_log().push_back(std::make_pair(std::string("ambient: ") + aerr, 0.0));
                ambient_on_ = false;
            } else if (ambient_.any()) {
                char al[160];
                std::snprintf(al, sizeof al, "ambient fields: %zu kinds", ambient_.states().size());
                startup_log().push_back(std::make_pair(std::string(al), 0.0));
            }
        }
    }
        // Layer 10's plants: their meshes, and one placement worker.
        if (!forage_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), "worldgen/data/archetypes.json", error))
            return false;
        forage_.set_world(&world_.world(), &world_.params(), &world_.table());
    }
    startup_log().push_back(std::make_pair(std::string("phase: tree models + impostor bake"), startup_now_ms() - t0));
    t0 = startup_now_ms();
    if (!foliage_.init(device_.Get(), &world_, "worldgen/data/archetypes.json", error)) return false;
    foliage_.set_edits(&edits_);
    if (!trample_.init(device_.Get(), srv_heap_.Get(), kTrampleSrv, kTrampleUav, error)) return false;
    // The building's surface cache is built in init_builds, with the piece
    // table the host loads -- so its slot gets a NULL descriptor here. The
    // terrain's root declares the range whatever happens, and an unwritten
    // descriptor in a bound table is the sort of thing that comes back as
    // DEVICE_HUNG with no debug layer to say otherwise.
    {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(kBuildLmSrv) *
                 device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC nd = {};
        nd.Format = build::BuildLightmap::kFormat;
        nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        nd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(nullptr, &nd, h);
    }
    foliage_settings_.trample_m = TrampleMap::kMapMetres;
    // No grass grows up through a forage plant: the bake bares its foot.
    foliage_.set_bare_fn([this](int sx0, int sz0, float* tops) {
        if (forage_on_) forage_.clear_tops(sx0, sz0, tops);
        if (undergrowth_on_) undergrowth_.clear_tops(sx0, sz0, tops);
        build_clear_tops(sx0, sz0, tops);
    });
    startup_log().push_back(std::make_pair(std::string("phase: foliage pipelines"), startup_now_ms() - t0));
    t0 = startup_now_ms();
    if (!undergrowth_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), kPlantCardsSrv, kTrampleSrv,
                           "worldgen/data/archetypes.json", error))
        return false;
    undergrowth_.set_blocked_fn([this](float x, float y, float z) { return undergrowth_blocked(x, y, z); });
    undergrowth_.set_world(&world_.world(), &world_.params(), &world_.table());
    startup_log().push_back(std::make_pair("phase: " + undergrowth_.note(), startup_now_ms() - t0));
    t0 = startup_now_ms();
    if (!create_fog(error)) return false;
    startup_log().push_back(std::make_pair(std::string("phase: mist map + volumes"), startup_now_ms() - t0));
    t0 = startup_now_ms();
    // Strand hair's table first: the pack's scalp is shaded under its region.
    {
        std::string err;
        if (!hair_table_.load("game/data/hair.json", err)) hair_note_ = "strand hair OFF -- " + err;
        const int d = hair_table_.find(player_hair());
        if (d >= 0) character_.set_scalp(&hair_table_.grooms[size_t(d)]);
    }
    if (!character_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), srv_heap_.Get(), character_pack_, error))
        return false;
    startup_log().push_back(std::make_pair("phase: character -- " + character_.note(), startup_now_ms() - t0));
    // A failure here is a line in startup.txt and the sculpted hair, not an
    // engine that does not start.
    t0 = startup_now_ms();
    if (!hair_table_.grooms.empty()) {
        std::string err;
        const UINT air[5] = {10, 11, 32, kFogOpenAvgSrv, kHazeShadowSrv};
        if (!hair_.init(device_.Get(), queue_.Get(), srv_heap_.Get(), kHairSrv, kHairUav, kHairBodySrv, kHairBodyUav, 3, Clouds::kShadowSrv,
                        NearField::kSrvVis, air, mesh_root_.Get(), err)) {
            hair_note_ = "strand hair OFF -- " + err;
        } else if (character_.ready()) {
            if (!player_hair().empty()) player_groom_ = hair_groom(player_hair(), character_.model());
            character_.set_player_groom(player_groom_);
        }
    }
    startup_log().push_back(std::make_pair("phase: strand hair -- " + hair_note_, startup_now_ms() - t0));

    // The highest shader model the device and the D3D12 runtime offer: FSR 4
    // needs 6.6 (its network is cs_6_6), and Windows 10's own runtime may stop
    // short of it without the Agility SDK.
    {
        D3D12_FEATURE_DATA_SHADER_MODEL sm = {D3D_SHADER_MODEL_6_7};
        while (FAILED(device_->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof sm)) &&
               sm.HighestShaderModel > D3D_SHADER_MODEL_5_1)
            sm.HighestShaderModel = D3D_SHADER_MODEL(int(sm.HighestShaderModel) - 1);
        char b[96];
        std::snprintf(b, sizeof b, "device: shader model %d.%d", int(sm.HighestShaderModel) >> 4,
                      int(sm.HighestShaderModel) & 15);
        shader_model_ = int(sm.HighestShaderModel);
        startup_log().push_back(std::make_pair(std::string(b), 0.0));
    }

    // AMD FSR, if it was asked for before the device existed (--fsr is read
    // first): loaded and given its context now. Failing leaves TAA, and says so.
    if (fsr_want_) {
        t0 = startup_now_ms();
        if (fsr_.load(device_.Get())) fsr_.ensure(width_, height_);
        startup_log().push_back(std::make_pair(
            fsr_.ready() ? "phase: AMD " + fsr_.version() : "phase: AMD FSR NOT running -- " + fsr_.why(),
            startup_now_ms() - t0));
    }

    ready_ = true;
    return true;
}

void Renderer::update_trees(const ViewConstants& view, bool settle) {
    if (!trees_.ready()) return;
    // A tile beyond the draw distance is never drawn, but one tile of margin
    // keeps a turn of the head from waiting on placement.
    const float radius = tree_settings_.max_dist + 64.0f;
    // The rocks stream beside the trees, out to their own draw distance.
    const float rock_radius = RockRenderer::kDrawDist + 64.0f;
    if (rocks_on_) {
        rock_field_.update(view.cam_pos[0], view.cam_pos[2], rock_radius);
        for (int i = 0; settle && i < 4000 && !rock_field_.settled(); ++i) {
            Sleep(2);
            rock_field_.update(view.cam_pos[0], view.cam_pos[2], rock_radius);
        }
    }
    cpu_profile().lap("streaming: rocks");
    tree_field_.update(view.cam_pos[0], view.cam_pos[2], radius);
    cpu_profile().lap("streaming: tree tiles");
    // The caves the camera has come near grow their mushrooms: one cave a
    // frame in play (a few ms of field evaluations each), all of them for a still.
    if (mushrooms_on_)
        mushrooms_.update(view.cam_pos,
                          [this](float x, float z, float from_y) { return ground_below(x, z, from_y, true); },
                          settle ? 1 << 20 : 1);
    // The plants to pick round the camera; the grass under a new one re-bakes.
    if (forage_on_)
        forage_.update(view.cam_pos[0], view.cam_pos[2], settle,
                       [this](const float lo[3], const float hi[3]) { foliage_.invalidate_box(lo, hi); });
    cpu_profile().lap("streaming: mushrooms, forage");
    if (undergrowth_on_)
        undergrowth_.update(view.cam_pos[0], view.cam_pos[2], foliage_settings_.range(), settle,
                            [this](const float lo[3], const float hi[3]) { foliage_.invalidate_box(lo, hi); });
    cpu_profile().lap("streaming: bushes, ferns, flowers");
    if (settle) {
        // A still waits for every tile, the way it waits for every chunk.
        for (int i = 0; i < 4000 && !tree_field_.settled(); ++i) {
            Sleep(2);
            tree_field_.update(view.cam_pos[0], view.cam_pos[2], radius);
        }
    }
    settle_trees(view.time, settle);
    cpu_profile().lap("streaming: trees on dug ground");
    // A felled thing that moved at the last rebuild is rebuilt once more
    // even if nothing new arrived, so its last-frame transform catches up
    // with it and its motion vectors go back to zero once it lies still.
    const bool standing_moved = tree_field_.version() != tree_field_seen_;
    if (!standing_moved && !tree_dirty_ && !tree_extras_moving_) return;
    tree_field_seen_ = tree_field_.version();
    tree_dirty_ = false;
    const std::vector<worldgen::TreeInstance>& st = tree_field_.standing();
    std::vector<TreeGpuInstance>& list = trees_.edit_instances();
    // What felling owns FIRST -- stumps, logs, pieces, a tree on its way
    // down, the crown's clumps -- in a BLOCK of its own with room to spare, so
    // a log rolling rewrites the block and not the hundred thousand standing
    // trees after it, which it did every frame it moved. First, because a list
    // over the cap is cut at its END: a tree once vanished the moment it was
    // chopped. The block's empty places hold a tree nobody can be near.
    tree_extras_drawn_ = tree_extras_.size();
    const size_t cap = TreeRenderer::kInstanceCap;
    const bool whole = standing_moved || tree_extras_.size() > tree_extra_room_ || list.size() < tree_extra_room_;
    if (whole) {
        tree_extra_room_ = (tree_extras_.size() + 64 + 255) / 256 * 256;
        list.resize(tree_extra_room_);
    }
    {
        TreeGpuInstance none = {};
        none.pos[0] = none.pos[2] = none.prev_pos[0] = none.prev_pos[2] = 1.0e7f;
        none.rot[3] = none.prev_rot[3] = 1.0f;
        none.mode = kTreeDebris;
        std::copy(tree_extras_.begin(), tree_extras_.end(), list.begin());
        std::fill(list.begin() + tree_extras_.size(), list.begin() + tree_extra_room_, none);
    }
    // MOTION VECTORS: where each felled thing was at the last rebuild, found
    // by what it is -- its tree, its kind (log, stump, piece, debris) and its
    // band, which together tell the pieces of one trunk apart. New this
    // rebuild: where it is now.
    {
        auto key = [](const TreeGpuInstance& g) {
            uint32_t lo, hi;
            std::memcpy(&lo, &g.clip_lo, 4);
            std::memcpy(&hi, &g.clip_hi, 4);
            uint64_t k = (uint64_t(g.id) << 32) ^ (uint64_t(g.mode & 0xFu) << 28) ^ uint64_t(lo) * 0x9E3779B1ull;
            return k ^ (uint64_t(hi) * 0x85EBCA77C2B2AE63ull);
        };
        std::unordered_map<uint64_t, std::array<float, 7>> now;
        now.reserve(tree_extras_drawn_);
        tree_extras_moving_ = false;
        for (size_t i = 0; i < tree_extras_drawn_; ++i) {
            TreeGpuInstance& g = list[i];
            const uint64_t k = key(g);
            const auto it = tree_extra_prev_.find(k);
            const float* was = it != tree_extra_prev_.end() ? it->second.data() : nullptr;
            for (int c = 0; c < 3; ++c) g.prev_pos[c] = was ? was[c] : g.pos[c];
            for (int c = 0; c < 4; ++c) g.prev_rot[c] = was ? was[3 + c] : g.rot[c];
            for (int c = 0; c < 3; ++c) tree_extras_moving_ |= g.prev_pos[c] != g.pos[c];
            for (int c = 0; c < 4; ++c) tree_extras_moving_ |= g.prev_rot[c] != g.rot[c];
            now[k] = {g.pos[0], g.pos[1], g.pos[2], g.rot[0], g.rot[1], g.rot[2], g.rot[3]};
        }
        tree_extra_prev_.swap(now);
    }
    // Chops: the shake lasts 0.6 s, so an old one need not be looked for.
    for (auto h = tree_hits_.begin(); h != tree_hits_.end();)
        h = std::fabs(view.time - h->second) > 2.0f ? tree_hits_.erase(h) : std::next(h);
    if (!whole) {
        trees_.instances_changed(0, tree_extra_room_);
        for (size_t i = tree_extra_room_; !tree_hits_.empty() && i < list.size(); ++i) {
            const auto h = tree_hits_.find(list[i].id);
            if (h == tree_hits_.end() || list[i].hit_time == h->second) continue;
            list[i].hit_time = h->second;
            trees_.instances_changed(i, 1);
        }
        return;
    }
    // BIOMES_TREE_SPECIES=<index> draws every standing tree as that species
    // (archetypes.json's order, pine 6): an inspection aid, because a species
    // that grows as a few among taller trees cannot otherwise be looked at.
    // Drawing only -- placement, felling and the hash never see it.
    static const int draw_as = [] {
        const char* e = std::getenv("BIOMES_TREE_SPECIES");
        return e ? std::atoi(e) : -1;
    }();
    const std::vector<float>& slope = tree_field_.standing_slope();
    const std::vector<float>& rot = tree_field_.standing_rot();
    const bool bend = !no_flare_bend();
    list.resize(tree_extra_room_ + st.size());
    for (size_t i = 0; i < st.size(); ++i) {
        const worldgen::TreeInstance& t = st[i];
        TreeGpuInstance& g = list[tree_extra_room_ + i];
        g = TreeGpuInstance();
        g.pos[0] = t.x; g.pos[1] = t.y; g.pos[2] = t.z;
        // The ground's slope round its base: the root flare is bent onto it.
        if (bend) { g.axis_hi[0] = slope[2 * i]; g.axis_hi[1] = slope[2 * i + 1]; }
        const uint32_t sp = draw_as >= 0 && draw_as < trees_.species_count() ? uint32_t(draw_as) : t.species;
        g.scale = t.height / trees_.look(sp).nominal_height;
        std::memcpy(g.rot, &rot[4 * i], sizeof g.rot);
        g.model = sp * kTreeVariants + (t.variant % kTreeVariants);
        g.mode = 0;
        g.hit_time = -100.0f;
        if (!tree_hits_.empty()) {
            const auto h = tree_hits_.find(t.id);
            if (h != tree_hits_.end()) g.hit_time = h->second;
        }
        g.id = t.id;
        // A standing tree stands where it stood (its sway's motion is the
        // shader's): last frame's transform is this one.
        std::memcpy(g.prev_pos, g.pos, sizeof g.pos);
        std::memcpy(g.prev_rot, g.rot, sizeof g.rot);
    }
    tree_standing_count_ = st.size();
    // Still over the cap: keep the NEAREST standing trees, so what is lost is
    // the far edge of the draw distance and never a hole somewhere in the
    // middle (the field's own order is by tile, not by distance). Only on a
    // list that is over, so the ordinary rebuild pays nothing for it.
    if (list.size() > cap) {
        const float cx = view.cam_pos[0], cz = view.cam_pos[2];
        std::nth_element(list.begin() + tree_extra_room_, list.begin() + cap, list.end(),
                         [cx, cz](const TreeGpuInstance& a, const TreeGpuInstance& b) {
                             const float ax = a.pos[0] - cx, az = a.pos[2] - cz;
                             const float bx = b.pos[0] - cx, bz = b.pos[2] - cz;
                             return ax * ax + az * az < bx * bx + bz * bz;
                         });
        list.resize(cap);
    }
    trees_.instances_changed(0, list.size());
    ++tree_list_version_;   // the canopy map's: it holds standing trees alone
}

void Renderer::tree_list_counts(size_t& standing, size_t& felled, size_t& cap) const {
    standing = tree_standing_count_;
    felled = tree_extras_drawn_;
    cap = TreeRenderer::kInstanceCap;
}

void Renderer::wait_for_gpu() {
    if (!queue_ || !fence_) return;
    const UINT64 v = fence_values_[frame_];
    if (FAILED(queue_->Signal(fence_.Get(), v))) { device_lost("wait_for_gpu signal"); return; }
    wait_fence(v, "wait_for_gpu");
    ++fence_values_[frame_];
    wakes_.latch_newest();   // every frame has finished: physics takes the newest field
}

// Signal this frame's value, move on, and only block if the frame we are about
// to reuse has not finished. With kFrameCount buffers the CPU stays one frame
// ahead instead of serialising on every present.
void Renderer::next_frame() {
    const UINT64 current = fence_values_[frame_];
    queue_->Signal(fence_.Get(), current);
    frame_ = (frame_ + 1) % kFrameCount;
    back_ = swapchain_->GetCurrentBackBufferIndex();
    wait_fence(fence_values_[frame_], "next_frame");
    fence_values_[frame_] = current + 1;
    read_live_exposure(frame_);   // that slot's frame has finished
    wakes_.latch(frame_);         // ... and physics' copy of the waves (ADR-026 phase 4)
}

void Renderer::read_live_exposure(UINT slot) {
    if (slot < kFrameCount && expo_live_cpu_[slot]) std::memcpy(live_expo_, expo_live_cpu_[slot], sizeof live_expo_);
}

void Renderer::resize(UINT width, UINT height) {
    if (!ready_ || width == 0 || height == 0) return;
    if (width == width_ && height == height_) return;

    wait_for_gpu();
    for (UINT i = 0; i < kBackBuffers; ++i) targets_[i].Reset();

    const HRESULT hr = swapchain_->ResizeBuffers(
        back_count_, width, height, DXGI_FORMAT_R8G8B8A8_UNORM,
        tearing_ok_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    if (FAILED(hr)) return;

    width_ = width;
    height_ = height;
    back_ = swapchain_->GetCurrentBackBufferIndex();

    std::string ignored;
    create_rtvs(ignored);
    resize_render_targets();
}

// THE RENDER SIZE (ADR-024 phase 2): the window's times the render scale,
// never under 64 x 64. Everything the scene and the post chain up to TAA draw
// is this size; the meter, depth of field, the tonemap and the UI are the
// window's, after the upscale.
void Renderer::update_render_size() {
    const float k = render_scale_ < 0.25f ? 0.25f : (render_scale_ > 1.0f ? 1.0f : render_scale_);
    rw_ = (std::max)(UINT(64), UINT(float(width_) * k + 0.5f));
    rh_ = (std::max)(UINT(64), UINT(float(height_) * k + 0.5f));
    if (rw_ > width_) rw_ = width_;
    if (rh_ > height_) rh_ = height_;
}

void Renderer::resize_render_targets() {
    update_render_size();
    if (fsr_want_ && fsr_.loaded()) fsr_.ensure(width_, height_);   // the GPU is idle here
    std::string ignored;
    create_depth(ignored);
    create_post_targets(ignored);
    if (clouds_.ready()) clouds_.resize(rw_, rh_, ignored);
    write_scan_samplers();
    hist_valid_ = false;
    motion_prev_valid_ = false;
}

// The scans' samplers, one per anisotropy level. Rewritten only with the
// GPU idle (init, and a change of the render scale, which waits): a frame in
// flight never sees a sampler change under it. Their MIP BIAS is the render
// scale's, log2(render / window) (ADR-024 phase 2): an image rendered
// smaller and upscaled has to sample textures as sharply as the window's
// own pixels would, or every surface goes soft with the scale.
void Renderer::write_scan_samplers() {
    if (!sampler_heap_) return;
    const float bias = rw_ < width_ ? std::log2(float(rw_) / float(width_ ? width_ : 1)) : 0.0f;
    D3D12_CPU_DESCRIPTOR_HANDLE h = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
    for (UINT k = 0; k < kScanSamplers; ++k) {
        D3D12_SAMPLER_DESC sd = {};
        sd.Filter = k == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = 1u << k;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sd.MipLODBias = bias;
        sd.MaxLOD = D3D12_FLOAT32_MAX;
        device_->CreateSampler(&sd, D3D12_CPU_DESCRIPTOR_HANDLE{h.ptr + SIZE_T(k) * sampler_inc_});
    }
}

// THE UPSCALER (ADR-024 phase 3): 0 our TAA (and, below a render scale of
// 1, its resample), 1 AMD FSR. FSR is loaded the first time it is asked for;
// if the DLLs are missing or the context will not make, the answer is TAA and
// `upscaler_note()` says why.
void Renderer::set_upscaler(int mode) {
    const bool want = mode == 1;
    if (want == fsr_want_ && (!want || fsr_.ready())) return;
    fsr_want_ = want;
    fsr_failed_ = false;
    if (!ready_) return;
    wait_for_gpu();
    if (want) {
        if (fsr_.load(device_.Get())) fsr_.ensure(width_, height_);
        startup_log().push_back(std::make_pair(
            fsr_.ready() ? "upscaler: AMD " + fsr_.version() : "upscaler: AMD FSR NOT running -- " + fsr_.why(), 0.0));
    } else {
        fsr_.drop();
    }
    hist_valid_ = false;
}

std::string Renderer::upscaler_name() const {
    if (fsr_active()) return "AMD " + fsr_.version();
    return upscaling() ? "TAA + Catmull-Rom resample" : "TAA";
}

void Renderer::set_render_scale(float k) {
    k = k < 0.25f ? 0.25f : (k > 1.0f ? 1.0f : k);
    if (k == render_scale_) return;
    render_scale_ = k;
    if (!ready_) { update_render_size(); return; }
    const UINT ow = rw_, oh = rh_;
    update_render_size();
    if (rw_ == ow && rh_ == oh) { write_scan_samplers(); return; }
    rw_ = ow; rh_ = oh;
    wait_for_gpu();
    resize_render_targets();
}


// --- the post chain ------------------------------------------------------------

bool Renderer::create_post_targets(std::string& error) {
    if (!post_rtv_heap_) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 6;   // the two scene targets, the composited scene the sea draws onto, the puddle mask, motion, reactive
        if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&post_rtv_heap_)))) {
            error = "post rtv heap";
            return false;
        }
    }
    // The RENDER size for everything up to TAA; the window's for what
    // follows the upscale (the upscaled image, depth of field's half size).
    const UINT w = rw_ ? rw_ : 1, h = rh_ ? rh_ : 1;
    const UINT dw = width_ ? width_ : 1, dh = height_ ? height_ : 1;
    auto tex = [&](ComPtr<ID3D12Resource>& out, UINT tw, UINT th, DXGI_FORMAT fmt,
                   D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const float* clear) -> bool {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = tw;
        rd.Height = th;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = fmt;
        rd.SampleDesc.Count = 1;
        rd.Flags = flags;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = fmt;
        if (clear) for (int k = 0; k < 4; ++k) cv.Color[k] = clear[k];
        out.Reset();
        return SUCCEEDED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state,
                                                          clear ? &cv : nullptr, IID_PPV_ARGS(&out)));
    };
    const float zero[4] = {0, 0, 0, 1};
    const float sky[4] = {0.0f, 0.0f, 0.0f, kSkyClearA};
    const float motion_clear[4] = {scene_targets::kMotionStatic, 0.0f, 0.0f, 0.0f};
    const D3D12_RESOURCE_FLAGS uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (!tex(hdr_direct_, w, h, kSceneFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_RENDER_TARGET, zero) ||
        !tex(hdr_ambient_, w, h, kSceneFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_RENDER_TARGET, sky) ||
        !tex(puddle_, w, h, kSceneFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_RENDER_TARGET, zero) ||
        !tex(motion_, w, h, scene_targets::kMotion, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_RENDER_TARGET, motion_clear) ||
        !tex(motion_full_, w, h, scene_targets::kMotion, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(reactive_, w, h, scene_targets::kReactive, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_RENDER_TARGET, zero) ||
        !tex(fsr_base_, w, h, kSceneFormat, D3D12_RESOURCE_FLAG_NONE, read, nullptr) ||
        !tex(fsr_react_, w, h, DXGI_FORMAT_R8_UNORM, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(fsr_tc_, w, h, DXGI_FORMAT_R8_UNORM, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(scene_, w, h, kSceneFormat, uav | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(scene_copy_, w, h, kSceneFormat, D3D12_RESOURCE_FLAG_NONE, read, nullptr) ||
        !tex(depth_copy_, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, read, nullptr) ||
        !tex(ao_, (w + 1) / 2, (h + 1) / 2, DXGI_FORMAT_R8_UNORM, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(ssgi_, (w + 1) / 2, (h + 1) / 2, DXGI_FORMAT_R16G16B16A16_FLOAT, uav, read, nullptr) ||
        !tex(dof_half_, (dw + 1) / 2, (dh + 1) / 2, DXGI_FORMAT_R16G16B16A16_FLOAT, uav,
             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(dof_blur_, (dw + 1) / 2, (dh + 1) / 2, DXGI_FORMAT_R16G16B16A16_FLOAT, uav,
             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(upscaled_, dw, dh, kSceneFormat, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr) ||
        !tex(history_[0], w, h, kSceneFormat, uav, read, nullptr) ||
        !tex(history_[1], w, h, kSceneFormat, uav, read, nullptr)) {
        error = "post targets";
        return false;
    }
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE r = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(hdr_direct_.Get(), nullptr, r);
    r.ptr += rinc;
    device_->CreateRenderTargetView(hdr_ambient_.Get(), nullptr, r);
    r.ptr += rinc;
    device_->CreateRenderTargetView(scene_.Get(), nullptr, r);
    r.ptr += rinc;
    device_->CreateRenderTargetView(puddle_.Get(), nullptr, r);
    r.ptr += rinc;
    device_->CreateRenderTargetView(motion_.Get(), nullptr, r);
    r.ptr += rinc;
    device_->CreateRenderTargetView(reactive_.Get(), nullptr, r);

    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto slot = [&](UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE c = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        c.ptr += SIZE_T(i) * inc;
        return c;
    };
    auto srv = [&](ID3D12Resource* res, DXGI_FORMAT fmt, UINT i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = fmt;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(res, &sd, slot(i));
    };
    auto uavd = [&](ID3D12Resource* res, DXGI_FORMAT fmt, UINT i) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = fmt;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device_->CreateUnorderedAccessView(res, nullptr, &ud, slot(i));
    };
    srv(depth_.Get(), DXGI_FORMAT_R32_FLOAT, 3);
    srv(hdr_direct_.Get(), kSceneFormat, 4);
    srv(hdr_ambient_.Get(), kSceneFormat, 5);
    srv(puddle_.Get(), kSceneFormat, kPuddleSrv);
    srv(motion_.Get(), scene_targets::kMotion, kMotionSrv);
    srv(motion_full_.Get(), scene_targets::kMotion, kMotionFullSrv);
    uavd(motion_full_.Get(), scene_targets::kMotion, kMotionUav);
    srv(upscaled_.Get(), kSceneFormat, kOutSrv);
    uavd(upscaled_.Get(), kSceneFormat, kOutUav);
    srv(reactive_.Get(), scene_targets::kReactive, kReactiveSrv);
    srv(fsr_base_.Get(), kSceneFormat, kFsrBaseSrv);
    srv(fsr_react_.Get(), DXGI_FORMAT_R8_UNORM, kFsrMaskSrv);
    srv(fsr_tc_.Get(), DXGI_FORMAT_R8_UNORM, kFsrMaskSrv + 1);
    uavd(fsr_react_.Get(), DXGI_FORMAT_R8_UNORM, kFsrMaskUav);
    uavd(fsr_tc_.Get(), DXGI_FORMAT_R8_UNORM, kFsrMaskUav + 1);
    motion_prev_valid_ = false;
    srv(ao_.Get(), DXGI_FORMAT_R8_UNORM, 6);
    srv(scene_.Get(), kSceneFormat, 7);
    srv(history_[0].Get(), kSceneFormat, 8);
    srv(history_[1].Get(), kSceneFormat, 9);
    uavd(ao_.Get(), DXGI_FORMAT_R8_UNORM, 12);
    srv(scene_copy_.Get(), kSceneFormat, kWaterSceneSrv);
    srv(depth_copy_.Get(), DXGI_FORMAT_R32_FLOAT, kWaterDepthSrv);
    // The screen-space bounce (L6): the scene reads [45] (t29, a fifth range
    // of the lit tables), cs_ssgi writes [46] (u6).
    srv(ssgi_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 45);
    uavd(ssgi_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 46);
    ssgi_valid_ = false;
    srv(dof_half_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, kDofSrv);
    srv(dof_blur_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, kDofSrv + 1);
    uavd(dof_half_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, kDofUav);
    uavd(dof_blur_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, kDofUav + 1);
    uavd(scene_.Get(), kSceneFormat, 13);
    uavd(history_[0].Get(), kSceneFormat, 14);
    uavd(history_[1].Get(), kSceneFormat, 15);
    hist_valid_ = false;
    return true;
}

bool Renderer::create_post_pipelines(std::string& error) {
    if (!post_root_) {
        D3D12_DESCRIPTOR_RANGE sr = {};
        sr.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr.NumDescriptors = 9;
        // t9, the mist's integrated volume, sits at heap [32]: 29 past the
        // table's start at [3].
        D3D12_DESCRIPTOR_RANGE sr2[14] = {sr, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}};
        // t25..t26, the masks cs_fsr_masks made, for --post-debug 10.
        sr2[13].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[13].NumDescriptors = 2;
        sr2[13].BaseShaderRegister = 25;
        sr2[13].OffsetInDescriptorsFromTableStart = kFsrMaskSrv - 3;
        // t22..t23, FSR's masks' inputs (ADR-024 phase 4): the glows'
        // reactive target and the scene after the sea; t24 the depth before
        // the sea (the sea's own copy, kWaterDepthSrv).
        sr2[11].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[11].NumDescriptors = 2;
        sr2[11].BaseShaderRegister = 22;
        sr2[11].OffsetInDescriptorsFromTableStart = kReactiveSrv - 3;
        sr2[12].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[12].NumDescriptors = 1;
        sr2[12].BaseShaderRegister = 24;
        sr2[12].OffsetInDescriptorsFromTableStart = kWaterDepthSrv - 3;
        // t21, the upscaled image (cs_upscale).
        sr2[10].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[10].NumDescriptors = 1;
        sr2[10].BaseShaderRegister = 21;
        sr2[10].OffsetInDescriptorsFromTableStart = kOutSrv - 3;
        // t20, the complete motion field (cs_motion).
        sr2[9].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[9].NumDescriptors = 1;
        sr2[9].BaseShaderRegister = 20;
        sr2[9].OffsetInDescriptorsFromTableStart = kMotionFullSrv - 3;
        // t18..t19, the depth of field's half-res targets.
        sr2[8].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[8].NumDescriptors = 2;
        sr2[8].BaseShaderRegister = 18;
        sr2[8].OffsetInDescriptorsFromTableStart = kDofSrv - 3;
        // t17, the haze's terrain shadow (atmosphere.hlsl's u_hs, haze.hlsli).
        sr2[7].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[7].NumDescriptors = 1;
        sr2[7].BaseShaderRegister = 17;
        sr2[7].OffsetInDescriptorsFromTableStart = kHazeShadowSrv - 3;
        // t16, the mist's openness along each ray (fog.hlsl cs_fog_integrate).
        sr2[6].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[6].NumDescriptors = 1;
        sr2[6].BaseShaderRegister = 16;
        sr2[6].OffsetInDescriptorsFromTableStart = kFogOpenAvgSrv - 3;
        // t15, the puddle mask (ADR-005 C4).
        sr2[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[5].NumDescriptors = 1;
        sr2[5].BaseShaderRegister = 15;
        sr2[5].OffsetInDescriptorsFromTableStart = kPuddleSrv - 3;
        // t12..t13, the clouds' resolved in-scatter and distance (ADR-005).
        sr2[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[4].NumDescriptors = 3;   // t14, the cloud-shadow map, right after (Clouds::kShadowSrv)
        sr2[4].BaseShaderRegister = 12;
        sr2[4].OffsetInDescriptorsFromTableStart = Clouds::kOutSrv - 3;
        // t11, the screen-space bounce (L6), at heap [45], for --post-debug 3.
        sr2[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[3].NumDescriptors = 1;
        sr2[3].BaseShaderRegister = 11;
        sr2[3].OffsetInDescriptorsFromTableStart = 42;
        sr2[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[1].NumDescriptors = 1;
        sr2[1].BaseShaderRegister = 9;
        sr2[1].OffsetInDescriptorsFromTableStart = 29;
        // t10, the scene's motion target as it was written (it was L5's
        // traced visibility at heap [36], gone with rt-last).
        sr2[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        sr2[2].NumDescriptors = 1;
        sr2[2].BaseShaderRegister = 10;
        sr2[2].OffsetInDescriptorsFromTableStart = kMotionSrv - 3;
        D3D12_DESCRIPTOR_RANGE ur = {};
        ur.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur.NumDescriptors = 4;
        D3D12_DESCRIPTOR_RANGE ur6[5] = {};
        // u11..u12, FSR's two masks (cs_fsr_masks), in the same table.
        ur6[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur6[4].NumDescriptors = 2;
        ur6[4].BaseShaderRegister = 11;
        ur6[4].OffsetInDescriptorsFromTableStart = kFsrMaskUav - 46;
        // u10, the upscaled image (cs_upscale), in the same table.
        ur6[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur6[3].NumDescriptors = 1;
        ur6[3].BaseShaderRegister = 10;
        ur6[3].OffsetInDescriptorsFromTableStart = kOutUav - 46;
        // u9, the complete motion field (cs_motion), in the same table.
        ur6[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur6[2].NumDescriptors = 1;
        ur6[2].BaseShaderRegister = 9;
        ur6[2].OffsetInDescriptorsFromTableStart = kMotionUav - 46;
        ur6[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur6[0].NumDescriptors = 1;
        ur6[0].BaseShaderRegister = 6;
        // u7..u8, the depth of field's half-res targets, in the same table.
        ur6[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur6[1].NumDescriptors = 2;
        ur6[1].BaseShaderRegister = 7;
        ur6[1].OffsetInDescriptorsFromTableStart = kDofUav - 46;
        D3D12_ROOT_PARAMETER p[6] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 14;
        p[1].DescriptorTable.pDescriptorRanges = sr2;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable.NumDescriptorRanges = 1;
        p[2].DescriptorTable.pDescriptorRanges = &ur;
        // The exposure meter (ADR-004 L1): the luminance histogram (u4) and
        // the exposure state (u5), which ps_final reads too.
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[3].Descriptor.ShaderRegister = 4;
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[4].Descriptor.ShaderRegister = 5;
        // The screen-space bounce's output (L6), u6 at heap [46].
        p[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[5].DescriptorTable.NumDescriptorRanges = 5;
        p[5].DescriptorTable.pDescriptorRanges = ur6;
        for (int k = 0; k < 6; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_STATIC_SAMPLER_DESC ss[3] = {};
        ss[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        ss[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        for (int k = 0; k < 3; ++k) {
            ss[k].AddressU = ss[k].AddressV = ss[k].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ss[k].MaxLOD = D3D12_FLOAT32_MAX;
            ss[k].ShaderRegister = k;
            ss[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        // The sky-view table is world azimuth in u: it wraps.
        ss[2].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 6;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 3;
        rsd.pStaticSamplers = ss;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) { error = "post root signature"; return false; }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&post_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (post)", hr); return false; }
        for (UINT f = 0; f < kFrameCount; ++f) {
            D3D12_HEAP_PROPERTIES up = {};
            up.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC bd = {};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = 768;   // PostConstants, 640 bytes
            bd.Height = 1;
            bd.DepthOrArraySize = 1;
            bd.MipLevels = 1;
            bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr = device_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                  nullptr, IID_PPV_ARGS(&post_cb_[f]));
            if (FAILED(hr)) { error = hr_text("post cb", hr); return false; }
            post_cb_[f]->Map(0, nullptr, &post_cb_cpu_[f]);
        }
        // The meter's buffers. Root UAVs, so ALLOW_UNORDERED_ACCESS is not
        // optional (CLAUDE.md: the M1 hang). A committed default-heap buffer
        // starts zeroed, which the exposure kernel reads as "no history yet".
        for (int k = 0; k < 2; ++k) {
            D3D12_HEAP_PROPERTIES dh = {};
            dh.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC bd = {};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            // The exposure state: [0] adapted, exposure, EV100, target; [1] the
            // meter's band; [2] the light the eye last adapted to (dark vision);
            // [3] the depth of field's focus (cs_dof_focus).
            bd.Width = k == 0 ? 256 * 4 : 4 * 16;
            bd.Height = 1;
            bd.DepthOrArraySize = 1;
            bd.MipLevels = 1;
            bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            hr = device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &bd,
                                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                  IID_PPV_ARGS(k == 0 ? &lumhist_ : &expo_));
            if (FAILED(hr)) { error = hr_text("exposure meter buffer", hr); return false; }
        }
        for (UINT f = 0; f < kFrameCount; ++f) {
            D3D12_HEAP_PROPERTIES rh = {};
            rh.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC rb = {};
            rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rb.Width = 256;
            rb.Height = 1;
            rb.DepthOrArraySize = 1;
            rb.MipLevels = 1;
            rb.SampleDesc.Count = 1;
            rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            hr = device_->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &rb, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&expo_live_rb_[f]));
            if (FAILED(hr)) { error = hr_text("exposure readback", hr); return false; }
            expo_live_rb_[f]->Map(0, nullptr, &expo_live_cpu_[f]);
        }
    }
    const char* kPost = "engine/render/shaders/post.hlsl";
    const char* cs_e[15] = {"cs_ao", "cs_composite", "cs_taa", "cs_hist_clear", "cs_histogram", "cs_exposure", "cs_ssgi",
                            "cs_underwater", "cs_dof_focus", "cs_dof_prefilter", "cs_dof_bokeh", "cs_motion",
                            "cs_upscale", "cs_fsr_masks", "cs_composite_night"};
    ComPtr<ID3D12PipelineState>* cs_o[15] = {&ao_pso_, &composite_pso_, &taa_pso_,
                                             &hist_clear_pso_, &hist_pso_, &expo_pso_, &ssgi_pso_, &underwater_pso_,
                                             &dof_focus_pso_, &dof_prefilter_pso_, &dof_bokeh_pso_, &motion_pso_,
                                             &upscale_pso_, &fsr_masks_pso_, &composite_night_pso_};
    for (int k = 0; k < 15; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kPost, cs_e[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = post_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        if (FAILED(device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(cs_o[k]->GetAddressOf())))) {
            error = "post compute pso";
            return false;
        }
    }
    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kPost, "vs_full", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kPost, "ps_final", "ps_5_1", ps, error)) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = post_root_.Get();
    pd.VS.pShaderBytecode = vs->GetBufferPointer();
    pd.VS.BytecodeLength = vs->GetBufferSize();
    pd.PS.pShaderBytecode = ps->GetBufferPointer();
    pd.PS.BytecodeLength = ps->GetBufferSize();
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.SampleDesc.Count = 1;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&final_pso_)))) {
        error = "post final pso";
        return false;
    }
    return true;
}

// The sea, onto the composited scene (water.hlsl). Entered with scene_ in
// UNORDERED_ACCESS (the composite just wrote it) and depth_ readable; leaves
// scene_ a RENDER_TARGET and depth_ readable, with the sea's own depth in it.
FarWakes::Params Renderer::far_wake_params() const {
    const Wakes::Tuning& t = wakes_.tuning();
    FarWakes::Params p;
    p.gain = t.far_gain;
    p.slick = t.far_slick;
    p.slick_s = t.slick_s;
    p.spread = t.spread_m2_s;
    p.damp0 = t.damp_s > 0.0f ? 1.0f / t.damp_s : 0.0f;
    p.damp_short = t.damp_short;
    // The coarse window's band: under the split with the fine window on, its
    // Nyquist without.
    p.kmax = t.fine ? 6.2831853f / t.split_m : 3.14159265f / Wakes::kCoarseTexel;
    p.max_age_s = t.far_age_s;
    return p;
}

void Renderer::record_water() {
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES nps = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES ua = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_STATES cs = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const D3D12_RESOURCE_STATES cd = D3D12_RESOURCE_STATE_COPY_DEST;
    // The copies the sea reads while it draws into the scene and its depth.
    tr(scene_.Get(), ua, cs);
    tr(depth_.Get(), read, cs);
    tr(scene_copy_.Get(), read, cd);
    tr(depth_copy_.Get(), read, cd);
    cmd_->CopyResource(scene_copy_.Get(), scene_.Get());
    cmd_->CopyResource(depth_copy_.Get(), depth_.Get());
    tr(scene_copy_.Get(), cd, read);
    tr(depth_copy_.Get(), cd, read);
    tr(scene_.Get(), cs, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(depth_.Get(), cs, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    // The sky, the air and the mist, read in a pixel shader now as well.
    tr(sky_view_tex_.Get(), nps, read);
    tr(ap_tex_.Get(), nps, read);
    tr(hs_tex_.Get(), nps, read);
    const bool fog = fog_on_ && mode_ != Mode::Wireframe;
    if (fog) tr(fog_integrated_.Get(), nps, read);

    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2];
    rtvs[0] = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtvs[0].ptr += SIZE_T(2) * rinc;
    rtvs[1] = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtvs[1].ptr += SIZE_T(4) * rinc;   // the motion target, still a render target here (record_post)
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    cmd_->OMSetRenderTargets(2, rtvs, FALSE, &dsv);
    D3D12_VIEWPORT vp = {};
    vp.Width = float(rw_);
    vp.Height = float(rh_);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sc = {0, 0, LONG(rw_), LONG(rh_)};
    cmd_->RSSetViewports(1, &vp);
    cmd_->RSSetScissorRects(1, &sc);
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    bind_shader_heaps(cmd_.Get());
    // The ripples' tiles for this frame (ocean_fft.hlsl): compute, then
    // readable by the sea's pixel shader.
    if (detail_on_) ocean_.record(cmd_.Get(), UINT(frame_));
    whitecaps_.record(cmd_.Get(), UINT(frame_));
    {
        ID3D12Resource* wbw[10] = {
            world_.cells(), world_.cell_offsets(), world_.cell_items(),
            world_.archetypes(), world_.rivers(), world_.river_offsets(),
            world_.river_items(), world_.entrances(), world_.entrance_offsets(),
            world_.entrance_items()};
        if (wakes_.live()) {
            prof_.mark(cmd_.Get(), "sea: copies, ripples");
            wakes_.record(cmd_.Get(), UINT(frame_), world_.world_cb()->GetGPUVirtualAddress(), wbw);
            prof_.mark(cmd_.Get(), "sea: wakes");
        }
        if (wakes_fine_.live()) {
            wakes_fine_.record(cmd_.Get(), UINT(frame_), world_.world_cb()->GetGPUVirtualAddress(), wbw);
            prof_.mark(cmd_.Get(), "sea: fine wakes");
        }
        far_wakes_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "sea: far wakes");
    }
    cmd_->SetPipelineState(water_pso_.Get());
    cmd_->SetGraphicsRootSignature(water_root_.Get());
    cmd_->SetGraphicsRootConstantBufferView(0, water_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootConstantBufferView(1, world_.world_cb()->GetGPUVirtualAddress());
    ID3D12Resource* wb[10] = {
        world_.cells(), world_.cell_offsets(), world_.cell_items(),
        world_.archetypes(), world_.rivers(), world_.river_offsets(),
        world_.river_items(), world_.entrances(), world_.entrance_offsets(),
        world_.entrance_items()};
    for (UINT i = 0; i < 10; ++i) {
        cmd_->SetGraphicsRootUnorderedAccessView(2 + i, wb[i]->GetGPUVirtualAddress());
    }
    cmd_->SetGraphicsRootDescriptorTable(12, srv_heap_->GetGPUDescriptorHandleForHeapStart());
    cmd_->SetGraphicsRootConstantBufferView(13, shadow_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->IASetIndexBuffer(&water_ibv_);
    cmd_->DrawIndexedInstanced(water_index_count_, 1, 0, 0, 0);

    tr(sky_view_tex_.Get(), read, nps);
    tr(ap_tex_.Get(), read, nps);
    tr(hs_tex_.Get(), read, nps);
    if (fog) tr(fog_integrated_.Get(), read, nps);
    tr(depth_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, read);
}

float Renderer::rain_intensity() const {
    if (!rain_on_ || mode_ == Mode::Wireframe) return 0.0f;
    if (rain_override_ >= 0.0f) return rain_override_ > 1.0f ? 1.0f : rain_override_;
    return clouds_on_ && clouds_.ready() ? weather_now_.rain : 0.0f;
}

float Renderer::drips() const {
    // Rain drawn off (--no-rain, Shift+F3) takes the drips with it, --wet or
    // not: they are drawn by the same pass.
    if (mode_ == Mode::Wireframe || !rain_on_) return 0.0f;
    if (wet_override_ >= 0.0f) return wet_override_ > 1.0f ? 1.0f : wet_override_;
    if (rain_override_ >= 0.0f)
        return weather_.drip_for(weather_.steady_leaf_soak(rain_override_ > 1.0f ? 1.0f : rain_override_));
    return clouds_on_ && clouds_.ready() ? weather_now_.drip : 0.0f;
}

void Renderer::wetness(float& wet, float& puddle) const {
    wet = puddle = 0.0f;
    if (mode_ == Mode::Wireframe) return;
    if (wet_override_ >= 0.0f) {
        wet = puddle = wet_override_ > 1.0f ? 1.0f : wet_override_;
        return;
    }
    if (!rain_on_) return;
    // A fixed rain has always been falling: its steady state.
    if (rain_override_ >= 0.0f) {
        weather_.wet_for(weather_.steady_soak(rain_override_ > 1.0f ? 1.0f : rain_override_), wet, puddle);
        return;
    }
    if (!clouds_on_ || !clouds_.ready()) return;
    wet = weather_now_.wet;
    puddle = weather_now_.puddle;
}

// THE PARTICLES' TRANSLUCENT PASS (docs/adr-013 phase 1), onto the lit scene
// after the sea and before the rain.
//
// It is here and not in record_scene because WHERE a blended pass draws is
// what it can be correct about (decision 1): after cs_composite it applies
// its OWN haze at the element's own distance, instead of inheriting the
// atmosphere of whatever is behind it, and the depth buffer is readable, so
// an element meeting the ground fades instead of cutting.
//
// It reads `depth_` ITSELF (heap slot 3), not the sea's copy: the copy is
// only made inside record_water, so a frame with `--no-water` would have a
// stale one, and depth_ already holds the sea's own depth and is in `read`
// for the whole post chain.
//
// It owns the sky, aerial and mist transitions rather than relying on the
// sea having run, for the same reason.
void Renderer::record_translucent() {
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES nps = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const bool fog = fog_on_ && mode_ != Mode::Wireframe;
    tr(sky_view_tex_.Get(), nps, read);
    tr(ap_tex_.Get(), nps, read);
    tr(hs_tex_.Get(), nps, read);
    if (fog) tr(fog_integrated_.Get(), nps, read);

    Particles::TransFrame f = {};
    std::memcpy(f.view_proj, view_proj_, sizeof f.view_proj);
    for (int k = 0; k < 3; ++k) {
        f.cam_pos[k] = cur_cam_[k];
        f.cam_fwd[k] = cur_fwd_[k];
        f.sky_sun_dir[k] = sky_frame_.sun_dir[k];
        f.sky_moon_dir[k] = sky_frame_.moon_dir[k];
        f.sun_disk[k] = sky_frame_.sun_disk[k];
        f.moon_disk[k] = sky_frame_.moon_disk[k];
    }
    f.near_plane = kNearPlane;
    f.far_plane = kFarPlane;
    // Phase 3's light: the key (sun or moon, whichever is doing the work),
    // what it puts on a surface, and the sky's mean -- the same values
    // everything else in the frame is lit by.
    for (int k = 0; k < 3; ++k) {
        f.key_dir[k] = sky_frame_.key_dir[k];
        f.key_lux[k] = sky_frame_.key_lux[k];   // at the camera's altitude
        f.sky_mean[k] = sky_frame_.sky_mean[k] * storm_dim();
    }
    // THE FIRE UNDER THE PLUME (ADR-013 decision 5), which phases 1 to 4
    // did not build and which is the half that matters: at night a
    // campfire IS the light, and without this a plume over a fire was lit
    // by the MOON -- a dark smudge over the brightest thing in frame.
    //
    // The brightest FLAMES near the camera, at most kTransEmitters of
    // them, as CONSTANTS and not through the cluster list: a second fire
    // thirty metres away contributes nothing by inverse square, which is
    // decision 5's own argument. `flicker > 0` is the same gate
    // smoke_frame, spark_frame and flame_frame use -- the engine's word
    // for a flame -- so a steady lamp does not light a plume warmly from
    // nowhere.
    if (trans_emit_light_) {
        struct Pick { float score; const LocalLight* l; };
        Pick best[kTransEmitters] = {};
        for (const LocalLight& l : lights_) {
            if (l.flicker <= 0.0f || l.lumens <= 0.0f) continue;
            const float dx = l.pos[0] - cur_cam_[0], dy = l.pos[1] - cur_cam_[1],
                        dz = l.pos[2] - cur_cam_[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            // The light list's own importance measure, so this agrees with
            // which lights the rest of the frame thinks matter.
            const float s = l.lumens / (d2 + 1.0f);
            int at = -1;
            for (int k = 0; k < kTransEmitters; ++k)
                if (!best[k].l || s > best[k].score) { at = k; break; }
            if (at < 0) continue;
            for (int k = kTransEmitters - 1; k > at; --k) best[k] = best[k - 1];
            best[at] = {s, &l};
        }
        for (int k = 0; k < kTransEmitters; ++k) {
            if (!best[k].l) break;
            const LocalLight& l = *best[k].l;
            f.emit_pos[f.emitters][0] = l.pos[0];
            f.emit_pos[f.emitters][1] = l.pos[1];
            f.emit_pos[f.emitters][2] = l.pos[2];
            f.emit_pos[f.emitters][3] = l.range;
            // Candela per channel, as the local lights' own upload does:
            // lumens over 4 pi, times a colour whose luminance is 1.
            const float cd = l.lumens * (1.0f / (4.0f * 3.14159265f));
            for (int c = 0; c < 3; ++c) f.emit_lux[f.emitters][c] = cd * l.color[c];
            ++f.emitters;
        }
    }
    trans_emitters_ = f.emitters;
    f.sixway = sixway_on_ && sixway_.ready();
    f.cam_alt_km = sky_frame_.cam_alt_km;
    f.cam_sky = camera_sky_lit();
    f.fog_on = fog ? 1.0f : 0.0f;
    f.fog_near = kFogNear;
    f.fog_log_ratio = std::log(kFogFar / kFogNear);
    height_fog_constants(f.hfog, mode_ != Mode::Wireframe);
    f.width = rw_;
    f.height = rh_;

    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += SIZE_T(2) * rinc;
    bind_shader_heaps(cmd_.Get());
    f.key_open = clouds_sunlit();
    if (particles_.any_translucent())
        particles_.record_draw_translucent(cmd_.Get(), UINT(frame_), f, rtv,
                                           srv_heap_->GetGPUDescriptorHandleForHeapStart());
    // THE BOW'S SPRAY over it, with the reactive mask (post_rtv_heap_'s sixth)
    // as its second target: it is still a render target here.
    if (!cam_under_ && particles_.any_spray()) {
        prof_.mark(cmd_.Get(), "particles translucent");
        // The sky as the sea's own foam takes it, greyed and dimmed by the
        // clouds: white water under an overcast is grey, not blue.
        float lit[7][4];
        fill_light(lit);
        for (int k = 0; k < 3; ++k) f.sky_mean[k] = lit[2][k];
        D3D12_CPU_DESCRIPTOR_HANDLE two[2] = {rtv, post_rtv_heap_->GetCPUDescriptorHandleForHeapStart()};
        two[1].ptr += SIZE_T(5) * rinc;
        particles_.record_draw_spray(cmd_.Get(), UINT(frame_), f, two,
                                     srv_heap_->GetGPUDescriptorHandleForHeapStart());
        prof_.mark(cmd_.Get(), "bow spray");
    }

    tr(sky_view_tex_.Get(), read, nps);
    tr(ap_tex_.Get(), read, nps);
    tr(hs_tex_.Get(), read, nps);
    if (fog) tr(fog_integrated_.Get(), read, nps);
    prof_.mark(cmd_.Get(), "particles translucent");
}

std::string Renderer::player_hair() const {
    if (hair_table_.find(hair_style_) >= 0) return hair_style_;
    std::string name = character_pack_.substr(character_pack_.find_last_of("/\\") + 1);
    name = name.substr(0, name.find('.'));
    for (const auto& p : hair_table_.player) if (p.first == name) return p.second;
    return std::string();
}

int Renderer::hair_groom(const std::string& id, const CharacterModel& model) {
    if (!hair_.ready()) return -1;
    for (const HairKey& k : hair_keys_) if (k.id == id && k.model == &model) return k.groom;
    const int d = hair_table_.find(id);
    int g = -1;
    std::string err;
    if (d < 0) err = "no groom called " + id;
    else {
        const hair::GroomDef& def = hair_table_.grooms[size_t(d)];
        hair::GroomMesh mesh;
        if (hair::build_groom(def, model, mesh, err)) {
            g = hair_.add_groom(def, mesh, err);
            if (g >= 0) {
                // Its own skin to lie on. Without it, only the skull keeps hair out.
                hair::BodySurface skin;
                std::string why;
                const int s = hair::add_surface(model, model, def.joint, skin, why, def.pelt) ? hair_.add_surface(skin, why) : -1;
                hair_skin_.resize(size_t(g) + 1, -1);
                hair_skin_[size_t(g)] = s;
                mesh.note += s >= 0 ? "; lies on " + std::to_string(skin.points.size()) + " points of skin" : "; NO SKIN to lie on: " + why;
                uint32_t rgb = 0;
                for (int k = 0; k < 3; ++k) {
                    const float c = def.colour[k];
                    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
                    rgb |= uint32_t((std::min)((std::max)(s, 0.0f), 1.0f) * 255.0f + 0.5f) << (16 - 8 * k);
                }
                hair_rgb_.resize(size_t(g) + 1, 0u);
                hair_rgb_[size_t(g)] = rgb;
                hair_note_ += (hair_note_.empty() ? "" : "; ") + mesh.note;
            }
        }
    }
    if (g < 0) hair_note_ += (hair_note_.empty() ? "" : "; ") + ("NOT grown: " + err);
    hair_keys_.push_back({id, &model, g});
    return g;
}

void Renderer::hair_forget_bodies() {
    hair_keys_.erase(std::remove_if(hair_keys_.begin(), hair_keys_.end(),
                                    [&](const HairKey& k) { return k.model != &character_.model(); }),
                     hair_keys_.end());
}

// Each groom is grown again as a new one: the old one's buffers may still be
// drawn, and are kept until the engine closes (tens of megabytes a reload).
bool Renderer::reload_hair(std::string& error) {
    hair::HairTable t;
    if (!t.load("game/data/hair.json", error)) return false;
    hair_table_ = t;
    hair_keys_.clear();
    player_groom_ = -1;
    hair_note_.clear();
    hair_.clear_bodies();
    if (character_.ready() && !player_hair().empty()) player_groom_ = hair_groom(player_hair(), character_.model());
    character_.set_player_groom(player_groom_);
    return true;
}

void Renderer::prepare_hair(const ViewConstants& view) {
    if (!hair_.ready()) return;
    static std::vector<HairSystem::Body> bodies;
    if (mode_ == Mode::Wireframe) bodies.clear();
    else character_.hair_bodies(bodies);
    for (HairSystem::Body& b : bodies) b.surface = b.groom >= 0 && size_t(b.groom) < hair_skin_.size() ? hair_skin_[size_t(b.groom)] : -1;
    hair_.set_bodies(bodies);
    HairSystem::Frame f;
    f.index = UINT(frame_);
    f.number = post_frame_ + 1;
    {
        ViewConstants vr = view;
        vr.cam_pos[0] = vr.cam_pos[1] = vr.cam_pos[2] = 0.0f;
        build_view_proj(vr, f.view_proj);
    }
    for (int k = 0; k < 3; ++k) f.cam[k] = view.cam_pos[k];
    f.tan_half = view.tan_half_fov;
    f.near_m = kNearPlane;
    f.far_m = kFarPlane;
    f.w = rw_ ? rw_ : 1;
    f.h = rh_ ? rh_ : 1;
    f.dt = hair_t_ < 0.0f ? 0.0f : view.time - hair_t_;
    hair_t_ = view.time;
    if (post_dt_override_ >= 0.0f) f.dt = post_dt_override_;
    f.still = exposure_snap_ && post_dt_override_ < 0.0f;
    f.time = view.time;
    f.wind_dir[0] = weather_now_.wind_dir[0];
    f.wind_dir[1] = weather_now_.wind_dir[1];
    f.wind_speed = weather_now_.wind_speed;
    f.gust = weather_now_.gust;
    f.drift[0] = weather_now_.drift[0];
    f.drift[1] = weather_now_.drift[1];
    // What a cave leaves of the wind; a building's share is each body's own.
    const float open = hfgi_on_ ? hfgi_.camera_open() : 1.0f;
    f.shelter = (std::min)(1.0f, 0.05f + 1.6f * open);
    f.rain = rain_intensity() * f.shelter;
    clouds_.shadow_params(f.cloud);
    if (!(clouds_on_ && clouds_.ready())) f.cloud[2] = 0.0f;
    if (water_)
        f.water_at = [this, &view](float x, float z) {
            const float sl = world_.params().sea_level, g = world_.height(x, z);
            return sl + ww_sea_at(x, z, view.time, sea_, swash_, sl - g, g - (sl - 2.0f));
        };
    hair_.prepare(f);
    character_.strands_on(hair_, hair_rgb_);
    hair_.record_sim(cmd_.Get(), &prof_);
}

// The hair's layers over the lit scene, which is a render target now; the depth
// is readable before and after.
void Renderer::record_hair(int side) {
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = depth_.Get();
    rb.Transition.StateBefore = read;
    rb.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_->ResourceBarrier(1, &rb);
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE scene = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart(), motion = scene;
    scene.ptr += SIZE_T(2) * rinc;
    motion.ptr += SIZE_T(4) * rinc;
    bind_shader_heaps(cmd_.Get());
    hair_.record_resolve(cmd_.Get(), shadow_cb_[frame_]->GetGPUVirtualAddress(), post_cb_[frame_]->GetGPUVirtualAddress(), side, scene, motion,
                         dsv_heap_->GetCPUDescriptorHandleForHeapStart());
    std::swap(rb.Transition.StateBefore, rb.Transition.StateAfter);
    cmd_->ResourceBarrier(1, &rb);
}

// Rain (ADR-005 C3) onto the lit scene, after the sea and before TAA. The
// scene is a render target and the depth readable when this runs.
void Renderer::record_rain() {
    Rain::Frame f = {};
    std::memcpy(f.view_proj, view_proj_, sizeof f.view_proj);
    std::memcpy(f.inv_view_proj, inv_rel_, sizeof f.inv_view_proj);   // camera-relative
    for (int k = 0; k < 3; ++k) f.cam_pos[k] = cur_cam_[k];
    f.time = cur_time_;
    f.intensity = rain_intensity();
    f.drip = drips();
    f.wind[0] = weather_now_.wind_dir[0] * weather_now_.wind_speed;
    f.wind[1] = weather_now_.wind_dir[1] * weather_now_.wind_speed;
    // A drop refracts the sky above it into the eye and reflects the sky
    // round it: grey, and brighter than the sky's MEAN -- it gathers the
    // bright zenith of an overcast and a highlight off its surface. At the
    // mean it was invisible against the sky and the mist, which are that
    // grey too. An overcast sky here is as bright as a clear one but
    // colourless (fill_light), so cloud cover dims it only a little.
    const float* s = sky_frame_.sky_mean;
    const float lum = 0.2126f * s[0] + 0.7152f * s[1] + 0.0722f * s[2];
    const float cov = clouds_on_ && clouds_.ready() ? clouds_.coverage() : 0.0f;
    const float L = lum * (2.0f - 0.4f * cov) * storm_dim();
    f.light[0] = f.light[1] = f.light[2] = L;
    f.near_plane = kNearPlane;
    f.far_plane = kFarPlane;
    for (int k = 0; k < 3; ++k) f.canopy[k] = canopy_origin_[k];
    f.canopy[3] = canopy_built_ ? 1.0f : 0.0f;
    // The splashes stand on the heightfield GI's map of the top surface.
    hfgi_.constants(hfgi_on_ && hfgi_.ready(), f.hf);
    f.width = rw_;
    f.height = rh_;
    f.tan_half_fov = cur_tan_;
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += SIZE_T(2) * rinc;
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE table = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    table.ptr += UINT64(3) * inc;
    bind_shader_heaps(cmd_.Get());
    rain_.record(cmd_.Get(), UINT(frame_), f, rtv, table);
}

// The lightning bolt (ADR-005 C5), additively onto the scene after the rain.
void Renderer::record_lightning() {
    lightning_.bolt(strike_, clouds_.settings().base_alt);
    Lightning::Frame f = {};
    std::memcpy(f.view_proj, view_proj_, sizeof f.view_proj);
    for (int k = 0; k < 3; ++k) f.cam_pos[k] = cur_cam_[k];
    f.near_plane = kNearPlane;
    f.far_plane = kFarPlane;
    f.pixel_angle = 2.0f * cur_tan_ / float(rh_ ? rh_ : 1);
    f.channel = strike_.channel;
    f.width = rw_;
    f.height = rh_;
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += SIZE_T(2) * rinc;
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE table = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    table.ptr += UINT64(3) * inc;   // the scene depth
    bind_shader_heaps(cmd_.Get());
    lightning_.record(cmd_.Get(), UINT(frame_), f, rtv, table);
}

// The streaks behind arrows (trails.h), in the same place.
void Renderer::record_trails() {
    Trails::Frame f = {};
    std::memcpy(f.view_proj, view_proj_, sizeof f.view_proj);
    for (int k = 0; k < 3; ++k) f.cam_pos[k] = cur_cam_[k];
    f.near_plane = kNearPlane;
    f.far_plane = kFarPlane;
    f.pixel_angle = 2.0f * cur_tan_ / float(rh_ ? rh_ : 1);
    f.grey = live_expo_[1] > 0.0f ? 0.18f / live_expo_[1] : 1000.0f;
    f.width = rw_;
    f.height = rh_;
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += SIZE_T(2) * rinc;
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE table = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    table.ptr += UINT64(3) * inc;   // the scene depth
    bind_shader_heaps(cmd_.Get());
    trails_.record(cmd_.Get(), UINT(frame_), f, rtv, table);
}

// The haze's terrain shadow (haze.hlsli's hfog_shadow_loss): what share of
// the light on the air is the SKY's, which a ridge's shadow leaves, against
// the key light's, which it takes. An isotropic scatterer takes the sky from
// above and the lit ground from below -- 2 pi times each one's mean radiance
// -- and the key light's whole illuminance; the forward lobe towards a low
// sun is in the fog's own colour, which is why the glow is what goes.
void Renderer::haze_shade(float out[4]) const {
    auto lum = [](const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const float amb = 6.2831853f * (lum(sky_frame_.sky_mean) * storm_dim() + lum(sky_frame_.ground) * storm_dim());
    const float key = lum(sky_frame_.key_lux);
    out[0] = amb + key > 0.0f ? amb / (amb + key) : 1.0f;
    out[1] = out[2] = 0.0f;
    out[3] = (haze_shadow_on_ && shadows_on_ && far_on_ && mode_ != Mode::Wireframe) ? 1.0f : 0.0f;
}

// The clouds' frame (ADR-005): the camera, unjittered, this frame's and
// last; the key light; the sky; the weather.
void Renderer::record_clouds() {
    Clouds::Frame f = {};
    std::memcpy(f.inv_view_proj, inv_rel_nj_, sizeof f.inv_view_proj);   // camera-relative
    std::memcpy(f.prev_view_proj, prev_vp_, sizeof f.prev_view_proj);
    float jump = 0.0f;
    for (int k = 0; k < 3; ++k) {
        f.cam_pos[k] = cur_cam_[k];
        const float dk = cur_cam_[k] - clouds_cam_[k];
        jump += dk * dk;
        clouds_cam_[k] = cur_cam_[k];
        f.key_dir[k] = sky_frame_.key_dir[k];
        f.key_lux_top[k] = sky_frame_.key_is_moon ? sky_frame_.moon_lux_top[k] : sky_frame_.sun_lux_top[k];
        f.sky_mean[k] = sky_frame_.sky_mean[k] * storm_dim();
        f.ground[k] = sky_frame_.ground[k] * storm_dim();
    }
    f.time = cur_time_;
    f.cam_alt_km = sky_frame_.cam_alt_km;
    f.storm = weather_now_.storm;
    f.wind_dir[0] = weather_now_.aloft_dir[0];
    f.wind_dir[1] = weather_now_.aloft_dir[1];
    f.drift[0] = weather_now_.drift[0];
    f.drift[1] = weather_now_.drift[1];
    // A camera that jumped (Tab, a teleport, the first frame) starts over.
    f.history_valid = jump < 400.0f;
    if (strike_.active) {
        for (int k = 0; k < 3; ++k) f.flash[k] = strike_.flash_pt[k];
        f.flash[3] = strike_.candela;
    }
    bind_shader_heaps(cmd_.Get());
    clouds_.record(cmd_.Get(), UINT(frame_), f);
}

void Renderer::record_post(D3D12_CPU_DESCRIPTOR_HANDLE backbuffer) {
    const bool wire = mode_ == Mode::Wireframe;
    // Last time this frame index ran, its stamps were resolved; its fence
    // has been waited for, so they can be read now.
    const UINT q0 = UINT(frame_) * 5;
    if (post_queries_ && post_query_pending_[frame_] && post_query_freq_) {
        UINT64* t = nullptr;
        D3D12_RANGE rr = {q0 * 8, (q0 + 5) * 8};
        if (SUCCEEDED(post_query_rb_->Map(0, &rr, reinterpret_cast<void**>(&t)))) {
            const UINT64* s = t + q0;
            const double k = 1000.0 / double(post_query_freq_);
            auto ema = [](float& v, double x) { v = v == 0.0f ? float(x) : float(0.95 * v + 0.05 * x); };
            ema(post_times_.atmosphere, double(s[1] - s[0]) * k);
            ema(post_times_.mist_inject, double(s[2] - s[1]) * k);
            ema(post_times_.mist_integrate, double(s[3] - s[2]) * k);
            ema(post_times_.post_total, double(s[4] - s[0]) * k);
            D3D12_RANGE nr = {0, 0};
            post_query_rb_->Unmap(0, &nr);
        }
        post_query_pending_[frame_] = false;
    }
    if (post_queries_) cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0 + 0);
    // TAA only reprojects static surfaces by depth; a camera that jumped
    // (Tab, a teleport, the first frame) starts the history over.
    const float jx = cur_cam_[0] - prev_cam_[0], jy = cur_cam_[1] - prev_cam_[1], jz = cur_cam_[2] - prev_cam_[2];
    if (jx * jx + jy * jy + jz * jz > 400.0f) hist_valid_ = false;

    // FSR's masks this frame (ADR-024 phase 4): only when FSR runs.
    fsr_masks_now_ = fsr_active() && fsr_masks_;
    PostConstants pc = {};
    std::memcpy(pc.inv_view_proj, inv_rel_, sizeof pc.inv_view_proj);   // camera-relative
    std::memcpy(pc.view_proj, view_proj_, sizeof pc.view_proj);
    // TAA's reprojection as ONE matrix, this frame's unjittered clip space
    // to last frame's, composed in double. In float, inverting a view-
    // projection whose translation is kilometres from the origin left an
    // error that changed with every frame's jitter: a still camera on the
    // badlands hillside, 4 km out, shook by up to a pixel (--shake). Near
    // the origin it was invisible, which is why it seemed to start late in
    // a run. For a still camera this is the identity, whatever the position.
    {
        double inv[16], m[16];
        if (invert4(vp_nj_d_, inv)) {
            mat_mul(inv, prev_vp_d_, m);
            for (int i = 0; i < 16; ++i) pc.prev_view_proj[i] = float(m[i]);
        }
    }
    for (int k = 0; k < 3; ++k) pc.cam_pos[k] = cur_cam_[k];
    for (int k = 0; k < 3; ++k) {
        pc.sun_dir[k] = sky_frame_.key_dir[k];          // contact shadows march towards the key light
        pc.sky_sun_dir[k] = sky_frame_.sun_dir[k];
        pc.sky_moon_dir[k] = sky_frame_.moon_dir[k];
        pc.sun_disk[k] = sky_frame_.sun_disk[k];
        pc.moon_disk[k] = sky_frame_.moon_disk[k];
    }
    pc.cam_alt_km = sky_frame_.cam_alt_km;
    for (int k = 0; k < 3; ++k) pc.cam_fwd[k] = cur_fwd_[k];
    pc.fog_on = (fog_on_ && !wire) ? 1.0f : 0.0f;
    pc.clouds_on = (clouds_on_ && clouds_.ready() && !wire) ? 1.0f : 0.0f;
    clouds_.shadow_params(pc.cloud_shadow);
    // Puddle reflections (ADR-005 C4): the same rain and ripple clock the
    // terrain shaded the water with.
    {
        float wet_now = 0.0f, puddle_now = 0.0f;
        wetness(wet_now, puddle_now);
        pc.wet[0] = rain_intensity();
        pc.wet[1] = float(std::fmod(double(cur_time_), 1000.0));
        pc.wet[2] = 2.0f * cur_tan_ / float(rh_ ? rh_ : 1);
        pc.wet[3] = puddle_now > 0.0f ? 1.0f : 0.0f;
    }
    pc.storm[0] = storm_dim();
    pc.storm[2] = stars_;   // the stars' brightness (post.hlsl stars)
    pc.storm[1] = near_on_ ? near_.camera_dark() : 0.0f;   // post.hlsl: the haze past 64 m
    height_fog_constants(pc.hfog, !wire);
    pc.fog_near = kFogNear;
    pc.fog_log_ratio = std::log(kFogFar / kFogNear);
    pc.ssgi_radius = ssgi_on_ && !wire ? ssgi_radius_ : 0.0f;
    pc.ssgi_thickness = 0.75f;
    pc.cam_sky = camera_sky_lit();
    pc.near_plane = kNearPlane;
    pc.far_plane = kFarPlane;
    pc.sharpen = taa_on_ && !wire ? 0.5f : 0.0f;
    pc.inv_size[0] = 1.0f / float(rw_);
    pc.inv_size[1] = 1.0f / float(rh_);
    // The window's size, for what follows the upscale (ADR-024 phase 2).
    pc.out_w = width_;
    pc.out_h = height_;
    pc.out_inv[0] = 1.0f / float(width_);
    pc.out_inv[1] = 1.0f / float(height_);
    pc.jitter_ndc[0] = jitter_[0];
    pc.jitter_ndc[1] = jitter_[1];
    pc.width = rw_;
    pc.height = rh_;
    pc.hist_cur = hist_cur_;
    pc.flags = (taa_on_ && !wire ? 1u : 0u) | (ao_on_ && !wire ? 2u : 0u) |
               (contact_on_ && !wire ? 4u : 0u) | (hist_valid_ ? 8u : 0u) | (out_upscaled() ? 64u : 0u) |
               (water_pending_ ? 128u : 0u) | (fsr_masks_now_ ? 256u : 0u);
    pc.frame = static_cast<UINT>(post_frame_);
    pc.ao_radius = 1.2f;
    pc.ao_strength = ao_strength_;
    pc.golden = golden_now();
    pc.contact_len = 0.5f;
    pc.debug = post_debug_;
    // Exposure (ADR-004 L1). The time since the last post pass drives the
    // eye's adaptation; a still adapts instantly instead, so the picture
    // does not depend on how many warm-up frames it took.
    {
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        const unsigned long long t = static_cast<unsigned long long>(now.QuadPart);
        const double dt = last_post_tick_ ? double(t - last_post_tick_) / double(freq.QuadPart) : 0.0;
        last_post_tick_ = t;
        pc.dt = static_cast<float>(dt < 0.0 ? 0.0 : (dt > 0.25 ? 0.25 : dt));
        if (post_dt_override_ >= 0.0f) pc.dt = post_dt_override_;
    }
    // Dark vision (DarkVision in renderer.h).
    // The floor, blended by the eye's open sky (geometry, not light).
    {
        const float open = hfgi_on_ ? hfgi_.camera_open() : 1.0f;
        float unlit = dark_.floor_under + (dark_.floor_open - dark_.floor_under) * open;
        // ENCLOSED BY A BUILDING: hold the daylight back
        // (DarkVision::indoor_stops). Raised only -- `max` -- so this can
        // never make a room MORE sensitive than the terrain's own floor
        // allows, which is what it would do at night where the open sky's
        // exposure is below floor_under.
        const float enc = build_gi_ ? build_cam_enclosure_ : 1.0f;
        if (dark_.indoor_stops > 0.0f && enc < 0.999f) {
            const float indoor = outdoor_ev100() - dark_.indoor_stops;
            unlit += (std::max)(indoor - unlit, 0.0f) * (1.0f - enc);
        }
        // A light in view lowers it (DarkVision::floor_lit): the floors make
        // the unlit dark and must not hold down a lit view.
        pc.ev_floor = unlit + ((std::min)(dark_.floor_lit, unlit) - unlit) * light_presence_;
        pc.cam_open = open;
    }
    pc.adapt[0] = dark_.dark;
    pc.adapt[1] = light_presence_;
    pc.adapt[2] = dark_.light;
    pc.adapt[3] = dark_.lit_key;
    pc.dark[0] = dark_.lift;
    pc.dark[1] = dark_.threshold;
    pc.dark[2] = dark_.on ? 1.0f : 0.0f;
    pc.dark[3] = dark_.brightness;
    // Under the sea (ADR-006 stage 2): the sea's own optics, as water.hlsl
    // has them -- the extinction murkier with the sea's roughness, and the
    // body's in-scatter, deep_colour x the light on level water under the
    // surface (water.hlsl's deep_in), split so the shader can put the
    // clouds' shadow on the sun's part.
    {
        const float rough = Weather::roughness(weather_now_);
        const float turb = 1.0f + water_optics_.storm_turbidity * rough * rough;
        float lt[7][4];
        fill_light(lt);
        const float sy = lt[0][1] > 0.0f ? lt[0][1] : 0.0f;
        const float sun_k = sy * (0.25f + 0.75f * sy) / 3.14159265f;
        for (int k = 0; k < 3; ++k) {
            pc.water[0][k] = water_optics_.extinction[k] * turb;
            pc.water[1][k] = water_optics_.deep_colour[k] * lt[1][k] * sun_k;
            pc.water[2][k] = water_optics_.deep_colour[k] * lt[2][k];
        }
        pc.water[0][3] = cam_under_ ? 1.0f : 0.0f;
        pc.water[1][3] = world_.params().sea_level;
    }
    haze_shade(pc.haze_shade);
    pc.ev_comp = ev_comp_;
    pc.ev100_fixed = ev100_fixed_;
    pc.tonemap = wire ? 0u : tonemap_;
    pc.meter_lo = 0.10f;
    pc.meter_hi = 0.90f;
    pc.expo_flags = (exposure_snap_ ? 1u : 0u) | (strike_.active ? 2u : 0u);
    pc.agx_saturation = agx_saturation_;
    pc.agx_power = agx_power_;
    // Depth of field. Strength 1 puts the horizon's blur at 1% of the
    // screen's height, in half-res pixels; the blur goes as 1 - F/d (dof_coc).
    const bool dof = dof_.on && !wire && dof_.strength > 0.0f;
    {
        const float min_f = (std::max)(dof_.min_focus, 0.5f);
        const float max_f = (std::max)(dof_.max_focus, min_f);
        pc.dof_a[0] = dof ? 1.0f : 0.0f;
        pc.dof_a[1] = dof_.strength * 0.01f * 0.5f * float(height_);
        pc.dof_a[2] = min_f;
        pc.dof_a[3] = max_f;
        pc.dof_b[0] = dof_.focus_time;
        pc.dof_b[1] = dof_ignore_;
        pc.dof_b[2] = (std::max)(dof_.max_blur * 0.5f * float(height_), 1.0f);
        pc.dof_b[3] = dof_.fixed_focus;
    }
    std::memcpy(post_cb_cpu_[frame_], &pc, sizeof pc);

    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = r;
        rb.Transition.StateBefore = a;
        rb.Transition.StateAfter = b;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
    };
    auto uavb = [&](ID3D12Resource* r) {
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        rb.UAV.pResource = r;
        cmd_->ResourceBarrier(1, &rb);
    };
    // The sky-view table and the aerial-perspective volume for this frame.
    record_atmosphere();
    // The transitions first: a timestamp with no barrier in front of it is
    // written while the dispatches before it still run, and the
    // atmosphere's time showed up as 0 with the mist's taking it.
    tr(sky_view_tex_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    tr(ap_tex_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    tr(hs_tex_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    prof_.mark(cmd_.Get(), "atmosphere (sky, aerial)");
    if (post_queries_) cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0 + 1);
    // The mist's froxels (L4), injected and integrated -- or nothing at all.
    if (fog_on_ && !wire) {
        record_fog();
        prof_.mark(cmd_.Get(), "mist (froxels)");
    } else if (post_queries_) {
        cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0 + 2);
        cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0 + 3);
    }
    // The clouds (ADR-005), before the composite that lays them over the sky.
    if (clouds_on_ && clouds_.ready() && !wire) {
        record_clouds();
        prof_.mark(cmd_.Get(), "clouds");
    }
    tr(depth_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, read);
    tr(hdr_direct_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
    tr(hdr_ambient_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
    tr(puddle_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
    // The motion target stays a render target until the sea has drawn into
    // it (record_water); cs_motion turns it into a read below.

    // STRAND HAIR against the finished opaque depth: its layers, then its light
    // (docs/adr-029). It is laid over the scene once the sea is in, below.
    const bool hair = !wire && hair_.any_visible();
    if (hair) {
        const D3D12_RESOURCE_STATES ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        tr(shadow_map_.Get(), ps, read);
        tr(light_atlas_.Get(), ps, read);
        hair_.record_raster(cmd_.Get(), shadow_cb_[frame_]->GetGPUVirtualAddress(), &prof_);
        tr(shadow_map_.Get(), read, ps);
        tr(light_atlas_.Get(), read, ps);
    }

    bind_shader_heaps(cmd_.Get());
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE srvs = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    srvs.ptr += UINT64(3) * inc;
    D3D12_GPU_DESCRIPTOR_HANDLE uavs = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    uavs.ptr += UINT64(12) * inc;
    cmd_->SetComputeRootSignature(post_root_.Get());
    cmd_->SetComputeRootConstantBufferView(0, post_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetComputeRootDescriptorTable(1, srvs);
    cmd_->SetComputeRootDescriptorTable(2, uavs);
    cmd_->SetComputeRootUnorderedAccessView(3, lumhist_->GetGPUVirtualAddress());
    cmd_->SetComputeRootUnorderedAccessView(4, expo_->GetGPUVirtualAddress());
    D3D12_GPU_DESCRIPTOR_HANDLE ssgi_uav = srv_heap_->GetGPUDescriptorHandleForHeapStart();
    ssgi_uav.ptr += UINT64(46) * inc;
    cmd_->SetComputeRootDescriptorTable(5, ssgi_uav);

    // AO at half resolution.
    cmd_->SetPipelineState(ao_pso_.Get());
    cmd_->Dispatch(((rw_ + 1) / 2 + 7) / 8, ((rh_ + 1) / 2 + 7) / 8, 1);
    tr(ao_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
    prof_.mark(cmd_.Get(), "AO");
    // The screen-space bounce (L6), for the NEXT frame's scene to read.
    if (ssgi_on_ && !wire) {
        tr(ssgi_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd_->SetPipelineState(ssgi_pso_.Get());
        cmd_->Dispatch(((rw_ + 1) / 2 + 7) / 8, ((rh_ + 1) / 2 + 7) / 8, 1);
        tr(ssgi_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        ssgi_valid_ = true;
    } else {
        ssgi_valid_ = false;
    }
    // Direct x contact + ambient x AO.
    // With the stars and the moon once the sun is down.
    cmd_->SetPipelineState(sky_frame_.sun_dir[1] < 0.02f ? composite_night_pso_.Get() : composite_pso_.Get());
    cmd_->Dispatch((rw_ + 7) / 8, (rh_ + 7) / 8, 1);
    prof_.mark(cmd_.Get(), "composite (contact shadows, haze, puddles)");
    // The sea and the rain draw onto the scene as a render target.
    // Under the sea neither the rain nor the bolt is seen: they are in the air.
    const bool rain = !cam_under_ && rain_.ready() && (rain_intensity() > 0.001f || drips() > 0.001f);
    const bool bolt = !cam_under_ && lightning_.ready() && strike_.active && strike_.ground &&
                      strike_.channel > 0.001f && !wire;
    const bool trail = !wire && trails_.any();
    // ADR-013 phase 1: only when a ROW asks for the pass. With no
    // translucent kind in the table the pass is never recorded at all, so
    // the shipping world pays nothing for a pool walk nobody can see.
    const bool trans = !wire && particles_on_ && particles_.ready() && particles_.translucent_ready() &&
                       (particles_.any_translucent() || (!cam_under_ && particles_.any_spray()));
    // Hair UNDER the water goes in first, to be seen through it, the rest over the
    // sea -- and with the eye under too, all of it after the water between
    // (cs_underwater), which it lays over itself.
    const bool hair_last = hair && cam_under_ && water_pending_;
    const bool hair_wet = hair && !hair_last && water_pending_ && hair_.any_in_water();
    if (hair_wet) {
        tr(scene_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET);
        record_hair(1);
        tr(scene_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    if (water_pending_) {
        record_water();
        prof_.mark(cmd_.Get(), "sea");
    } else if (rain || bolt || trail || trans || hair) tr(scene_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (hair && !hair_last) {
        record_hair(hair_wet ? 2 : 0);
        prof_.mark(cmd_.Get(), "hair: resolve");
    }
    // FSR's masks (ADR-024 phase 4): the scene after the sea and before what
    // is drawn OVER it -- smoke and dust, rain, the bolt -- so cs_fsr_masks
    // can tell what those changed.
    if (fsr_masks_now_) {
        const D3D12_RESOURCE_STATES st = (water_pending_ || rain || bolt || trail || trans || hair)
                                             ? D3D12_RESOURCE_STATE_RENDER_TARGET
                                             : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        tr(scene_.Get(), st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        tr(fsr_base_.Get(), read, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd_->CopyResource(fsr_base_.Get(), scene_.Get());
        tr(fsr_base_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
        tr(scene_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, st);
    }
    if (trans) record_translucent();
    if (rain) {
        record_rain();
        prof_.mark(cmd_.Get(), "rain");
    }
    if (bolt) {
        record_lightning();
        prof_.mark(cmd_.Get(), "lightning bolt");
    }
    if (trail) {
        record_trails();
        prof_.mark(cmd_.Get(), "arrow streaks");
    }
    if (water_pending_ || rain || bolt || trail || trans || hair) {
        // Back to the post chain's bindings, which TAA and the meter use.
        bind_shader_heaps(cmd_.Get());
        cmd_->SetComputeRootSignature(post_root_.Get());
        cmd_->SetComputeRootConstantBufferView(0, post_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetComputeRootDescriptorTable(1, srvs);
        cmd_->SetComputeRootDescriptorTable(2, uavs);
        cmd_->SetComputeRootUnorderedAccessView(3, lumhist_->GetGPUVirtualAddress());
        cmd_->SetComputeRootUnorderedAccessView(4, expo_->GetGPUVirtualAddress());
        cmd_->SetComputeRootDescriptorTable(5, ssgi_uav);
        if (cam_under_) {
            // The water between the eye and everything it sees, the sea's
            // surface overhead included (its depth is in depth_ now).
            tr(scene_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            prof_.mark(cmd_.Get(), "scene, composite and the sea");
            cmd_->SetPipelineState(underwater_pso_.Get());
            cmd_->Dispatch((rw_ + 7) / 8, (rh_ + 7) / 8, 1);
            prof_.mark(cmd_.Get(), "underwater");
            uavb(scene_.Get());
            if (hair_last) {
                tr(scene_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET);
                record_hair(0);
                prof_.mark(cmd_.Get(), "hair: resolve");
                tr(scene_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
            } else {
                tr(scene_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
            }
        } else {
            tr(scene_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
        }
    } else {
        tr(scene_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
    }
    // The MOTION FIELD (scene_targets.h): what the moving surfaces wrote,
    // and the camera's motion by depth wherever the scene said "static".
    // After the sea, whose depth is in depth_ now. TAA reads it, and so will
    // an upscaler.
    tr(motion_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
    tr(reactive_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, read);
    cmd_->SetPipelineState(motion_pso_.Get());
    cmd_->Dispatch((rw_ + 7) / 8, (rh_ + 7) / 8, 1);
    uavb(motion_full_.Get());
    tr(motion_full_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
    prof_.mark(cmd_.Get(), "motion");
    if (fsr_masks_now_) {
        // FSR's reactive and transparency masks (ADR-024 phase 4).
        cmd_->SetPipelineState(fsr_masks_pso_.Get());
        cmd_->Dispatch((rw_ + 7) / 8, (rh_ + 7) / 8, 1);
        uavb(fsr_react_.Get());
        uavb(fsr_tc_.Get());
        tr(fsr_react_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        tr(fsr_tc_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        prof_.mark(cmd_.Get(), "FSR masks");
    }

    ID3D12Resource* cur = history_[hist_cur_].Get();
    last_fsr_ = fsr_active();
    last_upscaler_ = upscaler_name();
    if (fsr_active()) {
        // AMD FSR (ADR-024 phase 3) IN PLACE OF TAA AND THE RESAMPLE: the
        // composited scene, its depth and the motion field at the render
        // size, into the upscaled image at the window's. FSR keeps its own
        // history. Ours is still wanted -- the puddles reflect LAST frame's
        // lit picture (cs_composite) -- so the scene is copied into it,
        // unresolved: a reflection is soft anyway.
        tr(scene_.Get(), read, D3D12_RESOURCE_STATE_COPY_SOURCE);
        tr(cur, read, D3D12_RESOURCE_STATE_COPY_DEST);
        cmd_->CopyResource(cur, scene_.Get());
        tr(cur, D3D12_RESOURCE_STATE_COPY_DEST, read);
        tr(scene_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, read);
        Fsr::Inputs fi;
        fi.cmd = cmd_.Get();
        fi.colour = scene_.Get();
        fi.depth = depth_.Get();
        fi.motion = motion_full_.Get();
        fi.output = upscaled_.Get();
        fi.reactive = fsr_masks_now_ ? fsr_react_.Get() : nullptr;
        fi.composition = fsr_masks_now_ ? fsr_tc_.Get() : nullptr;
        fi.render_w = rw_;
        fi.render_h = rh_;
        fi.display_w = width_;
        fi.display_h = height_;
        fi.jitter_x = fsr_jitter_[0];
        fi.jitter_y = fsr_jitter_[1];
        fi.dt_ms = (std::max)(pc.dt, 1e-4f) * 1000.0f;
        fi.near_m = kNearPlane;
        fi.far_m = kFarPlane;
        fi.fov_y = 2.0f * std::atan(cur_tan_);
        fi.reset = !hist_valid_;
        if (!fsr_.dispatch(fi)) fsr_failed_ = true;
        // The FFX backend binds its own descriptor heaps and root
        // signature: put the post chain's back.
        bind_shader_heaps(cmd_.Get());
        cmd_->SetComputeRootSignature(post_root_.Get());
        cmd_->SetComputeRootConstantBufferView(0, post_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetComputeRootDescriptorTable(1, srvs);
        cmd_->SetComputeRootDescriptorTable(2, uavs);
        cmd_->SetComputeRootUnorderedAccessView(3, lumhist_->GetGPUVirtualAddress());
        cmd_->SetComputeRootUnorderedAccessView(4, expo_->GetGPUVirtualAddress());
        cmd_->SetComputeRootDescriptorTable(5, ssgi_uav);
        uavb(upscaled_.Get());
        tr(upscaled_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        prof_.mark(cmd_.Get(), "FSR");
    } else {
    // TAA into this frame's history.
    tr(cur, read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    cmd_->SetPipelineState(taa_pso_.Get());
    cmd_->Dispatch((rw_ + 7) / 8, (rh_ + 7) / 8, 1);
    uavb(cur);
    tr(cur, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
    prof_.mark(cmd_.Get(), "TAA");
    }

    // THE UPSCALE (ADR-024 phase 2): what TAA resolved at the render size,
    // to the window's, for the meter, depth of field and the tonemap. At a
    // render scale of 1 there is nothing to do and they read TAA's history
    // as they always did. With FSR on, FSR did this (above).
    if (upscaling() && !fsr_active()) {
        cmd_->SetPipelineState(upscale_pso_.Get());
        cmd_->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
        uavb(upscaled_.Get());
        tr(upscaled_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        prof_.mark(cmd_.Get(), "upscale");
    }

    // Meter what TAA produced, then choose this frame's exposure from it.
    cmd_->SetPipelineState(hist_clear_pso_.Get());
    cmd_->Dispatch(1, 1, 1);
    uavb(lumhist_.Get());
    cmd_->SetPipelineState(hist_pso_.Get());
    cmd_->Dispatch(((width_ + 1) / 2 + 15) / 16, ((height_ + 1) / 2 + 15) / 16, 1);
    uavb(lumhist_.Get());
    cmd_->SetPipelineState(expo_pso_.Get());
    cmd_->Dispatch(1, 1, 1);
    uavb(expo_.Get());
    prof_.mark(cmd_.Get(), "exposure");
    // Depth of field, after the meter (the prefilter weights by the exposed
    // luminance): the focus, then the half-res prefilter and gather, which
    // ps_final lays over the sharp image.
    if (dof) {
        cmd_->SetPipelineState(dof_focus_pso_.Get());
        cmd_->Dispatch(1, 1, 1);
        uavb(expo_.Get());
        const UINT hgx = ((width_ + 1) / 2 + 7) / 8, hgy = ((height_ + 1) / 2 + 7) / 8;
        cmd_->SetPipelineState(dof_prefilter_pso_.Get());
        cmd_->Dispatch(hgx, hgy, 1);
        tr(dof_half_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        cmd_->SetPipelineState(dof_bokeh_pso_.Get());
        cmd_->Dispatch(hgx, hgy, 1);
        tr(dof_blur_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, read);
        prof_.mark(cmd_.Get(), "depth of field");
    }
    // This frame's exposure state into its readback slot (live_exposure).
    if (expo_live_rb_[frame_]) {
        D3D12_RESOURCE_BARRIER eb = {};
        eb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        eb.Transition.pResource = expo_.Get();
        eb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        eb.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        eb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cmd_->ResourceBarrier(1, &eb);
        cmd_->CopyBufferRegion(expo_live_rb_[frame_].Get(), 0, expo_.Get(), 0, 64);
        eb.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        eb.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        cmd_->ResourceBarrier(1, &eb);
    }

    // Sharpen and tonemap into the back buffer.
    D3D12_VIEWPORT vp = {};
    vp.Width = float(width_);
    vp.Height = float(height_);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sc = {0, 0, LONG(width_), LONG(height_)};
    cmd_->RSSetViewports(1, &vp);
    cmd_->RSSetScissorRects(1, &sc);
    cmd_->OMSetRenderTargets(1, &backbuffer, FALSE, nullptr);
    cmd_->SetGraphicsRootSignature(post_root_.Get());
    cmd_->SetGraphicsRootConstantBufferView(0, post_cb_[frame_]->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootDescriptorTable(1, srvs);
    cmd_->SetGraphicsRootDescriptorTable(2, uavs);
    cmd_->SetGraphicsRootUnorderedAccessView(3, lumhist_->GetGPUVirtualAddress());
    cmd_->SetGraphicsRootUnorderedAccessView(4, expo_->GetGPUVirtualAddress());
    cmd_->SetPipelineState(final_pso_.Get());
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd_->DrawInstanced(3, 1, 0, 0);

    // Back to where the next frame starts.
    if (dof) {
        tr(dof_half_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        tr(dof_blur_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    tr(sky_view_tex_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    tr(ap_tex_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    tr(hs_tex_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    tr(ao_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    tr(scene_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    tr(depth_.Get(), read, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    tr(hdr_direct_.Get(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(hdr_ambient_.Get(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(puddle_.Get(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(motion_.Get(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(reactive_.Get(), read, D3D12_RESOURCE_STATE_RENDER_TARGET);
    tr(motion_full_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (fsr_masks_now_) {
        tr(fsr_react_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        tr(fsr_tc_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    if (out_upscaled()) tr(upscaled_.Get(), read, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    motion_prev_valid_ = true;
    motion_prev_time_ = cur_time_;
    hair_.frame_done();

    hist_valid_ = taa_on_ && !wire;
    hist_cur_ ^= 1u;
    std::memcpy(prev_vp_, view_proj_nj_, sizeof prev_vp_);
    std::memcpy(prev_vp_d_, vp_nj_d_, sizeof prev_vp_d_);
    for (int k = 0; k < 3; ++k) prev_cam_[k] = cur_cam_[k];
    prev_jitter_[0] = jitter_[0];
    prev_jitter_[1] = jitter_[1];
    if (post_queries_) {
        cmd_->EndQuery(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0 + 4);
        cmd_->ResolveQueryData(post_queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, q0, 5, post_query_rb_.Get(), UINT64(q0) * 8);
        post_query_pending_[frame_] = true;
    }
    prof_.mark(cmd_.Get(), "exposure, sharpen, tonemap");
    // In render() the frame closes after the UI is drawn over it; a still's
    // warm-up frames (step_offscreen, capture) close it here.
    if (!rendering_) prof_.end_frame(cmd_.Get());
    ++post_frame_;
}

void Renderer::set_live_profile(bool on) {
    if (on == live_on_) return;
    live_on_ = on;
    live_gpu_ = LiveGpu();
    live_window_ = 0.0;
    live_detail_ = false;
    prof_.set_enabled(on);
    prof_.set_detail(false);
    prof_.reset(2);   // frames already in flight were recorded without marks
}

void Renderer::live_profile_tick(double wall_dt) {
    if (!live_on_) return;
    live_window_ += wall_dt;
    if (live_window_ < 0.5 || prof_.frames() == 0) return;
    const double n = double(prof_.frames());
    if (!live_detail_) {
        live_gpu_.frame_ms = prof_.total_ms() / n;
    } else {
        live_gpu_.passes.clear();
        const std::vector<std::pair<std::string, GpuProfiler::Segment> > segs = prof_.ordered_segments();
        for (size_t i = 0; i < segs.size(); ++i)
            live_gpu_.passes.push_back(std::make_pair(segs[i].first,
                                                      std::make_pair(segs[i].second.ms / n, segs[i].second.ms_max)));
        live_gpu_.serial_ms = prof_.total_ms() / n;
        live_gpu_.valid = true;
    }
    // The other kind of window next.
    live_detail_ = !live_detail_;
    prof_.set_detail(live_detail_);
    prof_.reset(2);
    live_window_ = 0.0;
}

void Renderer::update_weather(double t) {
    weather_now_ = weather_.at(t);
    // A frame after the weather has moved on: no strike until record_scene
    // asks for this frame's.
    strike_ = Strike();
    sea_ = weather_.sea(weather_now_);
    // The swash (water_wave.h): how far up the beach the uprush runs. Stockdon
    // et al.'s fit for gentle (dissipative) beaches, 0.043 sqrt(H L) over the
    // sea's significant height and a ~100 m wave: 0.25 m at Hs 0.3, 0.75 at 3.
    // 0.7 Hs, a steep beach's run-up, put a 2 m sheet up a meadow coast in a
    // storm. Never less than a 12 cm lap nor more than 1.2 m.
    for (int k = 0; k < WW_SWASH_TRAINS; ++k) swash_.amp[k] = sea_.amp[k];
    {
        const float r = 0.043f * std::sqrt(ww_significant_height(sea_) * 100.0f);
        swash_.runup = r < 0.12f ? 0.12f : (r > 1.2f ? 1.2f : r);
    }
    weather_t_ = t;
    const float wv[4] = {weather_now_.wind_dir[0], weather_now_.wind_dir[1],
                         weather_now_.wind_speed, weather_now_.gust};
    // What the wind was LAST frame, for the sway's motion vectors (trees.hlsl,
    // foliage.hlsl): this runs once a frame, so what is in the settings now
    // is last frame's.
    for (int k = 0; k < 4; ++k) {
        tree_settings_.prev_wind_v[k] = tree_settings_.wind_v[k];
        foliage_settings_.prev_wind_v[k] = foliage_settings_.wind_v[k];
    }
    for (int k = 0; k < 2; ++k) {
        tree_settings_.prev_wind_drift[k] = tree_settings_.wind_drift[k];
        foliage_settings_.prev_wind_drift[k] = foliage_settings_.wind_drift[k];
    }
    for (int k = 0; k < 4; ++k) {
        tree_settings_.wind_v[k] = wv[k];
        foliage_settings_.wind_v[k] = wv[k];
    }
    for (int k = 0; k < 2; ++k) {
        tree_settings_.wind_drift[k] = weather_now_.drift[k];
        foliage_settings_.wind_drift[k] = weather_now_.drift[k];
    }
}

void Renderer::record_scene(const ViewConstants& view, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    prof_.begin_frame(cmd_.Get(), UINT(frame_));
    // This frame's sun, moon and sky (ADR-004 L2), before anything uses them.
    update_sky(view.cam_pos[1]);
    // How much the sun and sky changed since last frame, for the GI's
    // histories (NearField::set_light_change): a time skip, the clock run
    // fast, the key light passing from sun to moon. Lightning is not in it.
    {
        const SkyFrame& sf = sky_frame_;
        const float key = 0.2126f * sf.key_lux[0] + 0.7152f * sf.key_lux[1] + 0.0722f * sf.key_lux[2];
        const float sky = 0.2126f * sf.sky_mean[0] + 0.7152f * sf.sky_mean[1] + 0.0722f * sf.sky_mean[2];
        float c = 0.0f;
        if (have_prev_light_) {
            const float dot = sf.key_dir[0] * prev_key_dir_[0] + sf.key_dir[1] * prev_key_dir_[1] +
                              sf.key_dir[2] * prev_key_dir_[2];
            c = std::fabs(std::log((key + 0.01f) / (prev_key_ + 0.01f))) +
                std::fabs(std::log((sky + 1e-4f) / (prev_sky_ + 1e-4f))) +
                std::acos((std::max)(-1.0f, (std::min)(1.0f, dot))) / 0.05f;
        }
        // BIOMES_NF_NORELIGHT: A/B, as before it (no reset on a jump).
        static const bool no_relight = std::getenv("BIOMES_NF_NORELIGHT") != nullptr;
        if (no_relight) c = 0.0f;
        have_prev_light_ = true;
        prev_key_ = key;
        prev_sky_ = sky;
        for (int k = 0; k < 3; ++k) prev_key_dir_[k] = sf.key_dir[k];
        light_change_ = c;
        near_.set_light_change(c);
        if (NearField::is_reset(c) && !exposure_snap_) hfgi_.reset_bounce();
    }
    for (int k = 0; k < 3; ++k) tree_settings_.sun_dir[k] = sky_frame_.key_dir[k];
    // This frame's wind and sea, from the frame's own clock.
    update_weather(view.time);
    // Lightning (ADR-005 C5): this frame's strike, from the clock and the
    // storm. Needs the clouds -- it is their light.
    // A SUMMONED strike (Renderer::summon_strike) needs no clouds: it is the
    // game's, not the weather's.
    if (lightning_on_ && mode_ != Mode::Wireframe && !flash_suppress_ &&
        ((clouds_on_ && clouds_.ready()) || lightning_.summoned_active(view.time))) {
        lightning_.set_view_basis(view.cam_fwd, view.cam_right);
        strike_ = lightning_.at(view.time, view.cam_pos, clouds_.settings().base_alt,
                                [this](double t) { return weather_.storm_at(t); },
                                [this](float x, float z) { return world_.height(x, z); });
        if (strike_.active) {
            ++flash_frames_;
            if (strike_.id != last_strike_id_) {
                last_strike_id_ = strike_.id;
                ++strikes_seen_;
                if (strike_.ground) ++ground_strikes_seen_;
            }
        }
    }
    // The ripples follow the same wind and clock.
    {
        const float dt = ocean_t_ < 0.0f ? 0.0f : view.time - ocean_t_;
        ocean_t_ = view.time;
        ocean_.update(view.time, dt, weather_now_.sea_wind, weather_now_.wind_dir, sea_);
    }
    // ... and the wakes (ADR-026 phase 1): the window follows the camera, and
    // what the game says is pressing on the water this frame presses on it.
    {
        const float dt = wakes_t_ < 0.0f ? 0.0f : view.time - wakes_t_;
        wakes_t_ = view.time;
        wakes_.update(view.cam_pos[0], view.cam_pos[2], dt, world_.params().sea_level, wake_sources_);
        // The fine window round the PLAYER (phase 3): the third-person camera
        // is metres behind them, and their own ripples are what it is for.
        const float fx = wake_focus_set_ ? wake_focus_[0] : view.cam_pos[0];
        const float fz = wake_focus_set_ ? wake_focus_[1] : view.cam_pos[2];
        wakes_fine_.update(fx, fz, dt, world_.params().sea_level, wake_sources_);
        far_wakes_.update(dt, wake_sources_, wakes_.tuning().far_age_s);
        float cover[3] = {0.0f, 0.0f, 0.0f};
        if (wakes_.live()) {
            float c[2];
            wakes_.centre(c);
            cover[0] = c[0];
            cover[1] = c[1];
            cover[2] = 1.0f / wakes_.extent();
        }
        far_wakes_.prepare(far_wake_params(), view.cam_pos[0], view.cam_pos[2], cover,
                           far_wakes_on_ && wakes_.tuning().on);
        wake_sources_.clear();
        wake_focus_set_ = false;
    }
    // Layer C's density, evaluated AT THE CAMERA (ADR-008 decision 5).
    // This is the whole of an ambient field's bookkeeping: how many motes
    // of each kind there are here, now. No spawn decision is ever made and
    // nothing is kept, so a field the camera has walked out of costs its
    // row in a table and no instances at all.
    if (ambient_on_ && ambient_.ready() && ambient_.any() && mode_ != Mode::Wireframe) {
        AmbientField::Frame af;
        af.index = UINT(frame_);
        af.time = float(weather_t_);
        for (int i = 0; i < 3; ++i) af.cam[i] = view.cam_pos[i];
        // Radians a pixel: what the sub-pixel rule needs to know to stop a
        // mote being drawn thinner than it can be seen.
        af.pixel_angle = rh_ > 0 ? 2.0f * view.tan_half_fov / float(rh_) : 0.001f;
        af.wind_dir[0] = weather_now_.wind_dir[0];
        af.wind_dir[1] = weather_now_.wind_dir[1];
        af.wind_speed = weather_now_.wind_speed;
        af.gust = weather_now_.gust;
        af.drift[0] = weather_now_.drift[0];
        af.drift[1] = weather_now_.drift[1];
        af.hour = time_hours_;
        af.rain = rain_intensity();
        // The blend at the camera's own column, the same weights layer 4
        // mixes heights with -- so a field fades across a biome boundary
        // exactly as the ground under it does.
        ambient_weight_.assign(world_.table().size(), 0.0f);
        int bi[4];
        float bw[4];
        const int n = worldgen::biome_mix(world_.world(), world_.params(),
                                          view.cam_pos[0], view.cam_pos[2], bi, bw);
        for (int i = 0; i < n; ++i)
            if (bi[i] >= 0 && size_t(bi[i]) < ambient_weight_.size()) ambient_weight_[size_t(bi[i])] += bw[i];
        ambient_.update(af, ambient_weight_);
    }
    // The canopy map (ADR-004 L6): before anything lit reads it.
    canopy_built_ = false;
    if (canopy_.ready() && canopy_on_) {
        canopy_.record(cmd_.Get(), UINT(frame_), view.cam_pos, trees_.instance_list(), tree_list_version_, canopy_origin_);
        canopy_built_ = true;
    }
    prof_.mark(cmd_.Get(), "ocean detail + canopy map");
    // THE BUILDING'S SURFACE CACHE (docs/adr-012 phase 0), before anything
    // that samples it. It does nothing on a frame where the fill has not
    // changed, which is every frame but the first -- phase 1 is where this
    // pass starts costing something.
    if (build_lm_.ready() && structures_) {
        bind_shader_heaps(cmd_.Get());
        // THE STATIC LIGHTS WHOSE BOUNCE THE CACHE CARRIES. A light is in
        // only if it asks (`bounce`, off for anything decorative) and
        // only if it STANDS STILL -- the cache is keyed on geometry, so
        // a carried torch would dirty every piece in reach every frame.
        // The carried torch is never in the list at all; it is drawn
        // from `torch_on_`, which is the clearest statement of the rule.
        {
            static std::vector<float> lb;
            lb.clear();
            for (size_t i = 0; i < lights_.size() && lb.size() < 8 * 32; ++i) {
                const LocalLight& l = lights_[i];
                if (!l.bounce || l.lumens <= 0.0f || l.range <= 0.0f) continue;
                // Candela per channel, the way the light list itself
                // carries it: lumens over 4 pi, times a hue of
                // luminance 1.
                const float cd = l.lumens * (1.0f / 12.566371f);
                lb.push_back(l.pos[0]); lb.push_back(l.pos[1]); lb.push_back(l.pos[2]);
                lb.push_back(l.range);
                lb.push_back(l.color[0] * cd);
                lb.push_back(l.color[1] * cd);
                lb.push_back(l.color[2] * cd);
                lb.push_back(0.0f);
            }
            build_lm_.set_lights(lb.data(), UINT(lb.size() / 8));
        }
        build_lm_.sync(*structures_);
        build_lm_.record(cmd_.Get(), *structures_);
        prof_.mark(cmd_.Get(), "build lightmap");
    }
    // The rocks' lists for this frame: the sun's list is drawn by the light
    // faces, the heightfield's top-down pass and the cascades, all below.
    if (rocks_on_ && rocks_.ready() && mode_ != Mode::Wireframe) {
        float rvp[16];
        build_view_proj(view, rvp);
        rocks_.prepare(UINT(frame_), rock_field_.rocks(), view.cam_pos, rvp);
    }
    if (mushrooms_on_ && mushrooms_.ready() && mode_ != Mode::Wireframe) {
        float mvp[16];
        build_view_proj(view, mvp);
        mushrooms_.prepare(UINT(frame_), view.cam_pos, mvp);
    }
    if (forage_on_ && forage_.ready() && mode_ != Mode::Wireframe) {
        float fvp[16];
        build_view_proj(view, fvp);
        {
            const float wv[4] = {weather_now_.wind_dir[0], weather_now_.wind_dir[1],
                                 weather_now_.wind_speed, weather_now_.gust};
            forage_.set_wind(wv, weather_now_.drift, float(cur_time_));
        }
        forage_.prepare(UINT(frame_), view.cam_pos, fvp, game_time_);
    }
    if (undergrowth_drawn()) {
        UndergrowthFrameInputs ui = {};
        build_view_proj(view, ui.view_proj);
        for (int k = 0; k < 3; ++k) ui.cam_pos[k] = view.cam_pos[k];
        ui.time = view.time;
        ui.prev_time = motion_prev_valid_ ? motion_prev_time_ : view.time;
        for (int k = 0; k < 4; ++k) {
            ui.wind_v[k] = foliage_settings_.wind_v[k];
            ui.prev_wind_v[k] = foliage_settings_.prev_wind_v[k];
        }
        for (int k = 0; k < 2; ++k) {
            ui.wind_drift[k] = foliage_settings_.wind_drift[k];
            ui.prev_wind_drift[k] = foliage_settings_.prev_wind_drift[k];
        }
        ui.trample_m = foliage_settings_.trample_m;
        ui.far_plane = kFarPlane;
        ui.range = foliage_settings_.range();
        ui.shadow_near = cascade_split0_;
        ui.shadow_cb = shadow_cb_[frame_]->GetGPUVirtualAddress();
        ui.heap = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        undergrowth_.prepare(UINT(frame_), ui);
    }
    if (drops_on_ && drops_.ready() && mode_ != Mode::Wireframe) {
        float dvp[16];
        build_view_proj(view, dvp);
        drops_.prepare(UINT(frame_), view.cam_pos, dvp);
    }
    if (build_on_ && builds_.ready() && structures_ && mode_ != Mode::Wireframe) {
        float bvp[16];
        build_view_proj(view, bvp);
        // The allocation is done above, with the trace that reads it: a
        // piece placed this frame has to be drawn with its own tile and
        // not with the one the piece before it had.
        builds_.prepare(UINT(frame_), *structures_, view.cam_pos, bvp,
                        have_ghost_ ? &ghost_copy_ : nullptr,
                        build_lm_on_ ? &build_lm_ : nullptr);
    }
    // The strand hair moves with the pose it was just given, before anything
    // draws a shadow; and says which bodies are drawn without their sculpted hair.
    prepare_hair(view);
    // The character's pose for this frame, before the cascades draw it.
    character_.prepare(UINT(frame_));
    // Local lights (ADR-004 L3): their list, their clusters and their shadow
    // faces, before anything is shaded with them.
    record_lights(view);
    prof_.mark(cmd_.Get(), "local lights");
    // The sun's view first: the shadow map has to be finished before anything
    // that samples it is drawn.
    // The far terrain shadow: when due, the terrain from above, depth only,
    // then marched towards the key light. Before the shadow constants.
    if (far_on_ && far_.ready() && shadows_on_ && mode_ != Mode::Wireframe) {
        float fvp[16];
        if (far_.begin(view.cam_pos, sky_frame_.key_dir, post_frame_, fvp)) record_far(fvp);
    }
    // The heightfield GI (L6): when due, the terrain from above, then lit and
    // gathered. Before the shadow constants, which carry the map's corner.
    if (hfgi_on_ && hfgi_.ready() && mode_ != Mode::Wireframe) {
        float vp[16];
        if (hfgi_.begin(view.cam_pos, sky_frame_.hours, post_frame_, vp)) record_hfgi(vp);
    }
    prof_.mark(cmd_.Get(), "far shadow + heightfield GI");
    // The near field plans here: its readiness goes into the shadow constants.
    // A still (exposure_snap_) settles it whole.
    const bool near_live = near_on_ && hfgi_on_ && hfgi_.ready() && mode_ != Mode::Wireframe;
    // BIOMES_NF_PLAY=<fps>: a still settles it once, then runs play's
    // schedule as if at that frame rate -- what --gpu-profile and --shake
    // must see to measure what the near field costs and how it moves in play
    // (settled, every probe is traced every frame).
    static const char* nf_play_env = std::getenv("BIOMES_NF_PLAY");
    static const float nf_play_fps = nf_play_env ? float(std::atof(nf_play_env)) : 0.0f;
    if (near_live) {
        const bool play = nf_play_env && near_.ready();
        const float dt = play && nf_play_fps > 1.0f ? 1.0f / nf_play_fps : post_dt_override_;
        near_.plan(view.cam_pos, &edits_, exposure_snap_ && !play, dt);
    }
    record_shadows(view);
    prof_.mark(cmd_.Get(), "shadows (rest)");
    // What the building leaves each body, now that record_shadows has
    // gathered this frame's boxes round the camera.
    light_bodies(view);
    // The near field (after the shadow constants, which carry the heightfield's
    // corner, and before anything lit, or the camera's sky share, reads it).
    if (near_live) {
        // A ray's hit is lit by the sun's cascades and the light atlas, which
        // the scene reads from pixel shaders: readable by compute too, for it.
        float cloud[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (clouds_on_ && clouds_.ready() && clouds_.shadow_ready()) clouds_.shadow_params(cloud);
        const D3D12_RESOURCE_STATES ps = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const D3D12_RESOURCE_STATES nps = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto tr = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
            D3D12_RESOURCE_BARRIER br = {};
            br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            br.Transition.pResource = r;
            br.Transition.StateBefore = a;
            br.Transition.StateAfter = b;
            br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd_->ResourceBarrier(1, &br);
        };
        tr(shadow_map_.Get(), ps, ps | nps);
        tr(light_atlas_.Get(), ps, ps | nps);
        near_.record(cmd_.Get(), UINT(frame_), world_, shadow_cb_[frame_]->GetGPUVirtualAddress(), cloud, &prof_);
        // Particles simulate against the near field's own volumes, so they
        // go straight after it: the occupancy and the top surface are at
        // NearField::kSrvOcc and kSrvTop, which are adjacent, so the two
        // make the table the pass wants with no heap of its own.
        if (particles_on_ && particles_.ready()) {
            Particles::Frame pf;
            // A real frame step from view.time, as the ocean takes its
            // own just above; the override is what the headless adaptation
            // and dig tests drive the clock with.
            float pdt = particles_t_ < 0.0f ? 0.0f : view.time - particles_t_;
            particles_t_ = view.time;
            if (post_dt_override_ >= 0.0f) pdt = post_dt_override_;
            pf.dt = pdt < 0.0f ? 0.0f : (pdt > 0.1f ? 0.1f : pdt);
            pf.time = float(weather_t_);
            pf.wind_dir[0] = weather_now_.wind_dir[0];
            pf.wind_dir[1] = weather_now_.wind_dir[1];
            pf.drift[0] = weather_now_.drift[0];
            pf.drift[1] = weather_now_.drift[1];
            pf.wind_speed = weather_now_.wind_speed;
            pf.gust = weather_now_.gust;
            pf.nf_dims[0] = NearField::kNx;
            pf.nf_dims[1] = NearField::kNy;
            pf.nf_dims[2] = NearField::kNz;
            pf.bound = near_.have_origin() ? 1 : 0;
            pf.sea_level = world_.params().sea_level;
            // BIOMES_NO_PARTICLE_SEA=1: particles fall through the sea, as
            // before ADR-026 phase 2 (the A/B --float-test's check bites on).
            static const bool no_sea = std::getenv("BIOMES_NO_PARTICLE_SEA") != nullptr;
            pf.sea_on = water_ && !no_sea;
            if (pf.bound) {
                pf.nf_origin[0] = near_.origin()[0];
                pf.nf_origin[1] = near_.origin()[1];
                pf.nf_origin[2] = near_.origin()[2];
            }
            D3D12_GPU_DESCRIPTOR_HANDLE pw = srv_heap_->GetGPUDescriptorHandleForHeapStart();
            pw.ptr += UINT64(NearField::kSrvOcc) *
                      device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            pf.index = UINT(frame_);
            particles_.record(cmd_.Get(), pf, pw);
            if (particle_readback_) particles_.record_readback(cmd_.Get());
            // The ballistic layer's OWN mark. A mark measures everything
            // since the last one, so without this the particles' time was
            // inside the near field's -- and a pass added after them with
            // no mark in front of it measured both, which is how three A/B
            // runs of a new layer came back identical to the millisecond.
            prof_.mark(cmd_.Get(), "particles sim");
        }
        tr(shadow_map_.Get(), ps | nps, ps);
        tr(light_atlas_.Get(), ps | nps, ps);
    }
    prof_.mark(cmd_.Get(), "near field");
    // The heightfield's sky share at the eye, for the haze and the mist.
    if (hfgi_on_ && mode_ != Mode::Wireframe)
        hfgi_.record_camera(cmd_.Get(), UINT(frame_), shadow_cb_[frame_]->GetGPUVirtualAddress());
    prof_.mark(cmd_.Get(), "heightfield GI at the eye");

    D3D12_VIEWPORT vp = {};
    vp.Width = static_cast<float>(rw_);    // the RENDER size (ADR-024 phase 2)
    vp.Height = static_cast<float>(rh_);
    vp.MaxDepth = 1.0f;
    D3D12_RECT scissor = {0, 0, static_cast<LONG>(rw_), static_cast<LONG>(rh_)};
    cmd_->RSSetViewports(1, &vp);
    cmd_->RSSetScissorRects(1, &scissor);

    // The scene goes into the two HDR targets; the back buffer only receives
    // the post chain's result (record_post).
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap_->GetCPUDescriptorHandleForHeapStart();
    // ...and the puddle mask (ADR-005 C4), which every scene shader writes:
    // zero unless it is the terrain's standing water, so whatever is drawn
    // over a puddle takes its reflection away.
    // ...and the MOTION target (scene_targets.h), which a moving surface
    // writes its own screen motion into and everything else marks static.
    D3D12_CPU_DESCRIPTOR_HANDLE hdr[scene_targets::kCount];
    const UINT rtv_inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    hdr[0] = post_rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    hdr[1] = hdr[0];
    hdr[1].ptr += rtv_inc;
    hdr[2] = hdr[0];
    hdr[2].ptr += SIZE_T(3) * rtv_inc;
    hdr[3] = hdr[0];
    hdr[3].ptr += SIZE_T(4) * rtv_inc;
    hdr[4] = hdr[0];
    hdr[4].ptr += SIZE_T(5) * rtv_inc;   // reactive (ADR-024 phase 4)
    cmd_->OMSetRenderTargets(scene_targets::kCount, hdr, FALSE, &dsv);
    cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    MeshConstants mc = {};
    build_view_proj(view, mc.view_proj);
    build_view_proj(view, vp_nj_d_);
    // TAA's sub-pixel jitter: Halton (2, 3) over 8 frames, as an NDC offset
    // added to clip x and y in proportion to w. The unjittered matrix is what
    // the next frame reprojects with.
    std::memcpy(view_proj_nj_, mc.view_proj, sizeof view_proj_nj_);
    jitter_[0] = jitter_[1] = 0.0f;
    if (fsr_active()) {
        // FSR's own sequence (ADR-024 phase 3): its phase count follows the
        // ratio, so an upscaled frame is covered the way it expects. It
        // gives render pixels; NDC is twice that over the size, y flipped.
        fsr_.jitter(post_frame_, rw_, width_, fsr_jitter_[0], fsr_jitter_[1]);
        jitter_[0] = 2.0f * fsr_jitter_[0] / float(rw_);
        jitter_[1] = -2.0f * fsr_jitter_[1] / float(rh_);
        for (int r = 0; r < 4; ++r) {
            mc.view_proj[r * 4 + 0] += jitter_[0] * mc.view_proj[r * 4 + 3];
            mc.view_proj[r * 4 + 1] += jitter_[1] * mc.view_proj[r * 4 + 3];
        }
    } else if (taa_on_ && mode_ != Mode::Wireframe) {
        const int ji = int(post_frame_ % 8) + 1;
        jitter_[0] = (halton(ji, 2) - 0.5f) * 2.0f / float(rw_);
        jitter_[1] = (halton(ji, 3) - 0.5f) * 2.0f / float(rh_);
        for (int r = 0; r < 4; ++r) {
            mc.view_proj[r * 4 + 0] += jitter_[0] * mc.view_proj[r * 4 + 3];
            mc.view_proj[r * 4 + 1] += jitter_[1] * mc.view_proj[r * 4 + 3];
        }
    }
    std::memcpy(view_proj_, mc.view_proj, sizeof view_proj_);
    // The camera-relative inverses (renderer.h's inv_rel_): the same view and
    // lens with the camera at the origin, jittered the same way, inverted in
    // double. No translation in it means nothing kilometres long to lose
    // precision against.
    {
        ViewConstants vr = view;
        vr.cam_pos[0] = vr.cam_pos[1] = vr.cam_pos[2] = 0.0f;
        double rel[16], inv[16];
        build_view_proj(vr, rel);
        if (invert4(rel, inv))
            for (int i = 0; i < 16; ++i) inv_rel_nj_[i] = float(inv[i]);
        for (int r = 0; r < 4; ++r) {
            rel[r * 4 + 0] += double(jitter_[0]) * rel[r * 4 + 3];
            rel[r * 4 + 1] += double(jitter_[1]) * rel[r * 4 + 3];
        }
        for (int i = 0; i < 16; ++i) vp_rel_[i] = float(rel[i]);
        if (invert4(rel, inv))
            for (int i = 0; i < 16; ++i) inv_rel_[i] = float(inv[i]);
    }
    hair_.set_view(vp_rel_);
    for (int k = 0; k < 3; ++k) {
        cur_cam_[k] = view.cam_pos[k];
        cur_fwd_[k] = view.cam_fwd[k];
        cur_right_[k] = view.cam_right[k];
        cur_up_[k] = view.cam_up[k];
    }
    cur_tan_ = view.tan_half_fov;
    cur_aspect_ = view.aspect;
    cur_time_ = view.time;
    mc.cam_pos[0] = view.cam_pos[0];
    mc.cam_pos[1] = view.cam_pos[1];
    mc.cam_pos[2] = view.cam_pos[2];
    mc.far_plane = kFarPlane;

    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = mesher_.indices()->GetGPUVirtualAddress();
    ibv.SizeInBytes = kSlots * kSlotIndices * 4;
    ibv.Format = DXGI_FORMAT_R32_UINT;

    {
        // The mesh does not cover the screen, so the sky is cleared rather
        // than drawn -- since L2 by the post chain, from the atmosphere. The
        // ambient target is cleared to a MARKER (lighting_units.h, in its
        // alpha) that capture()'s crack test compares against exactly; its
        // colour is black, so what an additive particle adds there is its glow.
        const float sky[4] = {0.0f, 0.0f, 0.0f, kSkyClearA};
        const float none[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        const float zero4[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        cmd_->ClearRenderTargetView(hdr[0], none, 0, nullptr);
        cmd_->ClearRenderTargetView(hdr[1], sky, 0, nullptr);
        cmd_->ClearRenderTargetView(hdr[2], zero4, 0, nullptr);
        const float still[4] = {scene_targets::kMotionStatic, 0.0f, 0.0f, 0.0f};
        cmd_->ClearRenderTargetView(hdr[3], still, 0, nullptr);
        cmd_->ClearRenderTargetView(hdr[4], zero4, 0, nullptr);
    }
    prof_.mark(cmd_.Get(), "scene clears");

    // The trees' depth prepass, BEFORE the terrain: in a wood most of the
    // ground behind the trunks and crowns is then rejected by early depth
    // instead of shaded and painted over (tree_renderer.h).
    // UNDERGROUND the other way round. Looking level along a tunnel the whole
    // wood overhead is in the frustum, and its leaf cards were rasterised and
    // leaf-tested over half the screen before the rock that hides every one
    // of them was drawn: the LOD 1 prepass alone 2.9 ms at 4K. With little
    // open sky over the eye (HeightGi::camera_open, the geometric share dark
    // vision uses) the terrain goes first and its depth rejects them. The
    // colour pass tests EQUAL against the prepass's depth, so the picture is
    // the same either way. BIOMES_TREES_FIRST=1 keeps the old order (A/B).
    static const bool force_trees_first = std::getenv("BIOMES_TREES_FIRST") != nullptr;
    const bool trees_first = force_trees_first || !hfgi_on_ || hfgi_.camera_open() > 0.3f;
    TreeFrameInputs ti = {};
    const bool trees_drawn = trees_on_ && trees_.ready() && mode_ != Mode::Wireframe;
    if (trees_drawn) {
        std::memcpy(ti.view_proj, mc.view_proj, sizeof ti.view_proj);
        for (int k = 0; k < 3; ++k) {
            ti.cam_pos[k] = view.cam_pos[k];
            ti.cam_fwd[k] = view.cam_fwd[k];
            ti.cam_right[k] = view.cam_right[k];
            ti.cam_up[k] = view.cam_up[k];
        }
        ti.time = view.time;
        ti.prev_time = motion_prev_valid_ ? motion_prev_time_ : view.time;
        ti.far_plane = kFarPlane;
        ti.shadow_cb = shadow_cb_[frame_]->GetGPUVirtualAddress();
        if (trees_first) trees_.record_prepass(cmd_.Get(), frame_, ti, tree_settings_);
    }

    {
        const bool wire = (mode_ == Mode::Wireframe);
        mc.wire = wire ? 1.0f : 0.0f;
        mc.slot_vertices = static_cast<float>(kSlotVertices);
        mc.mesh_debug = mesh_debug_;
        mc.texture_mode = texture_mode_;
        streamer_.fill_visibility(static_cast<float*>(fade_cpu_[frame_]));
        cmd_->SetPipelineState(wire ? mesh_wire_pso_.Get() : mesh_pso_.Get());
        cmd_->SetGraphicsRootSignature(mesh_root_.Get());
        cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
        cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
        cmd_->SetGraphicsRootShaderResourceView(
            1, mesher_.vertices()->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(2, fade_buf_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootShaderResourceView(5, mesher_.vertex_materials()->GetGPUVirtualAddress()); cmd_->SetGraphicsRootShaderResourceView(6, mesher_.vertex_weights()->GetGPUVirtualAddress());
        {
            bind_shader_heaps(cmd_.Get());
            cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
            cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
        }
        cmd_->IASetIndexBuffer(&ibv);
        // One command per slot. A retired or never-used slot has all-zero
        // arguments and the command processor skips it, which is cheaper than
        // compacting the array every time a chunk moves.
        //
        // The depth prepass first: the chunks draw in slot order, not near to
        // far, so without it every wall behind a wall was shaded and painted
        // over -- 1.63 shaded pixels per screen pixel in a dug chamber. Depth
        // costs 0.08 ms at 4K; the colour pass then tests EQUAL and shades
        // each pixel once: terrain 8.6 -> 5.8 ms there, 5.7 -> 3.6 in an open
        // pit, the picture the same. The rocks and the character after it
        // keep their own pipelines (LESS, writing), and test against it.
        const bool prepass = terrain_prepass_ && !wire;
        if (prepass) {
            cmd_->SetPipelineState(mesh_prepass_pso_.Get());
            cmd_->ExecuteIndirect(cmd_sig_.Get(), kSlots, mesher_.draw_args(), 0, nullptr, 0);
            prof_.mark(cmd_.Get(), "terrain prepass");
            cmd_->SetPipelineState(mesh_eq_pso_.Get());
        }
        prof_.stat_begin(cmd_.Get(), "terrain");
        cmd_->ExecuteIndirect(cmd_sig_.Get(), kSlots, mesher_.draw_args(), 0, nullptr, 0);
        prof_.stat_end(cmd_.Get());
        prof_.mark(cmd_.Get(), "terrain");
        // Rocks right after the ground, on its root signature and constants.
        if (rocks_on_ && rocks_.ready() && !wire) rocks_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "rocks");
        if (mushrooms_on_ && mushrooms_.ready() && !wire) mushrooms_.record(cmd_.Get(), UINT(frame_));
        if (drops_on_ && drops_.ready() && !wire) drops_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "props (mushrooms, drops)");
        if (build_on_ && builds_.ready() && !wire) builds_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "built pieces");
        if (particles_on_ && particles_.ready() && !wire) {
            prof_.stat_begin(cmd_.Get(), "particles");
            particles_.record_draw(cmd_.Get());
            prof_.stat_end(cmd_.Get());
            prof_.mark(cmd_.Get(), "particles draw");
        }
        // Layer C, beside layer B and on the same root: alpha-tested and
        // depth-writing, so it is just another opaque surface.
        if (ambient_on_ && ambient_.ready() && !wire) {
            prof_.stat_begin(cmd_.Get(), "ambient field");
            ambient_.record_draw(cmd_.Get(), UINT(frame_));
            prof_.stat_end(cmd_.Get());
            prof_.mark(cmd_.Get(), "ambient field");
        }
        if (forage_on_ && forage_.ready() && !wire) forage_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "forage plants");
        // The player's character, on the same root.
        if (!wire) character_.record(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "characters and creatures");
    }
    if (trees_drawn && !trees_first) trees_.record_prepass(cmd_.Get(), frame_, ti, tree_settings_);

    // Trees after the ground, before the sea. Not in wireframe: the wire view
    // is for reading the terrain mesh, and a forest over it hides the mesh.
    if (trees_drawn) trees_.record(cmd_.Get(), frame_, ti, tree_settings_);

    // Ground cover after the trees, before the sea.
    if (foliage_on_ && foliage_.ready() && mode_ != Mode::Wireframe) {
        FoliageFrameInputs fi = {};
        std::memcpy(fi.view_proj, mc.view_proj, sizeof fi.view_proj);
        for (int k = 0; k < 3; ++k) {
            fi.cam_pos[k] = view.cam_pos[k];
            fi.cam_right[k] = view.cam_right[k];
            fi.cam_up[k] = view.cam_up[k];
        }
        fi.time = view.time;
        fi.prev_time = motion_prev_valid_ ? motion_prev_time_ : view.time;
        fi.far_plane = kFarPlane;
        fi.shadow_cb = shadow_cb_[frame_]->GetGPUVirtualAddress();
        fi.shadow_table = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        if (trample_.ready()) {
            const UINT tinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            fi.trample_table = srv_heap_->GetGPUDescriptorHandleForHeapStart();
            fi.trample_table.ptr += UINT64(kTrampleSrv) * tinc;
        }
        bind_shader_heaps(cmd_.Get());
        // Where things have stood, before the bake reads it. Its own passes
        // leave it readable; the bake samples it per blade root.
        if (trample_.ready() && foliage_settings_.trample_m > 0.0f) {
            LARGE_INTEGER now, freq;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&freq);
            const unsigned long long t = static_cast<unsigned long long>(now.QuadPart);
            double dt = last_trample_tick_ ? double(t - last_trample_tick_) / double(freq.QuadPart) : 0.0;
            last_trample_tick_ = t;
            if (post_dt_override_ >= 0.0f) dt = post_dt_override_;
            trample_.record(cmd_.Get(), frame_, view.cam_pos[0], view.cam_pos[2], float(dt));
            // After its own closing transition: a stamp with no barrier in
            // front of it is written while the dispatches still run.
            prof_.mark(cmd_.Get(), "trample");
        }
        prof_.stat_begin(cmd_.Get(), "foliage");
        foliage_.record(cmd_.Get(), frame_, fi, foliage_settings_);
        prof_.stat_end(cmd_.Get());
        prof_.mark(cmd_.Get(), "foliage");
    }
    if (undergrowth_drawn()) {
        bind_shader_heaps(cmd_.Get());
        prof_.stat_begin(cmd_.Get(), "undergrowth");
        undergrowth_.record(cmd_.Get(), UINT(frame_));
        prof_.stat_end(cmd_.Get());
        prof_.mark(cmd_.Get(), "undergrowth");
    }

    // SPLATS (docs/adr-018 phase 4): blood laid on the finished opaque
    // scene as a multiply, before anything blended goes over it. The depth
    // buffer is read, not bound, for the length of it.
    if (splats_on_ && splats_.ready() && !splats_.splats().empty() && mode_ != Mode::Wireframe) {
        const D3D12_RESOURCE_STATES dread = D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER rb = {};
        rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        rb.Transition.pResource = depth_.Get();
        rb.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        rb.Transition.StateAfter = dread;
        rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd_->ResourceBarrier(1, &rb);
        bind_shader_heaps(cmd_.Get());
        cmd_->OMSetRenderTargets(scene_targets::kCount, hdr, FALSE, nullptr);
        D3D12_GPU_DESCRIPTOR_HANDLE dt = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        dt.ptr += UINT64(3) * device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        splats_.record(cmd_.Get(), int(frame_), vp_rel_, inv_rel_, cur_cam_, int(rw_), int(rh_), dt);
        rb.Transition.StateBefore = dread;
        rb.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        cmd_->ResourceBarrier(1, &rb);
        cmd_->OMSetRenderTargets(scene_targets::kCount, hdr, FALSE, &dsv);
        prof_.mark(cmd_.Get(), "splats");
    }

    // The build GHOST and its joint markers, after everything opaque and
    // before the sparks. The ghost is ALPHA BLENDED, so the scene behind
    // it has to be finished first -- the same rule the additive pass
    // below is here for -- and it writes depth, so a spark behind it is
    // correctly hidden. Like that pass it needs the terrain's root
    // signature and constants back: the ground cover and the trees have
    // each left their own set.
    if (build_on_ && builds_.has_overlay(UINT(frame_)) && mode_ != Mode::Wireframe) {
        bind_shader_heaps(cmd_.Get());
        cmd_->SetGraphicsRootSignature(mesh_root_.Get());
        cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
        cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
        cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
        builds_.record_overlay(cmd_.Get(), UINT(frame_));
        prof_.mark(cmd_.Get(), "build ghost");
    }

    // The particles' ADDITIVE pass, LAST of the scene: blended, no depth
    // write, so everything opaque has to be down before it (particles.cpp
    // says what being drawn among the opaque passes cost). It needs the
    // terrain's root signature and constants back, which the ground cover
    // and the trees have each left set to their own.
    if (particles_on_ && particles_.ready() && mode_ != Mode::Wireframe) {
        bind_shader_heaps(cmd_.Get());
        cmd_->SetGraphicsRootSignature(mesh_root_.Get());
        cmd_->SetGraphicsRootDescriptorTable(7, scan_sampler());
        cmd_->SetGraphicsRoot32BitConstants(0, sizeof(MeshConstants) / 4, &mc, 0);
        cmd_->SetGraphicsRootConstantBufferView(3, shadow_cb_[frame_]->GetGPUVirtualAddress());
        cmd_->SetGraphicsRootDescriptorTable(4, srv_heap_->GetGPUDescriptorHandleForHeapStart());
        particles_.set_flame_cards(flame_cards_on_ ? build_flame_cards(view) : std::vector<Particles::FlameCard>());
        prof_.stat_begin(cmd_.Get(), "particles add");
        particles_.record_draw_additive(cmd_.Get());
        prof_.stat_end(cmd_.Get());
        prof_.mark(cmd_.Get(), "particles add");
    }

    // The sea's constants. It DRAWS in record_post, after the composite, onto
    // the lit scene: it needs that scene for what shows through it and for
    // what it reflects (record_water).
    water_pending_ = false;
    cam_under_ = false;
    cam_under_depth_ = 0.0f;
    if (water_ && water_pso_ && mode_ != Mode::Wireframe) {
        WaterConstants wc = {};
        std::memcpy(wc.view_proj, mc.view_proj, sizeof wc.view_proj);
        wc.cam_pos[0] = view.cam_pos[0];
        wc.cam_pos[1] = view.cam_pos[1];
        wc.cam_pos[2] = view.cam_pos[2];
        // The caller's clock, the same one the raymarch used. A renderer
        // keeping its own would drift from the simulation the moment a frame
        // was dropped or a headless mode skipped the loop.
        wc.time = view.time;
        // The same sun the terrain is lit by, or the two surfaces disagree
        // about where the light is and the sea looks pasted on.
        for (int k = 0; k < 3; ++k) wc.sun_dir[k] = sky_frame_.key_dir[k];
        fill_light(wc.light);
        wc.far_plane = kFarPlane;
        // The camera basis, because the grid is built on the SCREEN and needs
        // to know which way each pixel looks.
        for (int k = 0; k < 3; ++k) {
            wc.cam_fwd[k] = view.cam_fwd[k];
            wc.cam_right[k] = view.cam_right[k];
            wc.cam_up[k] = view.cam_up[k];
        }
        wc.aspect = view.aspect;
        wc.tan_half_fov = view.tan_half_fov;
        wc.sea_level = world_.params().sea_level;
        // The weather's roughness: the highlight's spread and the whitecaps.
        wc.sea_state = Weather::roughness(weather_now_);
        for (int k = 0; k < WW_WAVES; ++k) wc.wave_amp[k] = sea_.amp[k];
        wc.wave_steep = sea_.steep;
        wc.grid_cells = static_cast<float>(kWaterCells);
        wc.extent = kFarPlane;
        wc.debug_mode = water_debug_;
        // The same question physics asks of the same function (ww_sea_at), so
        // the shader's idea of "is the eye above the water here" and the
        // swimmer's are one answer rather than two that usually agree. Water
        // is a half-space: the eye is under it wherever it is below the
        // surface -- sea level plus the deep sea's waves by the generated
        // depth, so still in a pit, a tunnel or a cave inland.
        {
            const float cx = view.cam_pos[0], cy = view.cam_pos[1], cz = view.cam_pos[2];
            const float ground = world_.height(cx, cz);
            wc.cam_water = wc.sea_level + ww_sea_at(cx, cz, view.time, sea_, swash_, wc.sea_level - ground, ground - cy);
            cam_under_ = cy < wc.cam_water;
            wc.foam_mean = foam_.mean();
            wc.shore_foam = FoamPattern::shore_gain;
            if (cam_under_) cam_under_depth_ = wc.cam_water - cy;
        }
        // What the post chain knows, for the haze and the sky (haze.hlsli).
        wc.inv_size[0] = 1.0f / float(rw_ ? rw_ : 1);
        wc.inv_size[1] = 1.0f / float(rh_ ? rh_ : 1);
        wc.near_plane = kNearPlane;
        wc.cam_alt_km = sky_frame_.cam_alt_km;
        for (int k = 0; k < 3; ++k) {
            wc.sky_sun_dir[k] = sky_frame_.sun_dir[k];
            wc.sky_moon_dir[k] = sky_frame_.moon_dir[k];
            wc.sun_disk[k] = sky_frame_.sun_disk[k];
            wc.moon_disk[k] = sky_frame_.moon_disk[k];
            wc.extinction[k] = water_optics_.extinction[k];
            wc.deep_colour[k] = water_optics_.deep_colour[k];
        }
        wc.fog_on = fog_on_ ? 1.0f : 0.0f;
        wc.fog_near = kFogNear;
        wc.fog_log_ratio = std::log(kFogFar / kFogNear);
        wc.cam_sky = camera_sky_lit();
        wc.ssr_on = ssr_on_ ? 1.0f : 0.0f;
        wc.refraction = water_optics_.refraction;
        wc.storm_turbidity = water_optics_.storm_turbidity;
        const bool detail = detail_on_ && ocean_.ready();
        wc.detail_on = detail ? 1.0f : 0.0f;
        wc.detail_var0 = ocean_.variance(0);
        wc.detail_var1 = ocean_.variance(1);
        wc.choppy = ocean_.choppy();
        // The wind as grass and trees get it (update_weather), for the gusts.
        for (int k = 0; k < 4; ++k) wc.wind_v[k] = tree_settings_.wind_v[k];
        wc.wind_drift[0] = tree_settings_.wind_drift[0];
        wc.wind_drift[1] = tree_settings_.wind_drift[1];
        wc.swash_runup = swash_.runup;
        // The clouds' shadow; record_clouds runs before the sea draws.
        wc.clouds_on = (clouds_on_ && clouds_.ready()) ? 1.0f : 0.0f;
        wc.sky_env = wc.clouds_on;   // the sky panorama, made in record_clouds
        height_fog_constants(wc.hfog, mode_ != Mode::Wireframe);
        clouds_.shadow_params(wc.cloud_shadow);
        far_.constants(shadows_on_ && far_on_ && mode_ != Mode::Wireframe, wc.far_map);
        haze_shade(wc.haze_shade);
        if (wakes_.live()) {
            float c[2];
            wakes_.centre(c);
            wc.wake[0] = 1.0f / wakes_.extent();
            wc.wake[1] = c[0];
            wc.wake[2] = c[1];
            wc.wake[3] = 1.0f;
        }
        if (wakes_fine_.live() && wakes_fine_.readable()) {
            float c[2];
            wakes_fine_.centre(c);
            wc.wake_f[0] = c[0];
            wc.wake_f[1] = c[1];
            wc.wake_f[2] = 1.0f / wakes_fine_.extent();
            wc.wake_f[3] = 1.0f;
        }
        far_wakes_.window(wc.far_w);   // the far wakes' texture (phase 5)
        whitecaps_.update(view.cam_pos[0], view.cam_pos[2], view.time, sea_, wc.sea_state, wc.wind_v, wc.wind_drift);
        whitecaps_.window(wc.white_w);
        for (size_t h = 0; h < hull_masks_.size() && h < size_t(kHullMasks); ++h) {
            const HullMask& m = hull_masks_[h];
            wc.hull_qi[h][0] = -m.q[0]; wc.hull_qi[h][1] = -m.q[1]; wc.hull_qi[h][2] = -m.q[2]; wc.hull_qi[h][3] = m.q[3];
            wc.hull_p[h][0] = m.pos[0]; wc.hull_p[h][1] = m.pos[1]; wc.hull_p[h][2] = m.pos[2]; wc.hull_p[h][3] = 1.0f;
            wc.hull_l[h][0] = 0.5f * m.beam; wc.hull_l[h][1] = m.draft; wc.hull_l[h][2] = m.freeboard;
            wc.hull_z[h][0] = m.z_stern; wc.hull_z[h][1] = m.z_bow;
        }
        {
            // How they are seen -- and the caustics, which the wind's ripples
            // cast in shallows with no wake at all.
            const Wakes::Tuning& wt = wakes_.tuning();
            wc.wake_q[0] = wt.slope_gain;
            wc.wake_q[1] = wt.crest_tint;
            wc.wake_q[2] = wt.slick;
            wc.wake_q[3] = wt.white;
            wc.wake_r[0] = wt.bubbles;
            wc.wake_r[1] = caustics_on_ ? wt.caustics : 0.0f;
        }
        wc.frame = float(post_frame_ % 64);
        std::memcpy(water_cb_cpu_[frame_], &wc, sizeof wc);
        water_pending_ = true;
    }

    record_post(rtv);
}

// Record the copy of this frame's newly meshed chunks into this frame's
// staging buffer, and remember which chunk each patch belongs to.
void Renderer::stage_heights() {
    const UINT ring = static_cast<UINT>(frame_index_ % kReadbackRing);
    RingRecord& r = ring_[ring];
    const std::vector<Streamer::MeshedChunk>& meshed = streamer_.last_meshed();

    UINT slots[kReadbackChunksPerFrame];
    r.count = 0;
    r.frame = frame_index_;
    for (size_t i = 0; i < meshed.size() && r.count < kReadbackChunksPerFrame; ++i) {
        const Streamer::MeshedChunk& m = meshed[i];
        const float S = lod_chunk_size(m.key.lod);
        slots[r.count] = m.slot;
        r.slot[r.count] = m.slot;
        r.keys[r.count] = m.key;
        r.origin[r.count][0] = float(m.key.x) * S;
        r.origin[r.count][1] = float(m.key.y) * S;
        r.origin[r.count][2] = float(m.key.z) * S;
        r.voxel[r.count] = lod_voxel(m.key.lod);
        ++r.count;
    }
    mesher_.record_height_copy(cmd_.Get(), ring, slots, r.count);
    mesher_.record_flag_copy(cmd_.Get(), ring, slots, r.count);
}

// Consume what was staged two frames ago. Two, because with two frames in
// flight the CPU has already waited on that frame's fence, so the map cannot
// block -- which is the entire point of the ring.
void Renderer::consume_heights() {
    if (frame_index_ < kReadbackRing - 1) return;
    const UINT ring = static_cast<UINT>((frame_index_ + 1) % kReadbackRing);
    RingRecord& r = ring_[ring];
    if (r.count == 0) return;
    if (frame_index_ < r.frame + (kReadbackRing - 1)) return;

    const float* h = mesher_.mapped_heights(ring, r.count);
    if (!h) { r.count = 0; return; }
    const UINT* flags = mesher_.mapped_flags(ring, r.count);

    stats_.readback_latency_frames = static_cast<UINT>(frame_index_ - r.frame);
    stats_.patches_this_frame = r.count;
    stats_.patches_total += r.count;

    // A chunk that meshed to nothing gives its slot back. The counter the
    // decision rests on was copied before this frame's work, so it is the
    // count for THIS chunk and not a successor's: the slot cannot have been
    // reused yet, because it is still recorded as this chunk's.
    for (UINT p = 0; p < r.count; ++p) {
        UINT v = 0, ix = 0;
        mesher_.slot_counts(r.slot[p], v, ix);
        // No retire needed: a slot with no vertices already has all-zero
        // indirect arguments, and the command processor skips those.
        if (v == 0 && ix == 0) streamer_.release_empty(r.keys[p]);
    }

    // Every reported height should sit on the isosurface. Checked against the
    // C++ side of the dialect, the same tolerance comparison B2 used on the
    // mesh -- and the only thing that would catch a ring read one frame early,
    // which returns a previous chunk's perfectly plausible terrain.
    //
    // At most kMeshBudgetPerFrame patches a frame. It is 81 full CPU field
    // evaluations per patch, and once the budget adapted upward it was
    // checking three times as many patches: the 99th-percentile frame went
    // from 20 to 27 ms with the GPU's meshing time unchanged. A ring read early
    // is wrong for EVERY patch in it, so a sample catches it as surely as all.
    double sum = 0.0;
    unsigned long long n = 0;
    const UINT checked = r.count < kMeshBudgetPerFrame ? r.count : kMeshBudgetPerFrame;
    for (UINT p = 0; p < checked; ++p) {
        const float* g = h + size_t(p) * kHeightSamples;
        const float v = r.voxel[p];
        for (UINT k = 0; k < kHeightGrid; k += 4) {
            for (UINT i = 0; i < kHeightGrid; i += 4) {
                const float y = g[k * kHeightGrid + i];
                if (y > 1.0e29f) continue;          // no surface in this column
                const float x = r.origin[p][0] + float(i) * v;
                const float z = r.origin[p][2] + float(k) * v;
                const float d = world_.density(x, y, z, v);
                const float a = d < 0.0f ? -d : d;
                if (a > stats_.height_residual_max) {
                    stats_.height_residual_max = a;
                    stats_.height_residual_voxel = v;
                }
                sum += a;
                ++n;
            }
        }
    }
    // Copied out, because the staging buffer is unmapped on the next line and
    // will be overwritten two frames from now.
    for (UINT p = 0; p < r.count; ++p) {
        PatchEvent e;
        e.key = r.keys[p];
        e.origin[0] = r.origin[p][0];
        e.origin[1] = r.origin[p][1];
        e.origin[2] = r.origin[p][2];
        e.voxel = r.voxel[p];
        e.multi_surface_columns = flags ? flags[p] : 0;
        ++stats_.chunks_classified;
        // A collision mesh only for chunks physics keeps. The readback is
        // rationed (kMeshChunksPerFrame, 163 KB a chunk), and until a chunk's
        // mesh lands its heightfield is SOLID up to its top surface -- the void
        // under an overhang filled in. Coarse chunks nobody can stand on were
        // queueing ahead of the fine ones: --overhang's backlog peaked at 271.
        if (e.multi_surface_columns) {
            ++stats_.chunks_needing_mesh;
            if (r.keys[p].lod <= kCollisionMaxLod) mesh_wanted_.push_back(r.keys[p]);
        }
        const float* src = h + size_t(p) * kHeightSamples;
        e.h.assign(src, src + kHeightSamples);
        patches_added_.push_back(e);
    }

    if (flags) mesher_.unmap_flags(ring);
    mesher_.unmap_heights(ring);
    if (n) {
        const unsigned long long before = stats_.height_samples_checked;
        stats_.height_samples_checked = before + n;
        stats_.height_residual_mean =
            (stats_.height_residual_mean * double(before) + sum) /
            double(stats_.height_samples_checked);
    }
    r.count = 0;
}

// Take what the classification asked for and copy those chunks' triangles.
// A chunk that has since been retired is dropped rather than copied: its slot
// may now hold a different chunk, and 163 KB of the wrong terrain is worse
// than none.
void Renderer::stage_meshes() {
    const UINT ring = static_cast<UINT>(frame_index_ % kReadbackRing);
    MeshRingRecord& m = mesh_ring_[ring];
    m.count = 0;
    m.frame = frame_index_;
    if (mesh_wanted_.empty()) return;

    UINT slots[kMeshChunksPerFrame];
    size_t taken = 0;
    while (taken < mesh_wanted_.size() && m.count < kMeshChunksPerFrame) {
        const ChunkKey k = mesh_wanted_[taken];
        ++taken;
        UINT slot = 0;
        if (!streamer_.slot_of(k, slot)) continue;
        // Resident with NO slot: it meshed to nothing and gave it back
        // (Streamer::release_empty), so there is no mesh to copy. Taken for a
        // slot, kNoSlot put the copy far past the buffer and the driver took
        // the device away -- on entering a dug world from the main menu, where
        // every chunk is meshed again at once.
        if (slot >= kSlots) continue;
        slots[m.count] = slot;
        m.keys[m.count] = k;
        m.slots[m.count] = slot;
        ++m.count;
    }
    mesh_wanted_.erase(mesh_wanted_.begin(), mesh_wanted_.begin() + taken);
    mesher_.record_mesh_copy(cmd_.Get(), ring, slots, m.count);
}

void Renderer::consume_meshes() {
    if (frame_index_ < kReadbackRing - 1) return;
    const UINT ring = static_cast<UINT>((frame_index_ + 1) % kReadbackRing);
    MeshRingRecord& m = mesh_ring_[ring];
    if (m.count == 0) return;
    if (frame_index_ < m.frame + (kReadbackRing - 1)) return;

    const unsigned char* base = mesher_.mapped_mesh(ring, m.count);
    if (!base) { m.count = 0; return; }

    for (UINT p = 0; p < m.count; ++p) {
        UINT slot = 0;
        if (!streamer_.slot_of(m.keys[p], slot) || slot != m.slots[p]) continue;
        UINT nv = 0, ni = 0;
        mesher_.slot_counts(slot, nv, ni);
        if (nv == 0 || ni < 3) continue;

        const unsigned char* chunk = base + size_t(p) * kMeshChunkBytes;
        const MeshVertex* mv = reinterpret_cast<const MeshVertex*>(chunk);
        const unsigned* mi =
            reinterpret_cast<const unsigned*>(chunk + kMeshVertexBytes);

        MeshPatchEvent e;
        e.key = m.keys[p];

        // Surface vertices are true now -- nothing to undo. The skirt
        // curtain is left out of the collision mesh entirely: any triangle
        // touching a skirt vertex is dropped. It sits two voxels inside the
        // solid, so a character could only ever meet it through a crack it
        // exists to cover, and a shape is cheaper without it.
        //
        // The lip this replaced was BAKED into surface vertices and had to be
        // undone here by guessing from positions which ones it had moved;
        // getting that wrong put a character two voxels low wherever a chunk
        // edge fell underfoot, and cost a day as a fake persistence failure.
        // Compacted: skirt vertices are not in the patch at all, so nothing
        // downstream -- physics, or the residual check in main.cpp, which
        // sees positions only -- needs a predicate to leave them out.
        std::vector<unsigned> remap(nv, 0xFFFFFFFFu);
        e.verts.reserve(size_t(nv) * 3);
        for (UINT i = 0; i < nv; ++i) {
            if (is_skirt_vertex(mv[i].nrm)) continue;
            remap[i] = unsigned(e.verts.size() / 3);
            e.verts.push_back(mv[i].pos[0]);
            e.verts.push_back(mv[i].pos[1]);
            e.verts.push_back(mv[i].pos[2]);
        }
        // Pool indices are absolute so the draw needs no rebasing; a shape
        // built from this chunk's vertices alone does.
        const unsigned vbase = slot * kSlotVertices;
        e.idx.reserve(ni);
        for (UINT t = 0; t + 2 < ni; t += 3) {
            unsigned tri[3];
            bool keep = true;
            for (int c = 0; c < 3; ++c) {
                const unsigned v = mi[t + c] - vbase;
                if (v >= nv || remap[v] == 0xFFFFFFFFu) { keep = false; break; }
                tri[c] = remap[v];
            }
            if (!keep) continue;
            e.idx.push_back(tri[0]); e.idx.push_back(tri[1]); e.idx.push_back(tri[2]);
        }
        mesh_patches_added_.push_back(e);
        ++stats_.mesh_shapes_delivered;
    }
    mesher_.unmap_mesh(ring);
    m.count = 0;
}

void Renderer::record_frame(const ViewConstants& view, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    // Streaming first, in compute, then the draw reads what it produced.
    //
    // The early frame carries no profiler marks of its own, and the first
    // real hang landed exactly here -- a bare "Dispatch", op 40 of 333,
    // identifiable only by counting operations against the source. These
    // name it (dred.h).
    dred_marker(cmd_.Get(), "frame start");
    prof_.begin_frame(cmd_.Get(), UINT(frame_));
    mesher_.record_to_compute(cmd_.Get());
    mesher_.record_timestamp(cmd_.Get(), 0);
    // Page, upload, then mesh. The order is the whole point: a dispatch that
    // runs before its bricks are in the pool meshes against whatever was
    // there, which looks correct for any brick that happened to be resident
    // already and so fails only for new edits.
    mesher_.begin_frame_bricks(UINT(frame_));
    edits_.take_dirty(dirty_bricks_);
    for (size_t i = 0; i < dirty_bricks_.size(); ++i) pager_.invalidate(dirty_bricks_[i]);

    brick_uploads_.clear();
    Streamer::EditContext ctx;
    ctx.store = &edits_;
    ctx.pager = &pager_;
    ctx.frame = frame_index_;
    ctx.uploads = &brick_uploads_;
    stats_.mesh_budget = mesh_budget_;
    stats_.meshed_this_frame = streamer_.plan_work(mesher_, mesh_budget_, ctx);

    for (size_t i = 0; i < brick_uploads_.size(); ++i) {
        const Brick* b = edits_.find(brick_uploads_[i]);
        if (!b) continue;
        std::vector<BrickKey> one(1, brick_uploads_[i]);
        std::vector<uint32_t> slots;
        std::vector<BrickKey> ignored;
        pager_.acquire(one, frame_index_, slots, ignored);
        if (slots.empty()) continue;
        if (mesher_.record_brick_upload(cmd_.Get(), slots[0], b->density, b->edited)) {
            pager_.mark_uploaded(brick_uploads_[i]);
        } else {
            // No staging room this frame. The brick stays un-uploaded, and the
            // chunks over it are thrown away again so they are re-meshed once
            // it lands -- otherwise they keep the geometry they were meshed
            // with, which is the terrain WITHOUT the edit, for good.
            //
            // Marking it uploaded anyway is what the first version did, and
            // three holes dug in one frame needed exactly one brick more than
            // the per-frame limit: the holes never appeared, and only showed
            // up after a restart, when loading spread the uploads out.
            const float s = float(kBrickSide) * kEditVoxel;
            const float lo[3] = {float(brick_uploads_[i].x) * s,
                                 float(brick_uploads_[i].y) * s,
                                 float(brick_uploads_[i].z) * s};
            const float hi[3] = {lo[0] + s, lo[1] + s, lo[2] + s};
            streamer_.invalidate_box(lo, hi);
            ++stats_.brick_upload_deferrals;
        }
    }
    stats_.bricks_uploaded = mesher_.bricks_uploaded_this_frame();

    dred_marker(cmd_.Get(), "chunk meshing");
    streamer_.record_planned(cmd_.Get(), mesher_);
    dred_marker(cmd_.Get(), "mesher readback");
    mesher_.record_timestamp(cmd_.Get(), 1);
    mesher_.resolve_timestamps(cmd_.Get());
    stage_heights();
    stage_meshes();
    mesher_.record_counter_copy(cmd_.Get());
    mesher_.record_vertex_copy(cmd_.Get());
    mesher_.record_to_draw(cmd_.Get());
    prof_.mark(cmd_.Get(), "chunk meshing + uploads");

    record_scene(view, rtv);
}

void Renderer::render(const ViewConstants& view) {
    if (!ready_) return;
    // A device that has gone takes no more work. Piling frames onto it
    // turns one legible report into a stream of failures from every call
    // that touches it.
    if (device_lost_) return;

    CpuProfile& cpu = cpu_profile();
    cpu.lap("other (window loop)");

    patches_added_.clear();
    patches_removed_.clear();
    update_trees(view, false);
    cpu.lap("streaming: the trees' draw list");
    // Only when it will draw this frame: a tile handed a slot is baked by the
    // same frame's record, and a frame that skipped it would leave the slot
    // marked valid over cells nobody wrote.
    if (foliage_on_ && mode_ != Mode::Wireframe)
        foliage_.update(view.cam_pos[0], view.cam_pos[2], foliage_settings_, false);
    cpu.lap("render: grass tiles");
    streamer_.update(view.cam_pos[0], view.cam_pos[1], view.cam_pos[2]);
    {
        const std::vector<ChunkKey>& gone = streamer_.retired_keys();
        patches_removed_.assign(gone.begin(), gone.end());
    }
    mesh_patches_added_.clear();
    stats_.patches_this_frame = 0;
    consume_heights();
    consume_meshes();
    stats_.mesh_backlog = mesh_wanted_.size();
    stats_.edit_bricks = edits_.brick_count();
    stats_.edit_bytes = edits_.bytes();
    stats_.bricks_resident = pager_.resident();
    stats_.brick_evictions = pager_.evictions();
    stats_.brick_misses = pager_.misses();
    cpu.lap("render: terrain streaming");

    allocators_[frame_]->Reset();
    cmd_->Reset(allocators_[frame_].Get(), nullptr);
    rendering_ = true;

    D3D12_RESOURCE_BARRIER to_rt = {};
    to_rt.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    to_rt.Transition.pResource = targets_[back_].Get();
    to_rt.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    to_rt.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    to_rt.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd_->ResourceBarrier(1, &to_rt);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(back_) * rtv_stride_;
    record_frame(view, rtv);
    cpu.lap("render: record commands");
    if (overlay_) overlay_(cmd_.Get(), rtv, width_, height_);
    prof_.mark(cmd_.Get(), "UI and map overlay");
    prof_.end_frame(cmd_.Get());
    rendering_ = false;
    cpu.lap("UI draw (record)");

    D3D12_RESOURCE_BARRIER to_present = to_rt;
    to_present.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    to_present.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_->ResourceBarrier(1, &to_present);

    // A command recorded with a bad argument is only reported HERE, and an
    // unclosed list handed to the queue removes the device: "invalid call,
    // no unfinished work", with nothing to say it was ours.
    if (FAILED(cmd_->Close())) { device_lost("Close: a command this frame was recorded with a bad argument"); return; }
    ID3D12CommandList* lists[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, lists);

    // BIOMES_FAKE_DEVICE_LOSS=<frame>: take the device away on purpose, so
    // the detection, the dump, the breadcrumb walk and the window's own
    // exit are all exercised without hanging a real GPU. A report nobody
    // has seen produced is a report that does not work, and a TDR gives no
    // second chance to find that out.
    //
    // RIGHT HERE, with the list still IN FLIGHT, and that is the point of
    // the placement: triggered at the top of a frame instead, every list
    // had finished and DRED correctly reported nothing, which exercises
    // the plumbing and not the part that names the pass.
    {
        static const char* fake = std::getenv("BIOMES_FAKE_DEVICE_LOSS");
        static const long at = fake ? std::atol(fake) : 0;
        static long seen = 0;
        if (at > 0 && ++seen == at) dred_force_removal(device_.Get());
    }

    const UINT present_flags = (!vsync_ && tearing_ok_) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    // Present's HRESULT was thrown away, and it is the FIRST place a lost
    // device shows: DXGI returns DEVICE_REMOVED here long before anything
    // else notices. Checked now, so the report names the frame it died in
    // rather than whatever stalled afterwards.
    if (FAILED(swapchain_->Present(vsync_ ? 1 : 0, present_flags))) device_lost("Present");
    cpu.lap(vsync_ ? "present (vsync)" : "present");
    next_frame();
    cpu.lap("wait for the GPU");

    // Read a frame or two stale, deliberately: waiting on these would be a
    // stall in the thing being measured.
    mesher_.read_timestamps();
    mesher_.read_counts(stats_.vertices, stats_.indices, stats_.overflowed,
                        stats_.peak_slot_vertices, stats_.peak_slot_indices);
    stats_.mesh_ms = mesher_.last_mesh_ms();
    // Grow the budget while meshing is cheap and there is work waiting;
    // shrink it the moment the GPU time goes over. The timestamp is a frame
    // or two old, which is why the steps are small.
    if (adaptive_budget_) {
        if (stats_.mesh_ms > kMeshTargetMs) {
            mesh_budget_ = mesh_budget_ > kMeshBudgetPerFrame + 2 ? mesh_budget_ - 2
                                                                  : kMeshBudgetPerFrame;
        } else if (streamer_.pending_count() > mesh_budget_ &&
                   stats_.mesh_ms < kMeshTargetMs * 0.8) {
            mesh_budget_ = mesh_budget_ + 2 < kMeshBudgetMax ? mesh_budget_ + 2 : kMeshBudgetMax;
        }
    }
    stats_.resident = streamer_.resident_count();
    stats_.pending = streamer_.pending_count();
    stats_.free_slots = streamer_.free_slot_count();
    stats_.empty_resident = streamer_.empty_resident();
    ++frame_index_;
}

// One frame off screen, as a still's warm-up records them: no readback,
// history kept. --shake runs a session's worth of these before capturing.
void Renderer::step_offscreen(const ViewConstants& view) {
    allocators_[frame_]->Reset();
    cmd_->Reset(allocators_[frame_].Get(), nullptr);
    D3D12_RESOURCE_BARRIER wb = {};
    wb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    wb.Transition.pResource = targets_[back_].Get();
    wb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    wb.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    wb.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_->ResourceBarrier(1, &wb);
    D3D12_CPU_DESCRIPTOR_HANDLE wrtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    wrtv.ptr += static_cast<SIZE_T>(back_) * rtv_stride_;
    record_scene(view, wrtv);
    wb.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    wb.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_->ResourceBarrier(1, &wb);
    cmd_->Close();
    ID3D12CommandList* wl[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, wl);
    wait_for_gpu();
    read_live_exposure(frame_);
}

bool Renderer::capture(const ViewConstants& view, const char* path, std::string& error) {
    if (!ready_) { error = "renderer not initialised"; return false; }

    // Fill residency before capturing: a single frame would otherwise show
    // only the eight chunks the per-frame budget allows.
    for (int pass = 0; pass < 400; ++pass) {
        streamer_.update(view.cam_pos[0], view.cam_pos[1], view.cam_pos[2]);
        if (streamer_.pending_count() == 0 && pass > 0) break;
        allocators_[frame_]->Reset();
        cmd_->Reset(allocators_[frame_].Get(), nullptr);
        mesher_.record_to_compute(cmd_.Get());
        mesher_.begin_frame_bricks(UINT(frame_));
        {
            brick_uploads_.clear();
            Streamer::EditContext cctx;
            cctx.store = &edits_;
            cctx.pager = &pager_;
            cctx.frame = frame_index_;
            cctx.uploads = &brick_uploads_;
            streamer_.plan_work(mesher_, 64, cctx);
            for (size_t i = 0; i < brick_uploads_.size(); ++i) {
                const Brick* b = edits_.find(brick_uploads_[i]);
                if (!b) continue;
                std::vector<BrickKey> one(1, brick_uploads_[i]);
                std::vector<uint32_t> slots;
                std::vector<BrickKey> ignored;
                pager_.acquire(one, frame_index_, slots, ignored);
                    if (slots.empty()) continue;
                if (mesher_.record_brick_upload(cmd_.Get(), slots[0], b->density,
                                                b->edited)) {
                    pager_.mark_uploaded(brick_uploads_[i]);
                } else {
                    // As the frame loop does (record_frame): the chunks over
                    // a brick that found no staging room are meshed again
                    // once it lands. Without this a capture over many fresh
                    // edits drew some of them without the edit.
                    const float s = float(kBrickSide) * kEditVoxel;
                    const float lo[3] = {float(brick_uploads_[i].x) * s, float(brick_uploads_[i].y) * s,
                                         float(brick_uploads_[i].z) * s};
                    const float hi[3] = {lo[0] + s, lo[1] + s, lo[2] + s};
                    streamer_.invalidate_box(lo, hi);
                    ++stats_.brick_upload_deferrals;
                }
            }
            streamer_.record_planned(cmd_.Get(), mesher_);
        }
        mesher_.record_counter_copy(cmd_.Get());
        mesher_.record_vertex_copy(cmd_.Get());
        mesher_.record_to_draw(cmd_.Get());
        cmd_->Close();
        ID3D12CommandList* ls[] = {cmd_.Get()};
        queue_->ExecuteCommandLists(1, ls);
        wait_for_gpu();

        // Give back the slots of chunks that meshed to nothing. The frame
        // loop does this off the readback ring two frames later; this loop
        // has its own pacing and never touched the ring, so it never
        // reclaimed anything -- the pool filled with air and the fill stalled
        // with hundreds of chunks still queued.
        //
        // It did not show from the ground, where the nearest chunks are
        // ground. From 1400 m up, nearest-first spends the entire pool on the
        // air around the camera and the capture came back as an empty sky
        // over 483,590 triangles that were never reached.
        //
        // No latency to wait out here: wait_for_gpu() above means the
        // counters just copied are this pass's own.
        const std::vector<Streamer::MeshedChunk>& done = streamer_.last_meshed();
        for (size_t i = 0; i < done.size(); ++i) {
            UINT v = 0, ix = 0;
            mesher_.slot_counts(done[i].slot, v, ix);
            if (v == 0 && ix == 0) streamer_.release_empty(done[i].key);
        }
    }
    mesher_.read_counts(stats_.vertices, stats_.indices, stats_.overflowed,
                        stats_.peak_slot_vertices, stats_.peak_slot_indices);
    stats_.resident = streamer_.resident_count();
    stats_.pending = streamer_.pending_count();
    stats_.free_slots = streamer_.free_slot_count();
    stats_.empty_resident = streamer_.empty_resident();
    // A still of a finished world: no chunk mid-fade in a screenshot.
    streamer_.settle_fades();
    update_trees(view, true);
    if (foliage_on_ && mode_ != Mode::Wireframe)
        foliage_.update(view.cam_pos[0], view.cam_pos[2], foliage_settings_, true);

    const D3D12_RESOURCE_DESC rd = targets_[back_]->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
    UINT   rows = 0;
    UINT64 row_bytes = 0, total = 0;
    device_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_bytes, &total);

    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bd = {};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.Format = DXGI_FORMAT_UNKNOWN;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> readback;
    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                  D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) { error = hr_text("CreateCommittedResource (readback)", hr); return false; }

    // A still adapts its exposure instantly (ADR-004 L1), so the picture is
    // the scene's and not an artefact of how many frames it took.
    struct SnapGuard {
        bool& f;
        explicit SnapGuard(bool& flag) : f(flag) { f = true; }
        ~SnapGuard() { f = false; }
    } snap_guard(exposure_snap_);

    // TAA needs frames to converge: a still renders sixteen with the same
    // camera and the jitter walking, and captures the last.
    const bool taa_warm = taa_on_ && mode_ != Mode::Wireframe && !capture_raw_;
    if (taa_warm) {
        hist_valid_ = false;
        // AND THE SURFACE CACHE HAS TO SETTLE TOO, which sixteen frames do
        // not do: the trace is amortised at a texel budget and the bounce
        // is four passes, so a 45-piece build wants scores of frames. A
        // still of a fresh room was being taken with 45 pieces still
        // waiting -- the picture was the first pass or two of an
        // iteration, which is exactly what someone judging the look must
        // not be shown. Bounded, so a cache that cannot drain cannot hang
        // a capture; the streaming loop above has the same shape.
        for (int warm = 0; warm < capture_warm_ || (build_lm_.dirty() > 0 && warm < 900); ++warm) {
            if (capture_tick_) capture_tick_();
            allocators_[frame_]->Reset();
            cmd_->Reset(allocators_[frame_].Get(), nullptr);
            D3D12_RESOURCE_BARRIER wb = {};
            wb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            wb.Transition.pResource = targets_[back_].Get();
            wb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            wb.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            wb.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmd_->ResourceBarrier(1, &wb);
            D3D12_CPU_DESCRIPTOR_HANDLE wrtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
            wrtv.ptr += static_cast<SIZE_T>(back_) * rtv_stride_;
            // A forced strike (--lightning) waits for the last four frames, so
            // the meter has settled on the storm first and holds through it.
            flash_suppress_ = lightning_.forced() && warm < 12;
            record_scene(view, wrtv);
            flash_suppress_ = false;
            wb.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            wb.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            cmd_->ResourceBarrier(1, &wb);
            cmd_->Close();
            ID3D12CommandList* wl[] = {cmd_.Get()};
            queue_->ExecuteCommandLists(1, wl);
            wait_for_gpu();
            // What the frame metered, for whatever follows the eye
            // (fire_gain): a still's warm-up is the only place it adapts.
            read_live_exposure(frame_);
        }
    }

    allocators_[frame_]->Reset();
    cmd_->Reset(allocators_[frame_].Get(), nullptr);

    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = targets_[back_].Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd_->ResourceBarrier(1, &b);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(back_) * rtv_stride_;
    if (capture_tick_) capture_tick_();
    record_scene(view, rtv);
    if (capture_overlay_ && overlay_) overlay_(cmd_.Get(), rtv, width_, height_);

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmd_->ResourceBarrier(1, &b);

    // The two HDR scene targets, for the "nothing drawn here" crack count.
    ComPtr<ID3D12Resource> hdr_rb[2];
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT hfp = {};
    {
        const D3D12_RESOURCE_DESC hd = hdr_direct_->GetDesc();
        UINT64 htotal = 0;
        device_->GetCopyableFootprints(&hd, 0, 1, 0, &hfp, nullptr, nullptr, &htotal);
        ID3D12Resource* src_t[2] = {hdr_direct_.Get(), hdr_ambient_.Get()};
        for (int k = 0; k < 2; ++k) {
            D3D12_RESOURCE_DESC hb = bd;
            hb.Width = htotal;
            hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &hb, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&hdr_rb[k]));
            if (!check_hr(hr, "capture: CreateCommittedResource (hdr readback)", error)) return false;
            D3D12_RESOURCE_BARRIER t = {};
            t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            t.Transition.pResource = src_t[k];
            t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            t.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            t.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd_->ResourceBarrier(1, &t);
            D3D12_TEXTURE_COPY_LOCATION hd2 = {}, hs = {};
            hd2.pResource = hdr_rb[k].Get();
            hd2.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            hd2.PlacedFootprint = hfp;
            hs.pResource = src_t[k];
            hs.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            cmd_->CopyTextureRegion(&hd2, 0, 0, 0, &hs, nullptr);
            t.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            t.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmd_->ResourceBarrier(1, &t);
        }
    }

    // Depth too, for the depth-based crack count.
    const D3D12_RESOURCE_DESC dd = depth_->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT dfp = {};
    UINT64 dtotal = 0;
    device_->GetCopyableFootprints(&dd, 0, 1, 0, &dfp, nullptr, nullptr, &dtotal);
    ComPtr<ID3D12Resource> depth_rb;
    {
        D3D12_RESOURCE_DESC db = bd;
        db.Width = dtotal;
        hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &db, D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr, IID_PPV_ARGS(&depth_rb));
        if (!check_hr(hr, "capture: CreateCommittedResource (depth readback)", error)) return false;
        D3D12_RESOURCE_BARRIER db2 = {};
        db2.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        db2.Transition.pResource = depth_.Get();
        db2.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        db2.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        db2.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cmd_->ResourceBarrier(1, &db2);
        D3D12_TEXTURE_COPY_LOCATION ddst = {}, dsrc = {};
        ddst.pResource = depth_rb.Get();
        ddst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        ddst.PlacedFootprint = dfp;
        dsrc.pResource = depth_.Get();
        dsrc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd_->CopyTextureRegion(&ddst, 0, 0, 0, &dsrc, nullptr);
        db2.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        db2.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        cmd_->ResourceBarrier(1, &db2);
    }

    // The sky-view table, for the CPU-to-GPU agreement check.
    ComPtr<ID3D12Resource> sky_rb;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT sfp = {};
    {
        const D3D12_RESOURCE_DESC sdsc = sky_view_tex_->GetDesc();
        UINT64 stotal = 0;
        device_->GetCopyableFootprints(&sdsc, 0, 1, 0, &sfp, nullptr, nullptr, &stotal);
        D3D12_RESOURCE_DESC sb = bd;
        sb.Width = stotal;
        hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &sb, D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr, IID_PPV_ARGS(&sky_rb));
        if (FAILED(hr)) { error = hr_text("CreateCommittedResource (sky readback)", hr); return false; }
        D3D12_RESOURCE_BARRIER t = {};
        t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        t.Transition.pResource = sky_view_tex_.Get();
        t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        t.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        t.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cmd_->ResourceBarrier(1, &t);
        D3D12_TEXTURE_COPY_LOCATION sd = {}, ss = {};
        sd.pResource = sky_rb.Get();
        sd.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        sd.PlacedFootprint = sfp;
        ss.pResource = sky_view_tex_.Get();
        ss.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd_->CopyTextureRegion(&sd, 0, 0, 0, &ss, nullptr);
        t.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        t.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        cmd_->ResourceBarrier(1, &t);
    }

    // The clouds' shadow map, for the report's sunlit share.
    ComPtr<ID3D12Resource> cs_rb;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT cfp = {};
    if (clouds_on_ && clouds_.ready() && clouds_.shadow_ready()) {
        ID3D12Resource* cst = clouds_.shadow_texture();
        const D3D12_RESOURCE_DESC cdsc = cst->GetDesc();
        UINT64 ctotal = 0;
        device_->GetCopyableFootprints(&cdsc, 0, 1, 0, &cfp, nullptr, nullptr, &ctotal);
        D3D12_RESOURCE_DESC cb = bd;
        cb.Width = ctotal;
        if (SUCCEEDED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cb, D3D12_RESOURCE_STATE_COPY_DEST,
                                                       nullptr, IID_PPV_ARGS(&cs_rb)))) {
            D3D12_RESOURCE_BARRIER t = {};
            t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            t.Transition.pResource = cst;
            t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            t.Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            t.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd_->ResourceBarrier(1, &t);
            D3D12_TEXTURE_COPY_LOCATION cd = {}, cs = {};
            cd.pResource = cs_rb.Get();
            cd.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            cd.PlacedFootprint = cfp;
            cs.pResource = cst;
            cs.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            cmd_->CopyTextureRegion(&cd, 0, 0, 0, &cs, nullptr);
            std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
            cmd_->ResourceBarrier(1, &t);
        }
    }

    // The exposure meter: what the histogram saw and what it chose.
    ComPtr<ID3D12Resource> meter_rb;
    {
        D3D12_RESOURCE_DESC mb = bd;
        mb.Width = 256 * 4 + 4 * 16;
        hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &mb, D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr, IID_PPV_ARGS(&meter_rb));
        if (FAILED(hr)) { error = hr_text("CreateCommittedResource (meter readback)", hr); return false; }
        ID3D12Resource* src_m[2] = {lumhist_.Get(), expo_.Get()};
        const UINT64 off[2] = {0, 256 * 4};
        const UINT64 len[2] = {256 * 4, 4 * 16};
        for (int k = 0; k < 2; ++k) {
            D3D12_RESOURCE_BARRIER t = {};
            t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            t.Transition.pResource = src_m[k];
            t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            t.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            t.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd_->ResourceBarrier(1, &t);
            cmd_->CopyBufferRegion(meter_rb.Get(), off[k], src_m[k], 0, len[k]);
            t.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            t.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cmd_->ResourceBarrier(1, &t);
        }
    }

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = readback.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = targets_[back_].Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    cmd_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmd_->ResourceBarrier(1, &b);

    cmd_->Close();
    ID3D12CommandList* lists[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    wait_for_gpu();

    void* mapped = nullptr;
    D3D12_RANGE range = {0, static_cast<SIZE_T>(total)};
    hr = readback->Map(0, &range, &mapped);
    if (FAILED(hr)) { error = hr_text("Map (readback)", hr); return false; }

    // R8G8B8A8 to packed BGR. The row pitch is aligned to 256 bytes and is
    // almost never the image width, so rows are copied one at a time.
    std::vector<unsigned char> bgr(static_cast<size_t>(width_) * height_ * 3);
    const unsigned char* base = static_cast<const unsigned char*>(mapped);
    for (UINT y = 0; y < height_; ++y) {
        const unsigned char* s = base + static_cast<size_t>(y) * fp.Footprint.RowPitch;
        unsigned char* d = &bgr[static_cast<size_t>(y) * width_ * 3];
        for (UINT x = 0; x < width_; ++x) {
            d[x * 3 + 0] = s[x * 4 + 2];
            d[x * 3 + 1] = s[x * 4 + 1];
            d[x * 3 + 2] = s[x * 4 + 0];
        }
    }
    D3D12_RANGE none = {0, 0};
    readback->Unmap(0, &none);

    // The sky table against the CPU's own march of the same texels: a grid
    // of 16 x 12, at the GPU's 30 steps. Half floats read back, so anything
    // under 0.1% is the storage, not the model.
    sky_check_ = SkyCheck();
    {
        unsigned char* sp = nullptr;
        if (SUCCEEDED(sky_rb->Map(0, nullptr, reinterpret_cast<void**>(&sp)))) {
            auto h2f = [](unsigned short h) {
                const unsigned e = (h >> 10) & 31u, m = h & 1023u;
                if (e == 0) return float(m) / 16777216.0f;
                return std::ldexp(float(m | 1024u), int(e) - 25);
            };
            double sum = 0.0;
            for (int gy = 0; gy < 12; ++gy) {
                for (int gx = 0; gx < 16; ++gx) {
                    const int x = (gx * kAtmSkyW) / 16 + 5, y = (gy * kAtmSkyH) / 12 + 4;
                    const unsigned short* px = reinterpret_cast<const unsigned short*>(
                        sp + size_t(sfp.Offset) + size_t(y) * sfp.Footprint.RowPitch) + size_t(x) * 4;
                    const float g = 0.2126f * h2f(px[0]) + 0.7152f * h2f(px[1]) + 0.0722f * h2f(px[2]);
                    float dir[3], c[3];
                    Sky::sky_texel_dir(x, y, sky_frame_.cam_alt_km, dir);
                    sky_.radiance(sky_frame_, sky_frame_.cam_alt_km, dir, c, 30);
                    const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                    if (l <= 1e-6f) continue;
                    const float rel = std::fabs(g - l) / l;
                    sum += rel;
                    ++sky_check_.texels;
                    if (rel > sky_check_.worst_rel) {
                        sky_check_.worst_rel = rel;
                        sky_check_.worst_at[0] = float(x);
                        sky_check_.worst_at[1] = float(y);
                    }
                }
            }
            sky_check_.mean_rel = sky_check_.texels ? float(sum / sky_check_.texels) : 0.0f;
            sky_check_.valid = sky_check_.texels > 0;
            D3D12_RANGE nr = {0, 0};
            sky_rb->Unmap(0, &nr);
        }
    }

    cloud_shadow_report_ = CloudShadowReport();
    if (cs_rb) {
        unsigned char* cp = nullptr;
        if (SUCCEEDED(cs_rb->Map(0, nullptr, reinterpret_cast<void**>(&cp)))) {
            auto h2f = [](unsigned short h) {
                const unsigned e = (h >> 10) & 31u, m = h & 1023u;
                if (e == 0) return float(m) / 16777216.0f;
                return std::ldexp(float(m | 1024u), int(e) - 25);
            };
            double sum = 0.0;
            size_t lit = 0, n = 0;
            std::vector<float> vals;
            vals.reserve(size_t(cfp.Footprint.Width) * cfp.Footprint.Height);
            for (UINT y = 0; y < cfp.Footprint.Height; ++y) {
                const unsigned short* row = reinterpret_cast<const unsigned short*>(
                    cp + size_t(cfp.Offset) + size_t(y) * cfp.Footprint.RowPitch);
                for (UINT x = 0; x < cfp.Footprint.Width; ++x) {
                    const float v = h2f(row[x]);
                    sum += v;
                    lit += v > 0.5f ? 1 : 0;
                    ++n;
                    vals.push_back(v);
                }
            }
            if (n) {
                cloud_map_ = vals;
                std::sort(vals.begin(), vals.end());
                const float q[5] = {0.1f, 0.25f, 0.5f, 0.75f, 0.9f};
                for (int k = 0; k < 5; ++k) cloud_shadow_report_.pct[k] = vals[size_t(q[k] * float(n - 1))];
                cloud_shadow_report_.valid = true;
                cloud_shadow_report_.sunlit = float(double(lit) / double(n));
                cloud_shadow_report_.mean_t = float(sum / double(n));
            }
            D3D12_RANGE nr = {0, 0};
            cs_rb->Unmap(0, &nr);
        }
    }

    exposure_report_ = ExposureReport();
    {
        void* mp = nullptr;
        if (SUCCEEDED(meter_rb->Map(0, nullptr, &mp))) {
            const unsigned* bins = static_cast<const unsigned*>(mp);
            const float* st = reinterpret_cast<const float*>(static_cast<const unsigned char*>(mp) + 256 * 4);
            exposure_report_.bins.assign(bins, bins + 256);
            exposure_report_.adapted_log2 = st[0];
            exposure_report_.exposure = st[1];
            exposure_report_.ev100 = st[2];
            exposure_report_.target_log2 = st[3];
            exposure_report_.lo_nits = st[4];
            exposure_report_.hi_nits = st[5];
            exposure_report_.metered = st[6];
            exposure_report_.valid = st[7] > 0.5f;
            exposure_report_.dof_focus = st[12];
            exposure_report_.dof_target = st[13];
            exposure_report_.dof_samples = st[14];
            meter_rb->Unmap(0, &none);
        }
    }

    // Holes below the horizon, both ways. A pixel is below the horizon if
    // its view ray points more than ~1 degree under it: rays nearer the
    // horizon can pass over the rim of the world legitimately.
    {
        cracks_ = CrackCount();
        const float* dbase = nullptr;
        const unsigned char* hb0 = nullptr;
        const unsigned char* hb1 = nullptr;
        D3D12_RANGE drange = {0, static_cast<SIZE_T>(dtotal)};
        hdr_rb[0]->Map(0, nullptr, reinterpret_cast<void**>(const_cast<unsigned char**>(&hb0)));
        hdr_rb[1]->Map(0, nullptr, reinterpret_cast<void**>(const_cast<unsigned char**>(&hb1)));
        // Half floats: the clear values, as the targets hold them.
        auto half = [](unsigned short h) {
            const unsigned e = (h >> 10) & 31u, m = h & 1023u;
            const float s = (h & 0x8000u) ? -1.0f : 1.0f;
            if (e == 0) return s * float(m) / 16777216.0f;
            return s * std::ldexp(float(m | 1024u), int(e) - 25);
        };
        if (hb0 && hb1 &&
            SUCCEEDED(depth_rb->Map(0, &drange, reinterpret_cast<void**>(const_cast<float**>(&dbase))))) {
            // The scene's own targets, at the RENDER size.
            for (UINT y = 0; y < rh_; ++y) {
                const float ny = 1.0f - (float(y) + 0.5f) / float(rh_) * 2.0f;
                const float* drow = reinterpret_cast<const float*>(
                    reinterpret_cast<const unsigned char*>(dbase) + size_t(y) * dfp.Footprint.RowPitch);
                const unsigned short* drow_h = reinterpret_cast<const unsigned short*>(hb0 + size_t(y) * hfp.Footprint.RowPitch);
                const unsigned short* arow_h = reinterpret_cast<const unsigned short*>(hb1 + size_t(y) * hfp.Footprint.RowPitch);
                for (UINT x = 0; x < rw_; ++x) {
                    const float nx = (float(x) + 0.5f) / float(rw_) * 2.0f - 1.0f;
                    float dir[3];
                    for (int k = 0; k < 3; ++k) {
                        dir[k] = view.cam_fwd[k] + view.cam_right[k] * nx * view.tan_half_fov * view.aspect +
                                 view.cam_up[k] * ny * view.tan_half_fov;
                    }
                    const unsigned short* amb = arow_h + x * 4;
                    if (drow[x] < 1.0f) {
                        ++cracks_.drawn;
                        // Exactly zero, not merely dim: the reader was told
                        // its ambient is nothing, which is a different fact
                        // from a surface that is honestly dark.
                        if (half(amb[0]) <= 0.0f && half(amb[1]) <= 0.0f && half(amb[2]) <= 0.0f)
                            ++cracks_.dark_ambient;
                    }
                    const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    if (dir[1] / dl > -0.0175f) continue;
                    ++cracks_.below_horizon;
                    const bool d = drow[x] >= 1.0f;
                    cracks_.by_depth += d;
                    // Nothing drawn: far depth, no direct light, ambient still the sky clear.
                    const unsigned short* dp = drow_h + x * 4;
                    const unsigned short* ap = arow_h + x * 4;
                    const bool clear = d && dp[0] == 0 && dp[1] == 0 && dp[2] == 0 &&
                                       half(ap[3]) == kSkyClearA && ap[0] == 0 && ap[1] == 0 && ap[2] == 0;
                    cracks_.undrawn += clear;
                    if (clear && cracks_.where.size() < 200) cracks_.where.push_back(std::make_pair(int(x), int(y)));
                }
            }
            D3D12_RANGE dnone = {0, 0};
            depth_rb->Unmap(0, &dnone);
        }
        if (hb0) hdr_rb[0]->Unmap(0, nullptr);
        if (hb1) hdr_rb[1]->Unmap(0, nullptr);
    }

    if (!write_bmp(path, static_cast<int>(width_), static_cast<int>(height_), bgr.data())) {
        error = std::string("could not write ") + path;
        return false;
    }
    return true;
}

// Evaluated here in C++ from the same header the kernel compiles as HLSL. If
// these two ever disagree beyond tolerance, the dialect has drifted and M1 is
// in trouble -- which is the thing ADR-001 says to check by tolerance and
// never by hash.
bool Renderer::check_against_field(float& max_err, float& mean_err, UINT& checked) {
    max_err = 0.0f;
    mean_err = 0.0f;
    checked = 0;
    const UINT n = mesher_.slot_vertex_count(0);
    std::vector<MeshVertex> verts;
    if (!mesher_.read_vertices(0, n, verts)) return false;
    ChunkKey key;
    const bool have_key = streamer_.key_of_slot(0, key);
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float voxel = 0.0f;
    if (have_key) {
        const float S = lod_chunk_size(key.lod);
        origin[0] = float(key.x) * S;
        origin[1] = float(key.y) * S;
        origin[2] = float(key.z) * S;
        voxel = lod_voxel(key.lod);
    }

    double sum = 0.0;
    for (size_t i = 0; i < verts.size(); ++i) {
        // The skirt is off the isosurface on purpose; measuring it here would
        // report the skirt depth and hide everything smaller.
        if (is_skirt_vertex(verts[i].nrm)) continue;
        const float d = world_.density(verts[i].pos[0], verts[i].pos[1],
                                       verts[i].pos[2]);
        const float a = d < 0.0f ? -d : d;
        if (a > max_err) max_err = a;
        sum += a;
        ++checked;
    }
    if (checked) mean_err = static_cast<float>(sum / checked);
    return true;
}

void Renderer::drain_debug_messages(const char* path) {
    FILE* f = std::fopen(path, "w");
    if (!f) return;
    if (!info_queue_) {
        std::fprintf(f, "no info queue: the debug layer is not enabled\n");
        std::fclose(f);
        return;
    }
    const UINT64 n = info_queue_->GetNumStoredMessages();
    std::fprintf(f, "%llu validation messages\n", static_cast<unsigned long long>(n));
    for (UINT64 i = 0; i < n; ++i) {
        SIZE_T len = 0;
        info_queue_->GetMessage(i, nullptr, &len);
        std::vector<char> buf(len);
        D3D12_MESSAGE* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (SUCCEEDED(info_queue_->GetMessage(i, m, &len))) {
            std::fprintf(f, "[%d] %s\n", int(m->Severity), m->pDescription);
        }
    }
    std::fclose(f);
}

void Renderer::dump_draw_args(const char* path) {
    FILE* f = std::fopen(path, "w");
    if (!f) return;
    std::vector<UINT> a;
    mesher_.read_draw_args(0, kSlots, a);
    UINT nonzero = 0, total = 0, biggest = 0, biggest_slot = 0;
    for (size_t s = 0; s * 5 + 4 < a.size(); ++s) {
        const UINT n = a[s * 5 + 0];
        if (!n) continue;
        ++nonzero;
        total += n;
        if (n > biggest) { biggest = n; biggest_slot = UINT(s); }
    }
    std::fprintf(f, "slots with a non-empty draw: %u of %u\n", nonzero, kSlots);
    std::fprintf(f, "indices across all draws: %u (%u triangles)\n", total, total / 3);
    std::fprintf(f, "biggest slot %u with %u indices\n", biggest_slot, biggest);
    std::fprintf(f, "\nslot  idxcount inst startidx basevtx startinst\n");
    UINT shown = 0;
    for (size_t s = 0; s * 5 + 4 < a.size() && shown < 12; ++s) {
        if (!a[s * 5 + 0]) continue;
        ++shown;
        std::fprintf(f, "%4zu  %8u %4u %8u %7u %9u\n", s,
                     a[s*5+0], a[s*5+1], a[s*5+2], a[s*5+3], a[s*5+4]);
    }
    std::fclose(f);
}

void Renderer::band_report(const char* path) const {
    FILE* f = std::fopen(path, "w");
    if (!f) return;

    std::fprintf(f, "Residency cost per column, and whether the band actually\n"
                    "contains the surface. The band samples 5x5 (9x9 at LOD 7); this checks it\n"
                    "against 17x17, at every level.\n\n");
    std::fprintf(f, "%-5s %-9s %9s %9s %9s %9s\n",
                 "LOD", "column", "band", "relief", "chunks", "worst miss");

    double total_chunks = 0.0;
    double worst_miss_any = -1.0e9;

    for (int lod = 0; lod < kLodCount; ++lod) {
        const float S = lod_chunk_size(lod);
        double band_sum = 0.0, relief_sum = 0.0, chunk_sum = 0.0;
        double worst_miss = -1.0e9;
        int columns = 0;

        // Seven columns a side is the ring this level actually keeps.
        for (int cz = -kRingHalf; cz <= kRingHalf; ++cz) {
            for (int cx = -kRingHalf; cx <= kRingHalf; ++cx) {
                const float x0 = float(cx) * S, z0 = float(cz) * S;
                const float x1 = x0 + S, z1 = z0 + S;

                float lo = 0.0f, hi = 0.0f;
                world_.column_band(x0, z0, x1, z1, lo, hi);

                float tmn = 1.0e9f, tmx = -1.0e9f;
                for (int j = 0; j <= 16; ++j) {
                    for (int i = 0; i <= 16; ++i) {
                        const float x = x0 + (x1 - x0) * float(i) / 16.0f;
                        const float z = z0 + (z1 - z0) * float(j) / 16.0f;
                        const float h = world_.height(x, z);
                        if (h < tmn) tmn = h;
                        if (h > tmx) tmx = h;
                    }
                }

                // Positive means the true surface escaped the band -- the one
                // failure that hides ground. Negative is spare room.
                const double miss = double(tmn) - double(lo) < double(hi) - double(tmx)
                                        ? double(lo) - double(tmn)
                                        : double(tmx) - double(hi);
                const double over = double(lo) - double(tmn) > double(tmx) - double(hi)
                                        ? double(lo) - double(tmn)
                                        : double(tmx) - double(hi);
                (void)miss;
                if (over > worst_miss) worst_miss = over;

                band_sum += double(hi - lo);
                relief_sum += double(tmx - tmn);
                chunk_sum += double(int((hi - lo) / S) + 1);
                ++columns;
            }
        }

        std::fprintf(f, "%-5d %7.1f m %7.1f m %7.1f m %9.1f %8.2f m\n",
                     lod, S, band_sum / columns, relief_sum / columns,
                     chunk_sum / columns, worst_miss);
        total_chunks += chunk_sum;
        if (worst_miss > worst_miss_any) worst_miss_any = worst_miss;
    }

    // The table above samples columns around the ORIGIN, and the origin is a
    // gentle plain -- relief 1.8 m over a 16 m column. That is the FRIENDLY
    // case for a margin rule that scales with the relief the samples happen to
    // see, so passing there says very little. This second pass walks out
    // across the disc, where the continent mask, the mountains and the river
    // gorges are, and reports the worst case rather than the local one.
    std::fprintf(f, "\nThe same question away from the origin, which is a plain.\n");
    std::fprintf(f, "%-5s %12s %12s %s\n", "LOD", "worst miss", "at radius", "verdict");

    double worst_any = -1.0e9;
    int    worst_lod = -1;
    float  worst_x = 0.0f, worst_z = 0.0f;

    for (int lod = 0; lod < kLodCount; ++lod) {
        const float S = lod_chunk_size(lod);
        double worst = -1.0e9;
        float at_r = 0.0f, at_x = 0.0f, at_z = 0.0f;

        // Rings out to the rim. 16 directions, so the sampling is not aligned
        // to the chunk grid and does not keep landing on the same phase.
        static const float kRadii[] = {0.0f, 500.0f, 1500.0f, 3000.0f, 5000.0f,
                                       7000.0f, 8500.0f, 9500.0f};
        for (int ri = 0; ri < 8; ++ri) {
            const int spokes = ri == 0 ? 1 : 16;
            for (int sp = 0; sp < spokes; ++sp) {
                const float a = 6.2831853f * float(sp) / float(spokes) + 0.37f;
                const float px = kRadii[ri] * std::cos(a);
                const float pz = kRadii[ri] * std::sin(a);

                const float x0 = std::floor(px / S) * S;
                const float z0 = std::floor(pz / S) * S;
                const float x1 = x0 + S, z1 = z0 + S;

                float lo = 0.0f, hi = 0.0f;
                world_.column_band(x0, z0, x1, z1, lo, hi);

                float tmn = 1.0e9f, tmx = -1.0e9f;
                for (int j = 0; j <= 16; ++j) {
                    for (int i = 0; i <= 16; ++i) {
                        const float x = x0 + (x1 - x0) * float(i) / 16.0f;
                        const float z = z0 + (z1 - z0) * float(j) / 16.0f;
                        const float h = world_.height(x, z);
                        if (h < tmn) tmn = h;
                        if (h > tmx) tmx = h;
                    }
                }
                const double over = double(lo) - double(tmn) > double(tmx) - double(hi)
                                        ? double(lo) - double(tmn)
                                        : double(tmx) - double(hi);
                if (over > worst) {
                    worst = over;
                    at_r = kRadii[ri];
                    at_x = x0; at_z = z0;
                }
            }
        }

        std::fprintf(f, "%-5d %10.2f m %10.0f m %s\n", lod, worst, at_r,
                     worst > 0.0 ? "GROUND HIDDEN" : "contained");
        if (worst > worst_any) {
            worst_any = worst;
            worst_lod = lod;
            worst_x = at_x; worst_z = at_z;
        }
    }

    std::fprintf(f, "\nworst over the whole disc: %.2f m at LOD %d, column (%.0f, %.0f)\n",
                 worst_any, worst_lod, worst_x, worst_z);
    std::fprintf(f, "  %s\n", worst_any > 0.0
                     ? "POSITIVE: the band hides ground somewhere. The margin rule is wrong."
                     : "still negative everywhere, so the margin rule holds off the plain too.");

    std::fprintf(f, "\nchunks the whole clipmap wants: %.0f, against a pool of %u.\n"
                    "Most of them hold no surface and give their slot straight\n"
                    "back, so the pool is not what this number compares against\n"
                    "-- a flight measures the slots actually held.\n",
                 total_chunks, kSlots);
    std::fprintf(f, "worst the surface escapes the band, over every level: %.2f m\n",
                 worst_miss_any);
    std::fprintf(f, "  (negative is spare room; positive is ground the band hides)\n");
    std::fclose(f);
}

namespace {

// -grad, normalised. The sign is the one invariant 2's note is about: density
// grows into the rock, so the outward normal is MINUS the gradient.
void cpu_normal(const WorldGpu& w, float x, float y, float z, float voxel,
                float arm, float out[3]) {
    const float dx = w.density(x + arm, y, z, voxel) - w.density(x - arm, y, z, voxel);
    const float dy = w.density(x, y + arm, z, voxel) - w.density(x, y - arm, z, voxel);
    const float dz = w.density(x, y, z + arm, voxel) - w.density(x, y, z - arm, voxel);
    const double len = std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz);
    if (len < 1e-20) { out[0] = 0.0f; out[1] = 1.0f; out[2] = 0.0f; return; }
    out[0] = float(-dx / len);
    out[1] = float(-dy / len);
    out[2] = float(-dz / len);
}

double angle_between(const float a[3], const float b[3]) {
    double d = double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2];
    if (d > 1.0) d = 1.0;
    if (d < -1.0) d = -1.0;
    // acos is fine here: this is a metric, downstream of the golden hash on
    // the tools side of invariant 9's line.
    return std::acos(d) * 57.29577951308232;
}

}  // namespace

void Renderer::normal_check(const char* path) {
    if (!ready_) return;
    FILE* f = std::fopen(path, "w");
    if (!f) return;

    std::fprintf(f, "field_normal takes a central difference with a half-voxel\n");
    std::fprintf(f, "arm. This compares every stored normal against the CPU\n");
    std::fprintf(f, "gradient at a 0.25 m arm -- the surface's actual normal --\n");
    std::fprintf(f, "and, as a control, against the CPU at the SAME arm the\n");
    std::fprintf(f, "shader used. A large first column with a small second one\n");
    std::fprintf(f, "means the formula is wrong, not the GPU.\n\n");
    std::fprintf(f, "%-8s %7s %9s %9s %9s %9s\n", "voxel", "verts",
                 "mean err", "worst", "facing away", "vs control");

    static const float kVoxels[] = {0.5f, 2.0f, 8.0f, 32.0f, 64.0f};
    const float surface = world_.height(0.0f, 0.0f);

    for (int vi = 0; vi < 5; ++vi) {
        const float voxel = kVoxels[vi];
        const float span = voxel * float(kChunkCells);
        const float origin[3] = {-span * 0.5f, surface - span * 0.5f, -span * 0.5f};

        allocators_[frame_]->Reset();
        cmd_->Reset(allocators_[frame_].Get(), nullptr);
        mesher_.record_to_compute(cmd_.Get());
        mesher_.begin_frame_bricks(UINT(frame_));
        mesher_.record_mesh(cmd_.Get(), 0, origin, voxel, 0, 0);
        mesher_.record_counter_copy(cmd_.Get());
        mesher_.record_vertex_copy(cmd_.Get());
        mesher_.record_to_draw(cmd_.Get());
        cmd_->Close();
        ID3D12CommandList* ls[] = {cmd_.Get()};
        queue_->ExecuteCommandLists(1, ls);
        wait_for_gpu();

        UINT nv = 0, ni = 0;
        mesher_.slot_counts(0, nv, ni);
        std::vector<MeshVertex> verts;
        if (!mesher_.read_vertices(0, nv, verts) || verts.empty()) {
            std::fprintf(f, "%-8.1f %7s  (no surface in this chunk)\n", voxel, "-");
            continue;
        }

        double sum = 0.0, worst = 0.0, ctl_worst = 0.0;
        int away = 0, counted = 0;
        float worst_at[3] = {0.0f, 0.0f, 0.0f};
        for (size_t i = 0; i < verts.size(); i += 3) {
            const MeshVertex& v = verts[i];
            // The skirt is off the isosurface on purpose, and its normal is
            // the surface vertex's at half length.
            if (is_skirt_vertex(v.nrm)) continue;

            float truth[3], control[3];
            cpu_normal(world_, v.pos[0], v.pos[1], v.pos[2], voxel, 0.25f, truth);
            cpu_normal(world_, v.pos[0], v.pos[1], v.pos[2], voxel, 0.5f * voxel, control);

            const double err = angle_between(v.nrm, truth);
            const double ctl = angle_between(v.nrm, control);
            if (err > 90.0) ++away;
            if (err > worst) {
                worst = err;
                worst_at[0] = v.pos[0]; worst_at[1] = v.pos[1]; worst_at[2] = v.pos[2];
            }
            if (ctl > ctl_worst) ctl_worst = ctl;
            sum += err;
            ++counted;
        }
        if (counted == 0) { std::fprintf(f, "%-8.1f (all lip)\n", voxel); continue; }

        std::fprintf(f, "%-8.1f %7d %7.1f deg %6.1f deg %7.1f%% %6.1f deg\n",
                     voxel, counted, sum / counted, worst,
                     100.0 * double(away) / double(counted), ctl_worst);
        if (vi == 4) {
            std::fprintf(f, "\n  worst at (%.0f, %.0f, %.0f)\n",
                         worst_at[0], worst_at[1], worst_at[2]);
        }
    }

    std::fprintf(f, "\n'facing away' is the share of normals more than 90 deg\n");
    std::fprintf(f, "from the surface's own -- lit as though the surface faced\n");
    std::fprintf(f, "the other way, which is what a black polygon in daylight is.\n");
    std::fclose(f);
}

bool Renderer::probe_field(const float origin[3], float voxel, const char* path,
                           std::string& error) {
    if (!ready_) { error = "renderer not initialised"; return false; }

    // Written BEFORE any GPU work: a hung device takes the process with it,
    // and the numbers that caused the hang are the ones worth having.
    {
        const WorldConstants& c = world_.constants();
        const worldgen::SeedWorld& sw = world_.world();
        if (FILE* f = std::fopen(path, "w")) {
            std::fprintf(f, "cells %d over %d x %d buckets of %.1f m\n",
                         c.cell_count, c.cell_buckets, c.cell_buckets,
                         c.cell_bucket_size);
            std::fprintf(f, "biomes %d, radius %.1f, continent octaves %d\n",
                         c.biome_count, c.radius, c.continent_octaves);
            std::fprintf(f, "rivers: %d x %d bins of %.1f m\n",
                         c.river_grid, c.river_grid, c.river_bin_size);
            std::fprintf(f, "entrances: %d x %d bins of %.1f m\n",
                         c.entrance_grid, c.entrance_grid, c.entrance_bin_size);
            size_t worst = 0;
            for (size_t i = 0; i < sw.lookup.buckets.size(); ++i)
                if (sw.lookup.buckets[i].size() > worst)
                    worst = sw.lookup.buckets[i].size();
            std::fprintf(f, "fullest bucket holds %zu cells\n", worst);
            int maxoct = 0;
            for (size_t i = 0; i < world_.table().size(); ++i)
                if (world_.table()[i].octaves > maxoct)
                    maxoct = world_.table()[i].octaves;
            std::fprintf(f, "largest biome octave count %d\n\n", maxoct);
            std::fclose(f);
        }
    }

    allocators_[frame_]->Reset();
    cmd_->Reset(allocators_[frame_].Get(), nullptr);
    mesher_.record_to_compute(cmd_.Get());
    mesher_.begin_frame_bricks(UINT(frame_));
    mesher_.record_mesh(cmd_.Get(), 0, origin, voxel, 0, 0);
    mesher_.record_density_copy(cmd_.Get());
    mesher_.record_counter_copy(cmd_.Get());
    mesher_.record_to_draw(cmd_.Get());
    cmd_->Close();
    ID3D12CommandList* lists[] = {cmd_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    wait_for_gpu();

    const float* gpu = mesher_.mapped_density();
    if (!gpu) {
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "could not map the density readback: Map 0x%08lx, "
                      "device removed 0x%08lx",
                      (unsigned long)mesher_.last_map_hr(),
                      (unsigned long)device_->GetDeviceRemovedReason());
        error = buf;
        return false;
    }

    const worldgen::SeedWorld& w = world_.world();
    const worldgen::WorldParams& wp = world_.params();
    const worldgen::ArchetypeTable& tbl = world_.table();

    double worst = 0.0, sum = 0.0;
    int n = 0, gpu_rock = 0, gpu_air = 0, cpu_rock = 0, cpu_air = 0;
    float gmin = 1e30f, gmax = -1e30f, cmin = 1e30f, cmax = -1e30f;
    float worst_at[3] = {0.0f, 0.0f, 0.0f};
    float worst_pair[2] = {0.0f, 0.0f};

    for (UINT k = 0; k < kChunkCorners; k += 4) {
        for (UINT j = 0; j < kChunkCorners; j += 4) {
            for (UINT i = 0; i < kChunkCorners; i += 4) {
                const float x = origin[0] + float(i) * voxel;
                const float y = origin[1] + float(j) * voxel;
                const float z = origin[2] + float(k) * voxel;
                const float g = gpu[(k * kChunkCorners + j) * kChunkCorners + i];
                const float c = worldgen::terrain_density(w, wp, tbl, x, y, z, voxel);
                if (g > 0.0f) ++gpu_rock; else ++gpu_air;
                if (c > 0.0f) ++cpu_rock; else ++cpu_air;
                if (g < gmin) gmin = g;
                if (g > gmax) gmax = g;
                if (c < cmin) cmin = c;
                if (c > cmax) cmax = c;
                const double d = double(g) - double(c);
                const double a = d < 0.0 ? -d : d;
                if (a > worst) {
                    worst = a;
                    worst_at[0] = x; worst_at[1] = y; worst_at[2] = z;
                    worst_pair[0] = g; worst_pair[1] = c;
                }
                sum += a;
                ++n;
            }
        }
    }
    mesher_.unmap_density();

    UINT verts = 0, inds = 0;
    mesher_.slot_counts(0, verts, inds);

    if (FILE* f = std::fopen(path, "a")) {
        std::fprintf(f, "one chunk at (%.1f, %.1f, %.1f), voxel %.2f m\n\n",
                     origin[0], origin[1], origin[2], voxel);
        std::fprintf(f, "GPU density over %d sampled corners: %.3f .. %.3f"
                        " (%d rock, %d air)\n", n, gmin, gmax, gpu_rock, gpu_air);
        std::fprintf(f, "CPU density over the same corners:   %.3f .. %.3f"
                        " (%d rock, %d air)\n", cmin, cmax, cpu_rock, cpu_air);
        std::fprintf(f, "\nworst disagreement: %.6f at (%.1f, %.1f, %.1f)\n",
                     worst, worst_at[0], worst_at[1], worst_at[2]);
        std::fprintf(f, "  GPU said %.4f, CPU said %.4f\n", worst_pair[0], worst_pair[1]);
        std::fprintf(f, "mean disagreement: %.6f\n", n ? sum / n : 0.0);
        std::fprintf(f, "\nthe chunk meshed to %u vertices and %u indices\n", verts, inds);
        std::fclose(f);
    }
    return true;
}

bool Renderer::save_edits(const char* path, std::string& error) const {
    return edits_.save(path, world_.field_id(), error);
}

bool Renderer::load_edits(const char* path, std::string& error, bool& field_mismatch) {
    finish_async_dig(true);   // a crater in flight lands first, and is then replaced
    {
        auto lock = near_.sky_edit_lock();   // the flood's worker reads the edits
        if (!edits_.load(path, world_.field_id(), error, field_mismatch)) return false;
    }
    // Everything resident was meshed from terrain that has just changed, and
    // every lease points at pool contents that are now wrong.
    pager_.init(kMaxBricks);
    const float lo[3] = {-1.0e9f, -1.0e9f, -1.0e9f};
    const float hi[3] = {1.0e9f, 1.0e9f, 1.0e9f};
    streamer_.invalidate_box(lo, hi);
    foliage_.invalidate_all();
    undergrowth_.invalidate_all();
    near_.invalidate_all();
    return true;
}

// The field at the lattice points an edit asks about: on every core for a
// big dig (an 8 m one asks ~13 thousand), in place for a small one, where
// starting threads would cost more than it saves. Safe off the main thread:
// the field is a pure function of the world, which never changes.
std::function<void(const int*, size_t, float*)> Renderer::edit_base(bool background) const {
    return [this, background](const int* xyz, size_t n, float* out) {
        auto run = [this, xyz, out](size_t a, size_t b) {
            for (size_t k = a; k < b; ++k)
                out[k] = world_.density(float(xyz[3 * k]) * kEditVoxel, float(xyz[3 * k + 1]) * kEditVoxel,
                                        float(xyz[3 * k + 2]) * kEditVoxel, kEditVoxel);
        };
        unsigned nt = std::thread::hardware_concurrency();
        nt = nt ? nt : 4;
        // In the background, a quarter of the cores: on every one of them
        // the plan starved the frame it ran beside -- 50-63 ms where the
        // frames round it took 8 (--crater-test) -- and on half it still did,
        // one run in two. The render thread, the driver and the navmesh's,
        // trees' and flood's workers want the rest, and the plan has the
        // whole of the bolt's flash (1.2 s) to land in.
        if (background) nt = (std::max)(1u, nt / 4u);
        if (n < 256 || nt < 2) {
            run(0, n);
            return;
        }
        std::vector<std::thread> pool;
        const size_t per = (n + nt - 1) / nt;
        for (unsigned t = 0; t < nt; ++t) {
            const size_t a = size_t(t) * per, b = (std::min)(n, a + per);
            if (a < b) pool.emplace_back(run, a, b);
        }
        for (std::thread& t : pool) t.join();
    };
}

// Over this nothing the generator makes is rock, so a dig need not write the
// sky it passes through (edit_sphere, WorldGpu::air_above). BIOMES_DIG_SKY=1
// writes the sky as before: the A/B for the skip.
std::function<float(float, float, float, float)> Renderer::edit_air_above() const {
    static const bool write_sky = std::getenv("BIOMES_DIG_SKY") != nullptr;
    if (write_sky) return nullptr;
    return [this](float x0, float z0, float x1, float z1) { return world_.air_above(x0, z0, x1, z1); };
}

void Renderer::dig_done(const float lo[3], const float hi[3]) {
    for (int k = 0; k < 3; ++k) { last_dig_lo_[k] = lo[k]; last_dig_hi_[k] = hi[k]; }
    ++dig_serial_;
    streamer_.invalidate_box(lo, hi);
    undergrowth_.invalidate_box(lo, hi);
    foliage_.invalidate_box(lo, hi);
    near_.invalidate_box(lo, hi);
    shadows_changed(lo, hi);
    stats_.chunks_invalidated = streamer_.last_invalidated();
}

bool Renderer::dig(float x, float y, float z, float radius, float strength,
                   unsigned char material) {
    // A plan worked out against the store as it was must land before anything
    // else writes it, or its "what is there now" is stale.
    finish_async_dig(true);
    float lo[3], hi[3];
    {
        auto lock = near_.sky_edit_lock();   // the flood's worker reads the edits
        if (!edits_.edit_sphere(x, y, z, radius, strength, material, edit_base(), lo, hi, edit_air_above()))
            return false;
    }
    dig_done(lo, hi);
    return true;
}

bool Renderer::dig_async(float x, float y, float z, float radius, float strength, unsigned char material) {
    if (async_dig_.joinable()) return false;   // one at a time
    async_ready_ = false;
    async_ok_ = false;
    async_ms_ = 0.0;
    async_dig_ = std::thread([this, x, y, z, radius, strength, material]() {
        const auto t0 = std::chrono::steady_clock::now();
        // Reads only: the main thread writes nothing while this runs (dig()
        // and load_edits() wait for it), and the flood's worker only reads.
        async_ok_ = edits_.plan_sphere(x, y, z, radius, strength, material, edit_base(true), edit_air_above(),
                                       async_plan_);
        async_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        async_ready_ = true;
    });
    return true;
}

bool Renderer::prepare_dig(float x, float y, float z, float radius, float strength, unsigned char material) {
    if (!dig_async(x, y, z, radius, strength, material)) return false;
    async_hold_ = true;
    return true;
}

bool Renderer::commit_prepared_dig() {
    if (!async_hold_ || !async_dig_.joinable()) return false;
    async_hold_ = false;   // lands on the next finish_async_dig
    return true;
}

bool Renderer::finish_async_dig(bool wait) {
    if (!async_dig_.joinable()) return false;
    if (async_hold_) {
        if (!wait) return false;
        // A write is about to happen under a HELD plan: the plan describes
        // the store as it was, so it is thrown away, not landed (renderer.h).
        async_dig_.join();
        async_hold_ = false;
        async_plan_ = BrickStore::SpherePlan();
        ++held_discarded_;
        return false;
    }
    if (!wait && !async_ready_.load()) return false;
    async_dig_.join();
    if (!async_ok_) return false;
    const auto t0 = std::chrono::steady_clock::now();
    {
        auto lock = near_.sky_edit_lock();
        edits_.apply(async_plan_);
    }
    async_apply_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    dig_done(async_plan_.lo, async_plan_.hi);
    async_plan_ = BrickStore::SpherePlan();
    return true;
}

// NO GRASS THROUGH A FLOOR (ADR-009 decision 8, phase 3). The bake's
// `bare` mask is already how the player's edits and the forage plants
// keep a column clear; a building is the third thing standing on the
// ground, and the hook was sitting there.
//
// ONLY WHAT STANDS ON THE GROUND BARES IT. The shader's rule is "a top
// at or above the ground less a metre", so reporting a piece's top
// unconditionally would stop a meadow under a roof four metres up and
// under a deck on posts -- which is ground a player can still walk on.
// So the LOW end of each column decides and the high end is what is
// reported. The ground is asked only for the columns that hold
// something, which in a world with no buildings is none of them: the
// whole function is an `any_in_box` off the build cell grid.
void Renderer::build_clear_tops(int sx0, int sz0, float* tops) {
    if (!structures_) return;
    const float x0 = float(sx0) * 0.5f, z0 = float(sz0) * 0.5f;
    const float lo[3] = {x0, -1.0e5f, z0}, hi[3] = {x0 + 16.0f, 1.0e5f, z0 + 16.0f};
    if (!structures_->any_in_box(lo, hi)) return;
    float blo[32 * 32], bhi[32 * 32];
    structures_->column_span(x0, z0, 0.5f, 32, blo, bhi);
    for (int i = 0; i < 32 * 32; ++i) {
        if (blo[i] > 1.0e29f) continue;
        const float x = x0 + (float(i % 32) + 0.5f) * 0.5f, z = z0 + (float(i / 32) + 0.5f) * 0.5f;
        if (blo[i] <= world_.height(x, z) + 1.0f) tops[i] = (std::max)(tops[i], bhi[i]);
    }
}

bool Renderer::undergrowth_drawn() const {
    return undergrowth_on_ && foliage_on_ && undergrowth_.ready() && mode_ != Mode::Wireframe;
}

// Whether a plant rooted at (x, y, z) has lost its ground: an edit reaching
// within a metre of it, or something built standing on it. grass_at's rules.
bool Renderer::undergrowth_blocked(float x, float y, float z) const {
    float top = 0.0f;
    if (edits_.brick_count() > 0 &&
        edits_.column_top(int(std::floor(x / kEditVoxel)), int(std::floor(z / kEditVoxel)), top) && top >= y - 1.0f)
        return true;
    if (!structures_) return false;
    const float lo[3] = {x - 0.25f, -1.0e5f, z - 0.25f}, hi[3] = {x + 0.25f, 1.0e5f, z + 0.25f};
    if (!structures_->any_in_box(lo, hi)) return false;
    float blo = 0.0f, bhi = 0.0f;
    structures_->column_span(x - 0.25f, z - 0.25f, 0.5f, 1, &blo, &bhi);
    return blo < 1.0e29f && blo <= y + 1.0f;
}

Undergrowth::Blow Renderer::strike_bush(uint64_t id, float damage, float push_x, float push_z) {
    const Undergrowth::Blow b = undergrowth_.strike(id, damage, push_x, push_z);
    if (b.gone) {
        const float r = b.radius + 0.5f;
        const float lo[3] = {b.foot[0] - r, b.foot[1] - 0.5f, b.foot[2] - r};
        const float hi[3] = {b.foot[0] + r, b.foot[1] + b.height + 0.5f, b.foot[2] + r};
        shadows_changed(lo, hi);
        foliage_.invalidate_box(lo, hi);
    }
    return b;
}

void Renderer::grass_at(float x, float z, float feet_y, float& height_m, float& density) const {
    height_m = 0.0f;
    density = 0.0f;
    if (!foliage_.ready()) return;
    const float h = world_.height(x, z);
    if (std::fabs(feet_y - h) > 0.5f) return;      // on a deck, in a pit, on a ledge, swimming
    float top = 0.0f;
    if (edits_.brick_count() > 0 &&
        edits_.column_top(int(std::floor(x / kEditVoxel)), int(std::floor(z / kEditVoxel)), top) && top >= h - 1.0f)
        return;                                       // dug or filled to the surface: bare
    if (structures_) {
        const float lo[3] = {x - 0.25f, -1.0e5f, z - 0.25f}, hi[3] = {x + 0.25f, 1.0e5f, z + 0.25f};
        if (structures_->any_in_box(lo, hi)) {
            float blo = 0.0f, bhi = 0.0f;
            structures_->column_span(x - 0.25f, z - 0.25f, 0.5f, 1, &blo, &bhi);
            if (blo < 1.0e29f && blo <= h + 1.0f) return;   // something built stands on it
        }
    }
    foliage_.grass_at(x, z, height_m, density);
}

void Renderer::shadows_changed(const float lo[3], const float hi[3]) {
    // The box as a sphere, against each shadowed light's own range. There
    // are at most kMaxShadowLights of them, so this needs no structure.
    float c[3];
    float r = 0.0f;
    for (int k = 0; k < 3; ++k) {
        c[k] = 0.5f * (lo[k] + hi[k]);
        const float h = 0.5f * (hi[k] - lo[k]);
        r += h * h;
    }
    r = std::sqrt(r);
    for (UINT s = 0; s < kMaxShadowLights; ++s) {
        ShadowSlot& sl = shadow_slots_[s];
        if (!sl.ready) continue;
        // The light's own range, which is where its faces reach.
        float range = 0.0f;
        for (const LocalLight& L : lights_)
            if (L.id == sl.light) { range = L.range; break; }
        if (torch_on_ && sl.light == 0u && range == 0.0f) range = 18.0f;
        const float dx = c[0] - sl.pos[0], dy = c[1] - sl.pos[1], dz = c[2] - sl.pos[2];
        const float reach = range + r;
        if (dx * dx + dy * dy + dz * dz <= reach * reach) sl.dirty = true;
    }
}

void Renderer::build_changed(const float lo[3], const float hi[3]) {
    // A wall put up or knocked down is cast by every light that can reach
    // it, and waiting up to four seconds for that to show is what the
    // timer used to mean (ADR-010 decision 8a).
    shadows_changed(lo, hi);
    // No `streamer_`: a piece is not in the field, so no terrain chunk
    // changes. And no `near_` either, since the building left the near
    // field and the sky-access flood (build_gi.h): the volume holds
    // nothing about a piece to forget, and the shader reads the boxes
    // fresh every frame.
    //
    // The build field does have something to forget, though, now that it
    // accumulates (ADR-010 decision 4): its history is the old world's.
    // The whole volume starts again rather than only the changed box's
    // cells, because a wall shadows a room far wider than itself and the
    // running mean puts it right within a few frames -- one noisy frame at
    // the moment of a click, which is a real event. The grass a floor bares
    // is the last of it.
    build_field_.invalidate();
    // AND THE SURFACE CACHE (docs/adr-012 phase 1). Its texels are a pure
    // function of the geometry, so this is the ONLY thing that can make one
    // stale -- there is no per-frame refresh to fall back on, which is what
    // makes the schedule a queue rather than an accumulator, and what makes
    // this call load-bearing rather than an optimisation.
    if (build_lm_.ready() && structures_) build_lm_.invalidate_box(*structures_, lo, hi);
    undergrowth_.invalidate_box(lo, hi);
    foliage_.invalidate_box(lo, hi);
}

namespace {
// The field at one lattice corner, as the LOD 0 mesher evaluates it there.
float lattice_density(const BrickStore& e, const WorldGpu& w, int vx, int vy, int vz) {
    float d = 0.0f;
    if (e.edited_at(vx, vy, vz, d)) return d;
    return w.density(float(vx) * kEditVoxel, float(vy) * kEditVoxel, float(vz) * kEditVoxel, kEditVoxel);
}
}  // namespace

float Renderer::edited_density(float x, float y, float z) const {
    const float fx = x / kEditVoxel, fy = y / kEditVoxel, fz = z / kEditVoxel;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy)), z0 = int(std::floor(fz));
    // Most of the world has no edit within a voxel: one field call, not eight.
    bool any = false;
    float tmp;
    for (int c = 0; c < 8 && !any; ++c)
        any = edits_.edited_at(x0 + (c & 1), y0 + ((c >> 1) & 1), z0 + ((c >> 2) & 1), tmp);
    if (!any) return world_.density(x, y, z, kEditVoxel);
    const float tx = fx - float(x0), ty = fy - float(y0), tz = fz - float(z0);
    float acc = 0.0f;
    for (int c = 0; c < 8; ++c) {
        const int ox = c & 1, oy = (c >> 1) & 1, oz = (c >> 2) & 1;
        const float wgt = (ox ? tx : 1.0f - tx) * (oy ? ty : 1.0f - ty) * (oz ? tz : 1.0f - tz);
        acc += wgt * lattice_density(edits_, world_, x0 + ox, y0 + oy, z0 + oz);
    }
    return acc;
}

bool Renderer::aim_terrain(const float from[3], const float dir[3], float reach,
                           float hit[3], float& dist) const {
    auto at = [&](float t) {
        return edited_density(from[0] + dir[0] * t, from[1] + dir[1] * t, from[2] + dir[2] * t);
    };
    float t0 = 0.0f;
    float d = at(0.0f);
    if (d > 0.0f) return false;   // the eye is in rock
    // Density is roughly metres to the surface in air, but layer 6's
    // overhangs make it no strict bound: half of it, capped at a metre and
    // never under 10 cm, so a 0.5 m feature is not stepped over.
    float t1 = -1.0f;
    for (float t = 0.0f; t < reach;) {
        const float step = (std::min)(1.0f, (std::max)(0.1f, -0.5f * d));
        t += step;
        if (t > reach) t = reach;
        d = at(t);
        if (d > 0.0f) { t1 = t; break; }
        t0 = t;
        if (t >= reach) break;
    }
    if (t1 < 0.0f) return false;
    for (int it = 0; it < 16; ++it) {
        const float tm = 0.5f * (t0 + t1);
        if (at(tm) > 0.0f) t1 = tm; else t0 = tm;
    }
    dist = t1;
    for (int k = 0; k < 3; ++k) hit[k] = from[k] + dir[k] * t1;
    return true;
}

bool Renderer::particle_stats(int& live, float& lo_y, float& hi_y, float& mean_speed) {
    live = 0; lo_y = 1e30f; hi_y = -1e30f; mean_speed = 0.0f;
    if (!particles_on_ || !particles_.ready()) return false;
    const Particles::Readback* p = particles_.map_readback();
    if (!p) return false;
    double sp = 0.0;
    for (UINT i = 0; i < particles_.pool_size(); ++i) {
        if (p[i].life <= 0.0f) continue;
        ++live;
        if (p[i].pos[1] < lo_y) lo_y = p[i].pos[1];
        if (p[i].pos[1] > hi_y) hi_y = p[i].pos[1];
        sp += std::sqrt(double(p[i].vel[0]) * p[i].vel[0] + double(p[i].vel[1]) * p[i].vel[1] +
                        double(p[i].vel[2]) * p[i].vel[2]);
    }
    if (live) mean_speed = float(sp / live);
    return true;
}

int Renderer::particle_live_kind(const char* id, const float centre[3], float radius) {
    if (!particles_on_ || !particles_.ready() || !id) return -1;
    const int k = particles_.table().find(id);
    if (k < 0) return -1;
    const Particles::Readback* p = particles_.map_readback();
    if (!p) return -1;
    int n = 0;
    for (UINT i = 0; i < particles_.pool_size(); ++i) {
        // The kind word carries on_hit's spent flag and the cut above it
        // (particle_common.hlsli); the kind itself is the low sixteen bits.
        if (p[i].life <= 0.0f || int(p[i].kind & 0xffffu) != k) continue;
        if (centre) {
            const float dx = p[i].pos[0] - centre[0], dy = p[i].pos[1] - centre[1],
                        dz = p[i].pos[2] - centre[2];
            if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        }
        ++n;
    }
    return n;
}

int Renderer::emit_particles(const char* id, const float pos[3], const float dir[3],
                             float radius, float size, int count) {
    if (!particles_on_ || !particles_.ready() || !id) return 0;
    const int k = particles_.table().find(id);
    if (k < 0) return 0;
    return particles_.emit(k, pos, dir, radius, size, count);
}

int Renderer::emit_jet(const char* id, const Particles::Jet& j) {
    if (!particles_on_ || !particles_.ready() || !id) return 0;
    const int k = particles_.table().find(id);
    return k < 0 ? 0 : particles_.emit_jet(k, j);
}

bool Renderer::pick_mushroom(const float eye[3], const float dir[3], const float hand[3], float reach) {
    if (!mushrooms_on_) return false;
    // Whatever the camera's ray meets first hides what is behind it.
    float hit[3], occ = 1e30f;
    if (!aim_terrain(eye, dir, 60.0f, hit, occ)) occ = 1e30f;
    return mushrooms_.pick(eye, dir, hand, reach, occ);
}

bool Renderer::aim_forage(const float eye[3], const float dir[3], const float hand[3], float reach,
                          Forage::Hit& out) {
    if (!forage_on_) return false;
    float hit[3], occ = 1e30f;
    if (!aim_terrain(eye, dir, 60.0f, hit, occ)) occ = 1e30f;
    return forage_.aim(eye, dir, hand, reach, occ, game_time_, out);
}

bool Renderer::aim_forage_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                                 Forage::Hit& out) {
    if (!forage_on_) return false;
    float hit[3], occ = 1e30f;
    if (!aim_terrain(eye, dir, 60.0f, hit, occ)) occ = 1e30f;
    return forage_.aim_strike(eye, dir, hand, reach, occ, game_time_, out);
}

float Renderer::ground_below(float x, float z, float from_y, bool with_edits) const {
    // The edited field, or the generated one alone (what stood there first).
    auto dens = [&](float y) {
        return with_edits ? edited_density(x, y, z) : world_.density(x, y, z, kEditVoxel);
    };
    // From half a metre over the base: air there unless something overhangs.
    float ya = from_y + 0.5f;
    float d = dens(ya);
    if (d > 0.0f) return from_y;
    const float floor_y = from_y - 200.0f;
    for (float y = ya; y > floor_y;) {
        const float step = (std::min)(1.0f, (std::max)(0.05f, -0.5f * d));
        y -= step;
        d = dens(y);
        if (d > 0.0f) {
            float yr = y;
            for (int it = 0; it < 12; ++it) {
                const float ym = 0.5f * (ya + yr);
                if (dens(ym) > 0.0f) yr = ym; else ya = ym;
            }
            return (std::min)(from_y, 0.5f * (ya + yr));
        }
        ya = y;
    }
    return from_y;
}

void Renderer::settle_trees(float time, bool settle) {
    const float dt = (sink_time_ < 0.0f || settle) ? 0.0f : (std::min)(0.1f, (std::max)(0.0f, time - sink_time_));
    sink_time_ = time;
    if (edits_.brick_count() == 0 && tree_sink_.empty() && rock_sink_.empty()) { tree_field_.clear_fresh(); return; }

    // Which trees stand on dug ground, and where that ground is now: on an
    // edit, and when tiles arrive (a tree streamed in over an old hole).
    // Only a tree whose trunk column an edit reaches within 1.5 m of its
    // base is marched, and only once per edit generation.
    const uint64_t gen = edits_.generation();
    if (gen != sink_gen_seen_ || tree_field_.version() != sink_field_seen_) {
        // Every tree after an edit; after a tile has landed, that tile's: the
        // rest were asked at this generation already. And of those, only in the
        // 64 m squares with an edit or a settled tree in them.
        const bool all = gen != sink_gen_seen_;
        sink_gen_seen_ = gen;
        const std::vector<worldgen::TreeInstance>& st = all ? tree_field_.standing() : tree_field_.fresh();
        std::unordered_set<uint64_t> sunk;
        auto square = [](float x, float z, int& a, int& b) { a = int(std::floor(x / 64.0f)); b = int(std::floor(z / 64.0f)); };
        for (const auto& k : tree_sink_) {
            int a, b;
            square(k.second.x, k.second.z, a, b);
            sunk.insert((uint64_t(uint32_t(a)) << 32) | uint32_t(b));
        }
        int la = INT32_MIN, lb = INT32_MIN;
        bool look = false;
        for (size_t i = 0; i < st.size(); ++i) {
            const worldgen::TreeInstance& t = st[i];
            int a, b;
            square(t.x, t.z, a, b);
            if (a != la || b != lb) {
                la = a; lb = b;
                look = edits_.edited_near(t.x, t.z) || sunk.count((uint64_t(uint32_t(a)) << 32) | uint32_t(b)) != 0;
            }
            if (!look) continue;
            std::unordered_map<uint32_t, TreeSink>::iterator e = tree_sink_.find(t.id);
            if (e != tree_sink_.end() && e->second.gen == gen) continue;
            const float orig = e != tree_sink_.end() ? e->second.orig : t.y;
            float top = -1e30f;
            const bool touched =
                edits_.column_top(int(std::floor(t.x / kEditVoxel)), int(std::floor(t.z / kEditVoxel)), top) &&
                top >= orig - 1.5f;
            if (!touched && e == tree_sink_.end()) continue;
            float target = touched ? ground_below(t.x, t.z, orig) : orig;
            if (target > orig - 0.1f) target = orig;   // the field at 0.5 m against layer 8's: centimetres
            if (e == tree_sink_.end()) {
                if (target >= orig) continue;
                TreeSink k;
                k.orig = orig; k.y = orig;
                k.x = t.x; k.z = t.z;
                e = tree_sink_.insert(std::make_pair(t.id, k)).first;
            }
            e->second.target = target;
            e->second.gen = gen;
            // Ground that came back (a load) lifts the tree at once.
            if (target > e->second.y) { e->second.y = target; e->second.v = 0.0f; tree_field_.set_base(t.id, target); }
        }
    }

    // Fall: from rest, under gravity, straight down.
    for (std::unordered_map<uint32_t, TreeSink>::iterator it = tree_sink_.begin(); it != tree_sink_.end();) {
        TreeSink& k = it->second;
        if (k.y > k.target) {
            if (settle) k.y = k.target;
            else {
                k.v += 9.81f * dt;
                k.y -= k.v * dt;
            }
            if (k.y <= k.target) { k.y = k.target; k.v = 0.0f; }
            tree_field_.set_base(it->first, k.y);
        }
        if (k.target >= k.orig && k.y >= k.orig) {
            tree_field_.clear_base(it->first);
            it = tree_sink_.erase(it);
        } else {
            ++it;
        }
    }
    tree_field_.clear_fresh();
    tree_field_.commit_bases();
    sink_field_seen_ = tree_field_.version();
    if (rocks_on_) settle_rocks(dt, settle);
}

void Renderer::settle_rocks(float dt, bool settle) {
    if (edits_.brick_count() == 0 && rock_sink_.empty()) return;
    const uint64_t gen = edits_.generation();
    if (gen != rock_gen_seen_ || rock_field_.version() != rock_field_seen_) {
        if (gen != rock_gen_seen_) rock_still_.clear();
        rock_gen_seen_ = gen;
        for (const worldgen::RockInstance& r : rock_field_.rocks()) {
            std::unordered_map<uint64_t, RockSink>::iterator e = rock_sink_.find(r.id);
            if (e != rock_sink_.end() && e->second.gen == gen) continue;
            const float drop_now = e != rock_sink_.end() ? e->second.drop : 0.0f;
            const float g0 = r.ground + drop_now;   // the generated ground at its middle
            // Its footprint: the middle and eight points on a ring at a third
            // of its size. Touched if an edit reaches any of them near the ground.
            const float ring = 0.33f * r.size;
            if (e == rock_sink_.end()) {
                // No edit in the squares its footprint reaches, or asked at this
                // generation and found to stand: 18 marches of the field not made
                // again for every tile that lands anywhere.
                if (!edits_.edited_near(r.x - ring, r.z - ring) && !edits_.edited_near(r.x + ring, r.z - ring) &&
                    !edits_.edited_near(r.x - ring, r.z + ring) && !edits_.edited_near(r.x + ring, r.z + ring))
                    continue;
                if (rock_still_.count(r.id)) continue;
            }
            float px[9], pz[9];
            px[0] = r.x; pz[0] = r.z;
            for (int k = 0; k < 8; ++k) {
                const float a = 0.785398f * float(k);
                px[1 + k] = r.x + ring * std::cos(a);
                pz[1 + k] = r.z + ring * std::sin(a);
            }
            bool touched = false;
            for (int k = 0; k < 9 && !touched; ++k) {
                float top;
                touched = edits_.column_top(int(std::floor(px[k] / kEditVoxel)), int(std::floor(pz[k] / kEditVoxel)), top) &&
                          top >= g0 - 1.5f - r.size;
            }
            if (!touched && e == rock_sink_.end()) { rock_still_.insert(r.id); continue; }
            float target = 0.0f;
            if (touched) {
                target = 1e30f;
                const float from = g0 + r.size + 1.0f;
                for (int k = 0; k < 9 && target > 0.0f; ++k) {
                    const float before = ground_below(px[k], pz[k], from, false);
                    const float after = ground_below(px[k], pz[k], from, true);
                    target = (std::min)(target, (std::max)(0.0f, before - after));
                }
                if (target < 0.1f) target = 0.0f;
            }
            if (e == rock_sink_.end()) {
                if (target <= 0.0f) { rock_still_.insert(r.id); continue; }
                e = rock_sink_.insert(std::make_pair(r.id, RockSink())).first;
            }
            e->second.target = target;
            e->second.gen = gen;
            if (target < e->second.drop) {   // ground came back (a load): up at once
                e->second.drop = target; e->second.v = 0.0f;
                rock_field_.set_drop(r.id, target);
            }
        }
    }
    for (std::unordered_map<uint64_t, RockSink>::iterator it = rock_sink_.begin(); it != rock_sink_.end();) {
        RockSink& k = it->second;
        if (k.drop < k.target) {
            if (settle) k.drop = k.target;
            else { k.v += 9.81f * dt; k.drop += k.v * dt; }
            if (k.drop >= k.target) { k.drop = k.target; k.v = 0.0f; }
            rock_field_.set_drop(it->first, k.drop);
        }
        if (k.target <= 0.0f && k.drop <= 0.0f) {
            rock_field_.clear_drop(it->first);
            it = rock_sink_.erase(it);
        } else {
            ++it;
        }
    }
    rock_field_.commit_drops();
    rock_field_seen_ = rock_field_.version();
}

Renderer::AimedDig Renderer::dig_aimed(const float from[3], const float dir[3], float reach, float radius,
                                       bool fill) {
    const auto start = std::chrono::steady_clock::now();
    AimedDig r = dig_target(from, dir, reach, fill);
    if (r.hit) {
        const size_t before = edits_.edited_voxels();
        r.dug = dig(r.centre[0], r.centre[1], r.centre[2], radius, fill ? 4.0f : -4.0f, 1);
        // Newly owned points only: a re-dig of the same spot writes none.
        r.voxels = edits_.edited_voxels() - before;
    }
    r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return r;
}

namespace {
// THE DEPTH SEARCH'S OFFSETS, on a grid that coarsens with distance, which
// is the "spirit" of a depth limit and not a survey: every 0.5 m lattice
// point within 2 m of the dug point (exact, where a hole meets the
// surface), every other one (1 m) out to 4 m, every third (1.5 m) beyond.
// A coarse grid finds air up to a stride minus a lattice step further
// off than it is, so each coarse offset counts as its distance less HALF
// that -- 0.25 m on the 1 m grid, 0.5 m on the 1.5 m one -- which centres
// the error: a floor lands within half a metre of a pick's limit, either
// way. (Less a whole half-stride let the copper pick's floor 0.92 m past
// its 8 m.) Sorted by that count, nearest first, so a point beside the
// original surface stops on the first ring. ~1,000 field samples to
// refuse at 8 m on one core, where every 0.5 m point out to 7.5 m was ~14
// thousand.
struct DepthOffset { int8_t x, y, z; float d; };
const std::vector<DepthOffset>& depth_offsets() {
    static const std::vector<DepthOffset> table = [] {
        std::vector<DepthOffset> t;
        const int n = int(std::ceil(kOriginalDepthMax / kEditVoxel));
        for (int z = -n; z <= n; ++z)
            for (int y = -n; y <= n; ++y)
                for (int x = -n; x <= n; ++x) {
                    const float r = std::sqrt(float(x * x + y * y + z * z)) * kEditVoxel;
                    if (r > kOriginalDepthMax + 1e-4f) continue;
                    // The tier this distance is in, its stride in lattice
                    // units, and the shell it starts at.
                    int stride = 1;
                    float lo = 0.0f;
                    if (r > 4.0f + 1e-4f) { stride = 3; lo = 4.0f; }
                    else if (r > 2.0f + 1e-4f) { stride = 2; lo = 2.0f; }
                    if (x % stride || y % stride || z % stride) continue;
                    const float d = (std::max)(r - 0.5f * float(stride - 1) * kEditVoxel, lo);
                    t.push_back(DepthOffset{int8_t(x), int8_t(y), int8_t(z), d});
                }
        std::stable_sort(t.begin(), t.end(), [](const DepthOffset& a, const DepthOffset& b) { return a.d < b.d; });
        return t;
    }();
    return table;
}
}  // namespace

float Renderer::original_depth(const float centre[3], float limit) const {
    const int cx = int(std::lround(centre[0] / kEditVoxel));
    const int cy = int(std::lround(centre[1] / kEditVoxel));
    const int cz = int(std::lround(centre[2] / kEditVoxel));
    limit = (std::min)(limit, kOriginalDepthMax);
    // REMEMBERED by lattice point: the generated field never changes, so a
    // depth found is found for good, and a point refused within one limit
    // is refused within any smaller one. A player swinging at the floor of
    // a finished pit asks the same few points again and again.
    const uint64_t key = (uint64_t(uint32_t(cx)) & 0x1FFFFFull) | ((uint64_t(uint32_t(cy)) & 0x1FFFFFull) << 21) |
                         ((uint64_t(uint32_t(cz)) & 0x1FFFFFull) << 42);
    {
        const auto it = depth_memo_.find(key);
        if (it != depth_memo_.end()) {
            if (it->second.found) {
                if (it->second.depth <= limit + 1e-4f) return it->second.depth;
                return limit + kEditVoxel;
            }
            if (it->second.depth >= limit - 1e-4f) return limit + kEditVoxel;
        }
    }
    if (depth_memo_.size() > 8192) depth_memo_.clear();
    const float got = original_depth_search(cx, cy, cz, limit);
    DepthMemo m;
    m.found = got <= limit + 1e-4f;
    m.depth = m.found ? got : limit;
    depth_memo_[key] = m;
    return got;
}

float Renderer::original_depth_search(int cx, int cy, int cz, float limit) const {
    for (const DepthOffset& o : depth_offsets()) {
        if (o.d > limit + 1e-4f) break;
        const float d = world_.density(float(cx + o.x) * kEditVoxel, float(cy + o.y) * kEditVoxel,
                                       float(cz + o.z) * kEditVoxel, kEditVoxel);
        if (d <= 0.0f) return o.d;
    }
    return limit + kEditVoxel;
}

Renderer::AimedDig Renderer::dig_target(const float from[3], const float dir[3], float reach, bool fill) const {
    AimedDig r;
    if (aim_terrain(from, dir, reach, r.hit_pos, r.dist)) {
        r.hit = true;
        // Half a voxel past the surface along the ray, then the nearest of
        // that cell's eight corners which is rock. Centring on the hit itself
        // put the smallest dig's one lattice point in the air above about
        // half the time, and it removed nothing. A FILL steps the other way,
        // half a voxel SHORT of the surface, and wants the nearest air
        // corner: rock laid on the face rather than inside it.
        const float step = fill ? -0.5f * kEditVoxel : 0.5f * kEditVoxel;
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = r.hit_pos[k] + dir[k] * step;
        const int x0 = int(std::floor(p[0] / kEditVoxel));
        const int y0 = int(std::floor(p[1] / kEditVoxel));
        const int z0 = int(std::floor(p[2] / kEditVoxel));
        float best = 1e30f, any_best = 1e30f;
        int bx = x0, by = y0, bz = z0, ax = x0, ay = y0, az = z0;
        for (int c = 0; c < 8; ++c) {
            const int vx = x0 + (c & 1), vy = y0 + ((c >> 1) & 1), vz = z0 + ((c >> 2) & 1);
            const float dx = float(vx) * kEditVoxel - p[0], dy = float(vy) * kEditVoxel - p[1],
                        dz = float(vz) * kEditVoxel - p[2];
            const float q = dx * dx + dy * dy + dz * dz;
            if (q < any_best) { any_best = q; ax = vx; ay = vy; az = vz; }
            const float d = lattice_density(edits_, world_, vx, vy, vz);
            // A point at EXACTLY zero is ON the surface, and counts as rock
            // to a dig: a dig writes its neighbours along an axis as d - r =
            // 0, so the floor of every hole sits on such a point, and a
            // re-dig that wanted d > 0 skipped it and took the one past --
            // a metre a swing down a shaft, never half a metre.
            if (q < best && (fill ? d <= 0.0f : d >= 0.0f)) {
                best = q; bx = vx; by = vy; bz = vz;
            }
        }
        if (best > 1e29f) { bx = ax; by = ay; bz = az; }
        r.centre[0] = float(bx) * kEditVoxel;
        r.centre[1] = float(by) * kEditVoxel;
        r.centre[2] = float(bz) * kEditVoxel;
    }
    return r;
}

int Renderer::hair_surface_over(const std::vector<const CharacterModel*>& worn, std::string& error) {
    if (!hair_.ready()) { error = "no strand hair"; return -1; }
    const CharacterModel& body = character_.model();
    hair::BodySurface s;
    if (!hair::add_surface(body, body, "Head", s, error)) return -1;
    for (const CharacterModel* w : worn) if (!hair::add_surface(body, *w, "Head", s, error)) return -1;
    return hair_.add_surface(s, error);
}

bool Renderer::init_builds(const build::PieceTable* table, std::string& error) {
    if (!device_ || !queue_ || !mesh_root_) { error = "renderer not initialised"; return false; }
    if (!builds_.init(device_.Get(), queue_.Get(), mesh_root_.Get(), table, error)) return false;
    // WHAT EACH TYPE WEARS: a row of the scan library's table per piece
    // type, its two scans retinted to the piece's own colour. -1 keeps the
    // procedural grain (no scans downloaded, or a kind with a look of its
    // own), so a checkout without the packs draws exactly as before.
    // A BUNDLE OF FIREWOOD wears photographed bark and grain (drops.h): one
    // row, claimed here with the pieces' because reload_builds hands every
    // extra row back and claims them again, and a row claimed anywhere else
    // would be written over by the first piece type after a reload.
    {
        const float white[3] = {1.0f, 1.0f, 1.0f};
        drops_.set_scan_row(scans_.add_row(Drops::kBarkScan, white, Drops::kGrainScan, white));
        // ...and a sapling's or a fallen branch's bark (forage.h), white so
        // the vertex's own bark colour does the retint.
        leather_row_ = scans_.add_row("Leather030", white, "Leather030", white);
        wool_row_ = scans_.add_row("Fabric001", white, "Fabric001", white);
        forage_.set_scan_row(scans_.add_row(Forage::kBarkScan, white, Forage::kBarkScan, white));
    }
    {
        std::vector<int> rows(size_t(table->size()), -1);
        int got = 0;
        // TYPES THAT WEAR THE SAME SCANS IN THE SAME TINTS SHARE A ROW: a
        // raft alone is 21 types (the whole, the hull and 19 rigs), and two
        // rows each would be most of the table's 64.
        std::unordered_map<std::string, int> same;
        for (int i = 0; i < table->size(); ++i) {
            const build::PieceDef& d = (*table)[i];
            if (d.scan_primary.empty() && d.scan_secondary.empty()) continue;
            char key[512];
            std::snprintf(key, sizeof key, "%s|%s|%s|%s|%s|%s|%.4f %.4f %.4f|%.4f %.4f %.4f|%.4f %.4f %.4f|%.4f %.4f %.4f|%.4f %.4f %.4f|%.4f %.4f %.4f|%.4f %.4f %.4f",
                          d.scan_primary.c_str(), d.scan_secondary.c_str(), d.scan_detail.c_str(), d.scan_detail_b.c_str(),
                          d.scan_extra.c_str(), d.scan_extra_b.c_str(),
                          double(d.scan_extra_srgb[0]), double(d.scan_extra_srgb[1]), double(d.scan_extra_srgb[2]),
                          double(d.scan_extra_b_srgb[0]), double(d.scan_extra_b_srgb[1]), double(d.scan_extra_b_srgb[2]),
                          double(d.scan_primary_srgb[0]), double(d.scan_primary_srgb[1]), double(d.scan_primary_srgb[2]),
                          double(d.scan_secondary_srgb[0]), double(d.scan_secondary_srgb[1]), double(d.scan_secondary_srgb[2]),
                          double(d.scan_detail_srgb[0]), double(d.scan_detail_srgb[1]), double(d.scan_detail_srgb[2]),
                          double(d.scan_detail_b_srgb[0]), double(d.scan_detail_b_srgb[1]), double(d.scan_detail_b_srgb[2]),
                          double(d.colour[0]), double(d.colour[1]), double(d.colour[2]));
            const auto it = same.find(key);
            if (it != same.end()) {
                rows[size_t(i)] = it->second;
                if (it->second >= 0) ++got;
                continue;
            }
            // A type with RAFTERS needs a second row straight after its own
            // (the shader reads row + 1), so both are claimed or neither:
            // a row + 1 off the end of the table reads zeroes, which is
            // layer 0 -- a real scan, the wrong one.
            const bool detail = !d.scan_detail.empty();
            // ...and a SHIP's third, straight after it (row + 2): its deck
            // and its cargo. All three or none.
            const bool extra = !d.scan_extra.empty();
            if (detail && scans_.rows_left() < (extra ? 3u : 2u)) continue;
            rows[size_t(i)] = scans_.add_row(d.scan_primary, d.scan_primary_srgb, d.scan_secondary, d.scan_secondary_srgb);
            if (rows[size_t(i)] >= 0) ++got;
            if (rows[size_t(i)] >= 0 && detail)
                scans_.add_row(d.scan_detail, d.scan_detail_srgb,
                               d.scan_detail_b.empty() ? d.scan_detail : d.scan_detail_b,
                               d.scan_detail_b.empty() ? d.scan_detail_srgb : d.scan_detail_b_srgb, true);
            if (rows[size_t(i)] >= 0 && detail && extra)
                scans_.add_row(d.scan_extra, d.scan_extra_srgb,
                               d.scan_extra_b.empty() ? d.scan_extra : d.scan_extra_b,
                               d.scan_extra_b.empty() ? d.scan_extra_srgb : d.scan_extra_b_srgb, true);
            same[key] = rows[size_t(i)];
        }
        builds_.set_scan_rows(rows);
        char line[160];
        std::snprintf(line, sizeof line, "phase: build scans -- %d of %d piece types wear a scan", got,
                      table->size());
        startup_log().push_back(std::make_pair(std::string(line), 0.0));
    }
    // The surface cache (docs/adr-012 phase 0): the atlas and the tile
    // allocator, both derived from the same table the meshes came from.
    // The ground under a piece, so a downward ray is not counted as sky.
    build_lm_.set_ground_fn([this](float x, float z) { return world_.height(x, z); });
    return build_lm_.init(device_.Get(), srv_heap_.Get(), kBuildLmSrv, kBuildLmUav, table, error);
}

void Renderer::slot_report(const char* path) {
    FILE* f = std::fopen(path, "w");
    if (!f) return;
    std::vector<UINT> c;
    mesher_.read_all_counts(c);
    const UINT edges[] = {0, 256, 512, 1024, 2048, 3072, 4096, kSlotVertices};
    const int nb = int(sizeof(edges) / sizeof(edges[0]));
    unsigned long long hist[16] = {0};
    std::vector<UINT> used_v, used_i;
    UINT over_v = 0, over_i = 0, worst_v = 0, worst_i = 0;
    for (UINT s = 0; s < kSlots; ++s) {
        const UINT v = c[s * 2], i = c[s * 2 + 1];
        if (v > worst_v) worst_v = v;
        if (i > worst_i) worst_i = i;
        if (v > kSlotVertices) ++over_v;
        if (i > kSlotIndices) ++over_i;
        if (v == 0) continue;
        used_v.push_back(v); used_i.push_back(i);
        int b = 0;
        while (b + 1 < nb && v > edges[b + 1]) ++b;
        if (v > kSlotVertices) b = nb;
        ++hist[b];
    }
    std::sort(used_v.begin(), used_v.end());
    std::sort(used_i.begin(), used_i.end());
    const double slot_bytes = double(kSlotVertices) * sizeof(MeshVertex) +
                              double(kSlotIndices) * 4.0 + double(kHeightSamples) * 4.0;
    std::fprintf(f, "slot pool: %u slots of %u vertices / %u indices, %.0f KB each, %.0f MB total\n",
                 kSlots, kSlotVertices, kSlotIndices, slot_bytes / 1024.0,
                 slot_bytes * kSlots / (1024.0 * 1024.0));
    std::fprintf(f, "GPU dedicated memory: %.0f MB\n", double(adapter_vram_) / (1024.0 * 1024.0));
    std::fprintf(f, "slots holding geometry: %zu; free %zu; chunks still queued %zu\n",
                 used_v.size(), streamer_.free_slot_count(), streamer_.pending_count());
    if (!used_v.empty()) {
        std::fprintf(f, "vertices per chunk: median %u, 90th %u, 99th %u, max %u\n",
                     used_v[used_v.size() / 2], used_v[used_v.size() * 9 / 10],
                     used_v[used_v.size() * 99 / 100], worst_v);
        std::fprintf(f, "indices per chunk:  median %u, 90th %u, 99th %u, max %u\n",
                     used_i[used_i.size() / 2], used_i[used_i.size() * 9 / 10],
                     used_i[used_i.size() * 99 / 100], worst_i);
        unsigned long long sv = 0;
        for (size_t k = 0; k < used_v.size(); ++k) sv += used_v[k];
        std::fprintf(f, "share of reserved vertex space used: %.1f%%\n",
                     100.0 * double(sv) / (double(used_v.size()) * kSlotVertices));
    }
    std::fprintf(f, "over the cap: %u on vertices, %u on indices\n", over_v, over_i);
    std::fprintf(f, "vertex histogram:\n");
    for (int b = 0; b + 1 < nb; ++b)
        std::fprintf(f, "  %5u - %5u: %llu\n", edges[b] + 1, edges[b + 1], hist[b]);
    std::fprintf(f, "  over the cap: %llu\n", hist[nb]);
    std::fclose(f);
}

void Renderer::shutdown() {
    if (async_dig_.joinable()) async_dig_.join();
    if (ready_) wait_for_gpu();
    fsr_.drop();        // FSR's context, while the device is still here
    near_.shutdown();   // the flood's worker, before the world it reads
    forage_.shutdown();
    undergrowth_.shutdown();
    tree_field_.shutdown();
    trees_.shutdown();
    ready_ = false;
    if (fence_event_) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
}

}  // namespace engine
