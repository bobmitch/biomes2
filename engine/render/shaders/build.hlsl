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

struct BuildInst {
    float3 pos;  float look;     // `look` is the piece's KIND: which grain
    float4 rot;
    float3 tint; float mode;
    // `emit` is linear nits (ADR-010 decision 7). `lm` is THIS PIECE'S
    // TILE ORIGIN in the surface cache, packed oy * kLmW + ox -- exact in
    // a float, since the atlas is 2048 x 2048 and 2^24 is where exactness
    // ends. Negative is no cache: the ghost, the markers, and a piece the
    // atlas had no room for. It was `pad`, which is the precedent this
    // struct is made of (the grain in a float of padding, a marker's half
    // extents in `tint`): one root SRV, one struct, nowhere else to put a
    // value.
    float3 emit; float lm;
    float3 prev_pos; float straw;   // `straw`: which groups a covered roof shows; last frame (motion vectors): a placed piece's is its own
    float4 prev_rot;
};
StructuredBuffer<BuildInst> g_build : register(t0);

// THE SURFACE CACHE (docs/adr-012, phase 0). One atlas, a tile per placed
// piece, a rect per face; the vertex carries its texel coordinate within
// the tile and the instance carries the tile's origin, so the pixel shader
// never has to know which face it is on. PHASE 0 FILLS IT WITH A CONSTANT:
// at 1.0 this is the identity and the picture is what it is with the cache
// off. t31 is the register ADR-011 phase 3's cascade had, and the heap slot
// is the one the probe work freed.
Texture2D<float4> g_build_lm : register(t31);
// KEEP IN STEP WITH BuildLightmap::kW / kH (build_lightmap.h), which
// static_asserts against these numbers.
static const float kLmW = 4096.0f;
static const float kLmH = 4096.0f;

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    // The vertex's texel coordinate in its TYPE's tile (piece_table.h).
    float2 lm  : TEXCOORD0;
    // What a DETAILED mesh's vertex is made of: 0 the piece's own grain
    // (every box), 1 stone, 2 a log, 3 the ember bed (piece_table.h).
    float  mat : TEXCOORD1;
    // A round stick's axis, zero on everything else (piece_table.h).
    float3 tan : TEXCOORD2;
    // The EXPLICIT texture coordinate, metres (piece_table.h): what a raft
    // -- a thing that moves -- is textured by.
    float2 uv  : TEXCOORD3;
};

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    nointerpolation float3 tint : TEXCOORD2;
    nointerpolation float  mode : TEXCOORD3;
    nointerpolation float3 emit : TEXCOORD8;
    // The grain lives in MODEL space, so the pixel shader needs the model
    // position (per pixel), the face it is on and the kind (both constant
    // over a face), and the pose to put a bent normal back in the world.
    float3 local : TEXCOORD4;
    nointerpolation float3 lnrm : TEXCOORD5;
    nointerpolation float4 qrot : TEXCOORD6;
    nointerpolation float  look : TEXCOORD7;
    // The surface cache's texel coordinate, already in ATLAS space: the
    // vertex's tile-space coordinate plus the instance's tile origin. x
    // negative means this piece has no cache.
    float2 lm : TEXCOORD9;
    // INTERPOLATED: a fringe card's fraction is how far down the card the
    // pixel is (6 at its top, 6.99 at its tip). Every other mesh has one
    // value per triangle, which interpolates to itself.
    float mat : TEXCOORD10;
    // Where this piece starts in its scan, from where it stands: a run of
    // identical walls must not repeat one photograph panel by panel.
    nointerpolation float2 uvoff : TEXCOORD11;
    // A round stick's axis, model space (one value a tube) -- or, on STRAW,
    // its occlusion, its tuft's tone and its group (thatch.cpp).
    float3 ltan : TEXCOORD12;
    float2 uv : TEXCOORD13;                       // the explicit texture coordinate
    float4 mv_now  : TEXCOORD14;                  // motion vectors (motion.hlsli)
    float4 mv_prev : TEXCOORD15;
    // The texels of the faces over the two nearest rims (worn_stone); on stone
    // alone.
    nointerpolation float4 lm2 : TEXCOORD16;
};

float3 qrot_build(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// THATCH SHOWS AN EAVE, A VERGE AND A RIDGE ONLY WHERE THE ROOF ENDS
// (thatch.h): those vertices carry a group, and an instance whose edge another
// roof carries on from collapses them to a point outside the view.
bool is_stone(float mat) { return mat > 17.5f && mat < 18.5f; }
bool is_chest(float mat) { return mat > 19.5f && mat < 22.5f; }
// A WORKBENCH'S OR A BED'S (furniture.h has the numbers).
bool is_furniture(float mat) { return mat > 29.5f; }

bool straw_hidden(float mat, float group, float mask) {
    if (!((mat > 3.5f && mat < 4.5f) || (mat > 5.5f && mat < 7.5f))) return false;
    return ((uint(mask + 0.5f) >> uint(group + 0.5f)) & 1u) == 0u;
}

// ---------------------------------------------------------------------------
// WORN STONE (build_block, piece_table.cpp, has the mesh's side of this). The
// vertex says which row of its stone it is on; what the years did is worked out
// here from the WORLD position, so no two blocks of a wall are chipped alike.
float stone_hash(int3 c) {
    uint h = uint(c.x) * 0x8DA6B343u ^ uint(c.y) * 0xD8163841u ^ uint(c.z) * 0xCB1AB31Fu;
    h = (h ^ (h >> 13)) * 0x5BD1E995u;
    return float((h ^ (h >> 15)) & 0xFFFFu) / 65535.0f;
}
float stone_noise(float3 p) {
    const float3 c = floor(p);
    float3 f = p - c;
    f = f * f * (3.0f - 2.0f * f);
    const int3 i = int3(c);
    const float a = lerp(lerp(stone_hash(i), stone_hash(i + int3(1, 0, 0)), f.x),
                         lerp(stone_hash(i + int3(0, 1, 0)), stone_hash(i + int3(1, 1, 0)), f.x), f.y);
    const float b = lerp(lerp(stone_hash(i + int3(0, 0, 1)), stone_hash(i + int3(1, 0, 1)), f.x),
                         lerp(stone_hash(i + int3(0, 1, 1)), stone_hash(i + int3(1, 1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}
// How far a dressed face swells, metres, 0 to 7 mm.
float stone_swell(float3 q) { return 0.0045f * stone_noise(q * 2.7f) + 0.0026f * stone_noise(q * 7.9f + 31.0f); }

// By row in from the edge (0 the joint's floor .. 3 the flat's start, 4 the
// flat), at a joint inside the piece [0] and at the piece's own rim [1]: how
// deep; how far the normal leans out over the edge; and the share of the
// stone's own standing-proud it takes.
static const float kRowDeep[2][5] = {{0.015f, 0.012f, 0.0045f, 0.0f, 0.0f}, {0.007f, 0.004f, 0.0016f, 0.0f, 0.0f}};
static const float kRowLean[2][5] = {{0.0f, 0.9f, 0.65f, 0.06f, 0.0f}, {0.95f, 0.65f, 0.35f, 0.05f, 0.0f}};
// What a unit of wear does to each row: how much deeper, and how much further in
// from the edge. In order, so a deep chip stays a slope and never folds over.
static const float kWearDeep[2][5] = {{0.006f, 0.005f, 0.004f, 0.0f, 0.0f}, {0.009f, 0.006f, 0.003f, 0.0f, 0.0f}};
static const float kWearIn[2][5] = {{0.0f, 0.004f, 0.013f, 0.022f, 0.0f}, {0.0f, 0.0095f, 0.015f, 0.024f, 0.0f}};
static const float kRowProud[5] = {0.0f, 0.4f, 0.8f, 1.0f, 1.0f};

void worn_stone(BuildInst b, inout float3 p, inout float3 n, inout float3 tan, inout float2 uv, out float4 over) {
    const uint code = uint(tan.z + 0.5f);
    const uint2 c = uint2(code % 20u, code / 20u);
    const uint2 row = c % 5u, rim = c / 10u;
    const float2 sgn = float2((c / 5u) % 2u) * -2.0f + 1.0f;     // towards the stone's middle
    const float3 an = abs(n), fn = n;
    const float3 a1 = an.x > 0.5f ? float3(0, 0, 1) : float3(1, 0, 0);
    const float3 a2 = an.y > 0.5f ? float3(0, 0, 1) : float3(0, 1, 0);
    // A ghost is carried about: worn by where it is, it would crawl.
    const float3 q = b.mode > 0.5f ? p + 7.0f : b.pos + qrot_build(b.rot, p);
    // Wear: gentle everywhere, chips here and there, and now and then a corner
    // knocked off. 0 to about 2.8.
    const float worn = 0.55f * stone_noise(q * 3.3f + 11.0f) +
                       1.10f * smoothstep(0.50f, 0.88f, stone_noise(q * 7.3f)) +
                       1.20f * smoothstep(0.66f, 0.92f, stone_noise(q * 2.3f + 77.0f));
    // The mason's lime: here raked out, there still near flush.
    const float raked = lerp(0.45f, 1.15f, smoothstep(0.25f, 0.75f, stone_noise(q * 1.9f + 53.0f)));
    // The stone's own number in THIS block, and from it how proud it stands and
    // which way it was set a degree or two out of true.
    const float h = frac(0.5f * tan.x + 0.5f + dot(b.pos, float3(0.6180f, 0.2718f, 0.3819f)));
    const float2 tilt = float2(frac(h * 13.7f), frac(h * 41.3f)) - 0.5f;
    float deep = 0.0f, proud = 1.0f, joint = 0.0f, rimmed = 0.0f;
    float2 lean = 0.0f, run = 0.0f;
    [unroll] for (int k = 0; k < 2; ++k) {
        const uint r = row[k], m = rim[k];
        const float dk = kRowDeep[m][r] * (r < 2u ? raked : 1.0f) + worn * kWearDeep[m][r];
        deep = max(deep, dk);
        run[k] = -sgn[k] * dk;
        proud = min(proud, kRowProud[r]);
        lean[k] = -sgn[k] * kRowLean[m][r];
        const float w = r == 0u ? 1.0f : (r == 1u ? 0.75f : (r == 2u ? 0.2f : 0.0f));
        if (m == 0u) joint = max(joint, w); else rimmed = max(rimmed, r < 3u ? 1.0f : 0.0f);
    }
    // At a rim the edge itself draws in as far as it is deep, whichever face
    // asks: the two faces of a corner land on one point.
    float2 inward;
    [unroll] for (int j = 0; j < 2; ++j)
        inward[j] = row[j] == 0u ? (rim[j] == 1u ? deep : 0.0f)
                  : kWearIn[rim[j]][row[j]] * worn;
    float lift = 0.0f;
    if (proud > 0.0f) {
        const float s0 = stone_swell(q);
        const float3 w1 = qrot_build(b.rot, a1), w2 = qrot_build(b.rot, a2);
        const float e = 0.05f;
        const float2 g = float2(stone_swell(q + w1 * e) - s0, stone_swell(q + w2 * e) - s0) / e;
        lift = proud * (0.005f * h + s0);
        lean -= proud * (g * 1.5f + tilt * 0.07f);
    }
    p += fn * (lift - deep) + a1 * (sgn.x * inward.x) + a2 * (sgn.y * inward.y);
    n = normalize(fn + a1 * lean.x + a2 * lean.y);
    // The photograph runs DOWN the joint's wall instead of stretching over it.
    uv += float2(run.x, an.y > 0.5f ? run.y : -run.y);
    const uint two = uint(tan.y + 0.5f);
    over = float4(two % 64u, (two / 64u) % 64u, (two / 4096u) % 64u, two / 262144u) + 0.5f;
    tan = float3(h, joint * lerp(0.6f, 1.0f, saturate(raked)), rimmed);
}

// A CHEST (build_chest, piece_table.cpp): its lid's vertices turn about the hinge, whose
// place is in `look`, by the instance's `straw` -- which also says how full it is, and so
// which of the pouches in it are there: none of them while it is shut.
bool chest_hidden(float mat, float level, float straw) {
    return is_chest(mat) && level > 0.5f && (level > floor(straw / 1048576.0f) + 0.5f || fmod(straw, 1024.0f) < 0.5f);
}
void chest_lid(float mat, float look, float straw, bool was, inout float3 p, inout float3 n) {
    if (mat < 20.9f || mat > 22.5f) return;
    const float packed = floor(look / 8.0f);
    const float y = fmod(packed, 512.0f) / 200.0f, z = -fmod(floor(packed / 512.0f), 512.0f) / 200.0f;
    const float a = fmod(was ? floor(straw / 1024.0f) : straw, 1024.0f) * (2.0f / 1023.0f);
    float sn, cs;
    sincos(a, sn, cs);
    const float2 d = float2(p.y - y, p.z - z);
    p.yz = float2(y + d.x * cs + d.y * sn, z + d.y * cs - d.x * sn);
    n.yz = float2(n.y * cs + n.z * sn, n.z * cs - n.y * sn);
}

VSOut vs_build(VSIn v, uint iid : SV_InstanceID) {
    const BuildInst b = g_build[iid];
    VSOut o;
    // A marker is the unit bar at the size its `tint` asks for; every
    // other mode draws its model as it is.
    float3 p = b.mode > 2.5f ? v.pos * b.tint : v.pos;
    o.lm2 = -1.0f;
    float3 before = p, unused = v.nrm;
    chest_lid(v.mat, b.look, b.straw, true, before, unused);
    chest_lid(v.mat, b.look, b.straw, false, p, v.nrm);
    if (is_stone(v.mat)) { worn_stone(b, p, v.nrm, v.tan, v.uv, o.lm2); before = p; }
    o.world = b.pos + qrot_build(b.rot, p);
    o.nrm = qrot_build(b.rot, v.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    if (straw_hidden(v.mat, v.tan.z, b.straw) || chest_hidden(v.mat, v.tan.z, b.straw)) o.clip = float4(2.0f, 2.0f, 2.0f, 1.0f);
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(b.prev_pos + qrot_build(b.prev_rot, before) - cam_pos);
    o.tint = b.tint;
    o.emit = b.emit;
    o.mode = b.mode;
    o.local = p;
    o.lnrm = v.nrm;
    o.qrot = b.rot;
    o.look = b.look;
    o.mat = v.mat;
    o.ltan = v.tan;
    o.uv = v.uv;
    o.uvoff = frac(b.pos.xz * float2(0.6180339f, 0.3819660f) + b.pos.y * 0.2718f) * 7.0f;
    o.lm = b.lm >= 0.0f ? float2(fmod(b.lm, kLmW) + v.lm.x, floor(b.lm / kLmW) + v.lm.y)
                        : float2(-1.0f, -1.0f);
    if (b.lm >= 0.0f) o.lm2 += float2(fmod(b.lm, kLmW), floor(b.lm / kLmW)).xyxy;
    return o;
}

// THE SHADOW PASS CARRIES THE OPENING TOO, and it has to: a window whose
// hole is a discard in the colour pass alone would let the eye see
// through it and still cast the shadow of a solid wall, which is the
// whole of what a window is for.
struct ShadowOut {
    float4 clip  : SV_Position;
    float3 local : TEXCOORD0;
    nointerpolation float3 lnrm : TEXCOORD1;
    nointerpolation float  look : TEXCOORD2;
    float mat : TEXCOORD3;
    float2 uv : TEXCOORD4;      // a card of straw's, cut as in the colour pass
};

ShadowOut vs_build_shadow(VSIn v, uint iid : SV_InstanceID) {
    const BuildInst b = g_build[iid];
    ShadowOut o;
    chest_lid(v.mat, b.look, b.straw, false, v.pos, v.nrm);
    o.clip = mul(float4(b.pos + qrot_build(b.rot, v.pos), 1.0f), view_proj);
    if (straw_hidden(v.mat, v.tan.z, b.straw) || chest_hidden(v.mat, v.tan.z, b.straw)) o.clip = float4(2.0f, 2.0f, 2.0f, 1.0f);
    o.local = v.pos;
    o.lnrm = v.nrm;
    o.look = b.look;
    o.mat = v.mat;
    o.uv = v.uv;
    return o;
}

// WHAT THE DRAW IS TOLD ABOUT A PIECE'S SHAPE, unpacked (build_renderer.cpp
// packs it): the KIND in the low three bits, then the opening in
// centimetres, width and height, and WHERE UP THE PIECE its middle is, in
// quarter metres -- or, for a STAIR, its plan RUN and its CLIMB in the
// first two, which is the pitch its stringers' grain has to follow and a
// direction nothing else here knows. The three fields are "what the shader
// needs to know about the shape beyond its kind", and no piece needs both.
// Everything solid is just its kind, so this returns zeroes and costs four
// instructions.
//
// THE THIRD FIELD IS NOT DECORATION. A wall's model origin is at its FOOT
// -- `local.y` runs 0 to h -- and the test below was `abs(local.y)`, which
// centres the hole on y = 0: the shipping window was drawn as a letterbox
// slot at floor level, with half of it below the wall, while the GI, which
// takes its parts from `gi_c`, had the same hole correctly a metre up. The
// two disagreed about where the window was for the whole of phase 4.
float piece_kind(float look, out float3 shape) {
    const float k = fmod(look, 8.0f);
    float packed = floor(look / 8.0f);
    const float ow = fmod(packed, 512.0f);
    packed = floor(packed / 512.0f);
    const float oh = fmod(packed, 512.0f);
    shape = float3(ow, oh, 0.0f) * 0.01f;
    shape.z = floor(packed / 512.0f) * 0.25f;
    return k;
}

// IS THIS PIXEL IN THE HOLE? Only on the two big faces -- a wall is w
// across, h up and thickness deep, so the opening is cut in the faces
// whose normal is the thickness axis. The four edge quads are the wall's
// own 12 cm rim and stay solid, which is what makes the frame a frame.
// ONLY A WALL HAS ONE, and the kind has to be asked: a stair keeps its
// pitch in the same two fields, and its risers face -z like a wall's broad
// face -- so without this a stair would be drawn with a hole through every
// step of it.
bool in_opening(float kind, float3 shape, float3 local, float3 lnrm) {
    if (kind >= 0.5f || shape.x <= 0.0f || abs(lnrm.z) < 0.5f) return false;
    return abs(local.x) < shape.x * 0.5f && abs(local.y - shape.z) < shape.y * 0.5f;
}

// A CARD OF LOOSE STRAW (thatch.cpp, `mat` 6), cut into strands: three sets
// of them crossing at slight angles, each strand with its own length, place
// and taper, so a card's end is ragged and its body is a tangle rather than a
// comb. `uv.x` is the card's number plus how far across it, `uv.y` how far
// down it. A strand is never under about a pixel and a half wide -- the
// rain's rule -- so far off they thicken instead of shimmering. False where
// there is no straw; `shade` tells the strands apart, `roll` is where across
// its strand the pixel lies.
static const float kCardWide = 0.125f, kCardLong = 0.15f;   // about a card's size, m
float straw_hash(float2 c) { return frac(sin(dot(c, float2(41.31f, 289.17f))) * 43758.5453f); }
bool straw_strands(float2 uv, float2 fw, out float shade, out float roll) {
    shade = 0.5f; roll = 0.0f;
    const float px = fw.x * kCardWide;
    const float cell = max(0.0062f, 1.4f * px);
    const float edge = abs(frac(uv.x) - 0.5f) * 2.0f;        // 1 at the card's sides
    [unroll] for (int j = 0; j < 3; ++j) {
        const float x = uv.x * kCardWide + uv.y * kCardLong * (float(j) * 0.17f - 0.15f) + float(j) * 0.0021f;
        const float c = floor(x / cell);
        const float h1 = straw_hash(float2(c, float(j) + 1.0f)), h2 = straw_hash(float2(c, float(j) + 7.0f));
        const float ln = (0.42f + 0.58f * h1) * (1.0f - 0.55f * edge * edge * edge);
        const float f = frac(x / cell) - 0.5f - (h2 - 0.5f) * 0.3f;
        const float wide = 0.40f * (1.0f - 0.65f * smoothstep(0.55f, 1.0f, uv.y / ln));
        // It starts raggedly too, or a card's top edge is a ruled line.
        if (uv.y < ln && uv.y > 0.30f * straw_hash(float2(c, float(j) + 13.0f)) && abs(f) < wide) {
            shade = h2;
            roll = f / wide;
            return true;
        }
    }
    return false;
}
bool straw_cut(float mat, float2 uv, float2 fw) {
    if (!(mat > 5.5f && mat < 6.5f) && !(mat > 35.5f && mat < 36.5f)) return false;
    float a, b;
    return !straw_strands(uv, fw, a, b);
}

void ps_build_shadow(ShadowOut i) {
    float3 shape;
    const float skind = piece_kind(i.look, shape);
    if (in_opening(skind, shape, i.local, i.lnrm)) discard;
    if (straw_cut(i.mat, i.uv, fwidth(i.uv))) discard;
    // A spit's meat casts nothing: an empty slot would cast a lump that is
    // not there, and the shadow pass has no instance state to ask.
    // BOTH ENDS OF THE RANGE: open-ended, this threw away every material
    // added above it, and the holkas (11 to 17) cast only her timbers.
    if (i.mat > 7.5f && i.mat < 10.5f) discard;
}

// ---------------------------------------------------------------------------
// THE GRAIN. A piece's SIZE is a parameter (piece_table.h), so its LOOK has
// to be one too: everything below is a function of the MODEL-space position
// in metres, so a 1 m panel and a 3 m wall are the same boards at the same
// pitch, a new row in pieces.json needs no art, and nothing can be out of
// step with geometry nobody authored.
//
// It has a job beyond looking like wood. A wall's two faces are TOLD APART
// -- clapboard outside, sheathing and studs inside -- and a floor's planks
// run along its own x, so which way round a piece is turned can be read at
// a glance, on the ghost as well as on what is built. That was the ask;
// whether it arrived as a texture or as geometry explicitly was not, and
// procedural is what keeps it out of the 180 MB of scans a fresh checkout
// does not have -- which hold ground, rock and bark, and no planks.
// ---------------------------------------------------------------------------

// How far the ghost's wood goes green or red, and how much of it shows
// face on and at a grazing angle.
static const float kGhostWash = 0.62f;
static const float kGhostAlpha = 0.46f;
static const float kGhostRimAlpha = 0.92f;

float grain_hash(float2 c) {
    return frac(sin(dot(c, float2(127.1f, 311.7f))) * 43758.5453f);
}

// A run of boards. `across` stacks across them and `along` runs down one,
// both in metres; `d` is a pixel's own size in those two directions, so
// the grooves antialias instead of sparkling. `stagger` is the butt-joint
// pitch (0 for one unbroken board) and `lap` darkens one side of each,
// which is what makes clapboard and shingles read as overlaps rather than
// as lines. Returns the shade; `tilt` is the groove's slope ACROSS the
// boards, to bend the normal with.
float grain_boards(float along, float across, float2 d, float pitch,
                   float stagger, float lap, out float tilt) {
    const float u = across / pitch;
    const float row = floor(u);
    const float f = u - row;
    const float w = max(0.045f, (d.x / pitch) * 1.5f);
    const float groove = 1.0f - smoothstep(0.0f, w, min(f, 1.0f - f));

    float butt = 0.0f;
    float seg = 0.0f;
    if (stagger > 0.0f) {
        // Offset per row by its own hash, so the joints do not line up
        // into one seam running across the floor.
        const float t2 = along / stagger + grain_hash(float2(row, 11.0f));
        seg = floor(t2);
        const float fv = t2 - seg;
        const float wv = max(0.015f, (d.y / stagger) * 1.5f);
        butt = 1.0f - smoothstep(0.0f, wv, min(fv, 1.0f - fv));
    }
    tilt = (f - 0.5f) * 2.0f * groove;
    const float tone = 0.84f + 0.30f * grain_hash(float2(row, seg));
    const float shade = 1.0f - lap * (1.0f - smoothstep(0.0f, 0.3f, f));
    return tone * shade * (1.0f - 0.5f * max(groove, butt));
}

// A sawn end: rings about the middle of the face.
float grain_end(float2 q, float2 d) {
    const float r = length(q) * (1.0f + 0.25f * grain_hash(floor(q * 9.0f)));
    const float u = r / 0.028f;
    const float w = max(0.12f, (max(d.x, d.y) / 0.028f) * 1.5f);
    const float f = frac(u);
    return 0.62f + 0.22f * smoothstep(0.0f, w, min(f, 1.0f - f));
}

// The whole of a piece's look, in MODEL space: the shade, and a tilt to
// bend the model normal with. `dl` is the pixel's model-space footprint,
// taken ONCE at the top of the pixel shader -- a screen-space derivative
// in non-uniform control flow is undefined, and this is reached through a
// branch on a per-instance value.
// THE DIRECTION UP A STAIR'S SLOPE, in the model's own yz plane, from the
// run and the climb the packed word carries. A piece that is not a stair
// has zeroes there, so the guard is not decoration.
float2 stair_up(float3 shape) {
    const float2 u = float2(shape.x, shape.y);
    return dot(u, u) > 1e-6f ? normalize(u) : float2(1.0f, 0.0f);
}

// UP THE SLOPE of a plate whose outward normal is `top` (pointing up): the
// steepest way up, which is world up with its part along the normal taken
// out. A ROOF's is (0, sp, cp) whatever its pitch, and a hip's second plane,
// a valley's and a ridge cap's far slope run some other way -- which is why
// it comes from the normal and not from a constant.
float3 slope_up(float3 top) {
    const float3 u = float3(-top.x * top.y, top.x * top.x + top.z * top.z, -top.z * top.y);
    return dot(u, u) > 1e-8f ? normalize(u) : float3(0.0f, 0.0f, 1.0f);
}
// ...and ALONG THE EAVE, which completes the frame: +x on a plain roof.
float3 slope_across(float3 top, float3 up) { return normalize(cross(top, up)); }

float grain_look(float look, float mat, float3 shape, float3 p, float3 n, float3 dl,
                 out float3 bend) {
    bend = float3(0.0f, 0.0f, 0.0f);
    const float3 an = abs(n);
    float tilt = 0.0f;
    float s = 0.8f;

    if (look < 0.5f) {
        // A WALL. Its broad faces are +-z, and +z is the OUTSIDE: the one
        // the first piece turns towards the player who put it down.
        if (mat < -0.5f) {
            // A BRACE (piece_table.cpp): a rail laid ACROSS the planking,
            // so its grain runs along its own length on every face of it
            // and its sawn ends show rings. That crossed grain is most of
            // why the rails read as separate sticks laid on the wall
            // rather than as a stripe painted down it.
            if (an.x > 0.5f) s = grain_end(p.yz, dl.yz);
            else if (an.y > 0.5f) s = grain_boards(p.x, p.z, float2(dl.z, dl.x), 0.035f, 0.0f, 0.0f, tilt);
            else s = grain_boards(p.x, p.y, float2(dl.y, dl.x), 0.035f, 0.0f, 0.0f, tilt);
            s = lerp(1.0f, s, 0.55f);        // grain, not planking
        } else if (an.z > 0.5f) {
            if (n.z > 0.0f) {
                // Outside: BOARDS ON END, as the inside's are. They used
                // to run ACROSS -- clapboard, which was what told the two
                // faces apart -- and a player saw the pair for what it
                // is: one face of a wall planked horizontally and the
                // other vertically. Both stand up now, and the BRACES on
                // the inside are what says which side you are on.
                s = grain_boards(p.y, p.x, float2(dl.x, dl.y), 0.22f, 0.0f, 0.18f, tilt);
                bend.x = tilt * 0.7f;
            } else {
                // Inside: vertical sheathing, and the STUDS standing on
                // it -- the cue that reads at any distance, and the one
                // that says at a glance which side of a wall you are on.
                //
                // HALF A METRE APART, ANCHORED AT x = 0, because every
                // piece in the table is a whole or half metre wide: a
                // stud then lands on each EDGE whatever the size, so two
                // walls butted together read as one stud at the seam and
                // nothing has to know the piece's own width. 60 cm was
                // honest framing and put them nowhere in particular.
                s = grain_boards(p.y, p.x, float2(dl.x, dl.y), 0.25f, 0.0f, 0.0f, tilt);
                bend.x = tilt * 0.5f;
                const float su = frac(p.x / 0.5f + 0.5f) - 0.5f;
                const float sx = abs(su) * 0.5f;
                const float sw2 = max(0.004f, dl.x * 1.5f);
                const float stud = 1.0f - smoothstep(0.05f - sw2, 0.05f + sw2, sx);
                // Dark right beside it, where the sheathing is in its
                // shadow, and ordinary further off: three steps, so it
                // reads as proud in any light rather than as a stripe.
                const float away = smoothstep(0.05f, 0.08f, sx);
                const float tone = 1.18f + 0.10f * grain_hash(float2(floor(p.x / 0.5f + 0.5f), 5.0f));
                s = lerp(s * (0.45f + 0.55f * away), tone, stud);
                bend.x = lerp(bend.x, su * 2.0f * 0.3f, stud);
            }
        } else if (an.y > 0.5f) {
            s = 0.70f;                       // the thin top and bottom edges
        } else {
            s = grain_boards(p.y, p.z, float2(dl.z, dl.y), 0.22f, 0.0f, 0.0f, tilt) * 0.9f;
        }
    } else if (look < 1.5f) {
        // A FLOOR. Planks along its own x -- which is what says which way
        // round the thing is turned.
        if (n.y > 0.5f) {
            s = grain_boards(p.x, p.z, float2(dl.z, dl.x), 0.20f, 1.0f, 0.10f, tilt);
            bend.z = tilt * 0.7f;
        } else if (n.y < -0.5f) {
            s = grain_boards(p.z, p.x, float2(dl.x, dl.z), 0.50f, 0.0f, 0.0f, tilt) * 0.72f;
        } else if (an.x > 0.5f) {
            // The plank ENDS show on this rim, so the stacking continues.
            s = grain_boards(p.y, p.z, float2(dl.z, dl.y), 0.20f, 0.0f, 0.0f, tilt) * 0.80f;
        } else {
            s = 0.74f;
        }
    } else if (look < 2.5f) {
        // A ROOF -- and a ridge cap, a hip and a valley, which are roofs to
        // the eye. Shingle rows across the slope, lapped hard, boards under,
        // each face's own way up the slope from its normal.
        const float3 top = n.y >= 0.0f ? n : -n;
        const float3 up_slope = slope_up(top);
        const float3 acr = slope_across(top, up_slope);
        const float da = dot(dl, abs(acr));
        if (n.y > 0.3f) {
            const float a2 = dot(p, up_slope);
            const float ds = max(dl.y, dl.z);
            s = grain_boards(dot(p, acr), a2, float2(ds, da), 0.26f, 0.9f, 0.40f, tilt);
            bend += up_slope * tilt * 0.8f;
        } else if (n.y < -0.3f) {
            s = grain_boards(dot(p, up_slope), dot(p, acr), float2(da, dl.y), 0.30f, 0.0f, 0.0f, tilt) * 0.70f;
        } else {
            s = 0.72f;
        }
    } else if (look > 6.5f) {
        // A GABLE: a wall's boards standing up on both faces -- the same on
        // both, so the half turn that makes the second of a pair shows
        // nothing -- and a TIMBER along its sloping top, its grain up the
        // slope the packed word gives (as a stair's stringer's is).
        const float2 up = stair_up(shape);
        if (mat < -3.5f) {
            const float a = p.x * up.x + p.y * up.y;     // along the slope
            const float b = p.y * up.x - p.x * up.y;     // and across it
            const float da2 = dl.x * up.x + dl.y * up.y;
            const float db = dl.y * up.x + dl.x * up.y;
            if (an.z > 0.5f) s = grain_boards(a, b, float2(db, da2), 0.035f, 0.0f, 0.0f, tilt);
            else if (abs(n.x * up.x + n.y * up.y) > 0.3f) s = grain_end(float2(b, p.z), float2(db, dl.z));
            else s = grain_boards(a, p.z, float2(dl.z, da2), 0.035f, 0.0f, 0.0f, tilt);
            s = lerp(1.0f, s, 0.55f);        // grain, not planking
        } else if (an.z > 0.5f) {
            s = grain_boards(p.y, p.x, float2(dl.x, dl.y), 0.22f, 0.0f, 0.18f, tilt);
            bend.x = tilt * 0.7f;
        } else if (an.y > 0.5f) {
            s = 0.70f;                       // the foot
        } else {
            s = grain_boards(p.y, p.z, float2(dl.z, dl.y), 0.22f, 0.0f, 0.0f, tilt) * 0.9f;
        }
    } else if (look > 5.5f) {
        // A STAIR. Its treads and risers are BOARDS LAID ACROSS it, like a
        // floor's planks; its stringers are sticks running UP THE SLOPE,
        // and that direction comes from the packed word because nothing
        // else in the draw knows a stair's pitch.
        if (mat < -2.5f) {
            const float2 up = stair_up(shape);
            const float a = p.z * up.x + p.y * up.y;     // along the slope
            const float b = p.y * up.x - p.z * up.y;     // and across it
            const float da = dl.z * up.x + dl.y * up.y;
            const float db = dl.y * up.x + dl.z * up.y;
            s = grain_boards(a, b, float2(db, da), 0.035f, 0.0f, 0.0f, tilt);
            s = lerp(1.0f, s, 0.55f);        // grain, not planking
        } else if (an.y > 0.5f) {
            // A TREAD, and the NOSING's own shadow line is the geometry's.
            s = grain_boards(p.x, p.z, float2(dl.z, dl.x), 0.26f, 0.0f, 0.10f, tilt);
            bend.z = tilt * 0.7f;
        } else if (an.z > 0.5f) {
            s = grain_boards(p.x, p.y, float2(dl.y, dl.x), 0.26f, 0.0f, 0.0f, tilt) * 0.92f;
            bend.y = tilt * 0.5f;
        } else {
            s = 0.74f;                       // the step ends, behind a stringer
        }
    } else {
        // A TIMBER: a post or a beam, one sawn stick. Fine grain down its
        // length and rings on its cut ends. `look` 3 STANDS and 4 LIES
        // along x, which is the whole difference between them.
        if (look < 3.5f) {
            if (an.y > 0.5f) s = grain_end(p.xz, dl.xz);
            else if (an.x > 0.5f) s = grain_boards(p.y, p.z, float2(dl.z, dl.y), 0.035f, 0.0f, 0.0f, tilt);
            else s = grain_boards(p.y, p.x, float2(dl.x, dl.y), 0.035f, 0.0f, 0.0f, tilt);
        } else {
            if (an.x > 0.5f) s = grain_end(p.yz, dl.yz);
            else if (an.y > 0.5f) s = grain_boards(p.x, p.z, float2(dl.z, dl.x), 0.035f, 0.0f, 0.0f, tilt);
            else s = grain_boards(p.x, p.y, float2(dl.y, dl.x), 0.035f, 0.0f, 0.0f, tilt);
        }
        s = lerp(1.0f, s, 0.55f);            // grain, not planking
    }
    return s;
}

// A marker's own colour: the snap point actually taken is a bright
// amber cube, the other points in reach faint blue-grey ones. Marked as
// debug colours (a NEGATIVE ambient alpha) so auto-exposure does not
// meter them -- a bright mark in a dark wood would otherwise stop the
// whole frame down.
//
// THEY ARE SOLID. The faint ones used to be half-dithered, which read as
// a suggestion when a marker was a bar 2 m long and reads as mottled
// noise now that it is a cube 3 cm across: at five pixels a dot, half
// the pixels is three or four of them. Dimmer is how a hint is said at
// this size.

// WHAT AN EMISSIVE FACE LOOKS LIKE (ADR-010 decision 7). A piece that
// gives light off is drawn glowing, or it would light its room and be as
// dark as the wall beside it -- and at a square metre of even radiance
// that came out as a featureless white slab, because an emitting surface
// is always hundreds of times brighter than anything it lights and the
// meter keys to the room. The clipping is right and unavoidable; a
// SHAPE inside it is what makes the thing read as a lamp.
//
// So the glow is a lattice of caps: 0.25 m apart anchored at the model's
// own origin, as the studs are anchored at x = 0, so it tiles across any
// size and two lamps side by side read as one array. It costs no art and
// no data -- the same argument decision 1b makes for the mesh.
//
// THE TOTAL IS CONSERVED, which is what keeps the picture honest against
// the light: the probe volume's rays take the whole box at the row's own
// nits, so the drawn face spreads that SAME mean over the pattern and
// the caps come out 1 / coverage brighter than the mean rather than the
// mean being thrown away between them.
//
// It fades to its own average as a cell goes under a few pixels, for the
// reason every other scale in this engine does: a smoothstep whose width
// outgrows the feature settles at a half, not at the mean, and the lamp
// would brighten as you walked away from it.
static const float kLampCell = 0.11f;
static const float kLampR = 0.05f;
// The mean the pattern settles at, so the caps can be normalised by it:
// pi r^2 / cell^2 times the mean square of the radius's own 0.6 to 1.0
// spread, 0.6533. Analytic rather than measured, so a cap that overlaps
// its neighbour costs a percent or two of brightness -- which is a look
// constant's worth of error in a look constant.
static const float kLampMean = 3.14159265f * kLampR * kLampR * 0.6533f /
                               (kLampCell * kLampCell);

float lamp_face(float3 local, float3 dl) {
    const float2 c = floor(local.xy / kLampCell);
    const float h0 = grain_hash(c), h1 = grain_hash(c + 17.3f);
    // Jittered a fifth of a cell and sized 0.6 to 1 of the radius: a
    // mass of caps rather than polka dots, which is what four even
    // discs across a panel came out as.
    const float2 j = (float2(h0, h1) - 0.5f) * (0.4f * kLampCell);
    const float2 q = (frac(local.xy / kLampCell) - 0.5f) * kLampCell - j;
    const float r = kLampR * (0.6f + 0.4f * frac(h0 + h1));
    const float d = length(q);
    const float w = max(max(dl.x, dl.y), 1.0e-4f);
    const float disc = 1.0f - smoothstep(r - w, r + w, d);
    return lerp(kLampMean, disc, saturate(kLampCell / (4.0f * w))) / kLampMean;
}

// A BURNING piece's glow follows the eye into daylight as a flame does
// (fire_glow); a lamp's stays its authored nits, since a panel of glowing
// caps is bioluminescence and is honestly invisible at noon. The CPU says
// which: a piece whose own light FLICKERS is a fire, and its emissive is
// stored NEGATIVE (build_renderer.cpp) -- `emit` is nits and never below
// zero otherwise, so the sign is free.
//
// AND A BURNING PIECE GLOWS ON ITS TOP ALONE, evenly. Drawn as a lamp is --
// every face, in the panel's cap pattern -- a candle was an 18 cm white
// block with no flame anywhere; the flame is particles now (wick_flame) and
// what glows is the pool of wax under it. The EMITTER is unchanged: the
// surface cache still traces the whole box at the row's nits, which is
// half of what lights a candle's room, so only the picture moves.
float3 piece_glow(float3 emit, float3 lg, float3 local, float3 dl) {
    if (emit.x < 0.0f) return lg.y > 0.5f ? fire_glow(-emit) : float3(0.0f, 0.0f, 0.0f);
    return emit * lamp_face(local, dl);
}

// --- A CAMPFIRE ----------------------------------------------------------
// Three materials in one draw, told apart by the vertex's `mat`. Shaded
// with the INTERPOLATED normal -- the stones and logs are smooth meshes,
// where every other piece is a box and wants its face's flat one.
float fire_noise(float3 p) {
    const float3 c = floor(p);
    float3 f = p - c;
    f = f * f * (3.0f - 2.0f * f);
    const float2 o = float2(c.z * 17.31f, c.z * 5.17f);
    const float a = lerp(lerp(grain_hash(c.xy + o), grain_hash(c.xy + o + float2(1, 0)), f.x),
                         lerp(grain_hash(c.xy + o + float2(0, 1)), grain_hash(c.xy + o + float2(1, 1)), f.x), f.y);
    const float2 o2 = o + float2(17.31f, 5.17f);
    const float b = lerp(lerp(grain_hash(c.xy + o2), grain_hash(c.xy + o2 + float2(1, 0)), f.x),
                         lerp(grain_hash(c.xy + o2 + float2(0, 1)), grain_hash(c.xy + o2 + float2(1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}

// The fire's look: an albedo, a roughness and what it gives off, from the
// material and the MODEL-space position. Soot and char gather towards the
// middle, which is where the heat is; embers glow in the char's cracks.
// The glow's nits are a NIGHT number, as the flames' are, and follow the
// eye up into daylight through fire_glow (shadow.hlsli), as they do.
static const float kEmberNits = 9.0f;
static const float3 kEmberColour = float3(1.0f, 0.28f, 0.04f);
void fire_look(float mat, float3 p, float3 dl, out float3 albedo, out float rough, out float3 glow) {
    const float r = length(p.xz);
    glow = float3(0.0f, 0.0f, 0.0f);
    // Fade a pattern to its mean once it is under a few pixels, as every
    // other scale in this engine does.
    const float fine = saturate(0.03f / (4.0f * max(max(dl.x, dl.y), 1e-4f)));
    if (mat < 1.5f) {
        // STONE: grey, mottled, blackened on the side facing the fire.
        const float n = lerp(0.5f, fire_noise(p * 22.0f), fine) * 0.6f + fire_noise(p * 6.0f) * 0.4f;
        albedo = float3(0.19f, 0.185f, 0.175f) * (0.55f + 0.8f * n);
        const float soot = smoothstep(0.50f, 0.30f, r) * (0.6f + 0.4f * fire_noise(p * 9.0f));
        albedo *= 1.0f - 0.75f * soot;
        rough = 0.82f;
    } else if (mat < 2.5f) {
        // A LOG: bark below, charred and cracked where the fire has had it,
        // and embers glowing in the cracks.
        const float n = fire_noise(p * float3(30.0f, 8.0f, 30.0f));
        const float3 bark = float3(0.16f, 0.105f, 0.065f) * (0.7f + 0.6f * n);
        const float charred = saturate(smoothstep(0.30f, 0.08f, r) + 0.35f * fire_noise(p * 14.0f) - 0.15f);
        albedo = lerp(bark, float3(0.025f, 0.022f, 0.02f), charred);
        rough = lerp(0.85f, 0.95f, charred);
        const float cracks = smoothstep(0.62f, 0.78f, lerp(0.5f, fire_noise(p * 45.0f), fine));
        glow = kEmberColour * (kEmberNits * charred * charred * cracks);
    } else {
        // THE BED: grey ash with embers through it, hottest in the middle.
        const float n = fire_noise(p * 18.0f);
        albedo = float3(0.06f, 0.057f, 0.054f) * (0.6f + 0.8f * n);
        rough = 0.95f;
        const float hot = smoothstep(0.42f, 0.05f, r);
        const float specks = smoothstep(0.55f, 0.75f, lerp(0.5f, fire_noise(p * 40.0f), fine));
        glow = kEmberColour * (kEmberNits * 1.6f * hot * (0.25f + 0.75f * specks));
    }
}

// --- THE SCANS (game/data/pieces.json's material `scans`) ----------------
// A built piece of a scanned type carries its row of the scan library's
// table in `mode`, as -(1 + row). The row holds two scans retinted to the
// piece's own colour: the PRIMARY (a wall's outside, a floor's top, a
// roof's shakes, a post's or a beam's grain) and the SECONDARY (the inside,
// the underside, the rims).
//
// EVERY FACE IS A PLANE IN MODEL SPACE, so its uv is two dot products: `tu`
// the direction the image's x runs across it and `tv` the direction its v
// (DOWN the image) runs, unit vectors in metres. That makes the explicit
// gradients exact and free -- the model-space derivatives taken at the top
// of the pixel shader, projected the same way -- and the normal map's frame
// is just those two: the packs are OpenGL normal maps (+y UP the image), so
// a texel's y goes along -tv. The orientation per face is the procedural
// grain's: clapboard runs across a wall's outside, sheathing up its inside,
// planks along a floor's own x, shakes in rows across a roof with their
// butts down the slope, grain down a post and along a beam.
struct BuildScan { float3 albedo; float rough; float ao; float3 n; float psh; bool ok; };

// PARALLAX (pom.hlsli) on a face: `vl` and `sl` are the view and the key
// light in MODEL space, so they project onto the face's own tu / tv exactly
// as the uv does. tv runs DOWN the image, and so does the uv's v.
BuildScan build_scan(float kind, float mat, float3 shape, float row, float3 p, float3 lg,
                     float3 dlx, float3 dly, float2 off, float3 vl, float3 sl, float dist) {
    BuildScan o;
    o.albedo = float3(0, 0, 0); o.rough = 0.8f; o.ao = 1.0f; o.n = lg; o.psh = 1.0f; o.ok = false;
    const ScanMaterial sm = g_scan_mat[uint(row)];
    const float3 an = abs(lg);
    float3 tu = float3(1, 0, 0), tv = float3(0, -1, 0);
    bool second = true;
    bool end_grain = false;
    if (kind < 0.5f) {                                   // a WALL
        if (mat < -0.5f) {                               // a BRACE: along the rail
            second = false;
            if (an.x > 0.5f) end_grain = true;           // its sawn end
            else { tu = float3(1, 0, 0);
                   tv = an.y > 0.5f ? float3(0, 0, -sign(lg.y)) : float3(0, -1, 0); }
        } else if (an.z > 0.5f) {
            // BOTH BROAD FACES RUN THEIR PLANKS UP. The outside's ran
            // ACROSS, which read as one wall planked two ways; the braces
            // are what tells the faces apart now.
            second = lg.z < 0.0f;                        // inside: the secondary
            tu = float3(0, 1, 0);
            tv = lg.z > 0.0f ? float3(-1, 0, 0) : float3(1, 0, 0);
        } else if (an.x > 0.5f) { tu = float3(0, 1, 0); tv = float3(0, 0, 1); }
        else { tu = float3(1, 0, 0); tv = float3(0, 0, 1); }
    } else if (kind < 1.5f) {                            // a FLOOR
        if (lg.y > 0.5f) { second = false; tu = float3(1, 0, 0); tv = float3(0, 0, 1); }
        else if (lg.y < -0.5f) { tu = float3(0, 0, 1); tv = float3(1, 0, 0); }
        else if (an.x > 0.5f) { tu = float3(0, 0, 1); }
    } else if (kind < 2.5f) {                            // a ROOF, cap or corner
        const float3 top = lg.y >= 0.0f ? lg : -lg;      // the plate's own up face
        const float3 up = slope_up(top);                 // up the slope, whichever way
        if (lg.y > 0.3f) { second = false; tu = slope_across(top, up); tv = -up; }
        else if (lg.y < -0.3f) { tu = up; tv = slope_across(top, up); }
        else if (an.x > 0.5f) { tu = float3(0, 0, 1); }
    } else if (kind > 6.5f) {                            // a GABLE
        // Boards standing up on both faces, as a wall's; its TIMBER takes
        // the secondary (timber) scan with the grain up the slope, and its
        // sawn ends keep the procedural rings.
        const float2 u2 = stair_up(shape);
        const float3 sl3 = float3(u2.x, u2.y, 0.0f);
        if (mat < -3.5f) {
            if (an.z < 0.5f && abs(dot(lg, sl3)) > 0.3f) end_grain = true;
            else { tu = sl3; tv = normalize(cross(lg, tu)); }
        } else {
            second = false;
            if (an.z > 0.5f) { tu = float3(0, 1, 0); tv = lg.z > 0.0f ? float3(-1, 0, 0) : float3(1, 0, 0); }
            else if (an.x > 0.5f) { tu = float3(0, 1, 0); tv = float3(0, 0, 1); }
            else { tu = float3(1, 0, 0); tv = float3(0, 0, 1); }
        }
    } else if (kind > 5.5f) {                            // a STAIR
        // A TREAD AND A RISER ARE BOARDS LAID ACROSS IT, so the image's x
        // runs along the piece's x whichever way the face points; a
        // STRINGER is a stick up the slope and takes the timber scan with
        // its grain along the pitch. `tv` is whatever completes the frame,
        // which is what keeps the normal map's handedness right on faces
        // nobody chose a convention for.
        if (mat < -2.5f) {
            const float2 u2 = stair_up(shape);
            tu = an.x > 0.5f ? float3(0.0f, u2.y, u2.x) : float3(1.0f, 0.0f, 0.0f);
        } else {
            second = false;
            tu = an.x > 0.5f ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f);
        }
        tv = normalize(cross(lg, tu));
    } else if (kind < 3.5f) {                            // a POST: grain up it
        second = false;
        if (an.y > 0.5f) end_grain = true;
        else { tu = float3(0, 1, 0); tv = an.x > 0.5f ? float3(0, 0, 1) : float3(1, 0, 0); }
    } else {                                             // a BEAM: grain along it
        second = false;
        if (an.x > 0.5f) end_grain = true;
        else { tu = float3(1, 0, 0); tv = an.y > 0.5f ? float3(0, 0, 1) : float3(0, -1, 0); }
    }
    if (end_grain) return o;                             // rings: the procedural look
    const float layer = second ? sm.rock_layer : sm.ground_layer;
    if (layer < 0.0f) return o;
    const float k = second ? sm.rock_inv_tile : sm.ground_inv_tile;
    float2 uv = float2(dot(p, tu), dot(p, tv)) * k + off;
    const float2 gx = float2(dot(dlx, tu), dot(dlx, tv)) * k;
    const float2 gy = float2(dot(dly, tu), dot(dly, tv)) * k;
    {
        const float depth_m = second ? sm.rock_depth : sm.ground_depth;
        const float depth = depth_m * max(l_shadow_frame.y, 0.0f) * pom_fade(dist, depth_m);
        const float vz = dot(vl, lg);
        if (depth > 0.0005f && vz > 0.0f) {
            const float scale = depth * k;
            const float2 view_step = -float2(dot(vl, tu), dot(vl, tv)) / max(vz, 0.2f) * scale;
            const int steps = int(lerp(6.0f, 16.0f, saturate(1.0f - vz)));
            const float th = pom_march(uv, layer, view_step, gx, gy, steps);
            uv += view_step * th;
            const float lz = dot(sl, lg);
            if (lz > 0.05f)
                o.psh = pom_shadow_faded(uv, th, layer, float2(dot(sl, tu), dot(sl, tv)) / lz * scale, lz, gx, gy);
        }
    }
    const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(uv, layer), gx, gy);
    const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(uv, layer), gx, gy);
    const float2 tn = b.xy * 2.0f - 1.0f;
    const float tz = sqrt(saturate(1.0f - dot(tn, tn)));
    o.n = normalize(tu * tn.x - tv * tn.y + lg * tz);
    o.albedo = a.rgb * (second ? sm.rock_tint : sm.ground_tint);
    o.rough = b.z;
    o.ao = b.w;
    o.ok = true;
    return o;
}

// A RAFTER IN THE TIMBER SCAN: the row straight after the type's own
// (renderer.cpp's init_builds claims it there), grain ALONG the pole as a
// post's runs up it. A pole is round, and a uv wrapped round it needs an
// angle with a seam in it somewhere, so it is two planar projections about
// the axis instead -- the frame add_log builds the tube in, one plane
// facing its sides and one its top and bottom -- weighted by which way the
// normal faces. Each is a fixed plane in model space, so the explicit
// gradients stay exact. A sawn end keeps the procedural look, as a post's
// rings do. `nl` is the pixel's smooth MODEL-space normal; false leaves
// everything as it was.
// `second` reads the row's SECOND scan (its rock slot) rather than its
// first: a raft's detail row is the logs' bark and the rope (ADR-023).
// `tile` scales how many times the scan repeats: a raft's 30 cm logs wear
// the bark a whole trunk wears, finer (as the firewood does), and its rope
// is a centimetre thick.
bool rafter_scan(float row, float3 p, float3 nl, float3 ax, float3 dlx, float3 dly, float2 off,
                 inout float3 albedo, inout float rough, out float3 n, inout float ao, bool second = false,
                 float tile = 1.0f) {
    n = nl;
    if (dot(ax, ax) < 0.25f || abs(dot(nl, ax)) > 0.7f) return false;
    const ScanMaterial sm0 = g_scan_mat[uint(row)];
    ScanMaterial sm = sm0;
    if (second) {
        sm.ground_layer = sm0.rock_layer;
        sm.ground_inv_tile = sm0.rock_inv_tile;
        sm.ground_tint = sm0.rock_tint;
    }
    if (sm.ground_layer < 0.0f) return false;
    ax = normalize(ax);
    float3 t1 = float3(ax.z, 0.0f, -ax.x);
    t1 = dot(t1, t1) > 1e-6f ? normalize(t1) : float3(1.0f, 0.0f, 0.0f);
    const float3 u1 = cross(ax, t1);
    // The plane facing u1 is spanned by (ax, t1), the one facing t1 by
    // (ax, u1). Sharp weights, so the blend between them is narrow.
    float wa = abs(dot(nl, u1)), wb = abs(dot(nl, t1));
    wa *= wa; wa *= wa; wb *= wb; wb *= wb;
    const float ws = max(wa + wb, 1e-4f);
    wa /= ws; wb /= ws;
    const float k = sm.ground_inv_tile * tile;
    float3 alb = 0.0f, tilt = 0.0f;
    float4 nra = 0.0f;
    [unroll] for (int j = 0; j < 2; ++j) {
        const float3 tv = j == 0 ? t1 : u1;
        const float w = j == 0 ? wa : wb;
        const float2 uv = float2(dot(p, ax), dot(p, tv)) * k + off + float(j) * float2(0.37f, 0.61f);
        const float2 gx = float2(dot(dlx, ax), dot(dlx, tv)) * k;
        const float2 gy = float2(dot(dly, ax), dot(dly, tv)) * k;
        const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(uv, sm.ground_layer), gx, gy);
        const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(uv, sm.ground_layer), gx, gy);
        const float2 tn = b.xy * 2.0f - 1.0f;
        alb += a.rgb * w;
        nra += b * w;
        tilt += (ax * tn.x - tv * tn.y) * w;
    }
    n = normalize(nl + tilt);
    albedo = alb * sm.ground_tint;
    rough = nra.z;
    ao = nra.w;
    return true;
}

// BY ITS EXPLICIT UV (a raft, ADR-023): the row's first scan, or its second,
// at `uv` (metres) times the scan's own repeat and `tile`, with a tangent
// frame from the uv's own derivatives against the model position's (the
// cotangent frame), so the normal map bends the surface the way the
// texture runs. Nothing here depends on where the thing stands, so a raft
// that bobs carries its textures with it.
bool uv_scan(float row, bool second, float2 uv, float tile, float2 duvx, float2 duvy, float3 nl,
             float3 dlx, float3 dly, inout float3 albedo, inout float rough, out float3 n, inout float ao) {
    n = nl;
    const ScanMaterial sm = g_scan_mat[uint(row)];
    const float layer = second ? sm.rock_layer : sm.ground_layer;
    if (layer < 0.0f) return false;
    const float k = (second ? sm.rock_inv_tile : sm.ground_inv_tile) * tile;
    const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(uv * k, layer), duvx * k, duvy * k);
    const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(uv * k, layer), duvx * k, duvy * k);
    const float2 tn = b.xy * 2.0f - 1.0f;
    const float3 p1 = cross(dly, nl), p2 = cross(nl, dlx);
    float3 T = p1 * duvx.x + p2 * duvy.x;
    float3 B = p1 * duvx.y + p2 * duvy.y;
    const float m = max(dot(T, T), dot(B, B));
    if (m > 1e-20f) {
        const float r = rsqrt(m);
        n = normalize(nl + (T * tn.x - B * tn.y) * r);
    }
    albedo = a.rgb * (second ? sm.rock_tint : sm.ground_tint);
    rough = b.z;
    ao = b.w;
    return true;
}

// A NORMAL THAT FACES AWAY FROM THE EYE on a surface the eye can see. The
// draw culls back faces, so every pixel here is on a FRONT face, and a
// normal that dips away from the eye is a SMOOTH one -- a tube's or a
// stone's, interpolated across a facet that turns ±22 degrees at eight
// sides -- or a normal map's tilt. Flipping it lit the far half of such a
// facet as though it faced into the solid: on a ridge's roll of straw the
// flip ran down each facet's diagonal and drew a black wedge along the whole
// ridge. So it is BENT to just inside the silhouette instead. A card drawn
// with both windings (the thatch's fringe) is the one surface that really
// wants its normal turned round, and asks for it.
float3 face_eye(float3 n, float3 v, bool two_sided) {
    const float d = dot(n, v);
    if (d >= 0.0f) return n;
    if (two_sided) return -n;
    return normalize(n - v * (d - 0.02f));
}

// THE STRAW ITSELF (thatch.cpp): the mattress and its cards, in the cover's
// scan by an explicit uv that runs down the straw over every edge and round
// every roll. On top of the photograph: a tuft's own tone, weather -- greyer
// and browner in patches a metre or two across, set in the WORLD so a row of
// identical pieces does not repeat -- and the dark under a course.
void straw_look(VSOut i, bool loose, float2 fuv, float2 duvx, float2 duvy, float3 dlx, float3 dly,
                out float3 albedo, out float rough, out float3 n, out float ao) {
    const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
    const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
    const float occ = saturate(i.ltan.x), tone = i.ltan.y;
    const float2 k = loose ? float2(kCardWide, kCardLong) : float2(1.0f, 1.0f);
    albedo = float3(0.30f, 0.23f, 0.11f) * (0.75f + 0.5f * fire_noise(float3(i.uv.x * k.x * 60.0f, i.uv.y * k.y * 3.0f, 0.0f)));
    rough = 0.9f; ao = 1.0f;
    float3 sn = nl;
    if (i.mode < -0.5f)
        uv_scan(-i.mode - 1.0f, false, i.uv * k + i.uvoff, 1.0f, duvx * k, duvy * k, nl, dlx, dly, albedo, rough, sn, ao);
    if (loose) {
        float shade, roll;
        straw_strands(i.uv, fuv, shade, roll);
        // Loose straw is the newest and driest: paler towards its ends.
        albedo *= (0.80f + 0.50f * shade) * lerp(0.98f, 1.22f, saturate(i.uv.y));
        ao = lerp(ao, 1.0f, 0.5f);
    }
    const float w1 = fire_noise(i.world * 0.55f), w2 = fire_noise(i.world * float3(2.3f, 1.1f, 2.3f) + 11.0f);
    const float weather = smoothstep(0.35f, 0.85f, 0.65f * w1 + 0.35f * w2);
    const float lum = dot(albedo, float3(0.3f, 0.6f, 0.1f));
    albedo = lerp(albedo, lum * float3(0.92f, 0.84f, 0.70f), 0.55f * weather) * (1.0f - 0.16f * weather);
    albedo *= 1.0f + 0.18f * tone;
    // In the crease under a course even the sun arrives through straw.
    albedo *= lerp(0.6f, 1.0f, occ);
    ao *= occ;
    n = normalize(qrot_build(i.qrot, sn));
}

// A WORKBENCH AND A BED (furniture.cpp): bark, cord, hewn wood, straw, hide and
// homespun, each a photographed scan by its explicit uv -- `mat` 30 to 35 are the
// row's six in order -- with what the scan cannot know over it: the rings of a sawn
// end, the nicks in a bench's top, the blanket's woven bands.
void furniture_look(VSOut i, float2 fuv, float2 duvx, float2 duvy, float3 dlx, float3 dly, float3 v,
                    out float3 albedo, out float rough, out float3 n, out float ao) {
    const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
    const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
    const uint m = uint(i.mat - 29.5f);
    const float occ = saturate(i.ltan.x);
    const bool sawn = i.ltan.y < -0.05f && m == 4u, loose = m == 6u;
    const float tone = frac(abs(i.ltan.y) + (sawn ? 0.9f : 0.0f));
    const float n1 = fire_noise(i.local * 7.0f + 3.0f), n2 = fire_noise(i.local * float3(23.0f, 31.0f, 27.0f));
    static const float3 kBare[12] = {float3(0.42f, 0.31f, 0.13f), float3(0.45f, 0.38f, 0.27f), float3(0.12f, 0.085f, 0.055f),
                                    float3(0.34f, 0.27f, 0.17f), float3(0.33f, 0.21f, 0.11f), float3(0.27f, 0.15f, 0.08f),
                                    float3(0.42f, 0.31f, 0.13f), float3(0.17f, 0.17f, 0.18f),
                                     float3(0.36f, 0.33f, 0.28f), float3(0.38f, 0.16f, 0.08f), float3(0.42f, 0.31f, 0.13f), float3(0.10f, 0.11f, 0.03f)};
    albedo = kBare[min(m, 11u)] * (0.75f + 0.5f * n2);
    rough = 0.85f; ao = 1.0f;
    n = nl;
    // How often each repeats, and which way round: bark's fissures and a rope's lay
    // run along the image's v, timber's grain and straw's stalks along its u or v.
    const float tile = m == 2u ? 1.7f : (m == 3u ? 2.6f : (m == 4u ? 1.5f : (m == 1u ? 1.35f : 1.0f)));
    const bool turn = m == 2u || m == 3u;
    const float2 k = loose ? float2(kCardWide, kCardLong) : float2(1.0f, 1.0f);
    const float2 uv = (turn ? i.uv.yx : i.uv) * k, ux = (turn ? duvx.yx : duvx) * k, uy = (turn ? duvy.yx : duvy) * k;
    if (i.mode < -0.5f && m != 7u && m < 11u) {
        const uint slot = loose || m == 10u ? 0u : (m == 8u ? 5u : (m == 9u ? 1u : m));
        uv_scan(-i.mode - 1.0f + float(slot / 2u), (slot & 1u) == 1u, uv, tile, ux, uy, nl, dlx, dly, albedo, rough, n, ao);
    }
    if (m == 0u || loose) {
        float shade = 0.5f, roll;
        if (loose) { straw_strands(i.uv, fuv, shade, roll); ao = lerp(ao, 1.0f, 0.5f); }
        albedo *= (0.82f + 0.46f * shade) * lerp(0.72f, 1.12f, n1);
    } else if (m == 1u) {
        if (i.ltan.y > 0.9f) albedo *= float3(0.80f, 0.70f, 0.56f) * lerp(0.82f, 1.08f, n1);      // the pillow: sacking
        else {
            // Undyed wool, brown bands woven in near its ends and a thin madder one.
            const float e = abs(i.uv.y), w = fuv.y + 0.0015f;
            const float d1 = abs(e - 0.115f), d2 = abs(e - 0.735f), dd = min(d1, d2);
            const float brown = 1.0f - smoothstep(0.022f - w, 0.022f + w, dd);
            const float red = (1.0f - smoothstep(0.0055f - w, 0.0055f + w, abs(dd - 0.038f)));
            albedo = lerp(albedo, albedo * float3(0.20f, 0.145f, 0.11f), 0.92f * brown);
            albedo = lerp(albedo, albedo * float3(0.52f, 0.13f, 0.085f), 0.90f * red);
            albedo *= lerp(0.84f, 1.06f, n1);
        }
        rough = max(rough, 0.88f);
    } else if (m == 2u) {
        // Moss and dry grey in the bark, by patches.
        albedo *= lerp(0.78f, 1.25f, tone) * lerp(float3(1.0f, 1.0f, 1.0f), float3(0.86f, 1.02f, 0.80f), smoothstep(0.55f, 0.8f, n1));
    } else if (m == 3u) {
        albedo *= lerp(0.8f, 1.15f, tone);
    } else if (m == 4u) {
        albedo *= lerp(0.80f, 1.18f, tone) * lerp(float3(1.05f, 1.0f, 0.92f), float3(0.96f, 1.0f, 1.03f), frac(tone * 5.0f));
        if (sawn) {
            // Rings round the heart, and checks running out from it.
            const float r = length(i.uv), a = atan2(i.uv.y, i.uv.x);
            const float far = saturate(0.010f / max(fuv.x + fuv.y, 1e-5f) - 0.6f);
            const float ring = 0.5f + 0.5f * sin(r * 900.0f + 3.0f * n1 + 1.2f * sin(a * 3.0f + tone * 9.0f));
            const float check = smoothstep(0.93f, 0.99f, sin(a * 2.5f + tone * 20.0f + 9.0f * n2 * r)) * smoothstep(0.004f, 0.02f, r);
            albedo *= (0.86f + 0.22f * lerp(0.5f, ring, far)) * (1.0f - 0.55f * check);
            n = nl;
            rough = 0.9f;
        } else if (nl.y > 0.9f && i.local.y > 0.5f && i.ltan.y < 1.5f) {
            // A bench's top: rubbed smooth, and nicked where things were cut on it.
            const float2 q = i.local.xz;
            float nick = 0.0f;
            [unroll] for (int j = 0; j < 2; ++j) {
                const float2 g = q * (j ? 9.0f : 6.0f) + float(j) * 3.7f, c = floor(g);
                const float h1 = straw_hash(c + 3.0f * j), h2 = straw_hash(c + 17.0f), h3 = straw_hash(c + 29.0f);
                float sn, cs;
                sincos(1.1f + 1.5f * (h1 - 0.5f), sn, cs);
                const float2 o = frac(g) - 0.5f - 0.35f * (float2(h2, h3) - 0.5f);
                const float2 l = float2(o.x * cs + o.y * sn, o.y * cs - o.x * sn);
                const float wide = 0.012f + 1.2f * (fuv.x + fuv.y);
                nick = max(nick, step(0.62f, h1) * (1.0f - smoothstep(0.5f * wide, wide, abs(l.y))) * (1.0f - smoothstep(0.16f, 0.24f, abs(l.x))) * saturate(0.02f / wide));
            }
            albedo *= (1.0f - 0.38f * nick) * lerp(0.86f, 1.08f, n1);
            rough = lerp(rough, 0.55f, 0.5f * n1);
        }
    } else if (m == 5u) {
        // A hide: paler where it is worn, darker down its spine.
        albedo *= lerp(0.80f, 1.18f, n1) * lerp(0.72f, 1.0f, smoothstep(0.02f, 0.16f, abs(i.local.x + 0.03f * (n1 - 0.5f))));
    } else if (m == 8u) {
        // Dressed stone, stained dark where oil has run.
        albedo *= lerp(0.78f, 1.16f, tone) * lerp(0.84f, 1.10f, n1);
        const float2 q = float2(i.local.x + 0.26f, i.local.z);
        const float oil = smoothstep(0.215f, 0.245f, length(q)) * smoothstep(0.37f, 0.39f, i.local.y) * step(abs(i.local.x + 0.26f), 0.40f) * (1.0f - smoothstep(0.405f, 0.418f, i.local.y));
        albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.34f, 0.28f, 0.12f), oil);
        rough = lerp(max(rough, 0.7f), 0.28f, oil);
    } else if (m == 9u) {
        albedo *= lerp(0.84f, 1.10f, n1) * (i.local.y < 0.262f && dot(nl.xz, i.local.xz - float2(-0.26f, 0.382f)) < 0.0f && i.local.y > 0.21f ? 0.25f : 1.0f);
        rough = max(rough, 0.6f);
    } else if (m == 10u) {
        // Plaited: strands over and under, a band at a time, dark with juice.
        const float2 g = i.uv * float2(38.0f, 62.0f);
        const float over = 0.5f + 0.5f * sin(3.14159f * g.x + 3.14159f * floor(g.y));
        const float rib = abs(frac(g.y) * 2.0f - 1.0f), fine = saturate(1.2f - 1.4f * max(fuv.x * 38.0f, fuv.y * 62.0f));
        albedo *= lerp(0.62f, (0.55f + 0.55f * over) * (1.0f - 0.55f * rib * rib * rib), fine) * lerp(0.75f, 1.2f, n1);
        albedo *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.58f, 0.50f, 0.34f), i.local.y > 0.35f ? 0.55f + 0.45f * n1 : 0.15f);
        rough = 0.85f;
    } else if (m == 11u) {
        // Olives: green, turning, and ripe.
        albedo = tone < 0.45f ? float3(0.17f, 0.20f, 0.04f) : (tone < 0.7f ? float3(0.13f, 0.065f, 0.045f) : float3(0.032f, 0.020f, 0.030f));
        albedo *= lerp(0.8f, 1.25f, n2);
        rough = 0.35f;
    } else {
        const float s = fire_noise(i.local * 60.0f);
        albedo = lerp(float3(0.085f, 0.088f, 0.095f), float3(0.24f, 0.235f, 0.225f), 0.55f * s + 0.35f * tone);
        rough = 0.42f;
    }
    // Dirt from the floor, up its feet.
    albedo *= 1.0f - 0.35f * (1.0f - smoothstep(0.02f, 0.18f, i.local.y + 0.08f * (n1 - 0.5f))) * (m == 4u ? 0.5f : 1.0f);
    albedo *= lerp(0.7f, 1.0f, occ);
    ao *= occ;
    n = face_eye(normalize(qrot_build(i.qrot, n)), v, loose);
}

SceneOut build_pixel(VSOut i) {
    const float3 v = normalize(cam_pos - i.world);
    // UNCONDITIONALLY, before any branch: a derivative in non-uniform
    // control flow is undefined, and `mode` and `look` are per instance.
    // The particle layer lost a whole draw mode to exactly this -- fwidth
    // inside the branch returned NaN and every comparison went false.
    const float3 dl = abs(fwidth(i.local)) + 1e-6f;
    // ...and the two derivatives themselves, which the scans project into
    // their own uv for exact gradients (build_scan).
    const float3 dlx = ddx(i.local), dly = ddy(i.local);
    // ...and the explicit uv's, here in uniform flow for the same reason.
    const float2 duvx = ddx(i.uv), duvy = ddy(i.uv);
    // THE HOLE. Before anything is shaded, and on both big faces, so a
    // window is seen through rather than painted to look like glass.
    float3 shape;
    const float kind = piece_kind(i.look, shape);
    if (in_opening(kind, shape, i.local, i.lnrm)) discard;
    const float2 fuv = abs(duvx) + abs(duvy);
    if (straw_cut(i.mat, i.uv, fuv)) discard;
    float3 n = normalize(i.nrm);
    if (dot(n, v) < 0.0f) n = -n;
    if (i.mode > 2.5f) {
        const float lit = 0.70f + 0.30f * saturate(dot(n, normalize(float3(0.4f, 0.8f, 0.3f))));
        if (i.mode > 4.5f) return scene_flat(float3(1.0f, 0.97f, 0.90f) * lit);   // a throw's arc
        if (i.mode < 3.5f) return scene_flat(float3(1.0f, 0.72f, 0.18f) * lit);
        return scene_flat(float3(0.42f, 0.58f, 0.80f) * lit);
    }
    if (i.mode > 0.5f) {
        // THE GHOST: the piece AS IT WILL BE -- lit, grained, and seen
        // through -- washed green where it may go and red where it may
        // not. It was a flat colour behind a 4x4 screen door, and the
        // screen door is what made it slow to read: the pattern is fixed
        // in SCREEN space, so as the aim moves each pixel flips between
        // the ghost and the ground behind it, TAA's variance clamp fights
        // that, and the thing only resolves once the player holds still.
        // It read as "a stand-in that fades in over time", and the
        // waiting was in the way of judging a placement. The pipeline is
        // alpha blended now (build_renderer.cpp) and this draws the real
        // surface, so it is right on the first frame.
        const float3 c = i.mode < 1.5f ? float3(0.35f, 1.0f, 0.45f) : float3(1.0f, 0.3f, 0.25f);
        float3 gbend;
        const float3 gl = normalize(i.lnrm);
        const float gs = grain_look(kind, i.mat, shape, i.local, gl, dl, gbend);
        float3 gn = normalize(qrot_build(i.qrot, normalize(gl + gbend * 0.30f)));
        if (dot(gn, v) < 0.0f) gn = -gn;
        // THE WASH IS ON THE ALBEDO, not on the lit result. A reflectance
        // reads the same at noon and in a cave; a colour in nits is right
        // at one exposure and black or white at the others, which is the
        // problem `scene_flat` existed to dodge and which lighting the
        // ghost properly solves outright.
        const float3 ga = lerp(i.tint, c, kGhostWash) * gs;
        const Surface gsurf = make_surface(ga, 0.65f, gn, v);
        // LIT AS IF IT WERE IN THE OPEN: no cascade shadow, no ambient
        // occlusion, and a WRAPPED terminator so no face of it is black.
        // It is not there yet, so it has no business standing in the
        // shade of the thing it is about to join -- and a ghost the
        // player cannot see is not a ghost. The first version shaded it
        // honestly and it vanished: on the shaded side of the test hut
        // it was a few tens of nits against sunlit grass in the
        // thousands, which blended to a faintly paler pane. That is
        // exactly the failure `scene_flat` existed to dodge, and this
        // dodges it without leaving the exposure behind -- the ghost is
        // still metered and tonemapped like any surface, so it reads in
        // a cave as well as at noon, and a torch still lights it.
        const float lam = saturate((dot(gn, kSunDir) + 0.35f) / 1.35f);
        const float up = 0.5f + 0.5f * gn.y;
        const float3 gdirect = ga / kPi * kSunLux * lam;
        const float3 gambient = ga * lerp(kGroundRadiance, kSkyMean, up) +
                                local_lights(gsurf, i.world, i.clip);
        // OPACITY FROM THE FRESNEL: a silhouette is where a translucent
        // thing is thickest, so the outline reads without a second pass
        // and the faces stay see-through.
        const float rim = pow(1.0f - saturate(dot(gn, v)), 2.5f);
        const float alpha = lerp(kGhostAlpha, kGhostRimAlpha, rim);
        // `contact` and `ao` ARE the blend factor here: the pipeline
        // blends each target by its own alpha, and those two channels are
        // what it reads. They keep their old meaning as well -- a surface
        // half there takes half the contact shadow and half the AO --
        // so one number serves both and nothing had to be widened.
        return scene_out(gdirect, gambient, i.world, cam_pos, far_plane, alpha, alpha);
    }
    // A CAMPFIRE'S stones, logs and embers: their own look and their own
    // smooth normal, and the same light as every other piece.
    if (i.mat > 0.5f) {
        const bool card = i.mat > 5.5f && i.mat < 6.5f;
        float3 fn = face_eye(normalize(i.nrm), v, card);
        float3 falb, fglow = float3(0.0f, 0.0f, 0.0f);
        float frough, fao = 1.0f;
        float stone_joint = is_stone(i.mat) ? saturate(i.ltan.y) : 0.0f;
        if (is_furniture(i.mat)) {
            furniture_look(i, fuv, duvx, duvy, dlx, dly, v, falb, frough, fn, fao);
        } else if (is_stone(i.mat)) {
            // ASHLAR (build_block, piece_table.cpp): dressed limestone in the
            // row's first scan by its explicit uv, every stone its own tone --
            // shifted by where the piece stands, so a wall of one block does not
            // repeat -- and weathered: grey lichen in patches set in the WORLD,
            // and rain-streaks darker down a face than on its top.
            // Its number is worked out per block (worn_stone).
            const float t = saturate(i.ltan.x);
            falb = i.tint;
            frough = 0.85f;
            if (i.mode < -0.5f) {
                const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                // Along the worn edges the FACETS show, near by: a chip is a
                // flat break, and a smooth normal rounds it back over.
                float3 geo = cross(dlx, dly);
                const float gl2 = dot(geo, geo);
                if (gl2 > 1e-20f) {
                    geo *= rsqrt(gl2) * (dot(geo, nl) < 0.0f ? -1.0f : 1.0f);
                    const float band = saturate(max(i.ltan.y, i.ltan.z));
                    nl = normalize(lerp(nl, geo, 0.6f * band * (1.0f - smoothstep(8.0f, 16.0f, length(cam_pos - i.world)))));
                }
                float3 rn;
                if (uv_scan(-i.mode - 1.0f, false, i.uv + i.uvoff, 1.0f, duvx, duvy, nl, dlx, dly, falb, frough, rn, fao))
                    fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, false);
            }
            falb *= 0.80f + 0.34f * t;
            falb *= lerp(float3(1.03f, 1.0f, 0.93f), float3(0.96f, 1.0f, 1.04f), frac(t * 7.0f));
            const float w1 = fire_noise(i.world * 0.8f), w2 = fire_noise(i.world * float3(3.1f, 0.9f, 3.1f) + 5.0f);
            const float lichen = smoothstep(0.52f, 0.80f, 0.6f * w1 + 0.4f * w2);
            falb = lerp(falb, dot(falb, float3(0.3f, 0.6f, 0.1f)) * float3(0.62f, 0.66f, 0.55f), 0.65f * lichen);
            const float streak = fire_noise(float3(i.world.x * 5.0f, i.world.y * 0.35f, i.world.z * 5.0f));
            falb *= 1.0f - 0.22f * smoothstep(0.5f, 0.85f, streak) * saturate(1.0f - abs(i.nrm.y) * 2.0f);
        } else if (is_chest(i.mat)) {
            // A CHEST (build_chest): every board its own stretch of the timber scan and its
            // own tone, its arrises worn pale, its sawn ends dark and ringed, handled smooth
            // where hands go and grimed along the ground. Or a pouch in it, of leather.
            fao = saturate(i.ltan.x);
            const float n1 = fire_noise(i.local * 7.0f + 3.0f), n2 = fire_noise(i.local * float3(23.0f, 31.0f, 27.0f));
            if (frac(i.mat) > 0.25f && frac(i.mat) < 0.75f) {
                falb = lerp(float3(0.13f, 0.062f, 0.028f), float3(0.30f, 0.165f, 0.08f), 0.6f * n1 + 0.4f * n2) * (0.75f + 0.5f * i.ltan.y);
                frough = 0.65f;
            } else {
                const bool sawn = i.ltan.y < 0.0f, worn = i.ltan.y > 1.0f;
                const float tone = frac(abs(i.ltan.y) + (sawn ? 0.9f : 0.0f));
                falb = i.tint * (0.7f + 0.5f * n2);
                frough = 0.72f;
                if (i.mode < -0.5f) {
                    const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                    const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                    float3 rn;
                    float sao = 1.0f;
                    if (uv_scan(-i.mode - 1.0f, false, i.uv + i.uvoff, 1.6f, duvx * 1.0f, duvy * 1.0f, nl, dlx, dly, falb, frough, rn, sao))
                        fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, false);
                    fao *= sao;
                }
                falb *= lerp(0.66f, 1.22f, tone) * lerp(float3(1.05f, 1.0f, 0.92f), float3(0.95f, 1.0f, 1.04f), frac(tone * 5.0f));
                if (sawn) {
                    const float ring = 0.5f + 0.5f * sin(length((i.uv - floor(i.uv)) * float2(1.0f, 1.0f)) * 420.0f + 4.0f * n1);
                    falb *= 0.58f + 0.16f * ring;
                    frough = 0.9f;
                } else if (worn) {
                    falb *= 1.0f + 0.35f * smoothstep(0.3f, 0.7f, n2);
                }
                const float grime = (1.0f - smoothstep(0.02f, 0.20f, i.local.y + 0.10f * (n1 - 0.5f))) * (i.mat < 20.5f ? 1.0f : 0.0f);
                falb *= 1.0f - 0.38f * grime;
                frough = clamp(frough - 0.10f * n1, 0.35f, 0.95f);
            }
        } else if (i.mat > 10.5f) {
            // A SHIP (build_holkas, piece_table.cpp): its planking (11), its
            // deck (12), its amphorae (13), its linen sail (14) and its paint
            // (15 white, 16 dark, 17 ochre) -- each a photographed CC0 scan
            // read by its EXPLICIT uv, as a raft's parts are: the planking
            // the detail row's first, the deck and the clay the third row's
            // (row + 2), the linen the row's own second. Paint is laid over
            // the planking scan: the wood's seams and relief show through it
            // and its colour is the paint's. Without the packs, flat colours
            // near each scan's own.
            const float m = i.mat;
            const bool paint = m > 14.5f;
            falb = m < 11.5f ? float3(0.055f, 0.042f, 0.034f)
                 : m < 12.5f ? float3(0.40f, 0.29f, 0.17f)
                 : m < 13.5f ? float3(0.48f, 0.21f, 0.11f)
                 : m < 14.5f ? float3(0.70f, 0.66f, 0.56f)
                 : m < 15.5f ? float3(0.78f, 0.76f, 0.68f)
                 : m < 16.5f ? float3(0.025f, 0.025f, 0.03f)
                 :             float3(0.24f, 0.085f, 0.045f);
            frough = m < 11.5f ? 0.55f : (m < 12.5f ? 0.8f : (m < 13.5f ? 0.7f : (m < 14.5f ? 0.9f : 0.6f)));
            if (i.mode < -0.5f) {
                const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                float row = -i.mode;                 // the planking: the detail row
                bool second = false;
                if (m > 11.5f && m < 13.5f) { row = -i.mode + 1.0f; second = m > 12.5f; }
                else if (m > 13.5f && m < 14.5f) { row = -i.mode - 1.0f; second = true; }
                float3 salb = falb, rn;
                float srough = frough, sao = 1.0f;
                if (uv_scan(row, second, i.uv, 1.0f, duvx, duvy, nl, dlx, dly, salb, srough, rn, sao)) {
                    fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, false);
                    fao = sao;
                    if (paint) {
                        // The paint keeps its colour; the boards under it give
                        // it their seams (the occlusion) and a little of their
                        // grain, and it is smoother than the tarred wood.
                        falb *= 0.78f + 0.22f * sao;
                        frough = lerp(srough, 0.55f, 0.6f);
                    } else {
                        falb = salb;
                        frough = srough;
                    }
                }
            }
        } else if (i.mat > 7.5f) {
            // A SPIT'S MEAT (ADR-017 decision 6): slot (mat - 8) / 0.75, its state
            // a byte of the instance's emit (build_renderer.cpp): 0 empty,
            // 1..201 raw to done, 201..255 done to burnt.
            const uint slot = uint((i.mat - 8.0f) / 0.75f + 0.5f);
            const uint word = uint((slot < 2u ? i.emit.x : i.emit.y) + 0.5f);
            const uint code = (word >> ((slot & 1u) * 8u)) & 0xFFu;
            if (code == 0u) discard;
            const float done = saturate((float(code) - 1.0f) / 200.0f);
            const float burn = saturate((float(code) - 201.0f) / 54.0f);
            const float n = fire_noise(i.local * 60.0f);
            const float3 raw = float3(0.42f, 0.07f, 0.06f), fat = float3(0.75f, 0.62f, 0.55f);
            const float3 roast = float3(0.28f, 0.11f, 0.04f), crust = float3(0.12f, 0.05f, 0.02f);
            float3 meat = lerp(raw, lerp(roast, crust, smoothstep(0.4f, 0.9f, n)), smoothstep(0.1f, 1.0f, done));
            meat = lerp(meat, fat * lerp(1.0f, 0.45f, done), smoothstep(0.72f, 0.86f, n) * (1.0f - burn));
            falb = lerp(meat, float3(0.025f, 0.022f, 0.02f), burn);
            frough = lerp(lerp(0.35f, 0.55f, done), 0.9f, burn);   // raw is wet, a roast glistens, char is dull
        } else if (i.mat > 6.5f) {
            // A HAZEL ROD, pinning the ridge.
            const float g = fire_noise(float3(i.uv.y * 22.0f, i.uv.x * 160.0f, 0.0f));
            falb = float3(0.16f, 0.10f, 0.055f) * (0.6f + 0.8f * g);
            frough = 0.75f;
        } else if (i.mat > 5.5f) {
            straw_look(i, true, fuv, duvx, duvy, dlx, dly, falb, frough, fn, fao);
            fn = face_eye(fn, v, true);
        } else if (i.mat > 4.5f) {
            // A RAFTER: a round pole up the slope in the timber scan a post
            // and a beam wear (rafter_scan); without the packs, plain timber
            // in the piece's own colour with a grain stretched along it.
            const float g = fire_noise(float3(i.local.x * 40.0f, i.local.y * 4.0f, i.local.z * 4.0f));
            falb = i.tint * (0.7f + 0.5f * g);
            frough = 0.8f;
            if (i.mode < -0.5f) {
                const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                float3 rn;
                // A RAFT'S DRESSED TIMBER (`mat` 4.8: its mast, yard, poles and
                // tiller) is its own row's first scan; a roof's rafter, and a
                // raft's LOG in its bark (`mat` 5), the detail row's.
                // A RAFT (4.8 its dressed timber, 5.05 its logs in their
                // bark) is textured by its EXPLICIT uv: it moves, and the
                // placed pieces' projection is offset by where a piece
                // stands. A sawn end keeps the procedural end grain.
                if (abs(i.mat - 5.0f) > 0.02f) {
                    const bool cap = abs(dot(nl, normalize(i.ltan + 1e-6f))) > 0.7f;
                    // A tube's uv is (round, along). Wood059's grain runs
                    // along the image's u and Bark012's fissures along its
                    // v, so the dressed timber turns its uv a quarter round.
                    const bool timber = i.mat < 4.9f;
                    const float2 tuv = timber ? i.uv.yx : i.uv;
                    const float2 tdx = timber ? duvx.yx : duvx, tdy = timber ? duvy.yx : duvy;
                    if (!cap && uv_scan(timber ? -i.mode - 1.0f : -i.mode, false, tuv,
                                        timber ? 1.0f : 1.8f, tdx, tdy, nl, dlx, dly, falb, frough, rn, fao))
                        fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, card);
                } else if (rafter_scan(-i.mode, i.local, nl, i.ltan, dlx, dly, i.uvoff, falb, frough, rn, fao)) {
                    fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, card);
                }
            }
        } else if (i.mat > 3.5f) {
            straw_look(i, false, fuv, duvx, duvy, dlx, dly, falb, frough, fn, fao);
            fn = face_eye(fn, v, false);
        } else if (i.mat > 3.15f) {
            // A HIDE stretched on a tanning rack (`mat` 3.3, build_rack):
            // pale rawhide, mottled -- its own colour rather than the
            // piece's, which is the posts' wood. A dark hide in shade beside
            // a sunlit meadow exposed to black; stretched rawhide is pale.
            const float n = fire_noise(i.local * 9.0f) * 0.6f + fire_noise(i.local * 31.0f) * 0.4f;
            falb = float3(0.52f, 0.40f, 0.26f) * (0.75f + 0.5f * n);
            frough = 0.75f;
            if (i.mat < 3.25f) {
                // A RAFT'S ROPE (`mat` 3.2, build_raft): twisted fibre, a
                // lay of strands along it, grey-brown.
                const float lay = 0.5f + 0.5f * sin(dot(i.local, float3(90.0f, 140.0f, 90.0f)));
                falb = float3(0.36f, 0.31f, 0.22f) * (0.7f + 0.45f * lay) * (0.85f + 0.3f * n);
                frough = 0.9f;
                // The rope scan (the raft's detail row's second), wrapped
                // round the strand as a rafter's is.
                if (i.mode < -0.5f) {
                    const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                    const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                    float3 rn;
                    if (uv_scan(-i.mode, true, i.uv, 3.0f, duvx, duvy, nl, dlx, dly, falb, frough, rn, fao))
                        fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, card);
                }
            } else if (i.mat > 3.35f) {
                // A RAFT'S LEATHER SAIL (`mat` 3.4): tanned hides stitched
                // together, darker and redder than a raw one, the seams a
                // darker line every so often -- over the leather scan (the
                // raft's own row's second) where there is one.
                const float seam = smoothstep(0.465f, 0.5f, abs(frac(i.local.x * 1.6f + 0.3f) - 0.5f));
                falb = float3(0.40f, 0.24f, 0.13f) * (0.7f + 0.55f * n);
                frough = 0.7f;
                if (i.mode < -0.5f) {
                    const float4 qi = float4(-i.qrot.xyz, i.qrot.w);
                    const float3 nl = normalize(qrot_build(qi, normalize(i.nrm)));
                    float3 rn;
                    if (uv_scan(-i.mode - 1.0f, true, i.uv, 1.0f, duvx, duvy, nl, dlx, dly, falb, frough, rn, fao))
                        fn = face_eye(normalize(qrot_build(i.qrot, rn)), v, false);
                }
                falb *= 1.0f - 0.45f * seam;
            }
        } else {
            fire_look(i.mat, i.local, dl, falb, frough, fglow);
            falb *= i.tint;
            // GONE OUT (build_renderer.cpp: a fuelled piece's emit.x): no
            // embers, and what is left of the logs is charcoal and the bed
            // grey ash.
            if (i.emit.x > 0.5f) {
                fglow = float3(0.0f, 0.0f, 0.0f);
                if (i.mat > 1.5f && i.mat < 2.5f) falb = lerp(falb, float3(0.03f, 0.028f, 0.026f), 0.8f);
                else if (i.mat > 2.5f) falb = falb * 1.6f + float3(0.05f, 0.05f, 0.048f);
            }
        }
        float flm = 1.0f;
        float3 flamp = 0.0f;
        if (i.lm.x >= 0.0f) {
            float4 ft = g_build_lm.SampleLevel(g_gi_linear, i.lm / float2(kLmW, kLmH), 0.0f);
            if (is_stone(i.mat)) {
                // THE ARRIS TAKES THE LIGHT OF THE FACE ROUND IT where that is
                // the brighter: in a joint between two pieces the side seen is a
                // BURIED face's, with no light in its texels, and it drew a
                // black line round every block. Which is also how an edge knows
                // it IS a joint and not a corner: one of its faces is buried.
                // By the NEAREST rim's face alone; the next one only lights.
                const float4 f1 = g_build_lm.SampleLevel(g_gi_linear, i.lm2.xy / float2(kLmW, kLmH), 0.0f);
                const float4 f2 = max(f1, g_build_lm.SampleLevel(g_gi_linear, i.lm2.zw / float2(kLmW, kLmH), 0.0f));
                const float edge = saturate(i.ltan.z);
                stone_joint = max(stone_joint, edge * (1.0f - smoothstep(0.02f, 0.15f, min(ft.a, f1.a))));
                ft = lerp(ft, max(ft, f2), saturate(1.5f * max(edge, i.ltan.y)));
            }
            flm = ft.a;
            // A stone room is lit by its lamps as a timber one is.
            if (is_stone(i.mat) || is_chest(i.mat) || is_furniture(i.mat)) flamp = ft.rgb;
        }
        if (is_stone(i.mat)) {
            // Lime and dirt in the joint: matt, a little darker than the stone.
            const float grit = fire_noise(i.world * 60.0f);
            falb = lerp(falb, i.tint * float3(0.74f, 0.71f, 0.66f) * (0.75f + 0.4f * grit), 0.8f * stone_joint);
            frough = lerp(frough, 0.95f, stone_joint);
            fao *= 1.0f - 0.35f * stone_joint;
        }
        const float fwet = wet_at(i.world, fn);
        wet_surface(falb, frough, fn, fn, 0.5f, fwet);
        const Surface fs = make_surface(falb, frough, fn, v);
        const float flam = dot(fn, kSunDir);
        const float fsh = flam > 0.0f ? shadow_factor(i.world, fn) * saturate(flam * 10.0f) : 0.0f;
        flamp *= fs.albedo;
        return scene_out(sun_light(fs, fsh),
                         ambient_light(fs, i.world) * flm * fao + local_lights(fs, i.world, i.clip) +
                             flash_light(fs, i.world) + fire_glow(fglow) + flamp,
                         i.world, cam_pos, far_plane, 1.0f, 1.0f);
    }
    // The grain bends the normal as well as shading it: a groove between
    // two boards has to catch the sun, or it is a drawing of a groove.
    float3 bend;
    const float3 lg = normalize(i.lnrm);
    const float grain = grain_look(kind, i.mat, shape, i.local, lg, dl, bend);
    n = normalize(qrot_build(i.qrot, normalize(lg + bend * 0.30f)));
    if (dot(n, v) < 0.0f) n = -n;
    float3 albedo = i.tint * grain;
    float rough = 0.72f + 0.10f * saturate(1.0f - grain);
    // THE SCAN, where this type wears one: its albedo, roughness, normal
    // and occlusion replace the procedural boards'. What only the
    // procedural look knows stays -- the studs on a wall's inside, laid
    // over the sheathing, and the rings on a sawn end.
    float scan_ao = 1.0f;
    float scan_psh = 1.0f;   // the scan's parallax self-shadow, on the sun
    if (i.mode < -0.5f) {
        const BuildScan sc =
            build_scan(kind, i.mat, shape, -i.mode - 1.0f, i.local, lg, dlx, dly, i.uvoff,
                       qrot_build(float4(-i.qrot.xyz, i.qrot.w), v),
                       qrot_build(float4(-i.qrot.xyz, i.qrot.w), kSunDir), length(cam_pos - i.world));
        if (sc.ok) {
            albedo = sc.albedo;
            rough = sc.rough;
            scan_ao = sc.ao;
            scan_psh = sc.psh;
            float3 sn = sc.n;
            if (kind < 0.5f && lg.z < -0.5f && i.mat > -0.5f) {
                // The studs, as grain_look draws them: half a metre apart,
                // anchored at x = 0, proud of the sheathing -- and not on
                // a BRACE, which is a stick lying across them.
                const float su = frac(i.local.x / 0.5f + 0.5f) - 0.5f;
                const float sx = abs(su) * 0.5f;
                const float sw2 = max(0.004f, dl.x * 1.5f);
                const float stud = 1.0f - smoothstep(0.05f - sw2, 0.05f + sw2, sx);
                const float away = smoothstep(0.05f, 0.08f, sx);
                albedo *= lerp(0.45f + 0.55f * away, 1.15f, stud);
                sn = normalize(lerp(sn, normalize(lg + float3(su * 0.6f, 0.0f, 0.0f)), stud));
            }
            n = normalize(qrot_build(i.qrot, sn));
            if (dot(n, v) < 0.0f) n = -n;
        }
    }
    const float wet = wet_at(i.world, n);
    wet_surface(albedo, rough, n, n, 0.7f, wet);
    const Surface s = make_surface(albedo, rough, n, v);
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) * scan_psh : 0.0f;
    const float3 local = local_lights(s, i.world, i.clip);
    // THE SURFACE CACHE (docs/adr-012). Phase 0 reads a CONSTANT, and at
    // 1.0 this line is the identity -- the plumbing is proved and the
    // picture does not move, which is exactly what phase 0 is for. It
    // scales the sky and the bounce because that is what the cache will
    // HOLD: the sun through a doorway is the shadow cascades' job and
    // already works, and phase 1 replaces the multiply with the cached
    // irradiance outright.
    //
    // s3 is the lit pipelines' linear CLAMP sampler, which is what the
    // clamped-centre uv mapping wants: at a face's rim the fetch mixes
    // only that face's own texels, so a wall's two sides can never bleed
    // into each other -- the artefact class ADR-012 exists to remove.
    // PHASE 3 SPLIT THE TEXEL IN TWO, and the channels say which is which:
    // ALPHA is the share of the outside this face can see, a multiplier on
    // the sky and the bounce; RGB is what the room's own LAMPS put here --
    // their mean radiance over the same rays, coloured, which no multiplier
    // on the sky could ever express, since at 23:00 the sky is nothing and
    // anything times nothing is nothing.
    float lm = 1.0f;
    float3 lm_emit = 0.0f;
    if (i.lm.x >= 0.0f) {
        // SMOOTH BILINEAR. A bilinear fetch is C0: the VALUE is continuous
        // across a texel boundary and the GRADIENT is not, so a smooth
        // falloff reads as flat facets with a crease at every boundary --
        // the "stepping" a player saw. Easing the fraction between texel
        // centres with smoothstep makes the derivative zero AT the centres
        // and the reconstruction C1, for four ALU and no memory. It cannot
        // reach past the texels a plain fetch would: the ease fixes 0 and
        // 1, so a rim still lands exactly on the first and last centres,
        // which is what keeps a wall's two sides from bleeding together.
        float2 lc = floor(i.lm - 0.5f) + 0.5f;
        float2 lf = i.lm - lc;
        lf = lf * lf * (3.0f - 2.0f * lf);
        const float4 t = g_build_lm.SampleLevel(g_gi_linear, (lc + lf) / float2(kLmW, kLmH), 0.0f);
        lm = t.a;
        lm_emit = t.rgb;
    }
    // 1, 1: a placed piece is an opaque solid surface like terrain or rock,
    // so it takes the contact shadow AND the ambient occlusion in full. The
    // ao was 0 from the day the layer was drawn -- the share is for leaves
    // and grass, which occlude each other everywhere inside the march --
    // and 0 is what left a room's corners with nothing to seat them.
    // WHAT IT GIVES OFF (ADR-010 decision 7), into the AMBIENT target as
    // the cave mushrooms' glow is: it is radiance leaving the surface,
    // not light arriving on it, so no BRDF and no shadow touch it. The
    // grain modulates it, so the boards of a lamp panel still read.
    // Without this an emitter would light its room and be as dark as the
    // wall beside it, which is light from nowhere.
    // A LAMP'S LIGHT TAKES THE DIFFUSE BRDF AND NOTHING ELSE. The cached
    // value is a mean radiance, so kPi turns it into the irradiance a
    // surface takes (lighting.hlsli's own convention, the same kPi it
    // multiplies kSkyMean by) and albedo / kPi turns that back into
    // radiance leaving -- the two cancel, which is why there is no pi
    // here. No shadow and no occlusion: the trace WAS the shadow.
    const float3 from_lamps = s.albedo * (1.0f - s.metal) * lm_emit;
    return scene_out(sun_light(s, sh),
                     ambient_light(s, i.world) * lm * scan_ao + from_lamps + local +
                         flash_light(s, i.world) + piece_glow(i.emit, lg, i.local, dl),
                     i.world, cam_pos, far_plane, 1.0f, 1.0f);
}

// Every surface of a piece leaves with its own motion: a raft's parts move,
// a placed piece's is the camera's alone (motion.hlsli).
SceneOut ps_build(VSOut i) {
    SceneOut o = build_pixel(i);
    o.motion = motion_uv(i.mv_now, i.mv_prev);
    return o;
}
