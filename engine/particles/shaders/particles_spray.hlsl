// ---------------------------------------------------------------------------
// THE SPRAY PASS: water a bow throws (engine/build/bow_spray.h says when).
//
// Soft cards of torn water (engine/particles/spray_cards.h), each LYING ALONG
// ITS OWN VELOCITY and drawn out by its speed, so a slam is a sheet of
// streaks fanning off the hull and not a cloud of puffs. A card comes apart
// as it ages: a threshold climbs through the baked "how long this water
// lasts", so holes open in the membrane, the threads part, and the drops are
// what is left -- nothing merely fades.
//
// Where the translucent pass draws and on its root signature, but UNSORTED
// (Particles::record_draw_spray says why that is right for water). It writes
// the reactive mask beside the scene: this water was not there last frame.
// ---------------------------------------------------------------------------
#include "engine/render/lighting_units.h"
#include "engine/render/atmosphere.h"
#include "engine/particles/shaders/particle_common.hlsli"
#include "engine/particles/shaders/trans_constants.hlsli"

StructuredBuffer<Particle> g_pool : register(t0);   // the KIND's own slice
Texture2D<float>  g_depth_in : register(t1);
Texture2D<float4> g_skyview  : register(t2);
Texture3D<float4> g_ap       : register(t3);
Texture3D<float4> g_fog      : register(t4);
Texture2DArray<float4> g_cards : register(t9);
SamplerState g_linear : register(s0);
SamplerState g_point  : register(s1);
SamplerState g_wrap_u : register(s2);

#include "engine/render/shaders/haze.hlsli"

static const uint  kSheets = 4u, kMists = 2u;   // SprayCards
static const float kAlbedo = 0.86f;             // white water
static const float kSoft = 0.14f;               // the soft intersection, metres: it leaves the hull AT the hull

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;                    // the card 0..1, y along the flight
    nointerpolation float4 age : TEXCOORD2;      // its age 0..1, opacity, layer, how bright this one is
    nointerpolation float3 cr  : TEXCOORD3;      // the card's axes in the world
    nointerpolation float3 cu  : TEXCOORD4;
};

uint hash_s(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

VSOut vs_spray(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    const Particle p = g_pool[iid];
    const float3 to = cam_pos - p.pos;
    const float d = length(to);
    // Right at the eye a card is the whole screen: gone by half a metre.
    const float close = saturate((d - 0.5f) / 1.3f);
    if (p.life <= 0.0f || pt_mode(p.kind) != PT_MODE_SPRAY || close <= 0.0f) {
        o.clip = float4(0.0f, 0.0f, -1.0f, 0.0f);
        o.world = float3(0, 0, 0);
        o.uv = float2(0, 0);
        o.age = float4(0, 0, 0, 0);
        o.cr = float3(1, 0, 0);
        o.cu = float3(0, 1, 0);
        return o;
    }
    const float2 corner[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1),
                              float2(1, -1),  float2(1, 1),  float2(-1, 1)};
    const float2 c = corner[vid % 6u];
    const bool misty = pt_cut(p.kind) == 1u;
    const uint h = hash_s(p.seed);
    const float3 tc = to / max(d, 1e-4f);

    // ALONG THE FLIGHT, as the eye sees it. A card flying at the eye has no
    // direction across the view: it turns to one of its own.
    const float3 ref = abs(tc.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 rx = normalize(cross(ref, tc)), ry = cross(tc, rx);
    float s, cs;
    sincos(float(h & 1023u) * (6.2831853f / 1024.0f), s, cs);
    const float3 own = rx * cs + ry * s;
    const float3 across_v = p.vel - tc * dot(p.vel, tc);
    const float sp = length(across_v);
    const float k = misty ? 0.0f : saturate((sp - 0.25f) / 1.0f);
    // Never quite straight: a sheet is not combed.
    const float wob = (float((h >> 10) & 1023u) / 1023.0f - 0.5f) * 0.55f;
    float3 up = own;
    if (k > 0.0f) {
        const float3 fl = across_v / max(sp, 1e-4f);
        const float3 fr = cross(fl, tc);
        up = normalize(lerp(own * (dot(own, fl) < 0.0f ? -1.0f : 1.0f), normalize(fl + fr * wob), k));
    }
    const float3 right = cross(up, tc);

    const float age = saturate(1.0f - p.life / max(p.life0, 1e-3f));
    const float since = p.life0 - p.life;
    // A sheet opens fast as it leaves the skin and goes on spreading; mist
    // swells the whole of its life.
    const float open = saturate(since / 0.12f);
    const float grow = misty ? lerp(0.45f, 2.3f, sqrt(age)) : lerp(0.45f, 1.0f, open) * lerp(1.0f, 1.85f, age);
    const float r = 0.5f * p.size * grow;
    const float tall = misty ? 1.0f : 1.15f + 0.13f * min(sp, 9.0f);
    o.world = p.pos + right * (c.x * r) + up * (c.y * r * tall);
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.uv = c * 0.5f + 0.5f;
    if (h & 0x100000u) o.uv.x = 1.0f - o.uv.x;
    o.cr = (h & 0x100000u) ? -right : right;
    o.cu = up;
    const float in_a = saturate(since / (misty ? 0.25f : 0.05f));
    // The mist thins; the sheet's last fifth takes what the threshold left.
    const float out_a = misty ? (1.0f - age) * (1.0f - age) : saturate((1.0f - age) * 5.0f);
    o.age = float4(age, pt_opacity(p.kind) * in_a * out_a * close,
                   misty ? float(kSheets + (h >> 21) % kMists) : float((h >> 21) % kSheets),
                   0.86f + 0.14f * float((h >> 24) & 255u) / 255.0f);
    return o;
}

struct PSOut {
    float4 col   : SV_Target0;
    float4 react : SV_Target1;
};

PSOut ps_spray(VSOut i) {
    const float4 t = g_cards.Sample(g_linear, float3(i.uv, i.age.z));
    const bool misty = i.age.z > float(kSheets) - 0.5f;
    // COMING APART: what lasts least goes first.
    const float thr = misty ? lerp(-0.2f, 0.45f, i.age.x) : lerp(-0.25f, 0.92f, i.age.x * i.age.x * 0.45f + i.age.x * 0.55f);
    const float left = smoothstep(thr, thr + 0.28f, t.g);
    float a = saturate(t.r * (misty ? 1.0f : 1.6f)) * left * i.age.y;

    const float3 ray = i.world - cam_pos;
    const float dist = length(ray);
    const float3 dir = ray / max(dist, 1e-4f);
    const float2 suv = i.clip.xy * inv_size;
    const float zs = g_depth_in.SampleLevel(g_point, suv, 0);
    const float scene_z = near_plane * far_plane / (far_plane - zs * (far_plane - near_plane));
    const float frag_z = dot(ray, cam_fwd);
    if (frag_z > scene_z) discard;
    a *= saturate((scene_z - frag_z) / kSoft);
    if (a <= 0.003f) discard;

    // --- LIGHT: white water. It scatters nearly all of what reaches it, so
    // it is as bright as what is round it, whichever way it faces: the sky's
    // mean, and the sun spread through it. What gives it FORM is that the
    // side the light comes from is brighter than the side behind the thick
    // of it, read off the blurred thickness a step towards the light.
    const float up_y = saturate(0.5f + 0.5f * dot(float3(0, 1, 0), i.cu * (i.uv.y * 2.0f - 1.0f)));
    const float2 ld = float2(dot(key_dir, i.cr), dot(key_dir, i.cu));
    const float2 sd = float2(i.cr.y, i.cu.y);   // towards the sky, on the card
    const float th_l = g_cards.SampleLevel(g_linear, float3(i.uv + ld * 0.12f, i.age.z), 2).b;
    const float th_s = g_cards.SampleLevel(g_linear, float3(i.uv + sd * 0.14f, i.age.z), 2).b;
    const float sun_in = exp(-2.4f * th_l), sky_in = exp(-1.7f * th_s);
    // Looking towards the sun the thin of it lights up.
    const float c = saturate(dot(dir, key_dir));
    const float fwd = 1.6f * pow(c, 6.0f) * (1.0f - 0.7f * t.b);
    const float3 sun = key_lux * (key_open / 3.14159265f) * (0.30f + 0.45f * sun_in + fwd);
    const float3 sky = sky_mean * lerp(0.95f, 1.50f, sky_in) * lerp(0.88f, 1.08f, up_y);
    float3 col = kAlbedo * i.age.w * (sun + sky);
    // THICK WATER IS WHITE AND THIN IS NOT: a veil of it passes most of what
    // reaches it, with a little of the sea's green, where a thread or a drop
    // turns it back at the eye. All of one brightness, a sheet of overlapping
    // cards was one flat grey whatever was drawn on them.
    const float thick = misty ? 0.45f + 0.35f * t.r : smoothstep(0.10f, 0.85f, t.r);
    col *= lerp(float3(0.56f, 0.66f, 0.67f), float3(1.42f, 1.42f, 1.42f), thick);
    // The fires: a torch at the bow lights what comes over it.
    for (uint e = 0; e < (uint)emit_n; ++e) {
        const float3 v = emit_pos[e].xyz - i.world;
        const float dd = dot(v, v), rr = emit_pos[e].w * emit_pos[e].w;
        if (dd >= rr) continue;
        const float win = saturate(1.0f - dd / max(rr, 1e-4f));
        col += kAlbedo * emit_lux[e].rgb * (win * win / max(dd, 0.25f)) * (0.55f / 3.14159265f);
    }
    if (haze_on > 0.5f) {
        const float4 ap = aerial(suv, dist);
        col = col * ap.a + ap.rgb * lerp(cam_sky, 1.0f, saturate((dist - 64.0f) / 192.0f));
        const float4 hf = height_fog(cam_pos, dir, dist);
        col = col * hf.a + hf.rgb;
        const float4 mf = mist(suv, frag_z);
        col = col * mf.a + mf.rgb;
    }
    PSOut o;
    o.col = float4(col, a);
    o.react = saturate(a * 1.2f).xxxx;
    return o;
}
