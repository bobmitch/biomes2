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
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/wet.hlsli"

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
};
StructuredBuffer<DropInst> g_drops : register(t0);

// A vertex's MATERIAL (ADR-018 decision 2): 0 the item's tint, 1 bone,
// 2 fleece, 3 meat. A haunch is meat AND bone, and no tint says both.
struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float  mat : TEXCOORD0;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    nointerpolation float3 tint : TEXCOORD2;
    nointerpolation float  fade : TEXCOORD3;
    float3 local : TEXCOORD4;   // unit model space: the fleece and the marbling ride on it
    float  mat   : TEXCOORD5;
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
    o.tint = d.tint;
    o.fade = d.fade;
    o.local = v.pos;
    o.mat = v.mat;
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
    float3 albedo = i.tint;
    float rough = 0.78f;
    if (i.mat > 0.5f && i.mat < 1.5f) {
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
    const float wet = wet_at(i.world, n);
    wet_surface(albedo, rough, n, n, 0.75f, wet);
    const Surface s = make_surface(albedo, rough, n, v);
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) : 0.0f;
    const float3 local = local_lights(s, i.world, i.clip);
    return scene_out(sun_light(s, sh),
                     ambient_light(s, i.world) + local + flash_light(s, i.world),
                     i.world, cam_pos, far_plane, 1.0f, 0.0f);
}
