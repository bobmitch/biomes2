// ---------------------------------------------------------------------------
// Shared by the trees and the ground cover: hashes, value noise, the
// screen-door dither, and the procedural leaf pattern a card is cut from.
// One copy, so a bush's leaves and a tree's are the same leaves.
// ---------------------------------------------------------------------------
#ifndef ENGINE_LEAF_HLSLI
#define ENGINE_LEAF_HLSLI

// A dither in [0, 1): interleaved gradient noise. A LOD swap and the far
// fade are screen-door fades on it; complementary sides of one threshold
// draw every pixel exactly once, as mesh.hlsl does for terrain chunks.
float dither(float2 px) {
    return frac(52.9829189f * frac(dot(px, float2(0.06711056f, 0.00583715f))));
}

float hash11(float x) {
    uint h = asuint(x) * 0x9E3779B1u;
    h = (h ^ (h >> 15)) * 0x85EBCA77u;
    return float((h ^ (h >> 13)) & 0xFFFFu) / 65535.0f;
}

uint hash2u(float2 c) {
    const uint2 q = uint2(int2(floor(c)) + int2(0x4000, 0x4000));
    uint h = q.x * 0x8da6b343u ^ q.y * 0xd8163841u;
    h = (h ^ (h >> 13)) * 0xcb1ab31fu;
    return h ^ (h >> 16);
}

float hash2(float2 c) {
    return float(hash2u(c) & 0xFFFFu) / 65535.0f;
}

float vnoise(float2 p) {
    const float2 c = floor(p);
    const float2 f = p - c;
    const float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(hash2(c), hash2(c + float2(1, 0)), u.x),
                lerp(hash2(c + float2(0, 1)), hash2(c + float2(1, 1)), u.x), u.y);
}

// A card's leaf coverage in [0, 1], procedural. Broad leaves: a cluster of
// pointed ellipses round a stalk. Needles: a twig with fine strokes off it.
// `blur` widens every edge as the card shrinks on screen, so coverage tends
// to the pattern's average instead of shimmering, and the dithered test then
// keeps that fraction of pixels.
// One layer of small leaves: the card is a grid of `cells` x `cells`, and
// each cell holds one pointed leaf, jittered and turned by its own hash. Only
// the pixel's own cell is tested, so the cost is one leaf per layer whatever
// the count; leaves stay inside their cell, so nothing is cut off at an edge.
// `narrow` stretches them (a willow's).
float leaf_layer(float2 uv, float cells, float seed, float narrow) {
    const float2 g = uv * cells;
    const float2 c = floor(g);
    const float2 f = g - c - 0.5f;
    // One hash, three 10-bit draws. It was three hashes, each three integer
    // multiplies at a quarter of the float rate, and this function runs for
    // every leaf fragment in the depth prepass and the first shadow cascade:
    // tens of millions a frame in a wood at 4K.
    const uint hh = hash2u(c + seed * 97.0f);
    const float h0 = float(hh & 0x3FFu) * (1.0f / 1023.0f);
    const float h1 = float((hh >> 10) & 0x3FFu) * (1.0f / 1023.0f);
    const float h2 = float((hh >> 20) & 0x3FFu) * (1.0f / 1023.0f);
    if (h2 < 0.06f) return 0.0f;   // a few gaps, so a card is not a lattice
    const float ang = h0 * 6.2831853f;
    const float2 d = f - (float2(h1, h2) - 0.5f) * 0.18f;
    const float2 r = float2(d.x * cos(ang) + d.y * sin(ang), -d.x * sin(ang) + d.y * cos(ang));
    const float len = 0.47f;
    const float wid = (narrow > 0.5f ? 0.10f : 0.25f) * (1.0f - 0.55f * saturate(r.x / len + 0.5f));
    const float e = (r.x * r.x) / (len * len) + (r.y * r.y) / (wid * wid);
    return saturate((1.0f - e) / 0.2f);
}

// --- NEEDLE SPRAYS -----------------------------------------------------------
// A conifer's card is a SPRAY: a twig, its side shoots, and needles off every
// one of them. The trees bake it once into the leaf mask (leaf_mask.hlsl) and
// sample it; this is too dear to run per fragment, so only a translation unit
// that defines LEAF_NEEDLE_SPRAYS gets it (the ground cover's bushes keep the
// old twig-and-strokes pattern, which they evaluate per pixel).
//
// It replaced a twig with nine evenly spaced chevron strokes clipped to a
// disc: a ruler drawing, and every card in a crown the same fishbone plate.
//
// Two styles. 0, a fir or spruce FROND: short needles in two ranks along a
// main twig and side twigs that shorten towards its tip. 1, a pine TUFT: a
// leader and a few shoots fanning from the branch end, bare at their base, a
// brush of long needles towards each tip. uv as tree_mesh.cpp lays a card:
// u across, v from the tip (0) to the branch (1). Everything stays inside the
// card's 0.40 rim.
struct NeedleHit {
    float  cov;    // coverage, soft-edged over `aa`
    float  env;    // the spray's silhouette, 0.5 at its edge: the far cards
    float2 n;      // the surface normal's tilt in (u, v): a needle is round
    float  best;
};

float nhash(uint x) {
    uint h = x * 0x9E3779B1u;
    h = (h ^ (h >> 15)) * 0x85EBCA77u;
    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
    return float((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
}

// One twig a -> b, its bark and its needles. `len` the needles' length,
// `ang` their angle forward of the twig (they lean towards b), `spacing` along
// it per side, `wid` a needle's half width at its base, `twig_w` the twig's
// half width, `bare` the share of the twig from a with no needles (a pine
// sheds its old ones). A needle's projected length and angle are jittered,
// which is what a ring of needles round a twig looks like flattened onto a
// card: the ones pointing at the eye are short.
void twig_needles(float2 p, float2 a, float2 b, float len, float ang, float spacing,
                  float wid, float twig_w, float bare, uint key, float aa, inout NeedleHit h) {
    const float2 ab = b - a;
    const float L = max(length(ab), 1e-4f);
    const float2 dir = ab / L;
    const float2 nrm = float2(-dir.y, dir.x);
    const float2 q = p - a;
    const float t = dot(q, dir);
    const float d = dot(q, nrm);
    const float reach = len * 1.15f;
    if (t < -reach || t > L + reach || abs(d) > reach) return;
    const float tc = clamp(t, 0.0f, L);
    const float ds = length(q - dir * tc);
    // The silhouette: as wide as the needles reach where they grow.
    const float fc = tc / L;
    const float prc = smoothstep(bare, bare + 0.15f, fc) * (1.0f - 0.35f * fc);
    const float wenv = max(1.2f * len * prc * sin(ang), twig_w);
    h.env = max(h.env, saturate(1.5f - ds / wenv));
    // The twig itself.
    const float tw = twig_w * (1.0f - 0.45f * fc);
    {
        const float c = saturate((tw + aa - ds) / (2.0f * aa));
        if (c > 0.0f) {
            h.cov = max(h.cov, c);
            if (c >= h.best) { h.best = c; h.n = nrm * clamp(d / max(tw, 1e-4f), -1.0f, 1.0f) * 0.8f; }
        }
    }
    // The needles: on this side of the twig, the three whose base is nearest
    // where a needle through p would start.
    const float s = d >= 0.0f ? 1.0f : -1.0f;
    const float ad = abs(d);
    const float t0 = t - ad * cos(ang) / max(sin(ang), 0.05f);
    const int k = int(floor(t0 / spacing));
    [loop] for (int j = -1; j <= 1; ++j) {
        const int idx = k + j;
        const uint kk = key * 0x2545F491u + uint(idx + 65536) * 2u + (s > 0.0f ? 1u : 0u);
        const float h0 = nhash(kk), h1 = nhash(kk + 0x51u), h2 = nhash(kk + 0xA3u), h3 = nhash(kk + 0xF7u);
        const float tb = (float(idx) + 0.5f + (h0 - 0.5f) * 0.7f) * spacing;
        if (tb < 0.0f || tb > L) continue;
        const float f = tb / L;
        const float pr = smoothstep(bare, bare + 0.15f, f) * (1.0f - 0.35f * f);
        if (pr <= 0.0f) continue;
        const float aj = ang * (0.7f + 0.6f * h1);   // projected: a ring of needles flattened
        const float lj = len * pr * (0.45f + 0.55f * h2);
        const float2 nd = dir * cos(aj) + nrm * (s * sin(aj));
        const float2 np = float2(-nd.y, nd.x);
        const float2 r = p - (a + dir * tb);
        const float along = dot(r, nd);
        if (along < 0.0f || along > lj) continue;
        // A needle bends a little along its length.
        const float across = dot(r, np) - (h3 - 0.5f) * 0.3f * along * along / lj;
        const float w = wid * (1.0f - 0.6f * along / lj);
        const float c = saturate((w + aa - abs(across)) / (2.0f * aa));
        if (c <= 0.0f) continue;
        h.cov = max(h.cov, c);
        if (c >= h.best) { h.best = c; h.n = np * clamp(across / max(w, 1e-4f), -1.0f, 1.0f) * 0.9f; }
    }
}

// A twig that would poke past the card's rim, shortened until it does not.
float2 needle_fit(float2 a, float2 d, float L, float rmax) {
    [loop] for (int i = 0; i < 8 && length(a + d * L - 0.5f) > rmax; ++i) L *= 0.85f;
    return a + d * L;
}

float2 rot2(float2 v, float a) {
    const float c = cos(a), s = sin(a);
    return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

NeedleHit needle_spray(float2 uv, float seed, float style, float aa) {
    NeedleHit h = (NeedleHit)0;
    const uint key = uint(seed * 8191.0f) * 977u + 13u;
    if (style < 0.5f) {
        // A FROND. The main twig in two segments with a small bend.
        const float2 a = float2(0.5f + (nhash(key + 1u) - 0.5f) * 0.06f, 0.92f);
        const float2 m = float2(0.5f + (nhash(key + 2u) - 0.5f) * 0.10f, 0.50f);
        const float2 b = float2(0.5f + (nhash(key + 3u) - 0.5f) * 0.12f, 0.09f);
        const float nl = 0.034f, na = 1.0f, ns = 0.0030f, nw = 0.0017f;
        twig_needles(uv, a, m, nl, na, ns, nw, 0.0055f, 0.0f, key + 10u, aa, h);
        twig_needles(uv, m, b, nl, na, ns, nw, 0.0042f, 0.0f, key + 11u, aa, h);
        // Side twigs, alternating, shortening towards the tip, the longer
        // ones with twigs of their own: a frond is a mat, not a fishbone.
        const int pairs = 10;
        [loop] for (int i = 0; i < 2 * pairs; ++i) {
            const uint ki = key * 31u + uint(i) * 7u + 100u;
            const float side = (i & 1) != 0 ? 1.0f : -1.0f;
            const float f = 0.08f + 0.80f * (float(i >> 1) + 0.5f * float(i & 1) + (nhash(ki) - 0.5f) * 0.4f) / float(pairs);
            const float2 P = f < 0.5f ? lerp(a, m, f * 2.0f) : lerp(m, b, f * 2.0f - 1.0f);
            const float2 md = normalize(f < 0.5f ? m - a : b - m);
            const float ang = side * (0.70f + (nhash(ki + 1u) - 0.5f) * 0.35f);
            const float2 ld = rot2(md, ang);
            const float Ll = 0.34f * pow(saturate(1.0f - f), 0.6f) * (0.8f + 0.35f * nhash(ki + 2u)) + 0.03f;
            const float2 e = needle_fit(P, ld, Ll, 0.38f);
            twig_needles(uv, P, e, nl * 0.9f, na, ns, nw, 0.0030f, 0.0f, ki + 3u, aa, h);
            const float Le = length(e - P);
            if (Le > 0.12f) {
                [loop] for (int j = 0; j < 2; ++j) {
                    const uint kj = ki * 17u + uint(j) * 5u + 40u;
                    const float2 Q = lerp(P, e, 0.30f + 0.32f * float(j) + 0.1f * nhash(kj));
                    const float2 qd = rot2(ld, side * (0.55f + 0.3f * nhash(kj + 1u)));
                    const float2 qe = needle_fit(Q, qd, Le * (0.30f + 0.15f * nhash(kj + 2u)), 0.40f);
                    twig_needles(uv, Q, qe, nl * 0.8f, na, ns, nw, 0.0022f, 0.0f, kj + 3u, aa, h);
                }
            }
        }
    } else {
        // A pine TUFT: the end of a pine branch, a whorl of short shoots
        // round a leader, each a bottlebrush -- bare at its base, clothed in
        // long needles all round towards its tip, which flattened onto the
        // card is needles at every angle and length off both sides. Enough
        // shoots that they overlap into one rounded clump: with four or five
        // the gaps between them read as fingers, a palm's frond.
        const float2 a = float2(0.5f + (nhash(key + 1u) - 0.5f) * 0.06f, 0.86f);
        const float2 up = normalize(float2((nhash(key + 2u) - 0.5f) * 0.2f, -1.0f));
        const float nl = 0.090f, na = 0.80f, ns = 0.0026f, nw = 0.0017f;
        twig_needles(uv, a, needle_fit(a, up, 0.46f, 0.36f), nl, na, ns, nw, 0.0055f, 0.25f, key + 10u, aa, h);
        const int shoots = 9 + int(nhash(key + 4u) * 3.99f);
        [loop] for (int i = 0; i < shoots; ++i) {
            const uint ki = key * 31u + uint(i) * 7u + 100u;
            const float x = (float(i) + 0.5f + (nhash(ki) - 0.5f) * 0.6f) / float(shoots) * 2.0f - 1.0f;
            const float2 sd = rot2(up, x * 1.15f);
            const float2 P = a + up * (0.03f + 0.06f * nhash(ki + 1u));
            const float Ls = (0.20f + 0.20f * (1.0f - x * x)) * (0.85f + 0.3f * nhash(ki + 2u));
            const float2 e = needle_fit(P, sd, Ls, 0.36f);
            twig_needles(uv, P, e, nl * (0.85f + 0.3f * nhash(ki + 3u)), na, ns, nw, 0.0040f, 0.25f, ki + 5u, aa, h);
        }
    }
    return h;
}

float leaf_coverage_sharp(float2 uv, float kind, float seed, float blur, float narrow);

// What leaf_coverage converges to as the card shrinks: the pattern's own
// average fill. The first version only widened the edges with `blur`, which
// DIVIDED coverage towards zero, so every crown thinned out with distance.
float leaf_coverage(float2 uv, float kind, float seed, float blur, float narrow) {
    // A round card: a cluster of leaves, not a square of them.
    const float rim = 1.0f - saturate((length(uv - 0.5f) - 0.40f) / 0.1f);
    const float avg = kind < 1.5f ? 0.55f : 0.5f;
    return rim * lerp(leaf_coverage_sharp(uv, kind, seed, blur, narrow), avg, saturate(blur * 5.0f - 0.25f));
}

// A card's leaves as SOLID CLUSTERS, for once the card is too small for its
// leaves (the lit pass only; trees.hlsl ps_mesh). A few blobs per card from
// value noise seeded by the card, cut at a fixed level -- no dither: the
// screen-fixed dither held the pixels still while the leaves slid under them,
// so TAA threw its history away in motion and distant crowns went to a
// see-through halftone; and every card tested against the SAME screen
// pattern, so overlapping cards kept the same pixels and a crown of a hundred
// cards stayed at one card's 55%. Cut so the share inside the rim is about
// leaf_coverage's own average, 0.55 -- the same fill, placed per card, so
// cards stack as leaves do. Returns a field whose 0.5 level is the edge, so it
// blends with the sharp coverage under the same 0.5 test.
// The shadow casters keep leaf_coverage.
//
// `narrow` cards (a willow's hanging strands: u across, v down the strand)
// get STRANDS instead of blobs -- thin streaks running the card's length,
// across its full width. Round blobs on a tall strand card read as fat
// painted tongues, a different tree from the near one's fine curtain.
float leaf_cluster(float2 uv, float kind, float seed, float narrow) {
    const float2 o = float2(seed * 13.7f, seed * 29.3f);
    if (narrow > 0.5f) {
        // The card IS a strand (three thin ones a branch at both levels,
        // tree_mesh.cpp): a leafy strip down its middle, broken along its
        // length, tapering at the ends. Streaks within a card -- seven of
        // them -- read as hatching, not hanging leaves.
        const float w = 0.26f + 0.08f * vnoise(float2(uv.y * 5.0f, 0.5f) + o);
        const float band = 1.0f - saturate((abs(uv.x - 0.5f) - w) / 0.06f);
        const float ends = saturate(uv.y * 6.0f) * saturate((1.0f - uv.y) * 4.0f);
        const float gaps = vnoise(float2(0.5f, uv.y * 4.5f) + o.yx);
        return band * ends * saturate(0.5f + (gaps - 0.35f) * 8.0f);
    }
#ifdef LEAF_NEEDLE_SPRAYS
    if (kind > 1.5f) {
        // A spray's own silhouette, so a far card keeps a frond's or a
        // tuft's shape instead of becoming a blob.
        const float rim0 = 1.0f - saturate((length(uv - 0.5f) - 0.40f) / 0.1f);
        return rim0 * needle_spray(uv, seed, kind > 2.1f ? 1.0f : 0.0f, 0.004f).env;
    }
#endif
    const float rim = 1.0f - saturate((length(uv - 0.5f) - 0.40f) / 0.1f);
    const float n = 0.65f * vnoise(uv * 3.2f + o) + 0.35f * vnoise(uv * 6.5f + o.yx + 7.0f);
    const float cut = kind < 1.5f ? 0.485f : 0.5f;
    return rim * saturate(0.5f + (n - cut) * 8.0f);
}

float leaf_coverage_sharp(float2 uv, float kind, float seed, float blur, float narrow) {
    if (kind < 1.5f) {
        // Two layers half a cell apart: leaves overlap irregularly, which a
        // single grid never does. 0.2 m leaves on a 1 m card at 7 cells.
        const float a0 = leaf_layer(uv, 7.0f, seed, narrow);
        const float a1 = leaf_layer(uv + 0.5f / 7.0f, 7.0f, seed + 0.37f, narrow);
        return max(a0, a1);
    }
#ifdef LEAF_NEEDLE_SPRAYS
    return needle_spray(uv, seed, kind > 2.1f ? 1.0f : 0.0f, max(blur, 0.0015f)).cov;
#else
    const float twig = 1.0f - saturate(abs(uv.x - 0.5f) / max(0.02f + blur, 0.03f));
    const float along = frac(uv.y * 9.0f + abs(uv.x - 0.5f) * 6.0f + seed * 3.0f);
    const float stroke = 1.0f - saturate(abs(along - 0.5f) / max(0.18f + blur * 2.0f, 0.2f));
    const float body = saturate(1.0f - abs(uv.x - 0.5f) * 2.1f) * saturate(1.0f - abs(uv.y - 0.5f) * 2.05f);
    return max(twig, stroke * step(0.05f, body) * saturate(body * 4.0f));
#endif
}

#endif
