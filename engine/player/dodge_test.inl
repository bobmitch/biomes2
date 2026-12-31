// --dodge-test (docs/adr-032): crouch judged by the pace, the way a dodge goes,
// the blow that goes through it, and one asked for in the middle of a swing.
// `--dodge-stills <n>` instead draws n moments of one, build/move_dodge_side_<nn>
// and _play_, for tools/profile/move_strip.py. build/dodge_test.txt.
int run_dodge_test(const engine::TestRun& args) {
    const std::string& cl = args.hl;
    int stills = 0;
    const size_t sat = cl.find("--dodge-stills");
    if (sat != std::string::npos) std::sscanf(cl.c_str() + sat + 14, " %d", &stills);
    FILE* f = std::fopen(stills ? "build/dodge_stills.txt" : "build/dodge_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    engine::player::PlayerTuning& T = g_items.tuning;
    const auto D = T.load_for(0.0f).dodge;      // in nothing at all
    // Each load, by the real garments through the hotbar's own path.
    const std::vector<const char*> outfit[3] = {{}, {"leather_cap", "leather_tunic", "leather_trousers"}, {"lead_vest"}};
    auto wear = [&](const std::vector<const char*>& ids) {
        for (const char* id : ids) {
            const int it = g_items.find(id);
            if (it < 0) continue;
            g_surv.give(it, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == it) { use_hotbar_slot(i); break; }
        }
    };
    // The window's order: crouch judged, physics, the body, the swing.
    auto step = [&](float x, float z, float speed) {
        dodge_frame(dt, x, z, speed);
        const bool own = !swing_holds_feet() && !g_dodge.on;
        step_window_physics(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f, false, 0.0f);
        update_character(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f);
        place_walk_camera(dt);
        tsim += dt;
        if (g_swing.update(dt)) land_swing(tsim);
    };
    for (int i = 0; i < 90; ++i) step(0.0f, 0.0f, 0.0f);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto ready = [&]() {
        g_swing.clear();
        g_dodge = DodgeRun();
        g_crouch = false;
        new_game(12.0f);
        g_physics.place_character(home[0], home[1] + 0.2f, home[2]);
        for (int i = 0; i < 40; ++i) step(0.0f, 0.0f, 0.0f);
    };
    auto go = [&](float yaw, float speed, int frames) { for (int i = 0; i < frames; ++i) step(std::sin(yaw), std::cos(yaw), speed); };

    if (stills) {
        const float yaw = 0.0f;
        for (int view = 0; view < 2; ++view)
            for (int k = 0; k < stills; ++k) {
                ready();
                equip_item("spear");
                g_camera.yaw = yaw;
                go(yaw, kJogSpeed, 24);
                const float at[3] = {g_feet[0], g_feet[1], g_feet[2]};
                g_dodge.pressed = true;
                const int n = int((D.time_s + 0.2f) / dt * float(k) / float((std::max)(1, stills - 1)));
                go(yaw, kJogSpeed, n);
                publish_character();
                engine::Camera c = g_camera;
                c.yaw = view == 0 ? 1.5707963f : 0.0f;
                c.pitch = view == 0 ? -0.05f : -0.2f;
                float fw[3], r[3], u[3];
                c.basis(fw, r, u);
                const float d = view == 0 ? 4.2f : 4.5f;
                c.x = (view == 0 ? at[0] : g_feet[0]) - fw[0] * d;
                c.y = g_feet[1] + 0.9f - fw[1] * d;
                c.z = (view == 0 ? at[2] + 1.9f : g_feet[2]) - fw[2] * d;
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, 0.0f, v);
                char path[120];
                std::snprintf(path, sizeof path, "build/move_dodge_%s_%02d.bmp", view == 0 ? "side" : "play", k);
                std::string err;
                g_renderer.capture(v, path, err);
                std::fprintf(f, "%s: %.3f s in, on %d %s\n", path, float(n) * dt, int(g_dodge.on), err.c_str());
            }
        std::fclose(f);
        return 0;
    }

    std::fprintf(f, "A. what crouch is, by the pace\n");
    {
        const struct { const char* what; float speed; bool dodge, crouch; } pace[] = {
            {"standing still", 0.0f, false, true}, {"a slow walk", kWalkSpeed, false, true},
            {"a jog", kJogSpeed, true, false}, {"a sprint", kSprintSpeed, true, false}};
        for (const auto& p : pace) {
            ready();
            const float mx = p.speed > 0.0f ? 1.0f : 0.0f;
            for (int i = 0; i < 20; ++i) step(mx, 0.0f, p.speed);
            const float was = g_surv.stamina();
            g_dodge.pressed = true;
            step(mx, 0.0f, p.speed);
            std::snprintf(buf, sizeof buf, "%s: dodging %d, crouched %d, stamina spent %.0f", p.what, int(g_dodge.on), int(g_crouch), was - g_surv.stamina());
            check(g_dodge.on == p.dodge && g_crouch == p.crouch && std::fabs(was - g_surv.stamina() - (p.dodge ? D.stamina : 0.0f)) < 0.5f, buf);
        }
        ready();
        g_crouch = true;
        go(0.4f, g_stealth.tuning().crouch_speed, 20);
        g_dodge.pressed = true;
        go(0.4f, g_stealth.tuning().crouch_speed, 1);
        check(!g_dodge.on && !g_crouch, "sneaking: it stands the player up, no dodge");
        ready();
        g_surv.drain(1000.0f);
        go(0.4f, kJogSpeed, 10);
        g_dodge.pressed = true;
        go(0.4f, kJogSpeed, 2);
        check(!g_dodge.on && !g_crouch, "with no stamina: neither a dodge nor a crouch");
    }

    std::fprintf(f, "\nB. where it goes\n");
    for (int c = 0; c < 6; ++c) {
        const int s = c % 2;
        ready();
        wear(outfit[c / 2]);
        const engine::player::PlayerTuning::Load L = g_surv.load();
        const auto& D = L.dodge;
        const float speed = s ? sprint_speed() : jog_speed(), want = s ? D.sprint_m : D.jog_m;
        std::vector<float> ways;
        float aside = 0.0f, turned = 0.0f, longest = 0.0f;
        for (int k = 0; k < 8; ++k) {
            ready();
            wear(outfit[c / 2]);
            const float yaw = float(k) * 0.7853982f, fx = std::sin(yaw), fz = std::cos(yaw);
            g_camera.yaw = yaw + 1.3f;               // the look is not the way
            go(yaw, speed, 20);
            g_dodge.pressed = true;
            const float a[2] = {g_feet[0], g_feet[2]};
            float t = 0.0f;
            do { if (t == 0.0f) step(fx, fz, speed); else step(fz, -fx, speed); t += dt; } while (g_dodge.on && t < 3.0f);
            const float dx = g_feet[0] - a[0], dz = g_feet[2] - a[1];
            ways.push_back(dx * fx + dz * fz);
            aside = (std::max)(aside, std::fabs(dx * fz - dz * fx));
            float d = g_char_yaw - yaw;
            d -= 6.2831853f * std::floor((d + 3.14159265f) / 6.2831853f);
            turned = (std::max)(turned, std::fabs(d));
            longest = (std::max)(longest, t);
        }
        std::sort(ways.begin(), ways.end());
        std::snprintf(buf, sizeof buf, "%s load, from %s of %.2f m/s: %.2f to %.2f m over eight ways (asked %.1f), %.2f m aside at most with the keys held sideways, over in %.2f s, the body %.2f rad off its way",
                      L.name.c_str(), s ? "a sprint" : "a jog", speed, ways.front(), ways.back(), want, aside, longest, turned);
        check(std::fabs(ways[4] - want) < 0.4f && ways.back() < want + 0.3f && aside < 0.35f && std::fabs(longest - D.time_s) < 2.6f * dt && turned < 0.3f, buf);
    }
    ready();
    go(0.4f, kJogSpeed, 20);
    g_dodge.pressed = true;
    go(0.4f, kJogSpeed, 5);
    const bool low = g_physics.character_crouched();
    go(0.4f, kJogSpeed, 60);
    check(low && !g_physics.character_crouched() && !g_crouch, "B3 it goes low, and comes up standing");
    for (int c = 0; c < 3; ++c) {       // pressed the whole time: how long between two
        ready();
        wear(outfit[c]);
        const auto how = g_surv.load().dodge;
        float t = 0.0f, first = -1.0f, next = -1.0f;
        bool was = false;
        for (; t < 3.0f && next < 0.0f; t += dt) {
            g_dodge.pressed = true;
            step(1.0f, 0.0f, jog_speed());
            if (g_dodge.on && !was) (first < 0.0f ? first : next) = t;
            was = g_dodge.on;
        }
        std::snprintf(buf, sizeof buf, "B4 %s: the next dodge %.2f s after the first (want %.2f)", g_surv.load().name.c_str(), next - first, how.time_s + how.again_s);
        check(next > 0.0f && std::fabs(next - first - how.time_s - how.again_s) < 3.1f * dt, buf);
    }
    {
        ready();
        go(0.4f, jog_speed(), 10);
        g_dodge.pressed = true;
        go(0.4f, jog_speed(), 5);
        const bool on = g_dodge.on;
        const int vest = g_items.find("lead_vest");
        g_surv.give(vest, 1);
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == vest) g_surv.use_slot(i);
        float t = 5.0f * dt;
        for (; g_dodge.on && t < 3.0f; t += dt) step(std::sin(0.4f), std::cos(0.4f), jog_speed());
        std::snprintf(buf, sizeof buf, "B5 the heavy load put on in the middle of a light dodge: it ends at %.2f s, as it began (%.2f)", t, D.time_s);
        check(on && g_surv.load().name == "heavy" && std::fabs(t - D.time_s) < 2.6f * dt, buf);
    }

    std::fprintf(f, "\nC. a blow in the middle of it\n");
    {
        const int kind = g_creature_table.find("satyr");
        const auto keep = T.loads;
        // In its safe part; late; no safe part; not dodging; then 0.34 s in, at each load.
        for (int c = 0; c < 7; ++c) {
            ready();
            if (c >= 4) wear(outfit[c - 4]);
            for (auto& l : T.loads) {
                l.dodge.jog_m = 0.0f;        // on the spot, so only the timing can save it
                if (c == 2) l.dodge.safe_s[0] = l.dodge.safe_s[1] = 0.0f;
            }
            g_creatures.clear();
            g_combat.clear();
            const float p[3] = {home[0], home[1], home[2] + 1.3f};
            const uint32_t id = g_creatures.spawn_at(kind, p, 3.1415927f, g_clock.seconds(), 0);
            const float full = g_surv.health();
            if (const engine::mobs::Mob* m = g_creatures.find_live(id)) g_combat.begin(*m);
            const float lead = c >= 4 ? 0.34f : c == 1 ? D.safe_s[1] + 0.12f : 0.5f * (D.safe_s[0] + D.safe_s[1]);
            bool asked = c == 3;
            for (int i = 0; i < 120 && g_combat.winding_up(id); ++i) {
                if (!asked && g_combat.windup_left(id) <= lead) {
                    asked = true;
                    g_dodge.pressed = true;
                    dodge_frame(dt, 1.0f, 0.0f, kJogSpeed);
                } else dodge_frame(dt, 0.0f, 0.0f, 0.0f);
                step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
                tsim += dt;
                combat_frame(dt);
            }
            const float lost = full - g_surv.health();
            static const char* what[] = {"in its safe part", "past its safe part", "the control, no safe part", "not dodging",
                                         "0.34 s in, light", "0.34 s in, medium", "0.34 s in, heavy (safe to 0.30)"};
            std::snprintf(buf, sizeof buf, "a satyr's blow %s takes %.1f", what[c], lost);
            check(c == 0 || c == 4 || c == 5 ? lost == 0.0f : lost > 1.0f, buf);
            T.loads = keep;
        }
        g_creatures.clear();
        g_combat.clear();
    }

    std::fprintf(f, "\nD. asked for in the middle of a swing\n");
    for (int c = 0; c < 2; ++c) {
        ready();
        equip_item("spear");
        const engine::player::ToolStats tool = hand_tool();
        g_camera.yaw = 0.4f;
        go(0.4f, kJogSpeed, 10);
        start_swing(tool);
        const float free = tool.impact_s + tool.free_s, press = c == 0 ? free - 0.15f : 0.1f;
        float began = -1.0f;
        bool pressed = false;
        for (float t = 0.0f; t < free + tool.recover_s && began < 0.0f; t += dt) {
            if (!pressed && t >= press) { g_dodge.pressed = true; pressed = true; }
            step(std::sin(0.4f), std::cos(0.4f), kJogSpeed);
            if (g_dodge.on) began = t;
        }
        std::snprintf(buf, sizeof buf, "pressed %.2f s into the spear's thrust, held until %.2f: %s %.2f", press, free,
                      began >= 0.0f ? "dodges at" : "nothing,", began);
        check(c == 0 ? std::fabs(began - free) < 2.6f * dt && !g_swing.busy() : began < 0.0f, buf);
    }
    std::fprintf(f, "\nE. what is in the hand\n");
    {
        const struct { const char* id; float share; } rows[] = {
            {"", 1.0f}, {"club", 1.0f}, {"hunting_knife", 1.0f}, {"torch", 1.0f}, {"spear", 0.9f}, {"axe", 0.9f},
            {"stone_axe", 0.9f}, {"copper_axe", 0.9f}, {"hammer", 0.9f}, {"horn_pick", 0.8f}, {"copper_pick", 0.8f}};
        for (const auto& r : rows) {
            ready();
            if (r.id[0]) equip_item(r.id);
            const std::string load = g_surv.load().name;
            const float jog = jog_speed(), sprint = sprint_speed();
            g_dodge.pressed = true;
            step(1.0f, 0.0f, jog);
            const bool ok = g_dodge.on && g_dodge.dist == D.jog_m;     // slower is not a shorter roll
            std::snprintf(buf, sizeof buf, "%s: a jog %.2f, a sprint %.2f m/s, a %s load, and a dodge of %.1f m still", r.id[0] ? r.id : "empty hands", jog, sprint, load.c_str(), g_dodge.dist);
            check(ok && load == "light" && std::fabs(jog - kJogSpeed * r.share) < 1e-3f && std::fabs(sprint - kSprintSpeed * r.share) < 1e-3f, buf);
        }
        ready();
        wear(outfit[1]);
        equip_item("spear");
        std::snprintf(buf, sizeof buf, "in leather with a spear, both: a jog %.2f, a sprint %.2f m/s", jog_speed(), sprint_speed());
        check(std::fabs(jog_speed() - kJogSpeed * 0.97f * 0.9f) < 1e-3f, buf);
        // The perk: nothing under 25, a quarter of the slowdown gone there, half at 100.
        for (const char* id : {"spear", "horn_pick", "club"}) {
            const int it = g_items.find(id), sk = it >= 0 ? g_surv.skill_id(g_items[it].tool.use_skill) : -1;
            float got[3] = {};
            const int at[3] = {24, 25, 100};
            for (int k = 0; k < 3; ++k) {
                ready();
                equip_item(id);
                g_surv.skills().set(sk, at[k]);
                got[k] = jog_speed() / kJogSpeed;
            }
            const float off = 1.0f - g_items.tuning.hands_speed[g_items[it].hands];
            std::snprintf(buf, sizeof buf, "%s, its use skill at 24, 25 and 100: %.4f, %.4f, %.4f of a jog", id, got[0], got[1], got[2]);
            check(sk >= 0 && std::fabs(got[0] - 1.0f + off) < 1e-4f && std::fabs(got[1] - 1.0f + 0.75f * off) < 1e-4f && std::fabs(got[2] - 1.0f + 0.5f * off) < 1e-4f, buf);
        }
    }
    g_dodge = DodgeRun();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
