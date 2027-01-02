#include "engine/world/prop_shapes.h"

#include "engine/rocks/rock_look.h"
#include "engine/trees/tree_field.h"

#include <cmath>
#include <thread>

namespace engine {

TreeShape tree_shape(const TreeModel& m) {
    TreeShape s;
    s.trunk_radius = m.trunk_radius;
    s.crown_base = m.crown_base;
    s.top = m.top;
    s.radius = m.radius;
    s.crown_centre = m.crown_centre;
    s.crown_r = m.crown_r;
    s.trunk_y = m.lod[0].trunk_y;
    s.trunk_r = m.lod[0].trunk_r;
    s.trunk_x = m.lod[0].trunk_x;
    s.trunk_z = m.lod[0].trunk_z;
    return s;
}

bool trunk_capsule(const worldgen::TreeInstance& t, const TreeShape& s, float nominal_height, float a[3], float b[3], float& r) {
    const float k = t.height / nominal_height;
    r = s.trunk_radius * k * 0.9f;
    if (r < 0.03f) return false;
    float q[4];
    tree_standing_rotation(t, q);
    // (0, h, 0) turned by q.
    const float h = std::fmax(s.crown_base, 0.5f * s.top) * k;
    a[0] = t.x; a[1] = t.y - 0.5f; a[2] = t.z;
    b[0] = t.x + 2.0f * (q[0] * q[1] - q[3] * q[2]) * h;
    b[1] = t.y + (1.0f - 2.0f * (q[0] * q[0] + q[2] * q[2])) * h;
    b[2] = t.z + 2.0f * (q[1] * q[2] + q[3] * q[0]) * h;
    return true;
}

void rock_collision_mesh(const RockMeshes& m, size_t model, std::vector<float>& verts, std::vector<unsigned>& idx) {
    const RockModel& rm = m.models[model];
    verts.resize(size_t(rm.vcount[1]) * 3);
    for (uint32_t i = 0; i < rm.vcount[1]; ++i)
        for (int k = 0; k < 3; ++k) verts[size_t(i) * 3 + k] = m.v[rm.vfirst[1] + i].pos[k];
    // The draw's triangles are clockwise from outside for D3D, and Jolt takes
    // clockwise as a BACK face: its rays ignore those, and a ray down a
    // boulder's axis went straight through it to the terrain.
    idx.resize(rm.count[1]);
    for (uint32_t i = 0; i + 2 < rm.count[1]; i += 3) {
        idx[i] = m.idx[rm.first[1] + i] - rm.vfirst[1];
        idx[i + 1] = m.idx[rm.first[1] + i + 2] - rm.vfirst[1];
        idx[i + 2] = m.idx[rm.first[1] + i + 1] - rm.vfirst[1];
    }
}

bool PropShapes::build(const worldgen::ArchetypeTable& t, const char* json_path, RockMeshes* meshes, std::string& error) {
    std::vector<TreeLook> looks;
    if (!load_tree_looks(t, json_path, looks, error)) return false;
    variants = int(kTreeVariants);
    species.assign(looks.size(), Species());
    trees.assign(looks.size() * kTreeVariants, TreeShape());
    // A model is built whole for four numbers, so the species are shared out.
    std::vector<std::thread> crew;
    const size_t n = 4;
    for (size_t w = 0; w < n; ++w)
        crew.emplace_back([&, w] {
            for (size_t s = w; s < looks.size(); s += n) {
                species[s].nominal_height = looks[s].nominal_height;
                species[s].roots = looks[s].roots;
                species[s].hardness = looks[s].hardness;
                species[s].fruit = looks[s].fruit;
                species[s].fruit_chance = looks[s].fruit_chance;
                species[s].fruit_min = looks[s].fruit_min;
                species[s].fruit_max = looks[s].fruit_max;
                for (uint32_t v = 0; v < kTreeVariants; ++v)
                    trees[s * kTreeVariants + v] = tree_shape(build_tree_model(looks[s], uint32_t(s), v));
            }
        });
    for (std::thread& c : crew) c.join();
    rock_looks.clear();
    if (!load_rock_looks(json_path, t.rocks, rock_looks, error)) return false;
    rock_family.clear();
    for (const RockKindLook& l : rock_looks) rock_family.push_back(l.family);
    RockMeshes own, &rm = meshes ? *meshes : own;
    build_rock_meshes(rm);
    rocks.clear();
    for (const RockModel& m : rm.models) rocks.push_back({m.height, m.radius});
    return true;
}

}  // namespace engine
