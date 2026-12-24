// ---------------------------------------------------------------------------
// How one hair fibre scatters light (docs/adr-029), compiled as C++ AND HLSL
// like water_wave.h: hair_shade.hlsl evaluates it per strand point, and
// groom.cpp integrates the SAME lobes over the sphere for the averages dual
// scattering wants, so a hair's multiple scattering can never belong to a
// different fibre than its highlights do.
//
// Marschner's three paths (2003): R off the cuticle, TT through the fibre, TRT
// back off its far wall. Longitudinal lobes are Gaussians in sin(theta) and R's
// azimuthal lobe is Karis's (2016); TT's and TRT's attenuations are Tafuri's
// (2019), exact at one offset across the fibre: h = 0 and h = sqrt(3) / 2.
//
// hb_lobes gives each path's geometry once; a colour channel's answer is then
//     r + tt exp(-sigma path_tt) + trt exp(-sigma path_trt)
// with sigma the absorption per fibre radius. It is per steradian, to be
// multiplied by cos(theta_i) and the light's illuminance.
// ---------------------------------------------------------------------------
#ifndef ENGINE_HAIR_BSDF_H
#define ENGINE_HAIR_BSDF_H

#ifdef __cplusplus
#include <cmath>
#define HB_FN inline
inline float hb_exp(float x) { return std::exp(x); }
inline float hb_sqrt(float x) { return std::sqrt(x); }
inline float hb_max(float a, float b) { return a > b ? a : b; }
inline float hb_min(float a, float b) { return a < b ? a : b; }
#else
#define HB_FN
#define hb_exp exp
#define hb_sqrt sqrt
#define hb_max max
#define hb_min min
#endif

struct HbLobes {
    float r, tt, trt;
    float path_tt, path_trt;
};

HB_FN float hb_gauss(float b, float x) {
    return hb_exp(-0.5f * x * x / (b * b)) / (2.5066283f * b);
}

// Keratin, eta 1.55: F0 = ((1 - 1.55) / (1 + 1.55))^2.
HB_FN float hb_fresnel(float c) {
    const float k = 1.0f - hb_min(hb_max(c, 0.0f), 1.0f);
    const float k2 = k * k;
    return 0.0465f + 0.9535f * k2 * k2 * k;
}

// sin_i, sin_o: the light's and the eye's elevation over the plane across the
// fibre. cos_phi: the azimuth between them (1 the same side, -1 the light
// behind). beta: the longitudinal width (radians, about roughness squared);
// `widen` a variance added to it (light already scattered by other hairs).
// shift: the cuticle's tilt. smooth: 0..1, how sharp the azimuthal lobes are.
HB_FN HbLobes hb_lobes(float sin_i, float sin_o, float cos_phi, float beta, float widen, float shift,
                       float smoothness) {
    HbLobes o;
    const float cos_i = hb_sqrt(hb_max(1.0f - sin_i * sin_i, 0.0f));
    const float cos_o = hb_sqrt(hb_max(1.0f - sin_o * sin_o, 0.0f));
    // theta_d, half the difference of the two elevations.
    const float cos_dif = hb_min(hb_max(cos_i * cos_o + sin_i * sin_o, -1.0f), 1.0f);
    const float cos_d = hb_max(hb_sqrt(0.5f + 0.5f * cos_dif), 0.05f);
    const float sin_d2 = 1.0f - cos_d * cos_d;
    const float cos_half = hb_sqrt(hb_max(0.5f + 0.5f * cos_phi, 0.0f));
    const float s = sin_i + sin_o;
    const float br = hb_sqrt(beta * beta + widen);
    const float btt = hb_sqrt(0.25f * beta * beta + widen);
    const float btrt = hb_sqrt(4.0f * beta * beta + widen);
    // Refraction along the fibre, and Bravais's index across it.
    const float cos_t = hb_sqrt(hb_max(1.0f - sin_d2 / (1.55f * 1.55f), 0.05f));
    const float eta = 1.19f / cos_d + 0.36f * cos_d;

    o.r = hb_gauss(br, s + 2.0f * shift) * 0.25f * cos_half * hb_fresnel(cos_d * cos_half);

    const float ft = 1.0f - hb_fresnel(cos_d);
    const float k = 1.0f + 3.4f * smoothness;     // Karis's 3.65 at a smooth fibre's 0.78
    // exp(-k (cos phi + 1)) over its own integral, 2 pi I0(k) exp(-k).
    const float i0e = (1.0f + 0.125f / k + 0.0703125f / (k * k)) / hb_sqrt(6.2831853f * k);
    o.tt = hb_gauss(btt, s - shift) * ft * ft * hb_exp(-k * (cos_phi + 1.0f)) / (6.2831853f * i0e);
    o.path_tt = 2.0f / cos_t;

    const float fr = hb_fresnel(cos_d * 0.5f);
    const float sr = hb_min(hb_max(1.5f * smoothness, 0.25f), 1.0f);
    const float sin_g = 0.8660254f / eta;
    const float cos_g = hb_sqrt(hb_max(1.0f - sin_g * sin_g, 0.0f));
    o.trt = hb_gauss(btrt, s - 4.0f * shift) * (1.0f - fr) * (1.0f - fr) * fr * sr *
            hb_exp(sr * (17.0f * cos_phi - 16.78f));
    o.path_trt = 4.0f * cos_g / cos_t;
    return o;
}

HB_FN float hb_channel(HbLobes l, float sigma) {
    return l.r + l.tt * hb_exp(-sigma * l.path_tt) + l.trt * hb_exp(-sigma * l.path_trt);
}

#endif  // ENGINE_HAIR_BSDF_H
