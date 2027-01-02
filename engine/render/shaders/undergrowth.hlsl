// ---------------------------------------------------------------------------
// The undergrowth (engine/foliage/undergrowth.h): bushes, ferns, flowers,
// reeds, on cards baked from leaf scans (tools/textures/build_foliage.py).
//
// LIGHT GOES THROUGH A PLANT, at two scales, and that is most of what this
// file is.
//
//   ONE LEAF. Lit on the face the sun is on; on the other, the light that came
//   through it, in the leaf's own transmitted colour (yellower and more
//   saturated than what it reflects: green light survives the trip and blue
//   does not) and scaled by the card's THINNESS, so a leaf held against the
//   sun shows its veins. With it a forward lobe: a thin leaf scatters most of
//   what it passes onwards, so the glow is strongest looking up the light.
//
//   THE CROWN. A bush is a cloud of leaves. The chord from a leaf to the
//   outside of its bush along the light is worked out in closed form (the
//   crown is an ellipsoid), and light that has bounced leaf to leaf reaches
//   it as exp(-k chord) with k well under what stops the direct beam. So the
//   sunward side is bright, the inside falls away softly instead of going to
//   the shadow map's flat black, and the light in there is GREENER, having
//   been through several leaves.
//
// The direct beam's own visibility is the cascades', which these plants are
// drawn into: leaf on leaf, sharp.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/leaf.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/wind.hlsli"

cbuffer PlantFrame : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;     float time;
    float4 wind_v;
    float4 prev_wind_v;
    float2 wind_drift;  float2 prev_drift;
    float  prev_time;   float trample_m;  float far_plane;  float debug;
    float4 look;        // scattering through a crown, light through a leaf, gloss
    float4 sea;         // its level, how high it runs (significant, m), its heading
};
cbuffer PlantDraw : register(b3) {
    row_major float4x4 cast_vp;   // a shadow pass's
    uint depth_only;
};

struct PlantInst {
    float3 pos;  float scale;
    float4 rot;
    float3 tint; float fade;
    float4 crown;      // middle over the foot, radius, half height, density
    float4 shake;      // the crown's displacement by a blow, now (xy) and last frame (zw)
};
StructuredBuffer<PlantInst> g_plants  : register(t0);
Texture2DArray<float4>      g_card_a  : register(t1);   // albedo (sRGB), coverage
Texture2DArray<float4>      g_card_b  : register(t2);   // normal xy, roughness, thinness
Texture2D<float4>           g_trample : register(t4);
SamplerState                g_card_s    : register(s0);
SamplerState                g_trample_s : register(s2);

// The weeds read what the waves focus on the floor they stand on; the wrapping
// sampler it wants is the trample map's.
#define g_scan_samp g_trample_s
#include "engine/render/shaders/caustics.hlsli"

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 mat : TEXCOORD1;   // layer, give in the wind (m), share of the sky, what it is
    float4 col : COLOR0;      // tint; phase
};

struct PlantOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    float2 uv    : TEXCOORD2;
    float  ao    : TEXCOORD3;
    nointerpolation float2 what : TEXCOORD4;   // layer, kind
    nointerpolation float3 tint : TEXCOORD5;
    nointerpolation float  fade : TEXCOORD6;
    nointerpolation float4 mid  : TEXCOORD7;   // the crown's middle in the world; density
    nointerpolation float2 size : TEXCOORD8;   // its radius, its half height
    float4 gi : TEXCOORD9;
    float4 mv_now  : TEXCOORD10;
    float4 mv_prev : TEXCOORD11;
};

float3 qrot(float4 q, float3 v) {
    const float3 t = 2.0f * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// The lean at a plant's foot, as foliage.hlsl's grass leans (wind_at_t), and a
// leaf's own flutter on top of it.
float2 lean_at(float2 p, float t, float4 wv, float2 wd) {
    const float2 v = wind_velocity(p, wv, wd, t);
    const float s2 = dot(v, v);
    const float sway = sin(t * 2.1f + dot(p, float2(0.7f, 0.4f))) * min(0.03f + 0.014f * wv.z, 0.22f);
    return wv.xy * (1.3f * s2 / (s2 + 45.0f) + sway) + float2(-wv.y, wv.x) * (0.5f * sway);
}

// THE WATER MOVES A WEED, not the wind: the swell's to and fro, dying with the
// depth as a 110 m swell's does and passing down the bed as a wave, so a meadow
// of it bows in turn; under that a slow idle sway and a steady lean with the
// current. A share of what the plant gives, `y` metres up it: the tip of a tall
// one follows its foot late.
float2 water_lean(float3 foot, float y, float tall, float t, float own) {
    const float2 d = sea.zw, c = float2(-d.y, d.x);
    const float deep = max(sea.x - foot.y - y, 0.0f);
    const float ph = 0.785f * t - 0.057f * dot(d, foot.xz) - 0.28f * y + 0.5f * own;
    const float amp = 0.95f * sea.y * exp(-0.057f * deep);        // metres, half the to and fro
    const float s = amp / (amp + 0.35f * tall + 0.10f) * 0.95f;
    const float idle = 0.16f * sin(0.47f * t - 0.09f * dot(c, foot.xz) - 0.35f * y + 5.0f * own);
    return d * (s * (sin(ph) + 0.25f * sin(2.0f * ph + 1.1f)) + 0.20f) + c * (idle + 0.20f * s * sin(1.27f * ph + 2.0f));
}

// Where a vertex stands with the wind, a boot and a blow on it. One function
// for this frame and the last.
float3 plant_at(PlantInst m, VSIn v, float2 lean, float2 push, float2 shake, float t, float gust) {
    const float3 rest = qrot(m.rot, v.pos * m.scale);
    const float give = v.mat.y * m.scale;
    if (v.mat.w > 3.5f) {
        const float own = frac(dot(m.pos.xz, float2(0.731f, 0.417f)));
        const float2 w = water_lean(m.pos, rest.y, 2.0f * m.crown.z, t, own) * give;
        float3 q = m.pos + rest;
        q.xz += w;
        q.y -= min(0.5f * dot(w, w) / max(rest.y, 0.10f), 0.5f * max(rest.y, 0.0f));
        // Each strap ripples along itself, slowly: it is in water.
        if (v.mat.w < 4.5f) q += v.nrm * (sin(1.9f * t + 40.0f * v.col.w - 5.0f * v.uv.y) * min(0.035f, 0.20f * give) * saturate(1.0f - v.uv.y));
        return q;
    }
    const float up = saturate(rest.y / max(m.crown.x + m.crown.z, 0.05f));
    float2 d = (lean + push) * give + shake * (up * up);
    float3 p = m.pos + rest;
    p.xz += d;
    p.y -= min(0.5f * dot(d, d) / max(rest.y, 0.15f), 0.6f * max(rest.y, 0.0f));   // it bends, it does not stretch
    if (v.mat.w < 0.5f || v.mat.w > 1.5f) {
        const float a = t * 7.0f + v.col.w * 40.0f + dot(v.pos, float3(9.0f, 5.0f, 7.0f));
        p += v.nrm * (sin(a) * min(0.010f, 0.0016f * gust) * saturate(give * 12.0f));
    }
    return p;
}

float2 push_at(PlantInst m) {
    if (trample_m <= 0.0f) return 0.0f;
    const float4 v = g_trample.SampleLevel(g_trample_s, m.pos.xz / trample_m, 0);
    // A bush springs back behind you; a flower stays down with the grass.
    return m.crown.w > 0.0f ? v.xy * 1.6f : v.zw * 2.2f;
}

PlantOut vs_plant(VSIn v, uint iid : SV_InstanceID) {
    const PlantInst m = g_plants[iid];
    PlantOut o;
    const float2 push = push_at(m);
    o.world = plant_at(m, v, lean_at(m.pos.xz, time, wind_v, wind_drift), push, m.shake.xy, time, wind_v.z);
    o.nrm = qrot(m.rot, v.nrm);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.uv = v.uv;
    o.ao = v.mat.z;
    o.what = float2(v.mat.x, v.mat.w);
    o.tint = v.col.rgb * (v.mat.w < 0.5f || v.mat.w > 3.5f ? m.tint : float3(1.0f, 1.0f, 1.0f));
    o.fade = m.fade;
    o.mid = float4(m.pos + float3(0.0f, m.crown.x, 0.0f), m.crown.w);
    o.size = m.crown.yz;
    o.gi = 0.0f;
    o.mv_now = 0.0f;
    o.mv_prev = 0.0f;
    if (depth_only == 0u) {
        o.gi.rgb = gi_diffuse(o.world, normalize(o.nrm), normalize(cam_pos - o.world));
        o.gi.rgb *= gi_fill(1.2f);
        o.gi.a = g_gi_all;
        if (motion_on()) {
            const float3 was = plant_at(m, v, lean_at(m.pos.xz, prev_time, prev_wind_v, prev_drift), push, m.shake.zw, prev_time, prev_wind_v.z);
            o.mv_now = motion_clip_now(o.world - cam_pos);
            o.mv_prev = motion_clip_prev(was - cam_pos);
        }
    }
    return o;
}

bool plant_kept(PlantOut i) {
    const float d = dither(i.clip.xy);
    if (i.fade > 0.0f ? d >= i.fade : d < 1.0f + i.fade) return false;
    if (i.what.x < -0.5f || abs(i.what.y - 1.0f) < 0.5f) return true;
    return g_card_a.Sample(g_card_s, float3(i.uv, i.what.x)).a >= 0.5f;
}
void ps_plant_depth(PlantOut i) { if (!plant_kept(i)) discard; }

// The light's visibility at a point, one tap: what shades the whole bush, as
// against what one of its leaves does to another.
float sun_tap(float3 p) {
    if (shadow_res < 0.0f) return 1.0f;
    const float d = length(p - shadow_cam);
    if (d >= shadow_split.z) return far_shadow(p);
    const uint c = d < shadow_split.x ? 0u : (d < shadow_split.y ? 1u : 2u);
    const float4 lp = mul(float4(p, 1.0f), light_vp[c]);
    const float2 uv = float2(lp.x * 0.5f + 0.5f, 0.5f - lp.y * 0.5f) * shadow_scale[c];
    return g_shadow.SampleCmpLevelZero(g_shadow_cmp, float3(uv, float(c)), lp.z - (0.05f + 0.1f * shadow_texel[c]) / shadow_depth_range[c]);
}

[earlydepthstencil]
SceneOut ps_plant(PlantOut i) {
    const float3 v = normalize(cam_pos - i.world);
    const int kind = int(i.what.y + 0.5f);
    float3 albedo = i.tint;
    float rough = 0.6f, thin = 0.35f;
    float2 tn = 0.0f;
    const float3 dpx = ddx(i.world), dpy = ddy(i.world);
    const float2 dux = ddx(i.uv), duy = ddy(i.uv);
    if (i.what.x > -0.5f) {
        albedo *= g_card_a.Sample(g_card_s, float3(i.uv, i.what.x)).rgb;
        const float4 b = g_card_b.Sample(g_card_s, float3(i.uv, i.what.x));
        tn = b.xy * 2.0f - 1.0f;
        rough = b.z;
        thin = b.w;
    }
    const bool weed = kind >= 4;
    if (kind == 5) { rough = 0.6f; thin = 0.1f; }
    if (kind == 4) {
        // A rib down the middle and fine veins beside it, paler worn tips with
        // a crust of white on the old ones, and a strap's puckered edge.
        const float u = i.uv.x * 2.0f - 1.0f, tip = 1.0f - i.uv.y;
        const float near = saturate(1.5f - length(fwidth(i.uv)) * 6.0f);
        const float rib = saturate(1.0f - abs(u) * 7.0f), veins = 0.5f + 0.5f * cos(u * 19.0f);
        albedo *= 1.0f + near * (0.30f * rib + 0.12f * veins - 0.10f);
        albedo *= lerp(0.70f, 1.12f, smoothstep(0.0f, 0.55f, tip));
        albedo = lerp(albedo, float3(0.34f, 0.33f, 0.25f), 0.45f * smoothstep(0.80f, 1.0f, tip));
        tn = near * float2(0.10f * sin(u * 19.0f), 0.30f * abs(u) * sin(i.uv.y * 62.0f + 9.0f * u));
        rough = 0.5f;
        thin = 0.62f;
    }
    // The face the eye is on, its card's detail over it, and the crown's own
    // direction, which carries the light over the bush as one thing.
    float3 face = normalize(cross(dpx, dpy));
    if (dot(face, v) < 0.0f) face = -face;
    const float3 crown_n = normalize(i.nrm);
    const float3 px = cross(dpy, face), py = cross(face, dpx);
    const float3 T = px * dux.x + py * duy.x, B = -(px * dux.y + py * duy.y);   // v runs down the card
    const float inv = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-20f));
    const float3 leaf_n = normalize(face + (T * tn.x + B * tn.y) * inv);
    const bool wood = kind == 1;
    const bool in_crown = i.mid.w > 0.0f;
    float3 n;
    if (wood) {
        n = normalize(crown_n + (T * tn.x + B * tn.y) * inv);
        if (dot(n, v) < 0.0f) n = normalize(n + v * (0.05f - dot(n, v)));
    } else {
        const float3 detail = (T * tn.x + B * tn.y) * inv;
        n = normalize(crown_n * (in_crown ? 1.0f : 0.7f) + leaf_n * 0.55f + detail * 0.5f);
    }

    const float wet = weed ? 0.0f : l_wet.x;
    albedo *= lerp(1.0f, wood ? 0.55f : 0.82f, wet);
    rough = lerp(rough, 0.28f, 0.7f * wet);
    const float ao = i.ao;
    float sh = shadow_factor(i.world, wood ? n : crown_n);
    const float across = length(fwidth(i.world.xz));
    if (weed) sh *= caustic_gain(i.world, kSunDir, across);
    g_gi_vertex = i.gi;
    float3 dir, amb;

    if (wood) {
        const Surface s = make_surface(albedo, max(rough, 0.55f), n, v);
        dir = sun_light(s, sh) * lerp(0.5f, 1.0f, ao);
        amb = albedo / kPi * gi_diffuse(i.world, n, v) * ao + (local_lights(s, i.world, i.clip) + flash_light(s, i.world)) * ao;
    } else {
        // What comes out of the far side of a leaf, or of a petal.
        const bool petal = kind == 2;
        const float3 passed = petal ? albedo * 1.05f : albedo * float3(1.10f, 1.45f, 0.42f);
        const float nl = dot(n, kSunDir);
        const float facing = dot(leaf_n, kSunDir);
        const float lit = saturate((nl + 0.30f) / 1.30f) * saturate(0.55f + 1.2f * facing);
        const float behind = saturate((0.25f - facing) / 1.25f);
        const float fwd = saturate(dot(-v, kSunDir));
        const float f2 = fwd * fwd, f8 = (f2 * f2) * (f2 * f2);
        const float3 E = kSunLux * (sh / kPi);
        const float3 leaf_through = passed * (look.y * thin * (0.55f * behind + 0.35f * f2 * f2 + 0.9f * f8));
        dir = (albedo * lit + leaf_through) * E;

        float3 scattered = 0.0f;
        float deep = 0.0f;
        if (in_crown) {
            // The chord to the outside of the crown, up the light.
            const float3 rad = float3(i.size.x, i.size.y, i.size.x);
            const float3 q = (i.world - i.mid.xyz) / rad, l = kSunDir / rad;
            const float a = dot(l, l), b = dot(q, l), c = dot(q, q) - 1.0f;
            const float disc = b * b - a * c;
            const float t = disc > 0.0f ? max((sqrt(disc) - b) / a, 0.0f) : 0.0f;
            deep = t * i.mid.w;
            const float open = sun_tap(i.world + kSunDir * (t + 0.10f));
            // Each bounce takes the leaf's colour again: deeper is greener.
            const float3 g = passed / max(max(passed.r, passed.g), 1e-3f);
            const float3 many = albedo * lerp(float3(1.0f, 1.0f, 1.0f), g, saturate(deep * 1.2f));
            scattered = many * (look.x * open * exp(-1.15f * deep) * (0.17f + 0.11f * nl + 0.22f * f2 * f2)) * kSunLux / kPi;
        } else {
            scattered = albedo * (look.x * 0.05f * sh) * kSunLux / kPi;   // off the leaves beside it
        }
        dir *= 0.85f * lerp(0.55f, 1.0f, ao);   // 0.85 as the trees' leaves: the two stand side by side
        scattered *= 0.85f;
        // Wax: a tight sheen of the sun and the sky on the face alone.
        // Off, with distance: a far card's normals have averaged flat, and a
        // whole bush of them flashes white at once.
        const float gloss = look.z * (petal || weed ? 0.3f : 1.0f) * saturate(1.15f - length(cam_pos - i.world) / 40.0f);
        const Surface s = make_surface(albedo, clamp(rough, 0.40f, 0.9f), normalize(leaf_n + 0.35f * crown_n), v);
        const float nls = dot(s.n, kSunDir);
        if (nls > 0.0f && gloss > 0.0f) {
            const float3 h = normalize(kSunDir + v);
            const float nv = max(dot(s.n, v), 1e-3f), al = s.roughness * s.roughness;
            const float spec = min(d_ggx(saturate(dot(s.n, h)), al) * v_smith_ggx(nv, nls, al), 2.5f) * f_schlick(float3(0.04f, 0.04f, 0.04f), saturate(dot(v, h))).x;
            dir += kSunLux * (spec * nls * sh * gloss * ao);
        }
        const float3 sky = gi_diffuse(i.world, n, v);
        // The sky comes through leaves as the sun does, from every side.
        amb = (albedo + passed * (0.28f * look.y * thin)) / kPi * sky * ao + scattered;
        amb += env_brdf(float3(0.04f, 0.04f, 0.04f), s.roughness, saturate(dot(s.n, v))) *
               gi_specular(i.world, s.n, v, s.roughness) * (gloss * ao * ao * 0.8f);
        amb += (local_lights_leaf(albedo, n, v, 0.35f, 0.8f, i.world, i.clip) + flash_leaf(albedo, n, v, i.world, 0.35f, 0.8f)) * lerp(0.5f, 1.0f, ao);
        if (debug > 0.5f) {
            if (debug < 1.5f) { dir = leaf_through * E; amb = scattered; }
            else return scene_flat(saturate(float3(deep, 1.0f - deep, 0.0f)));
        }
    }
    SceneOut o = scene_out(dir, amb, i.world, cam_pos, far_plane, wood ? 1.0f : 0.15f, wood ? 1.0f : 0.55f);
    o.motion = motion_uv(i.mv_now, i.mv_prev);
    return o;
}

// --- casting ----------------------------------------------------------------------

struct CastOut {
    float4 clip : SV_Position;
    float2 uv   : TEXCOORD0;
    nointerpolation float2 what : TEXCOORD1;
    nointerpolation float fade : TEXCOORD2;
};

CastOut vs_plant_shadow(VSIn v, uint iid : SV_InstanceID) {
    const PlantInst m = g_plants[iid];
    CastOut o;
    o.clip = mul(float4(plant_at(m, v, lean_at(m.pos.xz, time, wind_v, wind_drift), push_at(m), m.shake.xy, time, wind_v.z), 1.0f), cast_vp);
    o.uv = v.uv;
    o.what = float2(v.mat.x, v.mat.w);
    o.fade = m.fade;
    return o;
}
void ps_plant_shadow(CastOut i) {
    if (i.fade < 1.0f && dither(i.clip.xy) >= i.fade) discard;
    if (i.what.x < -0.5f || abs(i.what.y - 1.0f) < 0.5f) return;
    if (g_card_a.Sample(g_card_s, float3(i.uv, i.what.x)).a < 0.5f) discard;
}
