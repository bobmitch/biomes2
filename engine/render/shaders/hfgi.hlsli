// ---------------------------------------------------------------------------
// Reading the heightfield GI (ADR-004 L6, the no-RT tier's GI; height_gi.h):
// at a point, the sky it sees past the terrain round it and the light the
// terrain bounces at it, both as L1 spherical harmonics gathered over a
// 512 m map of the ground seen from above -- off screen as much as on.
//
// Height matters because the map describes the TOP surface. A point well
// above it (a crown, a cliff top) sees more sky, so the answer fades to the
// open fallback over 40 m. A point well BELOW it is under rock or an
// overhang -- a cave, a dug chamber -- and gets neither sky nor this bounce.
//
// Included by shadow.hlsli, whose constants carry the map (l_hf); its
// textures are a sixth range of the lit pipelines' shadow table, heap
// [48..52] (t38..t42), sampled through the lit pipelines' linear sampler (s3, shadow.hlsli).
// ---------------------------------------------------------------------------
#ifndef ENGINE_HFGI_HLSLI
#define ENGINE_HFGI_HLSLI

#include "engine/render/shaders/hfgi_common.hlsli"
#include "engine/render/shaders/near_field_common.hlsli"

Texture2D<float4> g_hf_vis    : register(t38);   // sky visibility, SH
Texture2D<float4> g_hf_r      : register(t39);   // bounce radiance, SH, red
Texture2D<float4> g_hf_g      : register(t40);
Texture2D<float4> g_hf_b      : register(t41);
Texture2D<float2> g_hf_height : register(t42);   // the top surface's height, its curvature over 6 m

// The near field (near_field.h): probes and occupancy under the top surface,
// in the range DDGI's probes once held -- heap [40..41], t26..t27.
StructuredBuffer<float4> g_nf_probes : register(t26);
Texture3D<float>         g_nf_occ    : register(t27);
Texture2D<float>         g_nf_top    : register(t28);   // per 1 m column, the topmost rock's surface
// Which probes a reader at each 1 m voxel sees (near_field.hlsl cs_nf_vis):
// heap NearField::kSrvVis, its own range in every table that reads probes.
Texture3D<uint>          g_nf_vis    : register(t30);
// ADR-011 phase 3: the 0.5 m analytic cascade (near_field.hlsl
// cs_nf_cas_trace), at heap NearField::kSrvCas, its own range in every
// table that reads probes.
StructuredBuffer<float4> g_nf_cas    : register(t31);

// How far `p` lies under the REAL top surface of its 1 m column (negative
// under it), where the near field reaches. The heightfield's map holds the
// highest point of each 2 m texel and ordinary ground sits up to a metre and
// a half under it; this is the ground itself, so a tunnel reads metres down
// and a meadow about nothing.
bool nf_depth(float3 p, out float dh) {
    dh = 0.0f;
    if (l_nf.w < 0.5f) return false;
    const int2 c = int2(floor(p.xz + 0.5f));
    const int2 rel = c - int2(l_nf.xz);
    if (any(rel < 2) || any(rel >= kNfDims.xz - 2)) return false;
    const float top = g_nf_top.Load(int3(nf_wrap(int3(c.x, 0, c.y), kNfDims).xz, 0));
    if (top < -1.0e8f) return false;
    dh = p.y - top;
    return true;
}

// Whether the straight line from a to b crosses no rock: the occupancy's
// nearest 1 m point every half metre. Two loads, at a half and 0.85 of the
// way, stepped clean over a metre-thick roof wherever the rounding put both
// in air -- a 4 m tunnel under a thin roof took the open-air probes over it
// in bright bands a metre apart along every wall.
bool nf_clear(float3 a, float3 b) {
    const float3 v = b - a;
    const int n = int(ceil(length(v) * 2.0f));
    [loop] for (int i = 1; i <= n; ++i) {
        const float3 q = a + v * (float(i) / float(n + 1));
        if (g_nf_occ.Load(int4(nf_wrap(int3(floor(q + 0.5f)), kNfDims), 0)) > 0.5f) return false;
    }
    return true;
}

// The probes round a point, as the heightfield's SH. Each of the eight is
// weighted by trilinear position, by facing (a probe behind the surface
// sees the other side of it), and by whether rock lies between it and the
// point -- the visibility volume (cs_nf_vis) -- so a tunnel under a metre of
// roof does not borrow the sunlit probes over it. False where the volume
// does not reach OR where no probe stands near the point at all; true with
// zeros where every probe that DOES stand near it is walled off. The eight
// that bracket the point are tried first; where they give nothing, all
// twenty-seven the mask describes are (see the sweep below).
//
// Those last two were one case for as long as the volume has existed, and
// the difference is the whole of a lit room going black. A probe buried in
// rock is switched off and leaves no bit, exactly as a probe behind a wall
// does, so "no bit anywhere" meant both "rock all round, and dark" and
// "nobody to ask". Inside a BUILDING the second one happens: every piece is
// written a cell thick or more into a 1 m lattice, a 4 m room's probes land
// in that fake rock, and the reader -- standing in real air, on a floor
// under an open sky -- was told its ambient was zero. kNfVisPlaced says
// which case it is, and `false` hands the point back to the caller's own
// rule for open air instead of painting it black.
bool nf_sample_2m(float3 world, float3 n, out float4 vis, out float4 sr, out float4 sg, out float4 sb,
                  out float built) {
    vis = sr = sg = sb = float4(0.0f, 0.0f, 0.0f, 0.0f);
    built = 0.0f;
    if (l_nf.w < 0.5f) return false;
    const float3 p = world + n * 0.4f;
    const float3 f = (p - 1.0f) * 0.5f;   // probe P stands at 2P + 1
    const int3 p0 = int3(floor(f));
    const float3 t = f - float3(p0);
    // A block of margin each side: the volume's edge is where it scrolls.
    const int3 lo = int3(l_nf.xyz) / 2 + 4, hi = int3(l_nf.xyz) / 2 + kNfProbeDims - 5;
    if (any(p0 < lo) || any(p0 + 1 > hi)) return false;
    float wsum = 0.0f;
    // Which of them this point sees, by its voxel's mask (cs_nf_vis): one
    // load where nf_clear marched every half metre to each of the eight.
    const int3 vx = int3(floor(p + 0.5f));
    const uint vmask = g_nf_vis.Load(int4(nf_wrap(vx, kNfDims), 0));
    const int3 pc0 = vx >> 1;
    [loop] for (int c = 0; c < 8; ++c) {
        const int3 o = int3(c & 1, (c >> 1) & 1, c >> 2);
        const int3 q = p0 + o;
        const int3 dq = q - pc0;
        if (any(abs(dq) > 1)) continue;
        if (((vmask >> uint((dq.x + 1) + 3 * (dq.y + 1) + 9 * (dq.z + 1))) & 1u) == 0u) continue;
        const float3 tw = lerp(1.0f - t, t, float3(o));
        float w = tw.x * tw.y * tw.z;
        const uint i4 = nf_probe_index(q) * uint(kNfProbeFloat4s);
        const float4 meta = g_nf_probes[i4 + 4u];
        if (meta.x < 0.5f) continue;
        const float3 pc = float3(q * 2 + 1) + meta.yzw;
        const float3 v = pc - p;
        const float len = max(length(v), 1e-4f);
        const float3 dir = v / len;
        const float bf = 0.5f + 0.5f * dot(dir, n);
        // THE VISIBILITY TERM AT THIS LEVEL TOO. The cascade has had it
        // since the seam work; without it here, everything past the
        // cascade's 16 m box -- which is a camera-centred window, so the
        // boundary walks with the player -- was read with no occlusion at
        // all, and a room bigger than the box brightened as you backed away
        // from a wall. A player found it exactly that way.
        uint4 bn;
        float4 bw;
        nf_probe_bins(-dir, bn, bw);
        const uint db = i4 + uint(kNfProbeDepth);
        const float2 mo = nf_probe_moments(g_nf_probes[db + (bn.x >> 2u)], g_nf_probes[db + (bn.y >> 2u)],
                                           g_nf_probes[db + (bn.z >> 2u)], g_nf_probes[db + (bn.w >> 2u)],
                                           bn, bw);
        w *= (bf * bf + 0.05f) * nf_cas_visibility(mo, len);
        vis += w * g_nf_probes[i4 + 0u];
        sr  += w * g_nf_probes[i4 + 1u];
        sg  += w * g_nf_probes[i4 + 2u];
        sb  += w * g_nf_probes[i4 + 3u];
        if (meta.x > 1.5f) built += w;   // this probe traced the player's pieces
        wsum += w;
    }
    // THE EIGHT ARE THE TRILINEAR BRACKET; THE MASK DESCRIBES TWENTY-SEVEN.
    // Nineteen of them were computed and never asked. A reader in a TIGHT
    // build is the case that needs them: every piece is written a cell
    // thick or more into a 1 m lattice, so under a deck one module over
    // the ground the eight that bracket the point are all inside that
    // fake rock, while probes standing in the real air a metre or two
    // further out are in the mask and VISIBLE -- the line to them was
    // marched and found clear. Falling back to those is not a guess: it
    // is the same line-of-sight test, over a wider neighbourhood, with
    // inverse-square weight in place of a trilinear one because the point
    // is no longer bracketed. It runs only where the eight gave nothing,
    // which in open ground and in a room is no pixel at all.
    if (wsum <= 1e-6f) {
        [loop] for (uint b = 0u; b < 27u; ++b) {
            if (((vmask >> b) & 1u) == 0u) continue;
            const int3 q2 = pc0 + int3(int(b % 3u), int((b / 3u) % 3u), int(b / 9u)) - 1;
            const uint j4 = nf_probe_index(q2) * uint(kNfProbeFloat4s);
            const float4 m2 = g_nf_probes[j4 + 4u];
            if (m2.x < 0.5f) continue;
            const float3 pc2 = float3(q2 * 2 + 1) + m2.yzw;
            const float3 v2 = pc2 - p;
            const float l2 = max(length(v2), 1e-4f);
            const float3 d2 = v2 / l2;
            const float bf2 = 0.5f + 0.5f * dot(d2, n);
            uint4 bn2;
            float4 bw2;
            nf_probe_bins(-d2, bn2, bw2);
            const uint db2 = j4 + uint(kNfProbeDepth);
            const float2 mo2 = nf_probe_moments(g_nf_probes[db2 + (bn2.x >> 2u)], g_nf_probes[db2 + (bn2.y >> 2u)],
                                                g_nf_probes[db2 + (bn2.z >> 2u)], g_nf_probes[db2 + (bn2.w >> 2u)],
                                                bn2, bw2);
            const float w2 = (bf2 * bf2 + 0.05f) * nf_cas_visibility(mo2, l2) / max(l2 * l2, 1.0f);
            vis += w2 * g_nf_probes[j4 + 0u];
            sr  += w2 * g_nf_probes[j4 + 1u];
            sg  += w2 * g_nf_probes[j4 + 2u];
            sb  += w2 * g_nf_probes[j4 + 3u];
            if (m2.x > 1.5f) built += w2;
            wsum += w2;
        }
    }
    if (wsum > 1e-6f) {
        const float inv = 1.0f / wsum;
        vis *= inv; sr *= inv; sg *= inv; sb *= inv;
        built *= inv;
        return true;
    }
    // Nothing contributed. Darkness is the answer only if there was a probe
    // to give it; with none placed near the point the near field knows
    // nothing about it and must say so.
    return (vmask & kNfVisPlaced) != 0u;
}

// ADR-011 PHASE 3: THE 0.5 m CASCADE, read the same way and over the level
// above. `k` is how far to trust it: 1 inside the box, falling to 0 over its
// outermost 2 m, because the two are estimates of the same smooth function
// and a hard edge in the middle of a room would be worse than either.
// False where the box does not reach the point, or where every cascade
// probe round it is switched off -- which is what a probe with no piece
// near it is, so an unbuilt world never gets here at all.
//
// THE NORMAL BIAS IS THE LEVEL'S OWN CELL, as DDGI's is and as the build
// field's was: the cells are in the air and a shaded point is on a surface,
// so a fetch at the surface brackets the cell just inside the room against
// the cell just outside the wall.
bool nf_cas_read(float3 world, float3 n, out float k, out float4 vis, out float4 sr, out float4 sg,
                 out float4 sb) {
    k = 0.0f;
    vis = sr = sg = sb = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (l_cas.w < 0.5f) return false;
    const float3 p = world + n * kNfCasCell;
    const float3 f = p / kNfCasCell - 0.5f;   // cascade probe P stands at (P + 0.5) * 0.5
    const int3 p0 = int3(floor(f));
    const float3 t = f - float3(p0);
    const int3 org = int3(l_cas.xyz);
    const int3 lo = org + 1, hi = org + kNfCasDims - 2;
    if (any(p0 < lo) || any(p0 + 1 > hi)) return false;
    // The fade: how many cells from the box's faces, over four of them (2 m).
    const float3 a = float3(p0 - lo), b = float3(hi - (p0 + 1));
    k = saturate(min(min(min(a.x, a.y), a.z), min(min(b.x, b.y), b.z)) * 0.25f);
    float wsum = 0.0f;
    [loop] for (int c = 0; c < 8; ++c) {
        const int3 o = int3(c & 1, (c >> 1) & 1, c >> 2);
        const int3 q = p0 + o;
        const uint i4 = nf_cas_index(q) * uint(kNfCasFloat4s);
        const float4 meta = g_nf_cas[i4 + 4u];
        if (meta.x < 0.5f) continue;
        const float3 tw = lerp(1.0f - t, t, float3(o));
        const float3 pc = nf_cas_centre(q) + meta.yzw;
        const float3 v = pc - p;
        const float dist = max(length(v), 1e-4f);
        const float3 dir = v / dist;
        const float bf = 0.5f + 0.5f * dot(dir, n);
        // THE VISIBILITY TERM: how far this probe can see BACK TOWARDS the
        // shaded point against how far away it actually is. A probe on the
        // far side of a wall stops at that wall and is dropped; one in the
        // same room sees past the point and is kept. This is the whole of
        // what stopped a sealed room drawing a bright seam along every
        // junction, and the facing weight could never do it -- a probe
        // outside the wall is behind a WALL's plane and beside a FLOOR's.
        uint4 bins;
        float4 bw;
        nf_cas_bins(-dir, bins, bw);
        const float2 mo =
            bw.x * nf_cas_moments(g_nf_cas[i4 + uint(kNfCasDepth) + (bins.x >> 1u)], bins.x) +
            bw.y * nf_cas_moments(g_nf_cas[i4 + uint(kNfCasDepth) + (bins.y >> 1u)], bins.y) +
            bw.z * nf_cas_moments(g_nf_cas[i4 + uint(kNfCasDepth) + (bins.z >> 1u)], bins.z) +
            bw.w * nf_cas_moments(g_nf_cas[i4 + uint(kNfCasDepth) + (bins.w >> 1u)], bins.w);
        const float w = tw.x * tw.y * tw.z * (bf * bf + 0.05f) * nf_cas_visibility(mo, dist);
        vis += w * g_nf_cas[i4 + 0u];
        sr  += w * g_nf_cas[i4 + 1u];
        sg  += w * g_nf_cas[i4 + 2u];
        sb  += w * g_nf_cas[i4 + 3u];
        wsum += w;
    }
    // EVERY PROBE WALLED OFF MEANS ASK THE LEVEL BELOW, not darkness, and
    // the difference from nf_sample_2m's kNfVisPlaced is what sits
    // underneath. Under the 2 m level is the heightfield's open sky, so
    // there "nobody to ask" had to be told apart from "nothing reaches
    // here". Under THIS level is the 2 m level, which is a real answer with
    // occlusion of its own -- so falling through is right, and asserting
    // darkness paints black. Measured: `return placed` here is a no-op on a
    // room (the player's snapshot, identical to the digit) and puts 2,340
    // pixels of exactly-zero ambient into `--build-test` 21c's open lattice
    // of posts and beams, where the cascade rejects everything and the sky
    // is the honest answer.
    if (wsum <= 1e-6f) return false;
    const float inv = 1.0f / wsum;
    vis *= inv; sr *= inv; sg *= inv; sb *= inv;
    return true;
}

// The two levels, the finer over the coarser. Where only one answers, it is
// the answer: the cascade alone is right in a room whose 2 m probes are all
// switched off, and the 2 m level alone is right everywhere a building is
// not.
bool nf_sample(float3 world, float3 n, out float4 vis, out float4 sr, out float4 sg, out float4 sb,
               out float built) {
    // THE FINER LEVEL IS TRIED FIRST, and where it answers in full the
    // coarser one is not read at all. That is not only an optimisation:
    // inside a room the cascade's weight is 1 and the 2 m gather -- eight
    // probes, five float4 each, through a visibility mask -- is forty
    // loads whose result is multiplied by zero. It is also the common
    // case, since the cascade's box is the room the player is in.
    float kc = 0.0f;
    float4 cv, cr, cg, cb;
    const bool have_cas = l_cas.w >= 0.5f && nf_cas_read(world, n, kc, cv, cr, cg, cb);
    if (have_cas && kc >= 1.0f) {
        vis = cv; sr = cr; sg = cg; sb = cb;
        built = 1.0f;   // a cascade probe exists only where a piece is near it
        return true;
    }
    const bool have2 = nf_sample_2m(world, n, vis, sr, sg, sb, built);
    if (!have_cas) return have2;
    // THE FADE IS THE CONFIDENCE, and forcing it to 1 "because a cascade
    // probe only exists near a piece" is wrong at the box's edge: there
    // kc is 0, the answer returned is entirely the 2 m level's, and where
    // that level says "walled off, dark" a confidence of 1 asserts EXACT
    // ZERO ambient instead of letting the heightfield light open air.
    // Measured: a no-op on a room, and 2,337 black pixels in
    // `--build-test` 21c's open lattice of posts and beams.
    built = max(built, kc);
    if (!have2) { vis = cv; sr = cr; sg = cg; sb = cb; return true; }
    vis = lerp(vis, cv, kc);
    sr = lerp(sr, cr, kc);
    sg = lerp(sg, cg, kc);
    sb = lerp(sb, cb, kc);
    return true;
}
bool nf_sample(float3 world, float3 n, out float4 vis, out float4 sr, out float4 sg, out float4 sb) {
    float built;
    return nf_sample(world, n, vis, sr, sg, sb, built);
}

// How much of open air's ambient light reaches a point OF AIR under the top
// surface -- the probes' mean sky visibility over the sphere, doubled so an
// open hemisphere reads 1 -- and how far to trust it over the caller's own
// rule for open air (`k`: 0 above the top surface, 1 from 1.5 m under it).
// -1 (k 1): the point is in rock.
// Open air keeps the caller's rule: lighting it by the heightfield's sky
// visibility instead moved 63% of an open meadow's pixels, by up to 47
// levels, against haze and height fog tuned to the old one.
// Where the near field knows nothing of a point: past its volume, or in the
// 2 m band at its sides where nf_depth gives up.
bool nf_beyond(float3 p) {
    const int3 rel = int3(floor(p + 0.5f)) - int3(l_nf.xyz);
    return any(rel < 0) || rel.y >= kNfDims.y || any(rel.xz < 2) || any(rel.xz >= kNfDims.xz - 2);
}

float nf_openness(float3 p, out float k) {
    k = 0.0f;
    if (l_hf.w < 0.5f || l_nf.w < 0.5f) return 1.0f;
    // The camera's darkness (l_nf.w - 1: 1 - its sky access, sky_access.h)
    // where nothing here knows the point (nf_beyond): the air a line of
    // sight from the camera reaches there is the camera's own -- exactly so
    // when it is sealed, and nearly so far down a cave. Open air there lit
    // the far end of a sealed 42 m chamber white. Inside the volume the
    // probes know better: a camera in a tunnel sees the sunlit air at its
    // mouth, and the camera's own darkness would have dimmed that.
    const float sdark = saturate(l_nf.w - 1.0f);
    if (sdark > 0.0f && nf_beyond(p)) { k = sdark; return 0.0f; }
    const float2 uv = float2((p.x - l_hf.x) / kHfExtent, 1.0f - (p.z - l_hf.y) / kHfExtent);
    if (any(uv <= 0.0f) || any(uv >= 1.0f)) return 1.0f;
    float dh;
    if (!nf_depth(p, dh) || dh > -0.5f) return 1.0f;
    // Most of what lies under the top surface is rock -- every froxel behind
    // the terrain in view -- and holds no air at all: -1, one load, not the
    // probes. The caller gives it no mist and leaves it out of the openness
    // averaged along the ray. Neither "open" nor "dark" is right: open (1)
    // lit a tunnel's fog wherever a ray's last slice sampled inside the wall
    // -- bright bands a metre apart down a 4 m tunnel -- and dark (0) would
    // thin the haze over every hillside a ray's last slice cuts into.
    const int3 vox = int3(floor(p + 0.5f));
    const int3 rel = vox - int3(l_nf.xyz);
    if (all(rel >= 0) && all(rel < kNfDims) && g_nf_occ.Load(int4(nf_wrap(vox, kNfDims), 0)) > 0.5f) {
        k = 1.0f;
        return -1.0f;
    }
    float4 v, r, g, b;
    if (!nf_sample(p, float3(0.0f, 0.0f, 0.0f), v, r, g, b)) return 1.0f;
    k = smoothstep(-0.5f, -1.5f, dh);
    return saturate(2.0f * v.x / (kHfY00 * 4.0f * 3.14159265f));
}

// How far the near field's probes answer at a surface point: 1 under real
// cover, 0 in the open, the same rule hfgi_sample blends them by (less the
// volume's margin, which only matters at its edge). Where it is 1 the
// probes carry a local light's bounce, and the light's own fill
// (local_lights.hlsli) steps aside.
float nf_cover(float3 world) {
    if (l_hf.w < 0.5f || l_nf.w < 0.5f) return 0.0f;
    float dnf;
    if (!nf_depth(world, dnf)) return 0.0f;
    float k = smoothstep(-0.5f, -1.5f, dnf);
    const float2 uv = float2((world.x - l_hf.x) / kHfExtent, 1.0f - (world.z - l_hf.y) / kHfExtent);
    if (all(uv > 0.0f) && all(uv < 1.0f)) {
        const float h = g_hf_height.SampleLevel(g_gi_linear, uv, 0.0f).x;
        if (h > kHfNone * 0.5f && world.y - h < -1.5f) k = 1.0f;
    }
    return k;
}

// `vis_e`: the sky's share as an irradiance factor -- pi for a point that
// sees a whole open hemisphere about n, as kSkyMean * vis_e is the sky's
// irradiance. `bounce`: the terrain's bounce irradiance, lux. `cover` how
// much to trust it (0 off the map), for the caller to blend its fallback.
// `built` comes back as how much of the answer the player's PIECES are
// in -- the share of the probes consulted that traced them. ADR-011 phase
// 4: the building's own volume is gone, so the near field is what says a
// building is here, and the caller uses this both to know that and to
// apply the floor a timber shell keeps (ADR-010's 5%).
void hfgi_sample(float3 world, float3 n, out float vis_e, out float3 bounce,
                 out float cover, out float built) {
    built = 0.0f;
    vis_e = 0.0f;
    bounce = float3(0.0f, 0.0f, 0.0f);
    cover = 0.0f;
    if (l_hf.w < 0.5f) return;
    const float2 uv = float2((world.x - l_hf.x) / kHfExtent, 1.0f - (world.z - l_hf.y) / kHfExtent);
    const float2 e = min(uv, 1.0f - uv);
    if (min(e.x, e.y) <= 0.0f) return;
    const float h = g_hf_height.SampleLevel(g_gi_linear, uv, 0.0f).x;
    if (h < kHfNone * 0.5f) return;
    cover = saturate(min(e.x, e.y) * 16.0f);
    float2 suv = uv;
    float k = 1.0f;
    const float dh = world.y - h;
    // Under the top surface the near field answers where it reaches:
    // blended in from half a metre to a metre and a half down, and alone
    // below that, in place of the search for a way out below.
    // Under the REAL top surface (nf_depth), faded in from half a metre to a
    // metre and a half down; and wherever the map's own covered branch would
    // run (more than 1.5 m under its 2 m map: a narrow pit, a steep slope),
    // the probes instead of its search. Deciding cover by the 2 m map ran
    // the probe path on ordinary bumpy ground: +0.36 ms of terrain at 1440p.
    float dnf;
    float knf = 0.0f;
    if (nf_depth(world, dnf)) knf = max(smoothstep(-0.5f, -1.5f, dnf), dh < -1.5f ? 1.0f : 0.0f);
    // THE SECOND GATE (ADR-011 phase 1's finding; phase 4's answer to it).
    // The test above asks how far UNDER THE TERRAIN a point is, and a wall
    // inside a hut on open meadow is under nothing -- so without a second
    // rule the near field is never consulted indoors and the probes that
    // trace a building have their answers thrown away. ADR-010's scalar
    // volume was that rule and is gone; what replaces it is the probes
    // THEMSELVES saying they traced pieces, which costs nothing to carry
    // and cannot disagree with the answer it gates.
    //
    // So the probes are read wherever the terrain asks for them OR
    // anything is built within the near field's volume (l_nf2.x, a
    // uniform: an unbuilt world pays one compare and reads nothing).
    float4 nv = 0.0f, nr = 0.0f, ng = 0.0f, nb = 0.0f;
    // An if, not `knf > 0 && nf_sample(...)`: HLSL's && does NOT short-circuit,
    // and that one line ran the eight probes on every terrain pixel and threw
    // the answer away -- +0.33 ms at 1440p with no pixel using it.
    bool have_nf = false;
    const float3 bd = world - l_build.xyz;
    const bool near_build = l_build.w > 0.0f && dot(bd, bd) < l_build.w * l_build.w;
    if (knf > 0.0f || near_build) have_nf = nf_sample(world, n, nv, nr, ng, nb, built);
    if (have_nf) knf = max(knf, built);
    if (have_nf && knf >= 1.0f) {
        vis_e = hf_irradiance(nv, n);
        bounce = float3(hf_irradiance(nr, n), hf_irradiance(ng, n), hf_irradiance(nb, n));
        return;
    }
    if (dh < -1.5f) {
        // Under the top surface. An overhang is open to the side and a cave
        // is not: look for the nearest column whose surface lies below this
        // point -- a way out to the sky -- and take ITS light, fading with
        // the distance in. None within 12 m: enclosed, and no sky or bounce
        // reaches it. "Under the surface means covered" alone drew every
        // overhang's underside black.
        float best = 1e9f;
        [loop] for (int r = 1; r <= 3; ++r) {
            const float rad = 2.0f * float(1 << r);   // 4, 8, 16 m
            [loop] for (int a = 0; a < 8; ++a) {
                const float ang = 0.785398f * float(a) + 0.39f * float(r);
                const float2 q = world.xz + float2(cos(ang), sin(ang)) * rad;
                const float2 quv = float2((q.x - l_hf.x) / kHfExtent, 1.0f - (q.y - l_hf.y) / kHfExtent);
                if (any(quv < 0.0f) || any(quv > 1.0f)) continue;
                const float hq = g_hf_height.SampleLevel(g_gi_linear, quv, 0.0f).x;
                if (hq > kHfNone * 0.5f && hq < world.y - 0.5f && rad < best) {
                    best = rad;
                    suv = quv;
                }
            }
            if (best < 1e8f) break;
        }
        k = saturate(1.0f - best / 12.0f) * (best < 1e8f ? 1.0f : 0.0f);
        // The search is for an overhang's underside, open to the side. More
        // than 4 m under the top surface it is a tunnel or a chamber, and a
        // column whose surface lies below the point -- any slope nearby --
        // lit a sealed tunnel 12 m down to EV100 5 where the near field does
        // not reach (or is not ready yet). Enclosed: nothing.
        if (dh < -4.0f) k = 0.0f;
    }
    vis_e = hf_irradiance(g_hf_vis.SampleLevel(g_gi_linear, suv, 0.0f), n) * k;
    bounce = float3(hf_irradiance(g_hf_r.SampleLevel(g_gi_linear, suv, 0.0f), n),
                    hf_irradiance(g_hf_g.SampleLevel(g_gi_linear, suv, 0.0f), n),
                    hf_irradiance(g_hf_b.SampleLevel(g_gi_linear, suv, 0.0f), n)) * k;
    if (dh >= -1.5f) {
        // Above it: towards an open hemisphere with height.
        const float f = saturate(dh / 40.0f);
        vis_e = lerp(vis_e, 3.14159265f * (0.5f + 0.5f * n.y), f);
    }
    if (have_nf) {
        vis_e = lerp(vis_e, hf_irradiance(nv, n), knf);
        bounce = lerp(bounce, float3(hf_irradiance(nr, n), hf_irradiance(ng, n), hf_irradiance(nb, n)), knf);
    }
}

#endif
