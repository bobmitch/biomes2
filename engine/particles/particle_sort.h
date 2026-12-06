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

#endif  // ENGINE_PARTICLES_PARTICLE_SORT_H
