// ---------------------------------------------------------------------------
// THE LEAF MASKS, baked once at startup (TreeRenderer::bake_leaf_mask).
//
// The trees' depth prepass and their first shadow cascade test every leaf
// fragment against the procedural pattern in leaf.hlsli -- a hashed leaf per
// grid cell in two layers, or two octaves of value noise for the far
// clusters -- once per card layer, and a crown is many layers deep. Measured
// on the bob1 hut view at 4K, that arithmetic was ~75% of the prepass: with a
// cheap pattern that kept the holes it fell 1.37 -> 0.36 ms (LOD 0) and
// 1.77 -> 0.48 (LOD 1) at nearly the same fragment count.
//
// So the SAME functions run here, once per texel, into a Texture2DArray the
// draws sample instead: layer = category x kLeafVariants + variant, the
// category broad leaves (0), a willow's narrow leaves (1), a fir or spruce
// frond (2) or a pine tuft (3) -- leaf.hlsli's needle sprays.
//   R  the near leaves (leaf_coverage_sharp), no rim (the draw applies it)
//   G  the cluster field leaf_cluster cuts at its threshold, uncut; for the
//      needle sprays their SILHOUETTE, so a far card keeps a frond's shape
//   B  A  a needle's normal tilt across the card, u and v (0.5 flat): a
//      needle is round, which is what makes a spray read as needles and not
//      as a cut-out (trees.hlsl mesh_pixel); flat for the broad leaves
// Each mip is baked from the function itself, supersampled over the texel's
// footprint, so a minified card averages the real pattern rather than a
// filtered copy of a filtered copy.
// ---------------------------------------------------------------------------
#define LEAF_NEEDLE_SPRAYS 1
#include "engine/render/shaders/leaf.hlsli"

cbuffer Bake : register(b0) {
    uint size;       // this mip's width and height
    uint samples;    // per axis, over a texel
    uint variants;   // per category
    uint pad;
};

RWTexture2DArray<float4> u_mask : register(u0);

[numthreads(8, 8, 1)]
void cs_bake(uint3 id : SV_DispatchThreadID) {
    if (id.x >= size || id.y >= size) return;
    const uint layer = id.z;
    const uint cat = layer / variants;
    const uint var = layer % variants;
    const float seed = (float(var) + 0.5f) / float(variants);
    const float narrow = cat == 1u ? 1.0f : 0.0f;
    const float2 o = float2(seed * 13.7f, seed * 29.3f);
    float r = 0.0f, g = 0.0f, cw = 0.0f;
    float2 nn = float2(0.0f, 0.0f);
    const float inv = 1.0f / float(samples);
    const float aa = 0.5f / (float(size) * float(samples));
    for (uint sy = 0; sy < samples; ++sy) {
        for (uint sx = 0; sx < samples; ++sx) {
            const float2 uv = (float2(id.xy) + (float2(sx, sy) + 0.5f) * inv) / float(size);
            if (cat >= 2u) {
                const NeedleHit h = needle_spray(uv, seed, cat == 3u ? 1.0f : 0.0f, aa);
                r += h.cov;
                g += h.env;
                nn += h.n * h.cov;
                cw += h.cov;
            } else {
                r += leaf_coverage_sharp(uv, 1.0f, seed, 0.0f, narrow);
                g += 0.65f * vnoise(uv * 3.2f + o) + 0.35f * vnoise(uv * 6.5f + o.yx + 7.0f);
            }
        }
    }
    const float n = float(samples * samples);
    // The normal where the needles are, averaged over the texel's needles
    // (not its gaps), so a minified spray tends to flat rather than to noise.
    nn = cw > 1e-4f ? nn / cw * saturate(cw / n * 2.0f) : nn;
    u_mask[uint3(id.xy, layer)] = float4(r / n, g / n, nn.x * 0.5f + 0.5f, nn.y * 0.5f + 0.5f);
}
