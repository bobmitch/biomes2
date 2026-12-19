// ---------------------------------------------------------------------------
// Does the real field function compile as HLSL?
//
// ADR-001's central bet is that worldgen/shaders/ is "ordinary C++ that also
// compiles as HLSL", and until M1 nothing had ever compiled noise.h or
// field.h that way. B1 proved only the empty half -- field_types.h, which is
// nothing but a WG_FN define once __cplusplus is absent.
//
// This probe exists to answer that question on its own, before any of the
// machinery that would depend on the answer. It calls one function from each
// layer so nothing is dead-stripped before the compiler has seen it.
// ---------------------------------------------------------------------------

#include "worldgen/shaders/field.h"

RWStructuredBuffer<float> g_out : register(u0);

[numthreads(1, 1, 1)]
void cs_probe(uint3 id : SV_DispatchThreadID) {
    // Read from the buffer, not literals. With constant inputs the compiler
    // folds the whole field away and still reports success, which proves the
    // headers PARSE as HLSL but not that any code was generated for them.
    const float x = g_out[1], z = g_out[2], r = g_out[3];

    // Layer 0 and 1: the continent mask and the danger field.
    float acc = layer0_height(x, z, r, 1.0f / 5200.0f, 5, 0.20f, 1.60f, -0.0248f,
                              0x12345678u, 0.0f);
    acc += layer1_danger(x, z, r, 0.60f, 1.0f / 2000.0f, 3, 0x9E3779B1u, 1, 0.85f);
    // ADR-015's ring, so the dialect check covers it too.
    // (Rewritten for v40: wall_apply took a WallParams since v27 and this
    // line had not compiled since -- the check was red on main.)
    WallParams wpr;
    wpr.r_wall_m = 6886.0f; wpr.half_width = 150.0f; wpr.taper = 0.15f; wpr.crest_m = 300.0f;
    wpr.wander_m = 60.0f; wpr.wander_period = 600.0f; wpr.crest_noise_m = 22.0f; wpr.crest_period = 90.0f;
    wpr.face_relief_m = 6.0f; wpr.face_period = 55.0f; wpr.face_stretch = 2.8f; wpr.face_keep = 0.45f;
    wpr.face_octaves = 5; wpr.strata_m = 3.0f; wpr.strata_period = 40.0f; wpr.strata_tilt = 0.1f;
    wpr.talus_rise_m = 18.0f; wpr.talus_run_m = 42.0f; wpr.talus_curve = 0.6f; wpr.talus_vary = 0.35f;
    wpr.seed = 0x5A5A5A5Au;
    acc += wall_apply(acc, x, z, r * 10000.0f, wpr, 0.0f);

    // Layer 4: a biome profile and the cross-boundary blend.
    BiomeProfile p;
    p.base_elevation = 10.0f;
    p.amplitude = 40.0f;
    p.octaves = 4;
    p.lacunarity = 2.0f;
    p.gain = 0.5f;
    p.ridge_blend = 0.3f;
    p.flatness = 1.2f;
    p.detail_amp = 0.0f;
    p.detail_fine_amp = 0.0f;
    p.terrace_step = 8.0f;
    p.terrace_riser = 0.35f;
    p.terrace_fine = 0.3f;
    p.strata_m = 0.0f;
    p.overhang_strength = 0.4f;
    p.cave_density = 0.5f;
    p.cave_depth_min = 8.0f;
    p.cave_depth_max = 220.0f;
    acc += layer4_profile(x, z, 1.0f / 900.0f, p, 0xABCDEF01u, 0.0f);
    acc += strata_carve(0.5f, x, 3.0f, z, 1.4f, 12.0f, 0.12f, 0x1234u, 0.0f);
    acc += site_arch_density(-1.0f, x, 5.0f, z, -10.0f, 0.0f, 10.0f, 0.0f, 2.0f, 2.4f, 0x4321u, 0.0f);
    acc += layer4_blend(1.0f, 0.5f, 2.0f, 0.25f, 3.0f, 0.125f, 4.0f, 0.125f, 1.0f);
    acc += layer4_height(0.3f, 140.0f, 12.0f, 0.0f);
    acc += layer4_height_shelf(-0.02f, 140.0f, 0.0f, 0.0f, 0.5f, 0.05f);

    // Layer 0 prototype: the regime, the fine noise and the shelf.
    Layer0Params l0;
    l0.freq = 1.0f / 5200.0f;
    l0.octaves = 5;
    l0.centre_floor = 0.0f;
    l0.centre_radius = 0.12f;
    l0.dome_amp = 0.7f;
    l0.edge_drop = 1.6f;
    l0.land_offset = -0.05f;
    l0.fine_freq = 1.0f / 1500.0f;
    l0.fine_octaves = 4;
    l0.fine_weight = 0.3f;
    l0.fine_regime = 0.2f;
    l0.regime_freq = 1.0f / 7000.0f;
    l0.regime_octaves = 3;
    l0.regime_mean = 0.0f;
    l0.regime_amp = 0.1f;
    l0.regime_on = 1;
    l0.shelf_depth = 0.5f;
    l0.shelf_width = 0.05f;
    l0.shelf_regime = 0.2f;
    l0.land_edge = 0.8333f;
    l0.inv_ring_r2 = 1.0f / (10000.0f * 10000.0f);
    l0.bias_centre = 1.5f;
    l0.bias_outer = -0.75f;
    l0.bias_inner_t = 0.12f;
    l0.bias_outer_t = 0.40f;
    l0.bias_rim_t = 0.80f;
    l0.fine_bias_centre = 0.5f;
    l0.sea_bias = -0.03f;
    l0.sea_bias_t0 = 0.1f;
    l0.seed = 0x12345678u;
    l0.seed_fine = 0x2345678Au;
    l0.seed_regime = 0x345678ABu;
    // v40: the mountains, served by field.h's flat default fetch here.
    l0.mt.count = 1;
    l0.mt.boss = 1;
    l0.mt.scale = 140.0f;
    l0.mt.warp = 0.13f;
    l0.mt.spur_k = 1.3f;
    l0.mt.spur_depth = 0.3f;
    l0.mt.crag = 0.035f;
    l0.mt.crag_period = 220.0f;
    l0.mt.land_margin = 0.05f;
    l0.mt.seed = 0x456789ABu;
    acc += mountain_apply(1.0f, 0.2f, 0.0f, x, z, l0.mt, 0.0f) + mountain_lift(x, z, l0.mt, 0.0f);
    const Layer0Noise l0n = layer0_noise(x, z, l0, 0.0f);
    acc += layer0_mask(x, z, r, l0, 0.0f) + layer0_shelf_width(l0, l0n.regime);

    // Layer 5: the river channel.
    acc += river_segment_distance(x, z, 0.0f, 0.0f, 100.0f, 100.0f);
    acc += river_carve(50.0f, 3.0f, 8.0f, 2.0f);

    // Layer 6: 3D density, with the cave field inside it.
    acc += layer6_density(x, 12.0f, z, 40.0f, p, 1.0f / 50.0f, 30.0f,
                          1.0f / 260.0f, 10.0f, 0x11111111u, 0x22222222u, 0.0f);

    // Layer 7: the entrance shafts.
    acc += entrance_tube_sd(x, 1.0f, z, 0.0f, 0.0f, 0.0f, 2.0f,
                            10.0f, -20.0f, 10.0f, 3.0f);
    acc += entrance_carve(5.0f, -0.5f, 1.5f, 10.0f);
    acc += entrance_radius(0.4f, 8.0f, 2.4f, 1.8f, 3.5f);

    g_out[0] = acc;
}
