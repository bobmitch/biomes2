int run_overhang(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const double overhang_seconds = args.overhang_seconds;
    // B5 ran this against the trivial field's floating sphere, whose
    // underside sat at a literal y = 13. The generated world has no such
    // landmark, so the test now goes looking for a real one: a column with
    // rock over air over rock, deep enough to stand in and solid enough
    // overhead to stop a jump. Without this the check would still pass and
    // mean nothing, because there would be nothing above the character at
    // all.
    float ov_x = 0.0f, ov_z = 0.0f;       // under the ceiling
    float ov_ground = 0.0f;               // the floor of the void
    float ov_under = 0.0f;                // the ceiling's underside
    float ov_gap = 0.0f;                  // how much headroom it leaves
    float ov_span = 0.0f;                 // how far it reaches in plan
    float ov_thick = 0.0f;                // how thick the slab is
    float ov_slope = 0.0f;                // underside rise per metre, worst way
    bool  ov_found = false;
    bool  ov_fallback = false;
    float best_fallback_span = -1.0f;
    float fb[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    {
        const engine::SeedGround& wg = g_world.ground();
        const float step = 0.25f;
        for (int ring = 1; ring <= 300 && !ov_found; ++ring) {
            const float rad = float(ring) * 6.0f;
            const int spokes = ring * 8;
            for (int sp = 0; sp < spokes && !ov_found; ++sp) {
                // Rejection-free and good enough for a search: this is a
                // test fixture, not the generator, so an angle is fine
                // here where invariant 9 would forbid it upstream.
                const float a = 6.2831853f * float(sp) / float(spokes);
                const float x = rad * std::cos(a), z = rad * std::sin(a);
                const float grade = wg.height(x, z);
                // From well above the heightfield, because the layer-6
                // overhang term puts rock up to its own scale ABOVE it,
                // and that rock is the thing being looked for.
                const float top = grade + 40.0f;

                // Downward: the first rock, then the air under it, then
                // the floor. The first rock must have real thickness, or a
                // single noisy sample reads as a ceiling.
                float roof_bottom = 0.0f, roof_top = 0.0f;
                bool in_roof = false, have_roof = false;
                for (float y = top; y > grade - 20.0f; y -= step) {
                    const bool rock = wg.density(x, y, z) > 0.0f;
                    if (rock && !in_roof) { in_roof = true; roof_top = y; }
                    if (!rock && in_roof) {
                        roof_bottom = y;
                        if (roof_top - roof_bottom >= 1.5f) have_roof = true;
                        break;
                    }
                }
                if (!have_roof) continue;

                // The void below it, and the floor it stands on.
                float floor_y = 0.0f;
                bool have_floor = false;
                for (float y = roof_bottom; y > roof_bottom - 60.0f; y -= step) {
                    if (wg.density(x, y, z) > 0.0f) {
                        floor_y = y;
                        have_floor = true;
                        break;
                    }
                }
                if (!have_floor) continue;
                const float gap = roof_bottom - floor_y;
                if (gap < 3.0f) continue;        // no room for the capsule
                // Near grade, or it is a cave roof rather than an
                // overhang. The first version of this search did not say
                // so and found a ceiling 45 m underground, which the
                // character could only reach by being placed inside it.
                if (floor_y < grade - 10.0f) continue;
                if (roof_top < grade) continue;  // the slab is above the surface

                // How far the roof reaches in plan, at the height it
                // would have to stop something. A slab that is thick but
                // only as wide as the capsule does not stop a launch --
                // the capsule rises beside it -- so the width is measured
                // and printed rather than assumed, and the first version
                // of this test reported "passed straight THROUGH" for a
                // roof 1.5 m thick without saying how wide it was.
                const float probe = roof_bottom + 0.5f;
                float span = 0.0f;
                for (float rr = 0.5f; rr <= 12.0f; rr += 0.5f) {
                    bool all_solid = true;
                    for (int d = 0; d < 4 && all_solid; ++d) {
                        const float ox = (d == 0 ? rr : d == 1 ? -rr : 0.0f);
                        const float oz = (d == 2 ? rr : d == 3 ? -rr : 0.0f);
                        if (wg.density(x + ox, probe, z + oz) <= 0.0f) all_solid = false;
                    }
                    if (!all_solid) break;
                    span = rr;
                }
                // A roof the capsule can rise beside is not a test of
                // anything, so a wide one is preferred -- but a narrow one
                // is kept as a fallback rather than reporting that the
                // world has no overhangs at all, which would be the wrong
                // conclusion from the wrong threshold.
                //
                // And how level the underside is. A capsule launched at an
                // inclined roof slides along it -- collide-and-slide keeps
                // the tangential part of the velocity -- and off the edge of
                // a narrow one. The v9 world's first real ceiling was solid
                // 1 m out and inclined; the capsule hit it, slid 2.5 m
                // sideways in ten frames, cleared the edge and rose past,
                // and the first version of this test called that "passed
                // straight THROUGH". Physics was right; the fixture was not.
                float slope = 0.0f;
                {
                    const float off[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (int d = 0; d < 4; ++d) {
                        const float qx = x + off[d][0], qz = z + off[d][1];
                        float under = roof_bottom;
                        bool got = false;
                        for (float y = roof_bottom + 3.0f; y > roof_bottom - 3.0f; y -= 0.05f) {
                            if (wg.density(qx, y, qz) > 0.0f && wg.density(qx, y - 0.05f, qz) <= 0.0f) {
                                under = y; got = true; break;
                            }
                        }
                        const float dy = got ? std::fabs(under - roof_bottom) : 3.0f;
                        if (dy > slope) slope = dy;   // metres per metre
                    }
                }
                const bool good = span >= 3.0f && slope <= 0.4f;
                if (!good) {
                    // Kept as a fallback: the widest roof seen, so a world
                    // without a good one still gets the best test it has,
                    // and the report says which it was.
                    if (span > best_fallback_span) {
                        best_fallback_span = span;
                        ov_fallback = true;
                        fb[0] = x; fb[1] = z; fb[2] = floor_y; fb[3] = roof_bottom;
                        fb[4] = gap; fb[5] = span; fb[6] = roof_top - roof_bottom; fb[7] = slope;
                    }
                    continue;
                }
                ov_span = span;
                ov_thick = roof_top - roof_bottom;
                ov_slope = slope;

                ov_x = x; ov_z = z;
                ov_ground = floor_y;
                ov_under = roof_bottom;
                ov_gap = gap;
                ov_found = true;
            }
        }
    }
    bool ov_is_fallback = false;
    if (!ov_found && ov_fallback) {
        ov_found = true;
        ov_is_fallback = true;
        ov_x = fb[0]; ov_z = fb[1]; ov_ground = fb[2]; ov_under = fb[3];
        ov_gap = fb[4]; ov_span = fb[5]; ov_thick = fb[6]; ov_slope = fb[7];
    }
    if (!ov_found) {
        if (FILE* f = std::fopen("build/overhang.txt", "w")) {
            std::fprintf(f, "no overhang within 1800 m of the origin, so there\n"
                            "was nothing to test. That is a finding about the\n"
                            "world, not a pass.\n");
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    g_renderer.set_vsync(true);
    g_walk = true;
    // Approach from 24 m away along -z, on the surface, so the walk in is
    // over open ground.
    g_physics.place_character(ov_x, g_world.ground().height(ov_x, ov_z - 24.0f) + 2.0f,
                              ov_z - 24.0f);
    g_physics.character_position(g_feet);
    g_camera.yaw = 0.0f;
    g_camera.pitch = -0.05f;

    LARGE_INTEGER ofreq, ostart, oprev;
    QueryPerformanceFrequency(&ofreq);
    QueryPerformanceCounter(&ostart);
    oprev = ostart;

    double y_max = -1e9, y_under_max = -1e9, y_under_min = 1e9;
    unsigned long long under_frames = 0, climbed_frames = 0;
    bool shot_taken = false;
    // Phase two: once under the sphere, go straight up at it.
    bool launched = false;
    bool placed_under = false;
    double launch_peak = -1e9;
    // What physics holds above the capsule at the moment of launch, and
    // how the capsule's feet moved over the first frames after it.
    engine::PhysicsWorld::UpProbe launch_probe;
    int slab_shapes[4] = {-1, -1, -1, -1};     // LOD 0 chunks floor..slab top
    int slab_keys_y[4] = {0, 0, 0, 0};
    int slab_nkeys = 0;
    std::vector<float> after_launch;
    std::vector<float> after_side;
    bool crossed = false;
    float side_at_cross = 0.0f;

    // Phase B: a ceiling the world cannot fail to provide. A sphere of
    // air dug a few metres under flat ground is a dome over the capsule,
    // and a dome funnels any sideways slide back to its apex -- so if
    // collision works the capsule MUST stop, whatever the terrain grew.
    // Phase A depends on the world having a wide, level roof near spawn,
    // and the v9 world does not; this does not depend on anything.
    const float kCavR = 3.5f, kCavDepth = 7.0f;
    bool cav_dug = false, cav_placed = false, cav_launched = false, cav_site = false;
    float cav_x = 0.0f, cav_y = 0.0f, cav_z = 0.0f, cav_grade = 0.0f;
    double cav_head_peak = -1e9;
    engine::PhysicsWorld::UpProbe cav_probe;
    int cav_shape = -1;
    uint32_t cav_drop = 0;      // phase C's falling body
    float cav_drop_min = 1e9f;
    // How long an overhang chunk is a solid-filled heightfield: until its
    // mesh shape lands, which waits in a 2-a-frame queue.
    size_t peak_mesh_backlog = 0;
    double backlog_clear_at = -1.0;

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - ostart.QuadPart) / double(ofreq.QuadPart);
        const double dt = double(now.QuadPart - oprev.QuadPart) / double(ofreq.QuadPart);
        oprev = now;
        if (total >= overhang_seconds) break;

        sync_physics_terrain();
        // Stand still for the first two seconds: the mesh shape takes four
        // frames to arrive and the world has to stream in at all.
        float speed = total < 2.0 ? 0.0f : 4.0f;

        // Phase two, on a clock rather than on position. The capsule
        // slides laterally on slopes, so "near the centre" drifted it to
        // the rim of the sphere's footprint where the underside is high
        // or absent -- which is not a test of anything. Put it exactly
        // under the middle, let it settle, then fire.
        //
        // 45 m/s against gravity of 22 is about 46 m of rise, three times
        // the 14.6 m to the underside, so a short peak means something
        // stopped it rather than that it ran out of speed.
        if (total >= 9.0 && !placed_under) {
            placed_under = true;
            g_physics.place_character(ov_x, ov_ground + 1.0f, ov_z);
        }
        if (total >= 10.5 && !launched) {
            launched = true;
            const float head = g_feet[1] + g_physics.character_height();
            launch_probe = g_physics.probe_up(g_feet[0], head, g_feet[2], 60.0f);
            // Every LOD 0 chunk the column passes through from the floor to
            // the slab's top: which kind of body stands for each.
            const float S0 = engine::lod_chunk_size(0);
            const int kx = int(std::floor(ov_x / S0)), kz = int(std::floor(ov_z / S0));
            const int y0 = int(std::floor(ov_ground / S0));
            const int y1 = int(std::floor((ov_under + ov_thick) / S0));
            for (int ky = y0; ky <= y1 && slab_nkeys < 4; ++ky) {
                engine::ChunkKey k; k.x = kx; k.y = ky; k.z = kz; k.lod = 0;
                slab_keys_y[slab_nkeys] = ky;
                slab_shapes[slab_nkeys++] = g_physics.chunk_shape(k);
            }
            g_physics.launch_character(45.0f);
        }
        if (placed_under) speed = 0.0f;

        if (total >= 14.0 && !cav_dug) {
            cav_dug = true;
            // Flat land near spawn, well above the sea.
            const engine::SeedGround& wg = g_world.ground();
            const float sea = wg.params().sea_level;
            for (int i = 0; i < 400 && !cav_site; ++i) {
                // Round the SPAWN, which is land by construction: a fixed
                // patch at (40, 40) was sea after v18, and phases B and C
                // reported NO SITE for months without anyone noticing.
                const float cx = g_spawn.x - 76.0f + 8.0f * float(i % 20),
                            cz = g_spawn.z - 76.0f + 8.0f * float(i / 20);
                const float h = wg.height(cx, cz);
                if (h < sea + 8.0f) continue;
                float worst = 0.0f;
                const float o[4][2] = {{4, 0}, {-4, 0}, {0, 4}, {0, -4}};
                for (int d = 0; d < 4; ++d) {
                    const float dh = std::fabs(wg.height(cx + o[d][0], cz + o[d][1]) - h);
                    if (dh > worst) worst = dh;
                }
                if (worst > 1.5f) continue;
                cav_site = true;
                cav_x = cx; cav_z = cz; cav_grade = h;
                cav_y = h - kCavDepth;
            }
            if (cav_site) {
                g_world.dig(cav_x, cav_y, cav_z, kCavR, -4.0f, 1);
                // Stand on the surface above it while it remeshes, so
                // the chunks around it are the finest ones.
                g_physics.place_character(cav_x, cav_grade + 1.0f, cav_z);
            }
        }
        if (total >= 17.0 && cav_site && !cav_placed) {
            cav_placed = true;
            // A metre up from the cavity's floor, where it is 4.9 m wide.
            g_physics.place_character(cav_x, cav_y - kCavR + 1.0f, cav_z);
        }
        if (total >= 17.5 && cav_placed && !cav_launched) {
            cav_launched = true;
            const float head = g_feet[1] + g_physics.character_height();
            cav_probe = g_physics.probe_up(g_feet[0], head, g_feet[2], 20.0f);
            const float S0 = engine::lod_chunk_size(0);
            engine::ChunkKey k;
            k.x = int(std::floor(cav_x / S0));
            k.y = int(std::floor((cav_y + kCavR) / S0));
            k.z = int(std::floor(cav_z / S0));
            k.lod = 0;
            cav_shape = g_physics.chunk_shape(k);
            g_physics.launch_character(45.0f);
        }
        // Phase C: a DYNAMIC body dropped onto the cavity's floor. The
        // character collides with a mesh shape's back faces and rigid
        // bodies do not (Jolt's body pairs IgnoreBackFaces), so phase B
        // could pass with every terrain mesh wound inside out -- which is
        // what let a felled tree fall through dug ground the player
        // stood on. 1.5 m off the middle, clear of the capsule.
        if (total >= 19.0 && cav_launched && cav_drop == 0) {
            const float p[3] = {cav_x + 1.5f, cav_y - 1.0f, cav_z};
            const float q[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const float z3[3] = {0.0f, 0.0f, 0.0f};
            cav_drop = g_physics.add_debris(p, q, 0.3f, 400.0f, z3, z3);
            cav_drop_min = 1e9f;
        }
        if (cav_drop != 0) {
            float p[3], q[4];
            bool active = false;
            if (g_physics.body_pose(cav_drop, p, q, active) && p[1] < cav_drop_min)
                cav_drop_min = p[1];
        }
        if (total >= 14.0) speed = 0.0f;
        {
            const size_t bl = g_renderer.stats().mesh_backlog;
            if (bl > peak_mesh_backlog) peak_mesh_backlog = bl;
            if (bl == 0 && backlog_clear_at < 0.0 && total > 1.0) backlog_clear_at = total;
            if (bl > 0) backlog_clear_at = -1.0;
        }

        sync_sea(float(total));
        g_physics.update(float(dt), 0.0f, speed, false);
        g_physics.character_position(g_feet);
        if (launched && total < 14.0 && g_feet[1] > launch_peak) launch_peak = g_feet[1];
        if (cav_launched) {
            const double hd = double(g_feet[1]) + double(g_physics.character_height());
            if (hd > cav_head_peak) cav_head_peak = hd;
        }
        if (launched && total < 14.0 && !crossed &&
            g_feet[1] + g_physics.character_height() > ov_under + 0.5f) {
            crossed = true;
            const float cx = g_feet[0] - ov_x, cz = g_feet[2] - ov_z;
            side_at_cross = std::sqrt(cx * cx + cz * cz);
        }
        if (launched && total < 14.0 && after_launch.size() < 24) {
            after_launch.push_back(g_feet[1]);
            // How far it has moved sideways from where it was launched:
            // a capsule that slides along an inclined underside and off
            // its edge is not one that went through it.
            const float sx = g_feet[0] - ov_x, sz = g_feet[2] - ov_z;
            after_side.push_back(std::sqrt(sx * sx + sz * sz));
        }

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

        if (total > 2.0 && total < 14.0) {
            if (g_feet[1] > y_max) y_max = g_feet[1];
            // Inside the ceiling's footprint in plan: if the character
            // is here and below its underside, it is beneath the overhang.
            const float dx = g_feet[0] - ov_x, dz = g_feet[2] - ov_z;
            if (dx * dx + dz * dz < 100.0f) {
                if (g_feet[1] > ov_under) {
                    ++climbed_frames;
                } else {
                    ++under_frames;
                    if (g_feet[1] > y_under_max) y_under_max = g_feet[1];
                    if (g_feet[1] < y_under_min) y_under_min = g_feet[1];
                }
                if (!shot_taken && dx * dx + dz * dz < 9.0f) {
                    shot_taken = true;
                    engine::Camera c = g_camera;
                    // Beside and slightly below, looking up past the
                    // capsule at the sphere it is standing under.
                    // Far enough back that the capsule and the thing
                    // 14 m above it both fit one 60-degree frame: closer
                    // in, the sphere is out of shot above the character.
                    // Back along the path just walked: open ground, so
                    // nothing occludes the capsule, and far enough that
                    // the sphere 14 m above it is still in frame.
                    c.x = g_feet[0];
                    c.y = g_feet[1] + 2.5f;
                    c.z = g_feet[2] - 22.0f;
                    c.yaw = 0.0f;
                    c.pitch = 0.25f;
                    engine::ViewConstants cv = {};
                    fill_view(c, g_res_w, g_res_h, 0.0f, cv);
                    const engine::Mode was = g_renderer.mode();
                    g_renderer.set_mode(engine::Mode::Mesh);
                    std::string e2;
                    g_renderer.capture(cv, "build/b5_overhang.bmp", e2);
                    g_renderer.set_mode(was);
                }
            }
        }
    }

    const engine::FrameStats st = g_renderer.stats();
    bool cav_drop_failed = false;
    if (FILE* f = std::fopen("build/overhang.txt", "w")) {
        std::fprintf(f, "walking under the overhang, %.0f s\n", overhang_seconds);
        // A run where the window never got a size renders nothing and
        // classifies nothing, but the time-driven flags below still fire
        // -- so the report cheerfully concluded "it was STOPPED by the
        // overhang" off zero frames of simulation. A check that draws a
        // conclusion from no data is worse than no check, so say it here,
        // first, where it cannot be missed.
        if (st.chunks_classified == 0) {
            std::fprintf(f, "\n*** THIS RUN SIMULATED NOTHING. No chunk was ever\n");
            std::fprintf(f, "*** classified, so no geometry and no physics existed.\n");
            std::fprintf(f, "*** Every number below is void. Run it again.\n\n");
        }
        std::fprintf(f, "the ceiling found: over (%.1f, %.1f), underside at\n",
                     ov_x, ov_z);
        std::fprintf(f, "y = %.2f with a floor at y = %.2f, so %.2f m of headroom\n",
                     ov_under, ov_ground, ov_gap);
        std::fprintf(f, "the slab is %.2f m thick and stays solid %.1f m out in\n"
                        "every direction, against a capsule %.2f m across\n\n",
                     ov_thick, ov_span, g_physics.character_radius() * 2.0f);
        std::fprintf(f, "%s roof: underside rises at most %.2f m per metre (good: >= 3 m wide, <= 0.40)\n",
                     ov_is_fallback ? "FALLBACK (no wide, level roof found)" : "a wide, near-level",
                     ov_slope);
        std::fprintf(f, "frames inside the ceiling's footprint: %llu\n", under_frames);
        std::fprintf(f, "feet while under it: min %.2f m, max %.2f m\n",
                     under_frames ? y_under_min : 0.0,
                     under_frames ? y_under_max : 0.0);
        std::fprintf(f, "frames spent ABOVE the underside (climbed onto it): %llu\n",
                     climbed_frames);
        std::fprintf(f, "highest the feet ever reached: %.2f m\n", y_max);
        std::fprintf(f, "\nlaunched straight up at the underside: %s\n",
                     launched ? "yes" : "NO - never reached the centre");
        if (launched) {
            std::fprintf(f, "  the capsule's feet peaked at %.2f m\n", launch_peak);
            std::fprintf(f, "  its head therefore reached %.2f m\n",
                         launch_peak + double(g_physics.character_height()));
            if (ov_span < 1.0f) {
                std::fprintf(f, "  the roof is only %.1f m wide, which a capsule"
                                " %.2f m across can\n  rise beside, so what"
                                " follows is not evidence about the ceiling\n",
                             ov_span, g_physics.character_radius() * 2.0f);
            }
            // The verdict is about WHERE the head crossed the underside,
            // not only whether it got higher than it.
            const char* verdict =
                !crossed ? "it was STOPPED by the overhang"
                : side_at_cross >= ov_span
                    ? "it SLID OFF the roof's edge and rose past it -- not a collision failure"
                    : "it went THROUGH the overhang inside its footprint -- a COLLISION FAILURE";
            std::fprintf(f, "  the underside is at %.2f m; ", ov_under);
            if (crossed)
                std::fprintf(f, "the head crossed it %.2f m sideways, against a roof %.1f m wide; ",
                             side_at_cross, ov_span);
            std::fprintf(f, "so %s\n", verdict);
        }
        if (launched) {
            const char* kind[3] = {"NO BODY", "heightfield", "mesh shape"};
            std::fprintf(f, "  at the launch, a ray up from the head: front faces %s, any face %s",
                         launch_probe.hit_front ? "hit" : "missed",
                         launch_probe.hit_any ? "hit" : "missed");
            // Where the FRONT-face ray stopped too: from under a slab an
            // inside-out mesh still "hits a front face" -- the slab's top.
            if (launch_probe.hit_front)
                std::fprintf(f, " (front at %.2f m)", launch_probe.dist_front);
            if (launch_probe.hit_any)
                std::fprintf(f, " at %.2f m (a %s, LOD %d)", launch_probe.dist_any,
                             launch_probe.is_mesh ? "mesh shape" : "heightfield",
                             launch_probe.lod);
            std::fprintf(f, "\n  LOD 0 chunks in that column, floor to slab top:");
            for (int i = 0; i < slab_nkeys; ++i)
                std::fprintf(f, " [y %d: %s]", slab_keys_y[i],
                             slab_shapes[i] >= 0 ? kind[slab_shapes[i]] : "?");
            std::fprintf(f, "\n  feet over the first frames after launch (y m / metres sideways):");
            for (size_t i = 0; i < after_launch.size(); ++i)
                std::fprintf(f, " %.2f/%.2f", after_launch[i], after_side[i]);
            std::fprintf(f, "\n");
        }
        // Phase B's verdict. The apex of the dome is the roof; a skin of
        // half a metre allows for Jolt's character padding and for the
        // mesh sitting off the field at the voxel.
        std::fprintf(f, "\nphase B, a cavity dug for the purpose (radius %.1f m, %.1f m under flat ground):\n",
                     kCavR, kCavDepth);
        if (!cav_site) {
            std::fprintf(f, "  NO SITE: no flat land above the sea near spawn, so nothing was dug\n");
        } else if (!cav_launched) {
            std::fprintf(f, "  NOT RUN: the run ended before the launch\n");
        } else {
            const double apex = double(cav_y) + double(kCavR);
            const char* kind[3] = {"NO BODY", "heightfield", "mesh shape"};
            std::fprintf(f, "  at (%.0f, %.0f): dome apex at %.2f m, %.2f m of rock above it\n",
                         cav_x, cav_z, apex, double(cav_grade) - apex);
            std::fprintf(f, "  the chunk holding the apex is a %s; a ray up from the head %s",
                         cav_shape >= 0 ? kind[cav_shape] : "?",
                         cav_probe.hit_any ? "hit" : "MISSED");
            if (cav_probe.hit_any) std::fprintf(f, " at %.2f m", cav_probe.dist_any);
            std::fprintf(f, "\n  launched at 45 m/s, the head peaked at %.2f m: %s\n", cav_head_peak,
                         cav_head_peak <= apex + 0.5 ? "STOPPED by the roof -- collision holds"
                                                     : "went THROUGH the roof -- a COLLISION FAILURE");
        }
        // Phase C: the floor holds a falling body, not just the capsule.
        if (cav_site && cav_drop != 0) {
            const float floor_y = cav_y - kCavR;
            cav_drop_failed = cav_drop_min < floor_y - 0.25f;
            std::fprintf(f, "\nphase C, a body dropped on the cavity's floor (y %.2f m):\n"
                            "  it fell no lower than %.2f m: %s\n",
                         floor_y, cav_drop_min,
                         cav_drop_failed ? "FAIL -- it fell THROUGH the floor (mesh shape inside out?)"
                                         : "held by the floor");
        } else if (cav_site) {
            std::fprintf(f, "\nphase C: NOT RUN (the run ended first)\n");
        }
        std::fprintf(f, "chunks classified: %llu, needing a mesh: %llu (%.1f%%)\n",
                     st.chunks_classified, st.chunks_needing_mesh,
                     st.chunks_classified ? 100.0 * double(st.chunks_needing_mesh) /
                                                 double(st.chunks_classified) : 0.0);
        std::fprintf(f, "mesh shapes delivered: %llu, still waiting: %zu\n",
                     st.mesh_shapes_delivered, st.mesh_backlog);
        std::fprintf(f, "mesh-shape backlog: peak %zu chunks, last cleared at %.1f s\n",
                     peak_mesh_backlog, backlog_clear_at);
        std::fprintf(f, "physics bodies: %zu total, %zu of them mesh shapes\n",
                     g_physics.body_count(), g_physics.mesh_body_count());
        std::fprintf(f, "mesh vertices checked against the field: %llu, worst %.4f m at a %.1f m voxel\n",
                     g_mesh_verts_checked, g_mesh_resid_max, g_mesh_resid_voxel);
        std::fprintf(f, "mesh shape vertices span y %.2f .. %.2f m\n",
                     g_mesh_y_lo, g_mesh_y_hi);
        std::fprintf(f, "biggest mesh patch: %zu vertices, %zu indices\n",
                     g_mesh_max_verts, g_mesh_max_idx);
        std::fclose(f);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return cav_drop_failed ? 1 : 0;
}
