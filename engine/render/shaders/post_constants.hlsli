// The post chain's constants: post.hlsl's, and hair_draw.hlsl's, which lays the
// same air over the strands as the composite lays over everything else.
// PostConstants in renderer.cpp is this; keep them equal.
#ifndef POST_CONSTANTS_HLSLI
#define POST_CONSTANTS_HLSLI

cbuffer PostConstants : register(b0) {
    row_major float4x4 inv_view_proj;    // this frame, jittered, CAMERA-RELATIVE (clip to a point minus cam_pos)
    row_major float4x4 view_proj;        // this frame, jittered
    row_major float4x4 prev_view_proj;   // TAA: this frame's UNJITTERED clip space to last frame's (composed in double)
    float3 cam_pos;   float time;
    float3 sun_dir;   float near_plane;
    float  far_plane; float sharpen;
    float2 inv_size;
    float2 jitter_ndc;
    uint   width;     uint height;
    uint   hist_cur;  uint flags;        // 1 taa, 2 ao, 4 contact, 8 history valid
    uint   frame;     float ao_radius;
    float  contact_len; float debug;     // 1 ao only, 2 contact only
    float  dt;          float ev_comp;   // seconds since last frame; exposure compensation, stops
    float  ev100_fixed; uint  tonemap;   // a fixed EV100 when > -100, else metered; 0 raw, 1 AgX, 2 ACES
    float  meter_lo;    float meter_hi;  // the metered band, as fractions of the pixels
    uint   expo_flags;  float agx_saturation;   // expo_flags 1: adapt instantly (a still)
    float  agx_power;   float cam_alt_km;   // AgX look; the camera's altitude for the sky table
    float3 sky_sun_dir;  float ssgi_radius;     // the sun and moon themselves, for their disks; the bounce's reach, m (0 off)
    float3 sky_moon_dir; float ssgi_thickness;  // the thickness assumed behind each depth sample, m
    float3 sun_disk;     float cam_sky;      // disk radiance seen from the camera, nits; cam_sky: the heightfield GI's share of open sky at the eye
    float3 moon_disk;    float clouds_on;   // ADR-005: the clouds' resolved textures at t12, t13
    float3 cam_fwd;      float fog_on;       // the mist (L4): fog.hlsl's integrated volume
    float  fog_near;     float fog_log_ratio;
    float  ev_floor;     float cam_open;      // dark vision: how far down the eye adapts (EV100), by its open sky (0..1, geometry)
    float4 cloud_shadow; // ADR-005 C2: the cloud-shadow map's centre x, z (cloud-base plane), half extent m, base altitude m
    float4 wet;          // ADR-005 C4: the rain now, the ripples' clock (s), radians a pixel, w > 0.5 puddles to reflect
    float4 storm;        // ADR-005 C5: x the storm deck's dimming of the sky's light, 1 none; y the camera's darkness, 1 - its sky access (sky_access.h)
    float4 hfog_a;       // the exploration fog (haze.hlsli): ground sigma, scale height; valley sigma, scale height
    float4 hfog_b;       // ... deep sigma, scale height; base altitude; w on
    float4 hfog_c;       // ... greying, dimming, albedo, the eye's sky share
    float4 adapt;        // dark vision: into the dark (s); light presence 0..1; into the light (s); lit key (stops)
    float4 dark;         // dark vision's display floor: lift, threshold nits, on; the player's brightness (gamma)
    // Under the sea (ADR-006 stage 2, cs_underwater). water_ext: the water's
    // extinction per metre (rgb, the sea's own, turbidity included), w 1 when
    // the EYE is under the sea. water_sun / water_sky: the light the water's
    // body scatters to the eye just under the surface, from the sun (before
    // the clouds' shadow) and from the sky (rgb, nits); water_sun.w sea level.
    float4 water_ext;
    float4 water_sun;
    float4 water_sky;
    float4 haze_shade;   // the haze's terrain shadow (haze.hlsli): x the sky's share of the air's light; w on
    // Depth of field (the DoF section below). dof_a: x on; y the radius at
    // the horizon, half-res pixels (coc = y (1 - F/d)); z, w the nearest and furthest
    // focus, m. dof_b: x the focus's time constant, s; y ignore what is
    // nearer than this, m (the player's own body); z the largest blur radius,
    // half-res pixels; w a fixed focus distance, m (0 autofocus).
    float4 dof_a;
    float4 dof_b;
    // THE WINDOW'S SIZE (ADR-024 phase 2). `width`, `height` and `inv_size`
    // above are the RENDER size: the scene and everything up to TAA. What
    // follows the upscale -- the meter, depth of field, ps_final -- is this.
    uint   out_w;     uint out_h;
    float2 out_inv;
    float  ao_strength;   // a power on the AO: 1 as computed, more is darker
    float  golden;        // the golden hours' push on the hues (golden_grade), 0 none
    float2 pad_ao;
};

#endif
