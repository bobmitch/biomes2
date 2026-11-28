#pragma once
// ---------------------------------------------------------------------------
// Layer C, ambient fields (ADR-008 phase 5, decision 5): pollen, snow, ash
// fall, drifting spores, fireflies.
//
// NOTHING IS STORED. These have no spawn moment and no lifetime -- they are
// not events, they are a field that exists wherever the player is -- so
// there is no pool, no queue and no free list here at all. A mote is a hash
// of its index and the clock, wrapped into a box round the camera
// (shaders/ambient.hlsl), which is `rain.h`'s pattern made general: that
// one already carries 100,000 drops for a fraction of a millisecond.
//
// WHAT THIS CLASS ACTUALLY DOES is decide, once a frame, HOW MANY motes of
// each kind there are. Decision 5: "Density is a field evaluated at the
// camera, not a spawn decision." The field is the row's `where` -- the
// biomes it belongs to (from each biome's own `ambient` block in
// archetypes.json, so no biome is named in code or in particles.json:
// invariant 7), an altitude band, an hour window and a rain ceiling -- and
// the answer is a count. Zero density is zero instances drawn and no cost.
//
// The draw runs on the TERRAIN's root signature, as the ballistic one and
// the rocks and the mushrooms do, with the kind table in the root SRV at
// t0 where the pool would be.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "engine/particles/particle_table.h"

namespace engine {

class AmbientField {
public:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    // The shader walks a fixed few slots, so an unused one is written with
    // no live instances rather than left out.
    static const UINT kMaxKinds = 8;

    struct Frame {
        UINT index = 0;             // which frame in flight: whose table this is
        float time = 0.0f;          // the weather's clock, as the sea and the gusts take it
        float cam[3] = {0, 0, 0};
        float pixel_angle = 0.0f;   // radians a pixel: 2 tan(fov/2) / height
        float wind_dir[2] = {1.0f, 0.0f};
        float wind_speed = 0.0f;
        float gust = 0.0f;
        float drift[2] = {0.0f, 0.0f};
        float hour = 12.0f;         // the time of day, for a row's `hours`
        float rain = 0.0f;          // 0..1, for a row's `rain_max`
    };

    // `biome_weight` hands back the blended biome weights at a point: the
    // renderer's own `worldgen::biome_mix`, passed in so this file needs no
    // world. `archetypes_path` is re-read here for the per-biome `ambient`
    // blocks, the way FogMap re-reads it for `fog` -- worldgen's own loader
    // is untouched, so nothing here can reach the golden hash.
    bool init(ID3D12Device* device, const particles::ParticleTable& table,
              const char* archetypes_path, ID3D12RootSignature* mesh_root,
              std::string& error);
    bool ready() const { return ready_; }
    bool any() const { return !kinds_.empty(); }

    // The density field at the camera, turned into counts. `weights` is
    // filled by the caller for the camera's column: one entry per biome.
    void update(const Frame& f, const std::vector<float>& biome_weight);
    void record_draw(ID3D12GraphicsCommandList* cmd, UINT frame);

    UINT live() const { return live_; }
    // For the report and the test: what each kind's density came to.
    struct KindState { std::string id; float density = 0.0f; UINT live = 0; };
    const std::vector<KindState>& states() const { return states_; }

private:
    bool ready_ = false;
    struct Kind {
        int table_index = -1;
        particles::Ambient a;
        float colour[3] = {1, 1, 1};
        float size[2] = {0.01f, 0.02f};
        std::vector<float> per_biome;   // density multiplier, one per biome
    };
    std::vector<Kind> kinds_;
    std::vector<KindState> states_;
    UINT live_ = 0;
    bool follow_ = false;   // BIOMES_AMBIENT_FOLLOW: the mutant

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12Resource> table_[2];
    void* table_cpu_[2] = {};
};

}  // namespace engine
