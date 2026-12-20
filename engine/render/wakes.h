#pragma once
// ---------------------------------------------------------------------------
// Wakes, ripples and splashes (docs/adr-026-water-interaction.md, phase 1).
//
// The sea's third layer: a 512^2 field of 0.25 m texels (128 m) centred on the
// camera, stored toroidally and solved exactly in Fourier space with the
// deep-water dispersion relation (shaders/wakes.hlsl says how). Whatever is in
// the water presses on it -- a hull, a swimmer, a log -- and a moving pressure
// leaves a Kelvin wake behind it because each wavelength travels at its own
// speed. The sea samples the result: the projected grid's vertices take its
// height, the pixel shader its slopes.
//
// Presentation only: no hash, no save, no physics (decided: visual first).
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace engine {

// TWO of these run (phase 3): the COARSE window, 0.25 m texels round the
// camera (128 m), for every wave from a metre up; and the FINE one, 4 cm
// texels round the player (20 m), for the sub-metre ripples a swimmer, a
// stroke or a pebble makes. One solver, two texel sizes, and a hard band
// split between them (set_band) so no wavelength is counted twice.
class Wakes {
public:
    static const unsigned kN = 512;
    static const int kMaxSources = 64;
    // The coarse window's numbers, which the renderer and the tests name.
    static constexpr float kCoarseTexel = 0.25f;
    static constexpr float kFineTexel = 0.04f;
    static const unsigned kSrvSlot = 77, kUavSlot = 78;     // the coarse window's, in the renderer's heap

    // One thing pressing on the water this frame: an ellipse round (x, z)
    // `along` x `across` half-axes on `heading` (a unit xz vector), pressing
    // `pressure_m` metres of head on the potential, and `impulse_m` metres of
    // height taken out at once (a body going in fast).
    struct Source {
        float x = 0.0f, z = 0.0f;
        float along = 0.5f, across = 0.5f;
        float heading[2] = {1.0f, 0.0f};
        float pressure_m = 0.0f;
        float impulse_m = 0.0f;
        // TURBULENCE stirred in (white water and the slick, wakes.hlsl): per
        // second over the footprint, and at once (a splash).
        float stir = 0.0f;
        float stir_now = 0.0f;
    };

    // The numbers (archetypes.json `wakes`).
    struct Tuning {
        bool  on = true;
        float damp_s = 40.0f;          // a long wave's e-folding time, s
        float damp_short = 0.004f;     // ... and k^2 x this more per second: short ripples die first
        float depth_m = 16.0f;         // the dispersion's depth (tanh(k D))
        float sponge_m = 8.0f;         // the absorbing band round the window's edge
        float body_pressure = 0.30f;   // a floating body's head over its submerged depth
        float body_pressure_max_m = 0.25f;
        float character_pressure_m = 0.05f;   // a swimmer / wader (the fine window carries its wake)
        float stroke_impulse_m = 0.025f;      // ... and each stroke while moving through it
        float stroke_s = 0.9f;                // ... one every this many seconds
        float hull_pressure = 0.6f;    // a raft's head over its draft
        float entry_impulse = 0.025f;  // metres per m/s of entry speed, scaled by sqrt(mass / 80 kg)
        float entry_impulse_max_m = 0.4f;
        // HOW IT IS SEEN (the sea's shader; the solver ignores these).
        float slope_gain = 2.0f;       // the wakes' slopes in the SHADING only, never the geometry
        float crest_tint = 0.35f;      // the body brighter on a wake's crest, darker in its trough (per 10 cm)
        float slick = 0.85f;           // how much of the wind's ripples the slick flattens
        float white = 1.0f;            // white water's foam
        float bubbles = 0.6f;          // ... and the milky lane it leaves in the body
        float caustics = 1.8f;         // the sun focused on a shallow bed by the waves' curvature (over 1: stronger than the lens)
        // THE FINE WINDOW (phase 3): on, the wavelength the two windows split
        // at, its sponge (its window is 20 m), and its own short-wave damping
        // -- the coarse one's would kill a 10 cm ripple in a twentieth of a
        // second, which is grid noise there and the whole point here.
        bool  fine = true;
        float split_m = 1.0f;
        float fine_sponge_m = 1.5f;
        float fine_damp_short = 0.0002f;
        // THE TURBULENCE (the solver's): how long each kind lasts, how fast
        // it spreads, and how much a hull stirs in.
        float white_s = 3.0f;
        float slick_s = 45.0f;
        float spread_m2_s = 0.04f;
        float stir = 1.5f;             // a hull's whole pass leaves this much (at 2 m/s and over)
        float splash_stir = 1.0f;      // a body going in at 6 m/s and over leaves this much at once
    };

    // The turbulence a source `half` metres long (along its heading) stirs in
    // per second at `speed`: it spends 2 half / speed on a texel under a
    // footprint whose profile averages 8/15 of its peak along the track, so
    // this leaves `stir` x `share` on the track behind it at 2 m/s and over,
    // and less slower. One rule for the game and --wake-test.
    static float stir_rate(const Tuning& t, float speed, float half, float share) {
        if (speed < 0.2f) return 0.0f;
        const float h = half > 0.25f ? half : 0.25f;
        return t.stir * share * (speed < 2.0f ? speed / 2.0f : 1.0f) * speed / (2.0f * h) * (15.0f / 8.0f);
    }

    // `texel` metres a texel; its SRV and UAV at `srv_slot`, `uav_slot` of
    // the renderer's heap.
    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, unsigned srv_slot, unsigned uav_slot,
              float texel, std::string& error);
    float texel() const { return texel_; }
    float extent() const { return float(kN) * texel_; }
    unsigned srv_slot() const { return srv_slot_; }
    // The band this window carries, as wavelengths: [lo_m, hi_m) metres (0
    // for no bound). The coarse window above the split, the fine below it.
    void set_band(float lo_m, float hi_m) { band_lo_m_ = lo_m; band_hi_m_ = hi_m; }
    bool ready() const { return ready_; }
    void set_tuning(const Tuning& t) { tune_ = t; }
    const Tuning& tuning() const { return tune_; }

    // This frame: the window follows (cx, cz); `sources` press on it.
    void update(float cx, float cz, float dt, float sea_level, const std::vector<Source>& sources);
    // Records the passes. The caller has bound the renderer's heap and gives
    // the world buffers (the same b1 and u11..u20 the sea's vertex shader
    // takes): a texel that scrolls in asks the field how deep the water is.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame, D3D12_GPU_VIRTUAL_ADDRESS world_cb,
                ID3D12Resource* const world_bufs[10]);
    // Where the window's middle is, for the sea's shader (world metres).
    void centre(float out[2]) const {
        out[0] = (float(origin_[0]) + 0.5f) * texel_;
        out[1] = (float(origin_[1]) + 0.5f) * texel_;
    }
    bool live() const { return ready_ && tune_.on && live_; }
    bool readable() const { return out_readable_; }
    ID3D12Resource* texture() const { return out_.Get(); }
    // Starts afresh on the next frame (a teleport, a new world).
    void reset() { reset_ = true; }

    // The test's instruments: the dispersion relation's mutant (omega = c k,
    // every wavelength at one speed), and a read-back of the field.
    void set_mutant(float c) { mutant_c_ = c; }
    void request_readback() { want_readback_ = true; }
    // After the renderer has flushed: (h, dh/dx, dh/dz, 0) per texel, by index.
    bool read(std::vector<float>& out, std::vector<float>* turb = nullptr) const;
    // The height at a world point from the last read-back.
    float height_from(const std::vector<float>& field, float x, float z) const;
    // ... and any of its four channels (the turbulence's: 0 white water, 1 the slick).
    float channel_from(const std::vector<float>& field, float x, float z, int c) const;
    size_t sources() const { return nsrc_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool ready_ = false, live_ = false, reset_ = true, want_readback_ = false, readback_ready_ = false;
    Tuning tune_;
    ComPtr<ID3D12Resource> state_, a_, b_, depth_, out_, cb_[2], readback_, turb_[2];
    unsigned turb_flip_ = 0;
    void* cb_cpu_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> prepare_, fwd_rows_, fwd_cols_, rotate_, inv_rows_, inv_cols_;
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT inc_ = 0;
    bool out_readable_ = false;
    int origin_[2] = {0, 0}, prev_origin_[2] = {0, 0};
    float dt_ = 0.0f, sea_level_ = 0.0f, mutant_c_ = 0.0f;
    float texel_ = kCoarseTexel, band_lo_m_ = 0.0f, band_hi_m_ = 0.0f;
    unsigned srv_slot_ = kSrvSlot, uav_slot_ = kUavSlot;
    size_t nsrc_ = 0;
    float quiet_s_ = 1e9f;   // seconds since anything pressed on the water
    std::vector<float> src_;  // 8 floats a source
};

}  // namespace engine
