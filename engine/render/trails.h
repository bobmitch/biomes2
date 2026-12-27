#pragma once
// ---------------------------------------------------------------------------
// THE STREAK BEHIND AN ARROW (docs/adr-037): a thin pale ribbon along the way it
// has come, tapering and fading over a fraction of a second, so its flight can be
// followed. An arrow is a pixel or two of brown going a metre a frame.
//
// Camera-facing, never under a couple of pixels wide, blended over the lit scene
// where the lightning is drawn (after the sea and the rain, before TAA), depth
// tested by hand. Its brightness follows the EYE (`grey`, the scene's middle grey
// in nits): it is there to be seen, by day and by night alike, and lights nothing.
//
// Whoever owns the flights hands over the whole list every frame; nothing is kept.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace engine {

struct TrailSegment {
    float a[3];  float ka;     // the older end, and how much is left of it, 0 to 1
    float b[3];  float kb;
    float width; float pad[3];   // m, where k is 1
};

class Trails {
public:
    static const unsigned kMaxSegments = 1024;
    struct Frame {
        float view_proj[16];   // this frame, jittered
        float cam_pos[3];
        float near_plane, far_plane;
        float pixel_angle;     // radians a pixel
        float grey;            // nits that land on middle grey
        unsigned width, height;
    };
    bool init(ID3D12Device* device, DXGI_FORMAT target, std::string& error);
    void set(const std::vector<TrailSegment>& s) { segs_ = s; }
    bool any() const { return ready_ && !segs_.empty(); }
    void record(ID3D12GraphicsCommandList* cmd, unsigned frame, const Frame& f, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                D3D12_GPU_DESCRIPTOR_HANDLE depth_table);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool ready_ = false;
    std::vector<TrailSegment> segs_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
    ComPtr<ID3D12Resource> cb_[2], segbuf_[2];     // one a frame in flight
    void* cb_cpu_[2] = {};
    void* seg_cpu_[2] = {};
};

}  // namespace engine
