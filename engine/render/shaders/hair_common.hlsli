// ---------------------------------------------------------------------------
// Strand hair (docs/adr-029): one groom on one body, as every hair pass sees it.
// HairCb in engine/hair/hair_system.cpp is this cbuffer; keep them equal.
//
// EVERY POSITION IS RELATIVE TO THE GROOM'S ORIGIN -- the head joint, moving --
// in metres on the world's axes. Kilometres from the world's origin never reach a
// float here, and the simulation's frame is the head's own (decision 3).
// ---------------------------------------------------------------------------
#ifndef HAIR_COMMON_HLSLI
#define HAIR_COMMON_HLSLI

#define HAIR_LAYERS 4u          // ordered fragments a pixel (HairSystem::kLayers)
#define HAIR_WORDS 5u           // those, and the sum of coverage
#define HAIR_MAX_POINTS 33u     // a strand (hair.json's loader)
#define HAIR_GRID 64            // the density volume's side
#define HAIR_VGRID 24           // the velocity grid's

cbuffer HairInst : register(b0, space1) {
    row_major float4x4 h_vp;    // jittered, takes a point relative to the camera
    float4 h_org_cam;           // the origin less the camera; w a strand's width, LOD made good (m)
    float4 h_org_prev;          // LAST frame's origin less THIS camera; w 1 when last frame's points are good
    float4 h_origin;            // the origin in the world; w the clock, wrapped
    float4 h_grid;              // the grids' low corner; w the density cell (m)
    uint4  h_n;                 // strands drawn, points a strand, guides, point stride
    uint4  h_n2;                // strands drawn last frame, first word of the pixels, the volume's slice, frame
    int4   h_rect;              // x, y, w, h on the screen, in the raster's own pixels
    float4 h_screen;            // render w, h; screen pixels a raster pixel; pixels a metre at 1 m
    float4 h_depth;             // nearest view depth of the groom, 1 / its range; near, far planes
    float4 h_box;               // the packed rest points' box: low corner, side (bind space)
    float4 h_sdf;               // the field's low corner, cell (bind space)
    uint4  h_sdf_n;             // its side, 0, substeps, sweeps a substep
    float4 h_inv0, h_inv1, h_inv2;   // back to bind space
    float4 h_wind;              // the air's velocity past the head (m/s); w how gusty it is close to
    float4 h_accel;             // gravity less the head's own acceleration; w a substep (s)
    float4 h_stiff;             // held to its shape: root, tip (rad/s), fade; bend (rad/s)
    float4 h_phys;              // drag (1/s), friction, wetness 0..1, the body's scale
    float4 h_water;             // the water's surface over the origin (m), 1 if any; z the highlight's share
    float4 h_sigma;             // absorption per radius; w roughness
    float4 h_af;                // what a hair passes on; w the cuticle's tilt (rad)
    float4 h_ab;                // ... and sends back; w colour variation
    float4 h_colour;            // the mass's colour, linear; w the share of grey strands
    float4 h_room;              // what a building leaves of the outside; its lamps' lux
    float4 h_lamp;              // towards them
    float4 h_cloud;             // cloud_shadow_at's
    float4 h_centre;            // the middle of the groom, and its radius
    float4 h_dial;              // self shadow's strength, ambient's, debug, fade
    float4 h_flow;              // the WATER's velocity past the head (m/s), what it drags along included; w how lively it is
    float4 h_hat;               // A HAT, in bind space (garment.h's HairHat): hidden where dot(p, xyz) > w; 0 none
    float4 h_gap;               // w > 0 a hood's opening: middle y, front z, half width, half height;
                                // w < 0 a cap's ear flaps: middle z, half width, foot y
    float4 h_sky;               // x how much of the sky's light goes through the fibre; y how far a
                                // flame's light on it follows the eye into daylight
};

struct Bone { float4 r0, r1, r2; };

float3 bone_point(Bone b, float3 p) {
    const float4 h = float4(p, 1.0f);
    return float3(dot(b.r0, h), dot(b.r1, h), dot(b.r2, h));
}

float3 qrot(float4 q, float3 v) { return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
float4 qmul(float4 a, float4 b) {
    return float4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz), a.w * b.w - dot(a.xyz, b.xyz));
}
// The shortest turn from direction a to b, neither need be unit.
float4 qarc(float3 a, float3 b) {
    const float k = sqrt(max(dot(a, a) * dot(b, b), 1e-20f));
    const float4 q = float4(cross(a, b), k + dot(a, b));
    const float l = dot(q, q);
    return l > 1e-12f * k * k ? q * rsqrt(l) : float4(1.0f, 0.0f, 0.0f, 0.0f);
}

// How far under the water a point is, 0 above to 1: a few centimetres' change, so
// nothing snaps as a strand goes through the surface.
float hair_under(float y) { return h_water.y > 0.5f ? smoothstep(-0.01f, 0.05f, h_water.x - y) : 0.0f; }

uint hair_hash(uint x) {
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}
float hair_rand(uint x) { return float(hair_hash(x) >> 8) * (1.0f / 16777216.0f); }

#endif
