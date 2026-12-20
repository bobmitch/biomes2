// ---------------------------------------------------------------------------
// Things to forage: layer 10's plants (worldgen/world.h, forage_at_cell)
// near the player -- streamed, drawn, picked, and grown back.
//
// ZONES, NOT A WORLD LIST. Valheim keeps its world in 64 m zones: a zone's
// contents are generated when a player first comes near, and what changed
// is kept as per-object records (its ZDOs). Here the generation half is
// free -- a plant is a pure function of its cell, so a zone can be rebuilt
// from the seed whenever it is needed and thrown away when it is not -- and
// the record half is only what the player CHANGED: picked plants, by id,
// with the game time they were picked (`picked_`). So: 64 m tiles round the
// player, generated on a worker as they come into reach (RockField's shape)
// and dropped when they leave it, over a sparse map of picks that is the
// only thing saved. A BVH would buy nothing: every query is "near the
// player", which the tile grid answers by construction, and the set changes
// as the player walks, which a BVH would have to rebuild.
//
// REGROWTH is by the game clock: a plant bears again `regrow_days` game days
// after it was picked (archetypes.json forage species; strawberries 3). No
// timer runs anywhere: ripe(id) compares the clock with the pick's time.
//
// DRAWING: procedural meshes made here (a rosette of trifoliate leaves on
// stalks, berries at its rim, flowers while it grows back), instanced on the
// terrain's root signature after the rocks, as the mushrooms are; lit by
// the sun with its shadow, the sky, the bounce and the local lights. They
// cast no shadow. The grass is cleared from under each plant (the foliage
// bake's bare mask, `clear_tops`), or 50 cm of meadow hides them.
// ---------------------------------------------------------------------------
#ifndef ENGINE_FORAGE_H
#define ENGINE_FORAGE_H

#include "worldgen/world.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {

struct ForageGpu {
    float pos[3];
    float scale;
    float rot[4];      // quaternion
    float tint[3];     // the leaves' colour, linear
    float fade;        // draw distance, flat metres (the dithered fade)
    // How the plant BENDS this frame: (x, z) its crown's displacement in
    // world metres -- the wind at the plant plus a struck sapling's shake --
    // at model height `sway[2]` (0: rigid); `sway[3]` the scan library row
    // its bark wears, -1 none. Worked out on the CPU (Forage::prepare): the
    // forage draw has no wind constants, and a few hundred plants are cheap.
    float sway[4];
    // MOTION VECTORS (motion.hlsli): the crown's displacement LAST frame,
    // what the plant bent by then (Forage::prepare remembers it by id).
    float prev_sway[2];
    float prev_pad[2];
};
static_assert(sizeof(ForageGpu) == 80, "ForageInst in forage.hlsl");

class Forage {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxDrawn = 8192;      // instances a frame, all parts
    static constexpr float kDrawDist = 90.0f;     // metres, flat
    static constexpr float kTileM = 64.0f;
    static constexpr float kStreamRadius = 150.0f;
    static constexpr float kClearRadius = 0.45f;   // grass kept off round a plant's foot, metres

    // What a species gives and how it grows back (the engine's half of its
    // archetypes.json entry), and how it looks.
    // What a plant IS to the player. A Plant is picked with E and grows
    // back; a Branch lies on the ground and is picked with E; a Sapling is
    // STRUCK -- by any swing, bare fists included -- and each blow knocks
    // `yield` of its item onto the ground at its foot, until `strikes`
    // blows have stripped it. A Stone lies on the ground like a branch and
    // is picked with E; it never comes back (regrow_days 0).
    enum class Form { Plant, Sapling, Branch, Stone };
    struct Species {
        std::string name;
        std::string item;              // an id in game/data/items.json
        Form  form = Form::Plant;
        int   strikes = 0;             // > 0: struck, not picked; blows to strip it
        int   yield_min = 1, yield_max = 1;   // a pick, or one blow
        float regrow_days = 3.0f;      // <= 0: never -- picked or stripped, it is gone for good
        float size = 1.0f;             // metres across, roughly; a sapling's height, a branch's length
        float leaf[3] = {0.20f, 0.38f, 0.12f};    // sRGB as typed
        float berry[3] = {0.80f, 0.08f, 0.10f};
        float flower[3] = {0.96f, 0.95f, 0.90f};
        float bark[3] = {0.40f, 0.31f, 0.22f};
        float stone[3] = {0.50f, 0.48f, 0.45f};
    };

    // A mesh vertex (public for the mesh builders in forage.cpp). kind: 0
    // leaf, 1 stalk, 2 berry, 3 calyx, 4 petal, 5 a flower's middle, 6 bark
    // (its fraction the tube's radius, nominal metres: the bark scan wraps
    // by it), 7 stone, 8 a sapling's leaf (toothed, veined).
    struct Vertex { float pos[3]; float nrm[3]; float uv[2]; float kind; float col[3]; };

    struct Hit {
        uint32_t id = 0;
        int species = -1;
        float pos[3] = {0, 0, 0};
        float dist = 0.0f;             // along the ray
    };

    Forage();
    ~Forage();

    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              const char* archetypes_path, std::string& error);
    void shutdown();
    bool ready() const { return ready_; }
    // The layer's world. Starts the worker; drops tiles and picks.
    void set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp,
                   const worldgen::ArchetypeTable* table);

    // Tiles out to kStreamRadius round (x, z); `settle` waits for them (a
    // still, a test). True when the resident set changed. The boxes of new
    // plants are handed to `on_new` (the foliage re-bakes under them).
    using BoxFn = std::function<void(const float lo[3], const float hi[3])>;
    bool update(float x, float z, bool settle, const BoxFn& on_new = BoxFn());

    // This frame's instances (frustum, draw distance), ripe or not by `now`
    // (game seconds).
    void prepare(UINT frame, const float cam[3], const float view_proj[16], double now);
    // The weather's wind for this frame's sway (weather.h): (dir x, dir z,
    // mean m/s, gustiness), the drift, and the render clock in seconds.
    void set_wind(const float wv[4], const float drift[2], float t) {
        for (int k = 0; k < 4; ++k) wind_v_[k] = wv[k];
        wind_drift_[0] = drift[0]; wind_drift_[1] = drift[1];
        wind_t_ = t;
    }
    // The scan library row the bark wears (Renderer::init_builds claims it
    // beside the firewood's), -1: the procedural bark.
    void set_scan_row(int row) { scan_row_ = row; }
    static constexpr const char* kBarkScan = "Bark011";
    // The terrain's root signature, constants, shadow CBV and table bound.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);

    // The ripe plant the ray from `eye` along `dir` is on, within `reach` of
    // `hand` and in front of `occluder` metres of ray.
    bool aim(const float eye[3], const float dir[3], const float hand[3], float reach, float occluder,
             double now, Hit& out) const;
    // Picks a ripe plant: how many of its species' item it gives (0: not
    // there, or not ripe). Never a struck kind (a sapling).
    int pick(uint32_t id, double now);

    // A STRUCK kind (a sapling) the ray from `eye` meets, within `reach` of
    // `hand` -- its stem, foot to crown -- and in front of `occluder`.
    bool aim_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                    float occluder, double now, Hit& out) const;
    // THE STRUCK KINDS AS A SWING FINDS THEM (the swing volume,
    // engine/player/swing_volume.h): every ripe sapling whose foot is within
    // `radius` of `p`, as its stem (foot to crown, aim_strike's own
    // tolerance at the bottom of it) and its crown (wide, up in the leaves).
    struct StrikeShape {
        uint32_t id = 0;
        int species = -1;
        float foot[3] = {0, 0, 0};
        float height = 0.0f;           // foot to crown
        float stem_r = 0.0f, crown_r = 0.0f;
    };
    void strike_shapes(const float p[3], float radius, double now, std::vector<StrikeShape>& out) const;
    // A blow at one: what it knocks off, and whether that was the last of it.
    struct Strike {
        int   gives = 0;               // of its species' item; 0: not there, or already gone
        int   blows = 0;               // taken so far, this one included
        int   strikes = 0;             // to strip it
        bool  gone = false;            // stripped: not drawn again until it regrows (if ever)
        float pos[3] = {0, 0, 0};      // its foot
        float height = 0.0f;           // foot to crown, metres
    };
    // (push_x, push_z): the way the blow drove it, for its shake; zero
    // shakes it towards +x.
    Strike strike(uint32_t id, double now, float push_x = 0.0f, float push_z = 0.0f);
    int blows_taken(uint32_t id) const;
    bool ripe(uint32_t id, double now) const;
    // When a picked plant bears again (game seconds); 0 if it is ripe.
    double ripe_at(uint32_t id) const;

    // For the foliage bake: tops[hz * 32 + hx] over the 0.5 m columns from
    // (sx0, sz0) (half-metre units) set past any ground where a plant stands.
    void clear_tops(int sx0, int sz0, float* tops) const;

    const Species& species(int s) const { return species_[size_t(s)]; }
    int species_count() const { return int(species_.size()); }
    const std::vector<worldgen::ForageInstance>& plants() const { return plants_; }
    bool nearest(const float p[3], bool ripe_only, double now, worldgen::ForageInstance& out) const;

    // The picks: ids and game times, binary, under the world's field id.
    bool save(const char* path, uint64_t field_id, std::string& error) const;
    bool load(const char* path, uint64_t field_id, std::string& error);
    void forget_picks() { picked_.clear(); struck_.clear(); }

    size_t tiles() const { return tiles_.size(); }
    size_t drawn() const { return drawn_; }
    size_t picked_count() const { return picked_.size(); }
    bool struck_kind(int s) const { return s >= 0 && s < int(species_.size()) && species_[size_t(s)].strikes > 0; }
    bool settled() const { return settled_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct TileKey {
        int x, z;
        bool operator==(const TileKey& o) const { return x == o.x && z == o.z; }
    };
    struct TileKeyHash {
        size_t operator()(const TileKey& k) const {
            return std::hash<long long>()((static_cast<long long>(k.x) << 32) ^ (k.z & 0xFFFFFFFFll));
        }
    };
    struct Model { uint32_t first, count; };
    enum Part { kLeaves = 0, kBerries = 1, kFlowers = 2, kParts = 3 };
    static const int kVariants = 3;

    bool load_config(const char* path, std::string& error);
    void build_models(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void worker();
    void rebuild();
    void build_sapling(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_branch(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_stone(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    float pick_height(const worldgen::ForageInstance& f) const;
    void plant_sway(const worldgen::ForageInstance& f, float out[4]);
    float scale_of(const worldgen::ForageInstance& f) const;
    Form form_of(const worldgen::ForageInstance& f) const {
        return f.species < species_.size() ? species_[f.species].form : Form::Plant;
    }

    bool ready_ = false;
    std::vector<Species> species_;
    const worldgen::SeedWorld* world_ = nullptr;
    const worldgen::WorldParams* wp_ = nullptr;
    const worldgen::ArchetypeTable* table_ = nullptr;

    std::unordered_map<TileKey, std::vector<worldgen::ForageInstance>, TileKeyHash> tiles_;
    std::vector<worldgen::ForageInstance> plants_;
    // Each plant's sway as last drawn, by id: its motion vectors' last frame.
    std::unordered_map<uint64_t, std::pair<float, float>> prev_sway_;
    std::unordered_map<uint32_t, double> picked_;   // id -> game seconds picked (or stripped)
    std::unordered_map<uint32_t, int> struck_;      // id -> blows a sapling has taken, until stripped
    // A struck sapling's shake: when (the render clock) and which way.
    struct Shake { float t0, dx, dz; };
    std::unordered_map<uint32_t, Shake> shakes_;
    float wind_v_[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    float wind_drift_[2] = {0.0f, 0.0f};
    float wind_t_ = 0.0f;
    int scan_row_ = -1;
    int last_cx_ = 1 << 30, last_cz_ = 1 << 30;
    bool settled_ = false;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<TileKey> queue_;
    std::unordered_set<TileKey, TileKeyHash> in_flight_;
    std::vector<std::pair<TileKey, std::vector<worldgen::ForageInstance> > > done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;

    // Per species, kVariants x kParts models.
    std::vector<Model> models_;
    ComPtr<ID3D12Resource> vb_, ib_, inst_[kFrames];
    ForageGpu* inst_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12PipelineState> pso_;
    struct Group { uint32_t model, first, count; };
    std::vector<Group> groups_[kFrames];
    size_t drawn_ = 0;
};

}  // namespace engine

#endif
