// ---------------------------------------------------------------------------
// Ground cover: grass blades, clump cards, bushes and flowers, generated on
// the GPU from the seed every frame and never stored.
//
//   cs_bake  -- once per 16 m tile as it comes into range: for each 1 m cell,
//               the real surface height and slope, the blended per-biome
//               ground cover (archetypes.json "ground"), the grass patch, and
//               how much tree canopy shades it. Cached in a pool of tiles.
//   cs_emit  -- every frame, over the cached cells near the camera: blades
//               (thinning with distance, wider as they thin so cover holds),
//               clump cards further out, bushes, flowers on some blade tips.
//   cs_args  -- the counts into four indirect draws.
//
// Presentation only, on the far side of the golden hash: nothing here is
// placement anyone can collide with, fell or save. Layer 8's tree patch noise
// is evaluated here (it is dual-compile) only to thin grass under canopy.
// ---------------------------------------------------------------------------
#include "engine/field/real_field.hlsl"
#include "engine/field/shore.h"
#include "engine/render/shaders/shadow.hlsli"
#include "engine/render/shaders/leaf.hlsli"
#include "engine/render/shaders/scene_out.hlsli"
#include "engine/render/shaders/motion.hlsli"
#include "engine/render/shaders/local_lights.hlsli"
#include "engine/render/shaders/flash.hlsli"
#include "engine/render/shaders/wind.hlsli"

cbuffer FoliageFrame : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;     float time;
    float4 frustum[6];
    float3 cam_right;   float blade_range;   // blades out to here
    float3 cam_up;      float card_near;     // cards from here (cross-fade band to blade_range)
    float  card_far;    float max_blades;    // blades per m^2 at grass 1, full patch
    uint   slot_count;  uint bake_count;
    uint   s_tree_patch; float tree_patch_freq;
    float  tree_patch_edge; float sea_level;
    float  wind;        float far_plane;
    uint   s_grass;     float grass_freq;
    float  near_radius; float debug;
    float  blade_width; float tuft;      // width multiplier; blades a blade instance draws, fanned from one root (1-3)
    float4 wind_v;                       // weather.h: direction x, z; mean m/s; gustiness
    float2 wind_drift;  float2 wind_pad; // metres the air has moved
    float  trample_m;   float3 trample_pad;  // the trample map's reach, 0 for none
    // Motion vectors (motion.hlsli): the wind, its drift and the clock LAST
    // frame, so a blade's sway can be worked out where it was.
    float4 prev_wind_v;
    float2 prev_wind_drift; float prev_time; float prev_pad;
};

// The low byte is a blade's segment count; bit 8 says this is the DEPTH
// PREPASS, which skips the per-vertex GI (FoliageRenderer::record). The
// position is computed before and apart from it, so both passes put every
// vertex in exactly the same place, which the colour pass's EQUAL needs.
cbuffer DrawConst : register(b3) { uint g_draw; };
static const uint g_segments = g_draw & 0xFFu;

struct Cell {
    float y;       // surface height
    uint  grad;    // dh/dx, dh/dz as two snorm16 (x4 range)
    uint  dens;    // grass, flowers, bushes, canopy: 8 bits each
    uint  look;    // height lo, height hi (x0.01 m), dry, narrow
    uint  color;   // grass rgb8
    uint  dryc;    // dry rgb8
    uint  bare;    // 4 bits: which 0.5 m quarter the player's edits reach (x lo/hi, z lo/hi)
};

struct Blade {
    float3 pos;
    uint   a;      // angle 8 | height 8 (cm) | width 4 | tint 4 | flower 1 | narrow 1 | scale 6
    uint   color;  // rgb8 + dry 8
    uint   dryc;   // rgb8
    uint   seed;
    uint   pad;
};

RWStructuredBuffer<Cell>  g_pool     : register(u0);
StructuredBuffer<int4>    g_slots    : register(t0);   // tile x, z, valid
StructuredBuffer<uint>    g_bake     : register(t1);   // slots to bake this frame
StructuredBuffer<float4>  g_ground   : register(t2);   // 4 per biome
// Per baked tile, 32 x 32 half-metre columns: the highest lattice point the
// player's edits wrote there (BrickStore::column_top), or -1e30.
StructuredBuffer<float>   g_edit_top : register(t3);
// The trample map (engine/foliage/trample.h): where something has stood in
// the cover, as a push vector -- the fast pair (xy) for what springs back,
// the slow pair (zw) for what stays laid over. Toroidal, so a WRAP sampler
// over frac(world / trample_m) IS the torus and there is no origin to pass.
Texture2D<float4>         g_trample  : register(t4);
SamplerState              g_trample_s : register(s0);
RWStructuredBuffer<Blade> g_hi       : register(u1);
RWStructuredBuffer<Blade> g_lo       : register(u2);
RWStructuredBuffer<Blade> g_cards    : register(u3);
RWStructuredBuffer<Blade> g_bushes   : register(u4);
RWStructuredBuffer<uint>  g_count    : register(u5);   // 4 lists + overflow
RWStructuredBuffer<uint>  g_args     : register(u6);   // 4 x DRAW_INDEXED

static const uint kTile = 16;
static const uint kCaps[4] = {400000u, 400000u, 160000u, 40000u};
// Index ranges in the shared index buffer, set by FoliageRenderer. A blade
// instance's range holds kTuftMax blades; vs_blade collapses those past `tuft`.
static const uint kTuftMax = 3u;
// Per-blade variety, applied in vs_blade from the blade's own seed rather
// than packed: `b.a` has all 32 of its bits spoken for and `pad` carries the
// trample push, so there is nowhere to put either, and a hash is free.
//
// kTallMax: the most a blade overtops what its biome asked for, skewed by
// the CUBE so most stand as they did and a handful tower -- a meadow reads
// as grass by its stragglers, and a uniform lift would just be a taller lawn.
// Applied after the height is unpacked, so the 255 cm the byte holds is not
// a ceiling on it.
// kWideMin/kWideMax: every blade in a biome used to be exactly as wide as
// every other (only `narrow` and the distance widening moved it), so a sward
// had one stem thickness in it.
static const float kTallMax = 2.0f;
static const float kWideMin = 1.5f, kWideMax = 2.0f;
// What the clump cards stand in for, so the sward does not lose height at
// the hand-over: the blades' mean boost, 1 + (kTallMax - 1) / 4.
static const float kCardTall = 1.25f;
static const uint kIdxFirst[4] = {0u, 81u, 108u, 120u};
static const uint kIdxCount[4] = {81u, 27u, 12u, 144u};

uint pack8(float v) { return uint(saturate(v) * 255.0f + 0.5f); }
float unpack8(uint v, uint shift) { return float((v >> shift) & 0xFFu) / 255.0f; }
uint pack_rgb(float3 c) { return pack8(c.r) | (pack8(c.g) << 8) | (pack8(c.b) << 16); }
float3 unpack_rgb(uint v) { return float3(unpack8(v, 0), unpack8(v, 8), unpack8(v, 16)); }

// The push, as two snorm16 in a Blade's spare word. `b.a` has all 32 of its
// bits spoken for and `pad` had none, which is exactly the room this needs,
// so no list grew and the vertex shaders only unpack.
static const float kMaxLean = 1.5f;
uint pack_push(float2 v) {
    const float2 q = clamp(v * (1.0f / kMaxLean), -1.0f, 1.0f) * 32767.0f;
    return (uint(int(q.x)) & 0xFFFFu) | ((uint(int(q.y)) & 0xFFFFu) << 16);
}
float2 unpack_push(uint p) {
    const int x = int(p << 16) >> 16, y = int(p) >> 16;
    return float2(float(x), float(y)) * (kMaxLean / 32767.0f);
}

// `fast` is what a bush reads and `!fast` what grass does: one field, two
// recovery rates, which is the whole of "pushed" against "stays flat".
float2 trample_at(float2 p, bool fast) {
    if (trample_m <= 0.0f) return 0.0f;
    const float4 v = g_trample.SampleLevel(g_trample_s, p / trample_m, 0);
    return fast ? v.xy : v.zw;
}

uint fhash(uint a, uint b) {
    uint h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float funit(uint h) { return float(h >> 8) * (1.0f / 16777216.0f); }

// --- bake -------------------------------------------------------------------

[numthreads(16, 16, 1)]
void cs_bake(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
    if (g.x >= bake_count) return;
    const uint slot = g_bake[g.x];
    const int4 tile = g_slots[slot];
    const uint ci = t.y * kTile + t.x;
    Cell c = (Cell)0;
    c.y = -1.0e9f;

    const float x = (float(tile.x * int(kTile) + int(t.x)) + 0.5f);
    const float z = (float(tile.y * int(kTile) + int(t.y)) + 0.5f);
    const float r = sqrt(x * x + z * z) / w_radius;
    if (r > 0.98f) { g_pool[slot * 256u + ci] = c; return; }

    // The biome blend, as layer 4 and layer 8 compute it.
    const float wx = x + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wx);
    const float wz = z + w_warp_amp * fbm(x * w_warp_freq, z * w_warp_freq, 2, 2.0f, 0.5f, w_s_wz);
    int4 idx; float4 dist; float d5;
    const int found = cell_nearest4(wx, wz, idx, dist, d5);
    const int ids[4] = {idx.x, idx.y, idx.z, idx.w};
    const float ds[4] = {dist.x, dist.y, dist.z, dist.w};
    float wb[4] = {0, 0, 0, 0};
    int   bb[4] = {-1, -1, -1, -1};
    float wsum = 0.0f, wall = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k >= found || ids[k] < 0) continue;
        const float wk = blend_weight(ds[k], ds[0], d5, w_blend_width);
        wall += wk;
        const int b = (int)g_cells[ids[k]].z;
        if (b < 0 || wk <= 0.0f) continue;
        bb[k] = b; wb[k] = wk; wsum += wk;
    }
    const float div = blend_divisor(wsum, wall);
    if (div <= 0.0f) { g_pool[slot * 256u + ci] = c; return; }

    float grass = 0.0f, flowers = 0.0f, bushes = 0.0f, canopy = 0.0f;
    float hlo = 0.0f, hhi = 0.0f, dry = 0.0f, narrow = 0.0f, ov = 0.0f, wl = 0.0f;
    float3 col = 0.0f, dcol = 0.0f;
    [unroll] for (int k2 = 0; k2 < 4; ++k2) {
        if (bb[k2] < 0) continue;
        const float w = wb[k2] / div;
        const float4 g0 = g_ground[bb[k2] * 4 + 0];   // grass, cover, hlo, hhi
        const float4 g1 = g_ground[bb[k2] * 4 + 1];   // colour, dry
        const float4 g2 = g_ground[bb[k2] * 4 + 2];   // dry colour, narrow
        const float4 g3 = g_ground[bb[k2] * 4 + 3];   // flowers, bushes, tree density, tree cover
        const float patch = tree_patch(x, z, grass_freq, g0.y, 0.12f, s_grass);
        grass += w * g0.x * patch;
        flowers += w * g3.x * patch;
        bushes += w * g3.y;
        canopy += w * g3.z * tree_patch(x, z, tree_patch_freq, g3.w, tree_patch_edge, s_tree_patch);
        hlo += w * g0.z; hhi += w * g0.w;
        col += w * g1.rgb; dry += w * g1.a;
        dcol += w * g2.rgb; narrow += w * g2.a;
        ov += w * profile_of(bb[k2]).overhang_strength;
        wl += w;
    }
    if (wl <= 0.0f) { g_pool[slot * 256u + ci] = c; return; }
    // Canopy from layer 8's density: 0.55 is the densest biome's, a closed wood.
    canopy = saturate(canopy / 0.45f);

    // The ground, as the trees find it: the 2.5D height, then the real
    // surface bisected inside the overhang displacement if there is one.
    // ONE call site per field function, each in a [loop]. FXC inlines the
    // whole field at every call: this kernel written out longhand -- five
    // heights and three density probes -- overflowed the 4096 temp registers
    // (X4505), the same lesson as field_normal's six calls (CLAUDE.md).
    float h = 0.0f, hx = 0.0f, hz = 0.0f;
    [loop] for (int k5 = 0; k5 < 5; ++k5) {
        const float ox = k5 == 1 ? 0.5f : (k5 == 2 ? -0.5f : 0.0f);
        const float oz = k5 == 3 ? 0.5f : (k5 == 4 ? -0.5f : 0.0f);
        const float hk = real_terrain_height(x + ox, z + oz, r, 0.0f);
        if (k5 == 0) h = hk;
        else if (k5 == 1) hx += hk; else if (k5 == 2) hx -= hk;
        else if (k5 == 3) hz += hk; else hz -= hk;
    }
    // Layer 5's channels are dry valleys (rivers shelved, v48): grass grows
    // in them, so only the sea's edge is bare.
    if (h < sea_level + 0.25f) {
        g_pool[slot * 256u + ci] = c; return;
    }
    // Over the beach (engine/field/shore.h) the sward thins and shortens into
    // the sand, tuft by tuft: cut off at one height it drew the shore's
    // contour in grass.
    {
        const float4 sea_h = g_arch[w_biome_count * kArchRows + 5];
        const float keep = 1.0f - shore_sand(x, z, h - sea_level, sea_h.z, sea_h.w, w_s_wx) / 0.94f;
        grass *= keep * keep; flowers *= keep * keep; bushes *= keep * keep;
        hlo *= lerp(0.45f, 1.0f, keep); hhi *= lerp(0.45f, 1.0f, keep);
        dry = lerp(saturate(dry + 0.35f), dry, keep);
    }
    float y = h;
    const float span = ov * w_overhang_scale;
    if (span > 0.3f) {
        // Step down 1 m at a time to the first rock, bisect six times, then
        // probe 2 m over the surface for a roof -- one density call site.
        float ya = h + span + 1.0f, yr = ya;
        int phase = 0, it = 0;
        bool hit = false, roof = false;
        [loop] for (int s = 0; s < 80; ++s) {
            const float yq = phase == 0 ? yr - 1.0f : (phase == 1 ? 0.5f * (ya + yr) : yr + 2.0f);
            const bool rock = real_terrain_density(x, yq, z, 0.0f) > 0.0f;
            if (phase == 0) {
                if (rock) { yr = yq; hit = true; phase = 1; }
                else { ya = yq; yr = yq; if (yq < h - span - 1.0f) break; }
            } else if (phase == 1) {
                if (rock) yr = yq; else ya = yq;
                if (++it >= 6) phase = 2;
            } else {
                roof = rock;
                break;
            }
        }
        if (!hit) { g_pool[slot * 256u + ci] = c; return; }
        y = yr;
        // A roof overhead: nothing grows in the dark under a ledge.
        if (roof) grass = flowers = bushes = 0.0f;
    }
    const float slope = sqrt(hx * hx + hz * hz);
    const float steep = saturate((0.95f - slope) / 0.35f);
    grass *= steep; flowers *= steep; bushes *= steep;

    // Where the player has dug (or filled) up to within a metre of the
    // ground, nothing grows: per 0.5 m quarter, so a one-voxel pit bares
    // a metre square and no more. The ground here is the generated one; the
    // edit reaching it is what says it is gone.
    uint bare = 0u;
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        const uint hx = t.x * 2u + (q & 1u), hz = t.y * 2u + (q >> 1);
        if (g_edit_top[g.x * 1024u + hz * 32u + hx] >= y - 1.0f) bare |= 1u << q;
    }
    // A placed cave's mouth (layer 7): the bake stands a cell on the 2.5D
    // height unless the overhang term asks for a bisection, so over a mouth
    // the grass floated where the ground had been, a lawn over the hole.
    // Anything within a metre of a cave's carve grows nothing.
    if (real_nearest_entrance(x, y, z) < 1.0f + w_cave_wall_amp + w_entrance_falloff) bare = 15u;
    if (bare == 15u) grass = flowers = bushes = 0.0f;
    c.bare = bare;

    c.y = y;
    const int gx = clamp(int(hx * 8192.0f), -32767, 32767), gz = clamp(int(hz * 8192.0f), -32767, 32767);
    c.grad = (uint(gx) & 0xFFFFu) | ((uint(gz) & 0xFFFFu) << 16);
    c.dens = pack8(grass) | (pack8(flowers * 4.0f) << 8) | (pack8(bushes * 4.0f) << 16) | (pack8(canopy) << 24);
    c.look = pack8(hlo / 2.0f) | (pack8(hhi / 2.0f) << 8) | (pack8(dry) << 16) | (pack8(narrow) << 24);
    c.color = pack_rgb(col);
    c.dryc = pack_rgb(dcol);
    g_pool[slot * 256u + ci] = c;
}

// --- emit -------------------------------------------------------------------

[numthreads(64, 1, 1)]
void cs_clear(uint3 id : SV_DispatchThreadID) {
    if (id.x < 5u) g_count[id.x] = 0u;
}

bool sphere_visible(float3 p, float r) {
    [unroll] for (int k = 0; k < 6; ++k) if (dot(frustum[k].xyz, p) + frustum[k].w < -r) return false;
    return true;
}

void put(uint list, Blade b) {
    uint at;
    InterlockedAdd(g_count[list], 1u, at);
    if (at >= kCaps[list]) { InterlockedAdd(g_count[4], 1u, at); return; }
    if (list == 0u) g_hi[at] = b;
    else if (list == 1u) g_lo[at] = b;
    else if (list == 2u) g_cards[at] = b;
    else g_bushes[at] = b;
}

[numthreads(16, 16, 1)]
void cs_emit(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
    const uint slot = g.x;
    if (slot >= slot_count) return;
    const int4 tile = g_slots[slot];
    if (tile.z == 0) return;
    const uint ci = t.y * kTile + t.x;
    const Cell c = g_pool[slot * 256u + ci];
    if (c.y < -1.0e8f || c.dens == 0u) return;

    const int cx = tile.x * int(kTile) + int(t.x), cz = tile.y * int(kTile) + int(t.y);
    const float3 centre = float3(float(cx) + 0.5f, c.y, float(cz) + 0.5f);
    const float d = length(centre - cam_pos);
    if (d > card_far + 2.0f) return;
    const float hhi = unpack8(c.look, 8) * 2.0f;
    // The bound has to hold the tallest blade the cell can grow, not the
    // tallest the biome asked for, or a straggler pops at the screen's edge.
    const float hbound = hhi * kTallMax;
    if (!sphere_visible(centre + float3(0, 0.5f * hbound, 0), 1.0f + hbound)) return;

    const float grass = unpack8(c.dens, 0);
    const float flowers = unpack8(c.dens, 8) * 0.25f;
    const float bushes = unpack8(c.dens, 16) * 0.25f;
    const float canopy = unpack8(c.dens, 24);
    const float hlo = unpack8(c.look, 0) * 2.0f;
    const float narrow = unpack8(c.look, 24);
    const float gx = float(int(c.grad << 16) >> 16) / 8192.0f;
    const float gz = float(int(c.grad) >> 16) / 8192.0f;
    const uint seed = fhash(uint(cx), uint(cz));

    // Blades. Full density inside near_radius; beyond it the count falls as
    // (near/d)^2 and each blade widens by the square root, so the ground stays
    // covered. The last blade of a cell scales down continuously rather than
    // popping as the count changes.
    // Within a patch, tufts: a 6-8 m noise moves density and height, so a
    // meadow has taller clumps and thinner ground rather than a lawn.
    const float tuft = vnoise(centre.xz * 0.14f + float2(float(seed & 7u) * 0.0f, 0.0f));
    const float g_eff = grass * (1.0f - 0.7f * canopy) * (0.55f + 0.9f * tuft);
    if (g_eff > 0.002f && d < blade_range + 1.0f) {
        const float thin = d < near_radius ? 1.0f : (near_radius / d) * (near_radius / d);
        const float full = g_eff * max_blades;
        const float want = full * thin;
        const uint n = min(uint(ceil(want)), 128u);
        const float widen = clamp(sqrt(1.0f / max(thin, 0.02f)), 1.0f, 4.0f);
        const uint list = d < 22.0f ? 0u : 1u;
        const uint flower_n = funit(fhash(seed, 77u)) < flowers * 6.0f ? 3u + (seed & 3u) : 0u;
        // Blades scatter over the cell's OWN square and no wider. It looks
        // like a jittered grid and is not one spectrally: a scatter whose
        // jitter is exactly one cell cancels at the lattice frequency
        // (sinc(1) = 0), so there is no row to see. Spilling them over 1.5
        // cells to "break the grid" breaks that cancellation instead, and
        // tools/profile/scatter.py read the lattice 4x stronger for it.
        for (uint k = 0; k < n; ++k) {
            const uint h = fhash(seed, k + 1u);
            const float ox = funit(h), oz = funit(fhash(h, 3u));
            if ((c.bare >> ((ox >= 0.5f ? 1u : 0u) | (oz >= 0.5f ? 2u : 0u))) & 1u) continue;
            Blade b;
            b.pos = float3(float(cx) + ox, c.y + gx * (ox - 0.5f) + gz * (oz - 0.5f) - 0.06f, float(cz) + oz);
            const float scale = saturate(want - float(k));
            const float ht = lerp(hlo, hhi, funit(fhash(h, 5u))) * (0.75f + 0.25f * scale) * (0.6f + 0.8f * tuft);
            b.a = (fhash(h, 7u) & 0xFFu) | (min(uint(ht * 100.0f), 255u) << 8) |
                  (min(uint((widen - 1.0f) * 5.0f), 15u) << 16) | ((fhash(h, 9u) & 0xFu) << 20) |
                  ((k < flower_n ? 1u : 0u) << 24) | ((narrow > 0.5f ? 1u : 0u) << 25) |
                  (uint(scale * 63.0f) << 26);
            b.color = c.color | (c.look & 0x00FF0000u) << 8;
            b.dryc = c.dryc;
            b.seed = h;
            b.pad = pack_push(trample_at(b.pos.xz, false));
            put(list, b);
        }
    }

    // Clump cards, from card_near out: one per cell at the cell's grass
    // density, sized to the grass.
    // A clump card or a bush spans the cell: none where any of it is dug.
    if (c.bare == 0u && d > card_near - 1.0f && d < card_far + 1.0f && funit(fhash(seed, 101u)) < g_eff * 1.15f) {
        Blade b;
        const uint h = fhash(seed, 103u);
        b.pos = float3(float(cx) + 0.5f, c.y - 0.08f, float(cz) + 0.5f);
        b.a = (h & 0xFFu) | (min(uint(hhi * 1.1f * kCardTall * 100.0f), 255u) << 8) |
              ((narrow > 0.5f ? 1u : 0u) << 25);
        b.color = c.color | (c.look & 0x00FF0000u) << 8;
        b.dryc = c.dryc;
        b.seed = h;
        b.pad = pack_push(trample_at(b.pos.xz, false));
        put(2u, b);
    }

    // Bushes: more of them under a canopy, which is where undergrowth is.
    // Bushes reach with the rest of the ground cover (130 m of the shipped
    // 150), so the option does not leave bushes standing in bare ground.
    if (c.bare == 0u && d < card_far * (130.0f / 150.0f) &&
        funit(fhash(seed, 211u)) < bushes * (1.0f + canopy)) {
        Blade b;
        const uint h = fhash(seed, 213u);
        b.pos = float3(float(cx) + 0.3f + 0.4f * funit(h), c.y - 0.1f, float(cz) + 0.3f + 0.4f * funit(fhash(h, 1u)));
        // 0.25 to 1.4 m across the radius, most of them small: the old even
        // spread from 0.4 m put a waist-high ball every few metres.
        const float us = funit(fhash(h, 2u));
        b.a = (h & 0xFFu) | (uint(25.0f + 115.0f * us * us) << 8);
        b.color = c.color | (c.look & 0x00FF0000u) << 8;
        b.dryc = c.dryc;
        b.seed = h;
        b.pad = pack_push(trample_at(b.pos.xz, true));   // a bush springs back
        put(3u, b);
    }
}

[numthreads(4, 1, 1)]
void cs_args(uint3 id : SV_DispatchThreadID) {
    const uint l = id.x;
    if (l >= 4u) return;
    const uint n = min(g_count[l], kCaps[l]);
    g_args[l * 5u + 0u] = kIdxCount[l];
    g_args[l * 5u + 1u] = n;
    g_args[l * 5u + 2u] = kIdxFirst[l];
    g_args[l * 5u + 3u] = 0u;
    g_args[l * 5u + 4u] = 0u;
}

// --- drawing ----------------------------------------------------------------

StructuredBuffer<Blade> g_list : register(t4);

struct FolOut {
    float4 clip  : SV_Position;
    float3 world : TEXCOORD0;
    float3 nrm   : TEXCOORD1;
    float2 uv    : TEXCOORD2;   // x across, y root (0) to tip (1)
    nointerpolation float3 col  : TEXCOORD3;
    nointerpolation float3 dcol : TEXCOORD4;
    nointerpolation float  dry  : TEXCOORD5;
    nointerpolation uint   flags : TEXCOORD6;
    nointerpolation uint   seed : TEXCOORD7;
    float4 gi : TEXCOORD8;   // gi_diffuse per vertex (lighting.hlsli): blades overdraw too much to read the probes a pixel
    // Motion vectors (motion.hlsli): this frame's and last frame's clip
    // positions; zero (static) in the depth prepass and with motion off.
    float4 mv_now  : TEXCOORD9;
    float4 mv_prev : TEXCOORD10;
};

// This pixel's two clip positions, set by its pixel function as g_gi_vertex
// is, for shade_foliage to turn into its motion.
static float4 g_fol_mv_now = 0.0f, g_fol_mv_prev = 0.0f;

// Whether this draw works out where its vertices were last frame: the colour
// pass, with motion on. A uniform branch -- the prepass never pays for it.
bool fol_motion() { return (g_draw & 0x100u) == 0u && motion_on(); }

// The two clip positions of a vertex now at `p` that was at `was`.
void fol_set_motion(out float4 now, out float4 prev, float3 p, float3 was) {
    now = motion_clip_now(p - cam_pos);
    prev = motion_clip_prev(was - cam_pos);
}

FolOut with_gi(FolOut o) {
    if ((g_draw & 0x100u) != 0u) { o.gi = 0.0f; return o; }
    o.gi = float4(gi_diffuse(o.world, normalize(o.nrm), normalize(cam_pos - o.world)), 0.0f);
    o.gi.rgb *= gi_fill(1.3f);   // the stand-in for bounce between blades, where the probes did not answer
    o.gi.a = g_gi_all;
    return o;
}

// Wind (weather.h, wind.hlsli): the tip's push as a fraction of the blade's
// height. A blade bends with the drag, the speed squared, until it is lying
// over: 0.3 in a light breeze (3 m/s), 0.7 at 6, 1.0 at 10, 1.3 in a gale.
// The gust cells drifting over the ground are what make a meadow ripple;
// the quick sway on top grows with the speed. `wind` is the settings'
// multiplier (1).
// At clock `t`, with the wind `wv` and its drift `wd`: this frame's for where
// a blade is, last frame's for where it was (motion vectors).
float2 wind_at_t(float2 p, float t, float4 wv, float2 wd) {
    const float2 v = wind_velocity(p, wv, wd, t);
    const float s2 = dot(v, v);
    const float bend = 1.4f * s2 / (s2 + 40.0f);
    const float2 dir = wv.xy;
    const float sway = sin(t * 2.3f + dot(p, float2(0.7f, 0.4f))) * min(0.02f + 0.012f * wv.z, 0.2f);
    return (dir * (bend + sway) + float2(-dir.y, dir.x) * (0.5f * sway)) * wind;
}
float2 wind_at(float2 p) { return wind_at_t(p, time, wind_v, wind_drift); }
float2 wind_was(float2 p) { return wind_at_t(p, prev_time, prev_wind_v, prev_wind_drift); }

// A blade's tip displacement for a wind push `w` (a fraction of its height),
// and the point `tt` of the way up it. One function for now and last frame,
// so the two cannot disagree about anything but the wind.
float3 blade_tip(float2 w, float3 f, float curl, float3 lean_dir, float lean_out, float hgt) {
    // The stem shortens as lean^2 below, which puts the tip UNDER the root
    // past 1 / sqrt(0.35) = 1.69 -- a blade driven into the ground. The wind
    // alone cannot reach it (its bend caps at 1.4 by construction), but the
    // wind with a boot on it can, so the sum is what has to be said.
    const float wl = length(w);
    if (wl > 1.5f) w *= 1.5f / wl;
    // Tip displacement as a fraction of the height; the stem shortens so the
    // blade bends rather than stretches.
    return (f * curl + lean_dir * lean_out + float3(w.x, 0.0f, w.y)) * hgt;
}
float3 blade_point(float3 root, float3 D, float hgt, float h, float tt, float scale, float3 across) {
    const float lean2 = dot(D, D) / max(hgt * hgt, 1e-4f);
    return root + float3(0.0f, h * tt * (1.0f - 0.35f * lean2 * tt), 0.0f) + D * (tt * tt) * max(scale, 0.05f)
         + across;
}

float blade_fade(float d) {
    // 1 where blades own the ground, 0 where cards do; the two draw on
    // complementary sides of one dither, as tree levels do.
    return saturate((blade_range - d) / max(blade_range - card_near, 1.0f));
}

FolOut vs_blade(uint vid_all : SV_VertexID, uint iid : SV_InstanceID) {
    Blade b = g_list[iid];
    const uint S = g_segments;
    // A TUFT: up to kTuftMax blades from one instance, each 2S + 1 vertices.
    // The first is the placed blade; the others stand a few centimetres off
    // its root at their own angle and height, leaning out, so one placement
    // reads as a clump rather than a lone stem.
    const uint per = 2u * S + 1u;
    const uint bi = vid_all / per, vid = vid_all - bi * per;
    float hmul = 1.0f, lean_out = 0.0f;
    float3 lean_dir = 0.0f;
    if (bi > 0u) {
        if (float(bi) >= tuft) {
            FolOut z = (FolOut)0;
            z.clip = float4(0.0f, 0.0f, 0.0f, 1.0f);   // collapsed: a zero-area triangle
            return z;
        }
        const uint hs = fhash(b.seed, 31u + bi);
        const float oa = funit(hs) * 6.2831853f;
        lean_dir = float3(cos(oa), 0.0f, sin(oa));
        // How far a tuft's blades stand off its root, skewed small: every
        // clump the same size across is as regular as a grid of them.
        const float ou = funit(fhash(hs, 1u));
        b.pos += lean_dir * (0.02f + 0.11f * ou * ou);
        b.a = (b.a & ~0xFFu) | (fhash(hs, 2u) & 0xFFu);
        b.seed = fhash(hs, 3u);
        hmul = 0.65f + 0.4f * funit(fhash(hs, 4u));
        lean_out = 0.12f + 0.18f * funit(fhash(hs, 5u));
    }
    const uint row = min(vid >> 1, S);
    const float side = (vid & 1u) ? 0.5f : -0.5f;
    const float tt = float(row) / float(S);
    const float ang = float(b.a & 0xFFu) / 255.0f * 6.2831853f;
    const float tu = funit(fhash(b.seed, 43u));
    const float hgt = float((b.a >> 8) & 0xFFu) * 0.01f * hmul *
                      (1.0f + (kTallMax - 1.0f) * tu * tu * tu);
    const float widen = 1.0f + float((b.a >> 16) & 0xFu) / 5.0f;
    const bool narrow = ((b.a >> 25) & 1u) != 0u;
    const float scale = float((b.a >> 26) & 63u) / 63.0f;
    const float3 f = float3(cos(ang), 0.0f, sin(ang));
    const float3 rt = float3(-f.z, 0.0f, f.x);
    const float curl = 0.15f + 0.35f * funit(b.seed);
    const float2 push = unpack_push(b.pad);
    const float3 D = blade_tip(wind_at(b.pos.xz) + push, f, curl, lean_dir, lean_out, hgt);
    const float wrnd = lerp(kWideMin, kWideMax, funit(fhash(b.seed, 41u)));
    const float width = (narrow ? 0.009f : 0.016f) * blade_width * widen * wrnd *
                        (row == S ? 0.0f : pow(1.0f - tt, 0.6f));
    const float h = hgt * max(scale, 0.05f);
    const float3 p = blade_point(b.pos, D, hgt, h, tt, scale, rt * (side * width));
    const float3 tangent = normalize(float3(0.0f, h, 0.0f) + 2.0f * D * tt);
    float3 n = normalize(cross(rt, tangent));
    // Rounded across the blade, so a flat strip reads as a stem, and tilted
    // up: a sward is lit from above as a surface, and with the blade's own
    // near-horizontal normal every blade sat in its own shade -- grey hatching.
    n = normalize(n + rt * side * 0.8f + float3(0.0f, 0.9f, 0.0f));
    FolOut o;
    o.clip = mul(float4(p, 1.0f), view_proj);
    o.world = p;
    o.nrm = n;
    o.uv = float2(side + 0.5f, tt);
    const float3 col = unpack_rgb(b.color);
    // Per-blade variation: brightness, and a lean towards yellow-green.
    const float tv = float((b.a >> 20) & 0xFu) / 15.0f;
    o.col = lerp(col, col * float3(1.25f, 1.1f, 0.6f), 0.5f * funit(fhash(b.seed, 11u))) * (0.8f + 0.4f * tv);
    o.dcol = unpack_rgb(b.dryc);
    o.dry = float(b.color >> 24) / 255.0f;
    o.flags = b.a >> 24;
    o.seed = b.seed;
    o.mv_now = 0.0f;
    o.mv_prev = 0.0f;
    if (fol_motion()) {
        // Last frame's wind on the same blade; the trample push is held, as
        // the map moves slowly next to the frame.
        const float3 Dp = blade_tip(wind_was(b.pos.xz) + push, f, curl, lean_dir, lean_out, hgt);
        fol_set_motion(o.mv_now, o.mv_prev, p, blade_point(b.pos, Dp, hgt, h, tt, scale, rt * (side * width)));
    }
    return with_gi(o);
}

// `albedo` as authored (sRGB). Physical units since ADR-004 L1: the wrapped
// and transmitted sun of lighting.hlsli, and the GI interface's diffuse,
// per vertex, with the fallback's fill for light scattered between blades
// where the probes did not answer (with_gi; trees.hlsl's shade the same).

// A film of water on a wet leaf or blade (ADR-005 C4): a sheen of the sun
// and the sky off its surface, on top of the leaf's own light. Leaves have
// no specular dry -- a crown seen whole is too rough for one -- but a wet one
// glints. Cheap on purpose: leaves and blades overdraw heavily, and the
// full GGX lobe and sky lookup cost 0.55 ms walking at 1440p. A normalised
// Blinn-Phong lobe and the sky's mean radiance carry what a film shows.
void wet_leaf_sheen(inout float3 dir, inout float3 amb, float3 n, float3 v, float3 world, float sh, float wet) {
    if (wet <= 0.0f) return;
    float3 nn = n;
    if (dot(nn, v) < 0.0f) nn = -nn;   // a card's face towards the eye
    const float nv = saturate(dot(nn, v));
    const float k = 1.0f - nv;
    const float F = 0.04f + 0.96f * (k * k) * (k * k) * k;
    const float nl = dot(nn, kSunDir);
    if (nl > 0.0f && sh > 0.0f) {
        const float nh = saturate(dot(nn, normalize(kSunDir + v)));
        const float nh2 = nh * nh, nh4 = nh2 * nh2, nh8 = nh4 * nh4, nh16 = nh8 * nh8;
        dir += kSunLux * (1.35f * nh16 * nh16 * F * nl * sh * 0.35f * wet);
    }
    amb += kSkyMean * (F * 0.2f * wet * gi_sky_visibility(world, nn));
}

// `ao` occludes the ambient; `ao_dir` the sun, and it is a SEPARATE number
// because the two are blocked differently and one factor cannot serve both.
// The sky comes from a whole hemisphere, so a sward thins it towards the
// ground gradually; the sun comes from ONE direction through the same depth
// of blades, so near the ground it is simply gone. With one factor a sunlit
// meadow barely moved however far it was pushed -- the root's direct light,
// which is three quarters of what a sunlit blade sends, was only being
// scaled as gently as its ambient could stand. ao_dir < 0 means "the same",
// which is every caller that has no sun-specific answer.
SceneOut shade_foliage(float4 clip, float3 albedo_srgb, float3 n, float ao, float3 world, float3 toward_eye,
                       float contact = 0.0f, float ssao = 0.4f, float ao_dir = -1.0f) {
    if (ao_dir < 0.0f) ao_dir = ao;
    // Rain (ADR-005 C4): wet blades a little darker, and glinting.
    const float wet = l_wet.x;
    const float3 albedo = srgb_to_linear(albedo_srgb) * lerp(1.0f, 0.82f, wet);
    const float sh = shadow_factor(world, float3(0.0f, 1.0f, 0.0f));
    float3 dir = leaf_sun_light(albedo, n, toward_eye, 0.5f, 0.7f, sh) * (1.09f * ao_dir);
    float3 amb = albedo / kPi * gi_diffuse(world, n, toward_eye) * ao +
                 local_lights_leaf(albedo, n, toward_eye, 0.5f, 0.7f, world, clip) * ao +
                 flash_leaf(albedo, n, toward_eye, world, 0.5f, 0.7f) * ao;
    // The sheen is a film on the blade's own surface: the sun's part of it is
    // as occluded as the sun is, the sky's as the sky is. Taking the mean is
    // near enough for a term this small.
    wet_leaf_sheen(dir, amb, n, toward_eye, world, sh, wet * 0.5f * (ao + ao_dir));
    SceneOut so = scene_out(dir, amb, world, cam_pos, far_plane, contact, ssao);
    so.motion = motion_uv(g_fol_mv_now, g_fol_mv_prev);
    return so;
}

// THE DEPTH PREPASS (FoliageRenderer::record). A sward overdraws: 2.6 shaded
// fragments a screen pixel over a 4K meadow, each paying the shadow cascades'
// PCSS, the GI and the local lights. So the coverage is decided once, depth
// only, by these `*_kept` tests, and the colour pass runs over that depth at
// EQUAL with early depth and no test -- the trees' scheme. The picture is
// the same; each pixel is shaded once.
bool blade_kept(FolOut i) {
    return dither(i.clip.xy) < blade_fade(length(i.world - cam_pos));
}

SceneOut blade_pixel(FolOut i, bool front);
SceneOut ps_blade(FolOut i, bool front : SV_IsFrontFace) {
    if (!blade_kept(i)) discard;
    return blade_pixel(i, front);
}
void ps_blade_depth(FolOut i) {
    if (!blade_kept(i)) discard;
}
[earlydepthstencil]
SceneOut ps_blade_eq(FolOut i, bool front : SV_IsFrontFace) { return blade_pixel(i, front); }

SceneOut blade_pixel(FolOut i, bool front) {
    float3 n = normalize(i.nrm);
    // A blade is double sided, so its normal is turned to face the eye -- but
    // vs_blade tilts every normal UP by 0.9 so a sward is lit as a surface,
    // and negating the whole vector turned that tilt DOWNWARD on every blade
    // the camera sees from behind: no sun, no sky, half a meadow drawn black
    // beside the other half. Turn the horizontal part only.
    if (!front) n = -n;
    n.y = abs(n.y);   // the length is kept: nothing to renormalise
    // Dry blades go straw from the tip down.
    const float dryness = saturate(i.dry + 0.35f * (funit(i.seed) - 0.5f)) * smoothstep(0.1f, 0.9f, i.uv.y + 0.3f * i.dry);
    float3 albedo = lerp(i.col, i.dcol, dryness);
    // Root to tip: the base sits in the shade of its neighbours. This is the
    // ONLY occlusion a blade has with real authority -- it reaches the sun as
    // well as the sky, where the screen-space passes reach one or the other,
    // and it does not depend on a blade being wide enough for a depth buffer
    // to resolve, which at about a pixel it is not.
    //   TWO numbers, because a sward blocks the two differently (see
    // shade_foliage). The sky is thinned gradually down through the canopy;
    // the SUN comes from one direction through the same depth of blades and
    // near the ground is simply gone, which is why a meadow's bottom third
    // reads dark in full sun however bright the day. Beer-Lambert through the
    // sward is what the direct curve stands for: about 6% of the sun left at
    // the root, a quarter by mid-blade, the whole of it at the tip.
    //   Measured at the spawn at noon (--cam 736 0 -288 0.9 -0.45 --ground
    // --ev100 10), grass pixels split by the sun reaching them, against the
    // same view with --no-ao: ONE factor at 0.28 was worth -1.9% on sunlit
    // grass and -7.9% on shaded, which is the complaint exactly -- it reads
    // in the shade and does nothing where the light is. Two factors: -9.9%
    // and -14.0%. Walking at 1440p 6.38 ms against the shipped 6.44.
    const float ao     = lerp(0.30f, 1.0f, pow(i.uv.y, 0.95f));
    const float ao_dir = lerp(0.06f, 1.0f, pow(i.uv.y, 1.70f));
    // Sunlit tips catch the light: a little warmer and brighter.
    albedo *= 1.0f + 0.25f * i.uv.y * i.uv.y;
    if ((i.flags & 1u) != 0u && i.uv.y > 0.82f) {
        const uint hc = i.seed % 4u;
        albedo = hc == 0u ? float3(0.85f, 0.82f, 0.75f) : hc == 1u ? float3(0.85f, 0.70f, 0.15f)
               : hc == 2u ? float3(0.55f, 0.35f, 0.70f) : float3(0.80f, 0.30f, 0.30f);
    }
    if (debug > 0.5f) return scene_flat(float3(0.9f, 0.9f, 0.1f));
    // AO by HEIGHT UP THE BLADE, not a flat share. A flat 0.4 was tuned
    // against the one failure a sward has -- blade-on-blade occlusion at the
    // tips, which is everywhere and read as mud -- and paid for it where the
    // occlusion is honest: the root, in the shade of the ground, its
    // neighbours, a trunk or a stone. The AO buffer over a meadow reads 0.50
    // raw; a flat 0.4 lets 8% of that through and the sward floats. Full at
    // the root and nearly off at the tip takes the darkening where it
    // belongs and leaves the mud where it was.
    //   It can never be worth much on its own, and that is worth knowing
    // before anyone reaches for this knob again: this weight only scales the
    // AMBIENT, and ambient is 25% of a sunlit blade's light (27.2 against
    // 80.3 nits, --post-debug 6 and 7 over the near sward at noon). Even at
    // full weight the whole of the AO pass is a tenth of a blade, and on
    // SUNLIT grass it is worth -0.1%. The occlusion that grounds a sward is
    // the pair of root terms above, which reach the sun.
    g_gi_vertex = i.gi;
    g_fol_mv_now = i.mv_now;
    g_fol_mv_prev = i.mv_prev;
    return shade_foliage(i.clip, albedo, n, ao, i.world, normalize(cam_pos - i.world),
                         0.3f * (1.0f - i.uv.y), lerp(1.0f, 0.15f, i.uv.y), ao_dir);
}

// Two crossed quads, verts 0..7.
FolOut vs_card(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const Blade b = g_list[iid];
    const uint q = vid >> 2, k = vid & 3u;
    const float ang = float(b.a & 0xFFu) / 255.0f * 6.2831853f + float(q) * 1.5707963f;
    const float hgt = max(float((b.a >> 8) & 0xFFu) * 0.01f, 0.1f);
    const float3 ax = float3(cos(ang), 0.0f, sin(ang));
    const float wdt = 0.75f;
    const float u = (k == 1u || k == 2u) ? 1.0f : 0.0f;
    const float v = k >= 2u ? 1.0f : 0.0f;
    const float2 w = (wind_at(b.pos.xz) + unpack_push(b.pad)) * 0.5f;
    float3 p = b.pos + ax * ((u - 0.5f) * 2.0f * wdt) + float3(0.0f, v * hgt, 0.0f) + float3(w.x, 0.0f, w.y) * hgt * v;
    FolOut o;
    o.mv_now = 0.0f;
    o.mv_prev = 0.0f;
    if (fol_motion()) {
        const float2 wp = (wind_was(b.pos.xz) + unpack_push(b.pad)) * 0.5f;
        fol_set_motion(o.mv_now, o.mv_prev, p, p + float3(wp.x - w.x, 0.0f, wp.y - w.y) * hgt * v);
    }
    o.clip = mul(float4(p, 1.0f), view_proj);
    o.world = p;
    o.nrm = normalize(float3(-ax.z, 0.0f, ax.x) * 0.35f + float3(0.0f, 1.0f, 0.0f));
    o.uv = float2(u, v);
    o.col = unpack_rgb(b.color);
    o.dcol = unpack_rgb(b.dryc);
    o.dry = float(b.color >> 24) / 255.0f;
    o.flags = b.a >> 24;
    o.seed = b.seed;
    return with_gi(o);
}

bool card_kept(FolOut i) {
    const float d = length(i.world - cam_pos);
    const float dz = dither(i.clip.xy);
    if (dz < blade_fade(d)) return false;
    if (dz >= saturate((card_far - d) / (0.15f * card_far))) return false;
    // Strands: columns of tapering blades of uneven height. Their edges soften
    // as the card shrinks, towards the strands' average coverage.
    const float cols = 14.0f;
    const float cx = i.uv.x * cols;
    const float col = floor(cx);
    const float fx = cx - col - 0.5f;
    const float hh = 0.45f + 0.55f * hash2(float2(col, float(i.seed & 1023u)));
    const float y = i.uv.y / hh;
    const float wdt = 0.42f * (1.0f - y);
    const float blur = length(fwidth(i.uv)) * cols;
    float a = y < 1.0f ? saturate((wdt - abs(fx)) / max(blur * 0.5f, 0.05f) + 0.5f) : 0.0f;
    a = lerp(a, 0.45f * saturate(1.2f - i.uv.y), saturate(blur - 0.5f));
    return a >= dither(i.clip.xy + 17.0f);
}

SceneOut card_pixel(FolOut i) {
    const float dryness = saturate(i.dry) * smoothstep(0.1f, 0.9f, i.uv.y + 0.3f * i.dry);
    const float3 albedo = lerp(i.col, i.dcol, dryness);
    // The same two root ramps as a blade (ps_blade), a shade gentler: a card
    // is a CLUMP, so its base spans several blades' worth of sward rather
    // than one blade's foot. It stands in for blades from 48 m and the two
    // cross-fade over 48-60 m, so a different root either side of the
    // handover would read as a step in brightness across the sward.
    const float ao     = lerp(0.32f, 1.0f, pow(i.uv.y, 0.95f));
    const float ao_dir = lerp(0.10f, 1.0f, pow(i.uv.y, 1.50f));
    if (debug > 0.5f) return scene_flat(float3(0.1f, 0.6f, 0.9f));
    g_gi_vertex = i.gi;
    g_fol_mv_now = i.mv_now;
    g_fol_mv_prev = i.mv_prev;
    return shade_foliage(i.clip, albedo, normalize(i.nrm), ao, i.world, normalize(cam_pos - i.world),
                         0.0f, lerp(1.0f, 0.15f, i.uv.y), ao_dir);
}

SceneOut ps_card(FolOut i) {
    if (!card_kept(i)) discard;
    return card_pixel(i);
}
void ps_card_depth(FolOut i) {
    if (!card_kept(i)) discard;
}
[earlydepthstencil]
SceneOut ps_card_eq(FolOut i) { return card_pixel(i); }

// A bush (verts 0..95): up to six STEMS from its base, tapered ribbons
// facing the eye, and up to eighteen leaf cards set along their upper
// halves -- clusters on branches, not cards on the inside of a ball, which
// read as a few textures with nothing solid in them. Four kinds from the
// bush's hash, each its own stems, spread, proportions and leaf count:
//   0 round       five stems, mid angles, about as tall as wide
//   1 upright     four near-vertical stems, a vase half again as tall
//   2 spreading   six low stems, wide and squat
//   3 sparse      six stems, half the leaves, smaller: twiggy
// A tint per bush (most green, some yellower, some bluer, a few red), and
// one in seven needle-leaved, a juniper. Sizes are skewed small at emission.
static const uint  kBushStems = 6u, kBushCards = 18u;

struct BushShape { uint kind, stems, cards; float wide, tall, el_lo, el_hi, leaf; };

BushShape bush_shape(uint seed) {
    BushShape s;
    s.kind = fhash(seed, 70u) % 4u;
    if (s.kind == 0u)      { s.stems = 5u; s.cards = 18u; s.wide = 1.0f; s.tall = 0.9f;  s.el_lo = 0.35f; s.el_hi = 0.85f; s.leaf = 0.42f; }
    else if (s.kind == 1u) { s.stems = 4u; s.cards = 16u; s.wide = 0.6f; s.tall = 1.5f;  s.el_lo = 0.75f; s.el_hi = 0.97f; s.leaf = 0.36f; }
    else if (s.kind == 2u) { s.stems = 6u; s.cards = 18u; s.wide = 1.3f; s.tall = 0.55f; s.el_lo = 0.15f; s.el_hi = 0.45f; s.leaf = 0.40f; }
    else                   { s.stems = 6u; s.cards = 9u;  s.wide = 0.9f; s.tall = 0.95f; s.el_lo = 0.30f; s.el_hi = 0.90f; s.leaf = 0.30f; }
    return s;
}

// Stem `st`'s tip, relative to the base, before the wind.
float3 bush_tip(uint seed, uint st, BushShape s, float rad) {
    const uint h = fhash(seed, 300u + st);
    const float az = (float(st) + 0.6f * funit(h)) / float(s.stems) * 6.2831853f + funit(fhash(seed, 71u)) * 6.2831853f;
    const float el = lerp(s.el_lo, s.el_hi, funit(fhash(h, 1u)));
    const float len = rad * (0.75f + 0.35f * funit(fhash(h, 2u)));
    const float c = sqrt(saturate(1.0f - el * el));
    return float3(cos(az) * c * s.wide, el * s.tall * 1.25f, sin(az) * c * s.wide) * len;
}

FolOut collapsed_bush() {
    FolOut o = (FolOut)0;
    o.clip = float4(0.0f, 0.0f, 0.0f, 1.0f);   // a zero-area triangle
    return o;
}

FolOut vs_bush(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const Blade b = g_list[iid];
    const uint q = vid >> 2, k = vid & 3u;
    const float rad = float((b.a >> 8) & 0xFFu) * 0.01f;
    const BushShape s = bush_shape(b.seed);
    const float cu = (k == 1u || k == 2u) ? 1.0f : 0.0f;
    const float cv = k >= 2u ? 1.0f : 0.0f;
    // A bush takes the map's FAST pair, so it is shoved aside while something
    // is in it and back upright a moment after. Its lean is in metres, not a
    // fraction of a blade, so it goes with the bush's own size.
    const float2 wind = wind_at(b.pos.xz) * 0.08f + unpack_push(b.pad) * (rad * 0.4f);
    // Last frame's lean differs from this one's by the wind alone (the push
    // is held): what moves a stem's tip and a card's centre between frames.
    const float2 dwind = fol_motion() ? (wind_was(b.pos.xz) - wind_at(b.pos.xz)) * 0.08f : float2(0.0f, 0.0f);
    const float3 base = b.pos + float3(0.0f, 0.05f, 0.0f);
    // The bush's own tint.
    const float tsel = funit(fhash(b.seed, 80u));
    const float3 tint = tsel < 0.55f ? float3(1.0f, 1.0f, 1.0f)
                      : tsel < 0.75f ? float3(1.12f, 1.08f, 0.80f)
                      : tsel < 0.91f ? float3(0.85f, 0.95f, 1.08f)
                                     : float3(1.25f, 0.72f, 0.58f);
    const bool needles = funit(fhash(b.seed, 81u)) < 0.14f;
    FolOut o;
    o.mv_now = 0.0f;
    o.mv_prev = 0.0f;
    if (q < kBushStems) {
        if (q >= s.stems) return collapsed_bush();
        // A stem: a ribbon from the base to its tip, turned to face the eye.
        const float3 tip = bush_tip(b.seed, q, s, rad);
        const float3 t3 = base + tip + float3(wind.x, 0.0f, wind.y) * saturate(tip.y / max(rad, 0.1f));
        const float3 along = t3 - base;
        const float3 mid = base + 0.5f * along;
        const float3 side = normalize(cross(along, cam_pos - mid));
        const float w = lerp(0.012f + 0.02f * rad, 0.004f, cv);
        const float3 p = lerp(base, t3, cv) + side * ((cu - 0.5f) * w);
        if (fol_motion())
            fol_set_motion(o.mv_now, o.mv_prev, p, p + float3(dwind.x, 0.0f, dwind.y) * (cv * saturate(tip.y / max(rad, 0.1f))));
        o.clip = mul(float4(p, 1.0f), view_proj);
        o.world = p;
        o.nrm = normalize(normalize(cam_pos - mid) + float3(0.0f, 0.4f, 0.0f));
        o.uv = float2(cu, cv);
        o.col = float3(0.30f, 0.24f, 0.18f);
        o.dcol = o.col;
        o.dry = 0.0f;
        o.flags = 1u;
        o.seed = fhash(b.seed, q);
        return with_gi(o);
    }
    const uint card = q - kBushStems;
    if (card >= s.cards) return collapsed_bush();
    const uint h = fhash(b.seed, card);
    // On the upper half of a stem, a little off it.
    const uint st = card % s.stems;
    const float3 tip = bush_tip(b.seed, st, s, rad);
    const float t = 0.45f + 0.55f * funit(fhash(h, 6u));
    const float3 dir = normalize(tip + float3(0.0f, 0.001f, 0.0f));
    const float3 off = (float3(funit(fhash(h, 7u)), funit(fhash(h, 8u)), funit(fhash(h, 9u))) - 0.5f) * (rad * 0.3f);
    const float3 ctr = base + tip * t + off + float3(wind.x, 0.0f, wind.y) * (t * saturate(tip.y / max(rad, 0.1f)));
    const float3 nn = normalize(dir + float3(funit(fhash(h, 2u)) - 0.5f, 0.4f, funit(fhash(h, 3u)) - 0.5f));
    float3 u = normalize(cross(nn, abs(nn.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0)));
    const float rot = funit(fhash(h, 4u)) * 6.2831853f;
    u = u * cos(rot) + cross(nn, u) * sin(rot);
    const float3 v = cross(nn, u);
    const float sz = rad * s.leaf * (0.75f + 0.5f * funit(fhash(h, 5u)));
    const float3 p = ctr + u * ((cu - 0.5f) * 2.0f * sz) + v * ((cv - 0.5f) * 2.0f * sz);
    if (fol_motion())
        fol_set_motion(o.mv_now, o.mv_prev, p, p + float3(dwind.x, 0.0f, dwind.y) * (t * saturate(tip.y / max(rad, 0.1f))));
    o.clip = mul(float4(p, 1.0f), view_proj);
    o.world = p;
    o.nrm = normalize(dir + float3(0, 0.3f, 0));
    o.uv = float2(cu, 1.0f - cv);
    // Bushes a deeper green than the grass round them, in their own tint.
    o.col = unpack_rgb(b.color) * float3(0.70f, 0.82f, 0.72f) * tint;
    o.dcol = unpack_rgb(b.dryc) * 0.8f;
    o.dry = float(b.color >> 24) / 255.0f * 0.5f;
    o.flags = needles ? 2u : 0u;
    o.seed = h;
    return with_gi(o);
}

// A leaf card's coverage; a stem is solid.
bool bush_kept(FolOut i) {
    if ((i.flags & 1u) != 0u) return true;
    const float blur = length(fwidth(i.uv));
    const float kind = (i.flags & 2u) != 0u ? 2.0f : 1.0f;
    const float kk = saturate(blur * 6.0f);
    float a = kk < 1.0f ? leaf_coverage(i.uv, kind, funit(i.seed), blur, 0.0f) : 0.0f;
    if (kk > 0.0f) a = lerp(a, leaf_cluster(i.uv, kind, funit(i.seed), 0.0f), kk);
    return a >= 0.5f;
}

SceneOut bush_pixel(FolOut i) {
    if (debug > 0.5f) return scene_flat(float3(0.9f, 0.2f, 0.9f));
    g_gi_vertex = i.gi;
    g_fol_mv_now = i.mv_now;
    g_fol_mv_prev = i.mv_prev;
    if ((i.flags & 1u) != 0u) {
        // A stem: bark, rounded across, darker at the base where the leaves
        // shade it.
        const float across = 1.0f - abs(i.uv.x * 2.0f - 1.0f);
        const float3 albedo = i.col * (0.75f + 0.3f * across);
        return shade_foliage(i.clip, albedo, normalize(i.nrm), lerp(0.45f, 0.85f, i.uv.y), i.world,
                             normalize(cam_pos - i.world));
    }
    // Leaves: sharp, then solid clusters as the card shrinks (leaf.hlsli), as
    // the trees' cards are -- no screen-fixed dither for TAA to lose. The
    // coverage is bush_kept's.
    const float3 albedo = lerp(i.col, i.dcol, i.dry) * (0.85f + 0.3f * funit(fhash(i.seed, 9u)));
    const float ao = lerp(0.45f, 1.0f, saturate(i.nrm.y));
    return shade_foliage(i.clip, albedo, normalize(i.nrm), ao, i.world, normalize(cam_pos - i.world));
}

SceneOut ps_bush(FolOut i) {
    if (!bush_kept(i)) discard;
    return bush_pixel(i);
}
void ps_bush_depth(FolOut i) {
    if (!bush_kept(i)) discard;
}
[earlydepthstencil]
SceneOut ps_bush_eq(FolOut i) { return bush_pixel(i); }
