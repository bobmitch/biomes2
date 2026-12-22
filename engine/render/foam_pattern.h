// ---------------------------------------------------------------------------
// FOAM'S STRUCTURE: a tileable height map of a foam NET, baked once.
//
// Sea foam is not a white sheet with holes punched in it. It is a raft of
// bubbles that comes apart: big cells open first, their walls are full of
// middling cells, and those walls of small ones, until only the threads where
// big cells meet are left. So the bake is three Voronoi nets of walls inside
// one another (6, 15 and 38 cells a tile, warped so no wall is straight, the
// walls' corners rounded and thick as a froth's are), summed big over small,
// and that sum is the ORDER in which the foam goes.
//
// It is then EQUALISED: R is a texel's rank among all of them, uniform on
// 0..1. So "keep R > 1 - density" covers exactly `density` of the water,
// whatever the density -- and past where a pixel holds the net, the density
// itself is the average, with nothing to calibrate and no step on the way.
// (The pattern this replaced was round holes in a film: thresholded, it read
// as a sheet of polka dots.)
//
// 1024^2 RGBA8, a full mip chain:
//   R  the net's height, equalised (its smallest mip is 0.5)
//   GB its gradient per tile, / 48, biased to 0.5: the foam's relief
//   A  the smallest net alone: the froth's own bubbles
// Read at two scales by water.hlsl's foam_net.
// ---------------------------------------------------------------------------
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace engine {

class FoamPattern {
public:
    static constexpr int kSize = 1024;
    // How much of the shore's and the objects' foam is drawn: the tuning
    // panel's "Shore foam", --shore-foam <k>; 0 draws none.
    static inline float shore_gain = 1.0f;

    // Bakes, uploads (one wait) and writes the SRV at `heap`[slot].
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT slot,
              std::string& error);
    float mean() const { return mean_; }
    double bake_ms() const { return bake_ms_; }

private:
    Microsoft::WRL::ComPtr<ID3D12Resource> tex_;
    float mean_ = 0.5f;
    double bake_ms_ = 0.0;
};

}  // namespace engine
