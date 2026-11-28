// ---------------------------------------------------------------------------
// Drawing the ballistic layer (ADR-008 phase 2, decision 4).
//
// On the TERRAIN's root signature, after the rocks and the mushrooms, as
// they are: the frame's constants, the shadow table, the local lights and
// the near field's probes are already bound, and the pool goes in the root
// SRV at t0. Nothing new is bound for this at all.
//
// NO VERTEX BUFFER. The draw is DrawInstanced(6, pool, ...) and the quad's
// corners come from SV_VertexID, so a dead slot costs one degenerate
// triangle and no memory moves. The pool holds dead slots by design (it is
// a ring, not a compacted list) and at a few thousand slots the whole pool
// is cheaper to walk than to compact.
//
// CUTOUT ONLY for now: alpha-tested, depth-writing, lit like any other
// surface, which is order-independent and needs no sorting (decision 13).
// Additive kinds arrive with the sparks in phase 3, and want their own
// blended PSO.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/particles/shaders/particle_common.hlsli"

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

StructuredBuffer<Particle> g_pool : register(t0);

// What an additive speck is worth at its middle. A campfire is 1500 lm and
// its embers read against it, so this is in nits and bright enough to show
// against a lit scene without blowing the meter: auto-exposure sees it.
static const float kSparkNits = 40.0f;

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    nointerpolation float3 colour : TEXCOORD2;
    nointerpolation float3 nrm    : TEXCOORD3;
    nointerpolation float  fade   : TEXCOORD4;
};

VSOut vs_core(uint vid, uint iid, bool want_additive) {
    const Particle p = g_pool[iid];
    VSOut o;
    const bool additive = (p.colour & PT_ADDITIVE_BIT) != 0u;
    if (p.life <= 0.0f || additive != want_additive) {
        // A dead slot, or one belonging to the other pass: collapse it
        // off screen. One degenerate triangle is the whole cost of not
        // compacting the pool, and of drawing both modes from one.
        o.clip = float4(0.0f, 0.0f, -1.0f, 0.0f);
        o.world = float3(0, 0, 0);
        o.uv = float2(0, 0);
        o.colour = float3(0, 0, 0);
        o.nrm = float3(0, 1, 0);
        o.fade = 0.0f;
        return o;
    }
    // Two triangles from six vertex ids.
    const float2 corner[6] = {
        float2(-1, -1), float2(1, -1), float2(-1, 1),
        float2(1, -1),  float2(1, 1),  float2(-1, 1)};
    const float2 c = corner[vid % 6u];

    float3 to_cam = cam_pos - p.pos;
    const float d = length(to_cam);
    to_cam = d > 1e-4f ? to_cam / d : float3(0, 0, 1);
    float3 up = abs(to_cam.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 right = normalize(cross(up, to_cam));
    up = cross(to_cam, right);

    const float r = p.size * 0.5f;
    o.world = p.pos + (right * c.x + up * c.y) * r;
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.uv = c;
    o.colour = pt_unpack_rgb(p.colour);
    // A speck's shading normal is MOSTLY UP with a little view bias. Facing
    // the camera alone lights every particle the same whatever the sun is
    // doing, which reads as a sticker; straight up goes black edge-on to a
    // low sun. Debris on the ground catches the sky, so up it mostly is.
    o.nrm = normalize(float3(0, 1, 0) + to_cam * 0.35f);
    // The last fifth of a life fades out, so nothing pops.
    o.fade = saturate(p.life / max(p.life0 * 0.2f, 1e-3f));
    return o;
}

VSOut vs_particle(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    return vs_core(vid, iid, false);
}
VSOut vs_particle_add(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    return vs_core(vid, iid, true);
}

SceneOut ps_particle(VSOut i) {
    // Round, cut hard: an alpha TEST, never a blend, so the draw stays
    // order-independent and writes depth like any other opaque surface.
    const float rr = dot(i.uv, i.uv);
    if (rr > 1.0f) discard;
    // The fade is a dither against a screen pattern rather than alpha, for
    // the same reason the trees' distance fade is: TAA resolves a dithered
    // fade and cannot resolve a blend that changes the depth order.
    const uint2 px = uint2(i.clip.xy);
    const float dither = frac(sin(dot(float2(px), float2(12.9898f, 78.233f))) * 43758.5453f);
    if (i.fade < dither) discard;

    const float3 v = normalize(cam_pos - i.world);
    const float3 n = normalize(i.nrm);
    const Surface s = make_surface(i.colour, 0.8f, n, v);
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) : 0.0f;
    return scene_out(sun_light(s, sh),
                     ambient_light(s, i.world) + local_lights(s, i.world, i.clip) +
                         flash_light(s, i.world),
                     i.world, cam_pos, far_plane, 1.0f, 1.0f);
}


// The additive pass: a spark is a light leaving a speck, not a surface
// catching one, so it is not shaded at all. It goes into the AMBIENT
// target with alpha 0, exactly as the mushrooms' glow and the local
// lights do -- GTAO has no business darkening something that emits.
//
// The fade is smooth here rather than dithered: the pass is blended, so
// there is no depth order to protect and no reason to throw pixels away.
SceneOut ps_particle_add(VSOut i) {
    const float rr = dot(i.uv, i.uv);
    if (rr > 1.0f) discard;
    // Soft-edged: a spark is a glow, and a hard rim on one reads as a disc.
    const float core = saturate(1.0f - rr);
    const float3 glow = i.colour * (kSparkNits * core * core * i.fade);
    SceneOut o;
    o.direct = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.ambient = float4(min(glow, kSceneMaxNits), 0.0f);
    o.puddle = float4(0.0f, 0.0f, 0.0f, 0.0f);
    return o;
}
