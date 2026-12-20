// AMD FSR through the FFX API (ADR-024 phase 3): the upscaler the SDK ships as
// signed DLLs -- FSR 4.1 where the card has it (RDNA3 and newer), FSR 3.1.6
// otherwise -- in place of our TAA and its resample.
//
// The loader (amd_fidelityfx_loader_dx12.dll) is loaded at RUN time, never
// linked, and it finds the upscaler DLL beside it: a checkout that has not run
// tools/fsr/fetch_fsr.py simply has no FSR, and the engine keeps its own TAA.
//
// Nothing here knows the renderer. It is handed the command list and the
// resources with the states they are in, and gives the jitter back.
#pragma once

#include <cstdint>
#include <string>

// Declared, not included: this header is included by the renderer's, ahead of
// worldgen's, and <d3d12.h> brings Windows' min / max macros with it.
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace engine {

class Fsr {
public:
    ~Fsr();

    // Load the loader from beside the executable. False (and why, in
    // `why()`) when the DLLs are not there or the API does not answer.
    bool load(ID3D12Device* device);
    bool loaded() const { return create_ != nullptr; }

    // A context for this window size; render sizes up to it may be
    // dispatched. Remade when the window changes; `drop()` waits for nothing,
    // so the caller has the GPU idle first.
    bool ensure(unsigned display_w, unsigned display_h);
    void drop();
    bool ready() const { return ctx_ != nullptr; }

    // The jitter for frame `index` at this ratio, in RENDER PIXELS (what the
    // dispatch is told), from FSR's own sequence -- its phase count follows
    // the ratio, so an upscaled frame is covered as it expects.
    void jitter(uint64_t index, unsigned render_w, unsigned display_w, float& x, float& y);

    struct Inputs {
        ID3D12GraphicsCommandList* cmd = nullptr;
        ID3D12Resource* colour = nullptr;   // linear HDR, the render size
        ID3D12Resource* depth = nullptr;    // R32 (typeless D32), not inverted, finite far plane
        ID3D12Resource* motion = nullptr;   // R16G16 uv, NOW minus LAST frame (scene_targets.h)
        ID3D12Resource* output = nullptr;   // RGBA16F, the window's size, in UNORDERED_ACCESS
        ID3D12Resource* reactive = nullptr;     // R8, the render size: trust the history less (null: none)
        ID3D12Resource* composition = nullptr;  // R8: transparency and composition (null: none)
        unsigned render_w = 0, render_h = 0, display_w = 0, display_h = 0;
        float jitter_x = 0, jitter_y = 0;   // render pixels, as jitter() gave
        float dt_ms = 16.7f;
        float near_m = 0.2f, far_m = 1000.0f, fov_y = 1.0f;
        bool reset = false;
        float sharpness = 0.0f;             // FSR's own sharpening, 0 off
    };
    // Record the upscale. The inputs are in a shader-read state, the output
    // in unordered access, and the FFX backend leaves them so; it binds its
    // OWN descriptor heaps, so the caller rebinds its own after.
    bool dispatch(const Inputs& in);

    // Which upscaler the DLL chose, for the reports ("FSR 4.1.2", ...).
    const std::string& version() const { return version_; }
    // Every version the DLL offered this card, as named ("4.1.2, 3.1.6, ...").
    const std::string& available() const { return available_; }
    // Ask for the newest offered (the default) or leave the DLL's own choice.
    void set_prefer_newest(bool on) { prefer_newest_ = on; }
    const std::string& why() const { return why_; }

private:
    void* module_ = nullptr;   // HMODULE
    ID3D12Device* device_ = nullptr;
    void* create_ = nullptr;   // the five entry points, as the loader header's types
    void* destroy_ = nullptr;
    void* query_ = nullptr;
    void* dispatch_ = nullptr;
    void* configure_ = nullptr;
    void* ctx_ = nullptr;      // ffxContext
    unsigned ctx_w_ = 0, ctx_h_ = 0;
    std::string version_, why_, available_;
    bool prefer_newest_ = true;
};

}  // namespace engine
