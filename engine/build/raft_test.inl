int run_raft_test(const engine::TestRun&) {
    // --raft-test (docs/adr-023-raft.md): the raft from its row to a
    // strait crossed. A the table and the loader's refusals; B a raft
    // launched through build_frame / build_place, refused on land and
    // out of a bench's reach; D the four sail levels before the wind, a
    // beam and a head wind, the paddle in a calm and the tiller; E the
    // waves; C boarded through E (update_prompt, pick_up); F ramming the
    // shore; G a satyr's blow; J a save and a load aboard; K a real
    // strait near the spawn crossed by an autopilot on the tiller and the
    // ladder alone; I the hammer's refund; H sinking.
    std::remove("build/raft_test.txt");
    FILE* f = std::fopen("build/raft_test.txt", "w");
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    char buf[600];
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    const float kPiF = 3.14159265f;
    g_renderer.set_vsync(false);
    g_renderer.set_rain_on(false);
    g_walk = true;
    g_captured = true;
    g_paused = false;
    double T = 0.0;
    const float dt = 1.0f / 60.0f;
    auto render = [&]() {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, float(T), v);
        g_renderer.render(v);
    };
    auto still = [&](const char* path) {
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, float(T), v);
        std::string err;
        check(g_renderer.capture(v, path, err), std::string(path) + " " + err);
    };
    // A frame of the game as the window runs it: the rafts, then physics
    // (the sea at this clock, the passenger held at the seat).
    auto frame = [&](bool draw) {
        T += dt;
        raft_frame(dt);
        step_window_physics(dt, float(T), 0.0f, 0.0f, false, 0.0f);
        // The body, as the window poses and draws it (seated aboard).
        update_character(dt, float(T), 0.0f, 0.0f);
        publish_character();
        build_frame(0.0f);
        if (draw) render();
    };
    // The rafts alone, on the CPU: the sea at this clock and a step.
    auto sim = [&](float secs, const std::function<void()>& each) {
        const int n = int(secs / dt + 0.5f);
        for (int i = 0; i < n; ++i) {
            T += dt;
            sync_sea(float(T));
            g_rafts.step(dt);
            for (const engine::build::Rafts::Ram& rm : g_rafts.rams()) { ++g_raft_rams; g_raft_rammed += rm.damage; }
            g_rafts.rams().clear();
            g_rafts.thrown().clear();
            g_rafts.sunk().clear();
            if (each) each();
        }
    };
    // The wind blowing the way (dx, dz), at `mps`. The weather's heading
    // is 0 along +x, 90 degrees along +z, and must not be negative.
    auto wind = [&](float mps, float dx, float dz) {
        float h = std::atan2(dz, dx);
        if (h < 0.0f) h += 2.0f * kPiF;
        g_world.weather().set_wind(mps);
        g_world.weather().set_heading(h);
        g_world.weather().set_swell(0.0f);
        sync_sea(float(T));
    };
    auto inv_of = [&](const char* id) { const int i = g_items.find(id); return i >= 0 ? g_surv.inventory().count_of(i) : -1; };
    auto bag_of = [&]() {
        std::vector<std::pair<int, int>> b;
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty())
                b.push_back(std::make_pair(g_surv.inventory().at(i).item, g_surv.inventory().at(i).count));
        return b;
    };
    auto aim_at = [&](const float tgt[3]) {
        float head[3];
        chop_origin(head);
        float dir[3] = {tgt[0] - head[0], tgt[1] - head[1], tgt[2] - head[2]};
        const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int k = 0; k < 3; ++k) dir[k] /= dl;
        g_camera.yaw = std::atan2(dir[0], dir[2]);
        g_camera.pitch = std::asin(dir[1]);
        g_camera.x = head[0] - dir[0] * g_cam_dist;
        g_camera.y = head[1] - dir[1] * g_cam_dist;
        g_camera.z = head[2] - dir[2] * g_cam_dist;
    };
    auto put_player = [&](float x, float z) {
        const float gy = g_world.ground_below(x, z, sea + 40.0f);
        g_physics.set_character_held(false);
        g_physics.place_character(x, gy + 0.05f, z);
        g_feet[0] = x; g_feet[1] = gy + 0.05f; g_feet[2] = z;
        for (int i = 0; i < 20; ++i) frame(false);
    };
    auto finish = [&]() {
        std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return fails;
    };

    // --- A. the table ---------------------------------------------------
    std::fprintf(f, "A. the row, its sail types and the loader's refusals\n");
    const int rt = g_build_ok ? g_pieces.find("raft") : -1;
    check(rt >= 0 && g_pieces[rt].is_vessel() && g_pieces[rt].place == engine::build::PieceDef::PlaceMode::Water,
          "pieces.json has a raft, placed on water");
    if (rt < 0) return finish();
    {
        const engine::build::PieceDef& d = g_pieces[rt];
        // The whole raft for the ghost, the hull alone, and a rig for
        // every sail level and step of fill (one for the stowed sail).
        bool ok = d.vessel_base == rt && g_pieces.valid(d.hull_type) &&
                  g_pieces[d.hull_type].vessel_part == engine::build::PieceDef::VesselPart::Hull;
        int rigs = 0;
        for (int l = 0; l < 4; ++l)
            for (int fi = 0; fi < engine::build::PieceDef::kRigFills; ++fi) {
                const int t = d.rig_types[l][fi];
                ok = ok && g_pieces.valid(t) && g_pieces[t].vessel_part == engine::build::PieceDef::VesselPart::Rig &&
                     g_pieces[t].sail == l && !g_pieces[t].draw_idx.empty();
                if (fi == 0 || l > 0) ++rigs;
            }
        std::snprintf(buf, sizeof buf, "drawn in parts: the whole (%zu triangles), the hull (%zu) and %d rigs (stowed %zu, full and taut %zu)",
                      d.draw_idx.size() / 3, g_pieces[d.hull_type].draw_idx.size() / 3, rigs,
                      g_pieces[d.rig_types[0][0]].draw_idx.size() / 3,
                      g_pieces[d.rig_types[3][engine::build::PieceDef::kRigFills - 1]].draw_idx.size() / 3);
        check(ok, buf);
        int named = 0;
        for (int i = 0; i < g_recipes.size(); ++i)
            if (g_recipes[i].builds() && g_recipes[i].piece.find("raft@") != std::string::npos) ++named;
        check(named == 0, "no recipe names a derived sail type");
        const int rr = g_recipes.find("raft");
        int w = 0, l = 0, wo = 0;
        if (rr >= 0)
            for (const auto& c : g_recipes[rr].cost) {
                if (c.item == "wood") w = c.count;
                if (c.item == "leather") l = c.count;
                if (c.item == "wool") wo = c.count;
            }
        std::snprintf(buf, sizeof buf, "the recipe: %d wood, %d leather, %d wool, at a workbench", w, l, wo);
        check(rr >= 0 && g_recipes[rr].station == "workbench" && w == 50 && l == 12 && wo == 6 &&
              g_recipes[rr].cost.size() == 3, buf);
        // Refusals, on a table of its own.
        struct Bad { const char* why; const char* row; const char* says; };
        const Bad bads[] = {
            {"a raft with no vessel block", R"({"id":"r","shape":{"kind":"raft","w":2,"h":3,"thickness":0.3},"placement":"water"})", "vessel block"},
            {"a wall placed on water", R"({"id":"r","shape":{"kind":"wall","w":2,"h":2},"placement":"water"})", "only a raft"},
            {"a raft on land", R"({"id":"r","shape":{"kind":"raft","w":2,"h":3,"thickness":0.3},"vessel":{}})", "only a raft"},
            {"a vessel key nobody reads", R"({"id":"r","shape":{"kind":"raft","w":2,"h":3,"thickness":0.3},"placement":"water","vessel":{"speedy":3}})", "speedy"},
            {"a stowed sail that is not 0", R"({"id":"r","shape":{"kind":"raft","w":2,"h":3,"thickness":0.3},"placement":"water","vessel":{"sail_levels":[0.2,0.4,0.6,1]}})", "stowed"},
        };
        for (const Bad& b : bads) {
            const char* path = "build/raft_test_pieces.json";
            if (FILE* pf = std::fopen(path, "w")) {
                std::fprintf(pf, "{\"materials\":[{\"id\":\"wood\",\"albedo\":\"#73502f\"}],\"pieces\":[%s]}", b.row);
                std::fclose(pf);
            }
            engine::build::PieceTable t;
            std::string err;
            const bool loaded = t.load(path, err);
            check(!loaded && err.find(b.says) != std::string::npos, std::string("refused: ") + b.why + " (" + err + ")");
            std::remove(path);
        }
    }

    // --- the STRAIT: from the spawn, along every 5 degrees, the first
    // water and the land beyond it. The shortest crossing of 150-650 m
    // with deep water through its middle and land behind both shores.
    // How far out from shore point `a`, heading `u`, a raft first floats:
    // 0.9 m of water over the REAL ground under its middle and corners.
    auto launch_r = [&](const float* a, const float* u) {
        for (float r = 2.0f; r < 80.0f; r += 0.5f) {
            const float x = a[0] + u[0] * r, z = a[1] + u[1] * r;
            const float pts[5][2] = {{0, 0}, {-1.1f, -1.6f}, {1.1f, -1.6f}, {-1.1f, 1.6f}, {1.1f, 1.6f}};
            bool ok = true;
            for (const auto& q : pts)
                if (g_world.ground_below(x + q[0] * u[1] + q[1] * u[0], z - q[0] * u[0] + q[1] * u[1], sea + 2.0f) >
                    sea - 0.9f) ok = false;
            if (ok) return r;
        }
        return 80.0f;
    };
    struct Strait { float a[2], b[2], u[2], len; bool ok; };
    Strait best = {};
    best.len = 1e30f;
    // ... and the WIDEST water, for the sailing trials: a raft running
    // at 4 m/s for 40 s needs 160 m of sea ahead of it.
    float open_mid[3] = {0.0f, sea, 0.0f};
    float open_len = 0.0f;
    for (int bi = 0; bi < 72; ++bi) {
        const float ang = 2.0f * kPiF * float(bi) / 72.0f;
        const float u[2] = {std::sin(ang), std::cos(ang)};
        float a[2] = {0, 0}, b[2] = {0, 0};
        int phase = 0;
        bool deep = true;
        std::vector<float> shoal;
        for (float r = 0.0f; r < 2500.0f; r += 2.0f) {
            const float x = g_spawn.x + u[0] * r, z = g_spawn.z + u[1] * r;
            const float h = wg.height(x, z);
            if (phase == 0) {
                if (h < sea - 0.3f) { phase = 1; a[0] = x - u[0] * 2.0f; a[1] = z - u[1] * 2.0f; }
            } else {
                const float da = std::sqrt((x - a[0]) * (x - a[0]) + (z - a[1]) * (z - a[1]));
                if (h > sea + 0.3f) { phase = 2; b[0] = x; b[1] = z; break; }
                if (da > 25.0f && h > sea - 1.2f) shoal.push_back(da);
            }
        }
        // Shoal water is allowed within 25 m of EITHER shore.
        if (phase == 2) {
            const float total = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]));
            for (float da : shoal)
                if (da < total - 25.0f) deep = false;
            if (deep && total > open_len && total < 2400.0f) {
                open_len = total;
                open_mid[0] = 0.5f * (a[0] + b[0]);
                open_mid[2] = 0.5f * (a[1] + b[1]);
            }
        }
        if (phase != 2) continue;
        const float len = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]));
        bool land = true;
        for (float r = 5.0f; r <= 30.0f; r += 5.0f)
            if (wg.height(b[0] + u[0] * r, b[1] + u[1] * r) < sea + 0.2f) land = false;
        for (float r = 5.0f; r <= 15.0f; r += 5.0f)
            if (wg.height(a[0] - u[0] * r, a[1] - u[1] * r) < sea + 0.2f) land = false;
        if (std::getenv("BIOMES_RAFT_STRAITS"))
            std::fprintf(f, "   bearing %3d: shore %.0f m out, %.0f m of water, deep %d, land %d\n", bi * 5,
                         double(std::sqrt((a[0] - g_spawn.x) * (a[0] - g_spawn.x) + (a[1] - g_spawn.z) * (a[1] - g_spawn.z))),
                         double(len), int(deep), int(land));
        if (!deep || len < 150.0f || len > 650.0f) continue;
        if (!land || len >= best.len) continue;
        // ... and floating a raft within 9 m of its near shore: the
        // bench stands 4 m behind it with a reach of 20 m, and a long
        // shoal (38 m on v52's nearest strait) is no place to launch.
        if (launch_r(a, u) > 9.0f) continue;
        best = Strait{{a[0], a[1]}, {b[0], b[1]}, {u[0], u[1]}, len, true};
    }
    std::snprintf(buf, sizeof buf, "a strait near the spawn: %.0f m of water from (%.0f, %.0f) to (%.0f, %.0f), heading (%.2f, %.2f)",
                  double(best.len), double(best.a[0]), double(best.a[1]), double(best.b[0]), double(best.b[1]),
                  double(best.u[0]), double(best.u[1]));
    check(best.ok, buf);
    if (!best.ok) return finish();
    const float* U = best.u;
    const float yaw_m = std::atan2(U[0], U[1]);   // the bow out across the strait
    const float fw[2] = {std::sin(yaw_m), std::cos(yaw_m)};
    const float rt2[2] = {std::cos(yaw_m), -std::sin(yaw_m)};
    // Where the raft is launched: the first point out from the shore with
    // 0.9 m of water under its middle and four corners.
    float P[3] = {best.a[0], sea, best.a[1]};
    if (const float r = launch_r(best.a, U); r < 80.0f) { P[0] = best.a[0] + U[0] * r; P[2] = best.a[1] + U[1] * r; }
    const float off_shore = std::sqrt((P[0] - best.a[0]) * (P[0] - best.a[0]) + (P[2] - best.a[1]) * (P[2] - best.a[1]));
    std::fprintf(f, "   the launch: (%.1f, %.1f), %.1f m off the shore, 0.9 m of water under it\n", P[0], P[2], off_shore);

    // Stream the shore in.
    g_camera.x = best.a[0] - U[0] * 8.0f; g_camera.z = best.a[1] - U[1] * 8.0f;
    g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, sea + 60.0f) + 3.0f;
    for (int i = 0; i < 400 && !g_world.tree_field().settled(); ++i) { render(); Sleep(2); }
    for (int i = 0; i < 60; ++i) render();

    // --- B. made at a workbench and launched in the water ------------------
    std::fprintf(f, "\nB. launched through build_frame and build_place\n");
    const int bench_t = g_pieces.find("workbench");
    float bench[3] = {best.a[0] - U[0] * 4.0f, 0.0f, best.a[1] - U[1] * 4.0f};
    bench[1] = g_world.ground_below(bench[0], bench[2], sea + 40.0f);
    const float brot[4] = {0.0f, std::sin(0.5f * yaw_m), 0.0f, std::cos(0.5f * yaw_m)};
    uint32_t bench_id = bench_t >= 0 ? g_structures.place(bench_t, bench, brot, g_clock.seconds(), true) : 0;
    build_world_changed();
    check(bench_id != 0, "a workbench on the shore, behind the beach");
    g_surv.give(g_items.find("wood"), 120);
    g_surv.give(g_items.find("leather"), 30);
    g_surv.give(g_items.find("wool"), 14);
    {
        const int hammer = g_items.find("hammer");
        if (g_surv.inventory().count_of(hammer) == 0) g_surv.give(hammer, 1);
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == hammer) { g_surv.use_slot(i); break; }
    }
    build_refresh_menu();
    g_build_recipe = -1;
    for (size_t i = 0; i < g_build_menu.size(); ++i)
        if (g_recipes[g_build_menu[i]].piece == "raft") g_build_recipe = g_build_menu[i];
    check(hammer_in_hand() && g_build_recipe >= 0, "the raft is in the hammer's build menu once wood, leather and wool are held");
    put_player(bench[0] - U[0] * 2.0f, bench[2] - U[1] * 2.0f);
    {
        const float tgt[3] = {bench[0] - U[0] * 3.0f + U[1] * 3.0f, bench[1], bench[2] - U[1] * 3.0f - U[0] * 3.0f};
        aim_at(tgt);
        build_frame(0.0f);
        check(!g_ghost.ok && g_ghost.why.find("water") != std::string::npos,
              "aimed at dry ground, the ghost is red: " + g_ghost.why);
    }
    // Wading out beside where it goes, and aiming at the water.
    put_player(P[0] - U[0] * 4.5f + U[1] * 1.0f, P[2] - U[1] * 4.5f - U[0] * 1.0f);
    {
        const float tgt[3] = {P[0], sea, P[2]};
        aim_at(tgt);
        build_frame(0.0f);
        std::snprintf(buf, sizeof buf, "aimed at the water, it may go there%s%s (%.1f m from the bench)", g_ghost.ok ? "" : ": ",
                      g_ghost.why.c_str(), double(std::sqrt((g_ghost.pos[0] - bench[0]) * (g_ghost.pos[0] - bench[0]) +
                                                             (g_ghost.pos[2] - bench[2]) * (g_ghost.pos[2] - bench[2]))));
        check(g_ghost.ok && std::fabs(g_ghost.pos[1] - sea) < 0.01f, buf);
        for (int i = 0; i < 10; ++i) render();
        still("build/raft_ghost.bmp");
        const int w0 = inv_of("wood"), l0 = inv_of("leather"), o0 = inv_of("wool");
        build_place();
        const int w1 = inv_of("wood"), l1 = inv_of("leather"), o1 = inv_of("wool");
        std::snprintf(buf, sizeof buf, "launched: %zu raft, it cost %d wood, %d leather, %d wool", g_rafts.list().size(),
                      w0 - w1, l0 - l1, o0 - o1);
        check(g_rafts.list().size() == 1 && w0 - w1 == 50 && l0 - l1 == 12 && o0 - o1 == 6, buf);
    }
    const uint32_t raft_id = g_rafts.list().empty() ? 0 : g_rafts.list()[0].id;
    {
        // Out of the bench's reach: refused. The bench is taken away for
        // it and put back.
        g_structures.remove(bench_id);
        build_world_changed();
        const float tgt[3] = {P[0] + U[1] * 4.0f, sea, P[2] - U[0] * 4.0f};
        aim_at(tgt);
        build_frame(0.0f);
        check(!g_ghost.ok && g_ghost.why.find("workbench") != std::string::npos,
              "with no workbench in reach it is refused: " + g_ghost.why);
        bench_id = g_structures.place(bench_t, bench, brot, g_clock.seconds(), true);
        build_world_changed();
    }
    {
        const int hand = g_surv.equipped();
        if (hand >= 0) g_surv.use_slot(hand);   // the hammer away: E is E
    }

    // --- D. sailing ------------------------------------------------------
    std::fprintf(f, "\nD. sailing (trial rafts in the middle of the strait, the rafts alone on the CPU)\n");
    // OPEN IN EVERY DIRECTION: a beam reach goes sideways too. The
    // nearest point to the spawn with 2 m of water for 250 m all round.
    {
        bool got = false;
        for (float rr = 200.0f; rr < 3000.0f && !got; rr += 100.0f)
            for (int bi = 0; bi < 36 && !got; ++bi) {
                const float ang = 2.0f * kPiF * float(bi) / 36.0f;
                const float cx = g_spawn.x + std::sin(ang) * rr, cz = g_spawn.z + std::cos(ang) * rr;
                bool ok = true;
                for (int q = 0; q < 16 && ok; ++q)
                    for (float d = 0.0f; d <= 250.0f && ok; d += 50.0f) {
                        const float qa = 2.0f * kPiF * float(q) / 16.0f;
                        if (wg.height(cx + std::sin(qa) * d, cz + std::cos(qa) * d) > sea - 2.0f) ok = false;
                    }
                if (ok) { open_mid[0] = cx; open_mid[2] = cz; open_len = 500.0f; got = true; }
            }
    }
    const float mid[3] = {open_mid[0], sea, open_mid[2]};
    std::fprintf(f, "   the trials at (%.0f, %.0f), %.0f m of open water across\n", double(mid[0]), double(mid[2]),
                 double(open_len));
    auto trial = [&](float yaw) {
        const uint32_t id = g_rafts.add(rt, mid, yaw);
        g_rafts.board(id);
        return id;
    };
    auto fwd_speed = [&](uint32_t id) {
        const engine::build::Raft* r = g_rafts.find(id);
        return r ? r->vel[0] * std::sin(r->yaw) + r->vel[1] * std::cos(r->yaw) : 0.0f;
    };
    // Steady speed along the heading: the mean of the last 10 s.
    auto run = [&](uint32_t id, int ladder, float secs) {
        g_rafts.find(id)->ladder = ladder;
        double sum = 0.0;
        int n = 0;
        const float tail = secs - 10.0f;
        float tt = 0.0f;
        sim(secs, [&] { tt += dt; if (tt > tail) { sum += fwd_speed(id); ++n; } });
        return n ? float(sum / n) : 0.0f;
    };
    // THE TRIALS TAKE THE MEAN WIND. The game's is the mean times the
    // gust field at the raft (0.3 to 2.2 of it, in cells ~90 x 45 m),
    // and a 40 s run crosses several cells: what it measured was the
    // gusts. The law is checked on the mean; the crossing (K) sails in
    // the gusts.
    g_rafts.set_world(
        raft_water_y,
        [](float, float, float out[2]) {
            const engine::WeatherState& w = g_world.weather_state();
            out[0] = w.wind_dir[0] * w.wind_speed;
            out[1] = w.wind_dir[1] * w.wind_speed;
        },
        [](float x, float y, float z) { return g_world.edited_density(x, y, z) > 0.0f; },
        [](float x, float z, float from_y) { return g_world.ground_below(x, z, from_y); });
    float lv[5] = {0, 0, 0, 0, 0};
    wind(6.0f, fw[0], fw[1]);
    for (int l = 0; l <= 4; ++l) {
        if (l == 1) continue;   // the paddle, below
        const uint32_t id = trial(yaw_m);
        lv[l] = run(id, l, 40.0f);
        g_rafts.remove(id);
    }
    std::snprintf(buf, sizeof buf, "before a 6 m/s wind: stopped %.2f, reefed %.2f, half %.2f, full %.2f m/s",
                  double(lv[0]), double(lv[2]), double(lv[3]), double(lv[4]));
    check(lv[0] < lv[2] && lv[2] < lv[3] && lv[3] < lv[4] && lv[4] > 2.0f && lv[4] < 4.5f && lv[0] < 0.9f, buf);
    float beam = 0.0f, head = 0.0f, quarter = 0.0f;
    {
        wind(6.0f, rt2[0], rt2[1]);
        uint32_t id = trial(yaw_m);
        beam = run(id, 4, 40.0f);
        g_rafts.remove(id);
        wind(6.0f, -fw[0], -fw[1]);
        id = trial(yaw_m);
        head = run(id, 4, 40.0f);
        g_rafts.remove(id);
        wind(6.0f, 0.7071f * (fw[0] + rt2[0]), 0.7071f * (fw[1] + rt2[1]));
        id = trial(yaw_m);
        quarter = run(id, 4, 40.0f);
        g_rafts.remove(id);
    }
    // CLOSE TO THE WIND: 60 degrees off it she sails, slowly; 45 she
    // cannot (a square rig points no higher than about 60).
    float close60 = 0.0f, dead45 = 0.0f;
    {
        const float a60 = 60.0f * 0.01745329f, a45 = 45.0f * 0.01745329f;
        wind(6.0f, -(std::cos(a60) * fw[0] - std::sin(a60) * rt2[0]), -(std::cos(a60) * fw[1] - std::sin(a60) * rt2[1]));
        uint32_t id = trial(yaw_m);
        close60 = run(id, 4, 40.0f);
        g_rafts.remove(id);
        wind(6.0f, -(std::cos(a45) * fw[0] - std::sin(a45) * rt2[0]), -(std::cos(a45) * fw[1] - std::sin(a45) * rt2[1]));
        id = trial(yaw_m);
        dead45 = run(id, 4, 40.0f);
        g_rafts.remove(id);
    }
    std::snprintf(buf, sizeof buf, "full sail in 6 m/s, the wind from: astern %.2f, the quarter %.2f, the beam %.2f, 60 deg off %.2f, "
                  "45 deg off %.2f, dead ahead %.2f m/s -- a reach is fastest and a square sail does not beat upwind",
                  double(lv[4]), double(quarter), double(beam), double(close60), double(dead45), double(head));
    check(beam > lv[4] && quarter > lv[4] && close60 > 0.3f && close60 < beam && dead45 <= 0.05f && head <= 0.05f, buf);
    // SHE GOES WHERE SHE POINTS, and the yard is braced to the wind.
    {
        wind(6.0f, rt2[0], rt2[1]);   // the air moving to port: from starboard, abeam
        const uint32_t id = trial(yaw_m);
        g_rafts.find(id)->ladder = 4;
        float side = 0.0f;
        sim(20.0f, [&] {
            const engine::build::Raft* rr = g_rafts.find(id);
            side = (std::max)(side, std::fabs(rr->vel[0] * rt2[0] + rr->vel[1] * rt2[1]));
        });
        const engine::build::Raft* rr = g_rafts.find(id);
        std::snprintf(buf, sizeof buf, "a beam reach with the wind from starboard: sideways %.3f m/s at most (she goes where she points), "
                      "the yard braced %.0f deg off square, windward yardarm forward, the sail %.0f%% full",
                      double(side), double(rr->brace * 57.2958f), double(rr->fill * 100.0f));
        check(side < 0.01f && rr->brace * 57.2958f > 8.0f && rr->brace * 57.2958f <= 90.0f - g_pieces[rt].vessel.brace_deg + 0.5f &&
              rr->fill > 0.5f, buf);
        g_rafts.remove(id);
        // Running, the yard is square; stowed, the sail is slack.
        wind(6.0f, fw[0], fw[1]);
        const uint32_t id2 = trial(yaw_m);
        g_rafts.find(id2)->ladder = 4;
        sim(10.0f, nullptr);
        const float run_brace = g_rafts.find(id2)->brace * 57.2958f;
        g_rafts.find(id2)->ladder = 0;
        sim(5.0f, nullptr);
        std::snprintf(buf, sizeof buf, "running, the yard square (%.1f deg); stowed, the sail %.0f%% full",
                      double(run_brace), double(g_rafts.find(id2)->fill * 100.0f));
        check(std::fabs(run_brace) < 3.0f && g_rafts.find(id2)->fill < 0.05f, buf);
        g_rafts.remove(id2);
        // From port, braced the other way.
        wind(6.0f, -rt2[0], -rt2[1]);
        const uint32_t id3 = trial(yaw_m);
        g_rafts.find(id3)->ladder = 4;
        sim(10.0f, nullptr);
        check(g_rafts.find(id3)->brace < -0.1f, "the wind from port braces the yard the other way (" +
              std::to_string(int(g_rafts.find(id3)->brace * 57.2958f)) + " deg)");
        g_rafts.remove(id3);
    }
    float pf = 0.0f, pb = 0.0f;
    {
        wind(0.0f, fw[0], fw[1]);
        uint32_t id = trial(yaw_m);
        pf = run(id, 1, 50.0f);
        g_rafts.remove(id);
        id = trial(yaw_m);
        pb = run(id, -1, 50.0f);
        g_rafts.remove(id);
    }
    std::snprintf(buf, sizeof buf, "in a calm the rudder sculls it: %.2f m/s forward, %.2f back", double(pf), double(pb));
    check(pf > 1.3f && pf < 1.9f && pb < -0.8f && pb > -1.4f, buf);
    // THE TILLER: D (starboard) turns the bow to the CAMERA'S right, the
    // camera behind the raft looking along its bow.
    {
        const uint32_t id = trial(yaw_m);
        g_rafts.find(id)->ladder = 1;
        sim(8.0f, nullptr);
        const float y0 = g_rafts.find(id)->yaw;
        sim(5.0f, [&] { g_rafts.steer(1.0f); });
        const float y1 = g_rafts.find(id)->yaw;
        float cf[3], cr[3], cu[3];
        engine::Camera cam = g_camera;
        cam.yaw = y0;
        cam.pitch = 0.0f;
        cam.basis(cf, cr, cu);
        const float nf[2] = {std::sin(y1), std::cos(y1)};
        const float rate = std::fabs(y1 - y0) / 5.0f;
        std::snprintf(buf, sizeof buf, "paddling, the tiller to starboard turns her %.1f deg/s, to the camera's right (%.2f)",
                      double(rate * 57.2958f), double(nf[0] * cr[0] + nf[1] * cr[2]));
        check(y1 < y0 && nf[0] * cr[0] + nf[1] * cr[2] > 0.1f && rate > 0.1f, buf);
        g_rafts.remove(id);
        wind(6.0f, fw[0], fw[1]);
        const uint32_t id2 = trial(yaw_m);
        g_rafts.find(id2)->ladder = 4;
        sim(25.0f, nullptr);
        const float z0 = g_rafts.find(id2)->yaw;
        sim(3.0f, [&] { g_rafts.steer(-1.0f); });
        const float rate2 = std::fabs(g_rafts.find(id2)->yaw - z0) / 3.0f;
        std::snprintf(buf, sizeof buf, "under full sail the tiller to port turns her %.1f deg/s, faster than paddling",
                      double(rate2 * 57.2958f));
        check(g_rafts.find(id2)->yaw > z0 && rate2 > rate, buf);
        g_rafts.remove(id2);
    }

    // THE WIND PANEL'S WORDS (engine.raft()): the point of sail, the
    // tack and with or against, for winds from known bearings.
    {
        struct Case { float from_deg; const char* point; const char* rel; const char* tack; };
        // from_deg: where the wind comes FROM, measured from the bow
        // towards starboard.
        const Case cases[] = {{180.0f, "running", "with the wind", nullptr},
                              {130.0f, "broad reach", "with the wind", "starboard"},
                              {-90.0f, "beam reach", "across the wind", "port"},
                              {60.0f, "close-hauled", "against the wind", "starboard"},
                              {10.0f, "in irons", "against the wind", nullptr}};
        std::string got;
        bool all = true;
        const float sb[2] = {-rt2[0], -rt2[1]};   // starboard: the view's right, model -x
        for (const Case& c : cases) {
            const uint32_t id = trial(yaw_m);
            const float a = c.from_deg * 0.01745329f;
            // FROM the bow towards starboard: the air comes from
            // cos(a) fw + sin(a) sb, and goes the other way.
            const float fx = std::cos(a) * fw[0] + std::sin(a) * sb[0];
            const float fz = std::cos(a) * fw[1] + std::sin(a) * sb[1];
            wind(6.0f, -fx, -fz);
            sim(0.1f, nullptr);
            const engine::ui::RaftView v = raft_view();
            const bool ok = v.aboard && v.point == c.point && v.relation == c.rel && (!c.tack || v.tack == c.tack);
            all = all && ok;
            char line[160];
            std::snprintf(line, sizeof line, "%s%.0f deg: %s, %s tack, %s%s", got.empty() ? "" : "; ", double(c.from_deg),
                          v.point.c_str(), v.tack.c_str(), v.relation.c_str(), ok ? "" : " (WRONG)");
            got += line;
            g_rafts.remove(id);
        }
        check(all, "the wind panel's words, the wind from: " + got);
        // THE GAUGE'S RING IS THE RAFT'S OWN POLAR: what it predicts for
        // a wind from astern and from abeam at full sail against what the
        // trials above measured (leeway and the turn are left out of it).
        {
            const engine::build::VesselDef& V = g_pieces[rt].vessel;
            const float run6 = engine::build::Rafts::steady_speed(V, 6.0f, kPiF, 1.0f);
            const float beam6 = engine::build::Rafts::steady_speed(V, 6.0f, 0.5f * kPiF, 1.0f);
            const float head6 = engine::build::Rafts::steady_speed(V, 6.0f, 0.0f, 1.0f);
            std::snprintf(buf, sizeof buf, "the gauge's polar at 6 m/s, full sail: running %.2f (measured %.2f), beam %.2f (%.2f), "
                          "dead ahead %.2f (%.2f) m/s", double(run6), double(lv[4]), double(beam6), double(beam),
                          double(head6), double(head));
            check(std::fabs(run6 - lv[4]) < 0.1f && std::fabs(beam6 - beam) < 0.1f && head6 < 0.0f, buf);
            // HULL SPEED: past it the hull climbs its own bow wave
            // (VesselDef::wave_drag), so speed stops following the wind --
            // a gale is not four times the pace of a breeze.
            {
                const float b12 = engine::build::Rafts::steady_speed(V, 12.0f, 0.5f * kPiF, 1.0f);
                const float b24 = engine::build::Rafts::steady_speed(V, 24.0f, 0.5f * kPiF, 1.0f);
                std::snprintf(buf, sizeof buf, "full sail on the beam: %.2f m/s in a 6 m/s wind, %.2f in 12, %.2f in 24 "
                              "(hull speed %.2f m/s)", double(beam6), double(b12), double(b24), double(V.hull_speed));
                check(b24 < 6.0f && b24 > b12 && b12 > beam6 && b24 < 2.0f * beam6, buf);
            }
        }
        // GOING ABOUT: turned through the wind's eye, the panel says so.
        const uint32_t id = trial(yaw_m);
        {
            const float a = 50.0f * 0.01745329f;
            wind(6.0f, (std::cos(a) * fw[0] - std::sin(a) * rt2[0]) * -1.0f, (std::cos(a) * fw[1] - std::sin(a) * rt2[1]) * -1.0f);
        }
        g_rafts.find(id)->ladder = 1;
        sim(1.0f, [&] { raft_tack_frame(dt); });
        const std::string before = raft_view().tack;
        bool said = false;
        // Tiller to starboard: the bow swings right, into and through the wind.
        sim(6.5f, [&] {
            g_rafts.steer(1.0f);
            raft_tack_frame(dt);
            if (raft_view().turning == "going about") said = true;
        });
        std::snprintf(buf, sizeof buf, " (the bow turned %.0f deg, the wind now %.0f deg off it)",
                      double((yaw_m - g_rafts.find(id)->yaw) * 57.2958f), double(raft_view().off_wind_deg));
        check(said && before == "starboard" && raft_view().tack == "port",
              "turned through the wind's eye from the " + before + " tack to the " + raft_view().tack +
              ": the panel said \"going about\" " + (said ? "yes" : "no") + buf);
        g_rafts.remove(id);
    }
    rafts_setup();   // the gusts back
    // --- E. the waves -----------------------------------------------------
    std::fprintf(f, "\nE. the waves\n");
    {
        struct Ride { float heave, worst, rms, gap, drift; };
        auto ride = [&](float storm, float swell, bool manned) {
            if (storm >= 0.0f) g_world.set_sea_state(storm);
            else g_world.weather().set_wind(0.0f);
            g_world.weather().set_swell(swell);
            sync_sea(float(T));
            const uint32_t id = g_rafts.add(rt, mid, yaw_m);
            if (manned) g_rafts.board(id); else g_rafts.leave();
            Ride o = {};
            float lo = 1e9f, hi = -1e9f;
            double s2 = 0.0, sg = 0.0;
            int n = 0;
            sim(15.0f, nullptr);   // settle onto the water
            const float x0 = g_rafts.find(id)->pos[0], z0 = g_rafts.find(id)->pos[2];
            sim(60.0f, [&] {
                const engine::build::Raft* r = g_rafts.find(id);
                lo = (std::min)(lo, r->pos[1]);
                hi = (std::max)(hi, r->pos[1]);
                o.worst = (std::max)(o.worst, (std::max)(std::fabs(r->pitch), std::fabs(r->roll)));
                s2 += double(r->pitch) * r->pitch + double(r->roll) * r->roll;
                sg += std::fabs(double(r->pos[1] - raft_water_y(r->pos[0], r->pos[2])));
                ++n;
            });
            const engine::build::Raft* r = g_rafts.find(id);
            o.drift = std::sqrt((r->pos[0] - x0) * (r->pos[0] - x0) + (r->pos[2] - z0) * (r->pos[2] - z0));
            o.heave = hi - lo;
            o.rms = float(std::sqrt(s2 / (2.0 * (n > 0 ? n : 1)))) * 57.2958f;
            o.worst *= 57.2958f;
            o.gap = float(sg / (n > 0 ? n : 1));
            g_rafts.remove(id);
            return o;
        };
        const float tmax = g_pieces[rt].vessel.max_tilt_deg;
        const Ride a = ride(0.92f, 3.0f, false);
        std::snprintf(buf, sizeof buf, "a storm (dial 0.92, 3 m swell), empty: heaves %.2f m, pitch and roll %.1f deg rms "
                      "(the worst %.1f against a clamp of %.0f), %.2f m off the water on average, drifted %.2f m",
                      double(a.heave), double(a.rms), double(a.worst), double(tmax), double(a.gap), double(a.drift));
        check(a.heave > 0.5f && a.rms > 1.0f && a.worst <= tmax + 0.01f && a.gap < 0.15f * a.heave + 0.05f &&
              a.drift < 1.5f, buf);
        const Ride b = ride(0.92f, 3.0f, true);
        std::snprintf(buf, sizeof buf, "... manned, sail stowed: never over the clamp (worst %.1f deg), drifting with the gale %.1f m",
                      double(b.worst), double(b.drift));
        check(b.worst <= tmax + 0.01f, buf);
        const Ride c = ride(-1.0f, 0.0f, false);
        std::snprintf(buf, sizeof buf, "a flat calm: heaves %.3f m, tilts %.2f deg rms (a storm %.1f)", double(c.heave),
                      double(c.rms), double(a.rms));
        check(c.heave < 0.1f && c.rms < 0.5f && a.rms > 4.0f * c.rms, buf);
        g_world.weather().set_swell(0.0f);
    }

    // --- C. boarded through E ---------------------------------------------
    std::fprintf(f, "\nC. boarded through E\n");
    wind(0.0f, fw[0], fw[1]);
    {
        const engine::build::Raft* r = g_rafts.find(raft_id);
        check(r != nullptr, "the launched raft is still there");
        if (!r) return finish();   // everything below is aboard it
        if (r) {
            // Wading at its stern, looking at it.
            put_player(r->pos[0] - fw[0] * 2.4f, r->pos[2] - fw[1] * 2.4f);
            r = g_rafts.find(raft_id);
            const float tgt[3] = {r->pos[0], r->pos[1] + 0.1f, r->pos[2]};
            aim_at(tgt);
            update_prompt();
            check(g_prompt.find("[E] Take the tiller -- " + g_rafts.def(*r).name) != std::string::npos, "facing it, the prompt: " + g_prompt);
            pick_up();
            float seat[3];
            g_rafts.seat(*g_rafts.find(raft_id), seat);
            std::snprintf(buf, sizeof buf, "E boards it: aboard %s, held %s, the feet %.2f m from the seat",
                          raft_aboard() ? "yes" : "no", g_physics.character_held() ? "yes" : "no",
                          double(std::sqrt((g_feet[0] - seat[0]) * (g_feet[0] - seat[0]) + (g_feet[1] - seat[1]) * (g_feet[1] - seat[1]) +
                                           (g_feet[2] - seat[2]) * (g_feet[2] - seat[2]))));
            check(raft_aboard() && raft_aboard()->id == raft_id && g_physics.character_held(), buf);
            for (int i = 0; i < 30; ++i) frame(false);
            check(g_physics.medium() == engine::Medium::Dry && !g_physics.sea_present(),
                  "seated, the body is dry: no swimming, no breath");
            g_camera.yaw = g_rafts.find(raft_id)->yaw + 0.5f;
            g_camera.pitch = -0.2f;
            for (int i = 0; i < 20; ++i) { place_walk_camera(dt); frame(true); }
            still("build/raft_aboard.bmp");
        }
    }

    // --- F. ramming the shore -----------------------------------------------
    std::fprintf(f, "\nF. ramming the shore\n");
    {
        // Sailed at the near shore before an 8 m/s wind.
        const float back = yaw_m + kPiF;
        const float at[3] = {best.a[0] + U[0] * (off_shore + 35.0f), sea, best.a[1] + U[1] * (off_shore + 35.0f)};
        const uint32_t keep = g_rafts.aboard();
        const uint32_t id = g_rafts.add(rt, at, back);
        g_rafts.board(id);
        g_rafts.find(id)->ladder = 4;
        wind(8.0f, -fw[0], -fw[1]);
        const float h0 = g_rafts.find(id)->health;
        const uint64_t rams0 = g_raft_rams;
        float top = 0.0f;
        sim(30.0f, [&] { top = (std::max)(top, std::fabs(fwd_speed(id))); });
        const engine::build::Raft* r = g_rafts.find(id);
        const float sp = r ? std::sqrt(r->vel[0] * r->vel[0] + r->vel[1] * r->vel[1]) : 0.0f;
        std::snprintf(buf, sizeof buf, "sailed at it at up to %.1f m/s: %llu ram(s), hull %.0f -> %.0f, now %.2f m/s, %d hull points aground",
                      double(top), static_cast<unsigned long long>(g_raft_rams - rams0), double(h0),
                      r ? double(r->health) : 0.0, double(sp), r ? r->contacts : -1);
        check(r && g_raft_rams > rams0 && r->health < h0 - 40.0f && sp < 1.0f, buf);
        if (r) {
            // A crest may carry it a little way up a gentle beach, as it
            // would; it must not be driven up onto DRY land.
            const float gm = g_world.ground_below(r->pos[0], r->pos[2], sea + 3.0f);
            std::snprintf(buf, sizeof buf, "it stopped at the water's edge, not up the beach: its middle over ground %.2f m from the sea's level",
                          double(gm - sea));
            check(gm < sea + 0.25f, buf);
            // Backed off fifteen metres and PADDLED into the same beach:
            // grounded, and free.
            const float h1 = r->health;
            engine::build::Raft* rw = g_rafts.find(id);
            rw->pos[0] += U[0] * 15.0f;
            rw->pos[2] += U[1] * 15.0f;
            rw->yaw = back;   // her bow at the beach again
            rw->vel[0] = rw->vel[1] = 0.0f;
            rw->yaw_rate = 0.0f;
            rw->contacts = 0;
            rw->ladder = 1;
            wind(0.0f, fw[0], fw[1]);
            const uint64_t rams1 = g_raft_rams;
            float top2 = 0.0f;
            sim(30.0f, [&] { top2 = (std::max)(top2, std::fabs(fwd_speed(id))); });
            const engine::build::Raft* rq = g_rafts.find(id);
            std::snprintf(buf, sizeof buf, "backed off and paddled onto it at up to %.2f m/s: stopped against it (%d points pressing), and it cost nothing (%.0f -> %.0f) "
                          "[%.1f m out from the shore line, ground under the bow %.2f, heading off %.2f rad, %.2f m/s]",
                          double(top2), rq->contacts, double(h1), double(rq->health),
                          double((rq->pos[0] - best.a[0]) * U[0] + (rq->pos[2] - best.a[1]) * U[1]),
                          double(g_world.ground_below(rq->pos[0] - U[0] * 1.5f, rq->pos[2] - U[1] * 1.5f, sea + 3.0f) - sea),
                          double(rq->yaw - back), double(std::sqrt(rq->vel[0] * rq->vel[0] + rq->vel[1] * rq->vel[1])));
            const engine::build::Raft* rp = g_rafts.find(id);
            check(g_raft_rams == rams1 && rp->health == h1 && top2 > 0.8f &&
                  std::sqrt(rp->vel[0] * rp->vel[0] + rp->vel[1] * rp->vel[1]) < 0.1f, buf);
        }
        g_rafts.remove(id);
        g_rafts.board(keep);
    }

    // --- G. a satyr's blow --------------------------------------------------
    std::fprintf(f, "\nG. a satyr in the water strikes at the passenger: the hull takes it\n");
    {
        const int satyr = g_creatures_ok ? g_creature_table.find("satyr") : -1;
        const engine::build::Raft* r = g_rafts.find(raft_id);
        check(satyr >= 0 && r && raft_aboard(), "a satyr kind, and the passenger aboard");
        if (satyr >= 0 && r) {
            for (int i = 0; i < 10; ++i) frame(false);
            r = g_rafts.find(raft_id);
            const float rx = std::cos(r->yaw), rz = -std::sin(r->yaw);
            const float mp[3] = {r->pos[0] + rx * 1.6f, r->water_y - engine::PhysicsWorld::kFloatDepth, r->pos[2] + rz * 1.6f};
            const float face = std::atan2(g_feet[0] - mp[0], g_feet[2] - mp[2]);
            const uint32_t mob_id = g_creatures.spawn_at(satyr, mp, face, g_clock.seconds());
            engine::mobs::Mob* m = g_creatures.find_live(mob_id);
            const float h0 = r->health, hp0 = g_surv.health();
            const uint64_t st0 = g_raft_struck;
            const bool began = m && g_combat.begin(*m, 0);
            for (int i = 0; i < 120; ++i) combat_frame(dt);
            r = g_rafts.find(raft_id);
            const float dmg = g_creature_table.kinds[size_t(satyr)].attack.damage;
            std::snprintf(buf, sizeof buf, "a swing begun %s; the hull %.0f -> %.0f (its blow is %.0f), the passenger %.0f -> %.0f",
                          began ? "yes" : "no", double(h0), r ? double(r->health) : 0.0, double(dmg), double(hp0), double(g_surv.health()));
            check(began && r && g_raft_struck == st0 + 1 && std::fabs((h0 - r->health) - dmg) < 0.01f && g_surv.health() == hp0, buf);
            g_creatures.clear();
            g_combat.clear();
        }
    }

    // --- J. saved and loaded, aboard ------------------------------------------
    std::fprintf(f, "\nJ. saved with the world, aboard\n");
    {
        const engine::build::Raft before = *g_rafts.find(raft_id);
        const std::string dir = "build/raft_test/world";
        std::string err;
        check(save_world(dir, err), "saved " + err);
        g_rafts.clear();
        g_physics.set_character_held(false);
        const WorldLoad wl = load_world(dir);
        const engine::build::Raft* r = g_rafts.find(raft_id);
        std::snprintf(buf, sizeof buf, "loaded: %zu raft, %.3f m from where it was, heading %.4f against %.4f, hull %.0f (%.0f), "
                      "aboard %s %s", g_rafts.list().size(),
                      r ? double(std::sqrt((r->pos[0] - before.pos[0]) * (r->pos[0] - before.pos[0]) +
                                           (r->pos[2] - before.pos[2]) * (r->pos[2] - before.pos[2]))) : -1.0,
                      r ? double(r->yaw) : 0.0, double(before.yaw), r ? double(r->health) : 0.0, double(before.health),
                      raft_aboard() ? "yes" : "no", wl.err.c_str());
        check(r && g_rafts.list().size() == 1 && std::fabs(r->pos[0] - before.pos[0]) < 0.01f &&
              std::fabs(r->pos[2] - before.pos[2]) < 0.01f && std::fabs(r->yaw - before.yaw) < 1e-3f &&
              std::fabs(r->health - before.health) < 0.01f && raft_aboard() && g_physics.character_held(), buf);
    }

    // --- K. the strait crossed ------------------------------------------------
    std::fprintf(f, "\nK. the strait crossed, on the tiller and the ladder alone\n");
    {
        // A fair wind: 6 m/s, thirty degrees off the line of the crossing,
        // gusting as the weather gusts.
        const float wa = yaw_m + 0.52f;
        wind(6.0f, std::sin(wa), std::cos(wa));
        engine::build::Raft* r = g_rafts.find(raft_id);
        r->pos[0] = P[0]; r->pos[2] = P[2]; r->yaw = yaw_m; r->vel[0] = r->vel[1] = 0.0f; r->yaw_rate = 0.0f;
        r->ladder = 0;
        for (int i = 0; i < 30; ++i) frame(false);
        const std::vector<std::pair<int, int>> bag = bag_of();
        const float hp0 = g_surv.health();
        const float target[2] = {best.b[0] + U[0] * 6.0f, best.b[1] + U[1] * 6.0f};
        const double t0 = T;
        const uint64_t rams0 = g_raft_rams;
        bool arrived = false, shot = false;
        int frames = 0;
        float top = 0.0f;
        while (T - t0 < 900.0) {
            r = g_rafts.find(raft_id);
            if (!r) break;
            const float dx = target[0] - r->pos[0], dz = target[1] - r->pos[2];
            const float want = std::atan2(dx, dz);
            float err = want - r->yaw;
            err -= 2.0f * kPiF * std::floor((err + kPiF) / (2.0f * kPiF));
            // +yaw is LEFT, and the tiller to starboard (+) is -yaw.
            g_rafts.steer((std::max)(-1.0f, (std::min)(1.0f, -err * 3.0f)));
            // The sail while the wind is not ahead of the way to go, else
            // the paddle.
            const engine::WeatherState& w = g_world.weather_state();
            const float dl = (std::max)(0.01f, std::sqrt(dx * dx + dz * dz));
            const float fair = (w.wind_dir[0] * dx + w.wind_dir[1] * dz) / dl;
            const int lad = fair > -0.2f ? 4 : 1;
            g_rafts.step_ladder(lad - r->ladder);
            frame(frames % 6 == 0);
            ++frames;
            r = g_rafts.find(raft_id);
            if (!r) break;
            top = (std::max)(top, std::sqrt(r->vel[0] * r->vel[0] + r->vel[1] * r->vel[1]));
            g_camera.yaw = r->yaw + 0.35f;
            g_camera.pitch = -0.2f;
            place_walk_camera(dt);
            const float done = std::sqrt((r->pos[0] - P[0]) * (r->pos[0] - P[0]) + (r->pos[2] - P[2]) * (r->pos[2] - P[2]));
            if (!shot && done > 0.4f * best.len) {
                still("build/raft_crossing.bmp");
                shot = true;
            }
            float off[3];
            if (done > 0.5f * best.len && g_rafts.step_off_point(*r, off)) { arrived = true; break; }
        }
        const double took = T - t0;
        r = g_rafts.find(raft_id);
        std::snprintf(buf, sizeof buf, "across %.0f m of water in %.0f s (%.1f min, %.2f m/s made good, %.1f at best), %llu ram(s)",
                      double(best.len), took, took / 60.0, double(best.len) / (took > 0 ? took : 1.0), double(top),
                      static_cast<unsigned long long>(g_raft_rams - rams0));
        check(arrived && r, buf);
        if (arrived && r) {
            g_rafts.find(raft_id)->ladder = 0;
            update_prompt();
            check(g_prompt.find("[E] step off") != std::string::npos, "aboard, the prompt: " + g_prompt);
            pick_up();
            for (int i = 0; i < 60; ++i) frame(i % 10 == 0);
            const float gy = g_world.ground_below(g_feet[0], g_feet[2], g_feet[1] + 1.0f);
            std::snprintf(buf, sizeof buf, "E steps ashore at (%.1f, %.2f, %.1f): %s, %s, the ground %.2f m over the sea, %.0f m from the far shore",
                          double(g_feet[0]), double(g_feet[1]), double(g_feet[2]), raft_aboard() ? "still aboard" : "off",
                          g_physics.medium() == engine::Medium::Dry ? "dry" : "WET", double(gy - sea),
                          double(std::sqrt((g_feet[0] - best.b[0]) * (g_feet[0] - best.b[0]) + (g_feet[2] - best.b[1]) * (g_feet[2] - best.b[1]))));
            check(!raft_aboard() && !g_physics.character_held() && g_physics.medium() == engine::Medium::Dry &&
                  g_physics.submersion() <= 0.0f && gy > sea, buf);
            const std::vector<std::pair<int, int>> now = bag_of();
            std::snprintf(buf, sizeof buf, "the inventory arrived intact (%zu stacks), and the passenger's health (%.0f -> %.0f)",
                          now.size(), double(hp0), double(g_surv.health()));
            check(now == bag && g_surv.health() >= hp0, buf);
            const engine::build::Raft* rr = g_rafts.find(raft_id);
            if (rr) {
                g_camera.yaw = std::atan2(rr->pos[0] - g_feet[0], rr->pos[2] - g_feet[2]);
                g_camera.pitch = -0.12f;
                for (int i = 0; i < 10; ++i) { place_walk_camera(dt); frame(true); }
                still("build/raft_ashore.bmp");
            }
        }
    }

    // --- I. the hammer takes it back ---------------------------------------------
    std::fprintf(f, "\nI. the hammer takes it back, in full\n");
    {
        const int hammer = g_items.find("hammer");
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == hammer) { g_surv.use_slot(i); break; }
        const engine::build::Raft* r = g_rafts.find(raft_id);
        if (r) {
            const float tgt[3] = {r->pos[0], r->pos[1] + 0.1f, r->pos[2]};
            // Within the hammer's reach of it: wherever the crossing left
            // her, a step or two to her from where they came ashore.
            {
                const float dx = g_feet[0] - tgt[0], dz = g_feet[2] - tgt[2];
                const float dl = std::sqrt(dx * dx + dz * dz);
                if (dl > 3.5f) put_player(tgt[0] + dx / dl * 3.5f, tgt[2] + dz / dl * 3.5f);
            }
            aim_at(tgt);
            const int w0 = inv_of("wood"), l0 = inv_of("leather"), o0 = inv_of("wool");
            build_remove();
            std::snprintf(buf, sizeof buf, "middle click: %zu rafts left, %d wood, %d leather, %d wool back (from %.1f m off its middle)",
                          g_rafts.list().size(), inv_of("wood") - w0, inv_of("leather") - l0, inv_of("wool") - o0,
                          double(std::sqrt((g_feet[0] - tgt[0]) * (g_feet[0] - tgt[0]) + (g_feet[2] - tgt[2]) * (g_feet[2] - tgt[2]))));
            check(g_rafts.find(raft_id) == nullptr && inv_of("wood") - w0 == 50 && inv_of("leather") - l0 == 12 &&
                  inv_of("wool") - o0 == 6, buf);
        } else {
            check(false, "no raft to take back");
        }
        const int hand = g_surv.equipped();
        if (hand >= 0) g_surv.use_slot(hand);
    }

    // --- L. the hull's collider, Space, and shoving it ----------------------------
    std::fprintf(f, "\nL. the hull's collider: stood on, stepped off, shoved\n");
    {
        // A raft in the open water, and the player aboard it.
        g_rafts.leave();
        g_physics.set_character_held(false);
        const uint32_t id = g_rafts.add(rt, mid, yaw_m);
        wind(0.0f, fw[0], fw[1]);
        g_feet[0] = mid[0]; g_feet[1] = sea + 0.5f; g_feet[2] = mid[2];
        raft_board(id);
        for (int i = 0; i < 60; ++i) frame(false);
        const engine::build::Raft* r = g_rafts.find(id);
        float lo[3], hi[3];
        g_rafts.hull_box(*r, lo, hi);
        const float top = r->pos[1] + hi[1];
        {
            const float from[3] = {r->pos[0], top + 3.0f, r->pos[2] + 0.6f * fw[1]};
            const float down[3] = {0.0f, -1.0f, 0.0f};
            int prop = 0;
            const float d = g_physics.probe_ray(from, down, 6.0f, prop);
            std::snprintf(buf, sizeof buf, "the hull is a body: a ray down onto the deck meets a prop %.2f m from the deck's top",
                          double(std::fabs(from[1] - d - top)));
            check(g_raft_body.count(id) == 1 && prop == 1 && d > 0.0f && std::fabs(from[1] - d - top) < 0.1f, buf);
        }
        // SPACE: up off the tiller and standing on the deck.
        raft_stand();
        for (int i = 0; i < 120; ++i) frame(i % 20 == 0);
        r = g_rafts.find(id);
        const float top2 = r->pos[1] + hi[1];
        std::snprintf(buf, sizeof buf, "Space stands up: aboard %s, held %s, the feet %.2f m over the deck's top, %s",
                      raft_aboard() ? "yes" : "no", g_physics.character_held() ? "yes" : "no", double(g_feet[1] - top2),
                      g_physics.medium() == engine::Medium::Dry ? "dry" : "WET");
        check(!raft_aboard() && !g_physics.character_held() && std::fabs(g_feet[1] - top2) < 0.25f &&
              g_rafts.hull_distance(*r, g_feet) < 0.3f && g_physics.medium() == engine::Medium::Dry, buf);
        g_camera.yaw = r->yaw + 2.4f;
        g_camera.pitch = -0.25f;
        for (int i = 0; i < 10; ++i) { place_walk_camera(dt); frame(true); }
        still("build/raft_standing.bmp");
        // E from the deck takes the tiller again.
        update_prompt();
        const std::string pr = g_prompt;
        pick_up();
        check(raft_aboard() && raft_aboard()->id == id, "standing on it, E takes the tiller again (" + pr + ")");
        for (int i = 0; i < 20; ++i) frame(false);
        // Over the side with no shore near: put down at the SURFACE,
        // never in anything, and swimming.
        raft_leave();
        const float put_y = g_feet[1];
        const float wy = raft_water_y(g_feet[0], g_feet[2]);
        const bool clear = g_world.edited_density(g_feet[0], g_feet[1] + 0.3f, g_feet[2]) <= 0.0f;
        for (int i = 0; i < 120; ++i) frame(false);
        std::snprintf(buf, sizeof buf, "over the side: put down %.2f m over the water's surface, in the clear %s, then %s",
                      double(put_y - wy), clear ? "yes" : "NO",
                      g_physics.medium() == engine::Medium::Swimming ? "swimming" : "not swimming");
        check(clear && put_y >= wy - 0.01f && put_y < wy + 0.5f && g_physics.medium() == engine::Medium::Swimming, buf);
        // SHOVED: swimming into its stern, asking to go along its bow.
        {
            r = g_rafts.find(id);
            const float x0 = r->pos[0], z0 = r->pos[2];
            const float sx = r->pos[0] - fw[0] * (0.5f * g_pieces[rt].h + 0.5f);
            const float sz = r->pos[2] - fw[1] * (0.5f * g_pieces[rt].h + 0.5f);
            g_physics.place_character(sx, raft_water_y(sx, sz) - 1.2f, sz);
            g_physics.character_position(g_feet);
            for (int i = 0; i < 30; ++i) frame(false);
            const uint64_t sh0 = g_raft_shoves;
            float top_sp = 0.0f;
            for (int i = 0; i < 240; ++i) {
                // Keep at its stern, as a swimmer pushing it keeps up.
                const engine::build::Raft* rr = g_rafts.find(id);
                const float px = rr->pos[0] - fw[0] * (0.5f * g_pieces[rt].h + 0.45f);
                const float pz = rr->pos[2] - fw[1] * (0.5f * g_pieces[rt].h + 0.45f);
                g_physics.place_character(px, g_feet[1], pz);
                g_feet[0] = px; g_feet[2] = pz;
                g_raft_wish[0] = fw[0] * 2.5f;
                g_raft_wish[1] = fw[1] * 2.5f;
                frame(false);
                top_sp = (std::max)(top_sp, std::sqrt(rr->vel[0] * rr->vel[0] + rr->vel[1] * rr->vel[1]));
            }
            g_raft_wish[0] = g_raft_wish[1] = 0.0f;
            r = g_rafts.find(id);
            const float moved = (r->pos[0] - x0) * fw[0] + (r->pos[2] - z0) * fw[1];
            for (int i = 0; i < 600; ++i) frame(false);
            r = g_rafts.find(id);
            const float sp = std::sqrt(r->vel[0] * r->vel[0] + r->vel[1] * r->vel[1]);
            std::snprintf(buf, sizeof buf, "swimming into its stern for 4 s shoves it %.1f m along its bow (at up to %.2f m/s, %llu frames of shove); "
                          "let go, it slows to %.2f m/s in 10 s",
                          double(moved), double(top_sp), static_cast<unsigned long long>(g_raft_shoves - sh0), double(sp));
            check(moved > 1.0f && top_sp <= g_pieces[rt].vessel.push_speed + 0.05f && sp < 0.1f, buf);
        }
        // CARRIED: stood on its deck while it glides and turns, the
        // body goes with it.
        {
            g_physics.set_character_held(false);
            engine::build::Raft* rc = g_rafts.find(id);
            float lo2[3], hi2[3];
            g_rafts.hull_box(*rc, lo2, hi2);
            const float on[3] = {0.0f, hi2[1] + 0.06f, 0.3f};
            float p[3];
            g_rafts.to_world(*rc, on, p);
            g_physics.place_character(p[0], p[1], p[2]);
            for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
            for (int i = 0; i < 60; ++i) frame(false);
            rc = g_rafts.find(id);
            const float lx0 = g_feet[0] - rc->pos[0], lz0 = g_feet[2] - rc->pos[2];
            const float px0 = rc->pos[0], pz0 = rc->pos[2], yaw0 = rc->yaw;
            const uint64_t c0 = g_raft_carried;
            for (int i = 0; i < 120; ++i) {
                rc = g_rafts.find(id);
                rc->vel[0] = fw[0] * 1.2f;     // gliding, as after a shove
                rc->vel[1] = fw[1] * 1.2f;
                rc->yaw_rate = 0.3f;           // and turning
                frame(false);
            }
            rc = g_rafts.find(id);
            const float moved = std::sqrt((rc->pos[0] - px0) * (rc->pos[0] - px0) + (rc->pos[2] - pz0) * (rc->pos[2] - pz0));
            // Where the feet should be: their offset from the middle,
            // turned with the deck.
            const float dy = rc->yaw - yaw0, cc = std::cos(dy), ss = std::sin(dy);
            const float ex = rc->pos[0] + lx0 * cc + lz0 * ss, ez = rc->pos[2] - lx0 * ss + lz0 * cc;
            const float miss = std::sqrt((g_feet[0] - ex) * (g_feet[0] - ex) + (g_feet[2] - ez) * (g_feet[2] - ez));
            std::snprintf(buf, sizeof buf, "stood on its deck while it glides %.1f m and turns %.0f deg: carried %llu frames, the feet %.2f m from "
                          "where the deck took them, %.2f m over it",
                          double(moved), double(dy * 57.2958f), static_cast<unsigned long long>(g_raft_carried - c0), double(miss),
                          double(g_feet[1] - (rc->pos[1] + hi2[1])));
            check(moved > 2.0f && miss < 0.25f && g_raft_carried - c0 > 100 && std::fabs(g_feet[1] - (rc->pos[1] + hi2[1])) < 0.25f, buf);
        }
        // LANDED ON: the player dropped 2 m onto the deck by a corner,
        // through the window's own frame -- the fall's momentum heaves it
        // down and rocks it, the water under it is pressed (a ring of
        // ripples), and standing there it floats lower and leans their way.
        {
            engine::build::Raft* rc = g_rafts.find(id);
            rc->vel[0] = rc->vel[1] = 0.0f;
            rc->yaw_rate = 0.0f;
            g_physics.place_character(rc->pos[0] + 30.0f, rc->pos[1] + 30.0f, rc->pos[2]);   // well off it
            for (int i = 0; i < 180; ++i) frame(false);   // still water under it
            rc = g_rafts.find(id);
            float lo2[3], hi2[3];
            g_rafts.hull_box(*rc, lo2, hi2);
            const float y0 = rc->pos[1], roll0 = rc->roll, pitch0 = rc->pitch;
            const float on[3] = {0.7f, hi2[1] + 2.0f, 0.8f};   // over the +x rail, forward
            float p[3];
            g_rafts.to_world(*rc, on, p);
            g_physics.place_character(p[0], p[1], p[2]);
            for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
            const uint64_t l0 = g_raft_landings;
            int guard = 0;
            while (g_raft_landings == l0 && guard++ < 120) frame(false);
            float dip = 0.0f, rock = 0.0f, nod = 0.0f;
            const size_t once = g_once_wake_sources.size() + g_wake_sources.size();
            bool rippled = false;
            for (const engine::Wakes::Source& s : g_wake_sources) if (s.impulse_m > 0.0f && s.along > 1.0f) rippled = true;
            for (const engine::Wakes::Source& s : g_once_wake_sources) if (s.impulse_m > 0.0f && s.along > 1.0f) rippled = true;
            (void)once;
            for (int i = 0; i < 150; ++i) {
                frame(false);
                rc = g_rafts.find(id);
                dip = (std::max)(dip, y0 - rc->pos[1]);
                rock = (std::max)(rock, std::fabs(rc->roll - roll0));
                nod = (std::max)(nod, std::fabs(rc->pitch - pitch0));
            }
            for (int i = 0; i < 300; ++i) frame(false);   // it settles under them
            double sy = 0, sr = 0, sp2 = 0;
            for (int i = 0; i < 60; ++i) {
                frame(false);
                rc = g_rafts.find(id);
                sy += rc->pos[1] - y0; sr += rc->roll - roll0; sp2 += rc->pitch - pitch0;
            }
            sy /= 60; sr /= 60; sp2 /= 60;
            // What they weigh on it, at rest: kDeckKg over the waterplane,
            // and its moment over the second moments (Rafts::step_one).
            const engine::build::PieceDef& pd = g_rafts.def(*rc);
            float lx = 0.0f, lz = 0.0f;
            {
                const float sy2 = std::sin(rc->yaw), cy2 = std::cos(rc->yaw);
                const float dx = g_feet[0] - rc->pos[0], dz = g_feet[2] - rc->pos[2];
                lx = dx * cy2 - dz * sy2;
                lz = dx * sy2 + dz * cy2;
            }
            const float want_y = -kDeckKg / (1000.0f * pd.w * pd.h);
            const float want_r = -kDeckKg * lx / (1000.0f * pd.h * pd.w * pd.w * pd.w / 12.0f);
            std::snprintf(buf, sizeof buf, "dropped 2 m onto its deck by a corner: %llu landing of %.0f N s; it heaves %.3f m down "
                          "and rocks %.1f deg (pitches %.1f), the water pressed under it %s; standing there it floats "
                          "%.3f m lower (%.3f wanted) and leans %.2f deg their way (%.2f wanted)",
                          static_cast<unsigned long long>(g_raft_landings - l0), double(g_raft_landing_j), double(dip),
                          double(rock * 57.2958f), double(nod * 57.2958f), rippled ? "yes" : "NO", sy, double(want_y),
                          sr * 57.2958, double(want_r * 57.2958f));
            check(g_raft_landings - l0 == 1 && g_raft_landing_j > 300.0f && dip > 0.03f && rock > 0.05f && rippled &&
                      std::fabs(sy - want_y) < 0.5 * std::fabs(want_y) + 0.004 &&
                      std::fabs(sr - want_r) < 0.5 * std::fabs(want_r) + 0.003,
                  buf);
        }
        g_rafts.remove(id);
        // AGROUND IT RUBS: the same shove on a raft run onto a beach
        // and on one afloat.
        {
            const float back = yaw_m + kPiF;
            const float at[3] = {best.a[0] + U[0] * (off_shore + 15.0f), sea, best.a[1] + U[1] * (off_shore + 15.0f)};
            const uint32_t g1 = g_rafts.add(rt, at, back);
            g_rafts.board(g1);
            g_rafts.find(g1)->ladder = 1;
            // Paddled up onto the beach, slowly. It rams and stops a hair
            // short (the step that would have touched is undone), touching
            // one hull point or none as the waves have it at that moment --
            // so it is then eased up the beach a few centimetres at a time
            // until it is aground, which is what is being tested.
            sim(30.0f, nullptr);
            for (int q = 0; q < 60 && g_rafts.find(g1)->contacts == 0; ++q) {
                engine::build::Raft* rq = g_rafts.find(g1);
                rq->pos[0] -= U[0] * 0.03f;
                rq->pos[2] -= U[1] * 0.03f;
                sim(1.0f / 60.0f, nullptr);
            }
            g_rafts.leave();
            const engine::build::Raft* rg = g_rafts.find(g1);
            const int aground = rg->contacts;
            const float gx = rg->pos[0], gz = rg->pos[2];
            // Shoved back out to sea: seaward is +U.
            const float shove[2] = {U[0] * 800.0f, U[1] * 800.0f};
            sim(3.0f, [&] { g_rafts.push(g1, shove); });
            rg = g_rafts.find(g1);
            const float off = (rg->pos[0] - gx) * U[0] + (rg->pos[2] - gz) * U[1];
            const uint32_t g2 = g_rafts.add(rt, mid, yaw_m);
            const float mx = g_rafts.find(g2)->pos[0], mz = g_rafts.find(g2)->pos[2];
            sim(3.0f, [&] { g_rafts.push(g2, shove); });
            const engine::build::Raft* ra = g_rafts.find(g2);
            const float afloat = (ra->pos[0] - mx) * U[0] + (ra->pos[2] - mz) * U[1];
            std::snprintf(buf, sizeof buf, "aground (%d of 13 hull points) a 3 s shove moves it %.2f m off the beach; afloat, %.2f m",
                          aground, double(off), double(afloat));
            check(aground > 0 && off > 0.2f && off < afloat, buf);
            g_rafts.remove(g1);
            g_rafts.remove(g2);
        }
    }

    // --- H. sunk under the passenger ----------------------------------------------
    std::fprintf(f, "\nH. sunk under the passenger\n");
    {
        const uint32_t id = g_rafts.add(rt, mid, yaw_m);
        g_rafts.board(id);
        raft_hold_passenger();
        g_physics.place_character(g_feet[0], g_feet[1], g_feet[2]);
        for (int i = 0; i < 30; ++i) frame(false);
        const std::vector<std::pair<int, int>> bag = bag_of();
        const uint64_t sunk0 = g_raft_sunk;
        raft_take_blow(id, 9999.0f);
        const bool thrown = !raft_aboard();
        for (int i = 0; i < 240; ++i) frame(false);
        const std::vector<std::pair<int, int>> now = bag_of();
        std::snprintf(buf, sizeof buf, "at zero health: thrown off %s, gone under %s, the passenger %s, the inventory %s",
                      thrown ? "yes" : "no", (g_rafts.find(id) == nullptr && g_raft_sunk == sunk0 + 1) ? "yes" : "no",
                      g_physics.medium() == engine::Medium::Swimming ? "swimming" : "NOT swimming", now == bag ? "intact" : "CHANGED");
        check(thrown && g_rafts.find(id) == nullptr && g_raft_sunk == sunk0 + 1 &&
              g_physics.medium() == engine::Medium::Swimming && now == bag && !g_physics.character_held(), buf);
    }
    return finish();
}
