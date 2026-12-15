// ---------------------------------------------------------------------------
// THE TRANSLUCENT PASS (docs/adr-013-translucency-layer.md, phase 1).
//
// Soft, semi-transparent alpha -- the thing ADR-008 decision 13 foreclosed.
// It is possible here and nowhere else in the particle layer because of
// WHERE this draws, which is decision 1 and is the whole of phase 1:
//
//   * AFTER cs_composite, where the sea draws. So this pass applies its OWN
//     haze through haze.hlsli, at the element's own distance, instead of
//     inheriting the atmosphere of whatever happens to be behind it. A plume
//     at 20 m against open sky would otherwise be given six kilometres of it.
//   * AFTER the sea, which has written its depth.
//   * With the DEPTH COPY in hand, so an element crossing the ground fades
//     out instead of cutting a hard line across it.
//   * Still BEFORE TAA, so TAA resolves it like everything else.
//
// NO DSV IS BOUND, and the depth test is done by hand against that copy --
// rain.hlsl's own shape, for a better reason here: the copy is already being
// read for the soft fade, so testing against it costs one compare.
//
// WHAT PHASE 1 IS NOT. It does not sort (phase 2), so two overlapping
// elements still blend in pool order; it is lit as a flat grey thing under
// the sky, with no self-shadowing at all (phase 3 is the six-way bake, and
// phase 4 the shadow one element casts on another). Phase 1 exists to prove
// the PLACEMENT, which is what decision 1 claims and what no amount of
// shading would fix if it were wrong.
// ---------------------------------------------------------------------------
#include "engine/render/lighting_units.h"
#include "engine/render/atmosphere.h"
#include "engine/particles/shaders/particle_common.hlsli"

#include "engine/particles/particle_sort.h"

cbuffer TransConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;       float near_plane;
    float3 cam_fwd;       float far_plane;
    float2 inv_size;      float cam_alt_km;     float fog_on;
    float3 sky_sun_dir;   float fog_near;
    float3 sky_moon_dir;  float fog_log_ratio;
    float3 sun_disk;      float cam_sky;
    float3 moon_disk;     float soft_m;         // the soft fade's reach, metres
    float4 hfog_a;        // the exploration fog (haze.hlsli), as post.hlsl
    float4 hfog_b;
    float4 hfog_c;
    float  pool_size;     float debug;          float haze_on;   float max_sorted;
    // The frame's LIGHT (phase 3): six-way needs a DIRECTION to blend the
    // six bakes by and an INTENSITY to multiply, and phase 1's flat
    // stand-in needed neither.
    float3 key_dir;       float sixway_on;
    float3 key_lux;       float pad1;
    float3 sky_mean;      float emit_n;
    float4 pad3;
    // THE FIRE UNDER THE PLUME (decision 5), as constants rather than
    // through the cluster list: xyz where it is and w its range, and the
    // candela it puts out. Four at most, the brightest flames near the
    // camera, and the inverse square does the rest -- a second fire thirty
    // metres away contributes nothing to this plume by arithmetic, which
    // is decision 5's own correctness argument and is why no clustering
    // is wanted here.
    float4 emit_pos[kTransEmitters];
    float4 emit_lux[kTransEmitters];
};

StructuredBuffer<Particle> g_pool : register(t0);   // a ROOT SRV, as the other passes have
// The SORTED list (phase 2, particles_trans_sort.hlsl): [0].x is the count
// and the entries follow, farthest first. The vertex shader reads that count
// itself, so nothing is read back to the CPU and this needs no
// ExecuteIndirect -- the draw asks for the cap's worth of instances and the
// ones past the count collapse.
StructuredBuffer<uint2> g_list : register(t5);
// Phase 4: what this entry keeps of the key light once the elements between
// it and the light have taken their share. Parallel to the list.
StructuredBuffer<float> g_group : register(t8);
Texture2D<float>  g_depth_in : register(t1);
// The SIX-WAY bake (phase 3, engine/particles/sixway.h), two RGBA8 cards:
// A = (+right, -right, +up, COVERAGE), B = (-up, +towards, -towards, 1).
// A LAYER PER CARD (particle_table.h's Card): 0 smoke, 1 dust.
Texture2DArray<float4> g_sixway_a : register(t6);
Texture2DArray<float4> g_sixway_b : register(t7);
Texture2D<float4> g_skyview  : register(t2);
Texture3D<float4> g_ap       : register(t3);
Texture3D<float4> g_fog      : register(t4);
SamplerState g_linear : register(s0);
SamplerState g_point  : register(s1);
SamplerState g_wrap_u : register(s2);

#include "engine/render/shaders/haze.hlsli"

// Phase 1's stand-in for lighting: an element is a flat grey thing under the
// sky, its albedo times the zenith's own radiance. It is in NITS at any hour
// for free, which is what lets the haze be judged at a sensible exposure --
// and it is deliberately the dullest thing that could work, because phase 3
// replaces all of it with the six-way bake and the fire's own light, and a
// placeholder worth admiring is a placeholder nobody replaces.
static const float kTransAmbient = 0.55f;
// What share of the sky's mean radiance an element takes as ambient. A puff
// is not an opaque Lambertian plate and most of the light goes through it,
// which is the same argument the dust's motes made for kCloudLit.
static const float kTransSkyShare = 0.35f;
// How much wider an element is at the end of its life than at the start.
static const float kTransGrow = 2.8f;
// ...and how small it is BORN, and over how many seconds it reaches the
// curve above. Both constants and both should be the row's -- decision 3's
// rule arriving in a fourth place, beside the sparks' nits, the shape's
// dials and kTransGrow itself (gaps.md).
static const float kTransBirth  = 0.30f;
static const float kTransBirthS = 1.6f;
// The dust card's own (vs_trans says why).
static const float kDustBirth  = 0.5f;
static const float kDustBirthS = 0.35f;

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;                    // the card, -1..1
    nointerpolation float4 tint : TEXCOORD2;     // rgb albedo, a its peak coverage
    // THE CARD'S OWN FRAME, which is what the six-way bake is in: the two
    // in-plane axes, and the normal towards the eye is their cross product.
    nointerpolation float3 cr : TEXCOORD3;
    nointerpolation float3 cu : TEXCOORD4;
    nointerpolation float shade : TEXCOORD5;   // phase 4
    nointerpolation float card  : TEXCOORD6;   // the bake's layer: pt_cut on a translucent kind
};

VSOut vs_trans(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    // THROUGH THE SORTED LIST, not the pool: `iid` is a position in it, so
    // instance 0 is the farthest element and the draw walks back to front,
    // which is what `over` requires. The gather already dropped dead slots
    // and the other three draw modes, so this pass no longer walks 22,600
    // ring entries to find a few dozen live ones.
    const uint live = min(g_list[0].x, uint(max_sorted));
    if (iid >= live) {
        o.clip = float4(0.0f, 0.0f, -1.0f, 0.0f);
        o.world = float3(0, 0, 0);
        o.uv = float2(0, 0);
        o.tint = float4(0, 0, 0, 0);
        o.cr = float3(1, 0, 0);
        o.cu = float3(0, 1, 0);
        o.shade = 1.0f;
        o.card = 0.0f;
        return o;
    }
    const uint pi = g_list[1 + iid].x;
    const Particle p = g_pool[pi];
    // Belt and braces: the gather's own test, in case a list entry is ever
    // stale. A collapsed quad is one degenerate triangle.
    if (p.life <= 0.0f || pt_mode(p.kind) != PT_MODE_TRANSLUCENT) {
        o.clip = float4(0.0f, 0.0f, -1.0f, 0.0f);
        o.world = float3(0, 0, 0);
        o.uv = float2(0, 0);
        o.tint = float4(0, 0, 0, 0);
        o.cr = float3(1, 0, 0);
        o.cu = float3(0, 1, 0);
        o.shade = 1.0f;
        o.card = 0.0f;
        return o;
    }
    const float2 corner[6] = {
        float2(-1, -1), float2(1, -1), float2(-1, 1),
        float2(1, -1),  float2(1, 1),  float2(-1, 1)};
    const float2 c = corner[vid % 6u];

    float3 to_cam = cam_pos - p.pos;
    const float d = length(to_cam);
    to_cam = d > 1e-4f ? to_cam / d : float3(0, 0, 1);
    float3 up = abs(to_cam.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 right = normalize(cross(up, to_cam));
    up = cross(to_cam, right);

    // EVERY ELEMENT IS THE SAME CARD, SO TURN IT. One bake serves the whole
    // layer, and a player watching a plume reported "large circles/blobs
    // being emitted one at a time" -- half of that is the shape (fixed in
    // sixway.cpp, which now bakes billows and erodes them) and half is that
    // every puff was IDENTICAL. A turn per particle costs two trig calls in
    // the vertex shader and makes one asymmetric card read as many: the
    // hex-tiling lesson, where every hex gets its own rotation.
    //
    // THE BASIS IS WHAT TURNS, not the uv, and that is what keeps the
    // lighting right for free. `cr` and `cu` are the frame the pixel shader
    // projects the light into, so rotating them rotates the shape and its
    // six-way bake together, by construction -- where turning the uv alone
    // would light a turned shape as though it had not moved. Rotation and
    // not a flip: a mirror would reverse the quad's winding.
    {
        const float ang = float(p.seed & 1023u) * (6.28318531f / 1024.0f);
        float s, cs;
        sincos(ang, s, cs);
        const float3 r2 = right * cs + up * s;
        up = up * cs - right * s;
        right = r2;
    }

    // A PLUME WIDENS AS IT RISES, and without this it is a column of one
    // width -- which reads as a pipe rather than as smoke. The growth is in
    // the CARD alone: the simulation is untouched, so the sort, the group
    // shadows and the budgets all see exactly what they did. The `cloud`
    // mode made the same move for the same reason.
    //
    // It is a CONSTANT and should be the row's, which is decision 3's rule
    // arriving where the sparks' nits still have not: a puff at arm's
    // length and a plume twenty metres up do not widen alike. gaps.md.
    const float age0 = saturate(1.0f - p.life / max(p.life0, 1e-3f));
    // BORN SMALL, AND IN SECONDS RATHER THAN IN A SHARE OF LIFE. The growth
    // above starts at 1x and `sqrt` is steepest at zero, so an element was
    // already 1.57x by a tenth of its life -- it arrived near full size and
    // what grew afterwards was the slow half. Smoke leaving a fire is a
    // small dense knot that expands as it cools, so this scales the card
    // from kTransBirth up to 1 over kTransBirthS of REAL TIME.
    //
    // Seconds and not a fraction, because the row's life is a RANGE (6-11 s
    // for smoke) and a fraction would make the long-lived elements expand
    // visibly slower than the short-lived ones standing right beside them.
    // What the eye reads here is a rate, not a stage of life.
    const float alive = max(p.life0 - p.life, 0.0f);
    // DUST IS THROWN, NOT BORN (card 1). Smoke leaves a fire as a small knot
    // and swells as it cools; dust off a log slapping down is a burst that
    // is already most of its size by the time the eye finds it, so its card
    // starts at half size and is there in a third of a second.
    const bool dust_card = pt_cut(p.kind) == 1u;
    const float bt = saturate(alive / (dust_card ? kDustBirthS : kTransBirthS));
    const float birth = lerp(dust_card ? kDustBirth : kTransBirth, 1.0f, bt * bt * (3.0f - 2.0f * bt));
    const float r = p.size * 0.5f * lerp(1.0f, kTransGrow, sqrt(age0)) * birth;
    const float3 wp = p.pos + right * (c.x * r) + up * (c.y * r);
    o.world = wp;
    o.clip = mul(float4(wp, 1.0f), view_proj);
    o.uv = c;
    o.cr = right;
    o.cu = up;
    o.shade = g_group[iid];
    o.card = float(pt_cut(p.kind));

    // FADE IN OVER THE FIRST QUARTER, and out over the last third, so
    // nothing appears or vanishes at full strength. Soft alpha is what this
    // pass is FOR, so the fade is in the alpha and not in a dither.
    //
    // It was a tenth, LINEAR, and a player asked for a fade-in while one
    // was already there -- which is the useful part of the report. A tenth
    // of a six-second life is 0.6 s, and the element SPENDS it growing from
    // nothing to 2.8x: the thing arrives small and nearly solid, so what is
    // seen is a blob switching on, not smoke forming. A quarter, eased at
    // both ends, puts the alpha's rise under the size's so the puff is
    // faintest while it is smallest.
    const float age = saturate(1.0f - p.life / max(p.life0, 1e-3f));
    // ...and the dust's alpha is up in the first twelfth, for the same
    // reason: a quarter of a five-second life is over a second of a puff
    // that should be there the instant the log lands.
    const float in0 = saturate(age * (dust_card ? 12.0f : 4.0f));
    const float fade = in0 * in0 * (3.0f - 2.0f * in0) * saturate((1.0f - age) * 3.0f);
    o.tint = float4(pt_unpack_rgb(p.colour), pt_opacity(p.kind) * fade);
    return o;
}

float4 ps_trans(VSOut i) : SV_Target {
    // THE SHAPE COMES OUT OF THE BAKE NOW, not out of an analytic falloff:
    // the alpha channel of card A is the coverage a real march through the
    // element's own density produced, so the round rim and the volume are
    // the same measurement rather than two that have to be kept in step.
    const float2 uv01 = i.uv * 0.5f + 0.5f;
    const float4 swa = g_sixway_a.SampleLevel(g_linear, float3(uv01, i.card), 0);
    const float4 swb = g_sixway_b.SampleLevel(g_linear, float3(uv01, i.card), 0);
    const float r2 = dot(i.uv, i.uv);
    if (r2 >= 1.0f) discard;
    float a = i.tint.a * (sixway_on > 0.5f ? swa.a : (1.0f - r2) * (1.0f - r2));

    const float3 ray = i.world - cam_pos;
    const float dist = length(ray);
    const float3 dir = dist > 1e-4f ? ray / dist : cam_fwd;

    // THE DEPTH TEST AND THE SOFT FADE ARE ONE READ. Compare in VIEW Z, not
    // in ray distance: the depth buffer holds z/w, so what it linearises to
    // is the distance along the camera's forward axis and nothing else.
    // SV_Position.w is NOT used for this -- what a pixel shader is handed
    // there differs by convention and it is not worth being clever about
    // when the world position is already interpolated.
    const float2 suv = i.clip.xy * inv_size;
    const float zs = g_depth_in.SampleLevel(g_point, suv, 0);
    const float scene_z = near_plane * far_plane / (far_plane - zs * (far_plane - near_plane));
    const float frag_z = dot(ray, cam_fwd);
    if (frag_z > scene_z) discard;              // behind the scene: occluded
    a *= saturate((scene_z - frag_z) / max(soft_m, 1e-3f));
    if (a <= 0.002f) discard;                   // nothing a 16-bit target can hold

    // --- SIX-WAY (phase 3, decision 3) ------------------------------------
    // Six bakes, blended by where the light actually is. The weights are
    // |l| per axis over their sum, so they add to ONE for any direction and
    // the result is a convex combination of the six -- energy conserving by
    // construction rather than by tuning, and exactly at the axis itself.
    //
    // The frame is the CARD'S, which is what makes this view-dependent
    // (decision 3's known weakness): a billboard's axes are its two in-plane
    // ones and the normal towards the eye, so the six are lit-from-the-side,
    // from above, from below, from in front and from behind.
    float3 col;
    if (sixway_on > 0.5f) {
        const float3 nrm = cross(i.cr, i.cu);   // towards the eye, by construction
        const float3 l = float3(dot(key_dir, i.cr), dot(key_dir, i.cu), dot(key_dir, nrm));
        const float3 al = abs(l);
        const float sum = max(al.x + al.y + al.z, 1e-5f);
        const float3 w = al / sum;
        const float lit = w.x * (l.x >= 0.0f ? swa.r : swa.g) +
                          w.y * (l.y >= 0.0f ? swa.b : swb.r) +
                          w.z * (l.z >= 0.0f ? swb.g : swb.b);
        // The key light as a diffuse medium sends it back, plus the sky.
        // `lit` already carries the self-shadowing, which is the whole
        // point: bright where the light enters, dark on the far side.
        // PHASE 4: and what the elements in FRONT of it left. Six-way
        // gives an element its own insides; this is the only thing that
        // tells it the plume above is shading it, and in a plume that
        // term is most of the form.
        //
        // The SKY is shadowed more gently than the key light: ambient
        // arrives from the whole hemisphere and a line of sight towards
        // one direction says much less about it.
        col = i.tint.rgb * (lit * i.shade * key_lux * (1.0f / 3.14159265f) +
                            sky_mean * kTransSkyShare * lerp(1.0f, i.shade, 0.55f));

        // --- AND THE FIRE UNDER IT (decision 5) --------------------------
        // The half of decision 5 that phases 1 to 4 did not build, and it
        // is the half that matters: at night a campfire IS the light, and
        // without this a plume over a fire was lit by the MOON -- a dark
        // smudge over the brightest thing in the frame.
        //
        // Through the SAME six-way bake as the key light, so a plume is
        // bright on the side facing the fire and dark above it, which is
        // what a column of smoke over a fire actually looks like. No
        // shadow: an element's own `shade` is the plume's self-occlusion
        // and that is the term that matters here -- the smoke above a
        // fire is shadowed by the smoke below it, which this already has.
        for (uint e = 0; e < (uint)emit_n; ++e) {
            const float3 d = emit_pos[e].xyz - i.world;
            const float dd = dot(d, d);
            const float rr = emit_pos[e].w * emit_pos[e].w;
            if (dd >= rr) continue;
            // The local lights' own window: inverse square taken smoothly
            // to zero at the range, so a fire walking out of reach does
            // not switch its plume off in one frame.
            const float win = saturate(1.0f - dd / max(rr, 1e-4f));
            const float atten = win * win / max(dd, 0.25f);
            const float3 ld = d * rsqrt(max(dd, 1e-6f));
            const float3 el = float3(dot(ld, i.cr), dot(ld, i.cu), dot(ld, nrm));
            const float3 ea = abs(el);
            const float esum = max(ea.x + ea.y + ea.z, 1e-5f);
            const float3 ew = ea / esum;
            const float elit = ew.x * (el.x >= 0.0f ? swa.r : swa.g) +
                               ew.y * (el.y >= 0.0f ? swa.b : swb.r) +
                               ew.z * (el.z >= 0.0f ? swb.g : swb.b);
            col += i.tint.rgb * elit * i.shade * emit_lux[e].rgb * atten *
                   (1.0f / 3.14159265f);
        }
    } else {
        // Phase 1's flat stand-in, kept as the A/B: no self-shadowing at
        // all, which is what --no-sixway shows.
        col = i.tint.rgb * sky_view_at(float3(0, 1, 0)) * kTransAmbient;
    }

    // ...AND ITS OWN HAZE, at its own distance, in the composite's order:
    // aerial perspective, then the exploration fog, then the mist. The same
    // three the sea applies to itself and in the same order, because this
    // draws in the same place and for the same reason.
    //
    // The in-scatter terms are ADDED to the element's own radiance and the
    // blend then multiplies the lot by `a`, so a nearly transparent element
    // contributes nearly none of it -- which is right -- while the scene
    // behind contributes its own full-distance share from the composite. The
    // approximation is that the air IN FRONT of the element is counted once
    // from each at their own depths rather than split exactly at the
    // element; nothing that composites over a scene can split it, because
    // the background's share was integrated before this pass existed.
    //
    // `haze_on` is the A/B --translucent-test measures decision 1's whole
    // claim with: the same element, in the same frame, with and without
    // the air in front of it. A far element must move a great deal more
    // than a near one, and the difference between them IS the thing
    // drawing here rather than in the scene buys.
    if (haze_on > 0.5f) {
        const float4 ap = aerial(suv, dist);
        col = col * ap.a + ap.rgb * lerp(cam_sky, 1.0f, saturate((dist - 64.0f) / 192.0f));
        const float4 hf = height_fog(cam_pos, dir, dist);
        col = col * hf.a + hf.rgb;
        const float4 mf = mist(suv, frag_z);
        col = col * mf.a + mf.rgb;
    }

    // BIOMES_TRANS_DBG=1: flat magenta at full coverage, no haze and no
    // fade, for finding out whether the pass runs at all before asking
    // whether it is right. Not marked as a debug colour the way scene_flat
    // is -- this draws after the tonemap's own input, so what is written
    // here is what the exposure meters.
    if (debug > 0.5f) return float4(1.0f, 0.0f, 1.0f, 1.0f);
    return float4(col, a);
}
