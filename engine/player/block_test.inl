// --block-test (docs/adr-037): the guard and the parry, through the window's own
// frames and its own right button. build/block_test.txt, exit code = failures.
// --block-stills <item> [garment, ...]: how one looks held up and struck, build/move_guard_<item>_*.
int run_block_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const std::string& cl = args.hl;
    // The second word is what is worn for it, `rest` a third: the button not pressed.
    char look[64] = {}, with[64] = {}, rest[16] = {};
    const size_t sat = cl.find("--block-stills");
    if (sat != std::string::npos) std::sscanf(cl.c_str() + sat + 14, " %63s %63s %15s", look, with, rest);
    const bool wears = with[0] && with[0] != '-', idle = std::string(rest) == "rest";
    FILE* f = std::fopen(look[0] ? (std::string("build/block_stills_") + look + ".txt").c_str() : "build/block_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    using engine::mobs::Mob;
    using engine::player::Guard;
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    const auto G = g_items.tuning.guard;
    // The window's order: the dodge, the guard, physics, the body, the swing, the blows.
    auto step = [&](float x = 0.0f, float z = 0.0f, float speed = 0.0f, bool sprint = false) {
        dodge_frame(dt, x, z, speed);
        guard_frame(dt, sprint);
        if (g_guard.up) speed = (std::min)(speed, kWalkSpeed);
        const bool own = !feet_held();
        step_window_physics(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f, false, 0.0f);
        update_character(dt, tsim, own ? x * speed : 0.0f, own ? z * speed : 0.0f);
        place_walk_camera(dt);
        tsim += dt;
        if (g_swing.update(dt)) land_swing(tsim);
        combat_frame(dt);
    };
    for (int i = 0; i < 90; ++i) step();
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto ready = [&](const char* item) {
        g_creatures.clear();
        g_combat.clear();
        g_loco.clear();
        g_swing.clear();
        g_dodge = DodgeRun();
        g_guard = Guard();
        g_poise = engine::Poise();
        g_crouch = false;
        new_game(12.0f);
        if (item[0]) equip_item(item);
        g_camera.yaw = g_char_yaw = 0.0f;
        g_camera.pitch = -0.1f;
        g_physics.place_character(home[0], home[1] + 0.2f, home[2]);
        for (int i = 0; i < 30; ++i) step();
    };
    auto put = [&](const char* kind, float d, float yaw = 0.0f) {
        const float p[3] = {g_feet[0] + d * std::sin(yaw), g_feet[1], g_feet[2] + d * std::cos(yaw)};
        return g_creatures.spawn_at(g_creature_table.find(kind), p, yaw + 3.1415927f, g_clock.seconds());
    };
    // A blow begun and flown until it lands, the button pressed `press` s before that
    // (under 0: long before) and `let_go` s into it.
    auto blow = [&](uint32_t id, float press, bool guard = true) {
        const Mob* m = g_creatures.find_live(id);
        if (!m) return;
        if (guard && press < 0.0f && !g_guard.held) { g_guard.press(); for (int i = 0; i < 30; ++i) step(); }
        // ... once it has got over its last.
        for (int i = 0; i < 300 && !g_combat.begin(*g_creatures.find_live(id)); ++i) step();
        for (int i = 0; i < 180 && g_combat.winding_up(id); ++i) {
            if (guard && press >= 0.0f && !g_guard.held && g_combat.windup_left(id) <= press + 1e-4f) g_guard.press();
            step();
        }
    };
    auto worn = [&]() { const int s = g_surv.equipped(); return s < 0 ? 0.0f : g_surv.inventory().at(s).wear * g_items[g_surv.inventory().at(s).item].durability; };

    auto put_on = [&](const char* id) {
        const int it = g_items.find(id);
        g_surv.give(it, 1);
        for (int k = 0; k < engine::player::Inventory::kSlots; ++k)
            if (!g_surv.inventory().at(k).empty() && g_surv.inventory().at(k).item == it) { use_hotbar_slot(k); break; }
    };

    if (look[0]) {
        const struct { const char* name; float yaw, pitch, dist, up; } views[] = {
            {"side", 1.5707963f, -0.05f, 2.7f, 0.95f}, {"front", 2.7f, -0.08f, 2.7f, 0.95f}, {"play", 0.0f, -0.22f, 4.5f, 1.45f}};
        for (const auto& w : views) {
            ready(look);
            if (wears) put_on(with);
            for (int i = 0; i < 20; ++i) step();
            if (!idle) g_guard.press();
            for (int k = 0; k < 8; ++k) {
                // 0 to 3 raised, 4 to 7 struck and back up.
                if (k == 4) g_guard.knock = 0.0f;
                for (int i = 0; i < (k < 3 ? 2 : k == 3 ? 20 : 3); ++i) step(0.0f, 1.0f, idle ? (k < 3 ? 0.0f : kJogSpeed) : k == 7 ? kJogSpeed : 0.0f);
                publish_character();
                engine::Camera c = g_camera;
                c.yaw = w.yaw;
                c.pitch = w.pitch;
                float fw[3], r[3], u[3];
                c.basis(fw, r, u);
                c.x = g_feet[0] - fw[0] * w.dist;
                c.y = g_feet[1] + w.up - fw[1] * w.dist;
                c.z = g_feet[2] - fw[2] * w.dist;
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, 0.0f, v);
                char path[160];
                std::snprintf(path, sizeof path, "build/move_guard_%s%s%s_%s_%02d.bmp", look, wears ? "_shield" : "", idle ? "_rest" : "", w.name, k);
                std::string err;
                g_renderer.capture(v, path, err);
                const engine::MoveReport& m = g_anim.move_report();
                std::fprintf(f, "%s: up %d, weight %.2f, hand short %.3f, elbow %.0f, wrist off the line %.0f %s\n", path, int(g_guard.up), m.weight,
                             m.reach_short, m.elbow_deg, m.tilt_deg, err.c_str());
            }
        }
        std::fclose(f);
        return 0;
    }

    std::fprintf(f, "A. the timing\n");
    {
        Guard g;
        g.update(dt, true, 0.4f);
        check(!g.up, "not up unasked");
        g.press();
        const bool rose = g.update(dt, true, 0.4f);
        check(rose && g.up && g.parries(0.2f), "pressed, it is up that frame, and parries");
        for (int i = 0; i < 12; ++i) g.update(dt, true, 0.4f);
        const bool at_edge = g.parries(0.2f);
        g.update(dt, true, 0.4f);
        check(at_edge && !g.parries(0.2f) && g.up, "it parries to 0.20 s and then only blocks");
        g.release();
        g.update(dt, true, 0.4f);
        g.press();
        g.update(dt, true, 0.4f);
        check(g.up && !g.parries(0.2f), "let down and straight up again it blocks and does not parry");
        g.release();
        for (int i = 0; i < 26; ++i) g.update(dt, true, 0.4f);
        g.press();
        g.update(dt, true, 0.4f);
        check(g.parries(0.2f), "... and after 0.4 s down it does");
        g = Guard();
        g.press();
        for (int i = 0; i < 30; ++i) g.update(dt, false, 0.4f);
        g.update(dt, true, 0.4f);
        check(g.up && !g.parries(0.2f), "held through half a second of something else it comes up by itself, and is no parry");
        check(Guard::covers(0.0f, 0.8f, 0.5f, 120.0f) && !Guard::covers(0.0f, 0.9f, 0.4f, 120.0f) && !Guard::covers(0.0f, 0.0f, -1.0f, 120.0f),
              "it covers 58 degrees off the front and not 66, nor the back");
    }

    std::fprintf(f, "\nB. a blow blocked\n");
    {
        ready("club");
        const float h0 = g_surv.health();
        blow(put("satyr", 1.8f), 0.0f, false);
        const float bare = h0 - g_surv.health();
        const bool down0 = g_poise.staggered();
        ready("club");
        const uint32_t id = put("satyr", 1.8f);
        const float s0 = g_surv.stamina(), w0 = worn();
        const uint64_t b0 = g_blocks;
        const uint32_t posts = sound_posts("block");
        blow(id, -1.0f);
        const float took = h0 - g_surv.health(), spent = s0 - g_surv.stamina();
        std::snprintf(buf, sizeof buf, "a satyr's blow: %.2f and a stagger to the body; on a club held up %.2f, %.1f stamina, %.0f of the club and no stagger", bare,
                      took, spent, worn() - w0);
        check(bare > 7.9f && down0 && std::fabs(took - 0.4f * bare) < 0.01f && std::fabs(spent - 6.4f) < 0.01f && std::fabs(worn() - w0 - G.wear) < 0.01f &&
                  !g_poise.staggered() && g_blocks == b0 + 1 && g_guard.up && sound_posts("block") == posts + 1, buf);
        blow(id, -1.0f);
        const bool second = !g_poise.staggered();
        blow(id, -1.0f);
        check(second && g_poise.staggered() && !g_guard.up, "the second is held too, and the third, within five seconds, breaks the guard");
        for (int i = 0; i < 40; ++i) step();
        check(!g_poise.staggered() && g_guard.up && !g_guard.fresh, "the button still down, it comes up again after the stagger");

        ready("club");
        blow(put("cyclops", 2.6f), -1.0f);
        check(g_poise.staggered() && g_surv.health() < 25.0f, "a cyclops's blow goes through the poise of one in no armour");
        ready("club");
        for (const char* it : {"leather_cap", "leather_tunic", "leather_trousers", "leather_boots"}) put_on(it);
        blow(put("cyclops", 2.6f), -1.0f);
        std::snprintf(buf, sizeof buf, "... and one in leather holds it (%.0f of poise and %.0f of the guard's)", g_surv.poise_max(), G.poise);
        check(!g_poise.staggered() && g_guard.up, buf);

        ready("hunting_knife");
        blow(put("satyr", 1.8f), -1.0f);
        const float knife = h0 - g_surv.health();
        std::snprintf(buf, sizeof buf, "a knife is a poor thing to block with: %.2f comes through", knife);
        check(std::fabs(knife - 0.65f * bare) < 0.01f, buf);

        ready("club");
        blow(put("satyr", 1.8f, 3.1415927f), -1.0f);
        check(h0 - g_surv.health() > 7.9f && g_poise.staggered(), "from behind, the guard is no help");

        ready("club");
        g_surv.drain(g_surv.stamina() - 1.0f);
        blow(put("satyr", 1.8f), -1.0f);
        check(h0 - g_surv.health() > 7.9f, "with no stamina to hold it, nor is it from in front");
    }

    std::fprintf(f, "\nC. a parry\n");
    {
        ready("club");
        const uint64_t p0 = g_parries;
        const float h0 = g_surv.health(), w0 = worn();
        const uint32_t id = put("satyr", 1.8f);
        blow(id, 0.1f);
        const float s0 = g_surv.stamina();
        const bool off = g_combat.staggered(id);
        std::snprintf(buf, sizeof buf, "raised 0.10 s before a satyr's blow: nothing lost (health %.1f, stamina %.0f), and the satyr staggers", g_surv.health(), s0);
        check(g_parries == p0 + 1 && g_surv.health() == h0 && s0 == 50.0f && g_poise.worn == 0.0f && worn() == w0 && off, buf);
        ready("club");
        const uint32_t late = put("satyr", 1.8f);
        blow(late, 0.35f);
        check(g_parries == p0 + 1 && g_surv.health() < h0 && !g_combat.staggered(late), "raised 0.35 s before it, only a block");
        ready("club");
        const uint32_t big = put("cyclops", 2.6f);
        int need = 0;
        while (need < 6 && !g_combat.staggered(big)) {
            g_guard.release();
            for (int i = 0; i < 40; ++i) step();
            blow(big, 0.1f);
            ++need;
        }
        std::snprintf(buf, sizeof buf, "a cyclops takes %d parries, and never touches them (health %.0f)", need, g_surv.health());
        check(need == 3 && g_surv.health() == h0, buf);
    }

    std::fprintf(f, "\nD. the body\n");
    {
        ready("club");
        SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
        step();
        const bool up = g_guard.up;
        SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
        step();
        check(up && !g_guard.up, "the right button down holds the club up, and up again lets it down");
        for (const char* id : {"axe", "stone_axe", "hunting_knife", "horn_pick"}) {
            ready(id);
            SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
            step();
            check(g_guard.up && !g_throw.aiming(), std::string(id) + ": it guards");
            SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
        }
        for (const char* id : {"spear", "torch"}) {
            ready(id);
            SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
            step();
            check(!g_guard.up && g_throw.aiming(), std::string(id) + ": the right button aims it, as before");
            SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
        }
        ready("");
        SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
        step();
        check(!g_guard.up, "bare hands do not");
        SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);

        ready("club");
        g_guard.press();
        for (int i = 0; i < 30; ++i) step(1.0f, 0.0f, kJogSpeed);
        std::snprintf(buf, sizeof buf, "it goes at a walk (%.2f m/s), facing the look and not the way it goes (%.2f)", g_char_speed, g_char_yaw);
        check(g_guard.up && std::fabs(g_char_speed - kWalkSpeed) < 0.25f && std::fabs(g_char_yaw) < 0.01f, buf);
        step(0.0f, 1.0f, kSprintSpeed, true);
        check(!g_guard.up, "a sprint lets it down");
        for (int i = 0; i < 5; ++i) step();
        g_dodge.pressed = true;
        step(1.0f, 0.0f, kJogSpeed);
        step(1.0f, 0.0f, kJogSpeed);
        check(g_dodge.on && !g_guard.up, "so does a dodge, which goes from it as from a jog");

        ready("club");
        g_guard.press();
        for (int i = 0; i < 20; ++i) step();
        const engine::player::ToolStats tool = hand_tool();
        start_swing(tool);
        const bool dropped = !g_guard.up;
        bool early = false;
        float back = -1.0f;
        for (float t = 0.0f; t < 1.5f && back < 0.0f; t += dt) {
            step();
            if (g_guard.up) { back = t; early = swing_locked(); }
        }
        std::snprintf(buf, sizeof buf, "a swing drops it, and it is back %.2f s after the press, once the swing lets go (%.2f), with no parry in it", back,
                      tool.impact_s + tool.free_s);
        check(dropped && !early && std::fabs(back - tool.impact_s - tool.free_s) < 3.0f * dt && !g_guard.fresh, buf);
    }

    std::fprintf(f, "\nE. a second player\n");
    {
        ready("club");
        engine::player::Player two;
        two.id = 2;
        two.name = "Two";
        two.on_foot = true;
        join_world(two);
        two.surv.new_character();
        for (int k = 0; k < 3; ++k) two.feet[k] = home[k] + (k == 0 ? 8.0f : 0.0f);
        const int club = g_items.find("club");
        two.surv.give(club, 1);
        equip_from_bag(club, two);
        auto strike = [&](bool up, float t, bool fresh) {
            engine::mobs::Combat::Blow b;
            b.player = 2;
            b.damage = 8.0f;
            b.poise = 20.0f;
            for (int k = 0; k < 3; ++k) b.from[k] = two.feet[k];
            b.from[2] += 1.8f;
            two.guard = Guard();
            two.guard.held = two.guard.up = up;
            two.guard.t = t;
            two.guard.fresh = fresh;
            const Met m = meet_guard(two, b);
            return std::make_pair(m, b.damage);
        };
        const float mine = g_surv.stamina();
        const auto open = strike(false, 0.0f, false), held = strike(true, 1.0f, false), parry = strike(true, 0.1f, true);
        check(open.first == Met::Body && held.first == Met::Guard && std::fabs(held.second - 3.2f) < 1e-3f && parry.first == Met::Parry &&
                  two.surv.stamina() < 50.0f && g_surv.stamina() == mine,
              "judged by what THEY are doing: open, held up, and raised just now; and their own stamina pays");
        leave_world(two);
    }

    std::fprintf(f, "\nF. the shield\n");
    {
        using engine::player::kWearShield;
        const int sh = g_items.find("wooden_shield");
        check(sh >= 0 && g_items[sh].wear.shield.has && g_recipes.find("wooden_shield") >= 0 && g_items.wear.body[kWearShield] == 0.0f,
              "there is one, a recipe for it, and no blow ever lands on it unasked");
        ready("club");
        const float kg0 = g_surv.worn_kg(), h0 = g_surv.health();
        put_on("wooden_shield");
        std::snprintf(buf, sizeof buf, "put on it has a slot of its own and weighs in the load (%.1f kg)", g_surv.worn_kg());
        check(g_surv.worn(kWearShield) == sh && g_surv.worn_kg() - kg0 == g_items[sh].wear.weight_kg && shield_on_arm(g_me) == sh && g_surv.hand() == engine::player::ToolUse::Weapon, buf);
        const uint32_t id = put("satyr", 1.8f);
        const float s0 = g_surv.stamina(), w0 = worn();
        blow(id, -1.0f);
        const float took = h0 - g_surv.health(), spent = s0 - g_surv.stamina(), pts = g_surv.worn_wear(kWearShield) * g_items[sh].durability;
        std::snprintf(buf, sizeof buf, "a satyr's blow of 8 on it: %.2f, %.2f stamina, %.1f points off the shield and none off the club", took, spent, pts);
        check(std::fabs(took - 0.8f) < 0.01f && std::fabs(spent - 3.84f) < 0.01f && std::fabs(pts - 8.0f) < 0.01f && worn() == w0, buf);
        blow(id, -1.0f);
        blow(id, -1.0f);
        check(!g_poise.staggered() && g_guard.up, "it holds three in a row, where a club does two");
        ready("club");
        put_on("wooden_shield");
        blow(put("cyclops", 2.6f), -1.0f);
        check(!g_poise.staggered(), "and a cyclops's, in no armour");
        ready("club");
        put_on("wooden_shield");
        const uint32_t big = put("cyclops", 2.6f);
        int need = 0;
        while (need < 6 && !g_combat.staggered(big)) {
            g_guard.release();
            for (int i = 0; i < 40; ++i) step();
            blow(big, 0.1f);
            ++need;
        }
        check(need == 3 && g_surv.health() == h0, "parries with it stagger a cyclops in " + std::to_string(need));

        // Which hands leave it on the arm, and what the right button then does.
        const struct { const char* id; bool arm, guards, aims; } rows[] = {
            {"", true, true, false}, {"club", true, true, false}, {"hunting_knife", true, true, false}, {"stone_axe", true, true, false},
            {"spear", true, true, false}, {"torch", true, true, false}, {"hammer", true, false, false}, {"horn_pick", false, true, false}};
        for (const auto& r : rows) {
            ready(r.id);
            put_on("wooden_shield");
            SendMessageA(hwnd, WM_RBUTTONDOWN, 0, 0);
            step();
            std::snprintf(buf, sizeof buf, "with %s: on the %s, the right button %s", r.id[0] ? r.id : "bare hands", shield_on_arm(g_me) >= 0 ? "arm" : "back",
                          g_guard.up ? "guards" : g_throw.aiming() ? "aims" : "does neither");
            check((shield_on_arm(g_me) >= 0) == r.arm && g_guard.up == r.guards && g_throw.aiming() == r.aims, buf);
            SendMessageA(hwnd, WM_RBUTTONUP, 0, 0);
        }
        ready("spear");
        put_on("wooden_shield");
        check(throw_quick_ready(), "the spear keeps its quick throw");

        // Worn through: off the arm, and mended at a workbench.
        ready("club");
        put_on("wooden_shield");
        g_surv.wear_garment(kWearShield, 249.0f);
        blow(put("satyr", 1.8f), -1.0f);
        check(shield_on_arm(g_me) < 0 && g_surv.worn(kWearShield) < 0 && g_surv.inventory().count_of(sh) == 1, "worn through it is off the arm and in the bag, broken");
        std::string err;
        ready("club");
        put_on("wooden_shield");
        g_surv.wear_garment(kWearShield, 50.0f);
        g_surv.save("build/block_test_char.txt", err);
        engine::player::Survival back;
        back.init(&g_items);
        back.set_recipes(&g_recipes);
        const bool ok = back.load("build/block_test_char.txt", err);
        check(ok && back.worn(kWearShield) == sh && std::fabs(back.worn_wear(kWearShield) - 0.2f) < 1e-3f, "a save keeps it on, as worn as it was");
        std::remove("build/block_test_char.txt");
        const auto grave = g_surv.strip_inventory();
        bool in = false;
        for (const auto& c : grave) in = in || c.item == "wooden_shield";
        check(in && g_surv.worn(kWearShield) < 0, "and a grave takes it");
    }
    g_guard = Guard();
    g_creatures.clear();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
