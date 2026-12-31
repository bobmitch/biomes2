// --move-test (ADR-007, phase 4): creatures walking, running and swimming
// along the navmesh, with physics bodies near the player and on the mesh
// beyond, the hand-over between, and a walk that freezes and resumes.
// build/move_test.txt, stills build/move_walk.bmp and build/move_swim.bmp.
int run_move_test(const engine::TestRun&) {
    std::remove("build/move_test.txt");
    FILE* f = std::fopen("build/move_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    check(g_nav_ok && g_creatures_ok, "the navmesh and the creature table");
    if (!g_nav_ok || !g_creatures_ok) { std::fclose(f); return fails; }
    const int satyr = g_creature_table.find("satyr");
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(satyr)];
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.table().sea_level;
    using engine::mobs::Mob;
    const unsigned short walk = engine::nav::kFlagWalk;
    g_mob_wander = false;
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    double now = 10.0 * 3600.0;
    float tsim = 0.0f;

    // The world, physics and tiles round a point, the player standing there.
    float player[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
    auto settle_at = [&](float x, float z) {
        g_walk = true;
        g_physics.place_character(x, wg.height(x, z) + 1.0f, z);
        g_have_prev_feet = false;
        for (int i = 0; i < 20000; ++i) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
            tsim += 1.0f / 60.0f;
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            g_renderer.render(v);
            g_nav.update(x, z, kNavRadius);
            if (i >= 90 && g_nav.settled()) break;
        }
        player[0] = g_feet[0]; player[1] = g_feet[1]; player[2] = g_feet[2];
    };
    // Frames of play: physics and the creatures, the player standing.
    struct Trace { float max_off_mesh = 0.0f, max_hjump = 0.0f, max_vjump = 0.0f; bool was_near = false, was_far = false; };
    auto run = [&](float seconds, uint32_t watch, Trace* tr, bool until_stop) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            tsim += dt;
            now += dt * 48.0;
            const Mob* w0 = watch ? C.find_live(watch) : nullptr;
            const float before[3] = {w0 ? w0->pos[0] : 0.0f, w0 ? w0->pos[1] : 0.0f, w0 ? w0->pos[2] : 0.0f};
            g_loco.update(dt, C.live(), player);
            const Mob* w = watch ? C.find_live(watch) : nullptr;
            if (w && tr) {
                const engine::mobs::Locomotion::Body* b = g_loco.body(watch);
                if (b) { tr->was_near = tr->was_near || b->close; tr->was_far = tr->was_far || !b->close; }
                const float dx = w->pos[0] - before[0], dz = w->pos[2] - before[2];
                tr->max_hjump = (std::max)(tr->max_hjump, std::sqrt(dx * dx + dz * dz));
                tr->max_vjump = (std::max)(tr->max_vjump, std::fabs(w->pos[1] - before[1]));
                float q[3];
                const float ext[3] = {0.5f, 3.0f, 0.5f};
                if (b && b->grounded && !b->swimming && g_nav.nearest(w->pos, ext, walk | engine::nav::kFlagWade, q) &&
                    std::fabs(q[0] - w->pos[0]) < 0.3f && std::fabs(q[2] - w->pos[2]) < 0.3f)
                    tr->max_off_mesh = (std::max)(tr->max_off_mesh, std::fabs(w->pos[1] - q[1]));
            }
            if (until_stop && w && w->gait == 0) break;
        }
        return t;
    };
    // A point on the walkable mesh near (x, z).
    auto on_mesh = [&](float x, float z, float out[3]) {
        const float p[3] = {x, wg.height(x, z), z}, ext[3] = {3.0f, 6.0f, 3.0f};
        return g_nav.nearest(p, ext, walk, out);
    };
    auto hd = [](const float a[3], const float b[3]) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
    };

    settle_at(g_spawn.x, g_spawn.z);
    std::fprintf(f, "player at (%.1f, %.1f, %.1f); %s walks %.1f m/s, runs %.1f\n", player[0], player[1], player[2],
                 K.name.c_str(), K.walk_speed, K.run_speed);

    // THE MESH LIES ON THE GROUND. Past the physics bodies a creature's feet are
    // at the mesh's height, so where it stands off the ground they float.
    {
        std::vector<float> off;
        float worst[3] = {0, 0, 0}, most = -1.0f, above = 0.0f;
        for (float z = -80.0f; z <= 80.0f; z += 1.0f)
            for (float x = -80.0f; x <= 80.0f; x += 1.0f) {
                const float p[3] = {player[0] + x, wg.height(player[0] + x, player[2] + z), player[2] + z}, ext[3] = {0.05f, 3.0f, 0.05f};
                float q[3];
                if (!g_nav.nearest(p, ext, walk, q) || std::fabs(q[0] - p[0]) > 0.01f || std::fabs(q[2] - p[2]) > 0.01f) continue;
                const float d = q[1] - g_world.ground_below(p[0], p[2], q[1] + 2.0f);
                off.push_back(std::fabs(d));
                if (std::fabs(d) > most) { most = std::fabs(d); above = d; std::memcpy(worst, q, sizeof worst); }
            }
        std::sort(off.begin(), off.end());
        size_t far_off = 0;
        for (float d : off) far_off += d > 0.3f;
        const float share = off.empty() ? 1.0f : float(far_off) / float(off.size());
        std::snprintf(buf, sizeof buf, "the mesh on the ground, %zu points within 80 m: %.2f m off at the median, %.2f at the 99th percentile, %.1f%% over 0.3 m; the worst "
                      "%+.2f m at (%.1f, %.1f)", off.size(), off.empty() ? 0.0f : off[off.size() / 2], off.empty() ? 0.0f : off[off.size() * 99 / 100], 100.0f * share, above, worst[0], worst[2]);
        check(off.size() > 1000 && share < 0.03f, buf);
    }

    // A start and a goal: on the mesh, a complete path between them.
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    bool found = false;
    float plen = 0.0f;
    for (int k = 0; k < 16 && !found; ++k) {
        const float ang = float(k) * 0.3926991f;
        if (!on_mesh(player[0] + std::sin(ang) * 12.0f, player[2] + std::cos(ang) * 12.0f, a)) continue;
        if (!on_mesh(player[0] + std::sin(ang) * 32.0f, player[2] + std::cos(ang) * 32.0f, b)) continue;
        std::vector<float> pts;
        bool complete = false;
        if (g_nav.path(a, b, walk, pts, &plen, &complete) && complete && plen < 30.0f) found = true;
    }
    check(found, "a start 12 m out and a goal 20 m beyond it, on the mesh");

    // A. Walk, near: a physics body.
    if (found) {
        std::fprintf(f, "\nA. a walk near the player\n");
        const uint32_t id = C.spawn_at(satyr, a, 0.0f, now);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        Trace tr;
        const float t = run(40.0f, id, &tr, true);
        m = C.find_live(id);
        const float off = hd(m->pos, b), v = plen / t;
        std::snprintf(buf, sizeof buf, "walked %.1f m of path in %.1f s (%.2f m/s, %.0f%% of %.1f), %.2f m from the goal; "
                      "a physics body all the way: %s; feet within %.2f m of the mesh",
                      plen, t, v, 100.0f * v / K.walk_speed, K.walk_speed, off, tr.was_near && !tr.was_far ? "yes" : "NO",
                      tr.max_off_mesh);
        check(m->gait == 0 && off < 1.0f && v > 0.75f * K.walk_speed && v < 1.15f * K.walk_speed && tr.was_near &&
                  !tr.was_far && tr.max_off_mesh < 0.6f, buf);

        // B. Run back.
        std::fprintf(f, "\nB. a run back\n");
        m->gait = 2;
        std::memcpy(m->goal, a, sizeof a);
        Trace tr2;
        const float t2 = run(20.0f, id, &tr2, true);
        m = C.find_live(id);
        const float v2 = plen / t2;
        std::snprintf(buf, sizeof buf, "ran it back in %.1f s (%.2f m/s, %.0f%% of %.1f), %.2f m from the goal",
                      t2, v2, 100.0f * v2 / K.run_speed, K.run_speed, hd(m->pos, a));
        check(m->gait == 0 && hd(m->pos, a) < 1.0f && v2 > 0.7f * K.run_speed && v2 < 1.15f * K.run_speed, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // C. Walk, far: on the mesh, no physics.
    std::fprintf(f, "\nC. a walk 70 m out\n");
    {
        float c0[3], c1[3];
        bool ok = false;
        float len = 0.0f;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 70.0f, player[2] + std::cos(ang) * 70.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 95.0f, player[2] + std::cos(ang) * 95.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            // A WALK, not a maze: the path at most 1.5x the straight line. v37's
            // spawn put the first bearing's 25 m behind a 103 m detour, which
            // no walker covers in the 60 s budget -- the test's ground, not
            // the creature.
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && hd(c0, player) > 60.0f &&
                 len < 1.5f * hd(c0, c1);
        }
        if (!ok) {
            check(false, "no start 70 m out with a goal beyond");
        } else {
            const uint32_t id = C.spawn_at(satyr, c0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 1;
            std::memcpy(m->goal, c1, sizeof c1);
            Trace tr;
            const float t = run(60.0f, id, &tr, true);
            m = C.find_live(id);
            const float v = len / t;
            std::snprintf(buf, sizeof buf, "walked %.1f m in %.1f s (%.2f m/s), %.2f m from the goal; no physics body: %s; "
                          "feet within %.2f m of the mesh", len, t, v, hd(m->pos, c1), tr.was_near ? "NO" : "yes",
                          tr.max_off_mesh);
            check(m->gait == 0 && hd(m->pos, c1) < 1.0f && !tr.was_near && v > 0.75f * K.walk_speed &&
                      v < 1.15f * K.walk_speed && tr.max_off_mesh < 0.3f, buf);
            {
                std::vector<float> pts;
                g_nav.path(c0, c1, walk, pts);
                std::fprintf(f, "  from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f); stopped at (%.1f, %.1f, %.1f); corners:",
                             c0[0], c0[1], c0[2], c1[0], c1[1], c1[2], m->pos[0], m->pos[1], m->pos[2]);
                for (size_t q = 0; q + 2 < pts.size(); q += 3) std::fprintf(f, " (%.1f %.1f %.1f)", pts[q], pts[q + 1], pts[q + 2]);
                std::fprintf(f, "\n");
                // Where a step from the stop point towards the goal lands, and
                // the mesh's height and area every 0.5 m along that line.
                float q1[3];
                unsigned char ar = 0;
                const bool mv = g_nav.move_along(m->pos, c1, walk, q1, &ar);
                std::fprintf(f, "  move_along to the goal from there: %s (%.2f, %.2f, %.2f) area %d\n  along:",
                             mv ? "ok" : "FAILED", q1[0], q1[1], q1[2], int(ar));
                for (float tt = 0.0f; tt <= 1.0001f; tt += 0.08f) {
                    const float pp[3] = {m->pos[0] + (c1[0] - m->pos[0]) * tt, m->pos[1], m->pos[2] + (c1[2] - m->pos[2]) * tt};
                    float nq[3];
                    unsigned char na = 0;
                    const float ext[3] = {0.3f, 4.0f, 0.3f};
                    const bool on = g_nav.nearest(pp, ext, walk, nq, &na);
                    std::fprintf(f, " %.1f:%s", tt * hd(m->pos, c1), on ? (std::to_string(int(na)) + "@" + std::to_string(int(nq[1] * 10) / 10.0f).substr(0, 4)).c_str() : "-");
                }
                std::fprintf(f, "\n");
            }
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // D. The hand-over: running in from 50 m to 15 m.
    std::fprintf(f, "\nD. running in from 50 m: mesh to physics\n");
    {
        float c0[3], c1[3];
        bool ok = false;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 50.0f, player[2] + std::cos(ang) * 50.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 15.0f, player[2] + std::cos(ang) * 15.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            float len = 0.0f;
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && len < 45.0f;
        }
        if (!ok) {
            check(false, "no straight run in from 50 m");
        } else {
            const uint32_t id = C.spawn_at(satyr, c0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 2;
            std::memcpy(m->goal, c1, sizeof c1);
            Trace tr;
            run(20.0f, id, &tr, true);
            m = C.find_live(id);
            const float step = K.run_speed / 60.0f;
            std::snprintf(buf, sizeof buf, "on the mesh, then a body: %s; the biggest step in a frame %.3f m across "
                          "(a run's is %.3f), %.3f m up or down; %.2f m from the goal",
                          tr.was_far && tr.was_near ? "yes" : "NO", tr.max_hjump, step, tr.max_vjump, hd(m->pos, c1));
            check(tr.was_far && tr.was_near && tr.max_hjump < 2.0f * step + 0.02f && tr.max_vjump < 0.3f &&
                      hd(m->pos, c1) < 1.0f, buf);
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // E. Freeze mid-walk, save, load, come back: it walks on to its goal.
    std::fprintf(f, "\nE. a walk frozen half way, saved and resumed\n");
    if (found) {
        engine::mobs::SpawnEnv none;
        none.ground = [](float, float, float&) { return false; };   // no spawning here
        const uint32_t id = C.spawn_at(satyr, a, 0.0f, now);
        C.update(now, player, none);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        run(4.0f, id, nullptr, false);
        const Mob at = *C.find_live(id);
        const float away[3] = {player[0] + 2000.0f, player[1], player[2]};
        C.update(now, away, none);
        run(0.1f, 0, nullptr, false);   // its body goes
        std::string err;
        const bool saved = C.save("build/move_test.bin", err);
        C.clear();
        const bool loaded = saved && C.load("build/move_test.bin", err);
        C.update(now, player, none);    // thaws
        Mob* back = C.find_live(id);
        const bool same = back && back->gait == 1 && back->pos[0] == at.pos[0] && back->pos[2] == at.pos[2] &&
                          back->goal[0] == b[0] && back->goal[2] == b[2];
        float t = 0.0f;
        if (back) t = run(40.0f, id, nullptr, true);
        back = C.find_live(id);
        std::snprintf(buf, sizeof buf, "frozen %.1f m along, walking: %s; saved and read back %s; thawed walking to the same "
                      "goal %s; there %.1f s later, %.2f m off",
                      hd(at.pos, a), at.gait == 1 ? "yes" : "no", loaded ? "yes" : ("NO " + err).c_str(), same ? "yes" : "NO",
                      t, back ? hd(back->pos, b) : -1.0f);
        check(at.gait == 1 && loaded && same && back && back->gait == 0 && hd(back->pos, b) < 1.0f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // H-K. Creatures and each other: head on near and far, four to one
    // place, one standing in the way. Frame by frame, the closest any two
    // came (two capsules touch at 0.7 m).
    auto frames_pair = [&](float seconds, const std::vector<uint32_t>& ids, float& closest) {
        closest = 1e30f;
        float t = 0.0f;
        for (; t < seconds; t += 1.0f / 60.0f) {
            run(1.0f / 60.0f, 0, nullptr, false);
            bool moving = false;
            for (size_t i = 0; i < ids.size(); ++i) {
                const Mob* a1 = C.find_live(ids[i]);
                if (a1 && a1->gait) moving = true;
                for (size_t j = i + 1; j < ids.size(); ++j) {
                    const Mob* b1 = C.find_live(ids[j]);
                    if (a1 && b1) closest = (std::min)(closest, hd(a1->pos, b1->pos));
                }
            }
            if (!moving) break;
        }
        return t;
    };
    auto head_on = [&](const char* label, const float p0[3], const float p1[3]) {
        const uint32_t x = C.spawn_at(satyr, p0, 0.0f, now), y = C.spawn_at(satyr, p1, 0.0f, now);
        Mob* mx = C.find_live(x);
        mx->gait = 1;
        std::memcpy(mx->goal, p1, sizeof mx->goal);
        Mob* my = C.find_live(y);
        my->gait = 1;
        std::memcpy(my->goal, p0, sizeof my->goal);
        float closest = 0.0f;
        const float t = frames_pair(60.0f, {x, y}, closest);
        mx = C.find_live(x);
        my = C.find_live(y);
        std::snprintf(buf, sizeof buf, "%s: both there in %.1f s (%.2f and %.2f m off their goals); never nearer than %.2f m",
                      label, t, hd(mx->pos, p1), hd(my->pos, p0), closest);
        check(hd(mx->pos, p1) < 1.0f && hd(my->pos, p0) < 1.0f && closest >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    };
    std::fprintf(f, "\nH-K. creatures and each other\n");
    if (found) head_on("head on, 12-32 m from the player (bodies)", a, b);
    {
        float c0[3], c1[3];
        bool ok = false;
        int skip = std::getenv("BIOMES_MOVE_SKIP") ? std::atoi(std::getenv("BIOMES_MOVE_SKIP")) : 0;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 70.0f, player[2] + std::cos(ang) * 70.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 90.0f, player[2] + std::cos(ang) * 90.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            float len = 0.0f;
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && len < 26.0f;
            if (ok && skip > 0) { --skip; ok = false; }
        }
        char hl[160];
        std::snprintf(hl, sizeof hl, "head on, 70-90 m out (on the mesh), (%.0f, %.0f) to (%.0f, %.0f)", c0[0], c0[2], c1[0], c1[2]);
        if (ok) head_on(hl, c0, c1);
        else check(false, "no straight 20 m 70 m out for the head-on test");
    }
    if (found) {
        // Four from round a point, all to it.
        const float g0[3] = {b[0], b[1], b[2]};
        std::vector<uint32_t> ids;
        for (int k = 0; k < 4; ++k) {
            const float ang = float(k) * 1.5707963f + 0.4f;
            float q[3];
            if (on_mesh(g0[0] + std::sin(ang) * 9.0f, g0[2] + std::cos(ang) * 9.0f, q)) {
                const uint32_t id = C.spawn_at(satyr, q, 0.0f, now);
                Mob* m = C.find_live(id);
                m->gait = 1;
                std::memcpy(m->goal, g0, sizeof m->goal);
                ids.push_back(id);
            }
        }
        float closest = 0.0f;
        const float t = frames_pair(40.0f, ids, closest);
        float furthest = 0.0f;
        int standing = 0;
        for (uint32_t id : ids) {
            const Mob* m = C.find_live(id);
            furthest = (std::max)(furthest, hd(m->pos, g0));
            standing += m->gait == 0 ? 1 : 0;
        }
        std::snprintf(buf, sizeof buf, "%zu walk 9 m to one point: all standing in %.1f s (%d of %zu), the furthest %.2f m from it, "
                      "never two nearer than %.2f m", ids.size(), t, standing, ids.size(), furthest, closest);
        check(ids.size() >= 3 && standing == int(ids.size()) && furthest < 3.0f && closest >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // One standing half way along the path from a to b; another walks it.
        std::vector<float> pts;
        float len = 0.0f;
        bool complete = false;
        g_nav.path(a, b, walk, pts, &len, &complete);
        float mid[3] = {0.5f * (a[0] + b[0]), 0.0f, 0.5f * (a[2] + b[2])};
        float q[3];
        // The point of the path nearest half way.
        float bestd = 1e30f;
        for (size_t i = 0; i + 1 < pts.size() / 3; ++i)
            for (int k = 0; k <= 20; ++k) {
                const float u = float(k) / 20.0f;
                const float pp[3] = {pts[i * 3] + (pts[i * 3 + 3] - pts[i * 3]) * u, 0.0f, pts[i * 3 + 2] + (pts[i * 3 + 5] - pts[i * 3 + 2]) * u};
                const float dd = std::fabs(hd(pp, a) - hd(pp, b));
                if (dd < bestd) { bestd = dd; mid[0] = pp[0]; mid[2] = pp[2]; }
            }
        on_mesh(mid[0], mid[2], q);
        const uint32_t stander = C.spawn_at(satyr, q, 0.0f, now);
        const uint32_t walker = C.spawn_at(satyr, a, 0.0f, now);
        Mob* m = C.find_live(walker);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof m->goal);
        float closest2 = 0.0f;
        const float t2 = frames_pair(60.0f, {walker, stander}, closest2);
        m = C.find_live(walker);
        const engine::mobs::Locomotion::Body* bw = g_loco.body(walker);
        std::snprintf(buf, sizeof buf, "one standing on the path half way: the walker there in %.1f s (alone %.1f m of path), "
                      "%.2f m off; never nearer than %.2f m to it; %d sidesteps in hand",
                      t2, len, hd(m->pos, b), closest2, bw ? bw->detours : -1);
        check(hd(m->pos, b) < 1.0f && closest2 >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // The PLAYER standing on the path: creatures do not steer round the
        // player (a chasing one has to come up to them), so the body stops
        // it and it must sidestep.
        g_physics.place_character(q[0], q[1] + 0.05f, q[2]);
        const uint32_t w2 = C.spawn_at(satyr, a, 0.0f, now);
        m = C.find_live(w2);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof m->goal);
        float closest3 = 1e30f;
        int most = 0;
        float t3 = 0.0f;
        for (; t3 < 60.0f; t3 += 1.0f / 60.0f) {
            run(1.0f / 60.0f, 0, nullptr, false);
            float pf[3];
            g_physics.character_position(pf);
            const Mob* mm = C.find_live(w2);
            closest3 = (std::min)(closest3, hd(mm->pos, pf));
            if (const engine::mobs::Locomotion::Body* bb = g_loco.body(w2)) most = (std::max)(most, bb->detours);
            if (mm->gait == 0) break;
        }
        m = C.find_live(w2);
        std::snprintf(buf, sizeof buf, "the player standing on the path half way: the walker there in %.1f s, %.2f m off "
                      "(slid round the body: %d sidesteps); never nearer than %.2f m to the player", t3, hd(m->pos, b), most, closest3);
        check(hd(m->pos, b) < 1.0f && closest3 >= 0.6f, buf);
        g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // A 2 m log across the path that the mesh has not seen (one still
        // settling): physics stops the walker, and it must step round.
        {
            // Across the path's direction at the half-way point.
            float ux = b[0] - a[0], uz = b[2] - a[2];
            for (size_t i = 0; i + 1 < pts.size() / 3; ++i) {
                const float pp[3] = {pts[i * 3], 0.0f, pts[i * 3 + 2]};
                const float qq[3] = {pts[i * 3 + 3], 0.0f, pts[i * 3 + 5]};
                if (plan_dist(q, pp, qq) < 0.5f) { ux = qq[0] - pp[0]; uz = qq[2] - pp[2]; break; }
            }
            const float ul = std::sqrt(ux * ux + uz * uz);
            ux /= ul; uz /= ul;
            const float la[3] = {q[0] - uz * 1.0f, q[1] + 0.35f, q[2] + ux * 1.0f};
            const float lb[3] = {q[0] + uz * 1.0f, q[1] + 0.35f, q[2] - ux * 1.0f};
            const uint32_t logb = g_physics.add_static_capsule(la, lb, 0.35f);
            const uint32_t w3 = C.spawn_at(satyr, a, 0.0f, now);
            m = C.find_live(w3);
            m->gait = 1;
            std::memcpy(m->goal, b, sizeof m->goal);
            int most3 = 0;
            float t4 = 0.0f;
            for (; t4 < 60.0f; t4 += 1.0f / 60.0f) {
                run(1.0f / 60.0f, 0, nullptr, false);
                if (const engine::mobs::Locomotion::Body* bb = g_loco.body(w3)) most3 = (std::max)(most3, bb->detours);
                if (C.find_live(w3)->gait == 0) break;
            }
            m = C.find_live(w3);
            std::snprintf(buf, sizeof buf, "a 2 m log across the path the mesh has not seen: the walker there in %.1f s, %.2f m off, "
                          "after %d sidesteps", t4, hd(m->pos, b), most3);
            check(hd(m->pos, b) < 1.0f && most3 >= 1, buf);
            g_physics.remove_body(logb);
            C.clear();
            run(0.1f, 0, nullptr, false);
        }

        // L. A HUT ACROSS THE PATH (ADR-009 decision 8, phase 3).
        // --nav-report H already asks the navmesh whether a route round a
        // wall exists; this walks a CREATURE down it. The two are not the
        // same claim -- a path query is the mesh's own answer, and what
        // phase 3 is for is a satyr that does not walk through a hut --
        // and this layer has been bitten twice by a test that stood in
        // for the caller.
        {
            const int t_floor = g_pieces.find("wood_floor_2x2");
            const int t_wall = g_pieces.find("wood_wall_2x2");
            if (!g_build_ok || t_floor < 0 || t_wall < 0) {
                check(false, "the hut's piece types exist");
            } else {
                // Four metres square, centred on the half-way point, and
                // SEALED: the walker has to go round it.
                const float hy = wg.height(q[0], q[2]);
                std::vector<uint32_t> hut;
                auto yq = [](float deg, float out[4]) {
                    const float r = deg * 3.14159265f / 180.0f;
                    out[0] = 0.0f; out[1] = std::sin(r * 0.5f); out[2] = 0.0f; out[3] = std::cos(r * 0.5f);
                };
                float q0[4];
                yq(0.0f, q0);
                for (int i = 0; i < 4; ++i) {
                    const float px = q[0] + ((i & 1) ? 1.0f : -1.0f), pz = q[2] + ((i & 2) ? 1.0f : -1.0f);
                    const float p[3] = {px, wg.height(px, pz), pz};
                    hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
                }
                for (int course = 0; course < 2; ++course)
                    for (int side = 0; side < 4; ++side)
                        for (int half = 0; half < 2; ++half) {
                            const float al = half ? 1.0f : -1.0f;
                            float p[3], qq[4];
                            if (side == 0) { p[0] = q[0] + al; p[2] = q[2] - 2.0f; yq(0.0f, qq); }
                            else if (side == 1) { p[0] = q[0] + al; p[2] = q[2] + 2.0f; yq(0.0f, qq); }
                            else if (side == 2) { p[0] = q[0] - 2.0f; p[2] = q[2] + al; yq(90.0f, qq); }
                            else { p[0] = q[0] + 2.0f; p[2] = q[2] + al; yq(90.0f, qq); }
                            p[1] = hy + 0.12f + 2.0f * float(course);
                            hut.push_back(g_structures.place(t_wall, p, qq, 0.0));
                        }
                const size_t built_before = g_nav.stats().built;
                const size_t nboxes = build_world_changed();
                // The tiles it touches, rebuilt before anything walks.
                // IT HAS TO RENDER. A tile waits on the tree and rock
                // fields (`NavWorld::set_ready`) and those only advance on
                // a rendered frame, so a settle loop of physics alone
                // dispatches no job at all: the first version of this sat
                // through twenty thousand frames with `want` raised and
                // `have` behind it, and the walker set off across a mesh
                // that had never heard of the hut (0 tiles rebuilt, 143
                // frames inside the walls).
                auto settle_nav = [&]() {
                    for (int i = 0; i < 4000; ++i) {
                        MSG mm = {};
                        while (PeekMessageA(&mm, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&mm); DispatchMessageA(&mm); }
                        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                        tsim += 1.0f / 60.0f;
                        engine::ViewConstants vv = {};
                        fill_view(g_camera, g_res_w, g_res_h, tsim, vv);
                        g_renderer.render(vv);
                        g_nav.update(player[0], player[2], kNavRadius);
                        if (i >= 30 && g_nav.settled()) break;
                    }
                };
                settle_nav();
                const uint32_t w4 = C.spawn_at(satyr, a, 0.0f, now);
                m = C.find_live(w4);
                m->gait = 1;
                std::memcpy(m->goal, b, sizeof m->goal);
                float inside_worst = 1e30f;
                int in_hut = 0;
                float t5 = 0.0f;
                for (; t5 < 90.0f; t5 += 1.0f / 60.0f) {
                    run(1.0f / 60.0f, 0, nullptr, false);
                    const Mob* mm = C.find_live(w4);
                    if (!mm) break;
                    const float ex = std::fabs(mm->pos[0] - q[0]), ez = std::fabs(mm->pos[2] - q[2]);
                    // Inside the ring of walls, by the agent's own radius:
                    // a creature brushing the outside of a wall is fine.
                    if (ex < 1.6f && ez < 1.6f) ++in_hut;
                    inside_worst = (std::min)(inside_worst, (std::max)(ex, ez));
                    if (mm->gait == 0) break;
                }
                m = C.find_live(w4);
                const float arrived = m ? hd(m->pos, b) : 1e30f;
                std::vector<float> hvv;
                std::vector<int> htt;
                const float glo[3] = {q[0] - 8.0f, -1e5f, q[2] - 8.0f};
                const float ghi[3] = {q[0] + 8.0f, 1e5f, q[2] + 8.0f};
                g_structures.hull_triangles(glo, ghi, hvv, htt);
                std::snprintf(buf, sizeof buf,
                              "a sealed 4 m hut across the path at (%.0f, %.0f) -- %zu pieces, %zu hull "
                              "triangles to the worker, %zu boxes handed on, %zu tiles rebuilt: the "
                              "walker is there in %.1f s, %.2f m off, and its closest approach to the "
                              "middle was %.2f m (%d frames inside the walls)",
                              q[0], q[2], hut.size(), htt.size() / 3, nboxes,
                              g_nav.stats().built - built_before, t5, arrived, inside_worst, in_hut);
                check(arrived < 1.5f && in_hut == 0, buf);
                for (uint32_t id : hut)
                    if (id) g_structures.remove(id);
                build_world_changed();
                C.clear();
                run(0.1f, 0, nullptr, false);
                settle_nav();
            }
        }
    }

    // F. The still of a walk: one walking past the camera.
    if (found) {
        const uint32_t id = C.spawn_at(satyr, a, 0.0f, now);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        run(3.0f, id, nullptr, false);
        m = C.find_live(id);
        // From its side, 5 m off.
        const float yaw = m->yaw, sx = std::cos(yaw), sz = -std::sin(yaw);
        g_camera.x = m->pos[0] + sx * 5.0f;
        g_camera.z = m->pos[2] + sz * 5.0f;
        g_camera.y = (std::max)(wg.height(g_camera.x, g_camera.z), m->pos[1]) + 1.4f;
        g_camera.yaw = std::atan2(-sx, -sz);
        g_camera.pitch = -0.08f;
        const bool walk_was = g_walk;
        g_walk = false;
        for (int i = 0; i < 30; ++i) publish_creatures(1.0f / 60.0f, player);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        std::string err;
        g_renderer.capture(v, "build/move_walk.bmp", err);
        g_walk = walk_was;
        std::fprintf(f, "\nbuild/move_walk.bmp: mid-walk from 5 m, speed %.2f m/s\n", g_loco.body(id) ? g_loco.body(id)->speed : -1.0f);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // G. A swim: from the beach nearest the spawn into deep water, near the player.
    std::fprintf(f, "\nG. a swim\n");
    {
        float deep[3] = {0, 0, 0}, shore[3] = {0, 0, 0};
        bool got = false;
        for (float r = 8.0f; r < 400.0f && !got; r += 4.0f)
            for (int k = 0; k < 32 && !got; ++k) {
                const float ang = float(k) * 0.19634954f;
                const float x = g_spawn.x + std::sin(ang) * r, z = g_spawn.z + std::cos(ang) * r;
                if (wg.height(x, z) > sea - 3.0f) continue;
                // Back towards the spawn to dry land.
                for (float back = 2.0f; back < 60.0f; back += 1.0f) {
                    const float bx = x - std::sin(ang) * back, bz = z - std::cos(ang) * back;
                    if (wg.height(bx, bz) > sea + 0.5f) {
                        shore[0] = bx; shore[2] = bz; shore[1] = wg.height(bx, bz);
                        deep[0] = x + std::sin(ang) * 6.0f; deep[2] = z + std::cos(ang) * 6.0f; deep[1] = sea;
                        got = wg.height(deep[0], deep[2]) < sea - 2.5f;
                        break;
                    }
                }
            }
        if (!got) {
            std::fprintf(f, "      no beach found within 400 m: not tested\n");
        } else {
            settle_at(shore[0], shore[2]);
            float s0[3];
            on_mesh(shore[0], shore[2], s0);
            const uint32_t id = C.spawn_at(satyr, s0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 1;
            std::memcpy(m->goal, deep, sizeof deep);
            Trace tr;
            const float t = run(90.0f, id, &tr, true);
            m = C.find_live(id);
            const engine::mobs::Locomotion::Body* bd = g_loco.body(id);
            std::snprintf(buf, sizeof buf, "from (%.0f, %.0f) to (%.0f, %.0f), %.1f m of water: %.1f s, %.2f m off; "
                          "swimming at the end: %s; feet %.2f m under the surface (floats at 1.35)",
                          s0[0], s0[2], deep[0], deep[2], sea - wg.height(deep[0], deep[2]), t, hd(m->pos, deep),
                          bd && bd->swimming ? "yes" : "NO", sea - m->pos[1]);
            check(bd && bd->close && bd->swimming && hd(m->pos, deep) < 2.0f && sea - m->pos[1] > 0.6f &&
                      sea - m->pos[1] < 2.0f, buf);
            // Its still, from the shore side.
            const float dx = m->pos[0] - s0[0], dz = m->pos[2] - s0[2], dl = std::sqrt(dx * dx + dz * dz);
            g_camera.x = m->pos[0] - dx / dl * 6.0f;
            g_camera.z = m->pos[2] - dz / dl * 6.0f;
            g_camera.y = sea + 2.0f;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = -0.2f;
            g_walk = false;
            for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            std::string err;
            g_renderer.capture(v, "build/move_swim.bmp", err);
            std::fprintf(f, "build/move_swim.bmp: the swimmer from 6 m\n");
            // G2. ALIGHT on the beach (docs/adr-034): its row says water, and it
            // makes for it and is out before it would have burned out.
            C.clear();
            const uint32_t hot = C.spawn_at(satyr, s0, 0.0f, now);
            const engine::mobs::Minds::Player nobody;
            const float rain0 = g_world.rain_override();
            g_world.set_rain(0.0f);
            for (int i = 0; i < 6; ++i) { run(1.0f / 60.0f - 1e-4f, hot, nullptr, false); g_minds.update(1.0f / 60.0f, nobody, nullptr); }
            const float all[engine::kConditions] = {0.0f, 1000.0f};
            afflict_creature(*C.find_live(hot), all, 1.0f, false);
            float burned = 0.0f, left = 0.0f;
            for (; burned < 6.0f && g_afflicted.count(hot); burned += 1.0f / 60.0f) {
                left = g_afflicted[hot].a.left[engine::kBurning];
                if (left <= 0.0f) break;
                conditions_frame(1.0f / 60.0f);
                g_minds.update(1.0f / 60.0f, nobody, nullptr);
                run(1.0f / 60.0f - 1e-4f, hot, nullptr, false);
                if (g_afflicted.count(hot) && g_afflicted[hot].a.left[engine::kBurning] <= 0.0f) break;
            }
            const Mob* h = C.find_live(hot);
            std::snprintf(buf, sizeof buf, "G2 alight on the beach it makes for the sea: out after %.1f s with %.1f s still to burn, feet %.2f m under",
                          burned, left, h ? sea - h->pos[1] : 0.0f);
            check(h && left > 0.2f && h->pos[1] < sea - 0.2f, buf);
            g_world.set_rain(rain0);
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }
    std::fprintf(f, "\n%zu physics bodies left (0 expected)\n", g_physics.walkers());
    check(g_physics.walkers() == 0, "every body given back");
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}
