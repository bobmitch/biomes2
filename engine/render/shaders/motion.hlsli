// ---------------------------------------------------------------------------
// Motion vectors for a surface that moves on its own (scene_targets.h).
//
// A static surface writes nothing of its own: scene_out's kMotionStatic says
// "only the camera moved here", and the post chain's cs_motion reprojects it
// by depth. A surface that sways, is skinned or is carried somewhere gives its
// vertex shader where the vertex IS and where it WAS last frame, both as
// positions RELATIVE TO THIS FRAME'S CAMERA, and the pixel shader turns the two
// clip positions into a motion in uv:
//
//     o.mv_now  = motion_clip_now(world - cam_now);
//     o.mv_prev = motion_clip_prev(world_prev - cam_now);
//     ...
//     out.motion = motion_uv(i.mv_now, i.mv_prev);
//
// Both matrices take positions relative to the current camera (they are made
// in double on the CPU: Renderer::record_shadows), so a vertex that did not
// move goes through both with the same small numbers and only the camera's own
// motion is left in the answer -- kilometres from the origin as at it. Clip
// positions are interpolated as attributes and divided per pixel, which is
// exact for the perspective divide.
//
// Needs ShadowConstants (shadow.hlsli) declared before it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_MOTION_HLSLI
#define ENGINE_MOTION_HLSLI

float4 motion_clip_now(float3 rel)  { return mul(float4(rel, 1.0f), l_mv_now); }
float4 motion_clip_prev(float3 rel) { return mul(float4(rel, 1.0f), l_mv_prev); }

// Whether moving surfaces write their own motion this frame (--no-motion).
bool motion_on() { return l_mv.x > 0.5f; }

// This frame's uv minus last frame's, from the two unjittered clip positions.
// A point behind last frame's camera has no last position on screen: it is
// left static, and the camera's reprojection by depth takes it.
float2 motion_uv(float4 now, float4 prev) {
    if (!motion_on() || prev.w <= 1e-4f || now.w <= 1e-4f) return float2(16384.0f, 0.0f);
    const float2 d = now.xy / now.w - prev.xy / prev.w;
    return d * float2(0.5f, -0.5f);
}

#endif
