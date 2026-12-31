int run_tab_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    // --tab-test: what pressing Tab does in the window. Fly for 4 s with
    // the window loop's physics step running as it does in fly mode,
    // then drop the character in where the camera is -- exactly the Tab
    // handler -- and let it stand for 6 s. A character that ends up
    // under the ground fell through it.
    // Uncapped, so the fly phase's frame time says what the per-frame
    // terrain sync costs while flying.
    g_renderer.set_vsync(false);
    g_walk = false;
    const engine::SeedGround& wg = g_world.ground();
    double fly_ms_sum = 0.0;
    unsigned long long fly_frames = 0;
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 40.0f;
    g_camera.yaw = 1.0f; g_camera.pitch = -0.3f;

    LARGE_INTEGER tf, t0, tp;
    QueryPerformanceFrequency(&tf);
    QueryPerformanceCounter(&t0);
    tp = t0;
    bool dropped = false;
    float drop_y = 0.0f, ground_at_drop = 0.0f;
    size_t bodies_at_drop = 0;
    float feet_min = 1e9f;
    unsigned long long frames = 0, grounded_frames = 0;
    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - t0.QuadPart) / double(tf.QuadPart);
        double dt = double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart);
        tp = now;
        if (dt > 0.1) dt = 0.1;
        if (total >= 10.0) break;

        if (!dropped && total >= 4.0) {
            // The Tab handler, verbatim.
            g_walk = true;
            g_physics.place_character(g_camera.x, g_camera.y, g_camera.z);
            dropped = true;
            drop_y = g_camera.y;
            ground_at_drop = wg.height(g_camera.x, g_camera.z);
            bodies_at_drop = g_physics.body_count();
        }
        if (!g_walk) {
            // Flying: forward at 30 m/s, as a person would before landing.
            g_camera.x += std::sin(g_camera.yaw) * 30.0f * float(dt);
            g_camera.z += std::cos(g_camera.yaw) * 30.0f * float(dt);
            step_window_physics(float(dt), float(total), 0.0f, 0.0f, false, 0.0f);
            if (total > 1.0) { fly_ms_sum += dt * 1000.0; ++fly_frames; }
        } else {
            step_window_physics(float(dt), float(total), 0.0f, 0.0f, false, 0.0f);
            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];
            if (g_feet[1] < feet_min) feet_min = g_feet[1];
            if (g_physics.character_grounded()) ++grounded_frames;
        }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) continue;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, float(total), v);
        g_renderer.render(v);
        ++frames;
    }
    const float ground_end = wg.height(g_feet[0], g_feet[2]);
    const bool fell = g_feet[1] < ground_end - 2.0f;
    if (FILE* f = std::fopen("build/tab_test.txt", "w")) {
        if (frames == 0) std::fprintf(f, "VOID RUN: no frames rendered.\n\n");
        std::fprintf(f, "fly 4 s at 30 m/s, press Tab, stand 6 s\n");
        std::fprintf(f, "frames %llu; flying, uncapped: mean %.2f ms over %llu frames\n",
                     frames, fly_frames ? fly_ms_sum / double(fly_frames) : 0.0, fly_frames);
        std::fprintf(f, "dropped from y %.2f over ground %.2f, with %zu terrain bodies in physics\n",
                     drop_y, ground_at_drop, bodies_at_drop);
        std::fprintf(f, "feet at the end %.2f, ground there %.2f, lowest feet %.2f\n",
                     g_feet[1], ground_end, feet_min);
        std::fprintf(f, "frames standing on something: %llu\n", grounded_frames);
        std::fprintf(f, "fell through the world: %s\n", fell ? "YES" : "no");
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return fell ? 1 : 0;
}
