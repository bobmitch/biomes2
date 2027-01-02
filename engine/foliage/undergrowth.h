// ---------------------------------------------------------------------------
// THE UNDERGROWTH: bushes and the flowers, ferns and reeds between them.
//
// WHERE. A plant is a pure function of its candidate cell, as a tree is, but
// this layer is the ENGINE'S and not worldgen's: it is outside the golden
// hash, so what grows can be retuned without making anyone's world another
// world. archetypes.json's top-level `undergrowth.kinds` says what each kind
// is and a biome's own `undergrowth` map how much of it grows there (plants a
// square metre inside a patch); no kind and no biome is named in code. 32 m
// tiles are placed on two workers and dropped behind the camera.
//
// The bushes used to be emitted on the GPU from the ground cover's bake
// (foliage.hlsl). They are placed HERE, on the CPU, because a bush can be
// broken: the swing, the picture and the save have to agree on which ones
// exist, and a GPU evaluation of the keep test may land an ULP the other side
// of its threshold (CLAUDE.md invariant 8) -- a bush you can see and not hit.
//
// WHAT. Meshes are built here at startup, three to a kind and up to three
// levels each, out of the cards tools/textures/build_foliage.py bakes from
// CC0 leaf scans. Without that pack a plain leaf is drawn on every card, so a
// fresh checkout still has plants.
//
// A BUSH BREAKS (`health`, in the tools' own damage), gives `yield` of its
// item, and is gone from that world for good: the ids are the only thing
// saved. Nothing else here can be touched, and nothing collides.
//
// Drawn by undergrowth.hlsl, which has the lighting.
// ---------------------------------------------------------------------------
#ifndef ENGINE_UNDERGROWTH_H
#define ENGINE_UNDERGROWTH_H

#include "engine/props/sea_beds.h"
#include "worldgen/world.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine {

// PlantInst in undergrowth.hlsl.
struct UndergrowthGpu {
    float pos[3];
    float scale;
    float rot[4];       // quaternion
    float tint[3];
    // The dither's share: (0, 1] keeps that share of the pixels, [-1, 0) the
    // OTHER 1 + fade of them -- a level coming in and the one it replaces, or
    // a bush coming apart.
    float fade;
    float crown[4];     // the crown's ellipsoid: middle over the foot, radius across, half height; w its density
    float shake[4];     // the crown's displacement (x, z) from a blow, now and last frame
};
static_assert(sizeof(UndergrowthGpu) == 80, "PlantInst in undergrowth.hlsl");

struct UndergrowthFrameInputs {
    float view_proj[16];
    float cam_pos[3];
    float time = 0.0f, prev_time = 0.0f;
    float wind_v[4] = {}, prev_wind_v[4] = {};
    float wind_drift[2] = {}, prev_wind_drift[2] = {};
    // The sea over the weed: its level, how high it runs (significant, m) and
    // the heading it runs on (unit, x and z).
    float sea_level = 0.0f, sea_hs = 0.0f, sea_dir[2] = {1.0f, 0.0f};
    float trample_m = 0.0f;
    float far_plane = 1.0f;
    float range = 150.0f;       // the ground cover's draw distance: this layer reaches with it
    float shadow_near = 14.0f;  // the first cascade's far edge
    D3D12_GPU_VIRTUAL_ADDRESS shadow_cb = 0;
    D3D12_GPU_DESCRIPTOR_HANDLE heap = {};   // the start of the shared heap
};

struct UndergrowthLook {
    float scatter = 1.0f;       // light scattered through a crown (0: none)
    float through = 1.0f;       // light through a single leaf
    float gloss = 1.0f;
    float density = 1.0f;       // a multiplier on how many are drawn
    float detail_m = 60.0f;     // the full mesh inside this, metres; a bush's coarsest starts 2.8x as far
    float debug = 0.0f;         // 1 the light through leaves and crowns alone, 2 the crown's depth to the sun
};

class Undergrowth {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxInst = 24576;           // a frame, every list together
    static constexpr float kTileM = 32.0f;
    static const int kVariants = 3;

    enum class Form { Shrub, Fern, Rosette, Leafy, Cranesbill, Daisy, Poppy, Spire, SeedGrass, Heather, Reed,
                      SeaGrass, Wrack, Kelp };

    struct Kind {
        std::string name;
        Form  form = Form::Shrub;
        bool  bush() const { return health > 0.0f; }
        // WEED: it grows by the depth of the sea floor, whatever land is near,
        // and moves with the water over it instead of the wind.
        bool  weed() const { return form == Form::SeaGrass || form == Form::Wrack || form == Form::Kelp; }
        // Seen as far off as a bush is; the rest stop where they are a few pixels.
        bool  far_seen() const { return bush() || (weed() && height[1] > 2.5f); }
        // Growth.
        float cell = 2.0f;                         // the candidate grid, metres
        float height[2] = {0.5f, 1.0f};
        float patch_m = 0.0f, cover = 1.0f;        // drifts: the noise's period and the share of ground in one
        float shade = 0.0f;                        // -1 only in the open .. 1 only under trees
        float sea_m[2] = {0.6f, 1.0e9f};           // metres over the sea it grows between
        float max_slope = 0.8f;
        // Weed alone: plants a square metre of a patch, and round a bed of
        // something to pick (sea_beds.h), within beds_m of its middle.
        float sea_density = 0.0f, beds_m = 0.0f, beds_density = 0.0f;
        float clear_m = 0.0f;                      // grass kept off its foot (at its nominal size)
        // Looks.
        std::vector<std::string> leaf;             // cards (build_foliage.py's names)
        std::string flower;
        float width = 1.0f;                        // across over tall
        float card = 0.4f;                         // a leaf card's length, metres
        int   cards = 110, stems = 7, flowers = 0;
        float droop = 0.3f, flex = 1.0f, gloss = 0.4f, dense = 1.0f;
        float tint[2][3] = {{1, 1, 1}, {1, 1, 1}};
        // What a blow does (a bush alone).
        float health = 0.0f;
        std::string item = "wood";
        int   yield = 1;
        std::string burst = "bush_leaf";           // particles.json: its leaves
    };

    struct Inst {
        float x, y, z, yaw;
        float scale;                // over the model's nominal height
        float nx, nz;               // the ground's lean, halved
        float r0, r1;               // its own two rolls
        uint64_t id;
        uint16_t kind;
        uint8_t  variant;
        bool     hidden;            // dug away or built over
    };

    struct Shape {                  // a bush as a swing finds it: a standing capsule
        uint64_t id = 0;
        int   kind = -1;
        float a[3], b[3], r;
    };

    struct Blow {
        bool  hit = false, gone = false;
        int   kind = -1;
        int   gives = 0;
        float foot[3] = {0, 0, 0};
        float mid[3] = {0, 0, 0};   // the crown's middle
        float radius = 0.0f, height = 0.0f;
    };

    Undergrowth();
    ~Undergrowth();

    // `srv` is the first of two heap slots for the cards, `trample_srv` the
    // trample map's; both offsets from the start of the shared heap.
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT srv, UINT trample_srv, UINT wake_fine_srv,
              const char* archetypes_path, std::string& error);
    void shutdown();
    bool ready() const { return ready_; }
    const std::string& note() const { return note_; }

    void set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp, const worldgen::ArchetypeTable* table);

    // Whether the ground at a foot is no longer there to grow on: dug, or
    // built over. Asked as a tile arrives and again over a changed box.
    void set_blocked_fn(std::function<bool(float x, float y, float z)> fn) { blocked_ = fn; }
    void invalidate_box(const float lo[3], const float hi[3]);
    void invalidate_all();

    using BoxFn = std::function<void(const float lo[3], const float hi[3])>;
    // Tiles round (x, z) out to the ground cover's `range`; `settle` waits.
    bool update(float x, float z, float range, bool settle, const BoxFn& on_new = BoxFn());
    void clear_tops(int sx0, int sz0, float* tops) const;

    void prepare(UINT frame, const UndergrowthFrameInputs& in);
    // Which list a shadow pass draws: the first cascade's (every plant), the
    // second's (bushes, coarse), a local light's face (bushes by the camera).
    enum class Cast { Near, Mid, Light };
    void record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, Cast which, const float light_vp[16]);
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);

    // --- breaking one -----------------------------------------------------
    void strike_shapes(const float p[3], float radius, std::vector<Shape>& out) const;
    Blow strike(uint64_t id, float damage, float push_x, float push_z);
    bool broken(uint64_t id) const { return broken_.count(id) != 0; }
    size_t broken_count() const { return broken_.size(); }
    void forget() { broken_.clear(); hurt_.clear(); dying_.clear(); }
    bool save(const char* path, uint64_t field_id, std::string& error) const;
    bool load(const char* path, uint64_t field_id, std::string& error);

    const Kind& kind(int k) const { return kinds_[size_t(k)]; }
    int  kind_count() const { return int(kinds_.size()); }
    // The nearest standing plant of `kind` (-1: any bush).
    bool nearest(const float p[3], int kind, Inst& out) const;
    // Every resident plant, the broken and the hidden among them (the tests).
    void each(const std::function<void(const Inst&)>& fn) const { for (const auto& t : tiles_) for (const Inst& i : t.second) fn(i); }
    float height_of(const Inst& i) const;
    float radius_of(const Inst& i) const;
    // Stands these where they are told, beside what grows (--plant-sheet).
    void set_extras(const std::vector<Inst>& e) { extras_ = e; }
    float nominal(int kind) const { return 0.5f * (kinds_[size_t(kind)].height[0] + kinds_[size_t(kind)].height[1]); }

    UndergrowthLook look;
    size_t resident() const;
    size_t drawn() const { return drawn_; }
    float cpu_ms() const { return cpu_ms_; }   // the last prepare()
    size_t tiles() const { return tiles_.size(); }
    size_t triangles() const { return tris_; }
    bool   has_cards() const { return packed_; }

    // Public for the mesh builders in undergrowth.cpp.
    // mat: the card's layer (-1 a plain colour), how far it gives in the wind
    // (metres at full lean), its share of the open sky, and what it is: 0
    // leaf, 1 wood, 2 petal, 3 stalk, 4 a weed's strap, 5 its stipe. col: a linear tint and a phase.
    struct Vertex { float pos[3]; float nrm[3]; float uv[2]; float mat[4]; float col[4]; };
    struct Mesh { std::vector<Vertex> v; std::vector<uint32_t> i; };

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Key {
        int x, z;
        bool operator==(const Key& o) const { return x == o.x && z == o.z; }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            return std::hash<long long>()((static_cast<long long>(k.x) << 32) ^ (k.z & 0xFFFFFFFFll));
        }
    };
    struct Model { uint32_t first = 0, count = 0; };
    struct Crown { float mid = 0, rad = 0, half = 0, dense = 0; };

    bool load_config(const char* path, std::string& error);
    bool load_cards(ID3D12Device* device, ID3D12CommandQueue* queue, D3D12_CPU_DESCRIPTOR_HANDLE at, std::string& error);
    void build_model(int kind, int variant, int level, Mesh& out, Crown& crown) const;
    int  layer(const std::string& name) const;
    bool pipelines(ID3D12Device* device, UINT srv, UINT trample_srv, UINT wake_fine_srv, std::string& error);
    void worker();
    void place(Key k, std::vector<Inst>& out) const;
    void bind(ID3D12GraphicsCommandList* cmd, UINT frame);

    bool ready_ = false, packed_ = false;
    std::string note_;
    std::vector<Kind> kinds_;
    std::vector<std::vector<float> > per_biome_;   // [biome][kind], plants a square metre in a patch
    std::vector<float> most_;                      // [kind], over the biomes; weed's own density
    std::vector<SeaSpecies> sea_;
    float weed_floor_ = 0.0f, weed_top_ = -1.0e9f;  // the depths any weed grows between, metres over the sea
    std::map<std::string, int> layers_;

    const worldgen::SeedWorld* world_ = nullptr;
    const worldgen::WorldParams* wp_ = nullptr;
    const worldgen::ArchetypeTable* table_ = nullptr;
    std::function<bool(float, float, float)> blocked_;
    std::unordered_map<Key, std::vector<Inst>, KeyHash> tiles_;
    std::vector<Inst> extras_;
    int last_cx_ = 1 << 30, last_cz_ = 1 << 30;
    float last_range_ = -1.0f;

    std::unordered_set<uint64_t> broken_;
    std::unordered_map<uint64_t, float> hurt_;       // damage taken by a bush still standing
    struct Shake { float t0, dx, dz; };
    std::unordered_map<uint64_t, Shake> shakes_;
    struct Dying { Inst inst; float t0; };
    std::vector<Dying> dying_;
    float now_ = 0.0f, was_ = 0.0f;

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Key> queue_;
    std::unordered_set<Key, KeyHash> in_flight_;
    std::vector<std::pair<Key, std::vector<Inst> > > done_;
    std::vector<std::thread> threads_;
    bool stop_ = false;

    // [kind * kVariants * 3 + variant * 3 + level]
    std::vector<Model> models_;
    std::vector<Crown> crowns_;                      // [kind * kVariants + variant]
    ComPtr<ID3D12Resource> vb_, ib_, tex_[2], inst_[kFrames], cb_[kFrames];
    UndergrowthGpu* inst_cpu_[kFrames] = {};
    void* cb_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> depth_pso_, colour_pso_, shadow_pso_;
    struct Group { uint32_t model, first, count; };
    std::vector<Group> lists_[kFrames][4];           // what the camera sees, then Cast's three
    D3D12_GPU_VIRTUAL_ADDRESS shadow_cb_[kFrames] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE heap_[kFrames] = {};
    size_t drawn_ = 0, tris_ = 0;
    float cpu_ms_ = 0.0f;
};

}  // namespace engine

#endif
