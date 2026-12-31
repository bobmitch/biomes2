// --satyr-test (ADR-007, phase 5): the satyr's script against a player whose
// sound, visibility and light the test sets, at places along a line of clear
// sight from it: heard and turned to, unheard, seen and walked to, run at,
// stared at; out of the cone; lost, searched for, given up; by moonlight
// and by torchlight; a chase through a save. build/satyr_test.txt and the
// stare from behind the player, build/satyr_stare.bmp.
int run_satyr_test(const engine::TestRun&) {
    std::remove("build/satyr_test.txt");
    FILE* f = std::fopen("build/satyr_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    check(g_nav_ok && g_creatures_ok && g_minds_ok, "the navmesh, the creature table and the scripts");
    if (!g_nav_ok || !g_creatures_ok || !g_minds_ok) { std::fclose(f); return fails; }
    const int satyr = g_creature_table.find("satyr");
    const engine::SeedGround& wg = g_world.ground();
    using engine::mobs::Mob;
    static const char* kState[] = {"IDLE", "ALERT", "APPROACH", "CHASE", "STARE", "SEARCH", "LOOK",
                                   "RETURN", "ATTACK"};
    auto sname = [](int st) { return st >= 0 && st < 9 ? kState[st] : "?"; };
    enum { IDLE, ALERT, APPROACH, CHASE, STARE, SEARCH, LOOK, RETURN, ATTACK };
    // Reaching the player is STARE for a kind with no attack and ATTACK for
    // one with it (game/scripts/creatures/satyr.lua); the satyr has one.
    auto reached = [&](int st) { return st == STARE || st == ATTACK; };
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    float tsim = 0.0f;

    // Settle at the spawn.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 20000; ++i) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
        tsim += 1.0f / 60.0f;
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        g_renderer.render(v);
        g_nav.update(g_spawn.x, g_spawn.z, kNavRadius);
        if (i >= 90 && g_nav.settled()) break;
    }
    const unsigned short walk = engine::nav::kFlagWalk;
    auto on_mesh = [&](float x, float z, float out[3]) {
        const float p[3] = {x, wg.height(x, z), z}, ext[3] = {0.6f, 4.0f, 0.6f};
        return g_nav.nearest(p, ext, walk, out) && std::fabs(out[0] - x) < 0.6f && std::fabs(out[2] - z) < 0.6f;
    };
    // 0. ITS BODY: a man to the waist on a goat's legs (engine/character/satyr.h).
    std::fprintf(f, "0. the body: hooves that stay where the clips plant them, and the club\n");
    {
        const engine::mobs::CreatureKind& SK = g_creature_table.kinds[size_t(satyr)];
        const engine::CharacterModel* body = g_kind_quad[size_t(satyr)].get();
        check(SK.id == "satyr" && g_creature_table.find("mimic") == satyr, "a save's mimic is a satyr now");
        check(SK.satyr() && body && body->digi.on && g_kind_model[size_t(satyr)] > 0 && g_kind_ragdef[size_t(satyr)].ok(),
              "built, drawn and with a ragdoll of its own");
        check(g_kind_groom[size_t(satyr)] >= 0 && g_kind_pelt[size_t(satyr)] >= 0, "its curls and its pelt grown");
        const int club = g_items.find(SK.holds);
        check(club >= 0 && g_held_models[size_t(club)] > 0 && g_moves.find(SK.attack.move), "a club in its hand and a move to swing it by");
        if (body && body->digi.on && g_anim.clips()) {
            const float speeds[3] = {0.0f, SK.walk_speed, SK.run_speed};
            const char* names[3] = {"standing", "walking", "running"};
            for (int g = 0; g < 3; ++g) {
                engine::CharacterAnimator A;
                A.bind(body, g_man_lib.clips.empty() ? &g_anim_lib : &g_man_lib);
                A.set_scale(g_anim.scale());
                engine::LocomotionInput in;
                in.dt = 1.0f / 60.0f;
                in.speed = speeds[g];
                in.held = true;
                const float feet[3] = {0, 0, 0};
                const int jb[2] = {body->find("ball_l"), body->find("ball_r")};
                std::vector<float> skin;
                float last[2] = {0, 0}, slip = 0.0f, low = 1e9f, apart = 0.0f, reach = 0.0f;
                int planted = 0;
                for (int i = 0; i < 360; ++i) {
                    A.update(in);
                    A.skin(feet, 0.0f, skin);
                    for (int s = 0; s < 2; ++s) {
                        // The sole as DRAWN, by the skinning, against where the solver put it.
                        const float* M = &skin[size_t(jb[s]) * 12];
                        const float sole[3] = {(s ? -1.0f : 1.0f) * body->digi.hoof[0], body->digi.hoof[1], body->digi.hoof[2]};
                        float p[3], h[3], sh = 0.0f;
                        for (int k = 0; k < 3; ++k) p[k] = M[k * 4] * sole[0] + M[k * 4 + 1] * sole[1] + M[k * 4 + 2] * sole[2] + M[k * 4 + 3];
                        A.hoof(s, h, sh);
                        const float w[3] = {h[0] * A.scale(), (h[1] - A.foot_drop()) * A.scale(), h[2] * A.scale()};
                        if (i > 120) {
                            apart = (std::max)(apart, std::sqrt((p[0] - w[0]) * (p[0] - w[0]) + (p[1] - w[1]) * (p[1] - w[1]) + (p[2] - w[2]) * (p[2] - w[2])));
                            reach = (std::max)(reach, sh);
                            low = (std::min)(low, p[1]);
                            // On the ground it goes back under him exactly as fast as he goes on.
                            if (p[1] < 0.02f) { slip += std::fabs((p[2] - last[s]) * 60.0f + in.speed); ++planted; }
                        }
                        last[s] = p[2];
                    }
                }
                slip /= float((std::max)(planted, 1));
                std::snprintf(buf, sizeof buf, "%s: hooves drawn within %.1f mm of their marks (leg short by %.1f mm), lowest %.1f cm, "
                              "slipping %.2f m/s while planted (%d samples)", names[g], apart * 1000.0f, reach * 1000.0f, low * 100.0f, slip, planted);
                check(apart < 0.004f && reach < 0.004f && low > -0.05f && planted > 20 && slip < 0.10f + 0.22f * in.speed, buf);
            }
            // The blow: the club's head behind and over him, then out in front as it lands.
            float tip[2][3] = {};
            for (int k = 0; k < 2; ++k) {
                engine::CharacterAnimator A;
                A.bind(body, g_man_lib.clips.empty() ? &g_anim_lib : &g_man_lib);
                A.set_scale(g_anim.scale());
                engine::LocomotionInput in;
                in.dt = 1.0f / 60.0f;
                in.held = true;
                in.move = g_moves.find(SK.attack.move);
                in.move_u = k ? 0.0f : -0.34f;
                for (int i = 0; i < 90; ++i) A.update(in);
                const float feet[3] = {0, 0, 0};
                float S[12];
                if (A.held_matrix(feet, 0.0f, S))
                    for (int c = 0; c < 3; ++c) tip[k][c] = S[c * 4 + 1] * 0.7f + S[c * 4 + 3];
            }
            std::snprintf(buf, sizeof buf, "the club's head %.2f m up and %.2f m behind drawn back, %.2f m up and %.2f m out as it lands",
                          tip[0][1], -tip[0][2], tip[1][1], tip[1][2]);
            check(tip[0][1] > 1.6f && tip[0][2] < 0.0f && tip[1][2] > 0.9f && tip[1][1] > 0.6f && tip[1][1] < 1.7f, buf);
        }
        // On the blow's own clock.
        engine::mobs::Combat cb;
        cb.set_table(&g_creature_table);
        std::vector<Mob> one(1);
        one[0].id = 7;
        one[0].kind = satyr;
        float u = 9.0f, at_land = 9.0f;
        const bool none = !cb.swing_u(7, 0.75f, u);
        cb.begin(one[0]);
        cb.swing_u(7, 0.75f, u);
        const float first = u;
        engine::mobs::Combat::Target nobody;
        for (int i = 0; i < 600 && cb.winding_up(7); ++i) cb.update(1.0f / 60.0f, one, nobody, [](const engine::mobs::Combat::Blow&) {});
        cb.swing_u(7, 0.75f, at_land);
        for (int i = 0; i < 46; ++i) cb.update(1.0f / 60.0f, one, nobody, [](const engine::mobs::Combat::Blow&) {});
        const bool over = !cb.swing_u(7, 0.75f, u) && cb.busy(7);
        std::snprintf(buf, sizeof buf, "its move runs on the blow's clock: from %.2f, %.2f as it lands, over before it may swing again", first, at_land);
        check(none && std::fabs(first + 1.0f) < 1e-3f && std::fabs(at_land) < 1e-3f && over, buf);
    }
    // Trunk colliders round a point, then a clear ray from a satyr's eyes to
    // a player's chest.
    auto sight_clear = [&](const float m[3], const float p[3]) {
        const float eye[3] = {m[0], m[1] + 1.6f, m[2]}, chest[3] = {p[0], p[1] + 1.2f, p[2]};
        return minds_clear(eye, chest);
    };
    // ... AND THE SAME RAY WITH THE WORLD LOADED AS THE TEST WILL HAVE IT.
    // A ray is only as honest as the colliders it passes through, and
    // nothing in this engine is a collider until something is NEAR it:
    // trunks, stumps and resting logs are streamed within 40 m of one
    // point (TreeFelling::stream) and terrain mesh shapes round the
    // PLAYER. The search below ran with the player still at the spawn and
    // the trunks loaded round the MIMIC, so the far half of every 48 m
    // sight line it checked ran through an empty world and came back
    // clear. It picked a site with a trunk two metres from the far end,
    // and section 3 was red for it from the day v18 moved the world --
    // the satyr was right not to see them, and the check was wrong to
    // promise it could. This stands the player where the test will stand
    // them, lets the world arrive, and asks again.
    int confirmed = 0;
    auto sight_confirm = [&](const float m[3], const float p[3]) {
        g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
        for (int i = 0; i < 40; ++i) {
            MSG mm = {};
            while (PeekMessageA(&mm, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&mm); DispatchMessageA(&mm); }
            g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
            step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += 1.0f / 60.0f;
            felling_frame(g_feet[0], g_feet[2]);
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants cv = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, cv);
            g_renderer.render(cv);
            g_nav.update(g_feet[0], g_feet[2], kNavRadius);
        }
        ++confirmed;
        return sight_clear(m, p);
    };
    // A satyr's place and a line both ways of clear sight over the mesh, out
    // to 48 m ahead and 16 m behind, with points 30 m out 15 and 30 degrees
    // off the line.
    float M[3] = {0, 0, 0}, dir[2] = {0, 1};
    bool found = false;
    for (int ring = 0; ring < 6 && !found; ++ring)
        for (int k = 0; k < 12 && !found; ++k) {
            const float ra = float(k) * 0.5235988f + float(ring) * 0.3f, rr = 20.0f + 15.0f * float(ring);
            float m0[3];
            if (!on_mesh(g_spawn.x + std::sin(ra) * rr, g_spawn.z + std::cos(ra) * rr, m0)) continue;
            felling_frame(m0[0], m0[2]);
            for (int j = 0; j < 16 && !found; ++j) {
                const float a = float(j) * 0.3926991f, dx = std::sin(a), dz = std::cos(a);
                bool ok = true;
                const float dists[] = {-16.0f, -15.0f, -3.0f, -0.8f, 2.0f, 10.0f, 20.0f, 25.0f, 30.0f, 38.0f, 45.0f, 48.0f};
                for (float d : dists) {
                    float q[3];
                    if (!on_mesh(m0[0] + dx * d, m0[2] + dz * d, q) || !sight_clear(m0, q)) { ok = false; break; }
                }
                for (float off : {0.2617994f, 0.5235988f}) {
                    float q[3];
                    const float b = a + off;
                    if (ok && (!on_mesh(m0[0] + std::sin(b) * 30.0f, m0[2] + std::cos(b) * 30.0f, q) || !sight_clear(m0, q)))
                        ok = false;
                }
                // The two lines the test asserts are SEEN along, re-cast
                // with the player standing at the far end of each. The
                // cheap pass above stays as the pre-filter -- it is free
                // and it does reject the hopeless sites near the satyr.
                const float conf[2][2] = {{45.0f, 0.0f}, {30.0f, 0.2617994f}};
                for (int c = 0; c < 2 && ok; ++c) {
                    float q[3];
                    const float b = a + conf[c][1];
                    if (!on_mesh(m0[0] + std::sin(b) * conf[c][0], m0[2] + std::cos(b) * conf[c][0], q) ||
                        !sight_confirm(m0, q))
                        ok = false;
                }
                if (ok) { std::memcpy(M, m0, sizeof M); dir[0] = dx; dir[1] = dz; found = true; }
            }
        }
    std::snprintf(buf, sizeof buf, "a place for the satyr with clear sight 48 m ahead and 16 behind: "
                  "(%.1f, %.1f, %.1f) facing (%.2f, %.2f), %d line(s) confirmed with the player standing "
                  "at the far end", M[0], M[1], M[2], dir[0], dir[1], confirmed);
    check(found, buf);
    if (!found) { std::fclose(f); return fails; }
    const float face_yaw = std::atan2(dir[0], dir[1]);
    auto at = [&](float ahead, float off_deg, float out[3]) {
        const float b = face_yaw + off_deg * 0.017453293f;
        return on_mesh(M[0] + std::sin(b) * ahead, M[2] + std::cos(b) * ahead, out);
    };

    // The player: where, how loud and visible, in what light.
    // `grass`: the sward at the player's feet goes into the stealth input
    // through stealth_grass, as the window's does (section 8); off, the
    // earlier sections measure posture, speed and light alone.
    struct Act { float speed = 0.0f; bool crouch = false; float lux = 50000.0f; bool grass = false; };
    Act act;
    float player[3] = {0, 0, 0};
    auto put_player = [&](const float p[3]) {
        g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
        g_physics.character_position(g_feet);
        std::memcpy(player, p, sizeof player);
    };
    struct Seen { std::vector<std::pair<float, int> > states; };
    uint32_t mid = 0;
    auto run = [&](float seconds, Seen* seen, const std::function<bool()>& until) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);   // standing where put
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            felling_frame(g_feet[0], g_feet[2]);
            engine::player::StealthInput si;
            si.body = true;
            si.grounded = true;
            si.speed = act.speed;
            si.crouching = act.crouch;
            si.lux = act.lux;
            if (act.grass) stealth_grass(si, player);
            g_stealth.update(dt, si);
            g_minds.update(dt, minds_player(), minds_clear);
            g_loco.update(dt, C.live(), g_feet);
            const Mob* w = C.find_live(mid);
            if (seen && w && (seen->states.empty() || seen->states.back().second != w->state))
                seen->states.push_back(std::make_pair(t, w->state));
            if (until && until()) break;
        }
        return t;
    };
    auto fresh = [&]() {
        // The last scenario's player out of the way and quiet before the new
        // satyr wakes, or it starts out alerted or chasing.
        float away[3] = {M[0] - dir[0] * 150.0f, 0.0f, M[2] - dir[1] * 150.0f};
        away[1] = wg.height(away[0], away[2]);
        put_player(away);
        act = Act();
        C.clear();
        run(0.2f, nullptr, nullptr);    // bodies and minds go
        mid = C.spawn_at(satyr, M, face_yaw, 10.0 * 3600.0);
        run(0.3f, nullptr, nullptr);    // it wakes
    };
    auto trace = [&](const Seen& s) {
        std::string t;
        for (const auto& e : s.states) {
            char b[48];
            std::snprintf(b, sizeof b, "%s%s at %.1f s", t.empty() ? "" : ", ", sname(e.second), e.first);
            t += b;
        }
        return t.empty() ? std::string("no change") : t;
    };
    auto state = [&]() { const Mob* w = C.find_live(mid); return w ? w->state : -1; };
    auto gait = [&]() { const Mob* w = C.find_live(mid); return w ? w->gait : -1; };
    auto has = [](const Seen& s, int st) {
        for (const auto& e : s.states) if (e.second == st) return true;
        return false;
    };
    auto first_t = [](const Seen& s, int st) {
        for (const auto& e : s.states) if (e.second == st) return e.first;
        return -1.0f;
    };

    // 1. Heard from behind: stops, turns, sees, runs.
    std::fprintf(f, "\n1. a jog 15 m behind it (60 dB: it hears to its 20 m)\n");
    {
        fresh();
        float p[3];
        at(-15.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 5.0f;
        Seen s;
        int gait_alert = -1;
        run(8.0f, &s, [&] {
            if (state() == ALERT && gait_alert < 0) gait_alert = gait();
            return state() == CHASE;
        });
        std::snprintf(buf, sizeof buf, "%s; standing when alerted: %s", trace(s).c_str(), gait_alert == 0 ? "yes" : "no");
        check(has(s, ALERT) && first_t(s, ALERT) < 1.5f && gait_alert == 0 && state() == CHASE && first_t(s, CHASE) < 6.0f, buf);
    }
    // 2. A walk 15 m behind (50 dB: heard to 6.3 m) and a crouch-walk 3 m
    // behind (35 dB: 1.1 m): nothing. A crouch-walk 0.8 m behind: heard.
    std::fprintf(f, "\n2. quieter\n");
    {
        fresh();
        float p[3];
        at(-15.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 1.4f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, ALERT) && !has(s, CHASE), "a walk 15 m behind: " + trace(s));
        fresh();
        at(-3.0f, 0.0f, p);
        put_player(p);
        act.speed = 1.4f;
        act.crouch = true;
        Seen s2;
        run(3.0f, &s2, nullptr);
        check(!has(s2, ALERT), "a crouch-walk 3 m behind: " + trace(s2));
        fresh();
        at(-0.8f, 0.0f, p);
        put_player(p);
        act.speed = 1.4f;
        act.crouch = true;
        Seen s3;
        run(2.0f, &s3, [&] { return state() == ALERT; });
        check(has(s3, ALERT), "a crouch-walk 0.8 m behind: " + trace(s3));
    }
    // 3. Seen ahead: not standing still at 45 m (0.7 x 50 = 35 m), but
    // sprinting (50 m); walks, runs inside 40 m, and closes to just inside
    // its own reach, where it attacks (--combat-test has the blows).
    std::fprintf(f, "\n3. ahead, 45 m\n");
    float stare_yaw_err = 99.0f;
    {
        fresh();
        float p[3];
        at(45.0f, 0.0f, p);
        put_player(p);
        act = Act();
        Seen s0;
        run(3.0f, &s0, nullptr);
        check(!has(s0, APPROACH) && !has(s0, CHASE), "standing still at 45 m by day: " + trace(s0));
        act.speed = 8.0f;
        // WHY IT DOES OR DOES NOT SEE, at the moment the sprint starts:
        // range, the angle off its facing, both rays, and the two terms
        // the range is multiplied by. Section 4 has printed this for its
        // own case since it was written; section 3 went red and had
        // nothing to read.
        {
            const Mob* w = C.find_live(mid);
            const float eye[3] = {w->pos[0], w->pos[1] + 1.6f, w->pos[2]};
            const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
            const float head2[3] = {g_feet[0], g_feet[1] + 1.7f, g_feet[2]};
            float ang = std::atan2(chest[0] - eye[0], chest[2] - eye[2]) - w->yaw;
            ang -= 6.2831853f * std::floor((ang + 3.14159265f) / 6.2831853f);
            const float dx2 = chest[0] - eye[0], dz2 = chest[2] - eye[2], dy2 = chest[1] - eye[1];
            const float flat = std::sqrt(dx2 * dx2 + dz2 * dz2);
            g_stealth.update(1.0f / 60.0f, [&] {
                engine::player::StealthInput si;
                si.body = true; si.grounded = true; si.speed = 8.0f;
                si.crouching = false; si.lux = act.lux;
                return si;
            }());
            std::fprintf(f, "      %.1f m flat (%.1f m rise), %.1f deg off its facing, ray to chest %d "
                            "to head %d, visibility %.2f, lux %.0f, range %.0f m\n",
                         flat, dy2, ang * 57.29578f, int(minds_clear(eye, chest)),
                         int(minds_clear(eye, head2)), g_stealth.visibility(), g_stealth.lux(),
                         g_creature_table.kinds[size_t(satyr)].view_range_m * g_stealth.visibility());
            // WHAT blocks it: the GENERATED ground along the line, against
            // the ray's own height, so a rise is told from a trunk, a rock
            // or a chunk with no collider.
            {
                float worst = -1e9f, at_m = 0.0f;
                for (float t2 = 1.0f; t2 < flat; t2 += 1.0f) {
                    const float u = t2 / flat;
                    const float gx = eye[0] + (chest[0] - eye[0]) * u;
                    const float gz = eye[2] + (chest[2] - eye[2]) * u;
                    const float ry = eye[1] + (chest[1] - eye[1]) * u;
                    const float gh = wg.height(gx, gz);
                    if (gh - ry > worst) { worst = gh - ry; at_m = t2; }
                }
                float hit_t = -1.0f;
                {
                    const float dd[3] = {chest[0] - eye[0], chest[1] - eye[1], chest[2] - eye[2]};
                    const float l2 = std::sqrt(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
                    const float u2[3] = {dd[0] / l2, dd[1] / l2, dd[2] / l2};
                    int prop = 0;
                    hit_t = g_physics.probe_ray(eye, u2, l2 - 0.3f, prop);
                    if (hit_t < 0.0f)
                        std::fprintf(f, "      the ray is clear; the GENERATED ground comes within "
                                        "%.2f m of the line at %.0f m along\n", -worst, at_m);
                    else
                        std::fprintf(f, "      the ray is STOPPED at %.1f m by a %s; the GENERATED "
                                        "ground rises to %+.2f m above the line at %.0f m along, so "
                                        "a %s is what blocks it\n",
                                     hit_t, prop ? "prop" : "terrain mesh", worst, at_m,
                                     worst > 0.0f ? "rise" : "trunk, rock or log");
                }
            }
        }
        Seen s;
        int gait_approach = -1, gait_chase = -1;
        float chase_dist = -1.0f;
        run(40.0f, &s, [&] {
            const Mob* w = C.find_live(mid);
            if (state() == APPROACH && gait_approach < 0) gait_approach = gait();
            if (state() == CHASE && gait_chase < 0) {
                gait_chase = gait();
                chase_dist = std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) + (w->pos[2] - player[2]) * (w->pos[2] - player[2]));
            }
            return reached(state());
        });
        run(1.0f, nullptr, nullptr);   // it turns to face
        const Mob* w = C.find_live(mid);
        const float want = std::atan2(player[0] - w->pos[0], player[2] - w->pos[2]);
        float e = want - w->yaw;
        e -= 6.2831853f * std::floor((e + 3.14159265f) / 6.2831853f);
        stare_yaw_err = std::fabs(e) * 57.29578f;
        const float d = std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) + (w->pos[2] - player[2]) * (w->pos[2] - player[2]));
        std::snprintf(buf, sizeof buf, "sprinting: %s; walking when approaching %s, running from %.1f m %s; reaches them "
                      "%.1f m off, %.0f degrees off facing the player",
                      trace(s).c_str(), gait_approach == 1 ? "yes" : "NO", chase_dist, gait_chase == 2 ? "yes" : "NO", d,
                      stare_yaw_err);
        check(has(s, APPROACH) && gait_approach == 1 && gait_chase == 2 && chase_dist <= 40.5f && reached(state()) &&
                  gait() == 0 && d < 3.0f && stare_yaw_err < 25.0f, buf);
        // The still: from the side of the pair, wherever a camera sees both
        // (a trunk stood behind the player's shoulder).
        const float bx = player[0] - w->pos[0], bz = player[2] - w->pos[2], bl = std::sqrt(bx * bx + bz * bz);
        const float mx = 0.5f * (player[0] + w->pos[0]), mz = 0.5f * (player[2] + w->pos[2]);
        for (int k = 0; k < 12; ++k) {
            const float a = std::atan2(bz, -bx) + float(k) * 0.5235988f;   // round the pair from its side
            const float cx = mx + std::cos(a) * 5.0f, cz = mz + std::sin(a) * 5.0f;
            const float cam[3] = {cx, (std::max)(wg.height(cx, cz), player[1]) + 1.6f, cz};
            const float head_m[3] = {w->pos[0], w->pos[1] + 1.5f, w->pos[2]}, head_p[3] = {player[0], player[1] + 1.5f, player[2]};
            g_camera.x = cam[0]; g_camera.y = cam[1]; g_camera.z = cam[2];
            if (minds_clear(cam, head_m) && minds_clear(cam, head_p)) break;
        }
        g_camera.yaw = std::atan2(mx - g_camera.x, mz - g_camera.z);
        g_camera.pitch = -0.1f;
        const bool walk_was = g_walk;
        g_walk = true;     // the player's body drawn beside it
        g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
        g_char_yaw = std::atan2(-bx, -bz);
        g_cam_dist = 4.5f;
        g_have_prev_feet = false;
        for (int i = 0; i < 20; ++i) update_character(1.0f / 60.0f, tsim, 0.0f, 0.0f);
        publish_character();
        for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        std::string err;
        g_renderer.capture(v, "build/satyr_stare.bmp", err);
        g_walk = walk_was;
        std::fprintf(f, "      build/satyr_stare.bmp: the stare, from behind the player\n");
    }
    // 4. The cone: 30 m out, 30 degrees off (outside its 22.5) and 15 off.
    std::fprintf(f, "\n4. the cone (45 degrees wide)\n");
    {
        fresh();
        float p[3];
        at(30.0f, 30.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, APPROACH) && !has(s, CHASE), "sprinting 30 m out, 30 degrees off its facing: " + trace(s));
        fresh();
        at(30.0f, 15.0f, p);
        put_player(p);
        act.speed = 8.0f;
        Seen s2;
        run(3.0f, &s2, [&] { return state() == CHASE; });
        {
            const Mob* w = C.find_live(mid);
            const float eye[3] = {w->pos[0], w->pos[1] + 1.6f, w->pos[2]};
            const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
            const float ang = std::atan2(chest[0] - eye[0], chest[2] - eye[2]) - w->yaw;
            std::fprintf(f, "      satyr at (%.1f, %.1f, %.1f) yaw %.3f (set %.3f); player feet (%.1f, %.1f, %.1f) put at (%.1f, %.1f, %.1f); "
                         "%.1f m, %.1f deg off, ray clear %d, visibility %.2f lux %.0f\n",
                         w->pos[0], w->pos[1], w->pos[2], w->yaw, face_yaw, g_feet[0], g_feet[1], g_feet[2], p[0], p[1], p[2],
                         std::sqrt((chest[0] - eye[0]) * (chest[0] - eye[0]) + (chest[2] - eye[2]) * (chest[2] - eye[2])),
                         ang * 57.29578f, int(minds_clear(eye, chest)), g_stealth.visibility(), g_stealth.lux());
        }
        check(has(s2, CHASE), "15 degrees off: " + trace(s2));
    }
    // 5. Lost mid-chase: searches where it last saw them, looks about, goes home.
    std::fprintf(f, "\n5. lost\n");
    {
        fresh();
        float p[3];
        at(30.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        Seen s;
        run(3.0f, &s, [&] { return state() == CHASE; });
        run(1.5f, &s, nullptr);
        float mark[3];
        std::memcpy(mark, player, sizeof mark);
        // Gone: 150 m behind it, silent.
        float far_p[3] = {M[0] - dir[0] * 150.0f, 0.0f, M[2] - dir[1] * 150.0f};
        far_p[1] = wg.height(far_p[0], far_p[2]);
        put_player(far_p);
        act.speed = 0.0f;
        float look_dist = -1.0f;
        run(90.0f, &s, [&] {
            const Mob* w = C.find_live(mid);
            if (state() == LOOK && look_dist < 0.0f)
                look_dist = std::sqrt((w->pos[0] - mark[0]) * (w->pos[0] - mark[0]) + (w->pos[2] - mark[2]) * (w->pos[2] - mark[2]));
            return state() == IDLE && first_t(s, RETURN) >= 0.0f;
        });
        const Mob* w = C.find_live(mid);
        const float home = std::sqrt((w->pos[0] - M[0]) * (w->pos[0] - M[0]) + (w->pos[2] - M[2]) * (w->pos[2] - M[2]));
        std::snprintf(buf, sizeof buf, "%s; looked about %.1f m from where it lost them; home again %.1f m off", trace(s).c_str(),
                      look_dist, home);
        check(has(s, SEARCH) && has(s, LOOK) && has(s, RETURN) && state() == IDLE && look_dist >= 0.0f && look_dist < 1.5f &&
                  home < 1.5f, buf);
    }
    // 7. Open slopes: the satyr facing up or down a slope, a player walking
    // (0.85 visibility) by day 8, 20 and 35 m along it, in its cone. Each is
    // seen unless something real hides them; what hid the rest is counted.
    std::fprintf(f, "\n7. open slopes\n");
    {
        struct Site { float p[3]; float up[2]; float grade; };
        std::vector<Site> sites;
        for (int k = 0; k < 400 && sites.size() < 12; ++k) {
            const float a = float(k) * 2.39996f, r = 15.0f + 140.0f * float(k % 37) / 37.0f;
            const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
            const float gx = (wg.height(x + 2.0f, z) - wg.height(x - 2.0f, z)) / 4.0f;
            const float gz = (wg.height(x, z + 2.0f) - wg.height(x, z - 2.0f)) / 4.0f;
            const float g = std::sqrt(gx * gx + gz * gz);
            if (g < 0.25f || g > 0.75f) continue;
            Site st;
            if (!on_mesh(x, z, st.p)) continue;
            st.up[0] = gx / g; st.up[1] = gz / g; st.grade = g;
            bool near_other = false;
            for (const Site& o : sites)
                if ((o.p[0] - x) * (o.p[0] - x) + (o.p[2] - z) * (o.p[2] - z) < 900.0f) near_other = true;
            if (!near_other) sites.push_back(st);
        }
        int tried = 0, seen_n = 0, hid_vertical = 0, hid_chest_ray = 0, hid_both_rays = 0, hid_range = 0, unplaced = 0;
        float worst_v = 0.0f;
        for (const Site& st : sites)
            for (int updown = 0; updown < 2; ++updown)
                for (float d : {8.0f, 20.0f, 35.0f}) {
                    const float sgn = updown == 0 ? 1.0f : -1.0f;
                    float q[3];
                    if (!on_mesh(st.p[0] + st.up[0] * d * sgn, st.p[2] + st.up[1] * d * sgn, q)) { ++unplaced; continue; }
                    ++tried;
                    // The checks as Minds makes them, to say which hides.
                    const float eye[3] = {st.p[0], st.p[1] + 1.6f, st.p[2]};
                    const float chest[3] = {q[0], q[1] + 1.2f, q[2]}, head[3] = {q[0], q[1] + 1.7f, q[2]};
                    const float h = std::sqrt((chest[0] - eye[0]) * (chest[0] - eye[0]) + (chest[2] - eye[2]) * (chest[2] - eye[2]));
                    const float v = std::atan2(std::fabs(chest[1] - eye[1]), h) * 57.29578f;
                    worst_v = (std::max)(worst_v, v);
                    felling_frame(q[0], q[2]);
                    const bool rc = minds_clear(eye, chest), rh = minds_clear(eye, head);
                    const float dist = std::sqrt(h * h + (chest[1] - eye[1]) * (chest[1] - eye[1]));
                    // And the creature itself.
                    fresh();
                    {
                        Mob* w = C.find_live(mid);
                        // Re-seat this satyr at the site, facing along the slope.
                        w->pos[0] = st.p[0]; w->pos[1] = st.p[1]; w->pos[2] = st.p[2];
                        std::memcpy(w->home, st.p, sizeof w->home);
                        w->yaw = std::atan2(st.up[0] * sgn, st.up[1] * sgn);
                        C.clear();
                        run(0.1f, nullptr, nullptr);
                        mid = C.spawn_at(satyr, st.p, std::atan2(st.up[0] * sgn, st.up[1] * sgn), 10.0 * 3600.0);
                    }
                    put_player(q);
                    act = Act();
                    act.speed = 1.4f;
                    Seen sv;
                    run(1.5f, &sv, [&] { return state() == APPROACH || state() == CHASE || reached(state()); });
                    const bool seen = has(sv, APPROACH) || has(sv, CHASE) || has(sv, STARE) || has(sv, ATTACK);
                    if (seen) { ++seen_n; continue; }
                    if (dist > 50.0f * 0.85f) ++hid_range;
                    else if (v > 60.0f) ++hid_vertical;
                    else if (!rc && !rh) ++hid_both_rays;
                    else if (!rc) ++hid_chest_ray;
                    int prop = 0;
                    const float dl = std::sqrt((head[0] - eye[0]) * (head[0] - eye[0]) + (head[1] - eye[1]) * (head[1] - eye[1]) +
                                               (head[2] - eye[2]) * (head[2] - eye[2]));
                    const float hd3[3] = {(head[0] - eye[0]) / dl, (head[1] - eye[1]) / dl, (head[2] - eye[2]) / dl};
                    const float hit = g_physics.probe_ray(eye, hd3, dl, prop);
                    const float hp[3] = {eye[0] + hd3[0] * hit, eye[1] + hd3[1] * hit, eye[2] + hd3[2] * hit};
                    const float gh = wg.height(hp[0], hp[2]);
                    std::fprintf(f, "      hidden: grade %.2f, %s %.0f m, %.1f m off, %.0f deg, rays %s/%s; the head ray hits %s "
                                 "%.1f m out, %.2f m %s the generated ground; eye %.2f m over it\n",
                                 st.grade, updown == 0 ? "up" : "down", d, dist, v, rc ? "clear" : "blocked",
                                 rh ? "clear" : "blocked", prop ? "a PROP" : "terrain", hit, std::fabs(hp[1] - gh),
                                 hp[1] > gh ? "over" : "under", eye[1] - wg.height(eye[0], eye[2]));
                }
        std::snprintf(buf, sizeof buf, "%zu slope sites (grade 0.25-0.75), %d placements (%d off the mesh): %d seen; hidden by "
                      "range %d, the vertical limit %d, the chest ray alone %d, both rays %d; steepest look %.0f degrees",
                      sites.size(), tried, unplaced, seen_n, hid_range, hid_vertical, hid_chest_ray, hid_both_rays, worst_v);
        std::fprintf(f, "      %s\n", buf);
        // Every one not seen is hidden by something real: rock or a trunk
        // across every line of sight. Not the vertical limit, not range.
        const int unexplained = tried - seen_n - hid_both_rays - hid_chest_ray - hid_range - hid_vertical;
        check(tried > 0 && hid_vertical == 0 && hid_range == 0 && unexplained == 0, buf);
    }

    // 6. By moonlight (0.19 lx: 15% of its sight) a sprinter 25 m off is not
    // seen; by torchlight (60 lx on them: 79%) they are. A save keeps the chase.
    std::fprintf(f, "\n6. night\n");
    {
        fresh();
        float p[3];
        at(25.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        act.lux = 0.19f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, APPROACH) && !has(s, CHASE), "a sprinter 25 m off by moonlight: " + trace(s));
        act.lux = 60.0f;
        Seen s2;
        run(3.0f, &s2, [&] { return state() == CHASE; });
        check(has(s2, CHASE), "the same with a torch: " + trace(s2));
        // Through a save.
        std::string err;
        C.save("build/satyr_test.bin", err);
        engine::mobs::Creatures D;
        D.set_table(&g_creature_table);
        D.set_world(wg.field_id());
        const bool loaded = D.load("build/satyr_test.bin", err);
        D.update(10.0 * 3600.0, player, engine::mobs::SpawnEnv());
        const Mob* a = C.find_live(mid);
        const Mob* b = D.find_live(mid);
        check(loaded && a && b && b->state == CHASE && b->gait == a->gait && b->mark[0] == a->mark[0] && b->mark[2] == a->mark[2],
              "a chase saved and read back: state, gait and the place it saw them");
    }
    // 8. Grass. A crouched, still player is seen to 0.35 x 50 = 17.5 m in
    // daylight; in a deep sward at 12 m the grass hides them, and the
    // controls say why: the same spot with the grass left out of the input
    // is seen (so the line and the light are good), standing up is seen (a
    // body taller than the grass), and a satyr 2.5 m off sees down into it.
    std::fprintf(f, "\n8. grass\n");
    {
        const engine::perception::CoverRule& R = g_stealth.tuning().grass_rule;
        check(engine::perception::grass_cover(0.6f, 2.0f, 0.0f, 2.0f, R) == 0.0f &&
                  engine::perception::grass_cover(0.6f, 12.0f, 0.0f, 12.0f, R) == 0.6f &&
                  engine::perception::grass_cover(0.6f, 12.0f, 9.0f, 8.0f, R) == 0.0f,
              "the rule: nothing hidden within grass_near_m, all of it from grass_full_m on, nothing from a "
              "slope looking down");
        // A deep sward on the mesh near the spawn, a satyr 12 m off it on
        // level ground with a clear line, and the 2.5 m point between.
        float P[3] = {0, 0, 0}, Mg[3] = {0, 0, 0}, Mn[3] = {0, 0, 0};
        float gh = 0.0f, gd = 0.0f;
        bool site = false;
        int tried = 0;
        for (int ring = 0; ring < 10 && !site; ++ring)
            for (int k = 0; k < 24 && !site; ++k) {
                const float ra = float(k) * 0.2617994f + float(ring) * 0.13f, rr = 15.0f + 14.0f * float(ring);
                float p0[3];
                if (!on_mesh(g_spawn.x + std::sin(ra) * rr, g_spawn.z + std::cos(ra) * rr, p0)) continue;
                float h0 = 0.0f, d0 = 0.0f;
                g_renderer.grass_at(p0[0], p0[2], p0[1], h0, d0);
                if (h0 < 0.5f || d0 < 0.6f) continue;
                for (int j = 0; j < 8 && !site && tried < 24; ++j) {
                    const float a = float(j) * 0.7853982f, dx = std::sin(a), dz = std::cos(a);
                    float m0[3], mn[3];
                    if (!on_mesh(p0[0] - dx * 12.0f, p0[2] - dz * 12.0f, m0) ||
                        !on_mesh(p0[0] - dx * 2.5f, p0[2] - dz * 2.5f, mn))
                        continue;
                    if (std::fabs(m0[1] - p0[1]) > 1.5f || std::fabs(mn[1] - p0[1]) > 0.6f) continue;
                    ++tried;
                    if (!sight_confirm(m0, p0) || !sight_clear(mn, p0)) continue;
                    std::memcpy(P, p0, sizeof P);
                    std::memcpy(Mg, m0, sizeof Mg);
                    std::memcpy(Mn, mn, sizeof Mn);
                    gh = h0;
                    gd = d0;
                    site = true;
                }
            }
        std::snprintf(buf, sizeof buf, "a deep sward near the spawn with a satyr 12 m off in clear sight: "
                      "(%.1f, %.1f, %.1f), mean blade %.2f m, density %.2f", P[0], P[1], P[2], gh, gd);
        check(site, buf);
        if (site) {
            auto watch = [&](const float m[3], bool crouch, bool grass, float& cover) {
                float away[3] = {P[0] + 150.0f, 0.0f, P[2]};
                away[1] = wg.height(away[0], away[2]);
                put_player(away);
                act = Act();
                C.clear();
                run(0.2f, nullptr, nullptr);
                mid = C.spawn_at(satyr, m, std::atan2(P[0] - m[0], P[2] - m[2]), 10.0 * 3600.0);
                run(0.3f, nullptr, nullptr);
                put_player(P);
                act.crouch = crouch;
                act.grass = grass;
                Seen s;
                run(3.0f, &s, [&] { return state() == APPROACH || state() == CHASE; });
                cover = g_stealth.cover();
                return s;
            };
            float cv = 0.0f;
            const Seen hid = watch(Mg, true, true, cv);
            std::snprintf(buf, sizeof buf, "crouched and still in it, 12 m off: unseen (the grass hides %.0f%%): %s",
                          100.0f * cv, trace(hid).c_str());
            check(!has(hid, APPROACH) && !has(hid, CHASE) && cv > 0.3f, buf);
            const Seen bare = watch(Mg, true, false, cv);
            check(has(bare, APPROACH) || has(bare, CHASE),
                  "... the same with the grass left out of the input: seen: " + trace(bare));
            const Seen up = watch(Mg, false, true, cv);
            std::snprintf(buf, sizeof buf, "... standing still in it: seen (the grass hides %.0f%% of a standing "
                          "body): %s", 100.0f * cv, trace(up).c_str());
            check(has(up, APPROACH) || has(up, CHASE), buf);
            const Seen close = watch(Mn, true, true, cv);
            check(has(close, APPROACH) || has(close, CHASE) || has(close, ALERT) || reached(state()),
                  "... crouched in it with a satyr 2.5 m off: seen (the near rule itself is the arithmetic check above): " + trace(close));
        }
        // Built or dug ground grows nothing to hide in.
        float bh = 0.0f, bd = 0.0f;
        g_renderer.grass_at(P[0], P[2], P[1] + 2.0f, bh, bd);
        check(bh == 0.0f && bd == 0.0f, "two metres above the ground (a deck, a ledge) there is no grass to hide in");
    }
    C.clear();
    run(0.05f, nullptr, nullptr);
    std::snprintf(buf, sizeof buf, "no script errors (%zu; build/creature_log.txt)", g_minds.errors());
    check(g_minds.errors() == 0, buf);
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
