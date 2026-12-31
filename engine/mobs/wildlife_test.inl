// --wildlife-test (docs/adr-017-wildlife.md, phase 2): creatures that see
// and strike each other, on the shipping world at the spawn. The amalthea
// flees the player, a herd runs together on one sheep's alarm, the
// goat charges the player, fights a satyr (which fights back) and kills
// it, a sheep runs from a goat that leaves it alone, and a creature
// killed by a creature leaves its loot. build/wildlife_test.txt; exit code
// = failures.
int run_wildlife_test(const engine::TestRun&) {
    std::remove("build/wildlife_test.txt");
    FILE* f = std::fopen("build/wildlife_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    char buf[600];
    using engine::mobs::Mob;
    auto done = [&]() {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    };

    // ---- W1. the relations, on the shipping table ----------------------------
    std::fprintf(f, "W1. who fears and hunts whom (game/data/creatures.json)\n");
    check(g_creatures_ok && g_minds_ok && g_nav_ok && g_surv_ok, "the creatures, their scripts, the navmesh and the items");
    if (!g_creatures_ok || !g_minds_ok || !g_nav_ok || !g_surv_ok) return done();
    const engine::mobs::CreatureTable& T = g_creature_table;
    const int sheep = T.find("amalthea"), mouf = T.find("goat"), satyr = T.find("satyr"), lord = T.find("satyr_lord");
    check(sheep >= 0 && mouf >= 0 && satyr >= 0 && lord >= 0, "the amalthea, the goat, the satyr and the satyr lord");
    if (sheep < 0 || mouf < 0 || satyr < 0 || lord < 0) return done();
    std::snprintf(buf, sizeof buf, "W1 homes: amalthea %s, goat %s, satyr %s, satyr lord %s",
                  T.kinds[size_t(sheep)].home_name.c_str(), T.kinds[size_t(mouf)].home_name.c_str(),
                  T.kinds[size_t(satyr)].home_name.c_str(),
                  T.kinds[size_t(lord)].home < 0 ? "(none)" : T.kinds[size_t(lord)].home_name.c_str());
    check(T.kinds[size_t(sheep)].home >= 0 && T.kinds[size_t(sheep)].home == T.kinds[size_t(mouf)].home &&
              T.kinds[size_t(lord)].home < 0, buf);
    check(T.fears(sheep, mouf) && T.fears(sheep, satyr) && !T.fears(sheep, sheep) && T.kinds[size_t(sheep)].fears.player,
          "W1 the amalthea fears the player, the goat and the satyr, and not its own");
    check(!T.hunts(mouf, satyr) && !T.hunts(mouf, sheep) && !T.hunts(mouf, mouf) && T.kinds[size_t(mouf)].hunts.player &&
              !T.hunts(mouf, lord),
          "W1 the goat hunts the player; not a satyr, the sheep, its own, or a boss with no home");
    {
        engine::mobs::CreatureTable T2 = T;
        int other = -1;
        for (size_t b = 0; b < g_world.ground().table().size(); ++b)
            if (int(b) != T2.kinds[size_t(mouf)].home) { other = int(b); break; }
        T2.kinds[size_t(lord)].home = other;
        std::snprintf(buf, sizeof buf, "W1 `foreign`: give the satyr lord another home (biome %d) and the goat hunts it", other);
        check(other >= 0 && T2.hunts(mouf, lord), buf);
    }

    // ---- the world: settled at the spawn ---------------------------------------
    const engine::SeedGround& wg = g_world.ground();
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    g_combat.clear();
    float tsim = 0.0f;
    // THE WEATHER IS PINNED unless the command line set it (--build-test's
    // reason): W13 compares two stills of one scene, and on automatic weather
    // the drift between them was the weather's own clock -- a longer W4 put
    // its splat check against a floor half again as high and it went red.
    if (g_world.weather().automatic()) {
        g_world.set_sea_state(0.0f);
        g_renderer.set_rain_on(false);
    }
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
    const float player[3] = {g_feet[0], g_feet[1], g_feet[2]};
    // A place `d` metres off at bearing `a` on the mesh, with a clear line
    // from the player's eye to it (so sight tests mean something).
    auto spot = [&](float d, float a, float out[3]) {
        for (int k = 0; k < 24; ++k) {
            const float b = a + float(k) * 0.2617994f * ((k & 1) ? 1.0f : -1.0f) * float((k + 1) / 2);
            const float x = player[0] + std::sin(b) * d, z = player[2] + std::cos(b) * d;
            const float q[3] = {x, wg.height(x, z), z}, ext[3] = {1.5f, 4.0f, 1.5f};
            float o[3];
            if (!g_nav.nearest(q, ext, engine::nav::kFlagWalk, o)) continue;
            const float eye[3] = {player[0], player[1] + 1.6f, player[2]}, at[3] = {o[0], o[1] + 0.6f, o[2]};
            if (!minds_clear(eye, at)) continue;
            std::memcpy(out, o, sizeof(float) * 3);
            return true;
        }
        return false;
    };
    // The window's creature loop. `present`: the player is on foot and
    // jogging (loud, lit); otherwise they are not there to perceive.
    bool present = true;
    float speed = 5.0f;
    bool crouch = false;
    std::unordered_map<uint32_t, bool> butts_seen;   // quadrupeds whose body played a butt
    auto run = [&](float seconds, const std::function<bool()>& until) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        g_walk = present;
        for (; t < seconds; t += dt) {
            MSG msg = {};
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            felling_frame(g_feet[0], g_feet[2]);
            engine::player::StealthInput si;
            si.body = present;
            si.grounded = true;
            si.speed = speed;
            si.crouching = crouch;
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
            publish_creatures(dt, g_feet);   // the bodies' animators, as the window runs them
            for (const auto& qa : g_mob_quad)
                if (qa.second.action_time() >= 0.0f) butts_seen[qa.first] = true;
            if (until && until()) break;
        }
        return t;
    };
    auto flat_dist = [](const float a[3], const float b[3]) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
    };
    auto facing = [](const float from[3], const float to[3]) { return std::atan2(to[0] - from[0], to[2] - from[2]); };
    const double noon = 12.0 * 3600.0;

    // ---- W2. a sheep flees the player -------------------------------------------
    std::fprintf(f, "\nW2. an amalthea 12 m from a jogging player\n");
    {
        C.clear();
        g_combat.clear();
        present = true;
        speed = 5.0f;
        float at[3];
        const bool ok = spot(12.0f, 0.0f, at);
        check(ok, "a clear spot 12 m out");
        if (ok) {
            const uint32_t id = C.spawn_at(sheep, at, facing(at, player), noon);
            int fled_state = 0;
            const float took = run(10.0f, [&] {
                const Mob* m = C.find_live(id);
                if (m && m->state == 1) fled_state = 1;
                return false;
            });
            (void)took;
            const Mob* m = C.find_live(id);
            const float d = m ? flat_dist(m->pos, player) : -1.0f;
            std::snprintf(buf, sizeof buf, "W2 it fled (state FLEE seen: %s) and is now %.1f m off (from 12)",
                          fled_state ? "yes" : "no", d);
            check(m && fled_state && d > 25.0f, buf);
        }
    }

    // ---- W3. a herd runs together on one sheep's alarm --------------------------
    std::fprintf(f, "\nW3. a herd of three 26 m off, the player still and silent; one is struck\n");
    {
        C.clear();
        g_combat.clear();
        present = true;
        speed = 0.0f;           // standing: silent
        float at[3];
        const bool ok = spot(26.0f, 1.2f, at);
        check(ok, "a clear spot 26 m out");
        if (ok) {
            uint32_t ids[3] = {0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                float p[3] = {at[0] + float(k - 1) * 1.6f, at[1], at[2] + float(k & 1) * 1.2f};
                const float q[3] = {p[0], p[1], p[2]}, ext[3] = {1.0f, 3.0f, 1.0f};
                g_nav.nearest(q, ext, engine::nav::kFlagWalk, p);
                // Facing AWAY from the player, so none of them sees them.
                ids[k] = C.spawn_at(sheep, p, facing(player, p), noon);
            }
            run(2.0f, nullptr);
            int calm = 0;
            for (uint32_t id : ids)
                if (const Mob* m = C.find_live(id)) calm += m->state == 0 ? 1 : 0;
            std::snprintf(buf, sizeof buf, "W3 before: %d of 3 grazing (unseen, unheard)", calm);
            check(calm == 3, buf);
            if (Mob* m = C.find_live(ids[0])) g_minds.hurt(*m, 1.0f, player, 0);
            int fleeing = 0;
            run(1.0f, [&] {
                fleeing = 0;
                for (uint32_t id : ids)
                    if (const Mob* m = C.find_live(id)) fleeing += m->state == 1 ? 1 : 0;
                return fleeing == 3;
            });
            std::snprintf(buf, sizeof buf, "W3 one struck, %d of 3 running within a second (the alarm)", fleeing);
            check(fleeing == 3, buf);
            run(8.0f, nullptr);
            float mean = 0.0f;
            int n = 0;
            for (uint32_t id : ids)
                if (const Mob* m = C.find_live(id)) { mean += flat_dist(m->pos, player); ++n; }
            mean = n ? mean / float(n) : 0.0f;
            std::snprintf(buf, sizeof buf, "W3 eight seconds on, the herd is %.1f m off on average (from 26)", mean);
            check(n == 3 && mean > 36.0f, buf);
        }
    }

    // ---- W4. a goat lets the player be until they come within 5 m --------------
    std::fprintf(f, "\nW4. a goat 15 m from a walking player, then one 4 m off\n");
    {
        C.clear();
        g_combat.clear();
        new_game(12.0f);
        present = true;
        speed = 1.4f;   // a walk: 50 dB, seen in daylight from well past 15 m
        float at[3];
        const bool ok = spot(15.0f, 2.4f, at);
        check(ok, "a clear spot 15 m out");
        if (ok) {
            // W4a. It sees them at 15 m and grazes on.
            const uint32_t far_id = C.spawn_at(mouf, at, facing(at, player), noon);
            const unsigned long long b0 = g_combat.blows_landed();
            run(8.0f, nullptr);
            const Mob* m = C.find_live(far_id);
            const engine::mobs::Minds::Mind* md = g_minds.mind(far_id);
            std::snprintf(buf, sizeof buf, "W4a a goat 15 m off for 8 s, a walking player in plain view (it noticed them: "
                          "%s): state %d (0 grazing, 4 searching, 5 home), %.1f m off, blows %llu",
                          (C.find_live(far_id) ? g_minds.unaware_s(*C.find_live(far_id)) : 1e9) < 1.0 ? "yes" : "no", m ? m->state : -1,
                          m ? flat_dist(m->pos, player) : -1.0f, (unsigned long long)(g_combat.blows_landed() - b0));
            check(m && md && (C.find_live(far_id) ? g_minds.unaware_s(*C.find_live(far_id)) : 1e9) < 1.0 && (m->state == 0 || m->state >= 4) &&
                      flat_dist(m->pos, player) > 8.0f && g_combat.blows_landed() == b0, buf);
            C.clear();
            g_combat.clear();
        }
        float near_at[3];
        const bool ok2 = spot(4.0f, 2.4f, near_at);
        check(ok2, "a clear spot 4 m out");
        if (ok2) {
            // W4b. Within 5 m it charges and butts.
            const uint32_t id = C.spawn_at(mouf, near_at, facing(near_at, player), noon);
            const unsigned long long b0 = g_combat.blows_landed();
            const float h0 = g_surv.health();
            const float took = run(15.0f, [&] { return g_combat.blows_landed() > b0; });
            const Mob* m = C.find_live(id);
            std::snprintf(buf, sizeof buf, "W4b a goat 4 m off charged and butted the player after %.1f s: health %.1f -> %.1f "
                          "(its blow %.0f)", took, h0, g_surv.health(), T.kinds[size_t(mouf)].attack.damage);
            check(m && g_combat.blows_landed() > b0 &&
                      std::fabs((h0 - g_surv.health()) - T.kinds[size_t(mouf)].attack.damage) < 0.5f, buf);
            check(butts_seen.count(id) != 0, "W4b its body played the butt (the windup is SEEN, decision 5)");
        }
        new_game(12.0f);
    }

    // ---- W5. a goat and a satyr, the player away ----------------------------
    std::fprintf(f, "\nW5. a goat and a satyr 8 m apart, the player not there\n");
    {
        C.clear();
        g_combat.clear();
        present = false;
        float a[3], b[3];
        const bool ok = spot(20.0f, 3.6f, a) && spot(20.0f, 3.6f + 0.4f, b);
        check(ok, "two spots 20 m out");
        if (ok) {
            const uint32_t mf = C.spawn_at(mouf, a, facing(a, b), noon);
            const uint32_t mm = C.spawn_at(satyr, b, facing(b, a), noon);
            const uint64_t kills0 = g_creature_kills_by_creatures;
            // They leave each other alone, until one is struck.
            run(8.0f, nullptr);
            {
                Mob* x = C.find_live(mm);
                Mob* y = C.find_live(mf);
                std::snprintf(buf, sizeof buf, "W5 eight seconds in sight of each other: the goat's state %d (0 grazing), health %.0f and %.0f",
                              y ? y->state : -1, y ? y->health : -1.0f, x ? x->health : -1.0f);
                check(x && y && y->state == 0 && x->health == T.kinds[size_t(satyr)].health && y->health == T.kinds[size_t(mouf)].health, buf);
                if (x && y) {
                    g_minds.hurt(*y, 1.0f, x->pos, mm);
                    g_minds.hurt(*x, 1.0f, y->pos, mf);
                }
            }
            float satyr_low = T.kinds[size_t(satyr)].health, mouf_low = T.kinds[size_t(mouf)].health;
            const float took = run(40.0f, [&] {
                if (const Mob* x = C.find_live(mm)) satyr_low = (std::min)(satyr_low, x->health);
                if (const Mob* x = C.find_live(mf)) mouf_low = (std::min)(mouf_low, x->health);
                return !C.find_live(mm) || !C.find_live(mf);
            });
            std::snprintf(buf, sizeof buf, "W5 struck, they fought for %.1f s: the satyr down to %.0f, the goat to %.0f",
                          took, satyr_low, mouf_low);
            check(satyr_low < T.kinds[size_t(satyr)].health && mouf_low < T.kinds[size_t(mouf)].health, buf);
            std::snprintf(buf, sizeof buf, "W5 one killed the other (%s left), through creature_died (%llu kills by creatures)",
                          C.find_live(mm) ? "the satyr" : (C.find_live(mf) ? "the goat" : "neither"),
                          (unsigned long long)(g_creature_kills_by_creatures - kills0));
            check(g_creature_kills_by_creatures - kills0 == 1 && (!C.find_live(mm) != !C.find_live(mf)), buf);
        }
    }

    // ---- W6. a sheep runs from a goat that leaves it alone -------------------
    std::fprintf(f, "\nW6. an amalthea 10 m in front of a goat, the player not there\n");
    {
        C.clear();
        g_combat.clear();
        present = false;
        float a[3], b[3];
        // A pair that can SEE each other: spot() asks only the player's line
        // to each, and on v51's seed 0 something stood between the first
        // pair -- the sheep, rightly, never saw the goat.
        bool ok = false;
        for (int t = 0; t < 12 && !ok; ++t) {
            const float a0 = 4.8f + 0.5236f * float(t);
            if (!spot(25.0f, a0, a) || !spot(25.0f, a0 + 0.4f, b)) continue;
            const float ea[3] = {a[0], a[1] + 0.7f, a[2]}, eb[3] = {b[0], b[1] + 0.7f, b[2]};
            ok = flat_dist(a, b) > 6.0f && minds_clear(ea, eb) && minds_clear(eb, ea);
        }
        check(ok, "two spots 25 m out that see each other");
        if (ok) {
            const uint32_t mf = C.spawn_at(mouf, a, facing(a, b), noon);
            const uint32_t sh = C.spawn_at(sheep, b, facing(b, a), noon);
            const float d0 = flat_dist(a, b);
            run(10.0f, nullptr);
            const Mob* x = C.find_live(sh);
            const Mob* y = C.find_live(mf);
            const float d1 = x && y ? flat_dist(x->pos, y->pos) : -1.0f;
            std::snprintf(buf, sizeof buf, "W6 the sheep ran: %.1f m -> %.1f m apart, its health %.0f of %.0f, the "
                          "goat's state %d (0 grazing)", d0, d1, x ? x->health : -1.0f,
                          T.kinds[size_t(sheep)].health, y ? y->state : -1);
            check(x && y && d1 > d0 + 12.0f && x->health == T.kinds[size_t(sheep)].health && y->state == 0, buf);
            std::fprintf(f, "  the goat at (%.1f, %.1f, %.1f), the sheep at (%.1f, %.1f, %.1f) in state %d\n", a[0], a[1],
                         a[2], b[0], b[1], b[2], x ? x->state : -1);
        }
    }

    // ---- W7. a creature's kill leaves the victim's loot --------------------------
    std::fprintf(f, "\nW7. a goat's blow finishes a wounded amalthea\n");
    {
        C.clear();
        g_combat.clear();
        present = false;
        float a[3];
        const bool ok = spot(30.0f, 0.6f, a);
        check(ok, "a spot 30 m out");
        if (ok) {
            float b[3] = {a[0] + 1.0f, a[1], a[2]};
            const uint32_t mf = C.spawn_at(mouf, a, facing(a, b), noon);
            const uint32_t sh = C.spawn_at(sheep, b, 0.0f, noon);
            if (Mob* s2 = C.find_live(sh)) s2->health = 1.0f;
            const uint64_t d0 = g_creature_drops;
            bool began = false;
            if (const Mob* m = C.find_live(mf)) began = g_combat.begin(*m, sh);
            engine::mobs::Combat::Target nobody;
            corpses_clear();
            publish_creatures(1.0f / 60.0f, a);   // the bodies exist before the blow
            for (int k = 0; k < 90 && C.find_live(sh); ++k) {
                g_combat.update(1.0f / 60.0f, C.live(), nobody, nullptr);
                apply_creature_blows();
                publish_creatures(1.0f / 60.0f, a);
            }
            for (int k = 0; k < 60; ++k) publish_creatures(1.0f / 60.0f, a);
            std::snprintf(buf, sizeof buf, "W7 it left its body, a ragdoll (%zu corpse, %d parts)",
                          g_corpses.size(), g_corpses.empty() ? 0 : g_physics.ragdoll_parts(g_corpses[0].rag));
            check(g_corpses.size() == 1 && (g_corpses[0].rag != 0 || g_corpses[0].anim.dead()), buf);
            corpses_clear();
            std::snprintf(buf, sizeof buf, "W7 the swing began (%s), the sheep is dead (%s) and left %llu items",
                          began ? "yes" : "no", C.find_live(sh) ? "no" : "yes",
                          (unsigned long long)(g_creature_drops - d0));
            check(began && !C.find_live(sh) && g_creature_drops - d0 >= 2, buf);
        }
    }

    // ---- W8. the four-legged bodies (decision 5) --------------------------------
    std::fprintf(f, "\nW8. the bodies, built and animated from the rows\n");
    for (int kind : {sheep, mouf}) {
        const engine::mobs::CreatureKind& K = T.kinds[size_t(kind)];
        const int mi = size_t(kind) < g_kind_model.size() ? g_kind_model[size_t(kind)] : -1;
        const engine::CharacterModel* M = size_t(kind) < g_kind_quad.size() ? g_kind_quad[size_t(kind)].get() : nullptr;
        std::snprintf(buf, sizeof buf, "W8 %s: model %d, %zu joints, %zu triangles, %.2f m tall (withers %.2f)",
                      K.id.c_str(), mi, M ? M->joints.size() : size_t(0), M ? M->indices.size() / 3 : size_t(0),
                      M ? M->height : 0.0f, K.body.height);
        check(K.quadruped() && mi > 0 && M && M->joints.size() == 25 && M->indices.size() / 3 > 1000 &&
                  M->height > K.body.height && M->height < K.body.height * 1.8f, buf);
        if (!M) continue;
        // Every vertex weighted to real joints, its weights summing to one.
        bool weights = true;
        for (const engine::CharacterVertex& v : M->vertices)
            weights = weights && v.joints[0] < M->joints.size() && v.joints[1] < M->joints.size() &&
                      int(v.weights[0]) + int(v.weights[1]) == 255;
        check(weights, "W8 every vertex is skinned to its own joints, weights summing to 1");

        engine::QuadAnimator A;
        A.bind(M, g_kind_rig[size_t(kind)]);
        engine::LocomotionInput in;
        in.dt = 1.0f / 60.0f;
        // Gaits by speed, once settled.
        const float speeds[3] = {1.0f, 2.6f, 7.0f};
        int gaits[3] = {-1, -1, -1};
        for (int g = 0; g < 3; ++g) {
            in.speed = speeds[g];
            for (int k = 0; k < 120; ++k) A.update(in, 0);
            gaits[g] = A.gait();
        }
        std::snprintf(buf, sizeof buf, "W8 %s's gait at 1.0 / 2.6 / 7.0 m/s: %d / %d / %d (walk 0, trot 1, gallop 2)",
                      K.id.c_str(), gaits[0], gaits[1], gaits[2]);
        check(gaits[0] == 0 && gaits[1] == 1 && gaits[2] == 2, buf);
        // NO SKATING: a hoof on the ground slides back in the model's frame
        // at the speed the body goes forward, so it stands still in the world.
        for (int g = 0; g < 2; ++g) {
            in.speed = speeds[g];
            for (int k = 0; k < 120; ++k) A.update(in, 0);
            double slide = 0.0;
            int planted = 0;
            float prev[4][3];
            for (int l = 0; l < 4; ++l) A.hoof_pos(l, prev[l]);
            for (int k = 0; k < 120; ++k) {
                A.update(in, 0);
                for (int l = 0; l < 4; ++l) {
                    float p[3];
                    A.hoof_pos(l, p);
                    // Low and moving back: on the ground.
                    if (p[1] < 0.09f && prev[l][1] < 0.09f && p[2] < prev[l][2]) {
                        slide += (prev[l][2] - p[2]) / in.dt;
                        ++planted;
                    }
                    std::memcpy(prev[l], p, sizeof p);
                }
            }
            const double v = planted ? slide / planted : 0.0;
            std::snprintf(buf, sizeof buf, "W8 %s %s: a planted hoof slides back at %.2f m/s against the body's %.2f",
                          K.id.c_str(), g == 0 ? "walking" : "trotting", v, in.speed);
            check(planted > 20 && std::fabs(v - in.speed) < in.speed * 0.1, buf);
        }
        // The head: down to graze, up when alert.
        in.speed = 0.0f;
        for (int k = 0; k < 300; ++k) A.update(in, engine::QuadAnimator::kGraze);
        float grazing = A.neck_pitch();
        for (int k = 0; k < 600 && grazing < 0.8f; ++k) {   // it may be in its look-up spell
            A.update(in, engine::QuadAnimator::kGraze);
            grazing = (std::max)(grazing, A.neck_pitch());
        }
        for (int k = 0; k < 180; ++k) A.update(in, engine::QuadAnimator::kAlert);
        const float alert = A.neck_pitch();
        std::snprintf(buf, sizeof buf, "W8 %s's neck grazing %.2f rad down, alert %.2f", K.id.c_str(), grazing, alert);
        check(grazing > 0.8f && alert < 0.0f, buf);
        // A butt runs and ends; a death stays down.
        A.trigger_action(0.6f);
        bool ran = false;
        for (int k = 0; k < 120; ++k) {
            A.update(in, 0);
            ran = ran || A.action_time() > 0.5f;
        }
        check(ran && A.action_time() < 0.0f, "W8 a butt plays through its windup and ends");
        A.die();
        for (int k = 0; k < 120; ++k) A.update(in, 0);
        check(A.dead(), "W8 dead, it stays down");
    }

    // ---- W9. the cooking station (decision 6) --------------------------------
    std::fprintf(f, "\nW9. a spit over a campfire\n");
    {
        const int fire_t = g_build_ok ? g_pieces.find("campfire") : -1;
        const int spit_t = g_build_ok ? g_pieces.find("cooking_station") : -1;
        check(fire_t >= 0 && spit_t >= 0 && g_pieces[spit_t].cooks(), "pieces.json has the campfire and the cooking station");
        float at[3];
        if (fire_t >= 0 && spit_t >= 0 && spot(5.0f, 5.5f, at)) {
            const engine::build::PieceDef& SD = g_pieces[spit_t];
            const engine::build::PieceDef::CookRule& R = SD.cook[0];
            const float q0[4] = {0, 0, 0, 1};
            const uint32_t fire = g_structures.place(fire_t, at, q0, g_world.game_time(), true);
            g_structures.tick_fuel(g_world.game_time());
            // Snapping: pointed at the fire, the spit stands where it stands.
            engine::build::Aim aim;
            aim.type = spit_t;
            aim.eye[0] = at[0] + 2.0f; aim.eye[1] = at[1] + 1.6f; aim.eye[2] = at[2];
            const float tgt[3] = {at[0], at[1] + 0.3f, at[2]};
            float dl = 0.0f;
            for (int k = 0; k < 3; ++k) { aim.dir[k] = tgt[k] - aim.eye[k]; dl += aim.dir[k] * aim.dir[k]; }
            dl = std::sqrt(dl);
            for (int k = 0; k < 3; ++k) aim.dir[k] /= dl;
            std::memcpy(aim.hand, aim.eye, sizeof aim.hand);
            aim.reach = 5.0f;
            aim.has_ground = true;
            aim.ground[0] = at[0] + 0.5f; aim.ground[1] = at[1]; aim.ground[2] = at[2] + 0.3f;
            const engine::build::Ghost gh = g_placement.solve(aim);
            const float off = std::sqrt((gh.pos[0] - at[0]) * (gh.pos[0] - at[0]) + (gh.pos[2] - at[2]) * (gh.pos[2] - at[2]));
            std::snprintf(buf, sizeof buf, "W9 pointed at the fire, the spit's ghost stands over it: %.3f m off", off);
            check(off < 0.01f && std::fabs(gh.pos[1] - at[1]) < 0.01f, buf);
            const uint32_t spit = g_structures.place(spit_t, at, q0, g_world.game_time(), true);
            const engine::build::Placed* sp = g_structures.find(spit);
            check(sp && g_structures.cook_fire(*sp), "W9 a lit fire is under it");
            // Raw, cooked, burnt.
            const int k0 = g_structures.cook_put(spit, R.raw);
            g_structures.tick_cooking(R.cook_s * 0.5f);
            const int st_half = g_structures.cook_stage(*g_structures.find(spit), k0);
            g_structures.tick_cooking(R.cook_s * 0.6f);
            const int st_done = g_structures.cook_stage(*g_structures.find(spit), k0);
            const std::string took = g_structures.cook_take(spit);
            std::snprintf(buf, sizeof buf, "W9 %s: half way stage %d (cooking), then %d (done), taken as %s",
                          R.raw.c_str(), st_half, st_done, took.c_str());
            check(k0 == 0 && st_half == 0 && st_done == 1 && took == R.cooked, buf);
            g_structures.cook_put(spit, R.raw);
            g_structures.tick_cooking(R.cook_s + R.burn_s + 1.0f);
            const std::string burnt = g_structures.cook_take(spit);
            std::snprintf(buf, sizeof buf, "W9 left %.0f s on, it is %s", R.cook_s + R.burn_s + 1.0f, burnt.c_str());
            check(burnt == R.burnt, buf);
            // Four slots, no fifth.
            int put = 0;
            for (int k = 0; k < 6; ++k) put += g_structures.cook_put(spit, R.raw) >= 0 ? 1 : 0;
            std::snprintf(buf, sizeof buf, "W9 it holds %d at once (its slots %d)", put, SD.cook_slots);
            check(put == SD.cook_slots, buf);
            const std::vector<std::string> spilled = g_structures.cook_spill(spit);
            check(spilled.size() == size_t(SD.cook_slots), "W9 ... and they all come off as they are");
            // A dead fire cooks nothing.
            {
                engine::build::Placed* fp = nullptr;
                for (const engine::build::Placed& q : g_structures.pieces())
                    if (q.id == fire) fp = const_cast<engine::build::Placed*>(&q);
                const double keep = fp ? fp->burns_until : 0.0;
                if (fp) fp->burns_until = 0.0;
                g_structures.tick_fuel(g_world.game_time() + 1.0);
                g_structures.cook_put(spit, R.raw);
                g_structures.tick_cooking(R.cook_s * 2.0f);
                const engine::build::Placed* s2 = g_structures.find(spit);
                std::snprintf(buf, sizeof buf, "W9 over a fire gone out, %.0f s cooks nothing: %.1f s cooked, stage %d",
                              R.cook_s * 2.0f, s2 ? s2->cook_t[0] : -1.0f, s2 ? g_structures.cook_stage(*s2, 0) : -2);
                check(s2 && !g_structures.cook_fire(*s2) && s2->cook_t[0] == 0.0f && g_structures.cook_stage(*s2, 0) == 0, buf);
                if (fp) fp->burns_until = keep;
                g_structures.tick_fuel(g_world.game_time());
            }
            // Saved with it.
            g_structures.tick_cooking(10.0f);
            {
                std::string err;
                bool mism = false;
                const uint64_t fid = g_world.ground().field_id();
                const bool saved = g_structures.save("build/wildlife_structures.bin", fid, err);
                const bool loaded = saved && g_structures.load("build/wildlife_structures.bin", fid, err, mism);
                const engine::build::Placed* back = nullptr;
                for (const engine::build::Placed& q : g_structures.pieces())
                    if (g_pieces[int(q.type)].cooks()) back = &q;
                std::snprintf(buf, sizeof buf, "W9 through a save: %s on its first slot, %.1f s cooked (10)",
                              back && back->cook_rule[0] >= 0 ? SD.cook[size_t(back->cook_rule[0])].raw.c_str() : "nothing",
                              back ? back->cook_t[0] : -1.0f);
                check(loaded && back && back->cook_rule[0] == 0 && std::fabs(back->cook_t[0] - 10.0f) < 0.01f, buf);
            }
            // The window's own E: the bag gives a raw joint and gets a roast.
            uint32_t spit2 = 0, fire2 = 0;
            for (const engine::build::Placed& q : g_structures.pieces()) {
                if (g_pieces[int(q.type)].cooks()) spit2 = q.id;
                if (g_pieces[int(q.type)].fuelled()) fire2 = q.id;
            }
            g_structures.cook_spill(spit2);
            new_game(12.0f);
            const int raw_i = g_items.find(R.raw), done_i = g_items.find(R.cooked);
            g_surv.give(raw_i, 1);
            cook_use(spit2, SD);
            const int raw_after = g_surv.inventory().count_of(raw_i);
            const std::string pr1 = cook_prompt(spit2, SD);
            g_structures.tick_cooking(R.cook_s + 1.0f);
            const std::string pr2 = cook_prompt(spit2, SD);
            cook_use(spit2, SD);
            std::snprintf(buf, sizeof buf, "W9 through E: raw %d left in the bag, cooked %d in it; prompts \"%s\" then \"%s\"",
                          raw_after, g_surv.inventory().count_of(done_i), pr1.c_str(), pr2.c_str());
            check(raw_after == 0 && g_surv.inventory().count_of(done_i) == 1 &&
                      pr2.find("[E] Take") != std::string::npos, buf);
            check(g_items[done_i].kind == engine::player::ItemKind::Food, "W9 what comes off is food");
            // Destroyed with meat on it, the meat goes on the ground.
            g_structures.cook_put(spit2, R.raw);
            const engine::build::Placed* s3 = g_structures.find(spit2);
            int before = 0, after = 0;
            for (const engine::Drops::Drop& d : g_world.drops().drops())
                if (d.item == R.raw && !d.going) before += d.count;
            const bool down = s3 && build_take_blow(spit2, s3->health + 1.0f);
            for (const engine::Drops::Drop& d : g_world.drops().drops())
                if (d.item == R.raw && !d.going) after += d.count;
            std::snprintf(buf, sizeof buf, "W9 the spit destroyed with a joint on it: down %s, %d raw on the ground (from %d)",
                          down ? "yes" : "no", after, before);
            check(down && after == before + 1, buf);
            if (fire2) g_structures.remove(fire2);
            build_world_changed();
        }
    }

    // ---- W10. the spawn rules (decision 7) -----------------------------------
    std::fprintf(f, "\nW10. 24 game hours of spawning round the spawn\n");
    {
        C.clear();
        g_combat.clear();
        g_camera.x = player[0]; g_camera.y = player[1] + 1.6f; g_camera.z = player[2];
        const float aspect = g_res_w / g_res_h;
        const engine::mobs::SpawnEnv env = creature_env(g_camera, aspect);
        struct Seen { uint32_t id; int kind; float pos[3]; double born; float slope; bool trees; float dist; };
        std::vector<Seen> seen;
        std::unordered_map<uint32_t, bool> known;
        int most[2] = {0, 0};
        double now = 6.0 * 3600.0;
        for (int step = 0; step < 24 * 60; ++step) {
            now += 60.0;
            C.update(now, player, env);
            int live_k[2] = {0, 0};
            for (const Mob& m : C.live()) {
                if (m.kind == sheep) ++live_k[0];
                if (m.kind == mouf) ++live_k[1];
                if ((m.kind != sheep && m.kind != mouf) || known.count(m.id)) continue;
                known[m.id] = true;
                Seen sn;
                sn.id = m.id;
                sn.kind = m.kind;
                std::memcpy(sn.pos, m.pos, sizeof sn.pos);
                sn.born = m.born;
                sn.slope = creature_slope(m.pos[0], m.pos[2]);
                sn.trees = trees_within(m.pos[0], m.pos[2], 6.0f);
                sn.dist = flat_dist(m.pos, player);
                seen.push_back(sn);
            }
            most[0] = (std::max)(most[0], live_k[0]);
            most[1] = (std::max)(most[1], live_k[1]);
        }
        int n_sheep = 0, n_mouf = 0, bad_slope = 0, treed = 0, too_near = 0, odd_hour = 0;
        for (const Seen& sn : seen) {
            const bool sh = sn.kind == sheep;
            n_sheep += sh ? 1 : 0;
            n_mouf += sh ? 0 : 1;
            if (sh ? sn.slope > 0.35f : (sn.slope < 0.15f || sn.slope > 0.6f)) ++bad_slope;
            if (sh && sn.trees) ++treed;
            if (sn.dist < (sh ? 40.0f : 35.0f) - 0.01f) ++too_near;
            const double hr = std::fmod(sn.born / 3600.0, 24.0);
            if (sh && (hr < 5.0 || hr >= 21.0)) ++odd_hour;
        }
        // Herds: everything of a kind born in the same call is one group.
        std::map<std::pair<int, double>, std::vector<const Seen*> > groups;
        for (const Seen& sn : seen) groups[std::make_pair(sn.kind, sn.born)].push_back(&sn);
        int herds = 0, herd_members = 0, max_spread_bad = 0, biggest = 0;
        float widest = 0.0f;
        for (const auto& g : groups) {
            if (g.first.first != sheep) continue;
            ++herds;
            herd_members += int(g.second.size());
            biggest = (std::max)(biggest, int(g.second.size()));
            for (const Seen* a : g.second) {
                const float d = flat_dist(a->pos, g.second[0]->pos);
                widest = (std::max)(widest, d);
                if (d > 8.0f + 0.01f) ++max_spread_bad;
            }
        }
        std::snprintf(buf, sizeof buf, "W10 spawned: %d amalthea in %d herds (biggest %d), %d goat; most alive at once "
                      "%d and %d (caps 10 and 3)", n_sheep, herds, biggest, n_mouf, most[0], most[1]);
        check(n_sheep >= 6 && herds >= 2 && biggest >= 3 && n_mouf >= 1 && most[0] <= 10 && most[1] <= 3, buf);
        std::snprintf(buf, sizeof buf, "W10 a herd keeps together: every member within %.1f m of its first (group_r 8)", widest);
        check(herds > 0 && max_spread_bad == 0, buf);
        std::snprintf(buf, sizeof buf, "W10 on the ground each wants: %d off their slope, %d sheep within 6 m of a trunk, "
                      "%d nearer the player than their rule, %d sheep spawned at night", bad_slope, treed, too_near, odd_hour);
        check(bad_slope == 0 && treed == 0 && too_near == 0 && odd_hour == 0, buf);
        C.clear();

        // ---- W10b. a camp is safe ground: the same 24 hours again with a
        // campfire standing where each creature spawned the first time, and
        // nothing may spawn within clear_of_build_m (20 m) of one. Then a bed:
        // no sleep with an enemy within 20 m of it, a sheep is no enemy.
        std::fprintf(f, "\nW10b. nothing spawns beside an interactable piece; no sleep beside an enemy\n");
        const int fire_t = g_pieces.find("campfire"), bed_t = g_pieces.find("bed");
        check(g_build_ok && fire_t >= 0 && g_pieces[fire_t].interactable && bed_t >= 0 &&
                  g_pieces[bed_t].interactable,
              "W10b a campfire and a bed are interactable (derived from their fuel and bed blocks)");
        const int wall_t = g_pieces.find("wood_wall_2x2");
        check(wall_t < 0 || !g_pieces[wall_t].interactable, "W10b a wall is not");
        if (g_build_ok && fire_t >= 0 && bed_t >= 0) {
            const float camp = C.table()->zones.clear_of_build_m;
            const float q0[4] = {0, 0, 0, 1};
            std::vector<uint32_t> fires;
            for (const Seen& sn : seen) fires.push_back(g_structures.place(fire_t, sn.pos, q0, 0.0));
            build_world_changed();
            const uint64_t refused0 = C.stats().near_build;
            int spawned = 0, by_fire = 0;
            float nearest = 1e9f;
            double now2 = 6.0 * 3600.0;
            std::unordered_map<uint32_t, bool> known2;
            for (int step = 0; step < 24 * 60; ++step) {
                now2 += 60.0;
                C.update(now2, player, env);
                for (const Mob& m : C.live()) {
                    if (known2.count(m.id)) continue;
                    known2[m.id] = true;
                    ++spawned;
                    for (const Seen& sn : seen) {
                        const float d = flat_dist(m.pos, sn.pos);
                        nearest = (std::min)(nearest, d);
                        if (d < camp) { ++by_fire; break; }
                    }
                }
            }
            std::snprintf(buf, sizeof buf,
                          "W10b %d campfires where %d creatures spawned: %d spawned this time, %d within %.0f m of a fire "
                          "(nearest %.1f m), %llu spawn points refused beside one",
                          int(fires.size()), int(seen.size()), spawned, by_fire, double(camp),
                          spawned ? double(nearest) : -1.0,
                          static_cast<unsigned long long>(C.stats().near_build - refused0));
            check(!seen.empty() && by_fire == 0 && C.stats().near_build > refused0, buf);
            C.clear();
            for (uint32_t id : fires) g_structures.remove(id);

            // The bed: claimed, at 23:00.
            // On the real ground there: at the player's height a slope buries it,
            // and the rock is a roof.
            const float bp[3] = {player[0] + 3.0f, g_world.ground_below(player[0] + 3.0f, player[2] + 3.0f, player[1] + 12.0f),
                                 player[2] + 3.0f};
            const uint32_t bed = g_structures.place(bed_t, bp, q0, 0.0);
            build_world_changed();
            const engine::build::Placed* bq = g_structures.find(bed);
            if (bq) g_surv.set_bed(g_world.ground().field_id(), bq->pos);
            g_clock.set(5.0 * 86400.0 + 23.0 * 3600.0);
            const int satyr = C.table()->find("satyr");
            const float at10[3] = {bp[0] + 10.0f, bp[1], bp[2]};
            const float at25[3] = {bp[0] + 25.0f, bp[1], bp[2]};
            // COVER, with a fire burning beside it: the open, walls alone, a
            // roof alone, three walls and a roof.
            std::vector<uint32_t> room;
            {
                const float by[3] = {bp[0], bp[1], bp[2] + 3.0f};
                const uint32_t f0 = g_structures.place(fire_t, by, q0, g_clock.seconds());
                const struct { int sides; bool roof, ok; const char* what; } cases[] = {
                    {0, false, false, "in the open"}, {4, false, false, "four walls, no roof"},
                    {0, true, false, "a roof, no walls"}, {2, true, false, "a roof and two walls"},
                    {3, true, true, "a roof and three walls"}};
                for (const auto& c : cases) {
                    room = test_shelter(bp, c.sides, c.roof);
                    const std::string no = sleep_refusal(bed);
                    check(c.ok ? no.empty() : no.find("The bed needs") == 0,
                          std::string("W10b a warm bed, ") + c.what + ": " + (no.empty() ? "sleep allowed" : "\"" + no + "\""));
                    test_unshelter(room);
                }
                g_structures.remove(f0);
                room = test_shelter(bp, 4, true);
            }
            // HEAT: none, too far, near enough, gone out.
            {
                const float far_at[3] = {bp[0], bp[1], bp[2] + 10.5f}, near_at[3] = {bp[0], bp[1], bp[2] + 9.5f};
                check(sleep_refusal(bed).find("cold") != std::string::npos, "W10b no fire: \"" + sleep_refusal(bed) + "\"");
                const uint32_t f1 = g_structures.place(fire_t, far_at, q0, g_clock.seconds());
                check(!sleep_refusal(bed).empty(), "W10b a campfire 10.5 m off is too far");
                g_structures.remove(f1);
                const uint32_t f2 = g_structures.place(fire_t, near_at, q0, g_clock.seconds());
                check(sleep_refusal(bed).empty(), "W10b one 9.5 m off is near enough");
                g_structures.douse(f2, g_clock.seconds());
                check(!sleep_refusal(bed).empty(), "W10b and gone out it warms nobody");
                g_structures.remove(f2);
            }
            const float warm_at[3] = {bp[0], bp[1], bp[2] + 3.0f};
            const uint32_t warm = g_structures.place(fire_t, warm_at, q0, g_clock.seconds());
            check(bed_is_mine(bed) && sleep_refusal(bed).empty(), "W10b the claimed bed at 23:00, nothing near: sleep allowed");
            C.spawn_at(satyr, at10, 0.0f, g_clock.seconds());
            const std::string why = sleep_refusal(bed);
            const bool refused = !try_sleep(bed) && !sleeping();
            check(refused && why.find("enemy nearby") != std::string::npos,
                  "W10b a satyr 10 m from the bed: \"" + why + "\"");
            C.clear();
            C.spawn_at(satyr, at25, 0.0f, g_clock.seconds());
            check(sleep_refusal(bed).empty(), "W10b a satyr 25 m off: sleep allowed");
            C.clear();
            C.spawn_at(sheep, at10, 0.0f, g_clock.seconds());
            check(sleep_refusal(bed).empty(), "W10b a sheep 10 m off is no enemy: sleep allowed");
            C.clear();
            test_unshelter(room);
            g_structures.remove(warm);
            g_structures.remove(bed);
            build_world_changed();
        }
    }

    // ---- W11. the swing volume (docs/gaps.md "A swing is ONE RAY") ---------
    // The player's own swing through the window's path -- the axe begun,
    // flown to its impact, landed by land_swing with the camera aimed as a
    // player aims it -- at: two sheep side by side with the crosshair
    // BETWEEN them, one sheep aimed at its RUMP, and a sheep behind a wall.
    std::fprintf(f, "\nW11. the swing volume: one swing, several targets, a wall shields\n");
    {
        C.clear();
        g_combat.clear();
        present = false;
        speed = 0.0f;
        const int axe = g_items.find("axe");
        equip_item("axe");
        check(axe >= 0 && g_surv.hand() == engine::player::ToolUse::Axe, "W11 the axe is in hand");
        const engine::player::ToolStats axe_tool = axe >= 0 ? g_items[axe].tool : engine::player::ToolStats();
        std::snprintf(buf, sizeof buf, "W11 the axe's wedge: %.1f m, %.0f deg across, %.0f deg up and down",
                      axe_tool.reach_m, axe_tool.arc_deg, axe_tool.arc_v_deg);
        check(axe_tool.arc_deg > 0.0f && axe_tool.arc_v_deg > 0.0f, buf);
        float base[3];
        const bool ok = spot(2.2f, 2.4f, base);
        check(ok, "W11 a clear spot 2.2 m out");
        const float hx = ok ? (base[0] - player[0]) : 0.0f, hz = ok ? (base[2] - player[2]) : 1.0f;
        const float hl = std::sqrt(hx * hx + hz * hz);
        const float fx = hx / hl, fz = hz / hl;   // the player -> the spot
        const float rx = fz, rz = -fx;            // and across it
        const float head_y = player[1] + kEyeAboveFeet;
        // A sheep on the mesh at (along, across) from the player, its yaw.
        auto put = [&](float along, float across, float yaw) {
            float p[3] = {player[0] + fx * along + rx * across, player[1], player[2] + fz * along + rz * across};
            p[1] = wg.height(p[0], p[2]);
            const float q[3] = {p[0], p[1], p[2]}, ext[3] = {0.3f, 2.0f, 0.3f};
            float o[3];
            if (g_nav.nearest(q, ext, engine::nav::kFlagWalk, o)) p[1] = o[1];
            return C.spawn_at(sheep, p, yaw, noon);
        };
        // Pose them once, as the window's draw does, so the hit shapes are
        // the animators' and not the rest pose.
        auto pose = [&]() { for (int i = 0; i < 4; ++i) publish_creatures(1.0f / 60.0f, player); };
        // The player's swing, aimed at `at`: the camera turned there, the
        // swing begun and flown to its impact, landed through land_swing.
        auto swing_at = [&](const float at[3]) {
            g_walk = true;
            g_cam_dist = 4.5f;                     // third person: the swing comes from the head
            g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
            float d[3] = {at[0] - player[0], at[1] - head_y, at[2] - player[2]};
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float& x : d) x /= dl;
            g_camera.yaw = std::atan2(d[0], d[2]);
            g_camera.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
            g_swing.clear();
            g_swing.begin(axe_tool);
            for (int i = 0; i < 240; ++i)
                if (g_swing.update(1.0f / 60.0f)) { land_swing(tsim); break; }
            g_swing.clear();
        };
        auto health = [&](uint32_t id) { const Mob* m = C.find_live(id); return m ? m->health : -1.0f; };
        const engine::mobs::CreatureKind& SK = T.kinds[size_t(sheep)];
        const float barrel_y = SK.body.height - SK.body.girth * SK.body.depth;   // the barrel's axis

        if (ok) {
            // W11a. TWO SHEEP SIDE BY SIDE, rumps to the player, 0.9 m
            // apart, and the crosshair on the grass BETWEEN them.
            const float yaw = std::atan2(fx, fz);
            const uint32_t a = put(2.0f, -0.45f, yaw), b = put(2.0f, 0.45f, yaw);
            pose();
            const float h0a = health(a), h0b = health(b);
            const float mid[3] = {player[0] + fx * 2.0f, player[1] + barrel_y, player[2] + fz * 2.0f};
            // What the old single ray would have done: the centre ray alone.
            int centre_only = 0;
            {
                std::vector<engine::player::SwingShape> sh;
                for (const uint32_t id : {a, b}) {
                    const Mob* m = C.find_live(id);
                    if (!m) continue;
                    engine::QuadHitCapsule c[3];
                    const int n = engine::mobs::creature_hit_shapes(SK, *m, SK.scale, nullptr, c);
                    for (int i = 0; i < n; ++i) {
                        engine::player::SwingShape x;
                        std::memcpy(x.a, c[i].a, sizeof x.a);
                        std::memcpy(x.b, c[i].b, sizeof x.b);
                        x.r = c[i].r;
                        x.solid = false;
                        x.owner = id;
                        sh.push_back(x);
                    }
                }
                engine::player::SwingVolume v;
                v.origin[0] = player[0]; v.origin[1] = head_y; v.origin[2] = player[2];
                float d[3] = {mid[0] - v.origin[0], mid[1] - v.origin[1], mid[2] - v.origin[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) v.dir[k] = d[k] / dl;
                v.reach = axe_tool.reach_m;
                v.arc_deg = v.arc_v_deg = 0.0f;
                v.head_r = 0.0f;
                centre_only = int(engine::player::sweep(v, sh).size());
            }
            swing_at(mid);
            const SwingStats st = g_swing_stats;
            std::snprintf(buf, sizeof buf, "W11a two sheep side by side, the crosshair between them: health %.0f -> %.0f and "
                          "%.0f -> %.0f (the centre ray alone reaches %d) -- %d rays, %d shapes, %d targets, %.3f ms",
                          h0a, health(a), h0b, health(b), centre_only, st.rays, st.shapes, st.targets, st.ms);
            check(health(a) >= 0.0f && health(b) >= 0.0f && health(a) < h0a - 1.0f && health(b) < h0b - 1.0f &&
                      centre_only == 0, buf);
            C.clear();

            // W11b. ONE SHEEP BROADSIDE, the crosshair on its RUMP, 0.5 m
            // from its middle along the spine: outside the upright 0.3 m
            // capsule it used to be, inside the barrel it is drawn as.
            const float side = std::atan2(rx, rz);   // it faces across the view
            const uint32_t c = put(2.0f, 0.0f, side);
            pose();
            const Mob* cm = C.find_live(c);
            if (cm) {
                const float sf[2] = {std::sin(cm->yaw), std::cos(cm->yaw)};
                const float rump[3] = {cm->pos[0] - sf[0] * 0.5f, cm->pos[1] + barrel_y, cm->pos[2] - sf[1] * 0.5f};
                float d[3] = {rump[0] - player[0], rump[1] - head_y, rump[2] - player[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (float& x : d) x /= dl;
                const float eye[3] = {player[0], head_y, player[2]};
                float r0 = 0.3f, hh = 0.8f;
                engine::mobs::body_capsule(SK.size, r0, hh);
                const float ca[3] = {cm->pos[0], cm->pos[1] + r0, cm->pos[2]};
                const float cb[3] = {cm->pos[0], cm->pos[1] + hh - r0, cm->pos[2]};
                const float old_t = engine::player::ray_capsule(eye, d, ca, cb, r0);
                const float h0 = health(c);
                swing_at(rump);
                std::snprintf(buf, sizeof buf, "W11b one sheep aimed at its rump: health %.0f -> %.0f (the old upright "
                              "capsule %s that ray)", h0, health(c), old_t >= 0.0f && old_t <= axe_tool.reach_m ? "meets" : "misses");
                check(health(c) >= 0.0f && health(c) < h0 - 1.0f && !(old_t >= 0.0f && old_t <= axe_tool.reach_m), buf);
            } else {
                check(false, "W11b the sheep is there");
            }
            C.clear();

            // W11c. A WALL BETWEEN: a sheep 2.2 m off with a 2 x 2 m wall
            // 1.1 m off, square to the view. The swing takes the wall (it is
            // under the crosshair) and not the sheep; with the wall gone the
            // same swing takes the sheep.
            if (g_build_ok) {
                const int t_wall = g_pieces.find("wood_wall_2x2");
                check(t_wall >= 0, "W11c the wall is in the table");
                if (t_wall >= 0) {
                    const uint32_t s = put(2.2f, 0.0f, side);
                    const float wx = player[0] + fx * 1.1f, wz = player[2] + fz * 1.1f;
                    const float wp[3] = {wx, wg.height(wx, wz) - 0.3f, wz};
                    const float yaw = std::atan2(fx, fz);
                    const float wr[4] = {0.0f, std::sin(0.5f * yaw), 0.0f, std::cos(0.5f * yaw)};
                    const uint32_t w = g_structures.place(t_wall, wp, wr, 0.0);
                    // ... and a second course on it. Seated in a dip with the
                    // player on a hump (v49's ground), one 2 m wall topped
                    // out under the head: the swing's upper rays went over it
                    // to the sheep's neck. Two courses cover the whole fan.
                    const float wp2[3] = {wp[0], wp[1] + 2.0f, wp[2]};
                    const uint32_t w2 = g_structures.place(t_wall, wp2, wr, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    pose();
                    const engine::build::Placed* wq = g_structures.find(w);
                    const float wh0 = wq ? wq->health : -1.0f, h0 = health(s);
                    const Mob* sm = C.find_live(s);
                    const float at[3] = {sm ? sm->pos[0] : 0.0f, (sm ? sm->pos[1] : 0.0f) + barrel_y,
                                         sm ? sm->pos[2] : 0.0f};
                    swing_at(at);
                    wq = g_structures.find(w);
                    const float wh1 = wq ? wq->health : -1.0f, h1 = health(s);
                    std::fprintf(f, "      W11c heights over the feet: head %+.2f, the sheep's feet %+.2f and barrel %+.2f, "
                                    "the wall %+.2f to %+.2f; %d targets\n",
                                 head_y - player[1], (sm ? sm->pos[1] : 0.0f) - player[1], at[1] - player[1],
                                 wp[1] - player[1], wp[1] + 4.0f - player[1], g_swing_stats.targets);
                    std::snprintf(buf, sizeof buf, "W11c a wall between: the sheep %.0f -> %.0f, the wall %.0f -> %.0f",
                                  h0, h1, wh0, wh1);
                    check(sm && wq && h1 == h0 && wh1 < wh0, buf);
                    g_structures.remove(w);
                    g_structures.remove(w2);
                    build_world_changed();
                    swing_at(at);
                    std::snprintf(buf, sizeof buf, "W11c ... and with the wall gone the same swing takes it: %.0f -> %.0f",
                                  h1, health(s));
                    check(health(s) >= 0.0f && health(s) < h1 - 1.0f, buf);
                    g_structures.clear();
                    build_world_changed();
                }
                // W11d. UNDER A ROOF: a sheep 2 m off, and a roof over the
                // player whose box -- the whole wedge of air under its plate
                // -- holds their head. A piece shielded the swing as its
                // BOX, so every ray of the fan was blocked at t = 0 and the
                // crosshair's first shape was the roof: the axe chipped the
                // roof and the sheep took nothing. The piece's own hull now
                // decides; `BIOMES_SWING_BOXES=1` is the mutant.
                const int t_roof = g_pieces.find("wood_roof_2x2");
                check(t_roof >= 0, "W11d the roof is in the table");
                if (t_roof >= 0) {
                    const uint32_t s = put(2.0f, 0.0f, side);
                    const engine::build::PieceDef& rd = g_pieces[t_roof];
                    const float yaw = std::atan2(fx, fz);
                    const float rr[4] = {0.0f, std::sin(0.5f * yaw), 0.0f, std::cos(0.5f * yaw)};
                    // The box's middle over the head in plan, its floor 0.3 m
                    // under the head: the head in the air under the plate.
                    float mid_l[3], mid_w[3];
                    for (int k = 0; k < 3; ++k) mid_l[k] = 0.5f * (rd.lo[k] + rd.hi[k]);
                    engine::build::piece_dir(rr, mid_l, mid_w);
                    const float rp[3] = {player[0] - mid_w[0], head_y - 0.3f - rd.lo[1], player[2] - mid_w[2]};
                    const uint32_t r = g_structures.place(t_roof, rp, rr, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    pose();
                    const engine::build::Placed* rq = g_structures.find(r);
                    const float rh0 = rq ? rq->health : -1.0f, h0 = health(s);
                    const Mob* sm = C.find_live(s);
                    const float at[3] = {sm ? sm->pos[0] : 0.0f, (sm ? sm->pos[1] : 0.0f) + barrel_y,
                                         sm ? sm->pos[2] : 0.0f};
                    swing_at(at);
                    rq = g_structures.find(r);
                    const float rh1 = rq ? rq->health : -1.0f, h1 = health(s);
                    std::snprintf(buf, sizeof buf, "W11d under a roof whose box holds the head: the sheep %.0f -> %.0f, "
                                  "the roof %.0f -> %.0f",
                                  h0, h1, rh0, rh1);
                    check(sm && rq && h1 >= 0.0f && h1 < h0 - 1.0f && rh1 == rh0, buf);
                    g_structures.clear();
                    build_world_changed();
                }
            }
            C.clear();
        }
    }

    // ---- W12. the bodies go limp (docs/adr-018 phase 2) --------------------
    // A sheep, a goat and a satyr side by side 9 m out, killed together
    // by a blow from the player's side: each leaves a RAGDOLL of the
    // right parts and a plausible mass, thrown away from the blow, which
    // comes to rest on the ground with no part inside it, lies there, then
    // sinks and is gone -- physics and all.
    std::fprintf(f, "\nW12. the bodies go limp (ADR-018 phase 2)\n");
    {
        C.clear();
        g_combat.clear();
        corpses_clear();
        float a[3];
        // The LEVELLEST way out of sixteen, along the throw: a body thrown
        // uphill rolls back past where it fell, and which way is uphill is the
        // seed's business (v52's start put the old fixed bearing on a slope).
        bool ok = false;
        float best = 1.0e9f;
        for (int k = 0; k < 16; ++k) {
            float c[3];
            if (!spot(9.0f, 0.9f + float(k) * 0.39269908f, c)) continue;
            const float vx = (c[0] - player[0]) / 9.0f, vz = (c[2] - player[2]) / 9.0f;
            const float rise = (wg.height(c[0] + vx * 3.0f, c[2] + vz * 3.0f) -
                                wg.height(c[0] - vx * 3.0f, c[2] - vz * 3.0f)) / 6.0f;
            if (k == 0) std::fprintf(f, "      the ground along the throw rises %.2f on the first bearing\n", rise);
            if (std::fabs(rise) < best) { best = std::fabs(rise); std::memcpy(a, c, sizeof a); ok = true; }
        }
        std::fprintf(f, "      ... and %.2f on the levellest, taken\n", best);
        check(ok, "W12 a spot 9 m out");
        const int kinds[3] = {sheep, mouf, satyr};
        const char* names[3] = {"amalthea", "goat", "satyr"};
        const int want_parts[3] = {15, 15, 13};   // a satyr's cannons over the man's 11
        if (ok) {
            // Across the line of sight, 2.4 m apart.
            const float fx = a[0] - player[0], fz = a[2] - player[2];
            const float fl = std::sqrt(fx * fx + fz * fz);
            const float ux = fx / fl, uz = fz / fl;          // player -> them
            uint32_t ids[3] = {0, 0, 0};
            float at[3][3];
            for (int i = 0; i < 3; ++i) {
                const float side = (float(i) - 1.0f) * 2.4f;
                const float q[3] = {a[0] - uz * side, a[1], a[2] + ux * side}, ext[3] = {1.0f, 4.0f, 1.0f};
                float o[3] = {q[0], wg.height(q[0], q[2]), q[2]};
                g_nav.nearest(q, ext, engine::nav::kFlagWalk, o);
                // On the ground itself, as its physics body would have it this near.
                o[1] = g_world.ground_below(o[0], o[2], o[1] + 2.0f) + 0.02f;
                std::memcpy(at[i], o, sizeof o);
                // Side on to the blow, as most kills land.
                ids[i] = C.spawn_at(kinds[i], o, std::atan2(-uz, ux), noon);
            }
            for (int k = 0; k < 30; ++k) publish_creatures(1.0f / 60.0f, player);   // posed: the bodies exist
            // The physics step's cost, before and during the fall.
            auto step_ms = [&](int frames) {
                double ms = 0.0;
                for (int k = 0; k < frames; ++k) {
                    const auto t0 = std::chrono::steady_clock::now();
                    g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
                    step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                    tsim += 1.0f / 60.0f;
                    ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    drops_frame(1.0f / 60.0f);
                }
                return ms / double(frames);
            };
            const double base_ms = step_ms(60);
            for (int i = 0; i < 3; ++i) {
                const float hit[3] = {at[i][0], at[i][1] + 0.6f, at[i][2]};
                LastBlow lb = {{hit[0], hit[1], hit[2]}, {ux, 0.0f, uz}, wall_s()};
                g_last_blow[ids[i]] = lb;
                creature_died(ids[i]);
            }
            check(g_corpses.size() == 3, "W12 three bodies left");
            float born[3][3] = {};
            for (size_t i = 0; i < g_corpses.size() && i < 3; ++i) {
                const Corpse& c = g_corpses[i];
                const int np = g_physics.ragdoll_parts(c.rag);
                float p0[3] = {0, 0, 0}, r0[4];
                g_physics.ragdoll_pose(c.rag, 0, p0, r0);
                std::memcpy(born[i], p0, sizeof p0);
                const bool human = kinds[i] == satyr;
                std::snprintf(buf, sizeof buf, "W12 %s: a ragdoll of %d parts (want %d), %.0f kg", names[i], np,
                              want_parts[i], c.mass);
                check(c.rag && np == want_parts[i] && c.mass > (human ? 40.0f : 15.0f) &&
                          c.mass < (human ? 160.0f : 220.0f), buf);
            }
            // Fall, with the window's own frame for what a death leaves.
            double fall_ms = 0.0;
            int fall_n = 0;
            auto tick = [&](float dt) {
                MSG msg = {};
                while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
                const auto t0 = std::chrono::steady_clock::now();
                g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
                step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
                if (fall_n < 30) {
                    fall_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    ++fall_n;
                }
                g_physics.character_position(g_feet);
                tsim += dt;
                drops_frame(dt);
                publish_creatures(dt, player);
            };
            auto still = [&](const char* path) {
                // From the player's side and a little across, 4.5 m off
                // and high enough to look down into the grass.
                g_camera.x = a[0] - ux * 4.0f - uz * 2.0f;
                g_camera.z = a[2] - uz * 4.0f + ux * 2.0f;
                g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, a[1] + 8.0f) + 2.6f;
                const float dx = a[0] - g_camera.x, dy = a[1] + 0.2f - g_camera.y, dz = a[2] - g_camera.z;
                g_camera.yaw = std::atan2(dx, dz);
                g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                if (g_trample) stamp_trample();
                publish_creatures(0.0f, player);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                std::string e2;
                g_renderer.capture(v, path, e2);
                std::fprintf(f, "      %s\n", path);
            };
            const float dt = 1.0f / 60.0f;
            float t = 0.0f;
            bool shot = false;
            // Each body is recorded the moment it comes to rest, by kind:
            // one that rests early has sunk and gone before the last does.
            Corpse rested[3];
            bool have[3] = {false, false, false};
            auto record = [&]() {
                for (const Corpse& c : g_corpses)
                    for (int i = 0; i < 3; ++i)
                        if (c.kind == kinds[i] && c.rest_t >= 0.0f && !have[i]) {
                            rested[i] = c;
                            have[i] = true;
                        }
            };
            for (; t < kCorpseMaxFall + 0.5f && !(have[0] && have[1] && have[2]); t += dt) {
                tick(dt);
                record();
                if (!shot && t > 0.25f) { still("build/ragdoll_falling.bmp"); shot = true; }
            }
            still("build/ragdoll_rest.bmp");
            std::fprintf(f, "      cost: a physics step %.3f ms with no body, %.3f ms with three falling "
                            "(their first half second)\n", base_ms, fall_n ? fall_ms / fall_n : 0.0);
            for (int i = 0; i < 3; ++i) check(have[i], std::string("W12 ") + names[i] + " came to rest");
            for (size_t i = 0; i < 3; ++i) {
                if (!have[i]) continue;
                const Corpse& c = rested[i];
                const float worst_in = c.rest_low;
                const float* p0 = c.rest_root;
                if (c.rest_t >= kCorpseMaxFall)
                    std::fprintf(f, "      %s still moving at %.2f m/s (part %d)\n", names[i], c.top_speed, c.top_part);
                std::fprintf(f, "      %s: its fastest part at rest was going %.2f m/s (part %d)\n", names[i], c.top_speed,
                             c.top_part);
                const float g0 = g_world.ground_below(p0[0], p0[2], p0[1] + 2.0f);
                const float g_born = g_world.ground_below(born[i][0], born[i][2], born[i][1] + 2.0f);
                const float away = (p0[0] - born[i][0]) * ux + (p0[2] - born[i][2]) * uz;
                std::snprintf(buf, sizeof buf,
                              "W12 %s at rest after %.2f s (at most %.0f): its root %.2f m over the ground (was %.2f), "
                              "thrown %.2f m away from the blow, no part centre below the ground (lowest %.2f m)",
                              names[i], c.rest_t, kCorpseMaxFall, p0[1] - g0, born[i][1] - g_born, away, worst_in);
                check(c.rest_t >= 0.0f && c.rest_t < kCorpseMaxFall && p0[1] - g0 < born[i][1] - g_born - 0.08f &&
                          away > 0.15f && worst_in > -0.05f, buf);
            }
            // It lies there, then sinks and is gone.
            const float wait = g_creature_table.gore.swell_after_s + g_creature_table.gore.swell_s + 1.0f;
            for (float u = 0.0f; u < wait && !g_corpses.empty(); u += dt) tick(dt);
            std::snprintf(buf, sizeof buf, "W12 then it swells and bursts: %zu bodies, %zu ragdolls left in physics",
                          g_corpses.size(), g_physics.ragdolls());
            check(g_corpses.empty() && g_physics.ragdolls() == 0, buf);
        }
        corpses_clear();
        C.clear();
    }

    // ---- W13. the burst (docs/adr-018 phase 3) -----------------------------
    // A sheep killed beside the player at the Gore slider's default: it
    // comes to rest, swells and bursts into chunks and spray, the blast
    // throws a joint of meat lying beside it and knocks the player, and the
    // chunks come to rest on the ground. Then at 3x it bursts into about
    // three times as much, and at 0 it fades away whole and throws nothing.
    std::fprintf(f, "\nW13. the burst (ADR-018 phase 3)\n");
    {
        C.clear();
        g_combat.clear();
        corpses_clear();
        g_world.drops().clear();
        g_renderer.splats().clear();
        float a[3];
        const bool ok = spot(2.6f, 0.4f, a);
        check(ok, "W13 a spot 2.6 m from the player");
        if (ok) {
            const float dt = 1.0f / 60.0f;
            // The player stands free here: the knock must be able to move them.
            g_walk = true;
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
            double phys_ms = 0.0;
            int phys_n = 0;
            bool timing = false;
            auto tick = [&]() {
                MSG msg = {};
                while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
                const auto t0 = std::chrono::steady_clock::now();
                step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
                if (timing) {
                    phys_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    ++phys_n;
                }
                g_physics.character_position(g_feet);
                tsim += dt;
                drops_frame(dt);
                publish_creatures(dt, player);
            };
            auto still = [&](const char* path, const float at[3]) {
                const float fx = at[0] - player[0], fz = at[2] - player[2];
                const float fl = (std::max)(0.01f, std::sqrt(fx * fx + fz * fz));
                g_camera.x = at[0] - fx / fl * 3.2f + fz / fl * 1.8f;
                g_camera.z = at[2] - fz / fl * 3.2f - fx / fl * 1.8f;
                g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, at[1] + 8.0f) + 2.1f;
                const float dx = at[0] - g_camera.x, dy = at[1] + 0.3f - g_camera.y, dz = at[2] - g_camera.z;
                g_camera.yaw = std::atan2(dx, dz);
                g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                if (g_trample) stamp_trample();
                publish_creatures(0.0f, player);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                std::string e2;
                g_renderer.capture(v, path, e2);
                std::fprintf(f, "      %s\n", path);
            };
            int trail_peak = 0, trail_frames = 0;   // chunk trails pressed during the last kill's flight
            // THE LOOT COMES OUT OF THE BURST (or the fade), not the kill:
            // items the last kill threw at the moment it died, and by the
            // time its body was gone.
            uint64_t loot_at_death = 0, loot_at_end = 0;
            bool loot_owed = false;
            // One kill and its whole life, at a slider setting; what it did.
            auto kill_one =[&](float gore, bool stills, BurstReport& R, bool& burst, bool& faded) {
                g_gore = gore;
                const uint64_t b0 = g_bursts, f0 = g_corpse_fades;
                const uint32_t id = C.spawn_at(sheep, a, std::atan2(a[2] - player[2], -(a[0] - player[0])), noon);
                for (int k = 0; k < 30; ++k) publish_creatures(dt, player);
                // The kill first, then a joint of meat set down 1.2 m off the
                // far side, for the blast to throw. Its own loot is OWED by
                // the body now and comes out when it bursts.
                const uint64_t loot0 = g_creature_drops;
                creature_died(id);
                loot_at_death = g_creature_drops - loot0;
                loot_owed = !g_corpses.empty() && g_sim.owes(g_corpses.back().serial);
                for (int k = 0; k < 180 && g_world.drops().flying() > 0; ++k) tick();
                const float fx = a[0] - player[0], fz = a[2] - player[2];
                const float fl = (std::max)(0.01f, std::sqrt(fx * fx + fz * fz));
                const float meat_at[3] = {a[0] + fx / fl * 1.2f, a[1] + 0.5f, a[2] + fz / fl * 1.2f};
                // Wood, which a sheep never drops, so it cannot merge into the kill's own loot.
                const uint32_t meat = g_world.drops().add("wood", 1, meat_at, g_clock.seconds());
                float meat0[3] = {0, 0, 0};
                for (const engine::Drops::Drop& d : g_world.drops().drops())
                    if (d.id == meat) std::memcpy(meat0, d.pos, sizeof meat0);
                g_swell_peak = 1.0f;
                const float feet0[3] = {g_feet[0], g_feet[1], g_feet[2]};
                bool mid = false;
                float t = 0.0f;
                for (; t < 20.0f && g_bursts == b0 && g_corpse_fades == f0; t += dt) {
                    tick();
                    if (stills && !mid && g_swell_peak > 1.0f + 0.7f * (g_creature_table.gore.swell - 1.0f)) {
                        still("build/gore_swell.bmp", a);
                        mid = true;
                    }
                }
                burst = g_bursts > b0;
                faded = g_corpse_fades > f0;
                loot_at_end = g_creature_drops - loot0;
                R = g_last_burst;
                float knocked = 0.0f;
                // The grass each frame of the flight, as a window frame
                // presses it: the chunks paint their path while they move
                // along the ground, and stop when they come to rest.
                trail_peak = 0;
                trail_frames = 0;
                auto press = [&]() {
                    g_renderer.trample().clear_stamps();
                    stamp_trample();
                    trail_peak = (std::max)(trail_peak, g_trample_gore_trail);
                    if (g_trample_gore_trail > 0) ++trail_frames;
                    g_renderer.trample().clear_stamps();
                };
                timing = true;
                for (int k = 0; k < 20; ++k) {
                    tick();
                    press();
                    const float dx = g_feet[0] - feet0[0], dz = g_feet[2] - feet0[2];
                    knocked = (std::max)(knocked, std::sqrt(dx * dx + dz * dz));
                    if (stills && k == 8) still("build/gore_burst.bmp", a);
                }
                timing = false;
                float meat1[3] = {meat0[0], meat0[1], meat0[2]};
                // Past items.json's air_max_s: one still flying then has gone through
                // the ground (docs/gaps.md), and is not merely rolling.
                const int settle = int((g_items.drops.air_max_s + 0.5f) / dt);
                for (int k = 0; k < settle; ++k) {
                    tick();
                    press();
                }
                for (const engine::Drops::Drop& d : g_world.drops().drops())
                    if (d.id == meat) std::memcpy(meat1, d.pos, sizeof meat1);
                const float mdx = meat1[0] - meat0[0], mdz = meat1[2] - meat0[2];
                std::fprintf(f, "      gore %.2f: %s after %.2f s; the wood beside it moved %.2f m, the player %.2f m\n",
                             gore, burst ? "burst" : (faded ? "faded" : "neither"), t, std::sqrt(mdx * mdx + mdz * mdz),
                             knocked);
                R.knock = knocked;
                R.radius = std::sqrt(mdx * mdx + mdz * mdz);   // reused: how far the meat went
                if (stills) still("build/gore_after.bmp", a);
            };
            BurstReport r1, r3, r0;
            bool b1 = false, f1 = false, b3 = false, f3 = false, b0 = false, f0 = false;
            kill_one(1.0f, true, r1, b1, f1);
            const float peak1 = g_swell_peak;
            const int trail_peak1 = trail_peak, trail_frames1 = trail_frames;
            std::snprintf(buf, sizeof buf, "W13 at gore 1 it swells (torso to %.2fx of a %.2f) and bursts", peak1,
                          g_creature_table.gore.swell);
            check(b1 && !f1 && peak1 > 1.0f + 0.9f * (g_creature_table.gore.swell - 1.0f), buf);
            std::snprintf(buf, sizeof buf, "W13 the loot comes out of the BURST: %llu items at the kill (0 wanted, the body "
                                           "owes them: %s), %llu by the burst",
                          (unsigned long long)loot_at_death, loot_owed ? "yes" : "NO", (unsigned long long)loot_at_end);
            check(loot_at_death == 0 && loot_owed && loot_at_end > 0, buf);
            const engine::mobs::GoreTuning& GT = g_creature_table.gore;
            // The slider's 1 is kGoreScale times the tuned burst.
            const float want = kGoreScale * (std::max)(float(GT.chunks_min),
                                                       (std::min)(float(GT.chunks_max), r1.mass * GT.chunks_per_kg));
            std::snprintf(buf, sizeof buf,
                          "W13 a %.0f kg sheep bursts into %d chunks (want %.0f), %d blood, %d bits, %d mist; the blast "
                          "moved %d bodies and re-threw %d drops",
                          r1.mass, r1.chunks, std::floor(want + 0.5f), r1.blood, r1.bits, r1.mist, r1.bodies_shoved,
                          r1.drops_thrown);
            check(r1.chunks == int(std::floor(want + 0.5f)) && r1.blood > 50 && r1.bits > 0 && r1.mist > 0 &&
                      r1.drops_thrown >= 1, buf);
            std::snprintf(buf, sizeof buf, "W13 the blast threw the wood lying beside it %.2f m and knocked "
                          "the player %.2f m, hurting nothing (health %.0f)", r1.radius, r1.knock, g_surv.health());
            check(r1.radius > 0.4f && r1.knock > 0.15f && g_surv.health() >= g_surv.max_health() - 0.01f, buf);
            // The chunks at rest, on the ground, near the body.
            int lying = 0, flying = 0, past12 = 0;
            float worst = 0.0f;
            for (const engine::Drops::Drop& d : g_world.drops().drops()) {
                if (!d.gib) continue;
                if (d.flying) { ++flying; continue; }
                ++lying;
                const float gy = g_world.ground_below(d.pos[0], d.pos[2], d.pos[1] + 2.0f);
                worst = (std::max)(worst, std::fabs(d.pos[1] - gy));
                const float dx = d.pos[0] - a[0], dz = d.pos[2] - a[2];
                if (dx * dx + dz * dz > 12.0f * 12.0f) ++past12;
            }
            std::snprintf(buf, sizeof buf, "W13 all settled: %d chunks lying (%d still flying), within %.2f m of the "
                          "ground, %d past 12 m", lying, flying, worst, past12);
            check(lying >= r1.chunks - 2 && flying <= 2 && worst < 0.6f && past12 == 0, buf);
            check(g_physics.ragdolls() == 0 && g_corpses.empty(), "W13 the body is gone, physics and all");
            // ---- the splats (phase 4) ----
            {
                const std::vector<engine::Splats::Splat>& sp = g_renderer.splats().splats();
                int on_ground = 0, up = 0;
                float worst_g = 0.0f, dist_max = 0.0f;
                for (const engine::Splats::Splat& q : sp) {
                    if (q.n[1] > 0.7f) {
                        ++up;
                        const float gy = g_world.ground_below(q.pos[0], q.pos[2], q.pos[1] + 1.0f);
                        const float e = std::fabs(q.pos[1] - gy);
                        worst_g = (std::max)(worst_g, e);
                        if (e < 0.25f) ++on_ground;
                    }
                    const float dx = q.pos[0] - r1.centre[0], dz = q.pos[2] - r1.centre[2];
                    dist_max = (std::max)(dist_max, std::sqrt(dx * dx + dz * dz));
                }
                std::snprintf(buf, sizeof buf, "W13 the burst laid %d splats (%zu alive): %d facing up, %d of them on the "
                              "ground (worst %.2f m off it), the furthest %.1f m out", r1.splats, sp.size(), up, on_ground,
                              worst_g, dist_max);
                check(r1.splats >= 6 && size_t(r1.splats) == sp.size() && up >= 4 && on_ground == up &&
                          dist_max < g_creature_table.gore.splat_reach_m * 2.0f, buf);
                // The grass: the chunks painted their paths while they moved
                // along the ground (a frame pressed through the flight, as the
                // window presses it), every splat pressed ONCE as it landed,
                // and now that all of it lies still a frame presses nothing --
                // no splat again and no chunk at rest -- so the map's fade
                // stands the sward back up.
                {
                    int lying_gibs = 0, unpressed = 0;
                    for (const engine::Drops::Drop& d : g_world.drops().drops())
                        if (d.gib && !d.going && !d.flying) ++lying_gibs;
                    for (const engine::Splats::Splat& q : sp)
                        if (!q.pressed) ++unpressed;
                    std::snprintf(buf, sizeof buf, "W13 the chunks painted their paths through the grass: up to %d "
                                  "trails a frame, on %d frames of the flight; %d splats not pressed yet",
                                  trail_peak1, trail_frames1, unpressed);
                    check(trail_peak1 >= 3 && trail_frames1 >= 5 && unpressed == 0, buf);
                    g_renderer.trample().clear_stamps();
                    stamp_trample();
                    std::snprintf(buf, sizeof buf, "W13 ... and at rest nothing presses: %d discs (%d splats, %d trails) "
                                  "with %d chunks lying there", g_trample_gore, g_trample_gore_splats,
                                  g_trample_gore_trail, lying_gibs);
                    check(g_trample_gore == 0 && lying_gibs >= 4, buf);
                    g_renderer.trample().clear_stamps();
                }
                // In the picture: the same still with the layer off, twice,
                // so the grass swaying between captures is a measured FLOOR
                // rather than a number that passes for the blood.
                // ... with the ground cover off: a meadow sways between two
                // captures of one camera (22,712 pixels over 60 levels, more
                // than the blood) and hides most of a splat anyway.
                // ... and with the WEATHER PINNED calm: the weather is a
                // function of the field id, so a generator bump moves it, and
                // v40's put this still in rain and mist that hid the blood.
                g_world.weather().set_storm(0.0f);
                g_world.weather().set_wind(0.0f);   // still air: the dapples under the wood hold still
                const bool fol = g_renderer.foliage_on();
                g_renderer.set_foliage(false);
                g_renderer.set_splats(false);
                // ... and the particles frozen for the three shutters, as
                // --fell freezes its own: nothing in the air moves between
                // them; and the shadow filter's taps FIXED, whose per-frame
                // turn leaves a grain in a 16-frame still that differs from
                // capture to capture (8,240 pixels a quarter darker between
                // two stills without the blood).
                g_renderer.set_post_dt_override(0.0f);
                g_renderer.set_pcss_mode(1);
                still("build/gore_splats_off.bmp", a);
                g_renderer.set_splats(true);
                still("build/gore_splats_on.bmp", a);
                g_renderer.set_splats(false);
                still("build/gore_splats_off2.bmp", a);
                g_renderer.set_post_dt_override(-1.0f);
                g_renderer.set_pcss_mode(-1);
                g_renderer.set_splats(true);
                g_renderer.set_foliage(fol);
                g_world.weather().set_auto();
                // BLOOD DARKENS, BY A SHARE. The count was "any channel sum
                // over 60 levels", which a splat in SHADE never reaches --
                // since v48 the spawn is under a wood and the burst lands in
                // its shade, where darkening dark ground moves a pixel 20
                // levels -- while the shadow filter's per-pixel grain in a
                // 16-frame still crosses it everywhere the sun dapples: the
                // floor was 11,000 pixels against the splats' 11,700, and the
                // blood a plain dark pool in the still. Counted now: a pixel
                // at least 25% darker (and 24 levels), as blood makes it.
                auto darkened = [](const char* pa, const char* pb) -> long {
                    int w0 = 0, h0 = 0, w1 = 0, h1 = 0;
                    std::vector<uint8_t> i0, i1;
                    if (!read_bmp24(pa, w0, h0, i0) || !read_bmp24(pb, w1, h1, i1) || w0 != w1 || h0 != h1) return -1;
                    long n = 0;
                    for (size_t p = 0; p + 2 < i0.size(); p += 3) {
                        const int s0 = int(i0[p]) + i0[p + 1] + i0[p + 2], s1 = int(i1[p]) + i1[p + 1] + i1[p + 2];
                        if (s0 - s1 > 24 && 4 * s1 < 3 * s0) ++n;
                    }
                    return n;
                };
                auto diff = [](const char* pa, const char* pb, long& darker) -> long {
                    int w0 = 0, h0 = 0, w1 = 0, h1 = 0;
                    std::vector<uint8_t> i0, i1;
                    darker = 0;
                    if (!read_bmp24(pa, w0, h0, i0) || !read_bmp24(pb, w1, h1, i1) || w0 != w1 || h0 != h1) return -1;
                    long n = 0;
                    for (size_t p = 0; p + 2 < i0.size(); p += 3) {
                        const int d = std::abs(int(i0[p]) - int(i1[p])) + std::abs(int(i0[p + 1]) - int(i1[p + 1])) +
                                      std::abs(int(i0[p + 2]) - int(i1[p + 2]));
                        if (d > 60) {
                            ++n;
                            if (int(i0[p]) + i0[p + 1] + i0[p + 2] < int(i1[p]) + i1[p + 1] + i1[p + 2]) ++darker;
                        }
                    }
                    return n;
                };
                long dk_on = 0, dk_floor = 0;
                const long on = diff("build/gore_splats_on.bmp", "build/gore_splats_off.bmp", dk_on);
                const long floor_n = diff("build/gore_splats_off2.bmp", "build/gore_splats_off.bmp", dk_floor);
                const long dk_on2 = darkened("build/gore_splats_off.bmp", "build/gore_splats_on.bmp");
                const long dk_floor2 = darkened("build/gore_splats_off.bmp", "build/gore_splats_off2.bmp");
                std::snprintf(buf, sizeof buf, "W13 the splats are in the picture: %ld pixels at least a quarter darker "
                              "with them against %ld between two stills without (and by any change, %ld against %ld)",
                              dk_on2, dk_floor2, on, floor_n);
                check(dk_on2 >= 0 && dk_floor2 >= 0 && dk_on2 > 2 * dk_floor2 + 600, buf);
            }
            corpses_clear();
            g_world.drops().clear();
            g_renderer.splats().clear();
            kill_one(3.0f, false, r3, b3, f3);
            std::snprintf(buf, sizeof buf, "W13 at gore 3: %d chunks against %d, %d blood against %d", r3.chunks,
                          r1.chunks, r3.blood, r1.blood);
            check(b3 && r3.chunks >= 2 * r1.chunks && r3.blood > r1.blood * 2, buf);
            std::snprintf(buf, sizeof buf, "W13 ... and %d splats against %d", r3.splats, r1.splats);
            check(r3.splats > r1.splats, buf);
            corpses_clear();
            g_world.drops().clear();
            g_renderer.splats().clear();
            const size_t gibs_before = g_world.drops().gibs();
            kill_one(0.0f, false, r0, b0, f0);
            std::snprintf(buf, sizeof buf, "W13 at gore 0 it FADES and throws nothing: faded %d, burst %d, %zu chunks",
                          f0 ? 1 : 0, b0 ? 1 : 0, g_world.drops().gibs() - gibs_before);
            check(f0 && !b0 && g_world.drops().gibs() == gibs_before && g_corpses.empty() &&
                      g_renderer.splats().splats().empty(), buf);
            std::snprintf(buf, sizeof buf, "W13 ... and its loot comes out as it fades: %llu at the kill, %llu by the end",
                          (unsigned long long)loot_at_death, (unsigned long long)loot_at_end);
            check(loot_at_death == 0 && loot_at_end > 0, buf);
            // A splat goes when its life is up.
            {
                const float p0[3] = {a[0], a[1], a[2]}, up[3] = {0, 1, 0}, red[3] = {0.4f, 0.05f, 0.04f};
                g_renderer.splats().add(p0, up, 0.5f, red, 2.0f, 7u);
                for (int k = 0; k < 150; ++k) tick();
                check(g_renderer.splats().splats().empty(), "W13 a splat is gone when its life is up");
            }
            std::fprintf(f, "      cost: the physics step %.3f ms a frame over the first third of a second of a burst at gore 1-3\n",
                         phys_n ? phys_ms / phys_n : 0.0);
            g_gore = 1.0f;
        }
        corpses_clear();
        g_world.drops().clear();
        C.clear();
    }

    // ---- W14. skills on the blow, and pick-up reach (docs/adr-019) --------
    // Through the window's own paths: the axe begun, flown to its impact and
    // landed by land_swing at a sheep, at axes 0, 49 and 100, with the swing
    // count set so the crit roll is known; what one hit trains; a swing at
    // the air training nothing; and drops_reach sweeping a drop up at the
    // radius and not beyond it, never a grave.
    std::fprintf(f, "\nW14. skills on the blow, and pick-up reach (ADR-019)\n");
    {
        C.clear();
        g_combat.clear();
        present = false;
        speed = 0.0f;
        equip_item("axe");
        const int axe = g_items.find("axe");
        const engine::player::ToolStats axe_tool = axe >= 0 ? g_items[axe].tool : engine::player::ToolStats();
        float base[3];
        const bool ok = spot(2.2f, 2.4f, base) && g_skills_ok && axe >= 0;
        check(ok, "W14 skills, the axe and a clear spot 2.2 m out");
        const int axes = g_surv.skill_id(axe_tool.skill), one = g_surv.skill_id(axe_tool.use_skill);
        const int pick = g_surv.skill_for(engine::player::Action::Pickup);
        if (ok) {
            const float hx = base[0] - player[0], hz = base[2] - player[2];
            const float hl = std::sqrt(hx * hx + hz * hz);
            const float fx = hx / hl, fz = hz / hl;
            const float head_y = player[1] + kEyeAboveFeet;
            const engine::mobs::CreatureKind& SK = T.kinds[size_t(sheep)];
            const float barrel_y = SK.body.height - SK.body.girth * SK.body.depth;
            auto swing_at = [&](const float at[3]) {
                g_walk = true;
                g_cam_dist = 4.5f;
                g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
                float d[3] = {at[0] - player[0], at[1] - head_y, at[2] - player[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (float& x : d) x /= dl;
                g_camera.yaw = std::atan2(d[0], d[2]);
                g_camera.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
                g_swing.clear();
                g_swing.begin(axe_tool);
                for (int i = 0; i < 240; ++i)
                    if (g_swing.update(1.0f / 60.0f)) { land_swing(tsim); break; }
                g_swing.clear();
            };
            const float mid[3] = {player[0] + fx * 2.0f, player[1] + barrel_y, player[2] + fz * 2.0f};
            // A swing count whose NEXT roll is (or is not) a crit at 20%.
            uint64_t crit_n = 0, plain_n = 0;
            bool have_crit = false, have_plain = false;
            for (uint64_t n = 1000; n < 2000 && !(have_crit && have_plain); ++n) {
                if (!have_crit && swing_roll(n + 1) < 0.05f) { crit_n = n; have_crit = true; }
                if (!have_plain && swing_roll(n + 1) > 0.5f) { plain_n = n; have_plain = true; }
            }
            // One sheep at the spot with a deep pool of health, struck once.
            auto blow = [&](int level, uint64_t count, bool& crit) {
                g_surv.skills().set(axes, level);
                float p[3] = {player[0] + fx * 2.0f, player[1], player[2] + fz * 2.0f};
                p[1] = wg.height(p[0], p[2]);
                const float q[3] = {p[0], p[1], p[2]}, ext[3] = {0.3f, 2.0f, 0.3f};
                float o[3];
                if (g_nav.nearest(q, ext, engine::nav::kFlagWalk, o)) p[1] = o[1];
                const uint32_t id = C.spawn_at(sheep, p, std::atan2(fx, fz), noon);
                for (int i = 0; i < 4; ++i) publish_creatures(1.0f / 60.0f, player);
                Mob* m = C.find_live(id);
                if (m) m->health = 1000.0f;
                g_swing_count = count;
                swing_at(mid);
                crit = g_last_crit;
                const Mob* after = C.find_live(id);
                const float dealt = after ? 1000.0f - after->health : -1.0f;
                C.clear();
                return dealt;
            };
            bool c0 = false, c49 = false, c100 = false, c100c = false;
            const float d0 = blow(0, plain_n, c0);
            const float d49 = blow(49, crit_n, c49);
            const float d100 = blow(100, plain_n, c100);
            const float d100c = blow(100, crit_n, c100c);
            const float base_dmg = axe_tool.damage * creature_through(sheep, axe_tool);
            std::snprintf(buf, sizeof buf, "W14 the axe on a sheep: axes 0 %.1f (%.0f); 49 on a crit roll %.1f, %s; 100 %.1f (x%.2f); "
                          "100 on a crit roll %.1f (x%.2f), %s",
                          d0, base_dmg, d49, c49 ? "CRIT" : "no crit (the perk is from 50)", d100, d0 > 0 ? d100 / d0 : 0.0f,
                          d100c, d0 > 0 ? d100c / d0 : 0.0f, c100c ? "crit" : "NO CRIT");
            check(have_crit && have_plain && std::fabs(d0 - base_dmg) < 0.01f && !c0 && !c49 && d49 > d0 && !c100 &&
                      std::fabs(d100 - base_dmg * 1.5f) < 0.05f && c100c && std::fabs(d100c - base_dmg * 3.0f) < 0.05f, buf);
            // What one hit trains: the type AND the use, one XP each.
            g_surv.skills().set(axes, 0);
            g_surv.skills().set(one, 0);
            {
                float p[3] = {player[0] + fx * 2.0f, player[1], player[2] + fz * 2.0f};
                p[1] = wg.height(p[0], p[2]);
                const uint32_t id = C.spawn_at(sheep, p, std::atan2(fx, fz), noon);
                for (int i = 0; i < 4; ++i) publish_creatures(1.0f / 60.0f, player);
                if (Mob* m = C.find_live(id)) m->health = 1000.0f;
                swing_at(mid);
                C.clear();
            }
            auto xp = [&](int sk) {
                double x = g_surv.skills().progress(sk);
                for (int l = 0; l < g_surv.skills().level(sk); ++l) x += g_skills.need(l);
                return x;
            };
            std::snprintf(buf, sizeof buf, "W14 one hit trains axes %.2f XP and one-handed %.2f XP (%.2f each)", xp(axes), xp(one),
                          g_skills.xp_hit);
            check(std::fabs(xp(axes) - g_skills.xp_hit) < 1e-3 && std::fabs(xp(one) - g_skills.xp_hit) < 1e-3, buf);
            g_surv.skills().set(axes, 0);
            g_surv.skills().set(one, 0);
            swing_at(mid);   // nothing there
            check(xp(axes) == 0.0 && xp(one) == 0.0, "W14 a swing at the air trains nothing");

            // Pick-up reach.
            g_walk = true;
            g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
            g_world.drops().clear();
            const int wool = g_items.find("wool");
            const double gs = g_clock.seconds();
            const float rx = fz, rz = -fx;
            const float at_near[3] = {player[0] + rx * 0.3f, player[1] + 0.5f, player[2] + rz * 0.3f};
            const float at_far[3] = {player[0] + fx * 3.0f, player[1] + 0.5f, player[2] + fz * 3.0f};
            const float at_grave[3] = {player[0] - rx * 0.3f, player[1] + 0.5f, player[2] - rz * 0.3f};
            g_world.drops().add("wool", 2, at_near, gs);
            g_world.drops().add("wool", 3, at_far, gs);
            std::vector<engine::player::Carried> grave_holds = {{"stone", 4}};
            g_world.drops().add_grave("someone", grave_holds, at_grave, gs);
            // THE PICK-UP CUE: both wool drops are cued, the grave is not,
            // and three seconds of drops_cue_frame throw motes off them. A
            // drop is cued at 5% a frame, ~6 motes a second for the two, and
            // the rolls are a hash of the drop's id: one second fell in the
            // tail (1 mote) the day a goat's horn moved every id after it.
            {
                std::vector<engine::Drops::Cue> cv;
                const float eye[3] = {player[0], player[1] + 1.6f, player[2]};
                g_world.drops().cues(eye, 40.0f, 48, cv);
                const uint64_t e0 = g_cue_emitted;
                // The cue is measured from the CAMERA (it is a thing seen):
                // put the eye where the player stands.
                g_camera.x = eye[0]; g_camera.y = eye[1]; g_camera.z = eye[2];
                const bool was = g_pickup_cue;
                g_pickup_cue = true;
                // Each frame RENDERED: the particle request queue drains at
                // a frame, and the swings and bursts before this filled it.
                for (int i = 0; i < 180; ++i) {
                    drops_cue_frame(1.0f / 60.0f);
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                    g_renderer.render(v);
                }
                g_pickup_cue = was;
                std::snprintf(buf, sizeof buf, "W14 the pick-up cue: %zu drops cued of 3 lying (the grave is not), %llu motes in three seconds (~18 wanted)",
                              cv.size(), (unsigned long long)(g_cue_emitted - e0));
                check(cv.size() == 2 && g_cue_emitted - e0 >= 8, buf);
            }
            const int w0 = wool >= 0 ? g_surv.inventory().count_of(wool) : -1;
            g_surv.skills().set(pick, 0);
            drops_reach();
            finish_pulls();
            const int w1 = wool >= 0 ? g_surv.inventory().count_of(wool) : -1;
            const size_t left1 = g_world.drops().drops().size();
            g_surv.skills().set(pick, 100);
            drops_reach();
            finish_pulls();
            const int w2 = wool >= 0 ? g_surv.inventory().count_of(wool) : -1;
            const size_t left2 = g_world.drops().drops().size();
            std::snprintf(buf, sizeof buf, "W14 pick-up reach: at 0 (%.1f m) wool %d -> %d with %zu drops left; at 100 (%.1f m) -> %d, %zu left "
                          "(the grave), %d graves",
                          g_surv.skills().effect_at(pick, engine::player::Effect::RadiusM, 0.0f), w0, w1, left1,
                          g_surv.skills().effect_at(pick, engine::player::Effect::RadiusM, 100.0f), w2, left2,
                          int(g_world.drops().graves()));
            check(wool >= 0 && w1 == w0 + 2 && left1 == 2 && w2 == w0 + 5 && left2 == 1 && g_world.drops().graves() == 1, buf);
            check(xp(pick) > 0.0, "W14 a stack swept up trains pick-up reach");
            g_world.drops().clear();

            // THE PULL: what is picked up FLIES to the player and is theirs
            // when it gets there; the bag asked as it sets off and as it lands.
            {
                engine::Drops& D = g_world.drops();
                const float h = 1.0f / 60.0f;
                const int stone = g_items.find("stone");
                auto one = [&](uint32_t id) -> const engine::Drops::Drop* {
                    for (const engine::Drops::Drop& d : D.drops()) if (d.id == id) return &d;
                    return nullptr;
                };
                auto fill_bag = [&](int but) {      // every slot but this many holds a full stack of stone
                    g_surv.inventory().clear();
                    for (int i = 0; i < engine::player::Inventory::kSlots - but; ++i)
                        g_surv.inventory().add_at(i, stone, g_items[stone].stack);
                };
                auto put = [&](const char* item, int n, float m) {
                    const float at[3] = {player[0] + fx * m, player[1] + 0.5f, player[2] + fz * m};
                    return D.add(item, n, at, g_clock.seconds());
                };
                g_surv.inventory().clear();
                g_surv.skills().set(pick, 100);
                // It moves off with the reach, solid to nothing, silent, and
                // only gets closer; in the bag, and heard, as it arrives --
                // and with the player RUNNING from it at 8 m/s, no later.
                for (int run = 0; run < 2; ++run) {
                    const uint32_t id = put("wood", 2, 3.0f);
                    const bool had_body = one(id) && one(id)->body != 0;
                    const int wood = g_items.find("wood");
                    const int b0 = g_surv.inventory().count_of(wood);
                    const uint32_t heard0 = sound_posts("pickup");
                    drops_reach();
                    const engine::Drops::Drop* d = one(id);
                    const bool off = d && d->pulled && !d->body && g_surv.inventory().count_of(wood) == b0 &&
                                     sound_posts("pickup") == heard0;
                    float secs = 0.0f, prev = 1e9f, last_gap = 0.0f;
                    bool closing = true;
                    while (one(id) && secs < 2.0f) {
                        if (run) { g_feet[0] -= fx * 8.0f * h; g_feet[2] -= fz * 8.0f * h; }
                        drops_pulls(h);
                        secs += h;
                        if (const engine::Drops::Drop* q = one(id)) {
                            float t[3];
                            pull_target(g_me, t);
                            last_gap = std::sqrt((q->pos[0] - t[0]) * (q->pos[0] - t[0]) + (q->pos[2] - t[2]) * (q->pos[2] - t[2]));
                            closing = closing && (run || last_gap <= prev + 1e-4f);
                            prev = last_gap;
                        }
                    }
                    std::snprintf(buf, sizeof buf, "W14 the pull%s: 2 wood 3 m off sets off (%d, its collider %d -> gone), %.2f s, %.2f m from the "
                                  "middle the frame before it is in the bag (+%d), heard %u time(s) then",
                                  run ? ", running from it" : "", int(off), int(had_body), secs, last_gap,
                                  g_surv.inventory().count_of(wood) - b0, sound_posts("pickup") - heard0);
                    check(off && had_body && closing && secs > 0.15f && secs < 0.65f && last_gap < 0.7f &&
                              g_surv.inventory().count_of(wood) == b0 + 2 && sound_posts("pickup") == heard0 + 1, buf);
                    g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
                }
                D.clear();
                // A full bag: nothing sets off.
                fill_bag(0);
                put("wool", 1, 2.0f);
                drops_reach();
                check(D.pulling() == 0 && D.drops().size() == 1, "W14 a full bag: it does not set off");
                D.clear();
                // One slot left and two kinds lying there: one sets off, not both.
                fill_bag(1);
                put("wool", 1, 2.0f);
                put("wood", 1, 3.5f);
                drops_reach();
                check(D.pulling() == 1 && D.drops().size() == 2, "W14 one slot left, two kinds: only one sets off for it");
                D.clear();
                // THE BAG FILLS ON THE WAY: it falls beside them, a body again,
                // comes to rest on the ground, and stays there.
                fill_bag(1);
                g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
                const uint32_t id = put("wool", 3, 3.0f);
                drops_reach();
                const bool set_off = one(id) && one(id)->pulled;
                for (int i = 0; i < 6; ++i) drops_pulls(h);
                fill_bag(0);
                const uint32_t heard = sound_posts("pickup");
                while (D.pulling() > 0) drops_pulls(h);
                const engine::Drops::Drop* d = one(id);
                const bool falls = d && d->flying && d->body && d->count == 3 && !d->pulled;
                const float off_axis = d ? std::hypot(d->pos[0] - g_feet[0], d->pos[2] - g_feet[2]) : 0.0f;
                const float y0 = d ? d->pos[1] : 0.0f;
                const float f0[2] = {g_feet[0], g_feet[2]};
                for (int i = 0; i < 480 && D.flying() > 0; ++i) {
                    step_window_physics(h, tsim, 0.0f, 0.0f, false, 0.0f);
                    tsim += h;
                    g_physics.character_position(g_feet);
                    drops_frame(h);
                }
                d = one(id);
                const float gy = d ? g_world.ground_below(d->pos[0], d->pos[2], y0 + 1.0f) : 0.0f;
                std::snprintf(buf, sizeof buf, "W14 the bag fills on the way (%d): it falls (%d) from %.2f m off the body's axis, %.2f m up, and lies "
                              "%.2f m over the ground, 3 of 3; the player moved %.2f m",
                              int(set_off), int(falls), off_axis, y0 - player[1], d ? d->pos[1] - gy : -9.0f,
                              std::hypot(g_feet[0] - f0[0], g_feet[2] - f0[1]));
                check(set_off && falls && off_axis > g_physics.character_radius() && d && !d->flying && d->count == 3 &&
                          std::fabs(d->pos[1] - gy) < 0.4f && y0 > d->pos[1] + 0.3f && sound_posts("pickup") == heard, buf);
                // Room for some: that much goes in and the rest falls.
                D.clear();
                fill_bag(1);
                const int wool_at = engine::player::Inventory::kSlots - 1;
                const uint32_t part = put("wool", 3, 3.0f);
                drops_reach();
                g_surv.inventory().add_at(wool_at, wool, g_items[wool].stack - 1);
                finish_pulls();
                check(one(part) && one(part)->count == 2 && one(part)->flying && g_surv.inventory().at(wool_at).count == g_items[wool].stack,
                      "W14 room for one of three by then: one goes in, two fall");
                // A save with one on its way keeps it, falling.
                D.clear();
                g_surv.inventory().clear();
                put("wool", 3, 3.0f);
                drops_reach();
                drops_pulls(h);
                std::string err;
                bool mis = false;
                const bool ok = D.pulling() == 1 && D.save("build/pull_drops.bin", 0x28u, err) &&
                                (D.clear(), D.load("build/pull_drops.bin", 0x28u, err, mis));
                check(ok && D.pulling() == 0 && D.flying() == 1 && D.drops()[0].count == 3, "W14 saved on its way, it loads falling " + err);
                std::remove("build/pull_drops.bin");
                D.clear();
                g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
            }

            // WALKED INTO: a wood bundle -- which has a SOLID collider -- 1.4 m
            // ahead, and the character walked at it through the window's own
            // step and drops_frame, at pick-up reach 0. The body cannot get
            // its axis within 0.5 m of the bundle's middle, which is why a
            // reach measured from the axis never took one (a player walked
            // straight over wood and nothing happened); measured surface to
            // surface it goes into the bag the moment they reach it.
            {
                g_surv.skills().set(pick, 0);
                const int wood = g_items.find("wood");
                const float at[3] = {player[0] + fx * 1.4f, player[1] + 0.5f, player[2] + fz * 1.4f};
                const uint32_t bid = g_world.drops().add("wood", 3, at, g_clock.seconds());
                float bc[3] = {at[0], at[1], at[2]};
                bool solid = false;
                for (const engine::Drops::Drop& d : g_world.drops().drops())
                    if (d.id == bid) { solid = d.body != 0; bc[0] = d.pos[0]; bc[1] = d.pos[1]; bc[2] = d.pos[2]; }
                const int wd0 = wood >= 0 ? g_surv.inventory().count_of(wood) : -1;
                g_walk = true;
                g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
                float nearest = 1e9f, taken_at = -1.0f;
                for (int i = 0; i < 180 && taken_at < 0.0f; ++i) {
                    step_window_physics(1.0f / 60.0f, tsim, fx * 1.4f, fz * 1.4f, false, 0.0f);
                    tsim += 1.0f / 60.0f;
                    g_physics.character_position(g_feet);
                    const float dx = g_feet[0] - bc[0], dz = g_feet[2] - bc[2];
                    nearest = (std::min)(nearest, std::sqrt(dx * dx + dz * dz));
                    drops_frame(1.0f / 60.0f);
                    if (wood >= 0 && g_surv.inventory().count_of(wood) > wd0) taken_at = float(i) / 60.0f;
                }
                // The nearest the body's axis can come to the bundle's axis:
                // its own radius plus the bundle's collider. Over 0.5 m, so
                // the old axis-to-middle rule could not take it at all.
                const float stop = g_physics.character_radius() +
                                   engine::Drops::kBodyRadius * g_world.drops().tuning().size;
                std::snprintf(buf, sizeof buf, "W14 walked into a wood bundle (a solid collider: %s) at reach 0: %s after %.2f s, "
                              "%.2f m from its middle; the body stops %.2f m from its axis at best, past the old axis rule's 0.5 m",
                              solid ? "yes" : "NO", taken_at >= 0.0f ? "picked up" : "NOT picked up", taken_at, nearest, stop);
                check(solid && taken_at >= 0.0f && stop > 0.5f, buf);
                g_world.drops().clear();
            }
            g_surv.skills().set(pick, 0);
        }
        C.clear();
    }

    // ---- W15. the hunting knife: a sneak attack ------------------------------
    // A goat 1.9 m ahead with its back to the player, who has made no sound
    // and is behind its 240 degree eyes: the knife's first stab is a SNEAK
    // ATTACK, sneak_mult times the blow. (The player is not PRESENT while it
    // settles, as in W11: a goat spawned that close to the player's capsule
    // was shoved twenty metres off it.) Struck, it has noticed them: the
    // second is an ordinary blow.
    std::fprintf(f, "\nW15. the hunting knife: a sneak attack from behind, then an ordinary stab\n");
    {
        C.clear();
        g_combat.clear();
        new_game(12.0f);
        const int kn = g_items.find("hunting_knife");
        check(kn >= 0, "W15 the hunting knife is in items.json");
        float at[3];
        const bool ok = kn >= 0 && spot(1.9f, 2.4f, at);
        check(ok, "W15 a clear spot 1.9 m out");
        if (ok) {
            const engine::player::ToolStats knife = g_items[kn].tool;
            equip_item("hunting_knife");
            present = false;
            speed = 0.0f;
            crouch = true;
            const float away = facing(player, at);   // facing on along the player -> goat line: its back to them
            // One star (twice the health), so the sneak attack leaves it
            // standing for the ordinary stab after it.
            const uint32_t id = C.spawn_at(mouf, at, away, noon, 1);
            const float d_spawn = C.find_live(id) ? flat_dist(C.find_live(id)->pos, player) : -1.0f;
            run(4.0f, nullptr);   // it looks about, and has nothing to notice
            {
                const Mob* w = C.find_live(id);
                std::snprintf(buf, sizeof buf, "W15 the goat was put %.1f m off with its back to the player and stands "
                              "%.1f m off after 4 s (state %d, id %u)", d_spawn, w ? flat_dist(w->pos, player) : -1.0f,
                              w ? w->state : -1, id);
                check(w && flat_dist(w->pos, player) < 2.4f, buf);
            }
            const double calm = C.find_live(id) ? g_minds.unaware_s(*C.find_live(id)) : 1e9;
            const float head_y = player[1] + kEyeAboveFeet;
            auto stab = [&](const float target[3]) {
                g_walk = true;
                g_cam_dist = 4.5f;
                g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
                float d[3] = {target[0] - player[0], target[1] - head_y, target[2] - player[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (float& x : d) x /= dl;
                g_camera.yaw = std::atan2(d[0], d[2]);
                g_camera.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
                g_swing.clear();
                g_swing.begin(knife);
                for (int i = 0; i < 240; ++i)
                    if (g_swing.update(1.0f / 60.0f)) { land_swing(tsim); break; }
                g_swing.clear();
            };
            const Mob* m = C.find_live(id);
            const float h0 = m ? m->health : -1.0f;
            const engine::mobs::CreatureKind& GK = T.kinds[size_t(mouf)];
            const float mid[3] = {m ? m->pos[0] : at[0], (m ? m->pos[1] : at[1]) + GK.body.height * 0.75f,
                                  m ? m->pos[2] : at[2]};
            const uint64_t s0 = g_sneak_attacks;
            stab(mid);
            m = C.find_live(id);
            const float h1 = m ? m->health : 0.0f;
            const float dmg_mult = named_skill_effect(knife.skill, engine::player::Effect::DamageMult);
            const float once = knife.damage * dmg_mult * creature_through(mouf, knife);
            const float want = once * knife.sneak_mult;
            std::snprintf(buf, sizeof buf, "W15 it never noticed them (%s), so the first stab is a sneak attack: health "
                          "%.0f -> %.0f (%.0f: %.0f x %.0f), sneak attacks %llu",
                          calm > 1e8 ? "unaware for ever" : "unaware for a while", h0, h1, h0 - h1, once,
                          knife.sneak_mult, (unsigned long long)(g_sneak_attacks - s0));
            check(calm >= 3.0 && g_sneak_attacks - s0 == 1 && std::fabs((h0 - h1) - (std::min)(want, h0)) < 0.5f, buf);
            if (m) {
                const float mid2[3] = {m->pos[0], m->pos[1] + GK.body.height * 0.75f, m->pos[2]};
                const uint64_t s1 = g_sneak_attacks;
                stab(mid2);
                const Mob* m2 = C.find_live(id);
                const float h2 = m2 ? m2->health : 0.0f;
                std::snprintf(buf, sizeof buf, "W15 struck, it has noticed them: the second stab %.0f -> %.0f (%.0f, an "
                              "ordinary blow), sneak attacks %llu", h1, h2, h1 - h2, (unsigned long long)(g_sneak_attacks - s1));
                check(g_sneak_attacks == s1 && std::fabs((h1 - h2) - (std::min)(once, h1)) < 0.5f, buf);
            }
            std::snprintf(buf, sizeof buf, "W15 the knife is quick: lands %.2f s after the press, free again %.2f s later",
                          knife.impact_s, knife.recover_s);
            check(knife.impact_s + knife.recover_s < 0.5f, buf);
            crouch = false;
        }
        C.clear();
        new_game(12.0f);
    }

    // ---- W16. the cyclops: three times the size, half the time ----------------
    // Fast enough to be a threat and slow enough to run from: it sees the
    // player, comes up and lands a blow; its walk takes half the satyr's
    // steps; its body is struck where it is drawn; and it dies and falls.
    std::fprintf(f, "\nW16. the cyclops\n");
    {
        C.clear();
        g_combat.clear();
        corpses_clear();
        new_game(12.0f);
        const int cyc = T.find("cyclops");
        check(cyc >= 0, "W16 creatures.json has a cyclops");
        float at[3];
        const bool ok = cyc >= 0 && spot(14.0f, 0.4f, at);
        check(ok, "W16 a clear spot 14 m out");
        if (ok) {
            const engine::mobs::CreatureKind& K = T.kinds[size_t(cyc)];
            const engine::mobs::CreatureKind& MK = T.kinds[size_t(satyr)];
            bool forest = false;
            for (const engine::mobs::SpawnRule& r : T.spawns) forest = forest || (r.kind == cyc && r.biome_name == "forest");
            check(forest && K.scale == 3.0f * MK.scale, "W16 it spawns in the forest, at three times the satyr's size");
            // Steps a second, each at its own walk, on the shipping clips.
            auto cadence = [&](const engine::mobs::CreatureKind& k) {
                engine::CharacterAnimator A;
                A.bind(&g_renderer.character().model(), g_anim.clips() ? &g_anim_lib : nullptr);
                A.set_scale(g_anim.scale() * k.scale);
                A.set_tempo(k.tempo);
                engine::LocomotionInput in;
                in.dt = 1.0f / 60.0f;
                in.speed = k.walk_speed;
                in.grounded = true;
                float total = 0.0f, last = A.phase();
                for (int i = 0; i < 600; ++i) {
                    A.update(in);
                    float d = A.phase() - last;
                    if (d < 0.0f) d += 1.0f;
                    total += d;
                    last = A.phase();
                }
                return 2.0f * total / 10.0f;
            };
            const float cm = cadence(MK), cc = cadence(K);
            std::snprintf(buf, sizeof buf, "W16 its walk takes %.2f steps a second against the satyr's %.2f (%.2fx; half is "
                          "the lumber), its swings play at %.2fx", cc, cm, cc / cm, K.tempo);
            check(cc / cm > 0.45f && cc / cm < 0.55f && K.tempo == 0.5f, buf);
            const uint32_t id = C.spawn_at(cyc, at, facing(at, player), noon, 0);
            present = true;
            speed = 5.0f;
            const float hp0 = g_surv.health();
            const float took = run(20.0f, [&] { return g_surv.health() < hp0 - 1.0f; });
            const Mob* m = C.find_live(id);
            std::snprintf(buf, sizeof buf, "W16 it saw the player, came the 14 m and landed a blow in %.1f s: health %.0f -> "
                          "%.0f, from %.1f m", took, hp0, g_surv.health(), m ? flat_dist(m->pos, player) : -1.0f);
            check(m && g_surv.health() < hp0 - 1.0f && flat_dist(m->pos, player) > 2.0f, buf);
            check(K.run_speed < 5.0f, "W16 a jog (5 m/s) outruns it");
            if (m) {
                // Where it is struck: a blow aimed at its chest, 3.4 m up.
                engine::QuadHitCapsule c[3];
                engine::mobs::creature_hit_shapes(K, *m, K.scale, nullptr, c);
                const float tall = g_anim.scale() * 1.84f * K.scale;
                std::snprintf(buf, sizeof buf, "W16 its body for blows is %.1f m tall, drawn %.1f", c[0].b[1] + c[0].r - m->pos[1], tall);
                check(std::fabs(c[0].b[1] + c[0].r - m->pos[1] - tall) < 0.3f, buf);
                // A still of the two of them, from the side.
                present = false;
                run(0.4f, nullptr);
                m = C.find_live(id);
                if (m) {
                    const float mx = 0.5f * (m->pos[0] + player[0]), mz = 0.5f * (m->pos[2] + player[2]);
                    const float a = facing(player, m->pos) + 1.2f;
                    g_camera.x = mx + std::sin(a) * 9.0f;
                    g_camera.z = mz + std::cos(a) * 9.0f;
                    g_camera.y = (std::max)(m->pos[1], g_world.ground_below(g_camera.x, g_camera.z, m->pos[1] + 12.0f)) + 2.2f;
                    g_camera.yaw = std::atan2(mx - g_camera.x, mz - g_camera.z);
                    g_camera.pitch = 0.02f;
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                    std::string e2;
                    check(g_renderer.capture(v, "build/cyclops.bmp", e2), "W16 build/cyclops.bmp " + e2);
                    const float hit[3] = {m->pos[0], m->pos[1] + 2.0f, m->pos[2]};
                    const float dx = m->pos[0] - player[0], dz = m->pos[2] - player[2];
                    const float dl = (std::max)(0.01f, std::sqrt(dx * dx + dz * dz));
                    LastBlow lb = {{hit[0], hit[1], hit[2]}, {dx / dl, 0.0f, dz / dl}, wall_s()};
                    g_last_blow[id] = lb;
                    const float gy = m->pos[1];
                    creature_died(id);
                    float low = 1e9f, mass = g_corpses.empty() ? 0.0f : g_corpses[0].mass, top = 0.0f;
                    bool burst = false;
                    for (int i = 0; i < 60 * 20 && !burst; ++i) {
                        g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
                        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                        tsim += 1.0f / 60.0f;
                        drops_frame(1.0f / 60.0f);
                        if (g_corpses.empty()) { burst = true; break; }
                        if (g_corpses[0].rest_t >= 0.0f) low = (std::min)(low, g_corpses[0].rest_low);
                        top = (std::max)(top, g_corpses[0].centre[1] - gy);
                    }
                    int hides = 0;
                    for (const engine::Drops::Drop& d : g_world.drops().drops())
                        if (d.item == "wool" || d.item == "raw_mutton") hides += d.count;
                    std::snprintf(buf, sizeof buf, "W16 killed, it falls (%.0f kg), comes to rest above the ground (lowest part "
                                  "%.2f m), bursts and leaves %d things", mass, low, hides);
                    check(burst && mass > 200.0f && low > -0.15f && low < 5.0f && hides >= 2, buf);
                }
            }
        }
        // It SPAWNS: a day in the nearest wood, its trees streamed in, by its
        // own rule and nothing else's word for it.
        C.clear();
        g_combat.clear();
        const int fb = cyc >= 0 ? T.kinds[size_t(cyc)].home : -1;
        float wood[3] = {0, 0, 0};
        bool found = false;
        for (float r = 100.0f; r < 4000.0f && !found; r += 50.0f)
            for (int k = 0; k < 32 && !found; ++k) {
                const float a = float(k) * 0.19634954f;
                const float x = player[0] + std::cos(a) * r, z = player[2] + std::sin(a) * r;
                bool all = fb >= 0;
                for (int q = 0; q < 9 && all; ++q) {
                    const float qx = x + float(q % 3 - 1) * 70.0f, qz = z + float(q / 3 - 1) * 70.0f;
                    all = wg.height(qx, qz) > 2.0f && biome_weight_at(qx, qz, fb) > 0.7f;
                }
                if (all) { wood[0] = x; wood[1] = wg.height(x, z); wood[2] = z; found = true; }
            }
        check(found, "W16 a wood 140 m across within 4 km");
        if (found) {
            g_camera.x = wood[0]; g_camera.y = wood[1] + 1.6f; g_camera.z = wood[2];
            for (int i = 0; i < 60 || (i < 600 && !g_world.tree_field().settled()); ++i) {
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                g_renderer.render(v);
                Sleep(1);
            }
            const engine::mobs::SpawnEnv env = creature_env(g_camera, g_res_w / g_res_h);
            std::unordered_map<uint32_t, bool> known;
            int n = 0, most = 0, bad = 0;
            double now = 6.0 * 3600.0, first = -1.0;
            for (int step = 0; step < 24 * 60; ++step) {
                now += 60.0;
                C.update(now, wood, env);
                int live = 0;
                for (const Mob& m : C.live()) {
                    if (m.kind != cyc) continue;
                    ++live;
                    if (known.count(m.id)) continue;
                    known[m.id] = true;
                    ++n;
                    if (first < 0.0) first = now - 6.0 * 3600.0;
                    if (flat_dist(m.pos, wood) < 45.0f || trees_within(m.pos[0], m.pos[2], 2.5f) ||
                        biome_weight_at(m.pos[0], m.pos[2], fb) < 0.6f) ++bad;
                }
                most = (std::max)(most, live);
            }
            std::snprintf(buf, sizeof buf, "W16 a day in the wood at (%.0f, %.0f), %.0f m from here: %d spawned, the first after "
                          "%.1f game hours, %d at once (cap 1), %d on ground its rule refuses", wood[0], wood[2],
                          flat_dist(wood, player), n, first / 3600.0, most, bad);
            check(n >= 1 && most == 1 && bad == 0, buf);
        }
        C.clear();
        corpses_clear();
        new_game(12.0f);
    }

    std::snprintf(buf, sizeof buf, "no script errors (%zu; build/creature_log.txt)", g_minds.errors());
    check(g_minds.errors() == 0, buf);
    C.clear();
    return done();
}
