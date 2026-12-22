#pragma once
// ---------------------------------------------------------------------------
// The foam breaking crests leave behind them (shaders/whitecaps.hlsl): a
// 512 m window of half-metre texels round the camera, a quarter of it
// updated a frame, read by the sea (water.hlsl, t13). Presentation only.
// ---------------------------------------------------------------------------
#include "engine/render/water_wave.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <string>

namespace engine {

class Whitecaps {
public:
    static const int kSize = 1024;
    static constexpr float kTexel = 0.5f;

    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, UINT srv_slot, UINT uav_slot, std::string& error);
    // This frame's window and sea. `wind_v` and `drift` as the grass has them.
    void update(float cam_x, float cam_z, float time, const WwSea& sea, float roughness,
                const float wind_v[4], const float drift[2]);
    // The caller has the renderer's heap bound. Leaves the map readable by a
    // pixel shader.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    bool readable() const { return ready_ && readable_; }
    // The window's middle x, z, 1 / extent, on -- as water.hlsl takes it.
    void window(float out[4]) const;

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool ready_ = false, readable_ = false, fresh_ = true;
    ComPtr<ID3D12Resource> tex_, cb_[2];
    void* cb_cpu_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT inc_ = 0, uav_ = 0, strip_ = 0;
    int lo_[2] = {0, 0}, strip_lo_[4][2] = {};
    float strip_t_[4] = {-1, -1, -1, -1};
    float time_ = 0.0f, rough_ = 0.0f, wind_v_[4] = {}, drift_[2] = {}, q_ = 0.0f;
    WwSea sea_ = {};
};

}  // namespace engine
