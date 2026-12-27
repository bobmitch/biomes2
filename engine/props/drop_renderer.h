// ---------------------------------------------------------------------------
// Drawing what lies on the ground (drops.h): one instanced draw a shape, on
// the terrain's root signature after the mushrooms. It reads Drops and
// changes nothing in it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROPS_DROP_RENDERER_H
#define ENGINE_PROPS_DROP_RENDERER_H

#include "engine/props/drops.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {

struct DropGpu {
    float pos[3];
    float scale;
    float rot[4];      // quaternion
    float tint[3];     // the bundle's colour, linear
    float fade;        // 1 whole, 0 gone
    // MOTION VECTORS (motion.hlsli): where it was LAST frame -- a drop in
    // flight, a gore chunk, a bundle popping in (DropRenderer::prepare remembers
    // each by id).
    float prev_pos[3];
    float prev_scale;
    float prev_rot[4];
};
static_assert(sizeof(DropGpu) == 80, "DropInst in drops.hlsl");

class DropRenderer {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxDrawn = 4096;
    static constexpr float kDrawDist = 90.0f;      // metres, flat

    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              std::string& error);
    bool ready() const { return ready_; }
    // The colour a bundle of this item is drawn in; anything not named here
    // takes the default. Set from the item table at startup.
    void set_tint(const std::string& item, const float srgb[3]);
    // A BUNDLE OF THIS ITEM WEARS PHOTOGRAPHED WOOD: the CC0 bark scan on
    // its logs' sides and the grain scan, with rings, on their cut ends --
    // the scan library's row `scan_row`, retinted to the item's own colour.
    // Anything not named, or no row (no packs fetched), keeps the flat tint.
    void set_scanned(const std::string& item) {
        for (const std::string& s : scanned_) if (s == item) return;   // set again on every F12
        scanned_.push_back(item);
    }
    void set_scan_row(int row) { scan_row_ = row; }
    static constexpr const char* kBarkScan = "Bark012";
    static constexpr const char* kGrainScan = "Wood059";

    void prepare(UINT frame, const Drops& drops, const float cam[3], const float view_proj[16]);
    // The terrain's root signature, constants, shadow CBV and table bound.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    size_t drawn() const { return drawn_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    static const int kShapes = Drops::kShapes;
    struct Tint { std::string item; float rgb[3]; };
    const float* tint_of(const std::string& item) const;

    bool ready_ = false;
    // Each drop's transform as last drawn, by id: its motion vectors' last frame.
    std::unordered_map<uint32_t, std::array<float, 8>> prev_xf_;
    std::vector<Tint> tints_;
    std::vector<std::string> scanned_;
    int scan_row_ = -1;
    size_t drawn_ = 0;

    ComPtr<ID3D12Resource> vb_, ib_, inst_[kFrames];
    DropGpu* inst_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12PipelineState> pso_;
    // Per frame, per shape: instances drawn, one range after another.
    UINT counts_[kFrames][kShapes] = {};
};

}  // namespace engine

#endif  // ENGINE_PROPS_DROP_RENDERER_H
