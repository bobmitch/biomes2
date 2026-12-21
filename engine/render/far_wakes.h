// ---------------------------------------------------------------------------
// The far wakes' TRACKS (ADR-026 phase 5): every hull that leaves a wake
// (a Wakes::Source marked `hull`) lays a crumb every few metres -- where it
// was, when, how fast -- and the sea draws an analytic Kelvin wake along the
// track past the solver's window (far_wake.h). Kept on the CPU; four nearest
// the camera go to the GPU each frame. Presentation only.
// ---------------------------------------------------------------------------
#ifndef ENGINE_RENDER_FAR_WAKES_H
#define ENGINE_RENDER_FAR_WAKES_H

#include "engine/render/far_wake.h"
#include "engine/render/wakes.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace engine {

class FarWakes {
public:
    static constexpr float kSpacing = 4.0f;   // metres between crumbs
    struct Params {
        float gain = 0.19f;       // C in far_wake.h, set against the solver
        float slick = 1.18f;      // the slick lane's strength, set the same way
        float slick_s = 45.0f;
        float spread = 0.04f;
        float damp0 = 0.025f, damp_short = 0.004f;
        float kmax = 0.0f;        // the coarse window's band, 1/m (0: none)
        float max_age_s = 90.0f;
    };
    // Each frame: `dt` seconds on, these sources pressing (only `far` ones
    // are tracks: `hull`).
    void update(float dt, const std::vector<Wakes::Source>& sources, float max_age_s);
    // The buffer far_wake.h reads (FW_FLOAT4S float4s), the four tracks
    // nearest (cx, cz).
    void pack(std::vector<fw_float4>& out, const Params& p, float cx, float cz) const;
    void clear() { tracks_.clear(); }
    size_t tracks() const { return tracks_.size(); }

    // THE GPU HALF: the far wake worked out per texel of a window round the
    // camera (shaders/far_wakes.hlsl), which the sea samples (t12 in its
    // table). 512^2 at 1 m.
    static constexpr unsigned kN = 512;
    static constexpr float kTexel = 1.0f;
    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, unsigned srv_slot, unsigned uav_slot,
              std::string& error);
    // This frame: pack the tracks round (cx, cz) and say where the window
    // is. `cover` is the solver's window (middle x, z, 1 / extent; 0 if not
    // live), which the far wake leaves to the solver.
    void prepare(const Params& p, float cx, float cz, const float cover[3], bool on);
    // Writes the texture (only when there is a track to draw).
    void record(ID3D12GraphicsCommandList* cmd, unsigned frame);
    // The window for the sea: corner x, z, 1 / extent; w 1 when drawn.
    void window(float out[4]) const;
    const std::vector<fw_float4>& packed() const { return pack_; }

private:
    struct Crumb { float x, z; double t; float U; };
    struct Track {
        uint64_t id = 0;
        float al = 1.0f, ac = 0.5f, p = 0.0f, U = 0.0f;
        bool seen = false;
        std::deque<Crumb> laid;   // newest first
        Crumb head{};             // the hull itself
    };
    std::vector<Track> tracks_;
    double now_ = 0.0;
    // The GPU half.
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    ComPtr<ID3D12Resource> tex_, buf_[2], cb_[2];
    void* buf_map_[2] = {};
    void* cb_map_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ID3D12DescriptorHeap* heap_ = nullptr;
    unsigned uav_slot_ = 0, inc_ = 0;
    bool ready_ = false, active_ = false, tex_is_uav_ = true;
    std::vector<fw_float4> pack_;
    float corner_[2] = {0, 0}, cover_[3] = {0, 0, 0};
};

}  // namespace engine

#endif  // ENGINE_RENDER_FAR_WAKES_H
