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
        // WHO pressed (phase 4), never uploaded: physics reads the field back
        // and must not float a body on its OWN dent (WakePhysics in main.cpp).
        uint64_t owner = 0;
        // A HULL (phase 5): it lays a track, and its wake is drawn past the
        // window along it (far_wakes.h). `owner` names the track.
        bool hull = false;
    };

    // The numbers (archetypes.json `wakes`).
    struct Tuning {
        bool  on = true;
        float damp_s = 40.0f;          // a long wave's e-folding time, s
        float damp_short = 0.004f;     // ... and k^2 x this more per second: short ripples die first
        float depth_m = 16.0f;         // the dispersion's depth (tanh(k D))
        float sponge_m = 8.0f;         // the absorbing band round the window's edge
        float body_pressure = 0.30f;   // a floating body's share of the head holding its own volume over its footprint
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
        // DEPTH (phase 6): the waves are evolved at depth_levels depths,
        // log-spaced from depth_min_m to depth_m, and each texel takes the
        // two that bracket its own water, so a wave slows and shortens over a
        // shelf. 1 is one depth (depth_m) everywhere, as phases 1-5 had it.
        int   depth_levels = 4;
        float depth_min_m = 0.25f;
        // The FAR wake (phase 5, far_wake.h): its gain against the solver's
        // wake where they meet, the slick lane's strength there, and how long
        // a track is kept.
        float far_gain = 0.19f;
        float far_slick = 1.18f;
        float far_age_s = 90.0f;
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
    // --no-wake-depth: one depth everywhere (the A/B of phase 6).
    void set_depth_levels(bool on) { levels_on_ = on; }
    bool depth_levels_on() const { return levels_on_; }
    // The test's: this depth of water everywhere under the window (0: the
    // world's), from the next reset.
    void set_depth_override(float d) { depth_override_ = d; }
    static const unsigned kMaxLevels = 4;
    void request_readback() { want_readback_ = true; }
    // After the renderer has flushed: (h, dh/dx, dh/dz, 0) per texel, by index.
    bool read(std::vector<float>& out, std::vector<float>* turb = nullptr) const;
    // The height at a world point from the last read-back.
    float height_from(const std::vector<float>& field, float x, float z) const;
    // ... and any of its four channels (the turbulence's: 0 white water, 1 the slick).
    float channel_from(const std::vector<float>& field, float x, float z, int c) const;
    size_t sources() const { return nsrc_; }

    // PHYSICS' COPY (ADR-026 phase 4): the waves' slice is copied into a
    // read-back slot per frame in flight; `latch` takes a slot once its frame
    // has finished (the renderer calls it from next_frame, as the live
    // exposure is read), so the CPU holds the field two frames old. `sample`
    // is bilinear over it: false outside the window or with no field (nothing
    // live), and then h and the slope are 0.
    void set_physics(bool on) { physics_on_ = on; if (!on) cpu_valid_ = false; }
    void latch(UINT slot);
    void latch_newest();   // after a full flush: the newest slot written
    bool sample(float x, float z, float& h, float& dhdx, float& dhdz) const;
    bool physics_valid() const { return cpu_valid_; }
    // The dent a source pressed into that same field, at (x, z): every
    // source whose owner is `self` -- or, with `whole_kind`, whose owner's
    // top 32 bits are self's -- as the field holds it. A pressure P over the
    // footprint stands the water P lower under it once it is steady (the
    // linear theory's hydrostatic answer: dphi/dt = 0), but the coarse window
    // carries no wave under the split, so what it holds of a small body's
    // dent is LOW-PASSED. Its depth is the band's sharp cut applied to the
    // footprint's spectrum (dent_peak); its shape is the footprint widened
    // until it holds the same volume. Measured by --wake-test.
    // A `self` of ~0 is every source: the waves with no dent in them.
    float own_dent(float x, float z, uint64_t self, bool whole_kind, float& dhdx, float& dhdz) const;
    // What share of P a still footprint al x ac holds at its middle.
    float dent_peak(float al, float ac) const;

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool ready_ = false, live_ = false, reset_ = true, want_readback_ = false, readback_ready_ = false;
    Tuning tune_;
    ComPtr<ID3D12Resource> state_, a_, b_, depth_, out_, cb_[2], readback_, turb_[2];
    unsigned turb_flip_ = 0;
    void* cb_cpu_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> prepare_, fwd_rows_, fwd_cols_, rotate_, inv_rows_, inv_cols_, blend_;
    bool levels_on_ = true;
    float depth_override_ = 0.0f;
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
    // Physics' copy (phase 4).
    bool physics_on_ = false, cpu_valid_ = false;
    ComPtr<ID3D12Resource> phys_[2];
    void* phys_map_[2] = {};
    bool phys_written_[2] = {false, false};
    int phys_origin_[2][2] = {{0, 0}, {0, 0}};
    uint64_t phys_serial_[2] = {0, 0}, rec_serial_ = 0;
    std::vector<uint16_t> cpu_;
    int cpu_origin_[2] = {0, 0};
    struct PhysSrc { float x, z, al, ac, hx, hz, p; uint64_t owner; float wa, wc; };
    std::vector<PhysSrc> last_src_, phys_src_[2], cpu_src_;
};

}  // namespace engine
