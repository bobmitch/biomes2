// ---------------------------------------------------------------------------
// Drawing the ballistic layer (ADR-008 phase 2, decision 4).
//
// On the TERRAIN's root signature, after the rocks and the mushrooms, as
// they are: the frame's constants, the shadow table, the local lights and
// the near field's probes are already bound, and the pool goes in the root
// SRV at t0. Nothing new is bound for this at all.
//
// NO VERTEX BUFFER. The draw is DrawInstanced(6, pool, ...) and the quad's
// corners come from SV_VertexID, so a dead slot costs one degenerate
// triangle and no memory moves. The pool holds dead slots by design (it is
// a ring, not a compacted list) and at a few thousand slots the whole pool
// is cheaper to walk than to compact.
//
// CUTOUT ONLY for now: alpha-tested, depth-writing, lit like any other
// surface, which is order-independent and needs no sorting (decision 13).
// Additive kinds arrive with the sparks in phase 3, and want their own
// blended PSO.
// ---------------------------------------------------------------------------
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/particles/shaders/particle_common.hlsli"

cbuffer MeshConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;  float far_plane;
    float  wire;     float slot_vertices;
    float  mesh_debug;
    float  texture_mode;
};

StructuredBuffer<Particle> g_pool : register(t0);

// WHAT AN ADDITIVE SPECK IS WORTH, and the whole difficulty is that one
// number cannot serve both ends of the day.
//
// It was 40 nits, which is five stops under middle grey at a daylit
// exposure: correctly invisible, and the reason sparks were filed as never
// drawn. Raised to 3000 they were visible by day and came out WHITE at
// night, which is what a player reported -- and that is not a bug in the
// tonemap. Beside a campfire the meter settles near 2.7 nits of middle
// grey, so anything over about 250 clips every channel and AgX takes it to
// white. An orange ember wants its RED clipped and its green near the
// clip: 40 to 110 nits. In daylight that is invisible, and so is a real
// spark at noon, so NIGHT IS WHAT THESE ARE TUNED FOR.
//
// Per particle, skewed low, so a shower holds dim embers, bright orange
// ones and a few white-hot -- which is the "variety of intensity" a flat
// constant cannot give however it is set.
// A GLINT (ADR-019's pick-up cue) in the same NIGHT nits, scaled to the
// eye by fire_glow as a flame is, so the cue is as findable at noon as at
// midnight -- a few times middle grey and no more: it says "here", it does
// not light the ground. Never under kGlintMinPx across on screen.
static const float kGlintNitsLo = 1.0f;
static const float kGlintNitsHi = 3.0f;
static const float kGlintMinPx = 5.0f;
static const float kGlintTwinkle = 11.0f;   // radians a unit of life
static const float kSparkNitsLo = 8.0f;
static const float kSparkNitsHi = 200.0f;
// ...and it COOLS. An ember leaving a fire is yellow-white and the one
// that has been in the air a second is a dull red: brightness falls faster
// than life does and the green and blue go with it.
static const float kSparkCool = 0.75f;

// --- the flame mode ----------------------------------------------------------
// A FLAME IS MANY SOFT BLOBS, not one textured card. Each lives under a
// second, rising on its own buoyancy and leaning with the wind, and the
// additive pass sums them: dozens overlapping deep at the base read as the
// hot core, a few thinning out at the top as the tongues. Soft alpha is
// allowed here and nowhere else in the layer, because this pass is BLENDED
// and addition commutes -- decision 13's order-independence holds.
//
// Stood UPRIGHT (no tumble: a flame does not roll), taller than wide, and
// it SWELLS as it leaves the bed and then thins to a wisp, which is the
// shape of a tongue of flame seen side on.
//
// The nits are tuned for NIGHT, as the sparks' are and for the same reason
// (their comment says it at length): beside a fire the meter settles near
// 0.13 nits of middle grey, so a blob that clips every channel goes WHITE.
// The core is where many overlap, and is meant to clip towards
// yellow-white; a single blob stays orange. BY DAY they follow the eye up
// (shadow.hlsli's fire_glow), so a flame is as visible at noon as at night.
static const float kFlameNitsLo = 4.0f;
static const float kFlameNitsHi = 14.0f;
static const float kFlameTall = 2.2f;     // height over width
static const float kFlameSwell = 0.15f;   // the share of its life spent growing
static const float kFlameThin = 0.35f;    // what is left of its width at the end

// The most elongated a cutout speck gets: 1 is a disc, and a chip or a
// leaf wants an axis for its tumble to show against.
static const float kFlatMax = 2.4f;

// --- the cloud mode (dust) --------------------------------------------------
// ADR-008 decision 13 forecloses soft alpha, and a puff of dust is the
// first thing to want it: as one opaque disc, `dust_puff` read as a flat
// grey lozenge punched into the ground. The three escapes the ADR names
// are the medium layer, additive, and weighted-blended OIT; what is done
// here is the fourth, which the engine had already invented for the trees
// -- `leaf_cluster` in leaf.hlsli cuts a far leaf card into solid blobs
// rather than halftoning it, and TAA resolves them into a soft crown.
//
// So a cloud particle is cut into SPECKS, and the specks thin as it ages.
// It stays alpha-TESTED: order-independent, depth-writing, no sorting, no
// new target, nothing else in the frame changed (decision 13 intact).
//
// The pattern is fixed in the CARD, not on the screen -- the willow's
// lesson. A screen-fixed pattern stands still while the thing slides under
// it, TAA throws its history away and the result crawls.
static const float kCloudGrow = 3.2f;     // final size over `size_m`
static const float kSpeckVary = 0.22f;    // how far a speck's colour strays
// What share of a NEW MOTE is kept. It is not the cloud's opacity and is
// nowhere near it: the motes overlap about nine deep in the middle of a
// puff, so they compound -- at half a mote the core measured 97% opaque,
// which is exactly what "too opaque" looked like. A sixteenth a mote is
// roughly half the cloud, and that was MEASURED rather than judged:
// --particle-burst's two shots compared over the puff give the share of
// pixels the dust actually took.
// The DEFAULT share of a new mote's pixels, for a row that names none.
// A row's own `opacity` overrides it and rides in six bits of the kind
// word: one constant cannot serve both an axe chip's puff at arm's
// length and a tree's landing cloud ten metres off, because what makes
// a cloud visible is its motes OVERLAPPING and those two clouds are
// nowhere near the same density. 0.06 is the close puff's, measured:
// half a mote came out 97% opaque in the core, and a sixteenth is
// roughly half.
static const float kCloudOpacity = 0.06f;
// How much of the sun a mote actually sends back. A puff of dust is not an
// opaque Lambertian plate: most of the light goes THROUGH it. At the full
// diffuse term a sunlit mote is thousands of nits against a shaded wood,
// every mote clips to white whatever its normal is doing, and the cloud
// reads as one flat cut-out shape -- which is what it did, and no amount
// of silhouette work fixes it, because the billows only show once the near
// side is lit and the far side is not.
static const float kCloudLit = 0.33f;     // ...the share of the sun it returns
static const float kCloudWrap = 0.6f;     // leaf_sun_light's wrap
static const float kCloudThrough = 0.35f; // ...and its transmission

uint hash_pt(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

struct VSOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    nointerpolation float3 colour : TEXCOORD2;
    nointerpolation float3 nrm    : TEXCOORD3;
    nointerpolation float  fade   : TEXCOORD4;
    // A cloud's own: whether this IS one, the share of its life it has
    // spent (0 new, 1 gone), and a per-particle seed, so its specks are
    // its own and stand still in its card while it drifts.
    nointerpolation float4 cloud : TEXCOORD5;
    // Motion vectors (motion.hlsli): where the card is and where it was a
    // frame ago, back along the particle's own velocity.
    float4 mv_now  : TEXCOORD6;
    float4 mv_prev : TEXCOORD7;
};

VSOut vs_core(uint vid, uint iid, bool want_additive) {
    const Particle p = g_pool[iid];
    VSOut o;
    const uint mode = pt_mode(p.kind);
    // A flame is drawn in the ADDITIVE pass and shaped as its own thing.
    const bool flame = mode == PT_MODE_FLAME;
    const bool glint = mode == PT_MODE_GLINT;
    const bool additive = mode == PT_MODE_ADDITIVE || flame || glint;
    const bool cloud = mode == PT_MODE_CLOUD;
    // ...and a TRANSLUCENT one belongs to NEITHER pass here: it is drawn
    // after the composite, sorted (ADR-013). It has to be dropped BY NAME,
    // because both passes walk the whole pool and a mode neither
    // recognises falls through to the cutout branch -- which would draw
    // every wisp of smoke as an opaque alpha-tested card.
    const bool trans = mode == PT_MODE_TRANSLUCENT || mode == PT_MODE_SPRAY;
    const bool mine = !trans && additive == want_additive;
    // Cutout and cloud share a pass and a pipeline: both are alpha-TESTED
    // and depth-writing, and only the cut and the lighting differ, so the
    // pixel shader branches rather than the pool being walked a third
    // time for a handful of motes.
    if (p.life <= 0.0f || !mine) {
        // A dead slot, or one belonging to the other pass: collapse it
        // off screen. One degenerate triangle is the whole cost of not
        // compacting the pool, and of drawing both modes from one.
        o.clip = float4(0.0f, 0.0f, -1.0f, 0.0f);
        o.world = float3(0, 0, 0);
        o.uv = float2(0, 0);
        o.colour = float3(0, 0, 0);
        o.nrm = float3(0, 1, 0);
        o.fade = 0.0f;
        o.cloud = float4(0, 0, 0, 0);
        o.mv_now = float4(0, 0, 0, 0);
        o.mv_prev = float4(0, 0, 0, 0);
        return o;
    }
    // Two triangles from six vertex ids.
    const float2 corner[6] = {
        float2(-1, -1), float2(1, -1), float2(-1, 1),
        float2(1, -1),  float2(1, 1),  float2(-1, 1)};
    const float2 c = corner[vid % 6u];

    float3 to_cam = cam_pos - p.pos;
    const float d = length(to_cam);
    to_cam = d > 1e-4f ? to_cam / d : float3(0, 0, 1);
    float3 up = abs(to_cam.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 right = normalize(cross(up, to_cam));
    up = cross(to_cam, right);

    const float age = saturate(1.0f - p.life / max(p.life0, 1e-3f));
    // A CLOUD GROWS. Dust that keeps one size for its whole life reads as
    // a disc that someone switched off; `size_m` is what it leaves the
    // ground at, and by the end it is kCloudGrow times that. The spread
    // is in the card alone -- the simulation is untouched, so collision,
    // the budgets and the readback see exactly what they did.
    float grow = cloud ? lerp(1.0f, kCloudGrow, sqrt(age)) : 1.0f;
    // A FLAME swells off the bed and thins as it rises.
    if (flame)
        grow = lerp(0.45f, 1.0f, saturate(age / kFlameSwell)) *
               lerp(1.0f, kFlameThin, saturate((age - kFlameSwell) / (1.0f - kFlameSwell)));
    float r = p.size * 0.5f * grow;
    // A GLINT IS NEVER UNDER kGlintMinPx across, so the cue still reads
    // twenty metres off where a few centimetres is a pixel -- and it is
    // DIMMED by the stretch, so a far one is a faint point and not a lamp.
    float glint_dim = 1.0f;
    if (glint) {
        const float4 c0 = mul(float4(p.pos, 1.0f), view_proj);
        const float4 c1 = mul(float4(p.pos + up * r, 1.0f), view_proj);
        const float px = abs(c1.y / max(c1.w, 1e-4f) - c0.y / max(c0.w, 1e-4f)) * 0.5f * l_cluster2.w;
        if (px > 1e-4f && px < kGlintMinPx) {
            glint_dim = px / kGlintMinPx;
            r *= kGlintMinPx / px;
        }
    }
    // IT TUMBLES. A camera-facing quad with no roll is a sticker: a leaf
    // came down perfectly level and a chip flew without turning, which a
    // player noticed before anything else about them. The spin is the
    // particle's own (sign and phase from its seed) and goes with how fast
    // it is moving, so a leaf settling turns lazily and one that has just
    // been shaken off whips round -- no data and no new force, since a
    // card's roll changes nothing but the card.
    //
    // Its clock is the particle's OWN AGE, not the frame's: there is no
    // time in the mesh constants, and age is in the pool already.
    const float spd = length(p.vel);
    const uint sh = hash_pt(p.seed + 977u);
    const float sgn = (sh & 1u) != 0u ? 1.0f : -1.0f;
    const float ang = float(hash_pt(p.seed + 331u) & 0xffffu) * (6.2831853f / 65536.0f) +
                      sgn * (p.life0 - p.life) * (0.5f + 0.9f * spd) *
                      (0.4f + 1.2f * float(sh >> 8 & 0xffu) * (1.0f / 255.0f));
    // A flame stands upright -- no roll -- and is taller than it is wide.
    // A flame stands upright, and so does a glint: its cross is a star's,
    // and a star that rolls reads as a pinwheel.
    const float ca = flame || glint ? 1.0f : cos(ang), sa = flame || glint ? 0.0f : sin(ang);
    float2 cr = float2(c.x * ca - c.y * sa, c.x * sa + c.y * ca);
    // A WATER DROP does not tumble: it lies along its flight, drawn out by
    // how fast it crosses the view, as an eye or a shutter has it.
    if (!additive && !cloud && pt_cut(p.kind) == PT_CUT_DROP) {
        const float2 v2 = float2(dot(p.vel, right), dot(p.vel, up));
        const float vl = length(v2);
        const float2 f = vl > 0.05f ? v2 / vl : float2(0.0f, 1.0f);
        const float len = 1.0f + 0.28f * min(vl, 9.0f);
        cr = float2(f.y, -f.x) * c.x * 0.8f + f * (c.y * len);
    }
    if (flame) cr.y *= kFlameTall;
    o.world = p.pos + (right * cr.x + up * cr.y) * r;
    o.clip = mul(float4(o.world, 1.0f), view_proj);
    o.mv_now = motion_clip_now(o.world - cam_pos);
    o.mv_prev = motion_clip_prev(o.world - p.vel * l_mv.y - cam_pos);
    o.uv = c;
    o.colour = pt_unpack_rgb(p.colour);
    // Every speck a little lighter or darker than its row's colour. Dozens
    // of motes all at exactly one value read as one object; a spread of
    // them reads as a cloud with something inside it. Not for the additive
    // pass, where the spread is in the heat instead.
    if (!additive)
        o.colour *= lerp(1.0f - kSpeckVary, 1.0f + kSpeckVary,
                         float(hash_pt(p.seed + 1289u) & 0xffffu) * (1.0f / 65535.0f));
    // The third slot is whichever pass owns this particle: a cloud's
    // speck seed, or an additive speck's own heat in nits. They are
    // different passes and never both.
    const float hu = float(hash_pt(p.seed + 1013u) & 0xffffu) * (1.0f / 65535.0f);
    const float heat = glint ? lerp(kGlintNitsLo, kGlintNitsHi, hu) * glint_dim
                     : flame ? lerp(kFlameNitsLo, kFlameNitsHi, hu)
                             : lerp(kSparkNitsLo, kSparkNitsHi, hu * hu);
    // How long and thin this cutout speck is. A ROUND speck cannot show
    // that it is turning, however carefully it is spun -- which is why a
    // player said leaves fell without any rotation at all: the shape was
    // a circle, and the roll above was doing nothing visible. An ellipse
    // has an axis, so the same roll reads as a chip flipping and a leaf
    // turning over as it comes down.
    const float aspect = lerp(1.0f, kFlatMax,
                              float(hash_pt(p.seed + 557u) & 0xffffu) * (1.0f / 65535.0f));
    // The fourth slot is the pass's own too: a CLOUD has no cut, so it
    // carries the row's mote thickness there instead.
    // In the additive pass the first slot says FLAME instead: the two
    // passes never share a particle, so the cutout pass's cloud flag and
    // this cannot be confused.
    // A GLINT is 2: the additive pixel shader's third shape.
    o.cloud = float4(glint ? 2.0f : (cloud || flame ? 1.0f : 0.0f), age,
                     cloud ? float(hash_pt(p.seed) & 0xffffu) : (additive ? heat : aspect),
                     cloud ? pt_opacity(p.kind)
                           : glint ? float(hash_pt(p.seed + 71u) & 0xffffu) * (6.2831853f / 65536.0f)   // its twinkle's phase
                                   : float(pt_cut(p.kind)));
    // A speck's shading normal is MOSTLY UP with a little view bias. Facing
    // the camera alone lights every particle the same whatever the sun is
    // doing, which reads as a sticker; straight up goes black edge-on to a
    // low sun. Debris on the ground catches the sky, so up it mostly is.
    o.nrm = normalize(float3(0, 1, 0) + to_cam * 0.35f);
    // A CLOUD MOTE FACES OUTWARD, and that is what gives a puff its volume.
    // Forty motes sharing one normal are forty cards of one colour, and
    // merge into a flat cut-out shape however good the silhouette is: the
    // billows only read once the near side is lit and the far side is not.
    // A sphere emit hands each mote an outward velocity already, so its own
    // direction of travel IS the lump's normal, with enough up and view
    // bias left in to keep it from going black.
    if (cloud) {
        const float vl = length(p.vel);
        const float3 outward = vl > 1e-3f ? p.vel / vl : float3(0, 1, 0);
        o.nrm = normalize(outward * 0.85f + float3(0, 1, 0) * 0.35f + to_cam * 0.2f);
    }
    // The last fifth of a life fades out, so nothing pops.
    o.fade = saturate(p.life / max(p.life0 * 0.2f, 1e-3f));
    return o;
}

VSOut vs_particle(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    return vs_core(vid, iid, false);
}
VSOut vs_particle_add(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    return vs_core(vid, iid, true);
}

// How much of a cloud MOTE survives at this point, and the answer is an
// OPACITY, stochastically.
//
// ADR-008 decision 13 forecloses soft alpha, and dust is the one effect
// that really wants it: a solid mote reads as a pebble however good the
// cloud's silhouette is. What the layer CAN do is spend coverage instead
// of alpha -- keep a share of the pixels at random and let TAA resolve
// them -- which is the trees' dither fade used as translucency rather
// than as a fade. A mote starts at kCloudOpacity and thins to nothing as
// it ages, so the cloud EXPANDS AND THINS instead of shrinking away.
//
// Two things make it work rather than crawl. The pattern is fixed in the
// CARD, so it travels with the mote and TAA averages it into a soft grey
// (a screen-fixed one stands still while the thing slides under it, which
// is the willow's lesson). And the motes OVERLAP: forty of them at half
// coverage compound to a dense middle and a thin edge, which is what a
// volume of dust actually is -- the depth does the work that per-pixel
// alpha would have done.
//
// Still alpha-TESTED: order-independent, depth-writing, no new target
// (decision 13 intact).
float cloud_keep(float2 uv, float age, float seed, float card_px, float opacity) {
    const float rr = dot(uv, uv);
    if (rr > 1.0f) return 0.0f;
    // Half to begin with, thinning to nothing by the end of its life, and
    // falling away towards the rim so a mote has no edge to speak of.
    const float a = (opacity > 0.0f ? opacity : kCloudOpacity) *
                    (1.0f - age * age) * (1.0f - rr * rr);
    if (a <= 0.001f) return 0.0f;
    // A CELL TO THE PIXEL. At a pixel and a half the kept pixels read as
    // FLECKS rather than as thin dust: at this coverage a cell is only
    // kept now and then, so anything bigger than a pixel shows up as a
    // speck of its own instead of dissolving into the resolve.
    const float cells = clamp(card_px, 2.0f, 96.0f);
    const int2 cell = int2(floor((uv * 0.5f + 0.5f) * cells));
    const uint h = hash_pt(uint(cell.x + 37) * 73856093u ^
                           uint(cell.y + 61) * 19349663u ^ uint(seed) * 83492791u);
    return float(h & 0xffffu) * (1.0f / 65535.0f) < a ? 1.0f : 0.0f;
}

SceneOut ps_particle(VSOut i) {
    const uint2 px = uint2(i.clip.xy);
    const float dither = frac(sin(dot(float2(px), float2(12.9898f, 78.233f))) * 43758.5453f);
    const float3 v = normalize(cam_pos - i.world);
    const float3 n = normalize(i.nrm);
    // The card's width in pixels, with uv running -1..1. Taken HERE, in
    // uniform control flow, because a derivative inside the branch below
    // is undefined (see cloud_keep).
    const float card_px = 2.0f / max(fwidth(i.uv.x), 1e-5f);

    if (i.cloud.x > 0.5f) {
        // A CLOUD: cut into specks, and lit as a volume of motes rather
        // than a plate -- `leaf_sun_light`'s wrap and transmission, which
        // is the same problem (dust catches light from every side, and a
        // plate's N.L turns a puff black the moment the sun is behind
        // it). Not a new lighting model: the leaves' one, used again.
        // No screen dither here: the opacity above IS the fade, and it is
        // fixed in the card, where a screen-fixed one would crawl.
        if (cloud_keep(i.uv, i.cloud.y, i.cloud.z, card_px, i.cloud.w) <= 0.0f) discard;
        const float shc = shadow_factor(i.world, n);
        const Surface sc = make_surface(i.colour, 1.0f, n, v);
        // The SKY's share goes down with the sun's, and for the same
        // reason: a mote passes most of what reaches it. Scaling only the
        // direct term left the ambient alone holding the cloud over the
        // clip, and it stayed a flat white cut-out.
        SceneOut co = scene_out(leaf_sun_light(sc.albedo, n, v, kCloudWrap, kCloudThrough, shc) *
                             kCloudLit,
                         (ambient_light(sc, i.world) + local_lights(sc, i.world, i.clip) +
                          flash_light(sc, i.world)) * kCloudLit,
                         i.world, cam_pos, far_plane,
                         // Dust is in the air, not sitting in a crease:
                         // no contact shadow and little AO.
                         0.0f, 0.3f);
        co.motion = motion_uv(i.mv_now, i.mv_prev);
        return co;
    }

    // Cut hard: an alpha TEST, never a blend, so the draw stays
    // order-independent and writes depth like any other opaque surface.
    // The shape is the KIND's (`cut` in particles.json), and it is what
    // the vertex shader's roll shows against -- a disc turning looks like
    // a disc standing still.
    const bool drop = i.cloud.w > 1.5f;
    if (drop) {
        // WATER: fuller behind than ahead.
        const float2 e = float2(i.uv.x * (1.0f + 0.25f * i.uv.y), i.uv.y);
        if (dot(e, e) > 1.0f) discard;
    } else if (i.cloud.w > 0.5f) {
        // A TRIANGLE: a splinter, which is what comes off wood. Three
        // half-planes of an equilateral one with its apex along the card's
        // +y, each edge half the circumradius from the middle. Narrowed
        // across rather than squashed along, so a high aspect is a long
        // thin splinter and not a squat wedge.
        const float2 t = float2(i.uv.x * i.cloud.z, i.uv.y);
        if (dot(t, float2(0.0f, -1.0f)) > 0.5f) discard;
        if (dot(t, float2(0.86602540f, 0.5f)) > 0.5f) discard;
        if (dot(t, float2(-0.86602540f, 0.5f)) > 0.5f) discard;
    } else {
        // A DISC, elongated along the card's own x into an ellipse.
        const float2 e = float2(i.uv.x, i.uv.y * i.cloud.z);
        if (dot(e, e) > 1.0f) discard;
    }
    // The fade is a dither against a screen pattern rather than alpha, for
    // the same reason the trees' distance fade is: TAA resolves a dithered
    // fade and cannot resolve a blend that changes the depth order.
    if (i.fade < dither) discard;

    if (drop) {
        // It gathers light from all round it and through it, and nothing it
        // passes in the air is a crease: no contact shadow, no AO. Lit as a
        // chip of wood is, it flew darker than the spray it came out of.
        const Surface sd = make_surface(i.colour, 0.6f, n, v);
        SceneOut wo = scene_out(leaf_sun_light(sd.albedo, n, v, 0.7f, 0.6f, shadow_factor(i.world, n)),
                                (ambient_light(sd, i.world) + local_lights(sd, i.world, i.clip) +
                                 flash_light(sd, i.world)) * 1.45f,
                                i.world, cam_pos, far_plane, 0.0f, 0.0f);
        wo.motion = motion_uv(i.mv_now, i.mv_prev);
        return wo;
    }
    const Surface s = make_surface(i.colour, 0.8f, n, v);
    const float lam = dot(n, kSunDir);
    const float sh = lam > 0.0f ? shadow_factor(i.world, n) * saturate(lam * 10.0f) : 0.0f;
    SceneOut so = scene_out(sun_light(s, sh),
                            ambient_light(s, i.world) + local_lights(s, i.world, i.clip) +
                                flash_light(s, i.world),
                            i.world, cam_pos, far_plane, 1.0f, 1.0f);
    so.motion = motion_uv(i.mv_now, i.mv_prev);
    return so;
}


// How far an upscaler is told to distrust its history where a glow is
// (ADR-024 phase 4): a spark, a flame or a glint has no motion of its own
// and changes every frame, so accumulating it smears it. Its own coverage,
// times this.
static const float kGlowReactive = 0.9f;

// The additive pass: a spark is a light leaving a speck, not a surface
// catching one, so it is not shaded at all. It goes into the AMBIENT
// target with alpha 0, exactly as the mushrooms' glow and the local
// lights do -- GTAO has no business darkening something that emits.
//
// The fade is smooth here rather than dithered: the pass is blended, so
// there is no depth order to protect and no reason to throw pixels away.
SceneOut ps_particle_add(VSOut i) {
    const float rr = dot(i.uv, i.uv);
    if (rr > 1.0f) discard;
    if (i.cloud.x > 1.5f) {
        // A GLINT (ADR-019): a pick-up cue. A soft round core and a faint
        // four-point cross, in the row's own colour all its life (a spark
        // cools to red; this is not a thing that burns), swelling in and
        // out over its life and TWINKLING on its own phase, so a pile in
        // the grass catches the eye rather than sitting there as a dot.
        const float age = i.cloud.y;
        const float core = saturate(1.0f - rr);
        const float2 a = abs(i.uv);
        const float cross = saturate(1.0f - a.x * 14.0f) * saturate(1.0f - a.y) +
                            saturate(1.0f - a.y * 14.0f) * saturate(1.0f - a.x);
        const float env = sin(3.14159265f * saturate(age));
        const float tw = 0.6f + 0.4f * sin(age * kGlintTwinkle + i.cloud.w);
        // ONE CONTRAST AT EVERY HOUR. fire_glow follows the eye only to
        // the power "Fire by day" (0.9), so a fire is a little less
        // dazzling at noon than at night, which is right for a fire and
        // wrong for a cue: by day it vanished into sunlit grass. The last
        // tenth back, so a glint stands as far over middle grey at noon as
        // at midnight.
        const float nits = i.cloud.z * env * tw * i.fade * pow(max(l_fire.x, 1.0f), 0.1111f);
        SceneOut g;
        g.direct = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g.ambient = float4(fire_glow(i.colour * (nits * (core + 0.25f * cross))), 0.0f);
        g.puddle = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g.motion = float2(kMotionStatic, 0.0f);
        // REACTIVE (ADR-024 phase 4): the glint's own shape is its coverage.
        g.reactive = saturate((core + 0.25f * cross) * env * i.fade) * kGlowReactive;
        return g;
    }
    if (i.cloud.x > 0.5f) {
        // A FLAME. A soft blob, a little fuller at the bottom than the top
        // (the tongue's own taper), cooling from the row's yellow-white to
        // red as it rises and dimming as it goes.
        const float age = i.cloud.y;
        const float taper = 1.0f + 0.25f * i.uv.y;            // narrower up top
        const float2 e = float2(i.uv.x * taper, i.uv.y);
        const float er = dot(e, e);
        if (er > 1.0f) discard;
        const float body = (1.0f - er) * (1.0f - er) * (1.0f - er);
        // In over its first few hundredths of a second, so a blob is not
        // born at full strength in the middle of the bed.
        const float born = saturate(age * 12.0f);
        float3 tint = i.colour;
        // Yellow-white only at the very bottom: orange by a third of the
        // way up and red at the tips, which is what keeps a core of many
        // overlapping blobs from clipping to a white cloud.
        tint.g *= lerp(1.0f, 0.30f, sqrt(age));
        tint.b *= lerp(1.0f, 0.0f, saturate(age * 2.5f));
        const float nits = i.cloud.z * lerp(1.0f, 0.2f, age) * born * i.fade;
        SceneOut f;
        f.direct = float4(0.0f, 0.0f, 0.0f, 0.0f);
        f.ambient = float4(fire_glow(tint * (nits * body)), 0.0f);
        f.puddle = float4(0.0f, 0.0f, 0.0f, 0.0f);
        f.motion = float2(kMotionStatic, 0.0f);
        f.reactive = saturate(body * born * i.fade) * kGlowReactive;
        return f;
    }
    // Soft-edged: a spark is a glow, and a hard rim on one reads as a disc.
    const float core = saturate(1.0f - rr);
    // This speck's own heat (cloud.z carries it for the additive pass) and
    // its cooling: the longer it has been in the air the dimmer and redder
    // it is, which is what an ember does and what stops a shower reading
    // as one brightness of dot.
    const float age = i.cloud.y;
    const float nits = i.cloud.z * lerp(1.0f, 1.0f - kSparkCool, age);
    float3 tint = i.colour;
    tint.gb *= lerp(1.0f, 0.35f, age);
    const float3 glow = tint * (nits * core * core * i.fade);
    SceneOut o;
    o.direct = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.ambient = float4(fire_glow(glow), 0.0f);
    o.puddle = float4(0.0f, 0.0f, 0.0f, 0.0f);
    o.motion = float2(kMotionStatic, 0.0f);   // masked off: the additive pass writes no motion
    o.reactive = saturate(core * core * i.fade) * kGlowReactive;
    return o;
}
