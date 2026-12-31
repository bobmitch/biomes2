// --poise-test (docs/adr-033): poise worn and broken on both sides, through the
// window's own blows. `--poise-stills <kind|player> [behind]` instead draws eight
// moments of one's stagger, build/move_stagger_<who>_side_<nn>.bmp and _front_, for
// tools/profile/move_strip.py. build/poise_test.txt.
int run_poise_test(const engine::TestRun& args) {
    const std::string& cl = args.hl;
    char who[64] = {}, from[16] = {};
    const size_t sat = cl.find("--poise-stills");
    if (sat != std::string::npos) std::sscanf(cl.c_str() + sat + 14, " %63s %15s", who, from);
    const bool behind = std::string(from) == "behind";
    const std::string tag = std::string(who) + (behind ? "_behind" : "");
    FILE* f = std::fopen(who[0] ? ("build/poise_stills_" + tag + ".txt").c_str() : "build/poise_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    using engine::mobs::Mob;
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    engine::player::PlayerTuning& T = g_items.tuning;
    const auto P = T.poise;
    // The window's order, as --dodge-test has it, with the creatures' half.
    auto step = [&](float x, float z, float speed, bool feet = false) {
        dodge_frame(dt, x, z, speed);
        const bool own = !feet_held();
        step_window_physics(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f, false, 0.0f);
        update_character(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f);
        place_walk_camera(dt);
        tsim += dt;
        if (g_swing.update(dt)) land_swing(tsim);
        combat_frame(dt);
        if (feet) g_loco.update(dt, g_creatures.live(), g_feet);
    };
    for (int i = 0; i < 90; ++i) step(0.0f, 0.0f, 0.0f);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto ready = [&]() {
        g_creatures.clear();
        g_combat.clear();
        g_loco.clear();
        g_swing.clear();
        g_dodge = DodgeRun();
        g_poise = engine::Poise();
        g_crouch = false;
        new_game(12.0f);
        g_camera.yaw = g_char_yaw = 0.0f;
        g_camera.pitch = -0.1f;
        g_physics.place_character(home[0], home[1] + 0.2f, home[2]);
        for (int i = 0; i < 30; ++i) step(0.0f, 0.0f, 0.0f);
    };
    // One of `kind` `d` metres along `yaw` from the player, facing them.
    auto put = [&](const char* kind, float d, float yaw = 0.0f, int stars = 0) {
        const float p[3] = {g_feet[0] + d * std::sin(yaw), g_feet[1], g_feet[2] + d * std::cos(yaw)};
        return g_creatures.spawn_at(g_creature_table.find(kind), p, yaw + 3.1415927f, g_clock.seconds(), stars);
    };
    auto wear = [&](std::initializer_list<const char*> ids) {
        for (const char* id : ids) {
            const int it = g_items.find(id);
            g_surv.give(it, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == it) { use_hotbar_slot(i); break; }
        }
    };
    // Its blow begun and flown until it lands.
    auto blow = [&](uint32_t id) {
        if (const Mob* m = g_creatures.find_live(id)) g_combat.begin(*m);
        for (int i = 0; i < 120 && g_combat.winding_up(id); ++i) step(0.0f, 0.0f, 0.0f);
    };

    if (who[0]) {
        const bool player = std::string(who) == "player";
        for (int view = 0; view < 2; ++view)
            for (int k = 0; k < 8; ++k) {
                ready();
                if (player) equip_item("club");
                const float d = player ? 0.0f : 2.6f;
                const uint32_t id = player ? 0u : put(who, d);
                for (int i = 0; i < 40; ++i) { step(0.0f, 0.0f, 0.0f); publish_creatures(dt, g_feet); }
                const Mob* m = g_creatures.find_live(id);
                const float way = behind ? 1.0f : -1.0f;       // along its facing
                float len = P.stagger_s, tall = 1.0f;
                if (player) wear_player(1e6f, way * std::sin(g_char_yaw), way * std::cos(g_char_yaw));
                else if (m) {
                    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m->kind)];
                    len = K.stagger_s;
                    tall = K.scale;
                    g_combat.wear(*m, 1e6f, way * std::sin(m->yaw), way * std::cos(m->yaw));
                }
                const int n = int((len + 0.15f) / dt * float(k) / 7.0f);
                for (int i = 0; i < n; ++i) { step(0.0f, 0.0f, 0.0f); publish_creatures(dt, g_feet); }
                publish_character();
                const float at[3] = {player ? home[0] : (m ? m->pos[0] : 0.0f), player ? home[1] : (m ? m->pos[1] : 0.0f),
                                     player ? home[2] : (m ? m->pos[2] : 0.0f)};
                engine::Camera c = g_camera;
                const float face = player ? 0.0f : 3.1415927f;
                c.yaw = face + (view == 0 ? 1.5707963f : 3.1415927f - 0.35f);
                c.pitch = -0.08f;
                float fw[3], r[3], u[3];
                c.basis(fw, r, u);
                const float back = 2.6f * tall + 1.0f;
                c.x = at[0] - fw[0] * back;
                c.y = at[1] + 0.95f * tall - fw[1] * back;
                c.z = at[2] - fw[2] * back;
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, 0.0f, v);
                char path[160];
                std::snprintf(path, sizeof path, "build/move_stagger_%s_%s_%02d.bmp", tag.c_str(), view == 0 ? "side" : "front", k);
                std::string err;
                g_renderer.capture(v, path, err);
                std::fprintf(f, "%s: %.3f s in %s\n", path, float(n) * dt, err.c_str());
            }
        std::fclose(f);
        return 0;
    }

    std::fprintf(f, "A. the rule\n");
    {
        // docs/adr-033 decision 4's table: which blow in a row staggers.
        const float have[] = {10.0f, 14.0f, 26.0f, 52.0f};
        const struct { float blow; int want[4]; } rows[] = {
            {20, {1, 1, 2, 3}}, {22, {1, 1, 2, 3}}, {40, {1, 1, 1, 2}}, {45, {1, 1, 1, 2}}, {50, {1, 1, 1, 2}}};
        bool all = true;
        for (const auto& r : rows)
            for (int c = 0; c < 4; ++c) {
                engine::Poise p;
                int n = 1;
                while (n < 9 && !p.blow(r.blow, have[c], 0.5f, 1.0f)) { p.update(2.4f, 5.0f); ++n; }
                if (n != r.want[c]) { all = false; std::fprintf(f, "      %.0f on %.0f: the %d, not the %d\n", r.blow, have[c], n, r.want[c]); }
            }
        check(all, "every blow of the table staggers where it says");
        engine::Poise a, b;
        a.blow(20, 26, 0.5f, 1.0f);
        b = a;
        a.update(4.9f, 5.0f);
        b.update(5.0f, 5.0f);
        check(a.blow(20, 26, 0.5f, 1.0f) && !b.blow(20, 26, 0.5f, 1.0f), "it is not back at 4.9 s, and whole at 5");
        engine::Poise s;
        s.blow(99, 10, 0.5f, 1.0f);
        float first = -1.0f;
        for (float t = dt; t < 4.0f && first < 0.0f; t += dt) {
            s.update(dt, 5.0f);
            if (s.blow(99, 10, 0.5f, 1.0f)) first = t;
        }
        std::snprintf(buf, sizeof buf, "struck every frame, it staggers again %.2f s after (want %.2f)", first, 1.5f);
        check(std::fabs(first - 1.5f) < 0.06f, buf);
        engine::Poise none;
        check(!none.blow(99, 0.0f, 0.5f, 1.0f), "with no poise at all it never does");
    }

    std::fprintf(f, "\nB. the player, by a satyr's blow\n");
    {
        // Bare, in the middle of a club's swing.
        for (int c = 0; c < 2; ++c) {       // bare; in leather
            ready();
            if (c) wear({"leather_cap", "leather_tunic", "leather_trousers"});
            equip_item("club");
            const float max = g_surv.poise_max();
            const uint32_t id = put("satyr", 1.7f);
            step(0.0f, 0.0f, 0.0f);
            const float was = g_surv.stamina(), hp = g_surv.health();
            const Mob* m = g_creatures.find_live(id);
            const float mhp = m ? m->health : 0.0f;
            if (m) g_combat.begin(*m);
            // The club is swung so that it would land 0.1 s after the satyr's blow.
            const engine::player::ToolStats club = hand_tool();
            bool swung = false;
            for (int i = 0; i < 120 && g_combat.winding_up(id); ++i) {
                if (!swung && g_combat.windup_left(id) <= club.impact_s - 0.1f) { swung = true; start_swing(club); }
                step(0.0f, 0.0f, 0.0f);
            }
            const bool down = g_poise.staggered(), busy = g_swing.busy();
            const float spent = was - g_surv.stamina();
            for (int i = 0; i < 20; ++i) step(0.0f, 0.0f, 0.0f);
            m = g_creatures.find_live(id);
            const float dealt = mhp - (m ? m->health : 0.0f);
            std::snprintf(buf, sizeof buf, "%s (poise %.1f): took %.1f health and %.1f stamina, staggered %d, the club did %.0f",
                          c ? "in leather" : "bare", max, hp - g_surv.health(), spent, int(down), dealt);
            if (c == 0) check(down && !busy && dealt == 0.0f && spent > 4.0f, buf);
            else check(!down && busy && dealt > 10.0f && spent < 1.0f, buf);
            if (c == 1) {
                blow(id);
                for (int i = 0; i < 200 && g_combat.busy(id); ++i) step(0.0f, 0.0f, 0.0f);
                const float left = g_poise.worn;
                blow(id);
                std::snprintf(buf, sizeof buf, "... and the second satyr's blow in a row does stagger (%.0f of it was gone)", left);
                check(g_poise.staggered(), buf);
            }
        }
        // What a stagger is.
        ready();
        uint32_t id = put("satyr", 1.7f);
        step(0.0f, 0.0f, 0.0f);
        blow(id);
        const float a[2] = {g_feet[0], g_feet[2]};
        const float yaw = g_char_yaw;
        g_creatures.clear();
        float lasted = 0.0f, went_z = 0.0f;
        while (g_poise.staggered() && lasted < 3.0f) {
            step(1.0f, 0.0f, kSprintSpeed);       // asking to run off to the side
            lasted += dt;
            if (g_poise.staggered()) went_z = g_feet[2] - a[1];
        }
        std::snprintf(buf, sizeof buf, "it lasts %.2f s and takes them %.2f m back, %.2f aside with the keys held; turned %.2f", lasted, -went_z,
                      std::fabs(g_feet[0] - a[0]), std::fabs(g_char_yaw - yaw));
        check(std::fabs(lasted - P.stagger_s) < 0.04f && -went_z > 0.3f && -went_z < P.step_m + 0.15f && std::fabs(g_feet[0] - a[0]) < 0.15f, buf);
        const bool again = wear_player(1000.0f, 0.0f, -1.0f);
        for (int i = 0; i < 70; ++i) step(0.0f, 0.0f, 0.0f);
        check(!again && wear_player(1000.0f, 0.0f, -1.0f), "no second one at once; one a second later does");
        // A dodge: lost in the first part, cutting the last.
        for (int c = 0; c < 2; ++c) {
            ready();
            for (int i = 0; i < 20; ++i) step(1.0f, 0.0f, kJogSpeed);
            wear_player(1000.0f, 0.0f, -1.0f);
            const float press = c ? P.stagger_s - P.dodge_cut_s - 0.05f : 0.0f;
            float went = -1.0f, t = 0.0f;
            bool pressed = false;
            for (; t < 0.8f && went < 0.0f; t += dt) {
                if (!pressed && t >= press) { g_dodge.pressed = true; pressed = true; }
                step(1.0f, 0.0f, kJogSpeed);
                if (g_dodge.on) went = t;
            }
            const float open = P.stagger_s - P.dodge_cut_s;
            std::snprintf(buf, sizeof buf, "a dodge pressed %.2f s into a stagger %s%.2f", press, went < 0.0f ? "is lost: " : "goes at ", went);
            check(c ? std::fabs(went - open) < 0.05f && !g_poise.staggered() : went < 0.0f || went >= open - 0.03f, buf);
        }
        // From behind.
        ready();
        wear_player(1000.0f, std::sin(g_char_yaw), std::cos(g_char_yaw));
        float u = 0.0f;
        const engine::Move* mv = move_now(u);
        check(mv && mv->id == P.moves[1] && g_poise.fore, "struck from behind it makes the other move");
    }

    std::fprintf(f, "\nC. creatures, by the player's blows\n");
    {
        struct Row { const char* tool; const char* kind; int breaks; float dmg; };
        const Row rows[] = {{"club", "satyr", 2, 18}, {"club", "cyclops", 5, 18}, {"club", "satyr_lord", 7, 18},
                            {"stone_axe", "cyclops", 5, 22}, {"copper_axe", "cyclops", 5, 30}, {"hunting_knife", "satyr", 0, 10},
                            {"club", "amalthea", 0, 18}};
        for (const Row& r : rows) {
            ready();
            const uint32_t id = put(r.kind, 1.6f);
            step(0.0f, 0.0f, 0.0f);
            engine::player::ToolStats tool = g_items[g_items.find(r.tool)].tool;
            tool.sneak_mult = 1.0f;
            const float dir[3] = {0.0f, 0.0f, 1.0f};
            int at = 0, n = 0;
            float each = 0.0f;
            while (n < 9 && !at) {
                Mob* m = g_creatures.find_live(id);
                if (!m) break;
                const float was = m->health, pt[3] = {m->pos[0], m->pos[1] + 1.0f, m->pos[2]};
                ++n;
                strike_creature(id, pt, dir, tool);
                m = g_creatures.find_live(id);
                if (m && !each) each = was - m->health;
                if (g_combat.staggered(id)) at = n;
                for (int i = 0; i < 48; ++i) if (!g_combat.staggered(id)) g_combat.update(dt, g_creatures.live(), engine::mobs::Combat::Target(), nullptr);
            }
            std::snprintf(buf, sizeof buf, "the %s on the %s: %.0f a blow; %s %d", r.tool, r.kind, each,
                          at ? "it staggers on number" : "it never staggers, blows", at ? at : n);
            const float through = creature_through(g_creature_table.find(r.kind), tool);
            check(at == r.breaks && std::fabs(each - r.dmg * through) < 0.01f, buf);
        }
        check(g_items[g_items.find("stone_axe")].tool.damage > 50.0f, "the stone axe still does to wood what it did");
        // A committed blow is lost with it, and its feet and facing are held.
        ready();
        const uint32_t id = put("satyr", 1.7f);
        step(0.0f, 0.0f, 0.0f);
        Mob* m = g_creatures.find_live(id);
        const float hp = g_surv.health();
        if (m) g_combat.begin(*m);
        for (int i = 0; i < 120 && g_combat.windup_left(id) > 0.1f; ++i) step(0.0f, 0.0f, 0.0f);
        const bool committed = g_combat.committed(id);
        if (m) wear_creature(*m, 1000.0f, 0.0f, 1.0f);
        const float yaw0 = m ? m->yaw : 0.0f, x0 = m ? m->pos[0] : 0.0f, z0 = m ? m->pos[2] : 0.0f;
        const float off[3] = {home[0] + 12.0f, home[1], home[2]};
        float held = 0.0f, turned = 0.0f;
        bool began = false;
        while (g_combat.staggered(id) && held < 5.0f) {
            m = g_creatures.find_live(id);
            if (!m) break;
            for (int k = 0; k < 3; ++k) m->goal[k] = off[k];
            m->gait = 2;
            began = began || g_combat.begin(*m);
            step(0.0f, 0.0f, 0.0f, true);
            held += dt;
            m = g_creatures.find_live(id);
            if (m && g_combat.staggered(id)) turned = std::fabs(m->yaw - yaw0);
        }
        m = g_creatures.find_live(id);
        const float moved = m ? std::sqrt((m->pos[0] - x0) * (m->pos[0] - x0) + (m->pos[2] - z0) * (m->pos[2] - z0)) : 9.0f;
        std::snprintf(buf, sizeof buf, "staggered 0.1 s before its blow (committed %d): the player lost %.0f, it stood %.2f s, moved %.2f m, turned %.2f",
                      int(committed), hp - g_surv.health(), held, moved, turned);
        check(committed && hp == g_surv.health() && !began && std::fabs(held - 1.0f) < 0.05f && moved < 0.25f && m && turned < 0.02f, buf);
    }

    std::fprintf(f, "\nD. a crowd: three satyrs swinging as fast as they can, 40 s\n");
    for (int c = 0; c < 2; ++c) {
        ready();
        T.poise.base = c ? 1e6f : P.base;
        uint32_t id[3];
        for (int k = 0; k < 3; ++k) id[k] = put("satyr", 1.6f, float(k) * 2.0943951f);
        step(0.0f, 0.0f, 0.0f);
        const unsigned long long n0 = g_combat.blows_landed();
        int down = 0, frames = 0, times = 0;
        bool was = false;
        for (float t = 0.0f; t < 40.0f; t += dt, ++frames) {
            for (int k = 0; k < 3; ++k)
                if (Mob* m = g_creatures.find_live(id[k])) {
                    // Kept round the player, who is knocked about; out of step.
                    const float y = float(k) * 2.0943951f;
                    m->pos[0] = g_feet[0] + 1.6f * std::sin(y);
                    m->pos[1] = g_feet[1];
                    m->pos[2] = g_feet[2] + 1.6f * std::cos(y);
                    if (t > 0.8f * float(k)) g_combat.begin(*m);
                }
            g_surv.rest();   // health back to its maximum
            step(0.0f, 0.0f, 0.0f);
            const bool now = g_poise.staggered();
            down += now;
            times += now && !was;
            was = now;
        }
        const float share = float(down) / float(frames);
        std::snprintf(buf, sizeof buf, "%s: %llu blows landed, %d staggers, %.0f%% of the time", c ? "the control, poise past breaking" : "bare",
                      (unsigned long long)(g_combat.blows_landed() - n0), times, share * 100.0f);
        check(g_combat.blows_landed() - n0 > 30 && (c ? times == 0 : share > 0.1f && share < 0.34f), buf);
    }
    T.poise = P;
    ready();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
