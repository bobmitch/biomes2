int run_ship_test(const engine::TestRun&) {
    // --ship-test: the HOLKAS (pieces.json `holkas`), a ten-metre Greek
    // merchantman on the vessel layer (engine/build/raft.h). A the row,
    // its parts, its colliders, its scans and its stand-in recipe; B the
    // open water the trials sail in; C sailing -- each trial's steady
    // speed against the speed the vessel's own arithmetic predicts
    // (Rafts::steady_speed), the sail ladder, the oars and the helm; D
    // the waves -- the ship and a raft side by side in ONE storm, so the
    // sea is the same sea; E aboard her at sea -- standing on her stern
    // deck, walking the gangway forward past the mast and up onto the
    // foredeck, and leaning on the bulwark, while she pitches and makes
    // way; F a save and a load; and stills. build/ship_test.txt, exit
    // code = failures.
    // BIOMES_SHIP_BOW_ONLY skips to section I, the water her bow throws:
    // "launch" section J, a vessel dropped in, alone; "measure" its numbers alone and "look" its pictures alone ("breeze" one
    // of them in a strong wind short of a storm), each to a
    // report of its own so the two can run at once; anything else both.
    const char* bow_env = std::getenv("BIOMES_SHIP_BOW_ONLY");
    const bool bow_only = bow_env != nullptr;
    const std::string bow_part = bow_env ? bow_env : "";
    const std::string report = bow_part == "measure" ? "build/ship_test_bow_measure.txt"
                             : bow_part == "look" ? "build/ship_test_bow_look.txt"
                             : bow_part == "breeze" ? "build/ship_test_bow_breeze.txt" : "build/ship_test.txt";
    std::remove(report.c_str());
    FILE* f = std::fopen(report.c_str(), "w");
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    char buf[700];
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
    // A frame of the game as the window runs it, the walk asked for in
    // world x and z.
    auto frame = [&](bool draw, float vx, float vz) {
        T += dt;
        raft_frame(dt);
        step_window_physics(dt, float(T), vx, vz, false, 0.0f);
        update_character(dt, float(T), vx, vz);
        publish_character();
        if (draw) render();
    };
    auto sim = [&](float secs, const std::function<void()>& each) {
        const int n = int(secs / dt + 0.5f);
        for (int i = 0; i < n; ++i) {
            T += dt;
            sync_sea(float(T));
            g_rafts.step(dt);
            g_rafts.rams().clear();
            g_rafts.thrown().clear();
            g_rafts.sunk().clear();
            if (each) each();
        }
    };
    auto wind = [&](float mps, float dx, float dz) {
        float h = std::atan2(dz, dx);
        if (h < 0.0f) h += 2.0f * kPiF;
        g_world.weather().set_wind(mps);
        g_world.weather().set_heading(h);
        g_world.weather().set_swell(0.0f);
        sync_sea(float(T));
    };
    auto finish = [&]() {
        std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return fails;
    };
    // The point in model space a world point is at, for the vessel `r`.
    auto to_model = [&](const engine::build::Raft& r, const float w[3], float m[3]) {
        float q[4];
        g_rafts.rotation(r, q);
        const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
        const float rel[3] = {w[0] - r.pos[0], w[1] - r.pos[1], w[2] - r.pos[2]};
        const float t[3] = {2.0f * (qi[1] * rel[2] - qi[2] * rel[1]), 2.0f * (qi[2] * rel[0] - qi[0] * rel[2]),
                            2.0f * (qi[0] * rel[1] - qi[1] * rel[0])};
        m[0] = rel[0] + qi[3] * t[0] + (qi[1] * t[2] - qi[2] * t[1]);
        m[1] = rel[1] + qi[3] * t[1] + (qi[2] * t[0] - qi[0] * t[2]);
        m[2] = rel[2] + qi[3] * t[2] + (qi[0] * t[1] - qi[1] * t[0]);
    };

    // --- A. the row ------------------------------------------------------
    std::fprintf(f, "A. the row, its parts, its colliders, its scans, its recipe\n");
    const int st = g_build_ok ? g_pieces.find("holkas") : -1;
    const int rt = g_build_ok ? g_pieces.find("raft") : -1;
    check(st >= 0 && g_pieces[st].is_vessel() && g_pieces[st].vessel.form == engine::build::VesselForm::Holkas &&
              g_pieces[st].place == engine::build::PieceDef::PlaceMode::Water,
          "pieces.json has a holkas: a vessel of the planked form, placed on water");
    if (st < 0 || rt < 0) return finish();
    const engine::build::PieceDef& D = g_pieces[st];
    const engine::build::HolkasLines H(D.w, D.h);
    {
        bool ok = g_pieces.valid(D.hull_type) && g_pieces[D.hull_type].vessel_part == engine::build::PieceDef::VesselPart::Hull;
        for (int l = 0; l < 4; ++l)
            for (int fi = 0; fi < engine::build::PieceDef::kRigFills; ++fi)
                ok = ok && g_pieces.valid(D.rig_types[l][fi]) && !g_pieces[D.rig_types[l][fi]].draw_idx.empty();
        std::snprintf(buf, sizeof buf, "drawn in parts: the whole %zu triangles, the hull %zu, the rig stowed %zu and full and taut %zu",
                      D.draw_idx.size() / 3, g_pieces[D.hull_type].draw_idx.size() / 3,
                      g_pieces[D.rig_types[0][0]].draw_idx.size() / 3,
                      g_pieces[D.rig_types[3][engine::build::PieceDef::kRigFills - 1]].draw_idx.size() / 3);
        check(ok && g_pieces[D.hull_type].draw_idx.size() / 3 > 20000, buf);
        std::snprintf(buf, sizeof buf, "the lines: %.1f m from sternpost to stem, %.2f m beam, %.2f m draft, %.2f m freeboard, "
                      "a girth of %.2f m amidships, the mast stepped %.2f m forward of the middle",
                      double(H.z_bow - H.z_stern), double(2.0f * H.half_breadth(0.0f)), double(H.keel(0.0f)),
                      double(H.sheer(0.0f)), double(H.girth()), double(D.vessel.mast_z));
        check(std::fabs(2.0f * H.half_breadth(0.0f) - D.w) < 0.01f && std::fabs(H.keel(0.0f) - D.vessel.draft_m) < 0.05f &&
                  std::fabs(D.vessel.mast_z - H.mast_z) < 1e-4f && H.half_breadth(1.0f) == 0.0f,
              buf);
        // EVERY COLLIDER IS IN THE HULL: the floor and decks' corners
        // inside the planking at their tops, the bulwarks' tops at the
        // sheer, all within the hull's ends.
        const std::vector<engine::build::VesselBox>& B = D.vessel_boxes;
        int bad = 0, floors = 0, rails = 0;
        for (const engine::build::VesselBox& b : B) {
            const float top = b.c[1] + b.h[1];
            if (b.yaw != 0.0f) {
                ++rails;
                const float s = H.s_of(b.c[2]);
                if (top > H.sheer(s) + 0.25f || top < H.sheer(s) - 0.25f) ++bad;
                continue;
            }
            if (std::fabs(top - H.floor_y) < 1e-3f || std::fabs(top - H.deck_y) < 1e-3f) {
                ++floors;
                for (int c = 0; c < 4; ++c) {
                    const float x = b.c[0] + ((c & 1) ? b.h[0] : -b.h[0]);
                    const float z = b.c[2] + ((c & 2) ? b.h[2] : -b.h[2]);
                    if (std::fabs(x) > H.inner_half_breadth(z, top) + 0.02f || z < H.z_stern || z > H.z_bow) ++bad;
                }
            }
        }
        std::snprintf(buf, sizeof buf, "%zu colliders: %d floors and decks, %d lengths of bulwark, and the cargo and the mast; %d out of the hull",
                      B.size(), floors, rails, bad);
        check(floors >= 8 && rails >= 20 && bad == 0, buf);
        std::snprintf(buf, sizeof buf, "her scans: timber %s, sail %s, hull %s, rope %s, deck %s, cargo %s",
                      D.scan_primary.c_str(), D.scan_secondary.c_str(), D.scan_detail.c_str(), D.scan_detail_b.c_str(),
                      D.scan_extra.c_str(), D.scan_extra_b.c_str());
        check(D.scan_primary == "Wood059" && D.scan_secondary == "Fabric001" && D.scan_detail == "Planks023A" &&
                  D.scan_detail_b == "Rope001" && D.scan_extra == "Planks039" && D.scan_extra_b == "Clay002",
              buf);
        const int rr = g_recipes.find("holkas");
        int w = 0;
        if (rr >= 0)
            for (const auto& c : g_recipes[rr].cost)
                if (c.item == "wood") w = c.count;
        std::snprintf(buf, sizeof buf, "the stand-in recipe: %d wood at a workbench, nothing else", w);
        check(rr >= 0 && g_recipes[rr].station == "workbench" && w == 1 && g_recipes[rr].cost.size() == 1, buf);
    }

    // --- B. open water -----------------------------------------------------
    std::fprintf(f, "\nB. open water\n");
    float mid[3] = {0.0f, sea, 0.0f};
    {
        bool got = false;
        for (float rr = 200.0f; rr < 4000.0f && !got; rr += 100.0f)
            for (int bi = 0; bi < 36 && !got; ++bi) {
                const float ang = 2.0f * kPiF * float(bi) / 36.0f;
                const float cx = g_spawn.x + std::sin(ang) * rr, cz = g_spawn.z + std::cos(ang) * rr;
                bool ok = true;
                for (int q = 0; q < 16 && ok; ++q)
                    for (float d = 0.0f; d <= 300.0f && ok; d += 25.0f) {
                        const float qa = 2.0f * kPiF * float(q) / 16.0f;
                        if (wg.height(cx + std::sin(qa) * d, cz + std::cos(qa) * d) > sea - 3.0f) ok = false;
                    }
                if (ok) { mid[0] = cx; mid[2] = cz; got = true; }
            }
        std::snprintf(buf, sizeof buf, "open water 300 m round (%.0f, %.0f), 3 m deep and more", double(mid[0]), double(mid[2]));
        check(got, buf);
    }
    const float yaw_m = 0.6f;
    const float fw[2] = {std::sin(yaw_m), std::cos(yaw_m)};
    const float rt2[2] = {std::cos(yaw_m), -std::sin(yaw_m)};   // model +x
    g_rafts.set_world(
        raft_water_y,
        [](float, float, float out[2]) {
            const engine::WeatherState& w = g_world.weather_state();
            out[0] = w.wind_dir[0] * w.wind_speed;
            out[1] = w.wind_dir[1] * w.wind_speed;
        },
        [](float x, float y, float z) { return g_world.edited_density(x, y, z) > 0.0f; },
        [](float x, float z, float from_y) { return g_world.ground_below(x, z, from_y); });

    // --- C. sailing ----------------------------------------------------------
    // BIOMES_SHIP_WAKE_ONLY=1 skips C to F: the wake section alone, for tuning it.
    const bool wake_only = bow_only || std::getenv("BIOMES_SHIP_WAKE_ONLY") != nullptr;
    std::fprintf(f, "\nC. sailing (the mean wind; each trial a ship alone, piloted)\n");
    auto fwd_speed = [&](uint32_t id) {
        const engine::build::Raft* r = g_rafts.find(id);
        return r ? r->vel[0] * std::sin(r->yaw) + r->vel[1] * std::cos(r->yaw) : 0.0f;
    };
    auto run = [&](int ladder, float secs) {
        const uint32_t id = g_rafts.add(st, mid, yaw_m);
        g_rafts.board(id);
        g_rafts.find(id)->ladder = ladder;
        double sum = 0.0;
        int n = 0;
        float tt = 0.0f;
        sim(secs, [&] { tt += dt; if (tt > secs - 12.0f) { sum += fwd_speed(id); ++n; } });
        g_rafts.remove(id);
        return n ? float(sum / n) : 0.0f;
    };
    // The wind FROM `off` radians off the bow, blowing at `mps`.
    auto wind_from = [&](float mps, float off_deg) {
        const float a = off_deg * kPiF / 180.0f;
        // From ahead is blowing towards -fw; from the starboard beam (-x
        // in the model) is blowing towards +x.
        const float dx = -std::cos(a) * fw[0] + std::sin(a) * rt2[0];
        const float dz = -std::cos(a) * fw[1] + std::sin(a) * rt2[1];
        wind(mps, dx, dz);
    };
    if (!wake_only) {
        struct Trial { float wind, off; int ladder; };
        const Trial trials[] = {{6.0f, 90.0f, 4}, {6.0f, 120.0f, 4}, {6.0f, 180.0f, 4}, {6.0f, 60.0f, 4},
                                {12.0f, 90.0f, 4}, {6.0f, 90.0f, 2}, {6.0f, 90.0f, 3}};
        float got_beam = 0.0f;
        for (const Trial& t : trials) {
            wind_from(t.wind, t.off);
            const float sp = run(t.ladder, 60.0f);
            const float share = D.vessel.sail_levels[t.ladder - 1];
            const float want = engine::build::Rafts::steady_speed(D.vessel, t.wind, t.off * kPiF / 180.0f, share);
            std::snprintf(buf, sizeof buf, "%2.0f m/s of wind %3.0f deg off the bow, %s: %.2f m/s, the arithmetic says %.2f",
                          double(t.wind), double(t.off), raft_ladder_name(t.ladder), double(sp), double(want));
            check(std::fabs(sp - want) < 0.12f * want + 0.15f, buf);
            if (t.wind == 6.0f && t.off == 90.0f && t.ladder == 4) got_beam = sp;
        }
        // THE GAUGE, in light air, where her own way outruns the wind: she
        // is sailing, so it must not say "in irons", and her sail is filled
        // by the wind that drives her. And the ring is the same both ways.
        {
            wind_from(1.5f, 115.0f);
            const uint32_t id = g_rafts.add(st, mid, yaw_m);
            g_rafts.board(id);
            g_rafts.find(id)->ladder = 4;
            sim(20.0f, nullptr);
            const engine::ui::RaftView v = raft_view();
            std::snprintf(buf, sizeof buf, "light air (1.5 m/s) on the quarter: %.2f m/s and the gauge says %s, %.0f%% of her best, "
                          "the sail %.0f%% full, the yard %.0f deg off square", double(v.speed), v.point.c_str(),
                          double(v.best_share * 100.0f), double(g_rafts.find(id)->fill * 100.0f), double(v.brace_deg));
            check(v.speed > 4.0f && v.point == "broad reach" && v.best_share > 0.95f && g_rafts.find(id)->fill > 0.05f, buf);
            g_rafts.remove(id);
            float worst = 0.0f;
            for (const int ty : {st, rt})
                for (int k = 3; k < 180; k += 5) {   // clear of the no-go edge's own step
                    const float a = float(k) * kPiF / 180.0f;
                    const engine::build::VesselDef& V = g_pieces[ty].vessel;
                    worst = (std::max)(worst, std::fabs(engine::build::Rafts::steady_speed(V, 6.0f, a, 1.0f) -
                                                        engine::build::Rafts::steady_speed(V, 6.0f, 2.0f * kPiF - a, 1.0f)));
                }
            std::snprintf(buf, sizeof buf, "the wind from port is worth what it is from starboard, asked all the way round: %.4f m/s apart at worst", double(worst));
            check(worst < 0.01f, buf);
            ensure_explored();
            check(g_map_tuning.icon(g_pieces[st].vessel.gauge_icon) && g_map_tuning.icon(g_pieces[rt].vessel.gauge_icon) &&
                  g_pieces[st].vessel.gauge_icon != g_pieces[rt].vessel.gauge_icon, "each vessel has a gauge icon of her own in map.json");
        }
        const float raft_beam = engine::build::Rafts::steady_speed(g_pieces[rt].vessel, 6.0f, 0.5f * kPiF, 1.0f);
        std::snprintf(buf, sizeof buf, "faster than the raft on the same beam reach: %.2f m/s against its %.2f", double(got_beam),
                      double(raft_beam));
        check(got_beam > raft_beam, buf);
        wind_from(6.0f, 40.0f);
        const float dead = run(4, 40.0f);
        std::snprintf(buf, sizeof buf, "40 degrees off the wind she makes no way: %.2f m/s", double(dead));
        check(dead < 0.3f, buf);
        wind(0.0f, fw[0], fw[1]);
        const float oars = run(1, 70.0f);
        const float back = run(-1, 70.0f);
        std::snprintf(buf, sizeof buf, "in a calm, the oars: %.2f m/s ahead, %.2f astern (paddle_speed %.1f, %.1f)", double(oars),
                      double(back), double(D.vessel.paddle_speed), double(D.vessel.paddle_back_speed));
        check(std::fabs(oars - D.vessel.paddle_speed) < 0.1f && std::fabs(back + D.vessel.paddle_back_speed) < 0.1f, buf);
        // THE HELM: full starboard at a beam reach, she turns -- slowly.
        wind_from(6.0f, 90.0f);
        const uint32_t id = g_rafts.add(st, mid, yaw_m);
        g_rafts.board(id);
        g_rafts.find(id)->ladder = 4;
        sim(25.0f, nullptr);
        g_rafts.steer(1.0f);
        const float y0 = g_rafts.find(id)->yaw;
        sim(10.0f, [&] { g_rafts.steer(1.0f); });
        const float rate = (g_rafts.find(id)->yaw - y0) / 10.0f;
        std::snprintf(buf, sizeof buf, "full starboard helm under way: %.3f rad/s, to starboard (negative), at most %.2f", double(rate),
                      double(D.vessel.turn_max));
        check(rate < -0.05f && rate >= -D.vessel.turn_max - 0.01f, buf);
        g_rafts.remove(id);
        g_rafts.leave();
    }

    // --- D. the waves ----------------------------------------------------------
    std::fprintf(f, "\nD. the waves: the ship and a raft side by side in one sea\n");
    if (!wake_only) {
        struct Ride { float heave = 0.0f, worst = 0.0f, rms = 0.0f, pitch = 0.0f, roll = 0.0f, gap = 0.0f; };
        auto ride2 = [&](float storm, float swell, Ride& ship, Ride& raft) {
            if (storm >= 0.0f) g_world.set_sea_state(storm);
            else g_world.weather().set_wind(0.0f);
            g_world.weather().set_swell(swell);
            sync_sea(float(T));
            const uint32_t a = g_rafts.add(st, mid, yaw_m);
            const float m2[3] = {mid[0] + rt2[0] * 25.0f, sea, mid[2] + rt2[1] * 25.0f};
            const uint32_t b = g_rafts.add(rt, m2, yaw_m);
            g_rafts.leave();
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            double sp[2] = {0, 0}, sr[2] = {0, 0}, sg[2] = {0, 0};
            Ride* o[2] = {&ship, &raft};
            const uint32_t ids[2] = {a, b};
            int n = 0;
            sim(20.0f, nullptr);
            sim(60.0f, [&] {
                for (int k = 0; k < 2; ++k) {
                    const engine::build::Raft* r = g_rafts.find(ids[k]);
                    lo[k] = (std::min)(lo[k], r->pos[1]);
                    hi[k] = (std::max)(hi[k], r->pos[1]);
                    o[k]->worst = (std::max)(o[k]->worst, (std::max)(std::fabs(r->pitch), std::fabs(r->roll)));
                    sp[k] += double(r->pitch) * r->pitch;
                    sr[k] += double(r->roll) * r->roll;
                    sg[k] += std::fabs(double(r->pos[1] - raft_water_y(r->pos[0], r->pos[2])));
                }
                ++n;
            });
            for (int k = 0; k < 2; ++k) {
                o[k]->heave = hi[k] - lo[k];
                o[k]->pitch = float(std::sqrt(sp[k] / n)) * 57.2958f;
                o[k]->roll = float(std::sqrt(sr[k] / n)) * 57.2958f;
                o[k]->rms = float(std::sqrt((sp[k] + sr[k]) / (2.0 * n))) * 57.2958f;
                o[k]->worst *= 57.2958f;
                o[k]->gap = float(sg[k] / n);
                g_rafts.remove(ids[k]);
            }
        };
        Ride s, r;
        ride2(0.92f, 3.0f, s, r);
        std::snprintf(buf, sizeof buf, "a storm (dial 0.92, 3 m swell): the ship heaves %.2f m, pitches %.1f and rolls %.1f deg rms "
                      "(worst %.1f, clamp %.0f), %.2f m off the water; the raft beside her heaves %.2f m, pitches %.1f, rolls %.1f",
                      double(s.heave), double(s.pitch), double(s.roll), double(s.worst), double(D.vessel.max_tilt_deg),
                      double(s.gap), double(r.heave), double(r.pitch), double(r.roll));
        check(s.heave > 0.5f && s.rms > 0.5f && s.worst <= D.vessel.max_tilt_deg + 0.01f && s.rms < r.rms, buf);
        Ride c, cr;
        ride2(-1.0f, 0.0f, c, cr);
        std::snprintf(buf, sizeof buf, "a flat calm: the ship heaves %.3f m and tilts %.2f deg rms", double(c.heave), double(c.rms));
        check(c.heave < 0.1f && c.rms < 0.5f, buf);
        Ride w, wr;
        ride2(0.4f, 1.2f, w, wr);
        std::snprintf(buf, sizeof buf, "a fresh breeze and a 1.2 m swell: the ship pitches %.1f deg rms and rolls %.1f, the raft %.1f and %.1f",
                      double(w.pitch), double(w.roll), double(wr.pitch), double(wr.roll));
        check(w.rms > 0.05f && w.rms < wr.rms, buf);
        g_world.weather().set_swell(0.0f);
    }

    // --- E. aboard her at sea --------------------------------------------------
    std::fprintf(f, "\nE. aboard her at sea: the stern deck, the gangway, the foredeck, the bulwark\n");
    uint32_t ship = 0;
    if (!wake_only) {
        g_world.set_sea_state(0.35f);
        g_world.weather().set_swell(1.0f);
        wind_from(6.0f, 90.0f);
        ship = g_rafts.add(st, mid, yaw_m);
        g_feet[0] = mid[0]; g_feet[1] = sea + 1.0f; g_feet[2] = mid[2];
        raft_board(ship);
        for (int i = 0; i < 120; ++i) frame(false, 0.0f, 0.0f);
        check(raft_aboard() && raft_aboard()->id == ship && g_physics.character_held(), "boarded: held at the helm");
        g_rafts.find(ship)->ladder = 4;
        for (int i = 0; i < 60 * 20; ++i) frame(false, 0.0f, 0.0f);
        const float way = fwd_speed(ship);
        std::snprintf(buf, sizeof buf, "under full sail on a beam reach, through the frames: %.2f m/s", double(way));
        check(way > 2.0f, buf);
        // Up off the helm, onto her stern deck.
        raft_stand();
        // NOBODY AT THE HELM, she would round up and stop (an empty
        // vessel holds her place). The way is kept for the test, as a
        // second hand at the helm would keep it: what is measured is the
        // deck under a body while she moves.
        const float keep = way;
        auto hold_way = [&]() {
            engine::build::Raft* r = g_rafts.find(ship);
            if (!r) return;
            const float f2[2] = {std::sin(r->yaw), std::cos(r->yaw)};
            r->vel[0] = f2[0] * keep;
            r->vel[1] = f2[1] * keep;
        };
        int wet = 0, low = 0;
        auto watch = [&]() {
            const engine::build::Raft* r = g_rafts.find(ship);
            float m[3];
            to_model(*r, g_feet, m);
            if (g_physics.medium() != engine::Medium::Dry) ++wet;
            if (m[1] < H.floor_y - 0.3f) ++low;
            return r;
        };
        for (int i = 0; i < 120; ++i) { hold_way(); frame(false, 0.0f, 0.0f); watch(); }
        {
            const engine::build::Raft* r = g_rafts.find(ship);
            float m[3];
            to_model(*r, g_feet, m);
            std::snprintf(buf, sizeof buf, "Space stands up on her stern deck: the feet at model (%.2f, %.2f, %.2f), the deck at %.2f",
                          double(m[0]), double(m[1]), double(m[2]), double(H.deck_y));
            check(!raft_aboard() && !g_physics.character_held() && std::fabs(m[1] - H.deck_y) < 0.2f && m[2] < H.z_aft_deck, buf);
            g_camera.yaw = r->yaw + 2.6f;
            g_camera.pitch = -0.28f;
            for (int i = 0; i < 12; ++i) { place_walk_camera(dt); hold_way(); frame(true, 0.0f, 0.0f); }
            still("build/ship_deck.bmp");
        }
        // To the gangway: the middle of the deck, clear of the cargo's rows.
        {
            const engine::build::Raft* r = g_rafts.find(ship);
            const float at[3] = {0.0f, H.deck_y + 0.05f, H.z_aft_deck - 0.6f};
            float p[3];
            g_rafts.to_world(*r, at, p);
            g_physics.place_character(p[0], p[1], p[2]);
            for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
            for (int i = 0; i < 30; ++i) { hold_way(); frame(false, 0.0f, 0.0f); }
        }
        // Walking forward along her length -- down off the stern deck,
        // past the mast and up onto the foredeck -- at a walk.
        float best_z = -1e9f, best_y = 0.0f;
        for (int i = 0; i < 60 * 8; ++i) {
            hold_way();
            const engine::build::Raft* r = g_rafts.find(ship);
            // The walk asked for is along her bow, as she heads now --
            // and towards her centreline, so the cargo's rows do not
            // steer it.
            float m[3];
            to_model(*r, g_feet, m);
            // Down the gangway's middle, and round the mast where the
            // cargo leaves room beside it.
            const float off = std::fabs(m[2] - H.mast_z);
            const float lane = -0.62f * (std::max)(0.0f, (std::min)(1.0f, 1.0f - (off - 0.45f) / 0.35f));
            const float side = -1.2f * (m[0] - lane);
            const float f2[2] = {std::sin(r->yaw), std::cos(r->yaw)};
            const float x2[2] = {std::cos(r->yaw), -std::sin(r->yaw)};
            const float sp = 1.4f;
            frame(false, sp * (f2[0] + side * x2[0]), sp * (f2[1] + side * x2[1]));
            watch();
            to_model(*g_rafts.find(ship), g_feet, m);
            if (m[2] > best_z) { best_z = m[2]; best_y = m[1]; }

        }
        {
            std::snprintf(buf, sizeof buf, "walked her length under way: forward to model z %.2f (the foredeck from %.2f), on it at %.2f "
                          "(its planking at %.2f)", double(best_z), double(H.z_fore_deck), double(best_y), double(H.deck_y));
            check(best_z > H.z_fore_deck + 0.3f && std::fabs(best_y - H.deck_y) < 0.2f, buf);
            const engine::build::Raft* r = g_rafts.find(ship);
            g_camera.yaw = r->yaw + 3.3f;
            g_camera.pitch = -0.3f;
            for (int i = 0; i < 12; ++i) { place_walk_camera(dt); hold_way(); frame(true, 0.0f, 0.0f); }
            still("build/ship_foredeck.bmp");
        }
        // Back into the hold beside the mast, where no cargo stands, and
        // running at her side: the bulwark keeps them in.
        {
            const engine::build::Raft* r = g_rafts.find(ship);
            const float at[3] = {0.45f, H.floor_y + 0.05f, H.mast_z};
            float p[3];
            g_rafts.to_world(*r, at, p);
            g_physics.place_character(p[0], p[1], p[2]);
            for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
            for (int i = 0; i < 30; ++i) { hold_way(); frame(false, 0.0f, 0.0f); }
            float worst = 0.0f;
            for (int i = 0; i < 60 * 4; ++i) {
                hold_way();
                const engine::build::Raft* rr = g_rafts.find(ship);
                // Towards her port side, across the gangway, behind the
                // cargo (model +x), at a jog: into the cargo and the rail.
                const float x2[2] = {std::cos(rr->yaw), -std::sin(rr->yaw)};
                frame(false, 4.0f * x2[0], 4.0f * x2[1]);
                watch();
                float m[3];
                to_model(*g_rafts.find(ship), g_feet, m);
                worst = (std::max)(worst, m[0]);
            }
            const float plank_in = H.inner_half_breadth(H.mast_z, H.floor_y + 0.5f);
            std::snprintf(buf, sizeof buf, "running at her side for 4 s: out to model x %.2f, against the bulwark (the planking's "
                          "inside at %.2f), and no further", double(worst), double(plank_in));
            check(worst < plank_in && worst > plank_in - 0.6f, buf);
        }
        std::snprintf(buf, sizeof buf, "aboard through it all, she pitching in a 1 m swell and making %.1f m/s: %d frames wet, %d below her floor",
                      double(keep), wet, low);
        check(wet == 0 && low == 0, buf);
    }

    // --- F. saved and loaded -----------------------------------------------------
    std::fprintf(f, "\nF. saved and loaded\n");
    if (!wake_only) {
        const engine::build::Raft* r = g_rafts.find(ship);
        const float x0 = r ? r->pos[0] : 0.0f, z0 = r ? r->pos[2] : 0.0f, y0 = r ? r->yaw : 0.0f;
        std::string err;
        const bool saved = g_rafts.save("build/ship_test_rafts.txt", g_world.ground().field_id(), err);
        g_rafts.clear();
        const bool loaded = g_rafts.load("build/ship_test_rafts.txt", g_world.ground().field_id(), err);
        const engine::build::Raft* back = g_rafts.list().empty() ? nullptr : &g_rafts.list()[0];
        std::snprintf(buf, sizeof buf, "through rafts.txt: %s, %s, back as a %s %.2f m from where she was",
                      saved ? "saved" : "NOT saved", loaded ? "loaded" : ("NOT loaded: " + err).c_str(),
                      back ? g_rafts.def(*back).id.c_str() : "nothing",
                      back ? double(std::sqrt((back->pos[0] - x0) * (back->pos[0] - x0) + (back->pos[2] - z0) * (back->pos[2] - z0))) : -1.0);
        check(saved && loaded && back && g_rafts.def(*back).vessel.form == engine::build::VesselForm::Holkas &&
                  std::fabs(back->yaw - y0) < 1e-3f, buf);
    }

    // --- H. her wake and her trim -------------------------------------------------
    // Across her speeds (the speed map): at the oars, and full sail on a
    // broad reach in light air, a breeze and a gale -- and the raft at its
    // best, for scale. The wakes are solved only while the sea draws, so
    // these frames render. Per run: her speed, trim and heave, the deepest
    // the field goes under her (raw: her dent in it) and the highest crest
    // astern of her (as her own physics reads it, her dent taken out).
    std::fprintf(f, "\nH. her wake and her trim, across her speeds\n");
    if (!bow_only) {
        struct Wk { float speed = 0, trim = 0, heave = 0, trough = 0, crest = 0, crest_at = 0, side = 0, gap = 0; };
        auto wake_run = [&](int type, float wmps, float from_deg, int ladder, float secs, const char* shot) {
            Wk o;
            g_rafts.clear();
            g_physics.set_character_held(false);
            g_world.set_sea_state(0.0f);
            wind_from(wmps, from_deg);
            g_world.weather().set_swell(0.0f);
            ship = g_rafts.add(type, mid, yaw_m);
            g_feet[0] = mid[0]; g_feet[1] = sea + 1.0f; g_feet[2] = mid[2];
            raft_board(ship);
            g_rafts.find(ship)->ladder = ladder;
            g_walk = false;
            double pitch = 0.0, heave = 0.0, gap = 0.0;
            int n = 0;
            const int frames = int(secs * 60.0f);
            for (int k = 0; k < frames; ++k) {
                const engine::build::Raft* r = g_rafts.find(ship);
                g_camera.x = r->pos[0] - std::sin(r->yaw) * 30.0f;
                g_camera.z = r->pos[2] - std::cos(r->yaw) * 30.0f;
                g_camera.y = r->pos[1] + 14.0f;
                g_camera.yaw = r->yaw;
                g_camera.pitch = -0.4f;
                T += dt;
                raft_frame(dt);
                water_frame(dt);
                sync_sea(float(T));
                render();
                if (k > frames - 60 * 8) {
                    pitch += r->pitch;
                    heave += r->pos[1] - sea;
                    // How far she sits from the sea's own surface at her middle (the wakes left out).
                    gap += std::fabs(r->pos[1] - (raft_water_y(r->pos[0], r->pos[2]) - g_rafts.def(*r).vessel.wake_ride * 0.0f));
                    ++n;
                }
            }
            const engine::build::Raft* r = g_rafts.find(ship);
            o.speed = fwd_speed(ship);
            o.trim = float(pitch / (n ? n : 1)) * 57.2958f;
            o.heave = float(heave / (n ? n : 1));
            o.gap = float(gap / (n ? n : 1));
            const float fx = std::sin(r->yaw), fz = std::cos(r->yaw);
            const float px = std::cos(r->yaw), pz = -std::sin(r->yaw);
            const engine::build::PieceDef& pd = g_rafts.def(*r);
            const float stern = pd.vessel.form == engine::build::VesselForm::Holkas ? engine::build::HolkasLines(pd.w, pd.h).z_stern
                                                                                      : -0.5f * pd.h;
            for (float d = -40.0f; d <= 16.0f; d += 0.5f) {
                const float x = r->pos[0] + fx * d, z = r->pos[2] + fz * d;
                float h, dx, dz;
                g_renderer.wakes().sample(x, z, h, dx, dz);
                if (d > stern && d < -stern) o.trough = (std::min)(o.trough, h);
                float h2 = 0.0f, ex, ez;
                wake_wave_at(x, z, engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, 0xFFFFFFFFu), h2, ex, ez);
                if (d < stern - 0.5f && h2 > o.crest) { o.crest = h2; o.crest_at = d; }
            }
            // ... and the diverging waves: the highest crest 6 to 20 m out
            // to her side, abreast of her stern and astern of it.
            for (float a = -20.0f; a <= stern; a += 1.0f)
                for (float b = 6.0f; b <= 20.0f; b += 1.0f) {
                    float h, dx, dz;
                    g_renderer.wakes().sample(r->pos[0] + fx * a + px * b, r->pos[2] + fz * a + pz * b, h, dx, dz);
                    o.side = (std::max)(o.side, h);
                }
            if (shot) {
                for (int k = 0; k < 60 * 2; ++k) {
                    const engine::build::Raft* rr = g_rafts.find(ship);
                    const float f0 = std::sin(rr->yaw), f1 = std::cos(rr->yaw);
                    const float s0 = -std::cos(rr->yaw), s1 = std::sin(rr->yaw);   // starboard, model -x
                    g_camera.x = rr->pos[0] - f0 * 10.0f + s0 * 14.0f;
                    g_camera.z = rr->pos[2] - f1 * 10.0f + s1 * 14.0f;
                    g_camera.y = rr->pos[1] + 10.0f;
                    g_camera.yaw = std::atan2(rr->pos[0] - f0 * 4.0f - g_camera.x, rr->pos[2] - f1 * 4.0f - g_camera.z);
                    g_camera.pitch = -0.5f;
                    T += dt; raft_frame(dt); water_frame(dt); render();
                }
                still(shot);
            }
            g_walk = true;
            return o;
        };
        struct Case { const char* what; int type; float wind, from; int ladder; const char* shot; };
        const Case cases[] = {{"the holkas at the oars, a calm", st, 0.5f, 120.0f, 1, nullptr},
                              {"the holkas, full sail, light air (1.5 m/s)", st, 1.5f, 115.0f, 4, nullptr},
                              {"the holkas, full sail, a breeze (6 m/s)", st, 6.0f, 115.0f, 4, "build/ship_wake_breeze.bmp"},
                              {"the holkas, half sail, 16 m/s on the quarter", st, 16.0f, 100.0f, 3, nullptr},
                              {"the holkas, full sail, a full gale (24 m/s)", st, 24.0f, 115.0f, 4, "build/ship_wake_quarter.bmp"},
                              {"the raft, full sail, a full gale (24 m/s)", rt, 24.0f, 115.0f, 4, "build/raft_wake_gale.bmp"}};
        float worst_trim = 0.0f;
        for (const Case& c : cases) {
            const Wk o = wake_run(c.type, c.wind, c.from, c.ladder, 30.0f, c.shot);
            std::snprintf(buf, sizeof buf, "%s: %.2f m/s, trim %+.1f deg (+ bow down), heave %+.2f m, %.2f m from the water at her "
                          "middle on average; under her %.2f m, astern a crest of %.2f m %.0f m from her middle, %.2f m to her side",
                          c.what, double(o.speed), double(o.trim), double(o.heave), double(o.gap), double(o.trough), double(o.crest),
                          double(o.crest_at), double(o.side));
            const engine::build::VesselDef& Vc = g_pieces[c.type].vessel;
            const float want = c.ladder == 1 ? Vc.paddle_speed : engine::build::Rafts::sail_target(Vc, c.wind, c.from, Vc.sail_levels[c.ladder - 1]);
            check(std::fabs(o.speed - want) < 0.08f * want + 0.1f, buf);
            // Her own wake's trim, where the sea is light enough that an 8 s
            // mean of her pitch is not the waves'.
            if (c.type == st && c.wind <= 6.0f) worst_trim = (std::max)(worst_trim, std::fabs(o.trim));
        }
        std::snprintf(buf, sizeof buf, "her own wake trims her less than 4 degrees, up to a breeze (the worst %.1f)", double(worst_trim));
        check(worst_trim < 4.0f, buf);
    }

    // --- J. launched: she falls in ------------------------------------------------------
    // Both vessels through Rafts::drop and the window's own frames: free fall to the
    // water, the plunge, the rings on the wakes' field off to one side, and at rest after.
    if (!bow_only || bow_part == "launch") {
        std::fprintf(f, "\nJ. launched from above the water\n");
        g_renderer.set_particle_readback(true);
        for (const int ty : {rt, st}) {
            const bool ship_ = ty == st;
            const std::string name = ship_ ? "ship" : "raft";
            const engine::build::PieceDef& pd = g_pieces[ty];
            g_rafts.clear();
            g_bow.clear();
            g_walk = false;
            g_physics.set_character_held(false);
            wind(0.5f, fw[0], fw[1]);
            auto go = [&](int frames) {
                for (int i = 0; i < frames; ++i) {
                    T += dt;
                    sync_sea(float(T));
                    raft_frame(dt);
                    water_frame(dt);
                    render();
                }
            };
            // Off to one side of where she goes in, as her builder stands.
            const float away = ship_ ? 11.0f : 6.0f;
            g_camera.x = mid[0] + rt2[0] * away - fw[0] * 0.5f * away;
            g_camera.z = mid[2] + rt2[1] * away - fw[1] * 0.5f * away;
            g_camera.y = sea + (ship_ ? 3.6f : 2.4f);
            g_camera.yaw = std::atan2(mid[0] - g_camera.x, mid[2] - g_camera.z);
            g_camera.pitch = -0.17f;
            go(90);
            const uint32_t id = g_rafts.add(ty, mid, yaw_m);
            g_rafts.drop(id);
            const float top = g_rafts.find(id)->pos[1] - sea;
            const uint64_t cards0 = g_launch_cards;
            const uint32_t heard0 = sound_posts("boat_launch"), slam0 = sound_posts("hull_splash");
            const float gx = mid[0] + rt2[0] * (0.5f * pd.w + 2.5f), gz = mid[2] + rt2[1] * (0.5f * pd.w + 2.5f);
            float fell = -1.0f, speed = 0.0f, low = 1e9f, ring = 0.0f;
            int shot = 0;
            const int at[5] = {12, 42, 66, 130, 220};
            for (int i = 0; i < 60 * 10; ++i) {
                go(1);
                const engine::build::Raft* r = g_rafts.find(id);
                for (const auto& p : g_rafts.plunges()) { fell = float(i + 1) * dt; speed = p.speed; }
                low = (std::min)(low, r->pos[1] - sea);
                float h = 0.0f, dx, dz;
                if (i < 240 && g_renderer.wakes().sample(gx, gz, h, dx, dz)) ring = (std::max)(ring, std::fabs(h));
                if (shot < 5 && i == at[shot]) {
                    g_renderer.set_post_dt_override(0.0f);
                    still(("build/launch_" + name + "_" + std::to_string(++shot) + ".bmp").c_str());
                    g_renderer.set_post_dt_override(-1.0f);
                }
            }
            const float want = std::sqrt(2.0f * pd.vessel.drop_m / 9.81f);
            std::snprintf(buf, sizeof buf, "the %s is let go %.2f m up and meets the water after %.2f s (%.2f falling free) at %.1f m/s", name.c_str(),
                          double(top), double(fell), double(want), double(speed));
            check(std::fabs(fell - want) < 0.06f && speed > 0.85f * 9.81f * want, buf);
            const engine::build::Raft* r = g_rafts.find(id);
            std::snprintf(buf, sizeof buf, "she plunges %.2f m under where she floats, and ten seconds on lies %.3f m from it, %.1f deg over, in one place",
                          double(-low), double(r->pos[1] - r->water_y), double((std::max)(std::fabs(r->pitch), std::fabs(r->roll)) * 57.3f));
            check(low < -0.1f && low > -0.9f && std::fabs(r->pos[1] - r->water_y) < 0.05f && std::fabs(r->pitch) < 0.03f && std::fabs(r->roll) < 0.03f &&
                  std::hypot(r->pos[0] - mid[0], r->pos[2] - mid[2]) < 0.05f && r->health == pd.health, buf);
            std::snprintf(buf, sizeof buf, "%llu cards of water thrown, and rings %.2f m high 2.5 m off her side", (unsigned long long)(g_launch_cards - cards0), double(ring));
            check(g_launch_cards > cards0 + 40 && ring > 0.06f && ring < 0.8f, buf);
            check(sound_posts("boat_launch") == heard0 + 1 && sound_posts("hull_splash") == slam0, "heard to go in, once");
        }
        g_renderer.set_particle_readback(false);
        g_rafts.clear();
        g_walk = true;
    }
    if (bow_part == "launch") return finish();

    // --- I. what her bow throws (bow_spray.h) --------------------------------------
    // The impact against the sea and her way: nothing in a calm but what
    // her stem turns, more in a storm than a breeze, and in one storm more
    // under way into it than lying to. Slams counted as the strength
    // rising through a half. Then the picture: the biggest slam of a run
    // into a storm, from her helm, at five moments of it.
    std::fprintf(f, "\nI. the water her bow throws\n");
    {
        struct Bow { float peak = 0, impact = 0, rise = 0, mean = 0, cut = 0, speed = 0; int slams = 0, bad = 0; };
        auto bow_run = [&](int type, float storm, float swell, float knots, float from_deg, float secs) {
            Bow o;
            g_rafts.clear();
            g_bow.clear();
            g_physics.set_character_held(false);
            if (storm < 0.0f) { g_world.weather().set_wind(0.5f); }
            else g_world.set_sea_state(storm);
            g_world.weather().set_swell(swell);
            sync_sea(float(T));
            // Her heading against the waves: they run with the wind.
            const engine::WeatherState& w = g_world.weather_state();
            const float into = std::atan2(-w.wind_dir[0], -w.wind_dir[1]) + from_deg * kPiF / 180.0f;
            const uint32_t id = g_rafts.add(type, mid, into);
            g_camera.x = mid[0]; g_camera.y = sea + 5.0f; g_camera.z = mid[2];
            float worst_prev = 0.0f;
            double sum = 0.0;
            int n = 0;
            sim(12.0f, nullptr);
            sim(secs, [&] {
                engine::build::Raft* r = g_rafts.find(id);
                // Held at the way asked for, round the same water.
                r->vel[0] = std::sin(r->yaw) * knots;
                r->vel[1] = std::cos(r->yaw) * knots;
                if (std::fabs(r->pos[0] - mid[0]) > 200.0f || std::fabs(r->pos[2] - mid[2]) > 200.0f) {
                    r->pos[0] = mid[0]; r->pos[2] = mid[2];
                    g_bow.clear();
                }
                bow_step(dt);
                float worst = 0.0f, tot = 0.0f;
                for (const engine::build::BowJet& j : g_bow.jets()) {
                    worst = (std::max)(worst, j.strength);
                    tot += j.strength * j.len;
                    o.cut = (std::max)(o.cut, j.cut);
                    if (j.strength > 0.0f) {
                        o.peak = (std::max)(o.peak, j.power);
                        o.impact = (std::max)(o.impact, j.impact);
                        o.rise = (std::max)(o.rise, j.rise);
                        o.speed = (std::max)(o.speed, j.speed);
                        // Thrown only while the water climbs, up and away from her.
                        const float away = j.dir[0] * j.out[0] + j.dir[2] * j.out[2];
                        if (!(j.rise > 0.0f) || !(j.dir[1] > 0.3f) || !(away > 0.2f)) ++o.bad;
                    }
                }
                if (worst > 0.5f && worst_prev <= 0.5f) ++o.slams;
                worst_prev = worst;
                sum += tot;
                ++n;
            });
            o.mean = float(sum / (n ? n : 1));
            g_rafts.clear();
            return o;
        };
        auto say = [&](const char* what, const Bow& b, float secs) {
            std::snprintf(buf, sizeof buf, "%s: %.1f slams a minute, the hardest rising %.1f m/s, striking at %.1f, power %.1f, thrown at %.1f m/s; "
                          "%.3f m thrown on average; the stem turns %.2f m/s", what, double(b.slams) * 60.0 / double(secs), double(b.rise),
                          double(b.impact), double(b.peak), double(b.speed), double(b.mean), double(b.cut));
            return std::string(buf);
        };
        const bool breeze_look = bow_part == "breeze";
        if (bow_part != "look" && !breeze_look) {
        const Bow calm = bow_run(st, -1.0f, 0.0f, 6.0f, 0.0f, 30.0f);
        check(calm.slams == 0 && calm.mean < 0.02f && calm.cut > 0.5f, say("a calm, at 6 m/s", calm, 30.0f));
        const Bow breeze = bow_run(st, 0.45f, 0.6f, 6.0f, 60.0f, 90.0f);
        check(breeze.bad == 0, say("a breeze (dial 0.45), 6 m/s, 60 degrees off the sea", breeze, 90.0f));
        const Bow lying = bow_run(st, 0.92f, 3.0f, 0.0f, 0.0f, 90.0f);
        check(lying.bad == 0, say("a storm (dial 0.92, 3 m swell), lying to, head to sea", lying, 90.0f));
        const Bow slow = bow_run(st, 0.92f, 3.0f, 3.0f, 30.0f, 90.0f);
        check(slow.bad == 0, say("... at the oars, 3 m/s, 30 degrees off the sea", slow, 90.0f));
        const Bow storm = bow_run(st, 0.92f, 3.0f, 7.0f, 55.0f, 90.0f);
        check(storm.bad == 0 && storm.slams >= 6, say("... under sail, 7 m/s, 55 degrees off", storm, 90.0f));
        const Bow run = bow_run(st, 0.92f, 3.0f, 8.0f, 180.0f, 90.0f);
        check(run.bad == 0, say("... running before it, 8 m/s", run, 90.0f));
        const Bow raft = bow_run(rt, 0.92f, 3.0f, 2.8f, 55.0f, 90.0f);
        check(raft.bad == 0, say("the raft in it, 2.8 m/s, 55 off", raft, 90.0f));
        std::snprintf(buf, sizeof buf, "more thrown in a storm than a breeze (%.3f over %.3f), under way than lying to (%.3f over %.3f), "
                      "and driving into it than running before it (over %.3f)", double(storm.mean), double(breeze.mean), double(storm.mean),
                      double(lying.mean), double(run.mean));
        check(storm.mean > 2.0f * breeze.mean && storm.mean > lying.mean && storm.mean > run.mean, buf);
        }

        // THE PICTURE. Sailed through the window's own frames until a slam
        // worth looking at, then its moments, the simulation held still
        // for each shutter (a capture renders frames of its own).
        g_rafts.clear();
        g_bow.clear();
        g_physics.set_character_held(false);
        g_world.set_sea_state(breeze_look ? 0.3f : 0.9f);
        g_world.weather().set_swell(3.0f);
        if (breeze_look) g_world.weather().set_wind(17.0f);
        sync_sea(float(T));
        const engine::WeatherState& w = g_world.weather_state();
        const float into = std::atan2(-w.wind_dir[0], -w.wind_dir[1]) + 58.0f * kPiF / 180.0f;
        const uint32_t id = g_rafts.add(st, mid, into);
        g_feet[0] = mid[0]; g_feet[1] = sea + 1.0f; g_feet[2] = mid[2];
        raft_board(id);
        g_rafts.find(id)->ladder = 4;
        auto sail_on = [&](int frames, int view) {
            for (int i = 0; i < frames; ++i) {
                engine::build::Raft* r = g_rafts.find(id);
                const float fx = std::sin(r->yaw), fz = std::cos(r->yaw);
                const float px = std::cos(r->yaw), pz = -std::sin(r->yaw);
                if (view == 0) {
                    // Behind her helm, as the game's own camera stands.
                    g_walk = true;
                    g_camera.yaw = r->yaw + 0.05f;
                    g_camera.pitch = -0.16f;
                    place_walk_camera(dt);
                } else if (view == 1) {
                    // At her mast, forward of the sail, looking over the bow.
                    g_walk = false;
                    const float m[3] = {0.0f, 2.9f, 0.9f};
                    float p[3];
                    g_rafts.to_world(*r, m, p);
                    g_camera.x = p[0]; g_camera.y = p[1]; g_camera.z = p[2];
                    g_camera.yaw = r->yaw;
                    g_camera.pitch = -0.30f - 0.7f * r->pitch;
                } else {
                    // Off her port bow, clear of the crests.
                    g_walk = false;
                    g_camera.x = r->pos[0] + fx * 13.0f + px * 9.0f;
                    g_camera.z = r->pos[2] + fz * 13.0f + pz * 9.0f;
                    g_camera.y = sea + 8.5f;
                    g_camera.yaw = std::atan2(r->pos[0] + fx * 3.0f - g_camera.x, r->pos[2] + fz * 3.0f - g_camera.z);
                    g_camera.pitch = -std::atan2(g_camera.y - r->pos[1] - 1.0f, 13.5f);
                }
                T += dt;
                raft_frame(dt);
                step_window_physics(dt, float(T), 0.0f, 0.0f, false, 0.0f);
                update_character(dt, float(T), 0.0f, 0.0f);
                publish_character();
                water_frame(dt);
                render();
            }
        };
        auto hardest = [&]() {
            float s = 0.0f;
            for (const engine::build::BowJet& j : g_bow.jets()) s = (std::max)(s, j.strength);
            return s;
        };
        g_renderer.set_particle_readback(true);
        for (int view = breeze_look ? 2 : 0; view < 3 && bow_part != "measure"; ++view) {
            {
                // Each from the same open water: left to sail she is in
                // some lee by the third.
                engine::build::Raft* r = g_rafts.find(id);
                r->pos[0] = mid[0]; r->pos[2] = mid[2];
                r->yaw = into;
                r->vel[0] = std::sin(into) * 7.0f; r->vel[1] = std::cos(into) * 7.0f;
                g_bow.clear();
            }
            const uint32_t slam0 = sound_posts("hull_splash");
            const double slam_t = T;
            sail_on(60 * 5, view);
            bool got = false;
            float peak = 0.0f;
            const uint64_t cards0 = g_splash_tally.slam_cards, drops0 = g_splash_tally.slam_drops;
            for (int i = 0; i < 60 * 25 && !got; ++i) {
                sail_on(1, view);
                const float h = hardest();
                peak = (std::max)(peak, h);
                got = h > (breeze_look ? 0.35f : 0.75f);
            }
            std::snprintf(buf, sizeof buf, "a slam to photograph from %s (the hardest %.2f)", view == 0 ? "her helm" : view == 1 ? "her mast" : "off her bow", double(peak));
            check(got, buf);
            const char* names[3][5] = {{"build/bow_helm_1.bmp", "build/bow_helm_2.bmp", "build/bow_helm_3.bmp", "build/bow_helm_4.bmp", "build/bow_helm_5.bmp"},
                                       {"build/bow_mast_1.bmp", "build/bow_mast_2.bmp", "build/bow_mast_3.bmp", "build/bow_mast_4.bmp", "build/bow_mast_5.bmp"},
                                       {"build/bow_side_1.bmp", "build/bow_side_2.bmp", "build/bow_side_3.bmp", "build/bow_side_4.bmp", "build/bow_side_5.bmp"}};
            const int gap[5] = {8, 12, 14, 18, 24};
            for (int k = 0; k < 5; ++k) {
                sail_on(gap[k], view);
                g_renderer.set_post_dt_override(0.0f);
                still(breeze_look ? ("build/bow_breeze_" + std::to_string(k + 1) + ".bmp").c_str() : names[view][k]);
                g_renderer.set_post_dt_override(-1.0f);
                // What it costs with the sheet up: the same frozen frame
                // with the spray pass and without, in turns.
                if (k == 2) {
                    g_renderer.set_post_dt_override(0.0f);
                    double ms[2] = {0.0, 0.0};
                    for (int i = 0; i < 20; ++i) render();
                    for (int b = 0; b < 6; ++b) {
                        g_renderer.set_spray((b & 1) == 0);
                        for (int i = 0; i < 6; ++i) render();
                        const auto t0 = std::chrono::steady_clock::now();
                        for (int i = 0; i < 40; ++i) render();
                        ms[b & 1] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 120.0;
                    }
                    g_renderer.set_spray(true);
                    g_renderer.set_post_dt_override(-1.0f);
                    std::fprintf(f, "      the frame at %d x %d: %.2f ms with the spray drawn, %.2f without\n", int(g_renderer.width()), int(g_renderer.height()), ms[0], ms[1]);
                }
                const float zero[3] = {g_camera.x, g_camera.y, g_camera.z};
                std::fprintf(f, "      %s: strength %.2f, %d sheets, %d mist, %d drops alive\n", names[view][k], double(hardest()),
                             g_renderer.particle_live_kind("bow_sheet", zero, 200.0f), g_renderer.particle_live_kind("bow_mist", zero, 200.0f),
                             g_renderer.particle_live_kind("bow_drop", zero, 200.0f));
            }
            {
                const uint32_t n = sound_posts("hull_splash") - slam0;
                std::snprintf(buf, sizeof buf, "heard: %u big splashes in %.0f s", n, T - slam_t);
                check(n >= 1 && double(n) <= (T - slam_t) / 3.0 + 1.0, buf);
            }
            std::snprintf(buf, sizeof buf, "the slam threw %llu cards and %llu drops", (unsigned long long)(g_splash_tally.slam_cards - cards0),
                          (unsigned long long)(g_splash_tally.slam_drops - drops0));
            check(g_splash_tally.slam_cards > cards0 + 20 && g_splash_tally.slam_drops > drops0 + 100, buf);
        }
        g_renderer.set_particle_readback(false);
        g_walk = true;
    }
    if (bow_only) return finish();

    // --- G. stills ----------------------------------------------------------------
    std::fprintf(f, "\nG. stills\n");
    {
        g_rafts.clear();
        g_physics.set_character_held(false);
        g_world.set_sea_state(0.3f);
        g_world.weather().set_swell(0.6f);
        wind_from(7.0f, 120.0f);
        ship = g_rafts.add(st, mid, yaw_m);
        g_feet[0] = mid[0]; g_feet[1] = sea + 1.0f; g_feet[2] = mid[2];
        raft_board(ship);
        g_rafts.find(ship)->ladder = 4;
        for (int i = 0; i < 60 * 12; ++i) frame(false, 0.0f, 0.0f);
        const engine::build::Raft* r = g_rafts.find(ship);
        // From off her port bow, looking back at her.
        const float fx = std::sin(r->yaw), fz = std::cos(r->yaw);
        const float px = std::cos(r->yaw), pz = -std::sin(r->yaw);
        g_walk = false;
        g_camera.x = r->pos[0] + fx * 16.0f + px * 10.0f;
        g_camera.z = r->pos[2] + fz * 16.0f + pz * 10.0f;
        g_camera.y = r->pos[1] + 3.5f;
        g_camera.yaw = std::atan2(r->pos[0] - g_camera.x, r->pos[2] - g_camera.z);
        g_camera.pitch = 0.05f;
        for (int i = 0; i < 4; ++i) frame(true, 0.0f, 0.0f);
        still("build/ship_sailing.bmp");
        g_world.set_sea_state(0.92f);
        g_world.weather().set_swell(3.0f);
        for (int i = 0; i < 60 * 6; ++i) frame(false, 0.0f, 0.0f);
        r = g_rafts.find(ship);
        g_camera.x = r->pos[0] - std::cos(r->yaw) * 14.0f;
        g_camera.z = r->pos[2] + std::sin(r->yaw) * 14.0f;
        g_camera.y = r->pos[1] + 2.5f;
        g_camera.yaw = std::atan2(r->pos[0] - g_camera.x, r->pos[2] - g_camera.z);
        g_camera.pitch = 0.08f;
        for (int i = 0; i < 4; ++i) frame(true, 0.0f, 0.0f);
        still("build/ship_storm.bmp");
        g_walk = true;
    }
    return finish();
}
