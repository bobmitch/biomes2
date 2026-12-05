#ifndef ENGINE_BUILD_BUILD_BVH_H
#define ENGINE_BUILD_BUILD_BVH_H
// ---------------------------------------------------------------------------
// EVERY GI BOX THE BUILDING LAYER HAS, IN A TREE.
//
// The surface cache (docs/adr-012) traces rays against the pieces' own
// oriented boxes, and until this they were GATHERED PER PIECE: the 512
// nearest within `kMaxBoxes` of the piece being traced, and every ray then
// tested against every one of them in turn. That is fine for a 24-piece hut
// and it is not what people build. Measured on 4,000 pieces (--build-stress):
// 15,984 of 16,000 traces hit the 512 cap, so most of a real build was traced
// against a truncated room, and one batch cost +22.09 ms.
//
// WHY A BVH AND NOT A GRID. The obvious alternative is a uniform grid on the
// 8 m build cells, which the map already has. It is the density that rules it
// out: a tower is one cell with hundreds of pieces in it and a sprawl is
// hundreds of cells with three, and a grid is wrong at both ends. A BVH does
// not care -- its depth follows the COUNT, not the extent -- and the box
// count is about to grow again, since detailed geometry reaches the lighting
// as several boxes a piece (a window is already four).
//
// NOT HARDWARE RAY TRACING. DXR was in this engine and was removed (tag
// `rt-last`) for its cost and its BLAS upkeep; a box BVH covers everything
// this layer plans, costs no acceleration structure to maintain beyond this
// array, and traverses identically on the CPU and the GPU -- which is the
// property that lets --build-test check the GPU's answers against a brute
// force scan.
//
// FULL REBUILD, NO REFIT. A piece placed or taken away rebuilds the whole
// tree, at most once a frame (the generation is what says it is stale, so a
// load placing ten thousand pieces is ONE rebuild and not ten thousand). The
// measurement that allows it is in CLAUDE.md: 4,000 pieces is well under a
// millisecond, which is less than the placement itself costs.
//
// Presentation only: no hash, no save. Rebuilt from the piece list.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <vector>

#include "engine/build/structures.h"

namespace engine {
namespace build {

// A NODE, 32 BYTES, MIRRORED IN build_lightmap.hlsl as two float4.
//
// STACKLESS, with an ESCAPE INDEX. The textbook traversal keeps a small
// stack, and CLAUDE.md's own trap forbids it here: "never index a shader's
// local array by a value known only at run time" -- FXC puts such an array in
// `dcl_indexableTemp`, which on this GPU is scratch memory, and a traversal
// stack is dynamically indexed by construction. The alternative is a stack in
// groupshared, 64 lanes deep, which costs occupancy in a kernel that already
// holds three groupshared arrays. So the tree is THREADED instead: the
// children of an inner node are laid out depth first, so the near child is
// always the next node in the array, and every node carries the index to jump
// to when it is MISSED. Traversal is one index and a while loop.
//
// WHAT THAT COSTS is the ordering: a stacked traversal visits the nearer
// child first and so shrinks its `t` bound sooner. Here the bound still
// shrinks (every box hit tightens it, and the node test uses it), just later.
// The measurement is in CLAUDE.md.
struct BvhNode {
    float lo[3];
    uint32_t first;    // a leaf: the first box index. An inner node: unused.
    float hi[3];
    // count in the low 8 bits (0 = an inner node, whose near child is i + 1),
    // the ESCAPE index in the high 24 -- where to go when this node is missed,
    // and where a leaf goes when it is done. kBvhEnd ends the walk.
    uint32_t meta;
};
static const uint32_t kBvhEnd = 0xFFFFFFu;
static const uint32_t kBvhLeaf = 4;   // the most boxes in one leaf

class BuildBvh {
public:
    // THE CAP, and it is counted rather than clamped in silence (ADR-010
    // decision 12). 65,536 boxes is six times the 10,000 pieces the whole
    // design is shaped by, and past it the furthest from the tree's own
    // centre are left out and `overflow()` says how many.
    static const size_t kMaxBoxes = 1u << 16;

    // Rebuild from the piece map. Cheap to call when nothing changed: it
    // watches the map's own generation, which every writer bumps, and the
    // SOURCE too -- the save round trip and --build-test both make a second
    // Structures, and a generation that happened to match would leave the
    // tree describing the wrong one in silence (the lightmap's allocator
    // learned this the same way).
    void rebuild(const Structures& s, bool force = false);
    bool stale(const Structures& s) const { return &s != src_ || s.generation() != gen_; }

    const std::vector<Structures::Box>& boxes() const { return box_; }
    const std::vector<BvhNode>& nodes() const { return node_; }
    size_t leaves() const { return leaves_; }
    int depth() const { return depth_; }
    size_t overflow() const { return overflow_; }
    double last_build_ms() const { return build_ms_; }
    uint64_t generation() const { return gen_; }
    // How many ray-box tests the last CPU query did, and how many nodes it
    // visited: what --build-test and --build-stress report, and the only
    // honest way to say the tree is doing anything.
    size_t last_tests() const { return tests_; }
    void reset_tests() const { tests_ = 0; }
    size_t bytes() const {
        return node_.size() * sizeof(BvhNode) + box_.size() * sizeof(Structures::Box);
    }

    // --- the queries, which the HLSL mirrors ------------------------------
    // THE NEAREST BOX A RAY ENTERS, within `tmax`, and which slab of it the
    // ray came in through (bg_ray_t_face's own numbering). -1 and `tmax` if
    // there is none. `tmax` goes in as the ray's own bound -- the ground, or
    // kBgReach -- and comes back as the hit.
    int nearest(const float p[3], const float d[3], float& tmax, int& face) const;
    // IS ANYTHING ENTERED BEFORE `tmax`? The same walk without the ordering,
    // for a visibility ray: `skip` is a box index the test ignores, which is
    // how a light inside its own piece is not occluded by it (-1 for none).
    bool occluded(const float p[3], const float d[3], float tmax, int skip = -1) const;
    // EVERY BOX WHOSE WORLD AABB HOLDS THE POINT, appended. What the escape
    // asks: a sample point lands inside a wall now and then, and a point
    // inside a box has every ray hit it.
    void at_point(const float p[3], std::vector<uint32_t>& out) const;
    // Every box whose world AABB meets the sphere, appended. The gather the
    // CPU's emitter list still wants.
    void in_sphere(const float p[3], float r, std::vector<uint32_t>& out) const;

    // A BRUTE FORCE SCAN over the same boxes, for --build-test: the tree is
    // only worth anything if it finds what this finds.
    int nearest_brute(const float p[3], const float d[3], float& tmax, int& face) const;

private:
    // One box against one ray, in the box's own frame: the leaf's whole job,
    // and written once so the tree and the brute force cannot drift apart.
    float box_entry(size_t i, const float p[3], const float d[3], int& face) const;
    size_t build_range(std::vector<uint32_t>& idx, size_t first, size_t count, int depth);

    std::vector<Structures::Box> box_;
    std::vector<BvhNode> node_;
    std::vector<float> lo_, hi_;        // each box's world AABB, 3 floats each
    std::vector<float> cen_;            // and its centre, for the split
    std::vector<uint32_t> order_;       // box_ is reordered into leaf order
    std::vector<size_t> esc_;           // each node's subtree end, folded into `meta`
    const Structures* src_ = nullptr;
    uint64_t gen_ = ~0ull;
    size_t leaves_ = 0, overflow_ = 0;
    int depth_ = 0;
    double build_ms_ = 0.0;
    mutable size_t tests_ = 0;
};

}  // namespace build
}  // namespace engine

#endif
