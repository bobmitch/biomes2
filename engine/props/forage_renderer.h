// ---------------------------------------------------------------------------
// Drawing the plants to pick (forage.h): procedural models a species, three
// variants of each, instanced on the terrain's root signature after the
// mushrooms; and how each one bends this frame. It reads Forage and changes
// nothing a rule reads.
// ---------------------------------------------------------------------------
#ifndef ENGINE_FORAGE_RENDERER_H
#define ENGINE_FORAGE_RENDERER_H

#include "engine/props/forage.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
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
    // its bark wears, -1 none. Worked out on the CPU (ForageRenderer::prepare): the
    // forage draw has no wind constants, and a few hundred plants are cheap.
    float sway[4];
    // MOTION VECTORS (motion.hlsli): the crown's displacement LAST frame,
    // what the plant bent by then (ForageRenderer::prepare remembers it by id).
    float prev_sway[2];
    float prev_pad[2];
};
static_assert(sizeof(ForageGpu) == 80, "ForageInst in forage.hlsl");

class ForageRenderer {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxDrawn = 8192;      // instances a frame, all parts
    static constexpr float kDrawDist = 90.0f;     // metres, flat
    using Species = Forage::Species;
    using Form = Forage::Form;

    // A mesh vertex (public for the mesh builders in forage_renderer.cpp). kind: 0
    // leaf, 1 stalk, 2 berry, 3 calyx, 4 petal, 5 a flower's middle, 6 bark
    // (its fraction the tube's radius, nominal metres: the bark scan wraps
    // by it), 7 stone, 8 a sapling's leaf (toothed, veined).
    struct Vertex { float pos[3]; float nrm[3]; float uv[2]; float kind; float col[3]; };

    // Models for `plants`' species. With none it is not ready and draws nothing.
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              const Forage& plants, std::string& error);
    bool ready() const { return ready_; }

    // This frame's instances (frustum, draw distance), ripe or not by `now`
    // (game seconds).
    void prepare(UINT frame, const Forage& plants, const float cam[3], const float view_proj[16], double now);
    // The weather's wind for this frame's sway (weather.h): (dir x, dir z,
    // mean m/s, gustiness), the drift, and the render clock in seconds.
    // The saplings struck since the last frame start their shake here, on
    // the clock they were struck by: last frame's.
    void set_wind(Forage& plants, const float wv[4], const float drift[2], float t) {
        for (const Forage::Knock& k : plants.take_knocks()) shakes_[k.id] = Shake{wind_t_, k.dx, k.dz};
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
    size_t drawn() const { return drawn_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Model { uint32_t first, count; };
    enum Part { kLeaves = 0, kBerries = 1, kFlowers = 2, kParts = 3 };
    static const int kVariants = 3;

    void build_models(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_sapling(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_branch(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_stone(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void build_sponge(const Species& sp, std::vector<Vertex>& v, std::vector<uint32_t>& idx);
    void plant_sway(const Forage& plants, const worldgen::ForageInstance& f, float out[4]);

    bool ready_ = false;
    // Each plant's sway as last drawn, by id: its motion vectors' last frame.
    std::unordered_map<uint64_t, std::pair<float, float>> prev_sway_;
    // A struck sapling's shake: when (the render clock) and which way.
    struct Shake { float t0, dx, dz; };
    std::unordered_map<uint32_t, Shake> shakes_;
    float wind_v_[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    float wind_drift_[2] = {0.0f, 0.0f};
    float wind_t_ = 0.0f;
    int scan_row_ = -1;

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

#endif  // ENGINE_FORAGE_RENDERER_H
