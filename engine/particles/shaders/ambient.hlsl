// ---------------------------------------------------------------------------
// Layer C, ambient fields (ADR-008 phase 5, decision 5): pollen, snow, ash,
// drifting spores, insects over a bog.
//
// THESE HAVE NO SPAWN MOMENT AND NO LIFETIME. They are not events; they are
// a field that exists wherever the player is. Running them through the
// ballistic layer's spawn queue and ring would be a queue, a free list and
// a lifetime per flake to express something that is simply everywhere --
// so nothing at all is stored here. A mote is a hash of its index, and its
// place is a closed form in the index and the clock, wrapped into a box
// round the camera: `rain.hlsl` already proved the pattern at 100,000
// drops, and this is that pattern made general.
//
// On the TERRAIN's root signature, like the ballistic draw and the rocks
// and the mushrooms: the frame's constants, the shadow table, the local
// lights and the near field's volumes are already bound, so a mote is lit
// exactly as everything else in the frame is and nothing new is bound for
// it. The root SRV at t0 carries the kind table instead of the pool.
//
// Alpha-TESTED and depth-writing, so the layer still sorts nothing
// (decision 13), with the sub-pixel case handled the way the rain handles
// it: a mote is never drawn thinner than about a pixel, and the coverage
// it did not earn is taken back stochastically.
//
// THE WIND, AND THE ONE COMPROMISE IN HERE. Transport is the MEAN wind,
// because a closed form in time is what makes "nothing stored" possible at
// all -- a gust that varies with position cannot be integrated without
// state. The gust field is read at the mote's own place and drives its
// SWAY instead, so a gust crossing a meadow is seen to cross the pollen
// standing in it, which is what decision 2 asks for. It is the same
// `wind_gust_at` the grass, the trees and the sea bend in; there is no
// second copy of it here.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/particles/environment.h"

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

// One per ambient kind, rewritten by the CPU every frame -- `live` is the
// row's count times the DENSITY where the camera is standing, which is
// decision 5's "a field evaluated at the camera, not a spawn decision".
// Must match AmbientKindGpu in ambient.cpp.
struct AmbientKind {
    float4 box_fall;   // the box's full extents x, y, z; the fall in m/s
    float4 span;       // first instance, live instances, drift share, sway m
    float4 size;       // size lo, size hi, the least pixels, >0.5 to FOLLOW the camera
    float4 colour;     // linear rgb, unused
    float4 frame;      // the clock, radians a pixel, the wind's direction x and y
    float4 wind;       // the wind in m/s, the gust's amplitude, the air's drift x and z
};

StructuredBuffer<AmbientKind> g_kinds : register(t0);

// The table is a fixed few slots, all of them written every frame (an
// unused one has live 0), so the walk below is bounded and the shader need
// not be told how many kinds there are.
static const uint kMaxAmbientKinds = 8u;

// How far a mote leans into its sway, and how much of that is vertical: a
// mote of pollen wanders sideways and bobs a little, it does not fall in a
// line. The rates are per mote, so a field of them does not pulse together.
static const float kSwayUp = 0.35f;
static const float kSwayRateLo = 0.35f;
static const float kSwayRateHi = 1.6f;
// A MOTE IS NOT A PLATE, and this is the number that says so. A surface
// gathers a HEMISPHERE of ambient light; a mote in the air has no back
// side in its own shadow and intercepts light from every direction, so it
// takes about twice what `ambient_light` gives a facing surface.
//
// It was measured rather than guessed, and the measurement is the thing to
// keep: against a wood seen through a hundred metres of haze, a SHADED
// mote came out (45, 59, 59) where the air behind it was (100, 125, 125),
// so it read as a speck of dirt on the lens. A mote cannot be darker than
// the air it is standing in -- both are scattering the same light, and the
// air's albedo is the higher of the two. Sunlit motes were already right
// at (232, 224, 186), which is why this scales the ambient term alone.
static const float kMoteSphere = 2.0f;
// ...AND A MOTE IN THE SHADE IS NOT THERE. Doubling the ambient above moved
// a shaded mote from (45, 59, 59) to (50, 68, 58) and no further: its light
// simply is not the ambient, it is the SUN it scatters, and a mote with no
// sun on it has no contrast against the air around it. Drawn anyway it is a
// speck of dirt on the lens, because this layer spends whole pixels (hard
// alpha, decision 13) and cannot draw "a little darker than the background".
// So a mote's coverage goes with how sunlit it is, and pollen appears where
// pollen is actually seen: in the beams and in the open, not under a crown.
// The floor is what an overcast day leaves.
static const float kMoteShadeFloor = 0.12f;
// A mote this close to the eye is in the way rather than in the air.
static const float kNearFade = 0.5f;

uint amb_hash(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float amb_rnd(uint i, uint salt) {
    return float(amb_hash(i * 9781u + salt * 6271u + 17u) & 0xFFFFFFu) / 16777216.0f;
}
float amb_wrap(float x, float L) { return x - L * floor(x / L + 0.5f); }

struct AmbOut {
    float4 clip   : SV_Position;
    float3 world  : TEXCOORD0;
    float2 uv     : TEXCOORD1;
    float3 colour : TEXCOORD2;
    float3 nrm    : TEXCOORD3;
    float  keep   : TEXCOORD4;   // the coverage this mote earned, 0..1
    float  seed   : TEXCOORD5;
    float4 mv_now  : TEXCOORD6;   // motion vectors (motion.hlsli): back along the drift
    float4 mv_prev : TEXCOORD7;
};

AmbOut amb_degenerate() {
    AmbOut o;
    o.mv_now = float4(0, 0, 0, 0);
    o.mv_prev = float4(0, 0, 0, 0);
    o.clip = float4(0.0f, 0.0f, -1.0f, 1.0f);
    o.world = float3(0, 0, 0);
    o.uv = float2(0, 0);
    o.colour = float3(0, 0, 0);
    o.nrm = float3(0, 1, 0);
    o.keep = 0.0f;
    o.seed = 0.0f;
    return o;
}

// The near field at a point, filled from the TERRAIN root's own volumes
// (hfgi.hlsli's g_nf_top). This is the substrate's split working as
// intended: the SAMPLING is per caller -- the ballistic pass has its own
// copy against its own bindings -- and the MEANING, `pt_cover` below, is
// written once in environment.h and shared.
PtEnvRaw amb_env(float3 p) {
    PtEnvRaw raw;
    raw.density = -1.0f;
    raw.top = -1.0e9f;
    raw.sky_dist = 0.0f;
    raw.known = 0.0f;
    float dh = 0.0f;
    if (nf_depth(p, dh)) {
        raw.top = p.y - dh;      // nf_depth gives p.y - top
        raw.known = 1.0f;
    }
    return raw;
}

AmbOut vs_ambient(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    uint k = kMaxAmbientKinds;
    AmbientKind a = g_kinds[0];
    for (uint j = 0u; j < kMaxAmbientKinds; ++j) {
        const AmbientKind c = g_kinds[j];
        if (c.span.y >= 1.0f && iid >= uint(c.span.x) && iid < uint(c.span.x + c.span.y)) {
            a = c;
            k = j;
            break;
        }
    }
    if (k >= kMaxAmbientKinds) return amb_degenerate();

    const uint idx = iid - uint(a.span.x);
    const float3 box = a.box_fall.xyz;
    const float t = a.frame.x;

    // THE CLOSED FORM. A mote's place is a fixed point in the world moving
    // at a fixed velocity; the wrap puts it in the box round the camera.
    // Wrapping the WORLD position (not spawning relative to the camera) is
    // what keeps the field still while the camera walks through it -- the
    // thing the test checks with two stills a metre apart.
    const float carry = a.wind.x * a.span.z;
    const float3 vel = float3(a.frame.z * carry, -a.box_fall.w, a.frame.w * carry);
    // BIOMES_AMBIENT_FOLLOW=1 drops the `- cam_pos` and the field rides
    // along with the camera instead of standing in the world. It is the
    // mutation `--ambient-test` exists to catch, kept here so the test has
    // something to fail against: a field that drags along looks almost
    // right in a still and is obviously wrong the moment anyone walks.
    const float3 anchor = a.size.w > 0.5f ? float3(0, 0, 0) : cam_pos;
    const float3 w = float3(amb_rnd(idx, 0u), amb_rnd(idx, 1u), amb_rnd(idx, 2u)) * box +
                     vel * t - anchor;
    float3 p = cam_pos + float3(amb_wrap(w.x, box.x), amb_wrap(w.y, box.y), amb_wrap(w.z, box.z));

    // The sway, and THE GUST IN IT. Transport above is the mean wind
    // because a closed form needs one; the gust is read here, at the
    // mote's own place in the field everything else bends in, and decides
    // how hard this mote is being thrown about. So a gust is seen to cross
    // the pollen as it crosses the grass under it.
    const float gust = wind_gust_at(p.x, p.z, a.frame.z, a.frame.w,
                                    a.wind.y, a.wind.z, a.wind.w, t);
    const float ph = amb_rnd(idx, 4u) * 6.2831853f;
    const float rate = lerp(kSwayRateLo, kSwayRateHi, amb_rnd(idx, 5u));
    const float sway = a.span.w * (0.4f + 0.9f * gust);
    p += float3(sin(t * rate + ph),
                kSwayUp * sin(t * rate * 0.71f + ph * 1.7f),
                cos(t * rate * 0.83f + ph * 0.6f)) * sway;

    // UNDER A ROOF, NO POLLEN. `pt_cover` is the substrate's own answer and
    // it is a RAMP, not a test, so a mote drifting into a cave mouth thins
    // out across the threshold instead of vanishing at a line.
    PtEnvParams prm = pt_env_defaults();
    const float cover = pt_cover(prm, amb_env(p), p.y);
    if (cover > 0.98f) return amb_degenerate();

    float3 to_cam = cam_pos - p;
    const float dist = length(to_cam);
    if (dist < 1e-3f) return amb_degenerate();
    to_cam /= dist;

    float r = 0.5f * lerp(a.size.x, a.size.y, amb_rnd(idx, 6u));
    // NEVER THINNER THAN ABOUT A PIXEL, with the coverage it did not earn
    // taken back: a 1 cm mote at 20 m is a fifth of a pixel, and drawn
    // that thin it is aliasing rather than pollen. The rain's own rule
    // (`width = max(..., dist * pixel_angle)`, opacity cut to match), and
    // the coverage is spent stochastically in the pixel shader, where the
    // cloud mode already spends it -- so this stays alpha-tested and the
    // layer still sorts nothing.
    const float least = dist * a.frame.y * a.size.z * 0.5f;
    float keep = 1.0f;
    if (r < least) {
        keep = (r * r) / (least * least);
        r = least;
    }
    // Fading at the box's edge, at the eye, and under cover.
    const float3 to = p - cam_pos;
    const float edge = saturate((0.5f * box.x - abs(to.x)) / 3.0f) *
                       saturate((0.5f * box.y - abs(to.y)) / 2.0f) *
                       saturate((0.5f * box.z - abs(to.z)) / 3.0f);
    keep *= edge * saturate((dist - kNearFade) / 1.5f) * (1.0f - cover);
    if (keep <= 0.002f) return amb_degenerate();

    float3 up = abs(to_cam.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 right = normalize(cross(up, to_cam));
    up = cross(to_cam, right);
    const float2 c = vid == 0u ? float2(-1, -1) : vid == 1u ? float2(1, -1) : vid == 2u ? float2(-1, 1)
                   : vid == 3u ? float2(1, -1) : vid == 4u ? float2(1, 1) : float2(-1, 1);

    AmbOut o;
    o.world = p + (right * c.x + up * c.y) * r;
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    // Last frame it was back along its drift (the sway's own wander is a
    // few centimetres a second and left out).
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(o.world - vel * l_mv.y - cam_pos);
    o.uv = c;
    o.colour = a.colour.rgb;
    // Mostly up with a little view bias, as a ballistic speck's is: facing
    // the camera alone lights every mote the same whatever the sun is
    // doing, and straight up goes black edge-on to a low sun.
    o.nrm = normalize(float3(0, 1, 0) + to_cam * 0.35f);
    o.keep = keep;
    o.seed = float(amb_hash(idx + 7331u) & 0xffffu);
    return o;
}

SceneOut ps_ambient(AmbOut i) {
    const float rr = dot(i.uv, i.uv);
    if (rr > 1.0f) discard;
    const float3 v = normalize(cam_pos - i.world);
    const float3 n = normalize(i.nrm);
    const float sh = shadow_factor(i.world, n);
    // The coverage, spent as the cloud mode spends it: a share of the
    // pixels kept at random, fixed in the CARD so it travels with the mote
    // (a screen-fixed pattern stands still while the thing slides under
    // it -- the willow's lesson) and resolved by TAA into something soft.
    // Scaled by the sun on this mote, for the reason kMoteShadeFloor gives.
    const float keep = i.keep * max(sh, kMoteShadeFloor);
    if (keep < 0.999f) {
        const float cells = 4.0f;
        const int2 cell = int2(floor((i.uv * 0.5f + 0.5f) * cells));
        const uint h = amb_hash(uint(cell.x + 11) * 73856093u ^
                                uint(cell.y + 23) * 19349663u ^ uint(i.seed) * 83492791u);
        if (float(h & 0xffffu) * (1.0f / 65535.0f) >= keep) discard;
    }
    // Lit as a LEAF is, not as a plate: a mote of pollen or a flake of snow
    // passes light as well as catching it, and a plate's N.L turns one
    // black the moment the sun is behind it. `leaf_sun_light`'s wrap and
    // transmission, which is the same problem the dust motes have.
    const Surface s = make_surface(i.colour, 0.9f, n, v);
    SceneOut so = scene_out(leaf_sun_light(i.colour, n, v, 0.6f, 0.5f, sh),
                            ambient_light(s, i.world) * kMoteSphere +
                                local_lights(s, i.world, i.clip) + flash_light(s, i.world),
                            i.world, cam_pos, far_plane,
                            // In the air, not in a crease: no contact shadow, little AO.
                            0.0f, 0.3f);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}
