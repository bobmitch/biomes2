// The three holes both runs use: a corner and 11 m along each axis from it. The
// corner is the nearest to the start whose holes are all DRY to the bottom and on
// gentle ground, so it is the seed's alone and the two processes agree without
// passing anything but the measurement. It was (0, 0), which later worlds put
// under the sea: the player floated there, and where they were on the swell when
// a run ended was read as what the save had lost.
const float kHoleX[3] = {0.0f, 11.0f, 0.0f};
const float kHoleZ[3] = {0.0f, 0.0f, 11.0f};
const float kHoleDeep = 5.5f;                 // a hole's floor under the feet
bool dig_save_site(float& ox, float& oz) {
    const engine::SeedGround& wg = g_world.ground();
    for (int ring = 0; ring <= 40; ++ring)
        for (int k = -ring; k <= ring; ++k)
            for (int side = 0; side < 4; ++side) {
                const float a = 8.0f * float(k), b = 8.0f * float(ring);
                const float x = g_spawn.x + (side == 0 ? a : side == 1 ? a : side == 2 ? b : -b);
                const float z = g_spawn.z + (side == 0 ? b : side == 1 ? -b : a);
                float lo = 1e9f, hi = -1e9f;
                for (int i = -1; i <= 4; ++i)
                    for (int j = -1; j <= 4; ++j) {
                        const float h = wg.height(x + 4.0f * float(i), z + 4.0f * float(j));
                        lo = (std::min)(lo, h);
                        hi = (std::max)(hi, h);
                    }
                if (lo < kHoleDeep + 1.5f || hi - lo > 4.0f) continue;
                ox = x;
                oz = z;
                return true;
            }
    return false;
}

int run_dig_save(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const bool mode_dig_verify = args.dig_verify;
    const bool mode_dig_save = args.dig_save;
    g_renderer.set_vsync(true);
    g_walk = true;
    float ox = 0.0f, oz = 0.0f;
    const bool dry_site = dig_save_site(ox, oz);
    g_physics.place_character(ox, Spawn::above(ox, oz), oz);
    g_physics.character_position(g_feet);

    bool  mismatch = false;
    std::string err;
    if (mode_dig_verify) {
        if (!g_world.load_edits("build/edits.bin", err, mismatch)) {
            MessageBoxA(nullptr, err.c_str(), "Load failed", MB_OK | MB_ICONERROR);
            return 1;
        }
    }

    LARGE_INTEGER sfreq, sstart, sprev;
    QueryPerformanceFrequency(&sfreq);
    QueryPerformanceCounter(&sstart);
    sprev = sstart;

    bool dug = false, saved = false;
    double settled = 0.0;
    const double run_for = 14.0;

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - sstart.QuadPart) / double(sfreq.QuadPart);
        const double dt = double(now.QuadPart - sprev.QuadPart) / double(sfreq.QuadPart);
        sprev = now;
        if (total >= run_for) break;

        sync_physics_terrain();

        if (mode_dig_save && !dug && total >= 4.0) {
            dug = true;
            for (int h = 0; h < 3; ++h) {
                g_world.dig(ox + kHoleX[h], g_feet[1] - 2.0f, oz + kHoleZ[h], 3.5f, -4.0f, 1);
            }
        }
        if (mode_dig_save && dug && !saved && total >= 9.0) {
            saved = true;
            if (!g_world.save_edits("build/edits.bin", err)) {
                MessageBoxA(nullptr, err.c_str(), "Save failed", MB_OK | MB_ICONERROR);
                return 1;
            }
        }

        sync_sea(float(total));
        g_physics.update(float(dt), 0.0f, 0.0f, false);
        g_physics.character_position(g_feet);
        if (total > 12.0) settled = g_feet[1];

        g_camera.x = g_feet[0];
        g_camera.y = g_feet[1] + kEyeAboveFeet;
        g_camera.z = g_feet[2];

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h2 = float(cr.bottom - cr.top);
        if (w < 1.0f || h2 < 1.0f) continue;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h2, float(total), v);
        g_renderer.render(v);
    }

    const engine::FrameStats st = g_renderer.stats();
    // At rest means ON something: afloat, or falling, the height says when it was read.
    const bool at_rest = dry_site && g_physics.medium() == engine::Medium::Dry && g_physics.character_supported();
    if (mode_dig_save) {
        if (FILE* f = std::fopen("build/dig_save.txt", "w")) {
            std::fprintf(f, "%.6f\n", settled);
            std::fprintf(f, "dry, and standing on something, at (%.1f, %.1f), the ground there made at %.3f m: %s\n", ox, oz,
                         g_world.ground().height(ox, oz), at_rest ? "yes" : "NO");
            std::fprintf(f, "three holes dug, saved to build/edits.bin\n");
            std::fprintf(f, "overlay: %zu bricks, %zu edited voxels\n",
                         st.edit_bricks, g_world.edits().edited_voxels());
            std::fclose(f);
        }
    } else {
        double expected = 0.0;
        if (FILE* f = std::fopen("build/dig_save.txt", "r")) {
            if (std::fscanf(f, "%lf", &expected) != 1) expected = 0.0;
            std::fclose(f);
        }
        if (FILE* f = std::fopen("build/dig_verify.txt", "w")) {
            std::fprintf(f, "a SEPARATE process: loaded build/edits.bin and measured\n\n");
            std::fprintf(f, "the save run came to rest at %.3f m\n", expected);
            std::fprintf(f, "this run came to rest at      %.3f m\n", settled);
            std::fprintf(f, "dry, and standing on something, at (%.1f, %.1f), the ground there made at %.3f m: %s\n", ox, oz,
                         g_world.ground().height(ox, oz), at_rest ? "yes" : "NO");
            std::fprintf(f, "difference: %.4f m -- the edits %s\n",
                         settled - expected,
                         (settled - expected < 0.05 && settled - expected > -0.05)
                             ? "SURVIVED the restart"
                             : "did NOT survive the restart");
            std::fprintf(f, "\noverlay after loading: %zu bricks, %zu edited voxels\n",
                         st.edit_bricks, g_world.edits().edited_voxels());
            std::fprintf(f, "field id matched the save: %s\n", mismatch ? "NO" : "yes");
            std::fclose(f);
        }
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_dig_stress(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    // More bricks than the pool holds, then fly past them all.
    //
    // Spread in three dimensions at 9 m, which is just over a brick's 8 m,
    // so each hole lands in its own. A line of holes 3 m apart shares
    // bricks between neighbours and produced 364 of them from 240 holes --
    // nowhere near enough to make the pager evict anything.
    g_renderer.set_vsync(false);
    int kHoles = 0;
    for (int iy = 0; iy < 6; ++iy) {
        for (int iz = 0; iz < 13; ++iz) {
            for (int ix = 0; ix < 13; ++ix) {
                const float x = float(ix) * 9.0f - 54.0f;
                const float y = float(iy) * 9.0f - 10.0f;
                const float z = float(iz) * 9.0f - 54.0f;
                g_world.dig(x, y, z, 3.0f, -4.0f, 1);
                ++kHoles;
            }
        }
    }

    LARGE_INTEGER tf, t0, tp;
    QueryPerformanceFrequency(&tf);
    QueryPerformanceCounter(&t0);
    tp = t0;
    g_camera.x = -140.0f; g_camera.y = 25.0f; g_camera.z = 0.0f;
    g_camera.yaw = 1.5708f; g_camera.pitch = -0.3f;

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - t0.QuadPart) / double(tf.QuadPart);
        const double dt = double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart);
        tp = now;
        if (total >= 16.0) break;
        // Orbit the dug region so chunks all round it are meshed and every
        // brick is asked for at some point.
        const float a = float(total) * 0.6f;
        g_camera.x = std::cos(a) * 95.0f;
        g_camera.z = std::sin(a) * 95.0f;
        g_camera.yaw = a + 3.14159f;

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h2 = float(cr.bottom - cr.top);
        if (w < 1.0f || h2 < 1.0f) continue;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h2, float(total), v);
        g_renderer.render(v);
        (void)dt;
    }

    const engine::FrameStats st = g_renderer.stats();
    if (FILE* f = std::fopen("build/dig_stress.txt", "w")) {
        std::fprintf(f, "%d holes on a 9 m lattice, then orbited\n\n", kHoles);
        std::fprintf(f, "overlay: %zu bricks, %zu edited voxels, %.1f MB\n",
                     st.edit_bricks, g_world.edits().edited_voxels(),
                     double(st.edit_bytes) / (1024.0 * 1024.0));
        std::fprintf(f, "GPU pool: %zu of %u slots leased\n",
                     st.bricks_resident, engine::kMaxBricks);
        std::fprintf(f, "evictions: %llu\n", st.brick_evictions);
        std::fprintf(f, "bricks a frame could not page in at all: %llu\n",
                     st.brick_misses);
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_dig(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const double dig_seconds = args.dig_seconds;
    g_renderer.set_vsync(true);
    g_walk = true;
    g_physics.place_character(0.0f, Spawn::above(0.0f, 0.0f), 0.0f);
    g_physics.character_position(g_feet);
    g_camera.yaw = 0.6f;
    g_camera.pitch = -0.35f;

    LARGE_INTEGER dfreq, dstart, dprev;
    QueryPerformanceFrequency(&dfreq);
    QueryPerformanceCounter(&dstart);
    dprev = dstart;

    double ground_before = 0.0, ground_after = 0.0, ground_returned = 0.0;
    unsigned long long frames = 0, dig_frame = 0, fall_frame = 0;
    bool dug = false, sent_away = false, brought_back = false, fell = false;
    bool unsupported = false;
    unsigned long long unsupported_frame = 0;
    float dig_at[3] = {0.0f, 0.0f, 0.0f};

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - dstart.QuadPart) / double(dfreq.QuadPart);
        const double dt = double(now.QuadPart - dprev.QuadPart) / double(dfreq.QuadPart);
        dprev = now;
        if (total >= dig_seconds) break;
        ++frames;

        sync_physics_terrain();

        if (!dug && total >= 4.0) {
            dug = true;
            dig_frame = frames;
            ground_before = g_feet[1];
            dig_at[0] = g_feet[0];
            dig_at[1] = g_feet[1] - 2.0f;
            dig_at[2] = g_feet[2];
            // Absolute density, strongly negative: this is air now,
            // whatever the field says here.
            g_world.dig(dig_at[0], dig_at[1], dig_at[2], 3.5f, -4.0f, 1);
        }
        // Two different things, and the first test conflated them. The
        // moment the ground stops supporting the character is when physics
        // has followed the edit. Falling a whole metre from rest under
        // gravity of 22 takes another 18 frames all by itself, which is
        // not latency, it is gravity.
        if (dug && !unsupported && total > 4.0 && !g_physics.character_grounded()) {
            unsupported = true;
            unsupported_frame = frames;
        }
        if (dug && !fell && total > 4.0 && g_feet[1] < ground_before - 1.0) {
            fell = true;
            fall_frame = frames;
        }
        if (dug && !sent_away && total >= 9.0) {
            sent_away = true;
            ground_after = g_feet[1];
            // Far enough that every chunk around the hole retires.
            g_physics.place_character(400.0f, Spawn::above(400.0f, 400.0f),
                                      400.0f);
        }
        if (sent_away && !brought_back && total >= 14.0) {
            brought_back = true;
            g_physics.place_character(dig_at[0], ground_before + 12.0f, dig_at[2]);
        }

        sync_sea(float(total));
        g_physics.update(float(dt), 0.0f, 0.0f, false);
        g_physics.character_position(g_feet);
        if (brought_back) ground_returned = g_feet[1];

        g_camera.x = g_feet[0];
        g_camera.y = g_feet[1] + kEyeAboveFeet;
        g_camera.z = g_feet[2];

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) continue;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, float(total), v);
        g_renderer.render(v);
    }

    const engine::FrameStats st = g_renderer.stats();
    if (FILE* f = std::fopen("build/dig.txt", "w")) {
        std::fprintf(f, "dig a hole, %.0f s\n\n", dig_seconds);
        std::fprintf(f, "ground under the character before digging: %.2f m\n",
                     ground_before);
        std::fprintf(f, "dug a sphere of radius 3.5 m centred 2 m below it\n");
        if (unsupported) {
            std::fprintf(f, "physics stopped supporting it %llu frames after the edit\n",
                         unsupported_frame - dig_frame);
        } else {
            std::fprintf(f, "physics NEVER stopped supporting it\n");
        }
        if (fell) {
            std::fprintf(f, "it had fallen a metre %llu frames after the edit\n",
                         fall_frame - dig_frame);
            std::fprintf(f, "  of which %llu are gravity, not latency\n",
                         fall_frame - (unsupported ? unsupported_frame : dig_frame));
        } else {
            std::fprintf(f, "the character NEVER fell -- physics did not follow\n");
        }
        std::fprintf(f, "where it came to rest: %.2f m (%.2f m lower)\n",
                     ground_after, ground_before - ground_after);
        std::fprintf(f, "\nsent 400 m away so every chunk around the hole retired,\n");
        std::fprintf(f, "then brought back and dropped in again:\n");
        std::fprintf(f, "  it came to rest at %.2f m\n", ground_returned);
        std::fprintf(f, "  the hole %s\n",
                     ground_returned < ground_before - 1.0
                         ? "SURVIVED the chunk being rebuilt"
                         : "was LOST when the chunk was rebuilt");
        std::fprintf(f, "\noverlay: %zu bricks, %zu bytes (%.1f KB)\n",
                     st.edit_bricks, st.edit_bytes, double(st.edit_bytes) / 1024.0);
        std::fprintf(f, "chunks thrown away by the edit: %zu\n",
                     st.chunks_invalidated);
        std::fprintf(f, "physics bodies: %zu\n", g_physics.body_count());
        std::fclose(f);
    }

    // Captured in MESH mode, not the raymarch. The raymarch evaluates the
    // analytic field, which has no hole in it -- the edit exists only in
    // the overlay and therefore only in the meshed geometry.
    {
        engine::Camera c;
        // Straight down from well above. An oblique camera near a
        // hole keeps ending up inside the hillside beside it.
        // 45 degrees from 30 m: steep enough to see into the pit, far
        // enough that a 7 m hole is a fifth of the frame.
        c.x = dig_at[0] + 21.0f;
        c.y = dig_at[1] + 21.0f;
        c.z = dig_at[2];
        c.yaw = -1.5708f;
        c.pitch = -0.785f;
        engine::ViewConstants cv = {};
        fill_view(c, g_res_w, g_res_h, 0.0f, cv);
        g_renderer.set_mode(engine::Mode::Mesh);
        std::string e3;
        g_renderer.capture(cv, "build/b6_dig.bmp", e3);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

int run_dig_settle(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    // --dig-settle: a tree, then a boulder, dug out from under. Picks a fellable tree near
    // spawn, carves a 3 m sphere a metre under its base, then with the
    // clock running:
    //   1. watches it drop -- straight down, under gravity, to the new
    //      ground under its trunk (GameWorld::ground_below), upright;
    //   2. probes its trunk collider half a metre over the NEW base,
    //      where the old capsule (built at the old base) would be absent;
    //   3. stands beside it at the bottom of the hole and chops it down.
    // A still of it in the hole first: build/dig_tree.bmp. Then a boulder
    // near spawn: a hole under its whole footprint, the drop, and a ray
    // down its axis that must hit its collider at its NEW top
    // (build/dig_rock.bmp).
    const engine::SeedGround& wg = g_world.ground();
    g_walk = true;
    std::remove("build/dig_settle.txt");
    const float dt = 1.0f / 60.0f;
    auto frame = [&](float tt) -> bool {
        sync_physics_terrain();
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, tt, v);
        g_renderer.render(v);
        return true;
    };
    auto standing_y = [&](uint32_t id, float& y) -> bool {
        const std::vector<worldgen::TreeInstance>& st = g_world.tree_field().standing();
        for (size_t i = 0; i < st.size(); ++i) if (st[i].id == id) { y = st[i].y; return true; }
        return false;
    };
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.0f;
    for (int i = 0; i < 600 && !g_world.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
    for (int i = 0; i < 5; ++i) frame(0.0f);

    FILE* f = std::fopen("build/dig_settle.txt", "w");
    if (!f) return 1;
    const std::vector<worldgen::TreeInstance> st = g_world.tree_field().standing();
    const worldgen::TreeInstance* pick = nullptr;
    float best = 1e30f;
    for (size_t i = 0; i < st.size(); ++i) {
        float b[3], ht, tr;
        int hits;
        if (!g_felling.tree_info(st[i].id, b, ht, tr, hits) || tr < 0.12f || ht < 8.0f) continue;
        const float dx = st[i].x - g_spawn.x, dz = st[i].z - g_spawn.z;
        if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; pick = &st[i]; }
    }
    if (!pick) {
        std::fprintf(f, "VOID RUN: no fellable tree near spawn (%zu standing)\n", st.size());
        std::fclose(f);
        return 1;
    }
    const worldgen::TreeInstance tree = *pick;
    float b0[3], height, trunk_r;
    int need = 0;
    g_felling.tree_info(tree.id, b0, height, trunk_r, need);
    std::fprintf(f, "tree %08x, %.1f m tall, trunk radius %.2f m, base (%.2f, %.2f, %.2f)\n",
                 tree.id, height, trunk_r, tree.x, tree.y, tree.z);

    const float y0 = tree.y;
    g_world.dig(tree.x, y0 - 1.0f, tree.z, 3.0f, -4.0f, 1);
    // How long the hole takes to reach the screen: frames until every
    // chunk the dig threw away has its remesh drawn (Streamer's edit
    // swap: no cross-fade; it was the remesh plus 16 faded frames).
    int swap_frames = -1;
    {
        const size_t dug = g_renderer.stats().chunks_invalidated;
        for (int i = 1; i <= 60; ++i) {
            frame(0.0f);
            if (g_renderer.streamer().edit_swaps_pending() == 0) { swap_frames = i; break; }
        }
        std::fprintf(f, "remesh: %zu chunks thrown away, all redrawn after %d frame(s), "
                        "swapped without a fade\n", dug, swap_frames);
    }
    const float expect = g_world.ground_below(tree.x, tree.z, y0);
    std::fprintf(f, "dug a 3 m sphere 1 m under the base; ground under the trunk now %.2f (%.2f m down)\n",
                 expect, y0 - expect);

    // 1. The drop.
    float t = 0.0f, y_prev = y0, y = y0, max_step = 0.0f, landed_at = -1.0f;
    bool rose = false;
    unsigned long long frames = 0;
    while (t < 4.0f) {
        t += dt;
        felling_frame(tree.x + 6.0f, tree.z);
        frame(t);
        ++frames;
        if (!standing_y(tree.id, y)) break;
        if (y > y_prev + 1e-4f) rose = true;
        if (y_prev - y > max_step) max_step = y_prev - y;
        if (landed_at < 0.0f && std::fabs(y - expect) < 0.01f) landed_at = t;
        y_prev = y;
    }
    const float fall = y0 - expect;
    std::fprintf(f, "drop: %.2f m in %.2f s over %llu frames (free fall from rest: %.2f s); "
                    "now at %.3f, %.3f off the ground; largest step %.2f m; moved up: %s\n",
                 y0 - y, landed_at, frames, std::sqrt(2.0f * fall / 9.81f), y, y - expect, max_step,
                 rose ? "YES" : "no");

    // The still, from the rim, looking down at the base.
    {
        engine::Camera c = g_camera;
        c.x = tree.x + 7.0f; c.z = tree.z - 7.0f;
        c.y = wg.height(c.x, c.z) + 5.0f;
        const float dx = tree.x - c.x, dz = tree.z - c.z, dy = (y + 1.5f) - c.y;
        c.yaw = std::atan2(dx, dz);
        c.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        engine::ViewConstants cv = {};
        fill_view(c, g_res_w, g_res_h, t, cv);
        std::string e3;
        g_renderer.capture(cv, "build/dig_tree.bmp", e3);
    }

    // 2. The trunk collider at the new base.
    for (int i = 0; i < 3; ++i) { felling_frame(tree.x + 1.0f, tree.z); frame(t); }
    int prop = 0;
    const float from[3] = {tree.x + 1.5f, y + 0.5f, tree.z};
    const float dir[3] = {-1.0f, 0.0f, 0.0f};
    const float hit = g_physics.probe_ray(from, dir, 3.0f, prop);
    std::fprintf(f, "collider: a ray 0.5 m over the new base hits %s at %.2f m (bark at %.2f)\n",
                 hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "terrain"), hit, 1.5f - trunk_r);

    // 3. Chop it from the bottom of the hole.
    const float eye[3] = {tree.x + trunk_r + 1.0f, y + kEyeAboveFeet, tree.z};
    int swings = 0, r = 0;
    while (swings < 40 && r != engine::TreeFelling::kChopFelled) {
        r = g_felling.chop(eye, dir, t, g_felling.tuning().chop_damage);
        ++swings;
        t += 0.2f;
        frame(t);
        if (r == engine::TreeFelling::kChopNothing) break;
    }
    float lp[3] = {0, 0, 0}, lr[4];
    bool active = false;
    const bool have_log = g_felling.log_pose(tree.id, lp, lr, active);
    std::fprintf(f, "chop: %s after %d swings (needs %d); log starts at y %.2f (new base %.2f)\n",
                 r == engine::TreeFelling::kChopFelled ? "FELLED"
                     : (r == engine::TreeFelling::kChopNothing ? "NOTHING IN REACH" : "still standing"),
                 swings, need, have_log ? lp[1] : 0.0f, y);

    const bool tree_pass = landed_at >= 0.0f && landed_at < 3.0f && !rose && std::fabs(y - expect) < 0.02f &&
                           fall > 1.0f && hit >= 0.0f && prop && r == engine::TreeFelling::kChopFelled;
    std::fprintf(f, "tree: %s\n\n", tree_pass ? "pass" : "FAIL");

    // A boulder: the nearest to spawn over 1.5 m across, clear of the tree.
    bool rock_pass = false;
    {
        for (int i = 0; i < 600 && !g_world.rock_field().settled(); ++i) { frame(t); Sleep(5); }
        const worldgen::RockInstance* bp = nullptr;
        float bd = 1e30f;
        for (const worldgen::RockInstance& rk : g_world.rock_field().rocks()) {
            if (!g_renderer.rocks().kind_is_boulder(rk.kind) || rk.size < 1.5f) continue;
            const float tx = rk.x - tree.x, tz = rk.z - tree.z;
            if (tx * tx + tz * tz < 15.0f * 15.0f) continue;
            const float dx = rk.x - g_spawn.x, dz = rk.z - g_spawn.z;
            if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; bp = &rk; }
        }
        if (!bp) {
            std::fprintf(f, "rock: VOID, no boulder over 1.5 m resident near spawn\n");
        } else {
            const worldgen::RockInstance rock = *bp;
            const engine::RockModel& rm = g_renderer.rocks().model(engine::rock_model(g_renderer.rocks().kind_family(rock.kind), rock.variant));
            std::fprintf(f, "boulder %016llx, %.2f m across, origin y %.2f, ground %.2f, %.0f m from spawn\n",
                         (unsigned long long)rock.id, rock.size, rock.y, rock.ground, std::sqrt(bd));
            const float R = 0.6f * rock.size + 1.5f;
            g_world.dig(rock.x, rock.ground - 0.5f, rock.z, R, -4.0f, 1);
            auto rock_y = [&](float& ry) -> bool {
                for (const worldgen::RockInstance& rk : g_world.rock_field().rocks())
                    if (rk.id == rock.id) { ry = rk.y; return true; }
                return false;
            };
            float ry = rock.y, rprev = rock.y, rlanded = -1.0f, last_move = 0.0f;
            bool rrose = false;
            const float t_start = t;
            while (t - t_start < 4.0f) {
                t += dt;
                felling_frame(rock.x, rock.z);
                frame(t);
                if (!rock_y(ry)) break;
                if (ry > rprev + 1e-4f) rrose = true;
                if (ry < rprev - 1e-4f) last_move = t - t_start;
                rprev = ry;
            }
            rlanded = last_move;
            const float rdrop = rock.y - ry;
            std::fprintf(f, "dug a %.1f m sphere 0.5 m under its middle: dropped %.2f m, still after %.2f s "
                            "(free fall: %.2f s); moved up: %s\n",
                         R, rdrop, rlanded, std::sqrt(2.0f * (rdrop > 0.0f ? rdrop : 0.0f) / 9.81f),
                         rrose ? "YES" : "no");
            {
                engine::Camera c = g_camera;
                c.x = rock.x + 3.0f + 0.5f * rock.size; c.z = rock.z - 3.0f - 0.5f * rock.size;
                c.y = wg.height(c.x, c.z) + 6.0f + rock.size;
                const float dx = rock.x - c.x, dz = rock.z - c.z, dy = ry - c.y;
                c.yaw = std::atan2(dx, dz);
                c.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                engine::ViewConstants cv = {};
                fill_view(c, g_res_w, g_res_h, t, cv);
                std::string e3;
                g_renderer.capture(cv, "build/dig_rock.bmp", e3);
            }
            for (int i = 0; i < 3; ++i) { felling_frame(rock.x, rock.z); frame(t); }
            const float top = ry + rm.height * rock.size;
            const float rf[3] = {rock.x, top + 30.0f, rock.z};
            const float down[3] = {0.0f, -1.0f, 0.0f};
            int rprop = 0;
            const float rh = g_physics.probe_ray(rf, down, 80.0f, rprop);
            const float hy = rh < 0.0f ? 0.0f : rf[1] - rh;
            std::fprintf(f, "collider: a ray down its axis hits %s at y %.2f; its new top %.2f\n",
                         rh < 0.0f ? "NOTHING" : (rprop ? "a prop" : "terrain"), hy, top);
            rock_pass = rdrop > 0.5f && !rrose && rlanded < 3.0f && rh >= 0.0f && rprop &&
                        std::fabs(hy - top) < 0.5f + 0.15f * rock.size;
            std::fprintf(f, "rock: %s\n", rock_pass ? "pass" : "FAIL");
        }
    }
    const bool pass = tree_pass && rock_pass;
    std::fprintf(f, "\n%s\n", pass ? "PASS" : "FAIL");
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return pass ? 0 : 1;
}
