int run_swim(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const double swim_seconds = args.swim_seconds;
    // --swim: walk off a beach, swim out, turn round, swim back and walk
    // out. The thing being measured is the bug this replaces -- a
    // character walking along the seabed in water over its head -- so the
    // headline number is frames spent standing in deep water, and it is
    // only worth anything beside the count of deep-water frames it is out
    // of.
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    g_renderer.update_weather(0.0);
    const float state = g_world.sea_state();
    // The weather's sea. Under --sea-state the dial is fixed and the sea
    // with it (only the swell's heading wanders, slowly).
    const WwSea& wsea = g_world.sea();
    auto surf_at = [&](float x, float z, float t) {
        return ww_water_at(x, z, t, wsea, g_world.swash(), sea - wg.height(x, z));
    };
    // "Deep" is deep enough that no trough at this sea state can put the
    // floating feet on the bottom: float depth, plus the full amplitude
    // the trough can fall, plus a metre. Below this, touching the seabed
    // while swimming is legitimate and is not counted.
    const float deep = engine::PhysicsWorld::kFloatDepth +
                       ww_total_amplitude(wsea) + 1.0f;

    // A beach: the nearest coast to SPAWN along any of 72 spokes where
    // the land side is low enough to walk down (under 6 m, 20 m in) and
    // the sea side stays sea and gets deep within 40 m. From the origin
    // until v19: v18's archipelago put the origin in the sea, and every
    // run since found no beach and swam nothing.
    const float ox = g_spawn.x, oz = g_spawn.z;
    auto hgt = [&](float dx, float dz, float r) { return wg.height(ox + dx * r, oz + dz * r); };
    float best_rc = 1e9f, dir_x = 0.0f, dir_z = 1.0f;
    for (int sp = 0; sp < 72; ++sp) {
        const float a = 6.2831853f * float(sp) / 72.0f;
        const float dx = std::sin(a), dz = std::cos(a);
        float rc = -1.0f;
        for (float r = 20.0f; r < 6000.0f && r < best_rc; r += 5.0f) {
            if (hgt(dx, dz, r) < sea) { rc = r; break; }
        }
        if (rc < 0.0f) continue;
        const float land = hgt(dx, dz, rc - 20.0f);
        if (land < sea || land > sea + 6.0f) continue;
        bool open = true;
        for (float r = rc; r <= rc + 70.0f; r += 5.0f) {
            if (hgt(dx, dz, r) >= sea) { open = false; break; }
        }
        if (!open) continue;
        if (sea - hgt(dx, dz, rc + 40.0f) < deep) continue;
        best_rc = rc; dir_x = dx; dir_z = dz;
    }

    FILE* f = std::fopen("build/swim.txt", "w");
    if (best_rc >= 1e9f) {
        if (f) {
            std::fprintf(f, "no beach found within 6 km of spawn that is walkable on\n"
                            "the land side and deeper than %.2f m 40 m out. Nothing was swum.\n",
                         deep);
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 1;
    }

    g_renderer.set_vsync(true);
    g_walk = true;
    const float sx = ox + dir_x * (best_rc - 20.0f), sz = oz + dir_z * (best_rc - 20.0f);
    g_physics.place_character(sx, Spawn::above(sx, sz), sz);
    g_physics.character_position(g_feet);
    const float yaw_out = std::atan2(dir_x, dir_z);
    g_camera.pitch = -0.05f;

    LARGE_INTEGER wfreq, wstart, wprev;
    QueryPerformanceFrequency(&wfreq);
    QueryPerformanceCounter(&wstart);
    wprev = wstart;

    unsigned long long frames = 0, judged = 0;
    unsigned long long n_dry = 0, n_wade = 0, n_swim = 0;
    unsigned long long deep_frames = 0, deep_standing = 0, deep_clear = 0;
    unsigned long long eye_under = 0, fully_under = 0;
    double eye_min = 1e9, eye_max = -1e9, eye_sum = 0.0;
    double flt_min = 1e9, flt_max = -1e9, flt_sum = 0.0;
    double out_max = -1e9, swum = 0.0, deepest_column = 0.0;
    bool shot_taken = false;
    bool returned = false;
    double shot_eye_local = 0.0, shot_eye_sea = 0.0;
    double clamp_lost = 0.0, worst_dt = 0.0;
    engine::Camera shot_cam = g_camera;
    float shot_time = 0.0f;

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - wstart.QuadPart) / double(wfreq.QuadPart);
        const double dt = double(now.QuadPart - wprev.QuadPart) / double(wfreq.QuadPart);
        wprev = now;
        if (total >= swim_seconds) break;
        // PhysicsWorld::update clamps a step to 50 ms, so a slow frame
        // loses simulated time and the character covers less ground than
        // the clock says. One calm run came back short of the beach on
        // 1522 frames where every other run took ~2390; without this
        // number that read as a swimming failure.
        if (dt > 0.05) clamp_lost += dt - 0.05;
        if (dt > worst_dt) worst_dt = dt;

        // Out for the first half, back for the second. Standing still for
        // the first 1.5 s while residency fills, so the walk starts on
        // ground rather than mid-fall.
        const bool back = total >= swim_seconds * 0.5;
        g_camera.yaw = back ? yaw_out + 3.14159265f : yaw_out;
        const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
        const float spd = total < 1.5 ? 0.0f : 6.0f;
        sync_physics_terrain();
        sync_sea(float(total));
        const float px = g_feet[0], pz = g_feet[2];
        g_physics.update(float(dt), sy * spd, cy * spd, false);
        g_physics.character_position(g_feet);
        // What the swimmer does to the water (ADR-026 phase 1): the
        // window's own path, so the stills show the swimmer's wake.
        water_frame(float(dt));
        // The character swims too (it is drawn only in the second still).
        update_character(float(dt), float(total), sy * spd, cy * spd);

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
        ++frames;
        if (total < 1.5) continue;
        ++judged;

        const engine::Medium md = g_physics.medium();
        if (md == engine::Medium::Dry) ++n_dry;
        else if (md == engine::Medium::Wading) ++n_wade;
        else ++n_swim;
        if (md == engine::Medium::Swimming) {
            swum += std::sqrt((g_feet[0] - px) * (g_feet[0] - px) +
                              (g_feet[2] - pz) * (g_feet[2] - pz));
        }

        const double along = double(g_feet[0] - ox) * dir_x + double(g_feet[2] - oz) * dir_z;
        if (along - best_rc > out_max) out_max = along - best_rc;

        const float column = sea - wg.height(g_feet[0], g_feet[2]);
        if (column > deepest_column) deepest_column = column;
        if (column > deep) {
            ++deep_frames;
            // The old behaviour, exactly: standing on the bottom in water
            // over your head. Measured as Jolt's ground contact, not as
            // the medium label -- the first version of this counted
            // "not labelled swimming", and a storm reported 53 failures
            // that were all a swimmer thrown clear of a trough with
            // nothing underneath it at all.
            if (g_physics.character_grounded()) ++deep_standing;
            if (md == engine::Medium::Dry) ++deep_clear;
        }

        if (md == engine::Medium::Swimming && g_physics.sea_present()) {
            const double wy = g_physics.water_surface();
            // Eye against the surface ABOVE the eye, recomputed here
            // rather than reusing the feet's: the same column, but a
            // check that read physics' own number back would be a check
            // of nothing.
            const double eye_y = double(g_feet[1]) + kEyeAboveFeet;
            const double surf = double(sea) +
                surf_at(g_feet[0], g_feet[2], float(total));
            const double clear = eye_y - surf;
            if (clear < eye_min) eye_min = clear;
            if (clear > eye_max) eye_max = clear;
            eye_sum += clear;
            if (clear < 0.0) ++eye_under;
            // How far under the feet float, against the same surface
            // physics used at the start of the step.
            const double fl = wy - double(g_feet[1]);
            if (fl < flt_min) flt_min = fl;
            if (fl > flt_max) flt_max = fl;
            flt_sum += fl;
            if (g_physics.submersion() >= g_physics.character_height() - 1e-3f)
                ++fully_under;
        }

        // A first-person frame after the turn, looking back at the beach:
        // the waterline at eye level, which is the thing a screenshot
        // can judge and a number cannot. Taken when the eye is clear of
        // the water -- and, in a sea big enough to have them, in a TROUGH,
        // below still sea level, which is the vantage the water grid
        // could not draw from. The first version shot at the turn
        // whatever was happening, and twice photographed a camera 7 cm
        // under the surface that the report then had to explain.
        const double eye_local = double(g_camera.y) - (double(sea) +
            surf_at(g_camera.x, g_camera.z, float(total)));
        const bool trough_sea = ww_total_amplitude(wsea) > 1.5f;
        const bool vantage = md == engine::Medium::Swimming && eye_local > 0.2 &&
                             (!trough_sea || double(g_camera.y) < double(sea) - 1.0);
        if (back && !shot_taken && (vantage || total >= swim_seconds * 0.8)) {
            shot_taken = true;
            engine::ViewConstants cv = {};
            fill_view(g_camera, g_res_w, g_res_h, float(total), cv);
            g_renderer.set_mode(engine::Mode::Mesh);
            std::string err;
            g_renderer.capture(cv, "build/swim.bmp", err);
            shot_eye_local = double(g_camera.y) - (double(sea) +
                surf_at(g_camera.x, g_camera.z, float(total)));
            shot_eye_sea = double(g_camera.y) - double(sea);
            // And the same moment in third person: the swimmer, through
            // the window's camera, 4.5 m back and a little above.
            {
                const engine::Camera keep = g_camera;
                g_walk = true;
                g_cam_dist = g_cam_dist_now = 4.5f;
                g_camera.pitch = -0.3f;
                place_walk_camera(0.0f);
                publish_character();
                engine::ViewConstants tv = {};
                fill_view(g_camera, g_res_w, g_res_h, float(total), tv);
                g_renderer.capture(tv, "build/swim_char.bmp", err);
                g_renderer.character().set_pose(g_bones, false);
                g_camera = keep;
            }
            shot_cam = g_camera;
            shot_time = float(total);
        }
    }
    returned = g_physics.medium() == engine::Medium::Dry && g_physics.character_grounded();

    const engine::FrameStats st = g_renderer.stats();
    if (f) {
        // An engine run that never got a window size renders nothing and
        // judges nothing, and its verdicts below would still print.
        if (judged == 0 || st.chunks_classified == 0) {
            std::fprintf(f, "VOID RUN: %llu frames judged, %llu chunks classified."
                            " Nothing below means anything.\n\n",
                         judged, st.chunks_classified);
        }
        std::fprintf(f, "swim off a beach and back, %.1f s, sea state %.2f\n",
                     swim_seconds, state);
        std::fprintf(f, "beach: coast %.0f m from spawn along (%.3f, %.3f), "
                        "start 20 m inland\n", best_rc, dir_x, dir_z);
        std::fprintf(f, "frames %llu, judged %llu (after 1.5 s of streaming)\n",
                     frames, judged);
        std::fprintf(f, "worst frame %.0f ms; simulated time lost to the 50 ms step "
                        "clamp: %.1f s of %.1f\n",
                     worst_dt * 1000.0, clamp_lost, swim_seconds);
        std::fprintf(f, "  dry %llu, wading %llu, swimming %llu\n", n_dry, n_wade, n_swim);
        std::fprintf(f, "furthest out: %.1f m past the coast, deepest column %.1f m\n",
                     out_max, deepest_column);
        std::fprintf(f, "distance swum: %.1f m\n", swum);
        std::fprintf(f, "\n'deep' is a column over %.2f m: float depth %.2f + the sea's "
                        "full amplitude %.2f + 1 m\n",
                     deep, engine::PhysicsWorld::kFloatDepth, ww_total_amplitude(wsea));
        std::fprintf(f, "frames in deep water: %llu\n", deep_frames);
        std::fprintf(f, "  of which standing on the seabed: %llu -> %s\n",
                     deep_standing,
                     deep_frames == 0 ? "NOT TESTED (never reached deep water)"
                                      : (deep_standing == 0 ? "PASS" : "FAIL"));
        std::fprintf(f, "  of which clear of the water entirely (a trough fell away): %llu\n",
                     deep_clear);
        if (n_swim) {
            std::fprintf(f, "\nwhile swimming, against the surface from water_wave.h:\n");
            std::fprintf(f, "  feet below the surface: min %.3f m, mean %.3f m, max %.3f m "
                            "(buoyancy balances at %.2f m)\n",
                         flt_min, flt_sum / double(n_swim), flt_max,
                         engine::PhysicsWorld::kFloatDepth);
            std::fprintf(f, "  eye above the surface:  min %.3f m, mean %.3f m, max %.3f m\n",
                         eye_min, eye_sum / double(n_swim), eye_max);
            std::fprintf(f, "  frames with the eye under: %llu of %llu (%.1f%%)\n",
                         eye_under, n_swim, 100.0 * double(eye_under) / double(n_swim));
            std::fprintf(f, "  frames fully submerged: %llu\n", fully_under);
        }
        std::fprintf(f, "\nback on dry ground at the end: %s%s\n", returned ? "yes" : "NO",
                     !returned && clamp_lost > 2.0
                         ? " -- but the step clamp ate enough time to explain it"
                         : "");
        std::fprintf(f, "chunks classified %llu, physics bodies %zu\n",
                     st.chunks_classified, g_physics.body_count());
        // Which side of the water the eye was on when the picture was
        // taken: a picture of the sea is unreadable without it.
        std::fprintf(f, "shot at the turn: build/swim.bmp, eye %+.2f m from the water above"
                        " it, %+.2f m from still sea level\n",
                     shot_eye_local, shot_eye_sea);
        std::fprintf(f, "  rebuild it: --shot <path> --cam %.2f %.2f %.2f %.4f %.4f"
                        " (water time was %.2f s)\n",
                     shot_cam.x, shot_cam.y, shot_cam.z, shot_cam.yaw, shot_cam.pitch,
                     shot_time);
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}
