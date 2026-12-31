// --bow-test (docs/adr-037 part 3): drawing, loosing, what an arrow does and where it
// ends up, through the window's own frames and its own left button.
// build/bow_test.txt, exit code = failures.
// --bow-stills: how it looks at rest, drawn and loosed, build/move_bow_*.
int run_bow_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const std::string& cl = args.hl;
    const bool look = cl.find("--bow-stills") != std::string::npos;
    FILE* f = std::fopen(look ? "build/bow_stills.txt" : "build/bow_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    using engine::Drops;
    using engine::mobs::Mob;
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    Drops& D = g_world.drops();
    const int bow = g_surv_ok ? g_items.find("bow") : -1, arrow = g_surv_ok ? g_items.find("arrow") : -1;
    check(bow >= 0 && arrow >= 0 && g_items[bow].bow.has && D.ready(), "items.json has a bow and what it looses");
    if (fails) { std::fclose(f); return fails; }
    const auto B = g_items[bow].bow;
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    // The window's order.
    float went = 0.0f;
    auto step = [&](float speed = 0.0f) {
        dodge_frame(dt, 0.0f, 1.0f, speed);
        guard_frame(dt, false);
        if (g_guard.up || g_archer.on) speed = (std::min)(speed, kWalkSpeed);
        went = speed;
        step_window_physics(dt, tsim, 0.0f, feet_held() ? 0.0f : speed, false, 0.0f);
        update_character(dt, tsim, 0.0f, speed);
        place_walk_camera(dt);
        tsim += dt;
        g_clock.run(dt);
        if (g_swing.update(dt)) land_swing(tsim);
        archer_frame(dt);
        drops_frame(dt);
        thrown_frame(dt);
        publish_creatures(dt, g_feet);
    };
    auto steps = [&](int n) { for (int i = 0; i < n; ++i) step(); };
    steps(90);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto bag = [&]() { return g_surv.inventory().count_of(arrow); };
    auto ready = [&](int arrows) {
        g_creatures.clear();
        g_combat.clear();
        g_minds.clear();
        D.clear();
        g_swing.clear();
        g_dodge = DodgeRun();
        g_poise = engine::Poise();
        g_archer = engine::player::BowDraw();
        new_game(12.0f);
        equip_item("bow");
        if (arrows) g_surv.give(arrow, arrows);
        g_camera.yaw = g_char_yaw = 0.0f;
        g_camera.pitch = -0.05f;
        g_physics.place_character(home[0], home[1] + 0.2f, home[2]);
        steps(30);
    };
    auto down = [&]() { SendMessageA(hwnd, WM_LBUTTONDOWN, 0, 0); };
    auto up = [&]() { SendMessageA(hwnd, WM_LBUTTONUP, 0, 0); };
    auto flying = [&]() -> const Drops::Drop* {
        for (const Drops::Drop& d : D.drops()) if (d.item == "arrow" && d.flying && !d.stuck) return &d;
        return nullptr;
    };
    // Drawn for `s` seconds and loosed; true if one flew.
    auto shoot = [&](float s) {
        down();
        for (float t = 0.0f; t < s; t += dt) step();
        up();
        step();
        return flying() != nullptr;
    };
    auto aim = [&](const float p[3]) {
        for (int i = 0; i < 40; ++i) {
            const float dx = p[0] - g_camera.x, dy = p[1] - g_camera.y, dz = p[2] - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            place_walk_camera(dt);
        }
    };

    if (look) {
        float hour = 12.0f;     // BIOMES_BOW_HOUR: the streak's stills, alone
        if (const char* e = std::getenv("BIOMES_BOW_HOUR")) hour = float(std::atof(e));
        const struct { const char* name; float yaw, pitch, dist, up; } views[] = {
            {"side", 1.5707963f, -0.05f, 2.7f, 0.95f}, {"front", 2.7f, -0.08f, 2.7f, 0.95f}, {"play", 0.0f, -0.12f, 3.0f, 1.5f}};
        for (const auto& w : views) {
            if (hour != 12.0f) break;
            ready(5);
            for (int k = 0; k < 8; ++k) {
                // At rest, three of the draw, held, loosed, recovering, running.
                if (k == 1) down();
                if (k == 5) { up(); step(); }
                if (k > 0 && k < 4) steps(16);
                if (k == 4) steps(20);
                if (k == 5) steps(2);
                if (k == 6) steps(10);
                if (k == 7) for (int i = 0; i < 40; ++i) step(kJogSpeed);
                publish_character();
                engine::Camera c = g_camera;
                c.yaw = w.yaw;
                c.pitch = w.pitch;
                float fw[3], r[3], u[3];
                c.basis(fw, r, u);
                const float out = w.name[0] == 'p' ? 0.8f : 0.0f;
                c.x = g_feet[0] - fw[0] * w.dist + r[0] * out;
                c.y = g_feet[1] + w.up - fw[1] * w.dist;
                c.z = g_feet[2] - fw[2] * w.dist + r[2] * out;
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, 0.0f, v);
                char path[160];
                std::snprintf(path, sizeof path, "build/move_bow_%s_%02d.bmp", w.name, k);
                std::string err;
                g_renderer.capture(v, path, err);
                const engine::MoveReport& m = g_anim.move_report();
                std::fprintf(f, "%s: draw %.2f, weight %.2f, hand short %.3f, elbow %.0f, wrist off the line %.0f %s\n", path, g_archer.draw, m.weight,
                             m.reach_short, m.elbow_deg, m.tilt_deg, err.c_str());
            }
        }
        // The streak, six frames out: from the player's eye and from the side.
        ready(5);
        g_clock.set(double(hour) * 3600.0);
        g_renderer.set_time_of_day(hour);
        g_camera.pitch = 0.03f;
        down();
        steps(60);
        const engine::Camera eye = g_camera;
        up();
        steps(7);
        publish_character();
        for (int k = 0; k < 2; ++k) {
            engine::Camera c = eye;
            if (k) {
                c.yaw = 1.5707963f;
                c.pitch = -0.05f;
                c.x = g_feet[0] - 7.0f;
                c.y = g_feet[1] + 2.0f;
                c.z = g_feet[2] + 4.0f;
            }
            engine::ViewConstants v = {};
            fill_view(c, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            for (int n = 0; n < 2; ++n) g_renderer.capture(v, k ? "build/bow_trail_side.bmp" : "build/bow_trail_eye.bmp", err);
        }
        std::fclose(f);
        return 0;
    }

    std::fprintf(f, "\nA. the draw\n");
    ready(5);
    float st0 = g_surv.stamina();
    down();
    step(kJogSpeed);
    check(g_archer.on && !g_swing.busy() && std::fabs(st0 - g_surv.stamina() - B.stamina) < 0.5f, "the left button draws, for its stamina, and swings nothing");
    check(went == kWalkSpeed, "drawing, a jog is a walk");
    for (float t = dt; t < B.draw_s * 0.5f - 0.5f * dt; t += dt) step();
    const float half = g_archer.draw;
    for (int i = 0; i < 60; ++i) step();
    std::snprintf(buf, sizeof buf, "half way through its time %.2f, and held on %.2f", half, g_archer.draw);
    check(std::fabs(half - 0.5f) < 0.03f && g_archer.draw == 1.0f, buf);
    const int hand = held_item_now();
    SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
    step();
    SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
    up();
    step();
    check(hand == arrow && !g_archer.on && bag() == 5 && D.drops().empty() && held_item_now() < 0, "the right button lets it down and the arrow is kept");
    check(!shoot(0.1f) && bag() == 5, "let go too soon nothing is loosed");
    g_surv.drain(1000.0f);
    down();
    step();
    check(!g_archer.on, "with no strength it is not drawn");
    up();
    ready(5);
    down();
    steps(60);
    g_surv.drain(g_surv.stamina() - 1.0f);
    steps(30);
    check(!g_archer.on && bag() == 5, "held till the arm gives out it is let down");
    up();
    ready(0);
    down();
    step();
    check(!g_archer.on, "with no arrows it is not drawn");
    up();
    ready(3);
    down();
    steps(10);
    g_poise.fore = true;
    wear_player(g_me, 1000.0f, 0.0f, 1.0f);
    step();
    check(g_poise.staggered() && !g_archer.on && bag() == 3, "a stagger takes it off the string");
    up();
    ready(3);
    down();
    steps(10);
    equip_item("club");
    step();
    check(!g_archer.on && bag() == 3, "and so does changing hands");
    up();
    ready(3);
    {
        const int sh = g_items.find("wooden_shield");
        g_surv.give(sh, 1);
        for (int k = 0; k < engine::player::Inventory::kSlots; ++k)
            if (!g_surv.inventory().at(k).empty() && g_surv.inventory().at(k).item == sh) { use_hotbar_slot(k); break; }
        SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
        step();
        check(g_surv.worn(engine::player::kWearShield) == sh && shield_on_arm(g_me) < 0 && !g_guard.up, "a shield is on the back, and a bow blocks nothing");
        SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
    }

    std::fprintf(f, "\nB. the flight\n");
    ready(5);
    g_camera.pitch = 0.06f;
    steps(2);
    check(shoot(1.2f) && bag() == 4, "fully drawn it flies, one out of the bag");
    steps(20);
    {
        const Drops::Drop* d = flying();
        const bool one = d && g_trails.size() == 1 && g_trails[0].at.size() > 15;
        const auto& q = one ? g_trails[0].at.back() : std::array<float, 4>{{0, 0, 0, 0}};
        check(one && std::hypot(q[0] - d->pos[0], q[2] - d->pos[2]) < 0.01f, "a streak follows it");
        steps(150);
        check(g_trails.empty(), "and fades");
    }
    ready(5);
    g_camera.pitch = 0.4f;
    steps(2);
    shoot(1.2f);
    {
        const Drops::Drop* d = flying();
        float p0[3], v0[3], fall[2] = {0, 0}, dist[2] = {15.0f, 30.0f};
        if (d) {
            for (int k = 0; k < 3; ++k) { p0[k] = d->pos[k]; v0[k] = d->fly_v[k]; }
            const float sp = std::sqrt(v0[0] * v0[0] + v0[1] * v0[1] + v0[2] * v0[2]), hz = std::hypot(v0[0], v0[2]);
            float px = 0.0f, pf = 0.0f;
            for (int i = 0; i < 90 && (d = flying()); ++i) {
                const float x = std::hypot(d->pos[0] - p0[0], d->pos[2] - p0[2]) * sp / hz;     // along the line it left on
                const float drop = p0[1] + v0[1] * x / sp - d->pos[1];
                for (int k = 0; k < 2; ++k)
                    if (px < dist[k] && x >= dist[k]) fall[k] = pf + (drop - pf) * (dist[k] - px) / (x - px);
                px = x;
                pf = drop;
                step();
            }
            std::snprintf(buf, sizeof buf, "at %.0f m/s it is %.2f m low at 15 m and %.2f at 30", sp, fall[0], fall[1]);
            check(sp > 57.0f && std::fabs(fall[0] - 0.7f) < 0.2f && std::fabs(fall[1] - 2.8f) < 0.5f, buf);
        }
    }
    ready(5);
    g_camera.pitch = 0.4f;
    steps(2);
    shoot(B.draw_s * 0.5f);
    {
        const Drops::Drop* d = flying();
        const float sp = d ? std::sqrt(d->fly_v[0] * d->fly_v[0] + d->fly_v[1] * d->fly_v[1] + d->fly_v[2] * d->fly_v[2]) : 0.0f;
        std::snprintf(buf, sizeof buf, "half drawn it goes at %.0f m/s", sp);
        check(sp > 34.0f && sp < 46.0f, buf);
    }

    down();
    steps(int(B.recover_s / dt) + 4);
    check(g_archer.on, "pressed again before the arm is back and held, it is drawn when it is");
    up();
    step();

    std::fprintf(f, "\nC. what it hits\n");
    auto put = [&](const char* kind, float d) {
        // On the ground it finds there, and clear to be seen.
        const float x = g_feet[0], z = g_feet[2] + d;
        const float p[3] = {x, g_world.ground_below(x, z, g_feet[1] + 8.0f), z};
        return g_creatures.spawn_at(g_creature_table.find(kind), p, 0.0f, g_clock.seconds());
    };
    auto health = [&](uint32_t id) { const Mob* m = g_creatures.find_live(id); return m ? m->health : 0.0f; };
    auto at_chest = [&](uint32_t id, float h) {
        const Mob* m = g_creatures.find_live(id);
        if (!m) return;
        const float p[3] = {m->pos[0], m->pos[1] + h, m->pos[2]};
        aim(p);
    };
    auto picture = [&](uint32_t id, const std::string& name) {
        const Mob* m = g_creatures.find_live(id);
        if (!m) return;
        engine::Camera c = g_camera;
        c.yaw = 0.9f;
        c.pitch = -0.1f;
        float fw[3], r[3], u[3];
        c.basis(fw, r, u);
        const float up = name[0] == 's' ? 1.1f : 0.6f;
        c.x = m->pos[0] - fw[0] * 2.4f;
        c.y = m->pos[1] + up - fw[1] * 2.4f;
        c.z = m->pos[2] - fw[2] * 2.4f;
        engine::ViewConstants v = {};
        fill_view(c, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        g_renderer.capture(v, ("build/bow_in_" + name + ".bmp").c_str(), err);
    };
    float full = 0.0f, sneak = 0.0f, weak = 0.0f;
    {
        ready(5);
        const uint32_t id = put("cyclops", 9.0f);
        steps(5);
        at_chest(id, 3.0f);
        const float h0 = health(id);
        shoot(1.2f);
        steps(40);
        sneak = h0 - health(id);
        steps(20);
        at_chest(id, 3.0f);
        const float h1 = health(id);
        shoot(1.2f);
        steps(40);
        full = h1 - health(id);
        steps(20);
        at_chest(id, 3.0f);
        const float h2 = health(id);
        shoot(B.draw_s * 0.4f);
        steps(50);
        weak = h2 - health(id);
        std::snprintf(buf, sizeof buf, "a cyclops takes %.1f unawares, %.1f once it knows, %.1f from a weak draw", sneak, full, weak);
        check(full > 10.0f && std::fabs(sneak / full - g_items[arrow].tool.sneak_mult) < 0.5f && weak > 0.0f && weak < 0.75f * full, buf);
        check(g_surv.skills().value(g_skills.find("bows")) > 0.0f, "and it trains the bow");
    }
    {
        ready(9);
        const uint32_t id = put("satyr", 9.0f);
        steps(5);
        g_minds.hurt(*g_creatures.find_live(id), 0.0f, g_feet, 0, g_me.id);
        int n = 0;
        while (n < 6 && g_creatures.find_live(id)) { at_chest(id, 1.1f); shoot(1.2f); steps(40); ++n; }
        std::snprintf(buf, sizeof buf, "a satyr that knows you is there falls to %d", n);
        check(n >= 2 && n <= 3, buf);
        const bool body = !g_corpses.empty() && g_corpses.back().id == id;
        check(body && int(g_arrow_draws.size()) == n && D.drops().empty(), "and falls with all of them in it (" + std::to_string(g_arrow_draws.size()) + ")");
        for (int i = 0; i < 900 && !g_corpses.empty(); ++i) step();
        step();
        check(g_corpses.empty() && g_body_arrows.empty(), "which go when its body does");
    }
    for (const char* kind : {"satyr", "goat"}) {
        ready(9);
        const uint32_t id = put(kind, 8.0f);
        steps(5);
        Mob* m = g_creatures.find_live(id);
        if (!m) { check(false, "a target"); continue; }
        m->health = 1000.0f;
        // Aimed once it is drawn, as a player does: the camera has gone over the shoulder.
        down();
        steps(60);
        at_chest(id, kind[0] == 's' ? 1.1f : 0.7f);
        up();
        step();
        steps(40);
        const bool in = g_arrow_draws.size() == 1;
        check(in, std::string("one stays in a ") + kind);
        if (!in) continue;
        auto local = [&](float o[3]) {      // where it is, in the creature's own frame
            const Mob* q = g_creatures.find_live(id);
            const float* a = g_arrow_draws[0].m;
            const float d[3] = {a[3] - q->pos[0], a[7] - q->pos[1], a[11] - q->pos[2]}, c = std::cos(q->yaw), s = std::sin(q->yaw);
            o[0] = c * d[0] - s * d[2]; o[1] = d[1]; o[2] = s * d[0] + c * d[2];
        };
        float a0[3], a1[3];
        local(a0);
        picture(id, std::string(kind) + "_0");
        m = g_creatures.find_live(id);
        m->pos[0] += 1.5f;
        m->yaw += 1.2f;
        steps(2);
        local(a1);
        const float off = std::sqrt((a1[0] - a0[0]) * (a1[0] - a0[0]) + (a1[1] - a0[1]) * (a1[1] - a0[1]) + (a1[2] - a0[2]) * (a1[2] - a0[2]));
        std::snprintf(buf, sizeof buf, "it goes and turns with it (%.2f m off where it was in it)", off);
        check(off < 0.12f && std::hypot(a0[0], a0[2]) < 1.2f, buf);
        picture(id, std::string(kind) + "_1");
        for (BodyArrow& a : g_body_arrows) a.t = a.stays_s + kArrowFade - 0.1f;
        steps(10);
        check(g_arrow_draws.empty(), "and is gone when its time is up");
    }

    std::fprintf(f, "\nD. where they end up\n");
    {
        ready(50);
        g_surv_run = false;     // its strength is section A's
        const float w0 = g_surv.inventory().at(g_surv.equipped()).wear;
        // At its feet, and flat along the ground, which a spear would skid off.
        for (int i = 0; i < 12; ++i) {
            const float mark[3] = {home[0], home[1] - 0.2f, home[2] + (i < 6 ? 3.5f : 14.0f)};
            if (i % 6 == 0) aim(mark);
            shoot(0.9f);
            steps(int(B.recover_s / dt) + 2);
        }
        steps(20);
        g_surv_run = true;
        int stuck = 0;
        float far_m = 0.0f;
        for (const Drops::Drop& d : D.drops()) {
            stuck += d.stuck ? 1 : 0;
            far_m = (std::max)(far_m, std::hypot(d.pos[0] - home[0], d.pos[2] - home[2]));
        }
        std::snprintf(buf, sizeof buf, "of 12 into the ground, steep and flat, %d stand where they hit, the furthest %.0f m off", stuck, far_m);
        check(bag() == 38 && stuck == 12 && far_m < 25.0f, buf);
        const float w1 = g_surv.inventory().at(g_surv.equipped()).wear;
        check(std::fabs((w1 - w0) * g_items[bow].durability - 12.0f * B.wear) < 0.5f, "and the bow is worn by each");
        {
            engine::Drops::Pick pick;
            const Drops::Drop& d = D.drops().front();
            const float eye[3] = {d.pos[0], d.pos[1] + 1.5f, d.pos[2]}, straight[3] = {0.0f, -1.0f, 0.0f};
            check(!D.aim(eye, straight, eye, 3.0f, -1.0f, pick), "E takes none");
        }
        for (int i = 0; i < 240; ++i) step(4.0f);
        check(bag() == 38 && D.drops().size() == 12, "nor does walking over them");
        std::string err;
        bool mis = false;
        const bool wrote = D.save("build/bow_test_drops.bin", 0x27u, err);
        const float stays = g_items[arrow].thrown.stays_s;
        for (float t = 0.0f; t < stays + 5.0f; t += 0.25f) D.update(0.25f, g_clock.seconds());
        check(D.drops().empty(), "and in " + std::to_string(int(stays)) + " s they are gone");
        check(wrote && D.load("build/bow_test_drops.bin", 0x27u, err, mis) && D.drops().empty(), "a save keeps none " + err);
        std::remove("build/bow_test_drops.bin");
        const float at[3] = {home[0], home[1] + 1.0f, home[2] + 2.0f}, v[3] = {0.0f, -20.0f, 5.0f};
        for (int i = 0; i < 60; ++i) { D.throw_point("arrow", at, at, v, g_clock.seconds()); steps(6); }
        steps(90);
        check(D.drops().size() <= Drops::kMaxSpent, "past " + std::to_string(Drops::kMaxSpent) + " the oldest go (" + std::to_string(D.drops().size()) + ")");
    }
    D.clear();
    g_creatures.clear();
    g_archer = engine::player::BowDraw();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
