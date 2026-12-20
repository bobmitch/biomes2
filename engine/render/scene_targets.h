// The scene's render targets, as every scene pipeline declares them.
//
//   0  direct light (nits; alpha: how much contact shadow it takes)
//   1  everything else (nits; alpha: how much AO it takes)
//   2  the puddle mask (ADR-005 C4)
//   3  MOTION: this pixel's screen motion since last frame, in uv, this
//      frame's position minus last frame's, jitter excluded -- or
//      kMotionStatic (scene_out.hlsli), "nothing of its own moved here: the
//      camera's motion, from depth". The post chain fills that in
//      (cs_motion), so TAA and an upscaler read one complete field.
//   4  REACTIVE (ADR-024 phase 4): how little an upscaler should trust its
//      history here, 0..1 -- written by what glows without being a surface
//      (the additive sparks, flames and glints, blended MAX), 0 by every
//      opaque surface. The post chain adds what the sea, smoke, rain and
//      lightning changed (cs_fsr_masks) before FSR reads it.
//
// One place, so a fifth target is one edit and a pipeline can never declare
// a different list from the one the frame binds.
#pragma once

#include <d3d12.h>

namespace scene_targets {

constexpr UINT kCount = 5;
constexpr DXGI_FORMAT kColour = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kMotion = DXGI_FORMAT_R16G16_FLOAT;
constexpr DXGI_FORMAT kReactive = DXGI_FORMAT_R8_UNORM;
// Matches kMotionStatic in scene_out.hlsli. 16384 is exact in half float.
constexpr float kMotionStatic = 16384.0f;

// Declare the five targets on a pipeline whose blend state for target 0 is
// already set. Targets 1 and 2 take target 0's blend, as they did when the
// state was not independent; the motion target is never blended, and is
// written only by a pass that `writes_motion` -- a blended one (a decal,
// the build ghost) leaves the motion of what is under it alone.
// `glows`: the additive pass, which writes the REACTIVE target by taking the
// larger of what is there and its own (MAX), and nothing else of its own.
inline void declare(D3D12_GRAPHICS_PIPELINE_STATE_DESC& pd, bool writes_motion = true, bool glows = false) {
    pd.NumRenderTargets = kCount;
    pd.RTVFormats[0] = pd.RTVFormats[1] = pd.RTVFormats[2] = kColour;
    pd.RTVFormats[3] = kMotion;
    pd.RTVFormats[4] = kReactive;
    if (!pd.BlendState.IndependentBlendEnable) {
        pd.BlendState.RenderTarget[1] = pd.BlendState.RenderTarget[0];
        pd.BlendState.RenderTarget[2] = pd.BlendState.RenderTarget[0];
        pd.BlendState.IndependentBlendEnable = TRUE;
    }
    D3D12_RENDER_TARGET_BLEND_DESC m = {};
    m.BlendEnable = FALSE;
    m.LogicOpEnable = FALSE;
    m.SrcBlend = D3D12_BLEND_ONE;
    m.DestBlend = D3D12_BLEND_ZERO;
    m.BlendOp = D3D12_BLEND_OP_ADD;
    m.SrcBlendAlpha = D3D12_BLEND_ONE;
    m.DestBlendAlpha = D3D12_BLEND_ZERO;
    m.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    m.LogicOp = D3D12_LOGIC_OP_NOOP;
    m.RenderTargetWriteMask = writes_motion
        ? UINT8(D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN) : UINT8(0);
    pd.BlendState.RenderTarget[3] = m;
    // The reactive target: an opaque surface overwrites it (with 0, its
    // own), a blended one leaves it, the glows take the MAX.
    D3D12_RENDER_TARGET_BLEND_DESC r = m;
    r.RenderTargetWriteMask = (writes_motion || glows) ? UINT8(D3D12_COLOR_WRITE_ENABLE_RED) : UINT8(0);
    if (glows) {
        r.BlendEnable = TRUE;
        r.SrcBlend = D3D12_BLEND_ONE;
        r.DestBlend = D3D12_BLEND_ONE;
        r.BlendOp = D3D12_BLEND_OP_MAX;
        r.SrcBlendAlpha = D3D12_BLEND_ONE;
        r.DestBlendAlpha = D3D12_BLEND_ONE;
        r.BlendOpAlpha = D3D12_BLEND_OP_MAX;
    }
    pd.BlendState.RenderTarget[4] = r;
}

}  // namespace scene_targets
