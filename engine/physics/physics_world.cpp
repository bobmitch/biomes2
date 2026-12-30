#include "engine/physics/physics_world.h"
#include "engine/render/water_wave.h"

#include <cfloat>
#include <cstdlib>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>

#include <cstdarg>
#include <cstdio>
#include <vector>

namespace engine {
namespace {

// Jolt talks to the host through these. Both are no-ops here: the engine has
// no log window yet, and a trace that goes nowhere is better than one that
// opens a message box in the middle of a frame-rate measurement.
void trace_impl(const char*, ...) {}

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        map_[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        map_[Layers::MOVING] = BroadPhaseLayers::MOVING;
    }
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override { return map_[l]; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer l) const override {
        return l == BroadPhaseLayers::NON_MOVING ? "terrain" : "moving";
    }
#endif
private:
    JPH::BroadPhaseLayer map_[Layers::NUM_LAYERS] = {
        BroadPhaseLayers::NON_MOVING, BroadPhaseLayers::MOVING};
};

class ObjectVsBPFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override {
        // Terrain against terrain is the pair worth excluding: with hundreds of
        // static chunk bodies it is every pair in the world.
        if (a == Layers::NON_MOVING) return b == BroadPhaseLayers::MOVING;
        return true;
    }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a == Layers::NON_MOVING) return b == Layers::MOVING;
        return true;
    }
};

// Jolt's way of saying "these two just touched". It is registered for the
// life of the system and does nothing at all while nothing is watched: the
// atomic read in note_contact is the whole cost of a world with no tree in
// the air. Called from the physics job threads, so note_contact locks.
class ContactRecorder final : public JPH::ContactListener {
public:
    explicit ContactRecorder(PhysicsWorld* w) : world_(w) {}
    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2,
                        const JPH::ContactManifold& m, JPH::ContactSettings&) override {
        if (!world_->watching_contacts()) return;
        now(b1, b2, m);
        // A SPECULATIVE contact (negative depth) is Jolt looking ahead: the
        // surfaces have not met and the step may not even change a velocity.
        // A canopy that broke off a few centimetres short of the ground
        // would read as it exploding in mid-air.
        if (m.mPenetrationDepth <= 0.0f || m.mRelativeContactPointsOn1.empty()) return;
        const JPH::RVec3 p = m.GetWorldSpaceContactPointOn1(0);
        const float wp[3] = {float(p.GetX()), float(p.GetY()), float(p.GetZ())};
        world_->note_contact(b1.GetID().GetIndexAndSequenceNumber(),
                             b2.GetID().GetIndexAndSequenceNumber(), wp);
    }
    void OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2,
                            const JPH::ContactManifold& m, JPH::ContactSettings&) override {
        if (world_->watching_contacts()) now(b1, b2, m);
    }
private:
    // In contact this step. A body at rest hovers within Jolt's slop, so a
    // gap of a few millimetres is contact; more is only looking ahead.
    void now(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m) {
        if (m.mPenetrationDepth < -0.005f) return;
        world_->note_contact_now(b1.GetID().GetIndexAndSequenceNumber(), b2.GetID().GetIndexAndSequenceNumber(),
                                 m.mWorldSpaceNormal.GetY());
    }
    PhysicsWorld* world_;
};

}  // namespace

struct PhysicsWorld::Impl {
    JPH::PhysicsSystem        system;
    JPH::TempAllocatorImpl    temp{16 * 1024 * 1024};
    std::unique_ptr<JPH::JobSystemThreadPool> jobs;
    BPLayerInterfaceImpl      bp_layers;
    ObjectVsBPFilter          obj_vs_bp;
    ObjectPairFilter          obj_pair;
    JPH::Ref<JPH::CharacterVirtual> character;
    JPH::RefConst<JPH::Shape> character_shape;
    JPH::Ref<JPH::CharacterVirtualSettings> character_settings;
    // The two bodies the player swaps between: standing and crouched, both
    // with their feet at the character's position.
    JPH::RefConst<JPH::Shape> stand_shape, crouch_shape;
    std::unordered_map<int, JPH::Ref<JPH::CharacterVirtual> > walkers;
    std::unordered_map<uint32_t, JPH::Ref<JPH::TwoBodyConstraint> > hinges;
    // The player and every creature collide with each other.
    JPH::CharacterVsCharacterCollisionSimple cvc;
    std::vector<JPH::RefConst<JPH::Shape>> prop_shapes;   // add_prop_mesh
    std::vector<JPH::RefConst<JPH::Shape>> sweep_shapes;  // keep_sweep_shape
    std::unique_ptr<ContactRecorder> contacts;
    JPH::BodyIDVector active;    // update_bodies' own
    std::unordered_map<uint32_t, JPH::Ref<JPH::Ragdoll> > ragdolls;   // add_ragdoll
    uint32_t next_ragdoll = 1;
};

PhysicsWorld::PhysicsWorld() = default;
PhysicsWorld::~PhysicsWorld() = default;

bool PhysicsWorld::init(std::string& error, int bodies) {
    // BEFORE Impl is constructed, not after. Impl holds a TempAllocatorImpl
    // that takes 16 MB in its constructor through Jolt's allocator hooks, and
    // those hooks are null until RegisterDefaultAllocator installs them --
    // constructing Impl first segfaults on the first allocation.
    JPH::RegisterDefaultAllocator();
    JPH::Trace = trace_impl;
    if (JPH::Factory::sInstance == nullptr) {
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }

    impl_.reset(new Impl());

    impl_->jobs.reset(new JPH::JobSystemThreadPool(
        JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 2));

    // Sized for the resident set: one static body per chunk, 768 slots, plus
    // room for what B6 and B7 add.
    impl_->system.Init(JPH::uint(bodies), 0, 8192, 2048,
                       impl_->bp_layers, impl_->obj_vs_bp, impl_->obj_pair);
    impl_->system.SetGravity(JPH::Vec3(0.0f, -kGravity, 0.0f));
    impl_->contacts.reset(new ContactRecorder(this));
    impl_->system.SetContactListener(impl_->contacts.get());

    // The capsule is offset so the character's POSITION is its feet. Jolt's
    // own shape origin is the capsule centre, and a character controller whose
    // position is halfway up itself makes every ground comparison off by a
    // constant that is easy to get wrong in only some places.
    JPH::RotatedTranslatedShapeSettings offset(
        JPH::Vec3(0.0f, half_height_ + radius_, 0.0f), JPH::Quat::sIdentity(),
        new JPH::CapsuleShape(half_height_, radius_));
    JPH::ShapeSettings::ShapeResult shape = offset.Create();
    if (shape.HasError()) {
        error = std::string("character shape: ") + shape.GetError().c_str();
        return false;
    }

    {
        const float ch = 0.5f * kCrouchHeight - radius_;      // its cylinder's half height
        JPH::RotatedTranslatedShapeSettings low(
            JPH::Vec3(0.0f, ch + radius_, 0.0f), JPH::Quat::sIdentity(),
            new JPH::CapsuleShape(ch, radius_));
        JPH::ShapeSettings::ShapeResult lr = low.Create();
        if (lr.HasError()) {
            error = std::string("crouched character shape: ") + lr.GetError().c_str();
            return false;
        }
        impl_->stand_shape = shape.Get();
        impl_->crouch_shape = lr.Get();
    }
    crouched_ = false;
    JPH::Ref<JPH::CharacterVirtualSettings> cs = new JPH::CharacterVirtualSettings();
    cs->mShape = shape.Get();
    cs->mMaxSlopeAngle = JPH::DegreesToRadians(50.0f);
    cs->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius_);
    impl_->character = new JPH::CharacterVirtual(cs, JPH::RVec3(0, 0, 0),
                                                 JPH::Quat::sIdentity(), 0,
                                                 &impl_->system);
    impl_->character_settings = cs;
    impl_->cvc.Add(impl_->character);
    impl_->character->SetCharacterVsCharacterCollision(&impl_->cvc);
    return true;
}

void PhysicsWorld::shutdown() {
    if (!impl_) return;
    // Constraints first: a body cannot be destroyed out from under one.
    for (std::unordered_map<uint32_t, JPH::Ref<JPH::TwoBodyConstraint> >::iterator it = impl_->hinges.begin();
         it != impl_->hinges.end(); ++it) {
        impl_->system.RemoveConstraint(it->second);
    }
    impl_->hinges.clear();
    for (auto& r : impl_->ragdolls) r.second->RemoveFromPhysicsSystem();
    impl_->ragdolls.clear();
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (std::unordered_map<ChunkKey, JPH::BodyID, ChunkKeyHash>::iterator it = bodies_.begin();
         it != bodies_.end(); ++it) {
        bi.RemoveBody(it->second);
        bi.DestroyBody(it->second);
    }
    bodies_.clear();
    for (std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.begin(); it != props_.end(); ++it) {
        bi.RemoveBody(it->second);
        bi.DestroyBody(it->second);
    }
    props_.clear();
    for (auto& w : impl_->walkers) impl_->cvc.Remove(w.second);
    impl_->walkers.clear();
    walker_state_.clear();
    if (impl_->character) impl_->cvc.Remove(impl_->character);
    impl_->character = nullptr;
    impl_.reset();
    // Factory and the registered types are process-wide and deliberately left
    // standing: tearing them down while another PhysicsWorld could exist is a
    // worse failure than leaking them at exit.
}

void PhysicsWorld::set_chunk(const ChunkKey& key, const float origin[3], float voxel,
                             const float* heights) {
    if (!impl_) return;

    // The kernel's sentinel becomes Jolt's. Translating here rather than in
    // the shader keeps the kernel ignorant of which physics engine is behind
    // it, which is the only reason the kernel did not have to change when this
    // replaced the hand-written height query.
    std::vector<float> samples(kHeightSamples);
    bool any = false;
    for (unsigned i = 0; i < kHeightSamples; ++i) {
        if (heights[i] >= 1.0e29f) {
            samples[i] = JPH::HeightFieldShapeConstants::cNoCollisionValue;
        } else {
            samples[i] = heights[i];
            any = true;
        }
    }
    remove_chunk(key);
    if (!any) return;   // a chunk of air carries no shape

    // Offset and scale put the samples in world space: the shape is at the
    // origin and carries its own placement, so the body never has to.
    // kHeightGrid is 34, so 34 / mBlockSize = 17 blocks -- allowed (Jolt asks
    // only for at least 2), though a power of two would pack better.
    JPH::HeightFieldShapeSettings hs(samples.data(),
                                     JPH::Vec3(origin[0], 0.0f, origin[2]),
                                     JPH::Vec3(voxel, 1.0f, voxel),
                                     kHeightGrid);
    hs.mBlockSize = 2;
    JPH::ShapeSettings::ShapeResult r = hs.Create();
    if (r.HasError()) return;

    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(0, 0, 0), JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::DontActivate);
    if (!id.IsInvalid()) {
        bodies_[key] = id;
        body_lod_[id.GetIndexAndSequenceNumber()] = key.lod;
    }
}

void PhysicsWorld::set_chunk_mesh(const ChunkKey& key, const float* verts,
                                  unsigned nverts, const unsigned* idx,
                                  unsigned nidx) {
    if (!impl_ || nverts == 0 || nidx < 3) return;

    JPH::VertexList vl;
    vl.resize(nverts);
    for (unsigned i = 0; i < nverts; ++i) {
        vl[i] = JPH::Float3(verts[size_t(i) * 3 + 0], verts[size_t(i) * 3 + 1],
                            verts[size_t(i) * 3 + 2]);
    }

    JPH::IndexedTriangleList tl;
    tl.reserve(nidx / 3);
    for (unsigned t = 0; t + 2 < nidx; t += 3) {
        const unsigned a = idx[t], b = idx[t + 1], c = idx[t + 2];
        // Surface nets emits degenerate triangles wherever two of a quad's
        // four cell vertices land on the same point. Jolt would reject or
        // silently drop them; dropping them here keeps the shape's triangle
        // count meaningful.
        if (a == b || b == c || a == c) continue;
        if (a >= nverts || b >= nverts || c >= nverts) continue;
        // Wound the other way from the draw, as the rocks' and the built
        // pieces' copies are: the mesher's triangles are clockwise from the
        // air for D3D, and Jolt takes clockwise as a BACK face. The
        // character collides with back faces (CharacterVirtual's default),
        // so it stood on every mesh chunk -- while rigid bodies ignore them
        // (Jolt's body pairs IgnoreBackFaces) and so does every ray, so a
        // felled tree fell straight through dug ground the player was
        // standing on. --overhang phase C is the guard, and
        // BIOMES_PHYS_MESH_UNFLIPPED=1 its mutant.
        static const bool unflipped = std::getenv("BIOMES_PHYS_MESH_UNFLIPPED") != nullptr;
        if (unflipped) tl.push_back(JPH::IndexedTriangle(a, b, c, 0));
        else tl.push_back(JPH::IndexedTriangle(a, c, b, 0));
    }
    if (tl.empty()) return;

    JPH::MeshShapeSettings ms(vl, tl);
    ms.mMaxTrianglesPerLeaf = 8;
    JPH::ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) return;

    remove_chunk(key);
    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(0, 0, 0), JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::DontActivate);
    if (!id.IsInvalid()) {
        bodies_[key] = id;
        body_lod_[id.GetIndexAndSequenceNumber()] = key.lod;
        body_is_mesh_[id.GetIndexAndSequenceNumber()] = 1;
        ++mesh_bodies_;
    }
}

int PhysicsWorld::add_prop_mesh(const float* verts, unsigned nverts, const unsigned* idx, unsigned nidx) {
    if (!impl_) { prop_error_ = "physics not initialised"; return -1; }
    JPH::VertexList vl;
    vl.resize(nverts);
    for (unsigned i = 0; i < nverts; ++i)
        vl[i] = JPH::Float3(verts[size_t(i) * 3 + 0], verts[size_t(i) * 3 + 1], verts[size_t(i) * 3 + 2]);
    JPH::IndexedTriangleList tl;
    tl.reserve(nidx / 3);
    for (unsigned t = 0; t + 2 < nidx; t += 3) {
        const unsigned a = idx[t], b = idx[t + 1], c = idx[t + 2];
        if (a == b || b == c || a == c || a >= nverts || b >= nverts || c >= nverts) continue;
        tl.push_back(JPH::IndexedTriangle(a, b, c, 0));
    }
    if (tl.empty()) { prop_error_ = "no triangles"; return -1; }
    JPH::MeshShapeSettings ms(vl, tl);
    JPH::ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) { prop_error_ = r.GetError().c_str(); return -1; }
    impl_->prop_shapes.push_back(r.Get());
    return int(impl_->prop_shapes.size()) - 1;
}

uint32_t PhysicsWorld::add_static_mesh(const float* verts, unsigned nverts, const unsigned* idx,
                                       unsigned nidx) {
    if (!impl_) { prop_error_ = "physics not initialised"; return 0; }
    JPH::VertexList vl;
    vl.resize(nverts);
    for (unsigned i = 0; i < nverts; ++i)
        vl[i] = JPH::Float3(verts[size_t(i) * 3 + 0], verts[size_t(i) * 3 + 1], verts[size_t(i) * 3 + 2]);
    JPH::IndexedTriangleList tl;
    tl.reserve(nidx / 3);
    for (unsigned t = 0; t + 2 < nidx; t += 3) {
        const unsigned a = idx[t], b = idx[t + 1], c = idx[t + 2];
        if (a == b || b == c || a == c || a >= nverts || b >= nverts || c >= nverts) continue;
        tl.push_back(JPH::IndexedTriangle(a, b, c, 0));
    }
    if (tl.empty()) { prop_error_ = "no triangles"; return 0; }
    JPH::MeshShapeSettings ms(vl, tl);
    JPH::ShapeSettings::ShapeResult r = ms.Create();
    if (r.HasError()) { prop_error_ = r.GetError().c_str(); return 0; }
    // The vertices are already in world space, so the body sits at the
    // origin and the shape goes when the body does (nothing else holds a
    // reference to it).
    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(0, 0, 0), JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    return h;
}

uint32_t PhysicsWorld::add_static_prop(int mesh, const float pos[3], const float rot[4], float scale) {
    if (!impl_ || mesh < 0 || mesh >= int(impl_->prop_shapes.size()) || scale <= 0.0f) return 0;
    JPH::RefConst<JPH::Shape> shape = new JPH::ScaledShape(impl_->prop_shapes[size_t(mesh)], JPH::Vec3::sReplicate(scale));
    JPH::BodyCreationSettings bcs(shape, JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    return h;
}

// A KINEMATIC BOX (a raft, ADR-023): moved by the caller every frame
// (move_kinematic), so the character and whatever else is in the world
// collide with it and can stand on it, while its motion stays the
// caller's own integration rather than Jolt's.
uint32_t PhysicsWorld::add_kinematic_box(const float half[3], const float pos[3], const float rot[4]) {
    if (!impl_) return 0;
    JPH::BodyCreationSettings bcs(new JPH::BoxShape(JPH::Vec3(half[0], half[1], half[2]), 0.02f),
                                  JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Kinematic, Layers::MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    return h;
}

void PhysicsWorld::move_kinematic(uint32_t handle, const float pos[3], const float rot[4], float dt) {
    if (!impl_) return;
    std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.find(handle);
    if (it == props_.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::RVec3 p(pos[0], pos[1], pos[2]);
    const JPH::Quat q = JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized();
    if (dt > 1e-5f) {
        Pose& g = going_[handle];
        std::copy(pos, pos + 3, g.pos);
        std::copy(rot, rot + 4, g.rot);
        // The player's own step, before the bodies', meets it already moving.
        bi.MoveKinematic(it->second, p, q, (std::max)(dt, 1.0f / 60.0f));
        return;
    }
    going_.erase(handle);
    was_.erase(handle);                          // put there, not moved there
    bi.SetPositionAndRotation(it->second, p, q, JPH::EActivation::Activate);
}

void PhysicsWorld::set_led(uint32_t handle, bool on) {
    const auto it = props_.find(handle);
    if (!impl_ || it == props_.end() || on == led(handle)) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    bi.SetMotionType(it->second, on ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
    going_.erase(handle);
    if (on) {
        led_.insert(handle);
        bi.SetLinearAndAngularVelocity(it->second, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        if (dynamic_props_ > 0) --dynamic_props_;
    } else {
        led_.erase(handle);
        ++dynamic_props_;
    }
}

void PhysicsWorld::put_body(uint32_t handle, const float pos[3], const float rot[4], const float lin[3], const float ang[3]) {
    const auto it = props_.find(handle);
    if (!impl_ || it == props_.end()) return;
    going_.erase(handle);
    was_.erase(handle);
    impl_->system.GetBodyInterface().SetPositionRotationAndVelocity(
        it->second, JPH::RVec3(pos[0], pos[1], pos[2]), JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
        JPH::Vec3(lin[0], lin[1], lin[2]), JPH::Vec3(ang[0], ang[1], ang[2]));
    impl_->system.GetBodyInterface().ActivateBody(it->second);
}

void PhysicsWorld::push_body(uint32_t handle, const float impulse[3], const float at[3]) {
    const auto it = props_.find(handle);
    if (!impl_ || it == props_.end() || led(handle)) return;
    impl_->system.GetBodyInterface().AddImpulse(it->second, JPH::Vec3(impulse[0], impulse[1], impulse[2]), JPH::RVec3(at[0], at[1], at[2]));
}

uint32_t PhysicsWorld::add_static_capsule(const float a[3], const float b[3], float radius) {
    if (!impl_) return 0;
    const JPH::Vec3 pa(a[0], a[1], a[2]), pb(b[0], b[1], b[2]);
    JPH::Vec3 axis = pb - pa;
    const float len = axis.Length();
    if (len < 1e-3f) return 0;
    axis /= len;
    // Jolt's capsule runs along Y; turn Y onto the axis.
    const JPH::Quat q = JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), axis);
    const float half = len > 2.0f * radius ? 0.5f * len - radius : 0.01f;
    JPH::BodyCreationSettings bcs(new JPH::CapsuleShape(half, radius),
                                  JPH::RVec3(0.5f * (pa + pb)), q,
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    return h;
}

namespace {
JPH::ShapeRefC log_shape(float trunk_r, float y0, float y1, float top, float crown_mass) {
    // A capsule spanning [a, b] -- caps included, which is how both of these
    // are measured -- holds this much.
    auto capsule_volume = [trunk_r](float len) {
        const float r = trunk_r;
        return 3.14159265f * r * r * (std::max)(len, 2.0f * r) - (2.0f / 3.0f) * 3.14159265f * r * r * r;
    };
    auto add_capsule = [&](JPH::StaticCompoundShapeSettings& cs, float a, float b, float density) {
        const float len = b - a;
        const float half = len > 2.0f * trunk_r ? 0.5f * len - trunk_r : 0.01f;
        JPH::CapsuleShapeSettings* c = new JPH::CapsuleShapeSettings(half, trunk_r);
        c->SetDensity((std::max)(0.5f, density));
        cs.AddShape(JPH::Vec3(0.0f, 0.5f * (a + b), 0.0f), JPH::Quat::sIdentity(), c);
    };
    JPH::StaticCompoundShapeSettings cs;
    const float kWood = 650.0f;
    const float bole_mass = kWood * capsule_volume(y1 - y0);
    add_capsule(cs, y0, y1, kWood);
    // The crown band, starting a DIAMETER down inside the bole: a capsule
    // spanning [a, b] is only full width between a + r and b - r, so two laid
    // end to end would pinch the trunk to a point where they meet. Overlapped,
    // the hull is one unbroken cylinder, and the two masses simply add.
    const float f = (std::min)((std::max)(crown_mass, 0.0f), 0.9f);
    if (top > y1 + 0.1f && f > 0.001f) {
        const float lo = (std::max)(y0, y1 - 2.0f * trunk_r);
        const float m = bole_mass * f / (1.0f - f);
        add_capsule(cs, lo, top, m / capsule_volume(top - lo));
    } else if (top > y1) {
        add_capsule(cs, (std::max)(y0, y1 - 2.0f * trunk_r), top, 0.5f);
    }
    JPH::ShapeSettings::ShapeResult r = cs.Create();
    return r.HasError() ? JPH::ShapeRefC() : JPH::ShapeRefC(r.Get());
}

// What a body of this shape weighs, and how it turns, about its middle.
Heft heft_of(const JPH::ShapeRefC& s) {
    Heft h;
    if (!s) return h;
    const JPH::MassProperties mp = s->GetMassProperties();
    const JPH::Mat44 inv = mp.mInertia.Inversed3x3();
    const JPH::Vec3 c = s->GetCenterOfMass();
    h.mass = mp.mMass;
    for (int k = 0; k < 3; ++k) h.middle[k] = c[k];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) h.turns[i][j] = inv(JPH::uint(i), JPH::uint(j));
    return h;
}
}  // namespace

Heft PhysicsWorld::log_heft(float trunk_r, float y0, float y1, float top, float crown_mass) {
    return heft_of(log_shape(trunk_r, y0, y1, top, crown_mass));
}

float Heft::met(const float pos[3], const float rot[4], const float point[3], const float dir[3]) const {
    if (mass <= 0.0f) return 0.0f;
    const JPH::Quat q = JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(), back = q.Conjugated();
    JPH::Vec3 n(dir[0], dir[1], dir[2]);
    if (n.Length() < 1e-6f) return 0.0f;
    // In its own frame, where what it weighs is known.
    n = back * n.Normalized();
    const JPH::Vec3 r = back * JPH::Vec3(point[0] - pos[0], point[1] - pos[1], point[2] - pos[2]) - JPH::Vec3(middle[0], middle[1], middle[2]);
    const JPH::Vec3 rn = r.Cross(n);
    float k = 1.0f / mass;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) k += rn[JPH::uint(i)] * turns[i][j] * rn[JPH::uint(j)];
    return k < 1e-9f ? 0.0f : 1.0f / k;
}

uint32_t PhysicsWorld::add_log(const float pos[3], const float rot[4], float trunk_r, float y0,
                               float y1, float top, float crown_mass, const float spin[3],
                               bool asleep) {
    if (!impl_) return 0;
    const JPH::ShapeRefC shape = log_shape(trunk_r, y0, y1, top, crown_mass);
    if (!shape) return 0;
    JPH::BodyCreationSettings bcs(shape, JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mFriction = 0.8f;
    bcs.mRestitution = 0.05f;
    bcs.mLinearDamping = 0.1f;
    bcs.mAngularDamping = 0.6f;    // what a landing log wants; the fall undamps it
    bcs.mAngularVelocity = JPH::Vec3(spin[0], spin[1], spin[2]);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, asleep ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    ++dynamic_props_;
    return h;
}

namespace {
JPH::ShapeRefC piece_shape(float radius, const float a[3], const float b[3]) {
    const JPH::Vec3 pa(a[0], a[1], a[2]), pb(b[0], b[1], b[2]);
    JPH::Vec3 axis = pb - pa;
    const float len = axis.Length();
    if (len < 1e-3f || radius <= 0.0f) return JPH::ShapeRefC();
    axis /= len;
    // An EIGHT-SIDED PRISM, not a capsule. A capsule is a perfect roller:
    // on any slope gravity beats the damping and the log creeps downhill
    // for ever, never sleeping (--fell: still turning at 3.7 rad/s twelve
    // seconds after it fell). A real log stops because it is not round, and
    // so does this one -- rolling onto the next facet has to lift it, which
    // on gentle ground it cannot do. The faces are circumscribed, so the
    // drawn trunk is inscribed in the shape.
    const int sides = 8;
    const float circum = radius / std::cos(3.14159265f / float(sides));
    JPH::Vec3 u = JPH::Vec3::sAxisX().Cross(axis);
    if (u.LengthSq() < 1e-6f) u = JPH::Vec3::sAxisZ().Cross(axis);
    u = u.Normalized();
    const JPH::Vec3 v = axis.Cross(u);
    JPH::Array<JPH::Vec3> pts;
    pts.reserve(size_t(sides) * 2);
    for (int i = 0; i < sides; ++i) {
        const float ang = 6.28318531f * (float(i) + 0.5f) / float(sides);
        const JPH::Vec3 off = u * (std::cos(ang) * circum) + v * (std::sin(ang) * circum);
        pts.push_back(pa + off);
        pts.push_back(pb + off);
    }
    // Points are already in the body's frame -- which is the MODEL's frame,
    // so the draw and physics agree without a second transform.
    JPH::ConvexHullShapeSettings hull(pts, (std::min)(0.02f, radius * 0.1f));
    hull.SetDensity(650.0f);
    JPH::ShapeSettings::ShapeResult r = hull.Create();
    return r.HasError() ? JPH::ShapeRefC() : JPH::ShapeRefC(r.Get());
}
}  // namespace

Heft PhysicsWorld::piece_heft(float radius, const float a[3], const float b[3]) {
    return heft_of(piece_shape(radius, a, b));
}

uint32_t PhysicsWorld::add_piece(const float pos[3], const float rot[4], float radius,
                                 const float a[3], const float b[3], const float vel[3],
                                 const float spin[3], bool asleep) {
    if (!impl_) return 0;
    const JPH::ShapeRefC shape = piece_shape(radius, a, b);
    if (!shape) return 0;
    JPH::BodyCreationSettings bcs(shape, JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Dynamic, Layers::MOVING);
    // 0.7, not 0.9: wood on grassy soil is 0.6-0.8, and the difference is
    // what decides whether a person can shove a round of firewood at all.
    // At 0.9 a 167 kg round needs 1.5 kN to break away and nothing short of
    // a winch moved; the log's own prism is what stops it rolling, not this.
    bcs.mFriction = 0.7f;
    bcs.mRestitution = 0.02f;
    bcs.mLinearDamping = 0.25f;
    // Low, because the PRISM is what stops a log now, not drag: an eight-
    // sided one has to lift its own weight over an edge to keep rolling and
    // loses the normal component of the impact at every facet. 1.6 was
    // picked while fighting a capsule, which damping cannot stop at all,
    // and it left a log on steep ground stopping limply.
    bcs.mAngularDamping = 0.5f;
    bcs.mLinearVelocity = JPH::Vec3(vel[0], vel[1], vel[2]);
    bcs.mAngularVelocity = JPH::Vec3(spin[0], spin[1], spin[2]);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, asleep ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    ++dynamic_props_;
    return h;
}

uint32_t PhysicsWorld::add_debris(const float pos[3], const float rot[4], float radius,
                                  float density, const float vel[3], const float spin[3]) {
    if (!impl_ || radius <= 0.01f) return 0;
    // An ICOSAHEDRON, for the same reason a log is a prism: a sphere is the
    // perfect roller and no damping stops one on a slope. A tangle of
    // branches sprawls where it lands, and twenty faces is what that costs
    // -- a regular icosahedron sits still on any slope under 21 degrees
    // (the face's inradius over the solid's, atan(0.382)), which is the
    // octagonal trunk's 22.5 within a degree and a half. The vertices are
    // ON the nominal sphere, so the hull is strictly inside it and clumps
    // that did not overlap before still do not.
    static const float kPhi = 0.8506508f, kOne = 0.5257311f;   // (1, phi) / |(1, phi)|
    JPH::Array<JPH::Vec3> pts;
    pts.reserve(12);
    for (int s1 = -1; s1 <= 1; s1 += 2)
        for (int s2 = -1; s2 <= 1; s2 += 2) {
            const float a = float(s1) * kOne * radius, b = float(s2) * kPhi * radius;
            pts.push_back(JPH::Vec3(0.0f, a, b));
            pts.push_back(JPH::Vec3(a, b, 0.0f));
            pts.push_back(JPH::Vec3(b, 0.0f, a));
        }
    JPH::ConvexHullShapeSettings ss(pts, (std::min)(0.05f, radius * 0.1f));
    ss.SetDensity(density > 0.1f ? density : 0.1f);
    JPH::ShapeSettings::ShapeResult r = ss.Create();
    if (r.HasError()) return 0;
    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mFriction = 0.95f;
    bcs.mRestitution = 0.0f;
    bcs.mLinearDamping = 0.5f;     // a crown is a parachute, not a cannonball
    bcs.mAngularDamping = 0.9f;    // ... and it must stop rolling, or it never fades
    bcs.mLinearVelocity = JPH::Vec3(vel[0], vel[1], vel[2]);
    bcs.mAngularVelocity = JPH::Vec3(spin[0], spin[1], spin[2]);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    ++dynamic_props_;
    return h;
}

uint32_t PhysicsWorld::add_convex(const float* pts, unsigned n, const float pos[3], const float rot[4],
                                  float mass, const float vel[3], const float spin[3]) {
    if (!impl_ || !pts || n < 4) return 0;
    JPH::Array<JPH::Vec3> hull;
    hull.reserve(n);
    for (unsigned i = 0; i < n; ++i) hull.push_back(JPH::Vec3(pts[i * 3 + 0], pts[i * 3 + 1], pts[i * 3 + 2]));
    // A small convex radius: these are hand-sized things, and Jolt's
    // default 5 cm would round a 12 cm joint of meat into a pebble.
    JPH::ConvexHullShapeSettings ss(hull, 0.01f);
    JPH::ShapeSettings::ShapeResult r = ss.Create();
    if (r.HasError()) return 0;
    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = mass > 0.05f ? mass : 0.05f;
    bcs.mFriction = 0.8f;
    bcs.mRestitution = 0.25f;
    bcs.mLinearDamping = 0.1f;
    bcs.mAngularDamping = 0.6f;
    // Small and fast: without it a joint thrown at 5 m/s can pass through a
    // heightfield in one step.
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    bcs.mLinearVelocity = JPH::Vec3(vel[0], vel[1], vel[2]);
    bcs.mAngularVelocity = JPH::Vec3(spin[0], spin[1], spin[2]);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    ++dynamic_props_;
    return h;
}

namespace {
JPH::ShapeRefC compound_shape(const std::vector<PhysicsWorld::HullPart>& parts) {
    JPH::StaticCompoundShapeSettings cs;
    int n = 0;
    for (const PhysicsWorld::HullPart& p : parts) {
        if (p.pts.size() < 12) continue;
        JPH::Array<JPH::Vec3> hull;
        for (size_t i = 0; i + 2 < p.pts.size(); i += 3) hull.push_back(JPH::Vec3(p.pts[i], p.pts[i + 1], p.pts[i + 2]));
        // A haft is 3 cm thick: its corners are rounded by millimetres.
        JPH::ConvexHullShapeSettings hs(hull, 0.004f);
        hs.mDensity = p.density;
        const JPH::ShapeSettings::ShapeResult r = hs.Create();
        if (r.HasError()) continue;
        cs.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), r.Get());
        ++n;
    }
    if (!n) return JPH::ShapeRefC();
    const JPH::ShapeSettings::ShapeResult r = cs.Create();
    return r.HasError() ? JPH::ShapeRefC() : r.Get();
}
}  // namespace

int PhysicsWorld::keep_sweep_shape(const std::vector<HullPart>& parts, int slot) {
    if (!impl_) return -1;
    const JPH::ShapeRefC s = compound_shape(parts);
    if (!s) return -1;
    std::vector<JPH::RefConst<JPH::Shape>>& v = impl_->sweep_shapes;
    if (slot < 0 || size_t(slot) >= v.size()) { v.push_back(s); return int(v.size()) - 1; }
    v[size_t(slot)] = s;
    return slot;
}

float PhysicsWorld::shape_sweep(int slot, const float from[3], const float rot[4], const float dir[3], float len) const {
    if (!impl_ || slot < 0 || size_t(slot) >= impl_->sweep_shapes.size()) return -1.0f;
    const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
        impl_->sweep_shapes[size_t(slot)], JPH::Vec3::sReplicate(1.0f),
        JPH::RMat44::sRotationTranslation(JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                          JPH::RVec3(from[0], from[1], from[2])),
        JPH::Vec3(dir[0], dir[1], dir[2]) * len);
    JPH::ShapeCastSettings ss;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> col;
    struct OnlyStatic : public JPH::BodyFilter {
        bool ShouldCollideLocked(const JPH::Body& b) const override { return b.IsStatic(); }
    } filter;
    impl_->system.GetNarrowPhaseQuery().CastShape(cast, ss, JPH::RVec3(from[0], from[1], from[2]), col, {}, {}, filter);
    return col.HadHit() ? col.mHit.mFraction * len : -1.0f;
}

bool PhysicsWorld::compound_middle(const std::vector<HullPart>& parts, float out[3]) {
    const JPH::ShapeRefC s = compound_shape(parts);
    if (!s) return false;
    const JPH::Vec3 c = s->GetCenterOfMass();
    out[0] = c.GetX(); out[1] = c.GetY(); out[2] = c.GetZ();
    return true;
}

uint32_t PhysicsWorld::add_compound(const std::vector<HullPart>& parts, const float pos[3], const float rot[4],
                                    float mass, const float vel[3], const float spin[3], float friction, float bounce) {
    if (!impl_) return 0;
    const JPH::ShapeRefC s = compound_shape(parts);
    if (!s) return 0;
    JPH::BodyCreationSettings bcs(s, JPH::RVec3(pos[0], pos[1], pos[2]),
                                  JPH::Quat(rot[0], rot[1], rot[2], rot[3]).Normalized(),
                                  JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = mass > 0.05f ? mass : 0.05f;
    bcs.mFriction = friction * friction / kTerrainFriction;
    bcs.mRestitution = bounce;
    bcs.mLinearDamping = bcs.mAngularDamping = 0.0f;
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    bcs.mLinearVelocity = JPH::Vec3(vel[0], vel[1], vel[2]);
    bcs.mAngularVelocity = JPH::Vec3(spin[0], spin[1], spin[2]);
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = id.GetIndexAndSequenceNumber();
    props_[h] = id;
    ++dynamic_props_;
    // BIOMES_THROWN_SOLID=1: the player runs into it, as it was (--throw-test S).
    static const bool solid = std::getenv("BIOMES_THROWN_SOLID") != nullptr;
    if (!solid) thrown_.insert(h);
    return h;
}

uint32_t PhysicsWorld::add_ragdoll(const RagdollPart* parts, int n, float density, const float vel[3]) {
    if (!impl_ || !parts || n < 1) return 0;
    JPH::Ref<JPH::RagdollSettings> rs = new JPH::RagdollSettings();
    rs->mSkeleton = new JPH::Skeleton();
    for (int i = 0; i < n; ++i) {
        const int par = parts[i].parent;
        if (par >= i) return 0;                       // parents come first
        rs->mSkeleton->AddJoint(std::string("p") + std::to_string(i), par);
    }
    rs->mParts.resize(size_t(n));
    // Every part against every other: off. The group's id must be unique
    // in the system (Jolt's own rule), so it is the handle.
    const uint32_t h = impl_->next_ragdoll++;
    JPH::Ref<JPH::GroupFilterTable> filter = new JPH::GroupFilterTable(JPH::uint(n));
    for (int a = 0; a < n; ++a)
        for (int b = a + 1; b < n; ++b) filter->DisableCollision(JPH::CollisionGroup::SubGroupID(a),
                                                                 JPH::CollisionGroup::SubGroupID(b));
    for (int i = 0; i < n; ++i) {
        const RagdollPart& P = parts[i];
        JPH::RagdollSettings::Part& part = rs->mParts[size_t(i)];
        JPH::Ref<JPH::Shape> shape;
        const float r = (std::max)(P.radius, 0.02f);
        if (P.half > 0.005f) {
            JPH::CapsuleShapeSettings cs(P.half, r);
            cs.SetDensity(density);
            shape = cs.Create().Get();
        } else {
            JPH::SphereShapeSettings ss(r);
            ss.SetDensity(density);
            shape = ss.Create().Get();
        }
        part.SetShape(shape);
        part.mPosition = JPH::RVec3(P.pos[0], P.pos[1], P.pos[2]);
        part.mRotation = JPH::Quat(P.rot[0], P.rot[1], P.rot[2], P.rot[3]).Normalized();
        part.mMotionType = JPH::EMotionType::Dynamic;
        part.mObjectLayer = Layers::MOVING;
        part.mFriction = 0.9f;
        part.mRestitution = 0.05f;
        part.mLinearDamping = 0.1f;
        // A dead limb is not a pendulum: without this a lower leg pinned
        // between its joint limit and the ground hums at a quarter of a
        // metre a second for as long as anyone watches.
        part.mAngularDamping = 1.2f;
        part.mNumVelocityStepsOverride = 16;
        part.mNumPositionStepsOverride = 6;
        part.mMotionQuality = JPH::EMotionQuality::LinearCast;
        part.mCollisionGroup = JPH::CollisionGroup(filter, JPH::CollisionGroup::GroupID(h),
                                                   JPH::CollisionGroup::SubGroupID(i));
        part.mLinearVelocity = JPH::Vec3(vel[0], vel[1], vel[2]);
        if (P.parent >= 0) {
            JPH::Ref<JPH::SwingTwistConstraintSettings> c = new JPH::SwingTwistConstraintSettings();
            c->mSpace = JPH::EConstraintSpace::WorldSpace;
            c->mPosition1 = c->mPosition2 = JPH::RVec3(P.joint[0], P.joint[1], P.joint[2]);
            JPH::Vec3 tw(P.twist[0], P.twist[1], P.twist[2]);
            tw = tw.LengthSq() > 1e-8f ? tw.Normalized() : JPH::Vec3(0, 1, 0);
            c->mTwistAxis1 = c->mTwistAxis2 = tw;
            c->mPlaneAxis1 = c->mPlaneAxis2 = tw.GetNormalizedPerpendicular();
            const float cone = JPH::DegreesToRadians(P.cone_deg), twist = JPH::DegreesToRadians(P.twist_deg);
            c->mNormalHalfConeAngle = cone;
            c->mPlaneHalfConeAngle = cone;
            c->mTwistMinAngle = -twist;
            c->mTwistMaxAngle = twist;
            // Joint friction, by the part's own size: dead flesh and
            // sinew drag. Without it a limb swings freely to its limits.
            c->mMaxFrictionTorque = 40.0f * r * r * (P.half + r);
            part.mToParent = c;
        }
    }
    rs->Stabilize();
    rs->CalculateBodyIndexToConstraintIndex();
    JPH::Ref<JPH::Ragdoll> rd = rs->CreateRagdoll(JPH::CollisionGroup::GroupID(h), h, &impl_->system);
    if (!rd) return 0;
    rd->AddToPhysicsSystem(JPH::EActivation::Activate);
    impl_->ragdolls[h] = rd;
    return h;
}

void PhysicsWorld::remove_ragdoll(uint32_t handle) {
    if (!impl_) return;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return;
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        wet_.erase(id.GetIndexAndSequenceNumber());
        asleep_surf_.erase(id.GetIndexAndSequenceNumber());
    }
    ragdoll_density_.erase(handle);
    it->second->RemoveFromPhysicsSystem();
    impl_->ragdolls.erase(it);
}

int PhysicsWorld::ragdoll_parts(uint32_t handle) const {
    if (!impl_) return 0;
    auto it = impl_->ragdolls.find(handle);
    return it == impl_->ragdolls.end() ? 0 : int(it->second->GetBodyCount());
}

bool PhysicsWorld::ragdoll_pose(uint32_t handle, int part, float pos[3], float rot[4]) const {
    if (!impl_) return false;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end() || part < 0 || size_t(part) >= it->second->GetBodyCount()) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    JPH::RVec3 p;
    JPH::Quat q;
    bi.GetPositionAndRotation(it->second->GetBodyID(part), p, q);
    pos[0] = float(p.GetX()); pos[1] = float(p.GetY()); pos[2] = float(p.GetZ());
    rot[0] = q.GetX(); rot[1] = q.GetY(); rot[2] = q.GetZ(); rot[3] = q.GetW();
    return true;
}

float PhysicsWorld::ragdoll_speed(uint32_t handle, bool& asleep, int* fastest, float* mean) const {
    asleep = true;
    if (!impl_) return 0.0f;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return 0.0f;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    float top = 0.0f, mv = 0.0f, mm = 0.0f;
    int i = 0;
    const JPH::BodyLockInterface& li = impl_->system.GetBodyLockInterface();
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        if (bi.IsActive(id)) asleep = false;
        const float v = bi.GetLinearVelocity(id).Length();
        if (v > top) { top = v; if (fastest) *fastest = i; }
        if (mean) {
            JPH::BodyLockRead lock(li, id);
            if (lock.Succeeded()) {
                const float inv = lock.GetBody().GetMotionProperties()->GetInverseMass();
                const float m = inv > 0.0f ? 1.0f / inv : 0.0f;
                mv += m * v;
                mm += m;
            }
        }
        ++i;
    }
    if (mean) *mean = mm > 0.0f ? mv / mm : 0.0f;
    return top;
}

void PhysicsWorld::ragdoll_damping(uint32_t handle, float linear, float angular) {
    if (!impl_) return;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return;
    const JPH::BodyLockInterface& li = impl_->system.GetBodyLockInterface();
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        JPH::BodyLockWrite lock(li, id);
        if (!lock.Succeeded()) continue;
        JPH::MotionProperties* mp = lock.GetBody().GetMotionProperties();
        mp->SetLinearDamping(linear);
        mp->SetAngularDamping(angular);
    }
}

void PhysicsWorld::ragdoll_sleep(uint32_t handle) {
    if (!impl_) return;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        bi.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        bi.DeactivateBody(id);
    }
}

float PhysicsWorld::ragdoll_mass(uint32_t handle) const {
    if (!impl_) return 0.0f;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return 0.0f;
    float m = 0.0f;
    const JPH::BodyLockInterface& li = impl_->system.GetBodyLockInterface();
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        JPH::BodyLockRead lock(li, id);
        if (lock.Succeeded()) {
            const float inv = lock.GetBody().GetMotionProperties()->GetInverseMass();
            if (inv > 0.0f) m += 1.0f / inv;
        }
    }
    return m;
}

void PhysicsWorld::ragdoll_impulse(uint32_t handle, const float point[3], const float impulse[3]) {
    if (!impl_) return;
    auto it = impl_->ragdolls.find(handle);
    if (it == impl_->ragdolls.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::RVec3 at(point[0], point[1], point[2]);
    JPH::BodyID best;
    float bd = 1e30f;
    for (const JPH::BodyID& id : it->second->GetBodyIDs()) {
        const float d = float((bi.GetCenterOfMassPosition(id) - at).LengthSq());
        if (d < bd) { bd = d; best = id; }
    }
    if (!best.IsInvalid()) bi.AddImpulse(best, JPH::Vec3(impulse[0], impulse[1], impulse[2]), at);
}

size_t PhysicsWorld::ragdolls() const { return impl_ ? impl_->ragdolls.size() : 0; }

void PhysicsWorld::remove_body(uint32_t handle) {
    if (!impl_) return;
    // Jolt reuses a handle's index, so a watch left on a body that has gone
    // would start reporting another body's contacts as its own.
    if (watching_.load(std::memory_order_relaxed) != 0) watch_contacts(handle, false);
    std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.find(handle);
    if (it == props_.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (bi.GetMotionType(it->second) == JPH::EMotionType::Dynamic && dynamic_props_ > 0) --dynamic_props_;
    bi.RemoveBody(it->second);
    bi.DestroyBody(it->second);
    props_.erase(it);
    float_density_.erase(handle);
    thrown_.erase(handle);
    led_.erase(handle);
    wet_.erase(handle);
    asleep_surf_.erase(handle);
    was_.erase(handle);
    going_.erase(handle);
}

bool PhysicsWorld::body_pose(uint32_t handle, float pos[3], float rot[4], bool& active) const {
    if (!impl_) return false;
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator it = props_.find(handle);
    if (it == props_.end()) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    JPH::RVec3 p;
    JPH::Quat q;
    bi.GetPositionAndRotation(it->second, p, q);
    pos[0] = float(p.GetX()); pos[1] = float(p.GetY()); pos[2] = float(p.GetZ());
    rot[0] = q.GetX(); rot[1] = q.GetY(); rot[2] = q.GetZ(); rot[3] = q.GetW();
    active = bi.IsActive(it->second);
    return true;
}

bool PhysicsWorld::body_velocity(uint32_t handle, float lin[3], float ang[3]) const {
    if (!impl_) return false;
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator it = props_.find(handle);
    if (it == props_.end()) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::Vec3 v = bi.GetLinearVelocity(it->second), w = bi.GetAngularVelocity(it->second);
    lin[0] = v.GetX(); lin[1] = v.GetY(); lin[2] = v.GetZ();
    ang[0] = w.GetX(); ang[1] = w.GetY(); ang[2] = w.GetZ();
    return true;
}

uint32_t PhysicsWorld::add_hinge(uint32_t body, uint32_t anchor, const float point[3],
                                 const float axis[3]) {
    if (!impl_) return 0;
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator a = props_.find(body);
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator b = props_.find(anchor);
    if (a == props_.end() || b == props_.end()) return 0;
    JPH::Vec3 ax(axis[0], axis[1], axis[2]);
    if (ax.LengthSq() < 1e-8f) return 0;
    ax = ax.Normalized();
    // Any direction square to the axis will do for the hinge's zero angle.
    JPH::Vec3 nrm = JPH::Vec3::sAxisY().Cross(ax);
    if (nrm.LengthSq() < 1e-8f) nrm = JPH::Vec3::sAxisX().Cross(ax);
    nrm = nrm.Normalized();
    JPH::HingeConstraintSettings cs;
    cs.mSpace = JPH::EConstraintSpace::WorldSpace;
    cs.mPoint1 = cs.mPoint2 = JPH::RVec3(point[0], point[1], point[2]);
    cs.mHingeAxis1 = cs.mHingeAxis2 = ax;
    cs.mNormalAxis1 = cs.mNormalAxis2 = nrm;
    JPH::TwoBodyConstraint* c = impl_->system.GetBodyInterface().CreateConstraint(&cs, a->second, b->second);
    if (!c) return 0;
    impl_->system.AddConstraint(c);
    const uint32_t h = ++next_hinge_;
    impl_->hinges[h] = c;
    return h;
}

void PhysicsWorld::remove_hinge(uint32_t handle) {
    if (!impl_ || !handle) return;
    std::unordered_map<uint32_t, JPH::Ref<JPH::TwoBodyConstraint> >::iterator it = impl_->hinges.find(handle);
    if (it == impl_->hinges.end()) return;
    impl_->system.RemoveConstraint(it->second);
    impl_->hinges.erase(it);
}

void PhysicsWorld::watch_contacts(uint32_t handle, bool on) {
    std::lock_guard<std::mutex> lock(touch_mu_);
    std::vector<uint32_t>::iterator it =
        std::find(contact_watch_.begin(), contact_watch_.end(), handle);
    if (on) {
        if (it == contact_watch_.end()) contact_watch_.push_back(handle);
    } else if (it != contact_watch_.end()) {
        contact_watch_.erase(it);
    }
    watching_.store(int(contact_watch_.size()), std::memory_order_relaxed);
}

void PhysicsWorld::note_contact(uint32_t h1, uint32_t h2, const float point[3]) {
    if (watching_.load(std::memory_order_relaxed) == 0) return;
    std::lock_guard<std::mutex> lock(touch_mu_);
    for (int side = 0; side < 2; ++side) {
        const uint32_t me = side ? h2 : h1, other = side ? h1 : h2;
        if (std::find(contact_watch_.begin(), contact_watch_.end(), me) == contact_watch_.end())
            continue;
        if (touches_.size() >= 64) return;   // a frame's worth is plenty
        Touch t;
        t.body = me;
        t.other = other;
        t.prop = props_.count(other) != 0;
        for (int k = 0; k < 3; ++k) t.point[k] = point[k];
        touches_.push_back(t);
    }
}

void PhysicsWorld::note_contact_now(uint32_t h1, uint32_t h2, float up) {
    std::lock_guard<std::mutex> lock(touch_mu_);
    for (int side = 0; side < 2; ++side) {
        const uint32_t me = side ? h2 : h1, other = side ? h1 : h2;
        if (std::find(contact_watch_.begin(), contact_watch_.end(), me) == contact_watch_.end()) continue;
        // The normal runs from h1 to h2, so what holds h2 up points up along it.
        const bool ground = (side ? up : -up) > 0.5f && props_.count(other) == 0;
        bool& g = contact_now_[me];
        g = g || ground;
    }
}

void PhysicsWorld::set_body_damping(uint32_t handle, float linear, float angular) {
    if (!impl_) return;
    std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.find(handle);
    if (it == props_.end()) return;
    JPH::BodyLockWrite lock(impl_->system.GetBodyLockInterface(), it->second);
    if (!lock.Succeeded()) return;
    JPH::MotionProperties* mp = lock.GetBody().GetMotionProperties();
    if (!mp) return;
    mp->SetLinearDamping(linear < 0.0f ? 0.0f : linear);
    mp->SetAngularDamping(angular < 0.0f ? 0.0f : angular);
}

void PhysicsWorld::rest_body(uint32_t handle) {
    if (!impl_) return;
    std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.find(handle);
    if (it == props_.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    bi.SetLinearAndAngularVelocity(it->second, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    bi.DeactivateBody(it->second);
}

bool PhysicsWorld::body_point_velocity(uint32_t handle, const float p[3], float v[3]) const {
    if (!impl_) return false;
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator it = props_.find(handle);
    if (it == props_.end()) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::Vec3 w = bi.GetPointVelocity(it->second, JPH::RVec3(p[0], p[1], p[2]));
    v[0] = w.GetX(); v[1] = w.GetY(); v[2] = w.GetZ();
    return true;
}

bool PhysicsWorld::body_impact_mass(uint32_t handle, const float point[3], const float dir[3],
                                    float& mass) const {
    mass = 0.0f;
    if (!impl_) return false;
    std::unordered_map<uint32_t, JPH::BodyID>::const_iterator it = props_.find(handle);
    if (it == props_.end()) return false;
    JPH::Vec3 n(dir[0], dir[1], dir[2]);
    const float nl = n.Length();
    if (nl < 1e-6f) return false;
    n /= nl;
    const JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), it->second);
    if (!lock.Succeeded()) return false;
    const JPH::Body& b = lock.GetBody();
    if (!b.IsDynamic()) return false;
    const JPH::Vec3 r(JPH::RVec3(point[0], point[1], point[2]) - b.GetCenterOfMassPosition());
    const JPH::Vec3 rn = r.Cross(n);
    const float denom = b.GetMotionProperties()->GetInverseMass() +
                        rn.Dot(b.GetInverseInertia().Multiply3x3(rn));
    if (denom < 1e-9f) return false;
    mass = 1.0f / denom;
    return true;
}

void PhysicsWorld::set_body_velocity(uint32_t handle, const float lin[3], const float ang[3]) {
    if (!impl_) return;
    std::unordered_map<uint32_t, JPH::BodyID>::iterator it = props_.find(handle);
    if (it == props_.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    bi.SetLinearAndAngularVelocity(it->second, JPH::Vec3(lin[0], lin[1], lin[2]),
                                   JPH::Vec3(ang[0], ang[1], ang[2]));
    // Jolt does not wake a body for this, and a velocity on a sleeping body
    // is simply not integrated: a blast's thrown trees stood where they were.
    const bool moving = lin[0] != 0.0f || lin[1] != 0.0f || lin[2] != 0.0f ||
                        ang[0] != 0.0f || ang[1] != 0.0f || ang[2] != 0.0f;
    if (moving) bi.ActivateBody(it->second);
}

void PhysicsWorld::remove_chunk(const ChunkKey& key) {
    if (!impl_) return;
    std::unordered_map<ChunkKey, JPH::BodyID, ChunkKeyHash>::iterator it = bodies_.find(key);
    if (it == bodies_.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::uint32 bid = it->second.GetIndexAndSequenceNumber();
    if (body_is_mesh_.erase(bid)) --mesh_bodies_;
    body_lod_.erase(bid);
    bi.RemoveBody(it->second);
    bi.DestroyBody(it->second);
    bodies_.erase(it);
}

PhysicsWorld::UpProbe PhysicsWorld::probe_up(float x, float y, float z, float len) const {
    UpProbe p;
    if (!impl_) return p;
    const JPH::RRayCast ray(JPH::RVec3(x, y, z), JPH::Vec3(0.0f, len, 0.0f));
    for (int pass = 0; pass < 2; ++pass) {
        JPH::RayCastSettings rs;
        rs.SetBackFaceMode(pass == 0 ? JPH::EBackFaceMode::IgnoreBackFaces
                                     : JPH::EBackFaceMode::CollideWithBackFaces);
        JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> col;
        impl_->system.GetNarrowPhaseQuery().CastRay(ray, rs, col);
        if (!col.HadHit()) continue;
        const float d = col.mHit.mFraction * len;
        if (pass == 0) { p.hit_front = true; p.dist_front = d; }
        else {
            p.hit_any = true; p.dist_any = d;
            const JPH::uint32 bid = col.mHit.mBodyID.GetIndexAndSequenceNumber();
            std::unordered_map<JPH::uint32, int>::const_iterator l = body_lod_.find(bid);
            p.lod = l == body_lod_.end() ? -1 : l->second;
            p.is_mesh = body_is_mesh_.count(bid) ? 1 : 0;
        }
    }
    return p;
}

float PhysicsWorld::probe_ray(const float from[3], const float dir[3], float len, int& prop) const {
    prop = 0;
    if (!impl_) return -1.0f;
    const JPH::RRayCast ray(JPH::RVec3(from[0], from[1], from[2]),
                            JPH::Vec3(dir[0], dir[1], dir[2]) * len);
    JPH::RayCastSettings rs;
    JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> col;
    impl_->system.GetNarrowPhaseQuery().CastRay(ray, rs, col);
    if (!col.HadHit()) return -1.0f;
    prop = props_.count(col.mHit.mBodyID.GetIndexAndSequenceNumber()) ? 1 : 0;
    return col.mHit.mFraction * len;
}

float PhysicsWorld::static_ray(const float from[3], const float dir[3], float len, float n[3]) const {
    if (!impl_) return -1.0f;
    const JPH::RRayCast ray(JPH::RVec3(from[0], from[1], from[2]), JPH::Vec3(dir[0], dir[1], dir[2]) * len);
    JPH::RayCastSettings rs;
    JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> col;
    struct OnlyStatic : public JPH::BodyFilter {
        bool ShouldCollideLocked(const JPH::Body& b) const override { return b.IsStatic(); }
    } filter;
    impl_->system.GetNarrowPhaseQuery().CastRay(ray, rs, col, {}, {}, filter);
    if (!col.HadHit()) return -1.0f;
    JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), col.mHit.mBodyID);
    if (!lock.Succeeded()) return -1.0f;
    const JPH::RVec3 at = ray.GetPointOnRay(col.mHit.mFraction);
    JPH::Vec3 nn = lock.GetBody().GetWorldSpaceSurfaceNormal(col.mHit.mSubShapeID2, at);
    // A back face (a mesh hit from behind): the side the ray came from.
    if (nn.Dot(JPH::Vec3(dir[0], dir[1], dir[2])) > 0.0f) nn = -nn;
    n[0] = nn.GetX(); n[1] = nn.GetY(); n[2] = nn.GetZ();
    return col.mHit.mFraction * len;
}

float PhysicsWorld::point_ray(const float a[3], const float b[3], float n[3]) const {
    n[0] = n[1] = n[2] = 0.0f;
    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l < 1e-5f) return -1.0f;
    for (float& x : d) x /= l;
    int prop = 0;
    const float any = probe_ray(a, d, l, prop);
    const float fixed = static_ray(a, d, l, n);
    if (fixed >= 0.0f && (any < 0.0f || fixed <= any + 1e-3f)) return fixed;
    n[0] = n[1] = n[2] = 0.0f;
    return any;
}

float PhysicsWorld::static_sweep(const float from[3], const float dir[3], float len, float r) const {
    if (!impl_) return -1.0f;
    JPH::SphereShape ball(r);
    ball.SetEmbedded();
    const JPH::RShapeCast cast(&ball, JPH::Vec3::sReplicate(1.0f),
                               JPH::RMat44::sTranslation(JPH::RVec3(from[0], from[1], from[2])),
                               JPH::Vec3(dir[0], dir[1], dir[2]) * len);
    JPH::ShapeCastSettings ss;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> col;
    struct OnlyStatic : public JPH::BodyFilter {
        bool ShouldCollideLocked(const JPH::Body& b) const override { return b.IsStatic(); }
    } filter;
    impl_->system.GetNarrowPhaseQuery().CastShape(cast, ss, JPH::RVec3(from[0], from[1], from[2]), col, {}, {}, filter);
    return col.HadHit() ? col.mHit.mFraction * len : -1.0f;
}

void PhysicsWorld::character_contacts(int& total, int& props) const {
    total = props = 0;
    if (!impl_ || !impl_->character) return;
    const JPH::CharacterVirtual::ContactList& cl = impl_->character->GetActiveContacts();
    for (size_t i = 0; i < cl.size(); ++i) {
        ++total;
        if (props_.count(cl[i].mBodyB.GetIndexAndSequenceNumber())) ++props;
    }
}

int PhysicsWorld::chunk_shape(const ChunkKey& k) const {
    std::unordered_map<ChunkKey, JPH::BodyID, ChunkKeyHash>::const_iterator it = bodies_.find(k);
    if (it == bodies_.end()) return 0;
    return body_is_mesh_.count(it->second.GetIndexAndSequenceNumber()) ? 2 : 1;
}

int PhysicsWorld::character_ground_lod() const {
    if (!impl_ || !impl_->character) return -1;
    const JPH::BodyID id = impl_->character->GetGroundBodyID();
    if (id.IsInvalid()) return -1;
    std::unordered_map<JPH::uint32, int>::const_iterator it =
        body_lod_.find(id.GetIndexAndSequenceNumber());
    return it == body_lod_.end() ? -1 : it->second;
}

uint32_t PhysicsWorld::character_ground_body() const {
    if (!impl_ || !impl_->character || !impl_->character->IsSupported()) return 0;
    const JPH::BodyID id = impl_->character->GetGroundBodyID();
    return id.IsInvalid() ? 0 : id.GetIndexAndSequenceNumber();
}

void PhysicsWorld::carry_character(const float d[3]) {
    if (!impl_ || !impl_->character) return;
    impl_->character->SetPosition(impl_->character->GetPosition() + JPH::Vec3(d[0], d[1], d[2]));
}

void PhysicsWorld::place_character(float x, float y, float z) {
    if (!impl_ || !impl_->character) return;
    impl_->character->SetPosition(JPH::RVec3(x, y, z));
    impl_->character->SetLinearVelocity(JPH::Vec3::sZero());
    // A teleport is not motion: the next step must not read the jump in
    // water height between the old place and the new as the sea rising.
    player_.sea_here = false;
    player_.medium = Medium::Dry;
}

void PhysicsWorld::launch_character(float vy) {
    player_.pending_launch = vy;
}

void PhysicsWorld::knock_character(const float v[3]) {
    player_.knock[0] += v[0];
    player_.knock[1] += v[2];
    if (v[1] > player_.pending_launch) player_.pending_launch = v[1];
}

int PhysicsWorld::blast(const float c[3], float radius, float speed, float lift) {
    if (!impl_ || radius <= 0.0f) return 0;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::RVec3 at(c[0], c[1], c[2]);
    int n = 0;
    auto shove = [&](const JPH::BodyID& id) {
        if (bi.GetMotionType(id) != JPH::EMotionType::Dynamic) return;
        const JPH::RVec3 p = bi.GetCenterOfMassPosition(id);
        JPH::Vec3 d = JPH::Vec3(p - at);
        const float dist = d.Length();
        if (dist > radius) return;
        const float fall = 1.0f - dist / radius;
        d = dist > 1e-4f ? d / dist : JPH::Vec3(0, 1, 0);
        float mass = 0.0f;
        {
            JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), id);
            if (lock.Succeeded()) {
                const float inv = lock.GetBody().GetMotionProperties()->GetInverseMass();
                mass = inv > 0.0f ? 1.0f / inv : 0.0f;
            }
        }
        if (mass <= 0.0f) return;
        bi.AddImpulse(id, (d * speed + JPH::Vec3(0, lift, 0)) * (fall * mass));
        ++n;
    };
    for (const auto& p : props_) shove(p.second);
    for (const auto& r : impl_->ragdolls)
        for (const JPH::BodyID& id : r.second->GetBodyIDs()) shove(id);
    return n;
}

void PhysicsWorld::set_push_strength(float newtons) {
    if (!impl_ || !impl_->character) return;
    impl_->character->SetMaxStrength(newtons > 0.0f ? newtons : 0.0f);
}

void PhysicsWorld::update(float dt, float vx, float vz, bool jump, float swim) {
    step_player(dt, vx, vz, jump, swim);
    update_bodies(dt);
}

void PhysicsWorld::step_player(float dt, float vx, float vz, bool jump, float swim) {
    if (!impl_ || !impl_->character) return;
    if (dt > 0.05f) dt = 0.05f;
    if (held_) {
        // CARRIED (a raft's passenger, ADR-023): at the seat, dry, still --
        // no gravity, no water, no medium -- so stamina, breath and the
        // swim do not see the sea under a raft.
        impl_->character->SetPosition(JPH::RVec3(held_at_[0], held_at_[1], held_at_[2]));
        impl_->character->SetLinearVelocity(JPH::Vec3::sZero());
        player_.medium = Medium::Dry;
        player_.sea_here = false;
        player_.submerged = 0.0f;
        player_.diving = false;
        player_.pending_launch = 0.0f;
        player_.knock[0] = player_.knock[1] = 0.0f;
        vx = vz = 0.0f;
    } else {
        step_body(impl_->character.GetPtr(), player_, dt, vx, vz, jump, swim);
    }
    // What it ended up leaning on, and anything it walked into. Jolt's contact normal points towards the
    // character, so walking INTO something is a negative dot with where the
    // feet were asked to go. The character's own step has just run, so the
    // contact list is this frame's.
    push_ = Push();
    bumps_.clear();
    for (std::unordered_map<uint32_t, float>::iterator it = bump_cd_.begin(); it != bump_cd_.end();) {
        it->second -= dt;
        if (it->second <= 0.0f) it = bump_cd_.erase(it); else ++it;
    }
    {
        const float want_len = std::sqrt(vx * vx + vz * vz);
        const bool want_move = want_len > 1e-2f;
        const JPH::Vec3 want = want_move ? JPH::Vec3(vx / want_len, 0.0f, vz / want_len)
                                         : JPH::Vec3::sZero();
        const JPH::CharacterVirtual::ContactList& cl = impl_->character->GetActiveContacts();
        JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
        const float char_mass = impl_->character->GetMass();
        met_.clear();
        for (auto it = bump_led_.begin(); it != bump_led_.end();) it = (it->second -= dt) <= 0.0f ? bump_led_.erase(it) : std::next(it);
        std::vector<uint32_t> touching, touching_led;
        for (size_t i = 0; i < cl.size(); ++i) {
            const uint32_t h = cl[i].mBodyB.GetIndexAndSequenceNumber();
            const bool is_led = led(h);
            if (cl[i].mMotionTypeB != JPH::EMotionType::Dynamic && !is_led) continue;
            if (!props_.count(h)) continue;
            (is_led ? touching_led : touching).push_back(h);
            // Jolt's contact normal points AT the character, so walking
            // into it is a negative dot with where the feet were asked to go.
            const float into = want_move ? -cl[i].mContactNormal.Dot(want) : 0.0f;
            JPH::RefConst<JPH::Shape> sh = bi.GetShape(cl[i].mBodyB);
            const float m = sh ? sh->GetMassProperties().mMass : 0.0f;
            {
                // Only what is really touched: Jolt's list has what is a hand's breadth off too.
                const bool on_it = cl[i].mContactNormal.GetY() > 0.5f && impl_->character->IsSupported();
                Met q;
                q.body = h;
                q.pressed = cl[i].mDistance < 0.05f && (into > 0.1f || on_it);
                q.at[0] = float(cl[i].mPosition.GetX()); q.at[1] = float(cl[i].mPosition.GetY()); q.at[2] = float(cl[i].mPosition.GetZ());
                if (is_led && q.pressed) {
                    // What it would be given: their weight, the shove, and the knock below.
                    JPH::Vec3 j = JPH::Vec3::sZero();
                    if (on_it) j -= JPH::Vec3(0.0f, char_mass * kGravity * dt, 0.0f);
                    JPH::Vec3 off = -cl[i].mContactNormal;
                    off.SetY(0.0f);
                    const float ol = off.Length();
                    if (into > 0.0f && ol > 1e-3f) {
                        j += off / ol * (impl_->character->GetMaxStrength() * into * dt);
                        const float closing = into * want_len;
                        if (closing >= kBumpMinSpeed && std::fabs(cl[i].mContactNormal.GetY()) <= 0.707f && !bump_led_.count(h) &&
                            std::find(touched_led_.begin(), touched_led_.end(), h) == touched_led_.end()) {
                            j += off / ol * ((std::min)(char_mass * bump_transfer_, m) * closing);
                            bump_led_[h] = kBumpCooldown;
                        }
                    }
                    q.impulse[0] = j.GetX(); q.impulse[1] = j.GetY(); q.impulse[2] = j.GetZ();
                }
                met_.push_back(q);
            }
            if (into > 0.25f && m > push_.mass) {
                push_.on = true;
                push_.body = h;
                push_.mass = m;
                push_.speed = bi.GetLinearVelocity(cl[i].mBodyB).Length();
            }
            if (is_led) continue;
            // The bump: a NEW contact only, off cooldown, coming in fast
            // enough to be a knock rather than a lean, and on a normal
            // within 45 degrees of level -- standing on a log must not
            // punt it into the ground.
            const bool fresh = std::find(touched_.begin(), touched_.end(), h) == touched_.end();
            if (!fresh || into <= 0.0f || bump_cd_.count(h)) continue;
            const float closing = into * want_len;
            if (closing < kBumpMinSpeed || std::fabs(cl[i].mContactNormal.GetY()) > 0.707f) continue;
            JPH::Vec3 dir = -cl[i].mContactNormal;
            dir.SetY(0.0f);
            const float dl = dir.Length();
            if (dl < 1e-3f) continue;
            dir /= dl;
            // NOTHING LEAVES FASTER THAN IT WAS WALKED INTO. The character's
            // whole momentum is right for a log heavier than they are; given
            // to a 0.7 kg torch it was 800 m/s, and one run into in the air
            // was a kilometre off two seconds later.
            const float j = (std::min)(char_mass * bump_transfer_, m) * closing;
            bi.AddImpulse(cl[i].mBodyB, dir * j, cl[i].mPosition);
            bump_cd_[h] = kBumpCooldown;
            Bump b;
            b.body = h; b.speed = closing; b.impulse = j; b.mass = m;
            bumps_.push_back(b);
        }
        touched_.swap(touching);
        touched_led_.swap(touching_led);
    }
}

void PhysicsWorld::update_bodies(float dt, float left) {
    if (!impl_) return;
    if (dt > 0.05f) dt = 0.05f;
    if (dt <= 0.0f) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (const auto& g : going_) {
        const auto it = props_.find(g.first);
        const Pose& p = g.second;
        if (it != props_.end())
            bi.MoveKinematic(it->second, JPH::RVec3(p.pos[0], p.pos[1], p.pos[2]),
                             JPH::Quat(p.rot[0], p.rot[1], p.rot[2], p.rot[3]).Normalized(), (std::max)(left, dt));
    }
    // Where everything that moves is before it does, for drawing it between.
    was_.clear();
    impl_->system.GetActiveBodies(JPH::EBodyType::RigidBody, impl_->active);
    for (const JPH::BodyID& id : impl_->active) {
        JPH::RVec3 p;
        JPH::Quat q;
        bi.GetPositionAndRotation(id, p, q);
        was_[id.GetIndexAndSequenceNumber()] = {{float(p.GetX()), float(p.GetY()), float(p.GetZ())},
                                                {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
    }
    // The static bodies still need the broadphase kept current as chunks come
    // and go. A falling log is the one dynamic body; two collision steps at
    // the 50 ms clamp keep a toppling trunk from tunnelling a heightfield.
    if (watching_.load(std::memory_order_relaxed) != 0 || !touches_.empty() || !contact_now_.empty()) {
        std::lock_guard<std::mutex> lock(touch_mu_);
        touches_.clear();
        contact_now_.clear();
    }
    float_bodies(dt);
    impl_->system.Update(dt, dt > 0.02f ? 2 : 1, &impl_->temp, impl_->jobs.get());
}

void PhysicsWorld::draw_between(uint32_t key, float pos[3], float rot[4]) const {
    if (between_ >= 1.0f) return;
    const auto it = was_.find(key);
    if (it == was_.end()) return;
    const Pose& w = it->second;
    float d2 = 0.0f, dot = 0.0f, l2 = 0.0f;
    for (int k = 0; k < 3; ++k) d2 += (pos[k] - w.pos[k]) * (pos[k] - w.pos[k]);
    if (d2 > 4.0f) return;                        // put there, not moved there
    for (int k = 0; k < 4; ++k) dot += rot[k] * w.rot[k];
    const float u = between_, s = dot < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 3; ++k) pos[k] = w.pos[k] + (pos[k] - w.pos[k]) * u;
    for (int k = 0; k < 4; ++k) { rot[k] = s * w.rot[k] * (1.0f - u) + rot[k] * u; l2 += rot[k] * rot[k]; }
    for (int k = 0; k < 4; ++k) rot[k] /= std::sqrt(l2);
}

bool PhysicsWorld::body_drawn(uint32_t handle, float pos[3], float rot[4]) const {
    bool active = false;
    if (!body_pose(handle, pos, rot, active)) return false;
    draw_between(handle, pos, rot);
    return true;
}

bool PhysicsWorld::ragdoll_drawn(uint32_t handle, int part, float pos[3], float rot[4]) const {
    if (!ragdoll_pose(handle, part, pos, rot)) return false;
    draw_between(impl_->ragdolls.find(handle)->second->GetBodyID(part).GetIndexAndSequenceNumber(), pos, rot);
    return true;
}

// --- What floats (ADR-026 phase 0) -----------------------------------------

void PhysicsWorld::set_float_density(uint32_t body, float kg_m3) {
    if (kg_m3 > 0.0f) float_density_[body] = kg_m3; else float_density_.erase(body);
}

void PhysicsWorld::set_ragdoll_float_density(uint32_t ragdoll, float kg_m3) {
    if (kg_m3 > 0.0f) ragdoll_density_[ragdoll] = kg_m3; else ragdoll_density_.erase(ragdoll);
}

void PhysicsWorld::water_bodies(std::vector<WaterBody>& out) const {
    out = wet_list_;
    if (!impl_) return;
    auto character = [&](const JPH::CharacterVirtual* c, const BodyState& b) {
        if (!c || b.submerged <= 0.0f) return;
        WaterBody wb;
        const JPH::RVec3 p = c->GetPosition();
        wb.pos[0] = float(p.GetX()); wb.pos[1] = float(p.GetY()); wb.pos[2] = float(p.GetZ());
        const JPH::Vec3 v = c->GetLinearVelocity();
        wb.vel[0] = v.GetX(); wb.vel[1] = v.GetY(); wb.vel[2] = v.GetZ();
        wb.half[0] = wb.half[1] = radius_;
        wb.depth = b.submerged;
        wb.mass = c->GetMass();
        wb.character = true;
        wb.key = b.walker ? wave_key(kWaveWalker, uint32_t(b.walker)) : wave_key(kWavePlayer, 0);
        out.push_back(wb);
    };
    if (!held_ && impl_->character) character(impl_->character.GetPtr(), player_);
    for (const auto& w : impl_->walkers) {
        std::unordered_map<int, BodyState>::const_iterator s = walker_state_.find(w.first);
        if (s != walker_state_.end()) character(w.second.GetPtr(), s->second);
    }
}

void PhysicsWorld::note_water(const WaterEvent& e) {
    if (water_events_.size() < 512) water_events_.push_back(e);
}

// Buoy every dynamic body the sea reaches, BEFORE the step that integrates
// it. One impulse a frame for the frame's whole dt, which is what Jolt's
// ApplyBuoyancyImpulse is: force x dt, applied at the centre of buoyancy, with
// its quadratic drag against still water (the waves move a body by moving
// the surface it floats on, not by current).
//
// The buoyancy factor Jolt takes is the water's density over the BODY's
// (Body::ApplyBuoyancyImpulse: fluid density = factor x mass / volume), so
// water / (mass / volume) is exactly 1000 kg/m^3 of water for any body whose
// mass is real, and water / its float density for one whose mass is not.
// Either way the acceleration is the physical one: buoyant g x (water /
// density) x the submerged share, drag in proportion to water / (density x
// volume).
void PhysicsWorld::float_bodies(float dt) {
    wet_list_.clear();
    if (!buoy_.on || !sea_.on || !column_height_ || dt <= 0.0f) {
        // Nothing is in water that is not there: forget it, so the events
        // start afresh when the sea comes back.
        wet_.clear();
        asleep_surf_.clear();
        return;
    }
    const JPH::BodyLockInterface& bli = impl_->system.GetBodyLockInterface();
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::Vec3 gravity = impl_->system.GetGravity();
    // No wave reaches higher than every train in phase over the swash: a body
    // whose lowest point is over that is dry, without asking the sea.
    const float reach = sea_.level + ww_total_amplitude(sea_.sea) + sea_.swash.runup + 0.5f;
    std::vector<JPH::BodyID> wake;
    auto float_one = [&](const JPH::BodyID& id, uint32_t key, float rho_set, WaterEvent::Kind kind,
                         uint32_t ext, uint64_t self) {
        const bool was = wet_.count(key) != 0;
        bool now = false, want_wake = false;
        float surf = 0.0f;
        WaterEvent e;
        {
            JPH::BodyLockWrite lock(bli, id);
            if (!lock.Succeeded()) return;
            JPH::Body& b = lock.GetBody();
            const bool is_led = b.IsKinematic() && kind == WaterEvent::Prop && led_.count(key) != 0;
            if (!b.IsDynamic() && !is_led) return;
            const JPH::AABox box = b.GetWorldSpaceBounds();
            const JPH::RVec3 com = b.GetCenterOfMassPosition();
            const float cx = float(com.GetX()), cy = float(com.GetY()), cz = float(com.GetZ());
            JPH::Vec3 n = JPH::Vec3::sAxisY();
            if (box.mMin.GetY() < reach) {
                const float ground = column_height_(cx, cz);
                const float depth = sea_.level - ground;
                ww_float3 wn;
                surf = sea_.level + ww_sea_at_n(cx, cz, sea_.time, sea_.sea, sea_.swash, depth, ground - cy, wn);
                n = JPH::Vec3(wn.x, wn.y, wn.z);
                if (n.GetY() < 0.2f) n = JPH::Vec3::sAxisY();
                // The wakes on top (phase 4): their height, and their slope
                // added to the sea's (a normal is minus the slope over one).
                float wh, wx, wz;
                if (wave_fn_ && wave_fn_(cx, cz, self, wh, wx, wz)) {
                    surf += wh;
                    const float ny = n.GetY();
                    n = JPH::Vec3(n.GetX() / ny - wx, 1.0f, n.GetZ() / ny - wz).Normalized();
                }
            }
            float total = 0.0f, sub = 0.0f;
            JPH::Vec3 cob = JPH::Vec3::sZero();
            if (box.mMin.GetY() < reach && box.mMin.GetY() < surf)
                b.GetSubmergedVolume(JPH::RVec3(cx, surf, cz), n.Normalized(), total, sub, cob);
            now = sub > 1e-7f;
            const float inv = b.GetMotionProperties()->GetInverseMassUnchecked();
            const float mass = inv > 0.0f ? 1.0f / inv : 0.0f;
            if (now) {
                const float rho = rho_set > 0.0f ? rho_set : (total > 1e-9f ? mass / total : buoy_.water_kg_m3);
                const float factor = buoy_.water_kg_m3 / (std::max)(rho, 1.0f);
                bool push = !is_led;
                if (is_led) {
                    asleep_surf_.erase(key);
                } else if (!b.IsActive()) {
                    // A body asleep in the water: leave it asleep while ITS
                    // water is still -- a log floating in a dug pit, where
                    // nothing moves -- and wake it once the surface it slept
                    // on has risen or fallen, which on the sea is the next
                    // wave. Waking it every step would keep every floating
                    // thing in the world awake for ever.
                    std::unordered_map<uint32_t, float>::iterator s = asleep_surf_.find(key);
                    if (s == asleep_surf_.end()) { asleep_surf_[key] = surf; push = false; }
                    else if (std::fabs(surf - s->second) < 0.02f) push = false;
                    else { asleep_surf_.erase(s); want_wake = true; }
                } else {
                    asleep_surf_.erase(key);
                }
                if (push) {
                    // The drag is against the WATER, which goes up and down with the wave:
                    // against still water it holds a body back from every crest, and in a
                    // storm one that only just floats was dragged 2 m under (as a swimmer
                    // once was). As the surface over it has moved since the last step.
                    const std::unordered_map<uint32_t, float>::const_iterator was_at = wet_.find(key);
                    // Gone by a metre down: what is sinking sinks through still water.
                    const float near_top = (std::max)(0.0f, (std::min)(1.0f, 1.0f - (surf - cy)));
                    const float rise = was_at == wet_.end() ? 0.0f : near_top * (surf - was_at->second) / dt;
                    b.ApplyBuoyancyImpulse(total, sub, cob, factor, buoy_.linear_drag, buoy_.angular_drag,
                                           JPH::Vec3(0.0f, (std::max)(-4.0f, (std::min)(4.0f, rise)), 0.0f), gravity, dt);
                }
            }
            if (now) {
                WaterBody wb;
                wb.pos[0] = cx; wb.pos[1] = cy; wb.pos[2] = cz;
                const JPH::Vec3 v = b.GetLinearVelocity();
                wb.vel[0] = v.GetX(); wb.vel[1] = v.GetY(); wb.vel[2] = v.GetZ();
                wb.half[0] = 0.5f * (box.mMax.GetX() - box.mMin.GetX());
                wb.half[1] = 0.5f * (box.mMax.GetZ() - box.mMin.GetZ());
                wb.depth = surf - box.mMin.GetY();
                wb.mass = mass;
                wb.key = self;
                wet_list_.push_back(wb);
            }
            if (now != was) {
                e.kind = kind;
                e.enter = now;
                e.id = ext;
                e.pos[0] = cx; e.pos[1] = cy; e.pos[2] = cz;
                const JPH::Vec3 v = b.GetLinearVelocity();
                e.vel[0] = v.GetX(); e.vel[1] = v.GetY(); e.vel[2] = v.GetZ();
                e.mass = mass;
            }
        }
        if (want_wake) wake.push_back(id);
        if (now) wet_[key] = surf;
        else if (was) { wet_.erase(key); asleep_surf_.erase(key); }
        if (now != was) note_water(e);
    };
    for (const auto& p : props_) {
        std::unordered_map<uint32_t, float>::const_iterator d = float_density_.find(p.first);
        float_one(p.second, p.first, d == float_density_.end() ? 0.0f : d->second, WaterEvent::Prop, p.first,
                  wave_key(kWaveProp, p.first));
    }
    for (const auto& r : impl_->ragdolls) {
        std::unordered_map<uint32_t, float>::const_iterator d = ragdoll_density_.find(r.first);
        const float rho = d == ragdoll_density_.end() ? 0.0f : d->second;
        for (const JPH::BodyID& id : r.second->GetBodyIDs())
            float_one(id, id.GetIndexAndSequenceNumber(), rho, WaterEvent::RagdollPart, r.first,
                      wave_key(kWaveRagdoll, id.GetIndexAndSequenceNumber()));
    }
    if (!wake.empty()) bi.ActivateBodies(wake.data(), int(wake.size()));
}

int PhysicsWorld::add_walker(float x, float y, float z) {
    if (!impl_ || !impl_->character_settings) return 0;
    const int id = next_walker_++;
    JPH::Ref<JPH::CharacterVirtual> c = new JPH::CharacterVirtual(
        impl_->character_settings, JPH::RVec3(x, y, z), JPH::Quat::sIdentity(), 0, &impl_->system);
    impl_->cvc.Add(c);
    c->SetCharacterVsCharacterCollision(&impl_->cvc);
    impl_->walkers[id] = c;
    walker_state_[id] = BodyState();
    walker_state_[id].walker = id;
    return id;
}

void PhysicsWorld::remove_walker(int id) {
    if (!impl_) return;
    auto it = impl_->walkers.find(id);
    if (it == impl_->walkers.end()) return;
    impl_->cvc.Remove(it->second);
    impl_->walkers.erase(it);
    walker_state_.erase(id);
}

void PhysicsWorld::place_walker(int id, float x, float y, float z) {
    if (!impl_) return;
    auto it = impl_->walkers.find(id);
    if (it == impl_->walkers.end()) return;
    it->second->SetPosition(JPH::RVec3(x, y, z));
    it->second->SetLinearVelocity(JPH::Vec3::sZero());
    walker_state_[id].sea_here = false;
    walker_state_[id].medium = Medium::Dry;
}

void PhysicsWorld::step_walker(int id, float dt, float vx, float vz, bool jump, float swim) {
    if (!impl_) return;
    auto it = impl_->walkers.find(id);
    if (it == impl_->walkers.end()) return;
    if (dt > 0.05f) dt = 0.05f;
    if (dt <= 0.0f) return;
    step_body(it->second.GetPtr(), walker_state_[id], dt, vx, vz, jump, swim);
}

bool PhysicsWorld::walker_position(int id, float out[3]) const {
    if (!impl_) return false;
    auto it = impl_->walkers.find(id);
    if (it == impl_->walkers.end()) return false;
    const JPH::RVec3 p = it->second->GetPosition();
    out[0] = float(p.GetX());
    out[1] = float(p.GetY());
    out[2] = float(p.GetZ());
    return true;
}

bool PhysicsWorld::walker_supported(int id) const {
    if (!impl_) return false;
    auto it = impl_->walkers.find(id);
    return it != impl_->walkers.end() && it->second->IsSupported();
}

Medium PhysicsWorld::walker_medium(int id) const {
    auto it = walker_state_.find(id);
    return it == walker_state_.end() ? Medium::Dry : it->second.medium;
}

// One character's step: the water over it, buoyancy or gravity, the asked-for
// horizontal velocity, and Jolt's ExtendedUpdate. The player's and every
// creature's, the same rules.
void PhysicsWorld::step_body(void* character, BodyState& b, float dt, float vx, float vz, bool jump,
                             float swim) {
    JPH::CharacterVirtual* c = static_cast<JPH::CharacterVirtual*>(character);
    const JPH::Vec3 gravity = impl_->system.GetGravity();
    float& pending_launch_ = b.pending_launch;
    Medium& medium_ = b.medium;
    bool& sea_here_ = b.sea_here;
    float& water_y_ = b.water_y;
    float& submerged_ = b.submerged;
    float& water_rate_ = b.water_rate;

    // Where the water is, from the same function the shader draws. Asked at
    // the start of the step, so a swimmer is judged against the surface it is
    // in now rather than one it will be in after moving -- a frame's lag at
    // most, which the buoyancy spring cannot tell from the wave itself.
    const bool on_ground = c->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    {
        const JPH::RVec3 at = c->GetPosition();
        const float fx = float(at.GetX()), fy = float(at.GetY()), fz = float(at.GetZ());
        const bool was_here = sea_here_;
        const float was_y = water_y_;
        const float was_sub = submerged_;
        sea_here_ = false;
        submerged_ = 0.0f;
        // In a ship's hold the sea is outside the planking.
        const bool in_hold = dry_fn_ && dry_fn_(fx, fy + 0.1f, fz);
        if (sea_.on && column_height_ && !in_hold) {
            // One rule everywhere (water_wave.h ww_sea_at): the water's
            // surface over the feet is sea level plus the deep sea's waves
            // weighted by the generated column's depth (none on land, so an
            // inland pit or a cave is still), plus the swash on the low beach
            // unless the feet are well under the generated ground (dug).
            const float ground = column_height_(fx, fz);
            const float depth = sea_.level - ground;
            water_y_ = sea_.level + ww_sea_at(fx, fz, sea_.time, sea_.sea, sea_.swash, depth, ground - fy);
            float wh, wx, wz;   // the wakes on top, less the body's own (phase 4)
            if (wave_fn_ && wave_fn_(fx, fz, b.walker ? wave_key(kWaveWalker, uint32_t(b.walker))
                                                      : wave_key(kWavePlayer, 0), wh, wx, wz))
                water_y_ += wh;
            // "Here" while the surface is within a body's height under the
            // feet too: a swimmer a crest throws clear is still over water,
            // and the surface's rate (below) must not restart.
            const float body = 2.0f * (half_height_ + radius_);
            const float sub = water_y_ - fy;
            sea_here_ = sub > -body;
            submerged_ = sub < 0.0f ? 0.0f : (sub > body ? body : sub);
        }
        // Going in or coming out (ADR-026 phase 0): what a splash hangs off.
        if ((was_sub > 0.0f) != (submerged_ > 0.0f)) {
            WaterEvent e;
            e.kind = b.walker ? WaterEvent::Walker : WaterEvent::Player;
            e.enter = submerged_ > 0.0f;
            e.id = uint32_t(b.walker);
            e.pos[0] = fx; e.pos[1] = fy; e.pos[2] = fz;
            const JPH::Vec3 v = c->GetLinearVelocity();
            e.vel[0] = v.GetX(); e.vel[1] = v.GetY(); e.vel[2] = v.GetZ();
            e.mass = c->GetMass();
            note_water(e);
        }
        // How fast the surface under the character is rising, ALONG ITS PATH
        // -- the wave's own motion and the swimmer crossing its slope, both of
        // which the body has to follow. Clamped because a step that streams
        // in after a stall has a meaningless dt.
        water_rate_ = 0.0f;
        if (sea_here_ && was_here && dt > 1e-4f) {
            const float r = (water_y_ - was_y) / dt;
            water_rate_ = r > 10.0f ? 10.0f : (r < -10.0f ? -10.0f : r);
        }

        // In the water with nothing underfoot is swimming, however little of
        // the body is wet: a swimmer lifted clear by a crest that then drops
        // away is still a swimmer, and calling that wading turned off the
        // buoyancy exactly when it was about to be needed. Standing on the
        // bottom is wading until the water is deep enough to float in.
        if (submerged_ <= 0.0f) {
            medium_ = Medium::Dry;
        } else if (!on_ground) {
            medium_ = Medium::Swimming;
        } else if (medium_ == Medium::Swimming) {
            if (submerged_ < kSwimLeave) medium_ = Medium::Wading;
        } else {
            medium_ = submerged_ > kSwimEnter ? Medium::Swimming : Medium::Wading;
        }
    }

    JPH::Vec3 v = c->GetLinearVelocity();
    float hscale = 1.0f;
    if (medium_ != Medium::Dry) {
        // Water drags at the legs: full speed at the waterline down to
        // swimming speed at the depth where swimming takes over. One curve
        // for both modes, so a frame that flickers between them in the
        // shallows does not jerk the speed.
        const float f = submerged_ / kSwimEnter;
        hscale = 1.0f - (1.0f - kSwimSpeed) * (f > 1.0f ? 1.0f : f);
    }
    if (medium_ != Medium::Swimming) b.diving = false;
    if (medium_ == Medium::Swimming) {
        // Archimedes, linearised: lift in proportion to how much of the body
        // is under, balancing gravity exactly at kFloatDepth. That is a spring
        // of stiffness g / kFloatDepth -- omega 4.0 rad/s at this gravity --
        // so the drag below is about 0.74 of critical: one small overshoot
        // when you drop in, then it rides the swell. Gravity here is 22, not
        // 9.81, so these are tuned to the world, not to the textbook.
        const float g = gravity.GetY();
        const float wet = submerged_ / kFloatDepth;
        float ay = g * (1.0f - wet);
        float intent = swim + (jump ? 1.0f : 0.0f);
        if (intent > 1.0f) intent = 1.0f;
        if (intent < -1.0f) intent = -1.0f;
        // Diving: the head under (the body's top below the surface), and the
        // swimmer asked to go down to get there -- a crest washing over a
        // floating head is not a dive. Out again, it ends.
        {
            const float body = 2.0f * (half_height_ + radius_);
            const float head_under = water_y_ - (float(c->GetPosition().GetY()) + body);
            // BIOMES_NO_DIVE=1 is the A/B: the surface swimmer's rules all the
            // way down, as before ADR-015 phase 7.
            static const bool no_dive = std::getenv("BIOMES_NO_DIVE") != nullptr;
            if (head_under <= 0.0f || no_dive) b.diving = false;
            else if (intent < 0.0f) b.diving = true;
        }
        if (b.diving) {
            // With no input a diver holds its depth -- standing on a channel's
            // floor to work the ore there, or hanging beside a face.
            const float target = kDiveSpeed * intent;
            const float k = 6.0f * dt > 1.0f ? 1.0f : 6.0f * dt;
            v.SetY(v.GetY() + (target - v.GetY()) * k);
        } else {
        // Thrust pushes against water, so it stops working once the body is
        // nearly out of it: a swimmer can lunge onto a ledge about a metre up
        // and cannot fly.
        if (intent < 0.0f || submerged_ > 0.3f) ay += 30.0f * intent;
        // Drag acts on velocity RELATIVE TO THE WATER. The first version
        // damped absolute velocity, which in a storm is a force holding the
        // swimmer down while a crest rises past at 3 m/s: --swim at sea state
        // 1 measured the feet 1.9 m under on average against a balance of
        // 1.35, and the eye under for 60% of frames. Scaled by how much of the
        // body is in the water, so a swimmer thrown clear falls like one.
        const float drag = 6.0f * (wet > 1.0f ? 1.0f : wet);
        v.SetY((v.GetY() + (ay + drag * water_rate_) * dt) / (1.0f + drag * dt));
        }
    } else {
        if (on_ground) {
            v.SetY(0.0f);
            if (jump) v.SetY(7.5f);
        } else {
            v += gravity * dt;
        }
    }
    v.SetX(vx * hscale + b.knock[0]);
    v.SetZ(vz * hscale + b.knock[1]);
    // A knock dies away over about a third of a second.
    {
        const float k = std::exp(-dt / 0.35f);
        b.knock[0] *= k;
        b.knock[1] *= k;
    }
    if (pending_launch_ != 0.0f) {
        v.SetY(pending_launch_);
        pending_launch_ = 0.0f;
    }
    c->SetLinearVelocity(v);

    // ExtendedUpdate is what makes this a character rather than a falling
    // capsule: mStickToFloorStepDown (0.5 m by default) keeps it on the ground
    // over a crest instead of launching, and mWalkStairsStepUp lets it climb.
    // The hand-written version of B4 reached for the same step-down at 0.4 m
    // after measuring 483 airborne frames in 897 without it.
    JPH::CharacterVirtual::ExtendedUpdateSettings s;
    // ...and it is exactly wrong for a swimmer: anything within half a metre
    // below gets snapped onto, so a float over shallow water would be dragged
    // down to walk the seabed -- the bug this whole mode exists to remove.
    if (medium_ == Medium::Swimming && submerged_ >= kSwimLeave) {
        s.mStickToFloorStepDown = JPH::Vec3::sZero();
    }
    // What the player has thrown does not meet the player: at a sprint they
    // overtake a soft throw, and the arc shown is to be the arc flown.
    struct NotThrown : public JPH::BodyFilter {
        const std::unordered_set<uint32_t>* thrown;
        bool ShouldCollide(const JPH::BodyID& id) const override { return !thrown->count(id.GetIndexAndSequenceNumber()); }
    } not_thrown;
    not_thrown.thrown = &thrown_;
    static const JPH::BodyFilter any;
    c->ExtendedUpdate(dt, gravity, s,
                      impl_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                      impl_->system.GetDefaultLayerFilter(Layers::MOVING),
                      &b == &player_ ? static_cast<const JPH::BodyFilter&>(not_thrown) : any, {}, impl_->temp);
}

bool PhysicsWorld::set_character_crouched(bool crouched) {
    if (!impl_ || !impl_->character || crouched == crouched_) return crouched_;
    // Down: any depth will do, a smaller capsule inside a bigger one cannot
    // be penetrating anything the bigger one was not. Up: refused if the
    // standing body would sink into something by more than the padding --
    // Jolt's own rule for a stance change -- and the player stays down.
    const float max_pen = crouched ? FLT_MAX
                                   : 1.5f * impl_->character_settings->mCharacterPadding;
    const bool ok = impl_->character->SetShape(
        crouched ? impl_->crouch_shape.GetPtr() : impl_->stand_shape.GetPtr(), max_pen,
        impl_->system.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
        impl_->system.GetDefaultLayerFilter(Layers::MOVING), {}, {}, impl_->temp);
    if (ok) crouched_ = crouched;
    return crouched_;
}

void PhysicsWorld::character_position(float out[3]) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (!impl_ || !impl_->character) return;
    const JPH::RVec3 p = impl_->character->GetPosition();
    out[0] = float(p.GetX());
    out[1] = float(p.GetY());
    out[2] = float(p.GetZ());
}

bool PhysicsWorld::character_grounded() const {
    if (!impl_ || !impl_->character) return false;
    return impl_->character->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
}

bool PhysicsWorld::character_supported() const {
    if (!impl_ || !impl_->character) return false;
    return impl_->character->IsSupported();
}

}  // namespace engine
