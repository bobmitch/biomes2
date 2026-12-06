// ---------------------------------------------------------------------------
// The building's surface cache (docs/adr-012).
//
// `cs_lm_fill` writes the flat value an UNTRACED texel holds -- 1.0, which is
// the open-ground answer, so a piece the trace has not reached yet looks like
// it did before this layer existed rather than going black. `--build-test`
// 25f moves it off 1.0 to prove the sample is in the shading path at all.
//
// `cs_lm_trace` is phase 1. ONE THREAD GROUP PER PIECE, one thread per texel
// (round-robin, since a tile is a few hundred texels and a group is 64), and
// what a texel ends up holding is THE COSINE-WEIGHTED SHARE OF THE OUTSIDE
// ITS OWN FACE CAN SEE.
//
// WHY A SCALAR IS ENOUGH, where the volume this replaces needed a direction:
// a cell of air faces no way at all, so ADR-010 decision 3 had to store a
// mean escape direction and modulate by it (a mean radiance alone was out by
// 59%). A TEXEL belongs to one face with one normal, so the cosine weight is
// applied where the rays are cast. The answer that comes back is already the
// directional one, with no payload, no reconstruction, and no lobe that takes
// a ceiling to black.
//
// AND IT IS PURELY GEOMETRIC. The sky's colour, the sun and the hour stay in
// the pixel shader; this moves only when the geometry does, so a texel is
// traced once and the schedule is a dirty queue rather than an accumulator.
// Nothing here is temporal, so there is nothing for `--shake` to find.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

// KEEP IN STEP WITH BuildLightmap::kMaxMeans -- SIX a piece, one a face.
#define kLmMeans (32768 * 6)

cbuffer LmConstants : register(b0) {
    uint  lm_w, lm_h;
    float lm_fill;
    float lm_jobs;
    float lm_lights;      // static lights whose BOUNCE the cache carries
    float lm_light_gain;  // the dial, 0 for the A/B
    // HOW MANY NODES THE TREE HAS, and it is load-bearing rather than
    // informational: the traversal starts at node 0 unconditionally, and
    // an EMPTY tree makes `g_lm_nodes[0]` a zeroed node whose `next` is 0
    // -- so the ray never leaves node 0 and the dispatch never ends. That
    // is a GPU HANG, and it is reachable from the shipping table by
    // placing a single `campfire`, which is `occludes_light: false` and so
    // contributes no box at all: pieces placed, zero boxes, empty tree.
    uint  lm_nodes;
    float lm_pad1;
};

RWTexture2D<float4> u_lm : register(u0);
// THE BOUNCE (ADR-012 phase 5): one float per piece, the mean of its own
// texels' share. A ray that hits a piece brings back that piece's share
// times its albedo, instead of nothing -- which is the light a wall passes
// to the floor, and the whole of what a room has that a sky-visibility
// cache does not. It stays PURELY GEOMETRIC: every term is a share of the
// same sky, so the texel is still one scalar the pixel shader multiplies
// by the hour's own sky, and nothing here knows what time it is.
RWStructuredBuffer<float4> u_lm_mean : register(u1);   // rgb a lamp's radiance, a the sky's share

// One piece to trace: where its tile is, how many faces it has, and the
// slice of the box list its rays are tested against.
struct LmJob {
    float4 tile;     // tile origin x, y; face count; where its texels start
    // x, y: UNUSED since the BVH -- they were the slice of the box list
    // this job's rays were tested against, and there is no slice now.
    // z: bit 1 a bounce pass, bits 8 and up the tile's texel count.
    // w: where this piece writes its own six means.
    uint4  range;
    float4 ground;   // x: the world height under this piece. See the C++ side.
};
// One face of it, in the WORLD: the rect in the tile, and the quad's own
// frame. `o` is the corner the uv runs from, `du` spans the u axis and `dv`
// the v axis, both in metres, and `n` is the outward normal. All of it is
// derived from the mesh on the CPU (piece_table.h: a face IS a quad), so the
// shader never has to know which kind of piece it is on.
struct LmFace {
    float4 rect;     // ox, oy, nu, nv
    float4 o;
    float4 du;
    float4 dv;
    float4 n;
};
// The same box every other consumer of this layer sees: centre and the
// piece's own x axis, half extents, and the pitch only a roof has.
struct LmBox {
    float4 c_cs;
    float4 h_sn;
    float4 pitch;    // cp, sp; z the sender's bounce base (-1 none), w its albedo
    // em.xyz: linear nits it gives off. em.w: WHICH MESH FACE each slab of
    // this box is, three bits each -- a bounce reads the face the ray came
    // in through, not the piece's average of a daylit outside and a dark
    // inside, which is the whole distinction this ADR was built for.
    // WHAT IT GIVES OFF, linear nits x the gain (ADR-012 phase 3): the
    // piece's own `emissive`, zero for everything that does not emit. An
    // emitter is an ordinary box here and occludes like any other; it is
    // only that a ray ending on it comes back carrying this.
    float4 em;
};

// A NODE OF THE BVH over every GI box in the world (engine/build/build_bvh.h).
// Two float4: the world AABB, the first box index in `lo_first.w`, and in
// `hi_meta.w` the leaf count in the low 8 bits with the ESCAPE index in the
// high 24.
//
// STACKLESS, and that is not a preference. CLAUDE.md: "never index a
// shader's local array by a value known only at run time" -- FXC puts such
// an array in dcl_indexableTemp, which on this GPU is scratch memory, and a
// traversal stack is dynamically indexed by construction. The alternative is
// a stack in groupshared, 64 lanes deep, in a kernel that already holds
// three groupshared arrays. So the tree is THREADED: the near child of an
// inner node is the next node in the array, and a node that is MISSED jumps
// to its escape. One index, one loop, no array.
struct LmNode {
    float4 lo_first;
    float4 hi_meta;
};

StructuredBuffer<LmJob>  g_lm_jobs  : register(t0);
StructuredBuffer<LmFace> g_lm_faces : register(t1);
StructuredBuffer<LmBox>  g_lm_boxes : register(t2);

// A STATIC LIGHT WHOSE BOUNCE THIS CACHE CARRIES (local_lights.h's
// `bounce`). Its DIRECT light is the shadow cube's and stays there --
// crisp, per pixel, and a bake at 12.5 cm could never match it. What is
// added here is only what the walls round it PASS ON, which is the one
// thing `local_fill_irradiance`'s wrapped 20% cannot do: put a
// campfire's light round a corner.
//
// IT NEEDS NO RAYS TO BE FOUND, which is the whole reason this is cheap
// where an emitter is not. A point light's irradiance at a texel is
// closed form -- the intensity over the distance squared, a cosine, and
// ONE visibility ray -- so there is no sampling problem and no noise to
// beat down. A lamp PANEL has to be hunted by a thousand rays; a point
// is just arithmetic.
struct LmLight {
    float4 pos_range;    // xyz the light, w its range
    float4 intensity;    // candela per channel
};
StructuredBuffer<LmLight> g_lm_lights : register(t3);
StructuredBuffer<LmNode>  g_lm_nodes  : register(t4);

#define kLmEnd 0xFFFFFFu

// The node's own slab test, in the WORLD. Same push off zero bg_ray_t uses:
// a ray straight up has x and z exactly zero and the inf a reciprocal gives
// then multiplies a zero extent into a NaN.
float3 lm_ray_inv(float3 d) {
    const float3 e = float3(d.x >= 0.0f ? max(d.x, 1e-6f) : min(d.x, -1e-6f),
                            d.y >= 0.0f ? max(d.y, 1e-6f) : min(d.y, -1e-6f),
                            d.z >= 0.0f ? max(d.z, 1e-6f) : min(d.z, -1e-6f));
    return rcp(e);
}
bool lm_node_hit(LmNode nd, float3 p, float3 inv, float tmax) {
    const float3 a = (nd.lo_first.xyz - p) * inv;
    const float3 b = (nd.hi_meta.xyz - p) * inv;
    const float3 lo = min(a, b), hi = max(a, b);
    const float tn = max(max(lo.x, lo.y), max(lo.z, 0.0f));
    const float tf = min(min(hi.x, hi.y), min(hi.z, tmax));
    return tf >= tn;
}

// ONE BOX AGAINST ONE RAY, in the box's own frame: the leaf's whole job.
float lm_box_entry(LmBox bx, float3 p, float3 d, out int face) {
    float ox, oy, oz;
    bg_box_point(p.x - bx.c_cs.x, p.y - bx.c_cs.y, p.z - bx.c_cs.z, bx.c_cs.w, bx.h_sn.w,
                 bx.pitch.x, bx.pitch.y, ox, oy, oz);
    float dx, dy, dz;
    bg_dir_in_box(d.x, d.y, d.z, bx.c_cs.w, bx.h_sn.w, bx.pitch.x, bx.pitch.y, dx, dy, dz);
    return bg_ray_t_face(ox, oy, oz, dx, dy, dz, bx.h_sn.x, bx.h_sn.y, bx.h_sn.z, face);
}

// THE NEAREST BOX A RAY ENTERS, and which slab of it. `best` goes in as the
// ray's own bound -- the ground, or kBgReach -- and comes back as the hit.
// -1 if there is none. Mirrored by BuildBvh::nearest on the CPU, which
// --build-test 30 checks against a brute force scan over the same boxes.
int lm_nearest(float3 p, float3 d, inout float best, out int face) {
    face = -1;
    int hit = -1;
    // AN EMPTY TREE IS NOT A MISS, IT IS A HANG. Node 0 of an empty buffer
    // reads as zeros, and a zeroed node's `next` is 0 -- so the ray never
    // leaves node 0 and the dispatch never ends. With no occluders in the
    // world nothing can be hit, which is what this returns.
    if (lm_nodes == 0u) return -1;
    const float3 inv = lm_ray_inv(d);
    uint i = 0u;
    [loop] while (i != kLmEnd) {
        const LmNode nd = g_lm_nodes[i];
        const uint meta = asuint(nd.hi_meta.w);
        const uint cnt = meta & 255u;
        const uint nxt = meta >> 8u;
        if (lm_node_hit(nd, p, inv, min(best, kBgReach))) {
            if (cnt != 0u) {
                const uint f0 = asuint(nd.lo_first.w);
                for (uint q = 0u; q < cnt; ++q) {
                    int hf;
                    const float t = lm_box_entry(g_lm_boxes[f0 + q], p, d, hf);
                    if (t < best) { best = t; face = hf; hit = int(f0 + q); }
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
    return hit;
}

// IS ANYTHING ENTERED BEFORE `tmax`? A visibility ray, which does not care
// which box or how near. `skip` is a WORLD POINT a box may hold without
// counting -- how a light inside its own piece is not occluded by it.
bool lm_occluded(float3 p, float3 d, float tmax, float3 skip, bool use_skip) {
    if (lm_nodes == 0u) return false;   // see lm_nearest: empty is a HANG
    const float3 inv = lm_ray_inv(d);
    uint i = 0u;
    [loop] while (i != kLmEnd) {
        const LmNode nd = g_lm_nodes[i];
        const uint meta = asuint(nd.hi_meta.w);
        const uint cnt = meta & 255u;
        const uint nxt = meta >> 8u;
        if (lm_node_hit(nd, p, inv, min(tmax, kBgReach))) {
            if (cnt != 0u) {
                const uint f0 = asuint(nd.lo_first.w);
                for (uint q = 0u; q < cnt; ++q) {
                    const LmBox bx = g_lm_boxes[f0 + q];
                    // A LIGHT INSIDE ITS OWN PIECE IS NOT OCCLUDED BY IT. A
                    // candle flame is a few centimetres above its own stick
                    // and well inside its box, so without this every ray to
                    // it is stopped by the thing holding it and the bounce
                    // is exactly zero -- which is what the first
                    // measurement said, +0% to the digit.
                    if (use_skip) {
                        float lx, ly, lz;
                        bg_box_point(skip.x - bx.c_cs.x, skip.y - bx.c_cs.y, skip.z - bx.c_cs.z,
                                     bx.c_cs.w, bx.h_sn.w, bx.pitch.x, bx.pitch.y, lx, ly, lz);
                        if (abs(lx) <= bx.h_sn.x && abs(ly) <= bx.h_sn.y && abs(lz) <= bx.h_sn.z)
                            continue;
                    }
                    int hf;
                    if (lm_box_entry(bx, p, d, hf) < tmax) return true;
                }
                i = nxt;
            } else {
                i = i + 1u;
            }
        } else {
            i = nxt;
        }
    }
    return false;
}

// OUT OF ANY PIECE THAT HOLDS THE POINT. Pieces overlap on purpose -- a wall
// driven through a wall is allowed, because a zero-thickness skeleton makes
// every ordinary join interpenetrate -- so a point a centimetre off its own
// face can still be inside its NEIGHBOUR, where every ray hits and the texel
// reads sealed. The tree answers it as a POINT query over the same AABBs.
float3 lm_escape(float3 p) {
    if (lm_nodes == 0u) return p;       // see lm_nearest: empty is a HANG
    for (int e = 0; e < BG_ESCAPE_PASSES; ++e) {
        float3 mv = 0.0f;
        uint i = 0u;
        [loop] while (i != kLmEnd) {
            const LmNode nd = g_lm_nodes[i];
            const uint meta = asuint(nd.hi_meta.w);
            const uint cnt = meta & 255u;
            const uint nxt = meta >> 8u;
            const bool in_node = all(p >= nd.lo_first.xyz) && all(p <= nd.hi_meta.xyz);
            if (in_node) {
                if (cnt != 0u) {
                    const uint f0 = asuint(nd.lo_first.w);
                    for (uint q = 0u; q < cnt; ++q) {
                        const LmBox bx = g_lm_boxes[f0 + q];
                        float ex, ey, ez;
                        if (bg_escape_box(p.x - bx.c_cs.x, p.y - bx.c_cs.y, p.z - bx.c_cs.z,
                                          bx.c_cs.w, bx.h_sn.w, bx.pitch.x, bx.pitch.y,
                                          bx.h_sn.x, bx.h_sn.y, bx.h_sn.z, ex, ey, ez))
                            mv += float3(ex, ey, ez);
                    }
                    i = nxt;
                } else {
                    i = i + 1u;
                }
            } else {
                i = nxt;
            }
        }
        if (dot(mv, mv) == 0.0f) break;
        p += mv;
    }
    return p;
}

// What a static light puts on a texel, with its one visibility ray.
float3 lm_light_at(float3 p, float3 n) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const int nl = int(lm_lights);
    for (int i = 0; i < nl; ++i) {
        const LmLight L = g_lm_lights[i];
        const float3 to = L.pos_range.xyz - p;
        const float d2 = dot(to, to);
        if (d2 >= L.pos_range.w * L.pos_range.w) continue;
        const float d = sqrt(max(d2, 1e-6f));
        const float3 dir = to / d;
        const float ndl = dot(n, dir);
        if (ndl <= 0.0f) continue;
        // The same window the light list uses: zero AT the range, so a
        // light never ends in a step.
        const float w = 1.0f - d2 / (L.pos_range.w * L.pos_range.w);
        float3 e = L.intensity.xyz * (ndl * w * w / max(d2, 0.0625f));
        // AND IS IT IN SIGHT? One ray against the pieces -- the same
        // slab test every other ray here uses, so a wall between the
        // two blocks it exactly and the bounce stops at the doorway.
        const bool blocked = lm_occluded(p, dir, d - 0.02f, L.pos_range.xyz, true);
        if (!blocked) sum += e;
    }
    return sum * lm_light_gain;
}

[numthreads(16, 16, 1)]
void cs_lm_fill(uint3 id : SV_DispatchThreadID) {
    if (id.x >= lm_w || id.y >= lm_h) return;
    // THE SHARE IS THE ALPHA and the emitters are the rgb (phase 3). An
    // untraced texel has no lamp on it, whatever the fill says: the fill is
    // what a piece gets where nothing has been traced, and a room full of
    // light it has not measured is the one answer it must not give.
    u_lm[id.xy] = float4(0.0f, 0.0f, 0.0f, lm_fill);
    // And the bounce buffer with it: a refill means every share is about to
    // be traced again from nothing, so the iteration starts from nothing.
    const uint flat = id.y * lm_w + id.x;
    if (flat < kLmMeans) u_lm_mean[flat] = float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// HOW FAR OFF ITS OWN FACE A TEXEL'S RAYS START. A piece's box IS its drawn
// mesh for every kind but a roof, so a point exactly on the face is a point
// exactly on the box, and the slab test enters it at t ~ 0. A centimetre is
// a twelfth of the thinnest wall in the table and an order over the float
// error on a world position a kilometre out, and the hemisphere is about the
// face's own outward normal -- so from a convex box, no ray can come back.
static const float kLmBias = 0.01f;

// A frame about the normal, Duff et al.'s branchless build. Any frame will
// do: the ray set is a spiral in azimuth and nothing downstream knows which
// way u points.
void lm_frame(float3 n, out float3 t, out float3 b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

// RAY j OF A COSINE-WEIGHTED HEMISPHERE about the normal, equal weight each,
// so the answer is a bit count exactly as `bg_open` is.
//
// Cosine-weighted because that is what an irradiance integral wants and
// because it puts the rays where the face can actually receive: a doorway at
// a floor's horizon contributes little to that floor, and weighting it as
// though it did is the error a uniform set would make.
//
// sin(theta) = sqrt((j + 0.5) / N) stratifies the ELEVATION -- no two rays
// share one, which is the property ADR-011 paid for the hard way: a ring puts
// several rays at one elevation, so the few centimetres between a deck and
// the wall standing on it are either missed by all of them or passed by all
// of them, and a sealed room read 42% open. The azimuth steps by the golden
// angle for the same reason.
// HOW MANY RAYS A TEXEL CASTS, and it is the cache's OWN number rather than
// BG_RAYS (32), which the enclosure's CPU-side evaluation keeps.
//
// THE BLOCKINESS A PLAYER REPORTED WAS THIS AND NOT THE TEXEL SIZE. At 32
// rays a texel can only hold k / 32 -- steps of 3% -- and deep in a room
// where two or three rays escape at all, one ray more is a HALF-STOP: the
// neighbouring texel reads twice as bright, which is "a very lit wall tile
// with darker ones either side". And every texel casts the SAME 32
// directions, so that error is correlated between them and arrives as
// blocks rather than as noise.
//
// HALVING THE TEXEL WAS MEASURED FIRST AND DID NOT HELP -- AT 32 RAYS.
// At 12.5 cm the same ray count gave the same banding at half the size,
// which read as mottling rather than tenting, and it cost four times the
// atlas. That was the right answer in the wrong regime, and it was
// REVISITED once the rays were up and the bounce was in (phase 5): with
// the noise down four times and the signal smooth, the grid is what
// limits the picture again, and 12.5 cm is now what ships. More rays
// FIRST, finer texels SECOND, and in that order -- a finer grid over a
// noisy signal only resolves the noise.
// The trace is one-shot -- purely geometric, so nothing pays per frame.
#define kLmRays 1024
float3 lm_ray(int j, float3 n, float3 t, float3 b, float rot, float u0) {
    // AND THE ELEVATION IS JITTERED WITHIN ITS OWN STRATUM, which is what
    // the azimuth's turn alone could not do. In a ROOM the occlusion is
    // mostly a function of elevation -- the ceiling cuts everything above
    // a line and the floor everything below -- so two texels whose rays
    // share the elevations make nearly the same error however the azimuth
    // is turned, and a filter over neighbours that are wrong in the same
    // way removes almost nothing: a 5 x 5 was worth 1.2x where it should
    // be worth three. Offsetting inside the stratum keeps ONE sample per
    // stratum, so ADR-011's rule holds -- no two rays at one elevation --
    // and decorrelates the neighbours, which is what lets a filter work.
    const float r = sqrt((float(j) + frac(u0 + float(j) * 0.618034f)) / float(kLmRays));
    const float y = sqrt(max(0.0f, 1.0f - r * r));
    // `rot` TURNS THE WHOLE SET, per texel. With one fixed set every texel
    // makes the SAME error, so the error is correlated between neighbours
    // and arrives as soft blobs at the texel pitch rather than as noise --
    // and a filter over correlated samples removes almost nothing. Turning
    // the azimuth is a Cranley-Patterson rotation: it leaves the ELEVATION
    // stratification alone, which is the property ADR-011 paid for the hard
    // way (a ring at one elevation misses a horizontal slot with all of its
    // rays or none of them).
    const float phi = float(j) * 2.39996323f + rot;
    return t * (r * cos(phi)) + b * (r * sin(phi)) + n * y;
}

// A texel's own turn, from where it sits in the atlas: deterministic, so
// the cache still settles to one answer and --build-test 26c still finds
// nothing moving between two captures.
float lm_turn(uint2 at) {
    uint h = at.x * 374761393u + at.y * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h = h ^ (h >> 16u);
    return float(h & 0xFFFFFFu) * (6.2831853f / 16777216.0f);
}

// This piece's own texels, summed PER FACE across the group, so one thread
// can write the six means the other pieces' rays read. A wall's outside is
// in daylight and its inside is not; one number for the two is what every
// attempt before the cache got wrong.
groupshared float4 g_lm_sum[6][64];
// AND EVERY TEXEL'S RAW SHARE, so the tile can be DENOISED before it is
// written. 128 rays leave about 4 points of standard deviation on a texel,
// which on a smooth falloff is what the stepping is: not the grid, the
// SAMPLING. A 1-2-1 tent inside the face is worth about seven times the
// rays for one pass over groupshared, and its rms reach is under a texel,
// so it costs far less detail than the 25 cm grid it replaced. Clamped to
// the face's own rect, never across one, which is the same rule the
// clamped-centre uv keeps.
#define kLmTile 1536
#define kLmDenoise 1
// How many standard errors away a neighbour may be and still count as the
// same value seen through noise. SVGF's own scale is about four.
#define kLmEdge 8.0f
// rgb what a lamp puts on the texel, a the share of the sky it sees: both
// are traced with the same rays and both are noisy, so both are filtered.
groupshared float4 g_lm_tile[kLmTile];

// ONE THREAD GROUP PER TEXEL, and the sixty-four threads split its RAYS.
//
// It was a group per PIECE with a thread per texel, each thread walking
// all of its rays in series -- and that is a LATENCY problem, not a work
// one. A batch of one piece is ONE GROUP: sixty-four lanes of a card with
// thousands, grinding a million ray-box tests end to end, and it measured
// 28 ms a frame. Worse, the per-frame TEXEL BUDGET made it so: cutting
// the budget cut the groups dispatched and the frame cost barely moved,
// so the dial that was meant to bound a frame was starving the machine
// instead. Eighteen pieces at once cost 1.4x what ONE did. (The near
// field learned the same thing three times: "the pass cannot fill the
// machine, so halving its thread groups changes nothing".)
//
// A group a texel is thousands of groups for one piece, every ray in
// flight at once. The DENOISE and the per-face means need the whole tile,
// so they are a pass of their own below.
groupshared int   g_ray_open[64];
groupshared float3 g_ray_lit[64];
groupshared float g_ray_bnc[64];

[numthreads(64, 1, 1)]
void cs_lm_trace(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    // WHICH JOB this texel belongs to: the jobs carry a running total, so
    // a linear walk over at most kJobsPerFrame of them finds it.
    int ji = -1, k = 0;
    for (int jj = 0; jj < int(lm_jobs); ++jj) {
        const int fst = int(g_lm_jobs[uint(jj)].tile.w);
        const int cnt = int(g_lm_jobs[uint(jj)].range.z >> 8u);
        if (int(gid.x) >= fst && int(gid.x) < fst + cnt) { ji = jj; k = int(gid.x) - fst; break; }
    }
    if (ji < 0) return;
    const LmJob job = g_lm_jobs[uint(ji)];
    const int nf = int(job.tile.z);
    {
        // Which face, and where in it. The tile is a handful of rects, so
        // the walk is cheaper than any index that would have to be built.
        int at = k, fi = 0, iu = 0, iv = 0;
        for (int f2 = 0; f2 < nf; ++f2) {
            const float4 r2 = g_lm_faces[uint(ji) * BG_FACES + uint(f2)].rect;
            const int n2 = int(r2.z) * int(r2.w);
            if (at < n2) { fi = f2; iu = at % int(r2.z); iv = at / int(r2.z); break; }
            at -= n2;
        }
        const LmFace fa = g_lm_faces[uint(ji) * BG_FACES + uint(fi)];
        const int nu = int(fa.rect.z), nv = int(fa.rect.w);
        // THE POINT THE SHADER WILL INTERPOLATE TO, and not a texel centre
        // half a texel inside it. The uv mapping is CLAMPED-CENTRE
        // (piece_table.h): texel i's centre is parameter i / (nu - 1), so
        // the first and last texels sit ON the face's own rim. Tracing
        // anywhere else would make the cache disagree with the fetch that
        // reads it, and consistency is what keeps a face smooth.
        const float u = (float(iu) + 0.5f) / float(nu);
        const float v = (float(iv) + 0.5f) / float(nv);
        const float3 n = fa.n.xyz;
        float3 p = fa.o.xyz + fa.du.xyz * u + fa.dv.xyz * v + n * kLmBias;

        // PIECES OVERLAP ON PURPOSE, so the point steps out of whatever
        // holds it before anything is cast (lm_escape, over the tree).
        p = lm_escape(p);

        const uint2 at2 = uint2(uint(job.tile.x) + uint(fa.rect.x) + uint(iu),
                                uint(job.tile.y) + uint(fa.rect.y) + uint(iv));
        const float turn = lm_turn(at2);
        float3 tg, bt;
        lm_frame(n, tg, bt);
        int open = 0;
        float3 lit = float3(0.0f, 0.0f, 0.0f);
        float bounced = 0.0f;
        // PASS 0 IS THE SKY THIS FACE SEES DIRECTLY and nothing else, so
        // the iteration starts from dark every time it is restarted. Read
        // on pass 0 and a restart does not restart: it carries on from the
        // means already in the buffer, and whatever a REMOVED piece baked
        // into them only decays by the albedo, kBouncePasses times, and
        // then stays for ever.
        const bool bounce = (job.range.z & 2u) != 0u;
        for (int j = int(tid.x); j < kLmRays; j += 64) {
            const float3 d = lm_ray(j, n, tg, bt, turn, turn * 0.15915494f);
            // THE GROUND IS NOT SKY. The trace tests boxes, and terrain is
            // not one, so a ray pointing down used to escape and count as
            // open. One horizontal plane at the world height under this
            // piece is enough: a descending ray that reaches it before it
            // reaches a box, and within the reach, is blocked. It stands in
            // for the ground exactly where the ground is flat and nearly
            // everywhere else -- and it is the one surface a room always
            // has, with or without a deck laid on it.
            const float gy = job.ground.x;
            float gt = kBgFar;
            if (d.y < -1e-4f && p.y > gy) {
                const float t = (gy - p.y) / d.y;
                if (t > 1e-3f && t < kBgReach) gt = t;
            }
            // THE NEAREST BOX ALONG THE RAY, not merely whether there is
            // one. An emitter has to be the nearest thing to be seen -- a
            // lamp behind a wall lights nothing and a lamp in front of one
            // lights everything -- and a bit cannot tell those two apart,
            // since both say "this ray met a box". One traversal of the
            // tree, which until the BVH was a walk over the 512 boxes the
            // CPU had gathered round this piece.
            float best = gt;
            float3 bem = float3(0.0f, 0.0f, 0.0f);
            float bslot = -1.0f, bmap = 0.0f;
            float3 balb = float3(0.0f, 0.0f, 0.0f);
            int bface = -1;
            {
                int hf;
                const int bi = lm_nearest(p, d, best, hf);
                if (bi >= 0) {
                    const LmBox bx = g_lm_boxes[uint(bi)];
                    bem = bx.em.xyz;
                    // The sender's albedo, 8 bits a channel in one float
                    // (build_lightmap.cpp packs it; the box has no spare
                    // word for three).
                    const float pk = bx.pitch.w;
                    balb = float3(fmod(pk, 256.0f),
                                  fmod(floor(pk / 256.0f), 256.0f),
                                  floor(pk / 65536.0f)) * (1.0f / 255.0f);
                    bslot = bx.pitch.z;
                    bmap = bx.em.w;
                    bface = hf;
                }
            }
            if (best >= kBgFar) {
                ++open;
            } else {
                lit += bem;
                // WHAT THE THING IT HIT PASSES ON. In a SEALED room every
                // piece's mean is 0 and 0 is the fixed point, so a sealed
                // room stays sealed BY CONSTRUCTION -- which a constant
                // stand-in cannot do: 0.2 a blocked ray reads as a room,
                // and takes --leak-test's sealed hut from 10,480x to 1.4x,
                // because a constant cannot tell a wall with a lit room
                // behind it from a wall with nothing behind it.
                if (bounce && bslot >= 0.0f && bface >= 0) {
                    const uint mf = (uint(bmap) >> (uint(bface) * 3u)) & 7u;
                    if (mf < 6u) {
                        const float4 mn = u_lm_mean[uint(bslot) + mf];
                        // THE SKY IT PASSES ON, and this one stays a
                        // LUMINANCE. The texel's `.a` is a share of the
                        // hour's sky and the pixel shader multiplies the
                        // sky's own colour by it, so a coloured share
                        // would need three channels where the atlas has
                        // one -- the lamps have the other three. A tinted
                        // sky bounce is a second atlas, and it is the one
                        // piece of this a material cannot buy for free
                        // (gaps.md).
                        bounced += dot(balb, float3(0.2126f, 0.7152f, 0.0722f)) * mn.a;
                        // AND THE LAMPS, IN COLOUR, which is what the
                        // material was wanted for: these are absolute
                        // radiances in the texel's own rgb, so an oak wall
                        // passing a blue lamp's light on warms it.
                        lit += balb * mn.rgb;
                    }
                }
            }
        }
        // The group's own rays, added up.
        g_ray_open[tid.x] = open;
        g_ray_lit[tid.x] = lit;
        g_ray_bnc[tid.x] = bounced;
        GroupMemoryBarrierWithGroupSync();
        if (tid.x != 0u) return;
        open = 0; lit = float3(0.0f, 0.0f, 0.0f); bounced = 0.0f;
        for (int q = 0; q < 64; ++q) {
            open += g_ray_open[q];
            lit += g_ray_lit[q];
            bounced += g_ray_bnc[q];
        }
        const float share = (float(open) + bounced) * (1.0f / float(kLmRays));
        // THE MEAN RADIANCE OVER THE RAY SET, which the pixel shader turns
        // into an irradiance with the same kPi the sky term already gets.
        // `lm_ray` is COSINE-weighted about this face's own normal, so the
        // cosine is applied where the rays are cast and the mean is the
        // directional answer already -- the same structural win the share
        // has. ADR-010's `bg_emit_weight` and its mean DIRECTION exist for
        // a cell of air, which faces no way at all; a texel has a normal
        // and needs none of it.
        const float3 emit = lit * (1.0f / float(kLmRays));   // kBgEmitMean, at this set's count
        u_lm[at2] = float4(emit, share);
    }
}

// THE SECOND PASS: a group per PIECE, which denoises its tile and writes
// the six means the other pieces' rays read. Both want the WHOLE tile, so
// neither can live in the trace now that a trace group is one texel. It
// reads the raw values the trace wrote and writes over them -- safe,
// because a tile belongs to exactly one group and the whole of it is in
// groupshared before anything is written back.
[numthreads(64, 1, 1)]
void cs_lm_filter(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    if (float(gid.x) >= lm_jobs) return;
    const LmJob job = g_lm_jobs[gid.x];
    const int nf = int(job.tile.z);
    const int total = int(job.range.z >> 8u);
    if (total > kLmTile) return;

    for (int z = 0; z < 6; ++z) g_lm_sum[z][tid.x] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    for (int k = int(tid.x); k < total; k += 64) {
        int at = k, fi = 0, iu = 0, iv = 0;
        for (int f2 = 0; f2 < nf; ++f2) {
            const float4 r2 = g_lm_faces[gid.x * BG_FACES + uint(f2)].rect;
            const int n2 = int(r2.z) * int(r2.w);
            if (at < n2) { fi = f2; iu = at % int(r2.z); iv = at / int(r2.z); break; }
            at -= n2;
        }
        const float4 rf = g_lm_faces[gid.x * BG_FACES + uint(fi)].rect;
        g_lm_tile[k] = u_lm[uint2(uint(job.tile.x) + uint(rf.x) + uint(iu),
                                  uint(job.tile.y) + uint(rf.y) + uint(iv))];
    }
    GroupMemoryBarrierWithGroupSync();

    for (int k2 = int(tid.x); k2 < total; k2 += 64) {
        int a2 = k2, fj = 0, ju = 0, jv = 0, base = 0;
        for (int f3 = 0; f3 < nf; ++f3) {
            const float4 r3 = g_lm_faces[gid.x * BG_FACES + uint(f3)].rect;
            const int n3 = int(r3.z) * int(r3.w);
            if (a2 < n3) { fj = f3; ju = a2 % int(r3.z); jv = a2 / int(r3.z); break; }
            a2 -= n3;
            base += n3;
        }
        const LmFace rf3 = g_lm_faces[gid.x * BG_FACES + uint(fj)];
        const float4 rj = rf3.rect;
        const int mu = int(rj.z), mv = int(rj.w);
        const float4 mid = g_lm_tile[base + jv * mu + ju];
        float4 sm = mid;
        if (kLmDenoise != 0) {
            // A 5 x 5 (1 4 6 4 1) TENT, EDGE-STOPPED BY THE ESTIMATE'S OWN
            // STANDARD ERROR. The share is a count of rays that got out, so
            // its variance is p(1 - p) / N exactly and costs nothing to
            // know: a neighbour within an error or two is the same value
            // seen through noise and is averaged in, one ten errors away is
            // a real edge and is not. SVGF's edge-stopping function with an
            // analytic variance in place of a sampled one.
            const float sg = sqrt(max(mid.a * (1.0f - mid.a), 0.0f) / float(kLmRays));
            const float inv = 1.0f / (kLmEdge * sg + 1.0e-5f);
            float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
            float wt = 0.0f;
            for (int dv = -2; dv <= 2; ++dv)
                for (int du = -2; du <= 2; ++du) {
                    const int cu = clamp(ju + du, 0, mu - 1);
                    const int cv = clamp(jv + dv, 0, mv - 1);
                    const float4 nb = g_lm_tile[base + cv * mu + cu];
                    const float tu = (du == 0) ? 6.0f : ((du == 1 || du == -1) ? 4.0f : 1.0f);
                    const float tv = (dv == 0) ? 6.0f : ((dv == 1 || dv == -1) ? 4.0f : 1.0f);
                    const float w = tu * tv * exp(-abs(nb.a - mid.a) * inv);
                    sum += w * nb;
                    wt += w;
                }
            sm = sum / wt;
            u_lm[uint2(uint(job.tile.x) + uint(rj.x) + uint(ju),
                       uint(job.tile.y) + uint(rj.y) + uint(jv))] = sm;
        }
        // AND THE STATIC LIGHTS, INTO THE MEAN AND NOT INTO THE TEXEL.
        // The mean is what this face PASSES ON, so putting a local
        // light's irradiance there gives its bounce to the room without
        // touching what the pixel shader draws -- which already has the
        // direct term from the shadow cube, and would double it.
        float3 lit3 = float3(0.0f, 0.0f, 0.0f);
        if (lm_lights > 0.5f) {
            const float u3 = (float(ju) + 0.5f) / float(mu);
            const float v3 = (float(jv) + 0.5f) / float(mv);
            const float3 n3 = rf3.n.xyz;
            const float3 p3 = rf3.o.xyz + rf3.du.xyz * u3 + rf3.dv.xyz * v3 + n3 * kLmBias;
            lit3 = lm_light_at(p3, n3);
        }
        // Groupshared is what dynamic indexing is FOR; a local array here
        // would land in scratch (CLAUDE.md's dcl_indexableTemp trap).
        g_lm_sum[fj][tid.x] += sm + float4(lit3, 0.0f);
    }
    GroupMemoryBarrierWithGroupSync();
    // THE PIECE'S OWN MEANS, one a face, for everyone else's rays. A wall's
    // outside is in daylight and its inside is not, so one number for the
    // two is what every attempt before the cache got wrong.
    if (tid.x == 0u && job.range.w != 0xFFFFFFFFu) {
        for (int g = 0; g < nf; ++g) {
            const float4 rg = g_lm_faces[gid.x * BG_FACES + uint(g)].rect;
            const int ng = int(rg.z) * int(rg.w);
            float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
            for (int q = 0; q < 64; ++q) sum += g_lm_sum[g][q];
            u_lm_mean[job.range.w + uint(g)] =
                ng > 0 ? sum / float(ng) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }
}
