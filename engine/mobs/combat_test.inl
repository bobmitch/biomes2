// --combat-test (ADR-007's "Later": combat): blows both ways. Section A is
// the arithmetic on a table of its own, so retuning creatures.json moves
// nothing here: the windup, a step out of reach, a step round behind, the
// recovery, and the player's ray against a body. Section B is the shipping
// world at the spawn: a satyr that sees the player walks up, swings, and
// takes health off them; the player swings back until it dies; and a satyr
// left half dead is still half dead after a freeze and a thaw.
// build/combat_test.txt, still build/combat_hit.bmp. Exit code = failures.
int run_combat_test(const engine::TestRun&) {
    std::remove("build/combat_test.txt");
    FILE* f = std::fopen("build/combat_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    using engine::mobs::Combat;
    using engine::mobs::Mob;

    // ---- A. the arithmetic, on a table of its own -------------------------
    std::fprintf(f, "A. blows, on a test table (damage 10, reach 2.0 m, windup 0.5 s, recover 1.5 s, arc 90)\n");
    {
        engine::mobs::CreatureTable T;
        engine::mobs::CreatureKind k;
        k.id = k.name = "dummy";
        k.health = 30.0f;
        k.attack.damage = 10.0f;
        k.attack.reach_m = 2.0f;
        k.attack.windup_s = 0.5f;
        k.attack.recover_s = 1.5f;
        k.attack.arc_deg = 90.0f;
        k.attack.stamina = 5.0f;
        T.kinds.push_back(k);
        engine::mobs::CreatureKind quiet;     // no attack at all
        quiet.id = quiet.name = "quiet";
        T.kinds.push_back(quiet);

        Combat cb;
        cb.set_table(&T);
        std::vector<Mob> live;
        Mob m;
        m.id = 1;
        m.kind = 0;
        m.health = k.health;
        m.yaw = 0.0f;                          // facing +z
        live.push_back(m);
        Mob q;
        q.id = 2;
        q.kind = 1;
        q.health = 30.0f;
        live.push_back(q);

        Combat::Target p;
        p.present = true;
        float hits = 0.0f, taken = 0.0f;
        auto hit = [&](const Combat::Blow& b) { ++hits; taken += b.damage; };
        auto place = [&](float x, float z) { p.feet[0] = x; p.feet[1] = 0.0f; p.feet[2] = z; };
        auto step = [&](float seconds) {
            for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) cb.update(1.0f / 60.0f, live, p, hit);
        };

        check(!cb.begin(live[1]), "a kind with no attack cannot swing");
        place(0.0f, 1.5f);                      // in front, in reach
        check(cb.begin(live[0]), "it swings");
        check(!cb.begin(live[0]), "... and not again while that one is in flight");
        check(cb.winding_up(1), "the windup is running");
        step(0.3f);
        std::snprintf(buf, sizeof buf, "nothing has landed 0.3 s in (hits %.0f)", hits);
        check(hits == 0.0f, buf);
        step(0.3f);
        std::snprintf(buf, sizeof buf, "the blow lands at 0.5 s: %.0f hit, %.0f damage", hits, taken);
        check(hits == 1.0f && taken == 10.0f, buf);
        check(cb.busy(1) && !cb.winding_up(1), "it is recovering, not winding up");
        check(!cb.begin(live[0]), "... and cannot swing again yet");
        step(1.6f);
        check(!cb.busy(1), "after recover_s it can swing again");

        // A step back during the windup is a miss.
        place(0.0f, 1.5f);
        check(cb.begin(live[0]), "it swings again");
        step(0.3f);
        place(0.0f, 3.0f);                      // out of reach before it lands
        step(0.3f);
        std::snprintf(buf, sizeof buf, "a step out of reach during the windup misses (hits %.0f, missed %llu)",
                      hits, (unsigned long long)cb.blows_missed());
        check(hits == 1.0f && cb.blows_missed() == 1, buf);

        // A step round behind it is a miss too: the arc is its facing.
        step(1.6f);
        place(0.0f, 1.5f);
        check(cb.begin(live[0]), "it swings a third time");
        step(0.3f);
        place(0.0f, -1.5f);                     // behind it, still within reach
        step(0.3f);
        std::snprintf(buf, sizeof buf, "a step round behind it misses (hits %.0f, missed %llu)",
                      hits, (unsigned long long)cb.blows_missed());
        check(hits == 1.0f && cb.blows_missed() == 2, buf);

        // The player's ray: the nearest body it enters, and death at zero.
        const float eye[3] = {0.0f, 1.6f, -2.0f}, fwd[3] = {0.0f, 0.0f, 1.0f};
        live[0].pos[0] = 0.0f; live[0].pos[1] = 0.0f; live[0].pos[2] = 0.0f;
        live[1].pos[0] = 0.0f; live[1].pos[1] = 0.0f; live[1].pos[2] = 6.0f;   // behind it
        bool died = false;
        float where[3] = {0, 0, 0};
        uint32_t id = cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a swing reaches the near body (#%u), not the one behind it, for 12: health %.0f",
                      id, live[0].health);
        check(id == 1 && !died && live[0].health == 18.0f, buf);
        const float away[3] = {1.0f, 0.0f, 0.0f};
        check(cb.strike(live, eye, away, 2.6f, 12.0f, died, where) == 0, "a swing past it hits nothing");
        const float back[3] = {0.0f, 1.6f, -4.0f};
        check(cb.strike(live, back, fwd, 2.6f, 12.0f, died, where) == 0,
              "... and so does one swung from out of reach");
        cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a second takes it to %.0f, still alive", live[0].health);
        check(!died && live[0].health == 6.0f, buf);
        cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a third kills it (health %.0f)", live[0].health);
        check(died && live[0].health == 0.0f, buf);

        // The player's swing is in two parts too (engine/player/swing.h):
        // the press starts the animation, the blow lands at its impact.
        engine::player::ToolStats pt;       // the test's own tool, not items.json
        pt.damage = 12.0f;
        pt.impact_s = 0.4f;
        pt.recover_s = 0.2f;
        engine::player::Swing sw;
        check(sw.begin(pt), "the player swings");
        check(!sw.begin(pt), "... and not again while that one is in flight");
        float waited = 0.0f;
        int impacts = 0;
        for (int i = 0; i < 23; ++i) {     // just short of 0.4 s at 1/60
            if (sw.update(1.0f / 60.0f)) ++impacts;
            waited += 1.0f / 60.0f;
        }
        std::snprintf(buf, sizeof buf, "nothing has landed %.2f s in (impacts %d)", waited, impacts);
        check(impacts == 0 && sw.before_impact(), buf);
        for (int i = 0; i < 3; ++i) {
            if (sw.update(1.0f / 60.0f)) ++impacts;
            waited += 1.0f / 60.0f;
        }
        std::snprintf(buf, sizeof buf, "the blow lands at impact_s (%.2f s in, impacts %d)", waited, impacts);
        check(impacts == 1 && !sw.before_impact(), buf);
        check(!sw.begin(pt), "it is recovering, and cannot swing again yet");
        for (int i = 0; i < 11; ++i)
            if (sw.update(1.0f / 60.0f)) ++impacts;
        std::snprintf(buf, sizeof buf, "one impact a swing, no more (impacts %d)", impacts);
        check(impacts == 1 && !sw.busy(), buf);
        check(sw.begin(pt), "after recover_s it can swing again");
        engine::player::ToolStats inst = pt;    // a tool that lands at once
        inst.impact_s = 0.0f;
        inst.recover_s = 0.0f;
        engine::player::Swing fast;
        check(fast.begin(inst), "a tool with no windup swings");
        check(fast.update(1.0f / 60.0f) && !fast.busy(),
              "... and lands on its first frame, free to swing again");

        // A click inside a swing: kept only near its end, and swung the
        // moment it frees up. The window loop's own rule.
        engine::player::Swing bf;       // pt is 0.4 + 0.2 = 0.6 s of swing
        bf.begin(pt);
        bf.update(1.0f / 60.0f);
        check(!bf.buffer(0.3f), "a click early in a swing is thrown away");
        for (int i = 0; i < 24; ++i) bf.update(1.0f / 60.0f);    // ~0.18 s left
        check(bf.buffer(0.3f), "one within swing_buffer_s of its end is kept");
        check(bf.buffer(0.3f) && !bf.take_buffered(),
              "a second replaces it, and nothing comes back while the swing runs");
        bool came = false;
        int steps = 0;
        for (; steps < 30 && !came; ++steps) {
            bf.update(1.0f / 60.0f);
            came = bf.take_buffered();
        }
        std::snprintf(buf, sizeof buf, "the kept click comes back when the swing ends (%.2f s later)",
                      float(steps) / 60.0f);
        check(came && !bf.busy(), buf);
        check(!bf.take_buffered(), "... once only, never a queue");
        check(bf.begin(pt), "and it swings");
        for (int i = 0; i < 25; ++i) bf.update(1.0f / 60.0f);
        check(bf.buffer(0.3f), "another click is kept");
        bf.clear();
        check(!bf.buffered() && !bf.busy(), "... and dies with the swing, as a death clears both");
    }

    // ---- B. the shipping world, at the spawn ------------------------------
    std::fprintf(f, "\nB. a satyr at the spawn (game/data/creatures.json, game/data/items.json)\n");
    check(g_nav_ok && g_creatures_ok && g_minds_ok && g_surv_ok,
          "the navmesh, the creature table, the scripts and the item table");
    if (!g_nav_ok || !g_creatures_ok || !g_minds_ok || !g_surv_ok) {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    }
    const int satyr = g_creature_table.find("satyr");
    const engine::mobs::CreatureKind& MK = g_creature_table.kinds[size_t(satyr)];
    const engine::SeedGround& wg = g_world.ground();
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    g_combat.clear();
    float tsim = 0.0f;
    g_walk = true;
    g_surv_run = true;
    new_game(12.0f);
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 20000; ++i) {
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
        tsim += 1.0f / 60.0f;
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        g_renderer.render(v);
        g_nav.update(g_spawn.x, g_spawn.z, kNavRadius);
        if (i >= 90 && g_nav.settled()) break;
    }
    float player[3] = {g_feet[0], g_feet[1], g_feet[2]};
    // A satyr 10 m away on the mesh, facing the player, in broad daylight.
    const unsigned short walkflag = engine::nav::kFlagWalk;
    float M[3] = {0, 0, 0};
    bool placed = false;
    for (int k = 0; k < 16 && !placed; ++k) {
        const float a = float(k) * 0.3926991f;
        const float x = player[0] + std::sin(a) * 10.0f, z = player[2] + std::cos(a) * 10.0f;
        const float q[3] = {x, wg.height(x, z), z}, ext[3] = {1.0f, 4.0f, 1.0f};
        float out[3];
        if (!g_nav.nearest(q, ext, walkflag, out)) continue;
        const float eye[3] = {out[0], out[1] + 1.6f, out[2]}, chest[3] = {player[0], player[1] + 1.2f, player[2]};
        if (!minds_clear(eye, chest)) continue;
        std::memcpy(M, out, sizeof M);
        placed = true;
    }
    std::snprintf(buf, sizeof buf, "a satyr 10 m from the spawn with clear sight: (%.1f, %.1f, %.1f)", M[0], M[1], M[2]);
    check(placed, buf);
    if (!placed) {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    }
    const float face = std::atan2(player[0] - M[0], player[2] - M[2]);
    const uint32_t mid = C.spawn_at(satyr, M, face, 12.0 * 3600.0);

    // The window's own creature loop, with the player standing where they
    // were put, loud and lit so it sees them at once.
    auto run = [&](float seconds, const std::function<bool()>& until) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG msg = {};
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            felling_frame(g_feet[0], g_feet[2]);
            engine::player::StealthInput si;
            si.body = true;
            si.grounded = true;
            si.speed = 5.0f;         // a jog: heard and seen
            si.lux = 50000.0f;
            g_stealth.update(dt, si);
            engine::player::Motion mo;
            mo.body = true;
            mo.grounded = true;
            mo.feet_y = g_feet[1];
            g_clock.run(dt);
            g_surv.update(dt, mo);
            g_minds.update(dt, minds_player(), minds_clear);
            combat_frame(dt);
            g_loco.update(dt, C.live(), g_feet);
            if (until && until()) break;
        }
        return t;
    };
    auto mob = [&]() { return C.find_live(mid); };
    auto aim = [&](const Mob& w, float eye[3], float dir[3]) {
        eye[0] = player[0];
        eye[1] = player[1] + 1.6f;
        eye[2] = player[2];
        const float to[3] = {w.pos[0] - eye[0], (w.pos[1] + 0.9f) - eye[1], w.pos[2] - eye[2]};
        const float len = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
        for (int c = 0; c < 3; ++c) dir[c] = to[c] / len;
    };

    // 1. It comes, and it hits: the player loses health and stamina.
    std::fprintf(f, "\n1. it attacks\n");
    {
        const float h0 = g_surv.health(), s0 = g_surv.stamina();
        const float waited = run(25.0f, [&] { return g_combat.blows_landed() > 0; });
        const Mob* w = mob();
        const float gap = w ? std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) +
                                        (w->pos[2] - player[2]) * (w->pos[2] - player[2])) : -1.0f;
        std::snprintf(buf, sizeof buf, "it reached the player and its blow landed after %.1f s (state %d, %.1f m off)",
                      waited, w ? w->state : -1, gap);
        check(g_combat.blows_landed() > 0, buf);
        std::snprintf(buf, sizeof buf, "health %.1f -> %.1f (its damage %.0f), stamina %.1f -> %.1f",
                      h0, g_surv.health(), MK.attack.damage, s0, g_surv.stamina());
        check(g_surv.health() <= h0 - MK.attack.damage + 0.01f, buf);
        std::snprintf(buf, sizeof buf, "the red wash is up (hurt %.2f)", g_hurt);
        check(g_hurt > 0.5f, buf);
        // It keeps swinging, but not faster than its recovery allows.
        const unsigned long long one = g_combat.blows_landed();
        run(MK.attack.recover_s * 0.5f, nullptr);
        std::snprintf(buf, sizeof buf, "it does not swing again inside its recovery (%llu blows)",
                      (unsigned long long)g_combat.blows_landed());
        check(g_combat.blows_landed() == one, buf);
        run(MK.attack.recover_s + MK.attack.windup_s + 0.5f, nullptr);
        std::snprintf(buf, sizeof buf, "... and does once it is over (%llu blows)",
                      (unsigned long long)g_combat.blows_landed());
        check(g_combat.blows_landed() > one, buf);
    }

    // 1b. The same blow on a player in the shipping LEATHER set, put on
    // through the hotbar's own path: armour off the blow by Valheim's curve.
    std::fprintf(f, "\n1b. in leather\n");
    {
        const char* set[] = {"leather_cap", "leather_tunic", "leather_trousers", "leather_boots"};
        bool all = true;
        for (const char* id : set) {
            const int it = g_items.find(id);
            if (it < 0) { all = false; continue; }
            g_surv.give(it, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == it) use_hotbar_slot(i);
        }
        const float armor = g_surv.armor();
        std::snprintf(buf, sizeof buf, "the leather set is worn: armour %.2f, %.1f kg, a %s load", armor,
                      g_surv.worn_kg(), g_surv.load().name.c_str());
        check(all && std::fabs(armor - 6.0f) < 1e-3f && std::fabs(g_surv.worn_kg() - 10.0f) < 1e-3f && std::fabs(g_surv.poise_max() - 26.0f) < 1e-3f &&
                  std::fabs(g_surv.worn_noise() - 2.0f) < 1e-3f && g_surv.load().name == "medium", buf);
        const unsigned long long n0 = g_combat.blows_landed();
        const float h0 = g_surv.health();
        run(MK.attack.recover_s + MK.attack.windup_s + 1.0f, [&] { return g_combat.blows_landed() > n0; });
        const float want = engine::player::Survival::armor_reduce(MK.attack.damage, armor);
        std::snprintf(buf, sizeof buf, "its %.0f-point blow took %.2f health through armour %.2f (want %.2f)",
                      MK.attack.damage, h0 - g_surv.health(), armor, want);
        check(g_combat.blows_landed() > n0 && std::fabs((h0 - g_surv.health()) - want) < 0.01f, buf);
        // Its damage in points, off the one garment it landed on (docs/adr-034).
        float points = 0.0f;
        for (int p = 0; p < engine::player::kWearSlots; ++p)
            if (g_surv.worn(p) >= 0) points += g_surv.worn_wear(p) * g_items[g_surv.worn(p)].durability;
        const float blows = float(g_combat.blows_landed() - n0);
        std::snprintf(buf, sizeof buf, "... and wore the leather by %.1f points (%.0f a blow)", points, MK.attack.damage);
        check(std::fabs(points - blows * MK.attack.damage) < 0.05f, buf);
        // Off again, so what follows measures the bare player.
        for (int p = 0; p < engine::player::kWearSlots; ++p) g_surv.take_off(p);
        check(g_surv.armor() == 0.0f, "... and off again");
    }

    // 1c. In PADDED WOOL, with an oiled sponge at work: the blow is turned by the
    // types and then the armour, and ends the sponge.
    std::fprintf(f, "\n1c. in padded wool, an oiled sponge at work\n");
    {
        auto use = [&](const char* id) {
            const int it = g_items.find(id);
            if (it < 0) return false;
            g_surv.give(it, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == it) { use_hotbar_slot(i); return true; }
            return false;
        };
        bool all = true;
        for (const char* id : {"padded_hood", "padded_tunic", "padded_leggings", "padded_wraps"}) all = use(id) && all;
        std::snprintf(buf, sizeof buf, "the padded set is worn: armour %.2f, %.1f kg, poise %.1f, a %s load", g_surv.armor(), g_surv.worn_kg(), g_surv.poise_max(), g_surv.load().name.c_str());
        check(all && std::fabs(g_surv.armor() - 4.0f) < 1e-3f && std::fabs(g_surv.worn_kg() - 5.0f) < 1e-3f && std::fabs(g_surv.poise_max() - 18.0f) < 1e-3f && g_surv.load().name == "light", buf);
        g_surv.rest();
        g_surv.damage(4.0f);
        const int salve = g_items.find("oiled_sponge");
        check(use("oiled_sponge") && g_surv.remedy().item == salve && g_surv.inventory().count_of(salve) == 0, "hurt, and an oiled sponge used from the hotbar");
        // The health just before it lands: the sponge heals up to then.
        const unsigned long long n0 = g_combat.blows_landed();
        float before = g_surv.health();
        bool healing = false;
        run(MK.attack.recover_s + MK.attack.windup_s + 3.0f, [&] {
            if (g_combat.blows_landed() > n0) return true;
            before = g_surv.health();
            healing = g_surv.remedy().item == salve;
            return false;
        });
        const float want = engine::player::Survival::armor_reduce(MK.attack.damage * engine::damage_through(MK.attack.types, g_surv.takes()), 4.0f);
        std::snprintf(buf, sizeof buf, "its %.0f-point blow took %.2f health (want %.2f, leather let %.2f by)", MK.attack.damage, before - g_surv.health(), want,
                      engine::player::Survival::armor_reduce(MK.attack.damage, 6.0f));
        check(g_combat.blows_landed() > n0 && std::fabs((before - g_surv.health()) - want) < 0.06f, buf);
        check(healing && g_surv.remedy().item < 0, "... and the sponge, at work until then, is ended by it");
        for (int p = 0; p < engine::player::kWearSlots; ++p) g_surv.take_off(p);
    }

    // 2. The player swings back: the axe takes it down.
    std::fprintf(f, "\n2. the player swings back\n");
    {
        const int axe = g_items.find("axe");
        check(axe >= 0 && g_items.valid(axe) && g_items[axe].tool.damage > 0.0f,
              "the axe does damage (game/data/items.json)");
        equip_item("axe");     // a new game starts with nothing: the test brings its own
        check(g_surv.hand() == engine::player::ToolUse::Axe, "the axe is in hand");
        check(mob() != nullptr, "the satyr is still alive");
        if (mob() && axe >= 0) {
            const float full = MK.health;
            const engine::player::ToolStats axe_tool = g_items[axe].tool;
            int swings = 0;
            bool killed = false;
            for (; swings < 20 && !killed; ++swings) {
                const Mob* cur = mob();
                if (!cur) { killed = true; break; }
                const float before = cur->health;
                // The press starts the swing; the blow lands impact_s later,
                // at the axe's own impact in its clip.
                g_swing.clear();
                g_swing.begin(axe_tool);
                float waited = 0.0f;
                bool landed = false;
                for (int i = 0; i < 240 && !landed; ++i) {
                    landed = g_swing.update(1.0f / 60.0f);
                    waited += 1.0f / 60.0f;
                }
                float eye[3], dir[3];
                const Mob* now = mob();
                bool hit = false;
                const float was = now ? now->health : 0.0f;
                if (now && swings == 0) {
                    // The first one goes through the window's own path: the
                    // camera aimed as a player aims it, and land_swing at
                    // the impact (chop_origin, the ray, the tree behind).
                    aim(*now, eye, dir);
                    g_camera.yaw = std::atan2(dir[0], dir[2]);
                    g_camera.pitch = std::asin(dir[1]);
                    land_swing(tsim);
                    const Mob* w2 = mob();
                    hit = !w2 || w2->health < was;
                    // Flesh is dear to an axe, and wood is not.
                    const auto& cost = g_items.wear.contact[int(engine::player::ToolUse::Axe)];
                    const float lost = g_surv.inventory().at(g_surv.equipped()).wear * g_items[axe].durability;
                    std::snprintf(buf, sizeof buf, "it cost the axe %.2f points (flesh %.0f, a tree %.0f)", lost,
                                  cost[engine::player::kTouchFlesh] * MK.hide, cost[engine::player::kTouchWood]);
                    check(std::fabs(lost - cost[engine::player::kTouchFlesh] * MK.hide) < 0.01f &&
                              cost[engine::player::kTouchFlesh] >= 5.0f * cost[engine::player::kTouchWood], buf);
                } else if (now) {
                    aim(*now, eye, dir);
                    hit = swing_at_creature(eye, dir, g_swing.tool());
                }
                const Mob* after = mob();
                if (swings == 0) {
                    std::snprintf(buf, sizeof buf,
                                  "the blow lands %.2f s after the press (impact_s %.2f), not on it",
                                  waited, axe_tool.impact_s);
                    check(landed && std::fabs(waited - axe_tool.impact_s) < 0.03f, buf);
                    // It may be dead already: the axe's damage is data, and
                    // one swing of a sharp enough one is the whole satyr.
                    std::snprintf(buf, sizeof buf, "the first swing hits: health %.0f -> %s of %.0f",
                                  before, after ? std::to_string(int(after->health)).c_str() : "dead", full);
                    check(hit && (!after || after->health < before), buf);
                }
                if (!after) killed = true;
                run(0.4f, nullptr);
            }
            std::snprintf(buf, sizeof buf, "%d swings of the axe (%.0f damage against %.0f health) killed it",
                          swings, g_items[axe].tool.damage, full);
            check(killed && !mob(), buf);
            std::snprintf(buf, sizeof buf, "it is out of the live list and counted (%u killed, %zu live)",
                          g_killed, C.live().size());
            check(g_killed >= 1 && C.live().empty(), buf);
        }
    }

    // 3. A wounded satyr stays wounded through a save, and the still.
    std::fprintf(f, "\n3. a wound is saved, and the still\n");
    {
        C.clear();
        g_combat.clear();
        const uint32_t id2 = C.spawn_at(satyr, M, face, 12.0 * 3600.0);
        // It has to walk over before a swing can reach it.
        run(25.0f, [&] {
            const Mob* w = C.find_live(id2);
            if (!w) return false;
            const float dx = w->pos[0] - player[0], dz = w->pos[2] - player[2];
            return dx * dx + dz * dz < 2.0f * 2.0f;
        });
        if (const Mob* cur = C.find_live(id2)) {
            float eye[3], dir[3];
            aim(*cur, eye, dir);
            // A measured scratch, not the axe: what is being tested is that
            // a WOUND survives a save, and the axe's damage is data -- one
            // swing of a sharp enough one leaves nothing to save.
            engine::player::ToolStats scratch;
            scratch.damage = MK.health * 0.25f;
            scratch.reach_m = 2.6f;
            swing_at_creature(eye, dir, scratch);
        }
        const Mob* hurt_mob = C.find_live(id2);
        const float left = hurt_mob ? hurt_mob->health : -1.0f;
        std::string err;
        C.save("build/combat_test.bin", err);
        engine::mobs::Creatures D;
        D.set_table(&g_creature_table);
        D.set_world(wg.field_id());
        const bool loaded = D.load("build/combat_test.bin", err);
        D.update(12.0 * 3600.0, player, engine::mobs::SpawnEnv());
        const Mob* back = D.find_live(id2);
        std::snprintf(buf, sizeof buf, "a wounded satyr (%.0f of %.0f) comes back wounded: %.0f",
                      left, MK.health, back ? back->health : -1.0f);
        check(loaded && back && std::fabs(back->health - left) < 0.01f && left < MK.health, buf);

        // The still: over the player's shoulder, the satyr in front of them.
        if (const Mob* w = C.find_live(id2)) {
            const float bx = w->pos[0] - player[0], bz = w->pos[2] - player[2];
            const float d = std::sqrt(bx * bx + bz * bz);
            const float fx = bx / d, fz = bz / d;        // player -> satyr
            const float rx = -fz, rz = fx;               // and across it
            // Behind the player and off to one side, or the player's own
            // back fills the frame and hides what they are fighting.
            g_camera.x = player[0] - fx * 4.0f + rx * 2.6f;
            g_camera.z = player[2] - fz * 4.0f + rz * 2.6f;
            g_camera.y = player[1] + 2.0f;
            const float mid[3] = {(player[0] + w->pos[0]) * 0.5f, 0.0f, (player[2] + w->pos[2]) * 0.5f};
            g_camera.yaw = std::atan2(mid[0] - g_camera.x, mid[2] - g_camera.z);
            g_camera.pitch = -0.16f;
            g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
            g_char_yaw = g_camera.yaw;
            g_cam_dist = 4.5f;
            g_have_prev_feet = false;
            for (int i = 0; i < 20; ++i) update_character(1.0f / 60.0f, tsim, 0.0f, 0.0f);
            publish_character();
            for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            g_renderer.capture(v, "build/combat_hit.bmp", err);
            std::fprintf(f, "      build/combat_hit.bmp: the player facing a wounded satyr\n");
        }
        // AN AXE THAT BREAKS on it (docs/adr-034): the blow is dulled and still
        // lands, the axe leaves the hand and stays in the bag, and cannot be
        // taken up again.
        if (const Mob* w = C.find_live(id2)) {
            const bool in_hand = equip_item("axe");
            const int at = g_surv.equipped();
            g_surv.inventory().at(at).wear = 0.95f;
            const engine::player::ToolStats dull = hand_tool();
            const engine::player::ToolStats& sharp = g_items[g_surv.inventory().at(at).item].tool;
            float eye[3], dir[3];
            aim(*w, eye, dir);
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            const float was = w->health;
            g_swing.clear();
            g_swing.begin(dull);
            land_swing(tsim);
            g_swing.clear();
            const Mob* after = C.find_live(id2);
            const float took = was - (after ? after->health : 0.0f);
            const bool out = bare_handed() && !g_surv.inventory().at(at).empty() && g_surv.inventory().at(at).wear >= 1.0f;
            use_hotbar_slot(at);
            std::snprintf(buf, sizeof buf, "an axe at 5%% does %.1f of its %.0f, and breaks: out of the hand and in the bag %d, taken up again %d",
                          dull.flesh(), sharp.flesh(), int(out), int(!bare_handed()));
            check(in_hand && took > 0.0f && dull.flesh() < 0.7f * sharp.flesh() && out && bare_handed(), buf);
        }
        // A SPEAR THRUST AT A TREE: nothing to the tree, a great deal to the spear.
        {
            std::vector<engine::TreeFelling::WoodShape> ws;
            const float feet0[3] = {g_feet[0], g_feet[1], g_feet[2]};
            g_felling.wood_near(player, 35.0f, ws);
            bool tried = false;
            float lost = 0.0f;
            const int sp = g_items.find("spear");
            for (size_t i = 0; i < ws.size() && !tried; ++i)
                for (int k = 0; k < 8 && !tried; ++k) {
                    const float a = float(k) * 0.785398f, r = ws[i].r + 1.3f;
                    const float x = ws[i].a[0] + std::sin(a) * r, z = ws[i].a[2] + std::cos(a) * r;
                    g_feet[0] = x; g_feet[2] = z;
                    g_feet[1] = g_world.ground_below(x, z, ws[i].a[1] + 3.0f);
                    float eye[3];
                    chop_origin(eye);
                    g_camera.x = eye[0]; g_camera.y = eye[1]; g_camera.z = eye[2];
                    g_camera.yaw = std::atan2(ws[i].a[0] - eye[0], ws[i].a[2] - eye[2]);
                    g_camera.pitch = 0.0f;
                    if (!equip_item("spear")) break;
                    float fwd[3], right[3], up[3];
                    g_camera.basis(fwd, right, up);
                    bool on = false;
                    for (const SwingTarget& tg : swing_query(eye, fwd, g_items[sp].tool)) on = on || (tg.kind == SwingTarget::kWood && tg.centre_first);
                    if (!on) continue;
                    tried = true;
                    g_swing.begin(hand_tool());
                    land_swing(tsim);
                    g_swing.clear();
                    lost = g_surv.inventory().at(g_surv.equipped()).wear * g_items[sp].durability;
                }
            const float want = g_items[sp].contact_cost(g_items.wear, engine::player::kTouchWoodHard);
            std::snprintf(buf, sizeof buf, "a spear thrust at a tree loses %.0f points of its %.0f (want %.0f)", lost, g_items[sp].durability, want);
            check(tried && std::fabs(lost - want) < 0.01f, buf);
            // ... and at a plain boulder, which is no target of a swing's.
            tried = false;
            lost = 0.0f;
            for (const worldgen::RockInstance& r : g_world.rock_field().rocks()) {
                const engine::RockKindLook* lk = g_renderer.rocks().look(r.kind);
                const float dx = r.x - player[0], dz = r.z - player[2];
                if (tried || r.size < 1.0f || dx * dx + dz * dz > 34.0f * 34.0f || (lk && !lk->item.empty())) continue;
                for (int k = 0; k < 8 && !tried; ++k) {
                    const float a = float(k) * 0.785398f, away = 0.5f * r.size + 1.2f;
                    g_feet[0] = r.x + std::sin(a) * away;
                    g_feet[2] = r.z + std::cos(a) * away;
                    g_feet[1] = g_world.ground_below(g_feet[0], g_feet[2], r.y + 4.0f);
                    float eye[3];
                    chop_origin(eye);
                    g_camera.x = eye[0]; g_camera.y = eye[1]; g_camera.z = eye[2];
                    g_camera.yaw = std::atan2(r.x - eye[0], r.z - eye[2]);
                    g_camera.pitch = std::atan2(r.y + 0.25f * r.size - eye[1], away);
                    float fwd[3], right[3], up[3];
                    g_camera.basis(fwd, right, up);
                    int prop = 0;
                    if (g_physics.probe_ray(eye, fwd, 2.7f, prop) < 0.0f || !prop || !equip_item("spear")) continue;
                    if (!swing_query(eye, fwd, g_items[sp].tool).empty()) continue;
                    tried = true;
                    g_surv.inventory().at(g_surv.equipped()).wear = 0.0f;
                    g_swing.begin(hand_tool());
                    land_swing(tsim);
                    g_swing.clear();
                    lost = g_surv.inventory().at(g_surv.equipped()).wear * g_items[sp].durability;
                }
            }
            const float rock_want = g_items[sp].contact_cost(g_items.wear, engine::player::kTouchOreHard);
            std::snprintf(buf, sizeof buf, "... and at a boulder %.0f (want %.0f; one was in reach %d)", lost, rock_want, int(tried));
            check(tried && std::fabs(lost - rock_want) < 0.01f, buf);
            for (int k = 0; k < 3; ++k) g_feet[k] = feet0[k];
        }
        // What each weapon does to each kind, for tuning by (docs/adr-034).
        std::fprintf(f, "      damage a blow (blows to kill):\n");
        for (const char* id : {"axe", "stone_axe", "copper_axe", "club", "spear", "hunting_knife", "horn_pick"}) {
            const engine::player::ToolStats& T2 = g_items[g_items.find(id)].tool;
            std::fprintf(f, "      %-14s", id);
            for (size_t k = 0; k < g_creature_table.kinds.size(); ++k) {
                const engine::mobs::CreatureKind& K2 = g_creature_table.kinds[k];
                if (K2.npc) continue;
                const float d = T2.flesh() * creature_through(int(k), T2);
                std::fprintf(f, " %s %.1f (%d)", K2.id.c_str(), d, int(std::ceil(K2.health / d - 1e-3f)));
            }
            std::fprintf(f, "\n");
        }
    }

    C.clear();
    run(0.05f, nullptr);
    std::snprintf(buf, sizeof buf, "no script errors (%zu; build/creature_log.txt)", g_minds.errors());
    check(g_minds.errors() == 0, buf);

    // ---- C. what the player has BUILT, as a target (ADR-009 decision 12) ---
    //
    // One swing, one target, both ways round: a wall in front of the axe
    // takes the blow where the creature behind it would have, and a wall
    // in front of a creature takes the blow the player behind it would
    // have. Neither needs a line of behaviour script -- a satyr already
    // swings when the player is within reach, and reach does not know
    // about walls.
    if (g_build_ok) {
        std::fprintf(f, "\nC. what the player has built, as a target\n");
        g_structures.clear();
        build_world_changed();
        const int t_wall = g_pieces.find("wood_wall_2x2");
        const int axe2 = g_items.find("axe");
        check(t_wall >= 0 && axe2 >= 0, "the wall and the axe are in the tables");
        if (t_wall >= 0 && axe2 >= 0) {
            const engine::player::ToolStats& at2 = g_items[axe2].tool;
            const float wx = g_feet[0] + 2.0f, wz = g_feet[2];
            const float wy = wg.height(wx, wz);
            const float wp[3] = {wx, wy, wz};
            const float wr[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const uint32_t w = g_structures.place(t_wall, wp, wr, 0.0);
            g_renderer.set_structures(&g_structures);
            build_world_changed();
            const engine::build::Placed* wq = g_structures.find(w);
            const float hp0 = wq ? wq->health : 0.0f;

            // C1. THE AXE. Swung at the wall from the player's own place, at
            // the height of the wall's middle: from the eye it read the
            // ground and not the wall wherever the ground rose 1.6 m in the
            // 2 m between (v40's spawn), which says nothing about walls.
            float eye2[3] = {g_feet[0], wy + 1.0f, g_feet[2]};
            float dir2[3] = {1.0f, 0.0f, 0.0f};
            const bool took = swing_at_build(eye2, dir2, at2);
            const engine::build::Placed* w1 = g_structures.find(w);
            std::snprintf(buf, sizeof buf,
                          "C1 the axe takes a wall: %.0f health -> %.0f, %.0f a swing",
                          double(hp0), w1 ? double(w1->health) : 0.0, double(at2.damage));
            check(took && w1 && w1->health < hp0 &&
                  std::fabs((hp0 - w1->health) - at2.damage) < 0.01f, buf);

            // C2. AND IT COMES DOWN, with its cost on the ground. Driven
            // through the same `build_take_blow` every cause uses, on a
            // wall already worn to one swing.
            int wood0 = 0;
            for (size_t i = 0; i < g_world.drops().drops().size(); ++i)
                if (g_world.drops().drops()[i].item == "wood")
                    wood0 += g_world.drops().drops()[i].count;
            if (w1) g_structures.damage(w, w1->health - 1.0f);
            const bool down = build_take_blow(w, at2.damage);
            int wood1 = 0;
            for (size_t i = 0; i < g_world.drops().drops().size(); ++i)
                if (g_world.drops().drops()[i].item == "wood")
                    wood1 += g_world.drops().drops()[i].count;
            std::snprintf(buf, sizeof buf,
                          "C2 it comes down and leaves its cost: gone %d, wood on the ground "
                          "%d -> %d", down ? 1 : 0, wood0, wood1);
            check(down && !g_structures.find(w) && wood1 > wood0, buf);

            // C3. A CREATURE'S BLOW MEETS IT FIRST. The wall goes back
            // between the satyr and the player, and the satyr swings at
            // the player as it always would: the wall is nearer, so the
            // wall takes it and the player is untouched.
            const uint32_t w2 = g_structures.place(t_wall, wp, wr, 0.0);
            g_renderer.set_structures(&g_structures);
            build_world_changed();
            const engine::build::Placed* wq2 = g_structures.find(w2);
            const float hp2 = wq2 ? wq2->health : 0.0f;
            const float was = g_surv.health();
            // The blow's own arithmetic, driven as section A drives it:
            // the satyr stands beyond the wall and swings at the player.
            float from[3] = {g_feet[0] + 3.0f, g_feet[1], g_feet[2]};
            float d3[3] = {-1.0f, 0.0f, 0.0f};
            bool aimed3 = false;
            {
                uint32_t id3 = 0;
                float dist3 = 0.0f;
                const float f3[3] = {from[0], from[1] + 0.9f, from[2]};
                aimed3 = g_structures.aim(f3, d3, f3, MK.attack.reach_m, id3, dist3);
                // The return says whether it CAME DOWN; one blow of a
                // satyr's does not take a 2 x 2 wall down, and should not.
                if (aimed3) build_take_blow(id3, MK.attack.damage);
            }
            const engine::build::Placed* w3 = g_structures.find(w2);
            std::snprintf(buf, sizeof buf,
                          "C3 a satyr's blow meets the wall first: %.0f health -> %.0f (%.0f a "
                          "blow), the player %.0f -> %.0f",
                          double(hp2), w3 ? double(w3->health) : 0.0,
                          double(MK.attack.damage), double(was), double(g_surv.health()));
            check(aimed3 && w3 && std::fabs((hp2 - w3->health) - MK.attack.damage) < 0.01f &&
                  g_surv.health() == was, buf);
            if (w3) g_structures.remove(w2);
            build_world_changed();
        }
    }

    // ---- C4. every creature presses its blow (docs/adr-035) -----------------
    // A player who stands, backs off, runs for it or goes round it, the creature
    // driven as the window drives it. The control: the same with nothing driving
    // it, which backing off at a jog beats.
    {
        std::fprintf(f, "\nC4. pressing a blow\n");
        const auto keep = g_loco.drive;
        g_walk = true;
        g_swing.clear();
        enum { kStand, kBack, kSprintOff, kRound, kSprintRound, kLate, kControl, kCases };
        static const char* const kSay[kCases] = {"standing", "backing off at a jog", "sprinting off after 0.25 s", "jogging round",
                                                 "sprinting round", "a jog aside once it is set", "backing off, nothing driving it"};
        for (size_t k = 0; k < g_creature_table.kinds.size(); ++k) {
            const engine::mobs::CreatureKind& K = g_creature_table.kinds[k];
            if (K.npc || K.attack.damage <= 0.0f) continue;
            const bool leaps = K.attack.leap_m > 0.0f, runs = K.attack.advance == 2;
            // 1 it must be hit, 0 it must not, -1 only reported.
            const int want[kCases] = {1, runs ? 1 : -1, 0, 1, leaps ? 0 : 1, k == size_t(g_creature_table.find("satyr")) ? 0 : -1, 0};
            std::fprintf(f, "  %s: arc %.0f, set for its last %.2f s, planted %.2f s\n", K.id.c_str(), K.attack.arc_deg, K.attack.commit_s, K.attack.follow_s);
            for (int c = 0; c < kCases; ++c) {
                C.clear();
                g_combat.clear();
                g_loco.clear();
                g_loco.drive = nullptr;
                if (c != kControl) g_loco.drive = keep;
                g_physics.place_character(player[0], player[1] + 0.3f, player[2]);
                for (int i = 0; i < 30; ++i) step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                const float reach = K.attack.reach_m - 0.3f;
                const float dx = M[0] - player[0], dz = M[2] - player[2], l = std::sqrt(dx * dx + dz * dz);
                const float x = player[0] + dx / l * reach, z = player[2] + dz / l * reach;
                const float at[3] = {x, g_world.ground_below(x, z, player[1] + 2.0f) + 0.05f, z};
                const uint32_t id = C.spawn_at(int(k), at, std::atan2(-dx, -dz), 0.0, 0);
                float dealt = 0.0f, went = 0.0f, t = 0.0f;
                for (int i = 0; i < 10; ++i) { g_loco.update(1.0f / 60.0f, C.live(), g_feet); tsim += 1.0f / 60.0f; }
                if (const Mob* m = C.find_live(id)) g_combat.begin(*m);
                auto frame = [&](float vx, float vz) {
                    step_window_physics(1.0f / 60.0f, tsim, vx, vz, false, 0.0f);
                    Combat::Target tg;
                    tg.present = true;
                    std::memcpy(tg.feet, g_feet, sizeof tg.feet);
                    g_combat.update(1.0f / 60.0f, C.live(), tg, [&](const Combat::Blow& b) { dealt += b.damage; });
                    g_loco.update(1.0f / 60.0f, C.live(), g_feet);
                    tsim += 1.0f / 60.0f;
                    t += 1.0f / 60.0f;
                };
                for (int i = 0; i < 240 && g_combat.winding_up(id); ++i) {
                    const Mob* m = C.find_live(id);
                    if (!m) break;
                    const float rx = g_feet[0] - m->pos[0], rz = g_feet[2] - m->pos[2], r = (std::max)(0.01f, std::sqrt(rx * rx + rz * rz));
                    float out = 0.0f, round = 0.0f;
                    if (c == kBack || c == kControl) out = kJogSpeed;
                    if (c == kSprintOff && t >= 0.25f) out = kSprintSpeed;
                    if (c == kRound && t >= (leaps ? K.attack.windup_s - 0.4f : 0.2f)) round = kJogSpeed;
                    if (c == kSprintRound) round = kSprintSpeed;
                    if (c == kLate && g_combat.committed(id)) round = kJogSpeed;
                    frame((rx * out + rz * round) / r, (rz * out - rx * round) / r);
                }
                const Mob* m = C.find_live(id);
                if (m) went = std::hypot(m->pos[0] - at[0], m->pos[2] - at[2]);
                std::snprintf(buf, sizeof buf, "%s, %s: %s (it went %.1f m, %.1f m from them)", K.id.c_str(), kSay[c], dealt > 0.0f ? "HIT" : "clear", went,
                              m ? std::hypot(g_feet[0] - m->pos[0], g_feet[2] - m->pos[2]) : -1.0f);
                if (want[c] < 0) std::fprintf(f, "      %s\n", buf);
                else check(m && (dealt > 0.0f) == (want[c] == 1), buf);
                if (c != kStand || !m) continue;
                // Planted after it, whatever its script asks, and then not.
                Mob* w = C.find_live(id);
                const float x0 = w->pos[0], z0 = w->pos[2], y0 = w->yaw;
                float still = 0.0f, turned = 0.0f, after = 0.0f;
                for (int i = 0; i < 90; ++i) {
                    w = C.find_live(id);
                    w->gait = 2;
                    w->goal[0] = M[0] + dx; w->goal[1] = M[1]; w->goal[2] = M[2] + dz;
                    frame(0.0f, 0.0f);
                    w = C.find_live(id);
                    after = std::hypot(w->pos[0] - x0, w->pos[2] - z0);
                    if (float(i) / 60.0f < K.attack.follow_s - 0.05f) { still = after; turned = std::fabs(w->yaw - y0); }
                }
                std::snprintf(buf, sizeof buf, "%s, told to go on after its blow: %.2f m and %.2f rad while planted, %.1f m by 1.5 s", K.id.c_str(), still, turned, after);
                check(still < 0.2f && turned < 0.02f && after > 0.5f, buf);
            }
        }
        g_loco.drive = keep;
        C.clear();
        g_combat.clear();
        g_loco.clear();
    }

    // ---- D. quality stars and what a kill leaves (ADR-017 phase 1) --------
    std::fprintf(f, "\nD. quality stars and what a kill leaves (ADR-017)\n");
    {
        const engine::mobs::CreatureTable& T = g_creature_table;
        const int sheep = T.find("amalthea"), mouf = T.find("goat"), lord = T.find("satyr_lord");
        check(sheep >= 0 && mouf >= 0 && lord >= 0, "creatures.json has the amalthea, the goat and the satyr_lord");
        if (sheep >= 0 && mouf >= 0 && lord >= 0) {
            // D1. The table.
            std::snprintf(buf, sizeof buf,
                          "D1 %zu star rows; health x%.1f / x%.1f / x%.1f, damage x%.1f / x%.1f / x%.1f; "
                          "max stars: amalthea %d, satyr lord %d",
                          T.stars.size(), T.level(0).health, T.level(1).health, T.level(2).health,
                          T.level(0).damage, T.level(1).damage, T.level(2).damage, T.max_stars(sheep),
                          T.max_stars(lord));
            check(T.stars.size() == 2 && T.level(0).health == 1.0f && T.level(0).drops == 1.0f &&
                      T.max_stars(sheep) == 2 && T.max_stars(lord) == 0, buf);

            // D2. The roll: conditional, so the shares are p1 (1 - p2) and p1 p2.
            int got[3] = {0, 0, 0}, lord_any = 0;
            const int kN = 200000;
            for (int i = 0; i < kN; ++i) {
                uint64_t h = uint64_t(i) * 0x9E3779B97F4A7C15ull + 0x1234567ull;
                h ^= h >> 29;
                h *= 0xBF58476D1CE4E5B9ull;
                h ^= h >> 32;
                ++got[engine::mobs::roll_stars(T, sheep, h)];
                lord_any += engine::mobs::roll_stars(T, lord, h) > 0 ? 1 : 0;
            }
            const double p1 = T.stars[0].chance, p2 = T.stars[1].chance;
            const double want1 = p1 * (1.0 - p2), want2 = p1 * p2;
            const double s1 = double(got[1]) / kN, s2 = double(got[2]) / kN;
            std::snprintf(buf, sizeof buf, "D2 %d spawns: one star %.4f (want %.4f), two %.4f (want %.4f); "
                          "the satyr lord starred %d times", kN, s1, want1, s2, want2, lord_any);
            check(std::fabs(s1 - want1) < 0.004 && std::fabs(s2 - want2) < 0.0015 && lord_any == 0, buf);

            // D3. Health is derived; a cap clamps.
            C.clear();
            g_combat.clear();
            const uint32_t a2 = C.spawn_at(sheep, M, face, 12.0 * 3600.0, 2);
            const uint32_t l2 = C.spawn_at(lord, M, face, 12.0 * 3600.0, 2);
            const Mob* A2 = C.find_live(a2);
            const Mob* L2 = C.find_live(l2);
            std::snprintf(buf, sizeof buf, "D3 a two-star amalthea has %.0f health (its kind's %.0f x 3); "
                          "a satyr lord asked for two stars has %d",
                          A2 ? A2->health : -1.0f, T.kinds[size_t(sheep)].health, L2 ? L2->stars : -1);
            check(A2 && A2->stars == 2 && std::fabs(A2->health - T.kinds[size_t(sheep)].health * 3.0f) < 0.01f &&
                      std::fabs(engine::mobs::mob_max_health(T, *A2) - A2->health) < 0.01f && L2 && L2->stars == 0,
                  buf);

            // D4. A starred blow: a one-star goat a metre off, facing the player.
            C.clear();
            g_combat.clear();
            const float bx = M[0] - player[0], bz = M[2] - player[2];
            const float bl = std::sqrt(bx * bx + bz * bz);
            const float near_m[3] = {player[0] + bx / bl, player[1], player[2] + bz / bl};
            const uint32_t m1 = C.spawn_at(mouf, near_m, std::atan2(-bx, -bz), 12.0 * 3600.0, 1);
            float dealt = -1.0f;
            if (const Mob* w = C.find_live(m1)) g_combat.begin(*w);
            engine::mobs::Combat::Target tg;
            tg.present = true;
            std::memcpy(tg.feet, player, sizeof tg.feet);
            for (int k = 0; k < 120 && dealt < 0.0f; ++k)
                g_combat.update(1.0f / 60.0f, C.live(), tg, [&](const engine::mobs::Combat::Blow& b) { dealt = b.damage; });
            const float want_dmg = T.kinds[size_t(mouf)].attack.damage * T.level(1).damage;
            std::snprintf(buf, sizeof buf, "D4 a one-star goat's blow: %.1f (its kind's %.1f x %.1f)", dealt,
                          T.kinds[size_t(mouf)].attack.damage, T.level(1).damage);
            check(std::fabs(dealt - want_dmg) < 0.01f, buf);
            g_combat.clear();

            // D5. What a kill leaves, through the one door every death uses.
            auto count_near = [&](const std::string& item, const float at[3]) {
                int n = 0;
                for (const engine::Drops::Drop& d : g_world.drops().drops()) {
                    if (d.item != item || d.going) continue;
                    const float dx = d.pos[0] - at[0], dz = d.pos[2] - at[2];
                    if (dx * dx + dz * dz < 2.0f * 2.0f) n += d.count;
                }
                return n;
            };
            const int iw = g_items.find("wool"), im = g_items.find("raw_mutton"), ig = g_items.find("raw_goat");
            const bool layer = g_world.drops().ready();
            auto death = [&](int kind, int stars, float side, int& wool, int& meat, int& total) {
                const float at[3] = {player[0] - bz / bl * side, player[1], player[2] + bx / bl * side};
                float pos[3] = {at[0], wg.height(at[0], at[2]), at[2]};
                const uint32_t id = C.spawn_at(kind, pos, 0.0f, 12.0 * 3600.0 + side, stars);
                // Meat is the kind's own: mutton off a sheep, goat off a goat.
                const int bag_w = iw >= 0 ? g_surv.inventory().count_of(iw) : 0,
                          bag_m = (im >= 0 ? g_surv.inventory().count_of(im) : 0) + (ig >= 0 ? g_surv.inventory().count_of(ig) : 0);
                const int w0 = count_near("wool", pos), m0 = count_near("raw_mutton", pos) + count_near("raw_goat", pos);
                const uint64_t before = g_creature_drops;
                creature_died(id);
                total = int(g_creature_drops - before);
                if (layer) {
                    wool = count_near("wool", pos) - w0;
                    meat = count_near("raw_mutton", pos) + count_near("raw_goat", pos) - m0;
                } else {
                    wool = (iw >= 0 ? g_surv.inventory().count_of(iw) : 0) - bag_w;
                    meat = (im >= 0 ? g_surv.inventory().count_of(im) : 0) + (ig >= 0 ? g_surv.inventory().count_of(ig) : 0) - bag_m;
                }
                return C.find_live(id) == nullptr;
            };
            int w0 = 0, m0 = 0, t0 = 0, w2 = 0, m2 = 0, t2 = 0, wf = 0, mf = 0, tf = 0;
            const bool g0 = death(sheep, 0, 6.0f, w0, m0, t0);
            const bool g2 = death(sheep, 2, -6.0f, w2, m2, t2);
            const bool gf = death(mouf, 1, 12.0f, wf, mf, tf);
            std::snprintf(buf, sizeof buf, "D5 %s: a plain amalthea leaves %d wool and %d mutton (1-2 each)",
                          layer ? "on the ground" : "into the bag (no drop layer)", w0, m0);
            check(g0 && w0 >= 1 && w0 <= 2 && m0 >= 1 && m0 <= 2 && t0 == w0 + m0, buf);
            std::snprintf(buf, sizeof buf, "D5 a two-star amalthea leaves %d wool and %d mutton (3-6 each: x3)", w2, m2);
            check(g2 && w2 >= 3 && w2 <= 6 && m2 >= 3 && m2 <= 6 && t2 == w2 + m2, buf);
            // ... and its SKIN, one a goat, which is what leather is made
            // from (the rest of the total once the mutton is counted).
            // (A one-star goat leaves its horn half the time, two of them: x2.)
            std::snprintf(buf, sizeof buf, "D5 a one-star goat leaves %d goat meat (2-6: x2), %d skin and horn (2 skin, "
                          "and 2 horns or none) and %d wool", mf, tf - mf, wf);
            check(gf && mf >= 2 && mf <= 6 && wf == 0 && (tf - mf == 2 || tf - mf == 4), buf);
            // D5b. THE HORN'S CHANCE RISES WITH THE STARS (creatures.json
            // `star_chance`): 25% plain, 50% at one star, 75% at two --
            // rolled for 2000 goats a level, nothing set down.
            {
                const engine::mobs::CreatureKind& G = T.kinds[size_t(mouf)];
                size_t horn = G.drops.size();
                for (size_t i = 0; i < G.drops.size(); ++i)
                    if (G.drops[i].item == "goat_horn") horn = i;
                check(horn < G.drops.size(), "D5b the goat drops a goat horn");
                float share[3] = {0, 0, 0};
                const int n = 2000;
                for (int st = 0; st < 3 && horn < G.drops.size(); ++st) {
                    int got = 0;
                    for (int i = 0; i < n; ++i) {
                        engine::mobs::Mob probe;
                        probe.id = uint32_t(90000 + i);
                        probe.kind = mouf;
                        probe.stars = st;
                        probe.born = 100.0 + double(i) * 7.0;
                        for (const std::pair<size_t, int>& r : roll_drops(probe))
                            if (r.first == horn) { ++got; break; }
                    }
                    share[st] = float(got) / float(n);
                }
                std::snprintf(buf, sizeof buf, "D5b a goat leaves a horn %.1f%% plain, %.1f%% at one star, %.1f%% at two "
                              "(25 / 50 / 75)", share[0] * 100.0f, share[1] * 100.0f, share[2] * 100.0f);
                check(std::fabs(share[0] - 0.25f) < 0.04f && std::fabs(share[1] - 0.50f) < 0.04f &&
                          std::fabs(share[2] - 0.75f) < 0.04f, buf);
            }
            // ... and the same creature always leaves the same thing.
            {
                engine::mobs::Mob probe;
                probe.id = 4242;
                probe.kind = sheep;
                probe.stars = 1;
                probe.born = 777.0;
                probe.pos[0] = player[0] + 30.0f;
                probe.pos[2] = player[2];
                probe.pos[1] = wg.height(probe.pos[0], probe.pos[2]);
                const int r1 = creature_drops(probe), r2 = creature_drops(probe);
                std::snprintf(buf, sizeof buf, "D5 the rolls are the creature's own: %d and %d", r1, r2);
                check(r1 == r2 && r1 > 0, buf);
            }

            // D6. Stars survive a save.
            C.clear();
            const uint32_t s6 = C.spawn_at(mouf, M, face, 12.0 * 3600.0, 2);
            if (Mob* w = C.find_live(s6)) w->health = 70.0f;
            std::string err;
            C.save("build/combat_test.bin", err);
            engine::mobs::Creatures D;
            D.set_table(&g_creature_table);
            D.set_world(wg.field_id());
            const bool loaded = D.load("build/combat_test.bin", err);
            D.update(12.0 * 3600.0, player, engine::mobs::SpawnEnv());
            const Mob* back = D.find_live(s6);
            std::snprintf(buf, sizeof buf, "D6 a two-star goat at 70 of %.0f comes back with %d stars and %.0f",
                          T.kinds[size_t(mouf)].health * 3.0f, back ? back->stars : -1, back ? back->health : -1.0f);
            check(loaded && back && back->stars == 2 && std::fabs(back->health - 70.0f) < 0.01f, buf);

            // D7. The nameplate's list: a starred amalthea 6 m ahead, in view.
            C.clear();
            g_creature_hurt_at.clear();
            const float ahead[3] = {player[0] + bx / bl * 6.0f, 0.0f, player[2] + bz / bl * 6.0f};
            float pos7[3] = {ahead[0], wg.height(ahead[0], ahead[2]), ahead[2]};
            const uint32_t s7 = C.spawn_at(sheep, pos7, 0.0f, 12.0 * 3600.0, 1);
            g_camera.x = player[0];
            g_camera.y = player[1] + 1.6f;
            g_camera.z = player[2];
            g_camera.yaw = std::atan2(bx, bz);
            g_camera.pitch = -0.05f;
            std::memcpy(g_feet, player, sizeof player);
            const std::vector<engine::ui::CreatureView> views = creature_views();
            const engine::ui::CreatureView* v7 = nullptr;
            for (const engine::ui::CreatureView& v : views)
                if (v.id == s7) v7 = &v;
            std::snprintf(buf, sizeof buf, "D7 engine.creatures() lists it: %s, %d star, %.0f of %.0f, %.1f m, "
                          "on screen at (%.2f, %.2f)", v7 ? v7->name.c_str() : "missing", v7 ? v7->stars : -1,
                          v7 ? v7->health : -1.0f, v7 ? v7->max_health : -1.0f, v7 ? v7->dist : -1.0f,
                          v7 ? v7->sx : -1.0f, v7 ? v7->sy : -1.0f);
            check(v7 && v7->stars == 1 && std::fabs(v7->sx - 0.5f) < 0.05f && v7->sy > 0.3f && v7->sy < 0.8f &&
                      v7->hurt_s < 0.0f && std::fabs(v7->max_health - T.kinds[size_t(sheep)].health * 2.0f) < 0.01f,
                  buf);
            // Turned away, it is off the list.
            g_camera.yaw += 3.14159265f;
            bool behind = false;
            for (const engine::ui::CreatureView& v : creature_views()) behind = behind || v.id == s7;
            check(!behind, "D7 ... and not with the camera turned away from it");
            C.clear();
        }
    }

    // ---- E. thrown loot (docs/adr-018 phase 1) ----------------------------
    // A kill throws its loot out of the body as physics objects; every one
    // comes to rest and is an ordinary drop again; one thrown at the player
    // is caught by touch, one in the air is taken by E, and a save taken
    // mid-flight falls the rest of the way on load.
    std::fprintf(f, "\nE. thrown loot (docs/adr-018-death-ragdolls-gore.md, phase 1)\n");
    if (g_world.drops().ready()) {
        engine::Drops& DR = g_world.drops();
        const engine::mobs::CreatureTable& T = g_creature_table;
        const int sheep = T.find("amalthea");
        const int im = g_items.find("raw_mutton");
        DR.clear();
        g_combat.clear();
        C.clear();
        const float dt = 1.0f / 60.0f;
        auto tick = [&]() {
            MSG msg = {};
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            felling_frame(g_feet[0], g_feet[2]);
            drops_frame(dt);
        };
        auto mutton_in_bag = [&]() { return im >= 0 ? g_surv.inventory().count_of(im) : 0; };

        // E1. A two-star sheep 8 m off: its loot leaves the body flying.
        float S[3] = {0, 0, 0};
        bool sited = false;
        for (int k = 0; k < 16 && !sited; ++k) {
            const float a = float(k) * 0.3926991f;
            const float x = player[0] + std::sin(a) * 8.0f, z = player[2] + std::cos(a) * 8.0f;
            const float q[3] = {x, wg.height(x, z), z}, ext[3] = {1.0f, 4.0f, 1.0f};
            if (g_nav.nearest(q, ext, walkflag, S)) sited = true;
        }
        check(sited && sheep >= 0, "E1 ground for a sheep 8 m from the player");
        if (sited && sheep >= 0) {
            const uint32_t id = C.spawn_at(sheep, S, 0.0f, 12.0 * 3600.0, 2);
            const uint64_t before = g_creature_drops;
            creature_died(id);
            const int rolled = int(g_creature_drops - before);
            int held = 0;
            for (const engine::Drops::Drop& d : DR.drops()) held += d.count;
            const size_t flying0 = DR.flying();
            std::snprintf(buf, sizeof buf,
                          "E1 a two-star amalthea throws %zu objects (max_thrown %d) holding %d items of the %d rolled; "
                          "every one flying", flying0, g_items.drops.max_thrown, held, rolled);
            check(flying0 >= 2 && int(flying0) <= g_items.drops.max_thrown && flying0 == DR.drops().size() &&
                  held == rolled, buf);
            float peak = -1e9f;
            for (const engine::Drops::Drop& d : DR.drops()) peak = (std::max)(peak, d.pos[1]);
            const float start_peak = peak;

            // E2. They fly, land, and come to rest as ordinary drops.
            // A still from beside the body as they leave it and another once
            // they lie there: a capture renders without stepping physics, so
            // each holds the moment it was taken.
            auto still = [&](const char* path) {
                // Standing eye height over the REAL ground 3 m off, looking
                // at the drops' middle: the navmesh point is the 2.5D
                // height, a metre under the surface here, and a camera
                // placed from it sat in the grass.
                float c[3] = {S[0], S[1], S[2]};
                if (!DR.drops().empty()) {
                    c[0] = c[1] = c[2] = 0.0f;
                    for (const engine::Drops::Drop& d : DR.drops())
                        for (int k = 0; k < 3; ++k) c[k] += d.pos[k] / float(DR.drops().size());
                }
                g_camera.x = c[0] + 2.1f; g_camera.z = c[2] - 2.1f;
                g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, c[1] + 6.0f) + 1.7f;
                const float dx = c[0] - g_camera.x, dy = c[1] - g_camera.y, dz = c[2] - g_camera.z;
                g_camera.yaw = std::atan2(dx, dz);
                g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                // What publish_character does in the window: the grass is
                // pressed under what lies in it.
                if (g_trample) stamp_trample();
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                std::string e2;
                g_renderer.capture(v, path, e2);
                std::fprintf(f, "      %s\n", path);
            };
            float t = 0.0f, spread = 0.0f, worst_y = 0.0f;
            bool shot = false;
            for (; t < 12.0f && DR.flying() > 0; t += dt) {
                tick();
                for (const engine::Drops::Drop& d : DR.drops()) peak = (std::max)(peak, d.pos[1]);
                if (!shot && t > 0.22f) { still("build/loot_flying.bmp"); shot = true; }
            }
            still("build/loot_rest.bmp");
            int held2 = 0;
            for (const engine::Drops::Drop& d : DR.drops()) {
                held2 += d.count;
                const float dx = d.pos[0] - S[0], dz = d.pos[2] - S[2];
                spread = (std::max)(spread, std::sqrt(dx * dx + dz * dz));
                worst_y = (std::max)(worst_y, std::fabs(d.pos[1] - wg.height(d.pos[0], d.pos[2])));
            }
            std::snprintf(buf, sizeof buf,
                          "E2 all at rest after %.2f s (air_max %.1f): %zu drops holding %d items, rose %.2f m over "
                          "the throw, landed up to %.2f m out and within %.2f m of the ground",
                          t, g_items.drops.air_max_s, DR.drops().size(), held2, peak - start_peak, spread, worst_y);
            check(DR.flying() == 0 && t < g_items.drops.air_max_s + 0.1f && held2 == rolled &&
                  peak - start_peak > 0.3f && spread > 0.4f && spread < 8.0f && worst_y < 1.5f, buf);
            int lying = 0;
            for (const engine::Drops::Drop& d : DR.drops()) lying += d.body == 0 ? 1 : 0;
            std::snprintf(buf, sizeof buf, "E2 none keeps a body at rest (haunches and fleeces take no collider): %d of %zu",
                          lying, DR.drops().size());
            check(lying == int(DR.drops().size()), buf);
            // ... and the shapes are the items' own.
            bool shapes = true;
            for (const engine::Drops::Drop& d : DR.drops())
                shapes = shapes && d.shape == (d.item == "wool" ? engine::Drops::Shape::Fleece : engine::Drops::Shape::Haunch);
            check(shapes, "E2 wool lies as a fleece and mutton as a haunch (items.json drop_shape)");
        }
        DR.clear();

        // E3. THE TOUCH CATCH: a joint thrown at the player's chest from
        // 3 m, arriving in half a second, goes into the bag in the air.
        if (im >= 0) {
            const float chest[3] = {player[0], player[1] + 1.1f, player[2]};
            const float from[3] = {player[0] + 3.0f, player[1] + 1.4f, player[2]};
            const float T0 = 0.5f;
            // Aimed under the PHYSICS world's gravity, which is 22 m/s2
            // (physics_world.cpp: a stylised fall), not 9.81: aimed for
            // 9.81 the joint dropped to knee height by the time it reached
            // the player, and only the flat ground at the old spawn let it
            // skid into the body -- v49's rise in front of the feet caught
            // it 0.5 m short.
            const float vel[3] = {(chest[0] - from[0]) / T0, (chest[1] - from[1]) / T0 + 11.0f * T0,
                                  (chest[2] - from[2]) / T0};
            const float spin[3] = {0.0f, 3.0f, 0.0f};
            const int bag0 = mutton_in_bag();
            const uint64_t caught0 = g_caught;
            // PICK-UP REACH held off for this one (ADR-019): measured from
            // the body's surface it takes a joint arriving at the chest a
            // frame before it touches, which is right, and would leave this
            // check -- which is about the CATCH -- measuring the other rule.
            const bool skills_were = g_skills_ok;
            g_skills_ok = false;
            const uint32_t tid = DR.throw_out("raw_mutton", 1, from, vel, spin, g_clock.seconds());
            float t = 0.0f;
            bool gone = false;
            float closest = 1.0e9f, closest_t = -1.0f, feet_moved = 0.0f;
            float touch_t = -1.0f, touch_p[3] = {0, 0, 0}, last_free = 0.0f, first_air = -1.0f;
            for (; t < 2.0f && !gone; t += dt) {
                tick();
                gone = true;
                for (const engine::Drops::Drop& d : DR.drops()) {
                    gone = gone && d.id != tid;
                    if (d.id != tid) continue;
                    // How near the joint came to the body's axis, for the report.
                    const float dx = d.pos[0] - g_feet[0], dz = d.pos[2] - g_feet[2];
                    const float dy = d.pos[1] < g_feet[1] ? g_feet[1] - d.pos[1]
                                   : (d.pos[1] > g_feet[1] + 1.7f ? d.pos[1] - g_feet[1] - 1.7f : 0.0f);
                    const float dd = std::sqrt(dx * dx + dz * dz + dy * dy);
                    if (dd < closest) { closest = dd; closest_t = t; }
                    if (touch_t < 0.0f && d.free_t < last_free) {
                        touch_t = t;
                        for (int k = 0; k < 3; ++k) touch_p[k] = d.pos[k] - player[k];
                    }
                    last_free = d.free_t;
                    if (first_air < 0.0f && d.free_t >= 0.1f) first_air = t;
                }
                const float mx = g_feet[0] - player[0], my = g_feet[1] - player[1], mz = g_feet[2] - player[2];
                feet_moved = (std::max)(feet_moved, std::sqrt(mx * mx + my * my + mz * mz));
            }
            g_skills_ok = skills_were;
            std::fprintf(f, "      thrown from (%+.2f, %+.2f, %+.2f) off the feet; nearest the body's axis %.2f m at %.2f s; "
                            "the feet moved up to %.2f m; on foot %d\n",
                         from[0] - player[0], from[1] - player[1], from[2] - player[2], closest, closest_t,
                         feet_moved, int(g_walk));
            std::fprintf(f, "      first touched something at %.2f s at (%+.2f, %+.2f, %+.2f) off the feet; airborne from %.2f s; "
                            "catch grace %.2f s\n", touch_t, touch_p[0], touch_p[1], touch_p[2], first_air,
                         g_items.drops.catch_grace_s);
            std::snprintf(buf, sizeof buf,
                          "E3 a joint thrown at the player from 3 m is CAUGHT in the air at %.2f s: mutton in the bag "
                          "%d -> %d, catches %llu -> %llu",
                          t, bag0, mutton_in_bag(), (unsigned long long)caught0, (unsigned long long)g_caught);
            check(gone && mutton_in_bag() == bag0 + 1 && g_caught == caught0 + 1 && t < 0.8f, buf);
            DR.clear();

            // E4. ... and one thrown to land 2.5 m short of them is NOT.
            const float short_to[3] = {player[0] + 2.5f, player[1], player[2]};
            const float vel2[3] = {(short_to[0] - from[0]) / T0, (short_to[1] - from[1]) / T0 + 4.905f * T0, 0.0f};
            const uint64_t caught1 = g_caught;
            DR.throw_out("raw_mutton", 1, from, vel2, spin, g_clock.seconds());
            for (float u = 0.0f; u < 4.0f && DR.flying() > 0; u += dt) tick();
            std::snprintf(buf, sizeof buf, "E4 one that lands short is not caught: catches %llu -> %llu, %zu lying",
                          (unsigned long long)caught1, (unsigned long long)g_caught, DR.drops().size());
            check(g_caught == caught1 && DR.drops().size() == 1, buf);
            DR.clear();

            // E5. E ON ONE IN THE AIR: thrown straight up 1.6 m in front of
            // the player, aimed at and picked up through pick_up() itself.
            const float cd = g_cam_dist;
            g_cam_dist = 0.0f;            // first person: the hand is the eye
            float fwd0[3] = {1.0f, 0.0f, 0.0f};
            const float at5[3] = {player[0] + 1.6f, player[1] + 1.0f, player[2]};
            const float up5[3] = {0.0f, 3.0f, 0.0f};
            const uint32_t eid = DR.throw_out("raw_mutton", 1, at5, up5, spin, g_clock.seconds());
            for (int k = 0; k < 9; ++k) tick();      // 0.15 s: rising still
            bool airborne = false;
            float c5[3] = {0, 0, 0};
            for (const engine::Drops::Drop& d : DR.drops())
                if (d.id == eid) { airborne = d.flying; std::memcpy(c5, d.pos, sizeof c5); }
            g_camera.x = player[0]; g_camera.y = player[1] + 1.6f; g_camera.z = player[2];
            const float dx = c5[0] - g_camera.x, dy = c5[1] + 0.06f - g_camera.y, dz = c5[2] - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            g_camera.forward(fwd0);
            const int bag5 = mutton_in_bag();
            pick_up();
            finish_pulls();
            bool still = false;
            for (const engine::Drops::Drop& d : DR.drops()) still = still || d.id == eid;
            std::snprintf(buf, sizeof buf,
                          "E5 E takes one still in the air (flying %d, %.2f m up): mutton %d -> %d",
                          airborne ? 1 : 0, c5[1] - player[1], bag5, mutton_in_bag());
            check(airborne && !still && mutton_in_bag() == bag5 + 1, buf);
            g_cam_dist = cd;
            DR.clear();

            // E6. A SAVE MID-FLIGHT: it loads flying and falls.
            const float at6[3] = {player[0] + 4.0f, player[1] + 3.0f, player[2] + 4.0f};
            const float zero[3] = {0.0f, 0.0f, 0.0f};
            DR.throw_out("raw_mutton", 1, at6, zero, zero, g_clock.seconds());
            for (int k = 0; k < 6; ++k) tick();
            std::string err;
            const float y_saved = DR.drops().empty() ? 0.0f : DR.drops()[0].pos[1];
            const bool saved = DR.save("build/combat_drops.bin", 0x18u, err);
            DR.clear();
            bool mis = false;
            const bool loaded = DR.load("build/combat_drops.bin", 0x18u, err, mis);
            const bool flew = DR.flying() == 1;
            for (float u = 0.0f; u < 4.0f && DR.flying() > 0; u += dt) tick();
            const float y_rest = DR.drops().empty() ? 1e9f : DR.drops()[0].pos[1];
            // Against the REAL surface (the edited field marched down), not
            // the 2.5D height, which layer 6's overhang term leaves metres
            // off in places.
            const float ground6 = DR.drops().empty() ? 0.0f
                : g_world.ground_below(DR.drops()[0].pos[0], DR.drops()[0].pos[2], y_saved + 1.0f);
            std::snprintf(buf, sizeof buf,
                          "E6 saved mid-flight %.2f m over the ground, loaded flying (%d), came to rest %.2f m over it "
                          "(the 2.5D height says %.2f)",
                          y_saved - ground6, flew ? 1 : 0, y_rest - ground6, y_rest - wg.height(at6[0], at6[2]));
            check(saved && loaded && flew && DR.flying() == 0 && y_rest < y_saved - 1.0f &&
                  std::fabs(y_rest - ground6) < 0.5f, buf);
            DR.clear();
            std::remove("build/combat_drops.bin");
        }
    } else {
        check(false, "E the drop layer is up");
    }

    // ---- F. bleeding and burning (docs/adr-034, engine/conditions.h) --------
    std::fprintf(f, "\nF. bleeding and burning\n");
    {
        const engine::ConditionTuning& T3 = g_items.conditions;
        const float dt3 = 1.0f / 60.0f;
        const int bl = engine::kBleeding, bu = engine::kBurning;
        auto run_for = [&](float s) { for (float u = 0.0f; u < s - 1e-4f; u += dt3) conditions_frame(dt3); };
        auto put = [&](const char* kind, float health) {
            C.clear();
            g_combat.clear();
            conditions_frame(dt3);        // forgets the last one's
            const float to[3] = {player[0], player[1], player[2] + 1.6f};
            const uint32_t id = C.spawn_at(g_creature_table.find(kind), to, 3.14159265f, 12.0 * 3600.0, 0);
            if (Mob* m = C.find_live(id)) m->health = health;
            return id;
        };
        auto blow = [&](uint32_t id, const char* tool) {
            engine::player::ToolStats t3 = g_items[g_items.find(tool)].tool;
            t3.sneak_mult = 1.0f;
            const Mob* m = C.find_live(id);
            const float dir[3] = {0.0f, 0.0f, 1.0f}, pt[3] = {m->pos[0], m->pos[1] + 1.0f, m->pos[2]};
            strike_creature(id, pt, dir, t3);
        };
        auto state = [&](uint32_t id) -> const engine::Afflictions* {
            const auto it = g_afflicted.find(id);
            return it == g_afflicted.end() ? nullptr : &it->second.a;
        };
        const bool walk0 = g_walk;
        g_walk = false;                   // the player is out of it to begin with
        const float rain3 = g_world.rain_override();
        g_world.set_rain(0.0f);        // the weather's own rain shortens every fire here
        // F1. Blows to each condition, by weapon and by what is struck.
        struct Row { const char* tool; const char* kind; int c; };
        for (const Row& r : {Row{"hunting_knife", "satyr", bl}, Row{"stone_axe", "satyr", bl}, Row{"hunting_knife", "cyclops", bl},
                             Row{"torch", "satyr", bu}, Row{"torch", "amalthea", bu}, Row{"torch", "cyclops", bu}, Row{"club", "satyr", bl}}) {
            const uint32_t id = put(r.kind, 1000.0f);
            const engine::player::ToolStats& t3 = g_items[g_items.find(r.tool)].tool;
            const int k3 = g_creature_table.find(r.kind);
            const float each = t3.builds[r.c] * creature_through(k3, t3), at = g_creature_table.kinds[size_t(k3)].gives_in[r.c];
            const int want = each > 0.0f ? int(std::ceil(at / each - 1e-3f)) : 0;
            int n = 0;
            while (n < 12 && !(state(id) && state(id)->on(r.c))) { blow(id, r.tool); ++n; }
            if (n == 12) n = 0;
            std::snprintf(buf, sizeof buf, "F1 the %s on the %s: %s on blow %d (%.1f a blow, it gives in at %.0f)", r.tool, r.kind,
                          engine::condition_name(r.c), n, each, at);
            check(n == want, buf);
        }
        // F2. What each takes, and a run doubling it.
        const float whole = g_creature_table.kinds[size_t(satyr)].health;
        auto loses = [&](int c, int gait, float seconds) {
            const uint32_t id = put("satyr", 1000.0f);
            float b[engine::kConditions] = {0, 0};
            b[c] = 1000.0f;
            C.find_live(id)->gait = gait;
            afflict_creature(*C.find_live(id), b, 1.0f, true);
            run_for(seconds);
            const Mob* m = C.find_live(id);
            return m ? 1000.0f - m->health : -1.0f;
        };
        const float bleeds = T3.row[bl].time_s * (T3.row[bl].damage_s + T3.row[bl].health_s * whole);
        const float burns = T3.row[bu].time_s * (T3.row[bu].damage_s + T3.row[bu].health_s * whole) *
                            g_creature_table.kinds[size_t(satyr)].takes.by[engine::kFire];
        const float a1 = loses(bl, 0, 12.0f), a2 = loses(bl, 2, 12.0f), a3 = loses(bu, 0, 12.0f);
        std::snprintf(buf, sizeof buf, "F2 a satyr bleeds %.1f in all (%.1f), %.1f running; burns %.1f (%.1f)", a1, bleeds, a2, a3, burns);
        check(std::fabs(a1 - bleeds) < 0.1f && std::fabs(a2 - T3.bleed_run * bleeds) < 0.2f && std::fabs(a3 - burns) < 0.1f, buf);
        {
            g_world.set_rain(1.0f);
            const float wet = loses(bu, 0, 12.0f);
            g_world.set_rain(0.0f);
            std::snprintf(buf, sizeof buf, "F2b in full rain the fire takes %.1f (%.1f / %.0f)", wet, burns, T3.burn_rain);
            check(std::fabs(wet - burns / T3.burn_rain) < 0.1f, buf);
        }
        // F3. Its fire is a light while it burns and no longer; the sea puts it out.
        {
            const size_t lights = g_renderer.lights().size();
            const uint32_t id = put("satyr", 1000.0f);
            const float b[engine::kConditions] = {0.0f, 1000.0f};
            afflict_creature(*C.find_live(id), b, 1.0f, true);
            run_for(0.5f);
            const bool lit = g_renderer.lights().size() == lights + 1;
            C.find_live(id)->pos[1] = wg.table().sea_level - 1.0f;
            const float h3 = C.find_live(id)->health;
            run_for(0.5f);
            const bool out = !state(id) || !state(id)->on(bu);
            check(lit && out && C.find_live(id)->health == h3 && g_renderer.lights().size() == lights, "F3 a burning satyr is a light; under the sea it is out, and dark");
        }
        // F4. It can die of it: counted, and through the door every death uses.
        {
            const uint32_t id = put("satyr", 3.0f);
            const float b[engine::kConditions] = {1000.0f, 0.0f};
            const uint64_t k0 = g_condition_kills;
            const auto dead0 = g_killed;
            afflict_creature(*C.find_live(id), b, 1.0f, true);
            run_for(6.0f);
            check(!C.find_live(id) && g_condition_kills == k0 + 1 && g_killed == dead0 + 1 && g_afflicted.empty(), "F4 at 3 health it bleeds to death, once");
        }
        // F5. The torch through the window's own swing: it hits, and fells nothing.
        {
            const uint32_t id = put("satyr", 1000.0f);
            g_walk = true;
            for (int k = 0; k < 3; ++k) g_feet[k] = player[k];
            const bool in_hand = equip_item("torch") && engine::player::swings(g_surv.hand());
            const Mob* m = C.find_live(id);
            float eye[3];
            chop_origin(eye);
            g_camera.yaw = std::atan2(m->pos[0] - eye[0], m->pos[2] - eye[2]);
            g_camera.pitch = -0.2f;
            g_swing.clear();
            g_swing.begin(hand_tool());
            land_swing(tsim);
            g_swing.clear();
            std::snprintf(buf, sizeof buf, "F5 a torch swung at a satyr takes %.1f and builds %.1f of fire", 1000.0f - C.find_live(id)->health,
                          state(id) ? state(id)->meter[bu] : 0.0f);
            check(in_hand && C.find_live(id)->health < 1000.0f && state(id) && state(id)->meter[bu] > 0.0f, buf);
            const int ti = g_items.find("torch");
            const float worn = g_surv.inventory().at(g_surv.equipped()).wear * g_items[ti].durability;
            const float cost = g_items[ti].contact_cost(g_items.wear, engine::player::kTouchFlesh);
            std::snprintf(buf, sizeof buf, "F5 and it cost the torch %.1f of its %.0f points", worn, g_items[ti].durability);
            check(cost > 0.0f && std::fabs(worn - cost) < 0.01f, buf);
            C.clear();
        }
        // F6. The player: standing still, running, burning, in wool, in a fire.
        auto player_loses = [&](int c, float speed) {
            new_game(12.0f);
            clear_player_afflictions();
            float b[engine::kConditions] = {0, 0};
            b[c] = 1000.0f;
            afflict_player(b, 1.0f);
            g_walk_v[0] = speed;
            g_walk_v[1] = 0.0f;
            const float h3 = g_surv.health();
            run_for(12.0f);
            g_walk_v[0] = 0.0f;
            return h3 - g_surv.health();
        };
        const bool run0 = g_surv_run;
        g_surv_run = true;
        const float base = g_surv.tuning().base_health;
        const float pb = T3.row[bl].time_s * (T3.row[bl].damage_s + T3.row[bl].health_s * base);
        const float pf = T3.row[bu].time_s * (T3.row[bu].damage_s + T3.row[bu].health_s * base);
        const float s1 = player_loses(bl, 0.0f), s2 = player_loses(bl, 1.4f), s3 = player_loses(bl, 5.0f), s4 = player_loses(bu, 0.0f);
        std::snprintf(buf, sizeof buf, "F6 bleeding takes %.1f standing still, %.1f walking, %.1f at a jog; fire %.1f (of %.0f)", s1, s2, s3, s4, base);
        check(std::fabs(s1 - pb / T3.bleed_still) < 0.1f && std::fabs(s2 - pb) < 0.1f && std::fabs(s3 - pb * T3.bleed_run) < 0.2f && std::fabs(s4 - pf) < 0.1f, buf);
        {
            new_game(12.0f);
            clear_player_afflictions();
            const int tunic = g_items.find("wool_tunic");
            g_surv.give(tunic, 1);
            g_surv.use_slot(0);
            const float b[engine::kConditions] = {0.0f, 1000.0f};
            afflict_player(b, 1.0f);
            run_for(12.0f);
            const float lost = g_surv.worn_wear(engine::player::kWearChest) * g_items[tunic].durability;
            std::snprintf(buf, sizeof buf, "F7 in a wool tunic the same fire takes %.1f, and %.1f points off the tunic", base - g_surv.health(), lost);
            check(base - g_surv.health() > s4 + 0.5f && std::fabs(lost - T3.burn_garment_s * T3.row[bu].time_s) < 0.2f, buf);
        }
        if (g_build_ok) {
            new_game(12.0f);
            clear_player_afflictions();
            const float rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const float at[3] = {g_feet[0], g_feet[1], g_feet[2]};
            g_structures.place(g_pieces.find("campfire"), at, rot, g_world.game_time());
            float beside = 0.0f, on = 0.0f;
            g_feet[0] = at[0] + 1.0f;
            run_for(2.0f);
            beside = g_player_afflicted.a.meter[bu];
            g_feet[0] = at[0];
            while (on < 3.0f && !g_player_afflicted.a.on(bu)) { conditions_frame(dt3); on += dt3; }
            std::snprintf(buf, sizeof buf, "F8 a metre from a campfire nothing (%.1f); stood in, alight after %.2f s", beside, on);
            check(beside == 0.0f && on > 0.2f && on < 1.0f, buf);
            g_structures.clear();
        }
        // F9. Who minds being alight: each by its own row. All of them in the
        // middle of a fight, and the ones that mind it leave it.
        for (const char* kind : {"satyr", "amalthea", "goat", "cyclops", "satyr_lord", "cyclops_warden"}) {
            const int k9 = g_creature_table.find(kind);
            const bool minds = g_creature_table.kinds[size_t(k9)].on_fire != engine::mobs::OnFire::Fight;
            new_game(12.0f);
            clear_player_afflictions();
            g_walk = true;
            const uint32_t id = put(kind, 5000.0f);
            run(0.5f, nullptr);
            const Mob* m = C.find_live(id);
            const float from[3] = {m->pos[0], m->pos[1], m->pos[2]};
            const float b[engine::kConditions] = {0.0f, 1000.0f};
            afflict_creature(*m, b, 1.0f, true);
            float went = 0.0f;
            bool alight = false, swung = false;
            run(2.5f, [&] {
                const Mob* q = C.find_live(id);
                if (!q) return true;
                went = (std::max)(went, std::hypot(q->pos[0] - from[0], q->pos[2] - from[2]));
                const engine::mobs::Minds::Mind* mi = g_minds.mind(id);
                alight = alight || (mi && mi->alight);
                swung = swung || g_combat.winding_up(id);
                return false;
            });
            run(3.0f, nullptr);
            const engine::mobs::Minds::Mind* mi = g_minds.mind(id);
            const bool over = !(mi && mi->alight);
            std::snprintf(buf, sizeof buf, "F9 the %s alight: %s, went %.1f m, %s; its own again after: %s", kind, alight ? "minds it" : "does not",
                          went, swung ? "swung at the player" : "swung at nobody", over ? "yes" : "NO");
            check(alight == minds && over && (minds ? went > 2.0f && !swung : std::string(kind) == "satyr_lord" || swung), buf);
            C.clear();
        }
        // The stills: alight by night and at noon.
        struct Shot { const char* kind; float hour; const char* path; };
        for (const Shot& sh : {Shot{"satyr", 23.0f, "build/burning.bmp"}, Shot{"satyr", 12.0f, "build/burning_noon.bmp"},
                               Shot{"amalthea", 23.0f, "build/burning_sheep.bmp"}}) {
            clear_player_afflictions();
            g_walk = false;
            const uint32_t id = put(sh.kind, 5000.0f);
            const float b[engine::kConditions] = {0.0f, 1000.0f};
            g_renderer.set_time_of_day(sh.hour);
            afflict_creature(*C.find_live(id), b, 1.0f, true);
            const uint64_t puffs = g_body_puffs;
            const float dt0 = g_renderer.post_dt_override();
            g_renderer.set_post_dt_override(dt3);
            // Played, not posed: the smoke is flown by the frames it is drawn in.
            for (int i = 0; i < 75; ++i) {
                conditions_frame(dt3);
                publish_creatures(dt3, player);
                smoke_frame(dt3);
                engine::ViewConstants w = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, w);
                g_renderer.render(w);
                tsim += dt3;
            }
            const Mob* m = C.find_live(id);
            g_camera.x = m->pos[0] + 1.9f; g_camera.y = m->pos[1] + 1.7f; g_camera.z = m->pos[2] - 2.1f;
            g_camera.yaw = std::atan2(m->pos[0] - g_camera.x, m->pos[2] - g_camera.z);
            g_camera.pitch = -0.18f;
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            std::string err;
            g_renderer.capture(v, sh.path, err);
            g_renderer.set_post_dt_override(dt0);
            std::snprintf(buf, sizeof buf, "F10 the %s alight gives off %llu puffs of smoke in 1.25 s", sh.kind, (unsigned long long)(g_body_puffs - puffs));
            check(g_body_puffs - puffs >= 25 && g_body_puffs - puffs <= 110, buf);
            std::fprintf(f, "      %s: the %s on fire\n", sh.path, sh.kind);
            C.clear();
            conditions_frame(dt3);
        }
        g_renderer.set_time_of_day(12.0f);
        g_world.set_rain(rain3);
        g_surv_run = run0;
        g_walk = walk0;
    }

    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
