// ---------------------------------------------------------------------------
// THE SPRAY CARDS: torn water, baked once at startup.
//
// What a bow throws is not a cloud and not a scatter of dots: it is a SHEET
// coming apart. It leaves the hull whole, holes open in it, what is between
// the holes draws out into ligaments along the way it is flying, and those
// bead and break into drops with a haze of fine ones round them. One card is
// a hand's breadth to a metre of that, and a slam is a couple of hundred of
// them overlapping, each lying ALONG ITS OWN VELOCITY.
//
// A Texture2DArray, kSize square, RGBA8 with a full mip chain; +v (the
// texture's bottom to top, as the shader lays it) is the way it flies:
//   layers 0..3  sheets: a torn membrane at the root, ligaments forward of
//                it, beads and drops at their ends and between them
//   layers 4..5  mist: a soft uneven haze full of fine drops
//   R  the water's thickness, 0..1
//   G  how long that water LASTS: the shader's threshold climbs with a
//      card's age and takes the low values first, so a card's membrane goes
//      before its ligaments and its drops go last -- it breaks up, it does
//      not fade out
//   B  thickness blurred over a sixteenth of the card, for its shading
// ---------------------------------------------------------------------------
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace engine {

class SprayCards {
public:
    static constexpr int kSize = 512;
    static constexpr int kSheets = 4, kMists = 2;     // particles_spray.hlsl's copy
    static constexpr int kLayers = kSheets + kMists;

    // Bakes, uploads (one wait) and writes the SRV at `heap`[slot].
    // BIOMES_SPRAY_DUMP=1 writes the thickness to build/spray_cards.bmp.
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT slot,
              std::string& error);
    double bake_ms() const { return bake_ms_; }

private:
    Microsoft::WRL::ComPtr<ID3D12Resource> tex_;
    double bake_ms_ = 0.0;
};

}  // namespace engine
