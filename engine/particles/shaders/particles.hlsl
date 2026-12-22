// ---------------------------------------------------------------------------
// The ballistic layer's simulation (ADR-008 phase 2): spawn and integrate.
//
// THE POOL IS LAID OUT AS PER-KIND RING SLICES. Each kind owns a
// contiguous run of `budget` slots and a cursor that only ever rises; a
// spawn writes at cursor % budget. That gives decision 3's rule -- "a kind
// over its cap drops the OLDEST, never the newest, so a burst always shows
// something" -- for nothing, with no free list, no compaction and no
// atomics in the integrate pass. A ring IS oldest-eviction.
//
// The CPU owns the cursors, because it knows every spawn and allocation is
// then trivial and deterministic; the GPU does the per-particle work, which
// is what it is for.
//
// Sampling the world is this file's job, not environment.h's: the header
// shares the MEANING and leaves the fetch to each language (it says why).
// So `sample_env` below fills a PtEnvRaw from the near field's volumes, and
// everything it is then turned into comes from the shared header.
// ---------------------------------------------------------------------------
#include "engine/particles/environment.h"
#include "engine/particles/shaders/particle_common.hlsli"

// One per kind, from ParticleTable. Packed as float4s so the two sides
// cannot disagree about layout.
struct KindGpu {
    float4 forces;      // gravity 0/1, drag per s, buoyancy m/s^2, wind 0/1
    float4 bounce;      // restitution, friction, collide mode, draw mode
    float4 size_life;   // size lo, size hi, life lo, life hi
    float4 emit;        // shape, half angle (radians), speed lo, speed hi
    float4 colour;      // linear rgb, unused
    float4 slice;       // begin, ring (its budget), first light group, group count
    float4 hit;         // on_hit kind (-1 none), chance, count lo, count hi
    float4 extra;       // flutter m/s^2, the kind's emitter radius, cut, light mode
};

// A burst. The CPU has already rolled the count and reserved the slots, so
// `base` and `count` are exact and the GPU only has to fill them in.
struct SpawnReq {
    float4 pos_seed;    // xyz the origin, w the seed as a float bit pattern
    float4 dir_count;   // xyz the aim (unit), w the count
    // `begin` is the kind's slice in the pool, `ring` its length (its
    // budget), `base` the cursor value this burst starts at. A particle's
    // slot is begin + (base + n) % ring: the ring, which is what makes the
    // oldest fall out when a kind overruns its budget.
    // `radius` scatters the origin: a fire is half a metre across and a
    // torch a few centimetres, and a spark leaves from somewhere IN the
    // flame rather than from one point. It belongs to the emitter, not to
    // the kind -- the same spark row serves both -- so it rides on the
    // request; the row's own `emit.radius_m` is the default when a caller
    // passes none. Two of these three words were `begin`,
    // `ring` and `base` and have been dead since the ring cursors moved to
    // the GPU; `group` is the first of them to be wanted back, by the light
    // groups of ADR-008 decision 7.
    // `size` is the emitter's scale on the row's size_m, for the same
    // reason: one flame row serves a campfire and a torch.
    uint   kind;  float radius;  uint group;  float size;
    // A JET (Particles::emit_jet): xyz the emitter's own velocity, which
    // every particle starts with, and w a scale on the row's speeds; xyz half
    // a LINE the origins are scattered along (a stretch of a ship's side), w
    // a scale on the row's lives. A plain burst is (0, 0, 0, 1) and the same.
    float4 vel;
    float4 span;
};

StructuredBuffer<KindGpu>    g_kinds : register(t0);
StructuredBuffer<SpawnReq>   g_reqs  : register(t1);
Texture3D<float>             g_occ   : register(t2);   // the near field's occupancy
Texture2D<float>             g_top   : register(t3);   // ...and its per-column top surface
RWStructuredBuffer<Particle> u_pool   : register(u0);
// One cursor per kind, then ONE more slot: the hit counter. The cursors
// moved here from the CPU when on_hit arrived -- cs_integrate cannot ask
// the CPU for a slot, and two allocators on one ring is a race, so there
// is one owner and it is the GPU.
RWStructuredBuffer<uint>     u_cursor : register(u1);
RWStructuredBuffer<HitEvent> u_hits   : register(u2);
// One entry per LIGHT GROUP over the whole table, written by cs_group_light
// and read back by the CPU a frame later (decision 7).
RWStructuredBuffer<GroupLight> u_groups : register(u3);

static const uint kMaxHits = 256u;        // a frame's worth; the rest are lost
static const uint kMaxHitSpawn = 8u;      // ...and this many from each

cbuffer Sim : register(b0) {
    float4 g_dt_time;        // dt, time, sea level, 1 if there is a sea
    float4 g_wind_dir_drift; // wind_dir.xy, drift.xy
    float4 g_wind;           // speed, gust, cover_from, cover_to
    int4   g_nf_origin;      // the near field volume's origin voxel, w: 1 if bound
    int4   g_nf_dims;        // its dimensions
    uint4  g_counts;         // requests, max count per request, pool size, kind count
}

// --- the world, sampled -----------------------------------------------------
int3 nf_wrap_p(int3 w, int3 d) { return ((w % d) + d) % d; }

PtEnvRaw sample_env(float3 p) {
    PtEnvRaw raw;
    raw.density = -1.0f;
    raw.top = -1.0e9f;
    raw.sky_dist = 0.0f;   // ballistic kinds do not read sky access: only
                           // a medium needs the way out (decision 8).
    raw.known = 0.0f;
    if (g_nf_origin.w == 0) return raw;
    const int3 c = int3(floor(p + 0.5f));
    const int3 rel = c - g_nf_origin.xyz;
    if (any(rel < 2) || any(rel >= g_nf_dims.xyz - 2)) return raw;
    const int3 s = nf_wrap_p(c, g_nf_dims.xyz);
    // Occupancy is the ramp cs_nf_occ wrote; environment.h turns it back
    // into the density it came from so the shared meaning is one formula.
    raw.density = g_occ.Load(int4(s, 0)) - 0.5f;
    raw.top = g_top.Load(int3(s.xz, 0));
    raw.known = 1.0f;
    return raw;
}

PtEnvParams sim_params() {
    PtEnvParams prm;
    prm.wind_dir = g_wind_dir_drift.xy;
    prm.drift = g_wind_dir_drift.zw;
    prm.wind_speed = g_wind.x;
    prm.gust = g_wind.y;
    prm.time = g_dt_time.y;
    prm.sky_inv_l = 1.0f / 12.0f;
    prm.cover_from = g_wind.z;
    prm.cover_to = g_wind.w;
    prm.pad = 0.0f;
    return prm;
}

// --- randomness -------------------------------------------------------------
uint hash_u(uint x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
float rnd(uint s) { return float(hash_u(s) & 0xFFFFFFu) / 16777216.0f; }

// A direction in a cone of `half_angle` about `axis`, uniform on the cap.
float3 cone_dir(float3 axis, float half_angle, uint s) {
    const float ct = lerp(cos(half_angle), 1.0f, rnd(s));
    const float st = sqrt(saturate(1.0f - ct * ct));
    const float ph = rnd(s + 7919u) * 6.2831853f;
    float3 up = abs(axis.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 t = normalize(cross(up, axis));
    const float3 b = cross(axis, t);
    return normalize(axis * ct + (t * cos(ph) + b * sin(ph)) * st);
}

// --- spawn ------------------------------------------------------------------
// One particle of `kind` at `at`, aimed along `dir`. The slot comes from
// the kind's own ring cursor, atomically, so the request pass and the
// on_hit pass allocate the same way and neither has to know about the
// other. A ring is oldest-eviction, which is decision 3's rule.
void spawn_one(uint kind, float3 at, float3 dir, uint seed, float radius, uint group, float scale,
               float4 jet, float4 span) {
    const KindGpu k = g_kinds[kind];
    const uint ring = max(uint(k.slice.y), 1u);
    uint slot;
    InterlockedAdd(u_cursor[kind], 1u, slot);
    const uint index = uint(k.slice.x) + (slot % ring);

    Particle p;
    // Scattered over the emitter: a disc in the ground plane, which is the
    // shape of a fire bed, with a little height on it. Flat random in the
    // disc would crowd the middle, so the radius goes as sqrt.
    if (radius > 0.0f) {
        const float rr = radius * sqrt(rnd(seed + 61u));
        const float ph = rnd(seed + 71u) * 6.2831853f;
        at += float3(rr * cos(ph), (rnd(seed + 83u) - 0.3f) * radius * 0.6f, rr * sin(ph));
    }
    at += span.xyz * (rnd(seed + 97u) * 2.0f - 1.0f);
    p.pos = at;
    const float sp = lerp(k.emit.z, k.emit.w, rnd(seed + 11u)) * jet.w;
    const uint shape = uint(k.emit.x);
    float3 d;
    if (shape == 0u) {               // point: straight along the aim
        d = dir;
    } else if (shape == 2u) {        // sphere: anywhere
        d = cone_dir(dir, 3.14159265f, seed + 23u);
    } else if (shape == 3u) {        // disc: OUTWARD, round the aim
        // Square to the aim and lifted towards it by up to the half angle:
        // what a body slapping down on the ground throws, a ring rolling
        // out along the surface rather than a fountain. A cone round "up"
        // could only ever do the fountain.
        float3 up2 = abs(dir.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0);
        const float3 t = normalize(cross(up2, dir));
        const float3 b = cross(dir, t);
        const float ph = rnd(seed + 23u) * 6.2831853f;
        const float lift = rnd(seed + 29u) * k.emit.y;
        d = normalize((t * cos(ph) + b * sin(ph)) * cos(lift) + dir * sin(lift));
    } else {                         // cone
        d = cone_dir(dir, k.emit.y, seed + 23u);
    }
    p.vel = d * sp + jet.xyz;
    p.size = lerp(k.size_life.x, k.size_life.y, rnd(seed + 31u)) * scale;
    p.life = lerp(k.size_life.z, k.size_life.w, rnd(seed + 47u)) * span.w;
    p.life0 = p.life;
    // The cut travels with the particle, in the kind word's spare bits,
    // and so do the light group, the opacity and the DRAW MODE
    // (particle_common.hlsli has the word's whole bit map and says why).
    p.kind = kind | (uint(k.extra.z + 0.5f) << PT_CUT_SHIFT) |
             ((group & PT_GROUP_MASK) << PT_GROUP_SHIFT) |
             ((uint(saturate(k.colour.w) * float(PT_OPACITY_MASK) + 0.5f) &
               PT_OPACITY_MASK) << PT_OPACITY_SHIFT) |
             ((uint(k.bounce.w + 0.5f) & PT_MODE_MASK) << PT_MODE_SHIFT);
    p.seed = seed;
    // The kind colour travels with the particle: the draw has no root
    // slot to look it up (particle_common.hlsli says why).
    p.colour = pt_pack_rgb(k.colour.rgb);
    u_pool[index] = p;
}

// The request pass: what the CPU asked for this frame.
[numthreads(64, 1, 1)]
void cs_spawn(uint3 id : SV_DispatchThreadID) {
    const uint req = id.x / g_counts.y;
    const uint n = id.x % g_counts.y;
    if (req >= g_counts.x) return;
    const SpawnReq r = g_reqs[req];
    if (n >= uint(r.dir_count.w)) return;
    spawn_one(r.kind, r.pos_seed.xyz, r.dir_count.xyz,
              asuint(r.pos_seed.w) + n * 2654435761u, r.radius, r.group,
              r.size > 0.0f ? r.size : 1.0f, r.vel, r.span);
}

// The hit counter, cleared before anything can add to it.
[numthreads(1, 1, 1)]
void cs_hit_reset() { u_cursor[g_counts.w] = 0u; }

// ...and the pass that spawns from what cs_integrate recorded, AFTER it,
// with a barrier between: a particle written into a slot another thread is
// integrating would tear a store nothing makes atomic.
[numthreads(64, 1, 1)]
void cs_hit_spawn(uint3 id : SV_DispatchThreadID) {
    const uint h = id.x / kMaxHitSpawn;
    const uint n = id.x % kMaxHitSpawn;
    const uint have = min(u_cursor[g_counts.w], kMaxHits);
    if (h >= have) return;
    const HitEvent e = u_hits[h];
    const KindGpu k = g_kinds[e.kind];
    const uint want = uint(lerp(k.emit.z * 0.0f + k.hit.z, k.hit.w, rnd(e.seed + 5u)) + 0.5f);
    if (n >= min(max(want, 1u), kMaxHitSpawn)) return;
    // Off the surface it struck, so a puff does not start inside the rock.
    // Group 0: an on_hit burst is spawned here, from a collision the CPU
    // never saw, so it has no emitter group -- which is why the table
    // REFUSES a lighting kind as an on_hit target rather than letting one
    // light from a group it was never put in (particle_table.cpp).
    spawn_one(e.kind, e.pos + e.nrm * 0.05f, e.nrm, e.seed + n * 2654435761u, 0.0f, 0u, 1.0f,
              float4(0, 0, 0, 1), float4(0, 0, 0, 1));
}

// --- integrate --------------------------------------------------------------
[numthreads(64, 1, 1)]
void cs_integrate(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_counts.z) return;
    Particle p = u_pool[id.x];
    if (p.life <= 0.0f) return;
    // THE CPU OWNS THIS ONE (docs/adr-014 decision 1): it arrived already
    // stepped, by a rule that can see the flood's labels and the piece
    // BVH, neither of which this pass has. Stepping it again would be the
    // second copy of one truth.
    if (p.colour & PT_CPU_BIT) return;

    const float dt = g_dt_time.x;
    p.life -= dt;
    if (p.life <= 0.0f) { p.life = 0.0f; u_pool[id.x] = p; return; }

    const KindGpu k = g_kinds[pt_kind(p.kind)];
    const PtEnvRaw raw = sample_env(p.pos);
    const PtEnvParams prm = sim_params();

    // Wind acts THROUGH drag, which is what wind is: a kind with wind and
    // no drag feels nothing, and that is correct rather than an oversight.
    float3 air = float3(0, 0, 0);
    if (k.forces.w > 0.5f) air = pt_wind(prm, raw, p.pos.x, p.pos.y, p.pos.z);
    if (k.forces.y > 0.0f) {
        const float a = saturate(k.forces.y * dt);
        p.vel += (air - p.vel) * a;
    }
    if (k.forces.x > 0.5f) p.vel.y -= 9.81f * dt;
    if (k.forces.z != 0.0f) p.vel.y += k.forces.z * dt;
    // FLUTTER: a leaf does not fall straight down, it sheers from side to
    // side, and drag alone cannot do that -- drag only ever pulls a
    // particle towards the air's own motion. One more force module
    // (decision 3's closed vocabulary), not a fudge in the draw: it is an
    // acceleration like the others, so collision and the readback see the
    // path the eye does. Across the fall, at the particle's own rate and
    // phase, and only while it is actually falling.
    if (k.extra.x > 0.0f) {
        const float ph = rnd(p.seed + 211u) * 6.2831853f;
        const float rate = 2.2f + 2.6f * rnd(p.seed + 223u);
        const float t = (p.life0 - p.life) * rate + ph;
        // Across the way it is going, in the horizontal plane.
        float3 across = float3(-p.vel.z, 0.0f, p.vel.x);
        const float al = length(across);
        across = al > 1e-3f ? across / al : float3(1, 0, 0);
        p.vel += across * (k.extra.x * sin(t) * dt);
    }

    const float3 want = p.pos + p.vel * dt;

    const uint mode = uint(k.bounce.z);   // 0 none, 1 bounce, 2 stick, 3 die
    // THE SEA (ADR-026): a colliding particle that falls through the still
    // water's level ends there -- a splash's droplets, a spark, a chip,
    // blood -- with its on_hit, as on rock. Only crossing it from ABOVE:
    // water is every bit of air under sea level, and something thrown under
    // it (a kill in a flooded pit) has no surface to meet. Mean level, not
    // the waves': a drop vanishing a few centimetres into a trough's air or
    // a crest's water is not something the eye can follow.
    if (mode != 0u && g_dt_time.w > 0.5f && p.pos.y >= g_dt_time.z && want.y < g_dt_time.z) {
        if (k.hit.x >= 0.0f && (p.kind & PT_HIT_SPENT_BIT) == 0u && rnd(p.seed + 101u) < k.hit.y) {
            uint slot;
            InterlockedAdd(u_cursor[g_counts.w], 1u, slot);
            if (slot < kMaxHits) {
                HitEvent e;
                e.pos = float3(want.x, g_dt_time.z, want.z);
                e.kind = uint(k.hit.x);
                e.nrm = float3(0, 1, 0);
                e.seed = p.seed ^ (slot * 2654435761u);
                u_hits[slot] = e;
            }
        }
        p.life = 0.0f;
        u_pool[id.x] = p;
        return;
    }
    if (mode != 0u) {
        const PtEnvRaw there = sample_env(want);
        if (there.known > 0.5f && pt_solid(there.density)) {
            // `die` records its hit too, before it goes: a droplet that
            // bursts is exactly the case on_hit is for.
            if (mode == 3u) {
                if (k.hit.x >= 0.0f && rnd(p.seed + 101u) < k.hit.y) {
                    uint slot;
                    InterlockedAdd(u_cursor[g_counts.w], 1u, slot);
                    if (slot < kMaxHits) {
                        HitEvent e;
                        e.pos = want;
                        e.kind = uint(k.hit.x);
                        e.nrm = float3(0, 1, 0);
                        e.seed = p.seed ^ (slot * 2654435761u);
                        u_hits[slot] = e;
                    }
                }
                p.life = 0.0f; u_pool[id.x] = p; return;
            }
            // The surface normal from the occupancy's own gradient: the
            // same volume the hit was found in, so they cannot disagree.
            const float h = 1.0f;
            float3 n = float3(
                sample_env(want + float3(h, 0, 0)).density - sample_env(want - float3(h, 0, 0)).density,
                sample_env(want + float3(0, h, 0)).density - sample_env(want - float3(0, h, 0)).density,
                sample_env(want + float3(0, 0, h)).density - sample_env(want - float3(0, 0, h)).density);
            const float nl = length(n);
            // A fully carved cell has no gradient at all and normalize(0)
            // is NaN, which is the cave-shading trap in CLAUDE.md. Up is
            // the honest fallback for something falling.
            n = nl > 1e-6f ? -n / nl : float3(0, 1, 0);
            // What this kind owes another on landing (decision 3's on_hit):
            // a chip striking stone throws a puff, and the combination is
            // data rather than code. ONCE: a chip that has come to rest is
            // in contact every frame from then on, and the roll is a fixed
            // function of its seed, so an ungated hit was a dust FOUNTAIN
            // under every settled chip for as long as it lay there (42 live
            // puffs under 18 chips in --particle-burst, where the chance is
            // a quarter and a burst throws two to four).
            if (k.hit.x >= 0.0f && (p.kind & PT_HIT_SPENT_BIT) == 0u &&
                rnd(p.seed + 101u) < k.hit.y) {
                p.kind |= PT_HIT_SPENT_BIT;
                uint slot;
                InterlockedAdd(u_cursor[g_counts.w], 1u, slot);
                if (slot < kMaxHits) {
                    HitEvent e;
                    e.pos = want;
                    e.kind = uint(k.hit.x);
                    e.nrm = n;
                    e.seed = p.seed ^ (slot * 2654435761u);
                    u_hits[slot] = e;
                }
            }
            if (mode == 2u) {            // stick
                p.vel = float3(0, 0, 0);
            } else {                     // bounce
                const float vn = dot(p.vel, n);
                const float3 vt = p.vel - n * vn;
                p.vel = vt * saturate(1.0f - k.bounce.y) - n * vn * k.bounce.x;
            }
            u_pool[id.x] = p;            // held at the last good position
            return;
        }
    }
    p.pos = want;
    u_pool[id.x] = p;
}

// --- the light groups (ADR-008 decision 7) ----------------------------------
// One light per GROUP of live particles, at their centroid, with their
// lumens summed -- the glow mushrooms' pattern, which is one light for nine
// mushrooms dimming as they are picked. A spark shower is the same shape.
//
// THE REDUCTION IS HERE AND NOT ON THE CPU because the centroid and the
// live count are facts about the simulation, and the simulation is on the
// GPU. The alternative was for the CPU to model what its own bursts were
// doing from the emit times and the kind's life range -- a second copy of
// the simulation, free to drift from the first, which is this codebase's
// recurring bug and the reason environment.h is shared at all. One frame of
// latency on a light inside a shower that lives a second is nothing.
//
// One thread GROUP per group slot, each thread striding the kind's ring, so
// a kind with six groups walks its ring six times: a few thousand loads for
// the whole table, against keeping six lists the simulation would have to
// maintain.
groupshared float3 gs_sum[64];
groupshared uint   gs_n[64];

[numthreads(64, 1, 1)]
void cs_group_light(uint3 gid : SV_GroupID, uint t : SV_GroupThreadID) {
    const uint kind = gid.x;
    const uint local = gid.y;
    if (kind >= g_counts.w) return;
    const KindGpu k = g_kinds[kind];
    const uint groups = uint(k.slice.w);
    if (local >= groups) return;             // this kind casts no light
    const uint first = uint(k.slice.z);
    const uint begin = uint(k.slice.x);
    const uint ring = max(uint(k.slice.y), 1u);

    // `each`: one light per PARTICLE, the newest few, which decision 7 caps
    // at a handful. Found by walking back from the ring cursor on one
    // thread -- the ring is in spawn order, so back from the cursor IS
    // newest first -- and the table refuses an `each` kind a big budget so
    // that walk stays short.
    //
    // NOTE the shape of this: the `each` branch returns under a condition
    // every thread in the group agrees on (`mode`), and only THEN narrows
    // to one thread. Returning on `t` first and reaching the barriers
    // below on the other path is X4026 -- "thread sync operation must be
    // in non-varying flow control" -- because the compiler cannot prove
    // the threads that left were not going to sync.
    if (uint(k.extra.w + 0.5f) == 2u) {
        if (local == 0u && t == 0u) {
            const uint cur = u_cursor[kind];
            uint found = 0u;
            for (uint i = 0u; i < ring && found < groups; ++i) {
                if (i >= cur) break;         // the ring has not wrapped this far
                const Particle p = u_pool[begin + ((cur - 1u - i) % ring)];
                if (p.life <= 0.0f) continue;
                GroupLight g;
                g.centre = p.pos;
                g.alive = 1.0f;
                u_groups[first + found] = g;
                ++found;
            }
            for (uint j = found; j < groups; ++j) {
                GroupLight g;
                g.centre = float3(0, 0, 0);
                g.alive = 0.0f;
                u_groups[first + j] = g;
            }
        }
        return;
    }

    float3 sum = float3(0, 0, 0);
    uint n = 0u;
    for (uint i = t; i < ring; i += 64u) {
        const Particle p = u_pool[begin + i];
        if (p.life <= 0.0f) continue;
        if (pt_group(p.kind) != local) continue;
        sum += p.pos;
        ++n;
    }
    gs_sum[t] = sum;
    gs_n[t] = n;
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 32u; s > 0u; s >>= 1u) {
        if (t < s) { gs_sum[t] += gs_sum[t + s]; gs_n[t] += gs_n[t + s]; }
        GroupMemoryBarrierWithGroupSync();
    }
    if (t != 0u) return;
    const uint cnt = gs_n[0];
    GroupLight g;
    // A group with nothing live is written as nothing live, every frame:
    // the CPU reads this buffer whole and a stale entry would be a light
    // left burning where a shower went out.
    g.centre = cnt > 0u ? gs_sum[0] / float(cnt) : float3(0, 0, 0);
    g.alive = float(cnt);
    u_groups[first + local] = g;
}
