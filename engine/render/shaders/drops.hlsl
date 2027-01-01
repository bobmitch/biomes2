// ---------------------------------------------------------------------------
// An item lying on the ground (engine/props/drops.h, ADR-009 decision 12b):
// a bundle, instanced on the TERRAIN's root signature after the rocks, as
// the mushrooms and the forage are -- the frame's constants, the shadow
// table and the local lights already bound, the instance range at root SRV
// t0.
//
// One model for every item; the TINT is per instance, so wood is wood
// whether it came off a trunk or out of a wall, and a future material is a
// colour rather than a mesh. Lit like any other opaque surface: the sun
// with its shadow, the sky and the bounce, the local lights (a torch laid
// beside a bundle lights it, unlike the mushrooms, whose own glow burnt
// them out), the wet world and a lightning flash.
//
// The FADE is the trees' dither: a drop that is despawning throws away a
// growing share of its pixels rather than going translucent, because this
// pipeline is alpha-tested and depth-writing like everything else in the
// scene (ADR-008 decision 13 -- soft alpha is foreclosed).
// ---------------------------------------------------------------------------

#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/wet.hlsli"
#include "engine/render/shaders/scan.hlsli"

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

struct DropInst {
    float3 pos;  float scale;
    float4 rot;               // quaternion
    float3 tint; float fade;  // linear rgb, and 1 whole / 0 gone
    float3 prev_pos; float prev_scale;   // last frame (motion vectors)
    float4 prev_rot;
};
StructuredBuffer<DropInst> g_drops : register(t0);

// A vertex's MATERIAL (ADR-018 decision 2): 0 the item's tint, 1 bone,
// 2 fleece, 3 meat. A haunch is meat AND bone, and no tint says both.
struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float  mat : TEXCOORD0;
    float2 uv  : TEXCOORD1;   // metres on the surface (a log's bark and cut ends)
    float3 ax  : TEXCOORD2;   // the log's own axis, unit model space
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    nointerpolation float3 tint : TEXCOORD2;
    nointerpolation float  fade : TEXCOORD3;
    float3 local : TEXCOORD4;   // unit model space: the fleece and the marbling ride on it
    float  mat   : TEXCOORD5;
    float2 uv    : TEXCOORD6;
    float3 ax    : TEXCOORD7;   // world
    nointerpolation float row : TEXCOORD8;   // the scan library's row, -1 none
    float4 mv_now  : TEXCOORD9;   // motion vectors (motion.hlsli)
    float4 mv_prev : TEXCOORD10;
};

float drop_hash(float3 p) {
    p = frac(p * 0.3183099f + 0.1f);
    p *= 17.0f;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float drop_noise(float3 p) {
    const float3 i = floor(p), f = frac(p);
    const float3 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(lerp(drop_hash(i), drop_hash(i + float3(1, 0, 0)), u.x),
                     lerp(drop_hash(i + float3(0, 1, 0)), drop_hash(i + float3(1, 1, 0)), u.x), u.y),
                lerp(lerp(drop_hash(i + float3(0, 0, 1)), drop_hash(i + float3(1, 0, 1)), u.x),
                     lerp(drop_hash(i + float3(0, 1, 1)), drop_hash(i + float3(1, 1, 1)), u.x), u.y), u.z);
}

float3 qrot_drop(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

VSOut vs_drop(VSIn v, uint iid : SV_InstanceID) {
    const DropInst d = g_drops[iid];
    VSOut o;
    o.world = d.pos + qrot_drop(d.rot, v.pos * d.scale);
    o.nrm = qrot_drop(d.rot, v.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(d.prev_pos + qrot_drop(d.prev_rot, v.pos * d.prev_scale) - cam_pos);
    o.tint = d.tint;
    // The scan row rides in the fade's integer part (drops.cpp's prepare):
    // fade + 4 x (row + 1), so under 4 is no row at all.
    const float slot = floor(d.fade * 0.25f);
    o.row = slot - 1.0f;
    o.fade = d.fade - 4.0f * slot;
    o.local = v.pos;
    o.mat = v.mat;
    o.uv = v.uv;
    o.ax = qrot_drop(d.rot, v.ax);
    return o;
}

SceneOut ps_drop(VSOut i) {
    // The fade, as a 4x4 ordered dither on the screen: the share of pixels
    // thrown away grows as the bundle goes. The trees' own scheme.
    if (i.fade < 0.999f) {
        const uint2 p = uint2(i.clip.xy) & 3u;
        const float kDither[16] = {0.0625f, 0.5625f, 0.1875f, 0.6875f,
                                   0.8125f, 0.3125f, 0.9375f, 0.4375f,
                                   0.2500f, 0.7500f, 0.1250f, 0.6250f,
                                   1.0000f, 0.5000f, 0.8750f, 0.3750f};
        if (i.fade < kDither[p.y * 4u + p.x]) discard;
    }
    const float3 v = normalize(cam_pos - i.world);
    float3 n = normalize(i.nrm);
    if (dot(n, v) < 0.0f) n = -n;
    const float3 ng = n;
    float3 albedo = i.tint;
    float rough = 0.78f;
    // Screen-space gradients BEFORE any branch on the material: `mat` is
    // per vertex, so the branch below is not uniform across a pixel quad,
    // and a derivative inside it is undefined (CLAUDE.md, the cloud mode).
    const float2 dux = ddx(i.uv), duy = ddy(i.uv);
    if (i.mat > 9.5f) {
        // LEATHER, a pouch's: brown hide, scuffed pale where it bulges, its grain fine.
        const float m = drop_noise(i.local * 6.0f) * 0.6f + drop_noise(i.local * 22.0f) * 0.4f;
        const float grain = drop_noise(i.local * 90.0f);
        albedo = lerp(float3(0.13f, 0.062f, 0.028f), float3(0.30f, 0.165f, 0.08f), m) * lerp(0.82f, 1.1f, grain);
        rough = lerp(0.55f, 0.72f, grain);
    } else if (i.mat > 8.5f) {
        // A PEBBLE a pick knocked loose: the tint (the rock it came out
        // of), mottled and speckled, a little earth in its hollows.
        const float m = drop_noise(i.local * 9.0f) * 0.6f + drop_noise(i.local * 31.0f) * 0.4f;
        const float speck = smoothstep(0.72f, 0.8f, drop_noise(i.local * 57.0f + 2.3f));
        albedo = i.tint * lerp(0.7f, 1.18f, m) * lerp(1.0f, 0.6f, speck);
        albedo = lerp(albedo, float3(0.16f, 0.12f, 0.085f), smoothstep(0.62f, 0.78f, drop_noise(i.local * 6.0f + 5.1f)) * 0.5f);
        rough = 0.8f;
    } else if (i.mat > 7.5f) {
        // ORE: dark country rock, flecked and veined with the item's own
        // colour -- the mineral -- which catches the light a little.
        const float m = drop_noise(i.local * 11.0f) * 0.6f + drop_noise(i.local * 37.0f) * 0.4f;
        const float vein = smoothstep(0.58f, 0.7f, drop_noise(i.local * 23.0f + 1.7f));
        albedo = lerp(float3(0.16f, 0.15f, 0.14f) * lerp(0.75f, 1.2f, m), i.tint, vein);
        rough = lerp(0.85f, 0.35f, vein);
    } else if (i.mat > 5.5f) {
        // A LOG: photographed bark on its side, photographed grain with
        // rings on its cut end, both retinted to the item's own colour --
        // the scan's mean is 1 after the row's tint, so the bundle keeps
        // the colour it was tuned to and the scan brings the structure.
        const bool cut = i.mat > 6.5f;
        const float rr = length(i.uv) * (1.0f / 0.13f);   // 0 at the pith, 1 at the bark
        float ao = 1.0f;
        if (cut) {
            // Rings, wobbled, and a heartwood a little darker; the bark's
            // own rim round the edge.
            const float wob = drop_noise(float3(i.uv * 40.0f, i.mat)) * 0.8f;
            const float ring = 0.5f + 0.5f * cos((rr * 7.0f + wob) * 6.2831853f);
            albedo = i.tint * 1.3f * lerp(0.84f, 1.05f, ring) * lerp(0.9f, 1.0f, saturate(rr * 1.6f));
            rough = 0.85f;
        } else {
            albedo = i.tint * 0.62f;   // bark is darker than the wood under it
            rough = 0.9f;
        }
        if (i.row >= 0.0f) {
            const ScanMaterial sm = g_scan_mat[uint(i.row)];
            const float layer = cut ? sm.rock_layer : sm.ground_layer;
            if (layer >= 0.0f) {
                // Bark a little finer than the trunks wear it: a 26 cm log
                // is a young branch's bark, not an oak's.
                const float k = cut ? sm.rock_inv_tile : sm.ground_inv_tile * 1.6f;
                const float2 uv = i.uv * k + (cut ? float2(0.23f, 0.71f) * i.mat : 0.0f);
                const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(uv, layer), dux * k, duy * k);
                const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(uv, layer), dux * k, duy * k);
                // The cut end is the item's colour with the grain's structure;
                // the BARK keeps the photograph's own colour, a little dark,
                // because retinted to the wood under it, it came out orange.
                // FRESH-CUT end grain is pale -- sapwood, a cream tan -- where
                // the bundle's tint is the colour of the pile seen from off,
                // which is mostly bark; times that tint it came out red.
                if (cut) albedo = albedo / max(i.tint * 1.3f, 1e-3f) * float3(0.46f, 0.33f, 0.19f) *
                                  (a.rgb * sm.rock_tint);
                else albedo = a.rgb * 0.85f;
                rough = b.z;
                ao = b.w;
                if (!cut) {
                    // The bark's relief, in the log's own frame: u round
                    // it, v along its length.
                    const float3 tv = normalize(i.ax - dot(i.ax, ng) * ng);
                    const float3 tu = cross(tv, ng);
                    const float2 tn = b.xy * 2.0f - 1.0f;
                    n = normalize(tu * tn.x - tv * tn.y + ng * sqrt(saturate(1.0f - dot(tn, tn))));
                }
            }
        }
        // The bark's rim on a cut end, over the scan.
        if (cut) albedo = lerp(albedo, i.tint * 0.45f, smoothstep(0.86f, 0.93f, rr));
        albedo *= lerp(1.0f, ao, 0.6f);
    } else if (i.mat > 0.5f && i.mat < 1.5f) {
        // Bone: an off-white, a little waxy.
        albedo = float3(0.62f, 0.55f, 0.42f);
        rough = 0.55f;
    } else if (i.mat > 1.5f && i.mat < 2.5f) {
        // Fleece: the tint broken into crimped locks, dark in the folds.
        const float lock = drop_noise(i.local * 22.0f) * 0.6f + drop_noise(i.local * 55.0f) * 0.4f;
        albedo *= lerp(0.62f, 1.12f, lock);
        rough = 0.95f;
    } else if (i.mat > 4.5f) {
        // Earth (a grave's mound): dark loam, a little clumped.
        albedo = float3(0.16f, 0.12f, 0.085f) * lerp(0.75f, 1.2f, drop_noise(i.local * 18.0f));
        rough = 0.95f;
    } else if (i.mat > 3.5f) {
        // Stone (a headstone): the tint mottled, with lichen on it.
        const float m = drop_noise(i.local * 14.0f) * 0.6f + drop_noise(i.local * 47.0f) * 0.4f;
        albedo *= lerp(0.72f, 1.15f, m);
        const float lichen = smoothstep(0.68f, 0.8f, drop_noise(i.local * 9.0f + 3.1f));
        albedo = lerp(albedo, float3(0.36f, 0.38f, 0.22f), lichen * 0.6f);
        rough = 0.85f;
    } else if (i.mat > 2.5f) {
        // Meat: the tint marbled with streaks of fat, and wet.
        const float fat = smoothstep(0.62f, 0.72f, drop_noise(i.local * float3(9.0f, 26.0f, 9.0f)));
        albedo = lerp(albedo, float3(0.78f, 0.64f, 0.52f) * dot(albedo, 1.0f), fat * 0.7f);
        rough = 0.42f;
    }
    const float wet = wet_at(i.world, ng);
    wet_surface(albedo, rough, n, ng, 0.75f, wet);
    const Surface s = make_surface(albedo, rough, n, v);
    // The GEOMETRIC normal decides whether the sun reaches it and offsets
    // the shadow lookup; the bark's normal map only shades (CLAUDE.md, "a
    // normal map must not light what the geometry turns away").
    const float lam = dot(ng, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, ng) * saturate(lam * 10.0f) : 0.0f;
    const float3 local = local_lights(s, i.world, i.clip);
    SceneOut so = scene_out(sun_light(s, sh),
                            ambient_light(s, i.world) + local + flash_light(s, i.world),
                            i.world, cam_pos, far_plane, 1.0f, 0.0f);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}
