// ---------------------------------------------------------------------------
// The exploration fog's optical depth along a ray (haze.hlsli has the rest of
// it): split out so the atmosphere's aerial pass can weigh the fog's light
// along its slices for the haze's terrain shadow. The includer declares
// hfog_a and hfog_b as haze.hlsli documents them.
// ---------------------------------------------------------------------------
#ifndef HFOG_TAU_HLSLI
#define HFOG_TAU_HLSLI

// One layer's optical depth from height h0 above the base along a ray whose
// height changes by dy a metre, over t metres. Below the base the layer is
// as dense as at it (the base is a floor, not a mirror).
float hfog_layer(float s0, float H, float h0, float dy, float t) {
    if (s0 <= 0.0f) return 0.0f;
    h0 = max(h0, 0.0f);
    // The stretch above the base, and the stretch (if any) under it.
    float t_above = t, t_below = 0.0f;
    if (dy < 0.0f) {
        const float tb = h0 / -dy;
        if (tb < t) { t_above = tb; t_below = t - tb; }
    }
    float tau;
    if (abs(dy) < 1e-5f) {
        tau = s0 * exp(-h0 / H) * t_above;
    } else {
        const float h1 = max(h0 + dy * t_above, 0.0f);
        tau = s0 * H / dy * (exp(-h0 / H) - exp(-h1 / H));
    }
    return tau + s0 * t_below;
}

float hfog_tau(float3 o, float3 d, float t) {
    if (hfog_b.w < 0.5f) return 0.0f;
    const float h0 = o.y - hfog_b.z;
    return hfog_layer(hfog_a.x, hfog_a.y, h0, d.y, t) + hfog_layer(hfog_a.z, hfog_a.w, h0, d.y, t) +
           hfog_layer(hfog_b.x, hfog_b.y, h0, d.y, t);
}

#endif
