#pragma once
// ---------------------------------------------------------------------------
// Local lights (ADR-004 L3): torches, fires, later magic. Point or spot, in
// lumens, physically falling off as the inverse square of distance and
// windowed to zero at their range so a light only touches the clusters it
// can reach. Flicker is animation on top, driven by the renderer's clock.
//
// The CPU owns the list; each frame the renderer turns it into GPU records
// (flicker applied, a carried torch placed at the camera), sorts them into
// froxel clusters on the GPU (lights.hlsl), gives the most important few a
// shadow in the light atlas, and every lit shader walks its pixel's cluster
// (local_lights.hlsli).
// ---------------------------------------------------------------------------
#include <cstdint>

namespace engine {

struct LocalLight {
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float lumens = 200.0f;
    // Linear sRGB with a luminance of 1: the light's colour, not its power.
    float color[3] = {1.92f, 0.81f, 0.21f};
    float range = 18.0f;              // metres; the window takes it to zero here
    int   type = 0;                   // 0 point, 1 spot
    float spot_dir[3] = {0.0f, -1.0f, 0.0f};
    float spot_outer_deg = 40.0f, spot_inner_deg = 30.0f;   // half-angles
    bool  shadow = true;
    float flicker = 1.0f;             // 0 steady, 1 a flame
    // DOES ITS INDIRECT LIGHT GO INTO THE BUILDING'S SURFACE CACHE?
    // The DIRECT term is always the shadow cube's -- crisp, per pixel,
    // and nothing here changes it. This is the BOUNCE: a static light
    // baked into what the pieces round it pass on, so a campfire's light
    // reaches round a corner, which `local_fill_irradiance`'s wrapped 20%
    // never can.
    //
    // Off for anything DECORATIVE, which is the point of the flag: a
    // string of them along a wall should cost what a light costs and not
    // a re-trace each. Off too for anything that MOVES -- a carried
    // torch would dirty every piece in reach every frame, and the cache
    // is keyed on geometry.
    bool  bounce = true;
    // Does it draw a flame of its own (build_flame_cards)? Off for the light on
    // a burning body, whose flames are its own (Renderer::set_body_flames).
    bool  card = true;
    bool  body = false;               // that light: its smoke is the body's too
    float clear = 0.0f;               // no part of a body this near it casts: the hand a torch is in
    uint32_t id = 0;                  // set by the renderer
};

// A burning torch: ~200 lm at ~1900 K. In daylight it is invisible beside a
// sun of 100,000 lux, as it should be; at night it is everything.
inline LocalLight make_torch() {
    LocalLight l;
    l.lumens = 200.0f;
    l.range = 18.0f;
    return l;
}

// A campfire: brighter, redder, wider.
inline LocalLight make_campfire() {
    LocalLight l;
    l.lumens = 1500.0f;
    l.color[0] = 2.10f; l.color[1] = 0.76f; l.color[2] = 0.14f;
    l.range = 30.0f;
    return l;
}

// --- GPU layouts, mirrored in local_lights.hlsli and lights.hlsl ------------

struct LocalLightGpu {
    float pos[3];      float range;
    float intensity[3]; float type;    // candela, per channel
    float spot_dir[3]; float cos_outer;
    float cos_inner;   int32_t shadow;  // first face in the face table, or -1
    float moving;      float flame;     // flame 1: it flickers, and is drawn to the eye (fire_gain). moving 1: moved within 60 frames (the carried torch): the near field's far hits skip it
};
static_assert(sizeof(LocalLightGpu) == 64, "LocalLightGpu must match local_lights.hlsli");

struct LightFaceGpu {
    float view_proj[16];
    float rect[4];     // atlas uv of the tile: x, y, size, texel
};
static_assert(sizeof(LightFaceGpu) == 80, "LightFaceGpu must match local_lights.hlsli");

static const uint32_t kMaxLights        = 256;
// Froxel clusters: 16 x 9 screen tiles x 24 slices, log-spaced 0.5-400 m.
static const uint32_t kClusterX         = 16;
static const uint32_t kClusterY         = 9;
static const uint32_t kClusterZ         = 24;
static const uint32_t kClusterCount     = kClusterX * kClusterY * kClusterZ;
static const uint32_t kClusterMaxItems  = 128;   // lights.hlsl kMaxItems, local_lights.hlsli
static const float    kClusterNear      = 0.5f;
static const float    kClusterFar       = 400.0f;
// Shadows: a 6144^2 atlas (144 MB). A shadowed light holds six tiles, a
// cube; at most twelve faces are redrawn a frame, and a light that has not
// moved keeps the faces it has. A light with no slot lights THROUGH ROCK,
// which is why the count went from 8 to 24 (a ninth fire lit straight
// through a wall, its bounce fill with it).
//
// THE LIMIT WAS THE ATLAS, EXACTLY, AND NOT THE DRAWING (ADR-010 decision
// 8b). 6144 / 512 is 12, so 144 tiles, and 24 lights x 6 faces is 144:
// there was not one tile spare. So the tile SIZE follows the light, in one
// atlas, which is what the sun's cascades have always done -- each draws
// into a corner of its slice at its own size, so the atlas is the biggest
// cascade and the rest are free.
//
// Two regions rather than an allocator, because the slot order IS the
// importance order and nothing else needs to be decided: the first
// kBigLights slots take 512 tiles out of the top of the atlas and every
// other slot takes a 256 out of the rest. A lantern with a 6 m range
// across a 4 m room is about 2.3 cm a texel at 256 -- finer than cascade
// 0's 1.7 cm at the quality level that ships -- so a room full of them
// costs a quarter of the area a campfire does.
static const uint32_t kLightAtlas       = 6144;
static const uint32_t kBigTile          = 512;
static const uint32_t kSmallTile        = 256;
static const uint32_t kBigLights        = 8;       // 48 tiles: 12 across, 4 down
static const uint32_t kSmallLights      = 64;      // 384 tiles: 24 across, 16 down
static const uint32_t kMaxShadowLights  = kBigLights + kSmallLights;
static const uint32_t kMaxFacesPerFrame = 12;
// Where the small region starts, in atlas texels.
static const uint32_t kSmallY0          = (kBigLights * 6 + kLightAtlas / kBigTile - 1) /
                                          (kLightAtlas / kBigTile) * kBigTile;

// A face's own tile in the atlas. The FACE TABLE is still indexed by
// slot * 6 + face -- the shader reads a uv rect out of it and has never
// known where the tile is -- so only this has to agree with the scissor.
inline void light_tile_rect(uint32_t slot, int face, uint32_t& x, uint32_t& y, uint32_t& size) {
    if (slot < kBigLights) {
        const uint32_t per = kLightAtlas / kBigTile;
        const uint32_t t = slot * 6u + uint32_t(face);
        x = (t % per) * kBigTile;
        y = (t / per) * kBigTile;
        size = kBigTile;
    } else {
        const uint32_t per = kLightAtlas / kSmallTile;
        const uint32_t t = (slot - kBigLights) * 6u + uint32_t(face);
        x = (t % per) * kSmallTile;
        y = kSmallY0 + (t / per) * kSmallTile;
        size = kSmallTile;
    }
}
static_assert(kSmallY0 + (kSmallLights * 6 + kLightAtlas / kSmallTile - 1) /
                             (kLightAtlas / kSmallTile) * kSmallTile <= kLightAtlas,
              "the small region runs off the bottom of the light atlas");
// The player's body casts into the faces too. They are cached, so a face the
// body is in -- or was in, to take its old shadow out -- is redrawn when the
// pose moves: at most this many a frame, on top of the twelve.
static const uint32_t kMaxBodyFacesPerFrame = 12;
// The carried torch's flame sits just over the fist: nothing of the body
// within this many metres of it casts, or the hand would black it out.
static const float    kTorchBodyClear   = 0.4f;
// Every flickering light's flame is drawn as FLAME CARDS (docs/adr-025,
// Particles::FlameCard), never as particles: one card under this many
// lumens (a carried torch, a candle), a cluster of five at or over it (a
// campfire). Within kFlameCardReach metres of the eye, nearest first.
static const float    kFlameClusterLumens = 1000.0f;
static const float    kFlameCardReach = 150.0f;

}  // namespace engine
