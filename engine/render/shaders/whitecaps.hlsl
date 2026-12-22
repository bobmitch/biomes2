// ---------------------------------------------------------------------------
// The whitecaps' HISTORY (engine/render/whitecaps.h): the foam breaking
// crests leave behind them, kept where it was laid and fading over a few
// seconds. A crest runs on at ten metres a second and its foam does not, so
// this cannot be worked out from the wave at a point now; without it a
// whitecap was a white patch riding its crest.
//
// 1024^2 texels of half a metre round the camera, stored TOROIDALLY (world
// texel w at w & 1023), a quarter of the rows a frame. A texel that has just
// scrolled in, or a map that starts over, is integrated BACKWARD over the
// last few seconds from the wave functions themselves -- the sea is a pure
// function of the clock -- so there is never an edge and a still has its
// trails.
// ---------------------------------------------------------------------------
#include "engine/render/water_wave.h"
#include "engine/render/shaders/wind.hlsli"
#include "engine/render/shaders/whitecap.hlsli"

cbuffer WhitecapConstants : register(b0) {
    float4 wave_amp[WW_WAVES / 4];
    float  steep_q;     // ww_local's Q in deep water
    float  time;
    float  dt;          // since these rows were last updated
    float  tau;         // the foam's e-folding time, s
    int2   lo;          // the window's low corner, in texels
    int2   lo_prev;     // ... when these rows were last updated
    float4 wind_v;
    float2 wind_drift;
    float  roughness;   // the wind the sea is developed for, over 20 m/s
    uint   prime;       // 1: nothing kept
    uint   row0;        // the first row of this frame's quarter
    float  texel;
    float2 pad;
};

RWTexture2D<float> u_foam : register(u0);

float jacobian(float2 p, float t) {
    float jxx = 1.0f, jxz = 0.0f, jzz = 1.0f;
    [loop] for (int i = 0; i < WW_WAVES; ++i) {
        const float a = wave_amp[i >> 2][i & 3];
        if (a <= 0.0f) continue;
        const float2 d = float2(ww_dir_x[i], ww_dir_z[i]);
        const float k = 6.2831853f / ww_wavelengths[i];
        const float g = steep_q * k * a * sin(k * dot(d, p) - ww_angular_speed(k) * t);
        jxx -= g * d.x * d.x;
        jxz -= g * d.x * d.y;
        jzz -= g * d.y * d.y;
    }
    return jxx * jzz - jxz * jxz;
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    const int2 slot = int2(id.x, id.y + row0);
    // The world texel this slot holds now.
    const int2 w = lo + ((slot - lo) & 1023);
    const float2 p = (float2(w) + 0.5f) * texel;
    const float U = lerp(roughness * 20.0f, wind_v.z * wind_gust(p, wind_v, wind_drift, time), 0.5f);
    if (U <= 3.0f) { u_foam[slot] = 0.0f; return; }
    const float lot = whitecap_lot(p, wind_drift);
    float f = whitecap_break(jacobian(p, time), U, lot);
    const int2 was = w - lo_prev;
    if (prime != 0u || any(was < 0) || any(was > 1023)) {
        [loop] for (int k = 1; k <= 10; ++k) {
            const float back = 0.45f * float(k);
            f = max(f, whitecap_break(jacobian(p, time - back), U, lot) * exp(-back / tau));
        }
    } else {
        f = max(f, u_foam[slot] * exp(-dt / tau));
    }
    u_foam[slot] = f;
}
