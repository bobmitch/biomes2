// ---------------------------------------------------------------------------
// The player's character: a skinned mesh (engine/character/). Drawn with the
// terrain's root signature right after the rocks, so the frame's constants,
// the shadow constants and the shadow table are already bound -- the bone
// matrices arrive as root SRV t0 (model -> world, 3 x 4 rows, one per joint)
// and the character's textures through the table's range at t49..t50.
//
// Four joints a vertex, linear blend. Shaded as everything else is: the same
// sun through the cascades, sky and bounce, local lights, the flash and the
// wet world. No tangents in the vertex: the normal map's frame comes from the
// screen-space derivatives of position and uv, as the bark's does.
// ---------------------------------------------------------------------------

// A body reads the near field's probes with their visibility BLENDED over
// the eight voxels round it (hfgi.hlsli's nf_sample): one voxel's all-or-
// nothing mask stepped across a curved body as hard-edged blotches.
#define NF_BLEND_VIS 1
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/wet.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/scan.hlsli"   // what clothes are made of

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

struct Bone { float4 r0, r1, r2; };
// One body's block: its joints, and in the last record (kTintBone) its tint
// -- the player's white, a creature's its kind's (ADR-007).
StructuredBuffer<Bone> g_bones : register(t0);
static const uint kTintBone = 254;   // CharacterRenderer::kMaxJoints - 1
// Last frame's joints follow this frame's in the block (kBlockRecords).
static const uint kPrevBones = 255;  // CharacterRenderer::kMaxJoints

// Per material (layer): albedo (sRGB), and normal x, normal y DOWN the
// texture, roughness (tools/models/pack_character.py).
Texture2DArray<float4> g_char_a : register(t49);
Texture2DArray<float4> g_char_b : register(t50);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    uint4  jnt : BLENDINDICES;
    float4 wgt : BLENDWEIGHT;
    uint   mat : TEXCOORD1;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    float2 uv    : TEXCOORD2;
    nointerpolation uint mat : TEXCOORD3;
    nointerpolation float3 tint : TEXCOORD4;
    // What a building leaves the body (BuildField::body_light): x the share
    // of the sky and bounce it keeps, yzw the lamps' light on a surface
    // facing them in lux; lamp_dir the way they are.
    nointerpolation float4 room : TEXCOORD5;
    nointerpolation float3 lamp_dir : TEXCOORD6;
    nointerpolation float  fade : TEXCOORD8;   // share of pixels thrown away (ADR-018)
    // The vertex in the model's own bind space: what a procedural body's
    // fleece and hair are noise of, so they stay on it as it moves.
    float3 rest : TEXCOORD7;
    // Motion vectors (motion.hlsli): this frame's and last frame's clip
    // positions, unjittered, the vertex skinned by both poses.
    float4 mv_now  : TEXCOORD9;
    float4 mv_prev : TEXCOORD10;
    // STRAND HAIR (docs/adr-029): how much of the skin here is scalp under it,
    // and the hair's colour -- a parting shows skin in the shade of a thousand
    // roots, not a bald head. 0 on a body with none.
    float  scalp : TEXCOORD11;
    nointerpolation float3 hair : TEXCOORD12;
    float3 rest_n : TEXCOORD13;   // the normal in the bind pose: a garment's scan is laid by it
};

void skin(VSIn v, out float3 p, out float3 n) {
    float4 r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        const Bone b = g_bones[v.jnt[k]];
        r0 += b.r0 * v.wgt[k];
        r1 += b.r1 * v.wgt[k];
        r2 += b.r2 * v.wgt[k];
    }
    const float4 h = float4(v.pos, 1.0f);
    p = float3(dot(r0, h), dot(r1, h), dot(r2, h));
    n = float3(dot(r0.xyz, v.nrm), dot(r1.xyz, v.nrm), dot(r2.xyz, v.nrm));
}

// The vertex by LAST frame's pose: the block's second half (prepare()).
float3 skin_prev(VSIn v) {
    float4 r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        const Bone b = g_bones[kPrevBones + v.jnt[k]];
        r0 += b.r0 * v.wgt[k];
        r1 += b.r1 * v.wgt[k];
        r2 += b.r2 * v.wgt[k];
    }
    const float4 h = float4(v.pos, 1.0f);
    return float3(dot(r0, h), dot(r1, h), dot(r2, h));
}

VSOut vs_character(VSIn v) {
    VSOut o;
    skin(v, o.world, o.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(skin_prev(v) - cam_pos);
    o.uv = v.uv;
    o.mat = v.mat;
    o.rest = v.pos;
    o.rest_n = v.nrm;
    o.tint = g_bones[kTintBone].r0.rgb;
    o.room = float4(g_bones[kTintBone].r0.w, g_bones[kTintBone].r1.xyz);
    o.lamp_dir = g_bones[kTintBone].r2.xyz;
    o.fade = g_bones[kTintBone].r2.w;
    const uint hc = uint(g_bones[kTintBone].r1.w + 0.5f);
    o.scalp = (hc != 0u && (v.mat & 0x80000000u) == 0u) ? float((v.mat >> 16) & 0xFFu) * (1.0f / 255.0f) : 0.0f;
    o.hair = float3((hc >> 16) & 0xFFu, (hc >> 8) & 0xFFu, hc & 0xFFu) * (1.0f / 255.0f);
    return o;
}

float4 vs_character_shadow(VSIn v) : SV_Position {
    float3 p, n;
    skin(v, p, n);
    return mul(float4(p, 1.0f), view_proj);
}

// A local light's shadow face (Renderer::record_lights). The caller puts
// the light's position in cam_pos and a clear radius in far_plane: the
// carried torch sits just over the fist, and the hand round it would black
// out its whole light, so nothing of the body within that radius of the
// flame casts. 0 for every other light.
struct LightShadowOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
};

LightShadowOut vs_character_light_shadow(VSIn v) {
    LightShadowOut o;
    float3 n;
    skin(v, o.world, n);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    return o;
}

void ps_character_light_shadow(LightShadowOut i) {
    const float3 d = i.world - cam_pos;
    if (dot(d, d) < far_plane * far_plane) discard;
}

// ---- procedural bodies (ADR-017 decision 5; engine/character/quadruped.h) ----
// A packed material: bit 31, a class in bits 24..30, the vertex's sRGB colour
// in the low 24. uv.x is the class's own number: the fleece's amount on a
// coat, the ridge count along a horn.
static const uint kQuadBit = 0x80000000u;

// An integer hash of the lattice cell (a float product hash drew the wool
// as a checkerboard of squares).
float q_hash(float3 p) {
    uint3 q = uint3(int3(p) + 4096);
    uint h = q.x * 0x8DA6B343u ^ q.y * 0xD8163841u ^ q.z * 0xCB1AB31Fu;
    h ^= h >> 13;
    h *= 0x5BD1E995u;
    h ^= h >> 15;
    return float(h & 0xFFFFFFu) / 16777215.0f;
}
float q_noise(float3 x) {
    const float3 i = floor(x), f = frac(x);
    const float3 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(lerp(q_hash(i), q_hash(i + float3(1, 0, 0)), u.x),
                     lerp(q_hash(i + float3(0, 1, 0)), q_hash(i + float3(1, 1, 0)), u.x), u.y),
                lerp(lerp(q_hash(i + float3(0, 0, 1)), q_hash(i + float3(1, 0, 1)), u.x),
                     lerp(q_hash(i + float3(0, 1, 1)), q_hash(i + float3(1, 1, 1)), u.x), u.y), u.z);
}

// What the procedural surface needs from derivatives, taken at the TOP of
// the pixel shader in uniform flow -- a derivative inside a branch that
// varies across a 2x2 quad is undefined (ADR-008's `cloud` mode lost a whole
// kind to NaN that way) and the classes below vary per triangle.
struct QuadSample {
    uint cls;
    float px;        // metres of the body under a pixel
    float h;         // the class's bump height
    float dhx, dhy;  // and its screen derivatives
    float3 sx, sy;   // the world position's screen derivatives
    float clump, crimp, hair, ridge, kr;
    float kb;        // how resolved uv.y's bars are (a feather's barring)
};

QuadSample quad_sample(VSOut i) {
    QuadSample q;
    q.cls = (i.mat >> 24) & 0x7Fu;
    q.px = length(fwidth(i.rest)) + 1e-5f;
    const float k1 = saturate(0.05f / q.px - 0.5f), k2 = saturate(0.015f / q.px - 0.5f);
    q.clump = 0.65f * q_noise(i.rest * 22.0f) + 0.35f * q_noise(mul(i.rest, float3x3(0.6f, 0.8f, 0.0f, -0.8f, 0.6f, 0.0f, 0.0f, 0.0f, 1.0f)) * 41.0f + 7.3f);
    q.crimp = q_noise(i.rest * 95.0f);
    q.hair = q_noise(i.rest * float3(140.0f, 40.0f, 18.0f));
    q.kr = saturate(0.25f / max(fwidth(i.uv.x), 1e-4f) - 0.5f);
    q.kb = saturate(0.25f / max(fwidth(i.uv.y), 1e-4f) - 0.5f);
    q.ridge = 0.5f + 0.5f * sin(i.uv.x * 6.2831853f);
    const float fl = saturate(i.uv.x);
    // Only the SMOOTH noise is bumped: value noise's derivative jumps at
    // every cell wall, so a bump from its fine octaves draws a grid of
    // squares. The fine detail goes into the colour instead.
    const float h_coat = q.clump * lerp(0.25f, 1.0f, fl) * k1;
    const float h_skin = 0.0f;
    const float h_horn = q.ridge * q.kr;
    // A FEATHER row is a step: raised at the tip of each, where it lies
    // over the next.
    const float h_feather = (1.0f - frac(i.uv.x)) * q.kr;
    q.h = q.cls == 0u ? h_coat : (q.cls == 1u ? h_skin : (q.cls == 2u ? h_horn : (q.cls == 5u ? h_feather : 0.0f)));
    q.dhx = ddx(q.h);
    q.dhy = ddy(q.h);
    q.sx = ddx(i.world);
    q.sy = ddy(i.world);
    return q;
}

// Bump mapping on a surface with no parameterisation (Mikkelsen 2010).
float3 q_bump(float3 n, QuadSample q, float strength) {
    const float3 r1 = cross(q.sy, n), r2 = cross(n, q.sx);
    const float det = dot(q.sx, r1);
    const float3 grad = sign(det) * (q.dhx * r1 + q.dhy * r2);
    const float3 p = abs(det) * n - grad * strength;
    return dot(p, p) > 1e-20f ? normalize(p) : n;
}

void quad_surface(VSOut i, QuadSample q, float3 n, out float3 albedo, out float rough, out float3 ns,
                  out float metal, out float3 emit) {
    const uint c = i.mat & 0xFFFFFFu;
    const float3 srgb = float3((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu) / 255.0f;
    albedo = srgb_to_linear(srgb);
    ns = n;
    rough = 0.8f;
    metal = 0.0f;
    emit = 0.0f;
    const float k1 = saturate(0.05f / q.px - 0.5f), k2 = saturate(0.015f / q.px - 0.5f);
    if (q.cls == 0u) {
        // COAT: wool in clumps a few centimetres across, crimped finer inside
        // them, darker in the gaps; or short hair streaked along the body
        // when the fleece is light.
        const float fl = saturate(i.uv.x);
        // A SADDLE: uv.y is a smooth field over the flank, thresholded here
        // per pixel, so its edge is a curve and not the triangles' zigzag.
        // Its colour rides in the body's tint record.
        const float sw = smoothstep(0.0f, 0.22f, i.uv.y + (q.clump - 0.5f) * 0.12f);
        albedo = lerp(albedo, srgb_to_linear(i.tint), sw);
        const float wool = 0.74f + 0.26f * smoothstep(0.2f, 0.75f, q.clump * k1 + (1.0f - k1) * 0.55f);
        const float fine = 1.0f - 0.08f * k2 * (q.crimp - 0.5f);
        albedo *= lerp(1.0f - 0.14f * k2 * (1.0f - q.hair), wool * fine, fl);
        rough = lerp(0.82f, 0.95f, fl);
        ns = q_bump(n, q, lerp(0.02f, 0.06f, fl));
    } else if (q.cls == 1u) {
        albedo *= 0.9f + 0.1f * q.crimp * k2;   // SKIN: bare face and legs, a fine mottle
        rough = 0.62f;
        ns = q_bump(n, q, 0.006f);
    } else if (q.cls == 2u) {
        // HORN: ridged across its length, darker in each groove.
        albedo *= lerp(1.0f, 0.72f + 0.28f * q.ridge, q.kr) * (0.9f + 0.1f * q.clump);
        rough = 0.5f;
        ns = q_bump(n, q, 0.012f);
    } else if (q.cls == 3u) {
        rough = 0.45f;                           // HOOF
    } else if (q.cls == 5u) {
        // FEATHER (the eagle, ADR-022; engine/character/bird.h): uv.x counts
        // rows of overlapping feathers, 0 at each one's tip -- darker towards
        // the tip, its very edge pale, a fine streak along the vane -- and
        // uv.y >= 0 bars a flight feather in the body's tint record's grey.
        const float row = frac(i.uv.x);
        const float shade = lerp(1.0f, lerp(0.74f, 1.0f, smoothstep(0.0f, 0.45f, row)), q.kr);
        const float fringe = (1.0f - smoothstep(0.0f, 0.07f, row)) * q.kr;
        albedo *= shade * (0.93f + 0.07f * lerp(0.5f, q.hair, k2));
        albedo = lerp(albedo, albedo * 1.45f + 0.015f, fringe * 0.55f);
        if (i.uv.y >= 0.0f) {
            const float bar = smoothstep(0.3f, 0.7f, 0.5f + 0.5f * sin(i.uv.y * 6.2831853f));
            albedo = lerp(albedo, srgb_to_linear(i.tint), bar * q.kb * 0.55f);
        }
        rough = 0.72f;
        ns = q_bump(n, q, 0.004f);
    } else if (q.cls == 6u) {
        // WOOD (a held item's haft, ADR-025; engine/character/held_item.cpp):
        // grain along the item's +Y, which is up its handle.
        const float grain = q_noise(i.rest * float3(160.0f, 7.0f, 160.0f));
        const float fleck = q_noise(i.rest * float3(420.0f, 30.0f, 420.0f));
        albedo *= lerp(1.0f, 0.78f + 0.3f * grain, k1) * lerp(1.0f, 0.93f + 0.1f * fleck, k2);
        rough = 0.7f;
    } else if (q.cls == 7u) {
        // STONE (a knapped head): blotched, with fine dark grains.
        const float blot = q_noise(i.rest * 45.0f);
        const float grit = q_noise(i.rest * 380.0f);
        albedo *= lerp(1.0f, 0.78f + 0.4f * blot, k1) * lerp(1.0f, 0.86f + 0.2f * grit, k2);
        rough = 0.72f;
    } else if (q.cls == 8u || q.cls == 11u) {
        // COPPER and METAL: a metal, its colour the reflectance; hammered
        // (rougher in patches), copper going dull and darker in places.
        const float ham = q_noise(i.rest * 70.0f);
        // Copper is worked by hand and dulled: partly metal, so its colour
        // still reads where there is no bright sky to reflect.
        metal = q.cls == 8u ? 0.7f : 1.0f;
        rough = lerp(0.3f, 0.52f, ham * k1);
        if (q.cls == 8u) albedo *= lerp(1.0f, 0.8f + 0.3f * q_noise(i.rest * 23.0f), k1);
    } else if (q.cls == 9u) {
        // LEATHER (a binding): uv.x counts its turns round the handle, each
        // a ridge with a dark line where it meets the next.
        const float turn = frac(i.uv.x);
        albedo *= lerp(1.0f, 0.7f + 0.3f * smoothstep(0.0f, 0.25f, turn) * smoothstep(1.0f, 0.7f, turn), q.kr);
        rough = 0.78f;
    } else if (q.cls == 13u) {
        // HAIR STAND-IN: a beard where no strands are drawn (a satyr's, far off).
        albedo *= 0.72f + 0.5f * lerp(0.5f, q.hair, k2);
        rough = 0.6f;
        ns = q_bump(n, q, 0.03f);
    } else if (q.cls == 14u) {
        // EAR: short velvet, or the bare inside of it.
        albedo *= 0.9f + 0.1f * q.crimp * k2;
        rough = 0.7f;
    } else if (q.cls == 12u) {
        // WORKED HORN (a knife's blade, a pick's point): polished, faint
        // streaks along its length (uv.x runs along it).
        const float streak = q_noise(float3(i.rest.x * 220.0f, i.uv.x * 0.6f, i.rest.z * 220.0f));
        albedo *= lerp(1.0f, 0.86f + 0.2f * streak, k1);
        rough = 0.42f;
    } else if (q.cls == 10u) {
        // EMBERS (a torch's head): charred, glowing in its cracks. The glow is
        // a fire's, scaled to the eye as a flame is (fire_glow).
        const float crack = smoothstep(0.62f, 0.85f, q_noise(i.rest * 90.0f + float3(0.0f, frac(l_wet.w * 0.07f) * 9.0f, 0.0f)));
        albedo *= 0.22f;
        rough = 0.9f;
        emit = fire_glow(float3(30.0f, 9.0f, 1.5f) * crack);
    } else {
        rough = 0.12f;                           // EYE: wet and glossy
    }
}

// CLOTH (class 15 leather, 16 wool, engine/character/garment.cpp): a CC0 scan laid on the
// garment in its bind pose, so it goes with the body. uv.x is how far in from
// the nearest edge, metres; uv.y the scan's row, and in its fraction how open
// the point stands to the sky.
void cloth_surface(VSOut i, float3 n, float3 v, float px, float3 rx, float3 ry, float3 wx, float3 wy,
                   out float3 albedo, out float rough, out float3 ns, out float open) {
    const uint c = i.mat & 0xFFFFFFu;
    albedo = srgb_to_linear(float3((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu) / 255.0f);
    ns = n;
    rough = 0.7f;
    const float row = floor(i.uv.y);
    open = saturate((i.uv.y - row) / 0.98f);
    const float k1 = saturate(0.05f / px - 0.5f);
    // Handled, sat on, rained on: blotches a hand across, and finer.
    const float wear = 0.6f * q_noise(i.rest * 9.0f + 3.0f) + 0.4f * q_noise(i.rest * 27.0f);
    const bool wool = (i.mat >> 24) == 0x90u;
    float tone = wool ? lerp(0.86f, 1.10f, wear) : lerp(0.74f, 1.22f, wear);
    // The edge is worn pale and the stitching pulls a crease in behind it.
    const float e = i.uv.x;
    tone *= 1.0f + 0.35f * k1 * (1.0f - smoothstep(0.0f, 0.006f, e));
    tone *= 1.0f - 0.38f * k1 * smoothstep(0.007f, 0.0125f, e) * (1.0f - smoothstep(0.0125f, 0.021f, e));
    albedo *= tone;
    rough = wool ? 0.95f : lerp(0.62f, 0.82f, wear);
    if (wool) {
        // Homespun: flecked, and a nap that stands out against the light where the
        // cloth turns away.
        const float k2 = saturate(0.012f / px - 0.5f);
        albedo *= lerp(1.0f, 0.78f + 0.44f * q_noise(i.rest * float3(420.0f, 150.0f, 420.0f)), k2);
        albedo *= lerp(1.0f, 0.90f + 0.2f * q_noise(i.rest * 130.0f + 11.0f), k1);
        const float turn = 1.0f - saturate(dot(n, v));
        albedo *= 1.0f + 0.55f * turn * turn * turn;
    }
    if (row < 0.0f) return;
    const ScanMaterial M = g_scan_mat[uint(row)];
    if (M.ground_layer < 0.0f) return;
    const float3 rn = normalize(i.rest_n);
    float3 bw = pow(abs(rn), 6.0f);
    bw /= bw.x + bw.y + bw.z;
    const ScanSample s = scan_triplanar(M.ground_layer, M.ground_inv_tile, (wool ? 0.62f : 1.0f) * i.rest, rn, bw, (wool ? 0.62f : 1.0f) * rx, (wool ? 0.62f : 1.0f) * ry);
    albedo *= clamp(s.albedo * M.ground_tint, 0.25f, 2.0f);
    rough = clamp(rough * s.rough / max(M.ground_scan_rough, 0.05f), 0.35f, 1.0f);
    open *= lerp(1.0f, s.ao, 0.7f);
    // Its relief, from the bind pose to where the pose has put it: along the
    // two screen steps, which are the same two steps on both.
    const float3 t = normalize(s.n) - rn * dot(normalize(s.n), rn);
    const float a = dot(rx, rx), b = dot(rx, ry), d = dot(ry, ry), det = a * d - b * b;
    if (det > 1e-20f) {
        const float u = (d * dot(t, rx) - b * dot(t, ry)) / det, v = (a * dot(t, ry) - b * dot(t, rx)) / det;
        const float3 w = wx * u + wy * v;
        const float l = length(w);
        ns = normalize(n + w * (min(l, 1.5f) / max(l, 1e-6f)) * (wool ? 1.5f : 1.3f));
    }
}

SceneOut ps_character(VSOut i, bool front : SV_IsFrontFace) {
    // Every material in the kit is double sided, and the draw culls nothing:
    // a back face takes the other side's normal.
    float3 n = normalize(i.nrm) * (front ? 1.0f : -1.0f);
    const float3 v = normalize(cam_pos - i.world);
    float3 albedo, ns;
    float rough;
    // Both paths' derivatives and samples in uniform flow, then choose: a
    // procedural body and the pack are different draws, but the compiler
    // cannot know that, and a gradient in a branch is undefined.
    const QuadSample qs = quad_sample(i);
    const float3 layer = float3(i.uv, float(i.mat & 0xFFFFu));
    const float4 a = g_char_a.Sample(g_scan_samp, layer);
    const float4 b = g_char_b.Sample(g_scan_samp, layer);
    // The normal map, in a frame from the derivatives (Schueler).
    const float3 dp1 = qs.sx, dp2 = qs.sy;
    const float2 du1 = ddx(i.uv), du2 = ddy(i.uv);
    // A body fading out (ADR-018): the trees' 4 x 4 dither, after every
    // derivative above is taken.
    if (i.fade > 0.001f) {
        const uint2 fp = uint2(i.clip.xy) & 3u;
        const float kDither[16] = {0.0625f, 0.5625f, 0.1875f, 0.6875f, 0.8125f, 0.3125f, 0.9375f, 0.4375f,
                                   0.2500f, 0.7500f, 0.1250f, 0.6250f, 1.0000f, 0.5000f, 0.8750f, 0.3750f};
        if (i.fade >= kDither[fp.y * 4u + fp.x]) discard;
    }
    float metal = 0.0f, open = 1.0f;
    float3 emit = 0.0f;
    const float3 rest_x = ddx(i.rest), rest_y = ddy(i.rest);
    if ((i.mat >> 24) == 0x8Fu || (i.mat >> 24) == 0x90u) {
        cloth_surface(i, n, v, qs.px, rest_x, rest_y, qs.sx, qs.sy, albedo, rough, ns, open);
    } else if ((i.mat & kQuadBit) != 0u) {
        quad_surface(i, qs, n, albedo, rough, ns, metal, emit);   // its tint is its saddle's colour
    } else {
        const float3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
        const float3 T = dp2perp * du1.x + dp1perp * du2.x;
        const float3 B = dp2perp * du1.y + dp1perp * du2.y;
        const float tb = max(dot(T, T), dot(B, B));
        ns = n;
        if (tb > 1e-24f) {
            const float inv = rsqrt(tb);
            const float2 tn = b.xy * 2.0f - 1.0f;
            const float tz = sqrt(saturate(1.0f - dot(tn, tn)));
            const float3 p = T * inv * tn.x + B * inv * tn.y + n * tz;
            if (dot(p, p) > 1e-8f) ns = normalize(p);
        }
        albedo = lerp(a.rgb * i.tint, srgb_to_linear(i.hair) * 0.9f, i.scalp * 0.8f);
        rough = clamp(b.z, 0.08f, 1.0f);
    }
    // Rain: cloth and skin are porous-ish; between soil and rock.
    wet_surface(albedo, rough, ns, n, 0.6f, wet_at(i.world, n));
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) : 0.0f;
    Surface s = make_surface(albedo, rough, ns, v);
    s.metal = metal;
    // INDOORS A BODY KEEPS WHAT THE ROOM KEEPS. The walls round it take
    // their sky and bounce through the surface cache; a body has no
    // lightmap, so it takes the same cast made at its own middle on the CPU
    // -- one scalar for the whole body, which is the air's answer and not a
    // surface's -- or a player in a sealed room is lit like the meadow
    // outside against an eye held seven stops under it. The lamps arrive
    // as a wall's do -- irradiance, albedo / kPi back to radiance leaving --
    // from their own direction, wrapped a little because a panel a metre
    // across is not a point. No shadow: the CPU's ray was the shadow.
    const float lamp_lam = saturate((dot(ns, i.lamp_dir) + 0.3f) * (1.0f / 1.3f));
    const float3 from_lamps = s.albedo * (1.0f - s.metal) * i.room.yzw * (lamp_lam / kPi);
    SceneOut o = scene_out(sun_light(s, sh), (ambient_light(s, i.world) * i.room.x + from_lamps) * open +
                           local_lights(s, i.world, i.clip) + flash_light(s, i.world) + emit,
                           i.world, cam_pos, far_plane);
    o.motion = motion_uv(i.mv_now, i.mv_prev);
    return o;
}
