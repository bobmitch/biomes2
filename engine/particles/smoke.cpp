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
        esc_.insert(esc_.end(), 3, 0.0f);
    }
}

void SmokeField::step(float dt, const Env& env) {
    static const bool dbg_ = std::getenv("BIOMES_SMOKE_DBG") != nullptr;
    blocked_ = 0;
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
            const unsigned char here = env.sky ? env.sky(e.pos[0], e.pos[1], e.pos[2]) : 0;
            // 0 is "the sky is straight up from here" -- the element is in
            // air, so it cannot be the flood's other 0, which is rock.
            // Nothing to escape from: RISE.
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
        float air[3] = {0, 0, 0};
        if (env.wind) env.wind(e.pos[0], e.pos[1], e.pos[2], air);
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
            if (env.solid && env.solid(next[0], next[1], next[2])) {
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
