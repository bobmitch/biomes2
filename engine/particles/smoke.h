#pragma once
// ---------------------------------------------------------------------------
// SMOKE'S BEHAVIOUR, ON THE CPU (docs/adr-014, phase 2).
//
// ADR-014 decision 1: a smoke element is LARGE AND FEW -- tens per fire,
// metres across -- and the first consequence is that its behaviour runs
// HERE, "where the BVH, the sky-access labels and the piece map already
// live. No readback, no GPU behaviour pass, no simulation grid, nothing to
// keep in step between two copies of one truth."
//
// So this class owns the elements outright. Each frame it steps them and
// hands the finished records to `Particles::write_cpu_slice`, which copies
// them into the kind's own ring; the GPU draws them like any other
// particle and `cs_integrate` leaves them alone (PT_CPU_BIT). The sort,
// the group shadows and the six-way bake never learn that anything is
// different about this kind.
//
// DECISION 2 IS THE WHOLE SIMULATION, three rules and a clock:
//
//   RISE     while it can -- buoyancy against drag, carried sideways by
//            `pt_wind`, the same gust field the grass bends in.
//   BLOCKED  follow `pt_escape_dir`, the gradient of distance-to-sky. Under
//            a roof that runs along the ceiling towards the opening and out
//            of it, because that genuinely IS the shortest path through air
//            to the sky.
//   SEALED   no gradient: fill, and expire on the clock where it stands.
//
// There is no pressure, no inter-element force, no divergence and no
// projection. "Rise, then fill, then find the way out" is the behaviour
// wanted, and the flood already answers the third part exactly.
//
// THE ENVIRONMENT COMES IN AS CALLBACKS, so this file knows nothing about
// the renderer, the near field or worldgen -- the same line `TreeFelling`
// keeps against `engine/build`. Phase 3 adds the pieces by handing it a
// second `solid` that also asks the BVH; nothing else here changes.
// ---------------------------------------------------------------------------
#include <functional>
#include <vector>

#include "engine/particles/particle_table.h"

namespace engine {

class SmokeField {
public:
    // What one element is. Laid out to match the GPU's Particle exactly
    // (particle_common.hlsli), so handing the slice over is a memcpy.
    struct Element {
        float pos[3];  float life;
        float vel[3];  float size;
        unsigned kind; float life0;
        unsigned seed; unsigned colour;
    };

    // How the world answers. `sky` is metres to the open sky by path at a
    // point, `no_sky` for sealed / past the reach / not yet known; `solid`
    // is whether a point is inside rock or anything else that blocks.
    struct Env {
        std::function<unsigned char(float, float, float)> sky;
        std::function<bool(float, float, float)> solid;
        // The air's own motion at a point: the shared gust field, which is
        // what makes a gust cross the meadow, the sward and the plume
        // together (ADR-008's context, and decision 2 here).
        std::function<void(float, float, float, float[3])> wind;
        unsigned char no_sky = 255;
    };

    void configure(int kind, const particles::ParticleKind& row, unsigned packed_kind,
                   unsigned packed_colour);
    bool ready() const { return kind_ >= 0; }
    int  kind() const { return kind_; }

    // A burst at `pos`, scattered over `radius`, `scale` on the row's size.
    void emit(const float pos[3], float radius, float scale, int count, unsigned seed);
    void step(float dt, const Env& env);
    void clear() { el_.clear(); }

    const std::vector<Element>& elements() const { return el_; }
    size_t size() const { return el_.size(); }
    // How many are currently steering by the gradient rather than rising,
    // and how many found none at all: the guard's window into the rules,
    // and the shot report's line.
    int blocked() const { return blocked_; }
    int sealed() const { return sealed_; }

private:
    int kind_ = -1;
    unsigned packed_kind_ = 0, packed_colour_ = 0;
    particles::ParticleKind row_;
    size_t budget_ = 0;
    std::vector<Element> el_;
    std::vector<float> think_;   // seconds until this element looks around
    std::vector<float> esc_;     // the escape direction it last found, 3 each
    int blocked_ = 0, sealed_ = 0;
};

}  // namespace engine
