// ---------------------------------------------------------------------------
// The building's surface cache (docs/adr-012). PHASE 0 FILLS IT WITH A
// CONSTANT and nothing more: at 1.0 the sample in build.hlsl is the identity,
// so the picture is what it is with the cache off, and any other value is the
// MUTANT --build-test uses to prove the sample is really in the shading path.
//
// Phase 1 replaces this pass with the one that traces. It is a pass of its
// own now so that there is one to replace.
// ---------------------------------------------------------------------------
cbuffer LmConstants : register(b0) {
    uint  lm_w, lm_h;
    float lm_fill;
    float lm_pad;
};

RWTexture2D<float4> u_lm : register(u0);

[numthreads(16, 16, 1)]
void cs_lm_fill(uint3 id : SV_DispatchThreadID) {
    if (id.x >= lm_w || id.y >= lm_h) return;
    u_lm[id.xy] = float4(lm_fill, lm_fill, lm_fill, 1.0f);
}
