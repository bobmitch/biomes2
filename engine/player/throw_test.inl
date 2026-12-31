// --throw-test (docs/adr-027): throwing what is in the hand. A, the row and
// the aim's arithmetic; B, a torch thrown at the spawn through the window's
// own release: it lands where the arc said, its light goes with it, nothing
// but E takes it back; C, a blow; D, a save; E, what it lay on taken away;
// F, the sea. build/throw_test.txt, stills build/throw_arc.bmp,
// throw_torch.bmp. Exit code = failures.
int run_throw_test(const engine::TestRun&) {
    // BIOMES_THROW_SWEEP="<runs> <speed m/s> <fps>": that sweep alone (section
    // S), into a report of its own, so several can run side by side.
    int sw_runs = 0;
    float sw_speed = 0.0f, sw_fps = 60.0f;
    std::string report = "build/throw_test.txt";
    if (const char* e = std::getenv("BIOMES_THROW_SWEEP")) {
        std::sscanf(e, "%d %f %f", &sw_runs, &sw_speed, &sw_fps);
        report = "build/throw_sweep_" + std::to_string(int(sw_speed)) + "_" + std::to_string(int(sw_fps)) + ".txt";
    }
    std::remove(report.c_str());
    FILE* f = std::fopen(report.c_str(), "w");
    if (!f) return 1;
    int fails = 0;
    char buf[512];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto finish = [&]() {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    };

    // ---- A. the row, and the aim ------------------------------------------
    if (!sw_runs) {
    std::fprintf(f, "A. the table and the aim\n");
    {
        auto load = [&](const char* thrown, const char* held, std::string& err) {
            if (FILE* t = std::fopen("build/throw_test_items.json", "w")) {
                std::fprintf(t, "{\"items\": [{\"id\": \"x\", \"name\": \"X\", \"kind\": \"tool\", \"use\": \"weapon\"%s, "
                                "\"throw\": %s}]}", held, thrown);
                std::fclose(t);
            }
            engine::player::ItemTable T;
            const bool ok = T.load("build/throw_test_items.json", err);
            return ok && T.size() == 1 && T[0].thrown.has;
        };
        const char* H = ", \"held\": {\"haft\": {\"length_m\": 0.5}}";
        std::string err;
        bool got = load("{\"speed_ms\": [5, 9], \"arc\": false}", H, err);
        check(got, "A1 a row with a held mesh loads " + err);
        got = load("{\"speeed\": 3}", H, err);
        check(!got, "A1 a mistyped key is refused: " + err);
        got = load("{\"speed_ms\": [9, 5]}", H, err);
        check(!got, "A1 a hardest throw weaker than the weakest is refused: " + err);
        got = load("{}", "", err);
        check(!got, "A1 a thing with no held mesh cannot be thrown: " + err);
        std::remove("build/throw_test_items.json");
        engine::player::ThrowAim a;
        a.update(1.0f, 1.0f);
        check(a.charge() == 0.0f, "A2 nothing builds unless it is aimed");
        a.begin();
        a.update(0.5f, 1.0f);
        const float half = a.charge();
        a.update(5.0f, 1.0f);
        const float full = a.charge();
        a.nudge(-3.0f);
        a.update(1.0f, 1.0f);
        std::snprintf(buf, sizeof buf, "A2 half way %.2f, held on %.2f, wheeled down three notches and held %.2f", half, full, a.charge());
        check(std::fabs(half - 0.5f) < 1e-4f && full == 1.0f && std::fabs(a.charge() - 0.7f) < 1e-4f, buf);
        a.cancel();
        check(!a.aiming() && a.charge() == 0.0f, "A2 cancelled, it is over");
        // A3. moves.json's rules (docs/adr-030), and its curve.
        auto moves = [&](const char* row, engine::MoveTable& T, std::string& e) {
            FILE* o = std::fopen("build/throw_test_moves.json", "w");
            if (o) { std::fprintf(o, "{\"moves\": [%s]}", row); std::fclose(o); }
            e.clear();
            return T.load("build/throw_test_moves.json", e);
        };
        engine::MoveTable T;
        const bool m0 = moves("{\"id\": \"a\", \"tracks\": {\"hand\": [[-1, 0, 0, 0], [0, 0, 0, 0.6], [0.2, 0, 0, 0.6], [1, 0, 0, 0]]}},"
                              "{\"id\": \"b\", \"like\": \"a\", \"tracks\": {\"twist\": [[0, 5]]}}", T, err);
        float lo = 1e9f, hi = -1e9f, x[3] = {0, 0, 0};
        for (int i = 0; m0 && i <= 200; ++i) { T.moves[1].track[engine::kMvHand].eval(float(i) * 0.01f - 1.0f, x); lo = (std::min)(lo, x[2]); hi = (std::max)(hi, x[2]); }
        check(m0 && T.moves.size() == 2 && lo >= -1e-5f && hi <= 0.6f + 1e-5f, "A3 a move is read, another made like it, and the curve goes past no key " + err);
        const char* bad[] = {"{\"id\": \"a\", \"tracks\": {\"hnad\": [[0, 0, 0, 0]]}}", "{\"id\": \"a\", \"tracks\": {\"hand\": [[0, 0, 0]]}}",
                             "{\"id\": \"a\", \"tracks\": {\"hand\": [[0, 0, 0, 0], [-0.5, 0, 0, 0]]}}", "{\"id\": \"a\", \"like\": \"z\"}",
                             "{\"id\": \"a\", \"tracks\": {\"hand\": [[0, 0, 0, 90]]}}", "{\"id\": \"a\", \"tracks\": {}}"};
        int refused = 0;
        for (const char* b : bad) refused += moves(b, T, err) ? 0 : 1;
        check(refused == 6, "A3 a mistyped track, a short key, keys out of order, a stranger to be like, a hand 90 m off and no hand are refused");
        std::remove("build/throw_test_moves.json");
    }
    }

    // ---- B. a torch at the spawn --------------------------------------------
    std::fprintf(f, "\nB. a torch thrown at the spawn\n");
    engine::Drops& D = g_world.drops();
    const int torch = g_surv_ok ? g_items.find("torch") : -1;
    check(torch >= 0 && g_items[torch].thrown.has && D.ready(), "the torch can be thrown (items.json)");
    if (torch < 0 || !g_items[torch].thrown.has || !D.ready()) return finish();
    std::snprintf(buf, sizeof buf, "it does %.0f point of damage", g_items[torch].thrown.damage);
    check(g_items[torch].thrown.damage == 1.0f, buf);
    const engine::SeedGround& wg = g_world.ground();
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_walk = true;
    g_surv_run = true;
    const bool was_captured = g_captured;
    g_captured = true;
    new_game(22.0f);
    g_renderer.set_time_of_day(22.0f);
    g_renderer.set_carried_torch(false);
    g_cam_dist = g_cam_dist_now = 4.5f;
    auto frame = [&]() {
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        g_renderer.render(v);
    };
    auto tick = [&]() {
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
        update_character(dt, tsim, 0.0f, 0.0f);
        {
            engine::player::Motion mo;      // at rest: the stamina comes back between throws
            mo.body = mo.grounded = true;
            mo.feet_y = g_feet[1];
            g_clock.run(dt);
            g_surv.update(dt, mo);
        }
        hand_light_sync();
        place_walk_camera(dt);
        publish_character();
        felling_frame(g_feet[0], g_feet[2]);
        drops_frame(dt);
        thrown_frame(dt);
        throw_frame(dt);
        if (g_creatures_ok) publish_creatures(dt, g_feet);
        tsim += dt;
    };
    auto stand = [&](float x, float y, float z, int frames) {
        g_physics.place_character(x, y, z);
        for (int i = 0; i < frames; ++i) { tick(); frame(); }
    };
    stand(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z, 240);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto find = [&](uint32_t id) -> const engine::Drops::Drop* {
        for (const engine::Drops::Drop& d : D.drops()) if (d.id == id) return &d;
        return nullptr;
    };
    auto look_at = [&](const float p[3]) {
        for (int i = 0; i < 40; ++i) {    // the camera swings round the player as it turns
            const float dx = p[0] - g_camera.x, dy = p[1] - g_camera.y, dz = p[2] - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            place_walk_camera(0.0f);
        }
    };
    auto hold = [&](float charge) {       // the right button, for as long as that takes
        g_throw.begin();
        const int n = int(charge * g_items[torch].thrown.charge_s / dt + 0.5f);
        for (int i = 0; i < n; ++i) tick();
    };
    // The click, through the window's own frame, to the thing leaving the
    // hand (docs/adr-030); how long that took, or -1 if nothing went.
    auto click = [&](bool quick) -> float {
        const size_t had = D.drops().size();
        (quick ? g_want_quick : g_want_throw) = true;
        throw_frame(0.0f);
        for (int i = 0; i < 60; ++i) {
            if (D.drops().size() > had) return float(i) * dt;
            if (!g_arm.on) return -1.0f;
            tick();
        }
        return -1.0f;
    };

    // ---- S. THE SWEEP: many throws on the run, each followed until it lies --
    auto sweep = [&](int runs, float step, float speed, const char* what, int& lost, int& thrown_n, float& fastest) {
        // Lost: under the ground when it is done, or never done at all.
        static const bool say = std::getenv("BIOMES_THROW_SWEEP") != nullptr;
        struct Fly { uint32_t id; float from[3]; float charge; float t = 0.0f; bool under = false, done = false; };
        lost = thrown_n = 0;
        fastest = 0.0f;
        int sank = 0, gone = 0;
        float deepest = 0.0f;
        uint32_t rng = 7u;
        auto roll = [&]() { rng = rng * 1664525u + 1013904223u; return float(rng >> 8) / 16777216.0f; };
        for (int r = 0; r < runs; ++r) {
            const float a = roll() * 6.2831853f, far_m = 40.0f + 300.0f * roll();
            const float sx = home[0] + std::sin(a) * far_m, sz = home[2] + std::cos(a) * far_m;
            const float sy = wg.height(sx, sz);
            if (sy < 1.5f) continue;
            D.clear();
            load_world_for_test_at(sx, sz, sy);
            // On the REAL surface: the overhang term can lift it over the height.
            float top = sy + 40.0f;
            while (top > sy - 5.0f && g_world.edited_density(sx, top, sz) <= 0.0f) top -= 0.25f;
            g_physics.place_character(sx, top + 0.8f, sz);
            float yaw = roll() * 6.2831853f;
            std::vector<Fly> fl;
            int next = 20;
            const int frames = int(9.0f / step);
            for (int i = 0; i < frames; ++i) {
                const bool run = i < frames / 2;
                g_camera.yaw = yaw;
                step_window_physics(step, tsim, run ? std::sin(yaw) * speed : 0.0f, run ? std::cos(yaw) * speed : 0.0f, false, 0.0f);
                update_character(step, tsim, 0.0f, 0.0f);
                place_walk_camera(step);
                publish_character();
                felling_frame(g_feet[0], g_feet[2]);
                drops_frame(step);
                thrown_frame(step);
                if (run && i == next && g_feet[1] > 0.5f) {
                    next += int(0.35f / step);
                    if (g_surv.inventory().count_of(torch) == 0) g_surv.give(torch, 1);
                    equip_item("torch");
                    g_camera.pitch = -0.7f + 1.1f * roll();
                    g_camera.yaw = yaw + (roll() - 0.5f) * 1.5f;
                    const float c = roll();
                    const uint32_t id = throw_release(false, c, true);
                    const engine::Drops::Drop* d = find(id);
                    if (d) {
                        Fly q; q.id = id; q.charge = c;
                        for (int k = 0; k < 3; ++k) q.from[k] = d->pos[k];
                        fl.push_back(q);
                        ++thrown_n;
                    }
                    yaw += (roll() - 0.5f) * 0.8f;
                }
                for (Fly& q : fl) {
                    const engine::Drops::Drop* d = find(q.id);
                    if (!d) continue;
                    q.t += step;
                    if (d->flying && d->body) {
                        float lin[3] = {0, 0, 0}, ang[3];
                        g_physics.body_velocity(d->body, lin, ang);
                        fastest = (std::max)(fastest, std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]));
                    }
                    const float in = g_world.edited_density(d->pos[0], d->pos[1], d->pos[2]);
                    if (in > 0.3f && !q.under) {
                        q.under = true;
                        ++sank;
                        if (say) {
                            const float top[3] = {d->pos[0], d->pos[1] + 20.0f, d->pos[2]}, down[3] = {0.0f, -1.0f, 0.0f};
                            int prop = 0;
                            const float h = g_physics.probe_ray(top, down, 60.0f, prop);
                            std::fprintf(f, "      SANK run %d strength %.2f: %.2f s on at (%.2f %.2f %.2f), %.2f in, thrown from (%.2f %.2f %.2f) "
                                            "%.2f in, touched %d, a ray down finds %s %.2f m over it, %.1f m from the feet\n",
                                         r, q.charge, q.t, d->pos[0], d->pos[1], d->pos[2], in, q.from[0], q.from[1], q.from[2],
                                         g_world.edited_density(q.from[0], q.from[1], q.from[2]), int(!engine::Drops::untouched(*d)),
                                         h < 0.0f ? "NOTHING" : prop ? "a prop" : "terrain", h < 0.0f ? 0.0f : 20.0f - h,
                                         std::hypot(d->pos[0] - g_feet[0], d->pos[2] - g_feet[2]));
                        }
                    }
                }
                tsim += step;
                frame();
            }
            for (int i = 0; i < int(10.0f / step) && D.flying() > 0; ++i) {
                step_window_physics(step, tsim, 0.0f, 0.0f, false, 0.0f);
                drops_frame(step);
                thrown_frame(step);
                tsim += step;
                if (i % 4 == 0) frame();
            }
            for (const Fly& q : fl) {
                const engine::Drops::Drop* d = find(q.id);
                if (!d) { ++gone; ++lost; continue; }
                const float in = g_world.edited_density(d->pos[0], d->pos[1], d->pos[2]);
                const float deep = wg.height(d->pos[0], d->pos[2]) - d->pos[1];
                if (in > 0.25f) {
                    ++lost;
                    deepest = (std::max)(deepest, deep);
                    if (say) std::fprintf(f, "      LOST run %d strength %.2f: lies at (%.2f %.2f %.2f), %.2f m under the surface, sank %d, flying %d, lit %d\n",
                                          r, q.charge, d->pos[0], d->pos[1], d->pos[2], deep, int(q.under), int(d->flying), int(d->lit));
                }
            }
        }
        std::fprintf(f, "      %s: %d thrown, %d went into the ground on the way, %d gone, %d lost under it (%.1f m at the deepest), "
                        "%.1f m/s at the fastest\n",
                     what, thrown_n, sank, gone, lost, deepest, fastest);
        std::fflush(f);
    };
    if (sw_runs) {
        int lost = 0, n = 0;
        float top_ms = 0.0f;
        std::snprintf(buf, sizeof buf, "at %.1f m/s, %.0f fps", sw_speed, sw_fps);
        const std::string what = buf;
        g_nav_ok = false;
        g_renderer.set_vsync(false);
        sweep(sw_runs, 1.0f / sw_fps, sw_speed, what.c_str(), lost, n, top_ms);
        check(n > 0 && lost == 0 && top_ms < 45.0f, "S none is lost, or fired off faster than an arm and a hill could");
        g_captured = was_captured;
        return finish();
    }

    // B1. It lands where the arc said, whichever way and however hard.
    uint32_t last = 0;
    {
        float worst = 0.0f, furthest = 0.0f, weak = 0.0f, hard = 0.0f;
        int landed = 0, tried = 0;
        for (int k = 0; k < 12; ++k) {
            D.clear();
            equip_item("torch");
            g_camera.yaw = float(k / 3) * 1.5707963f + 0.4f;
            g_camera.pitch = -0.05f;
            const float want = 0.2f + 0.4f * float(k % 3);
            hold(want);
            if (!g_throw.aiming()) continue;
            float from[3], vel[3];
            throw_launch(g_items[torch].thrown, g_throw.charge(), from, vel);
            ThrowArc a;
            throw_arc(from, vel, a);
            if (!a.landed) continue;
            ++tried;
            click(false);
            if (D.drops().empty()) continue;
            last = D.drops().back().id;
            float hit[3] = {0, 0, 0};
            bool touched = false;
            for (int i = 0; i < 240 && !touched; ++i) {
                tick();
                const engine::Drops::Drop* d = find(last);
                if (!d) break;
                if (!engine::Drops::untouched(*d)) { touched = true; for (int q = 0; q < 3; ++q) hit[q] = d->pos[q]; }
            }
            if (!touched) continue;
            ++landed;
            const float ex = hit[0] - a.end[0], ey = hit[1] - a.end[1], ez = hit[2] - a.end[2];
            const float off = std::sqrt(ex * ex + ey * ey + ez * ez);
            const float gx = hit[0] - from[0], gz = hit[2] - from[2];
            const float went = std::sqrt(gx * gx + gz * gz);
            worst = (std::max)(worst, off);
            furthest = (std::max)(furthest, went);
            if (k % 3 == 0) weak += went; else if (k % 3 == 2) hard += went;
            std::fprintf(f, "      yaw %.2f strength %.2f: first touched %.2f m out, %.2f m from the arc's end\n",
                         g_camera.yaw, want, went, off);
        }
        std::snprintf(buf, sizeof buf, "B1 %d of %d throws landed, at worst %.2f m from the arc's end; the furthest %.1f m, "
                                       "the hard ones %.1f times the weak", landed, tried, worst, furthest,
                      weak > 0.0f ? hard / weak : 0.0f);
        check(tried >= 9 && landed == tried && worst < 0.3f && hard > 1.5f * weak, buf);
    }

    // B1b. The grass is pressed where physics has it on the ground, and nowhere
    // along its flight; and it does not slide far.
    {
        engine::TrampleMap& tm = g_renderer.trample();
        auto stamps = [&] { tm.clear_stamps(); stamp_trample(); const size_t n = tm.stamp_count(); tm.clear_stamps(); return n; };
        int air = 0, air_pressed = 0, ground = 0, ground_pressed = 0;
        float slid = 0.0f, slid_most = 0.0f;
        int n = 0;
        for (int k = 0; k < 4; ++k) {
            D.clear();
            equip_item("torch");
            g_camera.yaw = float(k) * 1.5707963f + 0.4f;
            g_camera.pitch = 0.1f;
            for (int i = 0; i < 120; ++i) tick();      // the breath back
            hold(0.6f);
            if (k == 0) {
                float from[3], vel[3];
                throw_launch(g_items[torch].thrown, 1.0f, from, vel);
                ThrowArc a;
                const double t0 = engine::startup_now_ms();
                for (int i = 0; i < 50; ++i) throw_arc(from, vel, a);
                std::fprintf(f, "      an arc takes %.3f ms (%zu steps)\n", (engine::startup_now_ms() - t0) / 50.0, a.p.size() / 3 - 1);
            }
            const size_t base = stamps();
            const uint32_t id = throw_release();
            float at[3] = {0, 0, 0};
            bool down = false;
            for (int i = 0; i < 900 && D.flying() > 0; ++i) {
                tick();
                const engine::Drops::Drop* d = find(id);
                if (!d || !d->flying) break;
                const bool pressed = stamps() > base;
                if (d->grounded) { ++ground; ground_pressed += pressed; } else { ++air; air_pressed += pressed; }
                if (d->grounded && !down) { down = true; for (int q = 0; q < 3; ++q) at[q] = d->pos[q]; }
            }
            const engine::Drops::Drop* d = find(id);
            if (!d || !down) continue;
            const float s = std::hypot(d->pos[0] - at[0], d->pos[2] - at[2]);
            std::fprintf(f, "      yaw %.2f: %.2f m along the ground from where it came down, %.2f m down it\n", g_camera.yaw, s, at[1] - d->pos[1]);
            slid += s;
            slid_most = (std::max)(slid_most, s);
            ++n;
            last = id;
        }
        std::snprintf(buf, sizeof buf, "B1 the grass: pressed on %d of %d frames in the air and %d of %d on the ground", air_pressed, air,
                      ground_pressed, ground);
        check(air > 40 && air_pressed == 0 && ground > 0 && ground_pressed == ground, buf);
        std::snprintf(buf, sizeof buf, "B1 all four came to rest, %.2f m on average from where they came down, %.2f at most", n ? slid / float(n) : 0.0f, slid_most);
        // How far is the hill's business here; section L asks it on the level.
        check(n == 4 && slid_most < 12.0f, buf);
    }

    // B2. The hand is empty, the light went with it and is no longer carried.
    {
        for (int i = 0; i < 600 && D.flying() > 0; ++i) tick();
        const engine::Drops::Drop* d = find(last);
        check(d && !d->flying && d->shape == engine::Drops::Shape::Held && d->count == 1, "B2 it comes to rest, one torch");
        check(g_surv.hand() == engine::player::ToolUse::None && g_surv.inventory().count_of(torch) == 0 &&
                  !g_renderer.carried_torch(), "B2 the hand and the bag are empty, and nothing is carried burning");
        float gap = 1e9f;
        int lit = 0;
        if (d)
            for (const engine::LocalLight& l : g_renderer.lights()) {
                const float x = l.pos[0] - d->pos[0], y = l.pos[1] - d->pos[1], z = l.pos[2] - d->pos[2];
                const float g = std::sqrt(x * x + y * y + z * z);
                if (g < 1.0f) { ++lit; gap = (std::min)(gap, g); }
            }
        std::snprintf(buf, sizeof buf, "B2 one light burns at it (%d, %.2f m off its middle), %zu thrown lights in all",
                      lit, gap, g_thrown_light.size());
        check(lit == 1 && g_thrown_light.size() == 1 && gap < 0.6f, buf);
    }

    // B3. Standing on it takes nothing; E does, into the hand.
    if (const engine::Drops::Drop* d0 = find(last)) {
        const float at[3] = {d0->pos[0], d0->pos[1], d0->pos[2]};
        g_physics.place_character(at[0], at[1] + 0.6f, at[2]);
        for (int i = 0; i < 60; ++i) tick();
        const float over = std::sqrt((g_feet[0] - at[0]) * (g_feet[0] - at[0]) + (g_feet[2] - at[2]) * (g_feet[2] - at[2]));
        std::snprintf(buf, sizeof buf, "B3 stood %.2f m from it for a second, pick-up reach takes nothing", over);
        check(find(last) != nullptr && over < 1.0f, buf);
        g_physics.place_character(at[0] - 1.3f, wg.height(at[0] - 1.3f, at[2]) + 0.8f, at[2]);
        for (int i = 0; i < 60; ++i) tick();
        look_at(at);
        update_prompt();
        const std::string said = g_prompt;
        pick_up();
        const engine::Drops::Drop* fl = find(last);
        check(fl && fl->pulled && !fl->body && g_surv.inventory().count_of(torch) == 0,
              "B3 E sends it on its way: no body, and not in the bag yet");
        for (int i = 0; i < 60 && find(last); ++i) tick();
        std::fprintf(f, "      the torch at (%.2f %.2f %.2f), the feet (%.2f %.2f %.2f), the camera (%.2f %.2f %.2f)\n", at[0], at[1],
                     at[2], g_feet[0], g_feet[1], g_feet[2], g_camera.x, g_camera.y, g_camera.z);
        check(said == "[E] Pick up the torch", "B3 the prompt, from the third-person camera: " + said);
        check(!find(last) && g_surv.hand() == engine::player::ToolUse::Torch && g_renderer.carried_torch() &&
                  g_thrown_light.empty(), "B3 E takes it back into the hand, burning there and nowhere else");
    } else check(false, "B3 there is no torch to pick up");

    // B4. Cancelling keeps it, and a second torch comes to hand after the first.
    {
        g_physics.place_character(home[0], home[1] + 0.3f, home[2]);
        for (int i = 0; i < 60; ++i) tick();
        equip_item("torch");
        hold(0.5f);
        const bool aimed = g_throw.aiming();
        g_throw.cancel();
        g_want_throw = true;
        tick();
        check(aimed && D.drops().empty() && g_surv.hand() == engine::player::ToolUse::Torch,
              "B4 let go of the right button: nothing thrown, though a click follows");
        g_surv.give(torch, 1);
        const int bag = g_surv.inventory().count_of(torch);
        hold(0.3f);
        throw_release();
        check(bag == 2 && g_surv.inventory().count_of(torch) == 1 && g_surv.hand() == engine::player::ToolUse::Torch &&
                  D.drops().size() == 1, "B4 with two in the bag, one flies and the other comes to hand");
        D.clear();
        tick();
        check(g_thrown_light.empty(), "B4 a torch that is gone leaves no light");
    }

    // ---- C. a blow ------------------------------------------------------------
    std::fprintf(f, "\nC. thrown at a sheep\n");
    const int sheep = g_creatures_ok ? g_creature_table.find("amalthea") : -1;
    check(sheep >= 0, "there is a sheep to throw it at");
    if (sheep >= 0) {
        bool done = false;
        for (int k = 0; k < 16 && !done; ++k) {
            g_creatures.clear();
            D.clear();
            const float a = float(k) * 0.3926991f;
            const float x = home[0] + std::sin(a) * 6.0f, z = home[2] + std::cos(a) * 6.0f;
            const float S[3] = {x, g_world.ground_below(x, z, home[1] + 4.0f), z};
            const uint32_t id = g_creatures.spawn_at(sheep, S, a, g_clock.seconds(), 0);
            for (int i = 0; i < 20; ++i) tick();
            equip_item("torch");
            g_camera.yaw = a;
            // The pitch and the shoulder's offset, as a player would find them:
            // swept until the arc ends on the sheep.
            g_throw.begin();
            g_throw.nudge(5.0f);
            uint32_t on = 0;
            float aim_end[3] = {0, 0, 0};
            for (int j = 0; j < 400 && on != id; ++j) {
                g_camera.yaw = a + (float(j % 10) - 4.5f) * 0.03f;
                g_camera.pitch = 0.2f - 0.02f * float(j / 10);
                float from[3], vel[3];
                throw_launch(g_items[torch].thrown, g_throw.charge(), from, vel);
                ThrowArc arc;
                throw_arc(from, vel, arc);
                // At the body, not the tip of its nose.
                on = arc.creature && arc.end[1] < S[1] + 0.7f ? arc.creature : 0;
                for (int q = 0; q < 3; ++q) aim_end[q] = arc.end[q];
            }
            if (on != id) { g_throw.cancel(); continue; }
            done = true;
            const float h0 = g_creatures.find_live(id)->health;
            {
                const engine::mobs::Mob& w = *g_creatures.find_live(id);
                engine::QuadHitCapsule c[3];
                const auto q = g_mob_quad.find(id);
                const int n = engine::mobs::creature_hit_shapes(g_creature_table.kinds[size_t(sheep)], w, 1.0f,
                                                                q == g_mob_quad.end() ? nullptr : &q->second, c);
                std::fprintf(f, "      the arc's end (%.2f %.2f %.2f) from the sheep, its body at (%.2f %.2f %.2f)\n", aim_end[0] - S[0],
                             aim_end[1] - S[1], aim_end[2] - S[2], w.pos[0] - S[0], w.pos[1] - S[1], w.pos[2] - S[2]);
                for (int i = 0; i < n; ++i)
                    std::fprintf(f, "      shape %d: (%.2f %.2f %.2f) to (%.2f %.2f %.2f), r %.2f\n", i, c[i].a[0] - S[0], c[i].a[1] - S[1],
                                 c[i].a[2] - S[2], c[i].b[0] - S[0], c[i].b[1] - S[1], c[i].b[2] - S[2], c[i].r);
            }
            const uint64_t hits0 = g_thrown_hits;
            const uint32_t t = throw_release();
            for (int i = 0; i < 300 && D.flying() > 0; ++i) {
                tick();
                const engine::Drops::Drop* q = find(t);
                if (q && i < 40 && i % 3 == 0)
                    std::fprintf(f, "      %2d: (%.2f %.2f %.2f) from the sheep, untouched %d, struck %d\n", i, q->pos[0] - S[0],
                                 q->pos[1] - S[1], q->pos[2] - S[2], int(engine::Drops::untouched(*q)), int(q->struck));
            }
            const engine::mobs::Mob* m = g_creatures.find_live(id);
            const float h1 = m ? m->health : 0.0f;
            const engine::Drops::Drop* d = find(t);
            std::snprintf(buf, sizeof buf, "C1 the arc ends on it, the throw hits it once: health %.2f -> %.2f, %llu blow",
                          h0, h1, (unsigned long long)(g_thrown_hits - hits0));
            check(std::fabs(h0 - h1 - creature_through(sheep, g_items[torch].tool)) < 1e-4f && g_thrown_hits == hits0 + 1, buf);
            const auto fire = g_afflicted.find(id);
            const float fm = fire == g_afflicted.end() ? 0.0f : fire->second.a.meter[engine::kBurning];
            const bool alight = fire != g_afflicted.end() && fire->second.a.on(engine::kBurning);
            std::snprintf(buf, sizeof buf, "C1 and its flame took: alight %d, or %.1f built", alight ? 1 : 0, fm);
            check(alight || fm > 0.0f, buf);
            const float off = d ? std::sqrt((d->pos[0] - S[0]) * (d->pos[0] - S[0]) + (d->pos[2] - S[2]) * (d->pos[2] - S[2])) : -1.0f;
            std::snprintf(buf, sizeof buf, "C1 and it drops there, still burning, %.2f m from the sheep", off);
            check(d && d->lit && off >= 0.0f && off < 4.0f, buf);
        }
        check(done, "C1 a clear throw at a sheep 6 m off");
        g_creatures.clear();
    }

    // ---- D. a save --------------------------------------------------------------
    std::fprintf(f, "\nD. through a save\n");
    {
        D.clear();
        equip_item("torch");
        g_camera.pitch = 0.0f;
        hold(0.3f);
        for (int k = 0; k < 32; ++k) {       // onto dry land: the sea puts it out
            g_camera.yaw = 0.4f + float(k) * 0.1963495f;
            float from[3], vel[3];
            throw_launch(g_items[torch].thrown, g_throw.charge(), from, vel);
            ThrowArc a;
            throw_arc(from, vel, a);
            if (a.landed && !a.creature && a.end[1] > home[1] - 1.0f && a.end[1] > 1.5f) break;
        }
        const uint32_t id = throw_release();
        for (int i = 0; i < 600 && D.flying() > 0; ++i) tick();
        const engine::Drops::Drop* d = find(id);
        const engine::Drops::Drop was = d ? *d : engine::Drops::Drop();
        std::string err;
        bool mis = false;
        const bool ok = d && D.save("build/throw_drops.bin", 0x27u, err) && (D.clear(), D.load("build/throw_drops.bin", 0x27u, err, mis));
        tick();
        const engine::Drops::Drop* b = D.drops().size() == 1 ? &D.drops()[0] : nullptr;
        std::fprintf(f, "      found %d ok %d; %zu drops, shape %d lit %d (was %d) flying %d, y %.3f (was %.3f), %zu lights\n", int(d != nullptr),
                     int(ok), D.drops().size(), b ? int(b->shape) : -1, b ? int(b->lit) : -1, int(was.lit), b ? int(b->flying) : -1,
                     b ? b->pos[1] : 0.0f, was.pos[1], g_thrown_light.size());
        check(ok && b && b->shape == engine::Drops::Shape::Held && b->lit && !b->flying && b->item == "torch" &&
                  std::memcmp(b->pos, was.pos, sizeof was.pos) == 0 && std::memcmp(b->rot, was.rot, sizeof was.rot) == 0 &&
                  g_thrown_light.size() == 1, "D1 it comes back where it lay, burning, with its light " + err);
        std::remove("build/throw_drops.bin");

        // The picture: the player, the torch lying in the dark, and an arc.
        if (b) {
            const float at[3] = {b->pos[0], b->pos[1], b->pos[2]};
            auto still = [&](const char* path) {
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                std::string e2;
                g_renderer.capture(v, path, e2);
                std::fprintf(f, "      %s %s\n", path, e2.c_str());
            };
            look_at(at);
            for (int i = 0; i < 30; ++i) { tick(); frame(); }
            still("build/throw_torch.bmp");
            const float cx = at[0] - home[0], cz = at[2] - home[2], cl = std::sqrt(cx * cx + cz * cz) + 1e-3f;
            const engine::Camera keep = g_camera;
            g_camera.x = at[0] - cx / cl * 1.6f;
            g_camera.z = at[2] - cz / cl * 1.6f;
            g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, at[1] + 3.0f) + 1.3f;
            g_camera.yaw = std::atan2(at[0] - g_camera.x, at[2] - g_camera.z);
            g_camera.pitch = std::atan2(at[1] - g_camera.y, 1.6f);
            for (int i = 0; i < 10; ++i) frame();
            still("build/throw_close.bmp");
            g_camera = keep;
            equip_item("torch");
            g_camera.pitch = 0.0f;
            hold(0.6f);
            for (int i = 0; i < 10; ++i) { g_throw.nudge(0.0f); tick(); frame(); }
            still("build/throw_arc.bmp");
            g_throw.cancel();
            tick();
        }
    }

    // ---- E. the ground dug out from under it --------------------------------------
    std::fprintf(f, "\nE. what it lay on taken away\n");
    if (D.drops().size() == 1) {
        const uint32_t id = D.drops()[0].id;
        const float at[3] = {D.drops()[0].pos[0], D.drops()[0].pos[1], D.drops()[0].pos[2]};
        g_world.dig(at[0], at[1] - 0.5f, at[2], 2.0f, -4.0f, 1);
        for (int i = 0; i < 300; ++i) { tick(); frame(); }
        const engine::Drops::Drop* d = find(id);
        std::fprintf(f, "      ground under it now %.2f, it lay at %.2f, %.1f m from the feet\n", g_world.ground_below(at[0], at[2], at[1] + 0.5f),
                     at[1], std::sqrt((at[0] - g_feet[0]) * (at[0] - g_feet[0]) + (at[2] - g_feet[2]) * (at[2] - g_feet[2])));
        std::snprintf(buf, sizeof buf, "E1 the ground dug away, it falls %.2f m into the hole and lies there", d ? at[1] - d->pos[1] : 0.0f);
        check(d && !d->flying && at[1] - d->pos[1] > 0.8f && at[1] - d->pos[1] < 4.0f && d->lit, buf);
    } else check(false, "E1 there is no torch to undermine");

    // ---- F. the sea -----------------------------------------------------------------
    std::fprintf(f, "\nF. thrown into the sea\n");
    {
        float P[3] = {0, 0, 0}, dir = 0.0f;
        bool found = false;
        for (float r = 10.0f; r < 1500.0f && !found; r += 10.0f)
            for (int k = 0; k < 48 && !found; ++k) {
                const float a = float(k) * 0.1308997f;
                const float x = home[0] + std::sin(a) * r, z = home[2] + std::cos(a) * r;
                const float h = wg.height(x, z);
                if (h < 0.8f || h > 2.5f) continue;
                for (int j = 0; j < 16 && !found; ++j) {
                    const float b = float(j) * 0.3926991f;
                    bool deep = true;
                    for (float s = 9.0f; s <= 20.0f; s += 2.0f)
                        deep = deep && wg.height(x + std::sin(b) * s, z + std::cos(b) * s) < -1.5f;
                    if (!deep) continue;
                    P[0] = x; P[1] = h; P[2] = z;
                    dir = b;
                    found = true;
                }
            }
        check(found, "F1 a shore with deep water in front of it");
        if (found) {
            D.clear();
            stand(P[0], P[1] + 1.0f, P[2], 300);
            equip_item("torch");
            g_camera.yaw = dir;
            g_camera.pitch = 0.05f;
            hold(0.85f);
            float from[3], vel[3];
            throw_launch(g_items[torch].thrown, g_throw.charge(), from, vel);
            ThrowArc a;
            throw_arc(from, vel, a);
            const uint32_t id = throw_release();
            for (int i = 0; i < 360; ++i) tick();
            const engine::Drops::Drop* d = find(id);
            std::snprintf(buf, sizeof buf, "F1 the arc ends on the water (%.2f m); the torch floats at %.2f m, out, with no light left",
                          a.end[1], d ? d->pos[1] : -99.0f);
            check(a.landed && std::fabs(a.end[1]) < 0.05f && d && std::fabs(d->pos[1]) < 2.0f && !d->lit && g_thrown_light.empty(), buf);
        }
    }
    // ---- G. the spear -----------------------------------------------------------------
    std::fprintf(f, "\nG. the spear\n");
    const int spear = g_items.find("spear");
    check(spear >= 0 && g_items[spear].thrown.has && g_items[spear].thrown.point && g_items[spear].thrown.auto_pickup &&
              g_items[spear].thrown.quick == 0.75f, "the spear flies point first, quick at 75%, and is taken back by coming near");
    if (spear < 0 || !g_items[spear].thrown.has) return finish();
    {
        const engine::player::ThrowStats& t = g_items[spear].thrown;
        g_throw.cancel();
        new_game(12.0f);
        g_renderer.set_time_of_day(12.0f);
        D.clear();
        stand(home[0], home[1] + 1.0f, home[2], 240);
        auto wait = [&](float s) { for (float u = 0.0f; u < s; u += dt) tick(); };
        auto to_rest = [&]() { for (int i = 0; i < 600 && D.flying() > 0; ++i) tick(); };

        // How squarely a quick throw from here meets what it ends in: 1 head on, 0
        // along it. Under kSkid (drops.cpp, twelve degrees) it skids off.
        const float kSkid = 0.2f;
        auto bite = [&](const ThrowArc& a) {
            const size_t c = a.p.size();
            if (!a.landed || a.creature || c < 6) return -1.0f;
            float dir[3], p0[3], p1[3], n[3] = {0, 0, 0}, l = 0.0f;
            for (int q = 0; q < 3; ++q) { dir[q] = a.p[c - 3 + size_t(q)] - a.p[c - 6 + size_t(q)]; l += dir[q] * dir[q]; }
            l = std::sqrt(l);
            if (l < 1e-4f) return -1.0f;
            for (int q = 0; q < 3; ++q) { dir[q] /= l; p0[q] = a.end[q] - dir[q] * 0.5f; p1[q] = a.end[q] + dir[q] * 0.5f; }
            if (g_physics.point_ray(p0, p1, n) < 0.0f) return -1.0f;
            return -(n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2]);
        };

        // G1. A click with no aim: 75% of the hardest speed, it ends where that
        // path does, stuck in by its point -- unless it met it too flat, and then
        // it skids. Within 0.05 of the line, bumpy ground may answer either way.
        float worst = 0.0f;
        int stuck = 0, thrown = 0, square = 0, wrong = 0;
        bool speeds = true, along = true;
        for (int k = 0; k < 6; ++k) {
            D.clear();
            wait(1.5f);
            equip_item("spear");
            g_camera.yaw = 0.4f + 1.0472f * float(k);
            g_camera.pitch = -0.12f;
            place_walk_camera(0.0f);
            float from[3], vel[3];
            throw_launch(t, engine::player::charge_for(t, t.quick), from, vel, true);
            ThrowArc a;
            throw_arc(from, vel, a, D.held_reach("spear"));
            if (!a.landed || a.creature || a.end[1] < 0.3f) continue;
            click(true);
            if (D.drops().empty()) continue;
            ++thrown;
            const uint32_t id = D.drops().back().id;
            const float v = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
            speeds = speeds && std::fabs(v - 0.75f * t.speed_max) < 0.01f;
            for (int i = 0; i < 3; ++i) tick();
            if (const engine::Drops::Drop* d = find(id)) {
                const float y[3] = {0.0f, 1.0f, 0.0f};
                float w[3];
                engine::build::piece_dir(d->rot, y, w);
                const float s = std::sqrt(d->fly_v[0] * d->fly_v[0] + d->fly_v[1] * d->fly_v[1] + d->fly_v[2] * d->fly_v[2]);
                if (d->point) along = along && (w[0] * d->fly_v[0] + w[1] * d->fly_v[1] + w[2] * d->fly_v[2]) / s > 0.999f;
            }
            float tip[3] = {0, 0, 0};
            bool in = false;
            for (int i = 0; i < 300 && !in; ++i) {
                const engine::Drops::Drop* d = find(id);
                if (!d || (d->flying && !d->point)) break;       // skidded
                if (d->stuck) { in = true; for (int q = 0; q < 3; ++q) tip[q] = d->tip[q]; break; }
                tick();
            }
            const float b = bite(a);
            square += b > kSkid + 0.05f;
            const bool amiss = in ? b < kSkid - 0.05f : b > kSkid + 0.05f;
            wrong += amiss;
            if (!in) {
                std::fprintf(f, "      yaw %.2f: skids off, met at %.2f\n", g_camera.yaw, b);
                continue;
            }
            ++stuck;
            const float off = std::sqrt((tip[0] - a.end[0]) * (tip[0] - a.end[0]) + (tip[1] - a.end[1]) * (tip[1] - a.end[1]) +
                                        (tip[2] - a.end[2]) * (tip[2] - a.end[2]));
            worst = (std::max)(worst, off);
            std::fprintf(f, "      yaw %.2f: stuck %.2f m out, %.2f m from its path's end\n", g_camera.yaw,
                         std::sqrt((tip[0] - from[0]) * (tip[0] - from[0]) + (tip[2] - from[2]) * (tip[2] - from[2])), off);
        }
        std::snprintf(buf, sizeof buf, "G1 %d of %d quick throws stuck in, at worst %.2f m from their path's end; %d met it squarely, %d did not do as their angle says",
                      stuck, thrown, worst, square, wrong);
        check(thrown >= 5 && square >= 3 && wrong == 0 && worst < 0.25f, buf);
        check(speeds, "G1 every one left at 75% of the hardest speed");
        check(along, "G1 and flew point first");

        // G2. Its blow goes with the speed it hits at.
        float took[3] = {0, 0, 0}, at_v[3] = {0, 0, 0};
        const float charges[3] = {0.0f, engine::player::charge_for(t, t.quick), 1.0f};
        for (int c = 0; sheep >= 0 && c < 3; ++c) {
            for (int k = 0; k < 16 && took[c] == 0.0f; ++k) {
                g_creatures.clear();
                D.clear();
                wait(1.0f);
                const float a = float(k) * 0.3926991f;
                const float x = home[0] + std::sin(a) * 5.0f, z = home[2] + std::cos(a) * 5.0f;
                const float S[3] = {x, g_world.ground_below(x, z, home[1] + 4.0f), z};
                const uint32_t id = g_creatures.spawn_at(sheep, S, a + 1.5708f, g_clock.seconds(), 0);
                g_creatures.find_live(id)->health = 500.0f;      // to live through all of it
                for (int i = 0; i < 20; ++i) tick();
                equip_item("spear");
                g_throw.begin();
                g_throw.nudge(charges[c] * 10.0f);
                uint32_t on = 0;
                for (int j = 0; j < 600 && on != id; ++j) {
                    g_camera.yaw = a + (float(j % 10) - 4.5f) * 0.03f;
                    g_camera.pitch = 0.25f - 0.01f * float(j / 10);
                    float from[3], vel[3];
                    throw_launch(t, g_throw.charge(), from, vel);
                    ThrowArc arc;
                    throw_arc(from, vel, arc, D.held_reach("spear"));
                    on = arc.creature && arc.end[1] < S[1] + 0.65f && arc.end[1] > S[1] + 0.35f ? arc.creature : 0;
                }
                if (on != id) { g_throw.cancel(); continue; }
                const uint32_t s = throw_release();
                for (int i = 0; i < 120; ++i) {
                    if (const engine::Drops::Drop* d = find(s))
                        if (d->point) at_v[c] = std::sqrt(d->fly_v[0] * d->fly_v[0] + d->fly_v[1] * d->fly_v[1] + d->fly_v[2] * d->fly_v[2]);
                    tick();
                }
                if (const engine::mobs::Mob* m = g_creatures.find_live(id)) took[c] = 500.0f - m->health;
            }
        }
        std::snprintf(buf, sizeof buf, "G2 a sheep loses %.1f at the weakest throw (%.1f m/s), %.1f at the quick one (%.1f), %.1f at the "
                                       "hardest (%.1f)", took[0], at_v[0], took[1], at_v[1], took[2], at_v[2]);
        bool scaled = took[0] > 0.0f && took[1] > took[0] && took[2] > took[1];
        for (int c = 0; c < 3; ++c) scaled = scaled && std::fabs(took[c] - creature_through(sheep, g_items[spear].tool) * t.damage * at_v[c] / t.speed_max) < 0.07f * t.damage;
        check(scaled, buf);
        g_creatures.clear();

        // G3. Walked up to, it comes back to the hand with no key pressed.
        D.clear();
        wait(1.5f);
        equip_item("spear");
        uint32_t id = 0;
        for (int k = 0; k < 16 && !id; ++k) {
            g_camera.yaw = 0.4f + float(k) * 0.3926991f;
            g_camera.pitch = -0.15f;
            float from[3], vel[3];
            throw_launch(t, engine::player::charge_for(t, t.quick), from, vel, true);
            ThrowArc a;
            throw_arc(from, vel, a, D.held_reach("spear"));
            const float gx = a.end[0] - home[0], gz = a.end[2] - home[2];
            if (!a.landed || std::fabs(a.end[1] - g_world.ground_below(a.end[0], a.end[2], a.end[1] + 0.5f)) > 0.2f ||
                gx * gx + gz * gz < 16.0f || a.end[1] < 1.5f || bite(a) < kSkid + 0.1f) continue;
            id = throw_release(true);
        }
        to_rest();
        wait(1.0f);
        const engine::Drops::Drop* d = find(id);
        const bool left = d && g_surv.inventory().count_of(spear) == 0 && bare_handed();
        check(left, "G3 thrown, it stays where it is and the hand is empty");
        if (d) {
            const engine::Drops::Drop was = *d;
            // G4. A save keeps it stuck in.
            std::string err;
            bool mis = false;
            const bool ok = D.save("build/throw_drops.bin", 0x27u, err) && (D.clear(), D.load("build/throw_drops.bin", 0x27u, err, mis));
            wait(3.0f);
            const engine::Drops::Drop* b = D.drops().size() == 1 ? &D.drops()[0] : nullptr;
            check(ok && was.stuck && b && b->stuck && !b->flying && std::memcmp(b->pos, was.pos, sizeof was.pos) == 0,
                  "G4 through a save it is stuck in where it was, three seconds on " + err);
            std::remove("build/throw_drops.bin");
            {
                const float dx = was.pos[0] - home[0], dz = was.pos[2] - home[2], l = std::sqrt(dx * dx + dz * dz);
                const engine::Camera keep = g_camera;
                g_camera.x = was.pos[0] - dx / l * 0.6f + dz / l * 2.4f;
                g_camera.z = was.pos[2] - dz / l * 0.6f - dx / l * 2.4f;
                g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, was.pos[1] + 3.0f) + 1.5f;
                g_camera.yaw = std::atan2(was.pos[0] - g_camera.x, was.pos[2] - g_camera.z);
                g_camera.pitch = std::atan2(was.pos[1] - 0.2f - g_camera.y, 2.5f);
                for (int i = 0; i < 20; ++i) frame();
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                std::string e2;
                g_renderer.capture(v, "build/throw_spear.bmp", e2);
                std::fprintf(f, "      build/throw_spear.bmp %s\n", e2.c_str());
                g_camera = keep;
            }
            const float dx = home[0] - was.pos[0], dz = home[2] - was.pos[2], l = std::sqrt(dx * dx + dz * dz);
            auto stand_off = [&](float m) {
                const float x = was.pos[0] + dx / l * m, z = was.pos[2] + dz / l * m;
                g_physics.place_character(x, g_world.ground_below(x, z, was.pos[1] + 2.0f) + 0.2f, z);
                wait(0.5f);
            };
            stand_off(3.6f);
            const bool far_left = D.drops().size() == 1;
            stand_off(1.2f);
            check(far_left && D.drops().empty() && g_surv.hand() == engine::player::ToolUse::Weapon &&
                      g_surv.inventory().count_of(spear) == 1,
                  "G3 left alone from 3.6 m, taken back into the hand from 1.2 m with no key");
        }

        // G5. Up a tree: it sticks in the trunk, and works loose to where it can be reached.
        {
            bool tried = false, in = false, down = false;
            float up_m = 0.0f, end_m = 0.0f;
            std::vector<worldgen::TreeInstance> near_trees;
            for (const worldgen::TreeInstance& tr : g_world.tree_field().standing()) {
                const float dx = tr.x - home[0], dz = tr.z - home[2];
                if (dx * dx + dz * dz < 60.0f * 60.0f && tr.height > 14.0f) near_trees.push_back(tr);
            }
            for (size_t k = 0; k < near_trees.size() && k < 25 && !tried; ++k) {
                const worldgen::TreeInstance& tr = near_trees[k];
                const float a = std::atan2(home[0] - tr.x, home[2] - tr.z);
                const float x = tr.x + std::sin(a) * 5.0f, z = tr.z + std::cos(a) * 5.0f;
                D.clear();
                g_physics.place_character(x, g_world.ground_below(x, z, tr.y + 6.0f) + 0.3f, z);
                wait(0.7f);
                equip_item("spear");
                g_throw.begin();
                g_throw.nudge(10.0f);
                for (int j = 0; j < 200 && !tried; ++j) {
                    g_camera.yaw = std::atan2(tr.x - g_feet[0], tr.z - g_feet[2]) + 0.056f +
                                   (float(j % 5) - 2.0f) * 0.006f;     // its middle: at the edge it skids off, rightly
                    g_camera.pitch = 0.62f + 0.01f * float(j / 5);
                    float from[3], vel[3];
                    throw_launch(t, 1.0f, from, vel);
                    ThrowArc arc;
                    throw_arc(from, vel, arc, D.held_reach("spear"));
                    const float ex = arc.end[0] - tr.x, ez = arc.end[2] - tr.z;
                    if (!arc.landed || arc.creature || ex * ex + ez * ez > 1.0f || arc.end[1] < tr.y + 3.8f) continue;
                    tried = true;
                    up_m = arc.end[1] - tr.y;
                }
                if (!tried) { g_throw.cancel(); continue; }
                const uint32_t s = throw_release();
                wait(1.0f);
                in = find(s) && find(s)->stuck;
                // Out of reach of its fall, so it is seen lying there.
                wait(4.5f);
                if (const engine::Drops::Drop* q0 = find(s))
                    std::fprintf(f, "      4.5 s on: stuck %d, flying %d, %.2f m over the ground\n", int(q0->stuck), int(q0->flying),
                                 q0->pos[1] - g_world.ground_below(q0->pos[0], q0->pos[2], q0->pos[1] + 0.3f));
                to_rest();
                const engine::Drops::Drop* q = find(s);
                const bool back = !q && g_surv.inventory().count_of(spear) == 1;   // it fell to them
                end_m = q ? q->pos[1] - g_world.ground_below(q->pos[0], q->pos[2], q->pos[1] + 0.3f) : 0.0f;
                down = back || (q && !q->stuck && !q->flying && end_m < 1.5f);
            }
            std::snprintf(buf, sizeof buf, "G5 stuck %.1f m up a trunk (%d), it works loose and comes down (%.2f m over the ground)",
                          up_m, int(in), end_m);
            check(tried && in && down, buf);
        }

        // G7. The next one takes over the hotkey it was thrown from and is the
        // one marked in hand; fetched back, it returns to that hotkey.
        {
            g_physics.place_character(home[0], home[1] + 0.3f, home[2]);
            D.clear();
            wait(1.5f);
            engine::player::Inventory& inv = g_surv.inventory();
            while (inv.count_of(spear) > 0) inv.remove(spear, 1);
            for (int i = 0; i < 8; ++i) if (!inv.at(i).empty()) inv.take(i, inv.at(i).count);
            g_surv.give(spear, 1);
            g_surv.give(spear, 1);
            int first = -1, second = -1;
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (!inv.at(i).empty() && inv.at(i).item == spear) (first < 0 ? first : second) = i;
            const bool set = second >= 0 && g_surv.move_slot(first, 3) && g_surv.move_slot(second, 20);
            if (bare_handed() || g_surv.equipped() != 3) g_surv.use_slot(3);
            // Down at the ground, where it sticks: G7b counts one landing.
            g_camera.yaw = 0.4f;
            g_camera.pitch = -0.4f;
            place_walk_camera(0.0f);
            const uint32_t a = throw_release(true);
            std::snprintf(buf, sizeof buf, "G7 thrown from hotkey 4, the one in the bag moves to it and is in hand (slot %d, bag slot empty %d)",
                          g_surv.equipped() + 1, int(inv.at(20).empty()));
            check(set && a && g_surv.equipped() == 3 && !inv.at(3).empty() && inv.at(3).item == spear && inv.at(20).empty(), buf);
            wait(t.recover_s + 0.1f);
            throw_release(true);
            const bool none = bare_handed() && inv.at(3).empty();
            to_rest();
            if (const engine::Drops::Drop* q = find(a)) {
                const float p[3] = {q->pos[0], q->pos[1], q->pos[2]};
                g_physics.place_character(p[0], g_world.ground_below(p[0], p[2], p[1] + 2.0f) + 0.2f, p[2]);
                wait(0.4f);
            }
            std::snprintf(buf, sizeof buf, "G7 both thrown the hand is empty (%d); fetched, it is back in hotkey %d", int(none), g_surv.equipped() + 1);
            check(none && g_surv.equipped() == 3 && inv.at(3).item == spear, buf);
            const float cost = g_items.wear.contact[int(engine::player::ToolUse::Weapon)][engine::player::kTouchGround];
            const float lost = inv.at(3).wear * g_items[spear].durability;
            std::snprintf(buf, sizeof buf, "G7b ... %.2f points the worse for landing (%.2f)", lost, cost);
            check(std::fabs(lost - cost) < 0.01f, buf);
            // G8. Into something solid, it is ruined: a post put in its way.
            g_physics.place_character(home[0], home[1] + 0.3f, home[2]);
            D.clear();
            wait(1.5f);
            while (inv.count_of(spear) > 0) inv.remove(spear, 1);
            equip_item("spear");
            g_camera.yaw = 0.4f;
            g_camera.pitch = 0.0f;
            place_walk_camera(0.0f);
            float leaves[3], how[3];
            throw_launch(t, engine::player::charge_for(t, t.quick), leaves, how, true);
            const float hl = std::sqrt(how[0] * how[0] + how[2] * how[2]);
            const float foot[3] = {leaves[0] + how[0] / hl * 4.0f, leaves[1] - 2.5f, leaves[2] + how[2] / hl * 4.0f};
            const float head[3] = {foot[0], leaves[1] + 2.5f, foot[2]};
            const uint32_t post = g_physics.add_static_capsule(foot, head, 0.25f);
            const uint32_t into = throw_release(true);
            for (int i = 0; i < 20 && !(find(into) && find(into)->stuck); ++i) tick();
            tick();
            const engine::Drops::Drop* q = find(into);
            const float ruin = q ? q->wear * g_items[spear].durability : 0.0f;
            const float least = (std::min)(g_items[spear].contact_cost(g_items.wear, engine::player::kTouchWoodHard),
                                           g_items[spear].contact_cost(g_items.wear, engine::player::kTouchPiece));
            if (!q) std::fprintf(f, "      G8 it is not lying there\n");
            else std::fprintf(f, "      G8 stuck %d, %.2f m from the post's middle\n", int(q->stuck), std::hypot(q->tip[0] - foot[0], q->tip[2] - foot[2]));
            std::snprintf(buf, sizeof buf, "G8 thrown into a post it loses %.0f of its %.0f points (landing on the ground %.0f)", ruin,
                          g_items[spear].durability, cost);
            check(q && q->stuck && ruin >= least && ruin >= 0.2f * g_items[spear].durability, buf);
            g_physics.remove_body(post);
        }

        // G6. A second click straight after the first throws nothing.
        g_physics.place_character(home[0], home[1] + 0.3f, home[2]);
        D.clear();
        wait(1.5f);
        while (g_surv.inventory().count_of(spear) < 2 && g_surv.give(spear, 1) == 0) {}
        equip_item("spear");
        g_camera.pitch = 0.1f;
        click(true);
        const size_t one = D.drops().size();
        g_want_quick = true;
        throw_frame(1.0f / 60.0f);
        const bool idle = !g_arm.on;
        const size_t still_one = D.drops().size();
        wait(t.recover_s + 0.1f);
        click(true);
        std::snprintf(buf, sizeof buf, "G6 two spears: %zu thrown, %zu after a second click at once, %zu once recovered", one, still_one,
                      D.drops().size());
        check(one == 1 && idle && still_one == 1 && D.drops().size() == 2, buf);

        // ---- H. the arm behind it (docs/adr-030) ------------------------------
        std::fprintf(f, "\nH. the arm: the wind-up, letting go, and the thrust's step\n");
        const engine::Move* tm = g_moves.find(t.move);
        const engine::player::ToolStats thrust = g_items[spear].tool;
        const engine::Move* sm = g_moves.find(thrust.move);
        check(tm && sm, "H the spear's throw and thrust are moves (moves.json)");
        auto ready = [&]() {
            g_physics.place_character(home[0], home[1] + 0.3f, home[2]);
            D.clear();
            g_throw.cancel();
            g_arm = ThrowArm();
            wait(1.5f);
            if (g_surv.inventory().count_of(spear) == 0) g_surv.give(spear, 1);
            equip_item("spear");
            g_camera.yaw = 0.4f;
            g_camera.pitch = 0.1f;
        };
        ready();
        const float took_q = click(true);
        const bool gone = held_item_now() < 0;
        float u = -2.0f;
        const bool follows = move_now(u) == tm && u >= 0.0f && u < 0.1f;
        std::snprintf(buf, sizeof buf, "H1 a quick throw leaves the hand %.3f s after the click (%.2f back, %.2f through), the hand then empty (%d) and following through (%d)",
                      took_q, t.draw_s, t.release_s, int(gone), int(follows));
        check(std::fabs(took_q - t.draw_s - t.release_s) < 1.6f * dt && gone && follows, buf);
        ready();
        g_throw.begin();
        float d_at[3] = {0, 0, 0};
        const float at_s[3] = {t.draw_s * 0.5f, t.charge_s * 0.5f, t.charge_s + 0.05f};
        float held_s = 0.0f;
        for (int c = 0; c < 3; ++c) { while (held_s < at_s[c]) { tick(); held_s += dt; } d_at[c] = g_arm.draw; }
        const float took_a = click(false);
        std::snprintf(buf, sizeof buf, "H2 aiming, the arm is %.2f, %.2f, %.2f of the way back after %.2f, %.2f, %.2f s; a click then lets go in %.3f s",
                      d_at[0], d_at[1], d_at[2], at_s[0], at_s[1], at_s[2], took_a);
        check(d_at[0] > 0.2f && d_at[0] < 0.55f && std::fabs(d_at[1] - 0.75f) < 0.05f && d_at[2] > 0.99f &&
                  took_a > 0.0f && std::fabs(took_a - t.release_s) < 1.6f * dt, buf);
        ready();
        g_throw.begin();
        for (int i = 0; i < 40; ++i) tick();
        g_want_throw = true;
        throw_frame(0.0f);
        g_throw.cancel();                       // the right button let go as the arm comes through
        for (int i = 0; i < 12; ++i) tick();
        const bool went = D.drops().size() == 1;
        ready();
        g_want_quick = true;
        throw_frame(0.0f);
        for (int i = 0; i < 6; ++i) tick();
        g_surv.use_slot(g_surv.equipped());     // put away half way back
        for (int i = 0; i < 40; ++i) tick();
        check(went && D.drops().empty() && g_surv.inventory().count_of(spear) == 1,
              "H3 letting the aim go does not stop a throw already coming through; putting the spear away does");
        // H4. THE THRUST carries the body its `travel`, whichever way it faces,
        // and the blow lands on time. A walk already faster gets nothing on top.
        auto thrust_go = [&](float yaw, float walk, float& landed) {
            g_camera.yaw = yaw;
            g_camera.pitch = 0.0f;
            const float a[3] = {g_feet[0], g_feet[1], g_feet[2]};
            const float fx = std::sin(yaw), fz = std::cos(yaw);
            g_swing.clear();
            start_swing(thrust);
            landed = -1.0f;
            for (int i = 0; g_swing.busy() && i < 120; ++i) {
                step_window_physics(dt, tsim, fx * walk, fz * walk, false, 0.0f);
                update_character(dt, tsim, fx * walk, fz * walk);
                tsim += dt;
                if (g_swing.update(dt)) landed = float(i + 1) * dt;
            }
            return (g_feet[0] - a[0]) * fx + (g_feet[2] - a[2]) * fz;
        };
        std::vector<float> ways;
        float when = 0.0f, late = 0.0f;
        for (int k = 0; k < 8; ++k) {
            ready();
            ways.push_back(thrust_go(float(k) * 0.7853982f, 0.0f, when));
            late = (std::max)(late, std::fabs(when - thrust.impact_s));
        }
        std::sort(ways.begin(), ways.end());
        ready();
        const float run = thrust_go(0.4f, kJogSpeed, when);
        const float plain = kJogSpeed * (thrust.impact_s + thrust.recover_s);
        const float way = sm ? sm->travel(1.0f) : 0.0f;
        std::snprintf(buf, sizeof buf, "H4 a thrust carries the body %.2f to %.2f m over eight ways round (its travel %.2f), the blow within %.3f s of its time; at a jog %.2f m against %.2f without",
                      ways.front(), ways.back(), way, late, run, plain);
        check(way > 0.3f && std::fabs(ways[4] - way) < 0.08f && ways.back() < way + 0.08f && late < 1.6f * dt && run < plain + 0.25f, buf);
        // H5. Not over an edge.
        {
            ready();
            const float ey = g_feet[1];
            float n = 0.0f;
            const float px = home[0] + 3.4f, pz = home[2];
            for (int i = 0; i < 2; ++i) g_world.dig(px, ey - 1.5f - float(i), pz, 3.0f, -4.0f, 1);
            for (int i = 0; i < 40; ++i) { tick(); frame(); }
            // Walk to the brink and stop there.
            for (int i = 0; i < 200; ++i) {
                const float foot[3] = {g_feet[0] + 0.55f, g_feet[1] + 0.6f, g_feet[2]}, down[3] = {0.0f, -1.0f, 0.0f};
                int prop = 0;
                if (g_physics.probe_ray(foot, down, 1.9f, prop) < 0.0f) break;
                step_window_physics(dt, tsim, 1.0f, 0.0f, false, 0.0f);
                tsim += dt;
            }
            const float brink = g_feet[0] - home[0], by = g_feet[1];
            n = thrust_go(1.5707963f, 0.0f, when);
            std::snprintf(buf, sizeof buf, "H5 at the brink of a pit %.2f m off, it steps %.2f m and stays up (%.2f m down)", brink, n, by - g_feet[1]);
            check(brink < 3.0f && std::fabs(n) < 0.12f && by - g_feet[1] < 0.3f, buf);
        }
        g_swing.clear();
    }
    // S. On the run: a soft throw is overtaken at a sprint, and must not be
    // knocked out of the world (physics_world.cpp's bump, 2026-12-26).
    {
        std::fprintf(f, "\nS. thrown at a sprint, each followed until it lies\n");
        const bool nav = g_nav_ok, vs = g_renderer.vsync();
        g_nav_ok = false;
        g_renderer.set_vsync(false);
        int lost = 0, n = 0;
        float top_ms = 0.0f;
        sweep(2, 1.0f / 60.0f, kSprintSpeed, "at a sprint", lost, n, top_ms);
        std::snprintf(buf, sizeof buf, "S %d torches thrown at a sprint, %d lost, the fastest %.1f m/s", n, lost, top_ms);
        check(n >= 12 && lost == 0 && top_ms < 45.0f, buf);
        g_nav_ok = nav;
        g_renderer.set_vsync(vs);
    }
    // L. How far a torch goes once it is down, on ground cut LEVEL for it: at the
    // start it is thrown over whatever slope the world has there. Last, since it digs.
    {
        std::fprintf(f, "\nL. down on the level\n");
        const bool nav = g_nav_ok, vs = g_renderer.vsync();
        g_nav_ok = false;
        g_renderer.set_vsync(false);
        const float half = 15.0f, r = 6.0f;
        float lo = 1e30f;
        for (float z = -half; z <= half; z += 2.0f)
            for (float x = -half; x <= half; x += 2.0f)
                lo = (std::min)(lo, g_world.ground_below(home[0] + x, home[2] + z, home[1] + 12.0f));
        for (float z = -half; z <= half; z += 2.0f)
            for (float x = -half; x <= half; x += 2.0f) g_world.dig(home[0] + x, lo + r, home[2] + z, r, -4.0f, 1);
        g_physics.place_character(home[0], lo + 0.3f, home[2]);
        for (int i = 0; i < 240; ++i) frame();
        stand(home[0], lo + 0.3f, home[2], 60);
        float far_m = 0.0f, sum = 0.0f, rough = 0.0f;
        int n = 0;
        for (int k = 0; k < 6; ++k) {
            D.clear();
            equip_item("torch");
            g_camera.yaw = 0.4f + 1.0472f * float(k);
            g_camera.pitch = 0.1f;
            for (int i = 0; i < 120; ++i) tick();
            hold(0.6f);
            const uint32_t id = throw_release();
            float at[3] = {0, 0, 0};
            bool down = false;
            for (int i = 0; i < 900 && D.flying() > 0; ++i) {
                tick();
                const engine::Drops::Drop* d = find(id);
                if (!d || !d->flying) break;
                if (d->grounded && !down) { down = true; for (int c = 0; c < 3; ++c) at[c] = d->pos[c]; }
            }
            const engine::Drops::Drop* d = find(id);
            if (!d || !down) continue;
            const float s = std::hypot(d->pos[0] - at[0], d->pos[2] - at[2]);
            rough = (std::max)(rough, std::fabs(g_world.ground_below(d->pos[0], d->pos[2], lo + 2.0f) - lo));
            std::fprintf(f, "      yaw %.2f: down %.2f m out, %.2f m on from there\n", g_camera.yaw,
                         std::hypot(at[0] - home[0], at[2] - home[2]), s);
            far_m = (std::max)(far_m, s);
            sum += s;
            ++n;
        }
        std::snprintf(buf, sizeof buf, "L having come down on the level (within %.2f m), it goes %.2f m on average, %.2f at most", rough,
                      n ? sum / float(n) : 0.0f, far_m);
        check(n >= 5 && rough < 0.3f && far_m < 5.0f, buf);
        g_nav_ok = nav;
        g_renderer.set_vsync(vs);
    }
    D.clear();
    g_captured = was_captured;
    return finish();
}
