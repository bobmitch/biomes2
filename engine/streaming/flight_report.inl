int run_flight(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const char* cmdline = args.cmdline;
    const bool flight_vsync = args.flight_vsync;
    const bool no_lod_hold = args.no_lod_hold;
    const double flight_seconds = args.flight_seconds;
    // A long straight run with a slow turn, so chunks enter and leave
    // residency the whole way rather than the camera orbiting inside an
    // already-loaded set.
    // Capped is the exit criterion -- does it HOLD the target -- and
    // uncapped is the headroom behind it. They stress different things:
    // at 60 Hz the camera covers a metre a frame and streaming has real
    // work to do, while uncapped it covers a fraction of a millimetre.
    g_renderer.set_vsync(flight_vsync);
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = g_spawn.ground + 10.0f;
    // --flight-from x y z: start somewhere else -- rough ground is where
    // the slot pool ran dry, and the origin is gentle.
    {
        const std::string fc = cmdline ? cmdline : "";
        const size_t ff = fc.find("--flight-from");
        float fx, fy, fz;
        if (ff != std::string::npos &&
            std::sscanf(fc.c_str() + ff + 13, "%f %f %f", &fx, &fy, &fz) == 3) {
            g_camera.x = fx; g_camera.y = fy; g_camera.z = fz;
        }
    }
    g_camera.pitch = -0.22f;
    g_camera.speed = 60.0f;
    const std::string fcl = cmdline ? cmdline : "";
    float flight_speed = 60.0f, flight_yaw = -10.0f;
    {
        const size_t fs = fcl.find("--flight-speed");
        if (fs != std::string::npos) flight_speed = float(std::atof(fcl.c_str() + fs + 14));
        if (flight_speed <= 0.0f) flight_speed = 60.0f;
        const size_t fy = fcl.find("--flight-straight");
        if (fy != std::string::npos) flight_yaw = float(std::atof(fcl.c_str() + fy + 17));
    }
    // --settle: hover until nothing is queued before the clock starts.
    // Without it the flight begins in an empty world and spends its whole
    // length on the initial load -- a 1200-chunk backlog that never
    // drains at 60 m/s -- and every "hole" past LOD 2 is that load, not a
    // LOD transition.
    double settle_s = 0.0;
    size_t settle_left = 0;
    if (fcl.find("--settle") != std::string::npos) {
        LARGE_INTEGER sf, s0, s1;
        QueryPerformanceFrequency(&sf);
        QueryPerformanceCounter(&s0);
        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            QueryPerformanceCounter(&s1);
            settle_s = double(s1.QuadPart - s0.QuadPart) / double(sf.QuadPart);
            if (w < 1.0f || h < 1.0f) { if (settle_s > 30.0) break; continue; }
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, 0.0f, v);
            g_renderer.render(v);
            const engine::FrameStats ss = g_renderer.stats();
            settle_left = ss.pending;
            if ((ss.pending == 0 && g_renderer.streamer().held_count() == 0) ||
                settle_s > 30.0) break;
        }
    }

    LARGE_INTEGER ffreq, fstart, fprev;
    QueryPerformanceFrequency(&ffreq);
    QueryPerformanceCounter(&fstart);
    fprev = fstart;

    // --holes: count, every frame, surface chunks queued with nothing drawn
    // over them -- the LOD pop. Off by default because the count costs a
    // height query per queued chunk, which would be charged to the fps.
    const bool measure_holes = std::string(cmdline ? cmdline : "").find("--holes") != std::string::npos;
    g_renderer.set_measure_holes(measure_holes);
    unsigned long long hole_frames[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    unsigned long long hole_chunks[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    unsigned long long inner_hole_frames = 0, judged_frames = 0;
    size_t worst_inner = 0, peak_held = 0;
    unsigned long long deficit_sum[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    unsigned long long budget_sum = 0, budget_n = 0;
    UINT budget_peak = 0;
    std::vector<double> frame_ms;
    frame_ms.reserve(20000);
    size_t max_pending = 0;
    unsigned long long meshed_total = 0;
    double mesh_ms_sum = 0.0;
    int mesh_ms_n = 0;

    // BIOMES_FRAME_LOG=<path>, as the window loop has it: a line a frame,
    // with every CPU section over 0.05 ms, for placing a hitch.
    FILE* flog = nullptr;
    if (const char* fl = std::getenv("BIOMES_FRAME_LOG")) {
        flog = std::fopen(fl, "w");
        engine::cpu_profile().set_enabled(true);
    }

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - fstart.QuadPart) / double(ffreq.QuadPart);
        const double dt = double(now.QuadPart - fprev.QuadPart) / double(ffreq.QuadPart);
        fprev = now;
        if (flog) {
            engine::cpu_profile().frame_start();
            std::fprintf(flog, "%.3f %.2f |", total, dt * 1000.0);
            for (const engine::CpuProfile::Row& r : engine::cpu_profile().last_frame())
                if (r.ms > 0.05) std::fprintf(flog, " %s=%.2f;", r.name.c_str(), r.ms);
            std::fputc('\n', flog);
        }
        if (total >= flight_seconds) break;

        // Constant forward motion with a gentle yaw.
        // --flight-straight <yaw>: no turn, so it really travels -- at 10 m/s
        // the turn is a circle 40 m across and streams next to nothing.
        g_camera.yaw = flight_yaw < -9.0f ? float(total) * 0.25f : flight_yaw;
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float step = flight_speed * float(dt < 0.1 ? dt : 0.1);
        g_camera.x += fwd[0] * step;
        g_camera.z += fwd[2] * step;

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) continue;

        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, float(total), v);
        g_renderer.render(v);

        const engine::FrameStats st = g_renderer.stats();
        if (st.pending > max_pending) max_pending = st.pending;
        meshed_total += st.meshed_this_frame;
        if (st.mesh_ms > 0.0) { mesh_ms_sum += st.mesh_ms; ++mesh_ms_n; }
        // The first frames include pipeline warm-up and an empty world.
        if (total > 0.5) frame_ms.push_back(dt * 1000.0);
        // After the first two seconds, which are the world loading from
        // nothing and would count every chunk as a hole.
        if (measure_holes && total > 2.0) {
            ++judged_frames;
            const size_t* hb = g_renderer.streamer().holes_by_lod();
            size_t inner = 0;
            for (int L = 0; L < engine::kLodCount; ++L) {
                if (hb[L]) { ++hole_frames[L]; hole_chunks[L] += hb[L]; }
                if (L < engine::kLodCount - 1) inner += hb[L];
            }
            if (inner) ++inner_hole_frames;
            if (inner > worst_inner) worst_inner = inner;
            const size_t* db = g_renderer.streamer().deficit_by_lod();
            for (int L = 0; L < engine::kLodCount; ++L) deficit_sum[L] += db[L];
        }
        if (g_renderer.streamer().held_count() > peak_held)
            peak_held = g_renderer.streamer().held_count();
        {
            const engine::FrameStats bs = g_renderer.stats();
            budget_sum += bs.mesh_budget;
            if (bs.mesh_budget > budget_peak) budget_peak = bs.mesh_budget;
            ++budget_n;
        }
    }

    if (flog) std::fclose(flog);
    const engine::FrameStats st = g_renderer.stats();
    std::sort(frame_ms.begin(), frame_ms.end());
    FILE* f = std::fopen("build/flight.txt", "w");
    if (f && !frame_ms.empty()) {
        double sum = 0.0;
        for (size_t i = 0; i < frame_ms.size(); ++i) sum += frame_ms[i];
        const double mean = sum / double(frame_ms.size());
        const double p50 = frame_ms[frame_ms.size() / 2];
        const double p99 = frame_ms[(frame_ms.size() * 99) / 100];
        const double worst = frame_ms.back();
        std::fprintf(f, "flight over the generated world, %.1f s, vsync %s\n",
                     flight_seconds, flight_vsync ? "ON (60 Hz cap)" : "off");
        std::fprintf(f, "frames %zu\n", frame_ms.size());
        std::fprintf(f, "mean %.2f ms (%.0f fps)\n", mean, 1000.0 / mean);
        std::fprintf(f, "median %.2f ms, 99th %.2f ms, worst %.2f ms\n", p50, p99, worst);
        std::fprintf(f, "chunks meshed over the flight: %llu, %.1f per frame\n",
                     meshed_total, double(meshed_total) / double(frame_ms.size()));
        std::fprintf(f, "mean meshing time per frame: %.3f ms\n",
                     mesh_ms_n ? mesh_ms_sum / mesh_ms_n : 0.0);
        std::fprintf(f, "worst backlog: %zu chunks waiting\n", max_pending);
        std::fprintf(f, "of those resident, holding no slot because they"
                        " meshed to nothing: %zu\n", st.empty_resident);
        std::fprintf(f, "at the end: %zu chunks resident, %u triangles, %zu slots free\n",
                     st.resident, st.indices / 3, st.free_slots);
        std::fprintf(f, "slots overflowed: %u\n", st.overflowed);
        std::fprintf(f, "speed %.0f m/s; settled first: %s\n", flight_speed,
                     fcl.find("--settle") == std::string::npos ? "no"
                     : (settle_left == 0 ? "yes" : "NO, gave up with chunks still queued"));
        if (fcl.find("--settle") != std::string::npos)
            std::fprintf(f, "  settling took %.1f s, %zu still queued\n", settle_s, settle_left);
        std::fprintf(f, "mesh budget per frame: mean %.1f, peak %u (floor %u, ceiling %u, GPU target %.1f ms)\n",
                     budget_n ? double(budget_sum) / double(budget_n) : 0.0, budget_peak,
                     engine::kMeshBudgetPerFrame, engine::kMeshBudgetMax, engine::kMeshTargetMs);
        std::fprintf(f, "frames with work queued and no free slot: %llu\n",
                     g_renderer.streamer().starved_frames());
        std::fprintf(f, "LOD hold: %s; peak chunks held %zu, retired early for want of a"
                        " slot %llu\n",
                     no_lod_hold ? "OFF (old behaviour)" : "on",
                     peak_held, g_renderer.streamer().forced_retires());
        if (measure_holes) {
            std::fprintf(f, "holes (a queued surface chunk with nothing drawn over it), "
                            "%llu frames judged after 2 s:\n", judged_frames);
            std::fprintf(f, "  frames with a hole inside the view (LOD 0-%d): %llu (%.1f%%),"
                            " worst frame %zu chunks\n",
                         engine::kLodCount - 2, inner_hole_frames,
                         judged_frames ? 100.0 * double(inner_hole_frames) / double(judged_frames) : 0.0,
                         worst_inner);
            for (int L = 0; L < engine::kLodCount; ++L) {
                std::fprintf(f, "  LOD %d: %llu frames, %llu chunk-frames%s\n", L,
                             hole_frames[L], hole_chunks[L],
                             L == engine::kLodCount - 1 ? "  (the horizon growing, not a hole in it)" : "");
            }
            // How late the detail is. Latency: frames from a surface chunk
            // first being wanted to it starting to show. Deficit: surface
            // chunks wanted and not yet shown, averaged per frame.
            std::fprintf(f, "detail latency, surface chunks (frames; x16.7 ms at 60 Hz) and mean deficit per frame:\n");
            std::fprintf(f, "  %-5s %6s %7s %6s %6s %9s\n", "LOD", "n", "median", "p90", "max", "deficit");
            for (int L = 0; L < engine::kLodCount; ++L) {
                std::vector<int> lv = g_renderer.streamer().latency_frames(L);
                std::sort(lv.begin(), lv.end());
                const int med = lv.empty() ? 0 : lv[lv.size() / 2];
                const int p90 = lv.empty() ? 0 : lv[(lv.size() * 9) / 10];
                const int mx = lv.empty() ? 0 : lv.back();
                std::fprintf(f, "  %-5d %6zu %7d %6d %6d %9.2f\n", L, lv.size(), med, p90, mx,
                             judged_frames ? double(deficit_sum[L]) / double(judged_frames) : 0.0);
            }
        }
        // An overflow is dropped geometry -- a hole. The peaks say how
        // much a chunk actually wanted, so the slot can be sized from a
        // measurement instead of doubled on a guess.
        std::fprintf(f, "worst chunk wanted %u vertices (cap %u) and %u indices (cap %u)\n",
                     st.peak_slot_vertices, engine::kSlotVertices,
                     st.peak_slot_indices, engine::kSlotIndices);
        std::fprintf(f, "height patches read back: %llu, latency %u frames\n",
                     st.patches_total, st.readback_latency_frames);
        std::fprintf(f, "height residual over %llu samples: max %.4f m at a %.1f m voxel, mean %.4f m\n",
                     st.height_samples_checked, st.height_residual_max,
                     st.height_residual_voxel, st.height_residual_mean);
        std::fprintf(f, "uncapped presentation: %s\n",
                     g_renderer.tearing_available()
                         ? "yes, tearing allowed"
                         : "NO - these times are capped at the refresh rate");
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}
