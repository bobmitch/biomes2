// ---------------------------------------------------------------------------
// The edit overlay: player edits only, as ABSOLUTE density and material.
//
// NOT a sparse voxel DAG, and that is the design document's own
// recommendation rather than a shortcut. A DAG's advantage is deduplicating
// repeated structure across a large volume, and what this stores is sparse,
// small and mostly append-only. A hash map of bricks is perhaps a tenth of the
// code, has no pointer-chasing descent in the sampling path, and serialises
// trivially. The sampling interface is the same either way, so promoting to a
// DAG later is a contained swap -- and deciding before there is a single edit
// to measure is the expensive version of that choice.
//
// Invariant 5: base terrain is never stored. A brick holds absolute values for
// the voxels that were edited and nothing for the rest, which fall through to
// the field function. Storing deltas against the base would tie every saved
// edit to the generator version that produced it, and a silent generator
// change would then corrupt them rather than merely move the world.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BRICK_STORE_H
#define ENGINE_BRICK_STORE_H

#include <functional>
#include <cstdint>
#include <string>
#include <cmath>
#include <unordered_set>
#include <unordered_map>
#include <vector>

namespace engine {

// Edits live on the LOD 0 lattice. A coarser chunk samples the same store at
// its own spacing, which point-samples the edit rather than filtering it --
// visible as aliasing on a dug hole seen from far away, not as the hole
// disappearing.
static const float kEditVoxel = 0.5f;
// How far past a sphere edit its signed distance is written (edit_sphere).
static const float kEditBand = 1.0f;

static const int kBrickSide = 16;                 // 8 m at 0.5 m voxels
static const int kBrickVoxels = kBrickSide * kBrickSide * kBrickSide;
static const int kBrickMaskWords = kBrickVoxels / 32;

struct BrickKey {
    int x, y, z;
    bool operator==(const BrickKey& o) const { return x == o.x && y == o.y && z == o.z; }
};

struct BrickKeyHash {
    size_t operator()(const BrickKey& k) const {
        uint64_t h = 1469598103934665603ull;
        const int v[3] = {k.x, k.y, k.z};
        for (int i = 0; i < 3; ++i) {
            h ^= static_cast<uint64_t>(static_cast<uint32_t>(v[i]));
            h *= 1099511628211ull;
        }
        return static_cast<size_t>(h);
    }
};

// No GPU slot is held here. A slot is a LEASE the pager hands out, not part
// of a brick's identity: the pool is finite and the store is not.
struct Brick {
    float    density[kBrickVoxels];
    uint8_t  material[kBrickVoxels];
    uint32_t edited[kBrickMaskWords];   // which voxels this brick actually owns
};

// A brick's place in the GPU pool, while it has one.
struct BrickLease {
    uint32_t slot;
    uint64_t last_used;   // frame number, for eviction
    bool     uploaded;    // the pool holds this brick's current contents
};

// What a save file records about the world it was made in. The trivial field
// has no generator version; M1 must put the real one here, because the saved
// edits are absolute but the terrain AROUND them is generated, and a silent
// generator change moves that terrain out from under them.
static const uint32_t kSaveMagic = 0x44453242u;   // "B2ED"
static const uint32_t kSaveFormat = 1;
// M1 replaced this with SeedGround::field_id(), which is the generator
// version and the seed together. Kept only so an old save is recognised
// as a MISMATCH rather than silently read as the current world.
static const uint32_t kTrivialFieldId = 0;

class BrickStore {
public:
    // Carve or fill a sphere. Returns the world-space box that changed, so the
    // caller knows which chunks to re-mesh.
    //
    // `strength`'s sign says which: negative digs, positive fills. Every
    // lattice point inside the sphere and in a band kEditBand past it is
    // written as the union of what was there and the sphere's signed
    // distance -- min(old, d - r) for a dig -- so the surface lies where
    // the sphere's does, between lattice points. `base` gives the unedited
    // field at n lattice points (xyz triples; what the mesher reads there),
    // asked once per edit, for those it can matter at. Absolute, not
    // a subtraction from the base -- see invariant 5. A point the sphere
    // does not change is not written.
    //
    // `air_above`, when given, bounds the unedited field from above: for the
    // world box [x0, x1) x [z0, z1) it returns a height over which nothing
    // the generator makes is rock (SeedGround::column_band's top). A DIG then
    // skips every point it does not already own that lies kEditBand over
    // that: air before, air after, and with all its lattice neighbours air
    // too, so no surface can cross an edge it ends. Without it a crater's
    // dig sphere -- 95% of it over the ground -- wrote its whole inside, and
    // 85-89% of a 90 m crater's bricks held nothing but sky (--crater-test).
    bool edit_sphere(float cx, float cy, float cz, float radius,
                     float strength, uint8_t material,
                     const std::function<void(const int*, size_t, float*)>& base,
                     float out_min[3], float out_max[3],
                     const std::function<float(float, float, float, float)>& air_above = nullptr);

    // edit_sphere in two halves, so a big one can be worked out OFF the main
    // thread. `plan_sphere` only reads the store -- what each point is now,
    // the field where it matters, the roof test -- and lists what to write;
    // `apply` writes it. Nothing may write the store between the two (the
    // plan's "what is there now" would be stale): GameWorld::dig_async holds
    // every other dig back until its plan is applied.
    struct SpherePlan {
        std::vector<int>   xyz;       // lattice points to write, x fastest
        std::vector<float> v;         // their values
        std::vector<int>   columns;   // (vx, top vy, vz) for the column map
        uint8_t material = 0;
        float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};   // what changes, plus a voxel
    };
    bool plan_sphere(float cx, float cy, float cz, float radius, float strength, uint8_t material,
                     const std::function<void(const int*, size_t, float*)>& base,
                     const std::function<float(float, float, float, float)>& air_above,
                     SpherePlan& out) const;
    void apply(const SpherePlan& plan);
    // A brick as somebody else has it, in place of what is here (null: none).
    void put(const BrickKey& k, const Brick* b);

    // Every brick overlapping a world box, by key. Turning those into GPU
    // slots is the pager's job.
    void bricks_in_box(const float lo[3], const float hi[3],
                       std::vector<BrickKey>& out) const;

    size_t brick_count() const { return bricks_.size(); }
    size_t bytes() const { return bricks_.size() * sizeof(Brick); }

    // Every brick, in no particular order. The pager walks this.
    const std::unordered_map<BrickKey, Brick, BrickKeyHash>& all() const { return bricks_; }

    // Only the voxels each brick owns are written, so a save is the size of
    // the edits rather than the size of the bricks holding them.
    bool save(const std::string& path, uint32_t field_id, std::string& error) const;
    bool load(const std::string& path, uint32_t expect_field_id,
              std::string& error, bool& field_mismatch);

    size_t edited_voxels() const;

    // The player's value at lattice point (vx, vy, vz) -- world position
    // v x kEditVoxel -- if one is stored. The CPU's view of what the mesher's
    // edited_density reads.
    bool edited_at(int vx, int vy, int vz, float& out_d) const;

    // The highest edited lattice point whose reach covers half-voxel column
    // (sx, sz) -- the 0.5 m square [sx, sx + 1) x [sz, sz + 1) x kEditVoxel
    // -- if any. What grass and trees ask: has the ground here been touched,
    // and how high up. Derived (not saved), rebuilt on load.
    bool column_top(int sx, int sz, float& out_top) const;
    // Whether any edited column lies in the 64 m square holding (x, z): the
    // cheap question before column_top is asked of every tree in a tile.
    bool edited_near(float x, float z) const {
        return !column_tiles_.empty() && column_tiles_.count(tile_key(int(std::floor(x / 64.0f)), int(std::floor(z / 64.0f)))) != 0;
    }
    // Bumped by every edit and every load: "has anything changed since".
    uint64_t generation() const { return generation_; }

    // Bricks whose contents changed since the last upload.
    void take_dirty(std::vector<BrickKey>& out);
    const Brick* find(const BrickKey& k) const;

private:
    Brick& touch(const BrickKey& k, bool& created);
    void mark_column(int vx, int vy, int vz);

    std::unordered_map<BrickKey, Brick, BrickKeyHash> bricks_;
    static uint64_t tile_key(int x, int z) { return (uint64_t(uint32_t(x)) << 32) | uint64_t(uint32_t(z)); }
    std::unordered_map<uint64_t, float> column_top_;
    std::unordered_set<uint64_t> column_tiles_;   // the 64 m squares column_top_ has anything in
    uint64_t generation_ = 0;
    std::vector<BrickKey> dirty_;
};

}  // namespace engine

#endif  // ENGINE_BRICK_STORE_H
