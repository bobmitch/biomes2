#pragma once
// ---------------------------------------------------------------------------
// The building's sky visibility, as a volume (ADR-009 phase 3, second
// attempt; the arithmetic and the whole argument are in build_gi.h).
//
// 64 x 32 x 64 cells of 1 m round the camera, R16_FLOAT, holding the share of
// the outside still open at each cell. `cs_build_field` fills it from the
// pieces' own oriented boxes; every lit shader reads it with one trilinear
// fetch through build_gi.hlsli, in place of the rays it used to cast per
// pixel -- which cost 11.6 ms a frame at 1440p standing in a hut.
//
// The WHOLE volume is rebuilt every frame a piece is near. That is not
// laziness: a cell with no box within reach rejects all 48 in a couple of
// compares, so the pass is ~0.05 ms, and rebuilding outright removes a
// toroidal store, an incremental fill and an invalidation rule that would all
// have had to be right.
//
// Presentation only; nothing here is upstream of the golden hash.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace engine {

namespace build {
class Structures;
}

class BuildField {
public:
    // Heap: the field's SRV (t51, the lit tables' eighth range) and the UAV
    // cs_build_field fills. Absolute, like NearField's, because the trees'
    // and the ground cover's tables declare the range too and only a class
    // constant reaches them; renderer.cpp asserts they follow the trample
    // map's, which is the end of the heap.
    static const UINT kSrv = 129, kUav = 130;
    // How far from the camera a piece is worth carrying. Shorter than the
    // volume's half extent (32 m), so its edge cells are always open and the
    // trilinear fetch has nothing to fall off.
    static constexpr float kGather = 20.0f;

    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, std::string& error);
    bool ready() const { return ready_; }

    // This frame's boxes, from the piece map. Returns how many were taken; 0
    // means nothing is built near enough to matter and `record` does nothing.
    size_t gather(const build::Structures* structures, const float cam[3], unsigned long long frame);
    // Fills the volume. Only when gather() took something.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    // ShadowConstants' l_build2: the volume's min corner xyz, metres a cell.
    void constants(float out[4]) const;
    bool filled() const { return filled_; }
    size_t boxes() const { return boxes_; }
    // The same scalar the shader reads, evaluated exactly at a point -- the
    // renderer uses it at the camera, for the AIR there, which no fetch of a
    // field over surfaces can give. `floor_` is what a sealed room keeps.
    float enclosure_at(const float p[3], float floor_) const;

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Constants {
        float origin[4];   // min corner xyz, metres a cell
        float turn[4];     // cos, sin, boxes, unused
        float box[2 * BG_BOXES][4];
    };
    bool ready_ = false, filled_ = false;
    float origin_[3] = {}, turn_[2] = {1.0f, 0.0f};
    size_t boxes_ = 0;
    Constants c_ = {};
    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12Resource> field_, cb_[2];
    void* cb_cpu_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_;
};

}  // namespace engine
