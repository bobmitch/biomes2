// ---------------------------------------------------------------------------
// WHERE A CREST BREAKS, for the two shaders that ask: the foam history
// (whitecaps.hlsl), which lays the foam a crest leaves behind it, and the
// sea (water.hlsl), which draws the crest that is breaking now.
//
// A crest breaks where the trains' throw FOLDS: its Jacobian falls under a
// threshold the wind sets, measured by --sea-report 3b (the J at the share of
// sea Monahan's fit calls whitecap): 0.63 at 4 m/s to 0.84 at 20, and `jt`
// is a quadratic through it. None under ~3 m/s, all of it by 6.
//
// Not every crest that could break does. `lot` is a slow noise carried
// downwind that raises and lowers the threshold: with one threshold
// everywhere every crest of the 32 trains broke alike, and from a hill the
// sea was dotted with the same white oval at an even spacing.
// ---------------------------------------------------------------------------
#ifndef WHITECAP_HLSLI
#define WHITECAP_HLSLI

float whitecap_lot(float2 p, float2 drift) {
    const float2 q = p - 0.5f * drift;
    return 0.6f * wind_vnoise2(q.x / 47.0f, q.y / 47.0f) + 0.4f * wind_vnoise2(q.x / 13.0f + 5.3f, q.y / 13.0f - 2.7f);
}

// U the wind here, m/s; jac the Jacobian; 0..1.
float whitecap_break(float jac, float U, float lot) {
    U = min(U, 22.0f);
    const float jt = 0.527f + 0.0279f * U - 0.000623f * U * U + (lot - 0.62f) * 0.34f;
    return saturate((jt - jac) / 0.10f) * saturate((U - 3.0f) / 3.0f);
}

#endif
