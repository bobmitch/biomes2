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

// The top TWO bits of the colour word are the draw mode: 0 cutout, 1
// additive, 2 cloud. The draw needs the kind's mode and has no kind buffer
// to read it from (the pool takes the one root SRV), and thirty bits of
// colour leave exactly two spare, so the mode travels with the particle as
// the colour does.
#define PT_MODE_SHIFT 30u
#define PT_MODE_CUTOUT   0u
#define PT_MODE_ADDITIVE 1u
#define PT_MODE_CLOUD    2u
#define PT_MODE_FLAME    3u   // drawn in the ADDITIVE pass, shaped as a flame
uint pt_mode(uint colour) { return colour >> PT_MODE_SHIFT; }

// ...which left nowhere in the colour word for "this particle has already
// spent its on_hit", so that rides in the top bit of the KIND word, where
// a table of five rows leaves thirty-one bits unused. Read a kind through
// pt_kind(), never raw.
//
// It exists because a chip that comes to rest is in contact EVERY FRAME --
// cs_integrate holds it at its last good position and the next step still
// wants to enter the rock -- and the roll is a fixed function of the seed,
// so without this one chip threw a fresh puff per frame for as long as it
// lay there: 42 live puffs under 18 chips where the chance is a quarter
// and a burst is two to four. A chip striking stone throws A puff.
#define PT_HIT_SPENT_BIT 0x80000000u

// ...and the CUT -- what shape a cutout speck is cut to -- rides in the
// same word, for the same reason the draw mode rides in the colour: the
// draw has one root SRV and the pool takes it, so there is no kind table
// to look anything up in. A table of a handful of rows needs sixteen bits
// at the very most, which leaves the rest of the word free.
#define PT_KIND_MASK  0x0000ffffu
#define PT_CUT_SHIFT  16u
#define PT_CUT_DISC      0u
#define PT_CUT_TRIANGLE  1u
uint pt_kind(uint kind) { return kind & PT_KIND_MASK; }
uint pt_cut(uint kind) { return (kind >> PT_CUT_SHIFT) & 7u; }

// ...and the GROUP, three more bits of the same word (ADR-008 decision 7).
// A lighting kind's live particles are reduced to ONE light per group, and
// a group is an EMITTER: two campfires throwing the same `spark` row want a
// light apiece, where one centroid over the whole kind would hang in the air
// between them. The CPU picks the group when it queues the burst -- it knows
// where the emitter is, which is the thing being grouped -- so the index
// only has to travel with the particle, as the cut and the colour do.
// It is LOCAL to the kind (0..light.max_lights-1); the CPU adds the kind's
// own first slot to reach the group buffer.
#define PT_GROUP_SHIFT 19u
#define PT_GROUP_MASK  7u
uint pt_group(uint kind) { return (kind >> PT_GROUP_SHIFT) & PT_GROUP_MASK; }

// What the reduction writes, one per group slot: where the live particles
// are and how many there are. The CPU turns that into lumens (the row's
// per-particle figure, summed and capped) and a position, one frame late,
// which is nothing for a shower that lives a second.
struct GroupLight {
    float3 centre;  float alive;
};

// ...and HOW THICK a cloud mote is, six more bits of the same word, for
// exactly the reason the cut and the group are there: the draw has one
// root SRV and the pool takes it, so there is no kind table to read.
//
// It has to be per kind and cannot be one constant, which is what it was.
// A cloud is visible only because its motes OVERLAP -- a mote spends a
// SHARE of its pixels (decision 13) -- so the share that makes an axe
// chip's puff read at arm's length is not the share that makes a tree's
// landing cloud read at ten metres: the first has forty motes nine deep
// in a 16 cm ball, the second a hundred and fifty over half a metre and
// much further off. One constant at the close puff's value left every
// landing cloud invisible with 852 motes alive and in frame, and raising
// it took the close puff to the 97% opaque that was rejected when it was
// measured. Six bits is 1/63, which is finer than the eye can hold.
#define PT_OPACITY_SHIFT 22u
#define PT_OPACITY_MASK  63u
float pt_opacity(uint kind) {
    return float((kind >> PT_OPACITY_SHIFT) & PT_OPACITY_MASK) * (1.0f / 63.0f);
}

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
