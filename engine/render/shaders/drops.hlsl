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

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    nointerpolation float3 tint : TEXCOORD2;
    nointerpolation float  fade : TEXCOORD3;
};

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
