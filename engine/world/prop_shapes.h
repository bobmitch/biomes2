// What a tree or a rock is to anything that has to walk round it: its trunk,
// its height, its solid shape. Numbers off the same models that are drawn, so
// the navmesh and the colliders agree with the picture whoever asks -- the game,
// which has the models already (it fills the trees in from its renderer), or a
// server with no window, which builds them for this and throws them away.
#ifndef ENGINE_PROP_SHAPES_H
#define ENGINE_PROP_SHAPES_H

#include "engine/rocks/rock_mesh.h"
#include "engine/trees/tree_mesh.h"
#include "worldgen/world.h"

#include <string>
#include <vector>

namespace engine {

struct TreeShape { float trunk_radius = 0.0f, crown_base = 0.0f, top = 0.0f; };
inline TreeShape tree_shape(const TreeModel& m) { return {m.trunk_radius, m.crown_base, m.top}; }

// A standing trunk as physics has it: a capsule up its own lean to where the
// crown begins. False for one too thin to be in anybody's way.
bool trunk_capsule(const worldgen::TreeInstance& t, const TreeShape& s, float nominal_height, float a[3], float b[3], float& r);
// A rock model's far level, wound for Jolt (the draw's is the other way round).
void rock_collision_mesh(const RockMeshes& m, size_t model, std::vector<float>& verts, std::vector<unsigned>& idx);

struct PropShapes {
    struct Species { float nominal_height = 15.0f, roots = 1.0f; };
    int variants = 1;
    std::vector<Species>   species;
    std::vector<TreeShape> trees;        // species x variants
    std::vector<int>       rock_family;  // by rock kind
    struct Rock { float height = 1.0f, radius = 0.5f; };
    std::vector<Rock>      rocks;        // by rock_model()

    bool ready() const { return !trees.empty() && !rocks.empty(); }
    const TreeShape& tree(const worldgen::TreeInstance& t) const {
        return trees[size_t(t.species) * size_t(variants) + size_t(t.variant) % size_t(variants)];
    }
    int family(int kind) const { return kind >= 0 && size_t(kind) < rock_family.size() ? rock_family[size_t(kind)] : int(kRockOutcrop); }
    // From the models themselves, built here. `meshes`, if asked for, keeps the
    // rocks' (their colliders are made of them).
    bool build(const worldgen::ArchetypeTable& t, const char* json_path, RockMeshes* meshes, std::string& error);
};

}  // namespace engine

#endif
