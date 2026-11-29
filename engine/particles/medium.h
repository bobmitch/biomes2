#pragma once
// ---------------------------------------------------------------------------
// Layer D, media (ADR-008 phase 6, decision 6). Smoke is the first instance
// of this layer, not the layer: density and temperature advected against
// the wind describes steam, poison gas, a dust cloud in a collapsing cave
// and cave damp equally well, so nothing here is named for smoke.
//
// The store is a 1 m grid in the NEAR FIELD'S OWN WINDOW -- the same
// origin, the same 128 x 64 x 128 cells, toroidal the same way -- because
// phase 7's walls (the occupancy volume) and escape routes (the sky-access
// flood) are addressed that way already, and a second scheme would be a
// second thing to keep in step.
//
// It is DRAWN BY THE MIST, not by cards (decision 9): the medium raises
// `sigma_t` in `cs_fog_inject` and carries its own albedo, which buys the
// sun through the cascades, the clouds' shadow, every local light in the
// froxel's cluster with its own shadow, correct depth compositing, the
// temporal history, and no sorting and no overdraw at all. The cost is the
// froxel count, not the amount of smoke.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "engine/particles/particle_table.h"

namespace engine {

class MediumField {
public:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    // The near field's own window (near_field.h kNx/kNy/kNz), checked at
    // init: the two must agree or the medium would not line up with the
    // walls phase 7 reads.
    static const int kNx = 128, kNy = 64, kNz = 128;
    static const int kBlock = 8;
    static const int kBlocks = (kNx / kBlock) * (kNy / kBlock) * (kNz / kBlock);
    static const UINT kMaxEmitters = 8;
    // The most blocks a tick may simulate. 2048 of them -- a fire burning
    // in a sealed room, which fills its window -- is about 0.9 ms
    // extrapolated from the 45 blocks that measure 0.019, and no plume is
    // worth that. The reach below follows the count back so that what
    // survives the cap is what is nearest the camera.
    static const UINT kMaxActiveBlocks = 384;
    // Four heap slots: an SRV and a UAV for each of the two volumes.
    static const UINT kSlots = 4;

    struct Emitter {
        float pos[3] = {0, 0, 0};
        float radius = 0.4f;
        float rate = 1.0f;         // density a second at the middle
        float temperature = 1.0f;
    };

    struct Frame {
        UINT index = 0;
        float dt = 0.0f;
        float time = 0.0f;         // the weather's clock
        int origin[3] = {0, 0, 0}; // the near field's window
        float wind_dir[2] = {1.0f, 0.0f};
        float wind_speed = 0.0f;
        float gust = 0.0f;
        float drift[2] = {0.0f, 0.0f};
    };

    // At most this many world points can be asked at once.
    static const UINT kMaxProbes = 16;
    struct Probe {
        float density = 0.0f, temperature = 0.0f;
        bool  rock = false;
        float sky_m = 255.0f;    // metres to the open sky by path, 255 none
    };

    // `first_slot` is where this class's four descriptors go in the
    // renderer's shared heap. `world` is a GPU handle to the near field's
    // occupancy and top-surface SRVs (adjacent, NearField::kSrvOcc), which
    // are the walls, and `sky` to its sky-access UAV, which is the way
    // out: decision 8 rides on both and both already exist.
    // A table with no medium row leaves `any()` false and nothing is
    // created.
    bool init(ID3D12Device* device, const particles::ParticleTable& table,
              ID3D12DescriptorHeap* heap, UINT first_slot, std::string& error);
    bool ready() const { return ready_; }
    bool any() const { return kind_ >= 0; }
    const particles::MediumRow& row() const { return row_; }

    void clear_emitters() { emitters_.clear(); }
    // The nearest sources win: the list is small and a fire over the
    // horizon has no business in a 128 m window.
    void add_emitter(const Emitter& e) {
        if (emitters_.size() < kMaxEmitters) emitters_.push_back(e);
    }
    size_t emitters() const { return emitters_.size(); }

    // Advect, then emit. Leaves the frame's volume readable as an SRV and
    // the other one writable, which is the state the next frame wants.
    void record(ID3D12GraphicsCommandList* cmd, const Frame& f);
    void set_world(D3D12_GPU_DESCRIPTOR_HANDLE world, D3D12_GPU_DESCRIPTOR_HANDLE sky) {
        world_ = world;
        sky_ = sky;
    }
    // Ask the volume about some world points. The answer lands two frames
    // later, which is what a readback costs; --smoke-test settles the
    // world for seconds before it asks, so that is free there.
    void ask(const std::vector<float>& points_xyz);   // 3 floats a point
    void record_probe(ID3D12GraphicsCommandList* cmd, UINT frame);
    void read_probe(UINT frame);
    const Probe& probe(size_t i) const { return probes_[i]; }
    // Where the mist should read the volume this call last wrote.
    D3D12_GPU_DESCRIPTOR_HANDLE srv() const;
    // For the report and for --smoke-test: how many blocks the frame this
    // index last wrote actually dispatched. Read on the same contract as
    // the light stats -- the frame's fence has been waited for by the time
    // its index comes round again.
    UINT active_blocks() const { return active_; }
    float reach() const { return reach_; }
    void read_active(UINT frame);
    ID3D12Resource* blocks_buffer() const { return blocks_.Get(); }
    ID3D12Resource* list_buffer() const { return list_.Get(); }

private:
    bool ready_ = false;
    int kind_ = -1;
    particles::MediumRow row_;
    std::vector<Emitter> emitters_;
    int prev_origin_[3] = {0, 0, 0};
    int wipe_ = 2;        // the first frames write every block, so both start empty
    // WHICH VOLUME IS BEING WRITTEN, and it is this class's own counter
    // rather than the renderer's frame index: `step_offscreen` -- which is
    // what --smoke-test and every other mode that runs the world forward
    // uses -- does not advance that index, so a ping-pong keyed on it
    // never swaps. The medium then advected an empty buffer every frame
    // and nothing ever accumulated, which looked exactly like the volume
    // not reaching the mist at all.
    UINT cur_ = 1;
    UINT active_ = 0;
    // How far from the camera a block may be and still be simulated. It
    // follows the count back rather than being set: under the cap it opens
    // out, over it, it closes in.
    float reach_ = 128.0f;

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12DescriptorHeap> heap_;
    UINT first_ = 0, inc_ = 0;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> begin_pso_, list_pso_, clear_pso_, advect_pso_, emit_pso_,
        probe_pso_;
    ComPtr<ID3D12CommandSignature> dispatch_sig_;
    ComPtr<ID3D12Resource> vol_[2];
    ComPtr<ID3D12Resource> blocks_, list_, cb_[2], count_rb_[2];
    bool count_pending_[2] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE world_ = {}, sky_ = {};
    ComPtr<ID3D12Resource> probe_in_, probe_out_, probe_rb_[2];
    void* probe_in_cpu_ = nullptr;
    UINT probe_n_ = 0;
    bool probe_pending_[2] = {};
    Probe probes_[kMaxProbes];
    void* cb_cpu_[2] = {};
};

}  // namespace engine
