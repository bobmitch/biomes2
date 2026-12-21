// ---------------------------------------------------------------------------
// THE FAR WAKE (ADR-026 phase 5): a hull's Kelvin wake past the wave
// solver's 128 m window, worked out in closed form along the track it left.
//
// Compiled as C++ AND as HLSL, as water_wave.h is, so --wake-test measures
// the function the sea draws -- against the solver itself, where both reach.
// Presentation only: nothing here feeds a hash, a save or physics.
//
// A hull is a TRACK of crumbs (newest first: the hull itself), each its
// place, the time it was laid and the hull's speed then. A point of the sea
// takes its nearest point on the track (the FOOT): x is how far along the
// track behind the hull that is, y how far aside, and the wake there is the
// one a hull running straight at the foot's speed would leave -- the usual
// way to bend a Kelvin wake round a turn.
//
// The Kelvin wake itself is the far field of a pressure moving over deep
// water, by stationary phase (Lighthill, Waves in Fluids 3.10): inside the
// 19.47 degree wedge two wave systems reach a point, the TRANSVERSE (short
// psi, long waves across the track) and the DIVERGENT (the arms), the
// wavenumber of each k0 sec^2 psi with k0 = g / U^2, the amplitude falling as
// 1 / sqrt(k0 r) and capped at the cusp, where the two meet. Each system is
// weighted by the hull's own footprint at its wavenumber (a long hull makes
// few short waves), damped by its age as the solver damps, and cut where the
// solver's coarse window cuts (kmax). One gain, `C`, scales the whole -- set
// so the far wake meets the solver's wake where they overlap (--wake-test).
// ---------------------------------------------------------------------------
#ifndef ENGINE_FAR_WAKE_H
#define ENGINE_FAR_WAKE_H

#ifdef __cplusplus
#include <cmath>
#define FW_FN inline
#define FW_OUT_F float&
struct fw_float4 { float x, y, z, w; };
#define FW_F4 fw_float4
inline float fw_sat(float a) { return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a); }
inline float fw_sstep(float a, float b, float x) { const float t = fw_sat((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
#define fw_sqrt std::sqrt
#define fw_exp std::exp
#define fw_cos std::cos
#define fw_sin std::sin
#define fw_abs std::fabs
#define fw_min(a, b) ((a) < (b) ? (a) : (b))
#define fw_max(a, b) ((a) > (b) ? (a) : (b))
#else
#define FW_FN
#define FW_OUT_F out float
#define FW_F4 float4
#define fw_sat saturate
#define fw_sstep smoothstep
#define fw_sqrt sqrt
#define fw_exp exp
#define fw_cos cos
#define fw_sin sin
#define fw_abs abs
#define fw_min min
#define fw_max max
#endif

#define FW_MAX_HULLS 4
#define FW_CRUMBS 64
#define FW_HEADER 3
// The buffer: [0] (hulls, crumbs a hull, now s, gain C), [1] (slick gain,
// slick_s, damp0 1/s, damp_short), [2] (kmax 1/m, spread m^2/s, 0, 0); then
// per hull (along, across, pressure m, crumbs), its box (min x, min z, max
// x, max z, the wedge included) and FW_CRUMBS crumbs (x, z, laid at s, U).
#define FW_HULL_STRIDE (2 + FW_CRUMBS)
#define FW_FLOAT4S (FW_HEADER + FW_MAX_HULLS * FW_HULL_STRIDE)

// The wedge's half angle: tan = 1 / sqrt(8).
#define FW_CUSP 0.35355339f

// The wave height x metres behind and y aside (y >= 0) of a hull al x ac
// pressing P at U, `age` seconds after it passed; gx, gy its slope along x
// (behind) and y (aside).
FW_FN float fw_kelvin(float x, float y, float U, float al, float ac, float P, float age, float damp0, float dshort,
                      float kmax, float C, float track, FW_OUT_F gx, FW_OUT_F gy) {
    gx = 0.0f;
    gy = 0.0f;
    if (x < 0.5f * al || U < 0.3f || P <= 0.0f) return 0.0f;
    // The arms stand inside Kelvin's 19.5 degrees, and closer in the faster
    // the hull goes for its length (Rabaud & Moisy 2013: a hull makes few of
    // the short waves at the cusp, and the band cuts the rest), so the
    // pattern is drawn as if y were `narrow` times as far aside, growing
    // with the Froude number on the hull's length -- fitted to the solver's
    // own field at two speeds (--wake-test), with the cusp's softness below.
    const float narrow = fw_min(fw_max(1.0f + 0.3f * U / fw_sqrt(9.81f * 2.0f * al), 1.05f), 1.5f);
    y *= narrow;
    const float r = fw_sqrt(x * x + y * y);
    const float c = x / r, s = y / r;
    const float tanth = y / x;
    // Past the cusp no wave stands; the two systems' meeting fades out over a
    // few degrees rather than stopping at a line.
    const float past = fw_max(tanth - FW_CUSP, 0.0f) / 0.065f;
    const float edge = fw_exp(-past * past);
    if (edge < 0.001f) return 0.0f;
    const float tc = fw_min(tanth, FW_CUSP * 0.999f);
    const float disc = fw_sqrt(fw_max(1.0f - 8.0f * tc * tc, 0.0f));
    const float k0 = 9.81f / (U * U);
    float h = 0.0f;
    for (int j = 0; j < 2; ++j) {
        // tan|psi|: the transverse system (rationalised, so it holds at the
        // track itself) and the divergent one.
        const float t = j == 0 ? 2.0f * tc / (1.0f + disc) : fw_min((1.0f + disc) / fw_max(4.0f * tc, 1e-4f), 30.0f);
        const float S2 = 1.0f + t * t, S = fw_sqrt(S2);
        const float cp = 1.0f / S, sp = -t / S;   // psi is negative: the wave runs back and out
        const float g = S * (c - t * s);          // the phase, over k0 r
        const float gpp = S2 * S * (c - 4.0f * t * s);
        const float k = k0 * S2;
        const float hull = fw_exp(-k * k * (al * al * cp * cp + ac * ac * sp * sp) / 16.0f);
        const float band = kmax > 0.0f ? 1.0f - fw_sstep(0.8f * kmax, kmax, k) : 1.0f;
        const float damp = fw_exp(-age * (damp0 + dshort * k * k));
        // A wave here was made where the hull was x / (1 - cos^2 psi / 2)
        // back (its energy runs at half its speed, against the water's
        // passing): twice as far for the transverse waves, about as far for
        // the arms. Past the track's own start, the hull had not been there.
        const float made = x / (1.0f - 0.5f * cp * cp);
        const float made_k = fw_sat((track - made) / (0.1f * made + 4.0f));
        // The cusp's 1 / sqrt(|g''|) capped where the solver's arms stand,
        // about four times the transverse waves beside them.
        // A pressure presses DOWN: the wake's first trough is behind the
        // hull, hence the sign.
        const float amp = -C * P * al * ac * k0 * k0 * S2 * S2 * hull * band * damp * made_k * 2.5066283f /
                          fw_sqrt(k0 * r * fw_max(fw_abs(gpp), 0.65f));
        // Stationary phase's quarter turn, its sign against g'' (this
        // integral's convention: the solver's waves are the reference).
        const float ph = k0 * r * g + (gpp >= 0.0f ? -0.7853982f : 0.7853982f);
        const float cph = fw_cos(ph), sph = fw_sin(ph);
        h += amp * cph;
        gx += -amp * sph * k * cp;
        gy += -amp * sph * k * sp;
    }
    const float close_in = fw_sstep(0.5f * al, 2.0f * al, x);
    gx *= edge * close_in;
    gy *= edge * close_in * narrow;
    return h * edge * close_in;
}

// The slick it left: the lane where the wind's ripples were flattened,
// spreading as the solver spreads it and fading over slick_s.
FW_FN float fw_slick(float x, float y, float ac, float age, float slick_s, float spread, float S0) {
    if (x <= 0.0f || S0 <= 0.0f) return 0.0f;
    const float w0 = 0.25f * ac * ac;
    const float s2 = w0 + 2.0f * spread * age;
    return S0 * fw_exp(-age / fw_max(slick_s, 0.1f)) * fw_sqrt(w0 / s2) * fw_exp(-0.5f * y * y / s2);
}

// THE SEA'S QUESTION: every hull's far wake at (px, pz) -- height, slope
// along x and z, and the slick -- read from the buffer (a StructuredBuffer
// in HLSL, an array in C++).
#ifdef __cplusplus
#define FW_BUF_ARG , const fw_float4* fw_buf
#define FW_BUF_PASS , fw_buf
#define FW_READ(i) fw_buf[i]
#else
#define FW_BUF_ARG
#define FW_BUF_PASS
#define FW_READ(i) g_far_wake[i]
#endif

FW_FN float fw_far(float px, float pz, FW_OUT_F dhdx, FW_OUT_F dhdz, FW_OUT_F slick FW_BUF_ARG) {
    dhdx = 0.0f;
    dhdz = 0.0f;
    slick = 0.0f;
    const FW_F4 h0 = FW_READ(0);
    const int nh = int(h0.x);
    if (nh <= 0) return 0.0f;
    const FW_F4 h1 = FW_READ(1);
    const FW_F4 h2 = FW_READ(2);
    float h = 0.0f;
    for (int hi = 0; hi < nh; ++hi) {
        const int base = FW_HEADER + hi * FW_HULL_STRIDE;
        const FW_F4 hd = FW_READ(base);
        const FW_F4 bb = FW_READ(base + 1);
        if (px < bb.x || pz < bb.y || px > bb.z || pz > bb.w) continue;
        const int n = int(hd.w);
        if (n < 2) continue;
        // The foot: the nearest point of the track, how far along it behind
        // the hull, which way the hull went there, when and how fast.
        float best = 1e30f, s_acc = 0.0f, x = 0.0f, tx = 0.0f, tz = 1.0f, when = 0.0f, U = 0.0f, past_end = 0.0f;
        float fx = 0.0f, fz = 0.0f;
        FW_F4 a = FW_READ(base + 2);
        for (int i = 1; i < n; ++i) {
            const FW_F4 b = FW_READ(base + 2 + i);
            const float sx = b.x - a.x, sz = b.y - a.y;   // newer to older
            const float L2 = sx * sx + sz * sz;
            if (L2 > 1e-6f) {
                const float L = fw_sqrt(L2);
                const float raw = ((px - a.x) * sx + (pz - a.y) * sz) / L2;
                const float u = fw_sat(raw);
                const float qx = a.x + sx * u, qz = a.y + sz * u;
                const float d2 = (qx - px) * (qx - px) + (qz - pz) * (qz - pz);
                if (d2 < best) {
                    best = d2;
                    x = s_acc + u * L;
                    tx = -sx / L;
                    tz = -sz / L;
                    fx = qx;
                    fz = qz;
                    when = a.z + (b.z - a.z) * u;
                    U = a.w + (b.w - a.w) * u;
                    past_end = i == n - 1 ? fw_max(raw - 1.0f, 0.0f) * L : 0.0f;
                }
                s_acc += L;
            }
            a = b;
        }
        if (x <= 0.0f) continue;
        const float y = fw_sqrt(best);
        // The frame at the foot: behind is against the travel, aside towards
        // the point (square to the track, or nearly: the foot is nearest).
        float ux = -tz, uz = tx;
        if ((px - fx) * ux + (pz - fz) * uz < 0.0f) { ux = -ux; uz = -uz; }
        const float age = h0.z - when;
        float gx, gy;
        const float hk = fw_kelvin(x, y, U, hd.x, hd.y, hd.z, age, h1.z, h1.w, h2.x, h0.w, s_acc, gx, gy);
        const float fade = fw_exp(-past_end / 8.0f);
        h += hk * fade;
        dhdx += (gx * -tx + gy * ux) * fade;
        dhdz += (gx * -tz + gy * uz) * fade;
        slick += fw_slick(x, y, hd.y, age, h1.y, h2.y, h1.x) * fade;
    }
    return h;
}

#endif  // ENGINE_FAR_WAKE_H
