// ---------------------------------------------------------------------------
// The models of what lies on the ground (drops.h), one a shape, and what is
// measured from them: the hull a thrown one flies as and its middle. "What
// flies is what is drawn" (ADR-018 decision 2) -- so the vertices are built
// here, on the CPU, for the rules (Drops) and the drawing (DropRenderer)
// alike, and neither owns them.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROPS_DROP_MESH_H
#define ENGINE_PROPS_DROP_MESH_H

#include "engine/props/drops.h"

#include <cstdint>
#include <vector>

namespace engine {

struct DropMesh {
    // `mat`: 0 the item's tint, 1 bone, 2 fleece, 3 meat, 4 stone, 5 earth,
    // 6 a log's BARK, 7 its CUT END and 8 ORE -- dark stone flecked with
    // the item's tint; 10 a pouch's LEATHER (drops.hlsl). `uv` is in metres on
    // the surface -- along and around a log's side, across its cut end --
    // and `ax` the log's own axis, the frame a scan's normal map is in.
    struct Vertex { float pos[3]; float nrm[3]; float mat; float uv[2]; float ax[3]; };
    std::vector<Vertex> v;
    std::vector<uint32_t> idx;
    uint32_t first[Drops::kShapes] = {}, count[Drops::kShapes] = {};   // each shape's indices
    std::vector<float> hull[Drops::kShapes];    // points, three floats each, in unit space
    float mid[Drops::kShapes][3] = {};
};

// Built the first time it is asked for, and never changed.
const DropMesh& drop_mesh();

}  // namespace engine

#endif  // ENGINE_PROPS_DROP_MESH_H
