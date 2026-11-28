#ifndef ENGINE_PARTICLE_COMMON_HLSLI
#define ENGINE_PARTICLE_COMMON_HLSLI
// What the simulation and the draw both need: the pool's element, and the
// colour packed into it.
//
// The colour is PACKED AT SPAWN rather than looked up when drawing, because
// the draw runs on the TERRAIN's root signature (as the rocks, mushrooms
// and forage do) and that gives one root SRV, which the pool itself takes.
// A second buffer for the kinds would need a root slot there is no room
// for; ten bits a channel in the spare word costs nothing and is far more
// precision than a speck of debris can show.

struct Particle {
    float3 pos;  float life;    // seconds left; <= 0 is a dead slot
    float3 vel;  float size;    // metres across
    uint   kind; float life0;   // life at birth, for the fade
    uint   seed; uint  colour;  // 10:10:10 linear rgb, and bit 30 the draw mode
};

uint pt_pack_rgb(float3 c) {
    const uint3 q = uint3(saturate(c) * 1023.0f + 0.5f);
    return q.x | (q.y << 10) | (q.z << 20);
}

// Bit 30 of the colour word: additive rather than cutout. The draw needs
// the kind's mode and has no kind buffer to read it from (the pool takes
// the one root SRV), and thirty bits of colour leave two spare, so it
// travels with the particle like the colour does.
#define PT_ADDITIVE_BIT 0x40000000u

float3 pt_unpack_rgb(uint v) {
    return float3(float(v & 1023u), float((v >> 10) & 1023u),
                  float((v >> 20) & 1023u)) * (1.0f / 1023.0f);
}

// A collision that owes another kind a burst (ADR-008 decision 3's
// `on_hit`). cs_integrate appends one; a LATER pass spawns from it, with a
// barrier between, because a thread writing a particle into a slot that
// another thread is integrating would tear a 48-byte store that nothing
// makes atomic.
struct HitEvent {
    float3 pos;  uint kind;   // the kind to spawn, already resolved
    float3 nrm;  uint seed;
};

#endif
