// WHAT A TRUNK WEIGHS WHEN IT MEETS SOMETHING, with no body of it here: one that
// another machine moves (PhysicsWorld::log_heft and piece_heft, docs/adr-036 decision 4).
#ifndef ENGINE_PHYSICS_HEFT_H
#define ENGINE_PHYSICS_HEFT_H

namespace engine {

struct Heft {
    // Its middle, and its inertia's inverse about that, in its own frame.
    float mass = 0.0f, middle[3] = {0, 0, 0}, turns[3][3] = {};
    // PhysicsWorld::body_impact_mass, of one lying so. 0: nothing.
    float met(const float pos[3], const float rot[4], const float point[3], const float dir[3]) const;
};

}  // namespace engine

#endif
