// --players-test (docs/adr-036-multiplayer.md, phase 1): a SECOND PLAYER in the world,
// put where the test wants them, and creatures minding both. Through creatures_frame,
// the window's own path, wherever there is ground under it. build/players_test.txt.
int run_players_test(const engine::TestRun&) {
    std::remove("build/players_test.txt");
    FILE* f = std::fopen("build/players_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    using engine::mobs::Mob;
    const float dt = 1.0f / 60.0f, aspect = 16.0f / 9.0f;
    check(g_creatures_ok && g_minds_ok && g_nav_ok && g_surv_ok, "the creatures, their scripts, the navmesh and the items");
    if (fails) { std::fclose(f); return fails; }
    engine::mobs::Creatures& C = g_creatures;
    const int satyr = g_creature_table.find("satyr");
    C.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();

    engine::player::Player two;
    two.id = 2;
    two.name = "Two";
    two.on_foot = true;
    join_world(two);
    two.surv.new_character();

    float tsim = 0.0f, hold[3] = {0, 0, 0};
    // Both standing where they are put, jogging as far as anyone hears, in daylight.
    auto step = [&]() {
        g_physics.place_character(hold[0], hold[1] + 0.05f, hold[2]);
        step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
        tsim += dt;
        engine::player::StealthInput si;
        si.body = si.grounded = true;
        si.speed = 5.0f;
        si.lux = 50000.0f;
        g_stealth.update(dt, si);
        two.stealth.update(dt, si);
        g_poise.update(dt, 5.0f);
        two.poise.update(dt, 5.0f);
        creatures_frame(dt, false, aspect);
    };
    for (int k = 0; k < 3; ++k) hold[k] = k == 0 ? g_spawn.x : k == 1 ? g_spawn.ground : g_spawn.z;
    for (int i = 0; i < 60; ++i) step();
    for (int k = 0; k < 3; ++k) hold[k] = g_feet[k];
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto fresh = [&]() {
        C.clear();
        g_combat.clear();
        g_loco.clear();
        g_minds.clear();
        g_poise = two.poise = engine::Poise();
        two.dodge = DodgeRun();
        new_game(12.0f);
        two.surv.new_character();
    };

    // ---- A. which of them it minds, with nothing in the way ---------------------
    std::fprintf(f, "\nA. which player a creature minds (minds.h: kSwitchShare %.1f, kKeepS %.0f s, kStruckS %.0f s)\n",
                 engine::mobs::Minds::kSwitchShare, engine::mobs::Minds::kKeepS, engine::mobs::Minds::kStruckS);
    {
        fresh();
        const uint32_t id = C.spawn_at(satyr, home, 0.0f, g_clock.seconds());
        std::vector<engine::mobs::Minds::Player> ps = {minds_player(g_me), minds_player(two)};
        // Straight ahead at `a` and `b` metres; negative, behind it. Its body is left out.
        auto look = [&](float a, float b, float seconds, float db = -100.0f) {
            for (float t = 0.0f; t < seconds; t += dt) {
                Mob* m = C.find_live(id);
                for (int k = 0; k < 3; ++k) m->pos[k] = home[k];
                m->yaw = 0.0f;
                const float d[2] = {a, b};
                for (int k = 0; k < 2; ++k) {
                    ps[size_t(k)].feet[0] = home[0] + (k ? 0.6f : -0.6f);
                    ps[size_t(k)].feet[1] = home[1];
                    ps[size_t(k)].feet[2] = home[2] + d[k];
                    ps[size_t(k)].level_db = db;
                }
                g_minds.update(dt, ps, nullptr);
            }
            return g_minds.mind(id)->who;
        };
        check(look(10, 14, 2.2f) == 1, "at 10 and 14 m it minds the nearer, player 1");
        check(look(10, 8, 2.2f) == 1, "player 2 comes to 8: it stays with 1");
        check(look(10, 5, 2.2f) == 2, "... and to 5, half as far off: it goes for 2");
        check(look(4, 5, 2.2f) == 2, "player 1 at 4 against 2's 5: it stays with 2");
        {
            Mob* m = C.find_live(id);
            g_minds.hurt(*m, 1.0f, ps[0].feet, 0, 1);
            check(g_minds.mind(id)->who == 1 && look(4, 5, 2.2f) == 1, "player 1 strikes it: it turns on 1");
            g_minds.hurt(*C.find_live(id), 1.0f, ps[1].feet, 0, 2);
            check(look(3, 14, 4.0f) == 2, "player 2 strikes it from 14 m with 1 at 3: it is 2's for four seconds");
            check(look(3, 14, 3.0f) == 1, "... and once that is over goes back to the one beside it");
        }
        check(look(-20, 5, 2.0f) == 1, "player 1 out of its sight for 2 s: it follows them yet");
        check(look(-20, 5, 2.5f) == 2, "... and past three, with 2 in plain view, it goes for 2");
        look(-20, -20, 6.0f);
        check(g_minds.mind(id)->who == 0, "neither seen nor heard: it minds nobody");
        check(look(-15, -8, 2.2f, 60.0f) == 2, "both jogging behind it: it listens to the louder, player 2");
        // What a sneak attack asks.
        fresh();
        const uint32_t id2 = C.spawn_at(satyr, home, 0.0f, g_clock.seconds());
        for (int i = 0; i < 90; ++i) {
            Mob* m = C.find_live(id2);
            for (int k = 0; k < 3; ++k) m->pos[k] = home[k];
            m->yaw = 0.0f;
            ps[0].feet[2] = home[2] + 10.0f;
            ps[1].feet[2] = home[2] - 10.0f;
            ps[0].level_db = ps[1].level_db = -100.0f;
            g_minds.update(dt, ps, nullptr);
        }
        const Mob& m = *C.find_live(id2);
        check(g_minds.unaware_s(m, 1) < 1.5 && g_minds.unaware_s(m, 2) > 1e6 && g_minds.unaware_s(m) < 1.5,
              "player 1 before it, player 2 behind it: it knows of 1 and not of 2, who may still sneak up on it");
    }

    // ---- B. fights -------------------------------------------------------------------
    // Two places near the start, on the mesh, that see each other.
    std::fprintf(f, "\nB. two satyrs, two players\n");
    float there[3] = {0, 0, 0};
    bool found = false;
    for (int k = 0; k < 48 && !found; ++k) {
        const float a = float(k) * 0.1308997f, d = 16.0f;
        const float q[3] = {home[0] + d * std::sin(a), g_world.ground().height(home[0] + d * std::sin(a), home[2] + d * std::cos(a)),
                            home[2] + d * std::cos(a)}, ext[3] = {1.0f, 3.0f, 1.0f};
        if (!g_nav.nearest(q, ext, engine::nav::kFlagWalk, there) || std::fabs(there[1] - home[1]) > 2.0f) continue;
        const float e0[3] = {home[0], home[1] + 1.6f, home[2]}, e1[3] = {there[0], there[1] + 1.2f, there[2]};
        if (!minds_clear(e0, e1)) continue;
        // ... with clear ground 4 m short of either end for a satyr to come over.
        found = true;
        const float w = std::hypot(there[0] - home[0], there[2] - home[2]);
        for (int e = 0; e < 2 && found; ++e) {
            const float u = e ? 1.0f - 4.0f / w : 4.0f / w;
            const float s0[3] = {home[0] + (there[0] - home[0]) * u, home[1] + (there[1] - home[1]) * u, home[2] + (there[2] - home[2]) * u};
            const float tight[3] = {0.2f, 1.5f, 0.2f};
            float on[3], len = 0.0f;
            bool whole = false;
            std::vector<float> way;
            found = g_nav.nearest(s0, tight, engine::nav::kFlagWalk, on) && std::hypot(on[0] - s0[0], on[2] - s0[2]) < 0.1f &&
                    g_nav.path(on, e ? there : home, engine::nav::kFlagWalk, way, &len, &whole) && whole && len < 4.5f;
        }
    }
    check(found, "a second place 16 m off, in clear view, with a way to each over open ground");
    if (found) {
        const float ux = (there[0] - home[0]) / std::hypot(there[0] - home[0], there[2] - home[2]);
        const float uz = (there[2] - home[2]) / std::hypot(there[0] - home[0], there[2] - home[2]);
        const float to_two = std::atan2(ux, uz);
        // One `d` metres short of a player on the line between them, facing them.
        auto put = [&](const float at[3], float d, bool at_two) {
            const float s = at_two ? -d : d;
            float p[3] = {at[0] + ux * s, at[1], at[2] + uz * s};
            const float ext[3] = {0.5f, 2.0f, 0.5f}, q[3] = {p[0], p[1], p[2]};
            g_nav.nearest(q, ext, engine::nav::kFlagWalk, p);
            return C.spawn_at(satyr, p, at_two ? to_two : to_two + 3.1415927f, g_clock.seconds());
        };
        auto stand = [&](const float at[3]) { for (int k = 0; k < 3; ++k) two.feet[k] = at[k]; };
        stand(there);
        {
            fresh();
            const uint32_t a = put(home, 4.0f, false), b = put(there, 4.0f, true);
            const float h1 = g_surv.health(), h2 = two.surv.health();
            int wa = 0, wb = 0;
            for (int i = 0; i < 150; ++i) step();
            if (const auto* m = g_minds.mind(a)) wa = m->who;
            if (const auto* m = g_minds.mind(b)) wb = m->who;
            std::snprintf(buf, sizeof buf, "each goes for its own: satyrs on players %d and %d; health %.1f -> %.1f and %.1f -> %.1f", wa, wb,
                          h1, g_surv.health(), h2, two.surv.health());
            check(wa == 1 && wb == 2 && g_surv.health() < h1 && two.surv.health() < h2, buf);
        }
        {
            fresh();
            put(there, 4.0f, true);
            const float h1 = g_surv.health(), h2 = two.surv.health(), s2 = two.surv.stamina();
            bool down = false, me = false;
            for (int i = 0; i < 150; ++i) { step(); down = down || two.poise.staggered(); me = me || g_poise.staggered(); }
            std::snprintf(buf, sizeof buf, "one on player 2 alone: they go %.1f -> %.1f, stamina %.0f -> %.0f, staggered %s; player 1 untouched at %.1f", h2,
                          two.surv.health(), s2, two.surv.stamina(), down ? "yes" : "no", g_surv.health());
            check(two.surv.health() < h2 && down && !me && g_surv.health() == h1 && two.surv.stamina() < s2, buf);
        }
        {
            // The same blow, with player 2 in the safe part of a dodge all through it.
            fresh();
            put(there, 4.0f, true);
            const float h2 = two.surv.health();
            for (int i = 0; i < 150; ++i) {
                two.dodge.on = true;
                two.dodge.how.safe_s[0] = 0.0f;
                two.dodge.how.safe_s[1] = 1.0f;
                two.dodge.t = 0.5f;
                step();
            }
            check(two.surv.health() == h2, "... and in the safe part of their own dodge it does not find them");
            two.dodge = DodgeRun();
        }
        // Creatures are stepped sixty times a second (docs/adr-036): the chase is the
        // same whatever the frames, and what is DRAWN moves evenly in every one.
        float ran[3] = {0, 0, 0};
        const float rates[3] = {60.0f, 144.0f, 37.0f};
        for (int r = 0; r < 3; ++r) {
            fresh();
            g_steps.reset();
            const uint32_t id = put(home, 14.0f, false);
            const float fdt = 1.0f / rates[r];
            stand(home);
            two.feet[0] += 200.0f;       // out of it
            float was[3] = {0, 0, 0}, first[2] = {0, 0}, least = 9.0f, most = 0.0f, late = 0.0f;
            int seen = 0;
            for (int i = 0; i < int(2.0f * rates[r]); ++i) {
                g_physics.place_character(hold[0], hold[1] + 0.05f, hold[2]);
                step_window_physics(fdt, tsim, 0.0f, 0.0f, false, 0.0f);
                tsim += fdt;
                creatures_frame(fdt, false, aspect);
                const Mob* m = C.find_live(id);
                const engine::mobs::Locomotion::Body* lb = g_loco.body(id);
                if (!m || !lb) break;
                float at[3], yaw;
                g_sim.drawn(*m, g_steps.between(), at, yaw);
                if (i == 0) { first[0] = at[0]; first[1] = at[2]; }
                late = (std::max)(late, std::hypot(at[0] - m->pos[0], at[2] - m->pos[2]));
                // Well into its run, and not yet slowing to strike.
                const float left = std::hypot(at[0] - home[0], at[2] - home[2]);
                if (seen && float(i) * fdt > 0.8f && left > 6.0f) {
                    const float v = std::hypot(at[0] - was[0], at[2] - was[2]) / fdt;
                    least = (std::min)(least, v);
                    most = (std::max)(most, v);
                    ++seen;
                } else if (!seen) seen = 1;
                for (int k = 0; k < 3; ++k) was[k] = at[k];
                ran[r] = std::hypot(at[0] - first[0], at[2] - first[1]);
            }
            std::snprintf(buf, sizeof buf, "at %.0f frames a second a satyr runs %.2f m in 2 s, drawn at %.2f to %.2f m/s over %d frames, never more than %.0f cm behind its step",
                          rates[r], ran[r], least, most, seen - 1, 100.0f * late);
            check(seen > 5 && most - least < 0.25f * most && std::fabs(ran[r] - ran[0]) < 0.35f && late < 0.1f, buf);
        }
        g_steps.reset();
        stand(there);
        {
            // Pulled off: it is on 2, and 1 strikes it.
            fresh();
            const uint32_t id = put(there, 4.0f, true);
            for (int i = 0; i < 90; ++i) step();
            const int before = g_minds.mind(id) ? g_minds.mind(id)->who : 0;
            for (int i = 0; i < 120 && g_combat.winding_up(id); ++i) step();
            if (Mob* m = C.find_live(id)) g_minds.hurt(*m, 1.0f, g_feet, 0, g_me.id);
            float nearest = 1e9f;
            for (int i = 0; i < 300; ++i) {
                step();
                if (const Mob* m = C.find_live(id)) nearest = (std::min)(nearest, std::hypot(m->pos[0] - home[0], m->pos[2] - home[2]));
            }
            const int after = g_minds.mind(id) ? g_minds.mind(id)->who : 0;
            std::snprintf(buf, sizeof buf, "on player %d until 1 strikes it, then on %d: it crosses the 16 m to within %.1f m of them", before, after, nearest);
            check(before == 2 && after == 1 && nearest < 3.0f, buf);
        }
    }

    // ---- C. apart -------------------------------------------------------------------
    std::fprintf(f, "\nC. two kilometres apart, a day of the world\n");
    {
        const engine::SeedGround& wg = g_world.ground();
        const engine::mobs::SpawnRule& R = g_creature_table.spawns[0];
        float far_at[3] = {0, 0, 0};
        bool ok = false;
        for (int k = 0; k < 4000 && !ok; ++k) {
            const float a = float(k) * 2.399963f, d = 1500.0f + 0.35f * float(k);
            const float x = home[0] + d * std::sin(a), z = home[2] + d * std::cos(a);
            if (wg.height(x, z) < 6.0f || biome_weight_at(x, z, R.biome) < 0.9f || creature_slope(x, z) > 0.2f) continue;
            int good = 0;
            for (int b = 0; b < 8; ++b) {
                const float px = x + 80.0f * std::sin(float(b) * 0.785398f), pz = z + 80.0f * std::cos(float(b) * 0.785398f);
                good += wg.height(px, pz) > 2.0f && biome_weight_at(px, pz, R.biome) > R.min_weight;
            }
            if (good < 7) continue;
            far_at[0] = x; far_at[1] = wg.height(x, z); far_at[2] = z;
            ok = true;
        }
        check(ok, "a far place in the satyrs' own biome");
        auto day = [&](int minutes) {
            for (int i = 0; i < minutes; ++i) {
                g_clock.advance(60.0);
                engine::mobs::Creatures::Points at;
                at.push_back({{home[0], home[1], home[2]}});
                at.push_back({{two.feet[0], two.feet[1], two.feet[2]}});
                C.update(g_clock.seconds(), at, creature_env(g_camera, aspect));
            }
        };
        auto round = [&](const float p[3], float r) {
            int n = 0;
            for (const Mob& m : C.live()) n += std::hypot(m.pos[0] - p[0], m.pos[2] - p[2]) < r;
            return n;
        };
        if (ok) {
            fresh();
            for (int k = 0; k < 3; ++k) two.feet[k] = far_at[k];
            // Player 1 looks straight at that far place all day.
            g_camera.x = home[0]; g_camera.y = home[1] + 1.6f; g_camera.z = home[2];
            g_camera.yaw = std::atan2(far_at[0] - home[0], far_at[2] - home[2]);
            g_camera.pitch = 0.0f;
            // The navmesh comes to both.
            for (int i = 0; i < 6000; ++i) {
                MSG msg = {};
                while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
                nav_frame();
                if (i > 5 && g_nav.settled()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            check(g_nav.has_tile(home[0], home[2]) && g_nav.has_tile(far_at[0], far_at[2]), "there is navmesh under both");
            day(24 * 60);
            const int n1 = round(home, 230.0f), n2 = round(far_at, 230.0f), all = int(C.live().size());
            const int s1 = C.live_round(satyr, home[0], home[2]), s2 = C.live_round(satyr, far_at[0], far_at[2]);
            std::snprintf(buf, sizeof buf, "%.0f m apart: %d creatures live, %d round player 1 and %d round player 2; satyrs %d and %d of at most %d each",
                          std::hypot(far_at[0] - home[0], far_at[2] - home[2]), all, n1, n2, s1, s2, R.max_active);
            check(n1 > 0 && n2 > 0 && n1 + n2 == all && s1 <= R.max_active && s2 <= R.max_active, buf);
            check(s1 + s2 > R.max_active, "... more satyrs than one player's country may hold: the cap is each one's own");
            // They live, out there: a body on the mesh, no fall through ground nobody has.
            for (int i = 0; i < 240; ++i) step();
            int walkers = 0, off = 0;
            for (const Mob& m : C.live()) {
                if (std::hypot(m.pos[0] - far_at[0], m.pos[2] - far_at[2]) > 230.0f) continue;
                if (const auto* b = g_loco.body(m.id)) walkers += b->close;
                off += m.pos[1] < wg.height(m.pos[0], m.pos[2]) - 3.0f;
            }
            std::snprintf(buf, sizeof buf, "four seconds on, those by player 2 go along the mesh: %d physics bodies, %d under the ground", walkers, off);
            check(walkers == 0 && off == 0, buf);
            // Gone home: the far country freezes, the near one does not notice.
            const int near_before = round(home, 230.0f);
            for (int k = 0; k < 3; ++k) two.feet[k] = home[k];
            step();
            std::snprintf(buf, sizeof buf, "player 2 comes back: %d live out there, %zu frozen, %d still round player 1 (%d)", round(far_at, 230.0f),
                          C.frozen_count(), round(home, 230.0f), near_before);
            check(round(far_at, 230.0f) == 0 && C.frozen_count() > 0 && round(home, 230.0f) == near_before, buf);
            // Together they share one country.
            fresh();
            two.feet[0] += 6.0f;
            day(24 * 60);
            std::snprintf(buf, sizeof buf, "side by side for a day: %d satyrs live, %d at most", C.live_of_kind(satyr), R.max_active);
            check(C.live_of_kind(satyr) > 0 && C.live_of_kind(satyr) <= R.max_active, buf);
        }
    }

    // ---- a tree, whatever the frames -------------------------------------------------
    // What falls is stepped sixty times a second (docs/adr-036): the same tree comes
    // down the same way, is drawn coming down evenly, and is shoved as hard by somebody
    // walking into it, at any frame rate. The FALL is compared to the centimetre; where a
    // thing stops once it has hit the ground is not, since Jolt's contacts do not come out
    // the same twice at one rate either.
    std::fprintf(f, "\nC2. one tree felled at three frame rates\n");
    {
        fresh();
        for (int k = 0; k < 3; ++k) two.feet[k] = home[k] + (k == 1 ? 0.0f : 600.0f);
        const std::vector<worldgen::TreeInstance> now = g_world.tree_field().standing();
        size_t pick = now.size();
        float dir[3] = {0, 0, 0}, best = 1e30f, tall = 0.0f;
        for (size_t i = 0; i < now.size(); ++i) {
            float b[3], h = 0.0f, r = 0.0f, ux = 0.0f, uz = 0.0f;
            int n = 0;
            const float d2 = (now[i].x - home[0]) * (now[i].x - home[0]) + (now[i].z - home[2]) * (now[i].z - home[2]);
            if (d2 > 60.0f * 60.0f || d2 < 100.0f || d2 >= best || !g_felling.tree_info(now[i].id, b, h, r, n) || h < 10.0f || r < 0.15f) continue;
            // Down onto level ground, so where it stops is not a hill's to say.
            if (!tree_lean(now[i], ux, uz) || !fall_clear(now, i, ux, uz, h, 3.0f)) continue;
            bool level = true;
            for (float u = 0.2f; u <= 1.01f; u += 0.2f)
                level = level && std::fabs(g_world.ground().height(now[i].x + ux * u * h, now[i].z + uz * u * h) - b[1]) < 1.2f;
            for (const worldgen::RockInstance& k : g_world.rock_field().rocks()) {
                const float ex = k.x - now[i].x, ez = k.z - now[i].z, along = ex * ux + ez * uz;
                level = level && (along < -2.0f || along > h + 2.0f || std::fabs(ez * ux - ex * uz) > 1.0f + 0.7f * k.size);
            }
            if (!level) continue;
            best = d2; pick = i; dir[0] = ux; dir[2] = uz; tall = h;
        }
        check(pick < now.size(), "a tree near the start with a clear, level way to fall");
        const float rates[3] = {60.0f, 144.0f, 37.0f};
        const float marks[4] = {0.5f, 1.0f, 1.5f, 1.9f};
        const char* saved = "build/players_trees.bin";
        float off_at[3] = {0, 0, 0}, rest_at[3][3] = {{0}}, knock[3] = {0, 0, 0}, seen[3][4][3] = {{{0}}};
        int marked[3] = {0, 0, 0};
        for (int r = 0; r < 3 && pick < now.size(); ++r) {
            const worldgen::TreeInstance t = now[pick];
            g_felling.clear();
            g_body_steps.reset();
            const float fdt = 1.0f / rates[r];
            auto frame = [&](float vx, float vz) {
                step_window_physics(fdt, tsim, vx, vz, false, 0.0f);
                tsim += fdt;
                felling_frame(g_feet[0], g_feet[2]);
                drops_frame(fdt);
            };
            g_physics.place_character(hold[0], hold[1] + 0.05f, hold[2]);
            for (int i = 0; i < 10; ++i) frame(0.0f, 0.0f);
            g_body_steps.reset();         // cut on a step, so all three count from one moment
            g_felling.fell_toward(t.id, dir, false);
            // Where the top of it is drawn, frame by frame.
            std::vector<engine::TreeGpuInstance> list;
            auto top = [&](float p[3]) {
                g_felling.draw_list(list);
                for (const engine::TreeGpuInstance& g : list) {
                    if (g.id != t.id || (g.mode & 0xFu) != engine::kTreeLog) continue;
                    const float y[3] = {0.0f, tall, 0.0f};
                    engine::build::piece_point(g.pos, g.rot, y, p);
                    return true;
                }
                return false;
            };
            float was[3], at[3], v_was = 0.0f, uneven = 0.0f, secs = 0.0f;
            int drawn = 0;
            bool had = top(was), touched = false;
            for (; secs < 12.0f; secs += fdt) {
                frame(0.0f, 0.0f);
                if (off_at[r] == 0.0f && g_felling.debris() > 0) off_at[r] = secs + fdt;
                touched = touched || off_at[r] > 0.0f || !g_physics.touches().empty();
                if (!top(at)) { had = false; continue; }
                // Where it is drawn at each mark, between the frames either side of it.
                const int m = marked[r];
                if (m < 4 && secs + fdt >= marks[m] && had && !touched) {
                    const float u = (marks[m] - secs) / fdt;
                    for (int k = 0; k < 3; ++k) seen[r][m][k] = was[k] + (at[k] - was[k]) * u;
                    ++marked[r];
                }
                const float v = std::sqrt((at[0] - was[0]) * (at[0] - was[0]) + (at[1] - was[1]) * (at[1] - was[1]) + (at[2] - was[2]) * (at[2] - was[2])) / fdt;
                // Well on its way and still in the air: it only gets faster, and evenly (in a
                // straight line from one step to the next, so never judged over less than one).
                if (had && v > 3.0f && v_was > 3.0f && at[1] > t.y + 0.6f * tall) {
                    uneven = (std::max)(uneven, std::fabs(v - v_was) / (std::max)(fdt, float(engine::server::kStep)));
                    ++drawn;
                }
                v_was = had ? v : 0.0f;
                had = true;
                for (int k = 0; k < 3; ++k) was[k] = at[k];
            }
            float rot[4];
            bool active = true;
            const bool lies = g_felling.log_pose(t.id, rest_at[r], rot, active) && !active;
            float lin = 0.0f, ang = 0.0f;
            // Somebody jogs into the middle of one log, the first go's, lying as it was
            // saved: six times over, from a little further off each time, since how hard
            // one of them is turns on where a stride happens to end.
            std::string ferr;
            bool mis = false;
            if (r == 0) g_felling.save(saved, g_world.ground().field_id(), ferr);
            for (int go = 0; go < 6; ++go) {
                g_felling.clear();
                g_felling.load(saved, g_world.ground().field_id(), ferr, mis);
                g_body_steps.reset();
                std::vector<engine::TreeFelling::Shape> sh;
                g_felling.shapes(sh);
                for (const engine::TreeFelling::Shape& l : sh) {
                    if (!l.capsule || l.tree != t.id) continue;
                    const float mx = 0.5f * (l.a[0] + l.b[0]), mz = 0.5f * (l.a[2] + l.b[2]), ll = std::hypot(l.b[0] - l.a[0], l.b[2] - l.a[2]);
                    const float sx = -(l.b[2] - l.a[2]) / ll, sz = (l.b[0] - l.a[0]) / ll, off = 2.0f + 0.023f * float(go);
                    const float px = mx + off * sx, pz = mz + off * sz;
                    g_physics.place_character(px, g_world.ground_below(px, pz, l.a[1] + 3.0f) + 0.05f, pz);
                    for (float s = 0.0f; s < 0.3f; s += fdt) frame(0.0f, 0.0f);
                    bool met = false;
                    float lin = 0.0f, ang = 0.0f, most = 0.0f;
                    for (float s = 0.0f, after = 0.0f; s < 1.5f && after < 0.15f; s += fdt) {
                        frame(met ? 0.0f : -sx * 5.0f, met ? 0.0f : -sz * 5.0f);
                        met = met || !g_physics.bumps().empty();
                        if (met) after += fdt;
                        if (met && g_felling.piece_motion(t.id, lin, ang)) most = (std::max)(most, lin);
                    }
                    knock[r] += most / 6.0f;
                    break;
                }
            }
            std::snprintf(buf, sizeof buf, "at %.0f frames a second a %.0f m tree is down in %.2f s, its top never drawn gaining more than %.0f m/s a second over %d frames in the air; it lies still%s",
                          rates[r], tall, off_at[r], uneven, drawn, lies ? "" : " (NOT)");
            check(off_at[r] > 0.5f && lies && drawn > 4 && uneven < 45.0f, buf);
        }
        if (pick < now.size()) {
            float spread = 0.0f, apart = marked[0] + marked[1] + marked[2] == 12 ? 0.0f : 99.0f;
            for (int r = 0; r < 3; ++r) {
                spread = (std::max)(spread, std::hypot(rest_at[r][0] - rest_at[0][0], rest_at[r][2] - rest_at[0][2]));
                for (int m = 0; m < 4; ++m)
                    apart = (std::max)(apart, std::hypot(std::hypot(seen[r][m][0] - seen[0][m][0], seen[r][m][1] - seen[0][m][1]), seen[r][m][2] - seen[0][m][2]));
            }
            std::snprintf(buf, sizeof buf, "half a second in, one, one and a half and nearly two, its top is drawn in the same place, within %.1f cm", 100.0f * apart);
            check(apart < 0.03f, buf);
            std::snprintf(buf, sizeof buf, "... and the logs lie within %.2f m of each other", spread);
            check(spread < 1.5f, buf);
            // (At 37 a stride is 14 cm and two goes in six go over the log without a knock, as
            // they did before what falls had steps of its own: gaps.md.)
            std::snprintf(buf, sizeof buf, "jogged into, the log is knocked to %.2f m/s at 60 and %.2f at 144 (%.2f at 37)", knock[0], knock[1], knock[2]);
            check(knock[0] > 0.5f && std::fabs(knock[1] / knock[0] - 1.0f) < 0.15f && knock[2] > 0.3f, buf);
        }
        std::remove(saved);
        g_felling.clear();
        for (int k = 0; k < 3; ++k) hold[k] = home[k];
    }

    // C3. What bleeds, burns and is rained on goes by the step too: to the bit, and to
    // the step it dies of it.
    std::fprintf(f, "\nC3. bleeding, burning and rain at three frame rates\n");
    {
        fresh();
        const float rates[3] = {60.0f, 144.0f, 37.0f}, rain0 = g_world.rain_override();
        const auto sapped = g_sim.effects.sapped;
        const bool walk0 = g_walk;
        g_world.set_rain(0.0f);
        g_walk = two.on_foot = false;          // nobody for it to mind
        g_camera.x = home[0]; g_camera.y = home[1] + 1.6f; g_camera.z = home[2];
        const float at[3] = {home[0] + 6.0f, g_world.ground_below(home[0] + 6.0f, home[2], home[1] + 3.0f), home[2]};
        for (int c = 0; c < engine::kConditions; ++c) {
            float left[3][3] = {{0}};
            int hurts[3] = {0, 0, 0};
            uint64_t loot[3] = {0, 0, 0};
            for (int r = 0; r < 3; ++r) {
                for (int go = 0; go < 2; ++go) {       // one that lives through it, and one that does not
                    C.clear();
                    g_combat.clear();
                    corpses_clear();
                    g_world.drops().clear();
                    g_steps.reset();
                    const uint32_t id = C.spawn_at(g_creature_table.find("amalthea"), at, 0.0f, g_clock.seconds());
                    C.find_live(id)->health = go ? 6.0f : 1000.0f;
                    float builds[engine::kConditions] = {0, 0};
                    builds[c] = 1000.0f;
                    afflict_creature(*C.find_live(id), builds, 1.0f, false);
                    const uint64_t l0 = g_creature_drops;
                    if (go) g_sim.effects.sapped = [&](const Mob& m) { ++hurts[r]; sapped(m); };
                    for (int s = 0; s < 3; ++s) {
                        for (int i = 0; i < int(rates[r]); ++i) creatures_frame(1.0f / rates[r], false, aspect);
                        // Whether it runs is its own business, and doubles its bleeding.
                        if (const Mob* m = C.find_live(id)) left[r][s] = go ? left[r][s] : m->health;
                    }
                    g_sim.effects.sapped = sapped;
                    for (int s = 0; go && s < 5 && C.find_live(id); ++s)
                        for (int i = 0; i < int(rates[r]); ++i) creatures_frame(1.0f / rates[r], false, aspect);
                    if (go) { corpses_clear(); loot[r] = C.find_live(id) ? 0 : g_creature_drops - l0; }
                }
            }
            bool same = hurts[0] > 30 && loot[0] > 0;
            for (int r = 1; r < 3; ++r) {
                same = same && hurts[r] == hurts[0] && loot[r] == loot[0];
                for (int s = 0; s < 3; ++s) same = same && left[r][s] == left[0][s] && left[r][s] < 1000.0f && left[r][s] > 900.0f;
            }
            std::snprintf(buf, sizeof buf, "of 1000 health one that %ss has %.4f, %.4f and %.4f left after three seconds at 60, 144 and 37; "
                          "one with 6 is dead after %d, %d and %d steps of it and leaves %d, %d and %d things",
                          engine::condition_name(c), left[0][2], left[1][2], left[2][2], hurts[0], hurts[1], hurts[2], int(loot[0]), int(loot[1]), int(loot[2]));
            check(same, buf);
        }
        C.clear();
        g_world.drops().clear();
        // A fire in the open in the rain.
        float soak[3] = {0, 0, 0}, secs[3] = {0, 0, 0};
        const float rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        g_world.set_rain(1.0f);
        for (int r = 0; r < 3 && g_build_ok; ++r) {
            g_fire_steps.reset();
            const uint32_t id = g_structures.place(g_pieces.find("campfire"), at, rot, g_world.game_time(), true);
            for (int i = 0; i < int(rates[r]); ++i) fires_frame(1.0f / rates[r]);
            soak[r] = g_structures.find(id)->soak;
            for (secs[r] = 1.0f; secs[r] < 60.0f && !g_structures.find(id)->out; secs[r] += 1.0f / rates[r]) fires_frame(1.0f / rates[r]);
            g_structures.remove(id);
        }
        build_world_changed();
        std::snprintf(buf, sizeof buf, "a fire in the rain is %.4f, %.4f and %.4f of the way out after a second, and out in %.2f, %.2f and %.2f s",
                      soak[0], soak[1], soak[2], secs[0], secs[1], secs[2]);
        check(soak[0] > 0.0f && soak[1] == soak[0] && soak[2] == soak[0] && std::fabs(secs[1] - secs[0]) < 0.04f && std::fabs(secs[2] - secs[0]) < 0.04f, buf);
        g_world.set_rain(rain0);
        g_walk = walk0;
        two.on_foot = true;
        g_felling.clear();
        g_world.drops().clear();
        g_body_steps.reset();
    }

    // ---- D. the rest of the world ---------------------------------------------------
    std::fprintf(f, "\nD. loot, trees, stations, dying and the story\n");
    {
        engine::Drops& D = g_world.drops();
        const int wood = g_items.find("wood"), spear = g_items.find("spear");
        const uint32_t fid = g_world.ground().field_id();
        const int trains = g_deaths;
        auto bag = [&](engine::player::Player& p, int item) { return p.surv.inventory().count_of(item); };
        auto put_two = [&](float dx, float dz) {
            two.feet[0] = home[0] + dx;
            two.feet[2] = home[2] + dz;
            two.feet[1] = g_world.ground_below(two.feet[0], two.feet[2], home[1] + 6.0f);
        };
        auto lay = [&](float dx, float dz, int n) {
            const float p[3] = {home[0] + dx, g_world.ground_below(home[0] + dx, home[2] + dz, home[1] + 6.0f) + 0.1f, home[2] + dz};
            D.add("wood", n, p, g_clock.seconds());
        };
        auto run = [&](float s) {
            for (float t = 0.0f; t < s; t += dt) { step(); drops_frame(dt); thrown_frame(dt); }
        };
        // D1. Loot goes to whoever is by it; between two, to the nearer that has room.
        fresh();
        D.clear();
        put_two(12.0f, 0.0f);
        lay(12.3f, 0.0f, 3);
        run(1.5f);
        std::snprintf(buf, sizeof buf, "D1 wood at player 2's feet goes in their bag (%d), not player 1's (%d)", bag(two, wood), bag(g_me, wood));
        check(bag(two, wood) == 3 && bag(g_me, wood) == 0 && !two.said.empty(), buf);
        fresh();
        D.clear();
        put_two(1.7f, 0.0f);
        lay(0.65f, 0.0f, 4);
        run(1.5f);
        std::snprintf(buf, sizeof buf, "D1 in reach of both, nearer player 1: %d to 1, %d to 2", bag(g_me, wood), bag(two, wood));
        check(bag(g_me, wood) == 4 && bag(two, wood) == 0, buf);
        fresh();
        D.clear();
        g_surv.give(wood, 100000);
        const int full = bag(g_me, wood);
        lay(0.65f, 0.0f, 4);
        run(1.5f);
        std::snprintf(buf, sizeof buf, "D1 ... and with 1's bag full, to player 2 (%d)", bag(two, wood));
        check(bag(two, wood) == 4 && bag(g_me, wood) == full, buf);
        // D2. A thrown spear is its thrower's to take back.
        fresh();
        D.clear();
        put_two(12.0f, 0.0f);
        {
            const float hand[3] = {two.feet[0] + 0.5f, two.feet[1] + 1.8f, two.feet[2]}, v[3] = {0.0f, -12.0f, 0.0f};
            const uint32_t id = D.throw_point("spear", hand, hand, v, g_clock.seconds());
            D.set_thrower(id, 1);
            run(1.5f);
            const bool stays = id && D.drops().size() == 1 && bag(two, spear) == 0;
            check(stays, "D2 player 1's spear, stuck in the ground at 2's feet, stays there for 1");
            D.set_thrower(id, 2);
            run(1.0f);
            check(bag(two, spear) == 1 && D.drops().empty() && two.surv.hand() != engine::player::ToolUse::None && bare_handed(),
                  "D2 ... and 2's own comes back into 2's hand");
        }
        // D3. A tree comes down on player 2 and not on player 1.
        {
            fresh();
            D.clear();
            const std::vector<worldgen::TreeInstance> now = g_world.tree_field().standing();
            const worldgen::TreeInstance* vic = nullptr;
            float dir[3] = {0, 0, 0}, best = 1e30f;
            for (size_t i = 0; i < now.size(); ++i) {
                float b[3], h = 0.0f, r = 0.0f, ux = 0.0f, uz = 0.0f;
                int n = 0;
                const float d2 = (now[i].x - home[0]) * (now[i].x - home[0]) + (now[i].z - home[2]) * (now[i].z - home[2]);
                if (d2 > 90.0f * 90.0f || d2 < 100.0f || d2 >= best || !g_felling.tree_info(now[i].id, b, h, r, n) || h < 10.0f || r < 0.15f) continue;
                if (!tree_lean(now[i], ux, uz)) continue;
                const float sx = now[i].x + ux * 0.62f * h, sz = now[i].z + uz * 0.62f * h;
                if (std::fabs(g_world.ground().height(sx, sz) - b[1]) > 2.0f || std::hypot(sx - home[0], sz - home[2]) < 14.0f ||
                    !fall_clear(now, i, ux, uz, h, 3.0f)) continue;
                best = d2;
                vic = &now[i];
                dir[0] = ux;
                dir[2] = uz;
                two.feet[0] = sx;
                two.feet[1] = g_world.ground().height(sx, sz);
                two.feet[2] = sz;
            }
            check(vic != nullptr, "D3 a tree near the start with a clear way to fall");
            if (vic) {
                g_felling.clear_player_hits();
                const float under[3] = {two.feet[0], two.feet[1], two.feet[2]}, h1 = g_surv.health();
                two.said.clear();
                bool died = false;
                float low = two.surv.health();
                g_felling.fell_toward(vic->id, dir, false);
                for (int i = 0; i < 360 && !died; ++i) {
                    step();
                    publish_character();
                    felling_frame(g_feet[0], g_feet[2]);
                    felling_hits_frame(dt);
                    low = (std::min)(low, two.surv.health());
                    died = two.surv.dead();
                }
                std::snprintf(buf, sizeof buf, "D3 felled onto player 2: they go 25.0 -> %.1f (\"%s\"), player 1 %.1f -> %.1f", low,
                              two.said.empty() ? "" : two.said[0].c_str(), h1, g_surv.health());
                check(low < 25.0f && !two.said.empty() && g_surv.health() == h1, buf);
                (void)under;
            }
        }
        // D4. Dying is their own.
        {
            fresh();
            D.clear();
            put_two(12.0f, 0.0f);
            two.surv.give(wood, 7);
            g_surv.give(wood, 5);
            two.said.clear();
            const float fell[3] = {two.feet[0], two.feet[1], two.feet[2]};
            const size_t m1 = g_surv.marks(fid).size(), m2 = two.surv.marks(fid).size();
            two.surv.damage(1000.0f);
            others_frame(dt);
            const engine::Drops::Drop* grave = nullptr;
            for (const engine::Drops::Drop& d : D.drops())
                if (d.shape == engine::Drops::Shape::Grave) grave = &d;
            const bool holds = grave && grave->owner == "Two" && D.grave_contents(grave->id).size() == 1 &&
                               D.grave_contents(grave->id)[0].count == 7 && std::hypot(grave->pos[0] - fell[0], grave->pos[2] - fell[2]) < 1.0f;
            const bool woke = !two.surv.dead() && two.surv.health() > 0.0f && bag(two, wood) == 0 &&
                              std::hypot(two.feet[0] - g_spawn.x, two.feet[2] - g_spawn.z) < 0.5f && !two.said.empty();
            check(holds, "D4 player 2 dies: their 7 wood is in \"Two\"'s grave, where they fell");
            check(woke, "D4 ... and they wake at the start with an empty bag");
            check(bag(g_me, wood) == 5 && g_deaths == trains && g_surv.marks(fid).size() == m1 && two.surv.marks(fid).size() == m2 + 1,
                  "D4 player 1 keeps their 5, has not died, and the grave is marked on 2's map alone");
        }
        // D5. A station in reach of one of them.
        {
            fresh();
            D.clear();
            put_two(40.0f, 0.0f);
            const float at[3] = {two.feet[0] + 2.0f, g_world.ground_below(two.feet[0] + 2.0f, two.feet[2], two.feet[1] + 4.0f), two.feet[2]}, q[4] = {0, 0, 0, 1};
            const uint32_t bench = g_structures.place(g_pieces.find("workbench"), at, q, 0.0);
            build_frame(dt);
            check(bench && two.surv.station_level("workbench") > 0 && g_surv.station_level("workbench") == 0,
                  "D5 a workbench by player 2, 40 m off: in 2's reach and not in 1's");
            two.surv.set_at_station("furnace");       // it asks no roof, so only the walk decides
            two.station_name = "Bench";
            two.station_piece = bench;
            two.feet[0] += 8.0f;
            station_frame();
            check(two.surv.at_station().empty() && two.station_piece == 0, "D5 player 2 walks off from it, and leaves it");
            g_structures.remove(bench);
            build_world_changed();
        }
        // D6. What the story asks and does.
        {
            fresh();
            D.clear();
            put_two(30.0f, 0.0f);
            const engine::progress::Verbs v = progression_verbs();
            float at[3] = {0, 0, 0};
            std::string why;
            check(v.players_within(home, 5.0f) == std::vector<int>(1, 1) && v.players_within(two.feet, 5.0f) == std::vector<int>(1, 2) &&
                      v.players_within(home, 60.0f).size() == 2 && v.player_pos(2, at) && at[0] == two.feet[0] && !v.player_pos(3, at),
                  "D6 who is near: 1 by 1, 2 by 2, both within 60 m, and no player 3");
            v.give(2, "wood", 6, why);
            v.mark(2, two.feet, "A place", "mark", 0, false);
            engine::progress::WorldState::Value yes;
            yes.type = engine::progress::WorldState::Value::Bool;
            yes.b = true;
            v.player_state(2)->set("players_test", yes);
            v.say(2, "for you");
            check(bag(two, wood) == 6 && bag(g_me, wood) == 0 && v.held(2, "wood") && !v.held(1, "wood") && v.carries(2, "wood") == 6 &&
                      v.take(2, "wood", 2) == 2 && bag(two, wood) == 4 && two.surv.player_state(fid).get("players_test") &&
                      !g_surv.player_state(fid).get("players_test") && two.said.back() == "for you" && v.give(3, "wood", 1, why) < 0,
                  "D6 what is given, taken, kept, marked and said is that player's alone");
            // A conversation each.
            const bool open = v.dialogue_start(2, "hermit_rebuke", 0, two.feet, why) && two.talk.open && !g_talk.open;
            talk_next(two);
            const int line = two.talk.line;
            two.feet[0] += 60.0f;
            talk_frame();
            check(open && line == 1 && !two.talk.open, "D6 player 2 talks, hears the next line and walks off from it; player 1 is in none " + why);
            // The Satyr Lord dies between them: a Gift each.
            put_two(20.0f, 0.0f);
            const engine::progress::SiteInfo* shrine = nullptr;
            for (const engine::progress::SiteInfo& si : g_site_info)
                if (si.kind_name == "satyr_shrine") shrine = &si;
            if (shrine) {
                engine::progress::WorldState::Value n;
                n.num = double(shrine->id);
                g_world_state.set("summoned.4242", n);
                g_progress.creature_killed("satyr_lord", home, 4242u, 1);
            }
            check(shrine && g_surv.held("naiads_breath") && two.surv.held("naiads_breath") && two.surv.held("satyr_horns"),
                  "D6 the Satyr Lord dies with both near: the Gift and the horns to each");
            g_guide.clear();
        }
        // D8. FRIENDLY FIRE (decision 9): whatever player 1 does straight at player 2 goes by
        // them, and the same done to a satyr standing there hurts it.
        {
            const char* const ways[] = {"stone_axe", "club", "hunting_knife", nullptr, "spear", "torch", "arrow"};
            const char* const said[] = {"an axe", "a club", "a knife", "a fist", "a spear thrown", "a burning torch thrown", "an arrow"};
            for (int w = 0; w < 7; ++w) {
                float off[2] = {0.0f, 0.0f};
                bool same = true;
                for (int who = 0; who < 2; ++who) {
                    fresh();
                    g_afflicted.clear();
                    two.afflicted = Afflicted();
                    D.clear();
                    const float d = w < 4 ? 1.3f : 4.0f, at[3] = {home[0], g_world.ground_below(home[0], home[2] + d, home[1] + 6.0f), home[2] + d};
                    uint32_t foe = 0;
                    if (who == 0) put_two(0.0f, d);
                    else { put_two(-12.0f, 0.0f); foe = C.spawn_at(satyr, at, 0.0f, g_clock.seconds()); }
                    step();
                    g_camera.x = home[0];
                    g_camera.y = home[1] + 1.6f;
                    g_camera.z = home[2];
                    g_camera.yaw = 0.0f;
                    g_camera.pitch = std::atan2(at[1] + 1.0f - g_camera.y, d);
                    const float health = who ? C.find_live(foe)->health : two.surv.health(), worn = two.poise.worn;
                    if (w < 4) {
                        if (ways[w]) { g_surv.give(g_items.find(ways[w]), 1); equip_from_bag(g_items.find(ways[w]), g_me); }
                        g_swing.clear();
                        start_swing(hand_tool());
                        for (int i = 0; i < 120 && !g_swing.update(dt); ++i) {}
                        land_swing(tsim);
                        g_swing.clear();
                        for (int i = 0; i < 20; ++i) step();
                    } else {
                        const float hand[3] = {home[0], home[1] + 1.4f, home[2] + 0.5f};
                        const float v[3] = {0.0f, w == 5 ? 2.0f : 0.5f, w == 5 ? 9.0f : 16.0f}, spin[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1};
                        (void)spin;
                        (void)q;
                        if (w == 5) {              // as the hand lets go of it, hard
                            g_surv.give(g_items.find("torch"), 1);
                            equip_from_bag(g_items.find("torch"), g_me);
                            throw_release(false, 1.0f, true);
                        } else D.set_thrower(D.throw_point(ways[w], hand, hand, v, g_clock.seconds()), 1);
                        run(0.7f);
                    }
                    if (who) {
                        const Mob* m = C.find_live(foe);
                        off[1] = health - (m ? m->health : 0.0f);
                    } else {
                        off[0] = health - two.surv.health();
                        same = two.poise.worn == worn && !two.poise.staggered() && !two.afflicted.a.any() && two.afflicted.a.meter[0] <= 0.0f && two.afflicted.a.meter[1] <= 0.0f;
                    }
                }
                std::snprintf(buf, sizeof buf, "D8 %s of player 1's does player 2 %.1f, with nothing off their poise and neither blood nor fire; a satyr there, %.1f", said[w], off[0], off[1]);
                check(off[0] == 0.0f && same && off[1] > 0.0f, buf);
            }
            if (g_surv.equipped() >= 0) g_surv.use_slot(g_surv.equipped());
            C.clear();
            D.clear();
        }
        // D7. Gone, with something on its way to them.
        {
            fresh();
            D.clear();
            put_two(12.0f, 0.0f);
            lay(12.4f, 0.0f, 3);
            step();
            drops_frame(dt);
            const bool on_way = D.pulling() == 1;
            leave_world(two);
            for (int i = 0; i < 120; ++i) { step(); drops_frame(dt); }
            check(on_way && D.pulling() == 0 && D.drops().size() == 1 && bag(two, wood) == 0 && g_players.size() == 1,
                  "D7 player 2 goes with wood on its way to them: it falls, and is left lying");
        }
        D.clear();
    }

    C.clear();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
