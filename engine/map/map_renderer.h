#pragma once
// ---------------------------------------------------------------------------
// The map, drawn (ADR-016 decision 4).
//
// The painted image (map_paint.h) and the player's arrow, into a RECT the UI
// reserves, on the back buffer after the scene and BEFORE RmlUi's overlay --
// so the document's frame, labels and buttons draw over it. Its own root
// signature, pipeline and descriptor heap, like the UI renderer's: nothing
// it binds can disturb the scene's.
//
// Why not an RmlUi <img>: RmlUi's renderer has no clip masks and builds
// textures only from icon: sources painted on the CPU, and a map that zooms
// and pans is an image transformed in a clipped rect, which is exactly the
// trap CLAUDE.md records for the options list. Phase 2's explored mask makes
// it worse -- a texture changing every half second.
//
// The view is one MapView (map_view.h) per frame, set by the script through
// the host; a view with w <= 0 draws nothing.
// ---------------------------------------------------------------------------
#include "engine/map/map_view.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace map {

struct MapImage;
class ExploredMask;

class MapRenderer {
public:
    bool init(ID3D12Device* device, DXGI_FORMAT target_format, std::string& error);
    void shutdown();   // after the GPU is idle

    // Hands over the painted image (copied, with its mip chain built here);
    // it is uploaded on the next draw. Call on the main thread.
    bool set_image(const MapImage& img, std::string& error);
    bool has_image() const { return tex_ != nullptr; }
    float extent() const { return extent_; }
    void set_radius(float r) { radius_ = r; }

    // The explored mask (phase 2): what is not in it is drawn as fog. Its
    // changes are uploaded by dirty rectangle on each draw. Null: no fog.
    void set_mask(ExploredMask* m) { mask_ = m; }
    void set_fog(float r, float g, float b) { fog_[0] = r; fog_[1] = g; fog_[2] = b; }

    // The full map's view; `on` false hides it.
    void set_view(bool on, const MapView& v) { on_ = on; view_ = v; }
    bool shown() const { return on_; }
    // The minimap (phase 3): the same pass into a second, smaller rect. Its
    // rect is always explicit; it draws after the full map.
    void set_mini(bool on, const MapView& v) { mini_on_ = on; mini_ = v; }
    bool mini_shown() const { return mini_on_; }
    const MapView& mini() const { return mini_; }
    // The view with its rect resolved against the last target (w or h of 0
    // means the whole target).
    MapView resolved() const;
    // Where the player is and which way they face (world xz, unit).
    void set_player(float x, float z, float fx, float fz) { px_ = x; pz_ = z; fx_ = fx; fz_ = fz; }

    void draw(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width, UINT height);
    // The player's arrow on each map shown, blended, AFTER RmlUi has drawn
    // (so no mark's icon can cover it). Call after draw() in the same frame.
    void draw_arrows(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv);
    // The target's size before the first draw has said it (a still's first
    // frame is also its only one).
    void set_target(UINT w, UINT h) { tw_ = w ? w : 1; th_ = h ? h : 1; }
    UINT target_width() const { return tw_; }
    UINT target_height() const { return th_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    ID3D12Device* device_ = nullptr;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_, arrow_pso_;
    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12Resource> tex_, upload_;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> foot_;
    bool uploaded_ = false;
    int upload_age_ = 0;   // frames since the copy, to retire the upload heap
    float extent_ = 20000.0f, radius_ = 10000.0f;
    bool on_ = false;
    MapView view_;
    bool mini_on_ = false;
    MapView mini_;
    void draw_view(ID3D12GraphicsCommandList* cmd, const MapView& v, float arrow_px, bool masked);
    void bind(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, ID3D12PipelineState* pso);
    bool masked_ = false;
    float px_ = 0.0f, pz_ = 0.0f, fx_ = 0.0f, fz_ = -1.0f;
    // The mask's texture and a ring of upload buffers, one per frame that
    // may be in flight (CLAUDE.md: an upload heap the GPU reads when the
    // frame RUNS needs one per frame in flight).
    bool upload_mask(ID3D12GraphicsCommandList* cmd);
    ExploredMask* mask_ = nullptr;
    ComPtr<ID3D12Resource> mask_tex_;
    ComPtr<ID3D12Resource> mask_up_[3];
    uint8_t* mask_up_cpu_[3] = {nullptr, nullptr, nullptr};
    int mask_ring_ = 0;
    bool mask_ready_ = false;   // written at least once, in PIXEL_SHADER_RESOURCE
    float fog_[3] = {0.34f, 0.36f, 0.38f};
    UINT tw_ = 1280, th_ = 720;
};

}  // namespace map
}  // namespace engine
