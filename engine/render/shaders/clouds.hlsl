// ---------------------------------------------------------------------------
// Volumetric clouds (docs/adr-005-clouds-and-rain.md, phase C1), after
// Schneider's Nubis (Horizon Zero Dawn, SIGGRAPH 2015 / 2017) with
// Hillaire's integration and multiple scattering (SIGGRAPH 2016).
//
//   cs_noise_base    once: 128^3 tileable Perlin-Worley (R) + Worley octaves (GBA)
//   cs_noise_detail  once: 32^3 tileable Worley octaves (RGB)
//   cs_weather       each frame: the weather map over +-map_extent metres --
//                    coverage, cloud type, precipitation -- from the storm
//                    dial and a 2D noise carried by the wind aloft
//   cs_march         each frame, at a quarter, half or all of the render size
//                    each way (clouds.h set_quality): the march through the
//                    cloud shell, jittered per frame: (in-scatter, T), distance
//   cs_temporal      reproject last frame's by each pixel's cloud distance,
//                    clamp to this frame's 3x3, blend; also into `out`, the
//                    texture the post composite reads at a fixed slot
//   cs_shadow, cs_shadow_along, cs_shadow_across
//                    each frame: the clouds' shadow on the ground (below)
//
// The planet is the atmosphere's (kAtmGround km): world y = 0 is sea level
// on its surface, its centre (0, -R, 0) metres. Radiance in nits, as the
// atmosphere's (ADR-004 L1).
// ---------------------------------------------------------------------------

#include "engine/render/atmosphere.h"
#include "engine/render/wind.h"
#include "engine/render/shaders/cloud_shadow.hlsli"   // kCloudMinY

cbuffer CloudConstants : register(b0) {
    row_major float4x4 inv_view_proj;   // this frame, unjittered, CAMERA-RELATIVE (renderer.h's inv_rel_nj_)
    row_major float4x4 prev_view_proj;  // last frame, unjittered, world -> clip
    float3 cam_pos;     float time;
    float3 key_dir;     float cam_alt_km;   // towards the key light (sun or moon)
    float3 key_lux_top; float frame;        // its illuminance at the top of the atmosphere
    float3 sky_mean;    float coverage;     // the sky's mean radiance; the storm's coverage
    float3 ground;      float cloud_type;   // the lit ground's radiance; the storm's type, 0 stratus .. 1 cumulonimbus
    float2 drift;       float2 wind_dir;    // metres the clouds have moved; the wind's heading
    float  base_alt;    float sigma;        float base_scale; float detail_scale;   // m, 1/m at density 1, m, m
    float2 res;         float2 inv_res;     // the march's resolution
    float  map_extent;  float history_valid; float precip;  float shear;          // m; 0/1; 0..1; m of downwind lean at the top
    uint   prev_index;  float haze_km;      float detail_amount; float pad0;
    float4 shadow_map;  // the cloud-shadow map: centre x, z in the cloud-base plane; half extent m; texels
    float4 flash;       // ADR-005 C5: a lightning flash's point and luminous intensity (cd, 0 none)
    float4 shadow_hist;   // the shadow map's: texels to last frame's (x, z), this frame's share (1: no history), jitter index
    float4 shadow_axis;   // the light's heading over the ground (xy)
    float4 shadow_blur_w; // standard deviations along and across it, m; which optical depth this frame writes (1: tau0); clouds.crisp
    float4 hist_res;      // the resolve's resolution and its inverse: `res` times sub.z
    float4 sub;           // where in its pixel this frame's march looks (xy, 0..1); resolve pixels a march pixel each way; the cirrus
    float4 env;           // the panorama's texels this frame: first x, y and stride
};
#define SHADOW_STEPS 24

Texture3D<float4> g_base     : register(t0);
Texture3D<float4> g_detail   : register(t1);
Texture2D<float4> g_weather  : register(t2);
Texture2D<float4> g_trans    : register(t3);   // the atmosphere's transmittance table
Texture2D<float4> g_skyview  : register(t4);   // the atmosphere's sky-view table
Texture2D<float4> g_raw      : register(t5);
Texture2D<float>  g_raw_dist : register(t6);
Texture2D<float4> g_hist0    : register(t7);
Texture2D<float>  g_hdist0   : register(t8);
Texture2D<float4> g_hist1    : register(t9);
Texture2D<float>  g_hdist1   : register(t10);

Texture2D<float>  g_tau0       : register(t11);   // the shadow map's optical depth, this frame's and last's
Texture2D<float>  g_tau1       : register(t12);
Texture2D<float>  g_shadow_tmp : register(t13);

RWTexture3D<float4> u_base     : register(u0);
RWTexture3D<float4> u_detail   : register(u1);
RWTexture2D<float4> u_weather  : register(u2);
RWTexture2D<float4> u_raw      : register(u3);
RWTexture2D<float>  u_raw_dist : register(u4);
RWTexture2D<float4> u_hist0    : register(u5);
RWTexture2D<float>  u_hdist0   : register(u6);
RWTexture2D<float4> u_hist1    : register(u7);
RWTexture2D<float>  u_hdist1   : register(u8);
RWTexture2D<float4> u_out      : register(u9);
RWTexture2D<float>  u_out_dist : register(u10);
RWTexture2D<float>  u_shadow   : register(u11);   // the cloud-shadow map (post.hlsl reads it)
RWTexture2D<float>  u_tau0       : register(u12);
RWTexture2D<float>  u_tau1       : register(u13);
RWTexture2D<float>  u_shadow_tmp : register(u14);
RWTexture2D<float4> u_env        : register(u15);   // the sky panorama (cs_env)

SamplerState g_wrap   : register(s0);   // the noise volumes tile
SamplerState g_clamp  : register(s1);
SamplerState g_wrap_u : register(s2);   // the sky-view table wraps in azimuth

static const float kR = kAtmGround * 1000.0f;   // metres

float remap(float v, float lo, float hi, float nlo, float nhi) {
    return nlo + (v - lo) / max(hi - lo, 1e-5f) * (nhi - nlo);
}

// --- tileable noise for the volumes -------------------------------------------

uint pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float3 hash33(int3 c, uint salt) {
    uint h = pcg(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u ^ salt);
    const float a = float(h & 1023u) / 1023.0f;
    h = pcg(h);
    const float b = float(h & 1023u) / 1023.0f;
    h = pcg(h);
    const float d = float(h & 1023u) / 1023.0f;
    return float3(a, b, d);
}
int3 wrap3(int3 c, int period) { return ((c % period) + period) % period; }

// Inverted Worley: 1 at a feature point, falling to 0 a cell away. Tiles
// with `period` cells over [0, 1).
float worley(float3 p, int period, uint salt) {
    const float3 x = p * float(period);
    const int3 i = int3(floor(x));
    const float3 f = x - float3(i);
    float d = 1.0f;
    [unroll] for (int oz = -1; oz <= 1; ++oz)
    [unroll] for (int oy = -1; oy <= 1; ++oy)
    [unroll] for (int ox = -1; ox <= 1; ++ox) {
        const int3 o = int3(ox, oy, oz);
        const float3 r = float3(o) + hash33(wrap3(i + o, period), salt) - f;
        d = min(d, dot(r, r));
    }
    return 1.0f - saturate(sqrt(d));
}
float worley_fbm(float3 p, int period, uint salt) {
    return worley(p, period, salt) * 0.625f + worley(p, period * 2, salt + 1u) * 0.25f +
           worley(p, period * 4, salt + 2u) * 0.125f;
}

// Periodic gradient (Perlin) noise in [-1, 1].
float perlin(float3 p, int period, uint salt) {
    const float3 x = p * float(period);
    const int3 i = int3(floor(x));
    const float3 f = x - float3(i);
    const float3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float n[8];
    [unroll] for (int k = 0; k < 8; ++k) {
        const int3 o = int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        const float3 g = normalize(hash33(wrap3(i + o, period), salt) * 2.0f - 1.0f + 1e-4f);
        n[k] = dot(g, f - float3(o));
    }
    const float x00 = lerp(n[0], n[1], u.x), x10 = lerp(n[2], n[3], u.x);
    const float x01 = lerp(n[4], n[5], u.x), x11 = lerp(n[6], n[7], u.x);
    return lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
}

[numthreads(4, 4, 4)]
void cs_noise_base(uint3 id : SV_DispatchThreadID) {
    if (any(id >= 128u)) return;
    const float3 p = (float3(id) + 0.5f) / 128.0f;
    // Perlin fbm, three octaves, into [0, 1].
    const float pf = saturate(0.5f + 0.5f * (perlin(p, 4, 11u) * 0.625f + perlin(p, 8, 12u) * 0.25f +
                                             perlin(p, 16, 13u) * 0.125f) * 1.4f);
    const float w0 = worley_fbm(p, 4, 21u);
    // Perlin-Worley: the Perlin's billows given Worley's cellular edges.
    const float pw = saturate(remap(pf, 0.0f, 1.0f, w0, 1.0f));
    u_base[id] = float4(pw, w0, worley_fbm(p, 8, 31u), worley_fbm(p, 16, 41u));
}

[numthreads(4, 4, 4)]
void cs_noise_detail(uint3 id : SV_DispatchThreadID) {
    if (any(id >= 32u)) return;
    const float3 p = (float3(id) + 0.5f) / 32.0f;
    u_detail[id] = float4(worley_fbm(p, 2, 51u), worley_fbm(p, 4, 61u), worley_fbm(p, 8, 71u), 1.0f);
}

// --- the weather map ----------------------------------------------------------

float fbm2(float2 q) {
    return wind_vnoise2(q.x, q.y) * 0.5f + wind_vnoise2(q.x * 2.03f + 17.1f, q.y * 2.03f - 3.7f) * 0.3f +
           wind_vnoise2(q.x * 4.11f - 9.3f, q.y * 4.11f + 5.2f) * 0.2f;
}

// R coverage, G type, B precipitation. The storm dial sets the mean; the
// noise, carried at the clouds' drift, breaks it into fields of cloud and
// clear. A gale's sky is nearly closed, a calm day's a few fair-weather
// cumulus, and between them the clouds come in banks.
[numthreads(8, 8, 1)]
void cs_weather(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    u_weather.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    const float2 p = ((float2(id.xy) + 0.5f) / float2(w, h) * 2.0f - 1.0f) * map_extent;
    const float2 q = (p - drift) / 9000.0f;
    // How bad the weather is belongs to the TIME, the same over the whole
    // sky: the storm dial sets coverage and type, and the map only lets them
    // drift a little (+-0.15), so the sky is not uniform. At +-0.55 the map's
    // low spots were clear holes several kilometres wide, and with the clouds
    // barely drifted at the start of a session one always sat over spawn.
    // The 3D noise shapes the clouds; this does not.
    const float cn = fbm2(q);
    const float cov = saturate(coverage + (cn - 0.5f) * 0.3f);
    const float tn = fbm2(q * 0.45f + 31.0f);
    const float type = saturate(cloud_type + (tn - 0.5f) * 0.3f);
    const float pr = saturate((cov - 0.65f) * 3.0f) * saturate(type * 1.6f - 0.6f) * precip;
    u_weather[id.xy] = float4(cov, type, pr, 0.0f);
}

// --- the cloud field ----------------------------------------------------------

// The cloud's top over its base, by type: a stratus sheet ~400 m thick, a
// cumulus ~1.8 km, a cumulonimbus 8 km.
float type_top(float type) {
    return type < 0.5f ? lerp(400.0f, 1800.0f, type * 2.0f) : lerp(1800.0f, 8000.0f, (type - 0.5f) * 2.0f);
}
static const float kMaxTop = 8000.0f;

// The density profile up a cloud of this type (Schneider): stratus a flat
// sheet, cumulus rounded with a flat base, cumulonimbus tall with an anvil.
float height_profile(float hf, float type) {
    const float strat = smoothstep(0.0f, 0.15f, hf) * (1.0f - smoothstep(0.35f, 0.8f, hf));
    const float cumu = smoothstep(0.0f, 0.12f, hf) * (1.0f - smoothstep(0.45f, 1.0f, hf));
    const float cb = smoothstep(0.0f, 0.06f, hf) * (1.0f - smoothstep(0.8f, 1.0f, hf));
    return type < 0.5f ? lerp(strat, cumu, type * 2.0f) : lerp(cumu, cb, (type - 0.5f) * 2.0f);
}

float altitude_of(float3 p) {
    return length(p + float3(0.0f, kR, 0.0f)) - kR;
}

float4 weather_at(float3 p) {
    const float2 uv = p.xz / (2.0f * map_extent) + 0.5f;
    if (any(uv < 0.0f) || any(uv > 1.0f)) {
        // Past the map, the storm's mean: the sky does not end at a square.
        return float4(saturate(coverage), cloud_type, 0.0f, 0.0f);
    }
    return g_weather.SampleLevel(g_clamp, uv, 0);
}

// Density 0..1 at world point p. kDensFine adds the detail erosion (the
// march's own samples, the light march's first two); kDensGate is the cheap
// test for whether a fine sample is worth taking, never under it; kDensCoarse
// is the cloud without its detail, for the light march's far taps -- NOT the
// gate, whose crisp margin would shade every sunlit face; kDensShadow is the
// eroded cloud without the crisp detail, for the shadow map: its few taps a
// ray caught a different billow each frame and the ground wobbled, and the
// map is blurred wider than a billow anyway.
static const int kDensCoarse = 0, kDensGate = 1, kDensFine = 2, kDensShadow = 3;
// How far past its threshold the shaped field stood at the last sample: 0 a
// cloud's edge, 1 its solid middle. The density saturates a little way in, so
// a closed deck was one even grey from horizon to horizon; this still tells
// its thick parts from its thin ones (cs_march's ambient).
static float g_heavy = 0.0f;
float cloud_density(float3 p, float4 wx, int what) {
    const float alt = altitude_of(p) - base_alt;
    const float top = type_top(wx.g);
    const float hf = alt / top;
    if (hf <= 0.0f || hf >= 1.0f) return 0.0f;
    // Carried by the wind aloft, and leaning downwind with height.
    const float3 q = p - float3(drift.x, 0.0f, drift.y) - float3(wind_dir.x, 0.0f, wind_dir.y) * (shear * hf);
    const float4 b = g_base.SampleLevel(g_wrap, float3(q.x, alt, q.z) / base_scale, 0);
    const float low = b.g * 0.625f + b.b * 0.25f + b.a * 0.125f;
    float c = saturate(remap(b.r, -(1.0f - low), 1.0f, 0.0f, 1.0f));
    c *= height_profile(hf, wx.g);
    // Coverage as a threshold on the shaped field, set by MEASUREMENT
    // (BIOMES_CLOUDS_DBG=4 writes the field's peak along each sun ray into
    // the shadow map, and the shot report prints its percentiles). This
    // field is FLAT: its peak lies between 0.80 and 0.90 for 80% of the sky,
    // whatever the weather. Schneider's threshold, then 0.7 x (1 - coverage),
    // sat below all of it, so coverage was really decided by a density scale
    // and the edge erosion, and a little more of either closed the sky --
    // 44% coverage was an unbroken deck, and the shadow map's 10% floor hid
    // it. Now the threshold is the field's own quantile, so the share of sky
    // covered is the coverage: Q(f) ~ 0.80 + 0.125 (f - 0.1), cut at
    // 1 - coverage, and pulled under the field's floor as the deck closes.
    // Past it the cloud ramps to full density over 0.06, so the erosion
    // below shapes edges instead of deleting thin clouds whole.
    const float cov = wx.r;
    const float cut = 0.895f - 0.125f * cov - 0.08f * pow(cov, 8.0f);
    // CRISP DETAIL (clouds.crisp, 0 none): the detail volume twice more, at a
    // third and a twelfth of its tile, pushing the cloud's SURFACE in where
    // the noise is low rather than thinning its edge, so its billows carry
    // smaller ones. Without it the finest noise is ~25 m a texel, dozens of 4K
    // pixels, and a march at full resolution has nothing more to draw. The
    // surface first moves OUT by the noise's mean, coarse test and all, so the
    // share of the sky covered holds. Gone by 24 km.
    const float crisp = shadow_blur_w.w > 0.0f && (what == kDensGate || what == kDensFine)
                      ? shadow_blur_w.w * (1.0f - smoothstep(8000.0f, 24000.0f, length(p - cam_pos))) : 0.0f;
    const float over = (c - cut) / 0.06f + crisp * 0.55f;
    // By the raw billows, not the thresholded field: under a closed deck that
    // stands far past its threshold everywhere.
    g_heavy = saturate((c - cut) / 0.10f) * smoothstep(0.55f, 0.95f, b.r) ;
    c = saturate(over);
    if (c <= 0.0f || what == kDensCoarse || what == kDensGate) return c;
    if (crisp > 0.0f) {
        const float3 r = float3(0.0f, time * 0.004f, 0.0f);
        // Each turned its own way, so the small tiles do not line up.
        const float3 q1 = float3(q.x * 0.8f - q.z * 0.6f, q.y, q.x * 0.6f + q.z * 0.8f);
        const float3 q2 = float3(q.x * 0.6f + q.y * 0.8f, q.y * 0.6f - q.x * 0.8f, q.z);
        const float3 d1 = g_detail.SampleLevel(g_wrap, q1 / (detail_scale / 2.7f) + r, 0).rgb;
        const float3 d2 = g_detail.SampleLevel(g_wrap, q2 / (detail_scale / 11.3f) + r, 0).rgb;
        const float3 w = float3(0.625f, 0.25f, 0.125f);
        c = saturate(over - crisp * ((1.0f - dot(d1, w)) * 0.9f + (1.0f - dot(d2, w)) * 0.3f));
        if (c <= 0.0f) return 0.0f;
    }
    // Erode the edges: billowy below, wispy above.
    const float3 d = g_detail.SampleLevel(g_wrap, q / detail_scale + float3(0.0f, time * 0.004f, 0.0f), 0).rgb;
    const float hfn = d.r * 0.625f + d.g * 0.25f + d.b * 0.125f;
    const float m = lerp(hfn, 1.0f - hfn, saturate(hf * 6.0f));
    return saturate(remap(c, m * detail_amount, 1.0f, 0.0f, 1.0f));
}

float hg(float c, float g) {
    const float g2 = g * g;
    return (1.0f - g2) / (4.0f * 3.14159265f * pow(max(1.0f + g2 - 2.0f * g * c, 1e-4f), 1.5f));
}
// Dual-lobe: a strong forward lobe (the silver lining round a cloud in front
// of the sun) and a weak back one.
float cloud_phase(float c, float k) {
    return lerp(hg(c, 0.8f * k), hg(c, -0.3f * k), 0.25f);
}

// The key light's radiance reaching altitude `alt` m (illuminance x
// transmittance through the air above, from the atmosphere's table).
float3 key_at(float alt) {
    const float r = kAtmGround + alt * 0.001f;
    const float mu = key_dir.y;   // the shell is near enough flat over the cloud's footprint
    float u, v;
    atm_trans_uv(r, mu, u, v);
    return key_lux_top * g_trans.SampleLevel(g_clamp, float2(u, v), 0).rgb * atm_planet_visibility(r, mu);
}

// Where a ray from o along d meets the sphere of radius R round the planet's
// centre: (near, far), negative where it does not.
float2 sphere(float3 o, float3 d, float R) {
    const float3 c = o + float3(0.0f, kR, 0.0f);
    const float b = dot(c, d);
    const float cc = dot(c, c) - R * R;
    const float disc = b * b - cc;
    if (disc < 0.0f) return float2(-1.0f, -1.0f);
    const float s = sqrt(disc);
    return float2(-b - s, -b + s);
}

float ign(float2 p) {
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

float3 sky_view(float3 d) {
    float u, v;
    atm_sky_uv(d, kAtmGround + cam_alt_km, u, v);
    return g_skyview.SampleLevel(g_wrap_u, float2(u, v), 0).rgb;
}

// CIRRUS: ice at 9 km, a sheet and not a volume -- one sample of streaked
// noise where the ray crosses it, behind everything the march drew. (light,
// transmittance), and how far along the ray it lies. The streaks run along one
// fixed heading: axes that turned with the wind would pivot kilometres away
// (wind.h). It drifts faster than the low cloud, the wind up there being
// stronger, so the two decks slide over each other.
static const float kCirrusAlt = 9000.0f;
// The base volume's Perlin alone, taken back out of its Perlin-Worley: smooth,
// 0..1 about a half, four cells to the tile.
float cirrus_n(float3 p) {
    const float2 v = g_base.SampleLevel(g_wrap, p, 0).rg;
    return saturate((v.x - v.y) / max(1.0f - v.y, 0.05f));
}
float4 cirrus(float3 ro, float3 d, out float tc) {
    tc = sphere(ro, d, kR + kCirrusAlt).y;
    if (sub.w <= 0.0f || d.y <= 0.01f || altitude_of(ro) > kCirrusAlt || tc > 150000.0f) return float4(0, 0, 0, 1);
    const float3 p = ro + d * tc;
    const float2 q0 = p.xz - drift * 1.7f;
    const float2 q = float2(q0.x * 0.891f + q0.y * 0.454f, -q0.x * 0.454f + q0.y * 0.891f) / 1000.0f;   // km, along and across the streaks
    // Each scale pushed ACROSS the fibres by less than its own width: pushed
    // further, the streaks fold over each other and the sky is marbled paper.
    const float bend = cirrus_n(float3(q.x / 71.0f, 0.37f, q.y / 90.0f)) - 0.5f;
    const float wisp = cirrus_n(float3(q.x / 33.0f, 0.91f, q.y / 40.0f)) - 0.5f;
    const float field = smoothstep(0.50f, 0.68f, 0.6f * cirrus_n(float3(q.x / 160.0f, 0.71f, q.y / 95.0f)) +
                                                 0.4f * cirrus_n(float3(q.x / 62.0f, 0.23f, q.y / 41.0f)));
    const float a = cirrus_n(float3(q.x / 95.0f, 0.13f, (q.y + 14.0f * bend) / 26.0f));
    const float b = cirrus_n(float3(q.x / 46.0f, 0.55f, (q.y + 14.0f * bend + 3.0f * wisp) / 7.5f));
    const float c = cirrus_n(float3(q.x / 17.0f, 0.83f, (q.y + 14.0f * bend + 3.0f * wisp) / 2.6f));
    const float f = 0.45f * a + 0.33f * b + 0.22f * c;
    const float tau = sub.w * field * pow(saturate((f - 0.40f) / 0.30f), 1.5f) * 0.42f / max(d.y, 0.2f);
    const float al = 1.0f - exp(-tau);
    const float cphase = dot(d, key_dir);
    const float3 S = key_at(kCirrusAlt) * (0.10f + 0.6f * min(cloud_phase(cphase, 0.9f), 1.0f)) + sky_mean * 0.5f;
    // Lost into the horizon's air as the low clouds are.
    const float h = 1.0f - exp(-tc / (haze_km * 2200.0f));
    return float4(lerp(S, sky_view(d), h) * al, 1.0f - al);
}

// What the clouds do along a ray: the light they send back along it, what they
// let through and how far off they are. `j` jitters the first step, 0..1;
// between step_lo and step_hi steps by the path's length. `chart` leaves out
// everything but the low cloud's transmittance. False: no cloud can lie on it.
bool march_ray(float3 ro, float3 d, float j, float step_lo, float step_hi, bool chart,
               out float3 L, out float T, out float dist) {
    L = float3(0.0f, 0.0f, 0.0f);
    T = 1.0f;
    dist = 0.0f;
    // The shell between the base and the tallest top.
    // The tallest the WEATHER makes (the map varies the type by up to 0.15),
    // not the 8 km a cumulonimbus would need: through that a fair day's 1.5 km
    // of cumulus got steps up to 300 m apart, each opaque alone, and
    // clouds towards the horizon were drawn as stacks of flat slabs.
    const float layer = min(type_top(saturate(cloud_type + 0.15f)), kMaxTop);
    const float Rb = kR + base_alt, Rt = kR + base_alt + layer;
    const float cam_alt = altitude_of(ro);
    const float2 sb = sphere(ro, d, Rb), st = sphere(ro, d, Rt), sg = sphere(ro, d, kR);
    float t0, t1;
    if (cam_alt < base_alt) {
        if (sg.x > 0.0f && !chart) return false;   // the ground first
        t0 = sb.y; t1 = st.y;
    } else if (cam_alt < base_alt + layer) {
        t0 = 0.0f; t1 = sb.x > 0.0f ? sb.x : st.y;
    } else {
        if (st.x < 0.0f) return false;
        t0 = st.x; t1 = sb.x > 0.0f ? sb.x : st.y;
    }
    const float kFar = 80000.0f;
    t1 = min(t1, t0 + 40000.0f);
    if (t0 > kFar || t1 <= t0) return false;

    const int steps = int(lerp(step_lo, step_hi, saturate((t1 - t0) / 20000.0f)));
    const float dt = (t1 - t0) / float(steps);
    const float cphase = dot(d, key_dir);

    float dsum = 0.0f, wsum = 0.0f;
    float t = t0 + dt * j;
    int empty = 0;
    [loop] for (int s = 0; s < steps; ++s) {
        const float3 p = ro + d * t;
        const float4 wx = weather_at(p);
        float dens = cloud_density(p, wx, kDensGate);
        if (dens > 0.0f) {
            dens = cloud_density(p, wx, kDensFine);
            if (dens > 0.0f) {
                const float g_heavy_at = g_heavy;
                // Optical depth to the key light: a cone of six taps,
                // growing, through the field without its detail.
                float tau = 0.0f;
                float ls = 60.0f;
                float3 lp = p;
                [unroll] for (int k = 0; k < 6; ++k) {
                    lp += key_dir * ls;
                    tau += cloud_density(lp, weather_at(lp), k < 2 ? kDensFine : kDensCoarse) * ls;
                    ls *= 1.8f;
                }
                tau *= sigma;
                const float alt = altitude_of(p);
                const float hf = saturate((alt - base_alt) / type_top(wx.g));
                // Multiple scattering (Hillaire 2016): octaves with less
                // extinction, less energy and a broader phase.
                // Six octaves losing a quarter of their energy each: a
                // droplet absorbs next to nothing, so a thick cloud sends
                // back most of what falls on it (L ~ 0.2 of the sun's lux as
                // nits, an albedo near 0.7). At four octaves losing half, a
                // sunlit cumulus returned 0.08 -- it stood GREY in a noon
                // sky, darker than the haze under it.
                float ms = 0.0f, a = 1.0f, bb = 1.0f, cc = 1.0f;
                [unroll] for (int o = 0; o < 6; ++o) {
                    ms += bb * exp(-tau * a) * cloud_phase(cphase, cc);
                    a *= 0.42f; bb *= 0.74f; cc *= 0.5f;
                }
                // Powder (Schneider): the inside of a billow facing the
                // light is darker than its edges, seen away from the light.
                const float powder = lerp(1.0f, 1.0f - exp(-dens * sigma * 120.0f), 0.5f - 0.5f * cphase);
                // The light from all round. From above: the sky, through
                // what cloud still lies over the sample (two taps straight
                // up through the undetailed field), so hollows and undersides
                // are darker than tops. From below: the ground's bounce, and
                // the bright horizon under the deck, which reaches the base
                // more where the cloud is thin (g_heavy, kept from before the
                // taps, which write it too): the folds of an overcast.
                const float heavy = g_heavy_at;
                const float3 u1 = p + float3(0.0f, 90.0f, 0.0f), u2 = p + float3(0.0f, 320.0f, 0.0f);
                const float up = cloud_density(u1, wx, kDensCoarse) * 140.0f + cloud_density(u2, wx, kDensCoarse) * 330.0f;
                const float sky_in = 0.22f + 0.78f * exp(-up * sigma * 0.09f);
                const float under = saturate(1.0f - hf * 1.6f);
                const float3 ambient = sky_mean * (1.35f * sky_in * lerp(0.45f, 1.0f, hf)) +
                                       (ground * 0.45f + sky_mean * 0.35f) * (under * lerp(1.45f, 0.22f, heavy));
                float3 S = key_at(alt) * (ms * powder) + ambient;
                // Lightning inside the cloud (ADR-005 C5): the flash's light
                // DIFFUSES through the droplets rather than travelling
                // straight, so a cloud glows round it for a kilometre or two
                // rather than casting it in a beam. Inverse square from the
                // flash softened over its first 200 m, and lost over 1.5 km,
                // scattered isotropically (1 / 4 pi).
                if (flash.w > 0.0f) {
                    const float3 fd = p - flash.xyz;
                    const float r2 = dot(fd, fd);
                    S += float3(0.85f, 0.9f, 1.0f) * (flash.w / (r2 + 4e4f) * exp(-sqrt(r2) / 1500.0f) * 0.0796f);
                }
                const float st_ = dens * sigma;
                const float e = exp(-st_ * dt);
                L += T * S * (1.0f - e);
                dsum += t * T * (1.0f - e);
                wsum += T * (1.0f - e);
                T *= e;
                if (T < 0.01f) break;
            }
            empty = 0;
        } else {
            // Through clear air, stride: at most two steps in one.
            ++empty;
            if (empty > 3) t += dt;
        }
        t += dt;
        if (t > t1) break;
    }
    if (chart) return true;
    dist = wsum > 1e-4f ? dsum / wsum : t0 + 0.5f * (t1 - t0);
    // Far clouds fade into the atmosphere's own horizon (the sky-view table
    // holds the air's in-scatter along the whole path).
    const float h = 1.0f - exp(-dist / (haze_km * 1000.0f));
    L = lerp(L, sky_view(d) * (1.0f - T), h);
    if (T > 0.02f) {
        float tc;
        const float4 ci = cirrus(ro, d, tc);
        L += T * ci.rgb;
        T *= ci.a;
        if (wsum <= 1e-4f && ci.a < 1.0f) dist = tc;   // the cirrus alone: reprojected at its own distance
    }
    return true;
}

[numthreads(8, 8, 1)]
void cs_march(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(res.x) || id.y >= uint(res.y)) return;
    // A different part of the pixel each frame, which cs_temporal files under
    // the finer pixel it belongs to.
    const float2 uv = (float2(id.xy) + sub.xy) * inv_res;
    const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    // BIOMES_CLOUDS_DBG=1: the weather map itself, over the screen.
    if (pad0 > 0.5f && pad0 < 1.5f) {
        u_raw[id.xy] = float4(g_weather.SampleLevel(g_clamp, uv, 0).rgb * 20000.0f, 0.0f);
        u_raw_dist[id.xy] = 0.001f;
        return;
    }
    const float4 hp = mul(float4(ndc, 1.0f, 1.0f), inv_view_proj);
    float3 ro = cam_pos;
    float3 d = normalize(hp.xyz / hp.w);
    // BIOMES_CLOUDS_DBG=2: a top-down chart of the sky's real cover -- a ray
    // straight up from the ground under every pixel, over +-10 km, its
    // transmittance painted (bright clear, dark cloud). What share of the sky
    // the clouds actually cover, which the view from the ground cannot show:
    // straight up it looks between the clouds, at the horizon through them all.
    const bool chart = pad0 > 1.5f && pad0 < 2.5f;
    if (chart) {
        ro = float3((uv.x * 2.0f - 1.0f) * 10000.0f, 0.0f, (uv.y * 2.0f - 1.0f) * 10000.0f);
        d = float3(0.0f, 1.0f, 0.0f);
    }

    float3 L;
    float T, dist;
    const float j = frac(ign(float2(id.xy)) + frame * 0.61803399f);
    march_ray(ro, d, j, 64.0f, 128.0f, chart || pad0 > 2.5f, L, T, dist);
    if (chart || pad0 > 2.5f) {   // 3: the same for the camera's own rays
        u_raw[id.xy] = float4(T.xxx * 20000.0f, 0.0f);
        u_raw_dist[id.xy] = 0.001f;
        return;
    }
    u_raw[id.xy] = float4(L, T);
    u_raw_dist[id.xy] = dist * 0.001f;   // km
}

// THE SKY OVERHEAD, clouds and all, for what looks at it without having it on
// screen: the sea's reflections (water.hlsl sky_reflection). A paraboloid map
// of the upper hemisphere, xz / (1 + y), a sixteenth of it a frame in an
// interleaved pattern, so it costs a few thousand short marches. Before it a
// reflected ray that left the top of the screen met the bare sky table -- a
// sky with no clouds in it -- and the sea under a broken sky was cut into
// hard-edged patches where some waves' rays landed on screen and their
// neighbours' did not.
[numthreads(8, 8, 1)]
void cs_env(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    u_env.GetDimensions(w, h);
    const uint2 t = id.xy * uint(env.z) + uint2(env.xy);
    if (t.x >= w || t.y >= h) return;
    const float2 q = (float2(t) + 0.5f) / float2(w, h) * 2.0f - 1.0f;
    const float r2 = min(dot(q, q), 1.0f);
    // Past the rim, the horizon there: the bilinear read at it stays clean.
    const float2 qr = dot(q, q) > 1.0f ? normalize(q) : q;
    const float3 d = normalize(float3(2.0f * qr.x, max(1.0f - r2, 0.02f), 2.0f * qr.y));
    float3 L;
    float T, dist;
    march_ray(cam_pos, d, 0.5f, 28.0f, 48.0f, false, L, T, dist);
    u_env[t] = float4(sky_view(d) * T + L, 1.0f);
}

// --- the cloud-shadow map (ADR-005 C2) -------------------------------------
//
// Transmittance of the key light through the cloud layer, top-down, indexed
// in the plane of the cloud BASE: a texel is the point where a ray towards
// the light leaves the bottom of the layer. A ground point P finds its texel
// by sliding along the light onto that plane, P.xz + l.xz (base - P.y) / l.y,
// so one map serves every height of terrain.
//
// It must FADE as a cloud crosses a point, never step, and three things
// make it:
//  - the texel grid RIDES WITH THE CLOUDS (clouds.cpp snaps the map's centre
//    in the clouds' own frame), so a cloud's edge keeps its texels and a
//    ground point slides smoothly across them, and so last frame's map is
//    this one moved by a whole number of texels: a history with no resampling;
//  - the march is JITTERED and its optical depth averaged over frames
//    (cs_shadow). At fixed samples a low sun's steps are 300 m apart, and a
//    cloud came in a slab at a time, each opaque at once. The DEPTH is
//    averaged and not the transmittance: a thin cloud hit by one frame in
//    three is then thin cloud, not a third of a hole;
//  - the light is not a point. cs_shadow_blur spreads the map by the sun's
//    disc through the layer's height, which grows as 1 / sin(elevation)
//    across the light and 1 / sin^2 along it -- so however fast a low sun
//    sweeps the shadows over the ground, their edges take as long to pass --
//    and by a softness of its own (archetypes.json clouds.shadow_soft).
[numthreads(8, 8, 1)]
void cs_shadow(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(shadow_map.w);
    if (id.x >= n || id.y >= n) return;
    const float3 kd = normalize(float3(key_dir.x, max(key_dir.y, kCloudMinY), key_dir.z));
    const float2 xz = shadow_map.xy + ((float2(id.xy) + 0.5f) / float(n) * 2.0f - 1.0f) * shadow_map.z;
    const float3 start = float3(xz.x, base_alt, xz.y);
    // Through the layer as tall as the weather makes it (the map varies the
    // type by up to 0.15), not always the 8 km a cumulonimbus would need.
    const float len = min(type_top(saturate(cloud_type + 0.15f)) / kd.y, 12000.0f);
    const float dt = len / float(SHADOW_STEPS);
    const float j = frac(ign(float2(id.xy)) + shadow_hist.w * 0.61803399f);
    // BIOMES_CLOUDS_DBG=4: the shaped field's PEAK along the ray, before the
    // coverage threshold -- the distribution the threshold has to cut, read
    // back as percentiles in the shot report.
    const bool peak_dbg = pad0 > 3.5f && pad0 < 4.5f;
    float tau = 0.0f, peak = 0.0f;
    [loop] for (int s = 0; s < SHADOW_STEPS; ++s) {
        const float3 p = start + kd * ((float(s) + j) * dt);
        const float4 wx = weather_at(p);
        if (peak_dbg) {
            const float alt = altitude_of(p) - base_alt;
            const float hf = alt / type_top(wx.g);
            if (hf <= 0.0f || hf >= 1.0f) continue;
            const float3 q = p - float3(drift.x, 0.0f, drift.y) - float3(wind_dir.x, 0.0f, wind_dir.y) * (shear * hf);
            const float4 b = g_base.SampleLevel(g_wrap, float3(q.x, alt, q.z) / base_scale, 0);
            const float low = b.g * 0.625f + b.b * 0.25f + b.a * 0.125f;
            peak = max(peak, saturate(remap(b.r, -(1.0f - low), 1.0f, 0.0f, 1.0f)) * height_profile(hf, wx.g));
        } else {
            // WITH the detail erosion, as the clouds are seen: without it the
            // faint fringe the erosion cuts away stood everywhere and cast
            // shadow over every texel of the map.
            tau += cloud_density(p, wx, kDensShadow) * dt;
        }
    }
    // No more than nothing gets through: past this a deep cloud's depth would
    // only take longer to forget.
    tau = peak_dbg ? -log(max(peak, 1e-4f)) : min(tau * sigma, 12.0f);
    const int2 h = int2(id.xy) + int2(shadow_hist.xy);
    if (shadow_hist.z < 1.0f && all(h >= 0) && all(h < int(n))) {
        const float old = shadow_blur_w.z > 0.5f ? g_tau1[h] : g_tau0[h];
        tau = lerp(old, tau, shadow_hist.z);
    }
    if (shadow_blur_w.z > 0.5f) u_tau0[id.xy] = tau;
    else                        u_tau1[id.xy] = tau;
}

// One Gaussian of standard deviation `s` metres along `axis`, 25 taps to 2.5 s.
// The key light's DIRECT beam and nothing else: there was once a floor of 10%
// "for light scattered through", but the composite multiplies the direct
// target -- a beam that casts sharp shadows -- so the badlands lay in plain
// sun under a closed storm. What a cloud scatters through comes out DIFFUSE,
// and the overcast sky term (fill_light) already stands for it.
float shadow_tap(int pass_, float2 uv) {
    // The TRANSMITTANCE is what a wide light averages, so exp comes first.
    if (pass_ == 1) return g_shadow_tmp.SampleLevel(g_clamp, uv, 0);
    return exp(-(shadow_blur_w.z > 0.5f ? g_tau0.SampleLevel(g_clamp, uv, 0) : g_tau1.SampleLevel(g_clamp, uv, 0)));
}
float shadow_gauss(int pass_, float2 uv, float2 axis, float s) {
    const float2 du = axis * (s * 2.5f / 12.0f / (2.0f * shadow_map.z));
    float sum = 0.0f, w = 0.0f;
    [loop] for (int k = -12; k <= 12; ++k) {
        const float x = float(k) * 2.5f / 12.0f;
        const float g = exp(-0.5f * x * x);
        sum += g * shadow_tap(pass_, uv + du * float(k));
        w += g;
    }
    return sum / w;
}
[numthreads(8, 8, 1)]
void cs_shadow_along(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(shadow_map.w);
    if (id.x >= n || id.y >= n) return;
    u_shadow_tmp[id.xy] = shadow_gauss(0, (float2(id.xy) + 0.5f) / float(n), shadow_axis.xy, shadow_blur_w.x);
}
[numthreads(8, 8, 1)]
void cs_shadow_across(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(shadow_map.w);
    if (id.x >= n || id.y >= n) return;
    u_shadow[id.xy] = shadow_gauss(1, (float2(id.xy) + 0.5f) / float(n), float2(-shadow_axis.y, shadow_axis.x), shadow_blur_w.y);
}

// --- temporal ---------------------------------------------------------------

[numthreads(8, 8, 1)]
void cs_temporal(uint3 id : SV_DispatchThreadID) {
    // At TWICE the march's resolution each way below full quality (sub.z):
    // each frame marches one of the four finer pixels under every march pixel,
    // so a still sky is resolved at the finer size after four frames for a
    // quarter of its cost, and a moving one falls back to the march's own
    // softness only where its history is refused.
    if (id.x >= uint(hist_res.x) || id.y >= uint(hist_res.y)) return;
    const int2 p = int2(id.xy);
    const int up = int(sub.z);
    const int2 rp = min(p / up, int2(res) - 1);
    const bool fresh = up == 1 || all(p - (p / up) * up == int2(sub.xy * float(up)));
    const float2 uv = (float2(p) + 0.5f) * hist_res.zw;
    const float4 cur = fresh ? g_raw[rp] : g_raw.SampleLevel(g_clamp, uv - (sub.xy - 0.5f) * inv_res, 0);
    const float dist = g_raw_dist[rp];
    float4 outc = cur;
    if (history_valid > 0.5f) {
        const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
        const float4 hp = mul(float4(ndc, 1.0f, 1.0f), inv_view_proj);
        const float3 d = normalize(hp.xyz / hp.w);
        const float3 wp = cam_pos + d * (dist > 0.0f ? dist * 1000.0f : 30000.0f);
        const float4 pc = mul(float4(wp, 1.0f), prev_view_proj);
        if (pc.w > 0.0f) {
            const float2 pn = pc.xy / pc.w;
            const float2 puv = float2(pn.x * 0.5f + 0.5f, 0.5f - pn.y * 0.5f);
            if (all(puv >= 0.0f) && all(puv <= 1.0f)) {
                const float4 hist = prev_index == 0u ? g_hist0.SampleLevel(g_clamp, puv, 0)
                                                     : g_hist1.SampleLevel(g_clamp, puv, 0);
                float4 lo = cur, hi = cur;
                [unroll] for (int y = -1; y <= 1; ++y)
                [unroll] for (int x = -1; x <= 1; ++x) {
                    const float4 s = g_raw[clamp(rp + int2(x, y), int2(0, 0), int2(res) - 1)];
                    lo = min(lo, s);
                    hi = max(hi, s);
                }
                outc = lerp(clamp(hist, lo, hi), cur, up == 1 ? 0.12f : (fresh ? 0.35f : 0.03f));
            }
        }
    }
    if (prev_index == 0u) { u_hist1[p] = outc; u_hdist1[p] = dist; }
    else                  { u_hist0[p] = outc; u_hdist0[p] = dist; }
    u_out[p] = outc;
    u_out_dist[p] = dist;
}
