// ---------------------------------------------------------------------------
// Trees: the mesh pass (LOD 0 and 1), the octahedral impostor pass, and the
// bake that makes the impostors.
//
// Everything is drawn through ExecuteIndirect from lists tree_cull.hlsl
// fills, one draw per (model, level) plus one for every impostor. The
// per-draw root constant says where that draw's visible list starts, because
// SV_InstanceID does not include StartInstanceLocation.
//
// Lit the way mesh.hlsl lights the ground -- same sun, same sky term, same
// fog -- so a tree and the terrain under it never disagree about the light.
// Bark and broad leaves come from the CC0 scans where a species names one
// (bark_scan, leaf_card), and are procedural where it does not.
// ---------------------------------------------------------------------------

struct TreeVertex {
    float3 pos;
    float3 nrm;
    float2 uv;
    float  sway;
    float  ao;
    float  kind;   // 0 bark, 1 leaf, 2 needle, 3 cap up, 4 cap down
    float  seed;
};

struct TreeInstance {
    float3 pos;
    float  scale;
    float4 rot;
    uint   model;
    uint   mode;    // kind in bits 0-3, the fade's cut in 8-15 (tree_field.h)
    float  hit_time;
    uint   id;
    float2 band;    // a piece's model-local y band
    float2 cap;     // the discs closing its ends: radial scale, 0 for none
    float2 axis_lo; // where the trunk's own axis stands (x, z) at each end
    float2 axis_hi;
    float3 prev_pos;   // where it stood last frame (motion vectors)
    float  prev_pad;
    float4 prev_rot;
};

// 0 standing, 1 a felled log, 2 a stump, 3 a PIECE -- a band of the trunk
// between two heights, which is what half a chopped log and a billet of
// firewood are -- and 4 DEBRIS, the same band of the crown instead.
uint tree_kind(TreeInstance t) { return t.mode & 0xFu; }
// The share of a piece's pixels to throw away as it fades out. 0: all there.
float tree_fade_cut(uint mode) { return float((mode >> 8) & 0xFFu) / 255.0f; }

struct ModelInfo {
    float radius;     // metres at nominal, horizontal
    float top;
    float bound;      // impostor half-extent: the bake's ortho radius
    float slice;      // impostor atlas slice
    uint  first0, count0, base0;
    uint  first1, count1, base1;
    uint  species;
    uint  pad;
};

struct SpeciesLook {
    float3 bark;
    float  leaf_kind;
    float3 leaf;
    float  bark_layer;      // the CC0 bark scan's layer (scan_library.h); -1 procedural
    float3 bark_tint;       // authored / scan mean, linear
    float  bark_inv_tile;   // 1 / the scan's tile in metres
    float  bark_depth;      // the scan's parallax depth, metres (pom.hlsli)
    float  bend;            // how far the wind bends it (archetypes.json shape.bend; tree_sway.h)
    float  needle;          // the needle spray's style: 0 a frond, 1 a pine tuft (leaf.hlsli)
    float  card;            // the photographed leaves' first mask layer; -1 none
};

// The CC0 scans (scan_library.h): A sRGB albedo + height, B normal xy,
// roughness, occlusion.
Texture2DArray<float4> g_scan_a    : register(t44);
Texture2DArray<float4> g_scan_b    : register(t45);
SamplerState           g_scan_samp : register(s5);
#include "engine/render/shaders/pom.hlsli"
#include "engine/render/shaders/wind.hlsli"
#include "engine/render/tree_sway.h"

cbuffer DrawOffset : register(b1) { uint g_list_offset; };

cbuffer TreeFrame : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;    float time;
    float3 sun_dir;    float max_dist;
    float3 cam_right;  float lod0_dist;
    float3 cam_up;     float lod1_dist;
    float3 cam_fwd;    float far_plane;
    float4 frustum[6];
    uint   instance_count;
    uint   model_count;
    uint   frames;      // impostor frames per side
    uint   quad_first;  // the impostor quad in the shared index buffer
    uint   quad_base;
    float  wind;
    float  cut_height;
    float  debug;
    // The bake's view, set per frame of the atlas.
    float3 bake_dir;   float bake_r;
    float3 bake_right; float bake_centre_y;
    float3 bake_up;    float shadow_pass;
    float4 wind_v;                       // weather.h: direction x, z; mean m/s; gustiness
    float2 wind_drift;                   // metres the air has moved
    uint2  od_size;                      // the overdraw counter's width, height (tree_renderer.h)
    float  depth_only;                   // 1: the depth prepass -- the vertex shader skips the GI
    float  leaf_mask_on;                 // 1: leaf coverage from the baked masks (leaf_mask.hlsl), 0 computed
    float  needle_normals;               // how far a needle's roundness tilts the normal (0 off)
    float  photo_leaves;                 // 1: the broadleaf species' photographed leaves
    // Motion vectors (motion.hlsli): the wind, its drift and the clock LAST
    // frame, so the sway can be worked out where it was.
    float4 prev_wind_v;
    float2 prev_wind_drift;
    float  prev_time;
    float  tf_pad2;
};

#include "engine/render/shaders/shadow.hlsli"

StructuredBuffer<TreeVertex>   g_verts     : register(t0);
StructuredBuffer<TreeInstance> g_instances : register(t1);
StructuredBuffer<uint>         g_visible   : register(t2);
StructuredBuffer<ModelInfo>    g_models    : register(t3);
StructuredBuffer<SpeciesLook>  g_looks     : register(t4);
Texture2DArray<float4>         g_imp_albedo : register(t5);
Texture2DArray<float4>         g_imp_normal : register(t6);
SamplerState                   g_linear    : register(s0);
// The baked leaf masks (leaf_mask.hlsl): R the near leaves, G the cluster
// field (for needles their silhouette), B A a needle's normal tilt; a layer
// per category (broad, narrow, frond, tuft) and variant.
Texture2DArray<float4>         g_leaf_mask : register(t7);
static const uint kLeafVariants = 16u;
// The photographed leaves (tools/textures/build_tree_leaves.py). Their
// coverage is in the mask's last layers, laid out as a procedural card's is
// but with a normal in B A; here RGB the colour as a ratio to the card's own
// mean, (ratio)^(1/2.2) / 2, so it scales the species' authored sRGB leaf
// colour, and A how much light a point passes against the leaf's mean, / 2.
Texture2DArray<float4>         g_leaf_colour : register(t9);
static const uint kPhotoVariants = 4u;
static const uint kPhotoFirst = 64u;   // kLeafCategories x kLeafVariants (tree_renderer.h)

// A needle card's kind is 2 for a frond and 2.25 for a pine tuft (mesh_vertex
// adds the species' style), which every `kind < 2.5` test still calls foliage.
float leaf_mask_layer(float kind, float narrow, float seed, float card) {
    if (card >= 0.0f) return card + float(uint(frac(seed * 11.37f + 0.29f) * float(kPhotoVariants)) % kPhotoVariants);
    const uint cat = kind > 2.1f ? 3u : (kind > 1.5f ? 2u : (narrow > 0.5f ? 1u : 0u));
    const uint var = uint(frac(seed * 11.37f + 0.29f) * float(kLeafVariants)) % kLeafVariants;
    return float(cat * kLeafVariants + var);
}


static const float3 kSky = float3(0.40f, 0.50f, 0.66f);

#define LEAF_NEEDLE_SPRAYS 1
#include "engine/render/shaders/leaf.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/flash.hlsli"

float3 qrot(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// The overdraw instrument (TreeRenderer::overdraw_begin): two uints a pixel,
// invoked | survived << 16, leaf card | impostor << 16. Only the *_od entry
// points reference it, so the shipping shaders carry no UAV and keep early
// depth wherever the hardware can use it.
RWByteAddressBuffer g_overdraw : register(u0);
void od_count(float2 px, uint word, uint add) {
    const uint2 p = uint2(px);
    if (p.x >= od_size.x || p.y >= od_size.y) return;
    g_overdraw.InterlockedAdd(((p.y * od_size.x + p.x) * 2u + word) * 4u, add);
}

// `frame` walks the dither from frame to frame in the lit passes, so TAA
// resolves a fading tree into a smooth fade instead of a fixed screen-door
// pattern -- at the far end of the draw distance that pattern read as a
// checkerboard beside the canopy shell. Both sides of a level cross-fade
// read the same frame, so they stay complementary. Shadow casters pass 0.
bool keep_pixel(float2 px, uint packed, float frame) {
    const float w = float((packed >> 20) & 0xFFu) / 255.0f;
    const uint side = (packed >> 28) & 1u;
    const float d = dither(px + 5.588238f * frame);
    return side == 0u ? d < w : d >= w;
}

// --- shading ----------------------------------------------------------------

float3 linear_to_srgb_bark(float3 c) {
    c = saturate(c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
}

// The bark scan on a trunk: uv is in metres (around, along), so the scan's
// own tile applies directly. No tangents in the vertex: the frame comes from
// the screen-space derivatives of position and uv (Schueler, "Normal
// Mapping without Precomputed Tangents"). Returns sRGB albedo, as shade()
// takes, and the perturbed normal.
//
// Parallax (pom.hlsli) when `depth_m` > 0 and parallax is on: the trunk's uv
// is isotropic metres, so the unit tangents T and B carry the view and the
// key light straight into uv shifts. `psh` is the bark's self-shadow
// towards the key light, for the caller's direct term.
float3 bark_scan(float3 n, float3 world, float2 uv, float layer, float inv_tile, float3 tint, float depth_m,
                 out float3 nout, out float ao, out float psh) {
    float2 t = uv * inv_tile;
    const float3 dp1 = ddx(world), dp2 = ddy(world);
    const float2 du1 = ddx(t), du2 = ddy(t);
    const float3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    const float3 T = dp2perp * du1.x + dp1perp * du2.x;
    const float3 B = dp2perp * du1.y + dp1perp * du2.y;
    const float inv = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-20f));
    psh = 1.0f;
    const float3 v = normalize(cam_pos - world);
    const float fade = pom_fade(length(cam_pos - world), depth_m) * max(l_shadow_frame.y, 0.0f);
    if (depth_m * fade > 0.0005f && dot(T, T) > 1e-20f && dot(B, B) > 1e-20f) {
        const float3 Tu = normalize(T), Bu = normalize(B);
        const float vz = max(dot(v, n), 0.2f);
        const float scale = depth_m * fade * inv_tile;
        const float2 view_step = -float2(dot(v, Tu), dot(v, Bu)) / vz * scale;
        const int steps = int(lerp(6.0f, 16.0f, saturate(1.0f - dot(v, n))));
        const float th = pom_march(t, layer, view_step, du1, du2, steps);
        t += view_step * th;
        const float lz = dot(kSunDir, n);
        if (lz > 0.05f)
            psh = pom_shadow_faded(t, th, layer, float2(dot(kSunDir, Tu), dot(kSunDir, Bu)) / lz * scale, lz, du1, du2);
    }
    const float4 a = g_scan_a.SampleGrad(g_scan_samp, float3(t, layer), du1, du2);
    const float4 b = g_scan_b.SampleGrad(g_scan_samp, float3(t, layer), du1, du2);
    float2 tn = b.xy * 2.0f - 1.0f;
    const float tz = sqrt(saturate(1.0f - dot(tn, tn)));
    const float3 p = T * inv * tn.x + B * inv * tn.y + n * tz;
    nout = dot(p, p) > 1e-8f ? normalize(p) : n;
    ao = b.w;
    return linear_to_srgb_bark(a.rgb * tint);
}

// Bark: vertical fissures for dark bark; for pale bark (a birch's), dark
// horizontal dashes instead. Chosen by the albedo's brightness, not by name.
float3 bark_albedo(float3 base, float2 uv, float footprint) {
    const float lum = dot(base, float3(0.3f, 0.5f, 0.2f));
    const float fade = saturate(1.0f - footprint * 3.0f);
    if (lum > 0.6f) {
        const float dash = step(0.82f, vnoise(float2(uv.x * 3.0f, uv.y * 14.0f)));
        const float blot = vnoise(uv * float2(1.5f, 0.6f));
        return base * (1.0f - fade * (0.75f * dash + 0.25f * step(0.7f, blot)));
    }
    const float ridge = vnoise(float2(uv.x * 7.0f, uv.y * 0.9f));
    const float fine = vnoise(uv * float2(18.0f, 4.0f));
    return base * (1.0f + fade * (0.45f * (ridge - 0.5f) + 0.15f * (fine - 0.5f)));
}

// `sh` is the sun's visibility from shadow.hlsli: it scales the direct and
// the transmitted light, never the sky. `albedo` is as authored (sRGB).
//
// In physical units since ADR-004 L1 (lighting.hlsli). The shapes are the
// ones that were tuned by eye before it, rescaled against the terrain's. The
// ambient arrives per vertex (gi in MeshOut), with the fallback's 1.3x fill
// -- a stand-in for bounce between leaves and off the floor under a crown --
// already in it where the probes did not answer, and gone where they did
// (lighting.hlsli's gi_fill).

// A film of water on a wet leaf or blade (ADR-005 C4): a sheen of the sun
// and the sky off its surface, on top of the leaf's own light. Leaves have
// no specular dry -- a crown seen whole is too rough for one -- but a wet one
// glints. Cheap on purpose: leaves and blades overdraw heavily, and the
// full GGX lobe and sky lookup cost 0.55 ms walking at 1440p. A normalised
// Blinn-Phong lobe and the sky's mean radiance carry what a film shows.
void wet_leaf_sheen(inout float3 dir, inout float3 amb, float3 n, float3 v, float3 world, float sh, float wet) {
    if (wet <= 0.0f) return;
    float3 nn = n;
    if (dot(nn, v) < 0.0f) nn = -nn;   // a card's face towards the eye
    const float nv = saturate(dot(nn, v));
    const float k = 1.0f - nv;
    const float F = 0.04f + 0.96f * (k * k) * (k * k) * k;
    const float nl = dot(nn, kSunDir);
    if (nl > 0.0f && sh > 0.0f) {
        const float nh = saturate(dot(nn, normalize(kSunDir + v)));
        const float nh2 = nh * nh, nh4 = nh2 * nh2, nh8 = nh4 * nh4, nh16 = nh8 * nh8;
        dir += kSunLux * (1.35f * nh16 * nh16 * F * nl * sh * 0.35f * wet);
    }
    amb += kSkyMean * (F * 0.2f * wet * gi_sky_visibility(world, nn));
}

// `thin`: how much of the sun this point of a leaf passes, against its mean.
SceneOut shade(float3 albedo_srgb, float3 n, float ao, float3 world, bool foliage, float sh, float4 clip, float thin = 1.0f) {
    float3 albedo = srgb_to_linear(albedo_srgb);
    const float3 v = normalize(cam_pos - world);
    // Rain (ADR-005 C4): bark soaks dark and takes a sheen; leaves darken a
    // little and glint. The crowns are what shelters everything else, so
    // they take the world's wetness whole.
    const float wet = l_wet.x;
    float3 dir, amb;
    if (foliage) {
        albedo *= lerp(1.0f, 0.82f, wet);
        // A crown is lit THROUGH as much as on: wrapped diffuse, light that
        // leaks through the leaves when the sun is behind them, and skylight
        // that reaches the underside. With the ground's plain Lambert term
        // the underside of every crown went black -- shards of black card
        // against the sky, which is what the first close-up showed.
        dir = leaf_sun_light(albedo, n, v, 0.6f, 0.7f * thin, sh) * (0.85f * (0.45f + 0.55f * ao));
        amb = albedo / kPi * gi_diffuse(world, n, v) * (0.45f + 0.55f * ao) +
              local_lights_leaf(albedo, n, v, 0.6f, 0.7f, world, clip) * (0.85f * (0.45f + 0.55f * ao)) +
              flash_leaf(albedo, n, v, world, 0.6f, 0.7f) * (0.45f + 0.55f * ao);
        wet_leaf_sheen(dir, amb, n, v, world, sh, wet * (0.45f + 0.55f * ao));
    } else {
        albedo *= lerp(1.0f, 0.55f, wet);
        // Bark gets more fill than open ground: under a crown, light that
        // bounced off leaves and the floor reaches the shaded side, and with
        // the ground's fill every trunk's shadow side read as black.
        const Surface s = make_surface(albedo, lerp(0.85f, 0.4f, wet), n, v);
        dir = sun_light(s, sh) * (0.9f * (0.35f + 0.65f * ao));
        amb = ambient_light(s, world) * ao + (local_lights(s, world, clip) + flash_light(s, world)) * (0.35f + 0.65f * ao);
    }
    return scene_out(dir, amb, world, cam_pos, far_plane, foliage ? 0.0f : 1.0f, foliage ? 0.6f : 1.0f);
}

// --- mesh pass ----------------------------------------------------------------

struct MeshOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    float2 uv    : TEXCOORD2;
    float  ao    : TEXCOORD3;
    nointerpolation float kind : TEXCOORD4;
    nointerpolation float seed : TEXCOORD5;
    float  local_y : TEXCOORD6;
    nointerpolation uint packed : TEXCOORD7;
    nointerpolation uint mode : TEXCOORD8;
    nointerpolation float2 band : TEXCOORD17;   // a piece's model-local y band
    nointerpolation float3 bark : TEXCOORD9;
    nointerpolation float3 leaf : TEXCOORD10;
    nointerpolation float tint : TEXCOORD11;
    nointerpolation float scale : TEXCOORD12;
    nointerpolation float narrow : TEXCOORD13;
    nointerpolation float4 bscan : TEXCOORD15;      // the bark scan: tint rgb, layer (-1 none)
    nointerpolation float3 bscan_tile : TEXCOORD16; // 1 / its tile, metres; parallax depth, metres; the photographed leaves' first layer, -1 none
    float4 gi    : TEXCOORD14;   // gi_diffuse per vertex: irradiance, and its scale for specular (lighting.hlsli)
    // Motion vectors (motion.hlsli): this frame's and last frame's clip
    // positions, unjittered. Zero (and so static) outside the camera's pass.
    float4 mv_now  : TEXCOORD18;
    float4 mv_prev : TEXCOORD19;
};

MeshOut degenerate() {
    MeshOut o = (MeshOut)0;
    o.clip = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return o;
}

// What the wind and a chop do to a vertex, in the model's own frame (before
// its scale), at clock `t` with the wind `wv` and its drift `wd` -- this
// frame's for where the vertex is, last frame's for where it was (motion
// vectors). One function, so the two can never be worked out differently.
float3 tree_vertex_offset(float3 p, TreeVertex v, TreeInstance inst, ModelInfo mi, SpeciesLook lk, uint kind,
                          bool foliage, float t, float4 wv, float2 wd) {
    if (kind == 0u) {
        // Wind (tree_sway.h), worked out in WORLD space and turned into the
        // model's frame at the end, so every tree bends the way the air goes
        // whatever its yaw. The local speed is the gust field at the trunk,
        // so a gust front crosses a wood tree by tree. The cards flutter on top, rising
        // with the local speed and levelling off.
        const float h = saturate(p.y / max(mi.top, 1.0f));
        float u;
        const float3 o = ts_crown_offset(mi.top, inst.id, inst.pos.x, inst.pos.z, t,
                                         wv.x, wv.y, wv.z, wv.w, wd.x, wd.y,
                                         wind, lk.bend, u);
        float3 off = float3(o.x * h * h, o.y * h * h * h, o.z * h * h);
        if (foliage) {
            const float flutter = 0.05f * v.sway * wind * min(0.25f + u * 0.2f, 2.0f);
            off += float3(sin(t * 5.3f + v.seed * 40.0f), sin(t * 4.1f + v.seed * 23.0f) * 0.5f,
                          cos(t * 4.7f + v.seed * 31.0f)) * flutter;
        }
        // A chop shakes the tree for half a second.
        const float since = t - inst.hit_time;
        if (since >= 0.0f && since < 0.6f) {
            off += float3(1.0f, 0.0f, 0.6f) * sin(since * 55.0f) * (1.0f - since / 0.6f) * 0.03f * mi.top * h;
        }
        const float4 inv = float4(-inst.rot.xyz, inst.rot.w);
        return qrot(inv, off) / max(inst.scale, 0.05f);
    } else if (kind == 3u) {
        // A piece being chopped shakes too, along its own length: it is the
        // same feedback, and a log takes several swings to break.
        const float since = t - inst.hit_time;
        if (since >= 0.0f && since < 0.6f) {
            const float a = sin(since * 55.0f) * (1.0f - since / 0.6f) * 0.04f;
            return float3(a, 0.0f, a * 0.6f) / max(inst.scale, 0.05f);
        }
    }
    return float3(0.0f, 0.0f, 0.0f);
}

// THE ROOT FLARE FOLLOWS THE GROUND. A tree stands on the real surface at
// its trunk's centre, and its flare reaches a metre or more out and only
// 0.6 m under: on a slope its downhill side and its roots stood out of the
// ground. A standing tree and a stump carry the ground's slope round their
// base (axis_hi, TreeField::ground_slope), and everything below the cut
// moves vertically onto that plane -- fully at and under the ground, fading
// to nothing at the cut, so a stump and the log cut from it still meet. A
// little extra drop with distance out (kFlareSink) covers a convex slope,
// which falls away faster than its plane. Worked out from the REST position,
// so it is the same in every pass and both frames of a motion vector.
static const float kFlareTop  = 0.55f;   // kCutHeight (tree_mesh.h), model metres
static const float kFlareSink = 0.25f;
// x: the world-space lift; yzw: its gradient in world space, which turns the
// normal (a buttress stretched down a slope faces the slope, not the sky it
// faced before; unturned, it shaded as a pale flat slab).
float4 flare_bend(TreeInstance inst, uint kind, float3 p_rest) {
    if ((kind != 0u && kind != 2u) || p_rest.y >= kFlareTop) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float2 g = inst.axis_hi;
    const float gl = length(g);
    if (gl <= 0.0f) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float2 d = qrot(inst.rot, p_rest * inst.scale).xz;
    const float dl = length(d);
    const float t = saturate(p_rest.y / kFlareTop);
    const float w = 1.0f - t * t * (3.0f - 2.0f * t);
    const float f = dot(g, d) - kFlareSink * gl * dl;
    const float2 df = g - kFlareSink * gl * (dl > 1e-4f ? d / dl : float2(0.0f, 0.0f));
    // dw/dy in world metres: the smoothstep's slope over the model's height,
    // through the scale (a lean of three degrees is ignored).
    const float dw = p_rest.y > 0.0f ? -6.0f * t * (1.0f - t) / (kFlareTop * max(inst.scale, 0.05f)) : 0.0f;
    return float4(w * f, w * df.x, dw * f, w * df.y);
}
// The normal through the bend y' = y + b(x, y, z): n' = J^-T n, which for a
// lift along y alone is n - grad b * n.y / (1 + db/dy).
float3 flare_normal(float3 n, float4 bend) {
    if (bend.x == 0.0f && bend.y == 0.0f && bend.w == 0.0f) return n;
    const float3 gb = bend.yzw;
    return normalize(n - gb * (n.y / max(1.0f + gb.y, 0.1f)));
}

// `lit`: the camera's pass, which reads the canopy map; the shadow passes
// bind other constants where the map's would be and need no sky.
MeshOut mesh_vertex(uint vid, uint iid, bool lit) {
    const uint packed = g_visible[g_list_offset + iid];
    const TreeInstance inst = g_instances[packed & 0xFFFFFu];
    const TreeVertex v = g_verts[vid];
    const ModelInfo mi = g_models[inst.model];
    const SpeciesLook lk = g_looks[mi.species];

    // Which parts of the mesh this instance draws. Whole cards and caps are
    // dropped here, by collapsing every vertex to one point; the bark split
    // at the cut is per pixel, below.
    const bool cap_up = v.kind > 2.5f && v.kind < 3.5f;
    const bool cap_dn = v.kind > 3.5f;
    const bool foliage = v.kind > 0.5f && v.kind < 2.5f;
    const uint kind = tree_kind(inst);
    if (kind == 0u && (cap_up || cap_dn)) return degenerate();
    if (kind == 1u && cap_up) return degenerate();
    if (kind == 2u && (cap_dn || foliage)) return degenerate();

    float3 p = v.pos;
    // A piece draws the band [band.x, band.y] of the trunk, cut per pixel
    // below, and closes each end with the cut's own disc, moved to that
    // height, scaled to the trunk's radius there and set on the axis, which
    // wanders as it rises. It is wood, so it carries no leaves; debris is
    // the other way round -- branches and foliage, and no discs.
    if (kind == 3u && foliage) return degenerate();
    if (kind == 4u && (cap_up || cap_dn)) return degenerate();
    if (kind == 3u) {
        if (cap_dn) {
            if (inst.cap.x <= 0.0f) return degenerate();
            p = float3(inst.axis_lo.x + p.x * inst.cap.x, inst.band.x,
                       inst.axis_lo.y + p.z * inst.cap.x);
        } else if (cap_up) {
            if (inst.cap.y <= 0.0f) return degenerate();
            p = float3(inst.axis_hi.x + p.x * inst.cap.y, inst.band.y,
                       inst.axis_hi.y + p.z * inst.cap.y);
        }
    }
    const float3 p_rest = p;
    p += tree_vertex_offset(p_rest, v, inst, mi, lk, kind, foliage, time, wind_v, wind_drift);

    const float4 bend = flare_bend(inst, kind, p_rest);
    const float3 world = inst.pos + qrot(inst.rot, p * inst.scale) + float3(0.0f, bend.x, 0.0f);
    MeshOut o;
    o.clip = mul(float4(world, 1.0f), view_proj);
    o.world = world;
    o.nrm = flare_normal(qrot(inst.rot, v.nrm), bend);
    o.uv = v.uv;
    o.ao = v.ao;
    o.kind = v.kind + (v.kind > 1.5f && v.kind < 2.5f ? 0.25f * lk.needle : 0.0f);
    o.seed = v.seed;
    o.local_y = kind >= 3u ? p.y : v.pos.y;
    o.packed = packed;
    o.mode = inst.mode;
    o.band = inst.band;
    o.bark = lk.bark;
    o.leaf = lk.leaf;
    o.tint = hash11(float(inst.id) * 0.013f);
    o.scale = inst.scale;
    o.narrow = lk.leaf_kind;
    o.bscan = float4(lk.bark_tint, lk.bark_layer);
    o.bscan_tile = float3(lk.bark_inv_tile, lk.bark_depth, photo_leaves > 0.5f && leaf_mask_on > 0.5f ? lk.card : -1.0f);
    o.gi = float4(0.0f, 0.0f, 0.0f, 1.0f);
    o.mv_now = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.mv_prev = float4(0.0f, 0.0f, 0.0f, 0.0f);
    // The prepass runs THIS shader too, so its depths are the colour pass's
    // bit for bit (the colour pass tests EQUAL); a uniform branch skips the
    // GI it does not need without touching the position's code.
    if (lit && depth_only < 0.5f) {
        // Where this vertex was last frame: last frame's sway on last
        // frame's transform (a felled thing moves; a standing tree's is its own).
        if (motion_on()) {
            const float3 pp = p_rest + tree_vertex_offset(p_rest, v, inst, mi, lk, kind, foliage, prev_time,
                                                          prev_wind_v, prev_wind_drift);
            const float3 was = inst.prev_pos + qrot(inst.prev_rot, pp * inst.scale) + float3(0.0f, bend.x, 0.0f);
            o.mv_now = motion_clip_now(world - cam_pos);
            o.mv_prev = motion_clip_prev(was - cam_pos);
        }
        o.gi.rgb = gi_diffuse(world, normalize(o.nrm), normalize(cam_pos - world));
        o.gi.rgb *= gi_fill(1.3f);
        o.gi.a = g_gi_all;
    }
    return o;
}

MeshOut vs_mesh(uint vid : SV_VertexID, uint iid : SV_InstanceID) { return mesh_vertex(vid, iid, true); }
MeshOut vs_mesh_shadow(uint vid : SV_VertexID, uint iid : SV_InstanceID) { return mesh_vertex(vid, iid, false); }

// A leaf card's coverage at this pixel; the caller cuts it at 0.5. Sharp
// leaves while the card can show them; solid clusters as it shrinks past
// that (leaf.hlsli leaf_cluster), on the switch the old dither used. A fixed
// 0.5 test throughout: no screen-door, nothing for TAA to lose in motion.
//
// The hand-over starts at a tenth of the way in. It used to start at zero,
// and `blur` is never zero: at 4K a card 10 m away has k ~0.02, so nearly
// every leaf fragment paid for BOTH patterns -- two leaf layers and the
// clusters' eight hashes -- to blend in 2% of the second. With a dead band
// the near cards evaluate the sharp leaves alone; the coverage test was 70%
// of the prepass (4.65 ms of a 4K forest frame, 1.4 ms with a trivial test).
// THE LEAF COVERAGE FROM THE MASK: the same as leaf_coverage / leaf_cluster
// below -- the same rim, the same hand-over to the clusters, the same cuts --
// with the patterns read instead of computed. Explicit gradients, taken by
// the caller where `blur` is.
float mask_coverage(MeshOut i, float blur, float k, float2 dx, float2 dy) {
    const float rim = 1.0f - saturate((length(i.uv - 0.5f) - 0.40f) / 0.1f);
    const float4 m = g_leaf_mask.SampleGrad(g_linear, float3(i.uv, leaf_mask_layer(i.kind, i.narrow, i.seed, i.bscan_tile.z)), dx, dy);
    if (i.narrow > 0.5f) return rim * m.r;
    // A spray's needles fill in towards its own silhouette as it shrinks;
    // the broad leaves towards their pattern's average fill.
    const float avg = i.kind < 1.5f ? 0.55f : m.g;
    float a = k < 1.0f ? rim * lerp(m.r, avg, saturate(blur * 5.0f - 0.25f)) : 0.0f;
    if (k > 0.0f) {
        const float cut = i.kind < 1.5f ? 0.485f : 0.5f;
        a = lerp(a, rim * saturate(0.5f + (m.g - cut) * 8.0f), k);
    }
    return a;
}

float card_coverage(MeshOut i) {
    const float blur = length(fwidth(i.uv));
    const float2 dx = ddx(i.uv), dy = ddy(i.uv);
    const float k = saturate((blur * 6.0f - 0.1f) / 0.9f);
    // Every pattern below is scaled by the card's round rim, so where the
    // rim is under the 0.5 cut nothing can pass: the corners and the rim's
    // fade, 36% of a card, skip the leaves entirely. Exact, not a look change.
    if (length(i.uv - 0.5f) > 0.45f) return 0.0f;
    if (leaf_mask_on > 0.5f) return mask_coverage(i, blur, k, dx, dy);
    if (i.narrow > 0.5f) {
        // A willow's strands keep their own fine leaves at every distance,
        // cut at 0.5: the pattern is fixed to the card, so it moves with the
        // strand and TAA averages the leaves into a soft curtain. Solid
        // clusters -- blobs, then strips -- read as fat tongues and then as
        // blocks.
        const float rim = 1.0f - saturate((length(i.uv - 0.5f) - 0.40f) / 0.1f);
        return rim * leaf_coverage_sharp(i.uv, i.kind, i.seed, blur, i.narrow);
    }
    float a = k < 1.0f ? leaf_coverage(i.uv, i.kind, i.seed, blur, i.narrow) : 0.0f;
    if (k > 0.0f) a = lerp(a, leaf_cluster(i.uv, i.kind, i.seed, i.narrow), k);
    return a;
}

// Whether a fragment is part of the tree at all: its level's dither (the
// cross-fades and the far fade), the cut of a log or a stump, and a leaf
// card's coverage. The depth prepass asks this and nothing else; the colour
// pass after it does not ask again -- depth EQUAL already says.
// A piece: the band of the trunk it is, and the fade as it goes. Everything
// outside the band belongs to another piece or to nothing. The fade is its
// own dither -- a second pattern, offset from the level's -- so a clump of
// crown thins away where it lies instead of vanishing in one frame.
bool piece_kept(MeshOut i, float frame) {
    if (i.local_y < i.band.x - 0.01f || i.local_y > i.band.y + 0.01f) return false;
    const float cut = float((i.mode >> 8) & 0xFFu) / 255.0f;
    if (cut > 0.0f && dither(i.clip.xy + 3.1415927f * frame + 31.0f) < cut) return false;
    return true;
}

bool mesh_kept(MeshOut i) {
    const float frame = fmod(l_shadow_frame.x, 64.0f);
    if (!keep_pixel(i.clip.xy, i.packed, frame)) return false;
    const uint kind = i.mode & 0xFu;
    // The cut: a log keeps the trunk above it, a stump below it.
    if (kind == 1u && i.kind < 0.5f && i.local_y - cut_height + 0.002f < 0.0f) return false;
    if (kind == 2u && i.kind < 0.5f && cut_height + 0.002f - i.local_y < 0.0f) return false;
    if (kind >= 3u && !piece_kept(i, frame)) return false;
    if (i.kind > 0.5f && i.kind < 2.5f && card_coverage(i) < 0.5f) return false;
    return true;
}

// `test`: whether this pass decides coverage itself (no prepass, or the
// counting variant) or a depth prepass has (EQUAL, ps_mesh_eq).
// The counting variant (`od`) does not discard where the shipping one does:
// it marks the fragment dead, runs on, and counts and discards at the end.
// FXC refuses a UAV atomic anywhere ahead of a gradient operation, and a
// fragment that died early still has to be counted as rasterised.
SceneOut mesh_pixel(MeshOut i, bool front, bool od, bool test) {
    bool dead = false;
    if (test && !mesh_kept(i)) {
        if (!od) discard;
        dead = true;
    }

    float3 n = normalize(i.nrm);
    float3 albedo;
    bool foliage = false;
    float ao = i.ao;
    // Taken before any branch: derivatives in non-uniform flow are undefined.
    const float3 wdx = ddx(i.world), wdy = ddy(i.world);
    const float2 udx = ddx(i.uv), udy = ddy(i.uv);
    float bark_psh = 1.0f;   // the bark scan's parallax self-shadow
    float thin = 1.0f;       // a photographed leaf's veins pass less light
    float3 ng = n;           // the geometric normal: the shadow lookup's offset
    if (i.kind < 0.5f) {
        if (!front) n = -n;
        ng = n;
        if (i.bscan.w >= 0.0f) {
            float bao;
            albedo = bark_scan(n, i.world, i.uv * i.scale, i.bscan.w, i.bscan_tile.x, i.bscan.rgb,
                               i.bscan_tile.y, n, bao, bark_psh);
            ao *= bao;
        } else {
            albedo = bark_albedo(i.bark, i.uv * i.scale, length(fwidth(i.uv)));
        }
    } else if (i.kind < 2.5f) {
        foliage = true;
        const float var = 0.82f + 0.36f * frac(i.seed * 7.31f) ;
        albedo = i.leaf * var * (0.9f + 0.2f * i.tint);
        const float card = i.bscan_tile.z;
        if (card >= 0.0f) {
            // The scan's own colour round the species' authored one, its
            // veins against the light.
            const float4 c = g_leaf_colour.SampleGrad(g_linear, float3(i.uv, leaf_mask_layer(i.kind, i.narrow, i.seed, card) - float(kPhotoFirst)), udx, udy) * 2.0f;
            albedo *= c.rgb;
            thin = c.a;
        }
        if (((i.kind > 1.5f && leaf_mask_on > 0.5f) || card >= 0.0f) && needle_normals > 0.0f) {
            // A NEEDLE IS ROUND: the baked tilt across each needle, in the
            // card's own frame (its uv's world directions, from the
            // derivatives), on top of the crown-shaped normal the vertex
            // carries -- so a spray shades as needles catching the light
            // rather than as one flat cut-out. Faded out as the needles go
            // sub-pixel, where the crown's normal is the whole answer.
            const float4 m = g_leaf_mask.SampleGrad(g_linear, float3(i.uv, leaf_mask_layer(i.kind, i.narrow, i.seed, card)), udx, udy);
            const float det = udx.x * udy.y - udx.y * udy.x;
            if (abs(det) > 1e-12f) {
                const float3 T = (wdx * udy.y - wdy * udx.y) / det;
                const float3 B = (wdy * udx.x - wdx * udy.x) / det;
                const float near = 1.0f - saturate((length(fwidth(i.uv)) * 6.0f - 0.1f) / 0.9f);
                const float2 tilt = (m.ba * 2.0f - 1.0f) * (needle_normals * near);
                n = normalize(n + normalize(T) * tilt.x + normalize(B) * tilt.y);
                // The spray's inside is in its own shade: needles over needles.
                if (card < 0.0f) ao *= lerp(1.0f, 0.75f + 0.25f * saturate(1.5f - m.g), near);
            }
        }
        // Sunlit cards a touch yellower, shaded ones bluer: the cheapest
        // depth cue a crown has.
        albedo = lerp(albedo * float3(0.85f, 0.95f, 1.1f), albedo * float3(1.08f, 1.04f, 0.85f), ao);
    } else {
        // End grain: growth rings, darker heartwood, a bark rim.
        const float r = i.uv.x / max(i.seed, 0.01f);
        const float rings = 0.5f + 0.5f * sin(r * 60.0f + vnoise(i.world.xz * 6.0f) * 3.0f);
        albedo = lerp(float3(0.66f, 0.52f, 0.34f), float3(0.48f, 0.34f, 0.20f), r * 0.6f) * (0.9f + 0.1f * rings);
        if (r > 0.9f) albedo = i.bark;
        ao = 1.0f;
    }
    if (od) {
        if (dead) {
            od_count(i.clip.xy, 0u, 1u);
            discard;
        }
        od_count(i.clip.xy, 0u, 0x10001u);
        if (foliage) od_count(i.clip.xy, 1u, 1u);
    }
    if (debug > 0.5f && debug < 1.5f) {
        // 1: which level drew it -- LOD 0 red, LOD 1 green (packed bit 29).
        return scene_flat(((i.packed >> 29) & 1u) != 0u ? float3(0.2f, 0.8f, 0.2f) : float3(0.9f, 0.2f, 0.2f));
    }
    g_gi_vertex = i.gi;
    SceneOut so = shade(albedo, n, ao, i.world, foliage, shadow_factor(i.world, ng) * bark_psh, i.clip, thin);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}

SceneOut ps_mesh(MeshOut i, bool front : SV_IsFrontFace) { return mesh_pixel(i, front, false, true); }
SceneOut ps_mesh_od(MeshOut i, bool front : SV_IsFrontFace) { return mesh_pixel(i, front, true, true); }

// The depth prepass (TreeRenderer::record_prepass): coverage only, no
// colour. It costs what the coverage test costs, once per rasterised
// fragment that early depth lets through; the colour pass then shades each
// visible pixel ONCE. Without it every fragment that survived coverage was
// fully shaded -- shadows, GI, local lights -- and most were then painted
// over by a nearer card: 15 survivors per covered pixel in a dense wood.
void ps_mesh_depth(MeshOut i) {
    if (!mesh_kept(i)) discard;
}

// The colour pass over the prepass's depth: EQUAL, no writes, no discard,
// so depth is tested BEFORE the shader runs.
[earlydepthstencil]
SceneOut ps_mesh_eq(MeshOut i, bool front : SV_IsFrontFace) { return mesh_pixel(i, front, false, false); }

// What the coarse shadow casters let through, matched to the real leaves'
// shadow on a woodland floor (cascade 0 drawn with each cascade's path in
// turn, BIOMES_TREE_SHADOW_PATH=1|2): mean floor luma 81.3 real, 79.5 cards,
// 82.2 impostors. Before: 100 (cards, every card keeping the same texels)
// and 54 (impostors, solid).
static const float kCardShadowCover = 0.25f;
static const float kImpostorShadowOpacity = 0.78f;

// A caster's texel, counted from the point the map's grid is pinned to and not
// from the map's corner. The map moves by whole texels as the camera walks and
// the sun turns, and a dither keyed on its own texel rolled every card's and
// every impostor's coverage afresh each time: under the 12 cm texels of the
// second cascade, the shade of a whole wood changed many times a second at a
// walk.
float2 shadow_px(float2 px) { return px + float2(od_size); }

// The mesh as a shadow caster: the same cut, the same leaf coverage, no
// colour. Without the leaf test every card would cast a solid square.
void ps_mesh_shadow(MeshOut i) {
    if (!keep_pixel(shadow_px(i.clip.xy), i.packed, 0.0f)) discard;
    const uint kind = i.mode & 0xFu;
    if (kind == 1u && i.kind < 0.5f) clip(i.local_y - cut_height + 0.002f);
    if (kind == 2u && i.kind < 0.5f) clip(cut_height + 0.002f - i.local_y);
    if (kind >= 3u && !piece_kept(i, 0.0f)) discard;
    if (i.kind > 0.5f && i.kind < 2.5f) {
        // LOD 1 in the first cascade too: a tree past LOD 0's 45 m casts
        // into the first cascade's box (which is fitted round its 28 m slice
        // and stretched towards the sun) but its shadow mostly lands beyond
        // that slice. Real leaves there were 1.16 ms of a dense wood's frame.
        if (shadow_pass > 1.5f || ((i.packed >> 29) & 1u) != 0u) {
            // Past the first cascade a texel is 10 cm or more: a leaf is
            // sub-texel, so test the card's round outline at its average
            // coverage instead of evaluating every leaf. The dither is
            // offset PER CARD: keyed on the texel alone, every card in a
            // crown kept the same texels, so a crown could never block more
            // than one card's coverage and the second cascade's tree
            // shadows were the faintest of the four.
            const float rim = 1.0f - saturate((length(i.uv - 0.5f) - 0.40f) / 0.1f);
            // By the TREE, never its place in the list: that moves whenever a
            // tile lands, and every shadow in the wood was rolled afresh.
            const float card = frac(hash11(i.seed * 977.0f) + i.tint);
            if (rim * kCardShadowCover < frac(dither(shadow_px(i.clip.xy)) + card)) discard;
            return;
        }
        const float blur = length(fwidth(i.uv));
        const float2 dx = ddx(i.uv), dy = ddy(i.uv);
        const float thr = lerp(0.5f, dither(shadow_px(i.clip.xy)), saturate(blur * 6.0f));
        // The coverage is at most the rim: under the threshold, no leaf
        // can pass, so skip them (card_coverage says why).
        if (1.0f - saturate((length(i.uv - 0.5f) - 0.40f) / 0.1f) < thr) discard;
        // The near leaves alone (k 0), from the mask or computed. An `if`:
        // HLSL's ?: evaluates both sides, which would pay for the pattern
        // the mask is here to replace.
        float a;
        if (leaf_mask_on > 0.5f) a = mask_coverage(i, blur, 0.0f, dx, dy);
        else a = leaf_coverage(i.uv, i.kind, i.seed, blur, i.narrow);
        if (a < thr) discard;
    }
}

// --- octahedral impostors -----------------------------------------------------
//
// Each model is baked from frames x frames directions over the upper
// hemisphere, laid out by the hemi-octahedral map: a direction's x and z,
// divided by |x| + |y| + |z|, rotated 45 degrees, fill the square. A pixel
// finds the four frames nearest its view direction and blends them, each
// sampled where the pixel's ray crosses that frame's plane -- which is what
// keeps a tree solid as the view swings between frames.

float2 hemi_oct_encode(float3 d) {
    d.y = max(d.y, 0.0f);
    const float s = abs(d.x) + abs(d.y) + abs(d.z);
    const float2 p = float2(d.x, d.z) / s;
    return float2(p.x + p.y, p.x - p.y) * 0.5f + 0.5f;
}

float3 hemi_oct_decode(float2 uv) {
    const float2 e = uv * 2.0f - 1.0f;
    const float x = 0.5f * (e.x + e.y), z = 0.5f * (e.x - e.y);
    return normalize(float3(x, 1.0f - abs(x) - abs(z), z));
}

// The bake's basis for a view direction, used identically on both sides.
void frame_basis(float3 dir, out float3 right, out float3 up) {
    const float3 w = abs(dir.y) > 0.999f ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    right = normalize(cross(w, dir));
    up = cross(dir, right);
}

struct ImpOut {
    float4 clip   : SV_Position;
    float3 world  : TEXCOORD0;
    nointerpolation float3 centre : TEXCOORD1;
    nointerpolation float  bound  : TEXCOORD2;
    nointerpolation float  slice  : TEXCOORD3;
    nointerpolation float2 yaw    : TEXCOORD4;   // cos, sin
    nointerpolation uint   packed : TEXCOORD5;
    nointerpolation float  tint   : TEXCOORD6;
    float4 gi     : TEXCOORD7;   // gi_diffuse per corner (lighting.hlsli)
    float4 mv_now  : TEXCOORD8;   // motion vectors (motion.hlsli)
    float4 mv_prev : TEXCOORD9;
};

ImpOut impostor_vertex(uint vid, uint iid, bool lit) {
    const uint packed = g_visible[g_list_offset + iid];
    const TreeInstance inst = g_instances[packed & 0xFFFFFu];
    const ModelInfo mi = g_models[inst.model];
    const uint corner = vid & 3u;   // quad_base is a multiple of 4
    const float2 c = float2((corner == 1u || corner == 2u) ? 1.0f : -1.0f,
                            (corner >= 2u) ? 1.0f : -1.0f);
    const float r = mi.bound * inst.scale;
    // An impostor leans as its tree would (tree_sway.h): the card moves
    // rigidly by the offset at about two thirds of the height, where the
    // crown's mass is (h^2 = 0.45). Past 170 m the trunk's base moving with it
    // is a few centimetres a pixel would not show; a gale's lean is not.
    float u_imp;
    const float3 lean = ts_crown_offset(mi.top, inst.id, inst.pos.x, inst.pos.z, time,
                                        wind_v.x, wind_v.y, wind_v.z, wind_v.w, wind_drift.x, wind_drift.y,
                                        wind, g_looks[mi.species].bend, u_imp);
    const float3 centre = inst.pos + float3(0.0f, (mi.top * 0.5f) * inst.scale, 0.0f) +
                          float3(lean.x, 0.0f, lean.z) * 0.45f;
    const float3 world = centre + (cam_right * c.x + cam_up * c.y) * r;
    ImpOut o;
    o.clip = mul(float4(world, 1.0f), view_proj);
    o.world = world;
    o.centre = centre;
    o.bound = r;
    o.slice = mi.slice;
    // Yaw from the quaternion; the lean is a few degrees and the impostor
    // ignores it.
    const float yaw = 2.0f * atan2(inst.rot.y, inst.rot.w);
    o.yaw = float2(cos(yaw), sin(yaw));
    o.packed = packed;
    o.tint = hash11(float(inst.id) * 0.013f);
    o.gi = float4(0.0f, 0.0f, 0.0f, 1.0f);
    o.mv_now = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.mv_prev = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (lit) {
        // Last frame the card leaned by last frame's wind; nothing else of
        // an impostor moves (a felled tree is never one).
        if (motion_on()) {
            float u_prev;
            const float3 lean_prev = ts_crown_offset(mi.top, inst.id, inst.pos.x, inst.pos.z, prev_time,
                                                     prev_wind_v.x, prev_wind_v.y, prev_wind_v.z, prev_wind_v.w,
                                                     prev_wind_drift.x, prev_wind_drift.y,
                                                     wind, g_looks[mi.species].bend, u_prev);
            const float3 was = world + float3(lean_prev.x - lean.x, 0.0f, lean_prev.z - lean.z) * 0.45f;
            o.mv_now = motion_clip_now(world - cam_pos);
            o.mv_prev = motion_clip_prev(was - cam_pos);
        }
        o.gi.rgb = gi_diffuse(o.world, float3(0.0f, 1.0f, 0.0f), normalize(cam_pos - o.world));
        o.gi.rgb *= gi_fill(1.3f);
        o.gi.a = g_gi_all;
    }
    return o;
}

ImpOut vs_impostor(uint vid : SV_VertexID, uint iid : SV_InstanceID) { return impostor_vertex(vid, iid, true); }
ImpOut vs_impostor_shadow(uint vid : SV_VertexID, uint iid : SV_InstanceID) { return impostor_vertex(vid, iid, false); }

// World -> the model's own frame (undo the yaw) and back.
float3 to_local(float3 v, float2 cs) { return float3(cs.x * v.x - cs.y * v.z, v.y, cs.y * v.x + cs.x * v.z); }
float3 to_world(float3 v, float2 cs) { return float3(cs.x * v.x + cs.y * v.z, v.y, -cs.y * v.x + cs.x * v.z); }

// The four nearest baked views, sampled where a ray along `rd` through this
// pixel's point on the card crosses each view's plane. The ray starts at the
// pixel's own world point, which works for the camera's perspective ray and
// for the sun's parallel one alike.
bool impostor_fetch(ImpOut i, float3 rd, out float4 acc_a, out float4 acc_n) {
    const float3 vloc = to_local(-rd, i.yaw);
    const float n = float(frames);
    const float2 g = hemi_oct_encode(vloc) * n - 0.5f;
    const float2 g0 = floor(g);
    const float2 f = g - g0;

    acc_a = 0.0f; acc_n = 0.0f;
    float wsum = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 o = float2(k & 1, k >> 1);
        const float2 fr = clamp(g0 + o, 0.0f, n - 1.0f);
        const float w = (o.x > 0.5f ? f.x : 1.0f - f.x) * (o.y > 0.5f ? f.y : 1.0f - f.y);
        const float3 dl = hemi_oct_decode((fr + 0.5f) / n);
        float3 rl, ul;
        frame_basis(dl, rl, ul);
        // Where this pixel's ray crosses the frame's plane through the centre.
        const float3 dw = to_world(dl, i.yaw);
        const float den = dot(rd, dw);
        if (abs(den) < 1e-4f) continue;
        const float t = dot(i.centre - i.world, dw) / den;
        const float3 hit = i.world + rd * t - i.centre;
        const float3 hl = to_local(hit, i.yaw);
        const float2 q = float2(dot(hl, rl), dot(hl, ul)) / i.bound;
        if (any(abs(q) > 1.0f)) continue;
        const float2 auv = (fr + float2(q.x * 0.5f + 0.5f, 0.5f - q.y * 0.5f)) / n;
        acc_a += w * g_imp_albedo.Sample(g_linear, float3(auv, i.slice));
        acc_n += w * g_imp_normal.Sample(g_linear, float3(auv, i.slice));
        wsum += w;
    }
    if (wsum <= 0.0f) return false;
    // A fixed threshold. A dithered one kept the averaged fraction of pixels
    // and drew every distant crown as speckle; the bake makes cards nearly
    // solid instead, so the averaged alpha of a crown stays above this.
    return acc_a.a / wsum >= 0.45f;
}

SceneOut impostor_pixel(ImpOut i, bool od) {
    bool dead = false;
    if (!keep_pixel(i.clip.xy, i.packed, fmod(l_shadow_frame.x, 64.0f))) {
        if (!od) discard;
        dead = true;
    }
    float4 acc_a, acc_n;
    if (!impostor_fetch(i, normalize(i.world - cam_pos), acc_a, acc_n)) {
        if (!od) discard;
        dead = true;
    }
    if (od) {
        if (dead) {
            od_count(i.clip.xy, 0u, 1u);
            discard;
        }
        od_count(i.clip.xy, 0u, 0x10001u);
        od_count(i.clip.xy, 1u, 0x10000u);
    }
    const float3 albedo = (acc_a.rgb / max(acc_a.a, 1e-4f)) * (0.9f + 0.2f * i.tint);
    const float3 nl = normalize(acc_n.rgb / max(acc_n.a, 1e-4f) * 2.0f - 1.0f);
    const float3 nw = to_world(nl, i.yaw);
    if (debug > 0.5f && debug < 1.5f) return scene_flat(float3(0.2f, 0.3f, 0.95f));
    // The card runs through the middle of the crown, so a shadow lookup on it
    // would find the tree's own front half and darken every distant tree.
    // Look from just outside its bound on the sun's side instead: hills and
    // other trees still shade it, its own crown does not.
    const float sh = shadow_factor(i.world + kSunDir * i.bound, kSunDir);
    g_gi_vertex = i.gi;
    SceneOut so = shade(albedo, nw, 1.0f, i.world, true, sh, i.clip);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}

SceneOut ps_impostor(ImpOut i) { return impostor_pixel(i, false); }
SceneOut ps_impostor_od(ImpOut i) { return impostor_pixel(i, true); }

// An impostor casting: its card already faces the sun (the shadow pass hands
// the light's basis in as the camera's), and it is sampled along the sun.
void ps_impostor_shadow(ImpOut i) {
    // One view, alpha only. A shadow needs neither the normal nor the blend
    // between views, and the far cascade holds thousands of impostors
    // overlapping under a high sun: four blended views of albedo and normal
    // each was most of the shadow pass's cost.
    // The trees' own constant, not the frame light's: in a shadow pass the
    // shadow-constant slot is bound to this pass's buffer, not the frame's.
    const float3 rd = -normalize(sun_dir);
    const float n = float(frames);
    const float2 fr = clamp(floor(hemi_oct_encode(to_local(-rd, i.yaw)) * n), 0.0f, n - 1.0f);
    const float3 dl = hemi_oct_decode((fr + 0.5f) / n);
    float3 rl, ul;
    frame_basis(dl, rl, ul);
    const float3 dw = to_world(dl, i.yaw);
    const float t = dot(i.centre - i.world, dw) / dot(rd, dw);
    const float3 hl = to_local(i.world + rd * t - i.centre, i.yaw);
    const float2 q = float2(dot(hl, rl), dot(hl, ul)) / i.bound;
    if (any(abs(q) > 1.0f)) discard;
    const float2 auv = (fr + float2(q.x * 0.5f + 0.5f, 0.5f - q.y * 0.5f)) / n;
    const float a = g_imp_albedo.SampleLevel(g_linear, float3(auv, i.slice), 1.0f).a;
    if (a < 0.45f) discard;
    // A crown lets light through: a solid silhouette drew the far cascades'
    // tree shadows darker than the real leaves'. Opacity per tree, dithered
    // with an offset per tree so overlapping crowns stack.
    const float tree = i.tint;   // the tree's own hash, not its place in the list
    if (kImpostorShadowOpacity < frac(dither(shadow_px(i.clip.xy)) + tree)) discard;
}

// --- the bake ---------------------------------------------------------------
//
// One model from one direction, orthographic, into one frame of the atlas.
// Albedo is stored with the baked occlusion multiplied in and premultiplied
// by coverage, so the mip chain can be a plain average; the normal is in the
// model's own frame, premultiplied the same way.

struct BakeOut {
    float4 clip  : SV_Position;
    float3 nrm   : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    float  ao    : TEXCOORD2;
    nointerpolation float kind : TEXCOORD3;
    nointerpolation float seed : TEXCOORD4;
    nointerpolation float3 bark : TEXCOORD5;
    nointerpolation float3 leaf : TEXCOORD6;
    nointerpolation float narrow : TEXCOORD7;
};

BakeOut vs_bake(uint vid : SV_VertexID) {
    const TreeVertex v = g_verts[vid];
    const ModelInfo mi = g_models[instance_count];   // the model being baked
    const SpeciesLook lk = g_looks[mi.species];
    BakeOut o = (BakeOut)0;
    if (v.kind > 2.5f) { o.clip = float4(0, 0, 0, 1); return o; }
    const float3 rel = v.pos - float3(0.0f, bake_centre_y, 0.0f);
    const float x = dot(rel, bake_right) / bake_r;
    const float y = dot(rel, bake_up) / bake_r;
    const float z = 0.5f - 0.5f * dot(rel, bake_dir) / bake_r;
    o.clip = float4(x, y, z, 1.0f);
    o.nrm = v.nrm;
    o.uv = v.uv;
    o.ao = v.ao;
    o.kind = v.kind + (v.kind > 1.5f && v.kind < 2.5f ? 0.25f * lk.needle : 0.0f);
    o.seed = v.seed;
    o.bark = lk.bark;
    o.leaf = lk.leaf;
    o.narrow = lk.leaf_kind;
    return o;
}

struct BakeTargets {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
};

BakeTargets ps_bake(BakeOut i, bool front : SV_IsFrontFace) {
    float3 n = normalize(i.nrm);
    float3 albedo;
    float ao = i.ao;
    if (i.kind < 0.5f) {
        if (!front) n = -n;
        albedo = bark_albedo(i.bark, i.uv, 1.0f);
    } else {
        // The bake is coarse (a frame is a few tens of pixels across a tree),
        // so leaf coverage is judged soft and thresholded low: a crown should
        // stay as dense as the mesh reads from the same distance.
        // Near-solid cards: at a few tens of pixels per tree the leaf pattern
        // is sub-pixel, and its gaps averaged through the mips into speckle.
        // A needle card by its spray's silhouette, as the far mesh draws it.
        const float a = i.kind > 1.5f ? leaf_cluster(i.uv, i.kind, i.seed, i.narrow)
                                      : leaf_coverage(i.uv, i.kind, i.seed, 0.6f, i.narrow);
        if (a < 0.08f) discard;
        albedo = i.leaf * (0.82f + 0.36f * frac(i.seed * 7.31f));
        albedo = lerp(albedo * float3(0.85f, 0.95f, 1.1f), albedo * float3(1.08f, 1.04f, 0.85f), ao);
    }
    BakeTargets t;
    t.albedo = float4(albedo * (0.45f + 0.55f * ao), 1.0f);
    t.normal = float4(n * 0.5f + 0.5f, 1.0f);
    return t;
}
