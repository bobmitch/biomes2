#ifndef ENGINE_PARTICLES_PARTICLE_SORT_H
#define ENGINE_PARTICLES_PARTICLE_SORT_H
// ---------------------------------------------------------------------------
// The translucent layer's sort size, in ONE place, because the shader and the
// loader must agree about it exactly: the shader's groupshared array is this
// big, and the loader refuses a table whose translucent budgets could put
// more than this many elements on screen at once.
//
// Plain #defines rather than two constants, so C++ and HLSL read the same
// text -- the trick water_wave.h and environment.h use, in its smallest
// possible form.
//
// WHY A CAP AT ALL (docs/adr-013 decision 2). The sort is ONE WORKGROUP,
// bitonic, in groupshared. Past a single workgroup that becomes a
// multi-dispatch ping-pong, which is a different and much larger piece of
// work -- so the limit is a DECISION, written down and refused at load,
// rather than a number someone discovers later as a glitch.
//
// 1024 threads is the most a D3D12 thread group may have, and a bitonic
// sort gives each thread two slots, so 2048 is the largest single-workgroup
// sort there is. A translucent element is LARGE AND FEW by ADR-014 decision
// 1 -- tens per emitter -- so 2048 is dozens of plumes in frame at once.
// ---------------------------------------------------------------------------

#define kTransSortThreads 1024
#define kTransSortN       2048

// HOW MANY FIRES CAN LIGHT A PLUME AT ONCE (ADR-013 decision 5). Four,
// because the inverse square makes a fifth worthless long before a camp
// has five fires in one view -- which is decision 5's own argument for
// constants over the cluster list. Shared so the two sides of
// TransConstants cannot disagree; the struct static_asserts its size.
#define kTransEmitters 4

// THE POOL'S BIT MAP, shared by C++ and HLSL. It was HLSL-only, which
// was enough while only the shaders packed a particle; ADR-014 gives
// smoke a kind the CPU fills in, and a second copy of this packing is
// exactly the drift that would put a kind in the wrong draw pass with
// nothing to say so. particle_common.hlsli still carries the MAP and
// the prose; these are only the numbers.
#define PT_MODE_SHIFT 28u
#define PT_MODE_MASK  7u
#define PT_MODE_CUTOUT      0u
#define PT_MODE_ADDITIVE    1u
#define PT_MODE_CLOUD       2u
#define PT_MODE_FLAME       3u   // drawn in the ADDITIVE pass, shaped as a flame
#define PT_MODE_TRANSLUCENT 4u
#define PT_MODE_GLINT       5u   // drawn in the ADDITIVE pass: a pick-up cue (ADR-019)
#define PT_MODE_SPRAY       6u   // soft cards of torn water in a pass of their own (bow spray)
#define PT_HIT_SPENT_BIT 0x80000000u
#define PT_KIND_MASK  0x0000ffffu
#define PT_CUT_SHIFT  16u
#define PT_CUT_DISC      0u
#define PT_CUT_TRIANGLE  1u
#define PT_CUT_DROP      2u
#define PT_GROUP_SHIFT 19u
#define PT_GROUP_MASK  7u
#define PT_OPACITY_SHIFT 22u
#define PT_OPACITY_MASK  63u

// THE CPU OWNS THIS ELEMENT (docs/adr-014 decision 1). Bit 31 of the
// COLOUR word, which `pt_unpack_rgb` masks off and which has been free
// since the draw mode moved to the kind word. `cs_integrate` steps
// everything else and leaves these alone: smoke's behaviour runs on the
// CPU, which hands over finished records each frame, and stepping them
// again here would be the second copy of one truth that decision 1
// exists to prevent.
//
// Per PARTICLE and not per kind, because every float of KindGpu is
// spoken for -- and it is the records that must not be stepped, which
// is what this says.
#define PT_CPU_BIT 0x80000000u


#endif  // ENGINE_PARTICLES_PARTICLE_SORT_H
