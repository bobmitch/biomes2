// ---------------------------------------------------------------------------
// Splats: blood (or anything) laid on the ground, a log or a wall where a
// burst threw it (docs/adr-018 decision 7, phase 4).
//
// A splat is an ORIENTED BOX round a point of a surface, its short axis the
// surface's normal, drawn as a deferred decal: the box's back faces are
// rasterised, each pixel reads the depth there, and a point of the scene
// inside the box takes the splat's pattern. It MULTIPLIES both scene targets
// -- direct and ambient -- by the blood's colour where it lies, which for a
// diffuse surface is changing its albedo (a radiance scales with its albedo),
// and takes the puddle's reflection away under it. No new target, no G-buffer,
// nothing for any other pass to learn: drawn after the opaque scene and
// before the blended passes (the ghost, the sparks), it is part of the
// surface by the time anything reads it.
//
// It is placed on the CPU, by rays into physics from where the burst was
// (main.cpp's corpse_burst), not by reading GPU particle hits back: a ray is
// deterministic and needs no readback. Nothing is saved; a splat fades over
// its life and the oldest goes first past kMax.
// ---------------------------------------------------------------------------
#ifndef ENGINE_RENDER_SPLATS_H
#define ENGINE_RENDER_SPLATS_H

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace engine {

class Splats {
public:
    static const int kMax = 512;      // the Gore slider's top end lays up to 160 a burst
    static const int kFrames = 2;

    struct Splat {
        float pos[3] = {0, 0, 0};     // on the surface
        float n[3] = {0, 1, 0};       // the surface's normal there
        float size = 0.5f;            // metres across
        float colour[3] = {1, 1, 1};  // linear
        float age = 0.0f, life = 20.0f;
        uint32_t seed = 0;
        // Whether it has pressed the grass yet. A splat presses ONCE, as it
        // lands, and the trample map's own slow fade stands the grass back up
        // over its life -- re-pressing it every frame held the sward still
        // under the blood and raced the chunks' stamps for the same texels.
        bool pressed = false;
    };

    bool init(ID3D12Device* device, std::string& error);
    bool ready() const { return ready_; }

    // A splat at `pos` on a surface facing `n`, `size` metres across, in
    // sRGB `srgb`, gone `life_s` seconds later. Past kMax the oldest goes.
    void add(const float pos[3], const float n[3], float size, const float srgb[3], float life_s, uint32_t seed);
    void update(float dt);
    void clear() { s_.clear(); }
    const std::vector<Splat>& splats() const { return s_; }
    void mark_pressed(size_t i) { if (i < s_.size()) s_[i].pressed = true; }

    // Records the draw. `vp_rel` is this frame's jittered view-projection
    // with the camera at the origin, `inv_rel` its inverse (renderer.h's
    // inv_rel_), both row-major as the post chain takes them; `depth_table`
    // the shader-visible SRV of the depth buffer (in DEPTH_READ |
    // PIXEL_SHADER_RESOURCE); the three scene targets are bound by the
    // caller with no depth buffer.
    void record(ID3D12GraphicsCommandList* cmd, int frame, const float vp_rel[16], const float inv_rel[16],
                const float cam[3], int width, int height, D3D12_GPU_DESCRIPTOR_HANDLE depth_table);
    int drawn() const { return drawn_; }

private:
    struct Gpu {
        float centre[3]; float half;     // camera-relative
        float t[3]; float thick;         // along the surface
        float n[3]; float alpha;         // the normal; how strong (the fade)
        float b[3]; float seed;          // along the surface, square to t
        float colour[3]; float pad;
    };
    struct Constants {
        float vp[16];
        float inv[16];
        float inv_size[2];
        float pad[2];
    };
    std::vector<Splat> s_;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12Resource> inst_[kFrames], cb_[kFrames];
    Gpu* inst_cpu_[kFrames] = {};
    Constants* cb_cpu_[kFrames] = {};
    bool ready_ = false;
    int drawn_ = 0;
};

}  // namespace engine

#endif  // ENGINE_RENDER_SPLATS_H
