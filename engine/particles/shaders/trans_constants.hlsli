#ifndef ENGINE_TRANS_CONSTANTS_HLSLI
#define ENGINE_TRANS_CONSTANTS_HLSLI
// The constants of the passes that draw over the composited scene: the
// translucent one (particles_trans.hlsl) and the spray (particles_spray.hlsl).
// Matches TransConstants in particles.cpp.
cbuffer TransConstants : register(b0) {
    row_major float4x4 view_proj;
    float3 cam_pos;       float near_plane;
    float3 cam_fwd;       float far_plane;
    float2 inv_size;      float cam_alt_km;     float fog_on;
    float3 sky_sun_dir;   float fog_near;
    float3 sky_moon_dir;  float fog_log_ratio;
    float3 sun_disk;      float cam_sky;
    float3 moon_disk;     float soft_m;         // the soft fade's reach, metres
    float4 hfog_a;        // the exploration fog (haze.hlsli), as post.hlsl
    float4 hfog_b;
    float4 hfog_c;
    float  pool_size;     float debug;          float haze_on;   float max_sorted;
    // The frame's LIGHT (phase 3): six-way needs a DIRECTION to blend the
    // six bakes by and an INTENSITY to multiply, and phase 1's flat
    // stand-in needed neither.
    float3 key_dir;       float sixway_on;
    float3 key_lux;       float key_open;   // the clouds' mean sunlit share (particles_spray.hlsl)
    float3 sky_mean;      float emit_n;
    float4 pad3;
    // THE FIRE UNDER THE PLUME (decision 5), as constants rather than
    // through the cluster list: xyz where it is and w its range, and the
    // candela it puts out. Four at most, the brightest flames near the
    // camera, and the inverse square does the rest -- a second fire thirty
    // metres away contributes nothing to this plume by arithmetic, which
    // is decision 5's own correctness argument and is why no clustering
    // is wanted here.
    float4 emit_pos[kTransEmitters];
    float4 emit_lux[kTransEmitters];
};
#endif
