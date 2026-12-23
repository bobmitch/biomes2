// ---------------------------------------------------------------------------
// FLAME CARDS (docs/adr-025-held-items.md, "The flame"): one single flame --
// a carried torch's, a candle's -- drawn as one card, upright and turned
// about its own vertical axis to face the eye, holding a procedural flame.
//
// It replaced a column of flame PARTICLES for these small fires: a handful
// of buoyant blobs a second read as a stack of separate drops rising off the
// head. The recipe is the one games use for a single flame (a Y-locked
// billboard, a shaped mask, scrolling noise to move it, a heat gradient for
// its colour):
//   - a TEARDROP: round at the bottom, widest a quarter of the way up, to a
//     point at the top;
//   - bent sideways by slow noise (the sway, more at the top) and torn by
//     faster noise rising through it, which breaks its top into tongues
//     while the base stays whole;
//   - its HEAT falls with height and towards the edge, and picks the colour:
//     white-yellow in the core, yellow, orange, red at the edges and the
//     tips (and a little blue at the base of a small one, a candle's).
// Drawn in the additive pass (particles.cpp) but PREMULTIPLIED: its glow
// goes into the AMBIENT target, scaled to the eye by fire_glow, and its
// alpha is how much of what is behind it the flame hides.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

// Particles::FlameCard, 48 bytes.
struct Card {
    float3 base;  float width;    // the flame's foot, its width (m)
    float3 lean;  float height;   // where its tip is carried, as a share of its height; its height (m)
    float  seed;  float time;     // its own noise; the clock (s, wrapped)
    float  nits;  float style;    // the core's luminance; 1 a candle (a blue base), 0 a torch, -1 a campfire's
};
StructuredBuffer<Card> g_cards : register(t0);

struct VSOut {
    float4 clip : SV_Position;
    float2 uv   : TEXCOORD0;                  // x across (-1..1 is the flame), y up (0 the foot, 1 the tip)
    nointerpolation float4 k : TEXCOORD1;     // seed, time, nits, blue
};

// The card is wider and taller than the flame, so the sway and the tongues
// have room.
static const float kCardPadX = 1.5f;
static const float kCardLo = -0.08f, kCardHi = 1.3f;

VSOut vs_flame_card(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const Card c = g_cards[iid];
    static const float2 kCorner[6] = {float2(-1, 0), float2(1, 0), float2(1, 1),
                                      float2(-1, 0), float2(1, 1), float2(-1, 1)};
    const float2 q = kCorner[vid];
    const float x = q.x * kCardPadX;
    const float y = lerp(kCardLo, kCardHi, q.y);
    // Upright, turned about its own vertical to face the eye.
    float3 to_cam = cam_pos - c.base;
    to_cam.y = 0.0f;
    const float l = length(to_cam);
    const float3 right = l > 1e-4f ? float3(to_cam.z, 0.0f, -to_cam.x) / l : float3(1.0f, 0.0f, 0.0f);
    const float yc = max(y, 0.0f);
    const float3 p = c.base + right * (x * 0.5f * c.width) + float3(0.0f, y * c.height, 0.0f) +
                     c.lean * (c.height * yc * yc);
    VSOut o;
    o.clip = mul(float4(p, 1.0f), view_proj);
    o.uv = float2(x, y);
    o.k = float4(c.seed, c.time, c.nits, c.style);
    return o;
}

float fc_hash(float2 p) {
    const uint2 q = uint2(int2(floor(p)) + 32768);
    uint h = q.x * 0x8DA6B343u ^ q.y * 0xD8163841u;
    h ^= h >> 13;
    h *= 0x5BD1E995u;
    h ^= h >> 15;
    return float(h & 0xFFFFFFu) / 16777215.0f;
}
float fc_noise(float2 x) {
    const float2 i = floor(x), f = frac(x);
    const float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(fc_hash(i), fc_hash(i + float2(1, 0)), u.x),
                lerp(fc_hash(i + float2(0, 1)), fc_hash(i + float2(1, 1)), u.x), u.y);
}
float fc_fbm(float2 x) {
    return (0.5f * fc_noise(x) + 0.25f * fc_noise(x * 2.03f + 1.7f) + 0.125f * fc_noise(x * 4.01f + 3.1f)) /
           0.875f;
}

// The flame's half width at height y (its own 0..1): a round foot, widest a
// quarter of the way up, then narrowing to a point.
float fc_width(float y) {
    if (y < 0.25f) {
        const float r = (0.25f - y) / 0.27f;
        return sqrt(saturate(1.0f - r * r));
    }
    return pow(saturate(1.0f - (y - 0.25f) / 0.75f), 1.25f);
}

float3 fc_ramp(float h) {
    const float3 red = float3(0.55f, 0.06f, 0.01f), orange = float3(1.0f, 0.36f, 0.05f);
    const float3 yellow = float3(1.0f, 0.72f, 0.26f), white = float3(1.0f, 0.93f, 0.76f);
    if (h < 0.35f) return lerp(red, orange, h / 0.35f);
    if (h < 0.72f) return lerp(orange, yellow, (h - 0.35f) / 0.37f);
    return lerp(yellow, white, saturate((h - 0.72f) / 0.28f));
}

SceneOut ps_flame_card(VSOut i) {
    const float s = i.k.x, t = i.k.y;
    // A candle's flame (k.w 1) is smooth and steady; a torch's (0) is
    // ROUGH -- a bundle of burning fibre, not a wick -- so it sways and tears
    // far more, and is redder. A campfire's (-1, BIG) is rough too but a
    // BODY: one of five cards over a bed of embers, so less of it is torn
    // away and its edge is fuller, or the fire reads as a pale wisp.
    const float wick = saturate(i.k.w);
    const float big = saturate(-i.k.w);
    const float rough = 1.0f - wick;
    // The height flickers: a flame pumps up and down a little.
    const float hf = lerp(0.88f, 0.78f, rough) + lerp(0.22f, 0.4f, rough) * fc_noise(float2(t * 4.3f, s * 13.0f));
    const float y = i.uv.y / hf;
    // Sway (slow, the whole flame, more at the top) and turbulence (faster,
    // rising through it).
    const float sway = (fc_fbm(float2(s * 7.1f, y * 1.4f - t * 1.3f)) - 0.5f) * lerp(0.8f, 1.2f, rough) * y * y;
    const float turb = (fc_fbm(float2(i.uv.x * lerp(1.7f, 2.4f, rough) + s * 3.0f, y * lerp(lerp(2.8f, 3.8f, rough), 2.6f, big) - t * lerp(3.4f, 4.6f, rough))) - 0.5f) *
                       lerp(0.6f, 1.1f, rough) * (0.25f + y);
    const float x = i.uv.x - sway - turb;
    const float w = fc_width(y);
    float body = 0.0f;
    float d = 1.0f;
    if (y > -0.05f && y < 1.0f && w > 1e-3f) {
        // A torch's edge is ragged all the way down, not a clean outline.
        const float rag = (fc_noise(float2(x * 5.0f + s, y * 7.0f - t * 6.0f)) - 0.5f) * 0.5f * rough;
        d = abs(x) / w + rag;
        body = 1.0f - smoothstep(lerp(lerp(0.5f, 0.3f, rough), 0.5f, big), 1.0f, d);
        body *= smoothstep(-0.05f, 0.04f, y);
    }
    // Tongues: noise rising through the flame eats its upper part away --
    // half of a candle's, most of a torch's.
    const float e = fc_fbm(float2(x * lerp(2.6f, 3.4f, rough) + s * 5.0f, y * lerp(lerp(3.6f, 4.8f, rough), 3.2f, big) - t * lerp(4.2f, 5.5f, rough)));
    const float thr = lerp(-0.25f, lerp(lerp(0.62f, 0.78f, rough), 0.7f, big), pow(saturate(y), lerp(lerp(1.6f, 1.15f, rough), 1.5f, big)));
    body *= smoothstep(thr, thr + 0.2f, e);
    // `day`: 0 at night, 1 at noon, by the gain fire_glow follows the eye
    // with. A SMALL flame by day also wears a HALO: a candle's is already as
    // bright as the target holds and is a few pixels wide, so more nits
    // cannot make it seen -- the glare round it can.
    const float day = saturate(log(max(l_fire.x, 1.0f)) / 9.0f);
    const float hr = saturate(1.0f - length(float2(i.uv.x / 1.45f, (i.uv.y - 0.42f) / (i.uv.y < 0.42f ? 0.48f : 0.86f))));
    const float halo = day * (1.0f - big) * hr * hr;
    if (body <= 1e-3f && halo <= 1e-3f) discard;
    // Heat: hottest low in the middle. A torch's core is cooler -- orange,
    // white-yellow only deep inside -- or the whole flame clips to white.
    const float heat = saturate(body * (1.0f - 0.55f * saturate(y)) * (1.0f - 0.4f * saturate(d)) * lerp(lerp(1.15f, 0.92f, rough), 1.0f, big));
    // A campfire's cards overlap five deep: their colour stops short of
    // white, and their light falls off less steeply with the heat, so the
    // orange BODY of the fire shows and not only its white core.
    float3 col = fc_ramp(heat * lerp(1.0f, 0.82f, big));
    // A small flame's foot burns blue (a candle's), faint.
    const float blue = wick * exp(-max(y, 0.0f) / 0.09f) * (1.0f - heat) * 0.8f;
    col = lerp(col, float3(0.25f, 0.4f, 1.0f), saturate(blue));
    // BY DAY A FLAME IS A SOLID BRIGHT THING, not a tint over the meadow.
    // fire_glow follows the eye into daylight only to the power 0.9, which
    // left a noon campfire two stops over the scene where a night one is
    // nearly four, and its opacity was tuned over dark ground: the grass
    // showed through an orange veil. `day` puts back what the power took, lifts the cooler orange body
    // towards the core, and closes the flame up. The LIGHT it casts is
    // untouched.
    const float curve = lerp(lerp(1.5f, 0.85f, big), lerp(0.7f, 0.5f, big), day);
    // Kept yellow: at noon's exposure the tonemap takes a pale core to cream.
    col = lerp(col, col * float3(1.0f, 0.80f, 0.48f), 0.7f * day * big);
    const float nits = i.k.z * pow(heat, curve) * (1.0f + 0.25f * blue) * lerp(1.0f, lerp(1.5f, 3.0f, big), day);
    // OPACITY (premultiplied: the blend keeps 1 - a of what is behind). A
    // purely additive flame read as a pale, see-through wisp over lit
    // ground; a real one hides what is behind its body. Only where it is
    // hot enough to be bright -- a dim red edge that hid the ground would
    // darken it, a smoky fringe -- and most for a campfire's, whose body is
    // thickest.
    const float a = lerp(saturate(body) * saturate(heat * 2.0f) * lerp(lerp(0.35f, 0.55f, rough), 0.75f, big),
                         saturate(body * 1.6f) * saturate(heat * 3.5f) * 0.96f, day);
    SceneOut o;
    o.direct = float4(0.0f, 0.0f, 0.0f, a);
    o.ambient = float4(fire_glow(col * nits + float3(1.0f, 0.50f, 0.14f) * (0.055f * i.k.z * halo)), a);
    o.puddle = float4(0.0f, 0.0f, 0.0f, a);
    o.motion = float2(kMotionStatic, 0.0f);
    // An upscaler must not accumulate it (ADR-024 phase 4): it changes
    // every frame.
    o.reactive = saturate(body) * 0.9f;
    return o;
}
