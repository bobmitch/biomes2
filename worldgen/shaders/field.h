// ---------------------------------------------------------------------------
// CANONICAL field function, layers 0 and 1 (ADR-001).
//
// Same dialect rules as noise.h: compiles unmodified as C++ and as HLSL,
// tools/wgslgen emits the WGSL. Everything that evaluates per sample lives
// here. The compute kernel that calls it is hand-written per backend and is
// NOT part of the dialect.
//
// Parameters are passed as scalars because the dialect has no structs. That is
// liveable at two layers and will need revisiting when layer 4 arrives with a
// per-biome height profile -- see ADR-001's open questions.
// ---------------------------------------------------------------------------
#ifndef WORLDGEN_FIELD_H
#define WORLDGEN_FIELD_H
#include "noise.h"

// Layer 0 -- continent mask and edge taper. r is normalised radius, 0 at the
// world centre and 1 at the rim. Past r = 1 the caller drops terrain into the
// void; that is a world-bounds decision, not a field one.
//
// The home-landmass guarantee is a FLOOR, not a lift. An additive dome of
// A*(1 - smoothstep(0, 0.25, r)) puts +3.1 standard deviations of the
// continent noise at the centre, which made the world's highest point sit
// within 640 m of the origin on 59 of 64 seeds. Flooring instead leaves relief
// to the noise now and to the layer-4 biome profiles later, which is where it
// belongs. Measured: peaks inside r < 0.25 fall from 64/64 to 2/64, while the
// central disc gets MORE reliably land (90.6% -> 95.6%).
//
// The floor is blended out across r rather than driven to zero, because
// wg_smax(base, 0, k) is a soft ReLU and would clamp every ocean in the world
// to a uniform shelf -- interior ocean depth collapses sevenfold if you do.
// The radial half of layer 0: the centre floor, the Olympus dome and the edge
// taper, applied to a base that already carries its offset. Split out so the
// land knee can bisect the offset against precomputed noise and still run this
// exact code.
//
// `centre_radius` is how far out the floor (and the dome) blend away; it was
// the literal 0.40 until ADR-015 wanted a central massif inside r 0.12.
//
// `dome_amp` is the ADDITIVE dome the design doc rejected, and ADR-015
// decision 2 brings back on purpose. The objection was exact and still holds:
// an additive bias at the centre puts the world's highest point in the same
// place on every seed. That is what Olympus IS. It is behind a branch rather
// than multiplied by zero so that dome_amp 0 is bit-identical to the world
// before it existed -- the same shape the regime switch has.
//
// `land_edge` is where the LAND ends, as a share of the disc's radius (ADR-021
// phase 2): the taper runs over its last fifth, 0.8 to 1.0 of it. It was the
// disc's own rim until the disc grew past the land (R 12 km, the land still
// 10 km), and at land_edge 1 the arithmetic is the old taper's bit for bit:
// 0.80f * 1.0f is 0.80f exactly.
WG_FN float layer0_shape(float base, float r, float centre_floor, float centre_radius,
                         float dome_amp, float edge_drop, float land_edge) {
    const float t = wg_smoothstep(0.0f, centre_radius, r);
    float lifted = wg_smax(base, centre_floor, 0.01f) * (1.0f - t) + base * t;
    if (dome_amp > 0.0f) lifted = lifted + dome_amp * (1.0f - t);
    return lifted - edge_drop * wg_smoothstep(0.80f * land_edge, land_edge, r);
}

WG_FN float layer0_height(float x, float z, float r, float freq, int octaves, float centre_floor, float edge_drop, float land_offset, uint seed, float voxel) {
    const float base = fbm_lod(x * freq, z * freq, octaves, 2.0f, 0.5f, seed, 1.0f / freq, voxel) + land_offset;
    return layer0_shape(base, r, centre_floor, 0.40f, 0.0f, edge_drop, 1.0f);
}

// --- layer 0, PROTOTYPE: land as a lottery with fences ----------------------
// docs/worldgen-design.md, "Layer 0, proposed". Every switch here defaults to
// off, and off is today's mask bit for bit: the regime is not evaluated, the
// fine noise is not evaluated, and the base is the coarse fbm plus the offset
// in the same order of operations as layer0_height above.
//
// The regime field is a low-frequency fbm, scaled by kRegimeNorm to read in
// standard deviations (a 3-octave fbm's std is 0.248, measured). It sets two
// things locally: an offset on the mask (regime_mean + regime_amp * regime),
// and the weight of a FINE continent noise against the coarse one
// (fine_weight - fine_regime * regime: low regime, more islets). The two
// noises' OUTPUTS are blended, never their frequencies, and divided by
// sqrt((1-w)^2 + w^2) so the blend keeps the noise's spread -- otherwise the
// mix would change how much land a region holds as well as its shape.
//
// A frequency that is constant for a whole seed (the regime's, drawn per seed)
// is not the "never blend noise parameters" mistake; that is about varying
// them across space within one world.
static const float kRegimeNorm = 4.0f;

// --- ADR-021 decision 4 (revised 2026-12-17): MOUNTAINS ----------------------
//
// Massifs, scattered by the seed, lifting LAND only -- each one a height in
// metres added to the finished layer 4 ground before the drainage is traced,
// so the rivers cut gullies down its flanks. Never a cone; what each is made
// of, inside its own footprint:
//
//  - a FOOTPRINT that is an ellipse (elongation e along a seeded axis, the
//    same area as the circle of its base radius), lopsided (the slope on one
//    side of the summit is steeper: a scarp and a dip slope) and domain
//    warped, so no outline is a circle;
//  - a PROFILE 1 - 3q^2 + 2q^3 over q, the warped elliptic distance: a
//    rounded summit and concave lower flanks, flat into the plain at q = 1;
//  - SPURS: ridges radiating from the summit with valleys cut between them,
//    from noise read in the DIRECTION from the summit (the point divided by
//    its own distance -- no angle), so a ray from the top keeps its value and
//    the crests run downhill; faded in away from the summit, where the
//    direction is meaningless;
//  - CRAGS: a ridged fbm over the upper slopes, faded with the voxel like any
//    octave. Everything else is sampled at voxel 0 with periods a coarse LOD
//    resolves (the footprint and spurs are hundreds of metres at least).
//
// Several massifs combine by max(), which is continuous, so a satellite peak
// set beside a parent makes one ridge with two summits.
//
// LAND ONLY, and that is the islandness rule: the lift is scaled by how far
// the continent mask is over the sea (land_fac, over `land_margin` mask
// units), so no coastline moves, and placement keeps every footprint inside
// its landmass so the fade is near zero where it acts -- a large lift times a
// steep fade at a coast is the coarse-LOD failure phase 1's olympus had.
//
// THE BOSS CANDIDATES ARE THE ONE EXCEPTION (decided 2026-12-17): the
// outermost ring's islands leave a natural 305 m massif no room (a third-best
// spot's inscribed radius is ~390 m against the 800-1200 m one wants), so the
// first `boss` massifs are written into layer 0's MASK instead, additively, in
// mask units -- so they may raise land out of the sea round their island, and
// layer 3 sees that land. Placement keeps them from touching any other
// landmass, so the landmass count never changes.
//
// THE MASSIFS' OWN NUMBERS ARE READ BY INDEX (mountain_get). In C++ they are
// arrays in MountainParams. In HLSL they are NOT: a struct of eight
// 32-float arrays is 256 floats of temporaries wherever it is passed, and the
// field function is already at FXC's register budget -- so the including
// shader defines WG_MOUNTAIN_FETCH and serves them from its own constants
// (engine/field/real_field.hlsl), and the loop over them is a real loop.
static const int kMountainMax = 32;

struct MountainOne {
    float cx, cz;
    float h;       // metres of lift at the summit
    float rb;      // base radius, metres
    float ax, az;  // the long axis, a unit vector
    float e;       // elongation >= 1: semi-axes rb*sqrt(e), rb/sqrt(e)
    float asym;    // 0..0.5: the +axis side is that much steeper
};

struct MountainParams {
    int   count;
    int   boss;          // the first `boss` massifs are in the mask (may make land)
    float scale;         // metres per mask unit (continent_scale), for those
    float warp;          // footprint warp, a share of the base radius
    float spur_k;        // how many spurs: the direction noise's frequency
    float spur_depth;    // how deep the valleys between them cut, a share
    float crag;          // crag amplitude, a share of the mountain's height
    float crag_period;   // metres
    float land_margin;   // mask units over the sea the lift fades in over
    uint  seed;
#ifdef __cplusplus
    float cx[kMountainMax];
    float cz[kMountainMax];
    float h[kMountainMax];
    float rb[kMountainMax];
    float ax[kMountainMax];
    float az[kMountainMax];
    float e[kMountainMax];
    float asym[kMountainMax];
#endif
};

#ifdef __cplusplus
WG_FN MountainOne mountain_get(WG_IN(MountainParams) p, int i) {
    MountainOne m;
    m.cx = p.cx[i]; m.cz = p.cz[i]; m.h = p.h[i]; m.rb = p.rb[i];
    m.ax = p.ax[i]; m.az = p.az[i]; m.e = p.e[i]; m.asym = p.asym[i];
    return m;
}
#else
// The including shader serves each massif as two float4s, (cx, cz, h, rb) and
// (ax, az, e, asym). One with no mountain constants gets a flat nothing; its
// count is 0, so nothing reads it.
#ifndef WG_MOUNTAIN_A
#define WG_MOUNTAIN_A(i) float4(0.0f, 0.0f, 0.0f, 1.0f)
#define WG_MOUNTAIN_B(i) float4(1.0f, 0.0f, 1.0f, 0.0f)
#endif
MountainOne mountain_get(MountainParams p, int i) {
    const float4 a = WG_MOUNTAIN_A(i);
    const float4 b = WG_MOUNTAIN_B(i);
    MountainOne m;
    m.cx = a.x; m.cz = a.y; m.h = a.z; m.rb = a.w;
    m.ax = b.x; m.az = b.y; m.e = b.z; m.asym = b.w;
    return m;
}
#endif

// One massif's lift at (x, z), metres; 0 outside its footprint.
WG_FN float mountain_one(float x, float z, float cx, float cz, float h, float rb, float ax, float az,
                         float e, float asym, uint s, WG_IN(MountainParams) p, float voxel) {
    const float dx = x - cx;
    const float dz = z - cz;
    const float reach = rb * (1.0f + p.warp) * (e > 1.0f ? sqrt(e) : 1.0f) * (1.0f + asym);
    if (dx * dx + dz * dz >= reach * reach) return 0.0f;
    // The warp: two low octaves at the footprint's own scale, so the outline
    // wanders by up to `warp` of the radius.
    const float wf = 1.6f / rb;
    const float wx = dx + p.warp * rb * fbm_lod(x * wf, z * wf, 2, 2.0f, 0.5f, s, rb / 1.6f, 0.0f);
    const float wz = dz + p.warp * rb * fbm_lod(x * wf + 37.1f, z * wf - 19.7f, 2, 2.0f, 0.5f, s + 1u, rb / 1.6f, 0.0f);
    const float se = sqrt(e);
    const float along = wx * ax + wz * az;
    const float across = wz * ax - wx * az;
    // Lopsided: the +axis side's radius is shorter, so that flank is steeper.
    const float ra = rb * se * (along > 0.0f ? (1.0f - asym) : (1.0f + asym));
    const float rc = rb / se;
    const float ua = along / ra;
    const float uc = across / rc;
    const float q2 = ua * ua + uc * uc;
    if (q2 >= 1.0f) return 0.0f;
    const float q = sqrt(q2);
    const float env = 1.0f - 3.0f * q2 + 2.0f * q2 * q;
    // Spurs: noise in the direction from the summit. Faded in from q 0.15 to
    // 0.55, so the summit itself is whole and the direction's rapid turning
    // close to it never shows.
    float prof = env;
    if (q > 0.15f) {
        const float nx = ua / q;
        const float nz = uc / q;
        const float n = fbm(nx * p.spur_k, nz * p.spur_k, 2, 2.0f, 0.5f, s + 2u);
        float crest = 1.0f - 2.0f * abs(n);        // 1 on a spur, falling into the valleys
        crest = wg_saturate(crest);
        const float sw = wg_smoothstep(0.15f, 0.55f, q);
        prof = env * (1.0f - p.spur_depth * sw * (1.0f - crest));
    }
    // Crags, over the upper slopes, faded with the voxel.
    const float cf = 1.0f / p.crag_period;
    const float c = 1.0f - 2.0f * abs(fbm_lod(x * cf, z * cf, 3, 2.0f, 0.5f, s + 3u, p.crag_period, voxel));
    return h * (prof + p.crag * env * env * (c - 0.5f));
}

// The highest lift of massifs i0 <= i < i1 at (x, z), metres.
WG_FN float mountain_lift_span(float x, float z, WG_IN(MountainParams) p, float voxel, int i0, int i1) {
    float lift = 0.0f;
    WG_LOOP for (int i = i0; i < i1; i = i + 1) {
        const MountainOne m = mountain_get(p, i);
        // The reach test first and here, so a point far from every massif
        // costs a subtract and a compare per massif and nothing else.
        const float dx = x - m.cx, dz = z - m.cz;
        const float reach = m.rb * (1.0f + p.warp) * (m.e > 1.0f ? sqrt(m.e) : 1.0f) * (1.0f + m.asym);
        if (dx * dx + dz * dz < reach * reach) {
            const float l = mountain_one(x, z, m.cx, m.cz, m.h, m.rb, m.ax, m.az, m.e, m.asym,
                                         p.seed + asuint(i) * 0x9E3779B1u, p, voxel);
            if (l > lift) lift = l;
        }
    }
    return lift;
}

WG_FN float mountain_lift(float x, float z, WG_IN(MountainParams) p, float voxel) {
    return mountain_lift_span(x, z, p, voxel, 0, p.count);
}

// The lift as the ground takes it, for every massif but the boss
// candidates: only over land, faded in over land_margin of the continent
// mask so no coastline moves.
WG_FN float mountain_apply(float h, float continent, float sea_level, float x, float z,
                           WG_IN(MountainParams) p, float voxel) {
    if (p.count <= p.boss) return h;
    const float lf = wg_smoothstep(sea_level, sea_level + p.land_margin, continent);
    if (lf <= 0.0f) return h;
    return h + lf * mountain_lift_span(x, z, p, voxel, p.boss, p.count);
}

// The boss candidates, in the mask: added in mask units, over land and sea
// alike, so they may raise land round their island.
WG_FN float layer0_with_mountains(float base, float x, float z, WG_IN(MountainParams) p, float voxel) {
    if (p.boss <= 0) return base;
    return base + mountain_lift_span(x, z, p, voxel, 0, p.boss) / p.scale;
}

struct Layer0Params {
    float freq;            // coarse continent noise, 1 / feature size
    int   octaves;
    float centre_floor;
    float centre_radius;   // how far out the floor and the dome blend away
    float dome_amp;        // ADR-015's Olympus dome; 0 is the world without it
    float edge_drop;
    float land_offset;     // this SEED's offset: the knee may have lowered it
    float fine_freq;       // fine continent noise
    int   fine_octaves;
    float fine_weight;     // weight of the fine noise at regime 0
    float fine_regime;     // how much the regime moves that weight, per std
    float regime_freq;     // 1 / regime feature size (drawn per seed, or fixed)
    int   regime_octaves;
    float regime_mean;     // mask offset where the regime is average
    float regime_amp;      // mask offset per std of the regime
    int   regime_on;       // 0: the regime is never evaluated (and reads 0)
    float shelf_depth;     // metres the shelf levels at under sea level
    float shelf_width;     // mask units below sea level the shelf spans; 0 is off
    float shelf_regime;    // how much the regime widens the shelf, per std
    // ADR-021 phase 2. Where the land ends, as a share of the disc's radius
    // (layer0_shape's taper), and 1 / (r_land x land radius)^2 in m^-2: the
    // area coordinate the danger rings are laid out in, which the regime's
    // radial bias reads.
    float land_edge;
    float inv_ring_r2;
    // The regime's RADIAL BIAS, in standard deviations of the regime, as a
    // function of t = (r / (r_land x land radius))^2, the danger field's own
    // radial term -- area, never radius (CLAUDE.md's first gotcha).
    // `bias_centre` at the centre fading out by t = inner_t, and `bias_outer`
    // coming in from inner_t to outer_t, held, and going again from rim_t to
    // the land's end at t = 1: the rim is the outer range's (phase 3), and
    // islets there are a tall biome meeting the sea, which is what LOD
    // agreement cannot pass. Both 0 is the world without it, and then it is
    // never evaluated (the branch, not a multiply by zero, as the dome's is).
    float bias_centre;
    float bias_outer;
    float bias_inner_t;
    float bias_outer_t;
    float bias_rim_t;
    // v51: the fine noise's weight added over the centre (fading out by
    // bias_inner_t, as the centre's bias does), and a land offset coming in
    // from t = sea_bias_t0 to the land's end: islands broken by narrow
    // channels in the middle, the seas between them widening outward.
    float fine_bias_centre;
    float sea_bias;
    float sea_bias_t0;
    uint  seed;
    uint  seed_fine;
    uint  seed_regime;
    // ADR-021 decision 4 (revised): the seed's massifs. Only the boss
    // candidates are part of the MASK (layer0_with_mountains); the rest are a
    // land-only height after layer 4 (mountain_apply).
    MountainParams mt;
};

// ADR-021 decision 3: more continental near the centre, broken up through
// the middle rings. The regime already sets both halves of that locally --
// its offset on the mask (more land or less) and the fine noise's weight
// (islets or continents) -- so the bias is added to the REGIME rather than
// to either, and the two move together as they do everywhere else. A
// smooth radial function, so it needs no LOD fade; + - * / only.
WG_FN float layer0_regime_bias(float x, float z, WG_IN(Layer0Params) p) {
    const float t = (x * x + z * z) * p.inv_ring_r2;
    return p.bias_centre * (1.0f - wg_smoothstep(0.0f, p.bias_inner_t, t))
         + p.bias_outer * wg_smoothstep(p.bias_inner_t, p.bias_outer_t, t)
                        * (1.0f - wg_smoothstep(p.bias_rim_t, 1.0f, t));
}

// Layer 0's noise before the radial shape and the offset: n is the blended
// continent noise with the regime's offset added; regime is the regime in
// standard deviations (0 when it is off).
struct Layer0Noise {
    float n;
    float regime;
};

WG_FN Layer0Noise layer0_noise(float x, float z, WG_IN(Layer0Params) p, float voxel) {
    Layer0Noise o;
    float n = fbm_lod(x * p.freq, z * p.freq, p.octaves, 2.0f, 0.5f, p.seed, 1.0f / p.freq, voxel);
    float regime = 0.0f;
    if (p.regime_on != 0) {
        regime = kRegimeNorm * fbm_lod(x * p.regime_freq, z * p.regime_freq, p.regime_octaves, 2.0f, 0.5f, p.seed_regime, 1.0f / p.regime_freq, voxel);
        if (p.bias_centre != 0.0f || p.bias_outer != 0.0f) regime = regime + layer0_regime_bias(x, z, p);
    }
    // v51: the centre broken up by the fine noise, and the seas widening
    // outward -- each a smooth radial function, so no LOD fade; + - * / only.
    float fine_bias = 0.0f, sea = 0.0f;
    if (p.fine_bias_centre != 0.0f || p.sea_bias != 0.0f) {
        const float t = (x * x + z * z) * p.inv_ring_r2;
        fine_bias = p.fine_bias_centre * (1.0f - wg_smoothstep(0.0f, p.bias_inner_t, t));
        // In from t0 to the regime's outer_t, held, and out again by the
        // rim band's start: the outermost ring (t > rim_t) keeps its land for
        // the boss massifs -- faded ACROSS that ring, two seeds in 200 came
        // up short of a boss candidate.
        const float mid = 0.5f * (p.bias_outer_t + p.bias_rim_t);
        sea = p.sea_bias * wg_smoothstep(p.sea_bias_t0, p.bias_outer_t, t) *
              (1.0f - wg_smoothstep(mid, p.bias_rim_t, t));
    }
    const float wf = wg_saturate(p.fine_weight - p.fine_regime * regime + fine_bias);
    if (wf > 0.0f) {
        const float fine = fbm_lod(x * p.fine_freq, z * p.fine_freq, p.fine_octaves, 2.0f, 0.5f, p.seed_fine, 1.0f / p.fine_freq, voxel);
        const float wc = 1.0f - wf;
        n = (n * wc + fine * wf) / sqrt(wc * wc + wf * wf);
    }
    if (p.regime_on != 0) {
        n = n + (p.regime_mean + p.regime_amp * regime);
    }
    // After the blend, which rescales what it mixes: an offset on the mask.
    n = n + sea;
    o.n = n;
    o.regime = regime;
    return o;
}

// The archipelago alone, without the boss candidates' land: what the LAND
// FRACTION counts, so the boss peaks' growth is not read as a land change.
WG_FN float layer0_mask_base(float x, float z, float r, WG_IN(Layer0Params) p, float voxel) {
    const Layer0Noise o = layer0_noise(x, z, p, voxel);
    return layer0_shape(o.n + p.land_offset, r, p.centre_floor, p.centre_radius, p.dome_amp, p.edge_drop, p.land_edge);
}

WG_FN float layer0_mask(float x, float z, float r, WG_IN(Layer0Params) p, float voxel) {
    return layer0_with_mountains(layer0_mask_base(x, z, r, p, voxel), x, z, p.mt, voxel);
}

// The shelf's width where the regime reads `regime`. Never below a tenth of
// the set width, so a shelf that is on stays continuous at the coast.
WG_FN float layer0_shelf_width(WG_IN(Layer0Params) p, float regime) {
    if (p.shelf_width <= 0.0f) return 0.0f;
    const float w = p.shelf_width * (1.0f - p.shelf_regime * regime);
    const float lo = 0.1f * p.shelf_width;
    return w > lo ? w : lo;
}

// Metres of water over the seabed `u` mask units below sea level, with a
// shelf. Rational (invariant 9): a quick rise to `depth` (half of it a tenth
// of the way out), then the old slope `scale` coming in as t^4 / (1 + t^4),
// t = u / width. Flat near the coast, the old gradient far out, deeper than
// the old seabed by `depth` there. Positive for every u > 0, so the shelf
// never reaches sea level: it creates no land and moves no coastline.
WG_FN float shelf_depth_at(float u, float scale, float depth, float width) {
    const float t = u / width;
    const float t2 = t * t;
    const float t4 = t2 * t2;
    return depth * t / (t + 0.1f) + scale * u * t4 / (1.0f + t4);
}

// Layer 1 -- the danger field, defined on normalised AREA (r squared), never
// on normalised radius. Disc area grows as r squared, so using radius here
// silently skews every biome quota downstream.
//
// ADR-015 decision 1 runs it INWARD: `1 - (r / r_land)^2` is the area OUTSIDE
// radius r, so the equal-area argument holds unchanged and only the sign of
// the ordering moves. `r_land` normalises to where land actually ends rather
// than to the rim, so the calm band is the outer land ring and not the
// tapered sea -- measured, 99.5% of land lies inside r 0.85, so almost
// nothing is clamped by the saturate at the calm end.
//
// The wobble `w` and its feature size are untouched: they are what puts a
// hostile pocket within sight of spawn, which is the thing that makes seeds
// worth comparing, and inverting the radial term does not change their job.
//
// Measured over land, 16 seeds: the inverted field saturates at 1.0 on 6.2%
// of land where today's saturates at 0.0 on 12.8%. The pile-up changes ends
// and gets SMALLER -- today's flat band is where meadows and forest live and
// the assignment orders them fine, so the inner three biomes meeting a flat
// band is the same situation mirrored, not a new problem.
WG_FN float layer1_danger(float x, float z, float r, float w, float freq, int octaves, uint seed,
                          int invert, float r_land) {
    const float wobble = w * fbm(x * freq, z * freq, octaves, 2.0f, 0.5f, seed);
    if (invert != 0) {
        const float t = r / r_land;
        return wg_saturate(1.0f - t * t + wobble);
    }
    // ADR-021 decision 1: outward again, and normalised to where land
    // actually ends (r_land), so D reaches 1 at the land's edge rather than
    // at the disc's, and the five rings are equal shares of the LAND.
    const float t = r / r_land;
    return wg_saturate(t * t + wobble);
}

// v52: the CENTRE's own share of the wobble, added to an outward danger field
// (invert 0) so that pockets and bands of the next rings reach the calm middle.
// The radial term is near 0 there and the wobble's typical swing is 0.15
// against the 0.24 the third ring's biomes start at, so without this nothing
// but the calmest two or three is ever placed within 2 km of the start.
//
// Two parts, both gone by (r / r_land)^2 = fade, so the outer rings keep
// their order -- the same noise everywhere mixes those instead:
//  - `boost` more of layer1_danger's OWN noise: its pockets, deeper;
//  - `band`, raised along the lines where a second noise crosses zero, which
//    are long and winding: strips a route has to cross or go round. `bw` is
//    that noise's value at a strip's edge.
// Unsaturated: layer1_danger's caller adds it inside the saturate.
WG_FN float layer1_centre(float x, float z, float r, float boost, float freq, int octaves, uint seed,
                          float band, float band_freq, float bw, float fade, float r_land) {
    const float t = r / r_land;
    const float keep = 1.0f - wg_smoothstep(0.0f, fade, t * t);
    if (keep <= 0.0f) return 0.0f;
    float d = 0.0f;
    if (boost != 0.0f) d = boost * fbm(x * freq, z * freq, octaves, 2.0f, 0.5f, seed);
    if (band != 0.0f) {
        const float n = fbm(x * band_freq, z * band_freq, 2, 2.0f, 0.5f, seed + 991u);
        d = d + band * (1.0f - wg_smoothstep(0.0f, bw, abs(n)));
    }
    return d * keep;
}

// --- ADR-015 decision 3: the wall ------------------------------------------
//
// One closed ring at r_wall, over land and sea alike. It is written as a lift
// of the EXCESS above the ground rather than as a ridge added to the height,
// and that is what makes it closed BY CONSTRUCTION rather than by hoping the
// numbers work out:
//
//   top  = max(abs_m, h + rise_m)
//   h'   = h + (top - h) * shape(u)
//
// so the crest is at least `rise_m` above whatever ground is there AND at
// least `abs_m` above sea level, at every point of the ring, whatever the
// seed. An additive ridge cannot promise either: over deep water the seabed
// is 140 m down, so 120 m of ridge leaves it 20 m UNDER the sea, and where
// the ring crosses highland above the crest it would do nothing at all.
//
// `shape` is a trapezoid in u = distance from the ring over its half width:
// flat across the top, then a straight skirt over the last `taper` of it. A
// parabola was the obvious profile and is not sheer enough -- its slope at
// the foot is 2 * height / half_width, which at any width that reads as a
// wall is a hillside. Rational and comparisons only (invariant 9).
WG_FN float wall_shape(float d, float half_width, float taper) {
    if (half_width <= 0.0f) return 0.0f;
    const float u = d / half_width;
    if (u >= 1.0f) return 0.0f;
    const float flat = 1.0f - taper;
    if (u <= flat) return 1.0f;
    return (1.0f - u) / taper;   // taper > 0: the loader refuses 0
}

// r_m, r_wall_m and crest_m are metres; the crest is ONE height for the whole
// ring, solved per seed (worldgen::solve_wall_crest) against the ground the
// ring actually crosses.
//
// A crest written as "the local ground plus a rise" is NOT closed, and that
// cost a measurement: wall_apply lifts by the crest where the shape is 1 and
// leaves the ground alone at the skirt's foot, so a relative crest climbs
// with any hillside the ring crosses and a player walks in over the top and
// DOWN onto ground that was already higher. 2759 such places over 200 seeds,
// the crest 108.5 m below the ground beside it at worst.
//
// Applied AFTER the river carve, where the flat sites are applied, and for
// the same kind of reason: layer 5 traces its drainage on the finished
// heightfield, and a wall inside that heightfield turns the whole interior
// into one filled basin at crest height. Traced first and walled after, the
// ring simply dams what it crosses.
struct WallParams {
    float r_wall_m;        // the solved nominal radius
    float half_width;
    float taper;
    float crest_m;         // the seed's solved crest, metres above sea level
    float wander_m;        // plan wander amplitude, 0 = a true circle
    float wander_period;
    float crest_noise_m;   // one-sided noise on the top, 0 = a plane
    float crest_period;
    // v29: the FACE, and these are the only numbers in this struct that are
    // read by the 3D density alone (wall_face_carve). See its comment for why
    // the face cannot be shaped from here.
    float face_relief_m;   // radial, metres CUT BACK; 0 = a bare cone
    float face_period;     // along the face
    float face_stretch;    // y sampled this many times slower: vertical flutes
    float face_keep;       // the share of its lift a gully must leave standing
    int   face_octaves;
    float strata_m;        // radial, metres of bedding; 0 = none
    float strata_period;   // bed spacing, in metres of ALTITUDE
    float strata_tilt;     // how fast a bed wanders in plan, 0 = dead level
    // v30: the TALUS apron. A HEIGHTFIELD term, read by wall_apply, so unlike
    // the face above it every caller of terrain_height gets it for nothing.
    float talus_rise_m;    // how high it banks against the cliff; 0 = none
    float talus_run_m;     // how far out it reaches from the foot
    float talus_curve;     // 0 a straight cone, -> 1 concave
    float talus_vary;      // how much the FACE's own noise thickens it
    uint  seed;
};

// WHERE THE RING IS at a point, which since v27 is not one radius.
//
// The noise is sampled at the point PROJECTED ONTO THE NOMINAL RING, so it
// varies along the ring with no angle anywhere -- x and z scaled by
// r_wall_m / r_m, which is one divide and the sqrt the caller already has.
// solve_wall_crest's own comment rules out indexing a crest profile BY ANGLE
// because that needs atan, which invariant 9 forbids upstream of the hash;
// projecting the point instead needs no angle, no table and no index.
//
// VOXEL 0 ON PURPOSE. octave_weight reads a voxel of 0 as "no fade", and this
// one must not fade: it moves the ring's RADIUS, and the skirt turns a metre
// of radius into about 13 m of height, so a faded wander would put the face
// somewhere else at a coarse LOD and disagree with LOD 0 by the whole crest.
// The period is kept long enough to be resolved at the coarsest voxel
// instead. Anything that wants fine detail on this wall adds a HEIGHT, which
// fades safely, and that is what crest_noise_m is.
//
// EVERY caller that asks where the wall is must come through here, or the
// exclusion zones drift away from the geometry: worldgen::wall_near is what
// keeps trees, rocks, forage, the flat sites, layer 11's sites and the spawn
// off the ring, and a wall that wanders out from under its own exclusion
// grows trees on its face.
WG_FN float wall_ring_radius(float x, float z, float r_m, WallParams p) {
    if (p.wander_m <= 0.0f || r_m <= 1.0f) return p.r_wall_m;
    const float k = p.r_wall_m / r_m;
    const float f = 1.0f / p.wander_period;
    const float n = fbm_lod(x * k * f, z * k * f, 3, 2.0f, 0.5f,
                            p.seed, p.wander_period, 0.0f);
    return p.r_wall_m + p.wander_m * n;
}

// The crest at a point: the solved minimum, plus v27's one-sided noise.
//
// Sampled in WORLD space, not along the ring, so the top picks up whatever the
// field says where it stands and the detail follows the meander for free.
// 0.5 * (1 + n) is the one-sided remap: the mean lifts the ring by half the
// amplitude, which solve_wall_crest does not need to know about because adding
// to the crest cannot open it.
WG_FN float wall_crest_at(float x, float z, WallParams p, float voxel) {
    if (p.crest_noise_m <= 0.0f) return p.crest_m;
    const float f = 1.0f / p.crest_period;
    const float n = fbm_lod(x * f, z * f, 4, 2.0f, 0.5f,
                            p.seed + 0x9E3779B1u, p.crest_period, voxel);
    return p.crest_m + p.crest_noise_m * 0.5f * (1.0f + n);
}

// The ring's lift, given the distance from the ring at which its profile
// should be read. ONE definition of the profile with TWO callers: wall_apply
// passes the plan distance, and v29's wall_face_carve passes that distance
// displaced by the face's relief, which is the whole of how a 3D cliff is
// made out of a 2.5D ring. A second copy of these five lines would be a
// second place for the two to drift apart.
WG_FN float wall_lift(float h, float x, float z, float d, WallParams p, float voxel) {
    const float s = wall_shape(d, p.half_width, p.taper);
    if (s <= 0.0f) return h;
    const float crest = wall_crest_at(x, z, p, voxel);
    if (crest <= h) return h;   // never LOWER the ground
    return h + (crest - h) * s;
}

// r_m and the params are metres. The crest is ONE height for the whole ring,
// solved per seed (worldgen::solve_wall_crest) against the ground the ring
// actually crosses, and v27's noise only ever ADDS to it.
//
// A crest written as "the local ground plus a rise" is NOT closed, and that
// cost a measurement: wall_apply lifts by the crest where the shape is 1 and
// leaves the ground alone at the skirt's foot, so a relative crest climbs
// with any hillside the ring crosses and a player walks in over the top and
// DOWN onto ground that was already higher. 2759 such places over 200 seeds,
// the crest 108.5 m below the ground beside it at worst. One-sided noise
// keeps the solved crest as the top's MINIMUM, so that failure cannot come
// back; two-sided noise anywhere on the top reopens it exactly.
//
// Applied AFTER the river carve, where the flat sites are applied, and for
// the same kind of reason: layer 5 traces its drainage on the finished
// heightfield, and a wall inside that heightfield turns the whole interior
// into one filled basin at crest height. Traced first and walled after, the
// ring simply dams what it crosses.
// wall_talus and wall_apply are FURTHER DOWN, past wall_face_cut: v30's
// apron is modulated by the face's own noise, so wall_apply now depends on
// ridged3, and ridged3 lives with layer 6. One definition of that noise is
// worth more than keeping the ring's code in one place.

// --- layer 4: height composition -------------------------------------------
//
// Blend the resulting HEIGHTS across a cell boundary, never the noise
// parameters. Interpolating octave counts and lacunarity produces mush at
// exactly the place the player is looking, so each neighbouring cell's profile
// is evaluated in full and only the metres are mixed.
//
// The per-biome shaping parameters travel as a BiomeProfile struct. They were
// eleven loose scalars while a WGSL generator forbade structs; ADR-002
// retired that, and layer 6's cave parameters would have made it thirteen.

// How far a ridged crest is rounded, in noise units: |n| becomes
// sqrt(n*n + k*k) near the crest and stays |n| away from it.
//
// The ridged noise's 1 - 2|n| is a knife-edge, and a voxel grid samples a
// knife-edge as zigzag teeth: the "toothed ledges" along every ridge line,
// 2.7% of a rough hillside (engine --mesh-debug 2). Rounding the crest cut
// that to 1.8% at this k and the teeth went with it. It also lowers each
// crest's tip by up to 2k in ridged units, so ridged land reads slightly
// more weathered; that trade was chosen by eye at k = 0.05 over 0.1.
//
// sqrt(n*n + k*k) - k would keep the tips and lift EVERYTHING else by 2k --
// whole ridged hillsides rose many metres in the A/B. Do not "fix" it to that.
// sqrt only: invariant 9.
static const float kCrestRound = 0.05f;

WG_FN float crest_abs(float n, float k) {
    return k > 0.0f ? sqrt(n * n + k * k) : abs(n);
}

// fBm with a warp from rolling to ridged. ridge_blend 0 is plain fBm; 1 is
// ridged peaks. Not a blend of billow against ridged -- those are mirror
// images of each other and cancel to a flat field at the midpoint.
WG_FN float fbm_shaped(float x, float y, int octaves, float lacunarity, float gain, float ridge_blend, uint seed, float base_period, float voxel) {
    float amp = 1.0f;
    float freq = 1.0f;
    float sum = 0.0f;
    float norm = 0.0f;
    for (int o = 0; o < octaves; o = o + 1) {
        const float n = simplex2(x * freq, y * freq, seed + asuint(o) * 0x9E3779B1u);
        const float ridged = 1.0f - 2.0f * crest_abs(n, kCrestRound);
        const float v = n * (1.0f - ridge_blend) + ridged * ridge_blend;
        const float w = octave_weight(base_period / freq, voxel);
        sum = sum + amp * w * v;
        norm = norm + amp;
        amp = amp * gain;
        freq = freq * lacunarity;
    }
    if (norm > 0.0f) { return sum / norm; }
    return 0.0f;
}

// A rational bias curve, NOT pow(t, flatness). Same shape -- identity at
// flatness 1, pushes towards the base elevation above it and towards peaks
// below it, endpoints fixed at 0 and 1 -- but built from multiply and divide
// only, so it is bit-identical on every platform.
//
// pow is a libm function and is not exactly specified: glibc and the MSVC CRT
// disagree by an ULP. Layer 4 absorbed that, because its output is continuous.
// Layer 5 does not: the drainage network is a DISCRETE function of this
// heightfield, so one ULP flips a depression-fill comparison and the river
// moves. It cost three of eight golden seeds across platforms before CI caught
// it. The denominator is flatness*(1-t) + t, positive for any flatness > 0.
WG_FN float flatness_curve(float t, float flatness) {
    return t / (flatness * (1.0f - t) + t);
}

// The shaping half of a BiomeArchetype, which is all layer 4 needs. Kept here
// rather than taking the archetype directly so worldgen/shaders/ stays
// independent of the table format, and so the same struct can be packed into
// a constant buffer for the HLSL path.
struct BiomeProfile {
    float base_elevation;
    float amplitude;
    int   octaves;
    float lacunarity;
    float gain;
    float ridge_blend;
    float flatness;
    float detail_amp;    // metres of the shared micro-relief (layer4_detail)
    float detail_fine_amp;  // ... and of the fine band, a second field of its own
    // ADR-021 phase 6d: karst TERRACES (layer4_terrace); step 0 is none.
    float terrace_step;     // metres between treads
    float terrace_riser;    // the share of a step that is the riser, 0..1
    float terrace_fine;     // how much of the fine octaves rides on the treads
    // layer 6
    float overhang_strength;
    float strata_m;         // ADR-021 6e: the bedding cut's depth, metres of density (strata_carve)
    float cave_density;
    float cave_depth_min;
    float cave_depth_max;
};

// ADR-021 phase 6d: karst TERRACES. A height quantised into treads `step`
// metres apart, each joined to the next by a riser that is `riser` of a
// step wide (smoothstep across it), centred on the half step so the mean
// height is kept. A riser multiplies the slope by 1 / riser -- and with it
// any difference the octave fade leaves between LODs -- so the riser WIDENS
// with the voxel (never under kTerraceVoxels voxels of height) and at a voxel
// a step's size the terraces are gone: they fade like an octave does, which
// is the LOD gotcha's rule. floor is in the dialect (invariant 9); applied to
// one biome's height before the blend, never to a noise parameter.
//
// kTerraceVoxels is ONE, and that was measured, not reasoned: the input is
// the coarse octaves alone (kTerraceDrop), which are the same at every LOD
// finer than ~50 m, so a sharp riser costs LOD agreement nothing there --
// what costs it is a DIFFERENT terrace shape at a coarse LOD than at LOD 0.
// Over 200 seeds the worst LOD reads 0.98 of a voxel at 3 and 1.46 at 4
// (FAIL); at 1 the terraces keep their shape until a step is a voxel tall.
#define kTerraceVoxels 1.0f
// The terraces are cut from all but the last kTerraceDrop octaves: rift's
// rough upper octaves (gain 0.56, ridged) carried a height back and forth
// across a riser every few metres, so a tread read as a jitter of +-3 m.
#define kTerraceDrop 3

WG_FN float layer4_terrace(float h, float base, float step, float riser, float voxel) {
    if (step <= 0.0f) return h;
    float w = riser;
    const float wmin = kTerraceVoxels * voxel / step;
    if (w < wmin) w = wmin;
    if (w >= 1.0f) return h;
    const float k = (h - base) / step;
    const float f = floor(k);
    const float t = k - f;
    const float u = wg_saturate((t - 0.5f + 0.5f * w) / w);
    const float s = u * u * (3.0f - 2.0f * u);
    // At w -> 1 this is base + step * (f + smooth t): the identity's shape,
    // so the fade into "no terraces" has no step of its own.
    return base + step * (f + s);
}

// One biome's profile, in metres.
//
// ONE loop, written out here rather than calling fbm_shaped twice, because
// FXC inlines everything and this function is inlined per biome cell and per
// field evaluation: a second and third fbm loop for the terraced path took a
// shader over the 4096 temp-register limit (X4505, CLAUDE.md). The loop is
// fbm_shaped's own arithmetic in fbm_shaped's order, so for a biome without
// terraces (oc == octaves, every octave into `sc`) the result is the same to
// the bit and nothing else moves.
WG_FN float layer4_profile(float x, float z, float freq, BiomeProfile p, uint seed, float voxel) {
    const int oc = (p.terrace_step > 0.0f && p.octaves > kTerraceDrop) ? p.octaves - kTerraceDrop : p.octaves;
    const float bx = x * freq, bz = z * freq, bp = 1.0f / freq;
    float amp = 1.0f, f = 1.0f, sc = 0.0f, sf = 0.0f, norm = 0.0f;
    for (int o = 0; o < p.octaves; o = o + 1) {
        const float n = simplex2(bx * f, bz * f, seed + asuint(o) * 0x9E3779B1u);
        const float ridged = 1.0f - 2.0f * crest_abs(n, kCrestRound);
        const float v = n * (1.0f - p.ridge_blend) + ridged * p.ridge_blend;
        const float w = octave_weight(bp / f, voxel);
        if (o < oc) sc = sc + amp * w * v;
        else        sf = sf + amp * w * v;
        norm = norm + amp;
        amp = amp * p.gain;
        f = f * p.lacunarity;
    }
    const float nc = norm > 0.0f ? sc / norm : 0.0f;
    const float hc = p.base_elevation + p.amplitude * (flatness_curve(wg_saturate(nc * 0.5f + 0.5f), p.flatness) * 2.0f - 1.0f);
    if (oc == p.octaves) return hc;
    // ADR-021 6d: terrace the COARSE octaves, then lay terrace_fine of the
    // fine ones back on top, so they roughen a tread rather than flip it
    // across a riser.
    const float nf = sf / norm;
    const float hf = p.base_elevation + p.amplitude * (flatness_curve(wg_saturate((nc + nf) * 0.5f + 0.5f), p.flatness) * 2.0f - 1.0f);
    return layer4_terrace(hc, p.base_elevation, p.terrace_step, p.terrace_riser, voxel) + (hf - hc) * p.terrace_fine;
}

// Layer 4's micro-relief: one field for every biome, which each scales by its
// own detail_amp before the heights are blended. Faded by voxel like every
// other octave, so LOD levels agree.
WG_FN float layer4_detail(float x, float z, float period, int octaves, float gain, uint seed, float voxel) {
    const float f = 1.0f / period;
    return fbm_lod(x * f, z * f, octaves, 2.0f, gain, seed, period, voxel);
}

// Layer 4's ROUGHNESS: where the fine band is quiet and where it is loud.
// One slow field shared by every biome, pushed towards its two ends so the
// land reads as patches -- a smooth lawn, then broken hummocky ground --
// rather than a uniform medium. Each biome turns it into a multiplier on its
// own detail_fine_amp between its own `rough` lo and hi, before the heights
// are blended, so blending the heights blends the amplitudes exactly. Not
// faded by voxel: it multiplies a band that is itself gone past an 8 m
// voxel. A period of 0 is off (every biome at 1).
// It is layer4_detail's own field at two octaves and no fade, so the GPU
// can run all three of layer 4's micro-relief fields through ONE call site
// (real_field.hlsl): a third inlined copy blew cs_vertices' register budget.
static const float kRoughContrast = 0.32f;
WG_FN uint rough_seed(uint s_detail_fine) { return s_detail_fine ^ 0xA5C3E1F7u; }
WG_FN float rough_mask(float n, float period) {
    if (period <= 0.0f) return -1.0f;
    return wg_smoothstep(-kRoughContrast, kRoughContrast, n);
}
WG_FN float layer4_roughness(float x, float z, float period, uint s_detail_fine) {
    if (period <= 0.0f) return -1.0f;
    return rough_mask(layer4_detail(x, z, period, 2, 0.5f, rough_seed(s_detail_fine), 0.0f), period);
}
WG_FN float rough_scale(float lo, float hi, float m) {
    if (m < 0.0f) return 1.0f;
    return lo + (hi - lo) * m;
}

// --- layer 5b: flat sites ---------------------------------------------------
// A site pulls the ground to `level` over its pad and eases back to the
// terrain across its shoulder. Sites never overlap (world.cpp places one in
// the middle of each candidate cell), so a point is inside at most one.
WG_FN float flat_apply(float h, float x, float z, float cx, float cz,
                       float radius, float shoulder, float level) {
    const float dx = x - cx;
    const float dz = z - cz;
    const float d2 = dx * dx + dz * dz;
    const float outer = radius + shoulder;
    if (d2 >= outer * outer) return h;
    float t = 1.0f;
    if (d2 > radius * radius) t = 1.0f - wg_smoothstep(radius, outer, sqrt(d2));
    return h + (level - h) * t;
}

// --- layer 11: site stamps (ADR-015 decision 6) -----------------------------
//
// THREE OF THE FIVE STAMP KINDS ARE ONE VERB. `flat_apply` above pulls the
// ground to a level over a footprint and eases back across a shoulder, and
// nothing in it requires the level to be the footprint's own mean or the
// footprint to be a disc. A `pad` is flat_apply with the mean; a
// `sunken_floor` is flat_apply with `mean - depth` (or `min - depth`); a
// `trench` is flat_apply with the distance measured to a POLYLINE instead of
// to a point, which the caller does -- `site_level` is flat_apply written
// against a distance that is already in hand.
//
// Only `bowl` and `terraces` are new geometry. Decision 6 said so and it is
// right: a curved floor under a raised lip, and steps.

// flat_apply, given the distance rather than the centre: the shared body of
// pad, sunken_floor and trench. `d` is metres to the footprint -- to a point
// for a disc, to the polyline for a channel.
WG_FN float site_level(float h, float d, float inner, float shoulder, float level) {
    const float outer = inner + shoulder;
    if (d >= outer) return h;
    float t = 1.0f;
    if (d > inner) t = 1.0f - wg_smoothstep(inner, outer, d);
    return h + (level - h) * t;
}

// A crater: a paraboloid floor `depth` below the reference level at the
// middle, rising to `level + rim` at the footprint's edge, then eased back to
// the ground across the shoulder.
//
// The floor and the lip are ONE expression rather than two blended terms, so
// the profile is continuous at the rim by construction: at u = 0 it is
// level - depth and at u = 1 it is level + rim, with no seam to tune. Past
// the rim the TARGET holds at level + rim and the WEIGHT eases, which is the
// pad's own rule and what keeps the join smooth.
// ADR-021 phase 6c+ (v44): how much of layer 6's overhang survives at
// distance d from a STAMPED site's middle (its centre, or its polyline): none
// inside the footprint, easing back over the shoulder, all of it past. A
// stamp makes a floor in the HEIGHT, and layer 6 then added its 3D lumps on
// top of it -- 25 m of relief over a pad level to 0.000 m, 7 m of rock over a
// karst ruin's floor, a drowned aqueduct's trench filled back in. The site's
// own footprint and shoulder, so the fade is exactly as wide as the stamp.
WG_FN float site_overhang_keep(float d, float radius, float shoulder) {
    return wg_smoothstep(radius, radius + shoulder, d);
}

WG_FN float site_bowl(float h, float d, float radius, float shoulder,
                      float level, float depth, float rim) {
    const float outer = radius + shoulder;
    if (d >= outer) return h;
    float target = level + rim;
    float t = 1.0f;
    if (d <= radius) {
        const float u = d / radius;
        const float u2 = u * u;
        target = level - depth * (1.0f - u2) + rim * u2;
    } else {
        t = 1.0f - wg_smoothstep(radius, outer, d);
    }
    return h + (target - h) * t;
}

// A terraced pad: `steps` level rings, each one `rise` lower than the one
// inside it, so the middle is the platform and the ground is met at the rim.
// `floor` is in the dialect (invariant 9 allows it); the quantisation is the
// point, not an artefact -- a terrace is a step.
WG_FN float site_terraces(float h, float d, float radius, float shoulder,
                          float level, int steps, float rise) {
    const float outer = radius + shoulder;
    if (d >= outer) return h;
    float band = 0.0f;
    float t = 1.0f;
    if (d <= radius) {
        const float fs = float(steps);
        band = floor(d / radius * fs);
        if (band > fs - 1.0f) band = fs - 1.0f;
    } else {
        band = float(steps - 1);
        t = 1.0f - wg_smoothstep(radius, outer, d);
    }
    return h + ((level - band * rise) - h) * t;
}

// Distance from (x, z) to the segment (ax, az)-(bx, bz). A trench's polyline
// is walked by the caller, which takes the least of these: which segments are
// near a sample is an index question and stays outside the dialect, exactly
// as it does for the rivers and the cave capsules.
WG_FN float site_seg_distance(float x, float z, float ax, float az, float bx, float bz) {
    const float vx = bx - ax, vz = bz - az;
    const float wx = x - ax,  wz = z - az;
    const float vv = vx * vx + vz * vz;
    float t = 0.0f;
    if (vv > 0.0f) {
        t = (wx * vx + wz * vz) / vv;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
    }
    const float dx = wx - vx * t, dz = wz - vz * t;
    return sqrt(dx * dx + dz * dz);
}

// A cell's blend weight, from its distance dk, the nearest cell's d0 and the
// FIFTH nearest's d5. Shared by every caller on both backends.
//
// The blend only ever looks at the four nearest cells, and a weight that is
// non-zero out to `width` beyond the nearest can be carried by a fifth. Where
// the fourth and fifth trade places -- a straight bisector -- that weight
// vanished in one step. Measured over 300 random 3 km lines on one seed:
// 791 steps of more than a metre in the heightfield, the largest 63 m, and
// the same cut multiplied by layer 6 drew 1.2 m overhang walls along the
// bisector that rendered as a dark serrated seam.
//
// Subtracting the weight the fifth cell WOULD have makes every weight reach
// zero exactly as its cell ties with the fifth, so the swap is continuous.
// Wherever the fifth is beyond `width`, which is most of the world, the
// subtraction is zero and the weight is what it always was.
WG_FN float blend_weight(float dk, float d0, float d5, float width) {
    float t5 = 1.0f - (d5 - d0) / width;
    if (t5 < 0.0f) t5 = 0.0f;
    const float t = 1.0f - (dk - d0) / width - t5;
    return t > 0.0f ? t * t : 0.0f;
}

// What a land-biome blend divides by. `wland` is the summed weight of the
// LAND cells, `wall` of every cell including ocean ones (which carry no
// profile).
//
// Dividing by wland alone renormalises over land, which is the design -- a
// land biome's profile reaches all the way to its coast. But where the only
// land cell among the four is the one leaving, its weight falls to zero while
// its renormalised SHARE stays 100%, and the value drops off a cliff when it
// goes: v9's continuous weights still left a 63 m height step and 351 overhang
// walls over a metre, every one with three ocean cells nearest.
//
// Flooring the divisor at 5% of the total weight fades the land profile out
// across that fringe instead. Anywhere land holds 5% of the weight the result
// is exactly the old one. The floor is RELATIVE to the total because near a
// five-way junction every weight shrinks together, and an absolute floor
// would flatten real land there.
WG_FN float blend_divisor(float wland, float wall) {
    const float floor_w = 0.05f * wall;
    return wland > floor_w ? wland : floor_w;
}

// Weighted mix of up to four neighbouring cells' heights. Weights come from
// smoothed distance to the cell boundary and are the caller's business: which
// cells are near a point is an index question, not a field one. `wall` is the
// total weight including ocean cells, whose h and w the caller passes as 0.
WG_FN float layer4_blend(float h0, float w0, float h1, float w1, float h2, float w2, float h3, float w3, float wall) {
    const float wsum = w0 + w1 + w2 + w3;
    const float div = blend_divisor(wsum, wall);
    if (div > 0.0f) {
        return (h0 * w0 + h1 * w1 + h2 * w2 + h3 * w3) / div;
    }
    return h0;
}

// Final ground height in metres: the biome profiles laid over the shared
// continental base, faded out as the continent mask drops to sea level so the
// coastline does not step.
WG_FN float layer4_height(float continent, float continent_scale, float blended, float sea_level) {
    const float land = wg_smoothstep(sea_level, sea_level + 0.12f, continent);
    return continent * continent_scale + blended * land;
}

// How much of layer 4's MICRO-relief (the detail and fine bands) a point
// keeps: it fades in over the first `detail_land` of the continent mask above
// sea level (0.02, 2.8 m) where the biome profiles take 0.12 (17 m). The long
// fade is there so the big relief cannot move a coastline; applied to the
// micro-relief too it left every low meadow with a third of its hummocks --
// the start biomes sit 5-15 m up. 0 gives the old 0.12, bit for bit.
static const float kDetailLand = 0.02f;
WG_FN float layer4_detail_fade(float continent, float sea_level, float detail_land) {
    const float reach = detail_land > 0.0f ? detail_land : 0.12f;
    return wg_smoothstep(sea_level, sea_level + reach, continent);
}

// layer4_height with layer 0's shelf under the sea. shelf_width 0 is exactly
// layer4_height. Below sea level the biome relief is already faded to zero,
// so the seabed is the mask's mapping alone and the shelf replaces it there.
WG_FN float layer4_height_shelf(float continent, float continent_scale, float blended, float sea_level, float shelf_depth, float shelf_width) {
    if (shelf_width > 0.0f && continent < sea_level) {
        return sea_level * continent_scale - shelf_depth_at(sea_level - continent, continent_scale, shelf_depth, shelf_width);
    }
    return layer4_height(continent, continent_scale, blended, sea_level);
}

// --- layer 5: rivers --------------------------------------------------------
//
// Same split as layer 4. WHICH segments are near a point is a spatial index
// question and belongs to the caller; the geometry and the channel profile are
// here, so both backends agree on the shape of the water. That keeps arrays
// out of the dialect, which is the only reason the generator is still small.

// Distance from a point to a segment, in the plane.
WG_FN float river_segment_distance(float px, float pz, float ax, float az, float bx, float bz) {
    const float vx = bx - ax;
    const float vz = bz - az;
    const float wx = px - ax;
    const float wz = pz - az;
    const float len2 = vx * vx + vz * vz;
    float t = 0.0f;
    if (len2 > 0.0f) {
        t = wg_saturate((wx * vx + wz * vz) / len2);
    }
    const float dx = wx - vx * t;
    const float dz = wz - vz * t;
    return sqrt(dx * dx + dz * dz);
}

// Carve the channel out of the surface. Subtracted from the height rather
// than faked with noise: noise-faked rivers are cheaper and read as fake the
// moment the player has seen real drainage.
WG_FN float river_carve(float h, float d, float width, float depth) {
    const float t = wg_saturate(1.0f - d / width);
    const float profile = t * t * (3.0f - 2.0f * t);
    return h - depth * profile;
}


// --- layer 6: 3D density ----------------------------------------------------
//
// density(p) > 0 is rock, < 0 is air, and the sign change is the surface.
// Everything above this layer produces a heightfield; this is where the world
// stops being 2.5D.

// Ridged 3D noise. The creases are what make an overhang: a plain fBm
// displacement just makes the surface wobble.
//
// `crest` rounds the crest (kCrestRound for the overhang term). The caves pass
// 0, which keeps the exact abs: cave_field thresholds the crest with a
// smoothstep up to 0.97, so a rounded crest topping out at 0.9 would narrow
// every tunnel -- a different change from the one that was decided.
WG_FN float ridged3(float x, float y, float z, int octaves, float lacunarity, float gain, uint seed, float base_period, float voxel, float crest) {
    const float n = fbm3_lod(x, y, z, octaves, lacunarity, gain, seed, base_period, voxel);
    return 1.0f - 2.0f * crest_abs(n, crest);
}

// --- v29: THE RING'S FACE IS 3D, AND IT HAS TO BE ---------------------------
//
// wall_apply builds the ring out of a HEIGHTFIELD, and a heightfield has ONE
// sample per column while this cliff IS a column up to 284 m tall. Whatever
// the 2.5D ring says about its own face it must say once for the whole height
// of it, so the face can carry no feature that varies with ALTITUDE: no
// bedding, no ledges, no overhangs, nothing that does not run straight down
// the fall line. That is why it reads as a cone. It is one.
//
// It is worse than that. The skirt is 22.5 m of run under up to 284 m of
// rise, so its gradient is about 12.6 and the surface stands 85 degrees from
// level -- and a cone is DEVELOPABLE, so every point of it has the same
// normal and takes the same light. Shading is what the eye reads a cliff by
// at any distance, and there is none to read.
//
// No amount of the noise already there reaches it, which is the part worth
// keeping. A vertical lift of H moves a surface at angle t perpendicular to
// itself by H * cos(t), and here that is H / 12.6: v27's 22 m of crest noise
// is 1.8 m of relief at the rim and tapers to nothing down the face. That is
// exactly the picture -- a crenellated top over a dead flat wall -- so the
// obvious lever, more crest_noise_m, is the wrong one twice over. It buys a
// twelfth of what it costs, and the loader refuses it past half its period.
//
// So the face is displaced RADIALLY, by noise that may depend on y.
//
// IT IS A CUT IN THE DENSITY AND NOT IN THE HEIGHT, AND THAT COST A BUG.
// v29 first displaced the DISTANCE AT WHICH THE RING'S PROFILE IS READ --
// still wall_lift's own output, so the surface provably stayed between the
// local ground and the crest, which is what the VALUE needed. Nobody checked
// the GRADIENT. The density was h(x, y, z) - y, so
//
//     d(d)/dy  =  dh/dy - 1  =  -slope * dcut/dy - 1,
//
// and slope is 12.6: bedding of 6 m over a 55 m vertical period has
// |dcut/dy| about 0.7, so |dh/dy| is nine. Wherever that passes 1 the field
// STOPS FALLING WITH HEIGHT and rises again above the surface -- rock over
// air over rock, a stack of sandwiches whose undersides are lit by nothing.
// A player found it at dusk, where the sun no longer hides it: huge flat
// black regions down the face with hard sawtooth rims. Worse, in daylight
// they had read to me as ledge shadows, which is the one reading this
// project's own notes say to distrust. **A bound on the value of an implicit
// field says nothing about whether its zero set is a surface.**
//
// A heightfield cannot be rescued here. The fold condition is
// slope * |dcut/dy| < 1, so at this gradient bedding would have to be 6 m
// over a 151 m period -- which is no bedding.
//
// So the cut is applied to the DENSITY, where the same noise is bounded by
// |grad cut| < 1 instead: a factor of 12.6 of headroom, and the SIGN of the
// field is never in doubt, so a fold is an honest overhang rather than an
// inside-out slab. Three rules make that safe, and each is paid for:
//
//   * the cut is scaled by the face's own GRADIENT (sqrt(slope^2 + 1)), so
//     face_relief_m stays what it always meant -- metres the face moves
//     PERPENDICULAR to itself, the unit a silhouette and a shading normal
//     actually follow.
//   * it acts only in a BAND round the nominal surface, two cuts thick. A
//     density offset of grad * cut is up to 220 m, which applied through the
//     volume would hollow the ring out from the inside; inside a band of
//     width 2 * grad * cut the perturbation is strictly under |d| beyond
//     two thirds of it, so the zero set stays one surface near the old one
//     and no detached shell can appear anywhere.
//   * it is ZERO ON THE PLATEAU. 255 m of the ring's 300 m width is dead
//     level, and a cut there is not a cliff being eroded, it is a pit being
//     dug in the top. The weight crosses from 0 to 1 over the rim, so the
//     rim LINE is cut and broken while the ring's middle is untouched -- a
//     band 247 m wide that keeps the full crest at every height, which is
//     what keeps the ring closed by arithmetic rather than by sampling.
//
// terrain_height is untouched throughout, so placement, the navmesh, the
// rivers, the spawn and the golden hash all see the ring they saw at v28.
WG_FN float wall_face_cut(float x, float y, float z, WallParams p, float voxel) {
    float c = 0.0f;
    if (p.face_relief_m > 0.0f) {
        // RIDGED, for the reason layer 6's overhang term is: a plain fbm only
        // makes the face wobble, and what a cliff is made of is creases --
        // buttresses standing proud with gullies cut between them. Rounded at
        // kCrestRound for the reason layer 4's ridges are, too: a voxel grid
        // samples a knife-edge arete as zigzag teeth.
        //
        // y is sampled face_stretch times slower, so a feature as wide as the
        // period is that many times TALLER than it is wide -- the vertical
        // fluting every weathered cliff reads by. base_period is the
        // HORIZONTAL one, which is the shorter of the two and therefore the
        // one a voxel has to resolve.
        const float f = 1.0f / p.face_period;
        const float rg = ridged3(x * f, y * f / p.face_stretch, z * f,
                                 p.face_octaves, 2.0f, 0.5f,
                                 p.seed + 0x85EBCA6Bu, p.face_period, voxel, kCrestRound);
        c = c + p.face_relief_m * 0.5f * (1.0f - rg);
    }
    if (p.strata_m > 0.0f) {
        // BEDDING, which is the thing a heightfield cannot have at all: x and
        // z are sampled strata_tilt times SLOWER than y, so the sheets lie
        // nearly normal to y and wander slowly in plan -- beds that are
        // neither dead level nor at one height all the way round the ring.
        const float fy = 1.0f / p.strata_period;
        const float ft = fy * p.strata_tilt;
        const float rg = ridged3(x * ft, y * fy, z * ft, 3, 2.0f, 0.5f,
                                 p.seed + 0xC2B2AE35u, p.strata_period, voxel, kCrestRound);
        c = c + p.strata_m * 0.5f * (1.0f - rg);
    }
    return c;
}

// How a talus cone is sized out of the face's own noise: two octaves of it,
// at this multiple of the face's period. BOTH numbers are gradient arguments
// and both were measured. In an fbm of gain 0.5 and lacunarity 2 every octave
// halves its amplitude AND its period, so every octave adds the SAME
// gradient; and the modulation scales the cone's RUN, so changing it moves
// the toe and swings the whole profile -- the radial gradient the apron adds
// came out as a clean 1.42 * vary with five octaves at the face's own period
// (0.85 / 0.99 / 1.14 / 1.42 at vary 0.1 / 0.2 / 0.3 / 0.5), against the
// profile's own 0.71 at the foot. Two octaves at twice the period halves it,
// and a cone 240 m across is the scale real debris cones coalesce at anyway.
static const int   kTalusOctaves = 2;
static const float kTalusPeriod  = 2.0f;

// v30: THE TALUS APRON, and it is a HEIGHTFIELD term ON PURPOSE.
//
// A pile of debris is SINGLE-VALUED -- that is what a pile is -- so putting
// it in the height instead of carving it out of the density hands it to
// everything for nothing: physics, the navmesh, real_ground, the terrain's
// own ground-versus-rock slope rule, and the residency band, which samples
// terrain_height and so already carries the apron in its margin where v29's
// 3D face had to be told about separately. It is also the only part of the
// talus that survives past the rocks' ~700 m streaming reach, and the ring is
// seen from kilometres: that is the far forest shell's own argument, applied
// to rubble.
//
// THE PROFILE IS CONCAVE, which is what a debris cone is -- steepest at the
// cliff, where the fall delivers material, easing to the toe, where it has
// run out of energy. With s = 1 at the foot and 0 at the toe,
//
//     H(s) = rise * (curve * s^2 + (1 - curve) * s)
//
// so the end gradients are rise * (1 + curve) / run at the foot and
// rise * (1 - curve) / run at the toe. Both are authored indirectly, both are
// reported by validate, and the loader refuses a foot gradient over
// kTalusMaxSlope -- the apron may never be steeper than the character can
// climb, because the whole point of it is to be the RAMP to the cliff foot
// rather than a second wall in front of the first.
//
// INSIDE THE FOOT IT IS FLAT AT `rise`, and the max() in wall_apply is what
// makes that safe: the skirt climbs at crest / (taper * half_width), about
// 12.6 m per metre, so it overtakes an 18 m apron within 1.4 m of half_width
// and the apron is never what the ring is made of. The break of slope where
// the two cross IS the junction, with nothing having to place it.
//
// MODULATED BY THE FACE'S OWN NOISE, sampled at this column's ground height
// -- one fbm per column, which is what keeps the whole thing 2.5D. Both the
// rise and the run scale together, so the end gradients do not move and what
// varies is the SIZE of the cone: thick under a gully, thin under a
// buttress. That is coalescing cones, and it is what makes the apron read as
// this cliff's own debris rather than a ring stuck on round it.
WG_FN float wall_talus(float h, float x, float z, float d, WallParams p, float voxel) {
    if (p.talus_rise_m <= 0.0f || p.talus_run_m <= 0.0f) return h;
    float rise = p.talus_rise_m;
    float run  = p.talus_run_m;
    if (p.talus_vary > 0.0f && p.face_relief_m > 0.0f) {
        // THE GULLIES, NOT THE GRAIN: kTalusOctaves and kTalusPeriod have
        // the measurement, and the bedding has no business here at all,
        // being a thing the face has and a rubble pile does not.
        WallParams q = p;
        q.face_octaves = kTalusOctaves;
        q.face_period  = p.face_period * kTalusPeriod;
        q.strata_m     = 0.0f;
        float n = wall_face_cut(x, h, z, q, voxel) / p.face_relief_m;
        if (n > 1.0f) n = 1.0f;
        const float m = 1.0f - p.talus_vary + 2.0f * p.talus_vary * n;
        rise = rise * m;
        run  = run * m;
    }
    if (run <= 0.0f) return h;
    float s = 1.0f - (d - p.half_width) / run;   // 1 at the foot, 0 at the toe
    if (s <= 0.0f) return h;
    if (s > 1.0f) s = 1.0f;                      // inside the foot: the full pile
    return h + rise * (p.talus_curve * s * s + (1.0f - p.talus_curve) * s);
}

WG_FN float wall_apply(float h, float x, float z, float r_m, WallParams p, float voxel) {
    if (p.r_wall_m <= 0.0f || p.crest_m <= 0.0f) return h;
    // A CHEAP RADIAL REJECT BEFORE ANY NOISE. This runs on every terrain
    // sample in the world, and the world must not pay an fbm for a ring it is
    // nowhere near: reject on the nominal radius widened by the wander, which
    // is a subtract and a compare, and only then sample.
    // v30 widens it by the apron's own reach, at the largest the modulation
    // can make it, or the toe would be cut off by the reject it never knew
    // about.
    const float reach = p.half_width + p.wander_m
                      + p.talus_run_m * (1.0f + p.talus_vary);
    const float d0 = r_m > p.r_wall_m ? r_m - p.r_wall_m : p.r_wall_m - r_m;
    if (d0 >= reach) return h;

    const float rw = wall_ring_radius(x, z, r_m, p);
    const float d = r_m > rw ? r_m - rw : rw - r_m;
    // THE MAX IS THE WHOLE JOIN. It is continuous, it cannot lower the ground
    // and it cannot open a notch in the ring, which no additive apron could
    // promise -- and where the two cross is exactly the break of slope a real
    // cliff and its own debris meet at.
    const float lift = wall_lift(h, x, z, d, p, voxel);
    const float heap = wall_talus(h, x, z, d, p, voxel);
    return lift > heap ? lift : heap;
}

// How much of the face's relief applies at a plan distance d from the ring's
// centre line: 0 across the plateau, 1 down the skirt, crossing over the rim
// itself so the rim is broken while the top is not. kFaceRim is in metres of
// plan distance either side of the rim.
static const float kFaceRim = 4.0f;
// ... and metres of ALTITUDE above the talus apron's reach over which the
// same cut fades back in, so the face is not carved into its own debris.
static const float kFaceFoot = 12.0f;

// The 3D face, as a CUT IN THE DENSITY. Called by terrain_density where
// terrain_height calls wall_apply, on the density the 2.5D ring already made,
// so with no face authored it returns its argument untouched and the ring is
// v28's bit for bit.
WG_FN float wall_face_carve(float d, float h_ground, float x, float y, float z,
                            float r_m, WallParams p, float voxel) {
    if (p.r_wall_m <= 0.0f || p.crest_m <= 0.0f) return d;
    if (p.face_relief_m <= 0.0f && p.strata_m <= 0.0f) return d;
    // wall_apply's own cheap radial reject, and for its reason: this runs on
    // every density sample in the world and the world must not pay two fbm3
    // calls for a ring it is nowhere near.
    const float reach = p.half_width + p.wander_m;
    const float d0 = r_m > p.r_wall_m ? r_m - p.r_wall_m : p.r_wall_m - r_m;
    if (d0 >= reach) return d;

    const float rw = wall_ring_radius(x, z, r_m, p);
    const float dist = r_m > rw ? r_m - rw : rw - r_m;
    if (dist >= p.half_width) return d;

    // The plateau keeps its own top: see kFaceRim.
    const float rim = (1.0f - p.taper) * p.half_width;
    float fw = wg_smoothstep(rim - kFaceRim, rim + kFaceRim, dist);
    // v30: AND THE CLIFF'S OWN DEBRIS IS NOT CARVED. A face is carved; a
    // talus pile is what the carving produced, and running the cut down
    // through the apron undercuts it -- a row of shadowed alcoves all along
    // the junction, 28,129 dark pixels at the foot of one view against 8,178
    // with the face off. So the cut fades out at the highest the apron can
    // reach in this column and fades back in over kFaceFoot above it.
    //
    // THE UNMODULATED MAXIMUM, which is what makes this cost two compares
    // rather than a second fbm: wall_talus's own modulation needs
    // wall_face_cut at a different y, and the carve is paying for one
    // evaluation already. Gating a little high only means the lowest metres
    // of a cliff above a small cone keep less relief, where nothing can see
    // past the rubble anyway.
    if (p.talus_rise_m > 0.0f) {
        const float top = h_ground + p.talus_rise_m * (1.0f + p.talus_vary);
        fw = fw * wg_smoothstep(top, top + kFaceFoot, y);
    }
    if (fw <= 0.0f) return d;

    // THE FACE'S OWN GRADIENT, which is what turns metres of surface into
    // metres of density. wall_shape is linear in dist on the skirt, so the
    // skirt's rise over its run is exactly this, and no difference of the
    // field is needed to find it.
    const float crest = wall_crest_at(x, z, p, voxel);
    if (crest <= h_ground) return d;
    const float slope = (crest - h_ground) / (p.taper * p.half_width);
    const float grad = sqrt(slope * slope + 1.0f);

    // A CUT, NEVER A BULGE, and both halves of that were measured. The ring's
    // nominal cone is the ENVELOPE and the relief erodes gullies into it, so
    // no column is ever lifted higher than the 2.5D ring would lift it, which
    // is what keeps every bound in the engine the crest. A ridged field has a
    // POSITIVE mean (its ridges are its +1 and the deep cuts are rare), so a
    // two-sided relief pushed the whole face OUT by about a third of its
    // amplitude and stood shelves of PLATEAU over the face wherever that
    // reached the rim -- grass, hanging halfway down a cliff, which is what
    // the first version drew.
    //
    // The cut is capped by the PLAN room left to the foot, so a gully keeps
    // face_keep of it and the face can never reach past the nominal foot --
    // which is what lets worldgen::wall_near, and so every exclusion the ring
    // has, stay exact with no margin for the face at all.
    float cut = wall_face_cut(x, y, z, p, voxel);
    const float room = (1.0f - p.face_keep) * (p.half_width - dist);
    if (cut > room) cut = room;
    cut = cut * fw;
    if (cut <= 0.0f) return d;

    // THE BAND, and the proof it leaves one surface. Let q = grad * cut. The
    // perturbation is q * (1 - |d| / 2q), which is under |d| as soon as
    // |d| > 2q/3, so every zero of the perturbed field lies within 2q/3 of a
    // zero of the old one: the surface moves, and nothing detaches from it.
    const float q = grad * cut;
    const float ad = d < 0.0f ? -d : d;
    const float band = 1.0f - ad / (2.0f * q);
    if (band <= 0.0f) return d;
    return d - q * band;
}

// ADR-021 phase 6e: STRATA on a biome -- the ring face's bedding term
// (wall_face_cut's second half), reused. x and z are sampled `tilt` times
// SLOWER than y, so the sheets lie nearly level and wander slowly in plan;
// on flat ground the cut is near uniform, on a slope the beds outcrop as
// ledges. A CUT, never a bulge (the ring's measured lesson), applied in the
// ring's band: with q the cut, the perturbation q (1 - |d| / 2q) is under |d|
// once |d| > 2q/3, so the surface moves and nothing detaches. And no fold:
// the loader refuses strata_m over an EIGHTH of the period, the ring's own
// bound, which keeps |d cut / dy| well under 1. The band test comes FIRST, so
// the noise is paid only within two cuts of the surface.
// Salts on the overhang seed for 6e's two fields, shared by both sides.
static const uint kStrataSalt = 0x5157A7A5u;
static const uint kArchSalt   = 0x0A7C4E15u;
WG_FN float strata_carve(float d, float x, float y, float z, float strata_m, float period, float tilt, uint seed, float voxel) {
    if (strata_m <= 0.0f || period <= 0.0f) return d;
    const float ad = d < 0.0f ? -d : d;
    if (ad >= 2.0f * strata_m) return d;
    const float fy = 1.0f / period;
    const float ft = fy * tilt;
    const float rg = ridged3(x * ft, y * fy, z * ft, 3, 2.0f, 0.5f, seed, period, voxel, kCrestRound);
    const float cut = strata_m * 0.5f * (1.0f - rg);
    if (cut <= 0.0f) return d;
    const float band = 1.0f - ad / (2.0f * cut);
    if (band <= 0.0f) return d;
    return d - cut * band;
}

// ADR-021 phase 6e: a natural ARCH, the 3D stamp of a site whose one-segment
// polyline (ax, az) -> (bx, bz) is its span. A rib of rock round a vertical
// circle through both ends, centred `rib` under the site's level so the feet
// are buried, thicker towards the ground, unioned into the density: the rib
// is a signed distance (gradient 1) and the union is a max, so the field can
// neither fold nor leave a shell. No noise of its own: an octave of ridged
// noise here took the mesher's cs_vertices over FXC's register budget.
WG_FN float site_arch_density(float d, float x, float y, float z, float ax, float az,
                              float bx, float bz, float level, float rib, uint seed, float voxel) {
    const float ux = bx - ax, uz = bz - az;
    const float L = sqrt(ux * ux + uz * uz);
    if (L <= 0.0f || rib <= 0.0f) return d;
    const float ix = ux / L, iz = uz / L;
    const float px = x - 0.5f * (ax + bx), pz = z - 0.5f * (az + bz);
    const float along = px * ix + pz * iz;
    const float side  = pz * ix - px * iz;
    const float R = 0.5f * L;
    const float vy = y - (level - rib);
    if (vy < -2.0f * rib) return d;
    const float rr = sqrt(along * along + vy * vy) - R;
    const float thick = rib * (1.0f + 0.5f * wg_saturate(1.0f - vy / R));
    const float tube = thick - sqrt(rr * rr + side * side);
    return tube > d ? tube : d;
}

// Tunnels, as the intersection of two ridged fields. Each field's crest is a
// sheet through the volume; two sheets meet in a line, and a line is a tunnel.
// The design doc also offers a gyroid, which is unavailable: a gyroid is sin
// and cos, and invariant 9 forbids libm upstream of the golden hash.
WG_FN float cave_field(float x, float y, float z, float freq, uint seed, float voxel) {
    const float bp = 1.0f / freq;
    const float a = ridged3(x * freq, y * freq, z * freq, 2, 2.0f, 0.5f, seed, bp, voxel, 0.0f);
    const float b = ridged3(x * freq, y * freq, z * freq, 2, 2.0f, 0.5f, seed + 0x9E3779B1u, bp, voxel, 0.0f);
    const float ta = wg_smoothstep(0.62f, 0.97f, a);
    const float tb = wg_smoothstep(0.62f, 0.97f, b);
    return ta * tb;
}

// Caves live in a depth band below the surface. Without the lower edge they
// open onto cliff faces wherever the ground happens to cut through one, which
// reads as holes punched in the terrain rather than as a cave mouth.
WG_FN float cave_depth_mask(float depth, float dmin, float dmax) {
    const float lo = wg_smoothstep(dmin, dmin + 12.0f, depth);
    const float hi = 1.0f - wg_smoothstep(dmax - 24.0f, dmax, depth);
    return lo * hi;
}

WG_FN float layer6_density(float x, float y, float z, float height, BiomeProfile p, float overhang_freq, float overhang_scale, float cave_freq, float cave_carve, uint seed_overhang, uint seed_cave, float voxel) {
    float d = height - y;
    if (p.overhang_strength > 0.0f) {
        const float bp = 1.0f / overhang_freq;
        const float rg = ridged3(x * overhang_freq, y * overhang_freq, z * overhang_freq,
                                 3, 2.0f, 0.5f, seed_overhang, bp, voxel, kCrestRound);
        d = d + p.overhang_strength * overhang_scale * rg;
    }
    if (p.cave_density > 0.0f) {
        const float m = cave_depth_mask(height - y, p.cave_depth_min, p.cave_depth_max);
        if (m > 0.0f) {
            const float c = cave_field(x, y, z, cave_freq, seed_cave, voxel);
            // Blend towards air rather than subtracting from rock. density is
            // height - y, which grows without bound with depth, so a fixed
            // subtraction stops winning a few metres down and the cave simply
            // never opens. Measured that way: 0 of 19200 subsurface samples
            // were air. cave_density widens the tunnel instead of deepening
            // the cut.
            const float open = wg_saturate(c * (0.5f + 2.0f * p.cave_density) * m);
            d = d * (1.0f - open) - cave_carve * open;
        }
    }
    return d;
}

// --- layer 7: cave entrances ------------------------------------------------
//
// Layer 6 produces a cave system that is sealed. cave_depth_mask forbids
// carving within cave_depth_min of the surface, which is what stops the
// terrain reading as swiss cheese -- and also what stops any cave reaching
// daylight. Measured over 12 seeds: 43% of land columns had air beneath them,
// 83% of those under 25 m or more of rock, and the shallowest rind anywhere
// was 1 m. Never zero. The few near-breaches were not cave mouths either,
// just places where the layer-6 overhang term happened to drop real rock
// below the heightfield the mask is measured against.
//
// Loosening the mask is the wrong lever: it would open holes everywhere the
// noise crests near grade. So access is its own layer. Shafts are traced on
// the CPU at world init -- downwards from a point on the surface until the
// walk breaks into cave air layer 6 already put there -- and stored as 3D
// polylines with a per-vertex radius. A shaft exists only if its walk
// terminated in air, so surface-to-cave connectivity holds by construction,
// the way priority flood makes rivers reach the sea.
//
// Same split as layer 5: WHICH segments are near a sample is a spatial index
// question and belongs to the caller; the geometry is here. The carve
// deliberately ignores cave_depth_mask -- breaching the surface is the whole
// point of this layer.

// Distance from a point to a shaft segment, less the shaft radius there:
// negative inside the tube, zero on its wall. The layer-5 distance is planar
// because a river is; a shaft is not, so this one carries y.
//
// The radius is interpolated at the same t the distance uses, which is why
// this is one function rather than a distance plus a separate lookup.
WG_FN float entrance_tube_sd(float px, float py, float pz, float ax, float ay, float az, float ra, float bx, float by, float bz, float rb) {
    const float vx = bx - ax;
    const float vy = by - ay;
    const float vz = bz - az;
    const float wx = px - ax;
    const float wy = py - ay;
    const float wz = pz - az;
    const float len2 = vx * vx + vy * vy + vz * vz;
    float t = 0.0f;
    if (len2 > 0.0f) {
        t = wg_saturate((wx * vx + wy * vy + wz * vz) / len2);
    }
    const float dx = wx - vx * t;
    const float dy = wy - vy * t;
    const float dz = wz - vz * t;
    return sqrt(dx * dx + dy * dy + dz * dz) - (ra + (rb - ra) * t);
}

// Open the shaft out of the rock. Blends towards air rather than subtracting
// from it, for the reason layer 6's cave carve does: density is height - y,
// which grows without bound with depth, so a fixed subtraction stops winning a
// few metres down and the shaft closes under its own overburden. falloff
// metres of feathering outside the wall keep the mouth from reading as a
// drilled hole.
WG_FN float entrance_carve(float d, float sd, float falloff, float carve) {
    const float open = 1.0f - wg_smoothstep(-falloff, 0.0f, sd);
    if (open <= 0.0f) { return d; }
    return d * (1.0f - open) - carve * open;
}

// Shaft radius at u along the trunk, 0 at the mouth and 1 at the cave it
// breaks into: a wide bowl at the surface, a narrow throat below it, chambers
// at intervals, and a taper into the cave so the join does not read as a pipe
// ending in a wall.
//
// The chambers are a triangle wave off floor() rather than a cosine. This
// value is baked into the stored radii and so reaches the golden hash, which
// puts it under invariant 9: + - * / sqrt floor and comparisons only.
WG_FN float entrance_radius(float u, float mouth, float throat, float bowl, float bowls) {
    float flare = 0.0f;
    if (u < 0.22f) { flare = 1.0f - u / 0.22f; }
    float r = throat + (mouth - throat) * flare * flare;
    const float f = u * bowls;
    const float frac = f - floor(f);
    float tri = 2.0f * frac - 1.0f;
    if (tri < 0.0f) { tri = -tri; }
    tri = 1.0f - tri;
    r = r + bowl * tri * tri;
    float tail = 0.0f;
    if (u > 0.88f) { tail = (u - 0.88f) / 0.12f; }
    return r * (1.0f - 0.35f * tail);
}

// Placed caves (layer 7 since v19) roughen their capsule walls with one
// octave of 3D simplex: sd plus amp x noise, so a tunnel reads as rock rather
// than a drilled pipe. Only evaluated near a wall (sd < amp), faded out with
// the voxel like any octave so coarse LODs see the smooth capsule. amp 0
// returns sd unchanged, which is what keeps a world without placed caves
// (the shafts, whose amp is 0) bit-identical.
//
// It also moves the carve's feathering OUTSIDE the wall (less `falloff`):
// entrance_carve is fully open only `falloff` inside sd = 0, and under 20-30 m
// of rock a partly open blend loses to the overburden, so a 1.8 m tunnel
// pinched shut wherever the noise thinned it. Placed caves always have
// amp > 0 (the table requires it), so the shift rides on the same switch.
WG_FN float cave_wall_sd(float sd, float x, float y, float z, float amp, float freq, uint seed, float voxel, float falloff) {
    if (amp <= 0.0f) { return sd; }
    if (sd > amp + falloff) { return sd; }
    const float fade = octave_weight(1.0f / freq, voxel);
    return sd - falloff + amp * fade * simplex3(x * freq, y * freq, z * freq, seed);
}

// --- layer 8: trees ---------------------------------------------------------
//
// One candidate per cell of a square grid. The cell's hash decides everything
// about its tree -- where in the cell, which species, how tall, which way it
// faces -- so a tree is a pure function of its cell, its cell is its identity,
// and a save marks a felled tree by naming the cell. Nothing is stored.
//
// Same split as layers 5 and 7: which biomes are near a point, and how high the
// ground is there, are the caller's questions. The arithmetic is here, under
// invariant 9 like everything else that reaches the hash.

// A uniform in [0, 1) from 24 bits of a hash.
WG_FN float tree_unit(uint h) {
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

// The k-th independent hash of a cell, k = 0.. for each decision.
WG_FN uint tree_hash(int i, int j, uint seed, uint k) {
    return pcg(hash2i(i, j, seed) ^ (k * 0x68E31DA4u));
}

// Where a patch's noise threshold sits for a given cover. The patch noise is a
// 3-octave fBm whose distribution is close to normal and NOT uniform, so cover
// c is not 1 - 2c. These are its measured quantiles at c = 0, 0.1 .. 1 over
// 200 seeds (validate --tree-quantiles), interpolated linearly.
WG_FN float tree_cover_threshold(float cover) {
    float q[11];
    q[0]  =  0.680f; q[1]  =  0.3346f; q[2]  =  0.2328f; q[3]  =  0.1497f;
    q[4]  =  0.0736f; q[5]  =  0.000f; q[6]  = -0.0736f; q[7]  = -0.1497f;
    q[8]  = -0.2328f; q[9]  = -0.3346f; q[10] = -0.680f;
    const float f = wg_saturate(cover) * 10.0f;
    int k = int(floor(f));
    if (k > 9) k = 9;
    const float t = f - float(k);
    return q[k] + (q[k + 1] - q[k]) * t;
}

// 0 in a clearing, 1 inside a patch, thinning over `edge` noise units at the
// boundary so a wood's margin is sparse rather than a wall.
WG_FN float tree_patch(float x, float z, float freq, float cover, float edge, uint seed) {
    if (cover <= 0.0f) return 0.0f;
    if (cover >= 1.0f) return 1.0f;
    const float n = fbm(x * freq, z * freq, 3, 2.0f, 0.5f, seed);
    const float thr = tree_cover_threshold(cover);
    return wg_smoothstep(thr - edge, thr + edge, n);
}

// How well a species suits an altitude: 0 outside its band, rising linearly
// over `ramp` metres inside each end, 1 in the middle. Broadleaves give way to
// conifers uphill through these ramps, and the top of the highest band is the
// treeline.
WG_FN float tree_altitude_fit(float h, float lo, float hi, float ramp) {
    const float a = wg_saturate((h - lo) / ramp);
    const float b = wg_saturate((hi - h) / ramp);
    return a < b ? a : b;
}

#endif
