#pragma once
// ---------------------------------------------------------------------------
// SIX-WAY LIGHTING FOR THE TRANSLUCENT LAYER (docs/adr-013, phase 3,
// decision 3).
//
// Phases 1 and 2 bought correctness -- the pass draws in the right place, in
// the right order -- and bought nothing at all about how it LOOKS. An element
// is a flat grey card lit by one dot product, and what makes smoke read as
// smoke is self-shadowing: bright where the light enters, dark on the far
// side, the gradient between them bending round the form. A card cannot have
// that at any coverage, which is the half the `cloud` draw mode never
// attempted and the reason it was removed.
//
// WHAT SIX-WAY IS. Six lightmaps are baked, one per axis direction of the
// card's own frame, recording how the element is lit from that side. At
// runtime the shader blends them by where the light actually is. One bake
// relights correctly under any light at any hour for about six dot products
// a pixel -- which is the property that matters here, because these elements
// OVERLAP and a per-pixel march would pay its full cost at every layer of
// overdraw.
//
// BAKED PROCEDURALLY AT STARTUP, NOT AUTHORED. Six-way is normally fed
// flipbooks rendered offline in an effects package; this project has no art
// pipeline and no intention of growing one. It does have this machinery
// twice already -- the tree impostors are baked at startup from 8 x 8
// hemi-octahedral views with a CPU mip chain in about 180 ms, and the foam
// pattern is a tileable 512^2 bake at about 20 ms -- so this is the same
// move a third time. It costs no download and keeps the look generated.
//
// THE FRAME IS THE CARD'S, which is what makes it view-dependent (the known
// weakness, ADR-013 decision 3). A translucent element is a camera-facing
// billboard, so its axes are `right`, `up` and the normal towards the eye:
// the six bakes are therefore lit-from-the-side, from above, from below,
// from in front and from behind, which is exactly the set a billboard wants.
// The escape, if one bake proves not to be enough, is the impostor atlas --
// several views blended -- and that code already exists.
//
// STORED AS TWO RGBA8 TEXTURES. Six scalars and the coverage come to seven
// channels: A holds (+right, -right, +up) and the COVERAGE in alpha, B holds
// (-up, +towards, -towards). The alpha is what the draw already called the
// card's shape, so the round rim and the volume now come from the same bake
// rather than from an analytic falloff.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace engine {

class SixWay {
public:
    static const unsigned kSize = 128;  // texels a side; the card is square
    // One layer per CARD (particle_table.h's Card): 0 smoke, 1 dust. A
    // Texture2DArray, so a kind picks its shape with one index and the pass
    // keeps its two descriptors.
    static const int kLayers = 2;

    // Bake and upload. `heap` is the renderer's own, `slot_a` the first of
    // two consecutive descriptors. Threaded over rows, as the forest map's
    // bake is; `ms` comes back for startup.txt, beside the impostors' own.
    // Uploads synchronously on `queue`, as FoamPattern's bake does: this
    // runs once at startup and a one-off list is simpler than threading a
    // first-frame upload through the renderer.
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap,
              unsigned slot_a, double& ms, std::string& error);
    bool ready() const { return ready_; }

    // --- what the guard reads ----------------------------------------------
    // The baked texels, for --translucent-test: seven channels a texel,
    // (+x, -x, +y, -y, +z, -z, coverage). The shader's own blend is
    // `blend` below, so the test exercises the arithmetic that ships.
    struct Texel { float dir[6]; float coverage; };
    const std::vector<Texel>& texels(int layer = 0) const { return layer_[layer]; }
    // The shader's blend, in C++: the weights are |l| per axis, normalised,
    // so they sum to one for ANY direction and the result is a convex
    // combination of the six -- which is what makes it energy conserving by
    // construction rather than by tuning.
    static float blend(const Texel& t, const float l[3]);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    bool ready_ = false;
    std::vector<Texel> layer_[kLayers];
    std::vector<unsigned char> rgba_[2];
    ComPtr<ID3D12Resource> tex_[2];
};

}  // namespace engine
