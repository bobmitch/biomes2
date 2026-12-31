// --sky-report (ADR-004 L2): the atmosphere model against published
// clear-sky references. CPU only -- no device, no window, no world.
int run_sky_report(const engine::TestRun&) {
    std::string err;
    const bool ok = engine::write_sky_report("build/sky_report.txt", err);
    if (!ok) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) { std::fputs(err.c_str(), ef); std::fclose(ef); }
    }
    return ok ? 0 : 1;
}

// --check-dialect answers ADR-001's central question and nothing else:
// does the real field function compile as HLSL? It needs no device, no
// window and no world, so it runs before any of them exist.
int run_check_dialect(const engine::TestRun&) {
    // Always a real compile: a cache hit would answer "did it compile
    // last time", which is not the question.
    engine::shader_cache_enabled() = false;
    engine::ComPtr<ID3DBlob> blob;
    std::string err;
    const bool ok = engine::compile_shader("engine/field/dialect_probe.hlsl",
                                           "cs_probe", "cs_5_1", blob, err);
    if (FILE* f = std::fopen("build/dialect_check.txt", "w")) {
        std::fprintf(f, "compiling worldgen/shaders/field.h as HLSL: %s\n",
                     ok ? "OK" : "FAILED");
        if (ok) {
            std::fprintf(f, "bytecode: %zu bytes\n",
                         size_t(blob->GetBufferSize()));
        } else {
            std::fprintf(f, "\n%s\n", err.c_str());
        }
        std::fclose(f);
    }
    return ok ? 0 : 1;
}

int run_normal_check(const engine::TestRun&) {
    g_renderer.normal_check("build/normal_check.txt");
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_blend_report(const engine::TestRun&) {
    // --blend-report: is the region-cell blend continuous? The field
    // blends biome properties over the 4 NEAREST cells, with a weight
    // that is non-zero out to blend_width. Where a 5th cell would still
    // have weight, the 4th and 5th trading places is a jump, on a
    // straight bisector. This walks random lines across the disc, finds
    // every place the nearest-4 set changes, and measures the step in the
    // heightfield and in the 3D term there -- a step being a change that
    // does not shrink with the distance it is measured over.
    const engine::SeedGround& wg = g_world.ground();
    const worldgen::SeedWorld& sw = wg.world();
    const worldgen::WorldParams& wp = wg.params();
    const float sea = wp.sea_level;

    struct Near { int id[5]; float d[5]; };
    auto nearest5 = [&](float x, float z, Near& o) {
        const float wx = x + wp.warp_amp * ::fbm(x * wp.warp_freq, z * wp.warp_freq,
                                                 2, 2.0f, 0.5f, sw.s_wx);
        const float wz = z + wp.warp_amp * ::fbm(x * wp.warp_freq, z * wp.warp_freq,
                                                 2, 2.0f, 0.5f, sw.s_wz);
        for (int k = 0; k < 5; ++k) { o.id[k] = -1; o.d[k] = 3e38f; }
        for (size_t c = 0; c < sw.pts.size(); ++c) {
            const float dx = sw.pts[c].first - wx, dz = sw.pts[c].second - wz;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d >= o.d[4]) continue;
            int k = 4;
            while (k > 0 && o.d[k - 1] > d) { o.d[k] = o.d[k - 1]; o.id[k] = o.id[k - 1]; --k; }
            o.d[k] = d; o.id[k] = int(c);
        }
    };
    auto set_key = [](const Near& n) {
        int s[4] = {n.id[0], n.id[1], n.id[2], n.id[3]};
        std::sort(s, s + 4);
        return (unsigned long long)(s[0] & 0xFFFF) | ((unsigned long long)(s[1] & 0xFFFF) << 16) |
               ((unsigned long long)(s[2] & 0xFFFF) << 32) | ((unsigned long long)(s[3] & 0xFFFF) << 48);
    };
    auto term_at = [&](float x, float z) {
        const float h = wg.height(x, z);
        return wg.density(x, h, z);   // (h - y) is 0 at y = h
    };

    unsigned long long rng = 0x9E3779B97F4A7C15ull;
    auto rnd = [&]() {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        return float((rng >> 40) & 0xFFFFFF) / float(0x1000000);
    };

    int swaps = 0, weighted = 0, weighted_land = 0;
    std::vector<double> hsteps, tsteps;
    double hmax = 0.0, tmax = 0.0;
    float hmax_at[2] = {0, 0}, tmax_at[2] = {0, 0};
    const int kLines = 300;
    const float kLen = 3000.0f, kStep = 2.0f;
    for (int L = 0; L < kLines; ++L) {
        float sx, sz;
        do { sx = (rnd() * 2.0f - 1.0f) * wp.radius; sz = (rnd() * 2.0f - 1.0f) * wp.radius; }
        while (sx * sx + sz * sz > 0.8f * wp.radius * wp.radius);
        float dx, dz, dl;
        do { dx = rnd() * 2.0f - 1.0f; dz = rnd() * 2.0f - 1.0f; dl = std::sqrt(dx * dx + dz * dz); }
        while (dl > 1.0f || dl < 0.1f);
        dx /= dl; dz /= dl;
        Near prev; nearest5(sx, sz, prev);
        unsigned long long pk = set_key(prev);
        for (float s = kStep; s <= kLen; s += kStep) {
            Near cur; nearest5(sx + dx * s, sz + dz * s, cur);
            const unsigned long long ck = set_key(cur);
            if (ck != pk) {
                ++swaps;
                // Bisect to the crossing.
                float a = s - kStep, b = s;
                for (int it = 0; it < 30; ++it) {
                    const float m = 0.5f * (a + b);
                    Near q; nearest5(sx + dx * m, sz + dz * m, q);
                    if (set_key(q) == pk) a = m; else b = m;
                }
                const float cx = sx + dx * 0.5f * (a + b), cz = sz + dz * 0.5f * (a + b);
                Near q; nearest5(cx, cz, q);
                // Weight the 4th/5th carry at the crossing, where they tie.
                const float t = 1.0f - (q.d[3] - q.d[0]) / wp.blend_width;
                const bool both_land = sw.biome[q.id[3]] >= 0 || sw.biome[q.id[4]] >= 0;
                if (t > 0.0f && both_land) {
                    ++weighted;
                    const float h = wg.height(cx, cz);
                    if (h > sea) ++weighted_land;
                    const float r1 = 0.001f, r2 = 0.01f;
                    const float h1 = wg.height(cx + dx * r1, cz + dz * r1) - wg.height(cx - dx * r1, cz - dz * r1);
                    const float h2 = wg.height(cx + dx * r2, cz + dz * r2) - wg.height(cx - dx * r2, cz - dz * r2);
                    const float t1 = term_at(cx + dx * r1, cz + dz * r1) - term_at(cx - dx * r1, cz - dz * r1);
                    const float t2 = term_at(cx + dx * r2, cz + dz * r2) - term_at(cx - dx * r2, cz - dz * r2);
                    // The part that does not scale with the arm is the step.
                    const double hs = std::fabs(double(h1) - double(h2) * 0.1) / 0.9;
                    const double ts = std::fabs(double(t1) - double(t2) * 0.1) / 0.9;
                    hsteps.push_back(hs); tsteps.push_back(ts);
                    if (hs > hmax) { hmax = hs; hmax_at[0] = cx; hmax_at[1] = cz; }
                    if (ts > tmax) { tmax = ts; tmax_at[0] = cx; tmax_at[1] = cz; }
                }
                pk = ck;
            }
        }
    }
    std::sort(hsteps.begin(), hsteps.end());
    std::sort(tsteps.begin(), tsteps.end());
    auto pct = [](const std::vector<double>& v, double p) {
        return v.empty() ? 0.0 : v[size_t(p * double(v.size() - 1))];
    };
    auto over = [](const std::vector<double>& v, double th) {
        int n = 0; for (size_t i = 0; i < v.size(); ++i) if (v[i] > th) ++n; return n;
    };
    if (FILE* f = std::fopen("build/blend_report.txt", "w")) {
        std::fprintf(f, "region-cell blend continuity, %d random lines of %.0f m, %zu cells, "
                        "blend_width %.0f m\n", kLines, kLen, sw.pts.size(), wp.blend_width);
        std::fprintf(f, "places the nearest-4 set changes: %d\n", swaps);
        std::fprintf(f, "  where the cell leaving or joining still had weight: %d (%d on land)\n",
                     weighted, weighted_land);
        std::fprintf(f, "\nheightfield step at those places (m):\n");
        std::fprintf(f, "  median %.4f, 90th %.4f, 99th %.4f, max %.4f at (%.0f, %.0f)\n",
                     pct(hsteps, 0.5), pct(hsteps, 0.9), pct(hsteps, 0.99), hmax,
                     hmax_at[0], hmax_at[1]);
        std::fprintf(f, "  over 0.05 m: %d, over 0.25 m (half a LOD 0 voxel): %d, over 1 m: %d\n",
                     over(hsteps, 0.05), over(hsteps, 0.25), over(hsteps, 1.0));
        std::fprintf(f, "\n3D term (overhang) step at those places (m):\n");
        std::fprintf(f, "  median %.4f, 90th %.4f, 99th %.4f, max %.4f at (%.0f, %.0f)\n",
                     pct(tsteps, 0.5), pct(tsteps, 0.9), pct(tsteps, 0.99), tmax,
                     tmax_at[0], tmax_at[1]);
        std::fprintf(f, "  over 0.05 m: %d, over 0.25 m: %d, over 1 m: %d\n",
                     over(tsteps, 0.05), over(tsteps, 0.25), over(tsteps, 1.0));
        // What the worst places look like: their six nearest cells, and
        // how many of the weighted ones are land. A step that survives
        // a continuous weight must come from the normalisation instead.
        const float* worst[2] = {hmax_at, tmax_at};
        const char*  name[2] = {"height", "3D term"};
        for (int wv = 0; wv < 2; ++wv) {
            Near q; nearest5(worst[wv][0], worst[wv][1], q);
            std::fprintf(f, "\nworst %s step at (%.0f, %.0f), heightfield %.1f m; nearest five"
                            " (dist-d0, biome):", name[wv], worst[wv][0], worst[wv][1],
                         wg.height(worst[wv][0], worst[wv][1]));
            for (int k = 0; k < 5; ++k) {
                std::fprintf(f, " [%.0f b%d]", q.d[k] - q.d[0], sw.biome[q.id[k]]);
            }
            std::fprintf(f, "\n");
        }
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_band_report(const engine::TestRun&) {
    g_renderer.band_report("build/band_report.txt");
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_probe_field(const engine::TestRun& args) {
    const bool debug_layer = args.debug_layer;
    const char* cmdline = args.cmdline;
    // A chunk straddling the surface at the spawn. It was the origin while
    // the centre floor guaranteed land there; since v18 the origin can be
    // sea (on seed 0 the default chunk came back all air).
    float origin[3] = {g_spawn.x - 8.0f, g_spawn.ground - 8.0f, g_spawn.z - 8.0f};
    // --probe-at x z: the chunk centred on the ground there instead.
    {
        const std::string pc = cmdline ? cmdline : "";
        const size_t pa = pc.find("--probe-at");
        float px = 0.0f, pz = 0.0f;
        if (pa != std::string::npos && std::sscanf(pc.c_str() + pa + 10, "%f %f", &px, &pz) == 2) {
            const float gy = g_world.ground().height(px, pz);
            origin[0] = px - 8.0f; origin[1] = gy - 8.0f; origin[2] = pz - 8.0f;
        }
    }
    std::string e;
    g_renderer.probe_field(origin, 0.5f, "build/field_probe.txt", e);
    if (debug_layer) g_renderer.drain_debug_messages("build/d3d12_validation.txt");
    if (!e.empty()) {
        if (FILE* f = std::fopen("build/field_probe.txt", "a")) {
            std::fprintf(f, "error: %s\n", e.c_str());
            std::fclose(f);
        }
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}
