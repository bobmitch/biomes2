int run_lights_report(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const char* cmdline = args.cmdline;
    // --lights-report (ADR-004 L3): local lights at night, at ground
    // level, measured -- the frame with none, with the torch, with 64
    // campfires with and without their shadows, and with 255 -- and what
    // the clusters and the shadow budget did.
    const std::string cl = cmdline ? cmdline : "";
    if (cl.find("--time") == std::string::npos) g_renderer.set_time_of_day(23.0f);
    g_renderer.set_vsync(false);
    const engine::SeedGround& wg = g_world.ground();
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
    g_camera.yaw = 0.15f; g_camera.pitch = -0.12f;
    std::remove("build/lights_report.txt");
    // A running clock: flames flicker and the carried torch wanders, so
    // its shadow is redrawn every frame as it is in play. A frozen clock
    // cached it and reported its shadows as free.
    float clock = 0.0f;
    auto frame = [&]() -> bool {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        clock += 1.0f / 60.0f;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, clock, v);
        g_renderer.render(v);
        return true;
    };
    for (int i = 0; i < 900; ++i) {
        if (!frame()) break;
        if (i > 60 && g_renderer.stats().pending == 0 && g_world.tree_field().settled()) break;
    }
    FILE* f = std::fopen("build/lights_report.txt", "w");
    if (!f) return 1;
    const engine::SkyFrame& sf = g_renderer.sky_frame();
    std::fprintf(f, "lights report (ADR-004 L3): %02d:%02d, key light the %s; camera at ground level, (0, %.1f, 0)\n\n",
                 int(sf.hours), int((sf.hours - float(int(sf.hours))) * 60.0f), sf.key_is_moon ? "moon" : "sun", g_camera.y);
    // `walk`: the camera walks at 3 m/s, so the carried torch moves every
    // frame and all six of its faces are redrawn every frame -- a torch
    // held still is redrawn only once it has wandered a centimetre.
    struct Config { const char* name; bool torch; int lights; bool shadows; bool walk; };
    const Config configs[] = {
        {"no local lights", false, 0, true, false},
        {"the torch, held still", true, 0, true, false},
        {"the torch, walking at 3 m/s", true, 0, true, true},
        {"torch + 64 campfires, no local shadows", true, 64, false, false},
        {"torch + 64 campfires", true, 64, true, false},
        {"torch + 255 campfires", true, 255, true, false},
    };
    const float home_x = g_camera.x;
    LARGE_INTEGER qf, q0, q1;
    QueryPerformanceFrequency(&qf);
    for (const Config& c : configs) {
        // Home first: the campfires are scattered round the camera, and a
        // walking config leaves it 20 m away.
        g_camera.x = home_x;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
        g_renderer.clear_lights();
        g_renderer.set_carried_torch(c.torch);
        g_renderer.set_light_shadows(c.shadows);
        scatter_lights(c.lights);
        for (int i = 0; i < 90; ++i) frame();
        std::vector<double> ms;
        unsigned faces = 0, draws = 0;
        for (int i = 0; i < 400; ++i) {
            if (c.walk) {
                g_camera.x += 0.05f;
                g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
            }
            QueryPerformanceCounter(&q0);
            if (!frame()) break;
            QueryPerformanceCounter(&q1);
            ms.push_back(1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart));
            faces += g_renderer.light_stats().faces_drawn;
            draws += g_renderer.light_stats().chunk_draws;
        }
        std::sort(ms.begin(), ms.end());
        double mean = 0.0;
        for (double x : ms) mean += x;
        mean = ms.empty() ? 0.0 : mean / double(ms.size());
        const double p99 = ms.empty() ? 0.0 : ms[size_t(double(ms.size() - 1) * 0.99)];
        const engine::Renderer::LightStats& ls = g_renderer.light_stats();
        std::fprintf(f, "%-40s frame mean %.2f ms, 99th %.2f ms\n", c.name, mean, p99);
        std::fprintf(f, "    lights %u, with a shadow ready %u; shadow faces redrawn %.1f a frame (%.0f chunk draws)\n",
                     ls.lights, ls.shadowed, ms.empty() ? 0.0 : double(faces) / ms.size(),
                     ms.empty() ? 0.0 : double(draws) / ms.size());
        std::fprintf(f, "    clusters: %u of %u lit, %u lights listed in all (%.1f per lit cluster), most in one %u, overflowed %u\n",
                     ls.clusters_lit, engine::kClusterCount, ls.cluster_items,
                     ls.clusters_lit ? double(ls.cluster_items) / ls.clusters_lit : 0.0,
                     ls.max_in_cluster, ls.overflowed);
    }
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}
