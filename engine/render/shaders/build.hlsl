// ---------------------------------------------------------------------------
// What the player has built (engine/build/build_renderer.h, ADR-009
// decision 6b): instanced on the TERRAIN's root signature after the drops,
// where the rocks, the mushrooms and the forage already are -- the frame's
// constants, the shadow table and the local lights bound, the instance
// range at root SRV t0.
//
// One draw per piece TYPE: a wall of four hundred panels is one
// DrawIndexedInstanced, which is what makes merging the meshes pointless.
//
// `mode` carries the GHOST and the JOINT: 0 is a built piece, shaded like
// any other opaque surface; 1 and 2 are the piece about to be placed,
// green where it may go and red where it may not, drawn by the same
// pipeline with a screen-door dither so what is behind it still reads;
// 3 and 4 are edge MARKERS -- the chosen joint, lit, and the target's
// other usable edges, faint -- which are the unit bar scaled by `tint`.
// A marker's colour is its mode, which is exactly why `tint` is free to
// be its size: there is one instance struct and nowhere else to put one.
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

struct BuildInst {
    float3 pos;  float pad0;
    float4 rot;
    float3 tint; float mode;
};
StructuredBuffer<BuildInst> g_build : register(t0);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    nointerpolation float3 tint : TEXCOORD2;
    nointerpolation float  mode : TEXCOORD3;
};

float3 qrot_build(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

VSOut vs_build(VSIn v, uint iid : SV_InstanceID) {
    const BuildInst b = g_build[iid];
    VSOut o;
    // A marker is the unit bar at the size its `tint` asks for; every
    // other mode draws its model as it is.
    const float3 p = b.mode > 2.5f ? v.pos * b.tint : v.pos;
    o.world = b.pos + qrot_build(b.rot, p);
    o.nrm = qrot_build(b.rot, v.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.tint = b.tint;
    o.mode = b.mode;
    return o;
}

float4 vs_build_shadow(VSIn v, uint iid : SV_InstanceID) : SV_Position {
    const BuildInst b = g_build[iid];
    return mul(float4(b.pos + qrot_build(b.rot, v.pos), 1.0f), view_proj);
}

// A marker's own colour: the chosen joint is a bright amber bar, the
// target's other edges a faint blue-grey hint. Marked as debug colours
// (a NEGATIVE ambient alpha) so auto-exposure does not meter them -- a
// bright bar in a dark wood would otherwise stop the whole frame down.

SceneOut ps_build(VSOut i) {
    const float3 v = normalize(cam_pos - i.world);
    float3 n = normalize(i.nrm);
    if (dot(n, v) < 0.0f) n = -n;
    if (i.mode > 2.5f) {
        const float lit = 0.70f + 0.30f * saturate(dot(n, normalize(float3(0.4f, 0.8f, 0.3f))));
        if (i.mode < 3.5f) return scene_flat(float3(1.0f, 0.72f, 0.18f) * lit);
        // The others are hints, not instructions: half the pixels, so
        // they read as a suggestion beside the solid one.
        const uint2 q = uint2(i.clip.xy) & 1u;
        if (((q.x + q.y) & 1u) == 0u) discard;
        return scene_flat(float3(0.45f, 0.62f, 0.85f) * lit);
    }
    if (i.mode > 0.5f) {
        // The ghost: a screen door, so the wall behind it still reads, and
        // green or red for whether it may go there. Marked as a debug
        // colour (a NEGATIVE ambient alpha) so auto-exposure does not
        // meter it and the tonemap passes it straight through -- the same
        // trick --mesh-debug's magenta uses.
        const uint2 p = uint2(i.clip.xy) & 3u;
        const float kD[16] = {0.0625f, 0.5625f, 0.1875f, 0.6875f,
                              0.8125f, 0.3125f, 0.9375f, 0.4375f,
                              0.2500f, 0.7500f, 0.1250f, 0.6250f,
                              1.0000f, 0.5000f, 0.8750f, 0.3750f};
        if (kD[p.y * 4u + p.x] > 0.55f) discard;
        const float3 c = i.mode < 1.5f ? float3(0.35f, 1.0f, 0.45f) : float3(1.0f, 0.3f, 0.25f);
        const float lit = 0.55f + 0.45f * saturate(dot(n, normalize(float3(0.4f, 0.8f, 0.3f))));
        return scene_flat(c * lit);
    }
    float3 albedo = i.tint;
    float rough = 0.72f;
    const float wet = wet_at(i.world, n);
    wet_surface(albedo, rough, n, n, 0.7f, wet);
    const Surface s = make_surface(albedo, rough, n, v);
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) : 0.0f;
    const float3 local = local_lights(s, i.world, i.clip);
    return scene_out(sun_light(s, sh),
                     ambient_light(s, i.world) + local + flash_light(s, i.world),
                     i.world, cam_pos, far_plane, 1.0f, 0.0f);
}
