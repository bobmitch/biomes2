// What a tree or a rock is to anything that has to walk round it: its trunk,
// its height, its solid shape. Numbers off the same models that are drawn, so
// the navmesh and the colliders agree with the picture whoever asks -- the game,
// which has the models already (it fills the trees in from its renderer), or a
// server with no window, which builds them for this and throws them away.
#ifndef ENGINE_PROP_SHAPES_H
#define ENGINE_PROP_SHAPES_H

#include "engine/rocks/rock_look.h"
#include "engine/rocks/rock_mesh.h"
#include "engine/trees/tree_mesh.h"
#include "worldgen/world.h"

#include <string>
#include <vector>

namespace engine {

struct TreeShape {
    float trunk_radius = 0.0f, crown_base = 0.0f, top = 0.0f;
    // What a felled one falls and comes apart by: how far it spreads, a ball
    // standing for its crown, and the trunk's own axis (tree_mesh.h).
    float radius = 1.0f, crown_centre = 0.0f, crown_r = 0.0f;
    std::vector<float> trunk_y, trunk_r, trunk_x, trunk_z;
    void axis_at(float y, float& x, float& z, float& r) const { trunk_axis_at(trunk_y, trunk_r, trunk_x, trunk_z, y, x, z, r); }
    float trunk_top() const { return trunk_y.empty() ? top : trunk_y.back(); }
};
TreeShape tree_shape(const TreeModel& m);

// A standing trunk as physics has it: a capsule up its own lean to where the
// crown begins. False for one too thin to be in anybody's way.
bool trunk_capsule(const worldgen::TreeInstance& t, const TreeShape& s, float nominal_height, float a[3], float b[3], float& r);
// A rock model's far level, wound for Jolt (the draw's is the other way round).
void rock_collision_mesh(const RockMeshes& m, size_t model, std::vector<float>& verts, std::vector<unsigned>& idx);

struct PropShapes {
    struct Species { float nominal_height = 15.0f, roots = 1.0f; int hardness = 1;
        // What a felled one bears (TreeLook::fruit).
        std::string fruit; float fruit_chance = 0.0f; int fruit_min = 0, fruit_max = 0; };
    int variants = 1;
    std::vector<Species>   species;
    std::vector<TreeShape> trees;        // species x variants
    std::vector<int>       rock_family;  // by rock kind
    std::vector<RockKindLook> rock_looks;   // ... and what it is mined for (rock_look.h)
    struct Rock { float height = 1.0f, radius = 0.5f; };
    std::vector<Rock>      rocks;        // by rock_model()

    bool ready() const { return !trees.empty() && !rocks.empty(); }
    const TreeShape& tree(const worldgen::TreeInstance& t) const {
        return trees[size_t(t.species) * size_t(variants) + size_t(t.variant) % size_t(variants)];
    }
    // By a drawn tree's model number: species * kTreeVariants + variant.
    const TreeShape& model(uint32_t m) const { return trees[size_t(m)]; }
    float scale(const worldgen::TreeInstance& t) const { return t.height / species[size_t(t.species)].nominal_height; }
    int family(int kind) const { return kind >= 0 && size_t(kind) < rock_family.size() ? rock_family[size_t(kind)] : int(kRockOutcrop); }
    // From the models themselves, built here. `meshes`, if asked for, keeps the
    // rocks' (their colliders are made of them).
    bool build(const worldgen::ArchetypeTable& t, const char* json_path, RockMeshes* meshes, std::string& error);
};

}  // namespace engine

#endif
