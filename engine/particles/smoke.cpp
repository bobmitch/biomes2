#include "engine/particles/smoke.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "engine/particles/environment.h"
#include "engine/particles/particle_sort.h"

namespace engine {
namespace {

// How often an element looks around. Decision 2's "clock": the rules do not
// need a frame's resolution -- a plume moves metres a second and the flood's
// cells are a metre -- and six solidity probes and six cache lookups an
// element are worth doing five times a second rather than sixty.
const float kThink = 0.2f;
// How hard it steers down the gradient once it is blocked. Not a speed: an
// acceleration, so drag still bounds it and the wind still carries it.
const float kEscape = 3.2f;
// How far the six probes reach. ONE METRE, because that is the flood's own
// cell: asking at half a metre asks the same cell twice and finds no
// gradient at all, which reads as "sealed" everywhere.
const float kProbe = 1.0f;
// PHASE 3's own numbers. How far up to look for a roof, how far a way
// out may be, and how many directions are tried: decision 3's "one ray
// asks is there a piece between me and the ceiling; a handful ask which
// way out of this room". Sixteen is a handful at the scale a room is:
// a 4 m room with a 1 m doorway subtends about a sixth of the azimuth,
// so sixteen directions find it from anywhere inside.
const float kRoof = 3.0f;
const float kOut = 7.0f;
const int   kOutRays = 16;

float frand(unsigned& s) {
    s = s * 1664525u + 1013904223u;
    return float((s >> 8) & 0xffffffu) * (1.0f / 16777216.0f);
}

}  // namespace

void SmokeField::configure(int kind, const particles::ParticleKind& row, unsigned packed_kind,
                           unsigned packed_colour) {
    kind_ = kind;
    row_ = row;
    packed_kind_ = packed_kind;
    // THE CPU BIT RIDES IN THE COLOUR, so `cs_integrate` skips what is
    // already stepped. Set once here rather than per element: every record
    // this class writes is CPU-owned by construction.
    packed_colour_ = packed_colour | PT_CPU_BIT;
    budget_ = size_t((std::max)(1, row.budget));
}

void SmokeField::emit(const float pos[3], float radius, float scale, int count, unsigned seed) {
    if (kind_ < 0) return;
    for (int i = 0; i < count; ++i) {
        // THE OLDEST GOES, which is the ring's own rule (ADR-008): a kind
        // over its cap drops the oldest, and keeping that here means the
        // budget means the same thing on both sides of the handover.
        if (el_.size() >= budget_) {
            el_.erase(el_.begin());
            think_.erase(think_.begin());
            esc_.erase(esc_.begin(), esc_.begin() + 3);
        }
        unsigned s = seed + unsigned(i) * 2654435761u + unsigned(el_.size()) * 40503u;
        Element e = {};
        // A disc at the origin, and a cone upward: the row's own emit, read
        // here rather than on the GPU because this kind never reaches the
        // spawn pass.
        const float a = frand(s) * 6.2831853f;
        const float r = radius * std::sqrt(frand(s));
        e.pos[0] = pos[0] + std::cos(a) * r;
        e.pos[1] = pos[1];
        e.pos[2] = pos[2] + std::sin(a) * r;
        const float half = row_.emit.half_angle_deg * 3.14159265f / 180.0f;
        const float ca = std::cos(half);
        const float cz = 1.0f - frand(s) * (1.0f - ca);
        const float sr = std::sqrt((std::max)(0.0f, 1.0f - cz * cz));
        const float pa = frand(s) * 6.2831853f;
        const float sp = row_.emit.speed.lo +
                         (row_.emit.speed.hi - row_.emit.speed.lo) * frand(s);
        e.vel[0] = std::cos(pa) * sr * sp;
        e.vel[1] = cz * sp;
        e.vel[2] = std::sin(pa) * sr * sp;
        e.life0 = row_.life_s.lo + (row_.life_s.hi - row_.life_s.lo) * frand(s);
        e.life = e.life0;
        e.size = (row_.size_m.lo + (row_.size_m.hi - row_.size_m.lo) * frand(s)) * scale;
        e.kind = packed_kind_;
        e.colour = packed_colour_;
        e.seed = s;
        el_.push_back(e);
        think_.push_back(0.0f);          // look around on the first tick
        under_.push_back(0);
        esc_.insert(esc_.end(), 3, 0.0f);
    }
}

void SmokeField::step(float dt, const Env& env) {
    static const bool dbg_ = std::getenv("BIOMES_SMOKE_DBG") != nullptr;
    blocked_ = 0;
    roofed_ = 0;
    sealed_ = 0;
    if (kind_ < 0 || dt <= 0.0f) return;
    const float drag = (std::max)(row_.drag, 0.0f);
    const float buoy = row_.buoyancy;
    const unsigned char kNo = env.no_sky;

    for (size_t i = 0; i < el_.size();) {
        Element& e = el_[i];
        e.life -= dt;
        if (e.life <= 0.0f) {
            // A CLOCK: it expires where it stands, whatever it was doing.
            // Decision 4 -- this is what makes a sealed room terminate
            // without a density field to settle.
            el_[i] = el_.back(); el_.pop_back();
            think_[i] = think_.back(); think_.pop_back();
            under_[i] = under_.back(); under_.pop_back();
            for (int k = 0; k < 3; ++k) esc_[i * 3 + k] = esc_[(el_.size()) * 3 + k];
            esc_.resize(el_.size() * 3);
            continue;
        }

        // --- the think tick: WHICH RULE IS THIS ELEMENT UNDER? ------------
        think_[i] -= dt;
        if (think_[i] <= 0.0f) {
            think_[i] = kThink;
            float* esc = &esc_[i * 3];
            esc[0] = esc[1] = esc[2] = 0.0f;
            // --- UNDER SOMETHING BUILT? (phase 3) ---------------------
            // Asked FIRST, because the flood cannot answer it: a hut
            // stands in the open, so the air inside it reads 0 -- open
            // sky straight above -- and the terrain rule would send the
            // plume happily up through the roof. The pieces are rays.
            bool roofed = false;
            under_[i] = 0;
            if (dbg_ && i == 0)
                std::fprintf(stderr, "smoke tick at (%.2f %.2f %.2f) piece_fn %d\n",
                             double(e.pos[0]), double(e.pos[1]), double(e.pos[2]),
                             env.piece_blocked ? 1 : 0);
            if (env.piece_blocked) {
                const float up[3] = {e.pos[0], e.pos[1] + kRoof, e.pos[2]};
                roofed = env.piece_blocked(e.pos, up);
            }
            if (roofed) {
                // WHICH WAY OUT OF THIS ROOM. Sixteen directions, and
                // the ones that reach `kOut` without meeting a piece
                // are ways out; their mean is the way the plume goes.
                // Slightly DOWNWARD on average, because a doorway is
                // below the roof that is holding the smoke in, and a
                // set biased upward finds only the ceiling.
                // A WAY OUT IS WIDER THAN A SEAM, and that is the whole
                // of this rule. Where two walls meet at a corner their
                // boxes share an edge exactly, and a ray along the
                // diagonal threads it: one direction in sixteen reads
                // as open from inside a SEALED hut, and the plume
                // steers into the corner and leaves. A doorway two
                // metres wide at three metres subtends a quarter of a
                // turn -- three or four of sixteen -- so a direction
                // counts only if a NEIGHBOUR is clear too. A seam has
                // no neighbours; a doorway has several.
                bool clear[kOutRays];
                for (int r = 0; r < kOutRays; ++r) {
                    const float a2 = float(r) * (6.2831853f / float(kOutRays));
                    // ONE lift for every ray, slightly down: neighbours
                    // have to be comparable for the rule above to mean
                    // anything, and a doorway is below the roof that is
                    // holding the smoke in.
                    float d3[3] = {std::cos(a2), -0.08f, std::sin(a2)};
                    const float L0 = std::sqrt(d3[0] * d3[0] + d3[1] * d3[1] + d3[2] * d3[2]);
                    for (int k = 0; k < 3; ++k) d3[k] /= L0;
                    const float to[3] = {e.pos[0] + d3[0] * kOut,
                                         e.pos[1] + d3[1] * kOut,
                                         e.pos[2] + d3[2] * kOut};
                    clear[r] = !env.piece_blocked(e.pos, to) &&
                               !(env.solid && env.solid(to[0], to[1], to[2]));
                }
                float sum[3] = {0, 0, 0};
                int found = 0;
                for (int r = 0; r < kOutRays; ++r) {
                    if (!clear[r]) continue;
                    const int lo = (r + kOutRays - 1) % kOutRays, hi = (r + 1) % kOutRays;
                    if (!clear[lo] && !clear[hi]) continue;   // a seam, not a door
                    const float a2 = float(r) * (6.2831853f / float(kOutRays));
                    sum[0] += std::cos(a2); sum[2] += std::sin(a2);
                    ++found;
                }
                const float SL = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] +
                                           sum[2] * sum[2]);
                if (found && SL > 1e-3f)
                    for (int k = 0; k < 3; ++k) esc[k] = sum[k] / SL;
                // Nothing got out: SEALED. `esc` stays zero and the
                // element fills the room and expires on its clock,
                // which is decisions 2 and 4 together.
                ++roofed_;
                under_[i] = 1;
                if (dbg_ && i == 0)
                    std::fprintf(stderr, "smoke ROOFED at (%.2f %.2f %.2f) ways out %d esc (%5.2f %5.2f %5.2f)\n",
                                 double(e.pos[0]), double(e.pos[1]), double(e.pos[2]), found,
                                 double(esc[0]), double(esc[1]), double(esc[2]));
            }
            const unsigned char here =
                roofed ? 0 : (env.sky ? env.sky(e.pos[0], e.pos[1], e.pos[2]) : 0);
            // 0 is "the sky is straight up from here" -- the element is in
            // air, so it cannot be the flood's other 0, which is rock.
            // Nothing to escape from: RISE.
            // `here` is forced to 0 when the room rule answered, so the
            // terrain branch below is skipped: a built roof and a cave
            // roof are different questions and the building's answer
            // wins where there is one.
            if (here != 0) {
                // A SOLID NEIGHBOUR IS `PT_NO_SKY`, NOT ZERO, and this is
                // the one thing that would silently invert the rule. The
                // flood stores 0 for rock AND for a cell with open sky
                // above it, so passing a rock neighbour's 0 straight
                // through would read as "the sky is THAT way" and steer
                // smoke into the wall. `pt_escape_dir` already drops a
                // neighbour at PT_NO_SKY -- "no way out this way" -- so
                // that is what a wall is told to be.
                float d[6];
                static const float off[6][3] = {{-kProbe, 0, 0}, {kProbe, 0, 0},
                                                {0, -kProbe, 0}, {0, kProbe, 0},
                                                {0, 0, -kProbe}, {0, 0, kProbe}};
                for (int k = 0; k < 6; ++k) {
                    const float nx = e.pos[0] + off[k][0];
                    const float ny = e.pos[1] + off[k][1];
                    const float nz = e.pos[2] + off[k][2];
                    if (env.solid && env.solid(nx, ny, nz)) { d[k] = PT_NO_SKY; continue; }
                    const unsigned char s = env.sky ? env.sky(nx, ny, nz) : 0;
                    d[k] = s >= kNo ? PT_NO_SKY : float(s);
                }
                pt_float3 dir = pt_mk3(0.0f, 0.0f, 0.0f);
                const bool got = pt_escape_dir(d[0], d[1], d[2], d[3], d[4], d[5],
                                               here >= kNo ? PT_NO_SKY : float(here), dir);
                if (got) { esc[0] = dir.x; esc[1] = dir.y; esc[2] = dir.z; }
                // BIOMES_SMOKE_DBG=1: what one element actually sees. Two
                // rounds of tuning this were guesses about a gradient
                // nothing printed.
                if (dbg_ && i == 0)
                    std::fprintf(stderr, "smoke here=%3d  -x %3.0f +x %3.0f  -y %3.0f +y %3.0f  -z %3.0f +z %3.0f  esc (%5.2f %5.2f %5.2f)\n",
                                 int(here), d[0], d[1], d[2], d[3], d[4], d[5],
                                 double(esc[0]), double(esc[1]), double(esc[2]));
            }
        }
        const float* esc = &esc_[i * 3];
        const bool steering = esc[0] != 0.0f || esc[1] != 0.0f || esc[2] != 0.0f;
        if (steering) ++blocked_;

        // --- the forces ---------------------------------------------------
        // SHELTERED BY WHAT IS BUILT, as the flood shelters it from a
        // cave roof. Without this the open wind blows through a hut --
        // the air inside one reads as open sky, because it IS under open
        // sky -- and 7.6 m/s of drag drives every element at the walls
        // whatever the escape rule has decided.
        float air[3] = {0, 0, 0};
        if (env.wind && !under_[i]) env.wind(e.pos[0], e.pos[1], e.pos[2], air);
        const float a = (std::min)(1.0f, drag * dt);
        for (int k = 0; k < 3; ++k) e.vel[k] += (air[k] - e.vel[k]) * a;
        // RISE WHILE IT CAN -- decision 2's first word, and the `while it
        // can` is load-bearing. Buoyancy that keeps pushing after the
        // element is blocked pins it against the roof, and a dug roof is
        // SCALLOPED (a chain of spheres), so a pinned element sits in a
        // hollow where the step along the tunnel lands in rock: it
        // steered correctly down a correct gradient and travelled two
        // metres in thirty seconds. Once there is a way out, buoyancy
        // applies only as far as that way goes UP.
        e.vel[1] += buoy * dt * (steering ? (std::max)(0.0f, esc[1]) : 1.0f);
        if (steering) for (int k = 0; k < 3; ++k) e.vel[k] += esc[k] * kEscape * dt;

        // --- and it does not go through the rock ---------------------------
        // Axis at a time: the component that would enter solid is dropped
        // and its velocity with it, which is collide-and-slide at its
        // crudest and is exactly the behaviour wanted -- a plume that meets
        // a ceiling stops rising and spreads along it, which is what makes
        // the gradient the only way out.
        bool hit_up = false;
        for (int k = 0; k < 3; ++k) {
            float next[3] = {e.pos[0], e.pos[1], e.pos[2]};
            next[k] += e.vel[k] * dt;
            // A SEGMENT against the pieces and a POINT against the
            // terrain, and the difference is the wall's thickness: rock
            // is metres thick and a point test cannot miss it, where a
            // PIECE is 0.12 m and an element crossing 5-10 cm a frame
            // would tunnel through one often enough to matter. Decision
            // 3's rays again, and the BVH is already built.
            const bool into_rock = env.solid && env.solid(next[0], next[1], next[2]);
            // REACHING A LITTLE PAST THE DESTINATION, because abutting
            // boxes meet edge to edge and a segment that STOPS at the
            // seam slips between them. An element pinned against a wall
            // and rising leaves exactly where the lid's rim meets the
            // wall's top, which is a measure-zero gap it finds reliably
            // because it is sliding along the plane that contains it.
            // 0.2 m is under a piece's own thickness, so nothing is
            // blocked that is not about to be.
            float far3[3] = {next[0], next[1], next[2]};
            {
                float d4[3] = {next[0] - e.pos[0], next[1] - e.pos[1], next[2] - e.pos[2]};
                const float L4 = std::sqrt(d4[0] * d4[0] + d4[1] * d4[1] + d4[2] * d4[2]);
                if (L4 > 1e-6f)
                    for (int q = 0; q < 3; ++q) far3[q] = next[q] + d4[q] / L4 * 0.2f;
            }
            const bool into_piece = !into_rock && env.piece_blocked &&
                                    env.piece_blocked(e.pos, far3);
            if (into_rock || into_piece) {
                if (k == 1 && e.vel[1] > 0.0f) hit_up = true;
                e.vel[k] = 0.0f;
            } else {
                e.pos[k] = next[k];
            }
        }
        // Under a ceiling with nowhere to go: SEALED, which decision 2
        // calls filling and decision 4 says ends on the clock.
        if (hit_up && !steering) ++sealed_;
        ++i;
    }
}

}  // namespace engine
