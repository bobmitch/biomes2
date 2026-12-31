// --crater-test [diameter m] [depth m] (ADR-015 decision 7's spike): Zeus'
// breach is an 80-100 m crater written into the edit overlay, an order of
// magnitude past any player dig (8 m at most). Before a wall is built round
// it, what does one cost? It is written as decision 8's `edit.crater` would
// write it -- ONE dig sphere whose cap is the bowl, radius (R^2 + D^2) / 2D,
// centred D under its own radius above the ground -- at the spawn by
// default (--crater-at x z), with the player standing on the rim, and it
// times every stage the window's own dig goes through: the edit itself, the
// bricks and their GPU pool, the remesh, the navmesh, the sky-access flood,
// the trees that settle into it, and a save and a load. It asserts nothing:
// a spike's job is the numbers. build/crater_test.txt, crater_before.bmp,
// crater_after.bmp.
int run_crater_test(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    std::remove("build/crater_test.txt");
    FILE* f = std::fopen("build/crater_test.txt", "w");
    if (!f) return 1;
    const std::string cl = cmdline ? cmdline : "";
    float diam = 90.0f, depth = 15.0f;
    {
        const size_t at = cl.find("--crater-test");
        if (at != std::string::npos) {
            const char* p = cl.c_str() + at + 13;
            char* e = nullptr;
            const double a = std::strtod(p, &e);
            if (e != p && a > 0.0) {
                diam = float(a);
                const char* p2 = e;
                const double b = std::strtod(p2, &e);
                if (e != p2 && b > 0.0) depth = float(b);
            }
        }
    }
    const engine::SeedGround& wg = g_world.ground();
    float cx = g_spawn.x, cz = g_spawn.z;
    {
        const size_t at = cl.find("--crater-at ");
        if (at != std::string::npos) std::sscanf(cl.c_str() + at + 12, "%f %f", &cx, &cz);
    }
    const float Rc = 0.5f * diam;
    const float r = (Rc * Rc + depth * depth) / (2.0f * depth);
    const float ground = wg.height(cx, cz);
    const float cy = ground - depth + r;
    std::fprintf(f, "crater: %.0f m across, %.1f m deep, at (%.1f, %.1f, %.1f)\n", diam, depth, cx, ground, cz);
    std::fprintf(f, "  written as one dig sphere of radius %.1f m centred %.1f m over the ground "
                    "(%.0f%% of it above the ground)\n\n",
                 r, cy - ground, 100.0 * (1.0 - (depth * depth * (3.0 * r - depth)) / (4.0 * r * r * r)));

    // Stand the player on the rim, looking at the middle, and let the world,
    // physics and the navmesh stream in round them.
    const float rim_d = Rc + 15.0f;
    const float px = cx + rim_d, pz = cz;
    g_walk = true;
    g_renderer.set_vsync(false);
    g_physics.place_character(px, wg.height(px, pz) + 1.0f, pz);
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    auto now_ms = [&]() {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        return double(q.QuadPart) * 1000.0 / double(fq.QuadPart);
    };
    float t = 0.0f;
    // The window's own per-frame order for what this touches: physics, the
    // felled wood, a dig landing from its worker (and the navmesh told), the
    // frame, the navmesh's tiles. Returns true on the frame a dig landed.
    // Where a frame's time goes, for the frames after the strike.
    double part_phys = 0.0, part_fell = 0.0, part_dig = 0.0, part_render = 0.0;
    double worst_phys = 0.0, worst_fell = 0.0, worst_render = 0.0;
    auto frame = [&]() {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        const double q0 = now_ms();
        step_window_physics(1.0f / 60.0f, t, 0.0f, 0.0f, false, 0.0f);
        const double q1 = now_ms();
        felling_frame(g_feet[0], g_feet[2]);
        const double q2 = now_ms();
        const bool landed = g_world.finish_async_dig(false);
        const double q3 = now_ms();
        part_phys += q1 - q0; part_fell += q2 - q1; part_dig += q3 - q2;
        worst_phys = (std::max)(worst_phys, q1 - q0);
        worst_fell = (std::max)(worst_fell, q2 - q1);
        if (landed && g_nav_ok) {
            float lo[3], hi[3];
            g_world.last_dig_box(lo, hi);
            g_nav.invalidate_box(lo, hi);
        }
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        g_camera.yaw = std::atan2(cx - g_camera.x, cz - g_camera.z);
        g_camera.pitch = -0.25f;
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, t, v);
        const double q4 = now_ms();
        g_renderer.render(v);
        const double q5 = now_ms();
        part_render += q5 - q4;
        worst_render = (std::max)(worst_render, q5 - q4);
        if (g_nav_ok) g_nav.update(g_feet[0], g_feet[2], kNavRadius);
        t += 1.0f / 60.0f;
        return landed;
    };
    {
        const double a = now_ms();
        int i = 0;
        for (; i < 20000; ++i) {
            frame();
            if (i >= 120 && g_world.tree_field().settled() && g_world.rock_field().settled() &&
                (!g_nav_ok || g_nav.settled()) && g_renderer.streamer().pending_count() == 0)
                break;
        }
        std::fprintf(f, "settle before: %d frames, %.1f s\n", i, (now_ms() - a) / 1000.0);
    }

    // The overview still: from beside and above the rim.
    auto still = [&](const char* path) {
        engine::Camera c = g_camera;
        c.x = cx + 1.1f * Rc + 25.0f; c.z = cz + 0.6f * Rc;
        c.y = ground + 0.5f * Rc + 20.0f;
        const float dx = cx - c.x, dz = cz - c.z, dy = (ground - 0.5f * depth) - c.y;
        c.yaw = std::atan2(dx, dz);
        c.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        engine::ViewConstants cv = {};
        fill_view(c, g_res_w, g_res_h, t, cv);
        std::string e;
        g_renderer.capture(cv, path, e);
    };
    // Straight down over the middle, for what the rim camera's foreground
    // hides: where the wood went.
    auto still_top = [&](const char* path) {
        engine::Camera c = g_camera;
        c.x = cx; c.z = cz - 1.0f;
        c.y = ground + 1.5f * Rc + 30.0f;
        c.yaw = 0.0f;
        c.pitch = -1.50f;
        engine::ViewConstants cv = {};
        fill_view(c, g_res_w, g_res_h, t, cv);
        std::string e;
        g_renderer.capture(cv, path, e);
    };
    still("build/crater_before.bmp");
    if (cl.find("--crater-stills") != std::string::npos) still_top("build/crater_before_top.bmp");
    for (int i = 0; i < 10; ++i) frame();

    // The trees inside the rim, by id, and where they stood: one whose ground
    // went drops to the new ground (GameWorld::settle_on_ground).
    std::unordered_map<uint32_t, float> tree_y0;
    for (const worldgen::TreeInstance& tr : g_world.tree_field().standing()) {
        const float dx = tr.x - cx, dz = tr.z - cz;
        if (dx * dx + dz * dz < Rc * Rc) tree_y0[tr.id] = tr.y;
    }
    auto trees_dropped = [&](float& deepest) {
        int n = 0;
        deepest = 0.0f;
        for (const worldgen::TreeInstance& tr : g_world.tree_field().standing()) {
            const auto it = tree_y0.find(tr.id);
            if (it == tree_y0.end() || it->second - tr.y < 0.1f) continue;
            ++n;
            deepest = (std::max)(deepest, it->second - tr.y);
        }
        return n;
    };
    // Physics' ground at the middle, straight down from well above.
    auto floor_at_centre = [&]() {
        int prop = 0;
        const float from[3] = {cx, ground + 30.0f, cz}, down[3] = {0.0f, -1.0f, 0.0f};
        const float h = g_physics.probe_ray(from, down, 80.0f, prop);
        return h < 0.0f ? -1.0e9f : ground + 30.0f - h;
    };
    const engine::FrameStats s0 = g_renderer.stats();
    const size_t vox0 = g_world.edits().edited_voxels();
    const size_t bricks0 = g_world.edits().brick_count();
    const engine::nav::NavWorld::Stats n0 = g_nav.stats();
    const engine::SkyAccess& sa = g_renderer.near_field().sky_access();
    const unsigned long long sa_s0 = sa.searches(), sa_c0 = sa.cells_searched(), sa_r0 = sa.cells_reset();
    const double sa_ms0 = sa.ms();
    const int trees0 = int(tree_y0.size());
    const float floor0 = floor_at_centre();
    std::fprintf(f, "before: %zu bricks, %zu edited voxels; %d trees standing inside the rim; "
                    "physics' ground at the middle %.2f; nav %zu tiles built\n\n",
                 bricks0, vox0, trees0, floor0, n0.built);

    // THE STRIKE, all on one frame, as the game will make it: Zeus' bolt
    // (Renderer::summon_strike, three times a natural stroke), the BLAST --
    // every tree inside the rim torn out whole and thrown up and out, every
    // one out to 1.6 x the rim knocked over outward (TreeFelling::blast) --
    // and the crater, worked out on a worker (GameWorld::dig_async) and
    // written on the main thread the frame it is ready, under the flash.
    // --crater-sync digs on the main thread instead, the A/B.
    const bool sync = cl.find("--crater-sync") != std::string::npos;
    // --crater-no-bolt and --crater-no-blast: the A/Bs for what the flash and
    // the wood cost the frames after the strike.
    const Breach br = breach_strike(cx, cz, diam, depth, sync, cl.find("--crater-no-bolt") == std::string::npos,
                                    cl.find("--crater-no-blast") == std::string::npos);
    const engine::TreeFelling::BlastResult blast = br.blast;
    const bool dug = br.started;
    const double e0 = 0.0, e1 = br.blast_ms, e2 = br.blast_ms + br.dig_ms;
    part_phys = part_fell = part_dig = part_render = 0.0;
    worst_phys = worst_fell = worst_render = 0.0;
    std::fprintf(f, "the strike: a bolt summoned, %d trees torn out and %d knocked over in %.1f ms; "
                    "the dig %s in %.1f ms on the main thread\n",
                 blast.uprooted, blast.knocked, e1 - e0, sync ? "written" : "handed to a worker", e2 - e1);

    // Frames until it lands (at once, if sync), every one timed: the hitch
    // the player would see is the worst of these.
    std::vector<double> ms;
    int landed_at = sync ? 0 : -1;
    bool shot_strike = false, shot_blast = false;
    const bool stills_mid = cl.find("--crater-stills") != std::string::npos;
    // The throw, measured on the wood itself: how high the highest piece got
    // over the ground it left, and how far from the middle any came down.
    float throw_up = 0.0f, throw_out = 0.0f;
    auto watch_wood = [&]() {
        std::vector<engine::TreeFelling::Shape> sh;
        g_felling.shapes(sh);
        for (const engine::TreeFelling::Shape& w : sh) {
            if (!w.capsule) continue;
            // The LOW end: a tree's capsule top is twenty metres up standing.
            throw_up = (std::max)(throw_up, (std::min)(w.a[1], w.b[1]) - ground);
            const float mx = 0.5f * (w.a[0] + w.b[0]) - cx, mz = 0.5f * (w.a[2] + w.b[2]) - cz;
            throw_out = (std::max)(throw_out, std::sqrt(mx * mx + mz * mz));
        }
    };
    watch_wood();
    const float out_before = throw_out;
    throw_up = 0.0f;
    for (int k = 0; k < 1200 && (landed_at < 0 || k < 45); ++k) {
        const double a = now_ms();
        const bool landed = frame();
        ms.push_back(now_ms() - a);
        watch_wood();
        if (landed && landed_at < 0) landed_at = k + 1;
        // Two stills from the rim camera as it happens: the bolt, and the
        // wood in the air three quarters of a second later.
        // Only with --crater-stills: a capture renders dozens of frames of
        // its own, which disturbs every frame time after it.
        if (stills_mid && !shot_strike && k == 1) { still("build/crater_strike.bmp"); shot_strike = true; }
        if (stills_mid && !shot_blast && k == 44) {
            still("build/crater_blast.bmp");
            still_top("build/crater_blast_top.bmp");
            shot_blast = true;
        }
    }
    if (!sync)
        std::fprintf(f, "  the plan took %.0f ms on its worker and landed %d frames after the strike (%.2f s; "
                        "the flash lasts 1.2 s); writing it took %.1f ms on the main thread\n",
                     g_world.async_dig_ms(), landed_at, double(landed_at) / 60.0, g_world.async_apply_ms());
    {
        double worst = 0.0, sum0 = 0.0;
        int at = 0;
        for (size_t k = 0; k < ms.size(); ++k) {
            sum0 += ms[k];
            if (ms[k] > worst) { worst = ms[k]; at = int(k) + 1; }
        }
        const double n = double(ms.size());
        std::fprintf(f, "  the %zu frames from the strike: mean %.1f ms, worst %.1f ms (frame %d)\n", ms.size(),
                     sum0 / n, worst, at);
        std::fprintf(f, "    each:");
        for (size_t k = 0; k < ms.size(); ++k) std::fprintf(f, " %.0f", ms[k]);
        std::fprintf(f, "\n");
        std::fprintf(f, "    of a frame on average: physics %.1f ms, felling %.1f, the dig landing %.1f, the render "
                        "%.1f; worst physics %.1f, felling %.1f, render %.1f\n",
                     part_phys / n, part_fell / n, part_dig / n, part_render / n, worst_phys, worst_fell, worst_render);
    }
    float box_lo[3], box_hi[3];
    g_world.last_dig_box(box_lo, box_hi);
    const engine::FrameStats s1 = g_renderer.stats();
    const size_t vox1 = g_world.edits().edited_voxels();
    const size_t bricks1 = g_world.edits().brick_count();

    // Bricks that hold nothing a player could ever see: every edited voxel
    // in them was air before the edit (wholly above the generated ground,
    // with layer 6's overhang reach as margin). A sphere writes its whole
    // inside, sky included, which is the obvious place a crater wastes.
    size_t sky_bricks = 0;
    for (const auto& kv : g_world.edits().all()) {
        const float bx = float(kv.first.x) * 8.0f, by = float(kv.first.y) * 8.0f, bz = float(kv.first.z) * 8.0f;
        float top = -1.0e9f;
        for (int k = 0; k < 9; ++k) {
            const float x = bx + float(k % 3) * 4.0f, z = bz + float(k / 3) * 4.0f;
            top = (std::max)(top, wg.height(x, z));
        }
        if (by > top + 6.0f) ++sky_bricks;
    }
    std::fprintf(f, "the crater: %s\n", dug && landed_at >= 0 ? "written" : "NOTHING WRITTEN");
    std::fprintf(f, "  %zu edited voxels (+%zu), %zu bricks (+%zu, %.1f MB on the CPU); "
                    "%zu of them wholly in the open sky (%.0f%%)\n",
                 vox1, vox1 - vox0, bricks1, bricks1 - bricks0, double(bricks1) * sizeof(engine::Brick) / 1048576.0,
                 sky_bricks, bricks1 ? 100.0 * double(sky_bricks) / double(bricks1) : 0.0);
    std::fprintf(f, "  %zu terrain chunks thrown away; the GPU brick pool holds %u; the box told it changed "
                    "%.0f x %.0f x %.0f m\n\n",
                 s1.chunks_invalidated, engine::kMaxBricks, box_hi[0] - box_lo[0], box_hi[1] - box_lo[1],
                 box_hi[2] - box_lo[2]);

    // Until everything has caught up: the remesh swapped in, nothing queued,
    // the navmesh rebuilt, the trees settled into the bowl.
    int swapped_at = -1, meshed_at = -1, nav_at = -1, sky_at = -1;
    size_t peak_resident = 0;
    unsigned long long peak_frame_misses = 0, prev_misses = s1.brick_misses;
    int frames_missing = 0;
    const double l0 = now_ms();
    double nav_ms = 0.0;
    int i = 0;
    for (; i < 6000; ++i) {
        const double a = now_ms();
        frame();
        ms.push_back(now_ms() - a);
        if (i < 600) watch_wood();
        const engine::FrameStats s = g_renderer.stats();
        peak_resident = (std::max)(peak_resident, s.bricks_resident);
        if (s.brick_misses > prev_misses) {
            ++frames_missing;
            peak_frame_misses = (std::max)(peak_frame_misses, s.brick_misses - prev_misses);
        }
        prev_misses = s.brick_misses;
        if (swapped_at < 0 && g_renderer.streamer().edit_swaps_pending() == 0) swapped_at = i + 1;
        if (meshed_at < 0 && swapped_at >= 0 && g_renderer.streamer().pending_count() == 0) meshed_at = i + 1;
        if (nav_at < 0 && (!g_nav_ok || g_nav.settled())) { nav_at = i + 1; nav_ms = now_ms() - l0; }
        if (sky_at < 0 && sa.queued() == 0 && i > 2) sky_at = i + 1;
        if (i >= 240 && swapped_at >= 0 && meshed_at >= 0 && nav_at >= 0 && sky_at >= 0 &&
            g_world.tree_field().settled())
            break;
    }
    std::vector<double> sorted = ms;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0.0;
    for (double x : ms) sum += x;
    const engine::FrameStats s2 = g_renderer.stats();
    const engine::nav::NavWorld::Stats n1 = g_nav.stats();
    std::fprintf(f, "after it, %d frames more (uncapped, a simulated 1/60 s each; the times from the strike on):\n", i + 1);
    std::fprintf(f, "  frame: mean %.2f ms, 99th %.2f ms, worst %.2f ms, first %.2f ms\n", sum / double(ms.size()),
                 sorted[(sorted.size() * 99) / 100], sorted.back(), ms.empty() ? 0.0 : ms[0]);
    std::fprintf(f, "  remesh: every dug chunk swapped in after %d frames, the queue empty after %d\n", swapped_at,
                 meshed_at);
    std::fprintf(f, "  GPU bricks: peak %zu of %u leased; %llu evictions, %llu deferred uploads; "
                    "%d frames could not page a brick in (worst %llu in one frame)\n",
                 peak_resident, engine::kMaxBricks, s2.brick_evictions - s0.brick_evictions,
                 s2.brick_upload_deferrals - s0.brick_upload_deferrals, frames_missing, peak_frame_misses);
    std::fprintf(f, "  navmesh: settled after %d frames, %.0f ms; %zu tiles rebuilt, %.0f ms of worker time "
                    "(worst tile %.0f ms)\n",
                 nav_at, nav_ms, n1.built - n0.built, n1.ms_total - n0.ms_total, n1.ms_max);
    std::fprintf(f, "  sky access: %llu searches, %llu cells searched, %llu forgotten, %.0f ms on its thread; "
                    "its queue empty after %d frames\n",
                 sa.searches() - sa_s0, sa.cells_searched() - sa_c0, sa.cells_reset() - sa_r0, sa.ms() - sa_ms0,
                 sky_at);
    {
        const float fl = floor_at_centre();
        const float want = g_world.ground_below(cx, cz, ground + 5.0f);
        std::fprintf(f, "  physics: the ground at the middle %.2f (the edited field says %.2f, the bowl's design %.2f); "
                        "%zu bodies (a bowl is still 2.5D: heightfields, not meshes)\n",
                     fl, want, ground - depth, g_physics.body_count());
        float deepest = 0.0f;
        const int dropped = trees_dropped(deepest);
        int still_in = 0;
        for (const worldgen::TreeInstance& tr : g_world.tree_field().standing()) {
            const float dx = tr.x - cx, dz = tr.z - cz;
            if (dx * dx + dz * dz < Rc * Rc) ++still_in;
        }
        std::vector<engine::TreeFelling::Shape> sh;
        g_felling.shapes(sh);
        std::fprintf(f, "  trees: %d of the %d inside the rim still stand (%d dropped to the new ground, the deepest "
                        "%.1f m); %zu pieces of felled wood in the world\n",
                     still_in, trees0, dropped, deepest, sh.size());
        std::fprintf(f, "  the throw: the highest any piece's LOW end got, %.1f m over the ground; the furthest %.0f m from the "
                        "middle (%.0f before the strike, the rim at %.0f)\n\n",
                     throw_up, throw_out, out_before, Rc);
    }
    still("build/crater_after.bmp");
    if (stills_mid) still_top("build/crater_after_top.bmp");

    // A save and a load: the size on disk, and what the round trip costs.
    {
        std::string err;
        const double a = now_ms();
        const bool sv = g_world.save_edits("build/crater_edits.bin", err);
        const double b = now_ms();
        long long bytes = -1;
        if (FILE* bf = std::fopen("build/crater_edits.bin", "rb")) {
            std::fseek(bf, 0, SEEK_END);
            bytes = std::ftell(bf);
            std::fclose(bf);
        }
        bool mismatch = false;
        const double c = now_ms();
        const bool ld = sv && g_world.load_edits("build/crater_edits.bin", err, mismatch);
        const double d = now_ms();
        std::fprintf(f, "save: %s, %.2f MB in %.0f ms; load %s in %.0f ms%s%s\n", sv ? "written" : "FAILED",
                     double(bytes) / 1048576.0, b - a, ld ? "read back" : "FAILED", d - c, err.empty() ? "" : ": ",
                     err.c_str());
        const double r0 = now_ms();
        int k = 0;
        for (; k < 6000; ++k) {
            frame();
            if (k > 10 && g_renderer.streamer().pending_count() == 0 && g_renderer.streamer().edit_swaps_pending() == 0)
                break;
        }
        std::fprintf(f, "  after the load (it invalidates everything): resident again after %d frames, %.1f s\n", k,
                     (now_ms() - r0) / 1000.0);
    }
    std::fclose(f);
    return 0;
}
